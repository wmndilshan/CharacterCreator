#!/usr/bin/env python3
"""real-scan ears on a photo-built head (photo_to_character.py output).

The photo head carries FLAME's generic low-detail auricle. This tool replaces both auricles with the AE-SSM v2dr ear
(statistical model of AudioEar3D real ear scans, CC BY 4.0) using the ear-realism ER2/ER3 machinery, imported read-only:
  shape   the subject's own ER2 photo fit (`--fit girl`: 30 coefficients + metric size fitted to her left / right
          profile photos), or the mean ear (`--fit mean`) for any other subject
  place   the ear is placed onto the head's existing (fitted) auricle by ICP, so position/orientation follow the
          multi-view head fit; built as a closed shell (aeshell), CUT by the ear-less head 0.3 mm above it, bridged by
          faired new skin clamped on/below the old skin (ER2: no bulges), repaired, relieved and polished to the
          ER3 clearance margin (0.12 mm)
  texture new skin takes UVs by projection onto the skin it replaced; the auricle by projection onto the old auricle it
          was placed on -> both sample the subject's own baked skin atlas (photo ear colour); Material_Skin
  rig     every per-vertex rig array is extended (nearest old head vertex; the auricle is rigid for expressions:
          deltas 0 like ER3), counts updated - the app silently ignores rig arrays whose length differs
Writes <out>/head.obj (+ head.mtl, rig.json, skin.png, eye.png copied) and ears_report.json.

usage: real_ears.py <build_dir> <out_dir> [--fit girl|mean] [--relief 1.5]
"""
from __future__ import annotations

import json
import shutil
import sys
import time
from pathlib import Path

import numpy as np
from scipy.spatial import cKDTree

sys.path.insert(0, str(Path(__file__).resolve().parent))
from cc_paths import EAR_RESEARCH_SRC, asset   # noqa: E402


def _ear_research():
    """The optional AE-SSM ear research modules, imported only by main(): parse_obj_full and the other helpers here are
    shared by scan_detail_bake.py and head_render.py, which must keep working on a machine without that code."""
    if not EAR_RESEARCH_SRC.is_dir():
        sys.exit(f"real_ears: ear research code not found at {EAR_RESEARCH_SRC} (set CC_EAR_RESEARCH_SRC); FLAME ears are kept")
    sys.path.insert(0, str(EAR_RESEARCH_SRC))
    from er1_common import ASSETS, ER2_DIR
    import er2_attach as s4
    import aessm, aeshell
    return ASSETS, ER2_DIR, s4, aessm, aeshell

SIDES = ("right", "left")


def parse_obj_full(path):
    """vertices, uvs and per-face (v[3], vt[3], material) in file order, plus the header lines (mtllib)"""
    V, VT, F, FT, M, header = [], [], [], [], [], []
    mat = None
    for ln in open(path):
        if ln.startswith("v "):
            V.append([float(x) for x in ln.split()[1:4]])
        elif ln.startswith("vt "):
            VT.append([float(x) for x in ln.split()[1:3]])
        elif ln.startswith("usemtl"):
            mat = ln.split()[1]
        elif ln.startswith("mtllib"):
            header.append(ln.rstrip("\n"))
        elif ln.startswith("f "):
            c = [t.split("/") for t in ln.split()[1:]]
            for k in range(1, len(c) - 1):
                tri = [c[0], c[k], c[k + 1]]
                F.append([int(x[0]) - 1 for x in tri])
                FT.append([int(x[1]) - 1 if len(x) > 1 and x[1] else -1 for x in tri])
                M.append(mat)
    return np.array(V), np.array(VT), np.array(F), np.array(FT), np.array(M), header


def closest_bary(P, A, B, C):
    """closest point barycentrics of points P on triangles (A, B, C) (row-wise), Ericson's region test"""
    ab, ac, ap = B - A, C - A, P - A
    d1, d2 = (ab * ap).sum(1), (ac * ap).sum(1)
    bp = P - B; d3, d4 = (ab * bp).sum(1), (ac * bp).sum(1)
    cp = P - C; d5, d6 = (ab * cp).sum(1), (ac * cp).sum(1)
    va = d3 * d6 - d5 * d4; vb = d5 * d2 - d1 * d6; vc = d1 * d4 - d3 * d2
    den = np.where(np.abs(va + vb + vc) < 1e-30, 1e-30, va + vb + vc)
    v, w = vb / den, vc / den
    bary = np.stack([1 - v - w, v, w], 1)
    # outside the face region: clamp to the nearest edge / vertex by projecting and re-normalising (adequate for UV lookup)
    bary = np.clip(bary, 0, None)
    return bary / bary.sum(1, keepdims=True)


def project_uv(P, V, F, FT, VT, faces):
    """UV of points P by their closest point on the given head faces"""
    cen = V[F[faces]].mean(1)
    tree = cKDTree(cen)
    _, nn = tree.query(P, k=min(8, len(faces)))
    best_d = np.full(len(P), np.inf); best_uv = np.zeros((len(P), 2))
    for j in range(nn.shape[1]):
        f = faces[nn[:, j]]
        A, B, C = V[F[f, 0]], V[F[f, 1]], V[F[f, 2]]
        bc = closest_bary(P, A, B, C)
        Q = bc[:, :1] * A + bc[:, 1:2] * B + bc[:, 2:3] * C
        d = np.linalg.norm(P - Q, axis=1)
        uv = bc[:, :1] * VT[FT[f, 0]] + bc[:, 1:2] * VT[FT[f, 1]] + bc[:, 2:3] * VT[FT[f, 2]]
        better = d < best_d
        best_d[better], best_uv[better] = d[better], uv[better]
    return best_uv, best_d


def enhance_relief(V, F, amt, big=30, small=3):
    """Restore the auricle's fold relief (antihelix + crura, triangular fossa, scapha, concha depth). A statistical ear is
    an average: folds that sit at slightly different places per person blur out of the mean and the leading modes, and
    ER2's Taubin smoothing of crumpled regions + the 0.75 mm resample soften them further. Amplify the fold-scale relief
    (surface minus a heavily smoothed copy, along the normal) after a light denoise (registration crumples must not be
    amplified); the outline (boundary loop) is fixed. amt 1.5 = x2.5 relief (x3.5 turns the rim lumpy)."""
    import scipy.sparse as sp
    from er1_common import boundary_loops
    fn = np.cross(V[F[:, 1]] - V[F[:, 0]], V[F[:, 2]] - V[F[:, 0]]); n = np.zeros_like(V)
    for k in range(3):
        np.add.at(n, F[:, k], fn)
    n /= np.linalg.norm(n, axis=1, keepdims=True) + 1e-12
    E = np.vstack([F[:, [0, 1]], F[:, [1, 2]], F[:, [2, 0]]]); E = np.vstack([E, E[:, ::-1]])
    A = sp.csr_matrix((np.ones(len(E)), (E[:, 0], E[:, 1])), shape=(len(V),) * 2); A.data[:] = 1
    W = sp.diags(1.0 / np.asarray(A.sum(1)).ravel()) @ A
    fixed = np.zeros(len(V), bool); fixed[boundary_loops(F)[0]] = True

    def smooth(X, it):
        Y = X.copy()
        for _ in range(it):
            Z = 0.5 * Y + 0.5 * (W @ Y); Z[fixed] = X[fixed]; Y = Z
        return Y
    Vd = smooth(V, small)
    h = ((Vd - smooth(Vd, big)) * n).sum(1)
    h[fixed] = 0.0
    return Vd + amt * h[:, None] * n


def main():
    ASSETS, ER2_DIR, s4, aessm, aeshell = _ear_research()
    build, out = Path(sys.argv[1]), Path(sys.argv[2])
    fit = sys.argv[sys.argv.index("--fit") + 1] if "--fit" in sys.argv else "girl"
    relief = float(sys.argv[sys.argv.index("--relief") + 1]) if "--relief" in sys.argv else 1.5
    out.mkdir(parents=True, exist_ok=True)
    t0 = time.time()
    V, VT, F, FT, M, header = parse_obj_full(build / "head.obj")
    nV = len(V)
    head = (V.copy(), VT, F.copy(), FT, M.copy())
    a = aessm.AESSM(ASSETS / "aessm_v2dr_headframe.npz")
    man = json.loads((ER2_DIR / "assets/girl/er2_girl_manifest.json").read_text()) if fit == "girl" else None
    report = {"relief": relief, "fit": fit, "model": "AE-SSM v2dr (AudioEar3D TRAIN scans, CC BY 4.0)", "sides": {}}
    # The studio head's auricle is subdivided: ~1500 of its ~2100 ear vertices are beyond FLAME's 5023, so ER2's FLAME ear
    # mask sees only ~130 whole faces and the region the attacher may replace is a fragment (the footprint fell outside it:
    # "attachment-loop vertices lie outside the replaced skin region"). The attacher reads only fl.masks[side_ear] and
    # em.a: give it the studio head's full auricle (regions json 'Ear') with `a` interpolated from the nearest FLAME
    # ear vertices. The research code itself is untouched.
    regions = json.loads(asset("heads/neutral_studio_regions.json").read_text())
    vr = np.asarray(regions["vertex_region"])
    ear_reg = vr == regions["names"].index("Ear")
    orig_weights = s4.flame_ear_weights

    def studio_ear_weights(side, n_now):
        fl, em = orig_weights(side)
        sign = 1.0 if side == "left" else -1.0          # FLAME +x = subject's left
        ear_v = np.flatnonzero(ear_reg & (np.sign(V[:, 0]) == sign))
        flame_ear = np.asarray(fl.masks[f"{side}_ear"])
        a = np.zeros(n_now)
        a[:len(em.a)] = em.a
        sub = ear_v[ear_v >= len(em.a)]
        d, nn = cKDTree(V[flame_ear]).query(V[sub], k=3)
        w = 1.0 / np.maximum(d, 1e-5)
        a[sub] = (em.a[flame_ear[nn]] * w).sum(1) / w.sum(1)

        class _FL:
            masks = {f"{side}_ear": np.union1d(flame_ear, ear_v)}

        class _EM:
            pass
        e = _EM(); e.a = a
        return _FL(), e

    cur = head
    infos = {}
    for side in SIDES:
        s4.flame_ear_weights = lambda sd, _n=len(cur[0]): studio_ear_weights(sd, _n)
        if man:
            b = np.asarray(man["sides"][side]["coefficients_sd"], float)
            m_per_unit = float(man["sides"][side]["m_per_unit"])
        else:
            b = np.zeros(30)
            m_per_unit = 0.00096           # the two ER2 subject fits average ~0.00096 m per model unit
        lat = a.shape(b)
        if relief > 0:
            lat = enhance_relief(lat, a.F, relief)
        Vsh, Fsh, lab = aeshell.build_shell(lat, a.F, np.array([-1.0, 0, 0]))
        Vn, Fn, info = s4.build_remesh("girl", side, None, m_per_unit, cur, ear=("mesh", Vsh, Fsh, np.flatnonzero(lab == 0)),
                                       cut_margin_m=0.0003, clamp_skin=True, exact_clip=True, concha_fill="funnel")
        aur = np.arange(info["ear_offset"], info["ear_offset"] + info["n_ear"])
        free = np.arange(info["new_offset"], len(Vn))
        Vn, _ = s4.repair_auricle(Vn, Fn, aur)
        root = np.intersect1d(np.unique(Fn[(Fn >= info["new_offset"]).any(1) & (Fn >= info["ear_offset"]).all(1)]), aur)
        band = aur[cKDTree(Vn[root]).query(Vn[aur])[0] < 1.5e-3]
        Vn, rlog = s4.relieve(Vn, Fn, free, np.arange(info["ear_offset"], len(Vn)), iters=60, push_only=band)
        Vn, pol = s4.polish_auricle(Vn, Fn, aur, np.arange(info["ear_offset"], len(Vn)), margin_m=0.00012)
        Mn = np.r_[cur[4][info["keepF"]], np.array(["ER1_Auricle"] * len(info["ear_faces"])), np.array(["ER1_Skin"] * len(info["bridge_faces"]))]
        cur = (Vn, None, Fn, None, Mn)
        infos[side] = info
        report["sides"][side] = {"m_per_unit": m_per_unit, "n_ear_vertices": int(info["n_ear"]), "n_new_skin_vertices": int(info["n_new"]),
                                 "skin_deviation_mm": info.get("skin_deviation_mm"), "relief_last": rlog[-1] if rlog else None}
        print(side, "ear", info["n_ear"], "new skin", info["n_new"], f"{time.time() - t0:.0f}s", flush=True)
    Vf, Ff, Mf = cur[0], cur[2], cur[4]
    assert np.allclose(Vf[:nV], V), "head vertices moved"
    # ---- UVs: original faces keep theirs (matched by vertex triple); new faces project onto the replaced surface
    orig = {tuple(sorted(f)): (ft, m) for f, ft, m in zip(F.tolist(), FT.tolist(), M.tolist())}
    skin_faces = np.flatnonzero(M == "Material_Skin")
    s4.flame_ear_weights = orig_weights
    old_ear_faces = skin_faces[ear_reg[F[skin_faces]].all(1)]   # the studio head's whole old auricle
    M_out = []
    n_fallback = 0
    new_rows = []
    for i, (f, m) in enumerate(zip(Ff.tolist(), Mf.tolist())):
        key = tuple(sorted(f))
        if m not in ("ER1_Auricle", "ER1_Skin") and key in orig:
            M_out.append(orig[key][1]); new_rows.append(None)
        else:
            M_out.append("Material_Skin"); new_rows.append(m)
    # vertex-triple -> original corner UV indices (respecting corner order)
    orig_corner = {}
    for f, ft in zip(F.tolist(), FT.tolist()):
        for k in range(3):
            orig_corner[(tuple(sorted(f)), f[k])] = ft[k]
    new_idx = [i for i, r in enumerate(new_rows) if r is not None]
    P = Vf[Ff[new_idx]].reshape(-1, 3)
    kinds = np.repeat(np.array([new_rows[i] for i in new_idx]), 3)
    uv = np.zeros((len(P), 2))
    for kind, faces in (("ER1_Skin", skin_faces), ("ER1_Auricle", old_ear_faces)):
        sel = kinds == kind
        if sel.any():
            uv[sel], _ = project_uv(P[sel], V, F, FT, VT, faces)
    uv = uv.reshape(-1, 3, 2)
    spread = np.ptp(uv, axis=1).max(1)
    jump = spread > 0.05                               # corners in different UV charts -> one UV (centroid projection)
    if jump.any():
        cuv, _ = project_uv(Vf[Ff[np.array(new_idx)[jump]]].mean(1), V, F, FT, VT, skin_faces)
        uv[jump] = cuv[:, None, :]
        n_fallback = int(jump.sum())
    VT_all = [list(t) for t in VT.tolist()]
    uv_of_new = {}
    for j, i in enumerate(new_idx):
        base = len(VT_all)
        VT_all.extend(uv[j].tolist())
        uv_of_new[i] = [base, base + 1, base + 2]
    # ---- write OBJ grouped by material
    lines = list(header) or ["mtllib head.mtl"]
    lines += [f"v {x:.6f} {y:.6f} {z:.6f}" for x, y, z in Vf]
    lines += [f"vt {u:.6f} {v:.6f}" for u, v in VT_all]
    by_mat = {}
    for i, f in enumerate(Ff.tolist()):
        if i in uv_of_new:
            t = uv_of_new[i]
        else:
            key = tuple(sorted(f))
            t = [orig_corner.get((key, vtx), -1) for vtx in f]
        by_mat.setdefault(M_out[i], []).append((f, t))
    for mat, fs in by_mat.items():
        lines.append(f"usemtl {mat}")
        for f, t in fs:
            lines.append("f " + " ".join(f"{a + 1}/{b + 1}" if b >= 0 else f"{a + 1}" for a, b in zip(f, t)))
    (out / "head.obj").write_text("\n".join(lines) + "\n")
    for fn in ("head.mtl", "skin.png", "eye.png", "character_meta.json", "iris_profile.json"):
        if (build / fn).exists():
            shutil.copy2(build / fn, out / fn)
    # ---- rig: extend every per-vertex array
    rig = json.loads((build / "rig.json").read_text())
    nn = cKDTree(V).query(Vf[nV:])[1]                 # nearest old head vertex for every added vertex
    aur_all = np.zeros(len(Vf) - nV, bool)
    for side in SIDES:
        inf = infos[side]
        e0 = inf["ear_offset"] - nV
        if e0 >= 0:
            aur_all[e0:e0 + inf["n_ear"]] = True

    def extend(o):
        if isinstance(o, dict):
            return {k: extend(v) for k, v in o.items()}
        if isinstance(o, list) and len(o) == nV:
            arr = np.asarray(o, dtype=float)
            add = arr[nn].copy()
            if arr.ndim == 2:                          # displacement fields: the auricle is rigid (ER3)
                add[aur_all] = 0.0
            return np.concatenate([arr, add]).tolist()
        return o

    rig = extend(rig)
    for k in ("head_vertex_count", "vertex_count", "total_vertices"):
        if k in rig:
            rig[k] = int(len(Vf))
    for k in ("face_count", "total_faces"):
        if k in rig:
            rig[k] = int(len(Ff))
    if "uv_count" in rig:
        rig["uv_count"] = len(VT_all)
    rig["real_ears"] = {"model": report["model"], "fit": fit, "added_vertices": int(len(Vf) - nV)}
    (out / "rig.json").write_text(json.dumps(rig))
    meta_p = out / "character_meta.json"
    if meta_p.exists():
        meta = json.loads(meta_p.read_text())
        for k, fn in (("head_obj", "head.obj"), ("rig_json", "rig.json"), ("skin_png", "skin.png"), ("eye_png", "eye.png")):
            if meta.get(k):
                meta[k] = str(out / fn)
        meta["real_ears"] = report
        meta_p.write_text(json.dumps(meta, indent=2))
    report.update({"vertices": [nV, int(len(Vf))], "faces": [int(len(F)), int(len(Ff))], "uv_chart_fallback_faces": n_fallback,
                   "seconds": round(time.time() - t0, 1)})
    (out / "ears_report.json").write_text(json.dumps(report, indent=1))
    print(json.dumps(report, indent=1))


if __name__ == "__main__":
    main()
