#!/usr/bin/env python3
"""Verify and restore CharacterCreator's runtime assets (cross-platform; replaces restore.sh's rsync + sha256sum).

The runtime assets are not in git (FLAME / SMPL licences, photo-derived personal data). They live in a separate
folder that mirrors the repository layout, normally the sibling checkout ``../CharacterCreatorAssets`` with a
``MANIFEST.sha256`` in ``sha256sum`` format (``<hex>  assets/<path>``).

Commands
    verify   hash every manifest entry in the asset source (default) or in the repository's assets/ (--target repo)
    restore  copy missing files from the source into the repository's assets/ (verified, staged, atomic)
    status   list the asset folders the editor will use and which feature groups are complete

The editor can load the assets straight from the sibling folder (see docs/windows/ASSETS.md), so ``restore`` is only
needed for a self-contained checkout. Nothing here prints file contents; reports contain paths, sizes and hashes only.

Exit codes: 0 all good, 1 missing/corrupt files, 2 usage or configuration error.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import shutil
import sys
import time
from dataclasses import dataclass, field
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
CHUNK = 4 << 20  # streamed hashing: never more than 4 MiB of a model in memory

# Feature groups: which asset sub-folders each part of the program needs. "required" groups gate the editor.
GROUPS: dict[str, tuple[bool, tuple[str, ...]]] = {
    "editor-head": (True, ("assets/heads/", "assets/skin/", "assets/parametric/", "assets/subjects.json")),
    "editor-body": (True, ("assets/body/",)),
    "garments": (True, ("assets/clo3d/", "assets/garments/")),
    "ui": (False, ("assets/thumbs/", "assets/ui/", "assets/custom_parts/")),
    "photo-pipeline": (False, ("assets/external/",)),
    "video-motion": (False, ("assets/models/",)),
    "scan-detail": (False, ("assets/third_party/",)),
}


@dataclass
class Entry:
    digest: str
    rel: str  # POSIX-style, relative to the asset source root ("assets/heads/x.obj")


@dataclass
class Report:
    ok: list[str] = field(default_factory=list)
    missing: list[str] = field(default_factory=list)
    corrupt: list[str] = field(default_factory=list)
    errors: list[tuple[str, str]] = field(default_factory=list)
    bytes_hashed: int = 0

    @property
    def passed(self) -> bool:
        return not (self.missing or self.corrupt or self.errors)


def long_path(p: Path) -> str:
    """Windows paths past MAX_PATH need the \\\\?\\ prefix unless long paths are enabled system-wide."""
    s = str(p.resolve())
    if os.name == "nt" and len(s) >= 240 and not s.startswith("\\\\?\\"):
        return "\\\\?\\" + s
    return s


def parse_manifest(path: Path) -> list[Entry]:
    entries: list[Entry] = []
    with open(path, "r", encoding="utf-8") as f:
        for n, raw in enumerate(f, 1):
            line = raw.rstrip("\r\n")
            if not line.strip() or line.startswith("#"):
                continue
            digest, sep, rel = line.partition(" ")
            rel = rel.lstrip(" ")
            if rel.startswith("*"):  # sha256sum binary-mode marker
                rel = rel[1:]
            if not sep or len(digest) != 64 or not rel:
                raise ValueError(f"{path}:{n}: not a sha256sum line")
            rel = rel.replace("\\", "/")
            if rel.startswith("/") or ".." in Path(rel).parts:
                raise ValueError(f"{path}:{n}: unsafe path {rel!r}")
            entries.append(Entry(digest.lower(), rel))
    return entries


def sha256(path: Path) -> tuple[str, int]:
    h = hashlib.sha256()
    size = 0
    with open(long_path(path), "rb") as f:
        while chunk := f.read(CHUNK):
            h.update(chunk)
            size += len(chunk)
    return h.hexdigest(), size


def find_source(arg: str | None) -> Path:
    cands = [Path(arg)] if arg else []
    if os.environ.get("CC_ASSET_SOURCE"):
        cands.append(Path(os.environ["CC_ASSET_SOURCE"]))
    cands.append(REPO.parent / "CharacterCreatorAssets")
    for c in cands:
        c = c.expanduser()
        if (c / "MANIFEST.sha256").is_file():
            return c.resolve()
        if c.name == "assets" and (c.parent / "MANIFEST.sha256").is_file():
            return c.parent.resolve()
    raise SystemExit(f"error: no asset source with MANIFEST.sha256 found (tried: {', '.join(map(str, cands))}). "
                     "Pass --source <dir> or set CC_ASSET_SOURCE.")


def progress(i: int, n: int, t0: float, label: str) -> None:
    if not sys.stderr.isatty():
        return
    rate = i / max(time.monotonic() - t0, 1e-6)
    sys.stderr.write(f"\r  {label} {i}/{n} ({rate:.0f} files/s)   ")
    sys.stderr.flush()
    if i == n:
        sys.stderr.write("\n")


def verify(entries: list[Entry], base: Path, quick: bool = False) -> Report:
    r = Report()
    t0 = time.monotonic()
    for i, e in enumerate(entries, 1):
        p = base / e.rel
        try:
            if not p.is_file():
                r.missing.append(e.rel)
            elif quick:
                r.ok.append(e.rel)
            else:
                d, size = sha256(p)
                r.bytes_hashed += size
                (r.ok if d == e.digest else r.corrupt).append(e.rel)
        except OSError as ex:
            r.errors.append((e.rel, ex.strerror or str(ex)))
        progress(i, len(entries), t0, "hashing" if not quick else "checking")
    return r


def group_status(entries: list[Entry], report: Report) -> dict[str, dict]:
    bad = set(report.missing) | set(report.corrupt) | {e for e, _ in report.errors}
    out = {}
    for name, (required, prefixes) in GROUPS.items():
        files = [e.rel for e in entries if any(e.rel == p or e.rel.startswith(p) for p in prefixes)]
        failed = [f for f in files if f in bad]
        out[name] = {"required": required, "files": len(files), "failed": len(failed), "complete": bool(files) and not failed}
    return out


def print_report(title: str, entries: list[Entry], r: Report, groups: dict[str, dict], limit: int) -> None:
    print(f"{title}: {len(r.ok)}/{len(entries)} OK, {len(r.missing)} missing, {len(r.corrupt)} hash mismatch, "
          f"{len(r.errors)} unreadable ({r.bytes_hashed / 2**20:.0f} MiB hashed)")
    for label, items in (("MISSING", r.missing), ("MISMATCH", r.corrupt)):
        for rel in items[:limit]:
            print(f"  {label:8} {rel}")
        if len(items) > limit:
            print(f"  ... {len(items) - limit} more {label.lower()}")
    for rel, why in r.errors[:limit]:
        print(f"  ERROR    {rel}: {why}")
    print("feature groups:")
    for name, g in groups.items():
        state = "complete" if g["complete"] else ("EMPTY" if not g["files"] else f"{g['failed']} bad")
        print(f"  {name:15} {'required' if g['required'] else 'optional':8} {g['files']:4} files  {state}")


def write_json(path: Path | None, payload: dict) -> None:
    if not path:
        return
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(payload, indent=1), encoding="utf-8")
    print(f"report: {path}")


def cmd_verify(a: argparse.Namespace) -> int:
    src = find_source(a.source)
    entries = parse_manifest(src / "MANIFEST.sha256")
    base = src if a.target == "source" else REPO
    r = verify(entries, base, quick=a.quick)
    groups = group_status(entries, r)
    print(f"manifest: {src / 'MANIFEST.sha256'} ({len(entries)} entries)")
    print_report(f"verify {a.target} ({base})", entries, r, groups, a.limit)
    write_json(Path(a.json) if a.json else None, {
        "manifest": str(src / "MANIFEST.sha256"), "target": a.target, "base": str(base), "entries": len(entries),
        "ok": len(r.ok), "missing": r.missing, "mismatch": r.corrupt, "errors": r.errors,
        "bytes_hashed": r.bytes_hashed, "groups": groups, "quick": a.quick, "passed": r.passed})
    required_ok = all(g["complete"] for g in groups.values() if g["required"])
    if not required_ok:
        print("RESULT: required assets are missing or corrupt", file=sys.stderr)
    return 0 if r.passed else 1


def cmd_restore(a: argparse.Namespace) -> int:
    src = find_source(a.source)
    entries = parse_manifest(src / "MANIFEST.sha256")
    copied = skipped = replaced = 0
    failures: list[tuple[str, str]] = []
    t0 = time.monotonic()
    for i, e in enumerate(entries, 1):
        s, d = src / e.rel, REPO / e.rel
        try:
            if not s.is_file():
                failures.append((e.rel, "absent from the source"))
                continue
            if d.is_file():
                if a.quick or sha256(d)[0] == e.digest:
                    skipped += 1
                    continue
                if not a.overwrite:
                    failures.append((e.rel, "differs from the manifest (use --overwrite to replace)"))
                    continue
                replaced += 1
            if a.dry_run:
                print(f"  would copy {e.rel}")
                copied += 1
                continue
            d.parent.mkdir(parents=True, exist_ok=True)
            stage = d.with_name(d.name + ".cc-partial")
            shutil.copyfile(long_path(s), long_path(stage))
            got = sha256(stage)[0]
            if got != e.digest:  # the source itself is damaged: never install a bad copy
                os.remove(long_path(stage))
                failures.append((e.rel, "source file does not match the manifest"))
                continue
            os.replace(long_path(stage), long_path(d))  # atomic on the same volume
            copied += 1
        except OSError as ex:
            failures.append((e.rel, ex.strerror or str(ex)))
        progress(i, len(entries), t0, "restoring")
    verb = "would copy" if a.dry_run else "copied"
    print(f"restore from {src} into {REPO / 'assets'}: {verb} {copied} (of which {replaced} replaced), "
          f"{skipped} already present, {len(failures)} failed")
    for rel, why in failures[: a.limit]:
        print(f"  FAILED {rel}: {why}")
    return 0 if not failures else 1


def cmd_status(a: argparse.Namespace) -> int:
    try:
        src = find_source(a.source)
    except SystemExit as ex:
        print(ex)
        src = None
    print(f"repository:   {REPO}")
    print(f"asset source: {src or '(none)'}")
    env = os.environ.get("FB_ASSET_ROOT")
    print(f"FB_ASSET_ROOT: {env or '(unset)'}")
    if src:
        entries = parse_manifest(src / "MANIFEST.sha256")
        for label, base in (("source", src), ("repo", REPO)):
            r = verify(entries, base, quick=True)
            g = group_status(entries, r)
            done = [n for n, v in g.items() if v["complete"]]
            print(f"{label:6}: {len(r.ok)}/{len(entries)} files present; complete groups: {', '.join(done) or 'none'}")
    return 0


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--source", help="asset source folder containing MANIFEST.sha256 (default: ../CharacterCreatorAssets)")
    ap.add_argument("--limit", type=int, default=25, help="max paths listed per category")
    sub = ap.add_subparsers(dest="cmd", required=True)
    v = sub.add_parser("verify", help="hash-check the assets against the manifest")
    v.add_argument("--target", choices=("source", "repo"), default="source",
                   help="check the asset source itself (default) or the copy restored into the repository")
    v.add_argument("--quick", action="store_true", help="presence only, no hashing")
    v.add_argument("--json", help="also write a machine-readable report here")
    r = sub.add_parser("restore", help="copy assets into the repository's assets/ folder")
    r.add_argument("--dry-run", action="store_true", help="list what would be copied")
    r.add_argument("--overwrite", action="store_true", help="replace repository files whose hash differs")
    r.add_argument("--quick", action="store_true", help="treat existing files as correct without hashing them")
    sub.add_parser("status", help="summarise where the editor will find its assets")
    a = ap.parse_args(argv)
    try:
        return {"verify": cmd_verify, "restore": cmd_restore, "status": cmd_status}[a.cmd](a)
    except ValueError as ex:
        print(f"error: {ex}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
