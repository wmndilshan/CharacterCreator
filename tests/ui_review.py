#!/usr/bin/env python3
"""Phase 20 UI review: launch the editor with a head, capture the full window in a few states (default studio, AI
assistant open, command palette) for UX review.
usage: ui_review.py <head_dir> <out_dir>"""
import os, subprocess, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import cc_testenv
import safe_paths
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from bridge_client import wait_for_socket
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def main(argv=None):
    """standalone driver (never collected by pytest; importing this module does nothing)"""
    argv = sys.argv if argv is None else argv
    if len(argv) < 3:
        print("usage: ui_review.py <head_dir> <out_dir>", file=sys.stderr)
        return 2
    head, OUT = os.path.abspath(argv[1]), os.path.abspath(argv[2])
    OUT = str(safe_paths.validate_output_dir(OUT))   # refuses sources, tests, home, symlink escapes
    os.makedirs(OUT, exist_ok=True)
    env = dict(os.environ, FBH_SKIN_ATLAS=os.path.join(head, "skin.png"))
    p = cc_testenv.popen_editor([cc_testenv.editor_bin(), "--obj", os.path.join(head, "head.obj"), "--rig", os.path.join(head, "rig.json"),
                          "--fbh-style", "ponytail_low", "--body", "--bridge", "--bridge-out", OUT],
                         cwd=ROOT, env=env, stdout=open(os.path.join(OUT, "app.log"), "w"), stderr=subprocess.STDOUT)
    b = wait_for_socket(pid=p.pid); b.s.settimeout(600)
    try:
        b.call("session.open", client="ui_review", lock_input=True)
        b.call("studio.resize_window", width=1600, height=900); time.sleep(1.0)
        b.call("studio.wait_for_idle", timeout_ms=180000)
        b.call("cmd.camera", view="face"); time.sleep(2.0)
        print(b.call("studio.capture_screenshot", name="ui_default")["file"])
        for name, label in (("ui_assistant", "AI Assistant"), ("ui_palette", "Command Palette")):
            b.call("studio.click_control", label=label); time.sleep(1.5)
            print(b.call("studio.capture_screenshot", name=name)["file"])
            b.call("studio.click_control", label=label); time.sleep(0.5)
    finally:
        try: b.call("session.close")
        except Exception: pass
        p.kill()
    return 0


if __name__ == "__main__":
    sys.exit(main())
