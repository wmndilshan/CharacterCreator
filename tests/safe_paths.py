"""Output-directory safety for the test drivers.

Every driver that deletes or recreates an output directory goes through reset_output_dir(); drivers that only write
into one go through validate_output_dir(). Both resolve the path canonically (symlinks included) and refuse anything
that is not strictly inside an approved disposable root (the repo's artifacts/ and cache/, or the system temp dir),
anything that is or contains a protected location (filesystem root, home, the project parent, the repository, its
.git, sources, tests, assets, the sibling asset and research trees), '..' traversal and empty paths.

reset_output_dir() deletes an existing directory only when the caller owns it: the driver's own hard-coded default
location (owned by construction), a directory carrying this driver's ownership marker, or an empty directory. A
user-supplied path that already holds someone else's files is refused, never cleaned.

Background: test_photo_workflow.py once ran `shutil.rmtree(sys.argv[2])` at import time; under `pytest -q tests/`
that was the tests directory (phase 5 report, docs/research/test-safety-and-profile-gate.md)."""
from __future__ import annotations

import os
import shutil
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MARKER = ".cc_test_output"


class UnsafeOutputPath(ValueError):
    """the path may not be written or deleted by a test driver"""


def approved_roots() -> tuple[Path, ...]:
    return tuple(Path(os.path.realpath(p)) for p in (ROOT / "artifacts", ROOT / "cache", tempfile.gettempdir()))


def protected_paths() -> set[Path]:
    home = Path(os.path.realpath(os.path.expanduser("~")))
    prot = {Path("/"), home, ROOT.parent, ROOT, ROOT / ".git",
            ROOT.parent / "CharacterCreatorAssets", ROOT.parent / "recon_research"}
    keep = {"artifacts", "cache"}
    try:
        prot |= {ROOT / e.name for e in os.scandir(ROOT) if e.name not in keep}
    except OSError:
        pass
    return {Path(os.path.realpath(p)) for p in prot}


def _inside(p: Path, root: Path) -> bool:
    return p != root and p.is_relative_to(root)


def validate_output_dir(path, approved: tuple[Path, ...] | None = None) -> Path:
    """canonical, approved output directory for `path`, else UnsafeOutputPath"""
    if path is None or not str(path).strip():
        raise UnsafeOutputPath("no output directory given")
    raw = Path(str(path))
    if ".." in raw.parts:
        raise UnsafeOutputPath(f"'..' in output path: {path}")
    res = Path(os.path.realpath(raw))                 # absolute, every symlink resolved
    for p in protected_paths():
        if res == p or _inside(p, res):
            raise UnsafeOutputPath(f"{res} is, or contains, a protected location ({p})")
    roots = approved if approved is not None else approved_roots()
    if not any(_inside(res, Path(os.path.realpath(a))) for a in roots):
        raise UnsafeOutputPath(f"{res} is not inside an approved output root ({', '.join(map(str, roots))})")
    return res


def reset_output_dir(path, owner: str, default: bool = False, approved: tuple[Path, ...] | None = None) -> Path:
    """validate, delete the previous output if this driver owns it, recreate it with the ownership marker.
    default=True only for the driver's own hard-coded location (not for anything taken from the command line)."""
    if not owner or "\n" in owner:
        raise ValueError("owner must be a single-line driver name")
    res = validate_output_dir(path, approved)
    if os.path.lexists(res):
        if not res.is_dir():
            raise UnsafeOutputPath(f"{res} exists and is not a directory")
        marker = res / MARKER
        mine = marker.is_file() and marker.read_text().strip() == owner
        if not (default or mine or not any(res.iterdir())):
            raise UnsafeOutputPath(f"{res} already exists and is not owned by {owner} (no {MARKER} marker): "
                                   f"choose a new output directory")
        shutil.rmtree(res)
    res.mkdir(parents=True)
    (res / MARKER).write_text(owner + "\n")
    return res
