#!/usr/bin/env python3
"""Motion capture solver regression (pipeline/mocap): on rendered ground-truth takes (real CMU mocap skinned on SMPL,
rendered from known cameras, tracked by MediaPipe: `python -m mocap.bench make` in pipeline/) the whole-take solver must
stay more accurate than the per-frame retarget it replaced, smooth, inside the joint limits, and with feet that stay put.
On a real sprint (local sample, optional) the fast legs must still follow the video.

Skips (exit 0) when the benchmark has not been made (it needs the SMPL assets and is never committed).
-> artifacts/tests/mocap_solver/report.json
"""
import json, os, sys, time
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "pipeline"))
OUT = os.path.join(ROOT, "artifacts/tests/mocap_solver")
CASES = ["walk_side", "dance_front", "walk_high"]
checks = []


def check(name, ok, detail=None):
    checks.append({"name": name, "pass": bool(ok), "detail": detail})
    print(("ok   " if ok else "FAIL ") + name + ("" if ok else "  " + json.dumps(detail, default=str)[:400]), flush=True)


def main():
    import numpy as np
    from mocap import bench, metrics, track
    from mocap.solve import E_JOINTS, _limits, long_air, mat_euler_np, solve_take
    planted = np.r_[np.ones(5), np.zeros(40), np.ones(3), np.zeros(10)].astype(bool)   # 1.3 s off the floor, then a 0.3 s hop
    la = long_air(planted, 30.0)
    check("only no-contact stretches longer than a jump count as impossible air", la[5:45].all() and la.sum() == 40, la.sum())
    if not all((bench.BENCH / c / "landmarks.npz").is_file() for c in CASES):
        print(f"skip: no benchmark at {bench.BENCH} (python -m mocap.bench make)")
        return 0
    os.makedirs(OUT, exist_ok=True)
    # shaped bodies: the shape file is [10, V, 3]; read with the wrong layout every non-mean body turns to shreds
    from mocap.body import Body
    b = Body(np.r_[2.0, np.zeros(9)])
    e = b.faces[:, :2]
    edge = lambda V: np.linalg.norm(V[e[:, 0]] - V[e[:, 1]], axis=1)
    ratio = edge(b.v_rest) / edge(b.v_template)
    check(f"shaped body stays a smooth mesh (edge ratio {ratio.min():.2f}..{ratio.max():.2f})", 0.5 < ratio.min() and ratio.max() < 2.0)
    # retarget across proportions: the true walk and dance on short- and long-legged bodies. Travel scaled by leg length
    # (what the editor does) adds little slide; the foot-locked travel (what the solver does) adds none
    from mocap.body import mean_body
    from mocap.retarget import retarget_root
    for cname, clip in bench.gt_clips().items():
        R, root, fps = clip["R"], clip["root"], clip["fps"]
        src = mean_body()
        con = metrics.foot_contacts(src.fk(R, root)[1], fps)
        base = metrics.skate(src.fk(R, root)[1], con, fps)
        for lab, b1 in (("short legs", -2.5), ("long legs", 2.5)):
            d = Body(np.r_[0.0, b1, np.zeros(8)])
            s = d.leg_length / src.leg_length
            sk_scaled = metrics.skate(d.fk(R, root * s)[1], con, fps)
            sk_locked = metrics.skate(d.fk(R, retarget_root(R, root, con[:, [0, 2, 1, 3]], src, d))[1], con, fps)
            check(f"{cname} on {lab}: slide {base:.1f} -> scaled {sk_scaled:.1f}, locked {sk_locked:.1f} cm/s",
                  sk_scaled < base + 2.0 and sk_locked <= base + 0.5)
    rows = {}
    for c in CASES:
        gt, tr = bench.load_case(bench.BENCH / c)
        fps = float(gt["fps"])
        old = bench.solve("old", tr)
        t0 = time.time()
        res = solve_take(tr)
        secs = time.time() - t0
        mo = metrics.against_truth(gt["R"], gt["root"], old[0], old[1], fps)
        mn = metrics.against_truth(gt["R"], gt["root"], res["R"], res["root"], fps)
        rows[c] = {"old": mo, "new": mn, "solve_s": round(secs, 1)}
        # per case the posture (PA-MPJPE) may trade a few mm for upright, grounded, smooth motion; on average it must win
        check(f"{c}: posture as good as the old retarget (PA-MPJPE {mn['pa_mpjpe_mm']:.0f} vs {mo['pa_mpjpe_mm']:.0f} mm)",
              mn["pa_mpjpe_mm"] < mo["pa_mpjpe_mm"] + 6.0, rows[c])
        check(f"{c}: smoother than the old retarget (jitter {mn['jitter_ratio']:.2f}x vs {mo['jitter_ratio']:.2f}x the truth)",
              mn["jitter_ratio"] < max(1.0, mo["jitter_ratio"]) and mn["jitter_ratio"] < 2.0, rows[c])
        check(f"{c}: feet stay put ({mn['skate_cm_s']:.0f} cm/s)", mn["skate_cm_s"] < max(25.0, mo["skate_cm_s"]), mn)
        check(f"{c}: lean within 8 deg ({mn['lean_deg']:.1f})", mn["lean_deg"] < 8.0, mn)
        # every Euler joint inside its limits (5 deg slack: the limits are a soft penalty)
        E = np.stack([mat_euler_np(res["R"][:, j]) for j in E_JOINTS], 1)
        lo, hi = _limits()
        worst = float(max(np.degrees(np.maximum(lo - E, 0)).max(), np.degrees(np.maximum(E - hi, 0)).max()))
        check(f"{c}: joints inside their limits (worst {worst:.1f} deg over)", worst < 5.0, worst)


    mean = lambda k, w: sum(r[w][k] for r in rows.values()) / len(rows)
    check(f"mean MPJPE lower than the old retarget ({mean('mpjpe_mm', 'new'):.0f} vs {mean('mpjpe_mm', 'old'):.0f} mm)", mean("mpjpe_mm", "new") < mean("mpjpe_mm", "old"))
    check(f"mean lean error lower ({mean('lean_deg', 'new'):.1f} vs {mean('lean_deg', 'old'):.1f} deg)", mean("lean_deg", "new") < mean("lean_deg", "old"))
    sprint = os.path.join(ROOT, "artifacts/mocap_real/sprint/landmarks.npz")
    if os.path.isfile(sprint):
        res = solve_take(track.load(sprint), contacts=False)
        legs = [round(res["reproj_px"][k]) for k in (25, 26, 27, 28)]
        rows["sprint"] = {"legs_px": legs}
        check(f"sprint: fast legs follow the video (knees, ankles {legs} px)", max(legs) < 45, legs)
    json.dump({"pass": all(c["pass"] for c in checks), "checks": checks, "cases": rows}, open(os.path.join(OUT, "report.json"), "w"), indent=1, default=str)
    ok = sum(c["pass"] for c in checks)
    print("PASS" if ok == len(checks) else "FAIL", f"{ok}/{len(checks)}")
    return 0 if ok == len(checks) else 1


if __name__ == "__main__":
    sys.exit(main())
