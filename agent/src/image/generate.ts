// Optional image-generation provider (OpenAI Images API compatible: POST {base}/images/generations). Images are 2D
// references only. Every image is recorded in a provenance ledger (provider, model, prompt, time, licence note, intended
// use) and carries is_3d_asset=false so no tool or report can present it as editable 3D geometry or a FaceBuilder render.
import fs from "node:fs";
import path from "node:path";
import crypto from "node:crypto";
import { redact } from "../models/types.js";

export interface GeneratedImage { id: string; file: string; provider: string; model: string; prompt: string; created: string; is_3d_asset: false; usage: "reference_only" }

export class ImageProvider {
  #key: string;
  constructor(private base: string, key: string, public model: string) { this.#key = key; }
  toJSON() { return { base: this.base, model: this.model }; }

  async generate(prompt: string, n: number, outDir: string, ledger: string, kind: string, signal?: AbortSignal): Promise<GeneratedImage[]> {
    const res = await fetch(`${this.base.replace(/\/$/, "")}/images/generations`, {
      method: "POST",
      headers: { "Content-Type": "application/json", Authorization: `Bearer ${this.#key}` },
      body: JSON.stringify({ model: this.model, prompt, n: Math.min(4, Math.max(1, n)), size: "1024x1024" }),
      signal,
    });
    const text = await res.text();
    if (!res.ok) throw new Error(redact(`image provider HTTP ${res.status}: ${text.slice(0, 400)}`));
    const j = JSON.parse(text);
    fs.mkdirSync(outDir, { recursive: true });
    const out: GeneratedImage[] = [];
    for (const d of j.data ?? []) {
      const id = crypto.randomUUID();
      const file = path.join(outDir, `${kind}_${id.slice(0, 8)}.png`);
      if (d.b64_json) fs.writeFileSync(file, Buffer.from(d.b64_json, "base64"));
      else if (d.url) fs.writeFileSync(file, Buffer.from(await (await fetch(d.url)).arrayBuffer()));
      else continue;
      const rec: GeneratedImage = { id, file, provider: this.base, model: this.model, prompt, created: new Date().toISOString(), is_3d_asset: false, usage: "reference_only" };
      fs.appendFileSync(ledger, JSON.stringify({ ...rec, kind, licence: "Subject to the image provider's terms; reference use in this project only. Not a FaceBuilder render, not a 3D asset." }) + "\n");
      out.push(rec);
    }
    return out;
  }
}

export function createImageProvider(): ImageProvider | null {
  const key = process.env.IMAGE_API_KEY ?? process.env.OPENAI_API_KEY;
  if (!key) return null;
  return new ImageProvider(process.env.IMAGE_BASE_URL ?? "https://api.openai.com/v1", key, process.env.IMAGE_MODEL ?? "gpt-image-1");
}
