// Runs agent tasks on the LangGraph workflow: registers the runtime, drives approval interrupts (Command resume), and
// resumes interrupted threads from the durable checkpoint.
import path from "node:path";
import fs from "node:fs";
import crypto from "node:crypto";
import { Command } from "@langchain/langgraph";
import { BridgeClient } from "../bridge/client.js";
import { Studio } from "../tools/studio.js";
import { ALL_TOOLS } from "../tools/catalog.js";
import { ToolContext, ToolDef } from "../tools/registry.js";
import { AgentEvent, buildGraph, dropRuntime, registerRuntime, State } from "../graph/agentGraph.js";
import { FileCheckpointer } from "../memory/fileCheckpointer.js";
import { LocalVectorStore, buildToolAndKnowledgeIndex } from "../memory/vectorStore.js";
import { EditorSnapshot } from "../graph/contextOptimizer.js";
import { ChatModel } from "../models/types.js";
import { Budget, DEFAULT_BUDGET } from "../policies/safety.js";
import { createVisionProvider } from "../image/vision.js";
import { createImageProvider } from "../image/generate.js";
import { moduleDir, PATH_LIST_SEP } from "../platform.js";

export const AGENT_ROOT = path.resolve(moduleDir(import.meta.url), "../../..");
export const REPO_ROOT = path.resolve(AGENT_ROOT, "..");

export interface ApprovalRequest {
  type: "approval";
  id: string;
  tool: string;
  args: unknown;
  reason: string;
  risk?: string;
  impact?: string;
  suggestions?: string[];
}
export interface ApprovalDecision { approved: boolean; remember?: boolean; suggestion?: string }
export interface QuestionRequest { type: "question"; id: string; question: string; options: string[]; context?: string }

export interface RunOptions {
  model: ChatModel;
  approve: (req: ApprovalRequest) => Promise<boolean | ApprovalDecision>;
  askUser?: (req: QuestionRequest) => Promise<string>;
  emit?: (e: AgentEvent) => void;
  scope?: string;
  attachViewport?: boolean;
  tools?: ToolDef[];
  budget?: Partial<Budget>;
  taskId?: string;
  abort?: AbortController;
  useFastPath?: boolean;
}

export class AgentRunner {
  readonly checkpointer: FileCheckpointer;
  readonly vectorStore: LocalVectorStore;
  readonly trustedTools = new Set<string>();
  private lastSnapshot: EditorSnapshot | null = null;
  readonly graph: ReturnType<typeof buildGraph>;
  constructor(public bridge: BridgeClient, public outDir = process.env.FB_AGENT_OUT ?? path.join(REPO_ROOT, "artifacts/agent")) {
    fs.mkdirSync(outDir, { recursive: true });
    this.checkpointer = new FileCheckpointer(path.join(outDir, "checkpoints.json"));
    this.vectorStore = new LocalVectorStore(path.join(outDir, "vector_memory.json"));
    buildToolAndKnowledgeIndex(this.vectorStore, ALL_TOOLS);
    this.graph = buildGraph(this.checkpointer);
  }

  clearMemory(): void {
    this.vectorStore.clearNamespace("memory");
    this.vectorStore.save(["memory"]);
    this.lastSnapshot = null;
  }

  resetTrust(): void {
    this.trustedTools.clear();
  }

  approvedRoots(): string[] {
    const extra = (process.env.FB_PROJECT_ROOTS ?? "").split(PATH_LIST_SEP).filter(Boolean);
    return [path.join(REPO_ROOT, "artifacts"), this.outDir, ...extra];
  }

  private context(abort: AbortController): ToolContext {
    return { bridge: this.bridge, studio: new Studio(this.bridge, abort.signal), signal: abort.signal, outDir: this.outDir, approvedRoots: this.approvedRoots(),
             vision: createVisionProvider(), images: createImageProvider(), provenanceFile: path.join(this.outDir, "image_provenance.jsonl"), state: {} };
  }

  private cfg(taskId: string) { return { configurable: { thread_id: taskId }, recursionLimit: 400 }; }

  async run(text: string, o: RunOptions): Promise<State> {
    const taskId = o.taskId ?? crypto.randomUUID();
    const abort = o.abort ?? new AbortController();
    const tools = o.tools ?? ALL_TOOLS;
    if (o.tools) buildToolAndKnowledgeIndex(this.vectorStore, tools);
    registerRuntime(taskId, {
      model: o.model,
      tools,
      ctx: this.context(abort),
      emit: o.emit ?? (() => {}),
      abort,
      budget: { ...DEFAULT_BUDGET, ...(o.budget ?? {}) },
      vectorStore: this.vectorStore,
      trustedTools: this.trustedTools,
      prevSnapshot: this.lastSnapshot,
      onSnapshot: (snap) => { this.lastSnapshot = snap; },
      useFastPath: o.useFastPath,
    });
    try {
      let r: any = await this.graph.invoke({ taskId, request: { text, scope: o.scope ?? "All", attachViewport: !!o.attachViewport } }, this.cfg(taskId));
      r = await this.drainInterrupts(r, taskId, o);
      return r as State;
    } finally {
      dropRuntime(taskId);
    }
  }

  private async drainInterrupts(r: any, taskId: string, o: RunOptions) {
    while (r?.__interrupt__?.length) {
      const val = r.__interrupt__[0].value as ApprovalRequest | QuestionRequest;
      if (val && val.type === "question") {
        o.emit?.({ kind: "question", id: val.id, question: val.question, options: val.options, context: val.context ?? "" });
        const answer = o.askUser ? await o.askUser(val) : (val.options?.[0] ?? "");
        r = await this.graph.invoke(new Command({ resume: { answer } }), this.cfg(taskId));
      } else {
        const req = val as ApprovalRequest;
        o.emit?.({
          kind: "approval",
          id: req.id,
          title: `${req.tool}: ${req.reason}`,
          detail: JSON.stringify(req.args).slice(0, 300),
          tool: req.tool,
          risk: req.risk ?? "destructive",
          impact: req.impact ?? req.reason,
          suggestions: req.suggestions ?? [],
        });
        const raw = await o.approve(req);
        const dec: ApprovalDecision = typeof raw === "boolean"
          ? { approved: raw }
          : { approved: !!raw?.approved, remember: !!raw?.remember, suggestion: raw?.suggestion };
        if (dec.approved && dec.remember) this.trustedTools.add(req.tool);
        r = await this.graph.invoke(new Command({ resume: dec }), this.cfg(taskId));
      }
    }
    return r;
  }

  // resume an interrupted task (agent restart after a crash/stop): re-registers runtime objects and continues from the
  // last checkpointed super-step
  async resume(taskId: string, o: RunOptions): Promise<State | null> {
    const snap = await this.graph.getState(this.cfg(taskId));
    if (!snap?.values?.taskId) return null;
    const abort = o.abort ?? new AbortController();
    registerRuntime(taskId, {
      model: o.model,
      tools: o.tools ?? ALL_TOOLS,
      ctx: this.context(abort),
      emit: o.emit ?? (() => {}),
      abort,
      budget: { ...DEFAULT_BUDGET, ...(o.budget ?? {}) },
      vectorStore: this.vectorStore,
      trustedTools: this.trustedTools,
      prevSnapshot: this.lastSnapshot,
      onSnapshot: (snapShot) => { this.lastSnapshot = snapShot; },
      useFastPath: o.useFastPath,
    });
    try {
      let r: any;
      if (snap.tasks?.some((t: any) => t.interrupts?.length)) r = { __interrupt__: snap.tasks.flatMap((t: any) => t.interrupts) };
      else if (snap.next?.length) r = await this.graph.invoke(null, this.cfg(taskId));
      else return snap.values as State;
      r = await this.drainInterrupts(r, taskId, o);
      return r as State;
    } finally {
      dropRuntime(taskId);
    }
  }

  async pendingThreads(): Promise<string[]> {
    const out: string[] = [];
    for (const t of this.checkpointer.threads()) {
      const s = await this.graph.getState(this.cfg(t));
      if (s?.next?.length) out.push(t);
    }
    return out;
  }
}
