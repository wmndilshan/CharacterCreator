#!/usr/bin/env python3
"""the photo workflow exactly as a user runs it - Photo Workspace (FB_PHOTO_OBS cache) -> Build head ->
wait until the app adopted the result -> fixed captures (face, 3/4, close-up, both ears).
usage: test_photo_workflow.py <obs_dir> <out_dir>"""
import json, os, shutil, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from bridge_inventory import launch
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
obs_src, OUT = sys.argv[1], os.path.abspath(sys.argv[2])
shutil.rmtree(OUT, ignore_errors=True); os.makedirs(OUT)
obs = os.path.join(OUT, "obs"); shutil.copytree(obs_src, obs)
os.environ["FB_PHOTO_OBS"] = obs
p, b = launch(OUT); b.s.settimeout(1800)
try:
    b.call("session.open", client="workflow", lock_input=True)
    b.call("studio.wait_for_idle", timeout_ms=180000)
    b.call("studio.click_control", selector={"label": "Character", "panel": "FBWorkspaces"})
    b.call("studio.click_control", selector={"label": "Open Photo Workspace"}); time.sleep(1.5)
    b.call("studio.click_control", selector={"label": "Build the head from the aligned photos"})
    t0 = time.time(); time.sleep(5)
    while time.time() - t0 < 1500:
        ph = b.call("studio.get_state")["state"].get("photo", {})
        if not ph.get("busy", True):
            break
        time.sleep(5)
    time.sleep(8)
    meta = json.load(open(os.path.join(ROOT, "artifacts/photo_builds/studio_photo/character_meta.json")))
    print("build s", round(time.time() - t0, 1), "vertices", b.call("studio.get_state")["state"].get("photo", {}).get("head_vertices"),
          "ears", (meta.get("real_ears") or {}).get("vertices"), "scan", meta.get("scan_detail"))
    b.call("studio.click_control", selector={"label": "Close Photo Workspace"}); time.sleep(1)
    for name, yaw, dist in (("front", 0.0, 0.62), ("three", 32.0, 0.55), ("close", 18.0, 0.30), ("ear_right", 90.0, 0.42), ("ear_left", -90.0, 0.42)):
        b.call("cmd.camera", view="face"); b.call("cmd.camera", yaw=yaw, dist=dist, pitch=2.0); time.sleep(2.0)
        print(b.call("studio.capture_viewport", name=name)["file"])
except Exception:
    import traceback; traceback.print_exc()
finally:
    try: b.call("session.close")
    except Exception: pass
    p.kill()
