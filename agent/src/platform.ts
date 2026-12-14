// Platform helpers for the agent (Windows and Linux). The agent only talks to the editor through the bridge; these
// cover the few places where it touches the local system: module paths, the project's Python interpreter, the editor
// executable used by the end-to-end tests, and path comparisons.
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";

export const IS_WINDOWS = process.platform === "win32";

/** Directory of an ES module (import.meta.url). URL.pathname is "/D:/..." on Windows, which path.resolve mangles. */
export function moduleDir(metaUrl: string): string {
  return path.dirname(fileURLToPath(metaUrl));
}

/** Separator of path lists in environment variables (FB_PROJECT_ROOTS): ';' on Windows (':' is in drive letters). */
export const PATH_LIST_SEP = IS_WINDOWS ? ";" : ":";

/** Project virtual-environment interpreter, falling back to the one on PATH. */
export function projectPython(repoRoot: string): string {
  const venv = IS_WINDOWS ? path.join(repoRoot, ".venv", "Scripts", "python.exe") : path.join(repoRoot, ".venv", "bin", "python");
  if (fs.existsSync(venv)) return venv;
  return IS_WINDOWS ? "python" : "python3";
}

/** The built editor: the newest of the CMake preset builds, else the legacy Linux build directory.
 *  FB_EDITOR_EXE overrides. */
export function editorExecutable(repoRoot: string): string {
  if (process.env.FB_EDITOR_EXE) return process.env.FB_EDITOR_EXE;
  const exe = IS_WINDOWS ? "character-creator.exe" : "character-creator";
  const cands: string[] = [];
  const buildDir = path.join(repoRoot, "build");
  if (fs.existsSync(buildDir)) for (const d of fs.readdirSync(buildDir)) cands.push(path.join(buildDir, d, "bin", exe));
  cands.push(path.join(repoRoot, "app", "build", "bin", exe));
  const found = cands.filter((c) => fs.existsSync(c)).sort((a, b) => fs.statSync(b).mtimeMs - fs.statSync(a).mtimeMs);
  return found[0] ?? cands[cands.length - 1];
}

/** A private bridge endpoint for one test editor instance. */
export function testEndpoint(name: string): string {
  if (IS_WINDOWS) return `\\\\.\\pipe\\character-creator-test-${process.pid}-${name}`;
  return path.join(process.env.XDG_RUNTIME_DIR ?? "/tmp", `fb_test_${process.pid}_${name}.sock`);
}

/** Path equality for containment checks: Windows file names are case-insensitive. */
export function normalizeForCompare(p: string): string {
  const r = path.resolve(p);
  return IS_WINDOWS ? r.toLowerCase() : r;
}
