// UI-level helpers over the bridge: workspace/tab navigation, finding controls (with inspector search to bring clipped
// controls into view), exact slider entry, checkbox state. Every step goes through the editor's real input path
// (studio.click_control / set_value / type_text); reads use studio.find_control / get_state. Each call is recorded as
// evidence for the tool result.
import { BridgeClient, BridgeError, Control, Selector } from "../bridge/client.js";
import type { ToolEvidence } from "./registry.js";

export const WORKSPACES = ["Character", "Face", "Body", "Hair", "Wardrobe", "Materials", "Rigging", "Animation", "Rendering", "Scene"] as const;
export type Workspace = (typeof WORKSPACES)[number];

export class Studio {
  calls: ToolEvidence["calls"] = [];
  constructor(public b: BridgeClient, public signal?: AbortSignal) {}

  resetEvidence() { const c = this.calls; this.calls = []; return c; }

  async call<T = any>(method: string, params: Record<string, unknown> = {}, timeoutMs?: number): Promise<T> {
    const r: any = await this.b.call(method, params, { timeoutMs, signal: this.signal });
    const sel = params.selector as any;
    this.calls.push({ method, path: r?.path, target: typeof sel === "string" ? sel : sel?.label ?? sel?.id, ms: r?.ms });
    return r as T;
  }

  async find(sel: Selector): Promise<Control> {
    return (await this.call<{ control: Control }>("studio.find_control", { selector: sel })).control;
  }
  async tryFind(sel: Selector): Promise<Control | null> {
    try { return await this.find(sel); } catch (e) { if (e instanceof BridgeError && /NOT_FOUND|NOT_VISIBLE/.test(e.code)) return null; throw e; }
  }
  async tree(params: Record<string, unknown> = {}): Promise<Control[]> {
    return (await this.call<{ controls: Control[] }>("studio.get_ui_tree", { limit: 1500, ...params })).controls;
  }

  async workspace(name: Workspace) {
    const sel = await this.call("studio.get_selected_object");
    if (WORKSPACES[sel.workspace] === name) return;
    await this.call("studio.click_control", { selector: { label: name, panel: "FBWorkspaces" } });
    const after = await this.call("studio.get_selected_object");
    if (WORKSPACES[after.workspace] !== name) throw new BridgeError("NAVIGATION_FAILED", `workspace ${name} did not activate`);
  }

  async tab(label: string, panel = "FBModifyDock") {
    const c = await this.find({ label, panel, role: "tab" });
    if (!c.selected) await this.call("studio.click_control", { selector: { id: c.id } });
  }

  async click(sel: Selector) { return this.call("studio.click_control", { selector: sel }); }

  // type into the inspector search and read the field back (a tab/workspace switch in the same frames can clear it)
  async search(term: string) {
    for (let attempt = 0; attempt < 3; ++attempt) {
      await this.call("studio.type_text", { selector: { label: "Inspector search" }, text: term, replace: true, submit: false });
      const f = await this.find({ label: "Inspector search" });
      if (f.text === term) return;
      await this.idle(10000);
    }
    throw new BridgeError("INPUT_NOT_APPLIED", `inspector search did not keep '${term}'`);
  }
  async clearSearch() {
    const c = await this.tryFind({ label: "Inspector search" });
    if (c && c.text) await this.call("studio.click_control", { selector: { label: "Clear inspector search" } });
  }

  // locate a labelled control in the inspector, searching for it when it is scrolled out of view
  async locate(label: string, opts: { panel?: string; role?: string; scroll?: boolean } = {}): Promise<{ c: Control; searched: boolean }> {
    const panel = opts.panel ?? "FBModifyDock";
    const sel = { label, panel, role: opts.role };
    let c = await this.tryFind(sel);
    if (c && !c.clipped) return { c, searched: false };
    if (opts.scroll) {   // sections hidden by the search filter (e.g. the garment material editor): scroll like a user
      if (!c) c = await this.scanFor(sel);
      return { c: await this.scrollIntoView(c), searched: false };
    }
    if (panel !== "FBModifyDock") {
      if (c) {   // scroll the panel towards the control
        for (let i = 0; i < 12 && c && c.clipped; ++i) {
          const panelCtl = await this.tryFind({ label: panel, panel });
          await this.call("studio.scroll", panelCtl ? { selector: { id: panelCtl.id }, notches: c.rect[1] > 400 ? -3 : 3 } : { x: c.rect[0], y: 300, notches: -3 });
          c = await this.tryFind(sel);
        }
        if (c && !c.clipped) return { c, searched: false };
      }
      throw new BridgeError("CONTROL_NOT_FOUND", `'${label}' is not available in ${panel}`);
    }
    await this.search(label);
    c = await this.tryFind(sel);
    if (!c) { await this.clearSearch(); throw new BridgeError("CONTROL_NOT_FOUND", `'${label}' is not in the current inspector tab (searched)`); }
    return { c, searched: true };
  }

  // wheel the control's own scroll region (over a visible neighbour in the same window) until it is fully visible
  async scrollIntoView(c: Control): Promise<Control> {
    let cur = c;
    for (let i = 0; i < 20 && cur.clipped; ++i) {
      const peers = (await this.tree({ panel: cur.panel })).filter((x) => x.window === cur.window && !x.clipped && x.id !== cur.id);
      if (!peers.length) break;
      const mid = peers[Math.floor(peers.length / 2)];
      const down = cur.rect[1] >= mid.rect[1];
      await this.call("studio.scroll", { selector: { id: mid.id }, notches: down ? -2 : 2 });
      cur = await this.find({ id: cur.id });
    }
    if (cur.clipped) throw new BridgeError("CONTROL_CLIPPED", `could not scroll '${c.label}' into view`);
    return cur;
  }

  // a control never drawn on screen has no label yet (ImGui skips the info hook for clipped items): wheel through the
  // panel's scroll region (down, then up) until it appears
  async scanFor(sel: { label: string; panel: string; role?: string }): Promise<Control> {
    for (const dir of [-3, 3]) {
      for (let i = 0; i < 25; ++i) {
        const peers = (await this.tree({ panel: sel.panel })).filter((x) => !x.clipped && /InspScroll|AssetGrid|##/.test(x.window) && x.window.includes("/"));
        const anchor = peers[Math.floor(peers.length / 2)];
        if (!anchor) break;
        const before = anchor.rect[1];
        await this.call("studio.scroll", { selector: { id: anchor.id }, notches: dir });
        const c = await this.tryFind(sel);
        if (c) return c;
        const moved = await this.tryFind({ id: anchor.id });
        if (moved && moved.rect[1] === before) break;   // reached the end in this direction
      }
    }
    throw new BridgeError("CONTROL_NOT_FOUND", `'${sel.label}' not found while scrolling ${sel.panel}`);
  }

  async clickScrolled(sel: Selector) {
    let c = await this.find(sel);
    if (c.clipped) c = await this.scrollIntoView(c);
    return this.call("studio.click_control", { selector: { id: c.id } });
  }

  async setSlider(label: string, value: number, opts: { panel?: string; scroll?: boolean } = {}) {
    const { c, searched } = await this.locate(label, opts);
    if (c.role !== "slider") throw new BridgeError("WRONG_ROLE", `'${label}' is a ${c.role}, not a slider`);
    try {
      const r = await this.call("studio.set_value", { selector: { id: c.id }, value });
      return { label, before: c.value, after: r.control_after?.value as number, min: c.min, max: c.max };
    } finally {
      if (searched) await this.clearSearch();
    }
  }

  async setCheckbox(label: string, on: boolean, opts: { panel?: string } = {}) {
    const { c, searched } = await this.locate(label, { ...opts, role: "checkbox" });
    try {
      if (c.selected !== on) await this.call("studio.click_control", { selector: { id: c.id } });
      const after = await this.find({ id: c.id });
      if (after.selected !== on) throw new BridgeError("STATE_NOT_APPLIED", `'${label}' is still ${after.selected ? "on" : "off"}`);
      return { label, before: c.selected, after: after.selected };
    } finally {
      if (searched) await this.clearSearch();
    }
  }

  async state(): Promise<any> { return (await this.call("studio.get_state")).state; }
  async idle(timeoutMs = 120000) { return this.call("studio.wait_for_idle", { timeout_ms: timeoutMs }, timeoutMs + 1000); }
  async waitFor(pointer: string, op: string, value: unknown, timeoutMs = 60000) {
    return this.call("studio.wait_for_condition", { pointer, op, value, timeout_ms: timeoutMs }, timeoutMs + 1000);
  }
  async capture(name: string, region: "full" | "viewport" = "viewport") {
    return this.call<{ file: string; width: number; height: number; capture_id: string }>(region === "viewport" ? "studio.capture_viewport" : "studio.capture_screenshot", { name });
  }
}
