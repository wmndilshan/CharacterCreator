// FaceBuilder tool catalogue. Labels come from the live UI inventory of the Phase 18 editor
// (artifacts/bridge_inventory/ui_inventory*.json). Path per tool: UI events wherever the editor has a labelled control;
// explicit editor commands (bridge cmd.*) for per-joint posing, timeline keys and NLA strips (the joint sliders are
// unlabelled duplicates, keys have no per-channel UI widget); read-only inspection otherwise.
import fs from "node:fs";
import path from "node:path";
import { spawnSync } from "node:child_process";
import { z } from "zod";
import { BridgeError } from "../bridge/client.js";
import { defineTool, ToolContext, ToolDef, ToolResult, ExecPath } from "./registry.js";
import { insideRoots, pathExistsNonEmpty, untrusted } from "../policies/safety.js";
import { visionAllowed } from "../image/vision.js";
import { moduleDir, projectPython } from "../platform.js";

// a video job runs inside the editor; poll it (each poll is a short bridge call) until it finishes
async function waitVideoJob(ctx: any, videoSeconds: number): Promise<any> {
  const deadline = Date.now() + Math.min(900_000, 90_000 + videoSeconds * 10_000);
  for (;;) {
    const st = await ctx.studio.call("cmd.apply", { op: "body.motion.track_status", args: {} });
    if (!st.running) {
      if (!st.ok) throw new BridgeError("TRACK_FAILED", st.error || "video tracking failed");
      return st;
    }
    if (Date.now() > deadline) throw new BridgeError("TIMEOUT", `video job still ${st.stage} after ${Math.round(st.seconds)} s; poll later`);
    await new Promise((res) => setTimeout(res, 1000));
  }
}

export const HAIR_STYLES: Record<string, string> = {
  "Natural Afro": "short_afro", "Tapered Pixie": "pixie_short", "French Bob": "bob_bangs", "Wavy Lob": "wavy_shoulder",
  "Half-Up Waves": "half_up_waves", "Layered Long": "long_straight_layered", "Long Curls": "long_curly", "Low Ponytail": "ponytail_low",
  "Twin Tails": "twin_pigtails", "Classic Chignon": "chignon_bun", "French Braid": "french_braid", "High Ponytail": "ponytail_high",
  "Twin Braids": "double_dutch_braids",
};
const HAIR_PARAMS = ["Back Length (cm)", "Side Length (cm)", "Crown Length (cm)", "Tail Length (cm)", "Fringe Length (cm)", "Wave / Curl", "Curl Irregularity",
  "Frizz", "Root Volume", "Body Bulk", "Layering", "Lock Clumping", "Natural Flyaways", "Hairline Height (mm)", "Fringe Width", "Fringe Softness", "Loose Face Strands", "Face Strand Length (cm)", "Part Position", "Stiffness",
  "Tie Elevation (deg)"] as const;
const HAIR_COLOUR = ["Darkness (Eumelanin)", "Warmth / Auburn", "Silver / Gray Blend", "Ombre Tip Lighten", "Specular Sheen", "Strand Variation"] as const;
const EXPRESSIONS = ["Soft Smile", "Warm Smile", "Broad Grin", "Cheeky Smirk", "Open Laugh", "Joyful Gleam", "Neutral"] as const;
const FACS = ["Jaw Drop (AU26)", "Mouth Wide (AU20)", "Smile Left (AU12L)", "Smile Right (AU12R)", "Mouth Frown (AU15)", "Lip Pucker (AU18)", "Lip Funnel (AU22)",
  "Upper Lip Up (AU10)", "Lower Lip Down (AU16)", "Mouth Stretch (AU27)", "Inner Brow Up (AU1)", "Outer Brow Up (AU2)", "Brow Lowerer (AU4)", "Eye Widen (AU5)",
  "Lid Squint (AU7)", "Nose Wrinkle (AU9)", "Cheek Puff (AU34)", "Lip Press (AU24)", "Chin Raise (AU17)", "Upper Lip Sneer", "Closed Smile", "Open Smile", "Lip Purse",
  "Brow Raise (AU1+2)", "Brow Asymmetry", "Blink Both (AU43)", "Blink Left", "Blink Right", "Jaw Open (deg)", "Jaw Shift X", "Jaw Forward Z"] as const;
const VISEMES = ["AA (ah)", "EE (ee)", "IH (ih)", "OH (oh)", "OO (oo)", "FV (f/v)", "MBP (m/b/p)", "SH (sh)"] as const;
const BODY_PRESETS = ["SMPL Neutral", "Average Female", "Average Male", "Athletic", "Curvy", "Heavy", "Muscular", "Petite", "Slim", "Tall"] as const;
const BODY_SHAPE = ["Height", "Weight", "Chest", "Shoulder width", "Waist", "Hips", "Arm length", "Leg length", "Muscle definition"] as const;
const POSES = ["T-Pose", "A-Pose", "Relaxed", "Contrapposto", "Hands on Hips", "Hero", "Thinking", "Reach Up", "Point", "Shrug", "Walking Stride", "Running", "Sitting", "Kneeling"] as const;
const MOTIONS = ["Static pose", "Idle (breathing)", "Walk (procedural)", "Walk (CMU mocap)", "Dance (MediaPipe)", "Run", "Talk gestures", "Look around", "Dance groove", "Squat",
  "Jumping jacks", "Stretch", "Turntable", "Wave", "Turn 180", "Jump", "Mandiya Dance", "Dance Turn", "Dance Freeze", "Moonwalk", "Pop Hits"] as const;
// clothing comes from the in-app clo3d garment engine (garment.* tools); the wardrobe tools keep the
// procedural accessories only.
const ACCESSORIES = ["Glasses", "Hoop earrings", "Stud earrings", "Leather belt", "Necklace", "Shoes"] as const;
const GARMENT_STYLES = ["jeans", "shorts", "boxer_shorts", "briefs", "boxer_briefs", "blouse", "setin_tee", "revised_skirt", "aline_skirt",
  "fitted_tee", "pattern"] as const;
const FABRIC_PRESETS = ["cotton_jersey", "denim", "woven_blouse", "silk_like", "cotton_saree", "synthetic_saree", "cotton_petticoat",
  "zari_border", "school_cotton", "tie_woven"] as const;
const LIGHTS = ["Studio Key", "Soft Portrait", "Beauty Softbox", "Neutral Daylight", "Photo Studio", "Golden Hour", "Editorial Cool", "Dramatic Rim", "Side Key", "Raking Light"] as const;
const QUALITY = ["Interactive", "Balanced", "High preview", "Still capture"] as const;
const VIEWS = ["Full", "Upper", "Back", "Face", "3/4"] as const;

function ok(summary: string, ctx: ToolContext, pathKind: ExecPath, extra: Partial<ToolResult> = {}): ToolResult {
  return { ok: true, summary, evidence: { path: pathKind, calls: ctx.studio.resetEvidence(), ...(extra.evidence ?? {}) }, ...extra };
}
function failFrom(e: unknown, ctx: ToolContext, recovery?: string): ToolResult {
  const calls = ctx.studio.resetEvidence();
  if (e instanceof BridgeError) return { ok: false, summary: e.message, error: { code: e.code, message: e.message, recovery: recovery ?? hint(e.code), candidates: (e.detail as any)?.candidates }, evidence: { path: "mixed", calls } };
  return { ok: false, summary: String(e), error: { code: "TOOL_ERROR", message: String(e), recovery }, evidence: { path: "mixed", calls } };
}
function fail(code: string, message: string, ctx?: ToolContext): ToolResult {
  return { ok: false, summary: message, error: { code, message, recovery: hint(code) }, evidence: { path: "mixed", calls: ctx ? ctx.studio.resetEvidence() : [] } };
}
function hint(code: string): string {
  switch (code) {
    case "UNKNOWN_FIELD": case "UNKNOWN_STYLE": case "UNKNOWN_EXPRESSION": case "UNKNOWN_PRESET": case "UNKNOWN_POSE": case "UNKNOWN_MOTION":
    case "UNKNOWN_ACCESSORY": return "read studio.catalog for the valid names and ranges, then retry with one of them";
    case "UNKNOWN_INSTANCE": case "UNKNOWN_PARAMETER": return "read garment.state / garment.view for the instance ids and parameter names";
    case "UNKNOWN_EDGE": return "use the piece and edge names the error lists (or garment.sew action check)";
    case "NOT_EDITABLE": return "convert the garment first with garment.convert_to_pattern, then sew";
    case "OUT_OF_RANGE": return "use a value inside the documented range (studio.catalog, garment.view)";
    case "TIMEOUT": return "the editor is busy (hair generation?); wait (studio.wait_idle) and retry once";
    default: return "inspect the editor state and choose another way";
  }
}
async function guard<T>(ctx: ToolContext, f: () => Promise<ToolResult>, recovery?: string): Promise<ToolResult> {
  ctx.studio.resetEvidence();
  try { return await f(); } catch (e) { return failFrom(e, ctx, recovery); }
}

// ------------------------------------------------------------------------------------------------ studio (generic)
// every tool calls the editor's internal functions through typed commands (cmd.apply, cmd.set_channel,
// cmd.camera, cmd.timeline, garment.*) and reads state; the agent never clicks, scrolls or drags UI controls.
async function apply(ctx: ToolContext, op: string, args: Record<string, unknown> = {}) {
  return ctx.studio.call("cmd.apply", { op, args });
}
const BEARD_PRESETS = ["Clean shaven", "Light stubble", "Heavy stubble", "Short beard", "Full beard", "Goatee", "Moustache", "Chin strap", "Circle beard", "Mutton chops", "Boxed beard", "Faded beard", "Ducktail", "Long beard"] as const;
const BEARD_FIELDS = ["lengthMm", "density", "moustache", "chin", "cheeks", "sideburns", "neck", "cheekLineMm", "neckLineMm", "jawBandMm", "edgeSoftness",
  "widthScale", "messiness", "curl", "clump", "sideLength", "chinLength", "moustacheLength", "eumelanin", "pheomelanin", "gray", "shadow", "photoCoverage", "photoSkin"] as const;
const FACE_MUSCLES = ["Inner brow", "Outer brow L", "Outer brow R", "Upper lid L", "Upper lid R", "Cheek raiser L", "Cheek raiser R", "Nose", "Upper lip", "Mouth corner L", "Mouth corner R",
  "Lower lip", "Jaw", "Brow squeeze", "Lower lid L", "Lower lid R", "Cheek puff L", "Cheek puff R", "Chin", "Nostril L", "Nostril R", "Eye L", "Eye R", "Neck"] as const;
// the table of app/src/FaceRig.cpp; a sided control without .L / .R moves both sides
const FACE_CONTROLS = ["brow.inner", "brow.outer", "brow.lower", "brow.height", "eye.close", "eye.wide", "eye.squint", "eye.lowerlid", "eye.look.side", "eye.look.up", "eye.turn", "eye.lift",
  "nose.wrinkle", "nose.sneer", "nose.flare", "cheek.raise", "cheek.puff", "cheek.suck", "cheek.fold", "mouth.smile", "mouth.pull", "mouth.frown", "mouth.stretch", "mouth.dimple",
  "mouth.upper", "mouth.lower", "mouth.side", "mouth.updown", "mouth.wide", "mouth.together", "lips.pucker", "lips.purse", "lips.funnel", "lips.toward", "lips.press", "lips.bite",
  "lips.roll.upper", "lips.roll.lower", "lips.thick.upper", "lips.thick.lower", "jaw.open", "jaw.side", "jaw.forward", "jaw.chin", "tongue.out", "tongue.up", "tongue.side",
  "neck.tighten", "neck.swallow", "ear.up", "head.turn", "head.nod", "head.tilt"] as const;
const WRINKLES = ["forehead", "frown", "undereye", "bunny", "crow.L", "crow.R", "fold.L", "fold.R", "cheek", "lip", "marionette", "chin", "neck"] as const;
const FACS_CHANNEL: string[] = [...Array.from({ length: 20 }, (_, i) => `facs.${i}`), "face.smile", "face.openSmile", "face.purse", "face.browRaise",
  "face.browAsym", "face.blink", "face.blinkL", "face.blinkR", "face.jaw", "face.jawShift", "face.jawFwd"];

const studioTools: ToolDef[] = [
  defineTool({
    name: "studio.catalog", risk: "read", scopes: ["*"],
    description: "Everything the editor can apply, with valid names and ranges: hair styles and hair fields, face morphs (sculpt + nose), expressions, visemes, body presets/poses/motions/measurements, accessories, lighting, quality tiers.",
    schema: z.object({ section: z.enum(["all", "hair", "face", "body", "render", "detail"]).default("all").describe("detail: eyelashes, smile, hands, feet, nails and fabric: ids, ranges, presets") }),
    run: (a, ctx) => guard(ctx, async () => {
      const c = await ctx.studio.call("cmd.catalog");
      const pick: Record<string, any> = {
        hair: { hair_styles: c.hair_styles, hair_fields: c.hair_fields }, face: { morphs: c.morphs, expressions: c.expressions, visemes: c.visemes },
        body: c.body, render: { lighting: c.lighting, quality: c.quality }, detail: c.detail
      };
      return ok("catalog read", ctx, "read", { data: a.section === "all" ? { ...pick, ops: c.ops } : pick[a.section] });
    }),
  }),
  defineTool({
    name: "studio.state", risk: "read", scopes: ["*"],
    description: "Read the editor's character state (expression, sculpt, body, hair spec, garments, camera, timeline summary, undo version).",
    schema: z.object({ section: z.enum(["all", "expr", "body", "hair", "camera", "sculpt", "skin", "timeline", "history", "garments"]).default("all") }),
    run: (a, ctx) => guard(ctx, async () => {
      const st = await ctx.studio.state();
      let data: any = st;
      if (a.section === "body") data = { body: { ...st.body, garments: undefined }, height_cm: st.height_cm, cloth: st.cloth };
      else if (a.section === "timeline") data = { tracks: (st.timeline?.tracks ?? []).map((t: any) => ({ id: t.id, keys: t.keys.length })), nla: st.timeline?.nla, time: st.timeline_time };
      else if (a.section !== "all") data = st[a.section];
      else data = { ...st, body: st.body ? { shape: st.body.shape ?? st.body.betas, apparel: st.body.apparel } : undefined, timeline: undefined, ui: undefined };
      return ok("state read", ctx, "read", { data });
    }),
  }),
  defineTool({
    name: "studio.wait_idle", risk: "read", scopes: ["*"],
    description: "Wait until the editor is idle (hair generation finished, no pending work).",
    schema: z.object({ timeout_s: z.number().min(1).max(300).default(90) }),
    run: (a, ctx) => guard(ctx, async () => { const r = await ctx.studio.idle(a.timeout_s * 1000); return ok(`idle after ${Math.round(r.ms)} ms`, ctx, "read"); }),
  }),
  defineTool({
    name: "studio.undo", risk: "edit", scopes: ["*"],
    description: "Undo the last character edit (editor history). Garment design edits have their own garment.undo.",
    schema: z.object({}),
    run: (_a, ctx) => guard(ctx, async () => { const r = await apply(ctx, "history.undo"); return ok(r.changed ? `undone (version ${r.version_before} -> ${r.version_after})` : "nothing to undo", ctx, "command"); }),
  }),
  defineTool({
    name: "studio.redo", risk: "edit", scopes: ["*"],
    description: "Redo the last undone character edit.",
    schema: z.object({}),
    run: (_a, ctx) => guard(ctx, async () => { const r = await apply(ctx, "history.redo"); return ok(r.changed ? `redone (version ${r.version_before} -> ${r.version_after})` : "nothing to redo", ctx, "command"); }),
  }),
  defineTool({
    name: "studio.performance", risk: "read", scopes: ["*"],
    description: "Editor frame-rate statistics (mean FPS, 1% low), draw/sim times, hair and garment status.",
    schema: z.object({}),
    run: (_a, ctx) => guard(ctx, async () => ok("performance read", ctx, "read", { data: await ctx.studio.call("studio.get_performance") })),
  }),
  defineTool({
    name: "assistant.ask_user", risk: "read", scopes: ["*"],
    description: "Ask the user a brief clarification question with 2-4 clickable choices when an important detail (style, colour, outfit, motion) is genuinely missing or ambiguous. Pauses for their answer.",
    schema: z.object({
      question: z.string().min(4).max(300),
      options: z.array(z.string().min(1).max(60)).min(2).max(4),
      context: z.string().max(200).optional(),
      allow_freeform: z.boolean().default(true),
    }),
    run: async (_a, ctx) => ({
      ok: true,
      summary: `user answered: ${String((ctx.state as any).__lastAskAnswer ?? "")}`,
      data: { answer: String((ctx.state as any).__lastAskAnswer ?? "") },
      evidence: { path: "read", calls: [] },
    }),
  }),
];

// ------------------------------------------------------------------------------------------------ character / face
const characterTools: ToolDef[] = [
  defineTool({
    name: "character.inspect", risk: "read", scopes: ["Character", "Scene"],
    description: "Scene hierarchy of the character: head, hair groom, SMPL body skeleton, garments (mode: skin_following/dynamic_pbd), accessories, camera, light.",
    schema: z.object({}),
    run: (_a, ctx) => guard(ctx, async () => {
      const h = await ctx.studio.call("studio.get_scene_hierarchy");
      const ch = h.scene.objects[0];
      for (const k of ch.children) if (k.type === "body") k.skeleton = `${k.skeleton.length} joints`;
      return ok("hierarchy read", ctx, "read", { data: h.scene });
    }),
  }),
  defineTool({
    name: "character.set_morph", risk: "edit", scopes: ["Character"],
    description: "Set head/face morphs by field name (studio.catalog section=face lists names and ranges), e.g. jawWidthMm, chinProjectionMm, cheekboneProminenceMm, eyeSizePct, upperLidFoldMm, upperLipVolume, nose.bridgeHeightMm, nose.tipProjectionMm, ageFactor, genderBlend. Several at once.",
    schema: z.object({ values: z.record(z.string(), z.number()) }),
    run: (a, ctx) => guard(ctx, async () => {
      const r = await apply(ctx, "face.morph", { values: a.values });
      return ok(Object.entries(r.applied).map(([k, v]: any) => `${k}: ${v.before} -> ${v.after}`).join(", "), ctx, "command", { data: r.applied });
    }),
  }),
  defineTool({
    name: "character.reset_morphs", risk: "destructive", scopes: ["Character"],
    description: "Reset every sculpt and nose morph to neutral.",
    schema: z.object({}),
    needsApproval: () => "resets all sculpt morphs of the current character",
    run: (_a, ctx) => guard(ctx, async () => { await apply(ctx, "face.reset_morphs"); return ok("sculpt morphs reset", ctx, "command"); }),
  }),
  defineTool({
    name: "face.set_expression", risk: "edit", scopes: ["Character"],
    description: "Apply a facial expression from the expression library (studio.catalog section=face lists all 36, e.g. Soft Smile, Warm Smile, Broad Grin, Cheeky Smirk, Wistful, Stern, Amazed, Skeptical, Thinking; Neutral resets). intensity 0..1 blends from the current face.",
    schema: z.object({ name: z.string().min(2), intensity: z.number().min(0).max(1).default(1) }),
    run: (a, ctx) => guard(ctx, async () => {
      const before = (await ctx.studio.state()).expr;
      const r = await apply(ctx, "face.expression", { name: a.name, intensity: a.intensity });
      const after = (await ctx.studio.state()).expr;
      return ok(`expression ${r.after} applied`, ctx, "command", { data: { before: summarizeExpr(before), after: summarizeExpr(after) } });
    }),
  }),
  defineTool({
    name: "face.set_beard", risk: "edit", scopes: ["Character", "Hair"],
    description: "Facial hair as real strands rooted in the skin (follows expressions). preset: " + BEARD_PRESETS.join(", ") +
      ". values refine it: lengthMm 0.3..60 (~0.7 light stubble, 2-3 heavy stubble, 5-10 short beard, 20+ full beard), density 0.2..2, " +
      "zone coverage 0..1 (moustache, chin, cheeks, sideburns, neck), cheekLineMm -15..15 and neckLineMm -20..20 move those edges up (+), " +
      "jawBandMm 0..40 (>0 keeps a band along the jaw: chin strap), edgeSoftness 0..1 (0 = razor-sharp line-up), widthScale 0.5..2, messiness 0..1, curl 0..1, " +
      "clump 0..1 (tufts), sideLength 0.1..2 (low = faded sides), chinLength 0.3..3 (high = ducktail), moustacheLength 0.3..3 (up to 1 trimmed to the lip), " +
      "paint draws or shaves hair with a brush (new shapes no preset has), save_style keeps the result under a name, style loads a saved one, " +
      "colour eumelanin 0.5..12 (8-10 dark brown), pheomelanin 0..6 (warmth), gray 0..1 (share of white hairs). enabled false = clean shaven. On a photo head any style also swaps the photographed beard in the skin for shaved skin.",
    schema: z.object({
      preset: z.enum(BEARD_PRESETS).optional(),
      enabled: z.boolean().optional(),
      photo: z.boolean().optional().describe("true: back to the beard the photos show (photo heads only)"),
      values: z.array(z.object({ param: z.enum(BEARD_FIELDS), value: z.number() })).max(24).optional(),
      paint: z.array(z.object({
        mode: z.enum(["grow", "shave", "longer", "shorter", "restore"]),
        az_deg: z.number().min(-110).max(110).describe("0 = front of the face, + = the character's left"),
        up_mm: z.number().min(-90).max(110).describe("height above the mouth"),
        radius_mm: z.number().min(1).max(40).default(8),
        strength: z.number().min(0).max(1).default(1),
        symmetric: z.boolean().default(true),
      })).max(64).optional().describe("brush dabs on top of the style; a line is a row of overlapping dabs"),
      clear_paint: z.boolean().optional(),
      style: z.string().max(40).optional().describe("load one of the user's saved beards"),
      save_style: z.string().max(40).optional().describe("save the resulting beard under this name"),
    }),
    run: (a, ctx) => guard(ctx, async () => {
      const args: Record<string, unknown> = {};
      if (a.photo) args.photo = true;
      if (a.preset) args.preset = a.preset;
      if (a.enabled !== undefined) args.enabled = a.enabled;
      if (a.values?.length) args.values = Object.fromEntries(a.values.map((v) => [v.param, v.value]));
      if (a.paint?.length) args.paint = a.paint;
      if (a.clear_paint) args.clear_paint = true;
      if (a.style) args.style = a.style;
      if (a.save_style) args.save_style = a.save_style;
      const r = await apply(ctx, "face.beard", args);
      const b = (await ctx.studio.state()).beard ?? {};
      const msg = r.enabled ? `beard ${r.preset}: length ${Number(b.lengthMm).toFixed(1)} mm, density ${Number(b.density).toFixed(2)}, grey ${Number(b.gray).toFixed(2)}` : "clean shaven";
      return ok(msg, ctx, "command", { data: { applied: r.applied, beard: b } });
    }),
  }),
  defineTool({
    name: "face.move_muscle", risk: "edit", scopes: ["Character", "Animation"],
    description: "Pull facial muscles as in Edit Facial: up (+ lifts / contracts, - lowers) and side (+ outwards) in units of the muscle's range; reset lets go first. L / R are the character's sides; " +
      "symmetric moves both. Jaw opens with up < 0. Key the result with animation.key_current.",
    schema: z.object({
      moves: z.array(z.object({ muscle: z.enum(FACE_MUSCLES), up: z.number().min(-2).max(2).default(0), side: z.number().min(-2).max(2).default(0), reset: z.boolean().default(false) })).min(1).max(24),
      symmetric: z.boolean().default(true)
    }),
    run: (a, ctx) => guard(ctx, async () => {
      const out = [];
      for (const m of a.moves) out.push(await apply(ctx, "face.muscle", { ...m, symmetric: a.symmetric }));
      return ok(out.map((r: any) => `${r.muscle}: ${r.controls.map((c: any) => `${c.control} ${(+c.value).toFixed(2)}`).join(", ")}`).join("; "), ctx, "command", { data: out });
    }),
  }),
  defineTool({
    name: "face.look_at", risk: "edit", scopes: ["Character", "Animation", "Scene"],
    description: "Keep the eyes on the viewer (each eye aims at the camera, also while the camera or the head turns), or let go: off puts back the gaze from before.",
    schema: z.object({ target: z.enum(["viewer", "off"]) }),
    run: (a, ctx) => guard(ctx, async () => { await apply(ctx, "face.look_at", { target: a.target }); return ok(a.target === "viewer" ? "eyes on the viewer" : "gaze released", ctx, "command"); }),
  }),
  defineTool({
    name: "face.control", risk: "edit", scopes: ["Character", "Animation"],
    description: "The full face rig: set any control of the HD Face Control board to a value, both sides or one (side is the CHARACTER's side). Weights run 0..1 (signed controls -1..1); jaw.open 0..24, " +
      "eye.look.side -24..24, eye.look.up -16..16, head.turn -60..60, head.nod -35..35 and head.tilt -30..30 are degrees; + is the character's left / up. mouth.together keeps the lips closed while the jaw opens. " +
      "Wrinkles 0..1 hold a wrinkle region by hand; wrinkle_auto 0..2 scales the wrinkles the expression makes. reset zeroes the face first. Key the result with animation.key_current.",
    schema: z.object({
      values: z.array(z.object({ control: z.enum(FACE_CONTROLS), side: z.enum(["both", "left", "right"]).default("both"), value: z.number().min(-60).max(60) })).max(40).default([]),
      wrinkles: z.array(z.object({ region: z.enum(WRINKLES), value: z.number().min(0).max(1) })).max(13).optional(),
      wrinkle_auto: z.number().min(0).max(2).optional(),
      reset: z.boolean().default(false)
    }),
    run: (a, ctx) => guard(ctx, async () => {
      if (!a.values.length && !a.wrinkles?.length && a.wrinkle_auto === undefined && !a.reset) throw new BridgeError("INVALID_ARGUMENTS", "give values, wrinkles, wrinkle_auto or reset");
      const values = Object.fromEntries(a.values.map((v) => [v.side === "both" ? v.control : `${v.control}.${v.side === "left" ? "L" : "R"}`, v.value]));
      const r = await apply(ctx, "face.rig", { values, reset: a.reset, ...(a.wrinkles?.length ? { wrinkles: Object.fromEntries(a.wrinkles.map((w) => [w.region, w.value])) } : {}),
        ...(a.wrinkle_auto !== undefined ? { wrinkle_auto: a.wrinkle_auto } : {}) });
      return ok(Object.entries(r.values).map(([k, v]) => `${k}=${(+(v as number)).toFixed(2)}`).join(", ") || (a.reset ? "face reset" : "wrinkles set"), ctx, "command", { data: r });
    }),
  }),
  defineTool({
    name: "face.set_facs", risk: "edit", scopes: ["Character", "Animation"],
    description: "Set facial action units / expression channels (0..1; Jaw Open in degrees). Several at once; asymmetry by setting left/right separately.",
    schema: z.object({ values: z.array(z.object({ au: z.enum(FACS), value: z.number() })).min(1).max(16) }),
    run: (a, ctx) => guard(ctx, async () => {
      const values = a.values.map((v) => ({ id: FACS_CHANNEL[FACS.indexOf(v.au)], value: v.value }));
      const r = await ctx.studio.call("cmd.set_channel", { values });
      return ok(r.applied.map((x: any) => `${x.id}=${(+x.after).toFixed(2)}`).join(", "), ctx, "command", { data: { applied: r.applied } });
    }),
  }),
  defineTool({
    name: "face.set_gaze", risk: "edit", scopes: ["Character", "Animation"],
    description: "Set eye gaze in degrees (yaw -26..26 left/right, pitch -16..16 up/down).",
    schema: z.object({ yaw: z.number().min(-26).max(26).optional(), pitch: z.number().min(-16).max(16).optional() }),
    run: (a, ctx) => guard(ctx, async () => {
      const values = [...(a.yaw !== undefined ? [{ id: "gaze.yaw", value: a.yaw }] : []), ...(a.pitch !== undefined ? [{ id: "gaze.pitch", value: a.pitch }] : [])];
      if (!values.length) throw new BridgeError("INVALID_ARGUMENTS", "yaw or pitch required");
      const r = await ctx.studio.call("cmd.set_channel", { values });
      return ok("gaze set", ctx, "command", { data: r.applied });
    }),
  }),
  defineTool({
    name: "face.set_viseme", risk: "edit", scopes: ["Character", "Animation"],
    description: "Apply a lip-sync viseme with a strength.",
    schema: z.object({ viseme: z.enum(VISEMES), strength: z.number().min(0.1).max(1).default(0.85) }),
    run: (a, ctx) => guard(ctx, async () => {
      await apply(ctx, "face.viseme", { index: VISEMES.indexOf(a.viseme), weight: a.strength });
      return ok(`viseme ${a.viseme} at ${a.strength}`, ctx, "command", { data: summarizeExpr((await ctx.studio.state()).expr) });
    }),
  }),
  defineTool({
    name: "face.capture_closeup", risk: "read", scopes: ["Character"],
    description: "Frame the face camera and capture the viewport (PNG of what the editor renders).",
    schema: z.object({ name: z.string().regex(/^[A-Za-z0-9_-]{1,40}$/).default("face") }),
    run: (a, ctx) => guard(ctx, async () => {
      await ctx.studio.call("cmd.camera", { view: "face" });
      await ctx.studio.idle(30000);
      const c = await ctx.studio.capture(a.name);
      ctx.state.lastCapture = c.file;
      return ok(`captured ${c.file}`, ctx, "command", { artifacts: [c.file], data: c });
    }),
  }),
];

function summarizeExpr(e: any) {
  if (!e) return e;
  const facs = (e.facs ?? []).map((v: number, i: number) => [i, Math.round(v * 1000) / 1000]).filter(([, v]: any) => Math.abs(v) > 1e-3);
  return { smile: e.smile, openSmile: e.openSmile, browRaise: e.browRaise, blink: e.blink, jaw: e.jaw, eyeYaw: e.eyeYaw, eyePitch: e.eyePitch, facs_nonzero: facs };
}

// ------------------------------------------------------------------------------------------------ body / rig
const bodyTools: ToolDef[] = [
  defineTool({
    name: "body.inspect", risk: "read", scopes: ["Character", "Animation"],
    description: "Body shape measurements, pose of the 24 SMPL joints (degrees) and current motion.",
    schema: z.object({}),
    run: (_a, ctx) => guard(ctx, async () => {
      const st = await ctx.studio.state();
      const h = await ctx.studio.call("studio.get_scene_hierarchy");
      const body = h.scene.objects[0].children.find((k: any) => k.type === "body");
      return ok("body read", ctx, "read", {
        data: {
          height_cm: st.height_cm, shape: st.body?.shape ?? st.body?.betas, motion_t: st.motion_t,
          joints: body?.skeleton?.map((j: any) => ({ name: j.name, rot_deg: j.rot_deg.map((x: number) => Math.round(x * 10) / 10) }))
        }
      });
    }),
  }),
  defineTool({
    name: "body.apply_preset", risk: "edit", scopes: ["Character"],
    description: "Apply a body-shape preset.",
    schema: z.object({ preset: z.enum(BODY_PRESETS) }),
    run: (a, ctx) => guard(ctx, async () => {
      const h0 = (await ctx.studio.state()).height_cm;
      await apply(ctx, "body.preset", { name: a.preset });
      return ok(`body preset ${a.preset} (height ${h0?.toFixed?.(1)} -> ${(await ctx.studio.state()).height_cm?.toFixed?.(1)} cm)`, ctx, "command");
    }),
  }),
  defineTool({
    name: "body.set_shape", risk: "edit", scopes: ["Character"],
    description: "Body measurements solved into the SMPL shape: Height (cm), Weight (kg), Shoulder width, Chest, Waist, Hips (girths cm), Arm length, Leg length (cm). Garments refit to the new shape automatically.",
    schema: z.object({ values: z.record(z.enum(["Height", "Weight", "Shoulder width", "Chest", "Waist", "Hips", "Arm length", "Leg length"]), z.number()) }),
    run: (a, ctx) => guard(ctx, async () => {
      const r = await apply(ctx, "body.shape", { values: a.values });
      return ok(Object.entries(r.applied).map(([k, v]: any) => `${k}: ${(+v.before).toFixed(1)} -> ${(+v.after).toFixed(1)} (target ${v.target})`).join("; "), ctx, "command", { data: r.applied });
    }),
  }),
  defineTool({
    name: "body.set_proportions", risk: "edit", scopes: ["Character"],
    description: "Bone lengths and soft tissue of the body in standard deviations of real people (0 average, -3 .. 3): lengths of torso, neck, upper arm, forearm, thigh, shin and foot, width of shoulders and hips, hand size; body_fat (lean .. full), build (flat .. curvy), weight_high (pear .. apple), curves (waist to hip). Use body.set_shape for measurements in cm.",
    schema: z.object({ values: z.record(z.enum(["torso_length", "neck_length", "shoulder_width", "upper_arm_length", "forearm_length", "hand_size", "hip_width", "thigh_length", "shin_length", "foot_length", "body_fat", "build", "weight_high", "curves"]), z.number().min(-3).max(3)) }),
    run: (a, ctx) => guard(ctx, async () => {
      const r = await apply(ctx, "body.proportions", { values: a.values });
      return ok(`${Object.entries(r.applied).map(([k, v]: any) => `${k}: ${(+v.before).toFixed(2)} -> ${(+v.after).toFixed(2)}`).join("; ")} (height ${(+r.height_cm).toFixed(1)} cm)`, ctx, "command", { data: r.applied });
    }),
  }),
  defineTool({
    name: "body.pose_preset", risk: "edit", scopes: ["Character", "Animation"],
    description: "Apply a static pose preset.",
    schema: z.object({ pose: z.enum(POSES) }),
    run: (a, ctx) => guard(ctx, async () => { await apply(ctx, "body.pose", { name: a.pose }); return ok(`pose ${a.pose}`, ctx, "command"); }),
  }),
  defineTool({
    name: "body.play_motion", risk: "edit", scopes: ["Character", "Animation", "Wardrobe"],
    description: "Play a motion from the motion library (studio.catalog section=body lists them); play=false selects it paused.",
    schema: z.object({ motion: z.string().min(2), play: z.boolean().default(true) }),
    run: (a, ctx) => guard(ctx, async () => { await apply(ctx, "body.motion", { name: a.motion, play: a.play }); return ok(`motion ${a.motion}${a.play ? " playing" : ""}`, ctx, "command"); }),
  }),
  defineTool({
    name: "body.pose_joint", risk: "edit", scopes: ["Character", "Animation"],
    description: "Rotate one skeleton joint (degrees, within joint limits). Joint names e.g. Neck, Head, L_Shoulder, R_Elbow, L_Hip, Spine1, Pelvis.",
    schema: z.object({ joint: z.string().min(2), pitch: z.number().optional(), yaw: z.number().optional(), roll: z.number().optional() }),
    run: (a, ctx) => guard(ctx, async () => {
      const ch = (await ctx.studio.call("cmd.list_channels", { group: "Body" })).channels as any[];
      const norm = (s: string) => s.toLowerCase().replace(/[^a-z0-9]/g, "");
      const want = norm(a.joint);
      const cands = ch.filter((c) => norm(c.label.replace(/ (Pitch|Yaw|Roll)$/, "")) === want);
      if (!cands.length) throw new BridgeError("UNKNOWN_JOINT", `no joint '${a.joint}'`, { candidates: [...new Set(ch.map((c) => c.label.replace(/ (Pitch|Yaw|Roll)$/, "")))] });
      const values = [];
      for (const [k, v] of [["Pitch", a.pitch], ["Yaw", a.yaw], ["Roll", a.roll]] as const) {
        if (v === undefined) continue;
        const c = cands.find((x) => x.label.endsWith(k));
        if (c) values.push({ id: c.id, value: Math.max(c.min, Math.min(c.max, v)), clamped: v < c.min || v > c.max, range: [c.min, c.max] });
      }
      const r = await ctx.studio.call("cmd.set_channel", { values: values.map((v) => ({ id: v.id, value: v.value })) });
      return ok(`${a.joint}: ${r.applied.map((x: any) => `${x.id}=${x.after.toFixed(1)}`).join(", ")}${values.some((v) => v.clamped) ? " (clamped to joint limits)" : ""}`, ctx, "command", { data: r.applied });
    }),
  }),
  defineTool({
    name: "body.move_handle", risk: "edit", scopes: ["Character", "Animation"],
    description: "Pull a handle of the body picker by centimetres: hands and feet reach (IK), hips move the whole body while the feet stay planted, chest leans, head turns / nods. " +
      "x: + is the character's LEFT side, up: + up, forward: + to the front. pinned handles keep their place. Key the result with animation.key_current.",
    schema: z.object({
      moves: z.array(z.object({ handle: z.enum(["left_hand", "right_hand", "left_foot", "right_foot", "hips", "chest", "head"]), x: z.number().min(-100).max(100).default(0),
        up: z.number().min(-100).max(100).default(0), forward: z.number().min(-100).max(100).default(0) })).min(1).max(12),
      pinned: z.array(z.enum(["left_hand", "right_hand", "left_foot", "right_foot"])).default(["left_foot", "right_foot"])
    }),
    run: (a, ctx) => guard(ctx, async () => {
      const out = [];
      for (const m of a.moves) out.push(await apply(ctx, "body.grab", { handle: m.handle, delta_cm: [m.x, m.up, m.forward], pinned: a.pinned }));
      return ok(out.map((r: any) => `${r.handle} moved ${r.moved_cm.map((v: number) => v.toFixed(1)).join(", ")} cm`).join("; "), ctx, "command", { data: out });
    }),
  }),
  defineTool({
    name: "body.untangle", risk: "edit", scopes: ["Character", "Animation"],
    description: "Repair a pose whose arms or legs go through the body or each other: hands and feet stay in place, elbows and knees move out and take a natural direction. Returns the largest move in centimetres.",
    schema: z.object({}),
    run: (_a, ctx) => guard(ctx, async () => { const r = await apply(ctx, "body.untangle", {}); return ok(`limbs untangled (moved up to ${r.moved_cm.toFixed(1)} cm)`, ctx, "command", { data: r }); }),
  }),
  defineTool({
    name: "body.reach_ik", risk: "edit", scopes: ["Character", "Animation"],
    description: "Two-bone IK: move a hand or foot to a world-space target (metres, Y up, +Z forward; use body.inspect / studio.state hand_l for reference). Returns the remaining error.",
    schema: z.object({ chain: z.enum(["left_arm", "right_arm", "left_leg", "right_leg"]), target: z.array(z.number()).length(3) }),
    run: (a, ctx) => guard(ctx, async () => {
      const r = await apply(ctx, "body.ik", { chain: a.chain, target: a.target });
      return ok(`${a.chain} reached within ${(r.error_m * 1000).toFixed(0)} mm`, ctx, "command", { data: r });
    }),
  }),
];

// ------------------------------------------------------------------------------------------------ generalized motion graph & live adjustment
const motionTools: ToolDef[] = [
  defineTool({
    name: "motion.inspect_graph", risk: "read", scopes: ["Character", "Animation"],
    description: "Read the generalized Motion Graph state machine: active preset, current/target states, nodes, directed transitions, blackboard parameters, upper-body layer, live motion adjustments, and available clips.",
    schema: z.object({}),
    run: (_a, ctx) => guard(ctx, async () => {
      const r = await apply(ctx, "body.motion_graph.state");
      return ok(`motion graph '${r.preset}' active=${r.current_node_name} (${r.nodes?.length ?? 0} nodes, ${r.edges?.length ?? 0} edges)`, ctx, "read", { data: r });
    }),
  }),
  defineTool({
    name: "motion.edit_graph", risk: "edit", scopes: ["Character", "Animation"],
    description: "Author or drive the generalized Motion Graph state machine (load_preset, enable, goto, add_node, update_node, remove_node, add_edge, update_edge, remove_edge, auto_connect, set_layer, bake).",
    schema: z.object({
      action: z.enum(["load_preset", "enable", "goto", "add_node", "update_node", "remove_node", "add_edge", "update_edge", "remove_edge", "auto_connect", "set_layer", "bake"]),
      preset: z.enum(["Locomotion & Dance", "MediaPipe Dance Clusters", "ZD-ECN Performance", "Blank"]).optional(),
      on: z.boolean().optional(),
      play: z.boolean().optional(),
      auto_explore: z.boolean().optional(),
      node_id: z.number().int().optional(),
      name: z.string().optional(),
      new_name: z.string().optional(),
      jump: z.boolean().optional(),
      kind: z.enum(["clip", "pose", "blend2d"]).optional(),
      clip: z.string().optional(),
      pose: z.string().optional(),
      speed: z.number().min(0.1).max(3).optional(),
      intensity: z.number().min(0).max(2).optional(),
      loop: z.boolean().optional(),
      mirror: z.boolean().optional(),
      bone_mask: z.enum(["FullBody", "UpperBody", "LowerBody", "HeadNeck", "RightArm", "LeftArm"]).optional(),
      pos: z.array(z.number()).length(2).optional(),
      edge_id: z.number().int().optional(),
      from: z.union([z.number().int(), z.string()]).optional(),
      to: z.union([z.number().int(), z.string()]).optional(),
      blend_sec: z.number().min(0.05).max(3).optional(),
      curve: z.enum(["Smoothstep", "Linear", "EaseInOut", "Inertial"]).optional(),
      has_exit_time: z.boolean().optional(),
      exit_time: z.number().min(0.05).max(1).optional(),
      param: z.string().optional(),
      op: z.enum(["None", ">", "<", ">=", "<=", "==", "Trigger"]).optional(),
      value: z.number().optional(),
      weight: z.number().min(0).max(1).optional(),
      seconds: z.number().min(0.5).max(30).optional(),
    }),
    run: (a, ctx) => guard(ctx, async () => {
      let op = "body.motion_graph.enable";
      const args: Record<string, unknown> = {};
      if (a.action === "load_preset") { op = "body.motion_graph.enable"; args.preset = a.preset ?? "Locomotion & Dance"; args.on = true; args.play = a.play ?? true; }
      else if (a.action === "enable") { op = "body.motion_graph.enable"; for (const k of ["on", "play", "auto_explore", "preset"] as const) if ((a as any)[k] !== undefined) args[k] = (a as any)[k]; }
      else if (a.action === "goto") { op = "body.motion_graph.goto"; if (a.node_id !== undefined) args.node = a.node_id; if (a.name !== undefined) args.name = a.name; if (a.jump !== undefined) args.jump = a.jump; }
      else if (a.action === "add_node" || a.action === "update_node") {
        op = a.action === "add_node" ? "body.motion_graph.add_node" : "body.motion_graph.update_node";
        if (a.node_id !== undefined) args.id = a.node_id;
        for (const k of ["name", "new_name", "kind", "clip", "pose", "speed", "intensity", "loop", "mirror", "bone_mask", "pos"] as const) if ((a as any)[k] !== undefined) args[k] = (a as any)[k];
      } else if (a.action === "remove_node") { op = "body.motion_graph.remove_node"; if (a.node_id !== undefined) args.id = a.node_id; if (a.name !== undefined) args.name = a.name; }
      else if (a.action === "add_edge" || a.action === "update_edge") {
        op = a.action === "add_edge" ? "body.motion_graph.add_edge" : "body.motion_graph.update_edge";
        if (a.edge_id !== undefined) args.id = a.edge_id;
        for (const k of ["from", "to", "blend_sec", "curve", "has_exit_time", "exit_time", "param", "op", "value"] as const) if ((a as any)[k] !== undefined) args[k] = (a as any)[k];
      } else if (a.action === "remove_edge") { op = "body.motion_graph.remove_edge"; args.id = a.edge_id; }
      else if (a.action === "auto_connect") { op = "body.motion_graph.auto_connect"; }
      else if (a.action === "set_layer") { op = "body.motion_graph.set_layer"; args.enabled = a.on ?? true; for (const k of ["clip", "bone_mask", "weight", "speed"] as const) if ((a as any)[k] !== undefined) args[k] = (a as any)[k]; }
      else if (a.action === "bake") { op = "body.motion_graph.bake"; if (a.seconds !== undefined) args.seconds = a.seconds; }
      const r = await apply(ctx, op, args);
      return ok(`motion.${a.action} done`, ctx, "command", { data: r });
    }),
  }),
  defineTool({
    name: "motion.set_param", risk: "edit", scopes: ["Character", "Animation"],
    description: "Drive the Motion Graph blackboard: set a float parameter (e.g. speed, energy, turn) or fire a trigger (do_wave, do_dance, do_jump).",
    schema: z.object({ name: z.string().min(1), value: z.number().optional(), trigger: z.boolean().default(false) }),
    run: (a, ctx) => guard(ctx, async () => {
      const r = await apply(ctx, "body.motion_graph.set_param", { name: a.name, ...(a.value !== undefined ? { value: a.value } : {}), trigger: a.trigger });
      return ok(a.trigger ? `triggered ${a.name}` : `${a.name}=${r.value}`, ctx, "command", { data: r });
    }),
  }),
  defineTool({
    name: "motion.adjust", risk: "edit", scopes: ["Character", "Animation"],
    description: "Adjust ANY playing motion live without recreating clips: speed multiplier, intensity, arm_energy, spine_lean_deg (-30..30), head_stabilize (0..1), mirror L/R, face_coupling (eye-lead/blink), additive joint_offsets (degrees [x,y,z] per joint e.g. Head, Neck, L Shoulder, R Shoulder), or reset.",
    schema: z.object({
      speed: z.number().min(0.1).max(3).optional(),
      intensity: z.number().min(0).max(2).optional(),
      arm_energy: z.number().min(0).max(2).optional(),
      spine_lean_deg: z.number().min(-30).max(30).optional(),
      head_stabilize: z.number().min(0).max(1).optional(),
      mirror: z.boolean().optional(),
      face_coupling: z.boolean().optional(),
      joint_offsets: z.record(z.string(), z.array(z.number()).length(3)).optional(),
      reset: z.boolean().optional(),
    }),
    run: (a, ctx) => guard(ctx, async () => {
      const r = await apply(ctx, "body.motion_graph.adjust", a as Record<string, unknown>);
      return ok(`motion adjusted (speed=${r.speed?.toFixed?.(2)}, intensity=${r.intensity?.toFixed?.(2)}, arm_energy=${r.arm_energy?.toFixed?.(2)})`, ctx, "command", { data: r });
    }),
  }),
  defineTool({
    name: "motion.build_sequence", risk: "edit", scopes: ["Character", "Animation"],
    description: "Build and play a multi-phase connected Motion Graph sequence from a choreography/action plan (e.g. Walk -> Mandiya Dance -> Dance Turn -> Pop Hits -> Dance Freeze).",
    schema: z.object({
      phases: z.array(z.object({
        name: z.string().optional(),
        clip: z.string(),
        speed: z.number().min(0.1).max(3).optional(),
        intensity: z.number().min(0).max(2).optional(),
        blend_sec: z.number().min(0.08).max(2).optional(),
        mirror: z.boolean().optional(),
      })).min(1).max(12),
      loop: z.boolean().default(true),
      play: z.boolean().default(true),
    }),
    run: (a, ctx) => guard(ctx, async () => {
      const r = await apply(ctx, "body.motion_graph.build_sequence", a as Record<string, unknown>);
      return ok(`sequence built (${r.nodes} states, ${r.edges} transitions)`, ctx, "command", { data: r });
    }),
  }),
];

// ------------------------------------------------------------------------------------------------ hair
const HAIR_FIELD: Record<string, string> = {
  "Back Length (cm)": "lengthBackCm", "Side Length (cm)": "lengthSideCm", "Crown Length (cm)": "lengthTopCm", "Fringe Length (cm)": "bangsLengthCm",
  "Wave / Curl": "curlPattern", "Curl Irregularity": "curlIrregularity", "Frizz": "frizz", "Root Volume": "rootLift", "Body Bulk": "bulk", "Layering": "layering",
  "Lock Clumping": "clumping", "Natural Flyaways": "flyaways", "Hairline Height (mm)": "hairlineOffsetMm", "Fringe Width": "bangsWidth", "Fringe Softness": "bangsWispy",
  "Loose Face Strands": "faceStrands", "Face Strand Length (cm)": "faceStrandsCm", "Face Strand Thickness": "faceStrandsThick", "Part Position": "partOffset",
  "Darkness (Eumelanin)": "eumelanin", "Warmth / Auburn": "pheomelanin", "Silver / Gray Blend": "gray", "Ombre Tip Lighten": "tipLighten", "Strand Variation": "pigmentVariation",
  "Highlight Amount": "highlightFraction", "Highlight Darkness": "highlightEumelanin", "Highlight Warmth": "highlightPheomelanin",
};
const HAIR_COLOUR_PARAMS = ["Darkness (Eumelanin)", "Warmth / Auburn", "Silver / Gray Blend", "Ombre Tip Lighten", "Strand Variation",
                            "Highlight Amount", "Highlight Darkness", "Highlight Warmth"] as const;
async function hairSet(ctx: ToolContext, values: { param: string; value: number }[]) {
  const v: Record<string, number> = {};
  for (const x of values) { const f = HAIR_FIELD[x.param]; if (!f) throw new BridgeError("UNKNOWN_FIELD", `'${x.param}' is not a hair field`); v[f] = x.value; }
  const r = await apply(ctx, "hair.set", { values: v });
  if (r.regenerating) { await ctx.studio.waitFor("/hair/busy", "eq", false, 150000); }
  return r;
}
const hairTools: ToolDef[] = [
  defineTool({
    name: "hair.list_styles", risk: "read", scopes: ["Hair"],
    description: "Available hairstyles with the active one.",
    schema: z.object({}),
    run: (_a, ctx) => guard(ctx, async () => {
      const st = await ctx.studio.state();
      return ok(`${Object.keys(HAIR_STYLES).length} styles`, ctx, "read", { data: { styles: Object.keys(HAIR_STYLES), active_groom: st.hair?.spec?.name } });
    }),
  }),
  defineTool({
    name: "hair.select_style", risk: "edit", scopes: ["Hair"],
    description: "Select a hairstyle and wait until the groom is generated. Verified by the generated groom id.",
    schema: z.object({ style: z.enum(Object.keys(HAIR_STYLES) as [string, ...string[]]) }),
    run: (a, ctx) => guard(ctx, async () => {
      await apply(ctx, "hair.style", { style: HAIR_STYLES[a.style] });
      await ctx.studio.waitFor("/hair/spec/name", "eq", HAIR_STYLES[a.style], 120000);
      await ctx.studio.waitFor("/hair/busy", "eq", false, 150000);
      const st = await ctx.studio.state();
      return ok(`hair ${a.style} generated (${st.hair.strands} strands, groom ${st.hair.spec.name})`, ctx, "command", { data: { groom: st.hair.spec.name, strands: st.hair.strands } });
    }),
  }),
  defineTool({
    name: "hair.set_bald", risk: "edit", scopes: ["Hair"],
    description: "Show the head bald (hair hidden, the groom kept) or bring the hair back. Use for bald or shaved subjects. " +
      "Verified by the studio state's hair.visible flag.",
    schema: z.object({ bald: z.boolean().default(true) }),
    run: (a, ctx) => guard(ctx, async () => {
      const r = await apply(ctx, "hair.set_bald", { bald: a.bald });
      await ctx.studio.waitFor("/hair/visible", "eq", !a.bald, 5000);
      return ok(a.bald ? "hair hidden (bald)" : "hair shown", ctx, "command", { data: { before: r.before, after: r.after } });
    }),
  }),
  defineTool({
    name: "hair.set_colour", risk: "edit", scopes: ["Hair"],
    description: "Hair pigment: 'Darkness (Eumelanin)' 0.2..12 (higher = darker; ~8-10 dark brown, 12 black), 'Warmth / Auburn' 0..3, " +
      "'Silver / Gray Blend' 0..1, 'Ombre Tip Lighten' 0..0.6, 'Strand Variation' 0..0.5. Highlights: 'Highlight Amount' 0..1 is the fraction " +
      "of strands whose lengths shift to the highlight pigment ('Highlight Darkness' 0.2..12, 'Highlight Warmth' 0..3); the base colour " +
      "then shows only at their roots. For one solid colour set 'Highlight Amount' to 0. The result reports the highlights in effect.",
    schema: z.object({ values: z.array(z.object({ param: z.enum(HAIR_COLOUR_PARAMS), value: z.number() })).min(1).max(8) }),
    run: (a, ctx) => guard(ctx, async () => {
      const r = await hairSet(ctx, a.values);
      const spec = (await ctx.studio.state()).hair?.spec ?? {};
      const hf = Number(spec.highlightFraction ?? 0);
      const note = hf > 0.05
        ? `; note: ${Math.round(hf * 100)}% of strands carry highlight pigment (eumelanin ${Number(spec.highlightEumelanin).toFixed(1)}, ` +
          `pheomelanin ${Number(spec.highlightPheomelanin).toFixed(1)}) along their lengths - set 'Highlight Amount' 0 for a solid colour`
        : "";
      return ok(Object.entries(r.applied).map(([k, v]: any) => `${k}=${v.after}`).join(", ") + note, ctx, "command",
                { data: { applied: r.applied, highlightFraction: hf } });
    }),
  }),
  defineTool({
    name: "hair.set_groom", risk: "edit", scopes: ["Hair"],
    description: "Groom shape (lengths in cm, 'Wave / Curl' 0.5..4.15, 'Frizz' 0..0.6, 'Hairline Height (mm)' -12..12, 'Root Volume', 'Body Bulk', 'Layering', ...). 'Loose Face Strands' 0..1 are thin locks that slipped out of a tie; 'Part Position' -0.8..0.8 (+ is the character's left) needs a side part. Regenerates the groom and waits for it.",
    schema: z.object({ values: z.array(z.object({ param: z.enum(HAIR_PARAMS), value: z.number() })).min(1).max(10) }),
    run: (a, ctx) => guard(ctx, async () => {
      const r = await hairSet(ctx, a.values.filter((v) => HAIR_FIELD[v.param]));
      const st = await ctx.studio.state();
      return ok(Object.entries(r.applied).map(([k, v]: any) => `${k}=${v.after}`).join(", ") + `; groom ${st.hair.spec.name} ${st.hair.strands} strands`, ctx, "command", { data: { applied: r.applied } });
    }),
  }),
  defineTool({
    name: "hair.set_wind", risk: "edit", scopes: ["Hair"],
    description: "Live wind on the hair simulation (speed 0..8 m/s).",
    schema: z.object({ on: z.boolean(), strength: z.number().min(0).max(8).optional() }),
    run: (a, ctx) => guard(ctx, async () => { const r = await apply(ctx, "hair.wind", { on: a.on, speed: a.strength }); return ok(`wind ${r.wind_speed > 0 ? `on ${r.wind_speed} m/s` : "off"}`, ctx, "command"); }),
  }),
  defineTool({
    name: "hair.set_physics", risk: "edit", scopes: ["Hair"],
    description: "How the hair moves with the head and body. preset natural | silky | bouncy | wet | gel sets everything; single values change one thing: " +
      "hold 0..3 (back to the combed shape; gel high), swing 0.2..2.5 (how far and long it moves), weight 0..2.5 (1 as combed, more = heavy or wet), " +
      "bend 0..1.5 (keep curls), together 0..1 (locks move as one), friction 0..0.8 (grip on skin), air 0..6 (air drag). on false = rigid hair. " +
      "wind {speed 0..12 m/s, direction_deg: 90 to the character's left, -90 right, 0 from behind, 180 into the face, gusts 0..1, turbulence 0..1}. " +
      "push [x,y,z] m/s gives the hair one shove to show the motion. Verified by the values read back.",
    schema: z.object({
      on: z.boolean().optional(),
      preset: z.enum(["natural", "silky", "bouncy", "wet", "gel"]).optional(),
      hold: z.number().min(0).max(3).optional(), swing: z.number().min(0.2).max(2.5).optional(),
      weight: z.number().min(0).max(2.5).optional(), bend: z.number().min(0).max(1.5).optional(),
      together: z.number().min(0).max(1).optional(), friction: z.number().min(0).max(0.8).optional(), air: z.number().min(0).max(6).optional(),
      wind: z.object({ speed: z.number().min(0).max(12).optional(), direction_deg: z.number().min(-180).max(180).optional(),
                       gusts: z.number().min(0).max(1).optional(), turbulence: z.number().min(0).max(1).optional() }).optional(),
      push: z.array(z.number().min(-5).max(5)).length(3).optional(),
    }),
    run: (a, ctx) => guard(ctx, async () => {
      const r = await apply(ctx, "hair.physics", a as Record<string, unknown>);
      return ok(`hair physics ${r.after.on ? r.after.preset : "off"}, wind ${r.after.wind.speed} m/s`, ctx, "command", { data: r.after });
    }),
  }),
  defineTool({
    name: "hair.inspect", risk: "read", scopes: ["Hair"],
    description: "Current groom spec, strand count, physics/wind and generation status.",
    schema: z.object({}),
    run: (_a, ctx) => guard(ctx, async () => ok("hair read", ctx, "read", { data: (await ctx.studio.state()).hair })),
  }),
  defineTool({
    name: "hair.new", risk: "edit", scopes: ["Hair"],
    description: "Create a clean scratch hairstyle without picking a canned preset, then regenerate.",
    schema: z.object({
      name: z.string().min(1).max(64).default("scratch_hair"),
      length_cm: z.number().min(2).max(65).optional(),
      curl: z.number().min(0.5).max(4.15).optional(),
      part: z.enum(["none", "center", "side"]).optional(),
      flow: z.enum(["fall", "swept_back", "radial"]).optional(),
      eumelanin: z.number().min(0.1).max(12).optional(),
      pheomelanin: z.number().min(0).max(5).optional(),
    }),
    run: (a, ctx) => guard(ctx, async () => {
      const r = await apply(ctx, "hair.new", a as any);
      await ctx.studio.waitFor("/hair/busy", "eq", false, 150000);
      return ok(`created hair '${a.name}' from scratch`, ctx, "command", { data: r });
    }),
  }),
  defineTool({
    name: "hair.layout", risk: "edit", scopes: ["Hair"],
    description: "Adjust hair part, flow mode, bangs and ear tucking, then regenerate.",
    schema: z.object({
      part: z.enum(["none", "center", "side"]).optional(),
      part_offset: z.number().min(-1).max(1).optional(),
      flow: z.enum(["fall", "swept_back", "radial"]).optional(),
      bangs_length_cm: z.number().min(0).max(20).optional(),
      bangs_width: z.number().min(0).max(1).optional(),
      tuck_behind_ears: z.boolean().optional(),
    }),
    run: (a, ctx) => guard(ctx, async () => {
      const r = await apply(ctx, "hair.layout", a as any);
      await ctx.studio.waitFor("/hair/busy", "eq", false, 150000);
      return ok("hair layout updated", ctx, "command", { data: r });
    }),
  }),
  defineTool({
    name: "hair.ties", risk: "edit", scopes: ["Hair"],
    description: "Set, add, edit or clear hair ties (ponytail, bun, braid, scalp_braid) anchored on head regions (all, top, left, right). edit changes only the given fields of the ties that are there. bun_shape: coiled (wound round) or fan (out of the middle and under the rim).",
    schema: z.object({
      action: z.enum(["set", "add", "edit", "clear"]).default("set"),
      kind: z.enum(["ponytail", "bun", "braid", "scalp_braid"]).optional(),
      region: z.enum(["all", "top", "left", "right"]).optional(),
      azimuth_deg: z.number().min(-180).max(180).optional(),
      elevation_deg: z.number().min(-60).max(80).optional(),
      tail_length_cm: z.number().min(2).max(60).optional(),
      bun_radius_cm: z.number().min(1).max(12).optional(),
      bun_shape: z.enum(["coiled", "fan"]).optional(),
      braid_width_cm: z.number().min(0.5).max(8).optional(),
    }),
    run: (a, ctx) => guard(ctx, async () => {
      const r = await apply(ctx, "hair.ties", a as any);
      await ctx.studio.waitFor("/hair/busy", "eq", false, 150000);
      return ok(`hair ties updated (count=${r.tie_count})`, ctx, "command", { data: r });
    }),
  }),
];

// ------------------------------------------------------------------------------------------------ wardrobe (accessories)
const wardrobeTools: ToolDef[] = [
  defineTool({
    name: "wardrobe.list", risk: "read", scopes: ["Wardrobe"],
    description: "Accessories (procedural: glasses, hoop and stud earrings, belt, necklace, shoes) and the garments currently displayed. Garment design is garment.*.",
    schema: z.object({}),
    run: (_a, ctx) => guard(ctx, async () => {
      const h = await ctx.studio.call("studio.get_scene_hierarchy");
      const ch = h.scene.objects[0].children;
      return ok("wardrobe read", ctx, "read", { data: { garments: ch.find((k: any) => k.type === "garments")?.items, accessories: ch.find((k: any) => k.type === "accessories")?.items } });
    }),
  }),
  defineTool({
    name: "wardrobe.wear", risk: "edit", scopes: ["Wardrobe"],
    description: "Put on (or take off with on=false) a procedural accessory. color (linear r,g,b 0..1) works for glasses and earrings, material (metal or pearl) for earrings. Clothing is designed with garment.add / garment.fit.",
    schema: z.object({ accessory: z.enum(ACCESSORIES), on: z.boolean().default(true), color: z.array(z.number().min(0).max(1)).length(3).optional(), material: z.enum(["metal", "pearl"]).optional() }),
    run: (a, ctx) => guard(ctx, async () => {
      const id: Record<string, string> = { "Glasses": "glasses", "Hoop earrings": "earrings", "Stud earrings": "studs", "Leather belt": "belt", "Necklace": "necklace", "Shoes": "shoes" };
      await apply(ctx, "accessory.wear", { name: id[a.accessory], on: a.on, ...(a.color ? { color: a.color } : {}), ...(a.material ? { material: a.material } : {}) });
      return ok(`${a.accessory} ${a.on ? "worn" : "removed"}`, ctx, "command");
    }),
  }),
  defineTool({
    name: "wardrobe.footwear", risk: "edit", scopes: ["Wardrobe"],
    description: "Put on shoes and socks, with their own colours and sole height, or go barefoot (kind none). colors: upper, toe, laces, sole.",
    schema: z.object({
      kind: z.enum(["none", "flipflop", "slipper", "sandal", "school_shoe", "casual_shoe", "sneaker", "roman", "gladiator", "roman_ankle", "gladiator_calf",
        "loafer", "mary_jane", "stiletto", "block_heel", "wedge", "platform", "ankle_strap_heel"]),
      sock: z.enum(["none", "no_show", "ankle", "crew", "knee_high"]).default("none"),
      heel_mm: z.number().min(15).max(120).optional(), sole_mm: z.number().min(8).max(55).optional(),
      colors: z.partialRecord(z.enum(["upper", "toe", "laces", "sole"]), z.array(z.number().min(0).max(1)).length(3)).optional()
    }),
    run: (a, ctx) => guard(ctx, async () => {
      await apply(ctx, "footwear.set", a.kind === "none" ? { clear: true } : { kind: a.kind, sock: a.sock, ...(a.heel_mm !== undefined ? { heelHeightMm: a.heel_mm } : {}), ...(a.sole_mm !== undefined ? { sole_mm: a.sole_mm } : {}), ...(a.colors ? { colors: a.colors } : {}) });
      return ok(a.kind === "none" ? "barefoot" : `${a.kind} worn`, ctx, "command");
    }),
  }),
  defineTool({
    name: "wardrobe.set_dynamics", risk: "edit", scopes: ["Wardrobe"],
    description: "Secondary cloth motion over the fitted garments (loose garments such as skirts) on/off, optional wind 0..12, and swing 0..1 (how much the cloth lags behind a moving body; default 0.35).",
    schema: z.object({ on: z.boolean(), wind: z.number().min(0).max(12).optional(), swing: z.number().min(0).max(1).optional() }),
    run: (a, ctx) => guard(ctx, async () => { await apply(ctx, "cloth.dynamics", { on: a.on, ...(a.wind !== undefined ? { wind: a.wind } : {}) }); if (a.swing !== undefined) await apply(ctx, "body.cloth.config", { swing: a.swing }); return ok(`dynamic cloth ${a.on ? "on" : "off"}`, ctx, "command"); }),
  }),
];

// ------------------------------------------------------------------------------------------------ garment engine (Phase 19)
// Typed clo3d design commands through the bridge (garment.command): the same commands the Garment Studio UI sends.
async function designCmd(ctx: ToolContext, cmds: any[]) {
  const r = await ctx.studio.call("garment.command", cmds.length === 1 ? { command: cmds[0] } : { commands: cmds });
  return r;
}
const compactParams = (ps: any[]) => (ps ?? []).map((p: any) => ({ name: p.name, label: p.label, kind: p.kind, unit: p.unit, min: p.min, max: p.max, value: p.value ?? p.default }));
async function garmentSummary(ctx: ToolContext) {
  const st = await ctx.studio.call("garment.state");
  return {
    garments: (st.outfit.garments ?? []).map((g: any) => ({
      instance: g.instanceId, name: g.name, style: g.garmentKind, layer: g.layer, visible: g.visible,
      fabric: g.fabricId || "registered default", control: g.control
    })),
    fabrics: (st.outfit.fabrics ?? []).map((f: any) => ({ id: f.id, name: f.name, preset: f.physical?.presetId, rgb: f.visual?.color })),
    fit: { state: st.status.state, stale: st.status.stale, pending_auto_fit: st.status.pending_auto_fit, error: st.status.error || undefined },
  };
}
const valueSchema = z.union([z.number(), z.boolean(), z.string()]);

const garmentTools: ToolDef[] = [
  defineTool({
    name: "garment.library", risk: "read", scopes: ["Wardrobe"],
    description: "Garment engine library: styles (parametric pattern generators with their parameters and ranges, plus 'pattern' = free-form 2D pattern), fabric presets, design commands.",
    schema: z.object({ style: z.enum(GARMENT_STYLES).optional() }),
    run: (a, ctx) => guard(ctx, async () => {
      const lib = (await ctx.studio.call("garment.library")).library;
      const styles = (lib.styles ?? []).filter((x: any) => !a.style || x.style === a.style)
        .map((x: any) => ({
          style: x.style, name: x.name, control: x.control, fit_pose: x.fitPose, parameters: a.style ? compactParams(x.parameters) : (x.parameters ?? []).map((p: any) => p.name),
          templates: x.templates, convertible_to_pattern: x.conversion?.convertible
        }));
      return ok(`${styles.length} styles`, ctx, "read", {
        data: {
          styles, fabric_presets: (lib.fabric_presets ?? []).map((f: any) => f.id), note: lib.materialsNote,
          pattern_commands: a.style === "pattern" ? lib.design_commands : undefined
        }
      });
    }),
  }),
  defineTool({
    name: "garment.state", risk: "read", scopes: ["Wardrobe"],
    description: "The character's outfit (garment instances, layers, fabrics), the fit status and the last fit report (stretch, seam gap, penetration per garment).",
    schema: z.object({}),
    run: (_a, ctx) => guard(ctx, async () => {
      const st = await ctx.studio.call("garment.state");
      const sum = await garmentSummary(ctx);
      const rep = st.report ?? {};
      return ok(`${sum.garments.length} garments, fit ${sum.fit.state}${sum.fit.stale ? " (stale)" : ""}`, ctx, "read", {
        data: {
          ...sum,
          report: rep.garments ? { quality: rep.quality, fit: rep.fit, settled: rep.settled, garments: rep.garments, seconds: (rep.ms?.total ?? 0) / 1000 } : null
        }
      });
    }),
  }),
  defineTool({
    name: "garment.view", risk: "read", scopes: ["Wardrobe"],
    description: "One garment: its style parameters (current value, range) or, for an editable pattern, its pieces (vertex ids and positions in metres), edges (ids, lengths, sewn/band) and seams.",
    schema: z.object({ instance: z.string() }),
    run: (a, ctx) => guard(ctx, async () => {
      const g = (await ctx.studio.call("garment.view", { instance: a.instance })).garment;
      const pattern = g.pattern ? {
        pieces: (g.pattern.pieces ?? []).map((p: any) => ({ id: p.id, name: p.name, vertices: p.vertices, edges: (p.edges ?? []).map((e: any) => ({ id: e.id, name: e.name, from: e.from, to: e.to, length_m: e.length_m, sewn_by: e.sewnBySeam, band: e.band })) })),
        seams: g.pattern.seams, issues: g.pattern.issues
      } : undefined;
      return ok(`${g.name} (${g.garmentKind})`, ctx, "read", {
        data: {
          instance: a.instance, name: g.name, style: g.garmentKind, control: g.control, layer: g.layer, fabric: g.fabricId,
          parameters: compactParams(g.parameters), pattern, conversion: g.conversion
        }
      });
    }),
  }),
  defineTool({
    name: "garment.add", risk: "edit", scopes: ["Wardrobe"],
    description: "Add a garment built by the clo3d engine from a style (parametric generator) or style 'pattern' (free-form 2D pattern; template blank|aline_skirt). Optional style parameters, library fabric id, layer (0 = innermost). Useful parameters: setin_tee tuckedIn (into the trousers or skirt), neckHalfWidth, frontNeckDepth, sleeveLength; blouse openFront (worn open over a top), collarHeight, elbowOvershoot (0.25: to the wrist), sleeveTaper, capEase (0 flat sleeve head, 0.15 puffed). The engine refits automatically (preview); call garment.fit for the final fit.",
    schema: z.object({
      style: z.enum(GARMENT_STYLES), name: z.string().optional(), fabric: z.string().optional(), layer: z.number().int().min(0).max(8).optional(),
      parameters: z.record(z.string(), valueSchema).optional(), template: z.enum(["blank", "aline_skirt"]).optional()
    }),
    run: (a, ctx) => guard(ctx, async () => {
      const c: any = { op: "add_garment", style: a.style };
      for (const k of ["name", "fabric", "layer", "parameters", "template"] as const) if ((a as any)[k] !== undefined) c[k] = (a as any)[k];
      const r = await designCmd(ctx, [c]);
      return ok(String(r.summary), ctx, "command", { data: { instance: r.created?.instance, refit: r.refit, ...(await garmentSummary(ctx)) } });
    }),
  }),
  defineTool({
    name: "garment.design", risk: "edit", scopes: ["Wardrobe"],
    description: "Draft a sewn, editable 2D pattern garment from a short design, sized from the character's body (clo3d garment composer). Without instance: adds a new garment; with instance: drafts that composed garment again (replace_edits=true if its pieces were edited by hand). design keys (snake_case; only 'type' is required, leave the rest out to let the composer choose, e.g. ease cut for sitting): type top|dress|skirt|trousers|jumpsuit; neckline crew|scoop|v|boat|square; shoulders both|left|right|none; sleeve_left/sleeve_right none|cap|short|elbow|long; leg_shape straight|slim (full-length legs); waist_height mid|high and waist_finish elastic|band (skirt, trousers); darts none|waist (skirt, dress); bust_dart auto|none|side; gather 1-1.5 (dress, or skirt with band); cuffs none|band (needs sleeves); collar none|stand (crew neckline, both shoulders); closure none|zip_back|zip_front; numbers in metres or fractions: neck_depth, strap_width, chest_ease, waist_ease, hip_ease, leg_ease, torso_ease, length, inseam, flare, seat_rise; fabric/bottom_fabric (presets), color/bottom_color [r,g,b]. Ranges: garment.library composer. A property the type has not is refused with the reason; the result lists the composer's decisions.",
    schema: z.object({
      design: z.record(z.string(), z.any()), instance: z.string().optional(), name: z.string().optional(), fabric: z.string().optional(),
      layer: z.number().int().min(0).max(8).optional(), replace_edits: z.boolean().optional()
    }),
    run: (a, ctx) => guard(ctx, async () => {
      let c: any;
      if (a.instance) {
        c = { op: "garment_command", instance: a.instance, command: { op: "compose_garment", design: a.design, ...(a.replace_edits ? { replace_edits: true } : {}) } };
      } else {
        c = { op: "add_garment", style: "pattern", design: a.design };
        for (const k of ["name", "fabric", "layer"] as const) if ((a as any)[k] !== undefined) c[k] = (a as any)[k];
      }
      const r = await designCmd(ctx, [c]);
      return ok(String(r.summary), ctx, "command", { data: { instance: r.created?.instance ?? a.instance, decisions: r.created?.decisions, refit: r.refit, ...(await garmentSummary(ctx)) } });
    }),
  }),
  defineTool({
    name: "garment.physics", risk: "edit", scopes: ["Wardrobe"],
    description: "Outfit cloth-physics switches (clo3d, all off by default; every garment of the outfit is simulated with them, they act on pattern garments): selfCollision (folds do not pass through each other), surfaceContact (skin between cloth points), pressedSeams (seams bend like pressed cloth), contactFriction (friction in proportion to contact pressure), joinedSeams (a stitch meets the body as one point), movingFit (cloth and a closed waist slide when pulled), crossingGuard (garments and folds cannot pass through each other while they move), threadStretch (stretch measured along the threads). Each costs fit time; switch one on for a visible problem, then refit. Current values: garment.state status.simulation.",
    schema: z.object({
      parameter: z.enum(["selfCollision", "surfaceContact", "pressedSeams", "contactFriction", "joinedSeams", "movingFit", "crossingGuard", "threadStretch"]),
      value: z.boolean()
    }),
    run: (a, ctx) => guard(ctx, async () => {
      const r = await designCmd(ctx, [{ op: "set_outfit_simulation", parameter: a.parameter, value: a.value }]);
      return ok(String(r.summary), ctx, "command", { data: { refit: r.refit } });
    }),
  }),
  defineTool({
    name: "garment.sew", risk: "edit", scopes: ["Wardrobe"],
    description: "Sewing of an editable-pattern garment, by piece and edge NAMES (or ids from garment.view). action check: every seam with both lengths and a status (matched within 5 mm / eased up to 12 % / gathered / mismatch / too_long), the openings (hem, neckline, cuff, armhole, waist, band edges), other unsewn edges and suggested seams (same edge name on two pieces, or a dart's two legs, lengths within 6 %). action sew: sew a={piece,edge} to b={piece,edge} (gather=true when the longer edge should be gathered in). action unsew: remove seam (id from check). action sew_suggested: sew the check's suggestions (count = how many, default all). Each change is one undo step and refits when auto refit is on. Run check after editing a pattern and fix mismatches before a final fit.",
    schema: z.object({
      instance: z.string(),
      action: z.enum(["check", "sew", "unsew", "sew_suggested"]).default("check"),
      a: z.object({ piece: z.union([z.string(), z.number()]), edge: z.union([z.string(), z.number()]) }).optional(),
      b: z.object({ piece: z.union([z.string(), z.number()]), edge: z.union([z.string(), z.number()]) }).optional(),
      gather: z.boolean().optional(),
      seam: z.number().optional(),
      count: z.number().int().min(1).max(12).optional()
    }),
    run: (a, ctx) => guard(ctx, async () => {
      const check = async () => designCmd(ctx, [{ op: "sewing_check", instance: a.instance }]);
      const brief = (r: any) => ({
        summary: r.summary,
        seams: (r.seams ?? []).map((s: any) => ({ id: s.id, number: s.number, a: `${s.a.piece_name}/${s.a.edge_name}`, b: `${s.b.piece_name}/${s.b.edge_name}`,
          cm: [+(s.length_a_m * 100).toFixed(1), +(s.length_b_m * 100).toFixed(1)], status: s.status, advice: s.advice })),
        openings: (r.openings ?? []).map((e: any) => `${e.piece_name}/${e.edge_name}`),
        unsewn: (r.unsewn ?? []).map((e: any) => ({ edge: `${e.piece_name}/${e.edge_name}`, cm: +(e.length_m * 100).toFixed(1) })),
        suggestions: (r.suggestions ?? []).map((s: any) => ({ a: { piece: s.a.piece_name, edge: s.a.edge_name }, b: { piece: s.b.piece_name, edge: s.b.edge_name },
          difference_mm: +s.difference_mm.toFixed(1), reason: s.reason })),
        editable: r.editable, note: r.note
      });
      if (a.action === "check") {
        const r = await check();
        return ok(String(r.summary), ctx, "read", { data: brief(r) });
      }
      if (a.action === "unsew") {
        if (a.seam === undefined) return fail("INVALID_ARGUMENTS", "unsew needs seam (id from action check)", ctx);
        const r = await designCmd(ctx, [{ op: "garment_command", instance: a.instance, command: { op: "remove_seam", seam: a.seam } }]);
        return ok(String(r.summary), ctx, "command", { data: { refit: r.refit, check: brief(await check()) } });
      }
      let cmds: any[];
      if (a.action === "sew") {
        if (!a.a || !a.b) return fail("INVALID_ARGUMENTS", "sew needs a={piece,edge} and b={piece,edge}", ctx);
        cmds = [{ op: "sew_edges", instance: a.instance, a: a.a, b: a.b, ...(a.gather !== undefined ? { gather: a.gather } : {}) }];
      } else {
        const sug = ((await check()).suggestions ?? []).slice(0, a.count ?? 12);
        if (!sug.length) return ok("nothing to sew: the check suggests no seams", ctx, "read", { data: brief(await check()) });
        cmds = sug.map((s: any) => ({ op: "sew_edges", instance: a.instance, a: { piece: s.a.piece, edge: s.a.edge }, b: { piece: s.b.piece, edge: s.b.edge } }));
      }
      const r = await designCmd(ctx, cmds);
      const after = await check();
      return ok(`${Array.isArray(r.summary) ? r.summary.join("; ") : r.summary}. Now: ${after.summary}`, ctx, "command",
        { data: { refit: r.refit, check: brief(after) } });
    }),
  }),
  defineTool({
    name: "garment.export_pattern", risk: "edit", scopes: ["Wardrobe"],
    description: "Write a printable 1:1 sewing pattern (SVG in millimetres) of one garment (instance) or of every visible garment: cut and stitch lines with each edge's seam allowance, notches, seam numbers, grainlines, labels and a 100 mm calibration square; tiles=true also writes A4 tiles with overlap for home printing. Generator garments export their drafted pattern (approximate). Default path artifacts/patterns/<instance|outfit>.svg.",
    schema: z.object({ instance: z.string().optional(), tiles: z.boolean().optional(), sheet_width_mm: z.number().min(300).max(5000).optional(), title: z.string().optional() }),
    run: (a, ctx) => guard(ctx, async () => {
      const r = await ctx.studio.call("garment.export_pattern", { ...a });
      return ok(`pattern written to ${r.file} (${(r.pieces ?? []).length} pieces${a.tiles ? `, ${(r.tiles ?? []).length} A4 tiles` : ""})`, ctx, "command",
        { data: { file: r.file, width_mm: r.width_mm, height_mm: r.height_mm, pieces: r.pieces, tiles: (r.tiles ?? []).length, approximate: r.approximate }, artifacts: [r.file] });
    }),
  }),
  defineTool({
    name: "garment.set_parameters", risk: "edit", scopes: ["Wardrobe"],
    description: "Change style parameters of a generator garment (names and ranges from garment.view), e.g. lengths, ease, sleeve, waist. One undo step; triggers a refit.",
    schema: z.object({ instance: z.string(), parameters: z.record(z.string(), valueSchema) }),
    run: (a, ctx) => guard(ctx, async () => {
      const cmds = Object.entries(a.parameters).map(([parameter, value]) => ({ op: "set_garment_parameter", instance: a.instance, parameter, value }));
      if (!cmds.length) throw new BridgeError("INVALID_ARGUMENTS", "no parameters given");
      const r = await designCmd(ctx, cmds);
      return ok(`${a.instance}: ${Object.keys(a.parameters).join(", ")} set`, ctx, "command", { data: { summary: r.summary, refit: r.refit } });
    }),
  }),
  defineTool({
    name: "garment.fabric", risk: "edit", scopes: ["Wardrobe"],
    description: "Fabric library: create (name, preset, rgb 0-1), update_visual (fabric id, rgb 0-1 and/or roughness: render-only, no refit), update_physical (fabric id, preset: refit), assign (instance + fabric id, or no fabric = registered default).",
    schema: z.object({
      action: z.enum(["create", "update_visual", "update_physical", "assign"]), fabric: z.string().optional(), name: z.string().optional(),
      preset: z.enum(FABRIC_PRESETS).optional(), rgb: z.array(z.number().min(0).max(1)).length(3).optional(), roughness: z.number().min(0.2).max(1).optional(),
      instance: z.string().optional()
    }),
    run: (a, ctx) => guard(ctx, async () => {
      let c: any;
      if (a.action === "create") c = { op: "create_fabric", name: a.name ?? "Fabric", physicalPreset: a.preset ?? "cotton_jersey", ...(a.rgb ? { color: a.rgb } : {}), ...(a.roughness ? { roughness: a.roughness } : {}) };
      else if (a.action === "update_visual") c = { op: "update_fabric_visual", fabric: a.fabric, ...(a.rgb ? { color: a.rgb } : {}), ...(a.roughness ? { roughness: a.roughness } : {}) };
      else if (a.action === "update_physical") c = { op: "update_fabric_physical", fabric: a.fabric, physicalPreset: a.preset };
      else c = { op: "assign_garment_fabric", instance: a.instance, fabric: a.fabric ?? null };
      const r = await designCmd(ctx, [c]);
      return ok(String(r.summary), ctx, "command", { data: { created: r.created, refit: r.refit, fabrics: (await garmentSummary(ctx)).fabrics } });
    }),
  }),
  defineTool({
    name: "garment.arrange", risk: "edit", scopes: ["Wardrobe"],
    description: "Outfit arrangement of one garment: visible, layer (outer layers fit over inner), rename, duplicate, or remove.",
    schema: z.object({
      instance: z.string(), visible: z.boolean().optional(), layer: z.number().int().min(0).max(8).optional(), rename: z.string().optional(),
      duplicate: z.boolean().optional(), remove: z.boolean().optional()
    }),
    run: (a, ctx) => guard(ctx, async () => {
      const cmds: any[] = [];
      if (a.visible !== undefined) cmds.push({ op: "set_garment_visibility", instance: a.instance, visible: a.visible });
      if (a.layer !== undefined) cmds.push({ op: "set_garment_layer", instance: a.instance, layer: a.layer });
      if (a.rename) cmds.push({ op: "rename_garment", instance: a.instance, name: a.rename });
      if (a.duplicate) cmds.push({ op: "duplicate_garment", instance: a.instance });
      if (a.remove) cmds.push({ op: "remove_garment", instance: a.instance });
      if (!cmds.length) throw new BridgeError("INVALID_ARGUMENTS", "nothing to change");
      const r = await designCmd(ctx, cmds);
      return ok(Array.isArray(r.summary) ? r.summary.join("; ") : String(r.summary), ctx, "command", { data: await garmentSummary(ctx) });
    }),
  }),
  defineTool({
    name: "garment.pattern_edit", risk: "edit", scopes: ["Wardrobe"],
    description: "Edit an editable-pattern garment with clo3d pattern commands (atomic batch, ids from garment.view): add_piece {name,width,height} | move_vertex {piece,vertex,to:[x,y]} | insert_vertex {piece,edge,t} | remove_vertex {piece,vertex} | set_edge_curve {piece,edge,controls:[[x,y],[x,y]]|null} | add_seam {a:{piece,edge},b:{piece,edge}} | remove_seam {seam} | set_band_edge {piece,edge,band} | translate_piece {piece,offset} | duplicate_piece {piece,mirror} | delete_piece {piece} | set_placement {piece,...} | set_fit_pose {pose}. Metres, y up.",
    schema: z.object({ instance: z.string(), commands: z.array(z.record(z.string(), z.any())).min(1).max(40) }),
    run: (a, ctx) => guard(ctx, async () => {
      const r = await designCmd(ctx, a.commands.map((command) => ({ op: "garment_command", instance: a.instance, command })));
      return ok(`${a.commands.length} pattern command(s) applied`, ctx, "command", { data: { summary: r.summary, created: r.created, issues: r.issues, refit: r.refit } });
    }),
  }),
  defineTool({
    name: "garment.convert_to_pattern", risk: "edit", scopes: ["Wardrobe"],
    description: "Convert a generator garment into an editable 2D pattern (pieces, seams), where the style supports it; afterwards edit it with garment.pattern_edit.",
    schema: z.object({ instance: z.string(), keep_original: z.boolean().default(false) }),
    run: (a, ctx) => guard(ctx, async () => {
      const r = await designCmd(ctx, [{ op: "convert_garment_to_pattern", instance: a.instance, keepOriginal: a.keep_original }]);
      return ok(String(r.summary), ctx, "command", { data: { created: r.created, ...(await garmentSummary(ctx)) } });
    }),
  }),
  defineTool({
    name: "garment.fit", risk: "edit", scopes: ["Wardrobe"],
    description: "Sew and fit the outfit on the character's body with the clo3d solver (worker thread), settle it into the display pose and show it. quality preview (~30 s, coarser) or final (clo3d accurate settings, 1-3 min). wait=true returns the fit report.",
    schema: z.object({ quality: z.enum(["preview", "final"]).default("final"), wait: z.boolean().default(true) }),
    run: (a, ctx) => guard(ctx, async () => {
      await ctx.studio.call("garment.fit", { quality: a.quality, reason: "agent" });
      if (!a.wait) return ok(`${a.quality} fit started`, ctx, "command");
      await ctx.studio.call("studio.wait_for_condition", { pointer: "/garments/state", op: "eq", value: "idle", timeout_ms: 600000 });
      const st = await ctx.studio.call("garment.state");
      if (st.status.error) throw new BridgeError("FIT_FAILED", st.status.error);
      const rep = st.report ?? {};
      return ok(`${a.quality} fit done in ${((rep.ms?.total ?? 0) / 1000).toFixed(0)} s`, ctx, "command", { data: { fit: rep.fit, settled: rep.settled, garments: rep.garments } });
    }),
  }),
  defineTool({
    name: "garment.new_blank", risk: "edit", scopes: ["Wardrobe"],
    description: "Create a blank editable 2D garment pattern from scratch so pieces, seams and fabric can be drafted directly on the body.",
    schema: z.object({ fabric: z.enum(FABRIC_PRESETS).optional() }),
    run: (a, ctx) => guard(ctx, async () => {
      const r = await apply(ctx, "garment.new_blank", a as any);
      return ok("created blank 2D pattern from scratch", ctx, "command", { data: r.garment });
    }),
  }),
  defineTool({
    name: "garment.undo", risk: "edit", scopes: ["Wardrobe"],
    description: "Undo (or redo with redo=true) the last garment design edit.",
    schema: z.object({ redo: z.boolean().default(false) }),
    run: (a, ctx) => guard(ctx, async () => {
      const r = await ctx.studio.call(a.redo ? "garment.redo" : "garment.undo");
      return ok(a.redo ? (r.redone ? "redone" : "nothing to redo") : (r.undone ? "undone" : "nothing to undo"), ctx, "command", { data: await garmentSummary(ctx) });
    }),
  }),
];
function labelMatches(name: string, label: string) {
  const n = name.toLowerCase().replace(/[^a-z]/g, ""), l = label.toLowerCase().replace(/[^a-z]/g, "");
  return n.includes(l) || l.includes(n);
}

// ------------------------------------------------------------------------------------------------ animation
const animationTools: ToolDef[] = [
  defineTool({
    name: "animation.inspect", risk: "read", scopes: ["Animation"],
    description: "Timeline: duration, fps, playhead, playing, keyed tracks with key times, NLA clips/strips.",
    schema: z.object({}),
    run: (_a, ctx) => guard(ctx, async () => {
      const t = await ctx.studio.call("studio.get_timeline_state");
      const tracks = (t.timeline.tracks ?? []).map((x: any) => ({ id: x.id, keys: x.keys.map((k: any) => [Math.round(k[0] * 1000) / 1000, Math.round(k[1] * 1000) / 1000, k[2]]) }));
      return ok(`${tracks.length} tracks`, ctx, "read", { data: { duration: t.duration, fps: t.fps, time: t.time, playing: t.playing, tracks, nla: t.timeline.nla } });
    }),
  }),
  defineTool({
    name: "animation.list_channels", risk: "read", scopes: ["Animation"],
    description: "Animatable channels with ids and ranges. Groups: Body (joint Euler degrees: body.j<N>.x/y/z), Face (face.smile, face.jaw, face.browRaise...), Eyes (face.blink, gaze.yaw/pitch), FACS (facs.0..19).",
    schema: z.object({ group: z.enum(["Body", "Face", "Eyes", "FACS"]).optional(), contains: z.string().optional() }),
    run: (a, ctx) => guard(ctx, async () => {
      let ch = (await ctx.studio.call("cmd.list_channels", { group: a.group })).channels as any[];
      if (a.contains) ch = ch.filter((c) => (c.id + c.label).toLowerCase().includes(a.contains!.toLowerCase()));
      return ok(`${ch.length} channels`, ctx, "read", { data: ch.slice(0, 120).map((c) => ({ id: c.id, label: c.label, min: c.min, max: c.max, value: Math.round(c.value * 1000) / 1000 })) });
    }),
  }),
  defineTool({
    name: "animation.set_range", risk: "edit", scopes: ["Animation"],
    description: "Timeline length (seconds), frame rate and looping.",
    schema: z.object({ duration_s: z.number().min(0.25).max(600).optional(), fps: z.number().min(6).max(120).optional(), loop: z.boolean().optional() }),
    run: (a, ctx) => guard(ctx, async () => {
      const r = await ctx.studio.call("cmd.timeline", { op: "set_range", duration: a.duration_s, fps: a.fps, loop: a.loop });
      return ok(`timeline ${r.duration}s @ ${r.fps} fps`, ctx, "command", { data: r });
    }),
  }),
  defineTool({
    name: "animation.insert_keys", risk: "edit", scopes: ["Animation"],
    description: "Insert keyframes: each {channel, time_s, value, interp}. interp: linear|smooth|constant|bezier|ease_in|ease_out|ease_in_out (segment starting at this key).",
    schema: z.object({ keys: z.array(z.object({ channel: z.string(), time_s: z.number().min(0), value: z.number(), interp: z.enum(["linear", "smooth", "constant", "bezier", "ease_in", "ease_out", "ease_in_out"]).default("bezier") })).min(1).max(120) }),
    run: (a, ctx) => guard(ctx, async () => {
      const t = await ctx.studio.call("studio.get_timeline_state");
      const maxT = Math.max(...a.keys.map((k) => k.time_s));
      if (maxT > t.duration) await ctx.studio.call("cmd.timeline", { op: "set_range", duration: Math.ceil(maxT * 2) / 2 });
      for (const k of a.keys) await ctx.studio.call("cmd.timeline", { op: "insert_key", channel: k.channel, t: k.time_s, value: k.value, interp: k.interp });
      return ok(`${a.keys.length} keys inserted`, ctx, "command");
    }),
  }),
  defineTool({
    name: "animation.edit_key", risk: "edit", scopes: ["Animation"],
    description: "Move a key (new_time_s / new_value), change its interpolation, or delete it.",
    schema: z.object({
      channel: z.string(), time_s: z.number().min(0), action: z.enum(["move", "set_interp", "delete"]), new_time_s: z.number().min(0).optional(),
      new_value: z.number().optional(), interp: z.enum(["linear", "smooth", "constant", "bezier", "ease_in", "ease_out", "ease_in_out"]).optional()
    }),
    run: (a, ctx) => guard(ctx, async () => {
      const op = a.action === "move" ? "move_key" : a.action === "delete" ? "delete_key" : "set_interp";
      const r = await ctx.studio.call("cmd.timeline", { op, channel: a.channel, t: a.time_s, new_t: a.new_time_s, new_value: a.new_value, interp: a.interp });
      return ok(`${a.action} ${a.channel}@${a.time_s}s (${r.keys} keys)`, ctx, "command");
    }),
  }),
  defineTool({
    name: "animation.key_current", risk: "edit", scopes: ["Animation"],
    description: "Key the character's current state at a time: pose = every body joint channel, face = face/eye/FACS channels, changed = only channels away from neutral.",
    schema: z.object({ time_s: z.number().min(0), what: z.enum(["pose", "face", "changed"]) }),
    run: (a, ctx) => guard(ctx, async () => {
      const ch = (await ctx.studio.call("cmd.list_channels")).channels as any[];
      const pick = ch.filter((c) => a.what === "pose" ? c.group === "Body" : a.what === "face" ? ["Face", "Eyes", "FACS"].includes(c.group) : Math.abs(c.value) > 1e-3);
      for (const c of pick) await ctx.studio.call("cmd.timeline", { op: "insert_key", channel: c.id, t: a.time_s, value: c.value });
      return ok(`${pick.length} channels keyed at ${a.time_s}s`, ctx, "command", { data: { channels: pick.map((c) => c.id) } });
    }),
  }),
  defineTool({
    name: "animation.playback", risk: "edit", scopes: ["Animation"],
    description: "Play, pause or set the playhead (time_s).",
    schema: z.object({ action: z.enum(["play", "pause", "seek"]), time_s: z.number().min(0).optional() }),
    run: (a, ctx) => guard(ctx, async () => {
      if (a.action === "seek") { const r = await ctx.studio.call("cmd.timeline", { op: "set_time", t: a.time_s ?? 0 }); return ok(`playhead ${r.time}s`, ctx, "command"); }
      await ctx.studio.call("cmd.timeline", { op: a.action });
      const t = await ctx.studio.call("studio.get_timeline_state");
      if ((a.action === "play") !== t.playing) throw new BridgeError("STATE_NOT_APPLIED", `timeline playing=${t.playing}`);
      return ok(`timeline ${a.action === "play" ? "playing" : "paused"}`, ctx, "command");
    }),
  }),
  defineTool({
    name: "animation.sample", risk: "read", scopes: ["Animation"],
    description: "Evaluate channels at given times (what playback will apply), to verify motion.",
    schema: z.object({ channels: z.array(z.string()).min(1).max(20), times_s: z.array(z.number().min(0)).min(1).max(30) }),
    run: (a, ctx) => guard(ctx, async () => {
      const rows = [];
      for (const t of a.times_s) rows.push({ t, values: (await ctx.studio.call("cmd.timeline", { op: "evaluate", t, channels: a.channels })).values });
      return ok(`${rows.length} samples`, ctx, "read", { data: rows });
    }),
  }),
  defineTool({
    name: "animation.create_clip", risk: "edit", scopes: ["Animation"],
    description: "NLA: push the current keyed action down into a named clip placed as a strip (clears the action), or place an existing clip again (clip index, start, speed, repeats, layer).",
    schema: z.object({
      name: z.string().regex(/^[A-Za-z0-9 _-]{1,40}$/).optional(), place_clip: z.number().int().min(0).optional(), start_s: z.number().min(0).default(0),
      speed: z.number().min(0.05).max(20).default(1), repeats: z.number().int().min(1).max(100).default(1), layer: z.number().int().min(0).max(8).optional()
    }),
    run: (a, ctx) => guard(ctx, async () => {
      let strip: number;
      if (a.place_clip !== undefined) strip = (await ctx.studio.call("cmd.timeline", { op: "add_strip", clip: a.place_clip, start: a.start_s, layer: a.layer ?? 0 })).strip;
      else strip = (await ctx.studio.call("cmd.timeline", { op: "push_down", name: a.name ?? "Clip" })).strip;
      const r = await ctx.studio.call("cmd.timeline", { op: "set_strip", strip, start: a.start_s, speed: a.speed, repeats: a.repeats, ...(a.layer !== undefined ? { layer: a.layer } : {}) });
      return ok(`strip ${strip}: ${r.start}s..${r.end.toFixed(2)}s x${r.repeats} @${r.speed}`, ctx, "command", { data: r });
    }),
  }),
  defineTool({
    name: "animation.library", risk: "read", scopes: ["Animation"],
    description: "Body motions and facial expressions that can be placed on the timeline (name, category, seconds per loop).",
    schema: z.object({}),
    run: (_a, ctx) => guard(ctx, async () => {
      const r = await ctx.studio.call("cmd.timeline", { op: "list_motions" });
      return ok(`${r.motions.length} motions, ${r.expressions.length} expressions`, ctx, "read", { data: { motions: r.motions, expressions: r.expressions } });
    }),
  }),
  defineTool({
    name: "animation.track_video", risk: "edit", scopes: ["Animation"],
    description: "Track a person in a local video file into a motion take named \"Video: <name>\" (MediaPipe body tracking on the CPU, then the whole take is fitted " +
      "with gravity, joint limits and foot contacts: roughly 4 s per second of video plus ~15 s), trimmed to start_s..end_s (end 0: to the end). It runs in the " +
      "background inside the editor (the editor stays usable); this tool waits for it. The take then appears in animation.library; it is placed on the timeline " +
      "unless add_to_timeline is false. The result reports fit_px (median distance between the solved body and the tracked joints; above ~25 px the take is doubtful).",
    schema: z.object({
      video_path: z.string().min(1).max(400), name: z.string().max(48).optional(),
      start_s: z.number().min(0).default(0), end_s: z.number().min(0).default(0), add_to_timeline: z.boolean().default(true)
    }),
    run: (a, ctx) => guard(ctx, async () => {
      if (a.end_s > 0 && a.end_s - a.start_s < 0.15) throw new BridgeError("INVALID_PARAMS", "end_s must come after start_s");
      await ctx.studio.call("cmd.apply", { op: "body.motion.track_video", args: { video_path: a.video_path, name: a.name, start: a.start_s, end: a.end_s } });
      const r = await waitVideoJob(ctx, a.end_s > 0 ? a.end_s - a.start_s : 60);
      let strip: any;
      if (a.add_to_timeline) strip = await ctx.studio.call("cmd.timeline", { op: "add_motion", name: r.motion });
      return ok(`${r.motion}: ${r.duration.toFixed(1)} s, ${Math.round(r.tracked_ratio * 100)}% of frames tracked, fit ${Math.round(r.fit_px)} px` +
        (strip ? `, strip ${strip.strip} at ${strip.start.toFixed(2)} s` : ""), ctx, "command", { data: { ...r, strip } });
    }),
  }),
  defineTool({
    name: "animation.correct_take", risk: "edit", scopes: ["Animation"],
    description: "Correct a tracked video take (name without \"Video: \"): lean_deg tilts the whole performance forwards (+) or back (camera pitch the solver missed), " +
      "roll_deg sideways, travel scales the distance covered, in_place removes travel. These apply instantly. resolve: true fits the saved tracking again with " +
      "smooth (scale of the default smoothing; < 1 follows fast moves such as sprints, > 1 removes more jitter) and foot_lock (0 off, e.g. treadmills). " +
      "edits (time ranges in take seconds, replace the take's edits; applied by the solve, so use resolve: true): ignore a region whose tracking is " +
      "wrong or occluded (head, left_arm, right_arm, arms, left_leg, right_leg, legs, body), plant / free a foot (side left|right), hold: no travel, upright: the performer stands straight in that range (fixes a take that leans " +
      "or tips as a whole: up is taken from those frames). " +
      "edits: [] removes them (then resolve to undo). Strips of the take already on the timeline update.",
    schema: z.object({
      name: z.string().min(1).max(48), lean_deg: z.number().min(-30).max(30).optional(), roll_deg: z.number().min(-30).max(30).optional(),
      travel: z.number().min(0).max(3).optional(), in_place: z.boolean().optional(),
      resolve: z.boolean().default(false), smooth: z.number().min(0.1).max(10).default(1), foot_lock: z.number().min(0).max(5).default(1),
      edits: z.array(z.object({
        type: z.enum(["ignore", "plant", "free", "hold", "upright"]), start: z.number().min(0), end: z.number().min(0),
        region: z.enum(["head", "left_arm", "right_arm", "arms", "left_leg", "right_leg", "legs", "body"]).optional(), side: z.enum(["left", "right"]).optional()
      })).max(64).optional()
    }),
    run: (a, ctx) => guard(ctx, async () => {
      const name = a.name.replace(/^Video: /, "");
      if (a.edits) await ctx.studio.call("cmd.apply", { op: "body.motion.correct_take", args: { name, edits: a.edits } });
      if (a.resolve) {
        await ctx.studio.call("cmd.apply", { op: "body.motion.resolve_take", args: { name, smooth: a.smooth, foot_lock: a.foot_lock } });
        const r = await waitVideoJob(ctx, 20);
        return ok(`${r.motion} solved again: fit ${Math.round(r.fit_px)} px, foot skate ${Math.round(r.foot_skate_cm_s)} cm/s`, ctx, "command", { data: r });
      }
      const r = await ctx.studio.call("cmd.apply", { op: "body.motion.correct_take", args: { name, lean_deg: a.lean_deg, roll_deg: a.roll_deg, travel: a.travel, in_place: a.in_place } });
      return ok(`${r.motion} corrected; ${r.strips_updated} timeline clip(s) updated`, ctx, "command", { data: r });
    }),
  }),
  defineTool({
    name: "animation.add_motions", risk: "edit", scopes: ["Animation"],
    description: "Place library motions / expressions on the timeline as editable strips, in order. Motions share a layer and cross-fade where they overlap; without start_s each " +
      "follows the previous one of its kind. seconds: how long it plays (loops or is cut). from_live records what the character does now (active motion or motion graph). Names from animation.library.",
    schema: z.object({
      items: z.array(z.object({
        kind: z.enum(["motion", "expression", "from_live"]), name: z.string().max(64).optional(), start_s: z.number().min(0).optional(),
        seconds: z.number().min(0.2).max(120).optional(), crossfade_s: z.number().min(0).max(5).optional()
      })).min(1).max(24),
      clear_first: z.boolean().default(false), play: z.boolean().default(true)
    }),
    run: (a, ctx) => guard(ctx, async () => {
      if (a.clear_first) await ctx.studio.call("cmd.timeline", { op: "clear" });
      const end: Record<string, number> = {}, placed: any[] = [];
      for (const it of a.items) {
        if (it.kind !== "from_live" && !it.name) throw new BridgeError("INVALID_PARAMS", "name is needed for a motion or expression");
        const lane = it.kind === "expression" ? "face" : "body";
        const op = it.kind === "motion" ? "add_motion" : it.kind === "expression" ? "add_expression" : "from_live";
        const r = await ctx.studio.call("cmd.timeline", { op, name: it.name, t: it.start_s ?? end[lane] ?? 0, seconds: it.seconds, crossfade: it.crossfade_s });
        end[lane] = lane === "body" ? Math.max(0, r.end - (it.crossfade_s ?? 0.35)) : r.end;
        placed.push(r);
      }
      if (a.play) await ctx.studio.call("cmd.timeline", { op: "play" });
      return ok(placed.map((r) => `${r.name} ${r.start.toFixed(2)}..${r.end.toFixed(2)}s`).join(", "), ctx, "command", { data: { strips: placed } });
    }),
  }),
  defineTool({
    name: "animation.edit_strip", risk: "edit", scopes: ["Animation"],
    description: "Edit a strip (index from animation.inspect nla.strips): split at time_s, duplicate, delete, edit_keys (turn it into keyframes), or set start_s / speed / repeats / layer / " +
      "influence / blend_in_s / blend_out_s / clip_in_s / clip_out_s (trim, seconds inside the clip) / muted. clear removes the whole animation.",
    schema: z.object({
      action: z.enum(["set", "split", "duplicate", "delete", "edit_keys", "clear"]), strip: z.number().int().min(0).optional(), time_s: z.number().min(0).optional(),
      start_s: z.number().min(0).optional(), speed: z.number().min(0.05).max(20).optional(), repeats: z.number().int().min(1).max(100).optional(), layer: z.number().int().min(0).max(16).optional(),
      influence: z.number().min(0).max(1).optional(), blend_in_s: z.number().min(0).max(10).optional(), blend_out_s: z.number().min(0).max(10).optional(),
      clip_in_s: z.number().min(0).optional(), clip_out_s: z.number().min(0).optional(), muted: z.boolean().optional()
    }),
    run: (a, ctx) => guard(ctx, async () => {
      if (a.action === "clear") { await ctx.studio.call("cmd.timeline", { op: "clear" }); return ok("timeline cleared", ctx, "command"); }
      if (a.strip === undefined) throw new BridgeError("INVALID_PARAMS", "strip index needed");
      if (a.action === "split" && a.time_s === undefined) throw new BridgeError("INVALID_PARAMS", "split needs time_s");
      const op = { set: "set_strip", split: "split_strip", duplicate: "duplicate_strip", delete: "remove_strip", edit_keys: "unpack_strip" }[a.action];
      const set = a.action !== "set" ? {} : { start: a.start_s, speed: a.speed, repeats: a.repeats, layer: a.layer, influence: a.influence, blend_in: a.blend_in_s, blend_out: a.blend_out_s,
        clip_in: a.clip_in_s, clip_out: a.clip_out_s, muted: a.muted };
      const args = Object.fromEntries(Object.entries({ op, strip: a.strip, t: a.time_s, ...set }).filter(([, v]) => v !== undefined));
      const r = await ctx.studio.call("cmd.timeline", args);
      return ok(`${a.action} strip ${a.strip}`, ctx, "command", { data: r });
    }),
  }),
  defineTool({
    name: "animation.save_clip", risk: "edit", scopes: ["Animation"],
    description: "Save the timeline clip to the character bundle.",
    schema: z.object({}),
    run: (_a, ctx) => guard(ctx, async () => { await apply(ctx, "timeline.save_clip"); return ok("clip saved", ctx, "command"); }),
  }),
];

// ------------------------------------------------------------------------------------------------ render / camera
const renderTools: ToolDef[] = [
  defineTool({
    name: "render.camera_view", risk: "read", scopes: ["*"],
    description: "Frame a camera view: Full, Upper, Back, Face, 3/4.",
    schema: z.object({ view: z.enum(VIEWS) }),
    run: (a, ctx) => guard(ctx, async () => {
      const v: Record<string, string> = { "Full": "full", "Upper": "upper", "Back": "back", "Face": "face", "3/4": "three_quarter" };
      const r = await ctx.studio.call("cmd.camera", { view: v[a.view] });
      return ok(`view ${a.view}`, ctx, "command", { data: r.camera });
    }),
  }),
  defineTool({
    name: "render.orbit_camera", risk: "read", scopes: ["*"],
    description: "Set the orbit camera exactly (yaw/pitch degrees, distance metres). Explicit command.",
    schema: z.object({ yaw: z.number().min(-180).max(180).optional(), pitch: z.number().min(-80).max(80).optional(), dist: z.number().min(0.2).max(10).optional() }),
    run: (a, ctx) => guard(ctx, async () => { const r = await ctx.studio.call("cmd.camera", a); return ok(`camera yaw ${r.camera.yaw.toFixed(1)} pitch ${r.camera.pitch.toFixed(1)} dist ${r.camera.dist.toFixed(2)}`, ctx, "command", { data: r.camera }); }),
  }),
  defineTool({
    name: "render.set_lighting", risk: "edit", scopes: ["Scene"],
    description: "Lighting preset. Neutral Daylight and Beauty Softbox are large soft lamps and flatter skin; Photo Studio is the bright even light of passport photos, best for comparing a head with its photograph; Raking Light is a hard inspection light that shows every defect.",
    schema: z.object({ preset: z.enum(LIGHTS) }),
    run: (a, ctx) => guard(ctx, async () => { await apply(ctx, "render.lighting", { name: a.preset }); return ok(`lighting ${a.preset}`, ctx, "command"); }),
  }),
  defineTool({
    name: "render.set_backdrop", risk: "edit", scopes: ["Scene"],
    description: "Background of the viewport. Light Studio is the plain light grey of a passport photo.",
    schema: z.object({ name: z.enum(["Dark Slate", "Warm Portrait", "Neutral Studio", "Minimal Dark", "Light Studio"]) }),
    run: (a, ctx) => guard(ctx, async () => { await apply(ctx, "render.backdrop", a); return ok(`backdrop ${a.name}`, ctx, "command"); }),
  }),
  defineTool({
    name: "render.set_light", risk: "edit", scopes: ["Scene"],
    description: "Move and dim the lamps of the current lighting: key light direction (degrees) and the strength of key, fill, rim and ambient light. Fields left out stay as they are.",
    schema: z.object({
      key_azimuth_deg: z.number().min(-180).max(180).optional(), key_elevation_deg: z.number().min(-30).max(80).optional(),
      key: z.number().min(0).max(6).optional(), fill: z.number().min(0).max(3).optional(), rim: z.number().min(0).max(3).optional(), ambient: z.number().min(0).max(1.5).optional()
    }),
    run: (a, ctx) => guard(ctx, async () => { const r = await apply(ctx, "render.light", a); return ok(`key ${Number(r.key).toFixed(2)}, fill ${Number(r.fill).toFixed(2)}, ambient ${Number(r.ambient).toFixed(2)}`, ctx, "command", { data: r }); }),
  }),
  defineTool({
    name: "render.set_quality", risk: "edit", scopes: ["Scene"],
    description: "Render quality tier (Interactive is fastest; Still capture is highest).",
    schema: z.object({ quality: z.enum(QUALITY) }),
    run: (a, ctx) => guard(ctx, async () => { await apply(ctx, "render.quality", { name: a.quality }); await ctx.studio.idle(60000); return ok(`quality ${a.quality}`, ctx, "command"); }),
  }),
  defineTool({
    name: "render.still_view", risk: "edit", scopes: ["Scene"],
    description: "Refine when still: the viewport shows the High quality picture while nothing moves and returns to the live tier on any change.",
    schema: z.object({ on: z.boolean() }),
    run: (a, ctx) => guard(ctx, async () => { await apply(ctx, "render.still_view", { on: a.on }); return ok(`refine when still ${a.on ? "on" : "off"}`, ctx, "command"); }),
  }),
  defineTool({
    name: "render.features", risk: "read", scopes: ["*"],
    description: "Read the renderer's lighting features: key-light shadow map (resolution, mm per texel, last GPU ms, VRAM), skin model, output encoding.",
    schema: z.object({}),
    run: (_a, ctx) => guard(ctx, async () => {
      const r = await apply(ctx, "render.features", {});
      const s = r.shadows ?? {};
      return ok(`shadows ${s.enabled ? `on ${s.resolution}px ${Number(s.last_texel_mm).toFixed(3)} mm/texel ${Number(s.last_gpu_ms).toFixed(2)} ms GPU` : "off"}, skin ${r.skin?.model}, output ${r.colour?.output}`, ctx, "read", { data: r });
    }),
  }),
  defineTool({
    name: "render.set_shadows", risk: "edit", scopes: ["Scene"],
    description: "Key-light shadow map (PCSS soft shadows on face, eyes, body and garments). light_size = tan of the key's angular half-size (bigger = softer); max_penumbra_mm bounds the softest edge.",
    schema: z.object({
      enabled: z.boolean().optional(),
      resolution: z.union([z.literal(1024), z.literal(2048), z.literal(4096)]).optional(),
      light_size: z.number().min(0).max(0.5).optional(),
      strength: z.number().min(0).max(1).optional(),
      max_penumbra_mm: z.number().min(0.5).max(10).optional(),
    }),
    run: (a, ctx) => guard(ctx, async () => {
      const r = await apply(ctx, "render.shadows", a);
      const s = r.shadows ?? {};
      return ok(`shadows ${s.enabled ? "on" : "off"} ${s.resolution}px light_size ${s.light_size} strength ${s.strength}`, ctx, "command", { data: r });
    }),
  }),
  defineTool({
    name: "render.set_skin_model", risk: "edit", scopes: ["Scene"],
    description: "Skin diffuse model: preintegrated (d'Eon-Luebke profile LUT, curvature-aware) or legacy (wrap). penumbra_scatter = red bleed into shadow edges (0 = grey). scatter = the key light spreads under the skin on screen (red glow along shadow edges), scatter_width = times real skin; both only when the editor was started with CC_SKIN_SPREAD=1.",
    schema: z.object({ model: z.enum(["preintegrated", "legacy"]).optional(), penumbra_scatter: z.number().min(0).max(2).optional(), scatter: z.boolean().optional(), scatter_width: z.number().min(0.2).max(3).optional() }),
    run: (a, ctx) => guard(ctx, async () => {
      const r = await apply(ctx, "render.skin_model", a);
      return ok(`skin ${r.skin?.model} penumbra_scatter ${r.skin?.penumbra_scatter}`, ctx, "command", { data: r });
    }),
  }),
  defineTool({
    name: "render.set_colour_output", risk: "edit", scopes: ["Scene"],
    description: "Display encoding for every character shader: srgb (exact IEC sRGB, one curve for face/eyes/body/garments) or legacy (per-shader curves).",
    schema: z.object({ output: z.enum(["srgb", "legacy"]) }),
    run: (a, ctx) => guard(ctx, async () => {
      const r = await apply(ctx, "render.colour", a);
      return ok(`output ${r.colour?.output}`, ctx, "command", { data: r });
    }),
  }),
  defineTool({
    name: "render.rotate_light_rig", risk: "edit", scopes: ["Scene"],
    description: "Rotate the whole key/fill/rim rig about the vertical axis (degrees; 180 = back light).",
    schema: z.object({ yaw_deg: z.number().min(-180).max(180) }),
    run: (a, ctx) => guard(ctx, async () => {
      const r = await apply(ctx, "render.light_rig", a);
      return ok(`light rig yaw ${r.yaw_deg}`, ctx, "command", { data: r });
    }),
  }),
  defineTool({
    name: "render.capture", risk: "read", scopes: ["*"],
    description: "Capture the viewport (or full editor) as PNG exactly as rendered. Returns the file path.",
    schema: z.object({ name: z.string().regex(/^[A-Za-z0-9_-]{1,40}$/), region: z.enum(["viewport", "full"]).default("viewport") }),
    run: (a, ctx) => guard(ctx, async () => {
      await ctx.studio.idle(60000);
      const c = await ctx.studio.capture(a.name, a.region);
      ctx.state.lastCapture = c.file;
      return ok(`captured ${c.file} (${c.width}x${c.height})`, ctx, "read", { artifacts: [c.file], data: c });
    }),
  }),
  defineTool({
    name: "render.turntable", risk: "read", scopes: ["Scene"],
    description: "Capture N viewport frames orbiting the character (camera yaw steps).",
    schema: z.object({ frames: z.number().int().min(2).max(12).default(4), name: z.string().regex(/^[A-Za-z0-9_-]{1,30}$/).default("turntable") }),
    run: (a, ctx) => guard(ctx, async () => {
      const cam0 = (await ctx.studio.state()).camera;
      const files: string[] = [];
      for (let i = 0; i < a.frames; ++i) {
        await ctx.studio.call("cmd.camera", { yaw: ((cam0.yaw + (360 * i) / a.frames + 180) % 360) - 180 });
        await ctx.studio.idle(20000);
        files.push((await ctx.studio.capture(`${a.name}_${i}`)).file);
      }
      await ctx.studio.call("cmd.camera", { yaw: cam0.yaw });
      return ok(`${files.length} turntable frames`, ctx, "mixed", { artifacts: files });
    }),
  }),
];

// ------------------------------------------------------------------------------------------------ project
const projectTools: ToolDef[] = [
  defineTool({
    name: "project.save", risk: "edit", scopes: ["*"],
    description: "Save the character project (bundle directory). Without dir: the current bundle. Overwriting a different existing project needs approval.",
    schema: z.object({ dir: z.string().optional() }),
    needsApproval: (a, ctx) => {
      if (!a.dir) return null;
      if (!insideRoots(a.dir, ctx.approvedRoots)) return `save outside the approved project roots: ${a.dir}`;
      return pathExistsNonEmpty(a.dir) ? `overwrite existing project ${a.dir}` : null;
    },
    run: (a, ctx) => guard(ctx, async () => {
      if (a.dir && !insideRoots(a.dir, ctx.approvedRoots)) throw new BridgeError("PATH_NOT_ALLOWED", `${a.dir} is outside the approved roots`);
      const r = await ctx.studio.call("studio.save_project", a.dir ? { dir: path.resolve(a.dir) } : {});
      return ok(`saved to ${r.dir} (${r.files.length} files)`, ctx, "command", { data: r });
    }),
  }),
  defineTool({
    name: "project.load", risk: "destructive", scopes: ["*"],
    description: "Load a character project, replacing the current character (needs approval).",
    schema: z.object({ dir: z.string() }),
    needsApproval: (a) => `replace the current character with ${a.dir}`,
    run: (a, ctx) => guard(ctx, async () => {
      if (!insideRoots(a.dir, ctx.approvedRoots)) throw new BridgeError("PATH_NOT_ALLOWED", `${a.dir} is outside the approved roots`);
      const r = await ctx.studio.call("studio.load_project", { dir: path.resolve(a.dir) }, 120000);
      await ctx.studio.idle(150000);
      return ok(`loaded ${r.dir}`, ctx, "command", { data: r });
    }),
  }),
  defineTool({
    name: "project.export_glb", risk: "export", scopes: ["*"],
    description: "Export glTF binary. 'redistributable' = garments+accessories only (no FLAME/SMPL geometry). 'research' = full character, rig and animation: FLAME/SMPL research-only licence, never commercial (needs approval).",
    schema: z.object({ mode: z.enum(["redistributable", "research"]) }),
    needsApproval: (a) => (a.mode === "research" ? "export FLAME/SMPL-derived geometry under a non-commercial research licence" : null),
    run: (a, ctx) => guard(ctx, async () => {
      const r = await ctx.studio.call("cmd.export_glb", { mode: a.mode === "research" ? 1 : 0, acknowledge_research_licence: a.mode === "research" }, 120000);
      return ok(`exported ${a.mode} glb: ${r.file} (${r.bytes} bytes; ${r.licence})`, ctx, "command", { data: r, artifacts: [r.file] });
    }),
  }),
  defineTool({
    name: "project.validate_export", risk: "read", scopes: ["*"],
    description: "Validate an exported .glb with the independent validator (pipeline/validate_glb.py: container, accessors, skin, animation, licence tags).",
    schema: z.object({ file: z.string().regex(/\.glb$/) }),
    run: (a, ctx) => guard(ctx, async () => {
      if (!insideRoots(a.file, ctx.approvedRoots)) throw new BridgeError("PATH_NOT_ALLOWED", `${a.file} is outside the approved roots`);
      const root = path.resolve(moduleDir(import.meta.url), "../../../..");
      const p = spawnSync(projectPython(root), [path.join(root, "pipeline/validate_glb.py"), path.resolve(a.file)], { encoding: "utf8", timeout: 120000 });
      const out = (p.stdout + p.stderr).slice(-3000);
      if (p.status !== 0) return { ok: false, summary: "validation failed", error: { code: "VALIDATION_FAILED", message: untrusted("validator", out, 1500) }, evidence: { path: "external", calls: [] } };
      return { ok: true, summary: "glb valid", data: { report: out }, evidence: { path: "external", calls: [] } };
    }),
  }),
];

// ------------------------------------------------------------------------------------------------ vision / images
const visionTools: ToolDef[] = [
  defineTool({
    name: "vision.inspect", risk: "external", scopes: ["*"],
    description: "Ask the configured vision model about a capture (or the last capture): describe the character, assess hairstyle/clothing fit/expression, or find UI layout issues. Returns observations with confidence; subjective.",
    schema: z.object({ question: z.string().min(4).max(600), files: z.array(z.string()).max(4).optional(), kind: z.enum(["describe", "hairstyle", "clothing_fit", "expression", "ui_issue", "compare"]).default("describe") }),
    run: (a, ctx) => guard(ctx, async () => {
      if (!ctx.vision) throw new BridgeError("VISION_UNAVAILABLE", "no image-capable vision model is configured (VISION_MODEL / DEEPSEEK_API_KEY)");
      if (!visionAllowed()) throw new BridgeError("VISION_NOT_PERMITTED", "sending renders to a cloud vision model is not allowed (FB_CLOUD_VISION=allow, or use a local vision model)");
      const files = a.files?.length ? a.files : ctx.state.lastCapture ? [String(ctx.state.lastCapture)] : [];
      if (!files.length) throw new BridgeError("NO_IMAGE", "capture first (render.capture)");
      for (const f of files) if (!insideRoots(f, ctx.approvedRoots) || !fs.existsSync(f) || !/[\\/]captures[\\/][^\\/]+\.png$/.test(f)) throw new BridgeError("PATH_NOT_ALLOWED", `image ${f} is not an editor capture`);
      const r = await ctx.vision.inspect(files, `Task (${a.kind}): ${a.question}`, ctx.signal);
      return { ok: true, summary: untrusted("vision-model", r.summary, 800), data: { ...r, summary: undefined, note: "model observation, not ground truth" }, evidence: { path: "external", calls: [] } };
    }),
  }),
  defineTool({
    name: "image.generate_reference", risk: "external", scopes: ["*"],
    description: "Generate 2D reference images (concept, hairstyle, outfit, material, character) with the configured image provider. 2D references only: they are NOT 3D assets and NOT FaceBuilder renders. Provenance is recorded.",
    schema: z.object({ kind: z.enum(["concept", "hairstyle", "outfit", "material", "character"]), prompt: z.string().min(8).max(1000), n: z.number().int().min(1).max(3).default(1) }),
    needsApproval: (a) => `send a prompt to the external image service and spend credits (${a.n} image${a.n > 1 ? "s" : ""})`,
    run: (a, ctx) => guard(ctx, async () => {
      if (!ctx.images) throw new BridgeError("IMAGE_PROVIDER_UNAVAILABLE", "no image provider configured (IMAGE_API_KEY / OPENAI_API_KEY)");
      const imgs = await ctx.images.generate(a.prompt, a.n, path.join(ctx.outDir, "generated"), ctx.provenanceFile, a.kind, ctx.signal);
      return { ok: true, summary: `${imgs.length} reference image(s) (2D, reference only)`, data: imgs, artifacts: imgs.map((i) => i.file), evidence: { path: "external", calls: [] } };
    }),
  }),
];

// ------------------------------------------------------------------------------------------------ custom parts & SkinGen from scratch
const PART_KINDS = ["hair", "eye", "ear", "eyebrows", "nose", "lips", "teeth", "skin", "body", "garment", "head"] as const;
const SKIN_LAYER_KINDS = ["base_tone", "pores", "freckles", "moles", "blush", "under_eye", "lip_vermilion", "age_lines", "blemish", "body_hair"] as const;
const partTools: ToolDef[] = [
  defineTool({
    name: "part.create_scratch", risk: "edit", scopes: ["*"],
    description: "Build any character part from scratch without presets (hair, eye, ear, eyebrows, nose, lips, teeth, skin, body, garment, head) with optional procedural/morph parameters.",
    schema: z.object({
      kind: z.enum(PART_KINDS),
      params: z.record(z.string(), z.any()).optional(),
    }),
    run: (a, ctx) => guard(ctx, async () => {
      const r = await apply(ctx, "part.create_scratch", { kind: a.kind, ...(a.params ? { params: a.params } : {}) });
      if (a.kind === "hair") await ctx.studio.waitFor("/hair/busy", "eq", false, 150000);
      return ok(`created ${a.kind} from scratch (target ${r.target_model})`, ctx, "command", { data: r });
    }),
  }),
  defineTool({
    name: "part.save_asset", risk: "edit", scopes: ["*"],
    description: "Save the current custom/scratch-built part into the reusable Custom Parts library so it can be dragged or fitted onto FLAME or SMPL.",
    schema: z.object({ kind: z.enum(PART_KINDS), name: z.string().min(1).max(64) }),
    run: (a, ctx) => guard(ctx, async () => {
      const r = await apply(ctx, "part.save_asset", a);
      return ok(`saved custom ${a.kind} '${r.name}' (${r.id}) for ${r.target_model}`, ctx, "command", { data: r });
    }),
  }),
  defineTool({
    name: "part.list_assets", risk: "read", scopes: ["*"],
    description: "List saved custom part assets in the library (optionally filtered by kind).",
    schema: z.object({ kind: z.enum(PART_KINDS).optional() }),
    run: (a, ctx) => guard(ctx, async () => {
      const r = await apply(ctx, "part.list_assets", a.kind ? { kind: a.kind } : {});
      return ok(`${r.count} custom part asset(s)`, ctx, "read", { data: r });
    }),
  }),
  defineTool({
    name: "part.fit_asset", risk: "edit", scopes: ["*"],
    description: "Fit a saved custom part asset onto FLAME (head/facial/hair/skin) or SMPL (body/garment) and resynchronize colliders.",
    schema: z.object({ id: z.string().min(1), kind: z.enum(PART_KINDS).optional(), respect_locks: z.boolean().default(true) }),
    run: (a, ctx) => guard(ctx, async () => {
      const r = await apply(ctx, "part.fit_asset", a as any);
      if (r.kind === "hair") await ctx.studio.waitFor("/hair/busy", "eq", false, 150000);
      return ok(`fitted '${r.name}' onto ${r.target_model}`, ctx, "command", { data: r });
    }),
  }),
  defineTool({
    name: "skin.look", risk: "edit", scopes: ["Face", "Body"],
    description: "Tone and surface of the face skin. values {field: number}; read names, ranges and current values with action=list. On a head built from photos photo_marks sets the strength of the moles, pimples and freckles found on the photo (0 none, 1 as seen, 2 double) and photo_skin=1 shows the projected photograph instead of the clean generated skin.",
    schema: z.object({ action: z.enum(["list", "set"]).default("set"), values: z.record(z.string(), z.number()).optional() }),
    run: (a, ctx) => guard(ctx, async () => {
      if (a.action === "list" || !a.values) {
        const c = await ctx.studio.call("cmd.catalog");
        return ok(`${c.skin_fields.length} skin fields`, ctx, "read", { data: c.skin_fields });
      }
      const r = await apply(ctx, "skin.look", { values: a.values });
      return ok(`skin: ${Object.keys(a.values).join(", ")}`, ctx, "command", { data: r });
    }),
  }),
  defineTool({
    name: "face.brow", risk: "edit", scopes: ["Face", "Hair"],
    description: "Eyebrow strands: shape, density, hair length, thickness, colour, curve, lift and stray hairs. values {\"brow.<field>\": number}; read names and ranges with action=list. brow.photoShape=1 places and combs the hairs as the photo shows them, 0 uses the generic arch.",
    schema: z.object({ action: z.enum(["list", "set"]).default("set"), values: z.record(z.string(), z.number()).optional() }),
    run: (a, ctx) => guard(ctx, async () => {
      if (a.action === "list" || !a.values) {
        const c = await ctx.studio.call("cmd.catalog");
        return ok(`${c.brow_fields.length} brow fields`, ctx, "read", { data: c.brow_fields });
      }
      const r = await apply(ctx, "face.brow", { values: a.values });
      return ok(`brows: ${Object.keys(a.values).join(", ")}`, ctx, "command", { data: r });
    }),
  }),
  defineTool({
    name: "skin.layer", risk: "edit", scopes: ["Face", "Body"],
    description: "Edit SkinGen procedural layered skin from scratch: add/update/remove/reset_scratch layers (pores, freckles, moles, blush, under_eye, lip_vermilion, age_lines, blemish, body_hair), set base_tone RGB, and sync to SMPL body.",
    schema: z.object({
      action: z.enum(["add", "update", "remove", "reset_scratch", "sync_body"]).default("update"),
      id: z.string().optional(),
      kind: z.enum(SKIN_LAYER_KINDS).optional(),
      name: z.string().optional(),
      visible: z.boolean().optional(),
      locked: z.boolean().optional(),
      opacity: z.number().min(0).max(1).optional(),
      scale: z.number().min(0.2).max(3).optional(),
      seed: z.number().int().min(1).max(999).optional(),
      color: z.tuple([z.number(), z.number(), z.number()]).optional(),
      base_tone: z.tuple([z.number(), z.number(), z.number()]).optional(),
      sync_body: z.boolean().optional(),
    }),
    run: (a, ctx) => guard(ctx, async () => {
      const r = await apply(ctx, "skin.layer", a as any);
      return ok(`SkinGen ${a.action}: ${r.layers?.length ?? 0} layer(s), body sync=${r.sync_body}`, ctx, "command", { data: r });
    }),
  }),
];

// ------------------------------------------------------------------------------------------------ photo -> character (Phase 20)
// Typed pipeline commands (photo.build / photo.status on the bridge): 1-4 LOCAL photos of one person -> FLAME head,
// photo skin, real-scan ears and scan micro-detail. The photos are read from disk by the editor and never leave the
// machine; the tool only passes their paths.
export const photoTools: ToolDef[] = [
  defineTool({
    name: "photo.build_character", risk: "destructive", scopes: ["Character"],
    description: "Build the character's head from local photos of one person (front required; left / right profiles improve the side shape and ears; a photo from behind measures the hair there). Replaces the current head when done (~3-6 min with side photos: they are parsed and fitted too; runs in the background); then call photo.status once, it waits for the build.",
    schema: z.object({
      front: z.string().describe("path to the front photo (.jpg/.png)"),
      left: z.string().optional(), right: z.string().optional(), back: z.string().optional().describe("the back of the head"),
      gender: z.enum(["auto", "female", "male"]).default("auto"),
    }),
    needsApproval: (a) => `replaces the current head with one reconstructed from ${a.left || a.right ? "the photo views" : "the front photo"}`,
    run: (a, ctx) => guard(ctx, async () => {
      const r = await ctx.studio.call("photo.build", { front: a.front, ...(a.left ? { left: a.left } : {}), ...(a.right ? { right: a.right } : {}), ...(a.back ? { back: a.back } : {}), gender: a.gender });
      return ok(`photo build started (${r.note ?? "poll photo.status"})`, ctx, "command", { data: r });
    }),
  }),
  defineTool({
    name: "photo.status", risk: "read", scopes: ["*"],
    description: "Progress of a photo -> character build: busy / completed / ok / error and the adopted head. Waits for a running " +
      "build to finish (up to wait_s, default 420 s) before answering, so one call is enough: do not poll it in a loop.",
    schema: z.object({ wait_s: z.number().min(0).max(600).default(420).describe("seconds to wait for a running build to finish (0 = answer now)") }),
    run: (a, ctx) => guard(ctx, async () => {
      // one blocking call instead of a model round-trip per poll (a polling agent spent its whole call budget on a 4 min build)
      if (a.wait_s > 0) {
        try { await ctx.studio.waitFor("/photo/busy", "eq", false, a.wait_s * 1000); } catch { /* still running: report it */ }
      }
      const r = await ctx.studio.call("photo.status");
      const msg = r.busy ? "photo build running" : r.completed ? (r.ok ? "photo build finished; head adopted" : `photo build failed: ${r.error}`) : "no photo build this session";
      return ok(msg, ctx, "read", { data: r });
    }),
  }),
  // face.fit.*: the reconstruction's own evidence. A build runs with photo.build_character / photo.status (the fit
  // itself, its gates and the keep-the-better-result rule live in pipeline/photo_to_character.py); these read the
  // fitter's report and score a build with the independent evaluator (tools/identity_eval.py), locally.
  defineTool({
    name: "face.fit.inspect", risk: "read", scopes: ["*"],
    description: "The last photo build's fitting report: landmark RMS, the multi-view (profile) fit residuals, the cranium " +
      "silhouette stage (before/after error, accepted or rejected by its gate) and whether the side photos were used.",
    schema: z.object({}),
    run: (_a, ctx) => guard(ctx, async () => {
      const st = await ctx.studio.call("photo.status");
      if (!st.meta || !fs.existsSync(st.meta)) throw new BridgeError("NO_BUILD", "no finished photo build this session (photo.build_character first)");
      const m = JSON.parse(fs.readFileSync(st.meta, "utf8"));
      const dir = path.dirname(st.meta);
      const mv = m.multiview ?? {};
      const data = {
        build_dir: dir, ok: m.ok, lmk_rms_px: m.lmk_rms_px, iod_px: m.iod_px, focal_px: m.focal_px,
        side_views_used: Array.isArray(mv.views) ? mv.views.length : 0,
        side_residual_px: mv.views ? { before: mv.side_residual_rms_before_px, after: mv.side_residual_rms_after_px } : null,
        cranium: mv.cranium ?? null, auto_aligned: fs.existsSync(path.join(dir, "align", "alignment.json")),
      };
      const cr = data.cranium?.accepted === undefined ? "cranium stage not run" : data.cranium.accepted ? "cranium fit accepted" : "cranium fit rejected by its gate";
      return ok(`fit: landmark RMS ${Number(m.lmk_rms_px).toFixed(1)} px, ${data.side_views_used} side view(s), ${cr}`, ctx, "read", { data });
    }),
  }),
  defineTool({
    name: "face.fit.validate", risk: "read", scopes: ["*"],
    description: "Score a photo build with the independent evaluator: re-detected front landmarks per region, face-outline and " +
      "width error, profile contour and cranium outline per side photo (normalised by eye span / face height). Default: the last build.",
    schema: z.object({ build_dir: z.string().optional().describe("a photo build folder (default: the last build)") }),
    run: (a, ctx) => guard(ctx, async () => {
      let dir = a.build_dir;
      if (!dir) {
        const st = await ctx.studio.call("photo.status");
        if (!st.meta) throw new BridgeError("NO_BUILD", "no photo build this session");
        dir = path.dirname(st.meta);
      } else if (!insideRoots(dir, ctx.approvedRoots)) throw new BridgeError("PATH_NOT_ALLOWED", `${dir} is outside the approved roots`);
      const align = path.join(dir, "align");
      if (!fs.existsSync(path.join(align, "alignment.json"))) throw new BridgeError("NO_OBSERVATIONS", "the build has no side-view observations (built from the front photo only)");
      const root = path.resolve(moduleDir(import.meta.url), "../../../..");
      const out = path.join(dir, "eval.json");
      const p = spawnSync(projectPython(root), [path.join(root, "tools/identity_eval.py"), dir, align, "--json", out], { encoding: "utf8", timeout: 300000 });
      if (p.status !== 0 || !fs.existsSync(out)) return { ok: false, summary: "evaluation failed", error: { code: "EVAL_FAILED", message: untrusted("evaluator", (p.stderr || "").slice(-1500), 1500) }, evidence: { path: "external", calls: [] } };
      const rep = JSON.parse(fs.readFileSync(out, "utf8"));
      return { ok: true, summary: "build scored (lower is better; overlays in <build>/eval/)", data: { summary: rep.summary, report: out }, evidence: { path: "external", calls: [] } };
    }),
  }),
  defineTool({
    name: "face.fit.compare", risk: "read", scopes: ["*"],
    description: "Compare two scored builds (face.fit.validate first): per-metric change and which build is better. Lower errors are better; " +
      "a build is only called better if no metric got clearly worse.",
    schema: z.object({ before_dir: z.string(), after_dir: z.string() }),
    run: (a, ctx) => guard(ctx, async () => {
      for (const d of [a.before_dir, a.after_dir]) if (!insideRoots(d, ctx.approvedRoots)) throw new BridgeError("PATH_NOT_ALLOWED", `${d} is outside the approved roots`);
      const load = (d: string) => {
        const f = path.join(d, "eval.json");
        if (!fs.existsSync(f)) throw new BridgeError("NOT_SCORED", `${d} has no eval.json (run face.fit.validate on it)`);
        return JSON.parse(fs.readFileSync(f, "utf8")).summary as Record<string, number | null>;
      };
      const b = load(a.before_dir), c = load(a.after_dir);
      const rows: Record<string, { before: number; after: number; change: number }> = {};
      let better = 0, worse = 0;
      for (const k of Object.keys(b)) {
        const x = b[k], y = c[k];
        if (typeof x !== "number" || typeof y !== "number" || k.endsWith("bias_px")) continue;
        const ex = k.endsWith("pct") ? Math.abs(x) : x, ey = k.endsWith("pct") ? Math.abs(y) : y;
        rows[k] = { before: x, after: y, change: ey - ex };
        if (ey < ex * 0.95 - 1e-4) better++;
        else if (ey > ex * 1.10 + 1e-3) worse++;
      }
      const verdict = worse === 0 && better > 0 ? "after is better" : better === 0 && worse > 0 ? "before is better" : worse === 0 ? "no clear change" : "mixed: review the overlays";
      return ok(`${verdict} (${better} metrics improved, ${worse} worse)`, ctx, "read", { data: { verdict, metrics: rows } });
    }),
  }),
];

// ------------------------------------------------------------------------------------------------ manual groom (XGen-style)
// Typed groom.* commands (app/src/GroomOps.cpp): the same functions the Groom panel's buttons call. Edits regenerate the
// strands asynchronously; every editing tool waits for /hair/busy to fall before answering.
const groomPos = z.object({
  az_deg: z.number().min(-360).max(360).optional().describe("head azimuth: 0 face (+z), 90 subject's left (+x), 180 back, -90 right"),
  el_deg: z.number().min(-90).max(90).optional().describe("elevation above the head's equator (0 ear level, 90 crown)"),
  point: z.array(z.number()).optional().describe("[x, y, z] head space, metres"),
  screen: z.array(z.number()).optional().describe("[u, v] viewport 0..1, top-left origin"),
});
const rgb = z.array(z.number().min(0).max(1)).min(3).max(3).describe("[r, g, b], 0 to 1");
const groomDesc = z.string().min(1).max(64).optional().describe("description name (default: the active one)");
async function groomCall(ctx: ToolContext, op: string, args: Record<string, unknown>) {
  const clean = Object.fromEntries(Object.entries(args).filter(([, v]) => v !== undefined));
  const r = await apply(ctx, op, clean);
  if (r.regenerating !== false) await ctx.studio.waitFor("/hair/busy", "eq", false, 150000);
  return r;
}
async function groomSummary(ctx: ToolContext) {
  const st = await ctx.studio.state();
  return { strands: st.hair?.strands, groom: st.hair?.groom };
}

export const groomTools: ToolDef[] = [
  defineTool({
    name: "groom.begin", risk: "edit", scopes: ["Hair"],
    description: "Enter manual (guide) groom mode. from=style converts a hairstyle into editable guides plus matching modifiers (curl, clumps, frizz, volume, pigment): the hairstyle on the head, or a built-in one named by style (groom.presets lists them) - the realistic way to start. from=empty starts a blank groom. Afterwards edit descriptions, guides and modifiers, like XGen.",
    schema: z.object({
      from: z.enum(["empty", "style"]).default("empty"),
      style: z.string().min(1).max(64).optional().describe("built-in hairstyle to start from (with from=style), e.g. long_straight_layered, wavy_shoulder, long_curly, short_afro"),
      name: z.string().min(1).max(64).optional(),
      spacing_cm: z.number().min(0.8).max(8).optional().describe("guide spacing when converting a style"),
      reset: z.boolean().optional().describe("discard an existing manual groom document (default: only when not already in groom mode)"),
    }),
    run: (a, ctx) => guard(ctx, async () => {
      const r = await groomCall(ctx, "groom.begin", a as any);
      return ok(`manual groom started (${r.guides ?? 0} guides)`, ctx, "command", { data: { ...r, ...(await groomSummary(ctx)) } });
    }),
  }),
  defineTool({
    name: "groom.state", risk: "read", scopes: ["Hair"],
    description: "Manual groom document: descriptions (kind, density, length, width, pigment, modifiers, guide count, mask/region painted), active description, last build stats and warnings.",
    schema: z.object({ verbose: z.boolean().default(false) }),
    run: (a, ctx) => guard(ctx, async () => ok("groom read", ctx, "read", { data: await apply(ctx, "groom.state", { verbose: a.verbose }) })),
  }),
  defineTool({
    name: "groom.exit", risk: "edit", scopes: ["Hair"],
    description: "Leave manual groom mode and return to the procedural style builder (the groom document is kept and can be resumed with groom.begin).",
    schema: z.object({}),
    run: (_a, ctx) => guard(ctx, async () => { await groomCall(ctx, "groom.exit", {}); return ok("back to the style builder", ctx, "command"); }),
  }),
  defineTool({
    name: "groom.description", risk: "edit", scopes: ["Hair"],
    description: "Manage descriptions (one fibre type each: scalp head hair, brows, lashes, custom). add / select / remove, or set fields: density (strands per cm2; per cm along guides), count (total strands, XGen-style, e.g. 150000 for a full head: sets density from the description's eligible area, computed now - no generate needed; the reply's count_diagnostics give area, expected strands and whether the point budget would drop any), area (surface | near_guides | along_guides), near_radius_mm, seed, max_strands, cv_count, length_scale, width_mm, stiffness, simulate, visible, eumelanin 0..14, pheomelanin 0..6, pigment_variation, highlight_fraction, highlight_eumelanin, highlight_pheomelanin, volume_mm 0..40 (root lift / body), hairline_softness 0..1 (fine short hairs at the hairline), collection, name. length_scale and width_mm also take an XGen-style per-strand expression string (e.g. width_mm 'rand(0.05, 0.09)', length_scale 'lerp(0.6, 1.0, smoothstep(0.1, 0.6, root_v))', width_mm 'value * rand(0.8, 1.2)') - per-hair variation avoids a CG look; check one first with groom.expression; a number removes it.",
    schema: z.object({
      action: z.enum(["add", "select", "remove", "set"]),
      kind: z.enum(["scalp", "brows", "lashes", "custom"]).optional().describe("for add"),
      name: z.string().min(1).max(64).optional().describe("new name (add) or the description to select/remove"),
      collection: z.string().min(1).max(64).optional(),
      description: groomDesc.describe("for set: the description to edit (default active)"),
      values: z.record(z.string(), z.union([z.number(), z.boolean(), z.string()])).optional().describe("for set: {field: value}"),
    }),
    run: (a, ctx) => guard(ctx, async () => {
      const args: Record<string, unknown> = { kind: a.kind, name: a.name, collection: a.collection, description: a.description, values: a.values };
      if (a.action === "set") delete args.name;
      const r = await groomCall(ctx, `groom.description.${a.action}`, args);
      return ok(`description ${a.action}: ${r.description ?? r.removed ?? ""}`, ctx, "command", { data: { ...r, ...(await groomSummary(ctx)) } });
    }),
  }),
  defineTool({
    name: "groom.guides", risk: "edit", scopes: ["Hair"],
    description: "Edit guide curves of a description. auto (pattern scalp_grid | brows | lashes from face landmarks; replaces by default), add (one guide at a position), add_row (count guides between from and to), delete, set_length (length_cm or scale), normalize, rebuild (cv_count), mirror (from left|right), sculpt (brush comb|length|cut|smooth|puff|grab|part|pinch|scissors at center; comb and grab use direction + distance_cm; part opens a parting, pinch gathers a lock, scissors cut where the brush touches), pin (ids | center + radius_cm | all, on true/false: brushes leave pinned guides alone), move_cv (id, cv, to [x,y,z] | delta_cm [dx,dy,dz]), list. Flows: down, back, forward, left, right, up, out, radial, lateral.",
    schema: z.object({
      action: z.enum(["auto", "add", "add_row", "delete", "set_length", "normalize", "rebuild", "mirror", "sculpt", "pin", "move_cv", "list"]),
      description: groomDesc,
      pattern: z.enum(["scalp_grid", "brows", "lashes"]).optional(),
      replace: z.boolean().optional(),
      spacing_cm: z.number().min(0.6).max(8).optional(),
      count: z.number().int().min(2).max(200).optional(),
      position: groomPos.optional().describe("add: root position"),
      from: z.union([groomPos, z.enum(["left", "right"])]).optional().describe("add_row: start position; mirror: source side"),
      to: z.union([groomPos, z.array(z.number())]).optional().describe("add_row: end position; move_cv: [x, y, z]"),
      center: groomPos.optional().describe("sculpt: brush centre"),
      length_cm: z.number().min(0.1).max(90).optional(),
      length_end_cm: z.number().min(0.1).max(90).optional(),
      scale: z.number().min(0.05).max(5).optional(),
      flow: z.enum(["down", "back", "forward", "left", "right", "up", "out", "radial", "lateral"]).optional(),
      lift: z.number().min(0).max(1).optional(),
      bend_cm: z.number().min(0).max(80).optional(),
      cv_count: z.number().int().min(2).max(64).optional(),
      ids: z.union([z.array(z.number().int()), z.literal("all")]).optional(),
      id: z.number().int().optional(),
      cv: z.number().int().optional(),
      delta_cm: z.array(z.number()).optional(),
      brush: z.enum(["comb", "length", "cut", "smooth", "puff", "grab", "part", "pinch", "scissors"]).optional(),
      on: z.boolean().optional().describe("pin: true pins, false frees"),
      all: z.boolean().optional().describe("pin: every guide"),
      radius_cm: z.number().min(0.2).max(30).optional(),
      strength: z.number().min(0).max(1).optional(),
      direction: z.enum(["down", "back", "forward", "left", "right", "up", "out", "radial", "lateral"]).optional(),
      distance_cm: z.number().min(0).max(40).optional(),
      symmetry: z.boolean().optional(),
    }),
    run: (a, ctx) => guard(ctx, async () => {
      const { action, position, ...rest } = a as any;
      const args: Record<string, unknown> = { ...rest, ...(position ?? {}) };
      if (action === "list") return ok("guides listed", ctx, "read", { data: await apply(ctx, "groom.guide.list", { description: a.description }) });
      const r = await groomCall(ctx, `groom.guide.${action}`, args);
      const n = r.added ?? r.changed ?? r.deleted ?? r.mirrored ?? (Array.isArray(r.ids) ? r.ids.length : r.id !== undefined ? 1 : 0);
      return ok(`guides ${action}: ${n} (description has ${r.guides ?? "?"} guides)`, ctx, "command", { data: { ...r, guide: undefined, ...(await groomSummary(ctx)) } });
    }),
  }),
  defineTool({
    name: "groom.modifier", risk: "edit", scopes: ["Hair"],
    description: "Modifier stack of a description (applied in order). add type clump (clump 0..1, density clumps/cm2, variance, use_guides true = one clump per guide like XGen clump maps from guides, clump_scale ramp), noise (magnitude_cm, frequency, correlation, preserve_length, magnitude_scale ramp), cut (amount, random), curl (radius_mm, period_cm per turn or count turns, coherence 0..1 = how much neighbouring strands coil together into ringlets (default 0.75; 0 = every strand on its own, a wiry net), group_mm ringlet size, curl_scale ramp; wavy ~8 mm / 5 cm, curly ~5 mm / 2 cm, coily ~2.5 mm / 0.9 cm; raise cv_count to 60-90), frizz (magnitude_mm, frequency, fraction of strands, flyaways fraction, frizz_scale ramp); set values; clump, magnitude_cm, amount, radius_mm, period_cm and magnitude_mm also accept a per-strand expression string (XGen style: 'rand(lo, hi)', 'value * rand(0.8, 1.2)', 'region_id == 1 ? 0.3 : value'; see groom.expression); remove; move to index. Ramps are [[pos, value], ...] root->tip.",
    schema: z.object({
      action: z.enum(["add", "set", "remove", "move"]),
      description: groomDesc,
      type: z.enum(["clump", "noise", "cut", "curl", "frizz"]).optional(),
      name: z.string().min(1).max(64).optional().describe("modifier name (set/remove/move; optional for add)"),
      index: z.number().int().min(0).optional(),
      values: z.record(z.string(), z.any()).optional(),
    }),
    run: (a, ctx) => guard(ctx, async () => {
      const r = await groomCall(ctx, `groom.modifier.${a.action}`, a as any);
      return ok(`modifier ${a.action}: ${r.modifier?.name ?? r.removed ?? a.name ?? ""}`, ctx, "command", { data: { ...r, ...(await groomSummary(ctx)) } });
    }),
  }),
  defineTool({
    name: "groom.paint", risk: "edit", scopes: ["Hair"],
    description: "Paint maps of a description. mask: where strands grow (paint value 0..1 | erase | smooth at center with radius_cm; fill value; clear = everywhere). region: region ids for clean partings (paint region id at center; split = left/right halves at offset_cm; clear).",
    schema: z.object({
      map: z.enum(["mask", "region"]),
      action: z.enum(["paint", "fill", "clear", "split"]),
      description: groomDesc,
      center: groomPos.optional(),
      radius_cm: z.number().min(0.1).max(30).optional(),
      mode: z.enum(["paint", "erase", "smooth"]).optional(),
      value: z.number().min(0).max(1).optional(),
      strength: z.number().min(0).max(1).optional(),
      region: z.number().int().min(0).max(255).optional(),
      offset_cm: z.number().min(-10).max(10).optional(),
    }),
    run: (a, ctx) => guard(ctx, async () => {
      if ((a.map === "mask" && a.action === "split") || (a.map === "region" && a.action === "fill"))
        return { ok: false, summary: `${a.map} has no ${a.action}`, error: { code: "INVALID_ARGUMENTS", message: `${a.map}.${a.action} does not exist`, recovery: "mask: paint/fill/clear; region: paint/split/clear" }, evidence: { path: "command", calls: ctx.studio.resetEvidence() } };
      const { map, action, ...rest } = a as any;
      const r = await groomCall(ctx, `groom.${map}.${action}`, rest);
      return ok(`${map} ${action}${r.vertices !== undefined ? ` (${r.vertices} vertices)` : ""}`, ctx, "command", { data: { ...r, ...(await groomSummary(ctx)) } });
    }),
  }),
  defineTool({
    name: "groom.tint", risk: "edit", scopes: ["Hair"],
    description: "Dye part of the groom (streaks, tips of a fringe, an accent colour): paint a colour on the scalp at center with radius_cm; every hair rooted there takes it. erase takes the dye off there, clear takes all of it off. The natural colour outside is unchanged.",
    schema: z.object({
      action: z.enum(["paint", "clear"]), description: groomDesc,
      center: groomPos.optional(), color: rgb.optional(), amount: z.number().min(0).max(1).optional(), radius_cm: z.number().min(0.1).max(30).optional(),
      strength: z.number().min(0).max(1).optional(), erase: z.boolean().optional(), symmetry: z.boolean().optional(),
    }),
    run: (a, ctx) => guard(ctx, async () => {
      const { action, ...rest } = a as any;
      const r = await groomCall(ctx, `groom.tint.${action}`, action === "clear" ? { description: a.description } : rest);
      return ok(`hair tint ${action}${r.vertices !== undefined ? ` (${r.vertices} vertices)` : ""}`, ctx, "command", { data: r });
    }),
  }),
  defineTool({
    name: "groom.width_ramp", risk: "edit", scopes: ["Hair"],
    description: "Strand width along the fibre, root (pos 0) to tip (pos 1), as a multiplier of width_mm: keys [[pos, value], ...], values 0..1.5.",
    schema: z.object({ description: groomDesc, keys: z.array(z.array(z.number()).min(2).max(2)).min(2).max(16) }),
    run: (a, ctx) => guard(ctx, async () => {
      const r = await groomCall(ctx, "groom.width_ramp", a as any);
      return ok("width ramp set", ctx, "command", { data: r });
    }),
  }),
  defineTool({
    name: "groom.presets", risk: "read", scopes: ["Hair"],
    description: "Built-in hairstyles that groom.begin (from=style, style=<name>) can start a guide groom from.",
    schema: z.object({}),
    run: (_a, ctx) => guard(ctx, async () => { const r = await apply(ctx, "groom.presets", {}); return ok(`${r.styles?.length ?? 0} hairstyles`, ctx, "read", { data: r }); }),
  }),
  defineTool({
    name: "groom.render", risk: "edit", scopes: ["Hair"],
    description: "Hair strand shading (live, no regeneration, every groom): specular 0..3, roughness 0.1..0.9, cuticle_tilt_deg 0..10 (highlight shift), self_shadow 0..2, width_scale 0.3..3, sky_sheen 0..1.5, lock_opacity 0..1, and the layers scalp_layer / volume_layer / lock_ribbons (true/false). Without values: read the current settings.",
    schema: z.object({ values: z.record(z.string(), z.union([z.number(), z.boolean()])).optional() }),
    run: (a, ctx) => guard(ctx, async () => {
      const r = await apply(ctx, "groom.render", { values: a.values ?? {} });
      return ok(a.values ? `render: ${Object.keys(a.values).join(", ")}` : "render settings read", ctx, a.values ? "command" : "read", { data: r.render });
    }),
  }),
  defineTool({
    name: "groom.settings", risk: "edit", scopes: ["Hair"],
    description: "Manual groom build settings: point_budget 100000..8000000 (total render points; strands past it are dropped and reported as budget_dropped in groom.state; default 5000000 keeps a 60k-strand long curly groom whole) and tip_lighten 0..1. Regenerates. Without values: read them.",
    schema: z.object({ point_budget: z.number().int().min(100000).max(8000000).optional(), tip_lighten: z.number().min(0).max(1).optional() }),
    run: (a, ctx) => guard(ctx, async () => {
      const values: Record<string, number> = {};
      if (a.point_budget !== undefined) values.point_budget = a.point_budget;
      if (a.tip_lighten !== undefined) values.tip_lighten = a.tip_lighten;
      const r = await groomCall(ctx, "groom.settings", { values });
      return ok(Object.keys(values).length ? `settings: ${Object.keys(values).join(", ")}` : "settings read", ctx, Object.keys(values).length ? "command" : "read", { data: r });
    }),
  }),
  defineTool({
    name: "groom.expression", risk: "read", scopes: ["Hair"],
    description: "Check a per-strand groom expression before using it, without changing the groom. key: length_scale | width_mm | clump | magnitude_cm | amount | radius_mm | period_cm | magnitude_mm. text: the expression. Functions: rand(lo, hi), clamp, lerp, min, max, abs, sin, cos, pow, noise(x[, y[, z]]) (smooth, 0..1), smoothstep, floor, sqrt; operators + - * / < <= > >= == != && || ! and c ? a : b. Variables per strand: strand_id, guide_id, root_u (around the head, 0 = front, 0.25 = model's left, 0.5 = back), root_v (0 = lowest root / nape, 1 = crown), length (cm), normalized_length (0..1), region_id, seed, value (the attribute's plain value; pass value to preview with it). Returns valid / the error with its character position, and min / mean / max over 512 sample strands (clamped to the attribute's range).",
    schema: z.object({ key: z.string(), text: z.string().max(512), value: z.number().optional(), seed: z.number().int().min(0).max(1000000).optional() }),
    run: (a, ctx) => guard(ctx, async () => {
      const r = await apply(ctx, "groom.expression.check", a as any);
      const e = r.expression ?? {};
      return ok(`${a.key} = ${a.text}: ${Number(e.min).toFixed(3)}..${Number(e.max).toFixed(3)} (mean ${Number(e.mean).toFixed(3)})`, ctx, "read", { data: e });
    }),
  }),
  defineTool({
    name: "groom.inspect", risk: "read", scopes: ["Hair"],
    description: "Audit the generated groom without changing it: roots by distance to the head's natural hairline (inside, 0..-3 mm, ... below -20 mm), face_strays (strands laying points on skin more than below_hairline_mm below the hairline, within skin_mm of it; points_inside_head should be 0), the longest point-to-point segment (a jump of several cm means a broken strand), guides whose control points run inside the head, and a sample of the face strays. Use it after generate to check a hairline or a strand problem the viewport shows.",
    schema: z.object({ below_hairline_mm: z.number().min(0).max(200).optional(), skin_mm: z.number().min(0.5).max(50).optional(), samples: z.number().int().min(0).max(50).optional() }),
    run: (a, ctx) => guard(ctx, async () => {
      const r = await apply(ctx, "groom.inspect", { samples: 8, ...a } as any);
      const d = r.inspect ?? {};
      const fs = d.face_strays ?? {};
      return ok(`${d.strands ?? 0} strands; face strays ${fs.strands ?? 0} (${fs.points_inside_head ?? 0} points inside the head); longest segment ${Number(d.longest_segment_mm ?? 0).toFixed(1)} mm; guides inside the head ${d.guides?.penetrating?.length ?? 0}`, ctx, "read", { data: d });
    }),
  }),
  defineTool({
    name: "groom.generate", risk: "edit", scopes: ["Hair"],
    description: "Regenerate the strands (primitives) of every visible description from the guides now and report the counts.",
    schema: z.object({}),
    run: (_a, ctx) => guard(ctx, async () => {
      await groomCall(ctx, "groom.generate", {});
      const st = await apply(ctx, "groom.state", {});
      return ok(`generated ${st.build?.strands ?? "?"} strands`, ctx, "command", { data: st });
    }),
  }),
  defineTool({
    name: "groom.file", risk: "edit", scopes: ["Hair"],
    description: "Save the manual groom document under a name (cache/grooms/<name>.json), or load one (enters groom mode and regenerates).",
    schema: z.object({ action: z.enum(["save", "load"]), name: z.string().regex(/^[A-Za-z0-9_\-]{1,48}$/) }),
    run: (a, ctx) => guard(ctx, async () => {
      const r = await groomCall(ctx, `groom.${a.action}`, { name: a.name });
      return ok(`groom ${a.action === "save" ? "saved" : "loaded"}: ${a.name}`, ctx, "command", { data: { ...r, path: undefined } });
    }),
  }),
];

// ------------------------------------------------------------------------------------------------ appearance
// Photo-measured appearance (docs/appearance/*): the photo build writes the facial-hair layer, the hair measurements and
// the source photos into its character_meta.json; these tools read that evidence, edit the real renderer state through
// typed ops (hair.set_region, face.beard, render.colour) and score renders with the same measurement code as the photos
// (pipeline/hair_analysis.py, pipeline/facial_hair.py, tools/appearance_eval.py), locally.
const REPO_ROOT = () => path.resolve(moduleDir(import.meta.url), "../../../..");
async function photoMeta(ctx: ToolContext): Promise<{ meta: any; file: string }> {
  const st = await ctx.studio.call("photo.status");
  if (!st.meta || !fs.existsSync(st.meta)) throw new BridgeError("NO_BUILD", "no finished photo build this session (photo.build_character first)");
  return { meta: JSON.parse(fs.readFileSync(st.meta, "utf8")), file: st.meta };
}
function runPy(script: string, args: string[], timeoutMs = 300000): any {
  const root = REPO_ROOT();
  const p = spawnSync(projectPython(root), [path.join(root, script), ...args], { encoding: "utf8", timeout: timeoutMs, maxBuffer: 32 << 20 });
  if (p.status !== 0) throw new BridgeError("ANALYSIS_FAILED", untrusted("analysis", (p.stderr || "").slice(-1200), 1200));
  const out = p.stdout.trim();
  const j = out.lastIndexOf("\n{") >= 0 ? out.slice(out.lastIndexOf("\n{") + 1) : out.slice(out.indexOf("{"));
  return JSON.parse(j);
}
async function captureAt(ctx: ToolContext, name: string, yaw: number, target: number[]): Promise<string> {
  await ctx.studio.call("cmd.camera", { yaw, pitch: 0, dist: 0.7, fov: 34, target });
  await new Promise((r) => setTimeout(r, 2500));
  const r = await ctx.studio.call("studio.capture_viewport", { name });
  return r.file as string;
}
const REGION_SCHEMA = z.object({
  top: z.object({ length_cm: z.number().min(0.5).max(65).optional(), volume: z.number().min(0).max(2).optional() }).optional(),
  sides: z.object({ length_cm: z.number().min(0.5).max(65).optional(), volume: z.number().min(0).max(2).optional(),
    taper: z.number().min(0).max(1).optional(), taper_height_deg: z.number().min(-30).max(40).optional() }).optional(),
  back: z.object({ length_cm: z.number().min(0.5).max(65).optional() }).optional(),
  curl: z.object({ pattern: z.number().min(0.5).max(4.15).optional(), radius_scale: z.number().min(0.3).max(2.5).optional(),
    short_damping: z.number().min(0).max(1).optional(), coherence: z.number().min(0).max(1).optional() }).optional(),
  part: z.object({ type: z.enum(["none", "center", "side"]), offset: z.number().min(-1).max(1).optional() }).optional(),
  hairline_mm: z.number().min(-12).max(12).optional(),
  density: z.number().min(0.2).max(2).optional(),
  root_lift: z.number().min(0).max(1).optional(),
});
async function setRegion(ctx: ToolContext, args: Record<string, unknown>) {
  const r = await apply(ctx, "hair.set_region", args);
  if (r.regenerating) await ctx.studio.waitFor("/hair/busy", "eq", false, 150000);
  return r;
}
const appearanceTools: ToolDef[] = [
  defineTool({
    name: "hair.set_region", risk: "edit", scopes: ["Hair"],
    description: "Region-based hairstyle edit: top {length_cm, volume 0..2}, sides {length_cm, volume 0..2, taper 0..1 (sides/back run down to " +
      "clipper length below the taper line), taper_height_deg -30..40}, back {length_cm}, curl {pattern 1 straight..4 coily, radius_scale, " +
      "short_damping 0..1 (short curls lie flat), coherence 0..1 (curl clumping)}, part {type none|center|side, offset}, hairline_mm -12..12 " +
      "(+ raises the front hairline), density, root_lift. Example short tapered sides with a curly top: top {length_cm 7, volume 1.2}, " +
      "sides {length_cm 2, volume 0.4, taper 0.7}, curl {pattern 3.2, short_damping 0.8}. Waits for the groom to regenerate.",
    schema: REGION_SCHEMA,
    run: (a, ctx) => guard(ctx, async () => {
      const r = await setRegion(ctx, a as Record<string, unknown>);
      return ok(`hair regions set (${Object.keys(r.applied ?? {}).join(", ")})`, ctx, "command", { data: { applied: r.applied } });
    }),
  }),
  defineTool({
    name: "hair.inspect_hairline", risk: "read", scopes: ["Hair"],
    description: "The photo's measured hairline and hair silhouette (forehead height, temple recession, crown height, widths, back/top " +
      "extent from the side photos, bald or not; IOD units) next to the groom's current region fields. No camera change.",
    schema: z.object({}),
    run: (_a, ctx) => guard(ctx, async () => {
      const { meta } = await photoMeta(ctx);
      const spec = (await ctx.studio.state()).hair?.spec ?? {};
      const keys = ["hairlineOffsetMm", "lengthTopCm", "lengthSideCm", "lengthBackCm", "taper", "taperHeightDeg", "sideVolume", "crownVolume",
        "curlPattern", "shortCurlDamping", "rootLift", "bulk"];
      const groom = Object.fromEntries(keys.map((k) => [k, spec[k]]));
      const hp = meta.hair_photo ?? {};
      const f = hp.front ?? {};
      const msg = f.bald ? "photo: bald" : f.hairline_h !== undefined ? `photo: forehead ${Number(f.hairline_h).toFixed(2)} IOD, crown ${Number(f.top_h).toFixed(2)} IOD` : "photo hair not measured";
      return ok(msg, ctx, "read", { data: { photo: hp, groom } });
    }),
  }),
  defineTool({
    name: "hair.fit_silhouette", risk: "edit", scopes: ["Hair"],
    description: "Fit the hairstyle's regions to the photo by analysis by synthesis: renders the front and side at a fixed camera, measures the " +
      "hair exactly as on the photos and searches a bounded set of top/side/back lengths, taper, crown/side volume and the hairline offset. " +
      "Keeps the best candidate only if it beats the starting groom; reports every candidate (rejected ones included). Never moves the face, " +
      "skin or camera fit. A bald photo sets the head bald instead.",
    schema: z.object({ max_candidates: z.number().int().min(2).max(30).default(14) }),
    run: (a, ctx) => guard(ctx, async () => {
      const { meta, file } = await photoMeta(ctx);
      const hp = meta.hair_photo ?? {};
      if (hp.front?.bald) {
        await apply(ctx, "hair.set_bald", { bald: true });
        return ok("photo is bald: hair hidden", ctx, "command", { data: { photo: hp } });
      }
      if (!hp.front || hp.front.hairline_h === undefined) throw new BridgeError("NO_HAIR_EVIDENCE", "the build has no measured photo hair (front photo without parsable hair)");
      await apply(ctx, "hair.set_bald", { bald: false });
      const cam0 = (await ctx.studio.state()).camera;
      const T = (await ctx.studio.call("cmd.camera", { view: "face" })).camera.target as number[];
      const target = [T[0], T[1] + 0.02, T[2]];
      const spec0 = (await ctx.studio.state()).hair?.spec ?? {};
      const cur: Record<string, number> = { lengthTopCm: spec0.lengthTopCm, lengthSideCm: spec0.lengthSideCm, lengthBackCm: spec0.lengthBackCm,
        taper: spec0.taper ?? 0, crownVolume: spec0.crownVolume ?? 1, sideVolume: spec0.sideVolume ?? 1, hairlineOffsetMm: spec0.hairlineOffsetMm ?? 0 };
      const toRegion = (p: Record<string, number>) => ({ top: { length_cm: p.lengthTopCm, volume: p.crownVolume },
        sides: { length_cm: p.lengthSideCm, volume: p.sideVolume, taper: p.taper }, back: { length_cm: p.lengthBackCm }, hairline_mm: p.hairlineOffsetMm });
      let n = 0;
      const history: any[] = [];
      const evalP = async (p: Record<string, number>) => {
        await setRegion(ctx, toRegion(p));
        const fr = await captureAt(ctx, `hairfit_${n}_front`, 0, target);
        const sd = await captureAt(ctx, `hairfit_${n}_side`, 90, target);
        n++;
        const rep = runPy("tools/appearance/hair_score.py", ["--photo-metrics", file, "--render-front", fr, "--render-side", sd]);
        const sc = rep.score?.total ?? 99;
        history.push({ params: { ...p }, score: sc, terms: rep.score?.terms });
        return sc;
      };
      const best0 = await evalP(cur);
      let best = best0, bestP = { ...cur };
      const steps: [string, number[], number, number][] = [
        ["lengthTopCm", [0.7, 1.4], 0.5, 65], ["crownVolume", [-0.3, 0.3], 0, 2], ["lengthSideCm", [0.6, 1.5], 0.5, 65],
        ["taper", [0.35, -0.35], 0, 1], ["sideVolume", [-0.3, 0.3], 0, 2], ["hairlineOffsetMm", [-3, 3], -12, 12], ["lengthBackCm", [0.7, 1.4], 0.5, 65]];
      for (const [k, deltas, lo, hi] of steps) {
        for (const d of deltas) {
          if (n >= a.max_candidates) break;
          const p = { ...bestP };
          p[k] = Math.min(hi, Math.max(lo, k.startsWith("length") ? p[k] * d : p[k] + d));
          if (Math.abs(p[k] - bestP[k]) < 1e-3) continue;
          const sc = await evalP(p);
          if (sc < best - 0.01) { best = sc; bestP = p; break; }
        }
      }
      await setRegion(ctx, toRegion(bestP));
      if (cam0) await ctx.studio.call("cmd.camera", { yaw: cam0.yaw, pitch: cam0.pitch, dist: cam0.dist });
      const accepted = best < best0 - 0.01;
      for (const h of history) h.status = h.score === best && accepted ? "best" : "rejected";
      return ok(accepted ? `hair fit: error ${best0.toFixed(3)} -> ${best.toFixed(3)} over ${n} renders` : `hair fit: no candidate beat the start (${best0.toFixed(3)}); groom kept`,
        ctx, "command", { data: { start: best0, best, accepted, params: bestP, history } });
    }),
  }),
  defineTool({
    name: "beard.inspect", risk: "read", scopes: ["Character", "Hair"],
    description: "Facial hair measured on the photo (detected or not, coverage per region: moustache, chin, jaw, cheeks; colour as melanin; " +
      "estimated length and grey share) next to the rendered beard's parameters, including whether the photo coverage map drives it.",
    schema: z.object({}),
    run: (_a, ctx) => guard(ctx, async () => {
      const { meta } = await photoMeta(ctx);
      const b = (await ctx.studio.state()).beard ?? {};
      const fh = meta.facial_hair ?? {};
      const msg = fh.detected ? `photo: facial hair, peak coverage ${fh.peak_region_coverage}, ~${fh.length_mm_est} mm, grey ${fh.gray_est}` : "photo: no facial hair";
      return ok(msg, ctx, "read", { data: { photo: fh, beard: b } });
    }),
  }),
  defineTool({
    name: "beard.from_photo", risk: "edit", scopes: ["Character", "Hair"],
    description: "Re-apply the photo's facial hair: the coverage map drives follicle density (photoCoverage 1), and colour, length and grey " +
      "share come from the photo estimates. Use after manual beard edits to return to the measured beard, or to clear it when the photo has none.",
    schema: z.object({}),
    run: (_a, ctx) => guard(ctx, async () => {
      const { meta } = await photoMeta(ctx);
      const fh = meta.facial_hair ?? {};
      if (!fh.detected) {
        await apply(ctx, "face.beard", { enabled: false });
        return ok("photo has no facial hair: clean shaven", ctx, "command", { data: { photo: fh } });
      }
      const values: Record<string, number> = { photoCoverage: 1, moustache: 1, chin: 1, cheeks: 1, sideburns: 1, neck: 1, jawBandMm: 0, cheekLineMm: 12 };
      const put = (k: string, v: unknown, lo: number, hi: number) => { if (typeof v === "number") values[k] = Math.min(hi, Math.max(lo, v)); };
      put("lengthMm", fh.length_mm_est, 0.5, 30); put("eumelanin", fh.eumelanin_est, 0.5, 12); put("pheomelanin", fh.pheomelanin_est, 0, 4);
      put("gray", fh.gray_est, 0, 1); put("density", fh.density_est, 0.2, 2); put("shadow", fh.shadow_est, 0, 1);
      const r = await apply(ctx, "face.beard", { enabled: true, values });
      return ok(`beard from photo: ${values.lengthMm ?? "?"} mm, grey ${values.gray ?? 0}`, ctx, "command", { data: { applied: r.applied } });
    }),
  }),
  defineTool({
    name: "skin.inspect_colour", risk: "read", scopes: ["Character"],
    description: "Skin colour of the render vs the front photo on the same four regions (cheeks, forehead, nose): CIELAB lightness, chroma " +
      "ratio, hue shift and CIEDE2000. Frames a front portrait for the measurement and restores the camera.",
    schema: z.object({}),
    run: (_a, ctx) => guard(ctx, async () => {
      const { meta } = await photoMeta(ctx);
      const front = meta.source_photos?.front;
      if (!front || !fs.existsSync(front)) throw new BridgeError("NO_PHOTO", "the build does not record its front photo");
      const cam0 = (await ctx.studio.state()).camera;
      const T = (await ctx.studio.call("cmd.camera", { view: "face" })).camera.target as number[];
      await ctx.studio.call("cmd.camera", { yaw: 0, pitch: 0, dist: 0.55, fov: 30, target: [T[0], T[1] + 0.02, T[2]] });
      await new Promise((r) => setTimeout(r, 2500));
      const cap = (await ctx.studio.call("studio.capture_viewport", { name: "skin_inspect" })).file as string;
      if (cam0) await ctx.studio.call("cmd.camera", { yaw: cam0.yaw, pitch: cam0.pitch, dist: cam0.dist });
      const rep = runPy("tools/appearance_eval.py", ["skin", front, cap]);
      const m = rep.mean ?? rep.summary ?? {};
      return ok(`skin vs photo: dE00 ${Number(m.dE00).toFixed(1)}, dL ${Number(m.dL).toFixed(1)}, chroma x${Number(m.C_ratio).toFixed(2)}`, ctx, "read", { data: rep });
    }),
  }),
  defineTool({
    name: "skin.set_display_mapping", risk: "edit", scopes: ["Character"],
    description: "Display mapping of every character shader: 'calibrated' (default; hue-preserving tone map, skin keeps its hue and chroma) " +
      "or 'legacy' (per-channel ACES: skin turns yellower and desaturated). For comparisons; the calibrated mapping is the measured fix.",
    schema: z.object({ tone_map: z.enum(["calibrated", "legacy"]) }),
    run: (a, ctx) => guard(ctx, async () => {
      const r = await apply(ctx, "render.colour", { tone_map: a.tone_map });
      return ok(`display mapping ${a.tone_map}`, ctx, "command", { data: r });
    }),
  }),
  defineTool({
    name: "appearance.inspect", risk: "read", scopes: ["*"],
    description: "Every photo-measured appearance layer of the current photo build in one report: facial hair, hair measurements, skin " +
      "provenance map (observed / inferred under hair / unobserved), the beard and hair state and the display mapping.",
    schema: z.object({}),
    run: (_a, ctx) => guard(ctx, async () => {
      const { meta, file } = await photoMeta(ctx);
      const st = await ctx.studio.state();
      const feat = await apply(ctx, "render.features", {});
      return ok("appearance layers", ctx, "read", { data: { meta: file, facial_hair: meta.facial_hair, hair_photo: meta.hair_photo,
        beard: st.beard, hair_spec: st.hair?.spec, hair_visible: st.hair?.visible, display: { tone_map: feat.tone_map, head_shader: feat.head_shader } } });
    }),
  }),
];

// Detail tools (app/src/DetailOps.cpp): the same typed commands as the Eyes, Feature, Pose, Wardrobe and marker panels.
const nums = z.record(z.string(), z.number());
const limbSide = z.enum(["left", "right", "both"]).default("both").describe("the character's own left / right");
const digit = z.object({ curl: z.number().min(-0.25).max(1).optional(), spread: z.number().min(-15).max(25).optional().describe("degrees"),
  bend: z.array(z.number().min(-60).max(90)).min(3).max(3).optional().describe("extra degrees at [knuckle, middle joint, end joint]") });
const detail = (ctx: ToolContext, op: string, a: object) => apply(ctx, op, Object.fromEntries(Object.entries(a).filter(([, v]) => v !== undefined)));
const limbArgs = {
  side: limbSide, pose: z.string().max(40).optional(), amount: z.number().min(0).max(1).optional().describe("how far towards the pose, default 1"),
  shape: nums.optional(), reset: z.enum(["shape", "pose", "all"]).optional(), copy_from: z.enum(["left", "right"]).optional().describe("copy shape and pose of this side to the other"),
  save_pose: z.string().max(40).optional().describe("keep the resulting pose under this name"), delete_pose: z.string().max(40).optional(),
};
export const detailTools: ToolDef[] = [
  defineTool({
    name: "face.eye_motion", risk: "edit", scopes: ["Character", "Animation"],
    description: "Live eyes: off, idle (small jumps, short looks away, blinks) or pointer (follow the mouse). A live view, not part of the saved pose; for a fixed gaze use face.control (eye.look.side, eye.look.up).",
    schema: z.object({ mode: z.enum(["off", "idle", "pointer"]), blinks: z.boolean().optional() }),
    run: (a, ctx) => guard(ctx, async () => ok(`eye motion ${a.mode}`, ctx, "command", { data: await detail(ctx, "face.eye_motion", a) })),
  }),
  defineTool({
    name: "face.eyelashes", risk: "edit", scopes: ["Character"],
    description: "Eyelashes as single hairs. style: none, natural, short_fine, sparse, ... (studio.catalog section=detail). values: upper_length_mm 2..16, lower_length_mm 0..10, thickness 0.4..2.5, curl, sweep, flare, clumping, melanin, redness, dye 0..1, density 0.3..2, roughness 0.1..1. dye_color colours them.",
    schema: z.object({ style: z.string().max(40).optional(), values: nums.optional(), dye_color: rgb.optional(), enabled: z.boolean().optional() }),
    run: (a, ctx) => guard(ctx, async () => ok("eyelashes set", ctx, "command", { data: await detail(ctx, "face.lashes", a) })),
  }),
  defineTool({
    name: "face.makeup", risk: "edit", scopes: ["Character"],
    description: "Makeup painted on this face. foundation: none | natural. eyes: none, thin_liner, soft_smokey, full_thin_liner, cat_eye, panda_smudge, dramatic_smudge, double_mod, classic_bar. blush: none, angled, apple, low_sweep, high_curve. lips: none, natural, hollywood, cupid. values 0..1 (studio.catalog section=detail: makeup_fields): foundation_intensity, foundation_roughness, concealer, eye_roughness, eye_opacity, eye_edge, eye_line_strength, eye_metalness, blush_intensity, blush_roughness, lip_roughness (0.12..0.75, low = gloss), lip_opacity, lip_metalness. colors, screen RGB 0..1: foundation_color, eye_primary (powder), eye_secondary (line), blush_color, lip_color. foundation_match true uses the person's own skin colour. look default puts on a light everyday look, look none takes everything off. For a natural lip tint without makeup keep lips none.",
    schema: z.object({ look: z.enum(["default", "none"]).optional(), foundation: z.enum(["none", "natural"]).optional(),
      eyes: z.enum(["none", "thin_liner", "soft_smokey", "full_thin_liner", "cat_eye", "panda_smudge", "dramatic_smudge", "double_mod", "classic_bar"]).optional(),
      blush: z.enum(["none", "angled", "apple", "low_sweep", "high_curve"]).optional(), lips: z.enum(["none", "natural", "hollywood", "cupid"]).optional(),
      values: nums.optional(), colors: z.record(z.string(), rgb).optional(), foundation_match: z.boolean().optional(), reset: z.boolean().optional() }),
    run: (a, ctx) => guard(ctx, async () => ok(a.look === "none" ? "makeup removed" : "makeup set", ctx, "command", { data: await detail(ctx, "face.makeup", a) })),
  }),
  defineTool({
    name: "face.smile_style", risk: "edit", scopes: ["Character", "Animation"],
    description: "How this person smiles, and mouth previews. values (studio.catalog section=detail: smile_fields) set the style. preview inspect | smile | laugh only shows it (inspect parts the lips so the teeth can be seen; none ends it); apply smile | laugh puts it into the saved pose. Tooth shape itself: character.set_morph teeth.* (lengthPct, worn, gapMm, crowding, canineMm, gumLineMm, lowerShiftMm, archWidthMm ...).",
    schema: z.object({ values: nums.optional(), preview: z.enum(["none", "inspect", "smile", "laugh"]).optional(), inspect_jaw_deg: z.number().min(4).max(24).optional(),
      apply: z.enum(["smile", "laugh"]).optional(), amount: z.number().min(0).max(1.2).optional(), reset: z.boolean().optional() }),
    run: (a, ctx) => guard(ctx, async () => ok(a.apply ? `${a.apply} applied to the pose` : a.preview ? `mouth preview: ${a.preview}` : "smile style set", ctx, "command", { data: await detail(ctx, "face.smile", a) })),
  }),
  defineTool({
    name: "face.teeth", risk: "edit", scopes: ["Character"],
    description: "Teeth of this person. preset: natural, front_pair, spaced, pointed, uneven, rounded, worn. values (studio.catalog section=detail: tooth_fields): lengthPct, sizePct, archWidthMm, frontPairMm, roundness, spacingMm, gapMm, canineMm, crowding, worn, overbiteMm, upperProtrusionMm (overjet), upperShiftMm, upperDropMm (how much of the upper teeth a smile shows), lowerShiftMm, gumLineMm. whiteness 0.6..1.5, gloss 0.3..2, gum_tone 0.5..1.5, plaque 0..1, and colours. preview inspect | smile | laugh shows them without changing the pose.",
    schema: z.object({ preset: z.enum(["natural", "front_pair", "spaced", "pointed", "uneven", "rounded", "worn"]).optional(), values: nums.optional(),
      whiteness: z.number().min(0.6).max(1.5).optional(), gloss: z.number().min(0.3).max(2).optional(), gum_tone: z.number().min(0.5).max(1.5).optional(), plaque: z.number().min(0).max(1).optional(),
      teeth_color: rgb.optional(), gum_color: rgb.optional(), plaque_color: rgb.optional(), preview: z.enum(["none", "inspect", "smile", "laugh"]).optional(), reset: z.boolean().optional() }),
    run: (a, ctx) => guard(ctx, async () => ok("teeth set", ctx, "command", { data: await detail(ctx, "face.teeth", a) })),
  }),
  defineTool({
    name: "face.list_markers", risk: "read", scopes: ["Character"],
    description: "Named points on the face (nose tip, cheekbones, chin, lips, ...) with their offset in millimetres and whether they are pinned.",
    schema: z.object({}),
    run: (_a, ctx) => guard(ctx, async () => { const r = await detail(ctx, "face.markers", { action: "list" }); return ok(`${r.markers?.length ?? 0} markers`, ctx, "read", { data: r }); }),
  }),
  defineTool({
    name: "face.edit_marker", risk: "edit", scopes: ["Character"],
    description: "Local face sculpting in exact millimetres. move a marker to offset_mm (from the original face) or by_mm (from now); [x, y, z]: x to the character's left, y up, z out of the face. reach_mm is how far the change spreads, stabilise keeps the neighbouring markers in place, symmetric does both sides. pin / unpin, restore one or restore_all (also removes brush sculpting), add at a mesh vertex, remove.",
    schema: z.object({ action: z.enum(["move", "restore", "restore_all", "pin", "unpin", "add", "remove"]), marker: z.string().max(64).optional().describe("marker id from face.list_markers"),
      offset_mm: z.array(z.number().min(-30).max(30)).min(3).max(3).optional(), by_mm: z.array(z.number().min(-30).max(30)).min(3).max(3).optional(),
      reach_mm: z.number().min(4).max(80).optional(), smoothing: z.number().min(0).max(1).optional(), stabilise: z.boolean().optional(), symmetric: z.boolean().optional(),
      vertex: z.number().int().min(0).optional(), name: z.string().max(40).optional() }),
    run: (a, ctx) => guard(ctx, async () => ok(`marker ${a.action} ${a.marker ?? a.name ?? ""}`.trim(), ctx, "command", { data: await detail(ctx, "face.markers", a) })),
  }),
  defineTool({
    name: "body.hands", risk: "edit", scopes: ["Character", "Animation"],
    description: "Hands: pose (flat, relaxed, open, fist, point, thumbs_up, peace, ok, pinch, grip, claw, rock, or a saved one), single fingers, and shape values (size_pct, palm_width_pct, finger_length_pct, finger_width_pct, tip_taper, knuckle_mm, joint_mm, knuckle_crease, tendons, veins, ...; ranges in studio.catalog section=detail).",
    schema: z.object({ ...limbArgs, fingers: z.object({ all: digit.optional(), thumb: digit.optional(), index: digit.optional(), middle: digit.optional(), ring: digit.optional(), little: digit.optional() }).optional() }),
    run: (a, ctx) => guard(ctx, async () => ok(`hands (${a.side}) ${a.pose ?? "edited"}`, ctx, "command", { data: await detail(ctx, "body.hand", a) })),
  }),
  defineTool({
    name: "body.feet", risk: "edit", scopes: ["Character", "Animation"],
    description: "Feet: pose (flat, relaxed, curled, lifted, spread, forefoot, or a saved one), single toes, and shape values (size_pct, width_pct, toe_length_pct, big_toe_pct, arch_mm, instep_mm, heel_mm, ankle_mm, tendons, veins, ...; ranges in studio.catalog section=detail). Shoes hide them and hold the toes flat: take them off first (wardrobe.wear).",
    schema: z.object({ ...limbArgs, toes: z.object({ all: digit.optional(), big: digit.optional(), second: digit.optional(), third: digit.optional(), fourth: digit.optional(), little: digit.optional() }).optional() }),
    run: (a, ctx) => guard(ctx, async () => ok(`feet (${a.side}) ${a.pose ?? "edited"}`, ctx, "command", { data: await detail(ctx, "body.foot", a) })),
  }),
  defineTool({
    name: "body.nails", risk: "edit", scopes: ["Character"],
    description: "Finger and toe nails: shape, values (length_mm 0..25, width_pct, curve, polish, gloss, tip_white 0..1), polish color.",
    schema: z.object({ which: z.enum(["fingers", "toes", "both"]).default("fingers"), shape: z.string().max(24).optional(), values: nums.optional(), color: rgb.optional(), enabled: z.boolean().optional(), reset: z.boolean().optional() }),
    run: (a, ctx) => guard(ctx, async () => ok(`nails (${a.which}) set`, ctx, "command", { data: await detail(ctx, "body.nails", a) })),
  }),
  defineTool({
    name: "render.focus_limb", risk: "read", scopes: ["*"],
    description: "Move the camera close to a hand or a foot, for example before a capture.",
    schema: z.object({ part: z.enum(["left_hand", "right_hand", "left_foot", "right_foot"]) }),
    run: (a, ctx) => guard(ctx, async () => { await detail(ctx, "body.limb_focus", a); return ok(`camera on the ${a.part.replace("_", " ")}`, ctx, "command"); }),
  }),
  defineTool({
    name: "garment.fabric_state", risk: "read", scopes: ["Wardrobe"],
    description: "Fabric of the worn garments: names, regions (whole and pattern pieces), and the look of each.",
    schema: z.object({ garment: z.string().max(80).optional() }),
    run: (a, ctx) => guard(ctx, async () => ok("fabrics read", ctx, "read", { data: await detail(ctx, "fabric.state", a) })),
  }),
  defineTool({
    name: "garment.set_fabric_look", risk: "edit", scopes: ["Wardrobe"],
    description: "Look of a worn garment's cloth, for the whole garment or one region (pattern piece). preset: cotton, denim, jersey, wool, satin, silk, chiffon, velvet, corduroy, leather, net, lame. values: opacity, roughness, metalness, sheen, grain_deg, thread_mm, contrast, relief, pattern_scale_cm, pattern_angle_deg. weave and print by name (studio.catalog section=detail; print plaid: color and print_color are the two checks). color is the dye. Changes the look only; how the cloth hangs is garment physics.",
    schema: z.object({ garment: z.string().max(80).optional().describe("garment name; may be left out when only one is worn"), region: z.string().max(80).optional().describe("whole (default) or a region from garment.fabric_state"),
      preset: z.string().max(24).optional(), values: nums.optional(), weave: z.string().max(24).optional(), print: z.string().max(24).optional(), color: rgb.optional(), print_color: rgb.optional(),
      reset: z.boolean().optional(), reset_all: z.boolean().optional() }),
    run: (a, ctx) => guard(ctx, async () => { const r = await detail(ctx, "fabric.set", a); return ok(`${r.garment} (${r.region}): fabric set`, ctx, "command", { data: r }); }),
  }),
  defineTool({
    name: "render.height_ruler", risk: "read", scopes: ["*"],
    description: "Show or hide the height ruler (centimetres) beside the body; returns the body height.",
    schema: z.object({ on: z.boolean() }),
    run: (a, ctx) => guard(ctx, async () => { const r = await detail(ctx, "view.ruler", a); return ok(`ruler ${a.on ? "on" : "off"}, height ${Number(r.height_cm ?? 0).toFixed(1)} cm`, ctx, "command", { data: r }); }),
  }),
  defineTool({
    name: "studio.detail_state", risk: "read", scopes: ["*"],
    description: "Current eyelashes, smile style, eye motion, hands, feet, nails and their measures in centimetres.",
    schema: z.object({}),
    run: (_a, ctx) => guard(ctx, async () => ok("detail state read", ctx, "read", { data: await detail(ctx, "detail.state", {}) })),
  }),
];

export const ALL_TOOLS: ToolDef[] = [...studioTools, ...photoTools, ...appearanceTools, ...characterTools, ...bodyTools, ...motionTools, ...hairTools, ...groomTools, ...detailTools, ...wardrobeTools, ...garmentTools, ...partTools, ...animationTools, ...renderTools, ...projectTools, ...visionTools];
export const toolByName = (n: string) => ALL_TOOLS.find((t) => t.name === n);
