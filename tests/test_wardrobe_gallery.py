#!/usr/bin/env python3
"""Wardrobe gallery (garment engine cards) through real GUI input:
  * clicking an outfit card dresses the character in it (Tee + Jeans)
  * clicking a single-garment card replaces only its slot (Flared Skirt replaces the jeans, the tee stays)
  * dragging a card onto the 3D viewport wears it (Shorts replace the skirt)
-> artifacts/tests/wardrobe_gallery/report.json + captures
"""
import json, os, sys, time
sys.path.insert(0, os.path.dirname(__file__))
import safe_paths
from bridge_inventory import launch

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "artifacts/tests/wardrobe_gallery/gui")
checks = []


def check(name, ok, detail=None):
    checks.append({"name": name, "pass": bool(ok), "detail": detail})
    print(("ok   " if ok else "FAIL ") + name + ("" if ok else "  " + json.dumps(detail, default=str)[:400]), flush=True)


def main():
    safe_paths.reset_output_dir(OUT, "test_wardrobe_gallery", default=True)
    os.makedirs(OUT, exist_ok=True)
    p, b = launch(OUT)
    b.s.settimeout(900)

    def kinds():
        return sorted(g["garmentKind"] for g in b.call("garment.state")["outfit"]["garments"] if g.get("visible", True))

    def ctl(label):
        c = next((c for c in b.call("studio.get_ui_tree", limit=8000)["controls"] if c["label"] == label), None)
        return None if c is None else ((c["rect"][0] + c["rect"][2]) / 2, (c["rect"][1] + c["rect"][3]) / 2)

    try:
        b.call("session.open", client="wardrobe-gallery", lock_input=True)
        b.call("studio.wait_for_idle", timeout_ms=180000)
        b.call("studio.click_control", selector={"label": "Wardrobe", "panel": "FBWorkspaces"})
        time.sleep(0.8)
        b.call("studio.click_control", selector={"label": "Wear Tee + Jeans"})
        time.sleep(0.8)
        check("outfit card: Tee + Jeans dresses the character", kinds() == ["fitted_tee", "jeans"], kinds())
        b.call("studio.capture_screenshot", name="gallery_tee_jeans")

        b.call("studio.click_control", selector={"label": "Bottoms"})
        time.sleep(0.4)
        b.call("studio.click_control", selector={"label": "Wear Flared Skirt"})
        time.sleep(0.8)
        check("garment card replaces its slot only (skirt for jeans, tee stays)", kinds() == ["fitted_tee", "revised_skirt"], kinds())

        src = ctl("Wear Shorts")
        if src:
            # drag the card well into the 3D viewport (left of the inspector panel)
            b.call("studio.drag_at", x=src[0], y=src[1], dx=-(src[0] - 420), dy=0, steps=24)
            time.sleep(0.8)
        check("dragging the Shorts card onto the character wears them", src and kinds() == ["fitted_tee", "shorts"], {"kinds": kinds(), "card": src})
        b.call("studio.wait_for_condition", pointer="/garments/state", op="eq", value="idle", timeout_ms=900000)
        b.call("studio.capture_screenshot", name="gallery_after_drop")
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
