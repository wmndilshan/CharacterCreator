// Deterministic scripted model for tests. It is NOT an AI: each turn is produced by a script function from the
// conversation so far. Every result produced with it is labelled provider "scripted" / live=false, and the test reports
// never count it as a real model run.
import { ChatMessage, ChatModel, ChatResult, ToolCall, ToolSpec } from "./types.js";

export type ScriptTurn = { text?: string; calls?: { name: string; args: Record<string, unknown> }[] };
export type Script = (ctx: { messages: ChatMessage[]; turn: number; lastToolResults: { name: string; content: string }[]; tools: ToolSpec[] }) => ScriptTurn;

export class ScriptedModel implements ChatModel {
  readonly provider = "scripted";
  readonly live = false;
  readonly supportsImages = false;
  turn = 0;
  constructor(public readonly model: string, private script: Script) {}

  async chat(messages: ChatMessage[], tools: ToolSpec[]): Promise<ChatResult> {
    const last: { name: string; content: string }[] = [];
    for (let i = messages.length - 1; i >= 0 && messages[i].role === "tool"; --i) {
      const callId = messages[i].tool_call_id;
      const call = messages.flatMap((m) => m.tool_calls ?? []).find((c) => c.id === callId);
      last.unshift({ name: call?.function.name ?? "?", content: String(messages[i].content) });
    }
    const t = this.script({ messages, turn: this.turn, lastToolResults: last, tools });
    this.turn++;
    const calls: ToolCall[] = (t.calls ?? []).map((c, k) => ({ id: `call_s${this.turn}_${k}`, type: "function", function: { name: c.name, arguments: JSON.stringify(c.args) } }));
    return {
      message: { role: "assistant", content: t.text ?? null, tool_calls: calls.length ? calls : undefined },
      usage: { prompt_tokens: 0, completion_tokens: 0, total_tokens: 0 },
      latencyMs: 0,
      model: this.model,
      finishReason: calls.length ? "tool_calls" : "stop",
    };
  }
}

// helper: a fixed sequence of turns (then a final text)
export function sequence(turns: ScriptTurn[], final = "Done."): Script {
  return ({ turn }) => (turn < turns.length ? turns[turn] : { text: final });
}
