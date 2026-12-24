#!/usr/bin/env python3
"""Identity-reconstruction fitting pieces on synthetic fixtures (no subject photos, no editor):

  * head-outline rays (pipeline/fit_silhouette.py): radius per ray, skin vs hair, crop-border and off-frame rejection
  * front face-edge targets: rows next to hair skipped
  * CraniumDeform: never moves the face; a known skull reshaping is recovered from its own outline (needs the local
    FLAME model; skipped, not failed, when the restricted assets are not installed)
  * identity_eval statistics helpers

-> exit 0 when every check passes. Run: python tests/test_reconstruction_fit.py
"""
import json, os, sys
import numpy as np

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "pipeline"))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import fit_silhouette as fs   # noqa: E402

checks = []


def check(name, ok, detail=None):
    checks.append({"name": name, "pass": bool(ok), "detail": detail})
    print(("ok   " if ok else "FAIL ") + name + ("" if ok else f"  {json.dumps(detail, default=str)[:300]}"), flush=True)


def disc_label(H=400, W=400, c=(200, 220), r=120, hair_top=False):
    yy, xx = np.mgrid[:H, :W]
    lab = np.zeros((H, W), np.uint8)
    d = np.hypot(xx - c[0], yy - c[1])
    lab[d <= r] = fs.SKIN
    if hair_top:
        lab[(d <= r) & (d > r - 20) & (yy < c[1] - 40)] = fs.HAIR
    return lab


def test_rays():
    lab = disc_label()
    rays = fs.outline_targets(lab, (200, 220), np.arange(-80, 81, 10), 0.0, y_max=220, r_max=400, view="front")
    rr = np.array([r["r"] for r in rays])
    check("rays: radius of a 120 px disc", len(rays) >= 15 and np.all(np.abs(rr - 120) <= 2.0), {"n": len(rays), "r": rr.tolist()})
    check("rays: bald disc has no hair rays", not any(r["hair"] for r in rays))
    lab = disc_label(hair_top=True)
    rays = fs.outline_targets(lab, (200, 220), np.arange(-80, 81, 10), 0.0, y_max=220, r_max=400, view="front")
    check("rays: hair cap flagged as hair", sum(r["hair"] for r in rays) >= 10, [r["hair"] for r in rays])
    # a crop: only the box x in [0, 260) was parsed -> rays ending on x=259 are the crop, not the head
    lab = disc_label(); lab[:, 260:] = 0
    rays = fs.outline_targets(lab, (200, 220), np.arange(-80, 81, 10), 0.0, y_max=220, r_max=400, view="front", parse_box=[-100, -100, 360])
    check("rays: outline on the parse-box border rejected", all(r["xy"][0] < 255 for r in rays), [r["xy"].tolist() for r in rays])
    # head running off the top of the frame
    lab = disc_label(c=(200, 100), r=150)
    rays = fs.outline_targets(lab, (200, 100), np.arange(-20, 21, 10), 0.0, y_max=400, r_max=400, view="front")
    check("rays: head cut by the frame is not scored", len(rays) == 0, len(rays))


def test_face_edges():
    lab = np.zeros((300, 300), np.uint8)
    lab[50:250, 100:200] = fs.SKIN
    lab[50:120, 90:100] = fs.HAIR          # hair along the left edge in the upper rows
    tg = fs.face_edge_targets(lab, 50, 250, step=10)
    left = [t for t in tg if t["side"] == "l"]
    right = [t for t in tg if t["side"] == "r"]
    check("edges: right edge found on every row", len(right) == 20 and all(t["x"] == 199 for t in right), len(right))
    check("edges: left rows next to hair skipped", all(t["y"] >= 120 for t in left) and len(left) == 13, [t["y"] for t in left])
    P = np.array([[100.0, 60.0], [150.0, 60.0], [199.0, 61.0], [120.0, 200.0]])
    idx = fs.face_edge_vertices(P, np.arange(4), [{"y": 60.0, "side": "r", "x": 199.0}, {"y": 60.0, "side": "l", "x": 100.0}], band=3.0)
    check("edges: outermost vertex per row and side", idx.tolist() == [2, 0], idx.tolist())


def test_cranium():
    try:
        import photo_to_character as ptc
        import pickle
        ptc.install_chumpy_shim()
        fd = pickle.load(open(ptc.flame_model("generic_model.pkl"), "rb"), encoding="latin1")
    except Exception as e:   # restricted assets are local-only
        print(f"skip cranium checks (FLAME model not available: {type(e).__name__})")
        return
    vt = np.asarray(fd["v_template"], np.float64)
    F = np.asarray(fd["f"], np.int32)
    emb = np.load(ptc.LMK_EMB, allow_pickle=True, encoding="latin1").item()
    lf = np.asarray(emb["full_lmk_faces_idx"]).reshape(-1).astype(np.int64)
    lb = np.asarray(emb["full_lmk_bary_coords"]).reshape(-1, 3)
    L = np.einsum("lk,lkc->lc", lb, vt[F[lf]])
    d = ptc.CraniumDeform(vt, L, F)
    c = np.array([-0.05, -0.01, -0.015, -0.02, -0.02, -0.015, -0.01, -0.005])
    V2 = d.apply(vt, c)
    L2 = np.einsum("lk,lkc->lc", lb, V2[F[lf]])
    check("cranium: the 68 face landmarks do not move", float(np.abs(L2 - L).max()) < 1e-4, float(np.abs(L2 - L).max()))
    masks = pickle.load(open(ptc.FLAME_MASKS, "rb"), encoding="latin1")
    face = np.zeros(len(vt), bool)
    for k in ("face", "nose", "lips", "eye_region"):
        face[np.asarray(masks[k])] = True
    face &= vt[:, 1] < L[17:27, 1].max()
    check("cranium: face below the brows untouched", float(np.abs(V2[face] - vt[face]).max()) < 1e-6)
    top = int(np.argmax(vt[:, 1]))
    check("cranium: skull top moved inward", V2[top, 1] < vt[top, 1] - 0.005, [vt[top, 1], V2[top, 1]])
    # smoothness: no vertex moves much more than its mesh neighbours (no crease)
    disp = np.linalg.norm(V2 - vt, axis=1)
    e = np.concatenate([F[:, [0, 1]], F[:, [1, 2]], F[:, [2, 0]]])
    el = np.linalg.norm(vt[e[:, 0]] - vt[e[:, 1]], axis=1)
    slope = float((np.abs(disp[e[:, 0]] - disp[e[:, 1]]) / np.maximum(el, 1e-6)).max())
    check("cranium: no crease (displacement change per edge length < 1.5)", slope < 1.5, slope)

    # recover the deformation from its own side outline (orthographic profile camera, 4000 px/m)
    from scipy.optimize import least_squares
    s, ofs = 4000.0, np.array([700.0, 900.0])
    proj = lambda V: np.stack([-s * V[:, 2], -s * V[:, 1]], 1) + ofs     # profile facing left
    keep = np.ones(len(vt), bool)
    for k in ("left_ear", "right_ear", "neck", "left_eyeball", "right_eyeball"):
        keep[np.asarray(masks[k])] = False
    cand = np.nonzero(keep)[0]
    import cv2
    lab = np.zeros((1400, 1400), np.uint8)
    P2 = proj(V2)
    tri = F[keep[F].all(1)]
    for t in np.round(P2[tri] * 4).astype(np.int32):
        cv2.fillConvexPoly(lab, t, int(fs.SKIN), shift=2)
    centre = proj(L[[0, 16]].mean(0, keepdims=True) * np.array([1, 1, 1]))[0]
    rays = fs.outline_targets(lab, centre, np.arange(-70, 101, 4), -1.0, float(proj(L[19:20])[0, 1]), 1400, "side")

    def res(x, idx, rs):
        return fs.ray_residuals(proj(d.apply(vt, x)[idx]), centre, rs, 1.0)
    x = np.zeros(d.N)
    for _ in range(4):
        P = np.zeros((len(vt), 2)); P[cand] = proj(d.apply(vt, x)[cand])
        idx = fs.ray_vertices(P, cand, centre, rays, 25.0)
        sel = idx >= 0
        rs = [r for r, k in zip(rays, sel) if k]
        x = least_squares(lambda y: np.concatenate([res(y, idx[sel], rs), 50 * np.diff(y[1:])]), x, bounds=(d.LO, d.HI)).x
    before = np.sqrt(np.mean(res(np.zeros(d.N), idx[sel], rs) ** 2))
    after = np.sqrt(np.mean(res(x, idx[sel], rs) ** 2))
    arc_err = float(np.abs(x[1:] - c[1:]).max())
    check("cranium: known reshaping recovered from the outline (sagittal arc within 6 mm)", after < 4.0 and after < 0.1 * before and arc_err < 0.006,
          {"rays": len(rays), "rms_before_px": before, "rms_after_px": after, "x": x.round(4).tolist()})


def test_stats():
    import identity_eval as ie
    s = ie.stats([1, 2, 3, 4, 100])
    check("eval: stats fields", s["n"] == 5 and s["median"] == 3 and s["max"] == 100 and abs(s["mean"] - 22) < 1e-9)
    check("eval: normalised stats keep n", ie.scaled(s, 2.0)["n"] == 5 and ie.scaled(s, 2.0)["max"] == 50)


def test_identity_model_experiment():
    import identity_model_experiment as ime
    points = np.array([[0.0, 0.0, 0.0], [0.01, 0.02, 0.0], [-0.02, 0.01, 0.0]])
    camera = {"R": np.eye(3).tolist(), "sc": 4000.0, "f_px": 560.0, "tx": 100.0, "ty": 120.0}
    current = ime.current_project(points, camera)
    deca_camera = np.array([camera["sc"] / 112.0,
                            camera["tx"] / camera["sc"] - 112.0 / camera["sc"],
                            112.0 / camera["sc"] - camera["ty"] / camera["sc"]])
    deca = ime.deca_project(points, deca_camera, 224, 224)
    check("identity experiment: DECA and current cameras agree at zero depth", np.allclose(current, deca, atol=1e-10),
          float(np.abs(current - deca).max()))
    expected = np.array([[100.0, 120.0], [140.0, 40.0], [20.0, 80.0]])
    check("identity experiment: image origin and Y direction", np.allclose(current, expected, atol=1e-10), current.tolist())
    nearer = ime.current_project(np.array([[0.01, 0.0, 0.01]]), camera)[0]
    check("identity experiment: nearer geometry has larger perspective scale", nearer[0] > 140.0, nearer.tolist())

    observed = np.zeros((68, 2), np.float64)
    observed[36] = [-30.0, 0.0]
    observed[45] = [30.0, 0.0]
    predicted = observed.copy()
    predicted[0] = [3.0, 4.0]
    metrics = ime.landmark_metrics(predicted, observed)
    check("identity experiment: known 3-4-5 landmark error", abs(metrics["jaw"]["max_px"] - 5.0) < 1e-12
          and abs(metrics["jaw"]["mean_px"] - 5.0 / 17.0) < 1e-12
          and abs(metrics["all_68"]["rms_px"] - np.sqrt(25.0 / 68.0)) < 1e-12
          and abs(metrics["all_68"]["rms_percent_interocular"] - 100.0 * np.sqrt(25.0 / 68.0) / 60.0) < 1e-12,
          metrics["all_68"])


def test_cheek_width():
    from photo_to_character import fit_cheek_width, rodrigues
    masks = {k: np.array([], int) for k in ("left_ear", "right_ear", "neck", "left_eyeball", "right_eyeball")}
    # Two vertical strips 140 mm apart, projected at 1 px/mm, plus a central vertex.
    v = np.array([[x, y, 0.] for x in (-.070, .070) for y in (0., -.01, -.02, -.03)] + [[.03, 0., 0.]])
    obs = np.zeros((68, 2))
    obs[[36, 45], 0] = [50, 150]
    ids = [1, 2, 3, 4, 15, 14, 13, 12]
    obs[ids, 1] = [100, 110, 120, 130] * 2

    def fit(left, right, rotation=np.eye(3)):
        obs[ids, 0] = [left] * 4 + [right] * 4
        return fit_cheek_width(v, masks, obs, rotation, 1000., 600., 100., 100., 200)[0]

    check("bilateral cheek residual pins central face", np.allclose(fit(26, 174), [-.004] * 4 + [.004] * 4 + [0.]))
    check("inward cheek residual bounded", np.isclose(fit(38, 162).max(), .005))
    check("camera translation cannot widen cheeks", not fit(34, 174).any())
    check("unilateral outline mismatch rejected", not fit(30, 178).any())
    check("oblique pose excluded", not fit(26, 174, rodrigues(np.array([0., .3, 0.]))).any())


def test_unparsed_brows():
    from photo_to_character import BROW_RIBBONS, appearance_hints
    image = np.full((120, 200, 3), 180, np.uint8)
    points = np.zeros((478, 3))
    for x, ids in zip((25, 125), BROW_RIBBONS):
        points[ids[:5], :2] = [(x + 10 * i, 50) for i in range(5)]
        points[ids[5:], :2] = [(x + 40 - 10 * i, 59) for i in range(5)]
    check("no brow overrides on flat skin", not appearance_hints(None, {}, image, None, 100, points))
    image[52:58] = 80
    hints = appearance_hints(None, {}, image, None, 100, points)
    check("unparsed brow thickness uses dark pixels only", hints.get("brow_thickness_over_iod") == 0.06, hints)
    check("unparsed brow density follows contrast", 1.35 < hints.get("brow_density", 0) <= 1.9, hints)
    parsed = np.ones(image.shape[:2], np.uint8)
    check("explicit parsing takes precedence", not appearance_hints(ROOT, {}, image, parsed, 100, points))


if __name__ == "__main__":
    test_cheek_width()
    test_unparsed_brows()
    test_rays(); test_face_edges(); test_cranium(); test_stats(); test_identity_model_experiment()
    bad = [c for c in checks if not c["pass"]]
    print(f"{len(checks) - len(bad)}/{len(checks)} checks passed")
    sys.exit(1 if bad else 0)
