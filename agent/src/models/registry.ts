// Provider registry: builds models from environment configuration only (keys never come from the editor, projects or
// model output). DEEPSEEK_API_KEY / DEEPSEEK_BASE_URL / DEEPSEEK_MODEL; OPENAI_COMPAT_API_KEY / _BASE_URL / _MODEL for any
// other OpenAI-compatible endpoint (including a local server); VISION_PROVIDER/VISION_MODEL for screenshots.
import { ChatModel } from "./types.js";
import { OpenAICompatibleModel } from "./openaiCompatible.js";

// Peak-hour list prices per 1M tokens from api-docs.deepseek.com/quick_start/pricing (2026-12-10); off-peak is half.
const DEEPSEEK_PRICES: Record<string, { input: number; cachedInput: number; output: number }> = {
  "deepseek-flash": { input: 0.3, cachedInput: 0.006, output: 1.2 },
  "deepseek-v4-pro": { input: 1.32, cachedInput: 0.044, output: 3.96 },
};
const DEEPSEEK_IMAGE_MODELS = new Set(["deepseek-flash"]);

export interface ProviderInfo { id: string; provider: string; model: string; configured: boolean; supportsImages: boolean }

export function availableModels(): ProviderInfo[] {
  const out: ProviderInfo[] = [];
  const dsKey = !!process.env.DEEPSEEK_API_KEY;
  const dsModels = new Set(["deepseek-flash", "deepseek-v4-pro"]);
  if (process.env.DEEPSEEK_MODEL) dsModels.add(process.env.DEEPSEEK_MODEL);
  for (const m of dsModels) out.push({ id: `deepseek/${m}`, provider: "deepseek", model: m, configured: dsKey, supportsImages: DEEPSEEK_IMAGE_MODELS.has(m) });
  if (process.env.OPENAI_COMPAT_BASE_URL && process.env.OPENAI_COMPAT_MODEL)
    out.push({ id: `openai-compatible/${process.env.OPENAI_COMPAT_MODEL}`, provider: "openai-compatible", model: process.env.OPENAI_COMPAT_MODEL,
               configured: true, supportsImages: process.env.OPENAI_COMPAT_IMAGES === "1" });
  return out;
}

export function defaultModelId(): string | null {
  if (process.env.FB_AGENT_MODEL) return process.env.FB_AGENT_MODEL;
  if (process.env.DEEPSEEK_API_KEY) return `deepseek/${process.env.DEEPSEEK_MODEL ?? "deepseek-flash"}`;
  if (process.env.OPENAI_COMPAT_BASE_URL && process.env.OPENAI_COMPAT_MODEL) return `openai-compatible/${process.env.OPENAI_COMPAT_MODEL}`;
  return null;
}

export function createModel(id: string): ChatModel {
  const [provider, ...rest] = id.split("/");
  const model = rest.join("/");
  if (provider === "deepseek") {
    const key = process.env.DEEPSEEK_API_KEY;
    if (!key) throw new Error("DEEPSEEK_API_KEY is not set");
    const thinking = (process.env.DEEPSEEK_THINKING as "enabled" | "disabled" | undefined) ?? "disabled";
    return new OpenAICompatibleModel({ provider: "deepseek", baseUrl: process.env.DEEPSEEK_BASE_URL ?? "https://api.deepseek.com", apiKey: key, model,
                                       supportsImages: DEEPSEEK_IMAGE_MODELS.has(model), thinking, priceUsdPerMTok: DEEPSEEK_PRICES[model] });
  }
  if (provider === "openai-compatible") {
    const base = process.env.OPENAI_COMPAT_BASE_URL;
    if (!base) throw new Error("OPENAI_COMPAT_BASE_URL is not set");
    return new OpenAICompatibleModel({ provider, baseUrl: base, apiKey: process.env.OPENAI_COMPAT_API_KEY ?? "none", model,
                                       supportsImages: process.env.OPENAI_COMPAT_IMAGES === "1", thinking: "omit" });
  }
  throw new Error(`unknown provider '${provider}'`);
}
