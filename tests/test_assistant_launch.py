#!/usr/bin/env python3
"""Phase 20 E2E: the AI panel's offline card -> Start Assistant spawns the agent daemon -> it attaches; command palette
v2; typed photo.status. Captures full-window screenshots. usage: test_assistant_launch.py <head_dir> <out_dir>"""
import os, subprocess, sys, time, json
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
        print("usage: test_assistant_launch.py <head_dir> <out_dir>", file=sys.stderr)
        return 2
    head, OUT = os.path.abspath(argv[1]), os.path.abspath(argv[2])
    OUT = str(safe_paths.validate_output_dir(OUT))   # refuses sources, tests, home, symlink escapes
    os.makedirs(OUT, exist_ok=True)
    env = dict(os.environ, FBH_SKIN_ATLAS=os.path.join(head, "skin.png"))
    env.pop("DEEPSEEK_API_KEY", None)                      # offline provider: no key is used or needed for this test
    p = cc_testenv.popen_editor([cc_testenv.editor_bin(), "--obj", os.path.join(head, "head.obj"), "--rig", os.path.join(head, "rig.json"),
                          "--fbh-style", "ponytail_low", "--body", "--bridge", "--bridge-out", OUT],
                         cwd=ROOT, env=env, stdout=open(os.path.join(OUT, "app.log"), "w"), stderr=subprocess.STDOUT)
    b = wait_for_socket(pid=p.pid); b.s.settimeout(600)
    res = {}
    def daemons():
        out = []
        for d in os.listdir("/proc"):
            if d.isdigit() and int(d) != os.getpid():
                try: cmd = open(f"/proc/{d}/cmdline", "rb").read().split(b"\0")
                except OSError: continue
                if any(x.endswith(b"dist/src/api/daemon.js") for x in cmd): out.append(int(d))
        return out
    try:
        b.call("session.open", client="ui_e2e", lock_input=True)
        b.call("studio.resize_window", width=1600, height=900); time.sleep(1.0)
        b.call("studio.wait_for_idle", timeout_ms=180000)
        b.call("cmd.camera", view="face"); time.sleep(1.0)
        print(b.call("studio.capture_screenshot", name="default_status")["file"])
        b.call("studio.click_control", label="AI Assistant"); time.sleep(1.0)
        print(b.call("studio.capture_screenshot", name="assistant_offline")["file"])
        b.call("studio.click_control", label="Start Assistant")
        t0 = time.time(); conn = False
        while time.time() - t0 < 40:
            st = b.call("studio.get_state")
            a = st.get("assistant") or st.get("state", {}).get("assistant", {}) or {}
            if a.get("connected") or a.get("agent_connected"): conn = True; break
            time.sleep(1.0)
        res["agent_connected"] = conn; res["connect_s"] = round(time.time() - t0, 1); res["daemons"] = len(daemons())
        time.sleep(1.5)
        print(b.call("studio.capture_screenshot", name="assistant_started")["file"])
        b.call("studio.click_control", label="AI Assistant"); time.sleep(0.5)
        b.call("studio.click_control", label="Command Palette"); time.sleep(1.0)
        print(b.call("studio.capture_screenshot", name="palette_v2")["file"])
        b.call("studio.click_control", label="Command Palette"); time.sleep(0.5)
        res["photo_status"] = b.call("photo.status")
        try: b.call("photo.build", front="/nonexistent.jpg"); res["photo_build_bad_path"] = "accepted (BUG)"
        except Exception as e: res["photo_build_bad_path"] = str(e)[:80]
    finally:
        try: b.call("session.close")
        except Exception: pass
        p.kill()
        for d in daemons():
            try: os.kill(d, 15)
            except OSError: pass
    print(json.dumps(res, indent=1, default=str))
    return 0


if __name__ == "__main__":
    sys.exit(main())
