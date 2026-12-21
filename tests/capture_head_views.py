#!/usr/bin/env python3
"""load a head in the app (--obj/--rig) and capture fixed views (face, 3/4, close-up, both ears).
usage: capture_head_views.py <tag> <head_dir> [out_root]   -> <out_root>/app_<tag>/captures/*.png"""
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
        print("usage: capture_head_views.py <tag> <head_dir> [out_root]   -> <out_root>/app_<tag>/captures/*.png", file=sys.stderr)
        return 2
    tag, head = argv[1], os.path.abspath(argv[2])
    OUT = os.path.join(argv[3] if len(argv) > 3 else os.path.join(ROOT, "artifacts/tests/headshot"), f"app_{tag}")
    OUT = str(safe_paths.validate_output_dir(OUT))   # refuses sources, tests, home, symlink escapes
    os.makedirs(OUT, exist_ok=True)
    p = cc_testenv.popen_editor([cc_testenv.editor_bin(), "--obj", os.path.join(head, "head.obj"), "--rig", os.path.join(head, "rig.json"),
                          "--fbh-style", "ponytail_low", "--body", "--body-cam", "0", "--bridge", "--bridge-out", OUT],
                         cwd=ROOT, stdout=open(os.path.join(OUT, "app.log"), "w"), stderr=subprocess.STDOUT)
    b = wait_for_socket(pid=p.pid); b.s.settimeout(600)
    try:
        b.call("session.open", client="capture", lock_input=True)
        b.call("studio.wait_for_idle", timeout_ms=180000)
        for name, yaw, dist in (("front", 0.0, 0.62), ("three", 32.0, 0.55), ("close", 18.0, 0.30), ("ear_right", 90.0, 0.42), ("ear_left", -90.0, 0.42)):
            b.call("cmd.camera", view="face"); b.call("cmd.camera", yaw=yaw, dist=dist, pitch=2.0); time.sleep(2.0)
            print(b.call("studio.capture_viewport", name=name)["file"])
    finally:
        try: b.call("session.close")
        except Exception: pass
        p.kill()
    return 0


if __name__ == "__main__":
    sys.exit(main())
