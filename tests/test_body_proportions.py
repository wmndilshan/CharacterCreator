#!/usr/bin/env python3
"""Body proportions (bone lengths, soft tissue) through the editor's commands: they move the skeleton, are saved, undone and
kept apart from the other shape controls. -> artifacts/tests/body_proportions/"""
import json
import os
import sys

sys.path.insert(0, os.path.dirname(__file__))
import safe_paths
from bridge_client import BridgeError
from bridge_inventory import launch

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "artifacts/tests/body_proportions")
checks = []


def check(name, ok, detail=None):
    checks.append(bool(ok))
    print(("ok   " if ok else "FAIL ") + name + ("" if ok else "  " + json.dumps(detail, default=str)[:300]), flush=True)


def main():
    if not os.path.isfile(os.path.join(ROOT, "assets/body/proportions.bin")):
        print("SKIP assets/body/proportions.bin is missing (tools/body_proportions.py)")
        return 0
    safe_paths.reset_output_dir(OUT, "test_body_proportions", default=True)
    p, b = launch(OUT)
    b.s.settimeout(300)
    ap = lambda op, **a: b.call("cmd.apply", op=op, args=a, timeout_ms=120000)
    idle = lambda: b.call("studio.wait_for_idle", timeout_ms=60000)

    def st():
        idle()
        return b.call("studio.get_state")["state"]
    try:
        b.call("session.open", client="proportions", lock_input=True)
        ap("body.pose", name="A-Pose")
        s0 = st()
        h0, reach0 = s0["height_cm"], s0["hand_l"][0] - s0["hand_r"][0]
        r = ap("body.proportions", values={"thigh_length": 2.0, "shin_length": 1.0})
        s1 = st()
        check("longer legs make the body taller by what they add (8 cm)", 6.5 < s1["height_cm"] - h0 < 9.5, [h0, s1["height_cm"]])
        check("the change is reported", r["applied"]["thigh_length"] == {"before": 0.0, "after": 2.0}, r["applied"])
        ap("body.proportions", values={"thigh_length": 0.0, "shin_length": 0.0})
        check("back to zero is the body before", abs(st()["height_cm"] - h0) < 0.05)
        ap("body.proportions", values={"upper_arm_length": 3.0, "forearm_length": 3.0})
        s2 = st()
        reach = s2["hand_l"][0] - s2["hand_r"][0]
        check("longer arms carry the hands outward", reach > reach0 + 0.06, [reach0, reach])
        check("and not the height", abs(s2["height_cm"] - h0) < 0.2, s2["height_cm"])
        check("they are in the saved body", s2["body"].get("proportions", {}).get("forearm_length") == 3.0, s2["body"].get("proportions"))
        ap("body.region", values={"chest": 6.0})
        check("a regional morph leaves them", st()["body"]["proportions"].get("upper_arm_length") == 3.0)
        for values, code in (({"tail_length": 1.0}, "UNKNOWN_FIELD"), ({"thigh_length": 4.0}, "OUT_OF_RANGE")):
            try:
                ap("body.proportions", values=values)
                check(f"{code} is refused", False)
            except BridgeError as e:
                check(f"{code} is refused", code in str(e), str(e))
        ap("body.shape", values={"Height": 175.0})
        check("measurements are solved with the proportions kept", abs(st()["height_cm"] - 175.0) < 1.0 and st()["body"]["proportions"].get("forearm_length") == 3.0,
              st()["height_cm"])
        ap("body.preset", name="Average Female")
        check("a preset starts from plain proportions", not st()["body"].get("proportions"), st()["body"].get("proportions"))
        ap("body.proportions", values={"body_fat": -1.5, "curves": 2.0, "shoulder_width": -1.0})
        b.call("cmd.camera", view="full")
        idle()
        print("picture", b.call("studio.capture_viewport", name="body")["file"])
        b.call("session.close")
    except Exception as ex:
        check("ran to the end", False, repr(ex))
        raise
    finally:
        try:
            p.terminate()
            p.wait(30)
        except Exception:
            pass
    print("PASS" if all(checks) else "FAIL", f"{sum(checks)}/{len(checks)}")
    return 0 if all(checks) else 1


if __name__ == "__main__":
    sys.exit(main())
