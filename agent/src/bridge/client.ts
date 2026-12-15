// FaceBuilder automation bridge client (fb-automation/1): newline-delimited JSON-RPC 2.0 over the editor's Unix socket.
// Every call has a timeout; a timed-out or aborted call sends studio.cancel so the editor drops its queued UI events.
import net from "node:net";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";

export class BridgeError extends Error {
  constructor(public code: string, message: string, public detail: Record<string, unknown> = {}) {
    super(`${code}: ${message}`);
  }
}

export interface Control {
  id: string;
  label: string;
  role: string;
  panel: string;
  window: string;
  rect: [number, number, number, number];
  visible: boolean;
  clipped: boolean;
  enabled: boolean;
  selected: boolean;
  focused: boolean;
  hovered: boolean;
  nth: number;
  ops: string[];
  value?: number;
  min?: number;
  max?: number;
  text?: string;
  value_stale?: boolean;
}

export type Selector = string | { id?: string; label?: string; panel?: string; role?: string; nth?: number; match?: "exact" | "contains" };

/** Directory where the editor writes current.json (cc::platform::runtimeDir in the editor). */
export function runtimeDir(): string {
  if (process.platform === "win32") {
    const base = process.env.LOCALAPPDATA ?? path.join(os.homedir(), "AppData", "Local");
    return path.join(base, "CharacterCreator", "run");
  }
  const rt = process.env.XDG_RUNTIME_DIR;
  return rt ? path.join(rt, "character-creator") : `/tmp/character-creator-${os.userInfo().uid}`;
}

/** Endpoint of the newest running editor: a Unix socket path, or on Windows a \\.\pipe\ name.
 *  net.createConnection() opens either form natively, so the transport needs no platform code. */
export function discoverSocket(): string {
  if (process.env.FB_BRIDGE_SOCKET) return process.env.FB_BRIDGE_SOCKET;
  const disc = JSON.parse(fs.readFileSync(path.join(runtimeDir(), "current.json"), "utf8"));
  return disc.socket as string;
}

interface Pending { resolve: (v: any) => void; reject: (e: Error) => void; timer: NodeJS.Timeout; method: string }

export class BridgeClient {
  private sock!: net.Socket;
  private buf = "";
  private nextId = 1;
  private pending = new Map<number, Pending>();
  public callLog: { method: string; params: unknown; ok: boolean; ms: number; path?: string; error?: string }[] = [];
  public closed = false;

  constructor(public socketPath: string = discoverSocket(), public defaultTimeoutMs = 30000) {}

  connect(): Promise<void> {
    return new Promise((resolve, reject) => {
      this.sock = net.createConnection(this.socketPath);
      this.sock.setEncoding("utf8");
      this.sock.once("connect", () => resolve());
      this.sock.once("error", reject);
      this.sock.on("data", (d: string) => this.onData(d));
      this.sock.on("close", () => {
        this.closed = true;
        for (const [, p] of this.pending) { clearTimeout(p.timer); p.reject(new BridgeError("DISCONNECTED", "editor closed the bridge")); }
        this.pending.clear();
      });
    });
  }

  private onData(d: string) {
    this.buf += d;
    let nl: number;
    while ((nl = this.buf.indexOf("\n")) >= 0) {
      const line = this.buf.slice(0, nl);
      this.buf = this.buf.slice(nl + 1);
      if (!line.trim()) continue;
      let msg: any;
      try { msg = JSON.parse(line); } catch { continue; }
      const p = msg.id != null ? this.pending.get(msg.id) : undefined;
      if (!p) continue;
      this.pending.delete(msg.id);
      clearTimeout(p.timer);
      if (msg.error) p.reject(new BridgeError(msg.error.data?.fb_code ?? "ERROR", msg.error.message, msg.error.data?.detail ?? {}));
      else p.resolve(msg.result);
    }
  }

  call<T = any>(method: string, params: Record<string, unknown> = {}, opts: { timeoutMs?: number; signal?: AbortSignal } = {}): Promise<T> {
    if (this.closed) return Promise.reject(new BridgeError("DISCONNECTED", "bridge is closed"));
    const id = this.nextId++;
    // a server-side bound given by the caller (timeout_ms) also bounds the client wait (long waits: garment fits, hair)
    const asked = typeof (params as any).timeout_ms === "number" ? (params as any).timeout_ms + 1000 : undefined;
    const timeoutMs = opts.timeoutMs ?? asked ?? this.defaultTimeoutMs;
    // the editor enforces its own deadline slightly earlier so it can clean up queued events and answer TIMEOUT itself
    const p = { ...params, timeout_ms: (params as any).timeout_ms ?? Math.max(100, timeoutMs - 500) };
    const t0 = Date.now();
    return new Promise<T>((resolve, reject) => {
      const done = (ok: boolean, res: any, err?: Error) => {
        this.callLog.push({ method, params, ok, ms: Date.now() - t0, path: res?.path, error: err?.message });
        if (this.callLog.length > 2000) this.callLog.shift();
        ok ? resolve(res) : reject(err);
      };
      const timer = setTimeout(() => {
        this.pending.delete(id);
        this.sock.write(JSON.stringify({ jsonrpc: "2.0", id: this.nextId++, method: "studio.cancel", params: { request_id: id } }) + "\n");
        done(false, undefined, new BridgeError("TIMEOUT", `${method} did not complete within ${timeoutMs} ms`));
      }, timeoutMs + 2000);
      this.pending.set(id, { resolve: (r) => done(true, r), reject: (e) => done(false, undefined, e), timer, method });
      opts.signal?.addEventListener("abort", () => {
        if (!this.pending.has(id)) return;
        this.pending.delete(id);
        clearTimeout(timer);
        this.sock.write(JSON.stringify({ jsonrpc: "2.0", id: this.nextId++, method: "studio.cancel", params: { request_id: id } }) + "\n");
        done(false, undefined, new BridgeError("CANCELLED", `${method} cancelled`));
      }, { once: true });
      this.sock.write(JSON.stringify({ jsonrpc: "2.0", id, method, params: p }) + "\n");
    });
  }

  close() { try { this.sock?.end(); } catch { /* ignore */ } this.closed = true; }
}

export async function connectWithRetry(timeoutMs = 120000, socketPath?: string): Promise<BridgeClient> {
  const t0 = Date.now();
  let last: unknown;
  while (Date.now() - t0 < timeoutMs) {
    try {
      const c = new BridgeClient(socketPath ?? discoverSocket());
      await c.connect();
      await c.call("studio.hello", {}, { timeoutMs: 5000 });
      return c;
    } catch (e) { last = e; await new Promise((r) => setTimeout(r, 500)); }
  }
  throw new Error(`could not connect to the FaceBuilder bridge: ${String(last)}`);
}
