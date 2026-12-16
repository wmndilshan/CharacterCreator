#!/usr/bin/env python3
"""Appearance reconstruction pieces without the editor:

  * display mapping: the calibrated hue-preserving tone map (cc_lighting.glsl ccToneMap, mirrored here) keeps skin hue
    and chroma, maps greys exactly like the legacy curve, stays monotonic and still runs highlights to white
  * every character / hair shader routes its display mapping through the calibrated function
  * exact sRGB <-> CIELAB round trip (pipeline/appearance_lab.py)
  * photo coverage -> follicle weight (FBBeardRenderer: Beer-Lambert, -ln(1 - c) normalised at c = 0.95)
  * facial-hair layer on the seven local subject photos (skipped, not failed, when the private photos are absent):
    S1 / S6 / S7 detected, S2-S5 not; S6 stays light stubble, S7 a short beard, S1 salt and pepper

-> exit 0 when every check passes. Run: python tests/test_appearance.py
"""
import json, os, re, sys
import numpy as np

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "pipeline"))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import appearance_lab as al   # noqa: E402

checks = []


def check(name, ok, detail=None):
    checks.append({"name": name, "pass": bool(ok), "detail": detail})
    print(("ok   " if ok else "FAIL ") + name + ("" if ok else f"  {json.dumps(detail, default=str)[:300]}"), flush=True)


def aces(x):
    x = np.asarray(x, float)
    return np.clip((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0, 1)


def tm_cal(x):   # mirror of ccToneMap with uToneMap = 1
    x = np.maximum(np.asarray(x, float), 0)
    pc = aces(x)
    m = x.max()
    if m < 1e-6:
        return pc
    tm = float(aces(m))
    hp = x * (tm / m)
    t = np.clip((tm - 0.82) / 0.18, 0, 1); t = t * t * (3 - 2 * t)
    return hp * (1 - t) + pc * t


def lch(lin):
    lab = al.linear_to_lab(np.clip(np.asarray(lin, float), 0, 1).reshape(1, 3))[0]
    return lab[0], np.hypot(lab[1], lab[2]), np.degrees(np.arctan2(lab[2], lab[1]))


def test_tonemap():
    skins = [(0.62, 0.38, 0.28), (0.45, 0.27, 0.19), (0.20, 0.11, 0.07), (0.75, 0.55, 0.45)]
    worst_h, worst_c, leg_h = 0.0, 0.0, 0.0
    for s in skins:
        for e in (0.4, 0.8, 1.2):
            x = np.array(s) * e
            ref = x / max(1.0, x.max())   # the hue/chroma the scene colour carries
            _, Cr, hr = lch(ref)
            _, Cc, hc = lch(tm_cal(x))
            _, Cl, hl = lch(aces(x))
            worst_h = max(worst_h, abs((hc - hr + 180) % 360 - 180))
            leg_h = max(leg_h, abs((hl - hr + 180) % 360 - 180))
            worst_c = max(worst_c, abs(Cc / max(Cr, 1e-6) - 1) if x.max() < 0.9 else 0)
    check("tonemap: skin hue kept (< 1.5 deg) where legacy shifts it", worst_h < 1.5 and leg_h > 4.0,
          {"calibrated": round(worst_h, 2), "legacy": round(leg_h, 2)})
    check("tonemap: skin chroma ratio kept within 15 %", worst_c < 0.15, round(worst_c, 3))
    g = np.linspace(0, 4, 81)
    same = max(float(np.abs(tm_cal(np.array([v, v, v])) - aces(np.array([v, v, v]))).max()) for v in g)
    check("tonemap: greys identical to legacy", same < 1e-9, same)
    lum = [float(tm_cal(np.array([0.6, 0.35, 0.25]) * e) @ [0.2126, 0.7152, 0.0722]) for e in np.linspace(0, 8, 200)]
    check("tonemap: monotonic in exposure", bool(np.all(np.diff(lum) >= -1e-9)))
    hi = tm_cal(np.array([12.0, 9.0, 7.0]))
    check("tonemap: over-exposure still runs toward white", hi.min() > 0.93 and hi.max() <= 1.0, hi.round(3).tolist())


def test_shaders():
    sd = os.path.join(ROOT, "app", "shaders")
    src = lambda f: open(os.path.join(sd, f), encoding="utf-8").read()
    char = ["face_pbr.frag", "body_skin.frag", "eye_pbr.frag", "garment.frag"]
    bad = [f for f in char if "ccToneMap(" not in src(f) or re.search(r"=\s*ACESFilm\(\s*color\s*\)", src(f))]
    check("shaders: character shaders map through ccToneMap", not bad, bad)
    check("shaders: fast head shader has the calibrated map", "ccToneMapFast(" in src("face_pbr_fast.frag"))
    hair = ["fb_beard.vert", "fb_brow.vert", "fbh_card.vert", "fbh_lock.vert", "fbh_scalp.vert", "fbh_shell.vert",
            "fbh_strand.vert", "fbh_strand_line.vert", "fbh_hairvol.frag", "fbh_shell.frag"]
    bad = [f for f in hair if "uToneMapLegacy" not in src(f)]
    check("shaders: hair / brow / beard shaders default to the calibrated map", not bad, bad)
    check("shaders: beard has the multiplicative under-hair pass", "uMultiply" in src("fb_beard.frag") and "uMultiply" in src("fb_beard.vert"))
    glsl = src("cc_lighting.glsl")
    check("shaders: debug stages present (albedo / irradiance / pre-tonemap)",
          all(f"renderMode == {m}" in src("face_pbr.frag") or f"uRenderMode == {m}" in src("face_pbr.frag") for m in (30, 31, 32)) and "uToneMap" in glsl)


def test_lab():
    rng = np.random.default_rng(3)
    u8 = rng.integers(0, 256, (500, 3)).astype(np.uint8)
    lin = al.srgb_u8_to_linear(u8)
    back = al.linear_to_srgb_u8(lin)
    check("lab: sRGB u8 -> linear -> u8 exact", int(np.abs(back.astype(int) - u8).max()) == 0)
    lab = al.linear_to_lab(lin)
    rt = al.lab_to_linear(lab)
    check("lab: linear -> Lab -> linear", float(np.abs(rt - lin).max()) < 1e-6, float(np.abs(rt - lin).max()))
    w = al.linear_to_lab(np.ones((1, 3)))[0]
    check("lab: white is L 100, a = b = 0", abs(w[0] - 100) < 1e-3 and abs(w[1]) < 1e-3 and abs(w[2]) < 1e-3, w.tolist())


def test_coverage_weight():
    def wmap(c):   # FBBeardRenderer::rebuild mapWeight
        c = np.clip(c, 0, 0.95)
        return np.clip(-np.log(1 - c) / 0.9163, 0, 1)
    c = np.linspace(0, 1, 101)
    w = wmap(c)
    check("beard map: zero coverage grows nothing, c >= 0.6 is full density", w[0] == 0 and abs(w[60] - 1) < 1e-3 and w[-1] == 1)
    check("beard map: monotonic, light stubble stays sparse", bool(np.all(np.diff(w) >= 0)) and wmap(0.14) < 0.2, float(wmap(0.14)))
    hpp = open(os.path.join(ROOT, "app", "include", "FBBeardRenderer.hpp"), encoding="utf-8").read()
    cpp = open(os.path.join(ROOT, "app", "src", "FBBeardRenderer.cpp"), encoding="utf-8").read()
    check("beard map: C++ uses the same mapping and exposes photoCoverage",
          "0.9163f" in cpp and "-std::log(1.0f - c)" in cpp and '"photoCoverage"' in hpp)


def synth_front(hairline_px, top_px=60, W=600, H=700, bald=False):
    """Synthetic parse + landmarks: face ellipse, eyes at y 330 (IOD 200 px), brow top at y 290, hair above the hairline."""
    yy, xx = np.mgrid[:H, :W]
    lab = np.zeros((H, W), np.uint8)
    face = ((xx - 300) / 190.0) ** 2 + ((yy - 380) / 300.0) ** 2 <= 1
    lab[face] = 1
    if not bald:
        cap = ((xx - 300) / 215.0) ** 2 + ((yy - 380) / (380 - top_px)) ** 2 <= 1
        lab[cap & (yy < 290 - hairline_px)] = 17
    P = np.zeros((478, 3))
    P[33, :2], P[263, :2] = (200, 330), (400, 330)
    for i in (70, 63, 105, 66, 107, 336, 296, 334, 293, 300):
        P[i, :2] = (300 + (-1 if i < 200 else 1) * 80, 290)
    P[234, :2], P[454, :2] = (115, 380), (485, 380)
    return lab, P


def test_hair_measure():
    import hair_analysis as ha
    sys.path.insert(0, os.path.join(ROOT, "tools", "appearance"))
    import hair_score as hs
    lab, P = synth_front(120)
    m = ha.front_metrics(lab, P)
    check("hair: forehead height of a synthetic hairline (120 px = 0.60 IOD)", abs(m.get("hairline_h", 0) - 0.60) < 0.02, m)
    check("hair: crown height measured from the brow", abs(m.get("top_h", 0) - (290 - 60) / 200) < 0.03, m.get("top_h"))
    lab_b, _ = synth_front(0, bald=True)
    check("hair: bald head detected", ha.front_metrics(lab_b, P).get("bald") is True)
    photo = {"front": m, "sides": []}
    near = {"front": ha.front_metrics(synth_front(110)[0], P), "sides": []}
    far = {"front": ha.front_metrics(synth_front(60)[0], P), "sides": []}
    sn, sf = hs.score(photo, near)["total"], hs.score(photo, far)["total"]
    check("hair score: closer hairline scores lower", sn < sf, [sn, sf])
    check("hair score: identical measurements score 0", hs.score(photo, photo)["total"] == 0)
    check("hair score: bald render of a haired photo is rejected", hs.score(photo, {"front": ha.front_metrics(lab_b, P), "sides": []})["total"] >= 99)


SUBJ = {"S1": "photo_man", "S2": "photo_woman", "S3": "photo_woman2", "S4": "photo_woman3", "S5": "photo_woman4",
        "S6": "photo_man2", "S7": "photo_man3"}


def test_subjects():
    paths = {s: os.path.join(ROOT, "artifacts", d, "front.png") for s, d in SUBJ.items()}
    if not all(os.path.exists(p) for p in paths.values()):
        print("skip facial-hair subject checks: the local subject photos are not present")
        return
    import cv2
    import photo_to_character as ptc
    import appearance_eval as ae
    res = {}
    for s, p in paths.items():
        bgr = cv2.imread(p)
        P = ae.landmarks(bgr)
        parse = ae.parse_face(bgr, P)
        _, meta = ptc.analyse_facial_hair(bgr, P, parse)
        res[s] = meta
        print(f"     {s}: detected {meta.get('detected')} peak {meta.get('peak_region_coverage')} length "
              f"{meta.get('length_mm_est')} grey {meta.get('gray_est')} eu {meta.get('eumelanin_est')}")
    det = {s: res[s].get("detected") for s in res}
    check("facial hair: S1, S6, S7 detected", det["S1"] and det["S6"] and det["S7"], det)
    check("facial hair: S2-S5 clean (no false beard)", not any(det[s] for s in ("S2", "S3", "S4", "S5")), det)
    if det["S6"] and det["S7"]:
        check("facial hair: S6 stays light stubble (<= 1.5 mm)", res["S6"]["length_mm_est"] <= 1.5, res["S6"]["length_mm_est"])
        check("facial hair: S7 reads as a short beard (>= 5 mm)", res["S7"]["length_mm_est"] >= 5.0, res["S7"]["length_mm_est"])
        check("facial hair: S7 coverage well above S6", res["S7"]["coverage_mean"] > 3 * res["S6"]["coverage_mean"],
              [res["S6"]["coverage_mean"], res["S7"]["coverage_mean"]])
        check("facial hair: S7 pigment dark (eumelanin >= 6)", res["S7"].get("eumelanin_est", 0) >= 6, res["S7"].get("eumelanin_est"))
    if det["S1"] and det["S7"]:
        check("facial hair: S1 salt and pepper, greyer than S7", res["S1"]["gray_est"] >= 0.2 and res["S1"]["gray_est"] > res["S7"]["gray_est"] + 0.15,
              [res["S1"]["gray_est"], res["S7"]["gray_est"]])


def test_subject_hair():
    paths = {s: os.path.join(ROOT, "artifacts", d) for s, d in SUBJ.items()}
    if not all(os.path.exists(os.path.join(p, "side_a.png")) for p in paths.values()):
        print("skip hair subject checks: the local subject photos are not present")
        return
    import cv2
    import hair_analysis as ha
    init, front = {}, {}
    for s, d in paths.items():
        out = {"front": ha.analyse(cv2.imread(os.path.join(d, "front.png")))}
        for k, v in (("left", "side_a"), ("right", "side_b")):
            out[k] = ha.analyse(cv2.imread(os.path.join(d, v + ".png")), view="side")
        front[s], init[s] = out["front"], ha.hair_init(out)
    check("hair: S6 measured bald", front["S6"].get("bald") is True, front["S6"])
    check("hair: S1-S5, S7 not bald", not any(front[s].get("bald") for s in ("S1", "S2", "S3", "S4", "S5", "S7")))
    cls = {s: (v or {}).get("class") for s, v in init.items()}
    check("hair: length class from the side views (S1/S7 short, S2/S3 medium, S4/S5 long, S6 none)",
          cls == {"S1": "short", "S7": "short", "S2": "medium", "S3": "medium", "S4": "long", "S5": "long", "S6": None}, cls)
    check("hair: fringe only where the forehead is covered (S2)",
          [s for s, v in init.items() if v and v["fields"].get("bangsLengthCm", 0) > 0] == ["S2"],
          {s: v and v["fields"].get("bangsLengthCm") for s, v in init.items()})
    if init["S7"] and init["S1"]:
        f7, f1 = init["S7"]["fields"], init["S1"]["fields"]
        check("hair: S7 curly top over tapered sides", f7["curlPattern"] >= 3.0 and f7["taper"] > 0 and f7["lengthTopCm"] > f7["lengthSideCm"] * 2, f7)
        check("hair: S1 not curly, shorter top than S7", f1["curlPattern"] < 2.2 and f1["lengthTopCm"] < f7["lengthTopCm"], f1)


def main():
    test_tonemap()
    test_shaders()
    test_lab()
    test_coverage_weight()
    test_hair_measure()
    test_subjects()
    test_subject_hair()
    n = sum(c["pass"] for c in checks)
    print(f"\n{n}/{len(checks)} passed")
    return 0 if n == len(checks) else 1


if __name__ == "__main__":
    sys.exit(main())
