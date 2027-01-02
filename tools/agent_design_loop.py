#!/usr/bin/env python3
"""AI design loop: a language model decides the hair, skin, brow and face edits that bring a photo-built character
closer to its reference photos; local measurements decide whether each edit is kept.

    agent_design_loop.py <subject_dir> [--rounds 6] [--proposer deepseek|scripted] [--gender female]

subject_dir: front.png, side_a.png, side_b.png, optional back.png and spec.json ({"gender", "env"} as for
subject_build_test.py). Writes <subject_dir>/agent/: report.json (every round: the model's reason and edits, the
measurements, kept or undone), the captures, compare.png (photo row over start row over final row).

Privacy: no image leaves this machine. The photos and the renders are measured here (hair silhouette:
tools/appearance/hair_score.py; skin colour: tools/appearance_eval.py, CIEDE2000 over four regions; face proportions:
MediaPipe landmarks over the eye distance). The model receives only those numbers, the editor's control names with
their ranges and the round history. The key is read from DEEPSEEK_API_KEY and never written anywhere.

proposer scripted: a fixed rule instead of the model (not an AI), to test the loop without a key.
"""
import argparse, json, os, sys, time, urllib.error, urllib.request
from pathlib import Path

import cv2
import numpy as np

HERE = Path(__file__).resolve().parent
sys.path[:0] = [str(HERE), str(HERE / "appearance"), str(HERE.parent / "pipeline")]

OPS = {"hair.set": "hair_fields", "skin.look": "skin_fields", "face.brow": "brow_fields", "face.morph": "morphs"}
MAX_FIELDS = 4          # per round: one idea at a time, so a kept or undone round says something
# MediaPipe landmark pairs, as distances over the eye-corner span. Mouth opening is left out: the photos may smile,
# the render is neutral
PROPORTIONS = {"face_width": (234, 454), "jaw_width": (172, 397), "chin_height": (2, 152), "midface_height": (168, 2),
               "nose_width": (129, 358), "mouth_width": (61, 291), "eye_width_r": (33, 133), "eye_width_l": (362, 263),
               "eye_open_r": (159, 145), "eye_open_l": (386, 374), "brow_eye_r": (105, 159), "brow_eye_l": (334, 386)}


def proportions(P):
    iod = float(np.linalg.norm(P[263, :2] - P[33, :2]))
    return {k: round(float(np.linalg.norm(P[a, :2] - P[b, :2])) / iod, 4) for k, (a, b) in PROPORTIONS.items()}


def face_error(photo, render):
    """mean relative difference of the proportions both images have"""
    ks = [k for k in photo if k in render and photo[k] > 0]
    return float(np.mean([abs(render[k] - photo[k]) / photo[k] for k in ks])) if ks else None


def objective(m, m0):
    """each error over its value at the start: 3 at the start, lower is better. A term missing now or at the start
    counts 1 (unchanged)"""
    return sum((m[k] / m0[k]) if m.get(k) is not None and m0.get(k) else 1.0 for k in ("hair", "skin", "face"))


def keep(m, m_best, m0, margin=0.01, worse=1.10):
    """an edit is kept when the total improves and no single error grows by more than 10 %"""
    if objective(m, m0) > objective(m_best, m0) - margin:
        return False
    return all(m.get(k) is None or m_best.get(k) is None or m[k] <= worse * m_best[k] + 1e-9 for k in ("hair", "skin", "face"))


def validate(changes, catalog):
    """the model's edits as the editor accepts them: known ops and fields, numbers clamped to their ranges, at most
    MAX_FIELDS fields. Returns (edits, rejected notes). The model output is untrusted input"""
    ranges = {op: {f["name"]: (f.get("min", f.get("lo")), f.get("max", f.get("hi"))) for f in catalog.get(key, [])}
              for op, key in OPS.items()}
    out, notes, n = [], [], 0
    for c in changes if isinstance(changes, list) else []:
        op, vals = (c or {}).get("op"), (c or {}).get("values")
        if op not in OPS or not isinstance(vals, dict):
            notes.append(f"dropped {op!r}: not an allowed op"); continue
        ok = {}
        for k, v in vals.items():
            if k not in ranges[op] or not isinstance(v, (int, float)) or isinstance(v, bool) or not np.isfinite(v):
                notes.append(f"dropped {op}.{k}: unknown field or not a number"); continue
            if n >= MAX_FIELDS:
                notes.append(f"dropped {op}.{k}: more than {MAX_FIELDS} fields"); continue
            lo, hi = ranges[op][k]
            ok[k] = float(np.clip(v, lo, hi))
            n += 1
        if ok:
            out.append({"op": op, "values": ok})
    return out, notes


# ---- proposers
SYSTEM = ("You tune a 3D character in a character editor so that its renders match a person's reference photographs. "
          "You never see images: the photos and the renders were measured locally and you get the numbers. Propose ONE small, "
          "targeted set of edits per round (at most 4 fields) using only the listed controls and ranges, aimed at the largest "
          "remaining errors. Learn from the history: edits that were undone made the measurements worse. "
          'Answer ONLY with JSON: {"reason": str, "changes": [{"op": "hair.set|skin.look|face.brow|face.morph", "values": {field: number}}]}. '
          'An empty "changes" list means you would stop.')


def deepseek(context):
    key = os.environ.get("DEEPSEEK_API_KEY")
    if not key:
        raise SystemExit("DEEPSEEK_API_KEY is not set (set it in the environment; it is never stored)")
    body = {"model": os.environ.get("DEEPSEEK_MODEL", "deepseek-flash"), "temperature": 0.2, "max_tokens": 1500,
            "thinking": {"type": "disabled"}, "response_format": {"type": "json_object"},
            "messages": [{"role": "system", "content": SYSTEM}, {"role": "user", "content": json.dumps(context)}]}
    req = urllib.request.Request(os.environ.get("DEEPSEEK_BASE_URL", "https://api.deepseek.com").rstrip("/") + "/chat/completions",
                                 data=json.dumps(body).encode(), headers={"Content-Type": "application/json", "Authorization": f"Bearer {key}"})
    t0 = time.time()
    try:
        with urllib.request.urlopen(req, timeout=120) as r:
            js = json.load(r)
    except urllib.error.HTTPError as e:                     # the body names the problem; the request (with the key) is not logged
        raise RuntimeError(f"DeepSeek HTTP {e.code}: {e.read()[:300].decode(errors='replace')}") from None
    text = js["choices"][0]["message"]["content"] or "{}"
    try:
        out = json.loads(text[text.find("{"): text.rfind("}") + 1])
    except ValueError:
        out = {"reason": "the model did not answer with JSON", "changes": []}
    return out, {"model": js.get("model"), "usage": js.get("usage"), "seconds": round(time.time() - t0, 1)}


def scripted(context):
    """not an AI: nudges the largest skin or hair error one way, to exercise the loop"""
    m = context["measurements"]
    skin = {f["name"]: f for f in context["controls"]["skin.look"]}
    if "brightness" in skin and (m["skin_detail"].get("dL") or 0) < -2:
        f = skin["brightness"]
        return {"reason": "scripted: render darker than photo", "changes": [{"op": "skin.look", "values": {"brightness": min(f["max"], (f.get("value") or 0) + 0.1 * (f["max"] - f["min"]))}}]}, {"model": "scripted"}
    return {"reason": "scripted: hairline 2 mm lower", "changes": [{"op": "hair.set", "values": {"hairlineOffsetMm": context["hair_now"].get("hairlineOffsetMm", 0) - 2}}]}, {"model": "scripted"}


# ---- one editor session
class Loop:
    def __init__(self, ed, sdir, out):
        import appearance_eval as ae
        import hair_score as hs
        self.ed, self.sdir, self.out, self.ae, self.hs = ed, sdir, out, ae, hs
        self.n = 0
        photo = cv2.imread(str(sdir / "front.png"))
        P = ae.landmarks(photo)
        self.photo_face = proportions(P) if P is not None else {}
        self.photo_skin = ae.skin_regions(photo, P)[0] if P is not None else None
        meta = json.load(open(ed.call("photo.status")["meta"], encoding="utf-8"))
        hp = meta.get("hair_photo", {})
        self.photo_hair = {"front": hp.get("front"), "sides": [hp[k] for k in ("left", "right") if k in hp]}

    def views(self, tag):
        fr = None
        for _ in range(3):                           # a capture before the camera settles is no front view
            T = self.ed.camera(yaw=0.0, dist=0.7, fov=34.0)
            fr = self.ed.capture(f"{tag}_front", self.out / f"{tag}_front.png")
            if self.ae.landmarks(cv2.imread(fr)) is not None:
                break
        self.ed.camera(yaw=90.0, dist=0.7, fov=34.0, target=T)
        sd = self.ed.capture(f"{tag}_side", self.out / f"{tag}_side.png")
        return fr, sd

    def measure(self, tag):
        fr, sd = self.views(tag)
        img = cv2.imread(fr)
        P = self.ae.landmarks(img)
        m = {"captures": [fr, sd]}
        hs = self.hs.score(self.photo_hair, self.hs.metrics(fr, [sd]))
        m["hair"], m["hair_terms"] = hs["total"], hs["terms"]
        skin = self.ae.compare_regions(self.photo_skin, self.ae.skin_regions(img, P)[0]) if P is not None and self.photo_skin else {}
        m["skin"], m["skin_detail"] = (skin.get("mean") or {}).get("dE00"), skin.get("mean") or {}
        m["face_render"] = proportions(P) if P is not None else {}
        m["face"] = face_error(self.photo_face, m["face_render"])
        return m

    def apply(self, edits):
        """returns the undo edits (each field's value before)"""
        undo = []
        for e in edits:
            r = self.ed.apply(e["op"], values=e["values"])
            before = {k: v["before"] for k, v in (r.get("applied") or r.get("result", {}).get("applied") or {}).items()}
            if before:
                undo.append({"op": e["op"], "values": before})
        self.ed.call("studio.wait_for_idle", timeout_ms=300000)
        time.sleep(2.0)
        return undo


def catalog_for_model(cat, state):
    hair = state.get("hair", {}).get("spec", {})
    ctl = {}
    for op, key in OPS.items():
        rows = []
        for f in cat.get(key, []):
            lo, hi = f.get("min", f.get("lo")), f.get("max", f.get("hi"))
            row = {"name": f["name"], "min": lo, "max": hi}
            v = f.get("value", hair.get(f["name"]) if op == "hair.set" else None)
            if v is not None:
                row["value"] = v
            if f.get("group"):
                row["group"] = f["group"]
            rows.append(row)
        ctl[op] = rows
    return ctl


def compare_sheet(sdir, start, final, path):
    def sq(p, s=360):
        im = cv2.imread(str(p))
        h, w = im.shape[:2]
        k = min(h, w)
        return cv2.resize(im[(h - k) // 2:(h + k) // 2, (w - k) // 2:(w + k) // 2], (s, s))
    rows = [np.hstack([sq(sdir / "front.png"), sq(sdir / "side_a.png")]), np.hstack([sq(p) for p in start]), np.hstack([sq(p) for p in final])]
    cv2.imwrite(str(path), np.vstack(rows))


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("subject_dir")
    ap.add_argument("--rounds", type=int, default=6)
    ap.add_argument("--proposer", choices=("deepseek", "scripted"), default="deepseek")
    ap.add_argument("--gender", default=None)
    a = ap.parse_args()
    sdir = Path(a.subject_dir).resolve()
    spec = json.loads((sdir / "spec.json").read_text()) if (sdir / "spec.json").exists() else {}
    if a.proposer == "deepseek" and not os.environ.get("DEEPSEEK_API_KEY"):
        raise SystemExit("DEEPSEEK_API_KEY is not set")
    os.environ.update(spec.get("env", {}))                   # colours a sheet states, for the photo build
    propose = deepseek if a.proposer == "deepseek" else scripted
    out = sdir / "agent"
    out.mkdir(exist_ok=True)
    from editor_session import Editor
    ed = Editor(out / "editor")
    rep = {"subject": sdir.name, "proposer": a.proposer if a.proposer == "deepseek" else "scripted (not an AI)",
           "privacy": "numbers only: no image was sent", "rounds": []}
    try:
        t0 = time.time()
        st = ed.build(sdir=sdir, gender=a.gender or spec.get("gender", "auto"), back=True)
        rep["build"] = {k: st.get(k) for k in ("ok", "error", "seconds")}
        if not st.get("ok"):
            raise RuntimeError(f"photo build failed: {st.get('error')}")
        from render_matrix import hide_feature_handles      # tests/ is on the path through editor_session
        ed.call("studio.click_control", selector={"label": "Close", "panel": "Build Human from Photo (Headshot)"})   # over the viewport
        hide_feature_handles(ed.b)                          # the Feature Editor's landmark handles are drawn into captures
        ed.call("studio.click_control", selector={"label": "Character", "panel": "FBWorkspaces"})
        ed.apply("body.enable", on=False)
        ed.apply("render.lighting", name="Studio Key")
        ed.apply("face.expression", name="Neutral", intensity=1.0)
        cat = ed.call("cmd.catalog")
        cat = cat.get("catalog", cat)
        L = Loop(ed, sdir, out)
        m0 = L.measure("r00")
        if all(m0.get(k) is None for k in ("hair", "skin", "face")):    # every later score would read as unchanged
            raise RuntimeError("the start render could not be measured (no face found): see r00_front.png")
        best, start_caps = m0, m0["captures"]
        rep["start"] = {k: v for k, v in m0.items() if k != "captures"}
        history = []
        for i in range(1, a.rounds + 1):
            ctx = {"round": i, "rounds": a.rounds,
                   "measurements": {"hair_error": best["hair"], "hair_terms": best["hair_terms"],
                                    "skin_dE00": best["skin"], "skin_detail": best["skin_detail"],
                                    "face_error": best["face"], "face_photo": L.photo_face, "face_render": best["face_render"],
                                    "notes": "hair_terms: photo vs render silhouette measures (hairline height, top, widths); "
                                             "skin_detail: dL (render minus photo lightness), dC (chroma), dh_deg (hue); "
                                             "face_*: landmark distances over the eye span; face.morph changes the face shape"},
                   "hair_now": ed.state().get("hair", {}).get("spec", {}),
                   "controls": catalog_for_model(cat, ed.state()), "history": history}
            t1 = time.time()
            try:
                prop, call = propose(ctx)
            except Exception as e:
                rep["rounds"].append({"round": i, "error": str(e)[:400]}); break
            edits, notes = validate(prop.get("changes"), cat)
            r = {"round": i, "reason": str(prop.get("reason", ""))[:600], "proposed": prop.get("changes"), "applied": edits,
                 "dropped": notes, "model": call}
            if not edits:
                r["status"] = "no edits: stop"
                rep["rounds"].append(r); break
            try:
                undo = L.apply(edits)
            except Exception as e:
                r.update(status="editor refused", error=str(e)[:300])
                rep["rounds"].append(r); history.append({"round": i, "edits": edits, "result": "refused by the editor"}); continue
            m = L.measure(f"r{i:02}")
            if not any(e["op"] == "hair.set" for e in edits):   # the hair did not change: its score moving is parse noise
                m["hair"], m["hair_terms"] = best["hair"], best["hair_terms"]
            kept = keep(m, best, m0)
            r.update(measured={k: m[k] for k in ("hair", "skin", "face")}, objective=round(objective(m, m0), 4),
                     status="kept" if kept else "undone", seconds=round(time.time() - t1, 1))
            if kept:
                best = m
            else:
                L.apply(undo)
            history.append({"round": i, "edits": edits, "result": r["status"], "errors_after": r["measured"], "objective": r["objective"]})
            rep["rounds"].append(r)
            print(f"round {i}: {r['status']}  objective {r['objective']}  {r['reason'][:120]}", flush=True)
        rep["final"] = {"hair": best["hair"], "skin": best["skin"], "face": best["face"], "objective": round(objective(best, m0), 4),
                        "start_objective": 3.0, "seconds": round(time.time() - t0, 1)}
        compare_sheet(sdir, start_caps, best["captures"], out / "compare.png")
    finally:
        (out / "report.json").write_text(json.dumps(rep, indent=1, default=str))
        ed.close()
    print(json.dumps(rep.get("final", {}), indent=1))


if __name__ == "__main__":
    main()
