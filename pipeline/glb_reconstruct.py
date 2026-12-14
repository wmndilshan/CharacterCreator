#!/usr/bin/env python3
"""Phase 16 export reconstruction test.

Independent glTF importer (numpy only, no FaceBuilder code): reads the GLB, evaluates the node hierarchy from the animation
channels at the sampled times, builds joint matrices = world(joint) * inverseBindMatrix, skins the rigged mesh with its
JOINTS_0 / WEIGHTS_0 and compares the result to the engine's own LBS of the same frames (written beside the GLB as
<glb>.recon_ref.json when FacebBuilder runs with FB_EXPORT_RECON=1).

The engine writes two references per frame: "positions" (all 24 SMPL weights, what the viewport skins with, minus pose
correctives) and "positions_top4" (the exported 4 influences). Importer vs top4 measures glTF semantics alone (hierarchy,
TRS, inverse bind matrices, joint indices); importer vs full adds the 4-influence truncation.

Usage: glb_reconstruct.py file.glb [--json out.json]
"""
import json
import struct
import sys

import numpy as np

sys.path.insert(0, __file__.rsplit("/", 1)[0])
from validate_glb import accessor, read_glb  # noqa: E402  (same-directory parser, structural part only)


def quat_to_mat(q):
    x, y, z, w = q
    return np.array([[1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)],
                     [2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)],
                     [2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)]])


def trs(node, over):
    t = np.array(over.get("translation", node.get("translation", [0, 0, 0])), float)
    r = np.array(over.get("rotation", node.get("rotation", [0, 0, 0, 1])), float)
    s = np.array(over.get("scale", node.get("scale", [1, 1, 1])), float)
    M = np.eye(4)
    M[:3, :3] = quat_to_mat(r / np.linalg.norm(r)) * s[None, :]
    M[:3, 3] = t
    return M


def sample(js, binc, anim, time):
    """node index -> {path: value} at `time` (LINEAR; quaternions nlerp-normalised, STEP honoured)."""
    out = {}
    for ch in anim["channels"]:
        smp = anim["samplers"][ch["sampler"]]
        _, t = accessor(js, binc, smp["input"])
        _, v = accessor(js, binc, smp["output"])
        t = t.reshape(-1)
        v = v.reshape(len(t), -1)
        k = int(np.searchsorted(t, time, side="right")) - 1
        k = max(0, min(k, len(t) - 1))
        if smp.get("interpolation", "LINEAR") == "STEP" or k == len(t) - 1 or t[k + 1] == t[k]:
            val = v[k]
        else:
            a = (time - t[k]) / (t[k + 1] - t[k])
            b = v[k + 1].copy()
            if ch["target"]["path"] == "rotation" and np.dot(v[k], b) < 0:
                b = -b
            val = (1 - a) * v[k] + a * b
            if ch["target"]["path"] == "rotation":
                val = val / np.linalg.norm(val)
        out.setdefault(ch["target"]["node"], {})[ch["target"]["path"]] = val
    return out


def world_mats(js, over):
    nodes = js["nodes"]
    parent = {}
    for i, n in enumerate(nodes):
        for c in n.get("children", []):
            parent[c] = i
    W = {}

    def w(i):
        if i not in W:
            L = trs(nodes[i], over.get(i, {}))
            W[i] = (w(parent[i]) @ L) if i in parent else L
        return W[i]

    for i in range(len(nodes)):
        w(i)
    return W


def reconstruct(path, ref_path=None):
    js, binc = read_glb(path)
    ref = json.load(open(ref_path or path + ".recon_ref.json"))
    node_i = next(i for i, n in enumerate(js["nodes"]) if n.get("name") == ref["mesh"] and "skin" in n)
    node = js["nodes"][node_i]
    skin = js["skins"][node["skin"]]
    prim = js["meshes"][node["mesh"]]["primitives"][0]
    _, P = accessor(js, binc, prim["attributes"]["POSITION"])
    _, Jn = accessor(js, binc, prim["attributes"]["JOINTS_0"])
    _, Wt = accessor(js, binc, prim["attributes"]["WEIGHTS_0"])
    _, ibm = accessor(js, binc, skin["inverseBindMatrices"])
    P = P.reshape(-1, 3).astype(float)
    Jn = Jn.reshape(-1, 4).astype(int)
    Wt = Wt.reshape(-1, 4).astype(float)
    ibm = ibm.reshape(-1, 4, 4).transpose(0, 2, 1)       # glTF stores column-major
    anim = js["animations"][0]
    Ph = np.concatenate([P, np.ones((len(P), 1))], 1)
    res = {"glb": path, "mesh": ref["mesh"], "vertices": int(len(P)), "joints": len(skin["joints"]),
           "weight_sum_err_max": float(np.abs(Wt.sum(1) - 1).max()), "frames": []}
    for fr in ref["frames"]:
        W = world_mats(js, sample(js, binc, anim, fr["time"]))
        mesh_inv = np.linalg.inv(W[node_i])                # glTF: skinned mesh node transform is ignored; joints carry it
        JM = np.stack([W[j] @ ibm[k] for k, j in enumerate(skin["joints"])])
        Mv = np.einsum("vk,vkab->vab", Wt, JM[Jn])
        X = np.einsum("vab,vb->va", Mv, Ph)[:, :3]
        R = np.array(fr["positions"], float).reshape(-1, 3)
        R4 = np.array(fr["positions_top4"], float).reshape(-1, 3)
        d = np.linalg.norm(X - R, axis=1) * 1000.0
        d4 = np.linalg.norm(X - R4, axis=1) * 1000.0
        res["frames"].append({"frame": fr["frame"], "time": fr["time"], "semantic_max_mm": float(d4.max()),
                              "mean_mm": float(d.mean()), "p99_mm": float(np.percentile(d, 99)),
                              "max_mm": float(d.max()), "ground_lock_dy_mm": fr["ground_lock_dy"] * 1000.0,
                              "mesh_node_is_identity": bool(np.allclose(mesh_inv, np.eye(4)))})
    worst = max(f["max_mm"] for f in res["frames"])
    p99 = max(f["p99_mm"] for f in res["frames"])
    sem = max(f["semantic_max_mm"] for f in res["frames"])
    gl = max(abs(f["ground_lock_dy_mm"]) for f in res["frames"])
    # Gates: glTF semantics exact to float precision (<= 0.05 mm), the truncated skin within p99 5 mm / max 25 mm of the
    # engine's full-weight skin, and the clip placed where the viewport shows it (ground-lock residual <= 0.5 mm).
    res["ground_lock_residual_max_mm"] = gl
    res["verdict"] = "PASS" if sem <= 0.05 and p99 <= 5.0 and worst <= 25.0 and gl <= 0.5 else "FAIL"
    return res


def main():
    args = sys.argv[1:]
    out = None
    if "--json" in args:
        k = args.index("--json")
        out = args[k + 1]
        del args[k:k + 2]
    r = reconstruct(args[0])
    for f in r["frames"]:
        print(f"frame {f['frame']:3d} t={f['time']:.3f}s  semantics max {f['semantic_max_mm']:.4f} mm | vs full-weight: mean {f['mean_mm']:.3f} mm  p99 {f['p99_mm']:.3f} mm  max {f['max_mm']:.3f} mm"
              f"  | ground-lock residual vs viewport {f['ground_lock_dy_mm']:.2f} mm")
    print(f"{r['glb']}: {r['verdict']}")
    if out:
        json.dump(r, open(out, "w"), indent=1)
    return 0 if r["verdict"] == "PASS" else 1


if __name__ == "__main__":
    sys.exit(main())
