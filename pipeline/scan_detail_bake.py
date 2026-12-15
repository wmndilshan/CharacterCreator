#!/usr/bin/env python3
"""bake a scanned base head's detail INTO the editable FLAME head (keeps FLAME topology, so every slider,
expression, the rig and the hair fit keep working; the detail rides on the FLAME head's UVs).

Inputs: a photo build (photo_to_character.py: the FLAME studio head + her photo skin) and the scan wrapped onto the same
subject (scan_wrap.py wrap: same FLAME frame). For every Material_Skin texel of the FLAME head (2048^2):
  position + tangent frame from the FLAME head -> closest point on the wrapped scan (<= 8 mm) ->
  albedo (her photo colours + colour-matched scan, scan pores), tangent normal (pores, wrinkles, ear / nose folds:
  scan tangent space -> world -> FLAME tangent space), roughness, specular.
Texels the scan does not reach keep the photo bake (and a flat normal).
Writes <out> = a copy of the build with skin.png replaced, skin_normal.png (+ map_Bump in head.mtl), skin_rough.png,
skin_spec.png and scan_bake_report.json.

usage: scan_detail_bake.py <photo_build_dir> <scan_wrap_dir> <out_dir>
"""
from __future__ import annotations

import json
import shutil
import sys
from pathlib import Path

import numpy as np
from PIL import Image
from scipy.spatial import cKDTree

sys.path.insert(0, str(Path(__file__).resolve().parent))
from real_ears import parse_obj_full
from scan_wrap import load_obj_quads, vertex_normals
from cc_paths import asset

Image.MAX_IMAGE_PIXELS = None
N = 2048
MAX_D = 0.008


def face_tbn(V, F, VT, FT):
    e1, e2 = V[F[:, 1]] - V[F[:, 0]], V[F[:, 2]] - V[F[:, 0]]
    ft = np.clip(FT, 0, None)
    d1, d2 = VT[ft[:, 1]] - VT[ft[:, 0]], VT[ft[:, 2]] - VT[ft[:, 0]]
    det = d1[:, 0] * d2[:, 1] - d2[:, 0] * d1[:, 1]
    r = 1.0 / np.where(np.abs(det) < 1e-12, 1e-12, det)
    T = (e1 * d2[:, 1:2] - e2 * d1[:, 1:2]) * r[:, None]
    B = (e2 * d1[:, 0:1] - e1 * d2[:, 0:1]) * r[:, None]
    return T, B


def raster_uv(VT, FT, faces, size):
    """texels of the given faces in UV space: (face id, barycentrics) per covered texel"""
    tid = np.full((size, size), -1, np.int64)
    bary = np.zeros((size, size, 3), np.float32)
    uv = np.stack([VT[:, 0] * size, (1 - VT[:, 1]) * size], 1)
    for f in faces:
        a, b, c = uv[FT[f]]
        x0, x1 = int(max(0, np.floor(min(a[0], b[0], c[0])))), int(min(size - 1, np.ceil(max(a[0], b[0], c[0]))))
        y0, y1 = int(max(0, np.floor(min(a[1], b[1], c[1])))), int(min(size - 1, np.ceil(max(a[1], b[1], c[1]))))
        if x1 < x0 or y1 < y0:
            continue
        xs, ys = np.meshgrid(np.arange(x0, x1 + 1) + 0.5, np.arange(y0, y1 + 1) + 0.5)
        area = (b[0] - a[0]) * (c[1] - a[1]) - (c[0] - a[0]) * (b[1] - a[1])
        if abs(area) < 1e-12:
            continue
        w1 = ((xs - a[0]) * (c[1] - a[1]) - (c[0] - a[0]) * (ys - a[1])) / area
        w2 = ((b[0] - a[0]) * (ys - a[1]) - (xs - a[0]) * (b[1] - a[1])) / area
        w0 = 1 - w1 - w2
        m = (w0 >= -0.01) & (w1 >= -0.01) & (w2 >= -0.01)
        tid[y0:y1 + 1, x0:x1 + 1][m] = f
        bary[y0:y1 + 1, x0:x1 + 1][m] = np.stack([w0[m], w1[m], w2[m]], -1)
    return tid, bary


def rss(tag):
    """Current and peak resident memory of this process (diagnostic log line)."""
    if sys.platform == "win32":
        import ctypes
        from ctypes import wintypes as wt

        class PMC(ctypes.Structure):
            _fields_ = [("cb", wt.DWORD), ("PageFaultCount", wt.DWORD)] + \
                       [(n, ctypes.c_size_t) for n in ("PeakWorkingSetSize", "WorkingSetSize", "QuotaPeakPagedPoolUsage",
                                                       "QuotaPagedPoolUsage", "QuotaPeakNonPagedPoolUsage",
                                                       "QuotaNonPagedPoolUsage", "PagefileUsage", "PeakPagefileUsage")]
        c = PMC(cb=ctypes.sizeof(PMC))
        ctypes.WinDLL("psapi").GetProcessMemoryInfo(ctypes.WinDLL("kernel32").GetCurrentProcess(), ctypes.byref(c), c.cb)
        print(f"[mem] {tag}: now {c.WorkingSetSize >> 20} MB, peak {c.PeakWorkingSetSize >> 20} MB", flush=True)
        return
    import resource
    now = [l for l in open("/proc/self/status") if l.startswith("VmRSS")][0].split()[1]
    print(f"[mem] {tag}: now {int(now) // 1024} MB, peak {resource.getrusage(resource.RUSAGE_SELF).ru_maxrss // 1024} MB", flush=True)


def closest_on_mesh(P, V, F, k=8):
    """closest point on mesh (V, F) for points P: face id, barycentrics, distance"""
    w = np.array([[i / 4, j / 4, 1 - (i + j) / 4] for i in range(5) for j in range(5 - i)])
    S = np.einsum("bk,fkc->fbc", w, V[F]).reshape(-1, 3)
    sf = np.repeat(np.arange(len(F)), len(w))
    tree = cKDTree(S)
    best = np.full(len(P), np.inf); fid = np.zeros(len(P), np.int64); bc = np.zeros((len(P), 3))
    for c0 in range(0, len(P), 150000):            # small chunks: k x chunk x 3 float64 temporaries stay ~100 MB
        Pc = P[c0:c0 + 150000]
        _, j = tree.query(Pc, k=k)
        for t in range(k):
            f = sf[j[:, t]]
            A, B, C = V[F[f, 0]], V[F[f, 1]], V[F[f, 2]]
            ab, ac, ap = B - A, C - A, Pc - A
            d00, d01, d11 = (ab * ab).sum(1), (ab * ac).sum(1), (ac * ac).sum(1)
            d20, d21 = (ap * ab).sum(1), (ap * ac).sum(1)
            den = d00 * d11 - d01 * d01 + 1e-30
            v = (d11 * d20 - d01 * d21) / den; ww = (d00 * d21 - d01 * d20) / den
            b = np.clip(np.stack([1 - v - ww, v, ww], 1), 0, None); b /= b.sum(1, keepdims=True)
            Q = b[:, :1] * A + b[:, 1:2] * B + b[:, 2:3] * C
            d = np.linalg.norm(Pc - Q, axis=1)
            sl = slice(c0, c0 + len(Pc))
            m = d < best[sl]
            best[sl][m] = d[m]; fid[sl][m] = f[m]; bc[sl][m] = b[m]
    return fid, bc, best


def sample(img, uv):
    h, w = img.shape[:2]
    x = np.clip(uv[:, 0] * (w - 1), 0, w - 1); y = np.clip((1 - uv[:, 1]) * (h - 1), 0, h - 1)
    x0, y0 = np.floor(x).astype(int), np.floor(y).astype(int)
    x1, y1 = np.minimum(x0 + 1, w - 1), np.minimum(y0 + 1, h - 1)
    fx, fy = (x - x0)[:, None], (y - y0)[:, None]
    im = img if img.ndim == 3 else img[..., None]
    out = (im[y0, x0] * (1 - fx) * (1 - fy) + im[y0, x1] * fx * (1 - fy) + im[y1, x0] * (1 - fx) * fy + im[y1, x1] * fx * fy)
    return out if img.ndim == 3 else out[:, 0]


def main():
    build, scan, out = Path(sys.argv[1]), Path(sys.argv[2]), Path(sys.argv[3])
    if out.exists():
        shutil.rmtree(out)
    # photo_to_character.bake_scan_detail puts its work dir (and so `out`) inside `build`: copying `build` whole would
    # copy `out` into itself until the path is too long. Skip the top-level entry that holds `out`.
    try:
        inner = out.resolve().relative_to(build.resolve()).parts[0]
    except ValueError:
        inner = None
    shutil.copytree(build, out, ignore=lambda d, names: [inner] if inner and Path(d).resolve() == build.resolve() else [])
    V, VT, F, FT, M, _ = parse_obj_full(build / "head.obj")
    V = V.astype(np.float32)                               # per-texel arrays in float32: halves the bake's peak memory
    vn = vertex_normals(V, F).astype(np.float32)
    T, B = face_tbn(V, F, VT, FT)
    skin = np.flatnonzero((M == "Material_Skin") & (FT >= 0).all(1))
    tid, bary = raster_uv(VT, FT, skin, N)
    cov = tid >= 0
    t = tid[cov]; bw = bary[cov]; del bary
    P = (bw[:, :, None] * V[F[t]]).sum(1)
    Ns = (bw[:, :, None] * vn[F[t]]).sum(1); Ns /= np.linalg.norm(Ns, axis=1, keepdims=True) + 1e-12
    Ts = T[t] - (T[t] * Ns).sum(1, keepdims=True) * Ns; Ts /= np.linalg.norm(Ts, axis=1, keepdims=True) + 1e-12
    Bs = np.cross(Ns, Ts) * np.sign((np.cross(Ns, Ts) * B[t]).sum(1, keepdims=True))
    print("texels", int(cov.sum()), flush=True)
    rss("texels")
    # scan
    Vs, VTs, Fs, FTs = load_obj_quads(scan / "headshot.obj")
    Vs = Vs.astype(np.float32)
    fid, bc, dist = closest_on_mesh(P, Vs, Fs)
    rss("closest")
    print("closest-point distance mm p50/p90", np.percentile(dist * 1000, [50, 90]).round(2), flush=True)
    vns = vertex_normals(Vs, Fs)
    Tsn, Bsn = face_tbn(Vs, Fs, VTs, FTs)
    fts = np.clip(FTs[fid], 0, None)
    uvs = (bc[:, :, None] * VTs[fts]).sum(1)
    Nq = (bc[:, :, None] * vns[Fs[fid]]).sum(1); Nq /= np.linalg.norm(Nq, axis=1, keepdims=True) + 1e-12
    Tq = Tsn[fid] - (Tsn[fid] * Nq).sum(1, keepdims=True) * Nq; Tq /= np.linalg.norm(Tq, axis=1, keepdims=True) + 1e-12
    Bq = np.cross(Nq, Tq) * np.sign((np.cross(Nq, Tq) * Bsn[fid]).sum(1, keepdims=True))
    # the scan maps are 4K; the target atlas is 2K, so read them at 2K (area filtered): ~4x less memory, same detail
    def scan_map(name, mode="RGB"):
        im = Image.open(scan / name).convert(mode)
        return np.asarray(im.reduce(max(1, im.width // N)), np.float32)
    alb = scan_map("headshot_albedo.jpg")
    nrm = np.asarray(Image.open(scan / "headshot_normal.jpg").convert("RGB"), np.float32) / 127.5 - 1.0   # full 4K: the pores
    rough = scan_map("headshot_roughness.jpg", "L")
    spec = scan_map("headshot_specular.jpg", "L")
    tn = sample(nrm, uvs)
    nw = tn[:, :1] * Tq + tn[:, 1:2] * Bq + tn[:, 2:3] * Nq
    # the scan's base surface normal differs from the FLAME head's where their shapes differ (ears, nostrils): carry
    # the scan's detail RELATIVE to its own surface onto the FLAME surface (rotate Nq -> Ns), i.e. pure detail transfer
    def rot_a_to_b(a, b, x):
        v = np.cross(a, b); c = (a * b).sum(1, keepdims=True); s2 = (v * v).sum(1, keepdims=True)
        k = np.where(s2 > 1e-12, (1 - c) / np.maximum(s2, 1e-12), 0.5)
        return x * c + np.cross(v, x) + v * (v * x).sum(1, keepdims=True) * k
    nw = rot_a_to_b(Nq, Ns, nw)
    nt = np.stack([(nw * Ts).sum(1), (nw * Bs).sum(1), (nw * Ns).sum(1)], 1)
    nt /= np.linalg.norm(nt, axis=1, keepdims=True) + 1e-12
    nt = nt.astype(np.float32); uvs = uvs.astype(np.float32)
    del P, Ns, Ts, Bs, Nq, Tq, Bq, nw, tn, nrm, vns, Tsn, Bsn, fid, bc, fts
    rss("normals")
    w = np.clip((MAX_D - dist) / 0.004, 0, 1)[:, None]
    # outputs
    # Colour = the photo bake's cleaned low frequencies (her tone, smile shading / lash line / brows already handled) +
    # the scan's fine detail only (pores, fine lines). On the ears the FLAME and scan shapes differ, so the scan's ear
    # texture would land on the wrong folds: its detail and normals are damped there.
    import cv2
    old = np.asarray(Image.open(build / "skin.png").convert("RGB").resize((N, N)), np.float32)
    reg = json.loads(asset("heads/neutral_studio_regions.json").read_text())
    vr = np.asarray(reg["vertex_region"])
    if len(V) > len(vr):                                   # real-scan ears (real_ears.py) appended after the studio head
        vr = np.concatenate([vr, np.full(len(V) - len(vr), reg["names"].index("Ear"))])
    ear_f = np.isin(vr[F[t, 0]], [reg["names"].index("Ear")]).astype(np.float32)[:, None]
    scan_rgb = np.zeros((N, N, 3), np.float32); scan_rgb[cov] = sample(alb, uvs)
    m = cov.astype(np.float32)
    sig = 5.0                                              # ~1.3 mm at 2048: below it is the scan's detail
    lowS = cv2.GaussianBlur(scan_rgb * m[..., None], (0, 0), sig) / np.maximum(cv2.GaussianBlur(m, (0, 0), sig), 1e-4)[..., None]
    hi = (scan_rgb - lowS)[cov]
    gain = (1.0 - 0.6 * ear_f) * w
    # Outside the photographed face the photo bake is only a smooth fill (flat, patchy cheek/jaw in side views). The
    # wrapped scan's raw colour cannot replace it (projected brows, shaved-scalp stubble), so there it adds only the
    # scan's mid band (1.3-5 mm: skin mottling, jaw/neck variation) on her tone, limited to cheek / jaw / neck.
    cpath = scan / "photo_coverage.png"
    pc = np.zeros(int(cov.sum()), np.float32)
    if cpath.exists():
        pc = sample(np.asarray(Image.open(cpath).convert("L"), np.float32)[..., None], uvs)[:, 0] / 255.0
    pcm = np.zeros((N, N), np.float32); pcm[cov] = pc
    pcm = cv2.GaussianBlur(pcm, (0, 0), 14.0)
    zid = [reg["names"].index(n) for n in ("Cheek", "Jawline", "Neck")]
    zm = np.zeros((N, N), np.float32); zm[cov] = np.isin(vr[F[t, 0]], zid)
    zm = cv2.GaussianBlur(zm, (0, 0), 20.0)
    beta = (np.clip(1.0 - pcm[cov] / 0.6, 0, 1) * zm[cov] * w[:, 0])[:, None]
    lowW = cv2.GaussianBlur(scan_rgb * m[..., None], (0, 0), 20.0) / np.maximum(cv2.GaussianBlur(m, (0, 0), 20.0), 1e-4)[..., None]
    rss("mid")
    mid = (lowS - lowW)[cov]
    # De-grey: side-view projections leave desaturated / bluish broad blotches on the cheek and jaw (stubble-like grey in
    # profile). Pull the broad chroma (Lab a,b at ~10 px) up to her median skin chroma where it falls short; fine
    # detail and luminance are untouched. Lips, lids, brows and ears are left alone.
    lab = cv2.cvtColor(np.clip(old, 0, 255).astype(np.uint8), cv2.COLOR_RGB2LAB).astype(np.float32)
    labL = cv2.GaussianBlur(lab, (0, 0), 10.0)
    gid = [reg["names"].index(n) for n in ("Cheek", "Jawline", "Neck", "Temple", "Chin", "Forehead", "Skull", "Other")]
    gm = np.zeros((N, N), np.float32); gm[cov] = np.isin(vr[F[t, 0]], gid)
    gm = cv2.GaussianBlur(gm, (0, 0), 12.0)
    ck = np.zeros((N, N), bool); ck[cov] = np.isin(vr[F[t, 0]], [reg["names"].index("Cheek")])
    ref = np.median(labL[ck & (pcm > 0.8)][:, 1:], 0)     # her well-observed cheek chroma
    short = np.clip(ref[None, None, :] - labL[..., 1:], 0, None) * gm[..., None]
    lab[..., 1:] += short
    old = cv2.cvtColor(np.clip(lab, 0, 255).astype(np.uint8), cv2.COLOR_LAB2RGB).astype(np.float32)
    rss("degrey")
    print("de-grey ref chroma", ref.round(1), "max lift", short.max(axis=(0, 1)).round(1), flush=True)
    # Underside of the nose (sill, columella base, alar rims): never seen by the cameras, the fill is pale and the scan's
    # own nostrils land there as stretched streaks. Tint it as a slightly darker, redder version of her nose-tip skin
    # and damp the scan detail.
    sid = [reg["names"].index(n) for n in ("Nostril sill", "Nose wing", "Nose tip")]
    sm = np.zeros((N, N), np.float32); sm[cov] = np.isin(vr[F[t, 0]], sid)
    sm = cv2.GaussianBlur(sm, (0, 0), 6.0) * np.clip(1.0 - pcm / 0.9, 0, 1)
    # the skin rolling into the nostril (shared with the vestibule) faces upward on the averaged normals and reads as a
    # pale ring in front views: darken a few mm of skin next to the vestibule edge, as on a real nostril rim
    vv = np.unique(F[M == "Material_NasalVestibule"])
    sk_f = np.flatnonzero((M == "Material_Skin") & np.isin(F, vv).any(1) & (FT >= 0).all(1))
    em = np.zeros((N, N), np.uint8)
    for fi in sk_f:
        cv2.fillConvexPoly(em, np.round(np.stack([VT[FT[fi], 0] * (N - 1), (1 - VT[FT[fi], 1]) * (N - 1)], 1)).astype(np.int32), 1)
    rim = (cv2.GaussianBlur(em.astype(np.float32), (0, 0), 5.0) * 1.6).clip(0, 1)
    sm = np.maximum(sm, rim)
    print("nostril-rim skin faces", len(sk_f), flush=True)
    tip = np.zeros((N, N), bool); tip[cov] = np.isin(vr[F[t, 0]], [reg["names"].index("Nose tip")])
    tsel = tip & (pcm > 0.5)
    if tsel.sum() < 200:
        tsel = ck & (pcm > 0.8)                            # fall back to her cheek skin
    tip_tone = np.median(old[tsel], 0) * np.array([0.86, 0.80, 0.80]) if tsel.sum() > 200 else None
    rss("tone")
    print("nose underside tone", None if tip_tone is None else tip_tone.round(1), "tip texels", int((tip & (pcm > 0.5)).sum()), flush=True)
    if tip_tone is not None:
        lowO = cv2.GaussianBlur(old, (0, 0), 4.0)
        rss("lowO")
        old = old + (tip_tone[None, None, :] - lowO) * sm[..., None] * 0.85
        old = old * (1.0 - 0.38 * rim[..., None] * np.array([1.0, 1.12, 1.12]))   # rim into the nostril: darker, redder
    gain = gain * (1.0 - 0.75 * sm[cov][:, None])
    # Cavity occlusion: deep pockets (nostril floor, ear folds, eye / mouth corners) are lit like open skin without it
    # and read pale (the nostril floor in front views). Per vertex, the mean elevation of the surrounding surface
    # (5 mm) above the tangent plane; only clearly concave pockets are darkened, gently, so the app's own AO stays
    # the main term.
    from scipy.spatial import cKDTree
    used = np.unique(F[(M == "Material_Skin") | (M == "Material_NasalVestibule")])
    kd = cKDTree(V[used]); cav = np.zeros(len(V), np.float32)
    for i0 in range(0, len(used), 4000):
        vi = used[i0:i0 + 4000]
        for j, nb in enumerate(kd.query_ball_point(V[vi], 0.005)):
            d = V[used[nb]] - V[vi[j]]; r = np.linalg.norm(d, axis=1); ok = r > 1e-5
            if ok.sum() > 3:
                cav[vi[j]] = np.clip((d[ok] @ vn[vi[j]]) / r[ok], 0, 1).mean()
    # smoothed in UV (per-vertex values on the coarse FLAME mesh dot the alar crease) and limited to the nostrils:
    # elsewhere (real-ear folds, eye corners) the per-vertex estimate is too coarse and the app's AO covers it
    cavm = np.zeros((N, N), np.float32); cavm[cov] = (bw * cav[F[t]]).sum(1)
    cavm = cv2.GaussianBlur(cavm, (0, 0), 6.0)
    nose_m = np.zeros((N, N), np.float32); nose_m[cov] = np.isin(vr[F[t, 0]], sid)
    nose_m = np.maximum(cv2.GaussianBlur(nose_m, (0, 0), 4.0), rim)
    occ = (np.clip((cavm[cov] - 0.12) / 0.25, 0, 1) * nose_m[cov])[:, None]
    print("cavity texels darkened", int((occ > 0.05).sum()), flush=True)
    old[cov] = old[cov] * (1.0 - 0.45 * occ * np.array([1.0, 1.08, 1.1]))
    col = old.copy(); col[cov] = old[cov] + hi * gain + mid * beta * 0.8
    rss("colour")
    nmap = np.zeros((N, N, 3), np.float32); nmap[..., 2] = 1.0
    wn = w * (1.0 - 0.65 * ear_f)
    nmap[cov] = nt * wn + np.array([0, 0, 1.0]) * (1 - wn)
    rmap = np.full((N, N), 0.55 * 255, np.float32); rmap[cov] = sample(rough, uvs) * w[:, 0] + rmap[cov] * (1 - w[:, 0])
    smap = np.full((N, N), 0.35 * 255, np.float32); smap[cov] = sample(spec, uvs) * w[:, 0] + smap[cov] * (1 - w[:, 0])
    # dilate the baked texels a few pixels into the gutters (no seams at mip levels)
    filled = cov.astype(np.uint8)
    for _ in range(8):
        grown = cv2.dilate(filled, np.ones((3, 3), np.uint8))
        ring = (grown == 1) & (filled == 0)
        for arr in (col, nmap):
            blur = cv2.blur(arr * filled[..., None], (3, 3)) / np.maximum(cv2.blur(filled.astype(np.float32), (3, 3)), 1e-6)[..., None]
            arr[ring] = blur[ring]
        filled = grown
    Image.fromarray(np.clip(col, 0, 255).astype(np.uint8)).save(out / "skin.png")
    Image.fromarray(np.clip((nmap * 0.5 + 0.5) * 255, 0, 255).astype(np.uint8)).save(out / "skin_normal.png")
    Image.fromarray(np.clip(rmap, 0, 255).astype(np.uint8)).save(out / "skin_rough.png")
    Image.fromarray(np.clip(smap, 0, 255).astype(np.uint8)).save(out / "skin_spec.png")
    mtl = (out / "head.mtl").read_text()
    lines, cur = [], None
    for ln in mtl.splitlines():
        lines.append(ln)
        if ln.startswith("newmtl"):
            cur = ln.split()[1]
            if cur == "Material_Skin":
                lines += ["map_Bump skin_normal.png", "map_Pr skin_rough.png", "map_Ks skin_spec.png"]
    (out / "head.mtl").write_text("\n".join(lines) + "\n")
    meta_p = out / "character_meta.json"
    if meta_p.exists():
        meta = json.loads(meta_p.read_text())
        for k, fn in (("head_obj", "head.obj"), ("rig_json", "rig.json"), ("skin_png", "skin.png"), ("eye_png", "eye.png")):
            if meta.get(k):
                meta[k] = str(out / fn)
        meta_p.write_text(json.dumps(meta, indent=2))
    rep = {"texels": int(cov.sum()), "scan_reached_fraction": float((w[:, 0] > 0.5).mean()),
           "distance_mm_p50_p90": np.percentile(dist * 1000, [50, 90]).round(2).tolist()}
    (out / "scan_bake_report.json").write_text(json.dumps(rep, indent=1))
    print(json.dumps(rep))


if __name__ == "__main__":
    main()
