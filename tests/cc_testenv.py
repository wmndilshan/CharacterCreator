"""Shared environment for the GUI / bridge test suites (Windows and Linux).

- editor_bin():  the built editor (FB_EDITOR_EXE, else the newest build/<preset>/bin, else the legacy app/build/bin)
- asset(rel):    an asset path resolved like the editor's cc::assets overlay (FB_ASSET_ROOT, ../CharacterCreatorAssets,
                 <repo>/assets), so tests pass real heads to --obj wherever the restricted assets are kept
- popen_editor(): subprocess.Popen whose terminate() shuts the editor down gracefully on every platform. Windows has no
                 SIGTERM (Popen.terminate() is TerminateProcess, a hard kill), so the editor is asked to quit through
                 the bridge (studio.quit) and only killed if it does not exit.
"""
from __future__ import annotations

import glob
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
IS_WINDOWS = os.name == "nt"
EXE_NAME = "character-creator.exe" if IS_WINDOWS else "character-creator"


def editor_bin() -> str:
    if os.environ.get("FB_EDITOR_EXE"):
        return os.environ["FB_EDITOR_EXE"]
    cands = glob.glob(os.path.join(ROOT, "build", "*", "bin", EXE_NAME))
    cands = sorted(cands, key=os.path.getmtime, reverse=True)
    legacy = os.path.join(ROOT, "app", "build", "bin", EXE_NAME)
    return cands[0] if cands else legacy


def asset_layers() -> list[str]:
    layers = []
    for d in filter(None, os.environ.get("FB_ASSET_ROOT", "").split(os.pathsep)):
        layers.append(os.path.join(d, "assets") if os.path.isdir(os.path.join(d, "assets")) and not os.path.isdir(os.path.join(d, "heads")) else d)
    layers.append(os.path.join(os.path.dirname(ROOT), "CharacterCreatorAssets", "assets"))
    layers.append(os.path.join(ROOT, "assets"))
    return [l for l in layers if os.path.isdir(l)]


def asset(rel: str) -> str:
    rel = rel.replace("\\", "/")
    if rel.startswith("assets/"):
        rel = rel[len("assets/"):]
    for layer in asset_layers():
        p = os.path.join(layer, *rel.split("/"))
        if os.path.exists(p):
            return p
    return os.path.join(ROOT, "assets", *rel.split("/"))


class EditorProcess(subprocess.Popen):
    """Popen for the editor; set .endpoint (bridge path) once known to enable the graceful Windows shutdown."""

    endpoint: str | None = None

    def terminate(self):
        if IS_WINDOWS and self.poll() is None and self.endpoint:
            try:
                sys.path.insert(0, os.path.dirname(__file__))
                from bridge_client import Bridge
                b = Bridge(self.endpoint, timeout=5)
                b.call("studio.quit")
                b.close()
                return
            except Exception:
                pass
        super().terminate()


def popen_editor(args, **kw) -> EditorProcess:
    kw.setdefault("cwd", ROOT)
    # one render quality per picture: the refined still view (test_still_view.py) would come in at a moment of its own
    env = kw.setdefault("env", dict(os.environ))
    env.setdefault("FB_STILL_VIEW", "0")
    return EditorProcess(list(args), **kw)
