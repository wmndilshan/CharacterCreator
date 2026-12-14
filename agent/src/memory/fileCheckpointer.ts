// Durable LangGraph checkpointer: MemorySaver's storage persisted to a JSON file after every write (atomic rename), and
// reloaded at start, so an interrupted task (crash, Stop, approval pending) resumes from its last super-step after the
// agent process restarts. Binary checkpoint payloads are stored base64-encoded.
import fs from "node:fs";
import path from "node:path";
import { MemorySaver } from "@langchain/langgraph";

const enc = (_k: string, v: unknown) => (v instanceof Uint8Array ? { __u8: Buffer.from(v).toString("base64") } : v);
const dec = (_k: string, v: any) => (v && typeof v === "object" && typeof v.__u8 === "string" ? new Uint8Array(Buffer.from(v.__u8, "base64")) : v);

export class FileCheckpointer extends MemorySaver {
  constructor(private file: string) {
    super();
    if (fs.existsSync(file)) {
      try {
        const j = JSON.parse(fs.readFileSync(file, "utf8"), dec);
        Object.assign(this.storage, j.storage ?? {});
        Object.assign(this.writes, j.writes ?? {});
      } catch (e) {
        fs.renameSync(file, `${file}.corrupt-${Date.now()}`);
      }
    }
  }

  private flush() {
    fs.mkdirSync(path.dirname(this.file), { recursive: true });
    const tmp = `${this.file}.tmp`;
    fs.writeFileSync(tmp, JSON.stringify({ storage: this.storage, writes: this.writes }, enc));
    fs.renameSync(tmp, this.file);
  }

  override async put(...args: Parameters<MemorySaver["put"]>) {
    const r = await super.put(...args);
    this.flush();
    return r;
  }

  override async putWrites(...args: Parameters<MemorySaver["putWrites"]>) {
    await super.putWrites(...args);
    this.flush();
  }

  threads(): string[] { return Object.keys(this.storage); }
}
