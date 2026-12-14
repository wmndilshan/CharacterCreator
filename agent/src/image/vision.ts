// Vision provider: sends a real editor screenshot (PNG from the bridge) to a model with verified image input and asks for
// structured observations. Configured separately from the planning model (VISION_MODEL, default deepseek/deepseek-flash,
// which DeepSeek lists with input_modalities ["text","image"]). Observations are subjective model output, returned with
// the model's stated confidence; they are never treated as ground truth by the verifier.
import fs from "node:fs";
import { ChatModel } from "../models/types.js";
import { createModel } from "../models/registry.js";

export interface VisionObservation { aspect: string; finding: string; confidence: number; region?: [number, number, number, number] }
export interface VisionResult { provider: string; model: string; summary: string; observations: VisionObservation[]; issues: string[]; uncertainty: string; latencyMs: number; tokens: number }

export class VisionProvider {
  constructor(private m: ChatModel) {}
  get id() { return `${this.m.provider}/${this.m.model}`; }

  async inspect(imagePaths: string[], question: string, signal?: AbortSignal): Promise<VisionResult> {
    const parts: any[] = [{ type: "text", text: `${question}\nAnswer ONLY with JSON: {"summary": str, "observations": [{"aspect": str, "finding": str, "confidence": 0..1, "region": [x0,y0,x1,y1] normalised 0..1 or omitted}], "issues": [str], "uncertainty": str}. Describe what is visible; do not guess hidden details.` }];
    for (const p of imagePaths) parts.push({ type: "image_url", image_url: { url: `data:image/png;base64,${fs.readFileSync(p).toString("base64")}`, detail: "high" } });
    const r = await this.m.chat([{ role: "system", content: "You assess screenshots of a 3D character editor. Be concrete and calibrated." }, { role: "user", content: parts }], [], { signal });
    const text = String(r.message.content ?? "");
    const js = text.slice(text.indexOf("{"), text.lastIndexOf("}") + 1);
    let parsed: any = {};
    try { parsed = JSON.parse(js); } catch { parsed = { summary: text.slice(0, 600), observations: [], issues: [], uncertainty: "response was not valid JSON" }; }
    return { provider: this.m.provider, model: r.model, summary: parsed.summary ?? "", observations: parsed.observations ?? [], issues: parsed.issues ?? [],
             uncertainty: parsed.uncertainty ?? "", latencyMs: r.latencyMs, tokens: r.usage.total_tokens };
  }
}

// Privacy gate (Phase 19): character renders can carry a real subject's likeness. Captures go to a cloud model only when
// FB_CLOUD_VISION=allow; a local OpenAI-compatible vision server (localhost) is always allowed. Source photographs are
// never eligible (the vision tool accepts editor captures only).
export function visionIsLocal(): boolean {
  const id = process.env.VISION_MODEL ?? "";
  return id.startsWith("openai-compatible/") && /^(https?:\/\/)?(localhost|127\.0\.0\.1)/.test(process.env.OPENAI_COMPAT_BASE_URL ?? "");
}
export function visionAllowed(): boolean { return visionIsLocal() || process.env.FB_CLOUD_VISION === "allow"; }

export function createVisionProvider(): VisionProvider | null {
  const id = process.env.VISION_MODEL ?? (process.env.DEEPSEEK_API_KEY ? "deepseek/deepseek-flash" : null);
  if (!id) return null;
  try {
    const m = createModel(id);
    if (!m.supportsImages) return null;   // never send screenshots to a model without verified image input
    return new VisionProvider(m);
  } catch { return null; }
}
