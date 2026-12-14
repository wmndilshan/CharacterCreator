// DeepSeek / OpenAI-compatible chat completions with tool calling (fetch; no SDK). DeepSeek specifics, from
// api-docs.deepseek.com (read 2026-12-10): base https://api.deepseek.com, models deepseek-flash (text+image, tool calls) and
// deepseek-v4-pro (text, tool calls); thinking mode is the default and, with tools, every earlier assistant
// reasoning_content must be sent back (else HTTP 400); `required`/named tool_choice is rejected in thinking mode. The
// agent therefore disables thinking for tool turns by default (DEEPSEEK_THINKING=enabled turns it on and keeps the
// reasoning_content round trip).
import { ChatMessage, ChatModel, ChatResult, ToolSpec, redact } from "./types.js";

export interface OpenAICompatibleOptions {
  provider: string;
  baseUrl: string;
  apiKey: string;
  model: string;
  supportsImages?: boolean;
  thinking?: "enabled" | "disabled" | "omit";
  priceUsdPerMTok?: { input: number; cachedInput: number; output: number };
  timeoutMs?: number;
  maxTokens?: number;
}

export class OpenAICompatibleModel implements ChatModel {
  readonly live = true;
  readonly provider: string;
  readonly model: string;
  readonly supportsImages: boolean;
  priceUsdPerMTok?: { input: number; cachedInput: number; output: number };
  #key: string;   // private field: never serialized into state, logs or checkpoints

  constructor(private o: OpenAICompatibleOptions) {
    this.provider = o.provider;
    this.model = o.model;
    this.supportsImages = !!o.supportsImages;
    this.priceUsdPerMTok = o.priceUsdPerMTok;
    this.#key = o.apiKey;
  }

  toJSON() { return { provider: this.provider, model: this.model }; }

  async chat(messages: ChatMessage[], tools: ToolSpec[], opts: { signal?: AbortSignal; toolChoice?: "auto" | "none" | "required" } = {}): Promise<ChatResult> {
    const body: Record<string, unknown> = {
      model: this.model,
      messages: messages.map((m) => {
        const o: Record<string, unknown> = { role: m.role, content: m.content };
        if (m.tool_calls?.length) o.tool_calls = m.tool_calls;
        if (m.tool_call_id) o.tool_call_id = m.tool_call_id;
        if (m.reasoning_content && this.o.thinking === "enabled") o.reasoning_content = m.reasoning_content;
        return o;
      }),
      max_tokens: this.o.maxTokens ?? 2048,
    };
    if (tools.length) { body.tools = tools; body.tool_choice = opts.toolChoice ?? "auto"; }
    if (this.o.thinking && this.o.thinking !== "omit") body.thinking = { type: this.o.thinking };
    if (this.o.thinking !== "enabled") body.temperature = 0.2;
    const ctl = new AbortController();
    const timer = setTimeout(() => ctl.abort(), this.o.timeoutMs ?? 90000);
    opts.signal?.addEventListener("abort", () => ctl.abort(), { once: true });
    const t0 = Date.now();
    let res: Response;
    try {
      res = await fetch(`${this.o.baseUrl.replace(/\/$/, "")}/chat/completions`, {
        method: "POST",
        headers: { "Content-Type": "application/json", Authorization: `Bearer ${this.#key}` },
        body: JSON.stringify(body),
        signal: ctl.signal,
      });
    } catch (e) {
      clearTimeout(timer);
      throw new Error(redact(`${this.provider} request failed: ${String(e)}`));
    }
    clearTimeout(timer);
    const text = await res.text();
    if (!res.ok) throw new Error(redact(`${this.provider} HTTP ${res.status}: ${text.slice(0, 600)}`));
    const j = JSON.parse(text);
    const ch = j.choices?.[0];
    const msg = ch?.message ?? {};
    const u = j.usage ?? {};
    return {
      message: { role: "assistant", content: msg.content ?? null, tool_calls: msg.tool_calls, reasoning_content: msg.reasoning_content },
      usage: {
        prompt_tokens: u.prompt_tokens ?? 0, completion_tokens: u.completion_tokens ?? 0, total_tokens: u.total_tokens ?? 0,
        cache_hit_tokens: u.prompt_cache_hit_tokens ?? u.prompt_tokens_details?.cached_tokens ?? 0,
      },
      latencyMs: Date.now() - t0,
      model: j.model ?? this.model,
      finishReason: ch?.finish_reason ?? "unknown",
    };
  }

  // cheap authenticated check: GET /models (lists the models the key can use)
  async listModels(): Promise<string[]> {
    const res = await fetch(`${this.o.baseUrl.replace(/\/$/, "")}/models`, { headers: { Authorization: `Bearer ${this.#key}` } });
    const text = await res.text();
    if (!res.ok) throw new Error(redact(`${this.provider} /models HTTP ${res.status}: ${text.slice(0, 300)}`));
    return (JSON.parse(text).data ?? []).map((m: any) => m.id as string);
  }
}
