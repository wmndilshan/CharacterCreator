"""The person's own skin, cleaned: what the projected photographs show of the skin, without hair, lashes, glare and room light.

A generated skin has the right statistics but nobody's face: the crease of the lid, the outline of the lips, the shade beside
the nose and the uneven colour of the cheeks are what one recognises. The raw projection has all of that, and also painted
brows, smeared lashes, stubble, loose hairs, highlights and one bright side. So, in log colour:
  mask      brows, beard, the mouth opening, loose hairs near the hairline and what no photo saw are left out
  fill      those places continue the skin around them (a membrane)
  lids      lashes on the lids are pressed down to the depth of a crease
  light     glare is compressed; slow differences between the two sides are mostly light and are evened out
  finish    pores and grain finer than a photo shows come from the generated skin, which also covers what no photo saw, moved
            to the photo's colour where they meet
Used by skin_generate.build() (CC_SKIN_SOURCE=clean, the default)."""
import cv2
import numpy as np

from photo_beard import LUM, MOUTH, W, blur, membrane, opening
from skin_measure import CENTRE, mirror

SIDES = 0.35              # share of the slow left-right difference that is kept
GLARE = 0.08              # log units a highlight may stay above the skin around it
DEEP = 0.42               # and a shadow below it
LASH = 0.05               # the same for the fine lines on the lids, which are lashes and creases
HUE, HUE_FINE = 0.085, 0.10       # log units the colour of bare skin may differ from the person's tone: more is coloured light
BROW_TINT = 0.45          # share of the brow's darkness left on the skin: the roots and the finest hairs
MID, MID_MAX = 1.6, 0.16      # the unevenness between pores and shades, which the projection and the clean-up soften; the light
                              # side of it gets a fifth: that is where glare would grow back
FINE = 2.6                # texels of the full size: below that the generated grain is laid over the photo
EYES = ((0.392, 0.402), (0.606, 0.402))


def smooth(a, b, x):
    t = np.clip((x - a) / (b - a), 0, 1)
    return t * t * (3 - 2 * t)


def press(x, up, down):
    """x where it is small, never above up or below -down"""
    return np.where(x > 0, up * np.tanh(x / up), down * np.tanh(x / down))


def human(h, slack=0.03):
    """a colour difference (log, h x w x 3, without brightness) without what no skin does: less red or more blue than the
    person's own tone. That is the lamp mirrored in the skin, or the sky"""
    rg, bg = h[..., 0] - h[..., 1], h[..., 2] - h[..., 1]
    rg = np.where(rg < 0, -slack * np.tanh(-rg / slack), rg)
    bg = np.where(bg > 0, 1.5 * slack * np.tanh(bg / (1.5 * slack)), bg)
    g = -(LUM[0] * rg + LUM[2] * bg)
    return np.stack([g + rg, g, g + bg], -1).astype(np.float32)


def loose_hairs(lum_log, near):
    """thin straight lines, darker or lighter than both sides, close to where the hair begins (DullRazor: closings along
    several directions). Wrinkles are wider, or not beside the hair"""
    out = np.zeros_like(lum_log, np.uint8)
    q = blur(lum_log, 0.7)
    for sign in (1, -1):
        s = np.clip((q * sign + 5) * 40, 0, 255).astype(np.float32)
        best = None
        for deg in range(0, 180, 30):
            k = np.zeros((21, 21), np.uint8)
            a = np.deg2rad(deg)
            c, d = 10, 10 * np.array([np.cos(a), np.sin(a)])
            cv2.line(k, (int(round(c - d[0])), int(round(c - d[1]))), (int(round(c + d[0])), int(round(c + d[1]))), 1, 1)
            h = cv2.morphologyEx(s, cv2.MORPH_CLOSE, k)
            best = h if best is None else np.maximum(best, h)      # across a hair the closing removes it
        hat = (best - s) / 40
        line = ((hat > 0.07) & (near > 0.5)).astype(np.uint8)
        n, lab, st, _ = cv2.connectedComponentsWithStats(line, connectivity=8)
        for i in range(1, n):
            w, h, area = st[i, 2], st[i, 3], st[i, 4]
            if np.hypot(w, h) > 14 and area < 5.0 * np.hypot(w, h):
                out[lab == i] = 1
    return cv2.dilate(out, np.ones((5, 5), np.uint8)).astype(np.float32)


def fill(q, keep):
    """q (log, h x w x c) with everything outside keep continued from the kept texels, without an edge"""
    q, keep = q.astype(np.float32), np.asarray(keep, np.float32)
    low = membrane(q, keep)
    near = blur(q * keep[..., None], 6.0) / np.maximum(blur(keep, 6.0), 1e-3)[..., None]
    t = smooth(0.15, 0.55, blur(keep, 6.0))[..., None]              # right at the rim the local skin, further in the membrane
    return low * (1 - t) + near * t


def clean(photo, gen, brow, beard, lips, seen, gain, tone):
    """photo: projected atlas, linear, any size; gen: generated skin, linear, full size; masks at W: brow coverage, beard,
    lips, seen; gain: per channel, from the photo's skin colour to the
    person's; tone: that colour, linear; returns linear, the size of gen"""
    size = gen.shape[0]
    y, x = (np.mgrid[0:W, 0:W].astype(np.float32) + 0.5) / W
    # one colour channel at a time wherever the full size is needed: the photo builder has little memory to spare
    fine = lambda c: np.log(np.maximum(cv2.resize(photo[..., c], (size, size), interpolation=cv2.INTER_CUBIC) * np.float32(gain[c]), np.float32(3e-3)))    # noqa: E731
    p = np.dstack([cv2.resize(fine(c), (W, W), interpolation=cv2.INTER_AREA) for c in range(3)])
    d = np.abs(x - CENTRE)
    ring = np.zeros((W, W), np.float32)                             # the lids
    for cx, cy in EYES:
        e = np.sqrt(((x - cx) / 0.100) ** 2 + ((y - cy + 0.004) / np.where(y < cy, 0.106, 0.078)) ** 2)
        ring = np.maximum(ring, 1 - smooth(0.75, 1.0, e))
    mouth = opening(W)
    lip = blur(lips, 2.0)
    brow_w = blur(cv2.dilate((brow > 0.03).astype(np.uint8), cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (15, 15))).astype(np.float32), 3.0)
    unseen = 1 - (seen > 0.5).astype(np.uint8)
    hairline = cv2.distanceTransform(1 - unseen, cv2.DIST_L2, 5) < 75
    side = hairline & ((y < 0.30) | (d > 0.19)) & (ring < 0.1)
    hairs = loose_hairs(p @ LUM, side.astype(np.float32))
    # skin to continue from: seen, no hair, no lips, not the lids
    good = (seen > 0.5) * (brow_w < 0.05) * (beard < 0.02) * (hairs < 0.5) * (cv2.dilate(lips, np.ones((9, 9), np.uint8)) < 0.5) * (1 - mouth)
    plain = (good * (ring < 0.05) * (y < 0.80)).astype(np.float32)
    ref = blur(fill(p, plain), 12.0)                                # the slow colour of the bare skin, under everything else
    t = np.log(np.maximum(np.float32(tone), 3e-3))
    ry = (ref - t) @ LUM
    slow = t + press(ry, 0.10, 0.20)[..., None] + press(ref - t - ry[..., None], HUE, HUE) * (1 - 0.8 * smooth(0.0, 0.18, ry))[..., None]   # light has no pigment
    slow = t + ((slow - t) @ LUM)[..., None] + human(slow - t - ((slow - t) @ LUM)[..., None])
    asis = p
    p, ref = p + (slow - ref), slow
    # where the photo shows hair, its neighbours show skin
    hole = np.clip(np.maximum.reduce([brow_w * (1 - lip), beard * (1 - lip), blur(hairs, 1.5)]), 0, 1)[..., None]
    base = p * (1 - hole) + ref * hole
    tint = np.clip((p - ref) @ LUM, -1.2, 0) * brow_w * (1 - beard)
    base += (BROW_TINT * blur(tint, 2.0))[..., None]
    # light and shade against the slow skin. The hue of a deep shadow is the camera's: it follows the skin
    rel = base - ref
    dy = rel @ LUM
    under = np.clip(1.5 - (((x - CENTRE) / 0.075) ** 2 + ((y - 0.520) / 0.030) ** 2), 0, 1)      # the shadow of the nose
    lipzone = 1 - smooth(0.80, 1.05, np.sqrt(((x - MOUTH[0]) / (MOUTH[2] + 0.034)) ** 2 + ((y - MOUTH[1]) / (MOUTH[3] + 0.030)) ** 2))
    dark = DEEP * (1 - 0.5 * under)
    bare = press(dy, GLARE, dark)
    wide = blur(dy, 10.0)
    lid = press(wide, GLARE, 0.19) + press(dy - wide, 0.04, LASH)    # the hollow of the eye stays, the lines on it fade
    red = press(dy, 0.14, 0.95)                                     # the lips as they are, without gloss and the black of the gap
    dy2 = bare * (1 - ring) + lid * ring
    dy2 = dy2 * (1 - lipzone) + red * lipzone
    hue = rel - dy[..., None]
    calm = press(hue, HUE_FINE, HUE_FINE) * np.clip(1 - np.maximum(-dy - 0.35, 0) / 0.5, 0.15, 1)[..., None]
    calm *= (1 - 0.8 * smooth(0.02, 0.20, dy))[..., None]
    calm = calm * (1 - 0.6 * ring[..., None])                       # smeared lashes have no colour of the skin's;
    calm += (ring * smooth(0.05, 0.35, -wide))[..., None] * np.float32([0.05, -0.015, -0.035])       # thin lids are warm
    black = smooth(0.7, 1.5, -dy)[..., None]                        # nor has the gap between the lips
    wet = press(blur(hue, 3.0), 0.6, 0.6) * (1 - black) + np.float32([0.22, -0.06, -0.05]) * black
    calm = human(calm)
    hue = calm * (1 - lipzone[..., None]) + wet * lipzone[..., None]
    skin = ref + dy2[..., None] + hue
    gs = np.dstack([cv2.resize(np.log(np.maximum(gen[..., c], np.float32(3e-3))), (W, W), interpolation=cv2.INTER_AREA) for c in range(3)])
    # the photographed red never lies exactly on the head's lips: where they are still skin coloured they get the lips' own
    # colour, with the light and dark of the photo
    redder = lambda q: (q[..., 0] - q[..., 1]) - (t[0] - t[1])    # noqa: E731
    model = lipzone * np.clip(redder(gs) / max(float(np.percentile(redder(gs)[(lips > 0) & (mouth < 0.5)], 60)) if ((lips > 0) & (mouth < 0.5)).any() else 1.0, 0.05), 0, 1)
    ring_ = (lipzone > 0.5) & (mouth < 0.5) & (seen > 0.5) & (dy > -0.95)
    creases = np.zeros((W, W), np.float32)
    if ring_.sum() > 200 and ((lips > 0) & (mouth < 0.5)).any():
        r = redder(skin)
        top = ring_ & (r >= np.percentile(r[ring_], 75))
        own = 0.6 * np.median(skin[top], 0) + 0.4 * np.median(gs[(lips > 0) & (mouth < 0.5)], 0)     # the measured or stated lip
        reddest = max(float(np.median(r[top])), 0.05)
        need = (model * np.clip(1 - r / reddest, 0, 1) * (1 - smooth(0.7, 1.2, -dy)))[..., None]
        ly = np.clip((skin - blur(skin, 5.0)) @ LUM, -0.12, 0.08)[..., None]
        skin = skin * (1 - need) + (own + ly) * need
        creases = need[..., 0]
    # spots, open pores and blotches of a few millimetres: as strong as in the photograph again
    band = skin - blur(skin, 10.0)
    band -= blur(band, 16.0)                                       # the bend of a slow shade is no spot
    band = band * 0.25 + (band @ LUM)[..., None] * 0.95             # in brightness more than in redness, which survives better
    calmer = ((1 - ring) * (1 - lipzone) * (1 - hole[..., 0]) * (seen > 0.5))[..., None]
    skin += (press((MID - 1) * band, 0.2 * MID_MAX, MID_MAX)) * blur(calmer[..., 0], 3.0)[..., None]
    # slow light: what the two sides do not share. No photo, no side
    w = (seen > 0.5).astype(np.float32) * (beard < 0.5)
    ws = blur(w, 26.0)
    low = blur(skin * w[..., None], 26.0) / np.maximum(ws, 1e-2)[..., None]
    lm, wm = mirror(low * ws[..., None]), mirror(ws)
    both = (low * ws[..., None] + lm) / np.maximum(ws + wm, 1e-2)[..., None]
    skin += (1 - SIDES) * (both - low) * (np.minimum(ws, wm) > 0.2)[..., None]
    # how far the photo reaches: the face itself. The neck and the ears carry hair shadows and jewellery, the ears' own folds
    # are geometry; both take the colour only
    area = (seen > 0.5).astype(np.float32) * (y < 0.79) * (y > 0.12) * (d < 0.285)
    area = cv2.erode(cv2.morphologyEx(np.maximum(area, mouth), cv2.MORPH_CLOSE, np.ones((9, 9), np.uint8)), np.ones((15, 15), np.uint8))
    reach = np.clip(blur(area, 14.0) * 2 - 1, 0, 1)
    reach = reach * reach * (3 - 2 * reach)
    # the generated skin meets the photo in the photo's colour, and returns to the person's own colour a few centimetres away
    off = blur(fill(skin - gs, (area > 0.5) * (lipzone < 0.05) * (ring < 0.3)), 8.0)
    fade = np.maximum(reach, np.exp(-(cv2.distanceTransform((area < 0.5).astype(np.uint8), cv2.DIST_L2, 5) / 70.0) ** 2))[..., None]
    up = lambda q: cv2.resize(q.astype(np.float32), (size, size), interpolation=cv2.INTER_LINEAR)    # noqa: E731
    # detail between the working size and the atlas: from the photo where it is clean (against the photo itself: against the
    # corrected p the room light came back in)
    sharp = up((1 - hole[..., 0]) * (1 - ring) * reach)
    k, soft = up(reach), 1 - 0.6 * up(lip)
    # filled places need the slower unevenness as well
    patch = np.clip(up(np.maximum(hole[..., 0], np.maximum(creases, 0.6 * model * (1 - mouth)))), 0, 1)
    out = np.empty((size, size, 3), np.float32)
    for c in range(3):
        q = up(skin[..., c]) + np.clip(1.5 * (fine(c) - up(asis[..., c])), -0.14, 0.05) * sharp
        g = np.log(np.maximum(gen[..., c], np.float32(3e-3)))
        low = blur(g, FINE)
        q += (g - low) * soft + patch * (low - blur(g, 28.0))
        out[..., c] = np.exp(np.minimum(q * k + (g + up((off * fade)[..., c])) * (1 - k), 0.0))
    return out
