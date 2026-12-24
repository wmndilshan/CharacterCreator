#!/usr/bin/env python3
"""Facial hair layer through the internal command API (cmd.catalog / cmd.apply face.beard):
  * catalog lists the beard presets and fields
  * a preset turns the layer on and grows hairs bound to the skin; Clean shaven removes them
  * values are range-checked, unknown fields / presets are rejected
  * a beard change is visible in the viewport (pixels darken)
  * save_project / load_project round-trips the beard
-> artifacts/tests/beard/report.json + captures
"""
import json, os, shutil, sys
sys.path.insert(0, os.path.dirname(__file__))
import safe_paths
from bridge_inventory import launch
from bridge_client import BridgeError

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "artifacts/tests/beard")
checks = []


def check(name, ok, detail=None):
    checks.append({"name": name, "pass": bool(ok), "detail": detail})
    print(("ok   " if ok else "FAIL ") + name + ("" if ok else "  " + json.dumps(detail, default=str)[:400]), flush=True)


def darkened_fraction(before, after):
    """share of pixels at least 25 levels darker in `after` (the beard is the only change between the two captures)"""
    from PIL import Image, ImageChops
    a, b = Image.open(before).convert("L"), Image.open(after).convert("L")
    hist = ImageChops.subtract(a, b).histogram()
    return sum(hist[25:]) / max(1, a.size[0] * a.size[1])


def main():
    safe_paths.reset_output_dir(OUT, "test_beard", default=True)
    os.makedirs(OUT, exist_ok=True)
    p, b = launch(OUT)
    b.s.settimeout(600)
    try:
        b.call("session.open", client="beard-test", lock_input=True)
        b.call("studio.wait_for_idle", timeout_ms=120000)
        beard = lambda: b.call("studio.get_state")["state"]["beard"]
        ap = lambda op, **args: b.call("cmd.apply", op=op, args=args, timeout_ms=60000)

        def rejects(code, **args):
            try:
                ap("face.beard", **args)
                return False
            except BridgeError as e:
                return code in str(e)

        cat = b.call("cmd.catalog")
        names = [x if isinstance(x, str) else x.get("name") for x in cat.get("beard_presets", [])]
        fields = [x if isinstance(x, str) else x.get("name") for x in cat.get("beard_fields", [])]
        check("catalog lists beard presets, fields and the face.beard op",
              "Heavy stubble" in names and "Full beard" in names and {"lengthMm", "density", "gray", "shadow"} <= set(fields)
              and "face.beard" in cat["ops"], {"presets": names, "fields": fields})

        b.call("cmd.camera", view="face")
        b.call("studio.wait_for_idle", timeout_ms=60000)
        bare = b.call("studio.capture_viewport", name="bare")["file"]

        ap("face.beard", preset="Heavy stubble")
        st = beard()
        check("a preset turns the beard on and grows skin-bound hairs", st["enabled"] and st["hairs"] > 2000, st)
        ap("face.beard", values={"lengthMm": 3.0, "eumelanin": 10.0, "gray": 0.0, "shadow": 1.0})
        b.call("studio.wait_for_idle", timeout_ms=60000)
        st = beard()
        check("values are applied", abs(st["lengthMm"] - 3.0) < 1e-3 and abs(st["shadow"] - 1.0) < 1e-3, st)
        dark = b.call("studio.capture_viewport", name="stubble")["file"]
        frac = darkened_fraction(bare, dark)
        check("the beard is rendered: lower-face pixels darken", frac > 0.01, {"darkened_fraction": frac})

        check("out-of-range value is rejected", rejects("OUT_OF_RANGE", values={"lengthMm": 500}))
        check("unknown field is rejected", rejects("UNKNOWN_FIELD", values={"bogus": 1}))
        check("unknown preset is rejected", rejects("UNKNOWN_PRESET", preset="Viking braids"))

        ap("face.beard", preset="Full beard")
        full = beard()["hairs"]
        proj = os.path.join(OUT, "project")
        b.call("studio.save_project", dir=proj)
        ap("face.beard", preset="Clean shaven")
        st = beard()
        check("Clean shaven removes the layer", not st["enabled"], st)
        check("Clean shaven also asks for the skin without the photographed beard", st.get("photoSkin") == 0, st)
        try:
            ap("face.beard", photo=True)
            check("a head without a photographed beard refuses photo=true", False)
        except BridgeError as e:
            check("a head without a photographed beard refuses photo=true", "UNAVAILABLE" in str(e), str(e))
        b.call("studio.load_project", dir=proj)
        b.call("studio.wait_for_idle", timeout_ms=120000)
        st = beard()
        check("save / load round-trips the beard", st["enabled"] and st["preset"] == "Full beard" and abs(st["hairs"] - full) <= full * 0.02,
              {"saved_hairs": full, "loaded": st})
        b.call("studio.capture_viewport", name="full_beard")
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
    print(f"{'PASS' if n == len(checks) else 'FAIL'} {n}/{len(checks)}")
    return 0 if n == len(checks) else 1


if __name__ == "__main__":
    sys.exit(main())
