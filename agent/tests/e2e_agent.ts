// Phase 18 agent end-to-end tests A-J against the REAL editor. The planner here is a ScriptedModel (deterministic, NOT an
// AI; provider "scripted", live=false); tool execution, bridge, UI events, rendering and state are real. Live-model runs
// are separate (tests/live_deepseek.ts) and only count when an authenticated provider is configured.
//   node dist/tests/e2e_agent.js [A B C ...]      -> artifacts/agent_tests/<X>/..., artifacts/agent_tests/report.json
import fs from "node:fs";
import path from "node:path";
import http from "node:http";
import { spawnSync } from "node:child_process";
import { launchEditor, Editor } from "./harness.js";
import { AgentRunner, REPO_ROOT } from "../src/api/runner.js";
import { ScriptedModel, Script, sequence } from "../src/models/scripted.js";
import { BridgeError } from "../src/bridge/client.js";
import { ImageProvider } from "../src/image/generate.js";
import { State } from "../src/graph/agentGraph.js";
import { projectPython } from "../src/platform.js";

type Check = { name: string; pass: boolean; detail?: unknown };
type Outcome = { test: string; pass: boolean; checks: Check[]; seconds: number; trace?: unknown; artifacts?: string[]; notes?: string[]; error?: string };
const REPORT = path.join(REPO_ROOT, "artifacts/agent_tests/report.json");

function check(checks: Check[], name: string, pass: boolean, detail?: unknown) { checks.push({ name, pass: !!pass, detail }); }
function trace(st: State | null) {
  return st?.toolLog.map((e) => ({ tool: e.name, ok: e.ok, code: e.code, path: e.path, ms: e.ms, summary: e.summary, approved: e.approved }));
}
const planTurn = (steps: string[]) => ({ text: steps.map((s, i) => `${i + 1}. ${s}`).join("\n") });
// plan first (plan node, no tools), then the tool turns, then a final text
function scripted(name: string, steps: string[], turns: Parameters<typeof sequence>[0], final: string) {
  return new ScriptedModel(`scripted-${name}`, sequence([planTurn(steps), ...turns], final));
}
async function runAgent(ed: Editor, model: ScriptedModel, text: string, approve: (r: any) => Promise<boolean> = async () => true, extra: any = {}) {
  const runner = new AgentRunner(ed.bridge, path.join(ed.out, "agent"));
  return runner.run(text, { model, approve, emit: (e) => fs.appendFileSync(path.join(ed.out, "events.jsonl"), JSON.stringify(e) + "\n"), ...extra });
}
function pngDiff(a: string, b: string): number {
  // mean absolute RGB difference (0-255) via Python/PIL (independent of the editor)
  const p = spawnSync(projectPython(REPO_ROOT), ["-c", `import sys;from PIL import Image,ImageChops,ImageStat;a=Image.open(sys.argv[1]).convert('RGB');b=Image.open(sys.argv[2]).convert('RGB').resize(a.size);print(sum(ImageStat.Stat(ImageChops.difference(a,b)).mean)/3)`, a, b], { encoding: "utf8" });
  return Number(p.stdout.trim());
}
async function st(ed: Editor) { return (await ed.bridge.call("studio.get_state")).state; }

// ------------------------------------------------------------------------------------------------------------- tests
const tests: Record<string, () => Promise<Outcome>> = {
  async A() {   // UI discovery, duplicates, scrolling
    const checks: Check[] = [];
    const ed = await launchEditor("A");
    try {
      const tree = await ed.bridge.call("studio.get_ui_tree", { limit: 2000 });
      fs.writeFileSync(path.join(ed.out, "ui_tree.json"), JSON.stringify(tree, null, 1));
      check(checks, "ui tree has >100 controls with roles/rects", tree.matched > 100 && tree.controls.every((c: any) => c.role && c.rect.length === 4), tree.matched);
      let amb: BridgeError | null = null;
      try { await ed.bridge.call("studio.click_control", { selector: "Hair" }); } catch (e) { amb = e as BridgeError; }
      check(checks, "duplicate label 'Hair' -> AMBIGUOUS_CONTROL with candidates", amb?.code === "AMBIGUOUS_CONTROL" && ((amb?.detail as any)?.candidates?.length ?? 0) >= 2,
            (amb?.detail as any)?.candidates?.map((c: any) => `${c.panel}/${c.role}`));
      const runner = new AgentRunner(ed.bridge, path.join(ed.out, "agent"));
      const model = scripted("A", ["Read the catalog", "Select Twin Braids through the internal command"], [
        { calls: [{ name: "studio__catalog", args: { section: "hair" } }] },
        { calls: [{ name: "hair__select_style", args: { style: "Twin Braids" } }] },
      ], "Selected Twin Braids.");
      const s = await runner.run("Select the Twin Braids hairstyle", { model, approve: async () => true });
      const insp = s.toolLog.find((e) => e.name === "studio.catalog");
      const state = await st(ed);
      check(checks, "hairstyle applied through the internal command (no UI events)", state.hair.spec.name === "double_dutch_braids" &&
            s.toolLog.every((e) => (e as any).evidence?.path !== "ui_event"), state.hair.spec.name);
      check(checks, "catalog read", s.toolLog[0]?.ok === true);
      const cap = await ed.bridge.call("studio.capture_screenshot", { name: "A_final" });
      return { test: "A", pass: checks.every((c) => c.pass), checks, seconds: 0, trace: trace(s), artifacts: [cap.file], notes: [`catalog: ${insp?.summary}`] };
    } finally { await ed.close(); }
  },

  async B() {   // hair: natural-language request -> tool calls -> internal commands -> groom -> verify
    const checks: Check[] = [];
    const ed = await launchEditor("B");
    try {
      // test-side face close-ups before/after (hair fills the frame); the agent's own captures stay in the full view
      const closeup = async (name: string) => {
        const cam = (await st(ed)).camera;
        await ed.bridge.call("cmd.camera", { view: "face" });
        await ed.bridge.call("studio.wait_for_idle", {});
        const f = (await ed.bridge.call("studio.capture_viewport", { name })).file;
        await ed.bridge.call("cmd.camera", { yaw: cam.yaw, pitch: cam.pitch, dist: cam.dist });
        await ed.bridge.call("cmd.camera", { view: "full" });
        return f as string;
      };
      const before = await closeup("B_before_face");
      const model = scripted("B", ["Select the shoulder-length Wavy Lob", "Increase wave/curl", "Dark brown pigment", "Raise the hairline slightly", "Capture the result"], [
        { calls: [{ name: "hair__select_style", args: { style: "Wavy Lob" } }, { name: "render__capture", args: { name: "B_lob_default" } }] },
        { calls: [{ name: "hair__set_groom", args: { values: [{ param: "Wave / Curl", value: 3.0 }, { param: "Hairline Height (mm)", value: 3 }] } }] },
        { calls: [{ name: "hair__set_colour", args: { values: [{ param: "Darkness (Eumelanin)", value: 8.5 }, { param: "Warmth / Auburn", value: 0.35 },
                                                                     { param: "Highlight Amount", value: 0.0 }] } }] },
        { calls: [{ name: "render__capture", args: { name: "B_after" } }] },
      ], "Shoulder-length curly dark-brown hair applied with a slightly raised hairline.");
      const s = await runAgent(ed, model, "Give this character a shoulder-length curly hairstyle, dark brown colour, and softer hairline.");
      const state = await st(ed);
      check(checks, "groom is wavy_shoulder", state.hair.spec.name === "wavy_shoulder", state.hair.spec.name);
      check(checks, "curl pattern 3 (curly)", Math.abs(state.hair.spec.curlPattern - 3.0) < 0.02, state.hair.spec.curlPattern);
      check(checks, "eumelanin set to 8.5", Math.abs(state.hair.spec.eumelanin - 8.5) < 0.05, state.hair.spec.eumelanin);
      // the Girl subject's default groom is 92% auburn highlight strands: a solid dark brown needs them off
      check(checks, "highlights off for a solid colour", (state.hair.spec.highlightFraction ?? 1) < 0.01, state.hair.spec.highlightFraction);
      check(checks, "all tool calls ok", s.toolLog.every((e) => e.ok), trace(s));
      check(checks, "every edit used an internal command (no UI events)", s.toolLog.filter((e) => e.name !== "render.capture").every((e) => e.path === "command"), s.toolLog.map((e) => `${e.name}:${e.path}`));
      const caps = s.toolLog.filter((e) => e.name === "render.capture").map((e) => e.artifacts?.[0] ?? "");
      const after = caps[caps.length - 1];
      const afterFace = await closeup("B_after_face");
      const d = pngDiff(before, afterFace);
      // hair pixels darker and less red after the pigment change (tools/hair_tone.py: non-backdrop pixels of the top band)
      const tone = (f: string) => spawnSync(projectPython(REPO_ROOT), [path.join(REPO_ROOT, "tools/hair_tone.py"), f], { encoding: "utf8" }).stdout.trim().split(" ").map(Number);
      const [l0, r0] = tone(caps[0]), [l1, r1] = tone(after);
      check(checks, "hair pigment shifts away from auburn after 'dark brown' (hair-pixel redness drops > 40%)", r1 < r0 * 0.6, { default_lob: { lum: l0, red: r0 }, after: { lum: l1, red: r1 } });
      check(checks, "rendered face close-up changed (mean |dRGB| > 1)", d > 1, d);
      return { test: "B", pass: checks.every((c) => c.pass), checks, seconds: 0, trace: trace(s), artifacts: [before, after ?? ""] };
    } finally { await ed.close(); }
  },

  async C() {   // face: smile, blink, gaze -> visible facial motion
    const checks: Check[] = [];
    const ed = await launchEditor("C");
    try {
      await ed.bridge.call("cmd.camera", { view: "face" });
      await ed.bridge.call("studio.wait_for_idle", {});
      const before = (await ed.bridge.call("studio.capture_viewport", { name: "C_before" })).file;
      const model = scripted("C", ["Apply a warm smile", "Close both eyelids partly", "Look to the side", "Capture a close-up"], [
        { calls: [{ name: "face__set_expression", args: { name: "Warm Smile" } }] },
        { calls: [{ name: "face__set_facs", args: { values: [{ au: "Blink Both (AU43)", value: 0.6 }] } }] },
        { calls: [{ name: "face__set_gaze", args: { yaw: 16, pitch: -4 } }] },
        { calls: [{ name: "face__capture_closeup", args: { name: "C_after" } }] },
      ], "Smile, half-closed lids and side gaze applied.");
      const s = await runAgent(ed, model, "Make a gentle smile, slightly lower the upper eyelids, and look to the left.");
      const e = (await st(ed)).expr;
      check(checks, "smile channels active", (e.smile ?? 0) > 0.05 || (e.facs ?? []).some((v: number) => v > 0.05), { smile: e.smile, facs: e.facs });
      check(checks, "blink 0.6", Math.abs(e.blink - 0.6) < 0.02, e.blink);
      check(checks, "gaze yaw 16 / pitch -4", Math.abs(e.eyeYaw - 16) < 0.2 && Math.abs(e.eyePitch + 4) < 0.2, [e.eyeYaw, e.eyePitch]);
      const after = s.toolLog.find((x) => x.name === "face.capture_closeup")?.artifacts?.[0];
      const d = after ? pngDiff(before, after) : 0;
      check(checks, "face close-up changed (mean |dRGB| > 0.5)", d > 0.5, d);
      check(checks, "all tool calls ok", s.toolLog.every((x) => x.ok), trace(s));
      return { test: "C", pass: checks.every((c) => c.pass), checks, seconds: 0, trace: trace(s), artifacts: [before, after ?? ""] };
    } finally { await ed.close(); }
  },

  async D() {   // Phase 19 garment engine: fabrics, a blouse + skirt designed with clo3d, fit, report, views, save
    const checks: Check[] = [];
    const ed = await launchEditor("D");
    try {
      const model = scripted("D", ["Fabric library", "Blouse + skirt", "Fit", "Report + front view", "Side view + save"], [
        { calls: [{ name: "garment__fabric", args: { action: "create", name: "Blue poplin", preset: "woven_blouse", rgb: [0.16, 0.35, 0.75] } },
                  { name: "garment__fabric", args: { action: "create", name: "Charcoal", preset: "cotton_jersey", rgb: [0.12, 0.13, 0.19] } }] },
        { calls: [{ name: "garment__add", args: { style: "revised_skirt", fabric: "fabric_3", layer: 0, parameters: { length: 0.55 } } },
                  { name: "garment__add", args: { style: "blouse", fabric: "fabric_2", layer: 1, parameters: { sleeveEase: 0.45 } } }] },
        { calls: [{ name: "garment__fit", args: { quality: "preview" } }] },
        { calls: [{ name: "garment__state", args: {} }, { name: "render__camera_view", args: { view: "Full" } }, { name: "render__capture", args: { name: "D_front" } }] },
        { calls: [{ name: "render__camera_view", args: { view: "3/4" } }, { name: "render__capture", args: { name: "D_side" } }, { name: "project__save", args: {} }] },
      ], "Blue blouse over a charcoal skirt, sewn and fitted by the garment engine; project saved.");
      const s = await runAgent(ed, model, "Design a blue blouse with roomier sleeves over a charcoal knee-length skirt, fit them, show front and side views, and save.");
      const gs = (await st(ed)).garments;
      const disp = gs?.displayed ?? [];
      const blouse = disp.find((g: any) => /blouse/i.test(g.name)), skirt = disp.find((g: any) => /skirt/i.test(g.name));
      check(checks, "blouse and skirt built and displayed by the garment engine", !!blouse && !!skirt && blouse.verts > 500 && skirt.verts > 300, disp);
      const near = (c: number[], rgb: number[]) => c.every((v, i) => Math.abs(v - rgb[i]) < 0.01);
      check(checks, "blouse fabric colour (0.16, 0.35, 0.75)", blouse && near(blouse.color, [0.16, 0.35, 0.75]), blouse?.color);
      check(checks, "skirt fabric colour (0.12, 0.13, 0.19)", skirt && near(skirt.color, [0.12, 0.13, 0.19]), skirt?.color);
      const v = (await ed.bridge.call("garment.state")).outfit.garments.find((g: any) => g.garmentKind === "blouse");
      const se = (await ed.bridge.call("garment.view", { instance: v?.instanceId })).garment.parameters.find((p: any) => p.name === "sleeveEase");
      check(checks, "style parameter set through the engine (sleeveEase 0.45)", Math.abs((se?.value ?? 0) - 0.45) < 1e-4, se);
      const h = (await ed.bridge.call("studio.get_scene_hierarchy")).scene.objects[0].children.find((k: any) => k.type === "garments").items;
      const sk = h.find((g: any) => /skirt/i.test(g.name)), bl = h.find((g: any) => /blouse/i.test(g.name));
      // GarmentEngine isLoose(): every garment except underwear (briefs / boxer_briefs) is XPBD cloth. A half-circle skirt
      // and a woven blouse with 0.45 sleeve ease are both loose, so both must simulate; the reported mode must agree with
      // the engine flag (an earlier expectation of a skin-following blouse contradicted the engine's fit rule).
      check(checks, "skirt and roomy blouse are dynamic XPBD cloth (engine fit rule; mode agrees with the engine flag)",
            sk?.mode === "dynamic_pbd" && bl?.mode === "dynamic_pbd" && sk?.dynamic === true && bl?.dynamic === true, [bl, sk]);
      const bundle = path.join(ed.out, "bundle");
      const saved = fs.existsSync(path.join(bundle, "character.json")) ? JSON.parse(fs.readFileSync(path.join(bundle, "character.json"), "utf8")) : {};
      check(checks, "project saved with the clo3d garment document", (saved.app?.garment_document?.outfit?.garments ?? saved.garment_document?.outfit?.garments ?? []).length === 2 ||
            JSON.stringify(saved).includes('"garmentKind":"outfit"'), Object.keys(saved));
      check(checks, "all tool calls ok", s.toolLog.every((x) => x.ok), trace(s));
      return { test: "D", pass: checks.every((c) => c.pass), checks, seconds: 0, trace: trace(s), artifacts: s.toolLog.flatMap((e) => e.artifacts ?? []) };
    } finally { await ed.close(); }
  },

  async J() {   // complete project: save, reload in a NEW editor process, export permitted assets, validate independently
    const checks: Check[] = [];
    const ed = await launchEditor("J");
    let ed2: Editor | null = null;
    try {
      const proj = path.join(ed.out, "project_J");
      const model = scripted("J", ["Hair", "Outfit", "Expression", "Animation keys", "Save", "Export redistributable", "Export research (approval)"], [
        { calls: [{ name: "hair__select_style", args: { style: "French Bob" } }] },
        { calls: [{ name: "garment__add", args: { style: "jeans", layer: 0 } }, { name: "garment__add", args: { style: "setin_tee", layer: 1 } },
                  { name: "garment__fit", args: { quality: "preview" } }] },
        { calls: [{ name: "face__set_facs", args: { values: [{ au: "Smile Left (AU12L)", value: 0.5 }, { au: "Smile Right (AU12R)", value: 0.4 }] } }] },
        { calls: [{ name: "animation__insert_keys", args: { keys: [{ channel: "face.smile", time_s: 0, value: 0 }, { channel: "face.smile", time_s: 1, value: 0.8 }] } }] },
        { calls: [{ name: "project__save", args: { dir: proj } }] },
        { calls: [{ name: "project__export_glb", args: { mode: "redistributable" } }] },
        { calls: [{ name: "project__export_glb", args: { mode: "research" } }] },
      ], "Saved and exported.");
      const s = await runAgent(ed, model, "Build a character with a bob, t-shirt and jeans, a smile and a smile animation; save and export.");
      const saved = await st(ed);
      check(checks, "all tool calls ok", s.toolLog.every((e) => e.ok), trace(s));
      check(checks, "research export went through approval", s.toolLog.some((e) => e.name === "project.export_glb" && (e.args as any).mode === "research" && e.approved === true));
      await ed.close();
      // reload in a fresh editor process
      ed2 = await launchEditor("J_reload");
      const runner2 = new AgentRunner(ed2.bridge, path.join(ed2.out, "agent"));
      const l = await runner2.run("Load project", { model: scripted("J2", ["load"], [{ calls: [{ name: "project__load", args: { dir: proj } }] }], "loaded"), approve: async () => true });
      const re = await st(ed2);
      check(checks, "project load ok", l.toolLog[0]?.ok === true, trace(l));
      check(checks, "hair restored (bob_bangs)", re.hair.spec.name === "bob_bangs", re.hair.spec.name);
      check(checks, "facs restored", JSON.stringify(re.expr.facs) === JSON.stringify(saved.expr.facs), [re.expr.facs, saved.expr.facs]);
      // the loaded garment document is refitted (final quality) on the worker
      await ed2.bridge.call("studio.wait_for_condition", { pointer: "/garments/state", op: "eq", value: "idle", timeout_ms: 600000 });
      const names = (x: any) => JSON.stringify((x.garments?.displayed ?? []).map((g: any) => g.name).sort());
      const re2 = await st(ed2);
      check(checks, "garments restored (document reloaded and refitted)", names(re2) === names(saved) && (re2.garments?.displayed ?? []).length === 2, [names(re2), names(saved)]);
      check(checks, "timeline restored", JSON.stringify(re.timeline.tracks) === JSON.stringify(saved.timeline.tracks));
      // exports land in the bundle/exports dir of the first editor; validate independently
      const glbs = s.toolLog.filter((e) => e.name === "project.export_glb").flatMap((e) => e.artifacts ?? []);
      const val = glbs.map((g) => { const p = spawnSync(projectPython(REPO_ROOT), [path.join(REPO_ROOT, "pipeline/validate_glb.py"), g], { encoding: "utf8" }); return { file: g, ok: p.status === 0, tail: (p.stdout + p.stderr).slice(-300) }; });
      check(checks, "two GLBs exported and valid", val.length >= 2 && val.every((v) => v.ok), val);
      return { test: "J", pass: checks.every((c) => c.pass), checks, seconds: 0, trace: trace(s), artifacts: glbs };
    } finally { if (ed2) await ed2.close(); else await ed.close().catch(() => {}); }
  },

  async K() {   // manual XGen-style guide groom through the groom.* tools: head hair + brows + lashes, modifiers, parting
    const checks: Check[] = [];
    const ed = await launchEditor("K");
    try {
      await ed.bridge.call("cmd.camera", { view: "face", yaw: -35 });
      await ed.bridge.call("studio.wait_for_idle", { timeout_ms: 180000 });
      const before = (await ed.bridge.call("studio.capture_viewport", { name: "K_before" })).file;
      const model = scripted("K", ["Start an empty guide groom", "Scalp guides combed back, clumps and noise", "Centre parting", "Brows and lashes from the face", "Generate and capture"], [
        { calls: [{ name: "groom__begin", args: { from: "empty", reset: true, name: "agent_groom" } }] },
        { calls: [{ name: "groom__guides", args: { action: "auto", pattern: "scalp_grid", spacing_cm: 2.4, length_cm: 18, flow: "back" } }] },
        { calls: [{ name: "groom__modifier", args: { action: "add", type: "clump", values: { clump: 0.6 } } },
                  { name: "groom__modifier", args: { action: "add", type: "noise", values: { magnitude_cm: 0.4 } } }] },
        { calls: [{ name: "groom__paint", args: { map: "region", action: "split", offset_cm: 0 } }] },
        { calls: [{ name: "groom__description", args: { action: "add", kind: "brows" } }, { name: "groom__guides", args: { action: "auto", pattern: "brows" } }] },
        { calls: [{ name: "groom__description", args: { action: "add", kind: "lashes" } }, { name: "groom__guides", args: { action: "auto", pattern: "lashes" } }] },
        { calls: [{ name: "groom__generate", args: {} }, { name: "groom__state", args: {} }] },
      ], "Guide groom built: combed-back head hair with clumps, a centre parting, brows and lashes.");
      const s = await runAgent(ed, model, "Groom this character manually like in XGen: guides combed back, clumping, a centre parting, plus eyebrows and eyelashes.");
      const state = await st(ed);
      const g = state.hair.groom ?? {};
      const per: Record<string, any> = Object.fromEntries((g.descriptions ?? []).map((d: any) => [d.name, d]));
      check(checks, "manual groom active", g.manual === true, g.manual);
      check(checks, "head hair, brows and lashes all generated strands",
            ["HeadHair_desc", "Brows_desc", "Lashes_desc"].every((n) => (per[n]?.built?.strands ?? 0) > 50), Object.fromEntries(Object.entries(per).map(([k, v]) => [k, v.built])));
      check(checks, "agent clump + noise appended to the head-hair stack, and a two-region parting", (() => { const m = per.HeadHair_desc?.modifiers ?? []; const tail = m.slice(-2);   // the head-hair preset starts with its own clump + noise
              return tail.map((x: any) => x.type).join(",") === "clump,noise" && Math.abs(tail[0].clump - 0.6) < 1e-3 && Math.abs(tail[1].magnitude_cm - 0.4) < 1e-3; })() &&
            (per.HeadHair_desc?.regions ?? []).length >= 2,
            per.HeadHair_desc);
      check(checks, "all tool calls ok", s.toolLog.every((e) => e.ok), trace(s));
      check(checks, "every edit used an internal command (no UI events)", s.toolLog.every((e) => e.path === "command" || e.path === "read"), s.toolLog.map((e) => `${e.name}:${e.path}`));
      await ed.bridge.call("cmd.camera", { view: "face", yaw: -35 });
      await ed.bridge.call("studio.wait_for_idle", { timeout_ms: 180000 });
      const after = (await ed.bridge.call("studio.capture_viewport", { name: "K_after" })).file;
      const d = pngDiff(before, after);
      check(checks, "rendered head changed (mean |dRGB| > 1)", d > 1, d);
      return { test: "K", pass: checks.every((c) => c.pass), checks, seconds: 0, trace: trace(s), artifacts: [before, after] };
    } finally { await ed.close(); }
  },

  async M() {   // the XGen workflow end to end (description -> guides -> rebuild -> density as a total count -> clump from guides,
                // noise, cut -> per-strand rand() expressions), every step through the groom tools
    const checks: Check[] = [];
    const ed = await launchEditor("M");
    try {
      await ed.bridge.call("cmd.camera", { view: "face", yaw: 150 });
      await ed.bridge.call("studio.wait_for_idle", { timeout_ms: 180000 });
      const model = scripted("M", ["Create the description", "Place guides and rebuild them to 10 CVs", "Density as a total count", "Clump from guides, noise, cut", "Per-hair randomness", "Check"], [
        { calls: [{ name: "groom__begin", args: { from: "empty", reset: true, name: "xgen_flow" } }] },
        { calls: [{ name: "groom__guides", args: { action: "auto", pattern: "scalp_grid", spacing_cm: 2.4, length_cm: 20, flow: "back" } },
                  { name: "groom__guides", args: { action: "rebuild", cv_count: 10 } }] },
        { calls: [{ name: "groom__description", args: { action: "set", values: { count: 80000 } } }] },
        { calls: [{ name: "groom__modifier", args: { action: "add", type: "clump", values: { clump: 0.7, use_guides: true } } },
                  { name: "groom__modifier", args: { action: "add", type: "noise", values: { magnitude_cm: "rand(0.2, 0.6)", frequency: 3 } } },
                  { name: "groom__modifier", args: { action: "add", type: "cut", values: { amount: "rand(0.05, 0.3)" } } }] },
        { calls: [{ name: "groom__description", args: { action: "set", values: { width_mm: "rand(0.05, 0.09)", length_scale: "rand(0.9, 1.1)" } } }] },
        { calls: [{ name: "groom__state", args: {} }] },
      ], "XGen-style groom: 80k strands, clumps from guides, randomised noise, cut, width and length.");
      const s = await runAgent(ed, model, "Groom the hair the XGen way: guides rebuilt to 10 points, 80000 hairs, clumping from the guides, noise and cut, and rand() per-hair variation so it does not look CG.");
      const g = (await st(ed)).hair.groom ?? {};
      const head = (g.descriptions ?? []).find((d: any) => d.name === "HeadHair_desc");
      const mods = head?.modifiers ?? [];
      const strands = head?.built?.strands ?? 0;
      check(checks, "total count: about 80000 strands generated", Math.abs(strands - 80000) < 0.12 * 80000, { strands, density: head?.density, area: head?.built?.area_cm2, build: g.build });
      check(checks, "clump from guides, rand() noise and cut on the stack", mods.some((m: any) => m.type === "clump" && m.use_guides === true) &&
            mods.some((m: any) => m.type === "noise" && m.magnitude_cm === "rand(0.2, 0.6)") && mods.some((m: any) => m.type === "cut" && m.amount === "rand(0.05, 0.3)"), mods);
      check(checks, "per-strand width and length expressions on the description", head?.width_mm === "rand(0.05, 0.09)" && head?.length_scale === "rand(0.9, 1.1)",
            { width_mm: head?.width_mm, length_scale: head?.length_scale });
      check(checks, "guides rebuilt to 10 CVs", (await ed.bridge.call("cmd.apply", { op: "groom.guide.list", args: {} })).guides?.every((x: any) => x.cvs === 10 || x.cv_count === 10 || (x.cv ?? []).length === 10), null);
      check(checks, "all tool calls ok", s.toolLog.every((e) => e.ok), trace(s));
      const bad = await ed.bridge.call("cmd.apply", { op: "groom.description.set", args: { values: { width_mm: "rand(0.05, 9)" } } }).catch((e: any) => e);
      check(checks, "an out-of-range expression is refused", String(bad?.code ?? bad?.message ?? JSON.stringify(bad)).includes("OUT_OF_RANGE"), bad);
      const cap = (await ed.bridge.call("studio.capture_viewport", { name: "M_xgen_flow" })).file;
      return { test: "M", pass: checks.every((c) => c.pass), checks, seconds: 0, trace: trace(s), artifacts: [cap] };
    } finally { await ed.close(); }
  },

  async L() {   // realistic guide groom from a built-in style, edited and re-shaded through the groom tools
    const checks: Check[] = [];
    const ed = await launchEditor("L");
    try {
      await ed.bridge.call("cmd.camera", { view: "face", yaw: -35 });
      await ed.bridge.call("studio.wait_for_idle", { timeout_ms: 180000 });
      const model = scripted("L", ["List the built-in hairstyles", "Start a guide groom from long curls", "Trim it shorter and add frizz", "Warmer highlight sheen"], [
        { calls: [{ name: "groom__presets", args: {} }] },
        { calls: [{ name: "groom__begin", args: { from: "style", style: "long_curly", reset: true } }] },
      ], "Started from long curls.");
      const s1 = await runAgent(ed, model, "Make realistic long curly hair I can groom by hand.");
      const st1 = await st(ed);
      const head1 = (st1.hair.groom?.descriptions ?? []).find((d: any) => d.name === "HeadHair_desc");
      const curl = (head1?.modifiers ?? []).find((m: any) => m.type === "curl");
      check(checks, "groom started from long_curly: guides plus a curl modifier and frizz", (head1?.guides ?? 0) > 40 && curl && curl.radius_mm > 1 && curl.period_cm > 0 &&
            (head1?.modifiers ?? []).some((m: any) => m.type === "frizz"), head1?.modifiers);
      check(checks, "strands generated with a scalp coverage layer", (st1.hair.strands ?? 0) > 5000 && (st1.hair.groom?.build?.scalp_verts ?? 0) > 100, st1.hair.groom?.build);
      const a = (await ed.bridge.call("studio.capture_viewport", { name: "L_curls" })).file;
      const model2 = scripted("L2", ["Shorten 30%", "More frizz", "Shinier", "Check the point budget"], [
        { calls: [{ name: "groom__guides", args: { action: "set_length", scale: 0.7 } }] },
        { calls: [{ name: "groom__modifier", args: { action: "set", name: "Frizz1", values: { magnitude_mm: 4, fraction: 0.6 } } }] },
        { calls: [{ name: "groom__render", args: { values: { specular: 1.6, roughness: 0.3 } } }] },
        { calls: [{ name: "groom__settings", args: {} }] },
      ], "Shorter, frizzier, shinier.");
      const s2 = await runAgent(ed, model2, "Trim the curls shorter, add frizz and make the hair shinier.");
      const b = (await ed.bridge.call("studio.capture_viewport", { name: "L_edited" })).file;
      const r = await ed.bridge.call("cmd.apply", { op: "groom.render", args: {} });
      check(checks, "render settings applied", Math.abs(r.render.specular - 1.6) < 1e-3 && Math.abs(r.render.roughness - 0.3) < 1e-3, r.render);
      const gs = await ed.bridge.call("cmd.apply", { op: "groom.settings", args: {} });
      check(checks, "groom.settings reads the 2M default point budget", gs.settings?.point_budget === 2000000 && s2.toolLog.some((e) => e.name === "groom.settings" && e.ok), gs.settings);
      check(checks, "all tool calls ok", [...s1.toolLog, ...s2.toolLog].every((e) => e.ok), [...(trace(s1) ?? []), ...(trace(s2) ?? [])]);
      const d = pngDiff(a, b);
      check(checks, "rendered groom changed after the edits (mean |dRGB| > 1)", d > 1, d);
      return { test: "L", pass: checks.every((c) => c.pass), checks, seconds: 0, trace: trace(s2), artifacts: [a, b] };
    } finally { await ed.close(); }
  },
  // N: photo reconstruction through the agent's typed tools: build from local photos (side views included), read the
  // fitter's report, score the build with the independent evaluator, then the bald switch. Subject photos are local
  // and never part of the repository: RECON_SUBJECT_DIR (front.png, side_a.png, side_b.png) + RECON_GENDER.
  N: async () => {
    const checks: Check[] = [];
    const sdir = process.env.RECON_SUBJECT_DIR;
    if (!sdir || !fs.existsSync(path.join(sdir, "front.png"))) {
      return { test: "N", pass: true, checks: [], seconds: 0, notes: ["skipped: RECON_SUBJECT_DIR not set (local subject photos)"] };
    }
    const ed = await launchEditor("N", { lockInput: false });
    try {
      const model = scripted("N", ["build the head from the photos", "wait", "inspect the fit", "score it", "make the head bald", "bring the hair back"], [
        { calls: [{ name: "photo__build_character", args: { front: path.join(sdir, "front.png"), left: path.join(sdir, "side_a.png"), right: path.join(sdir, "side_b.png"), gender: process.env.RECON_GENDER ?? "auto" } }] },
        { calls: [{ name: "photo__status", args: { wait_s: 600 } }] },
        { calls: [{ name: "face__fit__inspect", args: {} }] },
        { calls: [{ name: "face__fit__validate", args: {} }] },
        { calls: [{ name: "hair__set_bald", args: { bald: true } }] },
        { calls: [{ name: "hair__set_bald", args: { bald: false } }] },
      ], "Built, scored, bald toggled.");
      const s = await runAgent(ed, model, "Build the head from these photos, check the fit and score it; show it bald, then restore the hair.");
      const log = s.toolLog;
      const by = (n: string) => log.filter((e) => e.name === n);
      check(checks, "all tool calls ok", log.every((e) => e.ok), trace(s));
      // verified from the files the tools act on, not from their own summaries
      const ps = await ed.bridge.call("photo.status");
      const dir = path.dirname(ps.meta ?? "");
      const meta = ps.meta && fs.existsSync(ps.meta) ? JSON.parse(fs.readFileSync(ps.meta, "utf8")) : {};
      check(checks, "build used the side views (auto-aligned)", (meta.multiview?.views ?? []).length >= 1 && fs.existsSync(path.join(dir, "align", "alignment.json")) && by("face.fit.inspect")[0]?.ok === true, meta.multiview);
      const ev = path.join(dir, "eval.json");
      const evj = fs.existsSync(ev) ? JSON.parse(fs.readFileSync(ev, "utf8")) : {};
      check(checks, "face.fit.validate wrote the independent evaluation", typeof evj.summary?.front_lmk_rms_iod === "number" && by("face.fit.validate")[0]?.ok === true, evj.summary);
      const after = await st(ed);
      check(checks, "hair visible again after bald -> restore", after.hair?.visible === true && by("hair.set_bald").length === 2, after.hair?.visible);
      return { test: "N", pass: checks.every((c) => c.pass), checks, seconds: 0, trace: trace(s) };
    } finally { await ed.close(); }
  },
  // appearance tools (photo beard, hairline, region hairstyle, display mapping, skin colour) on a real photo build;
  // every effect is verified from the editor state, not from the tools' own summaries
  O: async () => {
    const checks: Check[] = [];
    const sdir = process.env.RECON_SUBJECT_DIR;
    if (!sdir || !fs.existsSync(path.join(sdir, "front.png"))) {
      return { test: "O", pass: true, checks: [], seconds: 0, notes: ["skipped: RECON_SUBJECT_DIR not set (local subject photos)"] };
    }
    const ed = await launchEditor("O", { lockInput: false });
    try {
      const model = scripted("O", ["build", "wait", "inspect appearance", "inspect beard", "inspect hairline", "load the hair tools", "taper the sides",
                                   "legacy mapping", "calibrated mapping", "measure skin colour"], [
        { calls: [{ name: "photo__build_character", args: { front: path.join(sdir, "front.png"), left: path.join(sdir, "side_a.png"), right: path.join(sdir, "side_b.png"), gender: process.env.RECON_GENDER ?? "auto" } }] },
        { calls: [{ name: "photo__status", args: { wait_s: 600 } }] },
        { calls: [{ name: "appearance__inspect", args: {} }] },
        { calls: [{ name: "beard__inspect", args: {} }] },
        { calls: [{ name: "hair__inspect_hairline", args: {} }] },
        { calls: [{ name: "tools__load_groups", args: { groups: ["hair"] } }] },   // hair.* is a lazily loaded group
        { calls: [{ name: "hair__set_region", args: { sides: { taper: 0.8, length_cm: 1.5 } } }] },
        { calls: [{ name: "skin__set_display_mapping", args: { tone_map: "legacy" } }] },
        { calls: [{ name: "skin__set_display_mapping", args: { tone_map: "calibrated" } }] },
        { calls: [{ name: "skin__inspect_colour", args: {} }] },
      ], "Appearance inspected and edited.");
      const s = await runAgent(ed, model, "Build the character from these photos, report its appearance layers, taper the sides harder and compare the skin under both display mappings.");
      const log = s.toolLog;
      const by = (n: string) => log.filter((e) => e.name === n);
      check(checks, "all tool calls ok", log.every((e) => e.ok), trace(s));
      const after = await st(ed);
      const ps = await ed.bridge.call("photo.status");
      const meta = ps.meta && fs.existsSync(ps.meta) ? JSON.parse(fs.readFileSync(ps.meta, "utf8")) : {};
      check(checks, "photo beard drives the strand beard when the photo has facial hair",
        meta.facial_hair?.detected ? (after.beard?.enabled === true && after.beard?.photoCoverage === 1 && (after.beard?.hairs ?? 0) > 0)
                                   : after.beard?.enabled !== true, { detected: meta.facial_hair?.detected, beard: after.beard });
      check(checks, "hair.set_region changed the real groom spec", Math.abs((after.hair?.spec?.taper ?? -1) - 0.8) < 1e-3 &&
        Math.abs((after.hair?.spec?.lengthSideCm ?? -1) - 1.5) < 1e-3, after.hair?.spec);
      const feat = await ed.bridge.call("cmd.apply", { op: "render.features", args: {} });
      check(checks, "display mapping back to calibrated", JSON.stringify(feat).includes("calibrated"), feat.colour ?? feat.tone_map);
      check(checks, "inspection tools returned measurements", by("appearance.inspect")[0]?.ok === true && by("beard.inspect")[0]?.ok === true &&
        by("hair.inspect_hairline")[0]?.ok === true && by("skin.inspect_colour")[0]?.ok === true, trace(s));
      return { test: "O", pass: checks.every((c) => c.pass), checks, seconds: 0, trace: trace(s) };
    } finally { await ed.close(); }
  },
};

async function main() {
  const want = process.argv.slice(2).length ? process.argv.slice(2) : Object.keys(tests);
  const prev: Record<string, Outcome> = fs.existsSync(REPORT) ? JSON.parse(fs.readFileSync(REPORT, "utf8")).results ?? {} : {};
  for (const k of want) {
    const t0 = Date.now();
    let o: Outcome;
    try { o = await tests[k](); }
    catch (e) { o = { test: k, pass: false, checks: [], seconds: 0, error: String((e as Error).stack ?? e) }; }
    o.seconds = Math.round((Date.now() - t0) / 100) / 10;
    prev[k] = o;
    console.log(`${k}: ${o.pass ? "PASS" : "FAIL"} (${o.seconds}s)`);
    for (const c of o.checks) console.log(`   ${c.pass ? "ok  " : "FAIL"} ${c.name}${c.pass ? "" : "  " + String(JSON.stringify(c.detail ?? null)).slice(0, 300)}`);
    if (o.error) console.log("   error:", o.error.slice(0, 800));
    fs.mkdirSync(path.dirname(REPORT), { recursive: true });
    fs.writeFileSync(REPORT, JSON.stringify({ planner: "ScriptedModel (deterministic, not an AI)", generated: new Date().toISOString(), results: prev }, null, 1));
  }
}
main();
