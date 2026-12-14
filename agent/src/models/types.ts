// Chat model abstraction (OpenAI-style messages; DeepSeek and other OpenAI-compatible providers speak it natively).
export interface ToolCall { id: string; type: "function"; function: { name: string; arguments: string } }
export type ContentPart = { type: "text"; text: string } | { type: "image_url"; image_url: { url: string; detail?: string } };
export interface ChatMessage {
  role: "system" | "user" | "assistant" | "tool";
  content: string | ContentPart[] | null;
  tool_calls?: ToolCall[];
  tool_call_id?: string;
  reasoning_content?: string;   // DeepSeek thinking mode: must be sent back on later requests that carry tools
}
export interface ToolSpec { type: "function"; function: { name: string; description: string; parameters: Record<string, unknown> } }
export interface Usage { prompt_tokens: number; completion_tokens: number; total_tokens: number; cache_hit_tokens?: number }
export interface ChatResult { message: ChatMessage; usage: Usage; latencyMs: number; model: string; finishReason: string }

export interface ChatModel {
  readonly provider: string;            // "deepseek" | "openai-compatible" | "scripted"
  readonly model: string;
  readonly live: boolean;               // true when calls go to a real external model
  readonly supportsImages: boolean;
  chat(messages: ChatMessage[], tools: ToolSpec[], opts?: { signal?: AbortSignal; toolChoice?: "auto" | "none" | "required" }): Promise<ChatResult>;
  priceUsdPerMTok?: { input: number; cachedInput: number; output: number };
}

export function costUsd(m: ChatModel, u: Usage): number | null {
  if (!m.priceUsdPerMTok) return null;
  const hit = u.cache_hit_tokens ?? 0;
  return ((u.prompt_tokens - hit) * m.priceUsdPerMTok.input + hit * m.priceUsdPerMTok.cachedInput + u.completion_tokens * m.priceUsdPerMTok.output) / 1e6;
}

const SECRET_PATTERNS = [/sk-[A-Za-z0-9_\-]{12,}/g, /Bearer\s+[A-Za-z0-9_\-.]{12,}/gi];
// Redact anything that looks like a credential before it is logged, posted to the editor or written to a checkpoint.
export function redact(s: string): string {
  let out = s;
  for (const k of ["DEEPSEEK_API_KEY", "OPENAI_API_KEY", "VISION_API_KEY", "IMAGE_API_KEY"]) {
    const v = process.env[k];
    if (v && v.length >= 8) out = out.split(v).join(`<${k}>`);
  }
  for (const re of SECRET_PATTERNS) out = out.replace(re, "<redacted>");
  return out;
}
