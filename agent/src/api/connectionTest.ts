// Live provider check: an authenticated GET /models plus one minimal tool-calling round (the model must call a probe
// tool with a given argument). Reports tokens and latency. Never prints the key.
import { OpenAICompatibleModel } from "../models/openaiCompatible.js";
import { ChatModel, redact } from "../models/types.js";

export interface ConnectionReport { ok: boolean; provider: string; model: string; models?: string[]; toolCall?: { name: string; args: unknown }; tokens?: number; latencyMs?: number; error?: string }

export async function connectionTest(m: ChatModel): Promise<ConnectionReport> {
  const rep: ConnectionReport = { ok: false, provider: m.provider, model: m.model };
  try {
    if (m instanceof OpenAICompatibleModel) rep.models = await m.listModels();
    const r = await m.chat(
      [{ role: "system", content: "You are a connectivity probe." }, { role: "user", content: "Call the echo tool with word='facebuilder'." }],
      [{ type: "function", function: { name: "echo", description: "Echo a word back.", parameters: { type: "object", properties: { word: { type: "string" } }, required: ["word"] } } }],
      { toolChoice: "required" });
    const c = r.message.tool_calls?.[0];
    rep.tokens = r.usage.total_tokens;
    rep.latencyMs = r.latencyMs;
    if (!c) { rep.error = `model answered without a tool call (finish_reason ${r.finishReason})`; return rep; }
    rep.toolCall = { name: c.function.name, args: JSON.parse(c.function.arguments || "{}") };
    rep.ok = c.function.name === "echo" && (rep.toolCall.args as any).word === "facebuilder";
    if (!rep.ok) rep.error = "unexpected tool call";
  } catch (e) {
    rep.error = redact(String(e));
  }
  return rep;
}
