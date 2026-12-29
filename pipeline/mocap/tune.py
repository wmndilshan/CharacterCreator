"""Weight sweeps on the synthetic benchmark (development aid): python -m mocap.tune '{"smooth": [60, 300]}'"""
import itertools
import json
import sys

import numpy as np

from . import bench, metrics
from .solve import solve_take

CASES = ["walk_front", "walk_side", "walk_high", "dance_front", "dance_back34", "dance_high"]


def run(weights, iters=(120, 200, 0), cases=CASES, contacts=False):
    rows = []
    for c in cases:
        gt, tr = bench.load_case(bench.BENCH / c)
        res = solve_take(tr, weights=weights, iters=iters, contacts=contacts, polish_iters=0)
        rows.append(metrics.against_truth(gt["R"], gt["root"], res["R"], res["root"], float(gt["fps"])))
    keys = ["mpjpe_mm", "pa_mpjpe_mm", "lean_deg", "limb_deg", "jitter_ratio", "skate_cm_s"]
    return {k: round(float(np.mean([r[k] for r in rows])), 2) for k in keys}


if __name__ == "__main__":
    grid = json.loads(sys.argv[1])
    names = list(grid)
    for vals in itertools.product(*grid.values()):
        w = dict(zip(names, vals))
        print(json.dumps(w), json.dumps(run(w)), flush=True)
