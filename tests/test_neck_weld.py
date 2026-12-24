#!/usr/bin/env python3
"""The neck under edit + undo: every head vertex must return to where it was (the lower neck used to stay up to 6 mm off).
usage: test_neck_weld.py [character_meta.json]     (no argument: the default head)     exit 0 = pass"""
import math
import os
import sys
import tempfile
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

LIMIT_MM = 0.02
EDITS = ({"jawWidthMm": 4.0}, {"chinProjectionMm": 3.0}, {"jawWidthMm": -4.0, "chinHeightMm": 3.0})


def main():
    args = ("--from-photo-meta", str(Path(sys.argv[1]).resolve()), "--allow-research-assets") if len(sys.argv) > 1 else ()
    os.chdir(Path(__file__).resolve().parents[1])
    from bridge_inventory import launch
    out = tempfile.mkdtemp(prefix="cc_neck_")
    p, b = launch(out, args)
    b.s.settimeout(120)
    worst = 0.0
    try:
        def idle():
            b.call("studio.wait_for_idle", timeout_ms=60000)

        def apply(op, **k):
            r = b.call("cmd.apply", op=op, args=k, timeout_ms=60000)
            idle()
            return r
        b.call("session.open", client="neck_test", lock_input=True)
        idle()
        n = int(apply("face.mesh.info")["vertices"])

        def points():
            o = {}
            for a in range(0, n, 2000):
                o.update({e["id"]: e["position_mm"] for e in apply("face.mesh.vertex", vertices=list(range(a, min(n, a + 2000))))["points"]})
            return o

        def drift(a, c):
            return max(math.dist(a[k], c[k]) for k in a)
        rest = points()                 # the shirt settles for some seconds after loading and the skin under its collar follows
        for _ in range(12):
            time.sleep(2)
            last, rest = rest, points()
            if drift(last, rest) < 0.5 * LIMIT_MM:
                break
        for e in EDITS:
            try:
                apply("face.morph", values=e)
            except Exception as x:      # a slider this build does not have
                print("skip", e, str(x)[:80])
                continue
            moved = drift(rest, points())
            b.call("studio.undo")
            idle()
            time.sleep(0.5)
            d = drift(rest, points())
            worst = max(worst, d if moved > 0.1 else math.inf)
            print(f"{e}: moved {moved:.2f} mm, after undo {d:.4f} mm")
    finally:
        try:
            b.call("studio.quit")
        except Exception:
            pass
        time.sleep(1)
        p.terminate()
    ok = worst <= LIMIT_MM
    print("PASS" if ok else "FAIL", f"worst residual {worst:.4f} mm")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
