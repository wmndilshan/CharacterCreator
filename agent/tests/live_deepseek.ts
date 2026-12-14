// Real DeepSeek tool-calling session (Part 11 §28). Requires DEEPSEEK_API_KEY. Steps:
//  1. connection test: authenticated GET /models + one forced tool call (tokens, latency)
//  2. full agent session on a freshly launched editor with the spec's task; verifies every claimed effect independently:
//     shoulder-length groom, smile, a blue garment, camera rotated, project saved (files on disk)
// Writes artifacts/agent_live/deepseek_session.json (redacted). Without a key it records BLOCKED and exits 3.
import fs from "node:fs";
import path from "node:path";
import { launchEditor } from "./harness.js";
import { AgentRunner, REPO_ROOT } from "../src/api/runner.js";
import { createModel } from "../src/models/registry.js";
import { connectionTest } from "../src/api/connectionTest.js";
import { redact } from "../src/models/types.js";

const OUT = path.join(REPO_ROOT, "artifacts/agent_live");
const TASK = "Select a shoulder-length hairstyle, make the character smile, change the outfit to blue, rotate the camera and save the project.";

async function main() {
  fs.mkdirSync(OUT, { recursive: true });
  const file = path.join(OUT, "deepseek_session.json");
  if (!process.env.DEEPSEEK_API_KEY) {
    fs.writeFileSync(file, JSON.stringify({ status: "BLOCKED", reason: "DEEPSEEK_API_KEY not set; no live provider test was executed", at: new Date().toISOString() }, null, 1));
    console.error("BLOCKED: DEEPSEEK_API_KEY not set");
    process.exit(3);
  }
  const model = createModel(`deepseek/${process.env.DEEPSEEK_MODEL ?? "deepseek-flash"}`);
  const conn = await connectionTest(model);
  console.log("connection:", JSON.stringify(conn));
  const rec: any = { status: "RUN", model: model.model, connection: conn, task: TASK, at: new Date().toISOString() };
  if (!conn.ok) { rec.status = "CONNECTION_FAILED"; fs.writeFileSync(file, redact(JSON.stringify(rec, null, 1))); process.exit(1); }
  const ed = await launchEditor("live_deepseek");
  try {
    const before = (await ed.bridge.call("studio.get_state")).state;
    const events: any[] = [];
    const runner = new AgentRunner(ed.bridge, path.join(ed.out, "agent"));
    const t0 = Date.now();
    const s = await runner.run(TASK, { model, approve: async (r) => { events.push({ approval: r }); return true; }, emit: (e) => events.push(e) });
    const after = (await ed.bridge.call("studio.get_state")).state;
    const g = (await ed.bridge.call("studio.get_scene_hierarchy")).scene.objects[0].children.find((k: any) => k.type === "garments").items;
    const bundle = path.join(ed.out, "bundle");
    const savedFiles = fs.existsSync(bundle) ? fs.readdirSync(bundle) : [];
    const verify = {
      shoulder_length_groom: ["wavy_shoulder", "bob_bangs", "half_up_waves"].includes(after.hair.spec.name),
      groom: after.hair.spec.name,
      smile: (after.expr.smile ?? 0) > 0.05 || (after.expr.facs ?? []).some((v: number) => v > 0.1),
      blue_garment: g.some((x: any) => x.visible && x.color[2] > x.color[0] + 0.15 && x.color[2] > x.color[1]),
      camera_rotated: Math.abs(after.camera.yaw - before.camera.yaw) > 5,
      saved: s.toolLog.some((e) => e.name === "project.save" && e.ok) && savedFiles.length > 0,
      saved_files: savedFiles,
    };
    Object.assign(rec, {
      status: s.status, wall_ms: Date.now() - t0, usage: s.usage, verification_agent: s.verification, verification_independent: verify,
      all_verified: verify.shoulder_length_groom && verify.smile && verify.blue_garment && verify.camera_rotated && verify.saved,
      tool_calls: s.toolLog.map((e) => ({ name: e.name, args: e.args, ok: e.ok, code: e.code, path: e.path, ms: e.ms, summary: e.summary })),
      final_answer: s.finalText, events: events.slice(0, 400),
    });
    console.log(JSON.stringify({ status: rec.status, all_verified: rec.all_verified, verify, usage: s.usage }, null, 1));
  } finally {
    fs.writeFileSync(file, redact(JSON.stringify(rec, null, 1)));
    fs.mkdirSync(path.join(OUT, "sessions"), { recursive: true });   // every run is kept, failures included
    fs.writeFileSync(path.join(OUT, "sessions", `deepseek_session_${new Date().toISOString().replace(/[:.]/g, "-")}.json`), redact(JSON.stringify(rec, null, 1)));
    await ed.close();
  }
}
main().catch((e) => { console.error(redact(String(e))); process.exit(1); });
