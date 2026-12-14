// Agent daemon for the editor's AI Assistant panel: attaches to the running FaceBuilder (bridge), pulls panel events
// (assistant.poll: user messages, Stop, approvals, model selection, connection test, retry, undo task) and posts plan,
// progress, tool actions, screenshots and answers back (assistant.post). Runs one task at a time; the editor never waits
// on it (all model calls happen here, asynchronously).
import { BridgeClient, connectWithRetry } from "../bridge/client.js";
import { AgentRunner } from "./runner.js";
import { availableModels, createModel, defaultModelId } from "../models/registry.js";
import { ChatModel, redact } from "../models/types.js";
import { connectionTest } from "./connectionTest.js";
import { AgentEvent } from "../graph/agentGraph.js";
import { ScriptedModel } from "../models/scripted.js";
import fs from "node:fs";

const OFFLINE = new ScriptedModel("offline", () => ({ text: "No AI provider is configured (set DEEPSEEK_API_KEY and restart the agent). The editor works fully without it." }));

export async function runDaemon(bridge?: BridgeClient) {
  const b = bridge ?? (await connectWithRetry(Number(process.env.FB_AGENT_CONNECT_MS ?? 120000)));
  const runner = new AgentRunner(b);
  let modelId = defaultModelId();
  let model: ChatModel = OFFLINE;
  const setModel = (id: string | null) => {
    try { model = id ? createModel(id) : OFFLINE; modelId = id; } catch (e) { model = OFFLINE; post({ kind: "message", role: "error", text: redact(String(e)) }); }
  };
  const post = (p: Record<string, unknown>) => b.call("assistant.post", p, { timeoutMs: 5000 }).catch(() => {});
  setModel(modelId);
  // test mode: a scripted planner from a JSON file (turns of {text?, calls?}); shown in the panel as provider "scripted".
  // It is NOT an AI; used only to exercise the panel <-> agent <-> editor loop without credentials.
  if (process.env.FB_AGENT_SCRIPT_FILE) {
    const turns = JSON.parse(fs.readFileSync(process.env.FB_AGENT_SCRIPT_FILE, "utf8"));
    model = new ScriptedModel("scripted-test", ({ turn }) => (turn < turns.length ? turns[turn] : { text: "(script finished)" }));
  }
  const models = availableModels().filter((m) => m.configured).map((m) => m.id);
  const providerLabel = model.live ? model.provider : process.env.FB_AGENT_SCRIPT_FILE ? "scripted" : "none";
  await b.call("assistant.attach", { provider: providerLabel, model: model.live || process.env.FB_AGENT_SCRIPT_FILE ? model.model : "", models,
    status: model.live ? `${model.provider} configured (key from environment)`
      : process.env.FB_AGENT_SCRIPT_FILE ? "Scripted test planner (not an AI)" : "No provider key configured: assistant offline" });

  let busy = false;
  let abort: AbortController | null = null;
  let approvalWaiter = null as { id: string; resolve: (v: { approved: boolean; remember?: boolean; suggestion?: string }) => void } | null;
  let questionWaiter = null as { id: string; resolve: (answer: string) => void } | null;
  let lastRequest = null as { text: string; scope: string; attach: boolean } | null;
  let lastHistoryCursor: number | null = null;
  let plan: string[] = [];
  let actionsDone = 0;
  let planIdx = -1;
  let lastFamily = "";

  const emit = (e: AgentEvent) => {
    switch (e.kind) {
      case "plan": plan = (e.steps as string[]) ?? []; planIdx = -1; lastFamily = ""; post({ kind: "plan", steps: plan }); break;
      case "step": {
        actionsDone++;
        post({ kind: "action_state", text: `Running ${String(e.tool)}`, done: actionsDone });
        const fam = String(e.tool).split(".")[0];
        if (fam !== lastFamily && planIdx < plan.length - 1) {
          if (planIdx >= 0) post({ kind: "step", index: planIdx, status: "done" });
          planIdx++;
          post({ kind: "step", index: planIdx, status: "active" });
        }
        lastFamily = fam;
        break;
      }
      case "action": post({ kind: "message", role: "action", text: e.text, tag: e.path ?? "", image: e.image ?? "" }); break;
      case "message": post({ kind: "message", role: e.role, text: redact(String(e.text)), image: e.image ?? "", tag: e.tag ?? "" }); break;
      case "approval": post({
        kind: "approval", id: e.id, title: e.title, detail: e.detail,
        tool: e.tool ?? "", risk: e.risk ?? "destructive", impact: e.impact ?? "", suggestions: e.suggestions ?? []
      }); break;
      case "question": post({
        kind: "question", id: e.id, question: e.question, options: e.options ?? [], context: e.context ?? ""
      }); break;
      case "suggestions": post({ kind: "suggestions", items: e.items ?? [] }); break;
      case "context": post({
        kind: "context",
        mode: e.mode ?? "Fast",
        retrieved_tools: e.retrieved_tools ?? 0,
        total_tools: e.total_tools ?? 0,
        saved_schema_tokens: e.saved_schema_tokens ?? 0,
        rag_docs: e.rag_docs ?? 0,
        memory_count: e.memory_count ?? 0,
        trusted_tools: runner.trustedTools.size,
      }); break;
      case "result": post({ kind: "result", path: e.path }); break;
      case "status": post({ kind: "status", status: e.status, task_id: e.task_id, model: model.model, usage: e.usage }); break;
      case "usage": post({ kind: "status", status: "thinking", usage: e.usage }); break;
    }
    if (process.env.FB_AGENT_VERBOSE) console.log(redact(JSON.stringify(e)).slice(0, 400));
  };

  post({
    kind: "context",
    mode: "Fast",
    retrieved_tools: 0,
    total_tools: 0,
    saved_schema_tokens: 0,
    rag_docs: 0,
    memory_count: runner.vectorStore.count("memory"),
    trusted_tools: runner.trustedTools.size,
  });

  const startTask = async (text: string, scope: string, attach: boolean) => {
    busy = true;
    abort = new AbortController();
    lastRequest = { text, scope, attach };
    try { lastHistoryCursor = (await b.call("studio.get_state")).state.history.cursor; } catch { lastHistoryCursor = null; }
    actionsDone = 0;
    const t0 = Date.now();
    const snap = async (label: string) => {   // before/after captures for the panel (editor-local files, never sent anywhere)
      try { const c = await b.call("studio.capture_viewport", { name: `task_${label}` }, { timeoutMs: 15000 }); post({ kind: "result", path: c.file, label }); } catch { /* optional */ }
    };
    await snap("before");
    try {
      const st = await runner.run(text, {
        model, scope, attachViewport: attach, abort, emit,
        approve: (req) => new Promise((resolve) => { approvalWaiter = { id: req.id, resolve }; }),
        askUser: (req) => new Promise<string>((resolve) => { questionWaiter = { id: req.id, resolve }; }),
      });
      if (planIdx >= 0) post({ kind: "step", index: planIdx, status: st.status === "done" ? "done" : "failed" });
      await snap("after");
      post({ kind: "task", id: st.taskId, request: text, status: st.status, tokens: st.usage.tokens, cost_usd: st.usage.costUsd,
             seconds: (Date.now() - t0) / 1000, tool_calls: st.toolLog.length, failed_calls: st.toolLog.filter((x) => !x.ok).length });
    } catch (e) {
      post({ kind: "message", role: "error", text: redact(String(e)) });
      post({ kind: "status", status: "idle" });
    } finally {
      busy = false; abort = null; approvalWaiter = null; questionWaiter = null;
    }
  };

  // resume tasks left unfinished by a previous agent process (crash / restart): pending approvals are re-asked
  for (const t of await runner.pendingThreads()) {
    post({ kind: "message", role: "system", text: `Resuming interrupted task ${t.slice(0, 8)}...` });
    busy = true;
    runner.resume(t, {
      model, emit, abort: (abort = new AbortController()),
      approve: (req) => new Promise((resolve) => { approvalWaiter = { id: req.id, resolve }; }),
      askUser: (req) => new Promise<string>((resolve) => { questionWaiter = { id: req.id, resolve }; }),
    })
      .catch((e) => post({ kind: "message", role: "error", text: redact(String(e)) }))
      .finally(() => { busy = false; abort = null; approvalWaiter = null; questionWaiter = null; });
  }

  console.log(`[agent] attached to ${b.socketPath} with ${model.provider}/${model.model}`);
  while (!b.closed) {
    let events: any[] = [];
    try { events = (await b.call("assistant.poll", {}, { timeoutMs: 5000 })).events; } catch { if (b.closed) break; }
    for (const ev of events) {
      if (ev.type === "user_message") {
        if (busy) { post({ kind: "message", role: "system", text: "A task is running; press Stop first." }); continue; }
        void startTask(String(ev.text ?? ""), String(ev.scope ?? "All"), !!ev.attach_viewport);
      } else if (ev.type === "stop") {
        abort?.abort();
        approvalWaiter?.resolve({ approved: false });
        questionWaiter?.resolve("");
      } else if (ev.type === "approval") {
        if (approvalWaiter && approvalWaiter.id === ev.id) {
          approvalWaiter.resolve({
            approved: !!ev.approved,
            remember: !!ev.remember,
            suggestion: typeof ev.suggestion === "string" ? ev.suggestion : undefined,
          });
          approvalWaiter = null;
        }
      } else if (ev.type === "question_reply") {
        if (questionWaiter && questionWaiter.id === ev.id) {
          questionWaiter.resolve(String(ev.answer ?? ""));
          questionWaiter = null;
        }
      } else if (ev.type === "clear_memory") {
        runner.clearMemory();
        post({ kind: "context", memory_count: 0, trusted_tools: runner.trustedTools.size });
        post({ kind: "message", role: "system", text: "Cleared local RAG episodic memory." });
      } else if (ev.type === "reset_trust") {
        runner.resetTrust();
        post({ kind: "context", memory_count: runner.vectorStore.count("memory"), trusted_tools: 0 });
        post({ kind: "message", role: "system", text: "Reset session tool trust." });
      } else if (ev.type === "config" && typeof ev.model === "string") {
        if (busy) { post({ kind: "message", role: "system", text: "Model change applies after the current task." }); continue; }
        if (!availableModels().some((m) => m.id === ev.model && m.configured)) { post({ kind: "message", role: "error", text: `model ${ev.model} is not configured` }); continue; }
        setModel(ev.model);
        post({ kind: "status", status: "idle", model: model.model, provider_status: `${model.provider} / ${model.model}` });
      } else if (ev.type === "test_connection") {
        if (!model.live) { post({ kind: "message", role: "system", text: "No live provider configured (DEEPSEEK_API_KEY)." }); continue; }
        const r = await connectionTest(model);
        post({ kind: "message", role: r.ok ? "system" : "error", text: r.ok ? `Connection OK: ${r.provider}/${r.model}, tool call ${r.toolCall?.name}(${JSON.stringify(r.toolCall?.args)}), ${r.tokens} tokens, ${r.latencyMs} ms` : `Connection failed: ${r.error}` });
      } else if (ev.type === "retry" && lastRequest && !busy) void startTask(lastRequest.text, lastRequest.scope, lastRequest.attach);
      else if (ev.type === "undo_task" && !busy && lastHistoryCursor !== null) {
        // undo through the toolbar Undo button until the undo cursor is back where the last task started
        let n = 0;
        for (; n < 64; ++n) {
          const cur = (await b.call("studio.get_state")).state.history.cursor;
          if (cur <= lastHistoryCursor) break;
          try { await b.call("studio.undo"); } catch { break; }
        }
        post({ kind: "message", role: "system", text: `Undid the last task (${n} undo steps).` });
      } else if (ev.type === "new_conversation") { lastRequest = null; }
    }
    await new Promise((r) => setTimeout(r, 200));
  }
  console.log("[agent] editor closed the bridge; exiting");
}

if (process.argv[1]?.endsWith("daemon.js")) runDaemon().catch((e) => { console.error(redact(String(e))); process.exit(1); });
