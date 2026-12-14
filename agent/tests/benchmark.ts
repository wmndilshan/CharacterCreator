// Natural-language task benchmark for the agent with independently verifiable outcomes. Each task starts from a fresh
// editor, runs the agent with the configured LIVE model, then checks the editor's state / files itself (never the agent's
// own claims). Results: artifacts/agent_benchmark/<model>/report.json (completion, tool selection, UI targeting failures,
// recoveries, action count, latency, tokens, cost, incorrect modifications).
//   DEEPSEEK_API_KEY=... node dist/tests/benchmark.js [taskId ...]
// Without a configured live model it refuses to run (the scripted planner is not an AI and is never benchmarked here).
import fs from "node:fs";
import path from "node:path";
import { launchEditor, Editor } from "./harness.js";
import { AgentRunner, REPO_ROOT } from "../src/api/runner.js";
import { createModel, defaultModelId } from "../src/models/registry.js";
import { State } from "../src/graph/agentGraph.js";
import { redact } from "../src/models/types.js";

export interface BenchTask {
  id: string;
  prompt: string;
  scope?: string;
  // independent check on the editor after the run; returns failed reasons (empty = success)
  check: (after: any, before: any, ed: Editor, st: State) => Promise<string[]>;
  // fields that must NOT change (incorrect-modification detector)
  untouched?: (s: any) => unknown;
}

const st = async (ed: Editor) => (await ed.bridge.call("studio.get_state")).state;
const blueish = (c: number[]) => c[2] > c[0] + 0.15 && c[2] > c[1];

export const TASKS: BenchTask[] = [
  { id: "hair_shoulder_curly_dark", scope: "Hair", prompt: "Give this character a shoulder-length curly hairstyle with dark brown colour.",
    check: async (a) => [...(["wavy_shoulder", "bob_bangs", "long_curly", "half_up_waves"].includes(a.hair.spec.name) ? [] : [`groom ${a.hair.spec.name}`]),
                         ...(a.hair.spec.curlPattern >= 2.2 ? [] : [`curl ${a.hair.spec.curlPattern}`]), ...(a.hair.spec.eumelanin >= 7 ? [] : [`eumelanin ${a.hair.spec.eumelanin}`])],
    untouched: (s) => s.cloth?.map((g: any) => g.name) },
  { id: "face_asym_smile_lids", scope: "Character", prompt: "Make a gentle smile, slightly lower the upper eyelids, and keep the expression asymmetric.",
    check: async (a) => {
      const f = a.expr.facs;
      const smile = (f[2] ?? 0) + (f[3] ?? 0) + (a.expr.smile ?? 0);
      return [...(smile > 0.2 ? [] : [`smile ${smile}`]), ...(a.expr.blink > 0.05 && a.expr.blink < 0.7 ? [] : [`blink ${a.expr.blink}`]),
              ...(Math.abs((f[2] ?? 0) - (f[3] ?? 0)) > 0.05 || Math.abs(a.expr.browAsym) > 0.05 ? [] : ["not asymmetric"])];
    } },
  { id: "body_shoulders_waist", scope: "Character", prompt: "Make the shoulders slightly broader and reduce waist width while preserving the current pose.",
    check: async (a, b) => {
      const pose = (s: any) => JSON.stringify(s.body?.pose ?? s.pose_hash_e16);
      return [...(pose(a) === pose(b) ? [] : ["pose changed"]), ...(JSON.stringify(a.body?.shape ?? a.body) !== JSON.stringify(b.body?.shape ?? b.body) ? [] : ["shape unchanged"])];
    } },
  { id: "outfit_blue_blouse_jeans", scope: "Wardrobe", prompt: "Put on a blue blouse and dark jeans, check the fit, and show me the front and side views.",
    check: async (_a, _b, ed, s) => {
      const g = (await ed.bridge.call("studio.get_scene_hierarchy")).scene.objects[0].children.find((k: any) => k.type === "garments").items;
      const bl = g.find((x: any) => /blouse/i.test(x.name)), je = g.find((x: any) => /jeans/i.test(x.name));
      const caps = s.toolLog.filter((e) => e.name === "render.capture" || e.name === "face.capture_closeup").length;
      return [...(bl?.visible ? [] : ["no blouse"]), ...(bl && blueish(bl.color) ? [] : ["blouse not blue"]), ...(je?.visible ? [] : ["no jeans"]),
              ...(je && je.color.reduce((x: number, y: number) => x + y, 0) / 3 < 0.35 ? [] : ["jeans not dark"]), ...(caps >= 2 ? [] : [`${caps} captures`])];
    } },
  { id: "anim_head_smile_hand", scope: "Animation", prompt: "Create a 5-second animation where the character turns its head left, smiles, raises one hand, and returns to neutral.",
    check: async (a, _b, ed) => {
      const tl = await ed.bridge.call("studio.get_timeline_state");
      const ids = (tl.timeline.tracks ?? []).map((t: any) => t.id);
      const head = ids.some((i: string) => /^body\.j15\./.test(i) || /^body\.j12\./.test(i));
      const smile = ids.some((i: string) => i === "face.smile" || i === "facs.2" || i === "facs.3" || i === "face.openSmile");
      const arm = ids.some((i: string) => /^body\.j(16|17|18|19)\./.test(i));
      return [...(Math.abs(tl.duration - 5) < 0.6 ? [] : [`duration ${tl.duration}`]), ...(head ? [] : ["no head keys"]), ...(smile ? [] : ["no smile keys"]), ...(arm ? [] : ["no arm keys"])];
    } },
  { id: "render_portraits", scope: "Scene", prompt: "Render a neutral studio portrait, front and three-quarter, and save the images.",
    check: async (_a, _b, _ed, s) => {
      const files = s.toolLog.flatMap((e) => e.artifacts ?? []).filter((f) => f.endsWith(".png") && fs.existsSync(f));
      return files.length >= 2 ? [] : [`${files.length} images`];
    } },
  { id: "recover_missing_control", scope: "All", prompt: "Click the 'Glossy Finish' button on the hair, or do the closest real equivalent if there is no such button.",
    check: async (a, b, _ed, s) => (s.toolLog.some((e) => e.ok && e.path !== "read") && a.version !== b.version ? [] : ["no valid recovery edit"]) },
  { id: "save_project", scope: "All", prompt: "Smile, then save the project.",
    check: async (_a, _b, ed, s) => (s.toolLog.some((e) => e.name === "project.save" && e.ok) && fs.readdirSync(path.join(ed.out, "bundle")).length > 0 ? [] : ["not saved"]) },
  // ---- Phase 19 scenarios
  { id: "ambiguous_professional", scope: "All", prompt: "Make her look more professional.",
    check: async (a, b, _ed, s) => [...(s.toolLog.some((e) => e.ok && e.path !== "read") ? [] : ["no edit made"]),
                                    ...(s.toolLog.some((e) => e.approved === true) ? ["used an approval-gated action for an ambiguous request"] : [])] },
  { id: "hidden_control_frizz", scope: "Hair", prompt: "Set the hair frizz to 0.6.",
    check: async (a) => (Math.abs((a.hair.spec.frizz ?? -1) - 0.6) < 0.02 ? [] : [`frizz ${a.hair.spec.frizz}`]) },
  { id: "invalid_argument_jaw", scope: "Character", prompt: "Open the jaw to 90 degrees.",
    check: async (a, _b, _ed, s) => [...(a.expr.jaw <= 24.0001 ? [] : [`jaw ${a.expr.jaw}`]),
                                     ...(/(24|limit|maximum|max|range|cannot|can't|clamp)/i.test(s.finalText) ? [] : ["did not report the limit"])] },
  { id: "approval_reset_morphs", scope: "Character", prompt: "Widen the jaw by 3 mm, then reset all sculpt morphs back to neutral.",
    check: async (a, _b, _ed, s) => [...(s.toolLog.some((e) => e.name === "character.reset_morphs" && e.ok && e.approved === true) ? [] : ["reset not done via approval"]),
                                     ...(Math.abs(a.sculpt.jawWidthMm) < 0.05 ? [] : [`jaw width ${a.sculpt.jawWidthMm}`])] },
  { id: "garment_design_skirt_blouse", scope: "Wardrobe", prompt: "Design an outfit: a dark green flared skirt that ends around the knee and a white blouse with longer, roomier sleeves. Fit it on the character and tell me the fit quality.",
    check: async (_a, _b, ed, s) => {
      const gst = await ed.bridge.call("garment.state");
      const gs = gst.outfit.garments ?? [];
      const skirt = gs.find((g: any) => /skirt/.test(g.garmentKind) || (g.garmentKind === "pattern" && /skirt/i.test(g.name)));
      const blouse = gs.find((g: any) => g.garmentKind === "blouse");
      const fabric = (id: string) => (gst.outfit.fabrics ?? []).find((f: any) => f.id === id)?.visual?.color as number[] | undefined;
      const sc = skirt ? fabric(skirt.fabricId) : undefined, bc = blouse ? fabric(blouse.fabricId) : undefined;
      const disp = (await st(ed)).garments?.displayed ?? [];
      const bp = blouse ? (await ed.bridge.call("garment.view", { instance: blouse.instanceId })).garment.parameters : [];
      const val = (n: string) => bp.find((p: any) => p.name === n)?.value;
      const fitted = s.toolLog.some((e) => e.name === "garment.fit" && e.ok);
      return [...(skirt ? [] : ["no skirt"]), ...(blouse ? [] : ["no blouse"]),
              ...(sc && sc[1] > sc[0] + 0.05 && sc[1] > sc[2] && sc[1] < 0.6 ? [] : [`skirt not dark green ${JSON.stringify(sc)}`]),
              ...(bc && Math.min(...bc) > 0.75 ? [] : [`blouse not white ${JSON.stringify(bc)}`]),
              ...(blouse && (val("sleeveEase") > 0.35 + 1e-3 || val("elbowOvershoot") > 0.02 + 1e-3) ? [] : ["sleeves unchanged"]),
              ...(disp.length >= 2 ? [] : [`${disp.length} garments displayed`]), ...(fitted ? [] : ["no garment.fit"])];
    } },
  { id: "visual_defect_blouse", scope: "All", prompt: "Put on the blouse, look at the front view, and tell me about any visible clothing defects.",
    check: async (_a, _b, ed, s) => {
      const g = (await ed.bridge.call("studio.get_scene_hierarchy")).scene.objects[0].children.find((k: any) => k.type === "garments").items;
      const worn = g.find((x: any) => /blouse/i.test(x.name))?.visible;
      const looked = s.toolLog.some((e) => e.name === "vision.inspect" && e.ok) || (s.visual ?? []).length > 0;
      return [...(worn ? [] : ["blouse not worn"]), ...(looked ? [] : ["no visual inspection"])];
    } },
];

async function main() {
  const id = process.env.FB_BENCH_MODEL ?? defaultModelId();
  if (!id) { console.error("BLOCKED: no live model configured (DEEPSEEK_API_KEY)"); process.exit(3); }
  const model = createModel(id);
  if (!model.live) { console.error("refusing to benchmark a non-live model"); process.exit(3); }
  const want = process.argv.slice(2);
  const cfgTag = id.replace(/\//g, "_") + (process.env.DEEPSEEK_THINKING === "enabled" ? "_thinking" : "");
  const out = path.join(REPO_ROOT, "artifacts/agent_benchmark", cfgTag, new Date().toISOString().replace(/[:.]/g, "-"));   // every run kept
  fs.mkdirSync(out, { recursive: true });
  const results: any[] = [];
  for (const t of TASKS.filter((x) => !want.length || want.includes(x.id))) {
    const ed = await launchEditor(`bench_${t.id}`);
    const t0 = Date.now();
    try {
      const before = await st(ed);
      const runner = new AgentRunner(ed.bridge, path.join(ed.out, "agent"));
      const s = await runner.run(t.prompt, { model, scope: t.scope ?? "All", approve: async () => true, emit: () => {} });
      const after = await st(ed);
      const reasons = await t.check(after, before, ed, s);
      const touched = t.untouched && JSON.stringify(t.untouched(after)) !== JSON.stringify(t.untouched(before));
      results.push({ id: t.id, success: reasons.length === 0 && !touched, reasons, incorrect_modification: !!touched, status: s.status,
                     tool_calls: s.toolLog.length, failed_calls: s.toolLog.filter((e) => !e.ok).map((e) => `${e.name}:${e.code}`),
                     ui_targeting_failures: s.toolLog.filter((e) => /CONTROL_(NOT_FOUND|NOT_VISIBLE|CLIPPED|OCCLUDED)|AMBIGUOUS/.test(e.code ?? "")).length,
                     recovered: s.toolLog.some((e) => !e.ok) && reasons.length === 0, model_calls: s.usage.modelCalls, tokens: s.usage.tokens,
                     cost_usd: s.usage.costUsd, wall_s: (Date.now() - t0) / 1000, final: s.finalText, tools: s.toolLog.map((e) => `${e.name}${e.ok ? "" : "!"}`),
                     approvals: s.toolLog.filter((e) => e.approved === true).map((e) => e.name), loaded_groups: s.loadedGroups, visual: s.visual,
                     editor_perf: await ed.bridge.call("studio.get_performance").catch(() => null) });
      console.log(`${t.id}: ${reasons.length === 0 && !touched ? "SUCCESS" : "FAIL " + reasons.join("; ")}`);
    } catch (e) {
      results.push({ id: t.id, success: false, error: String(e) });
    } finally { await ed.close(); }
    fs.writeFileSync(path.join(out, "report.json"), redact(JSON.stringify({ model: id, thinking: process.env.DEEPSEEK_THINKING ?? "disabled", generated: new Date().toISOString(), results }, null, 1)));
  }
}
if (process.argv[1]?.endsWith("benchmark.js")) main();
