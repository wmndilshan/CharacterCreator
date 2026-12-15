#!/usr/bin/env python3
"""Summarise interleaved baseline / candidate gpu_bench.py runs into one machine-readable comparison.

Layout read: <root>/<variant>_<n>/<timestamp>/gpu_bench.json  (variant = baseline | candidate | any label)
Writes <root>/ab_summary.json (or --out) and prints a table. Per scenario and variant: every run's mean FPS,
1% low (percentile and mean-of-worst-1%), frame p50 / p99, plus medians; per scenario the paired candidate/baseline
mean-FPS ratios (run n of each variant ran back to back) and, when the candidate recorded the CPU profiler, the
median stage means.

usage: ab_summary.py <root> [--out file] [--baseline baseline] [--candidate candidate]
"""
import argparse, glob, json, os, statistics

KEYS = ("fps_mean", "fps_1pct_low", "fps_1pct_low_mean", "frame_ms_p50", "frame_ms_p99")


def load(root):
    runs = {}
    for f in sorted(glob.glob(os.path.join(root, "*", "*", "gpu_bench.json"))):
        label = os.path.basename(os.path.dirname(os.path.dirname(f)))
        variant, _, n = label.rpartition("_")
        d = json.load(open(f))
        runs.setdefault(variant, []).append({"run": n, "file": os.path.relpath(f, root), "gpu": d.get("gpu"),
                                             "scenarios": d.get("scenarios", {})})
    return runs


def med(xs):
    xs = [x for x in xs if x is not None]
    return round(statistics.median(xs), 2) if xs else None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("root")
    ap.add_argument("--out")
    ap.add_argument("--baseline", default="baseline")
    ap.add_argument("--candidate", default="candidate")
    a = ap.parse_args()
    runs = load(a.root)
    out = {"root": os.path.abspath(a.root), "variants": {}, "comparison": {}}
    scen = sorted({s for v in runs.values() for r in v for s in r["scenarios"] if isinstance(r["scenarios"][s], dict)
                   and "fps_mean" in r["scenarios"][s]})
    for variant, rs in runs.items():
        vo = out["variants"][variant] = {"runs": len(rs), "gpu": rs[0]["gpu"], "scenarios": {}}
        for s in scen:
            vals = [r["scenarios"].get(s) for r in rs if s in r["scenarios"]]
            so = {k: [round(v[k], 2) if v.get(k) is not None else None for v in vals] for k in KEYS}
            so["median"] = {k: med(so[k]) for k in KEYS}
            cpu = [v["cpu"] for v in vals if "cpu" in v]
            if cpu:
                names = sorted({n for c in cpu for n in c["stages"]})
                stages = {n: med([c["stages"][n]["mean_ms"] for c in cpu if n in c["stages"]]) for n in names}
                so["cpu_stage_mean_ms_median"] = dict(sorted(stages.items(), key=lambda kv: -(kv[1] or 0))[:20])
                so["allocs_per_frame_median"] = med([c.get("allocs_per_frame") for c in cpu])
            vo["scenarios"][s] = so
    b, c = runs.get(a.baseline), runs.get(a.candidate)
    if b and c:
        for s in scen:
            bm = [r["scenarios"][s]["fps_mean"] for r in b if s in r["scenarios"]]
            cm = [r["scenarios"][s]["fps_mean"] for r in c if s in r["scenarios"]]
            bv, cv = out["variants"][a.baseline]["scenarios"][s]["median"], out["variants"][a.candidate]["scenarios"][s]["median"]
            out["comparison"][s] = {
                "paired_fps_ratio": [round(y / x, 3) for x, y in zip(bm, cm) if x],
                "median_fps_ratio": round(cv["fps_mean"] / bv["fps_mean"], 3) if bv["fps_mean"] else None,
                "baseline_median": bv, "candidate_median": cv}
    path = a.out or os.path.join(a.root, "ab_summary.json")
    json.dump(out, open(path, "w"), indent=1)
    for s, cmp_ in out["comparison"].items():
        bv, cv = cmp_["baseline_median"], cmp_["candidate_median"]
        print(f"{s:26} fps {bv['fps_mean']:>7} -> {cv['fps_mean']:>7}  1%low {bv['fps_1pct_low']:>7} -> {cv['fps_1pct_low']:>7}  "
              f"p99 {bv['frame_ms_p99']:>6} -> {cv['frame_ms_p99']:>6} ms  paired {cmp_['paired_fps_ratio']}")
    print("wrote", path)


if __name__ == "__main__":
    main()
