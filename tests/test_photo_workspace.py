#!/usr/bin/env python3
"""Phase 20 Photo Workspace through real GUI input, on a prepared 4-view cache (prepare_photo_views.py + photo_points.py).
  * the window opens with four views, each with points and a reference head
  * part filter (Nose) + dragging a photo point moves it and Save writes it as edited
  * every view shows its reference picture with the same point ids
  * segmentation: a paint stroke changes the labels and Save writes the parsing PNG
usage: test_photo_workspace.py <obs_dir copy>   (the directory is modified)
"""
import json, os, shutil, sys, time
import numpy as np
from PIL import Image
sys.path.insert(0, os.path.dirname(__file__))
import safe_paths
from bridge_inventory import launch

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "artifacts/tests/photo_ws/gui")
checks = []


def check(name, ok, detail=None):
    checks.append({"name": name, "pass": bool(ok), "detail": detail})
    print(("ok   " if ok else "FAIL ") + name + ("" if ok else "  " + json.dumps(detail, default=str)[:300]), flush=True)


def main():
    src = sys.argv[1]
    safe_paths.reset_output_dir(OUT, "test_photo_workspace", default=True)
    os.makedirs(OUT, exist_ok=True)
    obs = os.path.join(OUT, "obs")
    shutil.copytree(src, obs)
    os.environ["FB_PHOTO_OBS"] = obs
    p, b = launch(OUT)
    b.s.settimeout(600)

    def ctl(label):
        tree = b.call("studio.get_ui_tree", limit=6000)["controls"]
        c = next((c for c in tree if c["label"] == label), None)
        return None if c is None else ((c["rect"][0] + c["rect"][2]) / 2, (c["rect"][1] + c["rect"][3]) / 2)

    try:
        b.call("session.open", client="p20-photo-ws", lock_input=True)
        b.call("studio.wait_for_idle", timeout_ms=180000)
        b.call("studio.click_control", selector={"label": "Character", "panel": "FBWorkspaces"})
        b.call("studio.click_control", selector={"label": "Open Photo Workspace"})
        time.sleep(1.5)
        b.call("studio.capture_screenshot", name="ws_front_all")
        views = {v: ctl("View " + v) is not None for v in ("Front", "Left", "Right", "Back")}
        n_front = sum(1 for k in range(68) if ctl(f"photopt:{k}"))
        n_ref = sum(1 for k in range(68) if ctl(f"refpt:{k}"))
        check("workspace opens with four views; front shows 68 photo points and 68 reference points", all(views.values()) and n_front == 68 and n_ref == 68,
              {"views": views, "photo": n_front, "ref": n_ref})

        b.call("studio.click_control", selector={"label": "Part Nose"})
        time.sleep(0.5)
        b.call("studio.capture_screenshot", name="ws_front_nose")
        nose_pts = [k for k in range(68) if ctl(f"photopt:{k}")]
        check("part filter shows only the nose points (27-35)", nose_pts == list(range(27, 36)), nose_pts)
        h = ctl("photopt:30")
        before = json.load(open(os.path.join(obs, "alignment.json")))["views"]["front"]["points"]["30"]
        if h:
            b.call("studio.drag_at", x=h[0], y=h[1], dx=18, dy=10, steps=10)
            time.sleep(0.3)
        b.call("studio.click_control", selector={"label": "Save alignment"})
        time.sleep(0.5)
        after = json.load(open(os.path.join(obs, "alignment.json")))["views"]["front"]["points"]["30"]
        lj = json.load(open(os.path.join(obs, "landmarks_68.json")))["landmarks_68_px"][30]
        moved = abs(after["x"] - before["x"]) + abs(after["y"] - before["y"])
        check("dragging nose tip moves it, Save marks it edited and writes landmarks_68.json", h and moved > 5 and after["edited"] and abs(lj[0] - after["x"]) < 1e-3,
              {"before": before, "after": after, "moved_px": moved})

        b.call("studio.click_control", selector={"label": "Part All parts"})
        for v in ("Left", "Right", "Back"):
            b.call("studio.click_control", selector={"label": "View " + v})
            time.sleep(0.6)
            al = json.load(open(os.path.join(obs, "alignment.json")))["views"][v.lower()]
            ids = list(al["points"].keys())
            shown = [i for i in ids if ctl("photopt:" + i)]
            refs = [i for i in ids if ctl("refpt:" + i)]
            b.call("studio.capture_screenshot", name="ws_" + v.lower())
            check(f"{v} view shows its points on the photo and the same ids on the reference head", len(shown) == len(ids) and len(refs) >= len(ids) - 1,
                  {"ids": len(ids), "photo": len(shown), "ref": len(refs)})

        b.call("studio.click_control", selector={"label": "View Front"})
        b.call("studio.click_control", selector={"label": "Segmentation"})
        b.call("studio.click_control", selector={"label": "Class Hair"})
        time.sleep(0.4)
        lab0 = np.array(Image.open(os.path.join(obs, "front_parsing.png")))
        tree = b.call("studio.get_ui_tree", limit=6000)["controls"]
        pane = next(c for c in tree if "PhotoPane" in c["label"])
        x0, y0, x1, y1 = pane["rect"]
        b.call("studio.drag_at", x=(x0 + x1) / 2, y=(y0 + y1) * 0.5 - 40, dx=60, dy=0, steps=12)
        time.sleep(0.3)
        b.call("studio.capture_screenshot", name="ws_segment")
        b.call("studio.click_control", selector={"label": "Save alignment"})
        time.sleep(0.8)
        lab1 = np.array(Image.open(os.path.join(obs, "front_parsing.png")))
        changed = int((lab0 != lab1).sum())
        check("segmentation: a hair stroke repaints labels and Save writes the parsing PNG", changed > 200 and int(((lab1 == 17) & (lab0 != 17)).sum()) > 200,
              {"changed_px": changed})
    finally:
        try:
            b.call("session.close")
        except Exception:
            pass
        p.terminate()
        try:
            p.wait(20)
        except Exception:
            p.kill()
    n = sum(c["pass"] for c in checks)
    json.dump({"checks": checks, "passed": n, "total": len(checks)}, open(os.path.join(OUT, "report.json"), "w"), indent=1)
    print(f"{n}/{len(checks)}")


if __name__ == "__main__":
    main()
