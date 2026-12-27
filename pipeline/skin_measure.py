"""What the generated skin (skin_generate.py) learns from the photographs besides the person's tone and marks.

  regional()  the slow colour changes of the face: dark round the eyes, golden forehead, ruddy cheeks. The light of the photo
              is estimated from the shape of the head (nine spherical harmonics on its normals) and divided out; what is left
              is low-passed so far that no hair, edge or feature of the picture survives, and continued under beard and brows
  folds()     creases and bags: lines and valleys darker than the skin on both sides ("dark is deep"). They become relief (a
              tangent normal map) that the renderer lights itself, not paint

Both are estimates from pictures: a cast shadow that no smooth light explains stays partly in the colour, so it is limited."""
import cv2
import numpy as np

from photo_beard import LUM, blur, membrane

LOW = 9.0                      # texels of the 1024 atlas; ~3 mm
CENTRE = 0.4985                # the middle of the face in the atlas (skin_generate.CENTRE)
ASYMMETRY = 0.2                # share of the left-right difference that is taken as skin, not light
MOUTH_SHADE = 0.07
SOCKET = 0.15                                        # log units: darker skin there; the rest of the shade is the hollow's shadow


def read_skin(obj):
    """(v, vt, faces, uv faces) of the skin material"""
    v, vt, fv, ft, skin = [], [], [], [], True
    for ln in open(obj):
        if ln.startswith("v "):
            v.append(ln.split()[1:4])
        elif ln.startswith("vt "):
            vt.append(ln.split()[1:3])
        elif ln.startswith("usemtl"):
            skin = "Skin" in ln
        elif skin and ln.startswith("f "):
            q = [p.split("/") for p in ln.split()[1:4]]
            if all(len(p) > 1 and p[1] for p in q):
                fv.append([int(p[0]) - 1 for p in q]); ft.append([int(p[1]) - 1 for p in q])
    return np.asarray(v, np.float32), np.asarray(vt, np.float32), np.asarray(fv), np.asarray(ft)


def uv_normals(mesh, size):
    """unit normals of the head in the UV layout (size x size x 3, zero outside); y up, z forward"""
    v, vt, fv, ft = mesh
    fn = np.cross(v[fv[:, 1]] - v[fv[:, 0]], v[fv[:, 2]] - v[fv[:, 0]])
    n = np.zeros_like(v)
    for k in range(3):
        np.add.at(n, fv[:, k], fn)
    n /= np.maximum(np.linalg.norm(n, axis=1, keepdims=True), 1e-12)
    px = np.stack([vt[:, 0] * size, (1 - vt[:, 1]) * size], 1)
    out = np.zeros((size, size, 3), np.float32)
    flat = n[fv].mean(1)
    for t, c in zip(np.round(px[ft]).astype(np.int32), flat):
        cv2.fillConvexPoly(out, t, c.tolist())
    out = np.stack([blur(out[..., k], 2.0) for k in range(3)], -1)
    return out / np.maximum(np.linalg.norm(out, axis=-1, keepdims=True), 1e-6) * (np.abs(out).sum(-1, keepdims=True) > 1e-3)


def harmonics(n):
    x, y, z = n[..., 0], n[..., 1], n[..., 2]
    return np.stack([np.ones_like(x), y, z, x, x * y, y * z, 3 * z * z - 1, x * z, x * x - y * y], -1)


def shading(lum, normals, ok):
    """the smooth light on the head: luminance of a plain head of this shape in the photo's light"""
    idx = np.flatnonzero((ok > 0.5) & (normals[..., 2] > 0.15))
    if idx.size < 2000:
        return np.full_like(lum, float(np.median(lum[ok > 0.5])) if (ok > 0.5).any() else 0.3)
    idx = idx[:: max(1, idx.size // 40000)]
    a, b = harmonics(normals.reshape(-1, 3)[idx]).astype(np.float64), lum.ravel()[idx].astype(np.float64)
    w = np.ones(len(b))
    for _ in range(8):                      # robust: shadows, glare and pigment are not the light
        aw = a * w[:, None]
        c = np.linalg.solve(aw.T @ a + 1e-3 * len(b) * np.diag([0] + [1] * 8), aw.T @ b)
        r = b - a @ c
        s = 1.48 * np.median(np.abs(r)) + 1e-6
        w = 1 / (1 + (r / (1.5 * s)) ** 2)
    s = (harmonics(normals) @ c).astype(np.float32)
    m = float(np.median(a @ c))
    return np.clip(s, 0.45 * m, 1.6 * m)


def mirror(q):
    """the other side of the face, at this side's texels"""
    n = q.shape[1]
    m = np.float32([[-1, 0, 2 * CENTRE * n - 1], [0, 1, 0]])
    return cv2.warpAffine(q, m, (n, q.shape[0]), flags=cv2.INTER_LINEAR)


def regional(lin, normals, ok, tone, strength=0.95):
    """log colour offset from the person's tone, low-passed; ok: plain skin that a photo saw, up to the lid edge"""
    lum = lin @ LUM
    sh = shading(lum, normals, ok)
    rel = np.log(np.maximum(lum, 2e-3) / np.maximum(sh, 1e-3))
    use = ok * (rel < 0.28)                                      # glare says nothing about the skin
    w = blur(use.astype(np.float32), LOW)
    mean = lambda q: blur(q * use, LOW) / np.maximum(w, 1e-3)    # noqa: E731
    g = np.log(np.maximum(lin, 2e-3))
    q = np.stack([mean(rel), mean(g[..., 0] - g[..., 1]), mean(g[..., 2] - g[..., 1])], -1).astype(np.float32)
    # light that differs between the two sides (sun here, sky there) is as slow as the skin's own colour and stays in the
    # shading's remainder; faces are nearly mirror images, so what the sides do not share is mostly that light
    qm, wm = mirror(q * w[..., None]), mirror(w)
    both = (q * w[..., None] + qm) / np.maximum(w + wm, 1e-3)[..., None]
    q = both + ASYMMETRY * np.where((np.minimum(w, wm) > 0.25)[..., None], q - both, 0)
    w = np.maximum(w, wm)
    known = (w > 0.25).astype(np.float32)
    q = q * known[..., None] + membrane(q, known) * (1 - known[..., None])
    face = known > 0
    q -= np.median(q[face], 0) if face.any() else 0
    # in the eye socket more than a little darkness is its shadow, which the renderer casts itself
    yy, xx = (np.mgrid[0:len(q), 0:q.shape[1]].astype(np.float32) + 0.5) / len(q)
    socket = np.clip(1.6 - 0.8 * (((np.abs(xx - CENTRE) - 0.115) / 0.125) ** 2 + ((yy - 0.400) / 0.095) ** 2), 0, 1)
    # and so is the shade of the smile lines and below the lip
    mouth = np.clip(2.2 - 1.4 * (((xx - CENTRE) / 0.150) ** 2 + ((yy - 0.580) / 0.105) ** 2), 0, 1)
    deep = 0.80 - (0.80 - SOCKET) * socket
    deep -= (deep - MOUTH_SHADE) * mouth
    dy = np.where(q[..., 0] < 0, deep * np.tanh(q[..., 0] / deep), 0.10 * np.tanh(q[..., 0] / 0.10))
    # more than this is coloured light, not skin; skin hardly ever turns greener than its own tone, shadows in a garden do
    rg, bg = np.maximum(0.10 * np.tanh(q[..., 1] / 0.10), -0.035), 0.11 * np.tanh(q[..., 2] / 0.11)
    off = np.stack([dy + rg, dy, dy + bg], -1)
    off -= ((rg * LUM[0] * tone[0] + bg * LUM[2] * tone[2]) / float(tone @ LUM))[..., None]          # hue moves, brightness is dy's
    reach = blur(cv2.dilate(known, np.ones((41, 41), np.uint8)), 22.0)      # ends softly where no photo tells anything
    return (strength * off * reach[..., None]).astype(np.float32)


def lined(size):
    """1 where skin folds in most faces (around the eyes, beside the nose and mouth), 0 on forehead, cheeks and nose"""
    y, x = (np.mgrid[0:size, 0:size].astype(np.float32) + 0.5) / size
    d = np.abs(x - CENTRE)
    eyes = ((d - 0.107) / 0.105) ** 2 + ((y - 0.402) / 0.085) ** 2
    mouth = ((d - 0.095) / 0.045) ** 2 + ((y - 0.545) / 0.095) ** 2
    return np.clip(2.2 - 1.6 * np.minimum(eyes, mouth), 0, 1)


def folds(lin, ok):
    """depth of creases and bags in log units (0 skin level, negative deeper), only where the skin is bare"""
    g = np.log(np.maximum(lin @ LUM, 2e-3)).astype(np.float32)
    w = lambda s: np.maximum(blur(ok, s), 1e-3)                  # noqa: E731
    f = lambda s: blur(g * ok, s) / w(s)                         # noqa: E731   normalised: covered skin does not leak in
    fine, broad = f(1.4) - f(4.5), f(3.5) - f(13.0)
    # a crease is a line: keep the fine band only where its gradients agree on one direction
    gx, gy = cv2.Sobel(fine, cv2.CV_32F, 1, 0), cv2.Sobel(fine, cv2.CV_32F, 0, 1)
    a, b, c = blur(gx * gx, 4.0), blur(gy * gy, 4.0), blur(gx * gy, 4.0)
    line = np.hypot(a - b, 2 * c) / np.maximum(a + b, 1e-7)
    h = np.clip(fine, -0.20, 0.06) * np.clip(line * 1.8 - 0.55, 0, 1) + 0.8 * np.clip(broad, -0.22, 0.10)
    # the unevenness of plain skin is the pore map's part; away from the usual folds only a deep line is one, the rest is
    # noise and seams of the photos, which show as scratches in the shine
    h = np.sign(h) * np.maximum(np.abs(h) - (0.016 + 0.060 * (1 - lined(len(h)))), 0)
    inner = cv2.erode(ok, np.ones((13, 13), np.uint8))
    return blur(h * blur(inner, 4.0), 1.2).astype(np.float32)


def relief_normal(h, texel_mm, depth_mm):
    """tangent normals (x right, y up in the image) of the fold depth; depth_mm: millimetres per log unit"""
    z = h.astype(np.float32) * depth_mm
    n = np.stack([-np.gradient(z, axis=1) / texel_mm[0], np.gradient(z, axis=0) / texel_mm[1], np.ones_like(z)], -1)
    return n / np.linalg.norm(n, axis=-1, keepdims=True)
