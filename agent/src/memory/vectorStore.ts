// Local hybrid sparse+dense hashing vector store (zero external deps, deterministic 256-dim embeddings, atomic JSON persistence).
// Used for three namespaced RAG collections:
//   - "tools": semantic top-K tool discovery to avoid sending all ~65 schemas on every LLM turn
//   - "knowledge": curated FaceBuilder domain knowledge cards (hair styles, ZD-ECN motions, garments, expressions)
//   - "memory": persistent episodic task memories & user preferences recalled across runs
import fs from "node:fs";
import path from "node:path";
import type { ToolDef } from "../tools/registry.js";

export type VectorNamespace = "tools" | "knowledge" | "memory";

export interface VectorDoc {
  id: string;
  namespace: VectorNamespace;
  text: string;
  metadata?: Record<string, unknown>;
  vec: number[];
  updatedAt: number;
}

export interface SearchHit {
  doc: VectorDoc;
  score: number;
}

const DIM = 256;

function fnv1a(str: string, seed = 2166136261): number {
  let h = seed >>> 0;
  for (let i = 0; i < str.length; i++) {
    h ^= str.charCodeAt(i);
    h = Math.imul(h, 16777619) >>> 0;
  }
  return h;
}

function stemWord(w: string): string {
  if (w.length > 5 && (w.endsWith("ing") || w.endsWith("ied"))) return w.slice(0, -3);
  if (w.length > 4 && (w.endsWith("es") || w.endsWith("ed") || w.endsWith("ly"))) return w.slice(0, -2);
  if (w.length > 3 && w.endsWith("s") && !w.endsWith("ss")) return w.slice(0, -1);
  return w;
}

export function embedText(text: string): number[] {
  const vec = new Float64Array(DIM);
  const clean = text.toLowerCase().replace(/[^a-z0-9_.\s/-]+/g, " ").trim();
  if (!clean) return Array.from(vec);
  const rawTokens = clean.split(/[\s/_.-]+/).filter((t) => t.length >= 2);
  const tf = new Map<string, number>();
  const addFeat = (feat: string, w: number) => tf.set(feat, (tf.get(feat) ?? 0) + w);

  for (let i = 0; i < rawTokens.length; i++) {
    const tok = stemWord(rawTokens[i]);
    addFeat(`w:${tok}`, 1.4);
    if (rawTokens[i] !== tok) addFeat(`w:${rawTokens[i]}`, 0.9);
    if (i + 1 < rawTokens.length) {
      addFeat(`b:${tok}_${stemWord(rawTokens[i + 1])}`, 1.1);
    }
    if (tok.length >= 4) {
      for (let k = 0; k <= tok.length - 3; k++) {
        addFeat(`c:${tok.slice(k, k + 3)}`, 0.35);
      }
    }
  }

  for (const [feat, count] of tf) {
    const weight = (1 + Math.log(count)) * (feat.startsWith("c:") ? 0.5 : 1.0);
    const h1 = fnv1a(feat, 2166136261);
    const h2 = fnv1a(feat, 2166136261 ^ 0x9e3779b9);
    const sign = (h2 & 1) === 0 ? 1 : -1;
    vec[h1 % DIM] += sign * weight;
    vec[(h2 >>> 1) % DIM] += ((h1 & 1) === 0 ? 1 : -1) * weight * 0.5;
  }

  let norm = 0;
  for (let i = 0; i < DIM; i++) norm += vec[i] * vec[i];
  const inv = norm > 1e-12 ? 1 / Math.sqrt(norm) : 0;
  const out = new Array<number>(DIM);
  for (let i = 0; i < DIM; i++) out[i] = Math.round(vec[i] * inv * 1e5) / 1e5;
  return out;
}

export function cosineSim(a: number[], b: number[]): number {
  let s = 0;
  const n = Math.min(a.length, b.length);
  for (let i = 0; i < n; i++) s += a[i] * b[i];
  return s;
}

export class LocalVectorStore {
  private docs = new Map<string, VectorDoc>();

  constructor(public readonly filePath?: string) {
    if (filePath && fs.existsSync(filePath)) {
      try {
        const raw = JSON.parse(fs.readFileSync(filePath, "utf8"));
        if (Array.isArray(raw?.docs)) {
          for (const d of raw.docs) {
            if (d?.id && d?.namespace && Array.isArray(d?.vec)) {
              this.docs.set(`${d.namespace}:${d.id}`, d as VectorDoc);
            }
          }
        }
      } catch {
        // Corrupt file left ignored; will overwrite cleanly on next save
      }
    }
  }

  upsert(entry: { id: string; namespace: VectorNamespace; text: string; metadata?: Record<string, unknown>; updatedAt?: number }): VectorDoc {
    const doc: VectorDoc = {
      id: entry.id,
      namespace: entry.namespace,
      text: entry.text,
      metadata: entry.metadata,
      vec: embedText(entry.text),
      updatedAt: entry.updatedAt ?? Date.now(),
    };
    this.docs.set(`${doc.namespace}:${doc.id}`, doc);
    return doc;
  }

  upsertMany(entries: { id: string; namespace: VectorNamespace; text: string; metadata?: Record<string, unknown> }[]): void {
    for (const e of entries) this.upsert(e);
  }

  remove(namespace: VectorNamespace, id: string): boolean {
    return this.docs.delete(`${namespace}:${id}`);
  }

  clearNamespace(namespace: VectorNamespace): void {
    for (const [k, v] of this.docs) {
      if (v.namespace === namespace) this.docs.delete(k);
    }
  }

  count(namespace?: VectorNamespace): number {
    if (!namespace) return this.docs.size;
    let n = 0;
    for (const v of this.docs.values()) if (v.namespace === namespace) n++;
    return n;
  }

  list(namespace: VectorNamespace, limit = 50): VectorDoc[] {
    const out: VectorDoc[] = [];
    for (const v of this.docs.values()) if (v.namespace === namespace) out.push(v);
    out.sort((a, b) => b.updatedAt - a.updatedAt);
    return out.slice(0, limit);
  }

  search(namespace: VectorNamespace, query: string, topK = 5, minScore = 0.12): SearchHit[] {
    const qv = embedText(query);
    const hits: SearchHit[] = [];
    for (const doc of this.docs.values()) {
      if (doc.namespace !== namespace) continue;
      const score = cosineSim(qv, doc.vec);
      if (score >= minScore) hits.push({ doc, score });
    }
    hits.sort((a, b) => b.score - a.score);
    return hits.slice(0, topK);
  }

  save(persistNamespaces: VectorNamespace[] = ["memory"]): void {
    if (!this.filePath) return;
    const keep = new Set(persistNamespaces);
    const docs = [...this.docs.values()].filter((d) => keep.has(d.namespace));
    fs.mkdirSync(path.dirname(this.filePath), { recursive: true });
    const tmp = `${this.filePath}.tmp`;
    fs.writeFileSync(tmp, JSON.stringify({ version: 1, docs }, null, 1));
    fs.renameSync(tmp, this.filePath);
  }
}

const DOMAIN_KNOWLEDGE: { id: string; text: string; tags: string }[] = [
  {
    id: "hair_styles",
    tags: "hair",
    text: "Hairstyles: Natural Afro, Tapered Pixie, French Bob, Wavy Lob, Half-Up Waves, Layered Long, Long Curls, Low Ponytail, Twin Tails, Classic Chignon, French Braid, High Ponytail, Twin Braids. Pigment: Darkness (Eumelanin) 0.2..12, Warmth/Auburn 0..3, Silver/Gray 0..1.",
  },
  {
    id: "expressions_facs",
    tags: "character",
    text: "Facial expressions: Neutral, Soft Smile, Warm Smile, Broad Grin, Cheeky Smirk, Open Laugh, Joyful Gleam, Surprise, Stern, Thinking. Gaze: yaw -26..26 deg, pitch -16..16 deg. Visemes: AA (ah), EE (ee), IH (ih), OH (oh), OO (oo), FV (f/v), MBP (m/b/p), SH (sh).",
  },
  {
    id: "motions_zdecn",
    tags: "body",
    text: "Motions & State Machine: Presets Locomotion & Dance, MediaPipe Dance Clusters, ZD-ECN Performance, Blank. ZD-ECN actions: Turn 180, Jump, Mandiya Dance, Dance Turn, Dance Freeze, Moonwalk, Pop Hits, Walk (procedural), Walk (CMU mocap), Dance (MediaPipe), Wave. Live adjustments: speed, intensity, arm_energy, spine_lean_deg, head_stabilize, mirror, joint_offsets.",
  },
  {
    id: "garments_clo3d",
    tags: "garment",
    text: "clo3d garments: styles jeans, shorts, boxer_shorts, briefs, boxer_briefs, blouse, setin_tee, revised_skirt, aline_skirt, fitted_tee, pattern. Fabrics: cotton_jersey, denim, woven_blouse, silk_like, cotton_saree, synthetic_saree. Underwear layer 0, trousers and skirts 1, tops 2, an open shirt or jacket 3. A tee tucked into trousers: tuckedIn. A shirt worn open over a tee: blouse with openFront, collarHeight 0.045 and layer 3.",
  },
  {
    id: "body_shapes_poses",
    tags: "body",
    text: "Body presets: SMPL Neutral, Average Female, Average Male, Athletic, Curvy, Heavy, Muscular, Petite, Slim, Tall. Measurements: Height, Weight, Shoulder width, Chest, Waist, Hips, Arm length, Leg length. Poses: T-Pose, A-Pose, Relaxed, Contrapposto, Hands on Hips, Hero, Thinking, Wave, Reach Up, Point, Shrug.",
  },
  {
    id: "lighting_views",
    tags: "render",
    text: "Lighting: Studio Key, Soft Portrait, Beauty Softbox, Neutral Daylight, Golden Hour, Editorial Cool, Dramatic Rim, Side Key, Raking Light (hard, for inspection). Camera views: Full, Upper, Back, Face, 3/4. Quality: Interactive, Balanced, High preview, Still capture.",
  },
];

export function buildToolAndKnowledgeIndex(store: LocalVectorStore, tools: ToolDef[]): void {
  store.clearNamespace("tools");
  store.clearNamespace("knowledge");
  for (const t of tools) {
    const paramText = Object.keys(((t.schema as any)?.shape ?? {}) as Record<string, unknown>).join(" ");
    store.upsert({
      id: t.name,
      namespace: "tools",
      text: `${t.name.replace(/\./g, " ")} ${t.description} ${paramText}`,
      metadata: { name: t.name, risk: t.risk },
    });
  }
  for (const k of DOMAIN_KNOWLEDGE) {
    store.upsert({ id: k.id, namespace: "knowledge", text: k.text, metadata: { tags: k.tags } });
  }
}

export function recordEpisode(
  store: LocalVectorStore,
  ep: { request: string; summary: string; toolsUsed: string[]; scope: string }
): void {
  if (!ep.request.trim() || ep.toolsUsed.length === 0) return;
  const text = `Req(${ep.scope}): ${ep.request.trim().slice(0, 140)} -> Tools: ${[...new Set(ep.toolsUsed)].join(", ")} -> ${ep.summary.trim().slice(0, 140)}`;
  const existing = store.search("memory", text, 1, 0.92);
  if (existing.length > 0) {
    store.upsert({ id: existing[0].doc.id, namespace: "memory", text, metadata: { tools: ep.toolsUsed, scope: ep.scope } });
  } else {
    const cur = store.list("memory", 250);
    if (cur.length >= 200) {
      for (const old of cur.slice(199)) store.remove("memory", old.id);
    }
    store.upsert({
      id: `ep_${Date.now()}_${Math.random().toString(36).slice(2, 6)}`,
      namespace: "memory",
      text,
      metadata: { tools: ep.toolsUsed, scope: ep.scope },
    });
  }
  store.save(["memory"]);
}
