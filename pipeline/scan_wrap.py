#!/usr/bin/env python3
"""Phase 20 Headshot-style head: a real scanned base head (3D Scan Store free female head, personal / non-commercial use)
shaped and coloured from the subject's photos, keeping the scan's anatomy (ears, lids, nostrils) and its 8K detail maps.

  prepare   once per base scan: FLAME is registered to the scan (similarity from MediaPipe landmarks found on a render of
            the scan, then FLAME shape + Laplacian-regularised per-vertex offsets by ICP); every scan vertex is embedded on
            that FLAME surface (triangle, barycentrics, normal offset).            -> <scan>/flame_embedding.npz
  wrap      a photo build (photo_to_character.py output with the FLAME identity in character_meta.json): the embedded scan
            vertices follow the subject's FLAME shape (the FLAME shape difference subject - scan is applied at each
            vertex's embedding); her photo colours are projected into the scan's UVs through the fitted camera; elsewhere
            the scan albedo, colour-matched to her skin, fills; the scan's normal / roughness / specular maps are kept.
                                                                                     -> <out>/headshot.obj + maps

usage: scan_wrap.py prepare
       scan_wrap.py wrap <photo_build_dir> <out_dir>
"""
from __future__ import annotations

import json
import math
import pickle
import sys
from pathlib import Path

import cv2
import numpy as np
from PIL import Image
from scipy.spatial import cKDTree

Image.MAX_IMAGE_PIXELS = None
TOOLS = Path(__file__).resolve().parent
ROOT = TOOLS.parent
sys.path.insert(0, str(TOOLS))
from cc_paths import SCAN_HEAD_DIR as SCAN, flame_model as flame_model_path   # noqa: E402
EMB = SCAN / "flame_embedding.npz"
MP_TO_IBUG68 = [
    162, 234, 93, 58, 172, 136, 149, 148, 152, 377, 378, 365, 397, 288, 323, 454, 389,
    70, 63, 105, 66, 107, 336, 296, 334, 293, 300,
    168, 6, 197, 4, 98, 97, 2, 326, 327,
    33, 160, 158, 133, 153, 144, 362, 385, 387, 263, 373, 380,
    61, 39, 37, 0, 267, 269, 291, 405, 314, 17, 84, 181, 78, 82, 13, 312, 308, 317, 14, 87,
]


def load_obj_quads(path):
    """positions, uvs and triangles (quads split) with per-corner uv indices"""
    V, VT, F, FT = [], [], [], []
    for ln in open(path):
        if ln.startswith("v "):
            V.append([float(x) for x in ln.split()[1:4]])
        elif ln.startswith("vt "):
            VT.append([float(x) for x in ln.split()[1:3]])
        elif ln.startswith("f "):
            c = [t.split("/") for t in ln.split()[1:]]
            vi = [int(x[0]) - 1 for x in c]
            ti = [int(x[1]) - 1 if len(x) > 1 and x[1] else -1 for x in c]
            for k in range(1, len(vi) - 1):
                F.append([vi[0], vi[k], vi[k + 1]]); FT.append([ti[0], ti[k], ti[k + 1]])
    return np.array(V), np.array(VT), np.array(F), np.array(FT)


def vertex_normals(V, F):
    fn = np.cross(V[F[:, 1]] - V[F[:, 0]], V[F[:, 2]] - V[F[:, 0]])
    n = np.zeros_like(V)
    for k in range(3):
        np.add.at(n, F[:, k], fn)
    return n / (np.linalg.norm(n, axis=1, keepdims=True) + 1e-12)


def flame_model(gender="female"):
    import photo_to_character as pc
    pc.install_chumpy_shim()
    fd = pickle.load(open(flame_model_path(f"{gender}_model.pkl"), "rb"), encoding="latin1")
    vt = np.asarray(fd["v_template"], float)
    sd = np.asarray(fd["shapedirs"], float)
    F = np.asarray(fd["f"], np.int64)
    emb = np.load(pc.LMK_EMB, allow_pickle=True, encoding="latin1").item()
    lf = np.asarray(emb["full_lmk_faces_idx"]).reshape(-1).astype(np.int64)
    lb = np.asarray(emb["full_lmk_bary_coords"]).reshape(-1, 3)
    return vt, sd, F, lf, lb


def render_front(V, F, FT, VT, albedo, R=1024):
    """orthographic front render of the scan (textured, simple light) + per-pixel 3D position, for landmark detection"""
    import gen_param_icons as gi
    c = (V.min(0) + V.max(0)) / 2
    gi.R = R
    d = 1.2
    vn = vertex_normals(V, F)
    rd = gi.render(V, F, np.ones(len(F), bool), c + np.array([0, 0.0, d]), c, 2 * math.degrees(math.atan(0.2 / d)), vn)
    hit, tid, bary = rd["hit"], rd["tid"], rd["bary"]
    tt = np.clip(tid, 0, None)
    ft = np.clip(FT[tt], 0, None)
    uv = bary[..., 0:1] * VT[ft[..., 0]] + bary[..., 1:2] * VT[ft[..., 1]] + bary[..., 2:3] * VT[ft[..., 2]]
    th, tw = albedo.shape[:2]
    alb = albedo[np.clip(((1 - uv[..., 1]) * (th - 1)).astype(int), 0, th - 1), np.clip((uv[..., 0] * (tw - 1)).astype(int), 0, tw - 1)] / 255.0
    lum = np.clip(0.45 + 0.6 * np.clip(rd["n"][..., 2], 0, 1), 0, 1.1)
    img = np.where(hit[..., None], np.clip(alb * lum[..., None], 0, 1), 0.85)
    P3 = bary[..., 0:1] * V[F[tt, 0]] + bary[..., 1:2] * V[F[tt, 1]] + bary[..., 2:3] * V[F[tt, 2]]
    return (img * 255).astype(np.uint8), P3, hit


def prepare():
    import likeness_mp as lm
    V, VT, F, FT = load_obj_quads(SCAN / "OBJ/Head.obj")
    alb = np.array(Image.open(SCAN / "Textures/JPG/Face/Face_Albedo.jpg").reduce(4))      # 2K is plenty for detection
    img, P3, hit = render_front(V, F, FT, VT, alb)
    Image.fromarray(img).save(SCAN / "prep_front.png")
    P, _ = lm.detect(cv2.cvtColor(img, cv2.COLOR_RGB2BGR))
    if P is None:
        raise SystemExit("MediaPipe found no face on the scan render")
    px = np.round(P[MP_TO_IBUG68, :2]).astype(int)
    ok = hit[px[:, 1], px[:, 0]]
    L_scan = P3[px[:, 1], px[:, 0]]
    vt, sd, Ff, lf, lb = flame_model()
    S = sd[:, :, :100]
    L_T = np.einsum("lk,lkc->lc", lb, vt[Ff[lf]])
    L_S = np.einsum("lk,lkcj->lcj", lb, S[Ff[lf]])
    use = ok.copy(); use[:17] = False                     # 2D jaw contour points are not fixed 3D points
    s, Rm, t = procrustes(L_T[use], L_scan[use])
    print("similarity scale", round(s, 4), "landmarks used", int(use.sum()))
    # FLAME in the scan frame: X = s R (vt + S b + D) + t. Fit b (and later D) by landmark + ICP to the scan surface.
    tree = cKDTree(V)
    nS = vertex_normals(V, F)
    from scipy.optimize import least_squares
    import pickle as pk
    masks = pk.load(open(Path(__import__("photo_to_character").FLAME_MASKS), "rb"), encoding="latin1")
    region = np.zeros(len(vt), bool)
    for k in ("face", "forehead", "scalp", "left_ear", "right_ear", "nose", "lips", "eye_region", "neck"):
        region[np.asarray(masks[k])] = True
    for k in ("left_eyeball", "right_eyeball"):
        region[np.asarray(masks[k])] = False
    ridx = np.flatnonzero(region)
    b = np.zeros(S.shape[2])
    for it in range(6):
        X = s * (vt + S @ b) @ Rm.T + t
        d, j = tree.query(X[ridx])
        good = d < np.percentile(d, 90)
        tgt = V[j[good]]; nt = nS[j[good]]
        rows = ridx[good]

        def res(bb):
            Xr = s * (vt[rows] + S[rows] @ bb) @ Rm.T + t
            r_pl = ((Xr - tgt) * nt).sum(1) * 1000.0                     # mm, point-to-plane
            Xl = s * (L_T[use] + L_S[use] @ bb) @ Rm.T + t
            r_l = (Xl - L_scan[use]).ravel() * 1000.0 * 0.8
            return np.concatenate([r_pl, r_l, 1.5 * bb])
        b = least_squares(res, b, max_nfev=40).x
        X = s * (vt + S @ b) @ Rm.T + t
        d = tree.query(X[ridx])[0]
        print(f"icp {it}: median {np.median(d) * 1000:.2f} mm  p90 {np.percentile(d, 90) * 1000:.2f} mm", flush=True)
    # per-vertex offsets (Laplacian-regularised) so the registered FLAME hugs the scan: the embedding offsets stay small
    import scipy.sparse as sp
    import scipy.sparse.linalg as spla
    E = np.vstack([Ff[:, [0, 1]], Ff[:, [1, 2]], Ff[:, [2, 0]]]); E = np.vstack([E, E[:, ::-1]])
    A = sp.csr_matrix((np.ones(len(E)), (E[:, 0], E[:, 1])), shape=(len(vt),) * 2); A.data[:] = 1
    Lap = sp.diags(np.asarray(A.sum(1)).ravel()) - A
    X0 = s * (vt + S @ b) @ Rm.T + t
    X = X0.copy()
    for it in range(4):
        d, j = tree.query(X)
        w = np.where(region & (d < 0.006), 1.0, 0.0)
        W = sp.diags(w)
        lam = 6.0
        M = (W + lam * Lap.T @ Lap).tocsc()
        rhs = W @ V[j] + lam * (Lap.T @ Lap) @ X0
        X = np.column_stack([spla.spsolve(M, rhs[:, k]) for k in range(3)])
        print(f"offsets {it}: median {np.median(tree.query(X[region])[0]) * 1000:.2f} mm", flush=True)
    # back to FLAME frame: D = R^T (X - t)/s - (vt + S b)
    D = ((X - t) @ Rm) / s - (vt + S @ b)
    # embed every scan vertex on the registered FLAME surface X (closest point, barycentrics, signed normal offset)
    fid, bc, h = embed(X, Ff, V)
    print("embedding |offset| mm p50/p95/max", np.percentile(np.abs(h) * 1000, [50, 95]).round(2), round(float(np.abs(h).max() * 1000), 2))
    np.savez(EMB, b=b, D=D, s=s, R=Rm, t=t, fid=fid, bc=bc, h=h, ncomp=S.shape[2])
    print("wrote", EMB)


def procrustes(A, B):
    """s, R, t minimising |s R A + t - B|^2 (similarity)"""
    ca, cb = A.mean(0), B.mean(0)
    A0, B0 = A - ca, B - cb
    U, Sg, Vt = np.linalg.svd(B0.T @ A0)
    D = np.diag([1, 1, np.sign(np.linalg.det(U @ Vt))])
    R = U @ D @ Vt
    s = (Sg * np.diag(D)).sum() / (A0 ** 2).sum()
    return s, R, cb - s * R @ ca


def embed(X, Ff, P):
    nX = vertex_normals(X, Ff)
    C = X[Ff].mean(1)
    _, nn = cKDTree(C).query(P, k=12)
    best = np.full(len(P), np.inf); fid = np.zeros(len(P), int); bcs = np.zeros((len(P), 3)); hh = np.zeros(len(P))
    for j in range(nn.shape[1]):
        f = nn[:, j]
        A, B, Cc = X[Ff[f, 0]], X[Ff[f, 1]], X[Ff[f, 2]]
        # project onto the triangle plane, barycentrics, clamp
        ab, ac, ap = B - A, Cc - A, P - A
        d00, d01, d11 = (ab * ab).sum(1), (ab * ac).sum(1), (ac * ac).sum(1)
        d20, d21 = (ap * ab).sum(1), (ap * ac).sum(1)
        den = d00 * d11 - d01 * d01 + 1e-30
        v = (d11 * d20 - d01 * d21) / den; w = (d00 * d21 - d01 * d20) / den
        bc = np.clip(np.stack([1 - v - w, v, w], 1), 0, None); bc /= bc.sum(1, keepdims=True)
        Q = bc[:, :1] * A + bc[:, 1:2] * B + bc[:, 2:3] * Cc
        nq = bc[:, :1] * nX[Ff[f, 0]] + bc[:, 1:2] * nX[Ff[f, 1]] + bc[:, 2:3] * nX[Ff[f, 2]]
        nq /= np.linalg.norm(nq, axis=1, keepdims=True) + 1e-12
        off = P - Q
        hn = (off * nq).sum(1)
        tang = np.linalg.norm(off - hn[:, None] * nq, axis=1)
        score = tang + np.abs(hn) * 0.25                   # prefer the triangle the point lies over, not a far side
        m = score < best
        best[m], fid[m], bcs[m], hh[m] = score[m], f[m], bc[m], hn[m]
    return fid, bcs, hh


def wrap_positions(Mflame, Ff, z):
    """scan vertex positions on a FLAME-topology mesh (+ the scan's offsets D) in the FLAME frame"""
    M = Mflame + z["D"]
    n = vertex_normals(M, Ff)
    fid, bc, h = z["fid"], z["bc"], z["h"] / float(z["s"])
    P = (bc[:, :, None] * M[Ff[fid]]).sum(1)
    nq = (bc[:, :, None] * n[Ff[fid]]).sum(1)
    nq /= np.linalg.norm(nq, axis=1, keepdims=True) + 1e-12
    return P + h[:, None] * nq


def to_flame_frame(Vscan, z):
    return ((Vscan - z["t"]) @ z["R"]) / float(z["s"])


def export_app_head(out: Path):
    """One OBJ the FaceBuilder app loads with --obj/--rig: the wrapped head (Material_Skin: albedo + map_Bump normal) and
    both scan eyeballs (Material_EyeLeft / Material_EyeRight), plus a minimal rig with the eye centres."""
    parts = [("headshot.obj", "Material_Skin")]
    # FLAME frame: +x = subject's left
    eyes = []
    for nm in ("Realtime_Eyeball_Left", "Realtime_Eyeball_Right"):
        V, _, _, _ = load_obj_quads(out / f"{nm}.obj")
        eyes.append((nm, V.mean(0)))
    for nm, c in eyes:
        parts.append((f"{nm}.obj", "Material_EyeLeft" if c[0] > 0 else "Material_EyeRight"))
    lines = ["mtllib head.mtl"]
    vo = to = 0
    for fn, mat in parts:
        nv = nt = 0
        body = []
        for ln in open(out / fn):
            if ln.startswith("v "):
                body.append(ln.rstrip("\n")); nv += 1
            elif ln.startswith("vt "):
                body.append(ln.rstrip("\n")); nt += 1
        faces = []
        for ln in open(out / fn):
            if ln.startswith("f "):
                cs = []
                for tkn in ln.split()[1:]:
                    q = tkn.split("/")
                    cs.append(f"{int(q[0]) + vo}/{int(q[1]) + to}" if len(q) > 1 and q[1] else f"{int(q[0]) + vo}")
                faces.append("f " + " ".join(cs))
        lines += body + [f"usemtl {mat}"] + faces
        vo += nv; to += nt
    (out / "head.obj").write_text("\n".join(lines) + "\n")
    (out / "head.mtl").write_text("newmtl Material_Skin\nKd 1 1 1\nmap_Kd headshot_albedo.jpg\nmap_Bump headshot_normal.jpg\n"
                                  "newmtl Material_EyeLeft\nKd 1 1 1\nmap_Kd eye_albedo.jpg\n"
                                  "newmtl Material_EyeRight\nKd 1 1 1\nmap_Kd eye_albedo.jpg\n")
    rig = {"schema": "fb_headshot_minimal_v1", "vertex_count": vo,
           "eye_rig": {("left" if c[0] > 0 else "right"): {"center": [float(x) for x in c]} for _, c in eyes}}
    (out / "rig.json").write_text(json.dumps(rig, indent=1))


def wrap(build: Path, out: Path):
    import photo_to_character as pc
    import likeness_eval as ev
    out.mkdir(parents=True, exist_ok=True)
    z = dict(np.load(EMB))
    _, _, Ff, _, _ = flame_model()
    meta = json.loads((build / "character_meta.json").read_text())
    Vs, VT, F, FT = load_obj_quads(SCAN / "OBJ/Head.obj")
    # scan in the FLAME frame, then follow the subject's FLAME shape: her mesh - the scan's FLAME registration, at each embedding
    vt, sd, _, _, _ = flame_model()
    M0 = vt + sd[:, :, : int(z["ncomp"])] @ z["b"]                    # registered FLAME (without offsets) in the FLAME frame
    base = to_flame_frame(Vs, z)
    Mh = np.load(build / "flame_neutral.npy").astype(float)
    Mp = np.load(build / "flame_posed.npy").astype(float)
    Pn = base + (wrap_positions(Mh, Ff, z) - wrap_positions(M0, Ff, z))     # neutral: her identity, the scan's detail
    Pp = base + (wrap_positions(Mp, Ff, z) - wrap_positions(M0, Ff, z))     # her photo pose (texture projection only)
    # ---- mesh: the scan's own OBJ (quads, UVs), new positions
    lines, vi = [], 0
    for ln in open(SCAN / "OBJ/Head.obj"):
        if ln.startswith("v "):
            x, y, w = Pn[vi]; lines.append(f"v {x:.6f} {y:.6f} {w:.6f}\n"); vi += 1
        elif ln.startswith("mtllib"):
            lines.append("mtllib headshot.mtl\n")
        elif ln.startswith("usemtl"):
            lines.append("usemtl Material_Skin\n")
        else:
            lines.append(ln)
    (out / "headshot.obj").write_text("".join(lines))
    # ---- her photo projected into the scan UVs. 2K: the FLAME bake samples it into a 2K atlas, and the 4K float
    # composite (~10 full-res RGB float buffers) pushed the wrap past 2.6 GB -> swap freezes with the editor open.
    # Pore detail rides on the normal map, which stays 4K. Blur radii below are in 4K pixels, scaled by k.
    N = 2048; k = N / 4096.0
    bgr, lms, _, _ = pc.detect_face(Path(meta["front_photo"]))
    H, W = bgr.shape[:2]
    rgb = cv2.cvtColor(bgr, cv2.COLOR_BGR2RGB).astype(np.float32)
    cam = meta["camera"]
    Rc = np.array(cam["R"]); Vr = Pp @ Rc.T
    px, _ = pc.project_persp(Vr, cam["sc"], cam["f_px"], cam["tx"], cam["ty"])
    # visibility: z-buffer of the posed scan in the photo (1/4 res), facing test
    k = 0.25
    tid, _ = ev.raster(px[:, 0] * k, px[:, 1] * k, Vr[:, 2], F, np.ones(len(F), bool), int(W * k), int(H * k))
    vis = np.zeros(len(F), bool)
    vis[np.unique(tid[tid >= 0])] = True
    fn = np.cross(Vr[F[:, 1]] - Vr[F[:, 0]], Vr[F[:, 2]] - Vr[F[:, 0]])
    facing = fn[:, 2] / (np.linalg.norm(fn, axis=1) + 1e-12)
    # exclusions on the photo: eyes (+ lash line), inner mouth, brows, hair / background (BiSeNet)
    keep = np.ones((H, W), np.float32)
    iod = float(np.linalg.norm(lms[33, :2] - lms[263, :2]))
    hard = np.zeros((H, W), np.uint8)
    for idx, grow in (([33, 246, 161, 160, 159, 158, 157, 173, 133, 155, 154, 153, 145, 144, 163, 7], 0.075),
                      ([263, 466, 388, 387, 386, 385, 384, 398, 362, 382, 381, 380, 374, 373, 390, 249], 0.075),
                      ([78, 191, 80, 81, 82, 13, 312, 311, 310, 415, 308, 324, 318, 402, 317, 14, 87, 178, 88, 95], 0.03),
                      ([70, 63, 105, 66, 107, 55, 65, 52, 53, 46], 0.05), ([300, 293, 334, 296, 336, 285, 295, 282, 283, 276], 0.05)):
        m = np.zeros((H, W), np.uint8)
        cv2.fillPoly(m, [np.round(lms[idx, :2]).astype(np.int32)], 1)
        hard |= cv2.dilate(m, cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (max(3, int(iod * grow)) | 1,) * 2))
    obs = Path(meta.get("alignment_dir", "")) if meta.get("alignment_dir") else None
    parse_p = ROOT / "artifacts/photo_ws/obs/front_parsing.png"
    if parse_p.exists():
        lab = np.array(Image.open(parse_p)); lab = lab[..., 0] if lab.ndim == 3 else lab
        if lab.shape == (H, W):
            keep *= cv2.erode(np.isin(lab, [1, 10, 12, 13]).astype(np.float32), np.ones((5, 5), np.uint8))
    keep[hard.astype(bool)] = 0.0
    keep = cv2.GaussianBlur(keep, (0, 0), max(1.5, iod * 0.02))
    keep[hard.astype(bool)] = 0.0
    uvp = np.stack([VT[:, 0] * N, (1 - VT[:, 1]) * N], 1).astype(np.float32)
    proj = np.zeros((N, N, 3), np.float32); wgt = np.zeros((N, N), np.float32)
    for ti in np.flatnonzero(vis & (facing > 0.15)):
        src = px[F[ti]].astype(np.float32); dst = uvp[FT[ti]].astype(np.float32)
        if src[:, 0].min() < 2 or src[:, 1].min() < 2 or src[:, 0].max() > W - 3 or src[:, 1].max() > H - 3:
            continue
        x0, y0, bw, bh = cv2.boundingRect(dst); sx, sy, sw, sh = cv2.boundingRect(src)
        if bw < 2 or bh < 2 or sw < 2 or sh < 2 or x0 < 0 or y0 < 0 or x0 + bw > N or y0 + bh > N:
            continue
        Mx = cv2.getAffineTransform(src - np.float32([[sx, sy]]), dst - np.float32([[x0, y0]]))
        wr = cv2.warpAffine(rgb[sy:sy + sh, sx:sx + sw], Mx, (bw, bh), flags=cv2.INTER_LINEAR, borderMode=cv2.BORDER_REFLECT_101)
        wk = cv2.warpAffine(keep[sy:sy + sh, sx:sx + sw], Mx, (bw, bh), flags=cv2.INTER_LINEAR, borderValue=0)
        tri = np.zeros((bh, bw), np.float32)
        cv2.fillConvexPoly(tri, np.round(dst - np.float32([[x0, y0]])).astype(np.int32), 1.0)
        conf = tri * wk * float(np.clip((facing[ti] - 0.15) / 0.4, 0, 1))
        cur = wgt[y0:y0 + bh, x0:x0 + bw]; take = conf > cur
        cur[take] = conf[take]; proj[y0:y0 + bh, x0:x0 + bw][take] = wr[take]
    # ---- composite: scan albedo colour-matched to her skin; her photo colour where observed; scan pores everywhere
    alb = np.asarray(Image.open(SCAN / "Textures/JPG/Face/Face_Albedo.jpg").reduce(8192 // N), np.float32)
    obsm = wgt > 0.5
    lab_s = cv2.cvtColor(alb.astype(np.uint8), cv2.COLOR_RGB2LAB).astype(np.float32)
    lab_p = cv2.cvtColor(np.clip(proj, 0, 255).astype(np.uint8), cv2.COLOR_RGB2LAB).astype(np.float32)
    ms, ss = lab_s[obsm].mean(0), lab_s[obsm].std(0) + 1e-3
    mp_, sp_ = lab_p[obsm].mean(0), lab_p[obsm].std(0) + 1e-3
    gain = np.clip(sp_ / ss, 0.7, 1.4)
    lab_t = (lab_s - ms) * gain + mp_
    alb_t = cv2.cvtColor(np.clip(lab_t, 0, 255).astype(np.uint8), cv2.COLOR_LAB2RGB).astype(np.float32)
    # A global match leaves a visible "mask" edge: the scan's own shading / tone varies over the head. Measure the
    # photo / scan colour ratio at low frequency where both exist, extend it smoothly over the whole atlas (multi-scale
    # normalised convolution) and apply it to the scan albedo, so the photo region and the scan fill meet without a seam.
    sel = (wgt > 0.6).astype(np.float32)
    sl = 24.0 * k
    num_p = cv2.GaussianBlur(proj * sel[..., None], (0, 0), sl); num_s = cv2.GaussianBlur(alb_t * sel[..., None], (0, 0), sl)
    ratio = (num_p + 1.0) / (num_s + 1.0)                 # (same weights cancel)
    have = cv2.GaussianBlur(sel, (0, 0), sl)
    ratio = np.where(have[..., None] > 0.2, ratio, 1.0)
    field = np.ones_like(ratio); got = np.zeros(have.shape, np.float32)
    rw = (have > 0.2).astype(np.float32)
    for sg in (256.0 * k, 96.0 * k, 32.0 * k, 8.0 * k):                    # coarse -> fine: far texels take the broad trend, near ones the local value
        n_ = cv2.GaussianBlur(ratio * rw[..., None], (0, 0), sg); d_ = cv2.GaussianBlur(rw, (0, 0), sg)
        ok = np.clip(d_ / 0.05, 0, 1)
        field = field * (1 - ok[..., None]) + (n_ / np.maximum(d_, 1e-4)[..., None]) * ok[..., None]
    field = np.clip(field, 0.6, 1.6)
    alb_t = np.clip(alb_t * field, 0, 255)
    sig = 4.0 * k                                        # ~1 mm: below it is pore / fine detail (the scan's)
    hi_scan = alb_t - cv2.GaussianBlur(alb_t, (0, 0), sig)
    # fill unobserved photo texels from her nearest observed colour (multi-scale normalised convolution)
    wb = cv2.GaussianBlur(np.clip((wgt - 0.35) / 0.4, 0, 1), (0, 0), 6.0 * k)
    low_p = cv2.GaussianBlur(proj * (wgt > 0.35)[..., None], (0, 0), sig) / np.maximum(cv2.GaussianBlur((wgt > 0.35).astype(np.float32), (0, 0), sig), 1e-3)[..., None]
    low_s = cv2.GaussianBlur(alb_t, (0, 0), sig)
    low = low_p * wb[..., None] + low_s * (1 - wb[..., None])
    final = np.clip(low + hi_scan, 0, 255).astype(np.uint8)
    Image.fromarray(final).save(out / "headshot_albedo.jpg", quality=95)
    Image.fromarray((np.clip(wgt, 0, 1) * 255).astype(np.uint8)).save(out / "photo_coverage.png")
    for src_name, dst_name in (("Face_Normal.jpg", "headshot_normal.jpg"), ("Face_Roughness.jpg", "headshot_roughness.jpg"),
                               ("Face_Specular.jpg", "headshot_specular.jpg")):
        Image.open(SCAN / "Textures/JPG/Face" / src_name).reduce(2).save(out / dst_name, quality=95)
    # eyeballs (separate scan meshes): rigid translation = mean displacement of the scan vertices around each eye
    disp = Pn - base
    for nm in ("Realtime Eyeball Left", "Realtime Eyeball Right"):
        Ve, VTe, Fe_, FTe = load_obj_quads(SCAN / f"OBJ/{nm}.obj")
        Vef = to_flame_frame(Ve, z)
        c = Vef.mean(0)
        near = np.linalg.norm(base - c, axis=1) < 0.022
        shift = disp[near].mean(0) if near.any() else np.zeros(3)
        el, vi = [], 0
        for ln in open(SCAN / f"OBJ/{nm}.obj"):
            if ln.startswith("v "):
                x, y, w = Vef[vi] + shift; el.append(f"v {x:.6f} {y:.6f} {w:.6f}\n"); vi += 1
            elif not ln.startswith(("mtllib", "usemtl")):
                el.append(ln)
        (out / (nm.replace(" ", "_") + ".obj")).write_text("".join(el))
    Image.open(SCAN / "Textures/JPG/Eyes/Eyes_Balls_Diffuse.jpg").reduce(2).save(out / "eye_albedo.jpg", quality=95)
    (out / "headshot.mtl").write_text("newmtl Material_Skin\nKd 1 1 1\nmap_Kd headshot_albedo.jpg\nmap_Bump headshot_normal.jpg\n")
    export_app_head(out)
    rep = {"base": "3D Scan Store free female head (personal / non-commercial)", "vertices": int(len(Vs)),
           "photo_observed_fraction_of_uv": float(obsm.mean()), "lab_gain": gain.tolist()}
    (out / "headshot_report.json").write_text(json.dumps(rep, indent=1))
    print(json.dumps(rep))


if __name__ == "__main__":
    if len(sys.argv) > 1 and sys.argv[1] == "prepare":
        prepare()
    elif len(sys.argv) > 3 and sys.argv[1] == "wrap":
        wrap(Path(sys.argv[2]), Path(sys.argv[3]))
    else:
        print(__doc__)
