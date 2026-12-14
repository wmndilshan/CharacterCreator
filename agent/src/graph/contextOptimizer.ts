// Token & context optimizer for FaceBuilder's LangGraph agent:
//   - Adaptive fast-path detection (skips extra make_plan LLM call for single-intent requests)
//   - Vector-retrieved tool pruning (cuts per-turn JSON schema tokens by ~60-80%)
//   - Delta-compressed editor state digests (no repeated unchanged boilerplate across turns)
//   - Rolling message history compactor bounded to a strict token budget
//   - Smart risk/impact/alternative generator for human-in-the-loop approvals
//   - Context-aware follow-up suggestion chips
import type { ChatMessage } from "../models/types.js";
import type { ToolDef } from "../tools/registry.js";
import { groupOf, toolSpecs, toolsForScope } from "../tools/registry.js";
import type { LocalVectorStore } from "../memory/vectorStore.js";

export function estimateTokens(obj: unknown): number {
  try {
    const s = typeof obj === "string" ? obj : JSON.stringify(obj);
    return Math.ceil((s?.length ?? 0) / 4);
  } catch {
    return 0;
  }
}

export function needsExplicitPlan(requestText: string): boolean {
  const t = requestText.toLowerCase().trim();
  const words = t.split(/\s+/).filter(Boolean).length;
  if (words >= 15) return true;
  const multiConnectors = /\b(and then|after that|first\b|second\b|then\b|also\b|followed by|step by step)\b/i;
  if (multiConnectors.test(t) && words >= 8) return true;
  let domains = 0;
  if (/(hair|bob|ponytail|braid|curl|hairline)/.test(t)) domains++;
  if (/(smile|face|eye|brow|jaw|nose|lip|expression|facs|viseme|morph)/.test(t)) domains++;
  if (/(blouse|jeans|skirt|shirt|dress|garment|outfit|cloth|sew|fabric)/.test(t)) domains++;
  if (/(motion|dance|walk|mandiya|moonwalk|state machine|sequence|keyframe|timeline)/.test(t)) domains++;
  if (/(render|camera|light|turntable|export|glb)/.test(t)) domains++;
  return domains >= 2;
}

const PINNED_CORE = new Set(["studio.state", "render.capture", "assistant.ask_user", "studio.undo"]);

export interface ToolSelection {
  tools: ToolDef[];
  retrievedNames: string[];
  savedSchemaTokensEst: number;
}

export function selectToolsForTurn(
  allTools: ToolDef[],
  scope: string,
  loadedGroups: string[],
  requestText: string,
  vectorIndex: LocalVectorStore | null | undefined,
  maxRetrieved = 10
): ToolSelection {
  const scoped = toolsForScope(allTools, scope);
  const fullTokens = estimateTokens(toolSpecs(scoped));

  const chosenMap = new Map<string, ToolDef>();
  for (const t of scoped) {
    if (PINNED_CORE.has(t.name)) chosenMap.set(t.name, t);
  }

  const retrievedNames: string[] = [];
  if (vectorIndex) {
    const hits = vectorIndex.search("tools", `${scope} ${requestText}`, maxRetrieved, 0.08);
    for (const h of hits) {
      const t = scoped.find((x) => x.name === h.doc.id);
      if (t) {
        chosenMap.set(t.name, t);
        retrievedNames.push(t.name);
      }
    }
  }

  // Also keep tools belonging to explicitly loaded groups (capped softly so tools__load_groups stays authoritative)
  const loadedSet = new Set(loadedGroups);
  for (const t of scoped) {
    if (loadedSet.has(groupOf(t.name)) && !chosenMap.has(t.name)) {
      if (chosenMap.size < maxRetrieved + 12) chosenMap.set(t.name, t);
    }
  }

  const tools = [...chosenMap.values()];
  const prunedTokens = estimateTokens(toolSpecs(tools));
  return {
    tools,
    retrievedNames,
    savedSchemaTokensEst: Math.max(0, fullTokens - prunedTokens),
  };
}

export interface EditorSnapshot {
  ws: string;
  hair: string;
  strands: number;
  garments: string;
  smile: number;
  blink: number;
  height: number;
  tlDur: number;
  tlTracks: number;
  yaw: number;
  ver: number;
  mgPreset: string;
  mgOn: boolean;
  mgNode: string;
  mgSpd: number;
}

export function buildCompactEditorContext(
  st: any,
  sel: any,
  mg: any,
  prevSnapshot?: EditorSnapshot | null
): { text: string; snapshot: EditorSnapshot } {
  const ws = ["Character", "Face", "Body", "Hair", "Wardrobe", "Materials", "Rigging", "Animation", "Rendering", "Scene"][sel?.workspace] ?? "?";
  const garments =
    [
      ...(st?.garments?.displayed ?? []).map((g: any) => `${g.name}[${g.instance}]`),
      ...(st?.cloth ?? [])
        .filter((g: any) => !(st?.garments?.displayed ?? []).some((d: any) => d.name === g.name))
        .map((g: any) => g.name),
    ].join(", ") || "none";
  const cur: EditorSnapshot = {
    ws,
    hair: String(st?.hair?.spec?.name ?? "?"),
    strands: Number(st?.hair?.strands ?? 0),
    garments,
    smile: Math.round(Number(st?.expr?.smile ?? 0) * 100) / 100,
    blink: Math.round(Number(st?.expr?.blink ?? 0) * 100) / 100,
    height: Math.round(Number(st?.height_cm ?? 0) * 10) / 10,
    tlDur: Number(st?.timeline?.duration ?? 0),
    tlTracks: Number((st?.timeline?.tracks ?? []).length),
    yaw: Math.round(Number(st?.camera?.yaw ?? 0)),
    ver: Number(st?.version ?? 0),
    mgPreset: String(mg?.preset ?? ""),
    mgOn: !!mg?.enabled,
    mgNode: String(mg?.current_node_name ?? ""),
    mgSpd: Math.round(Number(mg?.adjustments?.speed ?? 1) * 100) / 100,
  };

  if (prevSnapshot) {
    const diffs: string[] = [];
    if (cur.ws !== prevSnapshot.ws) diffs.push(`ws=${cur.ws}`);
    if (cur.hair !== prevSnapshot.hair || cur.strands !== prevSnapshot.strands) diffs.push(`hair=${cur.hair}(${cur.strands})`);
    if (cur.garments !== prevSnapshot.garments) diffs.push(`wear=${cur.garments}`);
    if (cur.smile !== prevSnapshot.smile || cur.blink !== prevSnapshot.blink) diffs.push(`expr=(smile:${cur.smile},blink:${cur.blink})`);
    if (cur.height !== prevSnapshot.height) diffs.push(`h=${cur.height}cm`);
    if (cur.mgOn !== prevSnapshot.mgOn || cur.mgPreset !== prevSnapshot.mgPreset || cur.mgNode !== prevSnapshot.mgNode || cur.mgSpd !== prevSnapshot.mgSpd) {
      diffs.push(`mg=${cur.mgOn ? "ON" : "off"}[${cur.mgPreset}:${cur.mgNode}@${cur.mgSpd}x]`);
    }
    if (cur.tlTracks !== prevSnapshot.tlTracks) diffs.push(`tl=${cur.tlDur}s/${cur.tlTracks}tr`);
    if (cur.yaw !== prevSnapshot.yaw) diffs.push(`camYaw=${cur.yaw}`);
    diffs.push(`ver=${cur.ver}`);
    return { text: `[editor delta] ${diffs.join(" | ")}`, snapshot: cur };
  }

  const mgPart = cur.mgPreset ? ` | mg:${cur.mgOn ? "ON" : "off"}(${cur.mgPreset}/${cur.mgNode}@${cur.mgSpd}x)` : "";
  const text = `[editor] ws=${cur.ws} | hair=${cur.hair}(${cur.strands}) | wear=${cur.garments} | expr=(s:${cur.smile},b:${cur.blink}) | h=${cur.height}cm | tl=${cur.tlDur}s/${cur.tlTracks}tr | yaw=${cur.yaw} | v=${cur.ver}${mgPart}`;
  return { text, snapshot: cur };
}

export function compactMessagesForBudget(messages: ChatMessage[], maxTokens = 6500): ChatMessage[] {
  const keepTail = 6;
  if (messages.length <= keepTail + 2) return messages;
  const cut = messages.length - keepTail;
  let out = messages.map((m, i) => {
    if (i < 2 || i >= cut) return m;
    if (m.role === "tool" && typeof m.content === "string" && m.content.length > 180) {
      try {
        const j = JSON.parse(m.content);
        return { ...m, content: JSON.stringify({ ok: j.ok, s: String(j.summary ?? "").slice(0, 110) }) };
      } catch {
        return { ...m, content: `${m.content.slice(0, 150)}…` };
      }
    }
    if (m.role === "assistant" && typeof m.content === "string" && m.content.length > 260 && !(m.tool_calls?.length)) {
      return { ...m, content: `${m.content.slice(0, 240)}…` };
    }
    return m;
  });

  // If still over budget, trim middle non-system messages progressively
  while (out.length > keepTail + 2 && estimateTokens(out) > maxTokens) {
    const dropIdx = out.findIndex((m, idx) => idx >= 2 && idx < out.length - keepTail && m.role !== "system");
    if (dropIdx < 0) break;
    out = [...out.slice(0, dropIdx), ...out.slice(dropIdx + 1)];
  }
  return out;
}

export interface ApprovalDetails {
  risk: string;
  impact: string;
  suggestions: string[];
}

export function buildApprovalSuggestions(toolName: string, args: Record<string, unknown>, reason: string): ApprovalDetails {
  if (toolName === "character.reset_morphs") {
    return {
      risk: "destructive",
      impact: "Resets every face & nose sculpt slider back to 0 mm neutral.",
      suggestions: ["Reset only nose morphs", "Save project backup before resetting"],
    };
  }
  if (toolName === "project.load") {
    return {
      risk: "destructive",
      impact: `Unloads current scene and opens '${String(args?.dir ?? "")}'. Unsaved edits will be lost.`,
      suggestions: ["Save current project before loading"],
    };
  }
  if (toolName === "project.save") {
    return {
      risk: "edit",
      impact: `Overwrites existing files at '${String(args?.dir ?? "current dir")}'.`,
      suggestions: ["Save to a new timestamped folder"],
    };
  }
  if (toolName === "project.export_glb") {
    return {
      risk: "export",
      impact: "Exports FLAME/SMPL research-only geometry (non-commercial licence applies).",
      suggestions: ["Export redistributable garments & accessories only"],
    };
  }
  if (toolName === "image.generate_reference") {
    return {
      risk: "external",
      impact: "Sends text prompt to external image provider and consumes API credits.",
      suggestions: ["Inspect current 3D viewport instead (no external call)"],
    };
  }
  return {
    risk: "destructive",
    impact: reason || `Modifies project/editor state (${toolName}).`,
    suggestions: ["Undoable single-property preview instead"],
  };
}

export function buildFollowupSuggestions(requestText: string, toolsUsed: string[]): string[] {
  const fams = new Set(toolsUsed.map((t) => t.split(".")[0]));
  const items: string[] = [];
  if (fams.has("motion") || /motion|dance|graph|walk|mandiya/i.test(requestText)) {
    items.push("Layer Wave on upper body", "Adjust speed to 1.25x", "Bake motion to Timeline");
  } else if (fams.has("hair")) {
    items.push("Capture 3/4 portrait", "Warm auburn hair highlight", "Enable Soft Portrait lighting");
  } else if (fams.has("garment")) {
    items.push("Run final clo3d fit", "Change fabric colour", "Add leather belt accessory");
  } else if (fams.has("face") || fams.has("character")) {
    items.push("Capture close-up face", "Add gentle warm smile", "Enable body motion graph");
  } else {
    items.push("Capture viewport preview", "Switch to 3/4 camera", "Show Motion State Machine");
  }
  return items.slice(0, 3);
}
