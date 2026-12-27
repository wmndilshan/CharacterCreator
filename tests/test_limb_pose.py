#!/usr/bin/env python3
"""Posing with the hand and foot handles keeps the limbs out of the body (BodySystem::solveIK, untangleLimbs).

  * hand dragged across the chest and into the belly, foot dragged across the other leg: elbow, hand and knee stay outside
  * a reachable goal in the open is still hit exactly; elbows bend down, knees forward
  * body.untangle parts limbs that were put through each other and leaves a clean pose alone

usage: test_limb_pose.py [character_meta.json]"""
import os
import sys

import numpy as np
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import cc_testenv
from bridge_client import Bridge, wait_for_socket

OUT = os.path.join(cc_testenv.ROOT, "artifacts", "tests", "limb_pose")
fails = []


def check(name, ok, detail=""):
    print(f"[{'PASS' if ok else 'FAIL'}] {name}: {detail}", flush=True)
    if not ok:
        fails.append(name)


def segments(a0, a1, b0, b1, n=24):
    """smallest distance between two segments (sampled)"""
    t = np.linspace(0, 1, n)[:, None]
    p, q = a0 + t * (a1 - a0), b0 + t * (b1 - b0)
    return float(np.linalg.norm(p[:, None] - q[None], axis=-1).min())


def main():
    os.makedirs(OUT, exist_ok=True)
    src = ["--from-photo-meta", sys.argv[1], "--allow-research-assets"] if len(sys.argv) > 1 else ["--obj", cc_testenv.asset("heads/face5_ohp_head.obj")]
    log = open(os.path.join(OUT, "app.log"), "w")
    p = cc_testenv.popen_editor([cc_testenv.editor_bin(), *src, "--body", "--bridge", "--bridge-out", OUT], env=dict(os.environ, FB_STILL_VIEW="0"), stdout=log, stderr=log)
    try:
        wait_for_socket(120, pid=p.pid)
        b = Bridge()
        b.s.settimeout(120)
        b.call("session.open", client="limb_pose", lock_input=True)
        do = lambda op, **a: b.call("cmd.apply", op=op, args=a)

        def joints():
            b.call("studio.wait_for_idle", timeout_ms=60000)
            found = []

            def walk(n):
                if isinstance(n, dict):
                    if "skeleton" in n:
                        found.extend(n["skeleton"])
                    for v in n.values():
                        walk(v)
                elif isinstance(n, list):
                    for v in n:
                        walk(v)
            walk(b.call("studio.get_scene_hierarchy"))
            return [np.array(j["world"]) for j in found[:24]], [j["rot_deg"] for j in found[:24]]

        do("body.pose", name="Relaxed")
        rest, _ = joints()
        pelvis, chest = rest[0], rest[9]

        # in the open: hit exactly
        t = rest[16] + np.array([0.18, -0.15, 0.32])
        e = do("body.ik", chain="left_arm", target=t.tolist())["error_m"]
        j, _ = joints()
        check("a hand in the open reaches its goal", e < 0.01, round(e, 4))
        check("the elbow hangs below the line from shoulder to hand", j[18][1] < 0.5 * (j[16][1] + j[20][1]) + 0.01)

        # across the chest, and into the belly
        spine = lambda q: (q[0], q[12])
        for name, goal in (("across the chest", chest + [-0.12, 0.02, 0.05]), ("into the belly", pelvis + [0.0, 0.15, 0.0])):
            do("body.ik", chain="left_arm", target=[float(v) for v in goal])
            j, _ = joints()
            d = segments(j[18], j[20], *spine(j))
            check(f"forearm outside the trunk, hand {name}", d > 0.10, round(d, 3))
            check(f"the hand is in front, {name}", j[20][2] > spine(j)[0][2] + 0.05, round(float(j[20][2] - j[0][2]), 3))
        do("body.pose", name="Relaxed")

        # foot across the other leg
        goal = rest[8] + np.array([-0.06, 0.02, 0.0])
        do("body.ik", chain="left_leg", target=goal.tolist())
        j, r = joints()
        d = min(segments(j[4], j[7], j[5], j[8]), segments(j[1], j[4], j[2], j[5]))
        check("the shins stay apart", d > 0.07, round(d, 3))
        check("the knee bends forward", r[4][0] >= -1.0, r[4])

        # put through each other on purpose, then untangled
        do("body.pose", name="Relaxed")
        do("body.ik", chain="left_leg", target=goal.tolist(), avoid_body=False)
        j, _ = joints()
        before = segments(j[4], j[7], j[5], j[8])
        moved = do("body.untangle")["moved_cm"]
        j, _ = joints()
        after = segments(j[4], j[7], j[5], j[8])
        check("untangle parts crossed shins", before < 0.05 and after > 0.07 and moved > 1.0, (round(before, 3), round(after, 3), round(moved, 1)))
        do("body.pose", name="Relaxed")
        moved = do("body.untangle")["moved_cm"]
        check("untangle leaves a clean pose alone", moved < 2.5, round(moved, 2))
        do("history.undo")
        b.call("session.close")
    finally:
        cc_testenv.stop_editor(p) if hasattr(cc_testenv, "stop_editor") else p.terminate()
        p.wait(30)
    print(f"{len(fails)} failed")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
