// Offline unit & graph integration tests for VectorDB RAG, context/token optimization,
// fast-path routing, interactive ask_user clarifications, session trust, and safe-alternative approval pivots.
import test from "node:test";
import assert from "node:assert/strict";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import { LocalVectorStore, buildToolAndKnowledgeIndex, recordEpisode } from "../src/memory/vectorStore.js";
import {
  buildApprovalSuggestions,
  buildCompactEditorContext,
  buildFollowupSuggestions,
  compactMessagesForBudget,
  needsExplicitPlan,
  selectToolsForTurn,
} from "../src/graph/contextOptimizer.js";
import { ALL_TOOLS } from "../src/tools/catalog.js";
import { AgentRunner } from "../src/api/runner.js";
import type { ChatMessage, ChatModel, ChatResult, ToolSpec } from "../src/models/types.js";

function tmpDir(prefix: string): string {
  return fs.mkdtempSync(path.join(os.tmpdir(), prefix));
}

class MockBridge {
  calls: { method: string; params: unknown }[] = [];
  version = 1;
  closed = false;
  socketPath = "mock://bridge";
  async call(method: string, params: any = {}): Promise<any> {
    this.calls.push({ method, params });
    if (method === "studio.get_state") {
      return {
        state: {
          version: this.version,
          hair: { spec: { name: "French Bob" }, strands: 4200, busy: false },
          garments: { displayed: [{ name: "blouse", instance: "1" }] },
          cloth: [],
          expr: { smile: 0.25, blink: 0 },
          height_cm: 168.0,
          timeline: { duration: 4.0, tracks: ["spine"] },
          camera: { yaw: 18 },
        },
      };
    }
    if (method === "studio.get_selected_object") return { workspace: 2 };
    if (method === "cmd.apply") {
      if (params?.op === "body.motion_graph.state") {
        return {
          enabled: true,
          preset: "ZD-ECN Performance",
          current_node_name: "Mandiya Dance",
          adjustments: { speed: 1.0, intensity: 1.0, arm_energy: 1.0 },
        };
      }
      this.version++;
      return { ok: true, op: params?.op, applied: { "nose.tipProjectionMm": { before: 1.5, after: 0 } } };
    }
    if (method === "studio.capture_viewport") return { file: "/tmp/mock.png" };
    return { ok: true };
  }
}

function makeTurnModel(
  name: string,
  handler: (info: { turn: number; messages: ChatMessage[]; tools: ToolSpec[] }) => ChatResult["message"]
): ChatModel {
  let turn = 0;
  return {
    provider: "test-mock",
    model: name,
    live: false,
    supportsImages: false,
    async chat(messages: ChatMessage[], tools: ToolSpec[]): Promise<ChatResult> {
      const msg = handler({ turn: turn++, messages, tools });
      return {
        message: msg,
        usage: { prompt_tokens: 180, completion_tokens: 40, total_tokens: 220 },
        latencyMs: 12,
        model: name,
        finishReason: msg.tool_calls?.length ? "tool_calls" : "stop",
      };
    },
  };
}

test("LocalVectorStore indexes tools, knowledge, and persists episodic memory", () => {
  const dir = tmpDir("fb_vec_");
  try {
    const file = path.join(dir, "vec.json");
    const store = new LocalVectorStore(file);
    buildToolAndKnowledgeIndex(store, ALL_TOOLS);

    assert.equal(store.count("tools"), ALL_TOOLS.length);
    assert.ok(store.count("knowledge") >= 5);

    const motionHits = store.search("tools", "mandiya dance state machine motion graph speed", 5, 0.05);
    assert.ok(motionHits.some((h) => h.doc.id.startsWith("motion.")), `expected motion.* hit, got ${motionHits.map((h) => h.doc.id)}`);

    const kHits = store.search("knowledge", "moonwalk zdec motion energy", 2, 0.08);
    assert.equal(kHits[0]?.doc.id, "motions_zdecn");

    recordEpisode(store, {
      request: "Play Mandiya Dance",
      summary: "Enabled ZD-ECN Mandiya Dance at 1.1x speed",
      toolsUsed: ["motion.edit_graph", "motion.adjust"],
      scope: "Animation",
    });
    assert.equal(store.count("memory"), 1);

    const reloaded = new LocalVectorStore(file);
    assert.equal(reloaded.count("memory"), 1);
    const recalled = reloaded.search("memory", "mandiya dance", 2, 0.1);
    assert.equal(recalled.length, 1);
  } finally {
    fs.rmSync(dir, { recursive: true, force: true });
  }
});

test("contextOptimizer reduces schema tokens, compacts diffs, and formats approval alternatives", () => {
  assert.equal(needsExplicitPlan("Make a gentle warm smile"), false);
  assert.equal(needsExplicitPlan("Switch to French Bob hair and then put on denim jeans and start Mandiya Dance"), true);

  const dir = tmpDir("fb_opt_");
  try {
    const store = new LocalVectorStore(path.join(dir, "v.json"));
    buildToolAndKnowledgeIndex(store, ALL_TOOLS);
    const sel = selectToolsForTurn(ALL_TOOLS, "All", ["body"], "play Mandiya Dance in motion graph", store, 8);
    assert.ok(sel.savedSchemaTokensEst > 1000, `expected >1000 schema tokens saved, got ${sel.savedSchemaTokensEst}`);
    assert.ok(sel.tools.some((t) => t.name === "assistant.ask_user"), "pinned core ask_user included");
    assert.ok(sel.tools.some((t) => t.name.startsWith("motion.")), "motion tool retrieved");

    const st = {
      version: 1,
      hair: { spec: { name: "French Bob" }, strands: 4200 },
      garments: { displayed: [{ name: "blouse", instance: "1" }] },
      cloth: [],
      expr: { smile: 0.2, blink: 0 },
      height_cm: 168.0,
      timeline: { duration: 4, tracks: ["spine"] },
      camera: { yaw: 18 },
    };
    const mg = { preset: "ZD-ECN Performance", enabled: true, current_node_name: "Mandiya Dance", adjustments: { speed: 1 } };
    const first = buildCompactEditorContext(st, { workspace: 2 }, mg, null);
    assert.ok(first.text.startsWith("[editor] "), first.text);
    const second = buildCompactEditorContext({ ...st, version: 2, expr: { smile: 0.5, blink: 0 } }, { workspace: 2 }, mg, first.snapshot);
    assert.ok(second.text.startsWith("[editor delta]"), second.text);
    assert.ok(second.text.includes("expr=(smile:0.5,blink:0)"), second.text);
    assert.ok(!second.text.includes("French Bob"), "unchanged hair omitted from delta");

    const msgs: ChatMessage[] = Array.from({ length: 14 }, (_, i) =>
      i % 2 === 0
        ? { role: "assistant", content: "x".repeat(400) }
        : { role: "tool", tool_call_id: `t${i}`, content: JSON.stringify({ ok: true, summary: `step ${i}`, data: "y".repeat(600) }) }
    );
    const compacted = compactMessagesForBudget(msgs, 2500);
    assert.ok(JSON.stringify(compacted).length < JSON.stringify(msgs).length);

    const ap = buildApprovalSuggestions("character.reset_morphs", {}, "destructive");
    assert.equal(ap.risk, "destructive");
    assert.ok(ap.suggestions.includes("Reset only nose morphs"));
    const fup = buildFollowupSuggestions("Play Mandiya Dance", ["motion.edit_graph"]);
    assert.equal(fup.length, 3);
  } finally {
    fs.rmSync(dir, { recursive: true, force: true });
  }
});

test("AgentRunner fast-path, ask_user clarification, safe-alternative pivot, and session trust", async () => {
  const dir = tmpDir("fb_run_");
  try {
    const bridge = new MockBridge();
    const runner = new AgentRunner(bridge as any, dir);

    // 1) Fast-path (skips make_plan LLM call -> only 2 model calls: tool call + final text), saves episodic memory & emits follow-ups
    const events1: any[] = [];
    const fastModel = makeTurnModel("fast-test", ({ turn, tools }) => {
      assert.ok(tools.length < ALL_TOOLS.length, `expected pruned tools, got ${tools.length}/${ALL_TOOLS.length}`);
      if (turn === 0) {
        return {
          role: "assistant",
          content: "",
          tool_calls: [{ id: "c1", type: "function", function: { name: "motion__adjust", arguments: JSON.stringify({ speed: 1.25 }) } }],
        };
      }
      return { role: "assistant", content: "Adjusted motion speed to 1.25x." };
    });
    const r1 = await runner.run("Speed up the dance to 1.25x", {
      model: fastModel,
      scope: "Animation",
      approve: async () => true,
      emit: (e) => events1.push(e),
    });
    assert.equal(r1.status, "done");
    assert.equal(r1.usage.modelCalls, 2, "fast-path should skip make_plan and use 2 model calls");
    assert.ok(events1.some((e) => e.kind === "context" && e.mode === "Fast" && Number(e.saved_schema_tokens) > 0));
    assert.ok(events1.some((e) => e.kind === "suggestions" && Array.isArray(e.items) && e.items.length > 0));
    assert.equal(runner.vectorStore.count("memory"), 1);

    // 2) Interactive ask_user interrupt -> answer flows back to model tool result
    const asked: string[] = [];
    let observedAnswer = "";
    const askModel = makeTurnModel("ask-test", ({ turn, messages }) => {
      if (turn === 0) {
        return {
          role: "assistant",
          content: "",
          tool_calls: [{
            id: "q1",
            type: "function",
            function: {
              name: "assistant__ask_user",
              arguments: JSON.stringify({ question: "Which hairstyle length do you want?", options: ["Shoulder length", "Short pixie"] }),
            },
          }],
        };
      }
      const lastTool = [...messages].reverse().find((m) => m.role === "tool");
      observedAnswer = String(lastTool?.content ?? "");
      return { role: "assistant", content: "Understood, using Shoulder length." };
    });
    const r2 = await runner.run("Change hair style", {
      model: askModel,
      scope: "Hair",
      approve: async () => true,
      askUser: async (q) => {
        asked.push(q.question);
        return "Shoulder length";
      },
    });
    assert.equal(r2.status, "done");
    assert.equal(asked.length, 1);
    assert.ok(observedAnswer.includes("Shoulder length"), observedAnswer);

    // 3) Enriched approval -> safe alternative suggestion pivot
    const seenApprovals: any[] = [];
    let pivotError = "";
    const altModel = makeTurnModel("alt-test", ({ turn, messages }) => {
      if (turn === 0) {
        return {
          role: "assistant",
          content: "",
          tool_calls: [{ id: "d1", type: "function", function: { name: "character__reset_morphs", arguments: "{}" } }],
        };
      }
      if (turn === 1) {
        pivotError = String([...messages].reverse().find((m) => m.role === "tool")?.content ?? "");
        return {
          role: "assistant",
          content: "",
          tool_calls: [{
            id: "d2",
            type: "function",
            function: { name: "character__set_morph", arguments: JSON.stringify({ values: { "nose.tipProjectionMm": 0 } }) },
          }],
        };
      }
      return { role: "assistant", content: "Pivoted to nose morphs only." };
    });
    const r3 = await runner.run("Reset everything cleanly", {
      model: altModel,
      scope: "Character",
      approve: async (req) => {
        seenApprovals.push(req);
        return { approved: false, suggestion: req.suggestions?.[0] ?? "Reset only nose morphs" };
      },
    });
    assert.equal(r3.status, "done");
    assert.equal(seenApprovals[0]?.risk, "destructive");
    assert.ok((seenApprovals[0]?.suggestions?.length ?? 0) >= 1);
    assert.ok(pivotError.includes("DENIED_WITH_SUGGESTION"), pivotError);
    assert.ok(pivotError.includes("Reset only nose morphs"), pivotError);

    // 4) Session tool trust -> first reset_morphs asks & remembers, second auto-approves without prompting
    let prompts = 0;
    const trustModel = () => makeTurnModel("trust-test", ({ turn }) => {
      if (turn === 0) {
        return {
          role: "assistant",
          content: "",
          tool_calls: [{ id: `tr_${Math.random()}`, type: "function", function: { name: "character__reset_morphs", arguments: "{}" } }],
        };
      }
      return { role: "assistant", content: "Reset complete." };
    });
    await runner.run("Reset morphs once", {
      model: trustModel(),
      scope: "Character",
      approve: async () => { prompts++; return { approved: true, remember: true }; },
    });
    await runner.run("Reset morphs again", {
      model: trustModel(),
      scope: "Character",
      approve: async () => { prompts++; return { approved: true }; },
    });
    assert.equal(prompts, 1, "second call should use remembered session trust");
    runner.resetTrust();
    assert.equal(runner.trustedTools.size, 0);
  } finally {
    fs.rmSync(dir, { recursive: true, force: true });
  }
});
