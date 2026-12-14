// The FaceBuilder agent workflow as a LangGraph state machine with a durable checkpointer:
//
//   START -> understand -> inspect_editor -> make_plan -> act --(tool calls)--> gate --(approved)--> execute --+--> gate (more calls)
//                                              ^                     |  (denied/invalid)          |
//                                              +---------------------+<---------------------------+ (turn done)
//            act --(final answer | budget | cancel)--> verify -> checkpoint -> report -> END
//
// One tool call is executed per `execute` step, and approvals are asked in the separate `gate` node with interrupt(), so
// resuming an approval never re-runs a tool that already executed. Budgets (model calls, tool calls, tokens, cost, wall
// time) are checked before every model call and tool call. All non-serializable runtime objects (bridge, models, tool
// context) live in a per-thread registry, never in the checkpointed state.
import fs from "node:fs";
import path from "node:path";
import { Annotation, END, START, StateGraph, interrupt } from "@langchain/langgraph";
import type { BaseCheckpointSaver } from "@langchain/langgraph";
import { ChatMessage, ChatModel, ToolCall, costUsd, redact } from "../models/types.js";
import { ToolContext, ToolDef, ToolResult, dottedName, toolSpecs, toolsForScope, routeGroups, toolsForGroups, groupOf, TOOL_GROUPS, META_TOOL_SPECS } from "../tools/registry.js";
import { visionAllowed } from "../image/vision.js";
import { Budget, DEFAULT_BUDGET, SYSTEM_PROMPT } from "../policies/safety.js";
import { LocalVectorStore, recordEpisode } from "../memory/vectorStore.js";
import {
  buildApprovalSuggestions,
  buildCompactEditorContext,
  buildFollowupSuggestions,
  compactMessagesForBudget,
  EditorSnapshot,
  needsExplicitPlan,
  selectToolsForTurn,
} from "./contextOptimizer.js";

export interface AgentEvent { kind: "status" | "plan" | "step" | "message" | "action" | "approval" | "question" | "suggestions" | "context" | "result" | "usage";[k: string]: unknown }

export interface RuntimeDeps {
  model: ChatModel;
  tools: ToolDef[];
  ctx: ToolContext;
  emit: (e: AgentEvent) => void;
  abort: AbortController;
  budget: Budget;
  vectorStore?: LocalVectorStore;
  trustedTools?: Set<string>;
  prevSnapshot?: EditorSnapshot | null;
  onSnapshot?: (snap: EditorSnapshot) => void;
  useFastPath?: boolean;
}
const runtime = new Map<string, RuntimeDeps>();
export const registerRuntime = (threadId: string, d: RuntimeDeps) => runtime.set(threadId, d);
export const dropRuntime = (threadId: string) => runtime.delete(threadId);
function deps(config: any): RuntimeDeps {
  const id = config?.configurable?.thread_id;
  const d = runtime.get(id);
  if (!d) throw new Error(`no runtime registered for thread ${id}`);
  return d;
}

export interface ToolLogEntry { name: string; args: unknown; ok: boolean; summary: string; path?: string; ms: number; code?: string; approved?: boolean; evidence?: unknown; artifacts?: string[] }

const append = <T>() => Annotation<T[]>({ reducer: (a, b) => a.concat(b), default: () => [] });
export const AgentState = Annotation.Root({
  taskId: Annotation<string>(),
  request: Annotation<{ text: string; scope: string; attachViewport: boolean }>(),
  messages: append<ChatMessage>(),
  plan: Annotation<string[]>({ reducer: (_a, b) => b, default: () => [] }),
  pending: Annotation<ToolCall[]>({ reducer: (_a, b) => b, default: () => [] }),
  decision: Annotation<{ callId: string; approved: boolean; remember?: boolean; suggestion?: string } | null>({ reducer: (_a, b) => b, default: () => null }),
  questionAnswer: Annotation<{ callId: string; answer: string } | null>({ reducer: (_a, b) => b, default: () => null }),
  fastPath: Annotation<boolean>({ reducer: (_a, b) => b, default: () => false }),
  savedSchemaTokens: Annotation<number>({ reducer: (a, b) => Math.max(a, b), default: () => 0 }),
  ragDocsUsed: Annotation<number>({ reducer: (_a, b) => b, default: () => 0 }),
  toolLog: append<ToolLogEntry>(),
  usage: Annotation<{ modelCalls: number; toolCalls: number; tokens: number; costUsd: number; latencyMs: number; startedAt: number }>({
    reducer: (_a, b) => b, default: () => ({ modelCalls: 0, toolCalls: 0, tokens: 0, costUsd: 0, latencyMs: 0, startedAt: Date.now() })
  }),
  status: Annotation<"running" | "done" | "cancelled" | "budget" | "failed">({ reducer: (_a, b) => b, default: () => "running" }),
  stopReason: Annotation<string>({ reducer: (_a, b) => b, default: () => "" }),
  versionStart: Annotation<number>({ reducer: (_a, b) => b, default: () => -1 }),
  verification: Annotation<Record<string, unknown>>({ reducer: (_a, b) => b, default: () => ({}) }),
  finalText: Annotation<string>({ reducer: (_a, b) => b, default: () => "" }),
  // tool groups visible to the model (router + tools.load_groups) and the visual feedback loop
  loadedGroups: Annotation<string[]>({ reducer: (a, b) => [...new Set([...a, ...b])], default: () => [] }),
  visualRounds: Annotation<number>({ reducer: (_a, b) => b, default: () => 0 }),
  visual: append<Record<string, unknown>>(),
});
export type State = typeof AgentState.State;

function overBudget(s: State, b: Budget): string | null {
  if (s.usage.modelCalls >= b.maxModelCalls) return `model-call budget (${b.maxModelCalls}) reached`;
  if (s.usage.toolCalls >= b.maxToolCalls) return `tool-call budget (${b.maxToolCalls}) reached`;
  if (s.usage.tokens >= b.maxTokens) return `token budget (${b.maxTokens}) reached`;
  if (s.usage.costUsd >= b.maxCostUsd) return `cost budget ($${b.maxCostUsd}) reached`;
  if (Date.now() - s.usage.startedAt >= b.maxWallMs) return `time budget (${Math.round(b.maxWallMs / 1000)} s) reached`;
  return null;
}

// ---------------------------------------------------------------------------------------------------------- nodes
async function understand(s: State, config: any): Promise<Partial<State>> {
  const d = deps(config);
  d.emit({ kind: "status", status: "thinking", task_id: s.taskId });
  const sys: ChatMessage = { role: "system", content: SYSTEM_PROMPT };
  const user: ChatMessage = { role: "user", content: `Request (scope: ${s.request.scope}): ${s.request.text}` };
  const groups = s.request.scope && s.request.scope !== "All" ? routeGroups(s.request.scope + " " + s.request.text) : routeGroups(s.request.text);
  const isScripted = d.model.provider === "scripted" || d.model.model.startsWith("scripted");
  const fastPath = !isScripted && (d.useFastPath ?? true) && !needsExplicitPlan(s.request.text);
  return { messages: [sys, user], loadedGroups: groups, fastPath };
}

async function inspect(s: State, config: any): Promise<Partial<State>> {
  const d = deps(config);
  const st = await d.ctx.studio.state();
  const sel = await d.ctx.studio.call("studio.get_selected_object");
  let mg: any = null;
  try {
    mg = await d.ctx.studio.call("cmd.apply", { op: "body.motion_graph.state", args: {} });
  } catch { /* optional */ }
  d.ctx.studio.resetEvidence();
  const { text: ctxText, snapshot } = buildCompactEditorContext(st, sel, mg, d.prevSnapshot);
  d.onSnapshot?.(snapshot);

  const ragLines: string[] = [];
  let ragDocsUsed = 0;
  if (d.vectorStore) {
    const kHits = d.vectorStore.search("knowledge", `${s.request.scope} ${s.request.text}`, 2, 0.16);
    for (const h of kHits) {
      ragLines.push(`[doc:${h.doc.id} ${(h.score * 100).toFixed(0)}%] ${h.doc.text}`);
      ragDocsUsed++;
    }
    const mHits = d.vectorStore.search("memory", s.request.text, 2, 0.22);
    for (const h of mHits) {
      ragLines.push(`[prior ${(h.score * 100).toFixed(0)}%] ${h.doc.text}`);
      ragDocsUsed++;
    }
  }
  const combined = ragLines.length ? `${ctxText}\n[rag context]\n${ragLines.join("\n")}` : ctxText;
  const msgs: ChatMessage[] = [{ role: "user", content: combined }];

  const isScripted = d.model.provider === "scripted" || d.model.model.startsWith("scripted");
  const scopedCount = toolsForScope(d.tools, s.request.scope).length;
  const selTools = !isScripted && d.vectorStore
    ? selectToolsForTurn(d.tools, s.request.scope, s.loadedGroups, s.request.text, d.vectorStore, 10)
    : null;
  d.emit({
    kind: "context",
    mode: s.fastPath ? "Fast" : "Plan",
    retrieved_tools: selTools ? selTools.tools.length : toolsForGroups(toolsForScope(d.tools, s.request.scope), s.loadedGroups).length,
    total_tools: scopedCount,
    saved_schema_tokens: selTools?.savedSchemaTokensEst ?? 0,
    rag_docs: ragDocsUsed,
    memory_count: d.vectorStore?.count("memory") ?? 0,
  });
  if (s.fastPath) d.emit({ kind: "plan", steps: [] });

  if (s.request.attachViewport) {
    const cap = await d.ctx.studio.capture(`request_${s.taskId.slice(0, 8)}`);
    d.ctx.studio.resetEvidence();
    d.ctx.state.lastCapture = cap.file;
    d.emit({ kind: "message", role: "action", text: "Attached viewport screenshot", image: cap.file, tag: "read" });
    if (d.model.supportsImages) msgs.push({
      role: "user", content: [{ type: "text", text: "Viewport screenshot attached by the user:" },
      { type: "image_url", image_url: { url: `data:image/png;base64,${fs.readFileSync(cap.file).toString("base64")}` } }]
    });
    else msgs.push({ role: "user", content: `Viewport screenshot saved at ${cap.file} (this model has no image input; use vision.inspect if needed).` });
  }
  return { messages: msgs, versionStart: st.version, ragDocsUsed, savedSchemaTokens: selTools?.savedSchemaTokensEst ?? 0 };
}

async function plan(s: State, config: any): Promise<Partial<State>> {
  const d = deps(config);
  const why = overBudget(s, d.budget);
  if (why) return { status: "budget", stopReason: why };
  const r = await d.model.chat([...s.messages, { role: "user", content: "Before acting, write a short numbered plan (2-6 steps, one line each) for this request using the available tools. Do not call tools yet." }],
    [], { signal: d.abort.signal, toolChoice: "none" });
  const text = String(r.message.content ?? "");
  const steps = text.split("\n").map((l) => l.replace(/^\s*(\d+[.)]|[-*])\s*/, "").trim()).filter((l) => l.length > 2).slice(0, 6);
  d.emit({ kind: "plan", steps });
  const usage = {
    ...s.usage, modelCalls: s.usage.modelCalls + 1, tokens: s.usage.tokens + r.usage.total_tokens,
    costUsd: s.usage.costUsd + (costUsd(d.model, r.usage) ?? 0), latencyMs: s.usage.latencyMs + r.latencyMs
  };
  return { plan: steps, usage, messages: [{ role: "assistant", content: text }, { role: "user", content: "Now carry out the plan with the tools." }] };
}

async function act(s: State, config: any): Promise<Partial<State>> {
  const d = deps(config);
  if (d.abort.signal.aborted) return { status: "cancelled", stopReason: "stopped by the user" };
  const why = overBudget(s, d.budget);
  if (why) return { status: "budget", stopReason: why };
  d.emit({ kind: "status", status: "thinking" });
  const isScripted = d.model.provider === "scripted" || d.model.model.startsWith("scripted");
  const scoped = toolsForScope(d.tools, s.request.scope);
  const selTools = !isScripted && d.vectorStore
    ? selectToolsForTurn(d.tools, s.request.scope, s.loadedGroups, s.request.text, d.vectorStore, 10)
    : null;
  const tools = selTools ? selTools.tools : toolsForGroups(scoped, s.loadedGroups);
  const msgs = compactMessagesForBudget(s.messages, 6500);
  if (isScripted || !selTools) {
    msgs.push({ role: "system", content: `Loaded tool groups: ${s.loadedGroups.join(", ")}. Other groups: ${Object.keys(TOOL_GROUPS).filter((g) => g !== "core" && !s.loadedGroups.includes(g)).join(", ") || "none"} (load with tools__load_groups).` });
  } else {
    msgs.push({ role: "system", content: `Selected tools (${tools.length}/${scoped.length} via vector RAG, saved ~${selTools.savedSchemaTokensEst} schema tok). Unloaded groups can still be added via tools__load_groups.` });
  }
  let r;
  try {
    r = await d.model.chat(msgs, [...toolSpecs(tools), ...META_TOOL_SPECS], { signal: d.abort.signal });
  } catch (e) {
    if (d.abort.signal.aborted) return { status: "cancelled", stopReason: "stopped by the user" };
    return { status: "failed", stopReason: redact(String(e)) };
  }
  const usage = {
    ...s.usage, modelCalls: s.usage.modelCalls + 1, tokens: s.usage.tokens + r.usage.total_tokens,
    costUsd: s.usage.costUsd + (costUsd(d.model, r.usage) ?? 0), latencyMs: s.usage.latencyMs + r.latencyMs
  };
  d.emit({ kind: "usage", usage: { total_tokens: usage.tokens, model_calls: usage.modelCalls, cost_usd: Math.round(usage.costUsd * 1e5) / 1e5 } });
  const calls = r.message.tool_calls ?? [];
  if (r.message.content && calls.length) d.emit({ kind: "message", role: "assistant", text: String(r.message.content) });
  return {
    messages: [r.message], pending: calls, usage,
    savedSchemaTokens: selTools?.savedSchemaTokensEst ?? s.savedSchemaTokens,
    finalText: calls.length ? s.finalText : String(r.message.content ?? "")
  };
}

// approval & interactive clarification gate for the first pending call
async function gate(s: State, config: any): Promise<Partial<State>> {
  const d = deps(config);
  const call = s.pending[0];
  const toolName = dottedName(call.function.name);
  const tool = d.tools.find((t) => t.name === toolName);
  if (!tool) return { decision: { callId: call.id, approved: true } };   // meta/unknown tools: handled/rejected in execute
  let args: any;
  try { args = tool.schema.parse(JSON.parse(call.function.arguments || "{}")); } catch { return { decision: { callId: call.id, approved: true } }; }

  if (tool.name === "assistant.ask_user") {
    d.emit({ kind: "status", status: "waiting_input" });
    const qAns = interrupt({
      type: "question",
      id: call.id,
      question: String(args.question ?? ""),
      options: Array.isArray(args.options) ? args.options.map(String) : [],
      context: String(args.context ?? ""),
    }) as { answer?: string };
    return {
      questionAnswer: { callId: call.id, answer: String(qAns?.answer ?? "").trim() },
      decision: { callId: call.id, approved: true },
    };
  }

  if (d.trustedTools?.has(tool.name)) {
    return { decision: { callId: call.id, approved: true } };
  }

  let reason = tool.needsApproval ? await tool.needsApproval(args, d.ctx) : null;
  if (!reason && (tool.risk === "destructive")) reason = `${tool.name} is destructive`;
  if (!reason) return { decision: { callId: call.id, approved: true } };
  const details = buildApprovalSuggestions(tool.name, args, reason);
  d.emit({ kind: "status", status: "waiting_approval" });
  // interrupt() suspends the graph (state checkpointed); the panel's Approve/Trust/Deny/Suggestion resumes it with Command({resume})
  const answer = interrupt({
    type: "approval",
    id: call.id,
    tool: tool.name,
    args,
    reason,
    risk: details.risk,
    impact: details.impact,
    suggestions: details.suggestions,
  }) as { approved?: boolean; remember?: boolean; suggestion?: string };
  if (answer?.approved && answer?.remember && d.trustedTools) {
    d.trustedTools.add(tool.name);
  }
  return {
    decision: {
      callId: call.id,
      approved: !!answer?.approved,
      remember: !!answer?.remember,
      suggestion: answer?.suggestion,
    }
  };
}

async function execute(s: State, config: any): Promise<Partial<State>> {
  const d = deps(config);
  const [call, ...rest] = s.pending;
  const name = dottedName(call.function.name);
  const tool = d.tools.find((t) => t.name === name);
  const t0 = Date.now();
  let res: ToolResult;
  let args: any = {};
  const respond = (r: ToolResult, approved?: boolean): Partial<State> => {
    const entry: ToolLogEntry = { name, args, ok: r.ok, summary: r.summary, path: r.evidence?.path, ms: Date.now() - t0, code: r.error?.code, approved, evidence: r.evidence, artifacts: r.artifacts };
    d.emit({ kind: "action", tool: name, ok: r.ok, text: `${name}: ${r.summary}`, path: r.evidence?.path, image: r.artifacts?.find((f) => f.endsWith(".png")) });
    for (const a of r.artifacts ?? []) if (a.endsWith(".png")) d.emit({ kind: "result", path: a });
    const content = JSON.stringify({ ok: r.ok, summary: r.summary, error: r.error, data: r.data, path: r.evidence?.path, artifacts: r.artifacts }).slice(0, 6000);
    return {
      pending: rest, decision: null, toolLog: [entry], messages: [{ role: "tool", tool_call_id: call.id, content: redact(content) }],
      usage: { ...s.usage, toolCalls: s.usage.toolCalls + 1 }
    };
  };
  if (name === "tools.list_groups") {
    const all = toolsForScope(d.tools, s.request.scope);
    const data = Object.fromEntries(Object.entries(TOOL_GROUPS).map(([g, desc]) => [g, {
      description: desc, loaded: g === "core" || s.loadedGroups.includes(g),
      tools: all.filter((t) => groupOf(t.name) === g).map((t) => t.name)
    }]));
    return respond({ ok: true, summary: "tool groups listed", data, evidence: { path: "read", calls: [] } });
  }
  if (name === "tools.load_groups") {
    let groups: string[] = [];
    try { groups = (JSON.parse(call.function.arguments || "{}").groups ?? []).filter((g: string) => g in TOOL_GROUPS); } catch { /* invalid */ }
    if (!groups.length) return respond({ ok: false, summary: "no valid group", error: { code: "INVALID_ARGUMENTS", message: `groups must be from ${Object.keys(TOOL_GROUPS).join(", ")}` } });
    const r = respond({ ok: true, summary: `loaded ${groups.join(", ")}`, evidence: { path: "read", calls: [] } });
    return { ...r, loadedGroups: groups };
  }
  if (!tool) return respond({ ok: false, summary: `unknown tool ${name}`, error: { code: "UNKNOWN_TOOL", message: `no tool ${name}`, recovery: "use tools__list_groups to see the real tool names" } });
  if (!s.loadedGroups.includes(groupOf(tool.name)) && groupOf(tool.name) !== "core")
    return respond({ ok: false, summary: `${name} is in group '${groupOf(tool.name)}', not loaded`, error: { code: "TOOL_NOT_LOADED", message: `load group ${groupOf(tool.name)} first`, recovery: `call tools__load_groups {"groups":["${groupOf(tool.name)}"]}` } });
  if (!toolsForScope(d.tools, s.request.scope).includes(tool)) return respond({ ok: false, summary: `${name} is outside the request scope`, error: { code: "OUT_OF_SCOPE", message: `scope ${s.request.scope}` } });
  try { args = tool.schema.parse(JSON.parse(call.function.arguments || "{}")); }
  catch (e) { return respond({ ok: false, summary: "invalid arguments", error: { code: "INVALID_ARGUMENTS", message: redact(String(e)).slice(0, 800), recovery: "fix the arguments to match the tool schema" } }); }
  if (s.decision && s.decision.callId === call.id && !s.decision.approved) {
    if (s.decision.suggestion && s.decision.suggestion.trim()) {
      const alt = s.decision.suggestion.trim();
      return respond({
        ok: false,
        summary: `user rejected & chose alternative: ${alt}`,
        error: {
          code: "DENIED_WITH_SUGGESTION",
          message: `User declined ${name} and selected safe alternative: "${alt}"`,
          recovery: `Do not call ${name} again; execute the user's chosen alternative instead: ${alt}`,
        },
      }, false);
    }
    return respond({ ok: false, summary: "the user denied this action", error: { code: "DENIED", message: "approval denied", recovery: "do not retry; tell the user what was skipped" } }, false);
  }
  if (name === "assistant.ask_user") {
    const answer = s.questionAnswer?.callId === call.id ? s.questionAnswer.answer : "";
    const out = respond({
      ok: true,
      summary: answer ? `user replied: ${answer.slice(0, 80)}` : "user submitted empty reply",
      data: { answer },
      evidence: { path: "read", calls: [] },
    }, true);
    return { ...out, questionAnswer: null };
  }
  // loop guard: an identical call that already failed is not executed again
  const sig = name + JSON.stringify(args);
  if (s.toolLog.some((e) => !e.ok && e.name + JSON.stringify(e.args) === sig && e.code !== "TIMEOUT"))
    return respond({ ok: false, summary: "identical call already failed", error: { code: "REPEATED_FAILURE", message: "this exact call failed before", recovery: "inspect the UI/state and choose a different action" } });
  if (s.usage.toolCalls >= d.budget.maxToolCalls) return { pending: [], status: "budget", stopReason: `tool-call budget (${d.budget.maxToolCalls}) reached` };
  d.emit({ kind: "status", status: "acting" });
  d.emit({ kind: "step", tool: name });
  res = await tool.run(args, d.ctx);
  if (d.abort.signal.aborted) return { ...respond(res, true), pending: [], status: "cancelled", stopReason: "stopped by the user" };
  return respond(res, s.decision?.callId === call.id ? s.decision.approved : undefined);
}

// Phase 19 visual feedback: after the model's final answer, capture what the editor renders and ask the image-capable
// model whether each requirement is visibly met. A clear miss (confidence >= 0.6) sends ONE correction round back to the
// planner. The verdict is a model observation, stored apart from the deterministic verification and never overriding it.
// Gated: only editor captures are sent, and only when cloud vision is allowed (FB_CLOUD_VISION=allow) or the vision model
// is local.
const VISUAL_WORDS = /(hair|smile|expression|look|colou?r|blue|red|dark|curly|outfit|blouse|jeans|skirt|shirt|render|portrait|view|pose|realistic|appearance|face|lid)/i;
async function visualCheck(s: State, config: any): Promise<Partial<State>> {
  const d = deps(config);
  if (s.status !== "running" || !d.ctx.vision || !visionAllowed() || !VISUAL_WORDS.test(s.request.text) || s.visualRounds >= 2) return {};
  if (!s.toolLog.some((e) => e.ok && e.path !== "read")) return {};   // nothing was changed: nothing to look at
  try {
    d.emit({ kind: "status", status: "acting" });
    const cap = await d.ctx.studio.capture(`visual_check_${s.visualRounds}`, "viewport");
    d.ctx.studio.resetEvidence();
    const r = await d.ctx.vision.inspect([cap.file],
      `Objective given to the editor: "${s.request.text}". For each concrete visual requirement in the objective, judge from this render ` +
      `whether it is satisfied. Put each requirement as an observation with aspect = the requirement, finding = "SATISFIED: ..." or "NOT SATISFIED: ..." ` +
      `or "NOT VISIBLE: ..." (not judgeable from this view), and a confidence. List rendering defects in issues.`, d.abort.signal);
    const unmet = r.observations.filter((o) => /^NOT SATISFIED/i.test(o.finding) && o.confidence >= 0.6);
    const rec = {
      round: s.visualRounds, file: cap.file, model: `${r.provider}/${r.model}`, latency_ms: r.latencyMs, tokens: r.tokens,
      summary: r.summary, observations: r.observations, issues: r.issues, unmet: unmet.map((o) => o.aspect), note: "model observation, not ground truth"
    };
    d.emit({ kind: "message", role: "action", text: `Visual check: ${unmet.length ? "unmet: " + unmet.map((o) => o.aspect).join("; ") : "requirements look satisfied"}`, image: cap.file, tag: "vision" });
    const usage = { ...s.usage, modelCalls: s.usage.modelCalls + 1, tokens: s.usage.tokens + r.tokens };
    if (unmet.length && s.visualRounds === 0 && !overBudget(s, d.budget)) {
      return {
        visual: [rec], visualRounds: s.visualRounds + 1, usage, messages: [{
          role: "user", content:
            `[visual check by an image model - an observation that can be wrong] After your changes the render shows these requirements as NOT satisfied:\n` +
            unmet.map((o) => `- ${o.aspect}: ${o.finding} (confidence ${o.confidence})`).join("\n") +
            `\nInspect the state; if a requirement is really unmet, fix it with tools; if the observation is wrong (e.g. not visible from this camera), say so. Then answer.`
        }]
      };
    }
    return { visual: [rec], visualRounds: s.visualRounds + 1, usage };
  } catch (e) {
    return { visual: [{ round: s.visualRounds, error: redact(String(e)) }], visualRounds: s.visualRounds + 1 };
  }
}

async function verify(s: State, config: any): Promise<Partial<State>> {
  const d = deps(config);
  let st: any = null;
  try { st = await d.ctx.studio.state(); d.ctx.studio.resetEvidence(); } catch { /* editor gone */ }
  const edits = s.toolLog.filter((e) => e.ok && e.path !== "read");
  const failed = s.toolLog.filter((e) => !e.ok);
  const v = {
    tool_calls: s.toolLog.length, succeeded: s.toolLog.filter((e) => e.ok).length, failed: failed.map((e) => `${e.name}: ${e.code}`),
    edits_confirmed: edits.length, version_before: s.versionStart, version_after: st?.version ?? null,
    state_changed: st ? st.version !== s.versionStart || edits.length > 0 : null,
    paths: [...new Set(s.toolLog.map((e) => e.path).filter(Boolean))],
    claims_without_tools: s.toolLog.length === 0 && /\b(done|changed|applied|set|created)\b/i.test(s.finalText),
    visual_rounds: s.visualRounds, visual_unmet_last: (s.visual[s.visual.length - 1] as any)?.unmet ?? null,
  };
  return { verification: v };
}

async function checkpoint(s: State, config: any): Promise<Partial<State>> {
  const d = deps(config);
  const rec = {
    task: s.taskId, request: s.request, status: s.status === "running" ? "done" : s.status, stop_reason: s.stopReason, plan: s.plan,
    provider: d.model.provider, model: d.model.model, live_model: d.model.live, usage: s.usage, verification: s.verification,
    loaded_groups: s.loadedGroups, visual: s.visual,
    tools: s.toolLog.map((e) => ({ name: e.name, args: e.args, ok: e.ok, code: e.code, path: e.path, ms: e.ms, summary: e.summary, approved: e.approved, calls: (e.evidence as any)?.calls })),
    final: s.finalText, finished: new Date().toISOString()
  };
  const dir = path.join(d.ctx.outDir, "tasks");
  fs.mkdirSync(dir, { recursive: true });
  fs.writeFileSync(path.join(dir, `${s.taskId}.json`), redact(JSON.stringify(rec, null, 1)));
  if (d.vectorStore && rec.status === "done" && s.toolLog.some((e) => e.ok)) {
    const okTools = s.toolLog.filter((e) => e.ok);
    const epSummary = s.finalText || okTools.map((e) => e.summary).join("; ");
    recordEpisode(d.vectorStore, {
      request: s.request.text,
      summary: epSummary,
      toolsUsed: okTools.map((e) => e.name),
      scope: s.request.scope,
    });
  }
  return {};
}

async function report(s: State, config: any): Promise<Partial<State>> {
  const d = deps(config);
  // a task whose every editing call failed is not "done" (the panel/test must not read it as success)
  const edits = s.toolLog.filter((e) => e.path !== "read");
  const allEditsFailed = edits.length > 0 && edits.every((e) => !e.ok);
  const status = s.status === "running" ? (allEditsFailed ? "failed" : "done") : s.status;
  if (allEditsFailed && !s.stopReason) s.stopReason = "every editing action failed";
  let text = s.finalText;
  if (status !== "done") text = `${text ? text + "\n\n" : ""}Stopped: ${s.stopReason}.`;
  if (s.verification.claims_without_tools) text += "\n(Note: no editor tool was called; nothing in the character was changed.)";
  const fails = (s.verification.failed as string[]) ?? [];
  if (fails.length) text += `\nUnsuccessful actions: ${fails.join("; ")}.`;
  d.emit({ kind: "message", role: status === "done" ? "assistant" : "error", text: text || "(no answer)" });
  const followups = buildFollowupSuggestions(s.request.text, s.toolLog.filter((e) => e.ok).map((e) => e.name));
  d.emit({ kind: "suggestions", items: followups });
  d.emit({
    kind: "context",
    mode: s.fastPath ? "Fast" : "Plan",
    saved_schema_tokens: s.savedSchemaTokens,
    rag_docs: s.ragDocsUsed,
    memory_count: d.vectorStore?.count("memory") ?? 0,
  });
  d.emit({ kind: "status", status: "idle", usage: { total_tokens: s.usage.tokens, model_calls: s.usage.modelCalls, cost_usd: Math.round(s.usage.costUsd * 1e5) / 1e5 } });
  return { status, finalText: text };
}

// ---------------------------------------------------------------------------------------------------------- graph
export function buildGraph(checkpointer: BaseCheckpointSaver) {
  return new StateGraph(AgentState)
    .addNode("understand", understand)
    .addNode("inspect_editor", inspect)
    .addNode("make_plan", plan)
    .addNode("act", act)
    .addNode("gate", gate)
    .addNode("execute", execute)
    .addNode("visual_check", visualCheck)
    .addNode("verify", verify)
    .addNode("checkpoint", checkpoint)
    .addNode("report", report)
    .addEdge(START, "understand")
    .addEdge("understand", "inspect_editor")
    .addConditionalEdges("inspect_editor", (s: State) => (s.fastPath ? "act" : "make_plan"), ["act", "make_plan"])
    .addConditionalEdges("make_plan", (s: State) => (s.status === "running" ? "act" : "verify"), ["act", "verify"])
    .addConditionalEdges("act", (s: State) => (s.status !== "running" ? "verify" : s.pending.length ? "gate" : "visual_check"), ["gate", "visual_check", "verify"])
    .addConditionalEdges("visual_check", (s: State) => (s.messages[s.messages.length - 1]?.role === "user" && s.status === "running" ? "act" : "verify"), ["act", "verify"])
    .addEdge("gate", "execute")
    .addConditionalEdges("execute", (s: State) => (s.status !== "running" ? "verify" : s.pending.length ? "gate" : "act"), ["gate", "act", "verify"])
    .addEdge("verify", "checkpoint")
    .addEdge("checkpoint", "report")
    .addEdge("report", END)
    .compile({ checkpointer });
}
