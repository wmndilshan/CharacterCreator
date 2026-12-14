// Test harness: launches the REAL FaceBuilder editor (studio UI, automation bridge on a private socket), connects the
// agent's bridge client and opens an exclusive session that holds back real desktop input (the windows open on the live
// desktop). Teardown closes the editor.
import { spawn, ChildProcess } from "node:child_process";
import fs from "node:fs";
import path from "node:path";
import { BridgeClient, connectWithRetry } from "../src/bridge/client.js";
import { REPO_ROOT } from "../src/api/runner.js";
import { assetPath, editorExecutable, IS_WINDOWS, testEndpoint } from "../src/platform.js";

export interface Editor { proc: ChildProcess; bridge: BridgeClient; out: string; socket: string; close: () => Promise<void> }

export async function launchEditor(name: string, opts: { head?: "girl" | "face5"; style?: string; lockInput?: boolean; extraArgs?: string[] } = {}): Promise<Editor> {
  const out = path.join(REPO_ROOT, "artifacts/agent_tests", name);
  fs.rmSync(out, { recursive: true, force: true });
  fs.mkdirSync(out, { recursive: true });
  const socket = testEndpoint(name);
  const head = assetPath(REPO_ROOT, `heads/${opts.head ?? "girl"}_ohp_head.obj`);
  const proc = spawn(editorExecutable(REPO_ROOT),
    ["--obj", head, "--fbh-style", opts.style ?? "ponytail_low", "--body", "--body-cam", "0", "--bundle-dir", path.join(out, "bundle"),
     "--bridge-socket", socket, "--bridge-out", path.join(out, "bridge"), ...(opts.extraArgs ?? [])],
    { cwd: REPO_ROOT, env: { ...process.env, FB_UI_LAYOUT: path.join(out, "ui_layout.json"), FB_PROJECT_ROOTS: out },
      stdio: ["ignore", fs.openSync(path.join(out, "app.log"), "w"), fs.openSync(path.join(out, "app.err.log"), "w")] });
  const bridge = await connectWithRetry(180000, socket);
  await bridge.call("session.open", { client: `test:${name}`, lock_input: opts.lockInput ?? true });
  await bridge.call("studio.wait_for_idle", { timeout_ms: 150000 }, { timeoutMs: 160000 });
  return {
    proc, bridge, out, socket,
    close: async () => {
      try { await bridge.call("session.close", {}, { timeoutMs: 3000 }); } catch { /* ignore */ }
      bridge.close();
      // Windows has no SIGTERM: ask the editor to quit through the bridge first, then terminate if it does not.
      if (IS_WINDOWS) { try { const b2 = new BridgeClient(socket, 3000); await b2.connect(); await b2.call("studio.quit", {}, { timeoutMs: 3000 }); b2.close(); } catch { /* fall through */ } }
      else proc.kill("SIGTERM");
      await new Promise<void>((r) => { const t = setTimeout(() => { proc.kill("SIGKILL"); r(); }, 15000); proc.once("exit", () => { clearTimeout(t); r(); }); });
    },
  };
}
