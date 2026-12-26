// Typed tool registry. Each tool: zod-validated arguments, a risk class used by the approval policy, and a handler that
// returns native evidence (bridge calls with their execution path). A tool reports ok only when the editor confirmed it.
import { z } from "zod";
import type { BridgeClient } from "../bridge/client.js";
import type { ToolSpec } from "../models/types.js";
import type { Studio } from "./studio.js";
import type { VisionProvider } from "../image/vision.js";
import type { ImageProvider } from "../image/generate.js";

export type Risk = "read" | "edit" | "destructive" | "export" | "external";
export type ExecPath = "ui_event" | "command" | "read" | "external" | "mixed";

export interface ToolEvidence { path: ExecPath; calls: { method: string; path?: string; target?: string; ms?: number }[]; before?: unknown; after?: unknown }
export interface ToolResult {
  ok: boolean;
  summary: string;
  data?: unknown;
  evidence?: ToolEvidence;
  error?: { code: string; message: string; recovery?: string; candidates?: unknown };
  artifacts?: string[];
}

export interface ToolContext {
  bridge: BridgeClient;
  studio: Studio;
  signal?: AbortSignal;
  outDir: string;
  approvedRoots: string[];
  vision?: VisionProvider | null;
  images?: ImageProvider | null;
  provenanceFile: string;
  state: Record<string, unknown>;   // per-task scratch (e.g. last capture)
}

export interface ToolDef<S extends z.ZodTypeAny = z.ZodTypeAny> {
  name: string;                     // dotted, e.g. "hair.select_style"
  description: string;
  schema: S;
  risk: Risk;
  scopes: string[];                 // panel scopes where the tool is offered (Character/Scene/Hair/Wardrobe/Animation; All = every tool)
  // returns a reason string when this particular call needs the user's explicit approval
  needsApproval?: (args: z.infer<S>, ctx: ToolContext) => Promise<string | null> | string | null;
  run: (args: z.infer<S>, ctx: ToolContext) => Promise<ToolResult>;
}

export function defineTool<S extends z.ZodTypeAny>(t: ToolDef<S>): ToolDef<S> { return t; }

// DeepSeek function names allow [a-zA-Z0-9_-] only: "hair.select_style" <-> "hair__select_style"
export const wireName = (n: string) => n.replace(/\./g, "__");
export const dottedName = (n: string) => n.replace(/__/g, ".");

// Provider-portable JSON Schema: DeepSeek rejected the draft-7 tuple form (`items: [..]`) that zod emits for z.tuple
// (found by the first live run: HTTP 400 "Invalid schema for function 'wardrobe__set_material'"). Tuples become a typed
// array with min/maxItems; $schema/$id/definitions noise is dropped; recursion covers nested objects/arrays/unions.
export function portableSchema(s: unknown): unknown {
  if (Array.isArray(s)) return s.map(portableSchema);
  if (!s || typeof s !== "object") return s;
  const o: Record<string, unknown> = { ...(s as Record<string, unknown>) };
  delete o.$schema; delete o.$id;
  if (Array.isArray(o.items)) {
    const its = o.items as unknown[];
    const same = its.every((x) => JSON.stringify(x) === JSON.stringify(its[0]));
    o.items = same ? its[0] : { anyOf: its };
    o.minItems = o.minItems ?? its.length;
    o.maxItems = o.maxItems ?? its.length;
    delete o.additionalItems;
  }
  for (const k of Object.keys(o)) if (k !== "enum" && k !== "const" && k !== "default") o[k] = portableSchema(o[k]);
  return o;
}

export function toolSpecs(tools: ToolDef[]): ToolSpec[] {
  return tools.map((t) => {
    const js = portableSchema(z.toJSONSchema(t.schema, { target: "draft-7" })) as Record<string, unknown>;
    return { type: "function", function: { name: wireName(t.name), description: `${t.description} [risk: ${t.risk}]`, parameters: js } };
  });
}

export function toolsForScope(all: ToolDef[], scope: string): ToolDef[] {
  if (!scope || scope === "All") return all;
  return all.filter((t) => t.scopes.includes("*") || t.scopes.includes(scope));
}

// ---- context-dependent tool discovery ------------------------------------------------------------------------
// Sending all 58 schemas on every call cost ~8k prompt tokens per call (first live run: 193k tokens over 16 calls). Tools
// are grouped; the model always sees the core group plus the groups routed from the request, and can list/load more with
// the meta-tools tools.list_groups / tools.load_groups (handled by the graph, so they never touch the editor).
export const TOOL_GROUPS: Record<string, string> = {
  core: "editor state and catalog of valid names/ranges, undo/redo, wait, capture, camera view, save",
  character: "head/face morphs, facial expression presets, FACS action units, gaze, live eye motion, eyelashes, teeth and smile style, face markers in millimetres, visemes, face close-up",
  body: "body shape presets and sliders, pose presets, ZD-ECN motion library, generalized Motion Graph state machine, transitions, parameters, upper-body layers, live motion adjustments, joint rotation, IK hand/foot drag, hand and finger poses, feet and toes, nails",
  hair: "hairstyle selection, hair colour/pigment, groom shape (length, curl, hairline), wind",
  groom: "manual XGen-style guide grooming: descriptions (head hair, eyebrows, eyelashes), guide curves (place, auto, sculpt, length, mirror), clump/noise/cut/curl/frizz modifiers, root volume, hairline softness, density mask and region (parting) painting, colour tint, pinned guides, width ramp, start from built-in hairstyles, strand shading (specular, roughness, self-shadow), point budget, per-strand expressions (rand, lerp, noise, smoothstep, root_u/root_v, region_id; checked with groom.expression), total strand count, clumps from guides, generate, save/load",
  garment: "clothing design with the clo3d garment engine: add garments (parametric styles or 2D patterns), style parameters, fabrics (weave, print, dye, per region) and colours, layers, pattern edits, sew/fit/simulate, fit report",
  wardrobe: "procedural accessories (glasses, earrings, belt, necklace, shoes), secondary cloth motion",
  animation: "timeline range, keyframes, interpolation, playback, sampling, NLA clips, motion graph baking",
  render: "camera orbit, lighting presets, render quality, turntable",
  project: "load project, export glTF (licence-gated), validate exports",
  photo: "build the head from the user's own local photos (front + optional profiles), build progress",
  appearance: "photo-measured appearance: skin colour vs the photo and display calibration, facial hair from the photo (coverage, colour, length), hairline / hair silhouette inspection and fitting, region-based hairstyle edits",
  vision: "vision-model inspection of captures, reference-image generation",
};
const CORE = new Set(["studio.catalog", "studio.state", "studio.wait_idle", "studio.undo", "studio.redo", "studio.performance", "render.capture",
  "render.camera_view", "project.save", "character.inspect", "assistant.ask_user"]);

export function groupOf(name: string): string {
  if (CORE.has(name)) return "core";
  const pre = name.split(".")[0];
  if (name.startsWith("face.fit.")) return "photo";   // reconstruction evidence travels with photo.build_character
  if (pre === "skin" || pre === "beard" || pre === "appearance" || name === "hair.inspect_hairline" || name === "hair.fit_silhouette") return "appearance";
  if (pre === "face" || pre === "character") return "character";
  if (pre === "motion") return "body";
  if (pre === "image") return "vision";
  return pre in TOOL_GROUPS ? pre : "core";
}

// keyword router for the first call; the model can load any other group itself
export function routeGroups(text: string): string[] {
  const t = text.toLowerCase();
  const g = new Set<string>();
  const has = (...w: string[]) => w.some((x) => t.includes(x));
  if (has("hair", "curl", "groom", "ponytail", "braid", "bob", "fringe", "hairline")) g.add("hair");
  if (has("groom", "guide", "xgen", "eyelash", "lash", "eyebrow", "brows", "clump", "parting", "strand", "density mask", "modifier", "frizz", "realistic hair", "hair render", "shading", "point budget", "rand(", "groom expression", "strand expression", "randomi", "tint", "streak", "accent colour", "accent color", "per strand", "per-strand")) g.add("groom");
  if (has("smile", "face", "expression", "eyelid", "lid", "brow", "gaze", "look", "jaw", "nose", "lip", "mouth", "eye", "facs", "viseme", "realistic", "character", "lash", "teeth", "tooth", "gum", "laugh", "blink", "cheek", "chin", "marker", "millimet")) g.add("character");
  if (has("body", "shoulder", "waist", "hip", "height", "pose", "hand", "arm", "leg", "walk", "squat", "turn", "head",
    "motion", "dance", "graph", "state", "transition", "blend", "speed", "faster", "slower", "mirror", "energy", "stabilize", "moonwalk", "mandiya", "spin", "jump", "wave", "choreograph", "sequence", "finger", "thumb", "fist", "foot", "feet", "toe", "nail", "knuckle", "tendon", "vein")) g.add("body");
  if (has("blouse", "jeans", "skirt", "shirt", "outfit", "garment", "cloth", "wear", "dress", "fabric", "fit", "trouser", "pants", "tee", "sleeve", "hem", "pattern", "sew", "seam", "denim", "satin", "velvet", "weave", "dye")) g.add("garment");
  if (has("glasses", "earring", "belt", "necklace", "shoe", "accessor", "wind")) g.add("wardrobe");
  if (has("animat", "keyframe", "second", "timeline", "clip", "frame")) { g.add("animation"); g.add("body"); }
  if (has("render", "portrait", "view", "camera", "light", "turntable", "front", "three-quarter", "3/4")) g.add("render");
  if (has("export", "load", "glb", "gltf")) g.add("project");
  if (has("photo", "picture", "selfie", "likeness", "look like me", "from my image", "reconstruct")) g.add("photo");
  if (has("skin tone", "skin colour", "skin color", "complexion", "beard", "stubble", "moustache", "mustache", "facial hair", "hairline", "taper", "fade", "silhouette", "likeness", "resembl")) g.add("appearance");
  if (!g.size) for (const k of Object.keys(TOOL_GROUPS)) if (k !== "vision") g.add(k);
  return [...g];
}

export function toolsForGroups(all: ToolDef[], groups: string[]): ToolDef[] {
  const set = new Set(["core", ...groups]);
  return all.filter((t) => set.has(groupOf(t.name)));
}

export const META_TOOL_SPECS: ToolSpec[] = [
  { type: "function", function: { name: "tools__list_groups", description: "List the tool groups (capability areas) with their tool names, and which are loaded.", parameters: { type: "object", properties: {} } } },
  {
    type: "function", function: {
      name: "tools__load_groups", description: "Load more tool groups so their tools become callable from the next step.",
      parameters: { type: "object", properties: { groups: { type: "array", items: { type: "string", enum: Object.keys(TOOL_GROUPS) } } }, required: ["groups"] }
    }
  },
];
