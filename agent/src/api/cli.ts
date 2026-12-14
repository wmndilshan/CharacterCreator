// One-shot agent run against the running editor:
//   node dist/src/api/cli.js "Give her shoulder-length curly dark brown hair" [--scope Hair] [--model deepseek/deepseek-flash]
//        [--approve yes|no] [--attach] [--test-connection] [--resume <taskId>]
import { connectWithRetry } from "../bridge/client.js";
import { AgentRunner } from "./runner.js";
import { createModel, defaultModelId } from "../models/registry.js";
import { connectionTest } from "./connectionTest.js";
import { redact } from "../models/types.js";

async function main() {
  const args = process.argv.slice(2);
  const opt = (k: string) => { const i = args.indexOf(k); return i >= 0 ? args[i + 1] : undefined; };
  const modelId = opt("--model") ?? defaultModelId();
  if (!modelId) { console.error("No model configured: set DEEPSEEK_API_KEY (and optionally DEEPSEEK_MODEL) or pass --model"); process.exit(2); }
  const model = createModel(modelId);
  if (args.includes("--test-connection")) { console.log(JSON.stringify(await connectionTest(model), null, 1)); return; }
  const b = await connectWithRetry(30000);
  const runner = new AgentRunner(b);
  const approveDefault = opt("--approve") === "yes";
  const o = {
    model, scope: opt("--scope") ?? "All", attachViewport: args.includes("--attach"),
    emit: (e: any) => console.log(redact(`[${e.kind}] ${JSON.stringify(e)}`).slice(0, 500)),
    approve: async (r: any) => { console.log(`[approval] ${r.tool}: ${r.reason} -> ${approveDefault ? "approved" : "denied"}`); return approveDefault; },
  };
  const resume = opt("--resume");
  const st = resume ? await runner.resume(resume, o) : await runner.run(args.filter((a, i) => !a.startsWith("--") && !(i > 0 && args[i - 1].startsWith("--") && args[i - 1] !== "--attach")).join(" "), o);
  console.log(JSON.stringify({ status: st?.status, final: st?.finalText, usage: st?.usage, verification: st?.verification }, null, 1));
  b.close();
}
main().catch((e) => { console.error(redact(String(e))); process.exit(1); });
