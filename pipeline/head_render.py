#!/usr/bin/env python3
"""Phase 20 offline look-dev render of a FaceBuilder head (photo build / scan-baked): skin with its albedo + tangent
normal (map_Bump) + roughness (map_Pr) + specular (map_Ks) maps, eyes with their texture; lashes, scalp cap, hair tie
and the mouth interior hidden. Soft key / fill / rim, wrap-diffuse SSS approximation, GGX-like specular.
Judges the face without the app (no GPU, no waiting on the editor).
usage: head_render.py <head_dir> <out_dir> [res]   -> render_{front,three,left,right,close}.png"""
import math, sys
from pathlib import Path
import numpy as np
from PIL import Image
sys.path.insert(0, str(Path(__file__).resolve().parent))
import gen_param_icons as gi
from real_ears import parse_obj_full
from scan_wrap import vertex_normals
Image.MAX_IMAGE_PIXELS = None
HIDE = {"Material_Eyelash", "Material_ScalpCap", "Material_HairTie", "Material_InnerCheeks", "Material_OralFloor", "Material_Tongue",
        "Material_HardPalate", "Material_SoftPalate", "Material_Gingiva", "Material_TeethEnamel"}


def mtl_maps(path):
    out, cur = {}, None
    for ln in open(path):
        t = ln.split()
        if not t:
            continue
        if t[0] == "newmtl":
            cur = t[1]; out[cur] = {}
        elif cur and t[0] in ("map_Kd", "map_Bump", "map_Pr", "map_Ks"):
            out[cur][t[0]] = (path.parent / t[-1])
    return out


def load(p, mode="RGB"):
    return np.asarray(Image.open(p).convert(mode), np.float32) / 255.0 if p and Path(p).exists() else None


def sample(img, uv):
    h, w = img.shape[:2]
    return img[np.clip(((1 - uv[..., 1]) * (h - 1)).astype(int), 0, h - 1), np.clip((uv[..., 0] * (w - 1)).astype(int), 0, w - 1)]


def main():
    d, out = Path(sys.argv[1]), Path(sys.argv[2]); R = int(sys.argv[3]) if len(sys.argv) > 3 else 900
    out.mkdir(parents=True, exist_ok=True)
    V, VT, F, FT, M, _ = parse_obj_full(d / "head.obj")
    maps = mtl_maps(d / "head.mtl")
    sk = maps.get("Material_Skin", {})
    alb = load(sk.get("map_Kd")); nrm = load(sk.get("map_Bump")); rough = load(sk.get("map_Pr"), "L"); spec = load(sk.get("map_Ks"), "L")
    eye = load(maps.get("Material_EyeLeft", {}).get("map_Kd"))
    if nrm is not None:
        nrm = nrm * 2.0 - 1.0
    keep = ~np.isin(M, list(HIDE))
    vn = vertex_normals(V, F)
    ft = np.clip(FT, 0, None)
    e1, e2 = V[F[:, 1]] - V[F[:, 0]], V[F[:, 2]] - V[F[:, 0]]
    d1, d2 = VT[ft[:, 1]] - VT[ft[:, 0]], VT[ft[:, 2]] - VT[ft[:, 0]]
    det = d1[:, 0] * d2[:, 1] - d2[:, 0] * d1[:, 1]
    rr = 1.0 / np.where(np.abs(det) < 1e-12, 1e-12, det)
    T = (e1 * d2[:, 1:2] - e2 * d1[:, 1:2]) * rr[:, None]; B = (e2 * d1[:, 0:1] - e1 * d2[:, 0:1]) * rr[:, None]
    is_skin = M == "Material_Skin"; is_eye = np.isin(M, ["Material_EyeLeft", "Material_EyeRight"])
    is_vest = M == "Material_NasalVestibule"
    face = np.array([0.0, V[:5023, 1].max() - 0.115, V[:5023, 2].mean() + 0.02])
    for name, yaw, dist, fov in (("front", 0.0, 0.9, 17.0), ("three", 35.0, 0.9, 17.0), ("left", 90.0, 0.9, 17.0), ("right", -90.0, 0.9, 17.0),
                                 ("close", 20.0, 0.9, 6.5)):
        a = math.radians(yaw); eyep = face + np.array([math.sin(a), 0.03, math.cos(a)]) * dist
        tgt = face + (np.array([0.012, 0.012, 0.03]) if name == "close" else 0)
        gi.R = R
        rd = gi.render(V, F, keep, eyep, tgt, fov, vn)
        hit, tid, bary = rd["hit"], rd["tid"], rd["bary"]
        tt = np.clip(tid, 0, None)
        uv = sum(bary[..., k:k + 1] * VT[ft[tt, k]] for k in range(3))
        P = sum(bary[..., k:k + 1] * V[F[tt, k]] for k in range(3))
        Nw = sum(bary[..., k:k + 1] * vn[F[tt, k]] for k in range(3)); Nw /= np.linalg.norm(Nw, axis=-1, keepdims=True) + 1e-12
        skin = hit & is_skin[tt]; eyem = hit & is_eye[tt]
        N = Nw.copy()
        if nrm is not None:
            Tw = T[tt] - (T[tt] * Nw).sum(-1, keepdims=True) * Nw; Tw /= np.linalg.norm(Tw, axis=-1, keepdims=True) + 1e-12
            Bw = np.cross(Nw, Tw) * np.sign((np.cross(Nw, Tw) * B[tt]).sum(-1, keepdims=True))
            tn = sample(nrm, uv)
            Nm = tn[..., 0:1] * Tw + tn[..., 1:2] * Bw + np.maximum(tn[..., 2:3], 0.25) * Nw
            Nm /= np.linalg.norm(Nm, axis=-1, keepdims=True) + 1e-12
            N = np.where(skin[..., None], Nm, N)
        Vd = eyep - P; Vd /= np.linalg.norm(Vd, axis=-1, keepdims=True) + 1e-12
        col = np.full(N.shape, 0.6, np.float32)
        if alb is not None:
            col = np.where(skin[..., None], sample(alb, uv), col)
        if eye is not None:
            col = np.where(eyem[..., None], sample(eye, uv), col)
        col = np.where((hit & is_vest[tt])[..., None], np.array([0.32, 0.17, 0.15], np.float32), col)   # nasal vestibule: dark tissue
        col = col ** 2.2
        ro = np.full(N.shape[:2], 0.5, np.float32); sp = np.full(N.shape[:2], 0.29, np.float32)
        if rough is not None:
            ro = np.where(skin, 0.52 * np.clip(sample(rough, uv) / 0.51, 0.75, 1.25), ro)
            sp = np.where(skin, 0.29 * np.clip(sample(spec, uv) / 0.29, 0.6, 1.6), sp)
        ro = np.where(eyem, 0.12, ro); sp = np.where(eyem, 1.2, sp)
        outc = np.zeros_like(col)
        for L, I in ((np.array([-0.55, 0.55, 0.75]), 1.0), (np.array([0.8, 0.1, 0.45]), 0.32), (np.array([0.1, 0.4, -1.0]), 0.3)):
            L = L / np.linalg.norm(L); ndl = (N * L).sum(-1)
            wrap = np.clip((ndl + 0.3) / 1.3, 0, 1)
            Hh = L + Vd; Hh /= np.linalg.norm(Hh, axis=-1, keepdims=True) + 1e-12
            nh = np.clip((N * Hh).sum(-1), 0, 1); a2 = np.maximum(ro ** 4, 1e-4)
            D = a2 / (math.pi * (nh * nh * (a2 - 1) + 1) ** 2)
            spc = 0.04 * sp / 0.29 * D * np.clip(ndl, 0, 1) * 0.25
            sss = np.stack([wrap ** 0.8, wrap, wrap ** 1.15], -1)          # redder light bleeding at the terminator
            outc += I * (col * (0.75 * sss + 0.25 * np.clip(ndl, 0, 1)[..., None]) + spc[..., None])
        outc += col * 0.10
        img = np.where(hit[..., None], np.clip(outc, 0, 1) ** (1 / 2.2), 0.93)
        Image.fromarray((img * 255).astype(np.uint8)).save(out / f"render_{name}.png")
        print("rendered", name, flush=True)


if __name__ == "__main__":
    main()
