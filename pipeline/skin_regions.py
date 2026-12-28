"""Skin is not the same all over a face: open round pores on the nose, drawn-out ones on the cheeks, fine lines across the
forehead, crepe and small veins on the lids, orange peel on the chin, little at all on the temples. One pattern repeated over
the whole head reads as rubber.

  zones()   soft masks of those areas in the shared UV layout; they add up to 1
  relief()  height in millimetres: each area's own structure, as strong as this person's photographs show it there, and the
            photograph's own fine structure where it saw the skin sharply ("dark is deep")
  tint()    pigment of the areas (log colour): the red middle of the face, golden forehead, thin violet lids with their veins
  encode()  normal map for the renderer. Alpha says how much of the renderer's finest tiled pores an area keeps, times KEEP;
            a map without alpha (1) leaves the renderer's own pattern on

After "Measurement-Based Synthesis of Facial Microgeometry" (Graham et al. 2013) and "A Statistical Model for Synthesis of
Detailed Facial Geometry" (Golovinskiy et al. 2006): the statistics are matched per region; the patterns here are our own."""
import cv2
import numpy as np

from photo_beard import MOUTH, blur
from skin_clean import believable

CENTRE = 0.4985
EYES = ((0.392, 0.402), (0.606, 0.402))
KEEP = 0.9                       # alpha of full strength; above 0.95 the shader takes the map for one without areas
MM = 0.18                        # a texel of the full size on the face
#          tiled pores kept, relief strength
AREAS = {"front": (0.85, 2.3), "temple": (0.75, 1.7), "lid": (0.40, 1.9), "nose": (0.60, 2.1), "cheek": (0.80, 2.8), "side": (0.80, 2.0),
         "chin": (0.80, 2.6), "lip": (0.70, 1.9), "neck": (0.75, 1.8)}


def smooth(a, b, x):
    t = np.clip((x - a) / (b - a), 0, 1)
    return t * t * (3 - 2 * t)


def grid(size):
    y, x = (np.mgrid[0:size, 0:size].astype(np.float32) + 0.5) / size
    return x, y


def bump(d, y, cx, cy, rx, ry, soft=0.4):
    return 1 - smooth(1 - soft, 1 + soft, np.sqrt(((d - cx) / rx) ** 2 + ((y - cy) / ry) ** 2))


def eye_distance(x, y):
    """1 on an ellipse a good centimetre outside the lashes, 0 in the middle of the eye"""
    e = [np.sqrt(((x - cx) / 0.098) ** 2 + ((y - cy + 0.002) / np.where(y < cy, 0.092, 0.080)) ** 2) for cx, cy in EYES]
    return np.minimum(*e)


def zones(size):
    x, y = grid(size)
    d = np.abs(x - CENTRE)
    z = {"lid": 1 - smooth(0.72, 1.08, eye_distance(x, y)),
         "nose": np.maximum(bump(d, y, 0, 0.470, 0.062, 0.060), 0.7 * bump(d, y, 0, 0.400, 0.034, 0.080)),
         "lip": bump(d, y, 0, MOUTH[1], 0.100, 0.082, 0.25),
         "chin": bump(d, y, 0, 0.705, 0.095, 0.050),
         "cheek": bump(d, y, 0.140, 0.520, 0.090, 0.085, 0.5),
         "front": bump(d, y, 0, 0.215, 0.200, 0.095, 0.35),
         "neck": smooth(0.775, 0.815, y),
         "temple": bump(d, y, 0.245, 0.340, 0.070, 0.100, 0.5)}
    left = np.ones((size, size), np.float32)
    for k in ("lid", "nose", "lip", "chin", "cheek", "front", "neck", "temple"):          # the first ones have the say
        z[k] = (z[k] * left).astype(np.float32)
        left = left - z[k]
    z["side"] = left
    return z


def noise(size, cell_x, cell_y, seed):
    """value noise with cells of cell_x by cell_y texels, spread 1"""
    rng = np.random.default_rng(seed)
    n = (max(4, int(size / cell_y)), max(4, int(size / cell_x)))
    a = cv2.resize(rng.standard_normal(n).astype(np.float32), (size, size), interpolation=cv2.INTER_CUBIC)
    return a / a.std()


def pits(size, pitch, width, seed, long=1.0, deg=0.0, share=1.0):
    """round (or drawn out) pits on a shaken lattice, 0..1; sizes in texels. No two alike, some places empty"""
    rng = np.random.default_rng(seed)
    n = int(size / pitch)
    jx, jy = np.meshgrid(np.arange(n), np.arange(n))
    a = np.zeros((size, size), np.float32)
    px = np.clip(((jx + rng.uniform(-0.1, 1.1, jx.shape)) * pitch).astype(int), 0, size - 1)
    py = np.clip(((jy + rng.uniform(-0.1, 1.1, jx.shape)) * pitch).astype(int), 0, size - 1)
    a[py, px] = rng.uniform(0.15, 1.0, jx.shape) ** 1.6 * (rng.random(jx.shape) < share)
    r = int(np.ceil(3 * width * long)) + 1
    v, u = np.mgrid[-r:r + 1, -r:r + 1].astype(np.float32)
    t = np.deg2rad(deg)
    u, v = u * np.cos(t) + v * np.sin(t), v * np.cos(t) - u * np.sin(t)
    k = np.exp(-0.5 * ((u / width) ** 2 + (v / (width * long)) ** 2))
    return np.minimum(cv2.filter2D(a, -1, k.astype(np.float32), borderType=cv2.BORDER_REFLECT_101), 1.2)


def lines(size, pitch, run, seed, sharp=1.3):
    """irregular thin grooves across the picture, 0..1: pitch texels apart, each followed for about run texels"""
    a = noise(size, run, pitch, seed)
    return np.clip(1 - np.abs(a) * sharp * 2, 0, 1)


def crepe(size, seed):
    """the lids: fine grooves that follow the edge of the lid and shorter ones across them, 0..1"""
    x, y = grid(size)
    left = x < CENTRE
    cx = np.where(left, EYES[0][0], EYES[1][0])
    u, v = (x - cx) * np.where(left, 1, -1) / 0.098, (y - EYES[0][1] + 0.002) / 0.086
    r, a = np.hypot(u, v), np.arctan2(v, u) / (2 * np.pi) + 0.5
    mm = 0.098 * size * MM                                            # of one unit of r
    along = noise(1024, 60, 1024 / (1.7 * mm / 0.85), seed)           # rows: distance from the eye, 0.85 mm apart
    across = noise(1024, 1024 / 210, 90, seed + 1)
    at = lambda f: cv2.remap(f, (a * 1023).astype(np.float32), (np.clip(r / 1.7, 0, 1) * 1023).astype(np.float32), cv2.INTER_LINEAR)    # noqa: E731
    return np.clip(1 - np.abs(at(along)) * 2.4, 0, 1) + 0.45 * np.clip(1 - np.abs(at(across)) * 2.2, 0, 1)


def strengths(lum_log, ok, z):
    """how rough each area of this person is, against the rest of the face: from the photographs, 0.7 .. 1.45. Areas no photo
    shows keep 1. Relative, because a soft photo is soft everywhere"""
    q = np.abs(blur(lum_log, 1.2) - blur(lum_log, 4.0))
    s = {}
    for k, w in z.items():
        m = (w > 0.6) & (ok > 0.5)
        if m.sum() > 1500:
            s[k] = float(np.median(q[m]))
    if len(s) < 3:
        return dict.fromkeys(z, 1.0)
    mid = max(float(np.median(list(s.values()))), 1e-4)
    return {k: float(np.clip((s[k] / mid) ** 0.6, 0.7, 1.45)) if k in s else 1.0 for k in z}


def seen_structure(lum_log, ok):
    """height (mm) of what the photograph shows between a pore and a wrinkle on bare skin; working size"""
    w = lambda s: np.maximum(blur(ok, s), 1e-2)    # noqa: E731
    b = blur(lum_log * ok, 0.7) / w(0.7) - blur(lum_log * ok, 4.0) / w(4.0)
    b = b * believable(b, ok, most=1.2)
    inner = blur(cv2.erode(ok, np.ones((9, 9), np.uint8)), 3.0)
    return (0.10 * np.tanh(b / 0.055) * inner).astype(np.float32)


def relief(size, z, strong, lay=None, seen=None, seed=3):
    """height in mm (negative: deeper) and the pits alone (0..1); z: zones of any size; lay: Surface.lay or None"""
    lay = lay or (lambda f, signed=True: f)
    up = lambda q: cv2.resize(q, (size, size), interpolation=cv2.INTER_LINEAR)    # noqa: E731
    k = 0.18 / MM
    h, pit = np.zeros((size, size), np.float32), np.zeros((size, size), np.float32)

    def add(area, field, mm, hole=0.0):
        nonlocal h, pit
        w = up(z[area]) * (AREAS[area][1] * strong[area])
        h -= mm * w * field
        if hole:
            pit += hole * w / AREAS[area][1] * field
    small = lay(pits(size, 5.2 * k, 0.95 * k, seed), False)
    add("nose", lay(pits(size, 5.6 * k, 1.35 * k, seed + 1), False), 0.075, 1.0)
    add("nose", small, 0.020, 0.3)
    add("cheek", lay(pits(size, 6.6 * k, 1.05 * k, seed + 2, 1.7, 25), False), 0.055, 0.7)
    add("cheek", lay(noise(size, 13 * k, 16 * k, seed + 3)), 0.012)
    add("chin", lay(pits(size, 7.2 * k, 1.5 * k, seed + 4), False), 0.060, 0.6)
    add("chin", lay(noise(size, 10 * k, 10 * k, seed + 5)), 0.016)
    add("front", small, 0.032, 0.5)
    add("front", lay(lines(size, 8.5 * k, 85 * k, seed + 6), False), 0.026)
    add("side", lay(pits(size, 8.0 * k, 0.95 * k, seed + 7, 1.3, -30, 0.7), False), 0.030, 0.4)
    add("side", lay(noise(size, 20 * k, 15 * k, seed + 8)), 0.010)
    add("temple", small, 0.018, 0.25)
    add("temple", lay(lines(size, 7 * k, 26 * k, seed + 9), False), 0.012)
    add("lip", lay(lines(size, 7 * k, 30 * k, seed + 10).T.copy(), False), 0.014)
    add("lip", small, 0.022, 0.35)
    add("neck", lay(lines(size, 9 * k, 50 * k, seed + 11), False), 0.022)
    add("neck", lay(lines(size, 9 * k, 40 * k, seed + 12).T.copy(), False), 0.014)
    add("lid", crepe(size, seed + 13), 0.034)
    if seen is not None:
        h += up(seen)
    return h, np.clip(pit, 0, 1.3)


def tint(size, z, seed=9, lay=None, share=1.0):
    """log colour of the areas; share: 0.5 where a photograph already gives some of it"""
    x, y = grid(size)
    d = np.abs(x - CENTRE)
    lay = lay or (lambda f, signed=True: f)
    e = eye_distance(x, y)
    lid = 1 - smooth(0.55, 1.10, e)
    under = lid * smooth(0.0, 0.030, y - EYES[0][1])
    blood = share * (0.060 * bump(d, y, 0.140, 0.500, 0.085, 0.070, 0.9) + 0.085 * bump(d, y, 0, 0.480, 0.055, 0.042, 0.8) + 0.035 * bump(d, y, 0, 0.700, 0.070, 0.040, 0.9))
    gold = share * (0.035 * bump(d, y, 0, 0.215, 0.200, 0.090, 0.7) + 0.020 * bump(d, y, 0, 0.660, 0.140, 0.120, 0.9))
    # lids: thin skin over muscle and veins, darker toward the nose and the fold, uneven in small patches
    blood = blood + lid * (0.060 + 0.030 * lay(noise(size, 26, 20, seed)) + 0.018 * lay(noise(size, 9, 8, seed + 1)))
    brown = lid * (0.055 + 0.020 * lay(noise(size, 34, 24, seed + 2)) + 0.014 * lay(noise(size, 6, 6, seed + 3))) + 0.045 * under * bump(d, y, 0.075, 0.440, 0.040, 0.035, 0.9)
    vein = np.clip(1 - np.abs(noise(size, 62, 34, seed + 4)) * 9, 0, 1) * np.clip(0.5 + noise(size, 90, 90, seed + 5), 0, 1)
    violet = 0.030 * under + 0.045 * lid * blur(vein.astype(np.float32), 1.6)
    out = np.empty((size, size, 3), np.float32)
    for c in range(3):
        out[..., c] = blood * (0.10, -1.0, -0.72)[c] + brown * (-0.55, -1.0, -1.45)[c] + gold * (0.10, -0.12, -0.75)[c] + violet * (-1.7, -1.1, -0.2)[c]
    return out


def encode(normal, z):
    """rgba bytes: tangent normal and the share of the tiled pores"""
    n = normal.shape[0]
    a = sum(w * AREAS[k][0] for k, w in z.items())
    a = cv2.resize(a.astype(np.float32), (n, n), interpolation=cv2.INTER_LINEAR) * KEEP
    return np.rint(np.dstack([normal * 0.5 + 0.5, a]) * 255).clip(0, 255).astype(np.uint8)
