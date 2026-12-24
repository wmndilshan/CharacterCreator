#!/usr/bin/env python3
"""Appearance fitting by analysis by synthesis, one native editor session per run (docs/appearance/OPTIMIZATION.md).

Per subject:
  1. photo build (geometry fit, skin texture with facial hair removed, facial-hair layer, hair measurements)
  2. beard   - objective: per-region facial-hair coverage of the front render vs the photo (pipeline/facial_hair.py on
               both). Parameters: beard density and length only. Gate: a candidate must lower the region error; a
               subject whose photo has no facial hair keeps the beard off (never searched).
  3. hair    - objective: hairline / silhouette measurements of front + side renders vs the photos
               (tools/appearance/hair_score.py). Parameters: region lengths, taper, crown/side volume, hairline
               offset. A bald photo sets the head bald (never searched). Camera, face and skin are fixed.
  4. skin    - measured only (render vs photo, four regions). The optimiser never darkens or tints skin to make up
               for missing hair, and never touches the face shape or the camera.
Every candidate is kept in the history with its score and status (best / rejected).

    appearance_fit.py <out_dir> --hair-meta <character_meta.json> --initial-style <native_style_id>
    appearance_fit.py <out_dir> S1 S2 ... [--max-beard 6] [--max-hair 12] [--no-fit]   (--no-fit: measure only)
"""
import argparse, json, sys, time
from pathlib import Path

import cv2
import numpy as np

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE / "appearance"))
sys.path.insert(0, str(HERE.parent / "pipeline"))
from editor_session import Editor, subject_dir  # noqa: E402
import appearance_eval as ae  # noqa: E402
import facial_hair as fh  # noqa: E402
import hair_score as hs  # noqa: E402

BEARD_REGIONS = ("moustache", "chin", "jaw_r", "jaw_l", "cheek_r", "cheek_l")


def mouth_open(bgr):
    """Inner-lip gap over the eye span (MediaPipe 13 / 14): ~0 closed, > 0.08 visibly open. Recorded for every
    evidence capture so an expression change is never mistaken for an appearance change."""
    P = ae.landmarks(bgr)
    if P is None:
        return None
    return round(float(np.linalg.norm(P[13, :2] - P[14, :2]) / np.linalg.norm(P[263, :2] - P[33, :2])), 3)


def hair_colour_stats(bgr):
    """(ln(Y_hair / Y_cheek_skin), ln(R/B of hair)) of one front image. Hair: BiSeNet label 17 (eroded), median of the
    5-97 % luminance band in linear light; skin: the evaluator's cheek regions. The ratio to the same image's skin
    cancels exposure, so a photo and a render under different light compare."""
    from appearance_lab import srgb_u8_to_linear
    P = ae.landmarks(bgr)
    if P is None:
        return None
    lab = ae.parse_face(bgr, P)
    m = cv2.erode((lab == 17).astype(np.uint8), np.ones((5, 5), np.uint8)) > 0
    if m.sum() < 400:
        return None
    lin = srgb_u8_to_linear(bgr[..., ::-1][m])
    Y = lin @ np.array([0.2126, 0.7152, 0.0722])
    k = (Y > np.percentile(Y, 5)) & (Y < np.percentile(Y, 97))
    base = np.median(lin[k], 0)
    sk, _ = ae.skin_regions(bgr, P=P, lab_map=lab)
    if not sk:
        return None
    cheeks = [np.array(sk[r]["lin"]) for r in ("cheek_r", "cheek_l") if r in sk]
    ys = float(np.mean([c @ np.array([0.2126, 0.7152, 0.0722]) for c in cheeks]))
    yb = float(base @ np.array([0.2126, 0.7152, 0.0722]))
    return {"lnY": float(np.log(max(yb, 1e-4) / max(ys, 1e-4))), "lnRB": float(np.log(max(base[0], 1e-4) / max(base[2], 1e-4)))}


def beard_regions(bgr):
    P = ae.landmarks(bgr)
    if P is None:
        return None
    r = fh.analyse(bgr, P=P, parse=ae.parse_face(bgr, P))
    return None if r is None else {k: v["coverage"] for k, v in r["info"]["regions"].items()}


def beard_err(photo, render):
    if not photo or not render:
        return None
    return float(np.mean([abs(render.get(k, 0) - photo.get(k, 0)) for k in BEARD_REGIONS]))


class Fitter:
    def __init__(self, ed: Editor, out: Path):
        self.ed, self.out = ed, out
        self.n = 0

    def portrait(self, tag):
        self.ed.camera(yaw=0.0, dist=0.55, fov=30.0)
        time.sleep(2.5)
        return cv2.imread(self.ed.capture(tag, self.out / f"{tag}.png"))

    def hair_views(self, tag):
        # the front view must show a face: a capture that lands before the camera move (seen once, S7 fit_v4 final)
        # would be scored as a profile. Retry the move; never score a misoriented front.
        for _ in range(3):
            f = self.ed.camera(yaw=0.0, dist=0.7, fov=34.0)
            time.sleep(1.5)
            fr = self.ed.capture(f"{tag}_hf", self.out / f"{tag}_hf.png")
            if mouth_open(cv2.imread(fr)) is not None:
                break
            time.sleep(2.0)
        self.ed.camera(yaw=90.0, dist=0.7, fov=34.0, target=f)
        time.sleep(1.5)
        sd = self.ed.capture(f"{tag}_hs", self.out / f"{tag}_hs.png")
        return fr, sd

    # ---- beard
    def fit_beard(self, sid, meta, photo_bgr, budget):
        fhm = meta.get("facial_hair", {})
        rep = {"photo_detected": bool(fhm.get("detected")), "history": []}
        if not fhm.get("detected"):
            self.ed.apply("face.beard", enabled=False)
            rep["status"] = "no facial hair in the photo: beard off, not searched"
            return rep
        photo_reg = beard_regions(photo_bgr)
        rep["photo_regions"] = photo_reg
        b0 = self.ed.state().get("beard", {})
        cur = {"density": float(b0.get("density", 1.0)), "lengthMm": float(b0.get("lengthMm", 3.0))}

        def ev(p, status="candidate"):
            self.ed.apply("face.beard", values=p)
            time.sleep(2.0)
            img = self.portrait(f"{sid}_beard_{self.n}")
            self.n += 1
            rr = beard_regions(img)
            e = beard_err(photo_reg, rr)
            rep["history"].append({"params": dict(p), "err": e, "render_regions": rr, "status": status, "mouth_open": mouth_open(img)})
            return 9.0 if e is None else e

        e0 = ev(cur, "start")
        best, bestP = e0, dict(cur)
        # density is the main knob (follicle count behind the measured coverage); length second (stubble vs beard)
        moves = [("density", 1.35), ("density", 0.75), ("lengthMm", 1.3), ("lengthMm", 0.77), ("density", 1.35), ("density", 0.75)]
        lim = {"density": (0.2, 2.0), "lengthMm": (0.5, 30.0)}
        for k, f in moves:
            if len(rep["history"]) >= budget:
                break
            p = dict(bestP)
            p[k] = float(np.clip(p[k] * f, *lim[k]))
            if abs(p[k] - bestP[k]) < 1e-3:
                continue
            e = ev(p)
            if e < best - 0.005:
                best, bestP = e, p
                rep["history"][-1]["status"] = "improved"
            else:
                rep["history"][-1]["status"] = "rejected"
        self.ed.apply("face.beard", values=bestP)
        rep.update({"start_err": e0, "best_err": best, "best_params": bestP, "accepted": best < e0 - 0.005})
        return rep

    # ---- hair colour
    def fit_hair_colour(self, sid, photo_bgr, budget=7):
        rep = {"history": []}
        tgt = hair_colour_stats(photo_bgr)
        rep["photo"] = tgt
        if tgt is None or not self.ed.state().get("hair", {}).get("visible", True):
            rep["status"] = "no measurable photo hair (or bald): not searched"
            return rep
        spec = self.ed.state().get("hair", {}).get("spec", {})
        eu, ph = float(spec.get("eumelanin", 6.0)), float(spec.get("pheomelanin", 0.4))

        def ev(eu, ph, status="candidate"):
            self.ed.apply("hair.set", values={"eumelanin": eu, "pheomelanin": ph, "highlightFraction": 0.0})
            self.ed.call("studio.wait_for_idle", timeout_ms=300000)
            time.sleep(1.5)
            self.ed.camera(yaw=0.0, dist=0.7, fov=34.0)
            time.sleep(1.5)
            img = cv2.imread(self.ed.capture(f"{sid}_hcol_{self.n}", self.out / f"{sid}_hcol_{self.n}.png"))
            self.n += 1
            st = hair_colour_stats(img)
            e = None if st is None else abs(st["lnY"] - tgt["lnY"]) + 0.5 * abs(st["lnRB"] - tgt["lnRB"])
            rep["history"].append({"params": {"eumelanin": eu, "pheomelanin": ph}, "render": st, "err": e, "status": status})
            return st, (9.0 if e is None else e)

        st, e0 = ev(eu, ph, "start")
        best, bestP = e0, (eu, ph)
        lo, hi = 0.3, 12.0
        # eumelanin: bisection on the luminance ratio (more melanin = darker, monotonic)
        for _ in range(max(0, budget - 3)):
            if st is None:
                break
            if st["lnY"] > tgt["lnY"]:
                lo = eu
            else:
                hi = eu
            eu = 0.5 * (lo + hi)
            st, e = ev(eu, ph)
            if e < best - 0.01:
                best, bestP = e, (eu, ph); rep["history"][-1]["status"] = "improved"
            else:
                rep["history"][-1]["status"] = "rejected"
        # pheomelanin: two steps on warmth
        eu = bestP[0]
        for d in (0.4, -0.4):
            if len(rep["history"]) >= budget:
                break
            ph2 = float(np.clip(bestP[1] + d, 0.0, 3.0))
            st, e = ev(eu, ph2)
            if e < best - 0.01:
                best, bestP = e, (eu, ph2); rep["history"][-1]["status"] = "improved"
            else:
                rep["history"][-1]["status"] = "rejected"
        self.ed.apply("hair.set", values={"eumelanin": bestP[0], "pheomelanin": bestP[1], "highlightFraction": 0.0})
        self.ed.call("studio.wait_for_idle", timeout_ms=300000)
        rep.update({"start_err": e0, "best_err": best, "best_params": {"eumelanin": bestP[0], "pheomelanin": bestP[1]},
                    "accepted": best < e0 - 0.01})
        return rep

    # ---- hair
    def fit_front_envelope(self, meta, budget):
        """Refine an existing short groom on a cached single frontal photo build."""
        import hair_envelope as he

        state = self.ed.call("studio.get_character_state")["state"]["hair"]
        spec = state["spec"]
        if state["groom"]["manual"] or spec.get("ties") or not state["visible"]:
            raise ValueError("Need an editable, visible loose style")
        cam = meta["camera"]
        R = np.asarray(cam["R"])
        if R[2, 2] < np.cos(np.deg2rad(12)):
            raise ValueError("Need a near-frontal reference")
        # Match the fitted perspective distance. The physical crop includes
        # the crown, with image translation, scale and roll removed by frame().
        dist = cam["f_px"] / cam["sc"]
        view = dict(yaw=float(np.degrees(np.arctan2(R[2, 0], R[2, 2]))),
                    pitch=float(np.degrees(np.arcsin(R[2, 1]))), dist=dist,
                    fov=float(np.degrees(2 * np.arctan(.19 / dist))), target=[0., .023, 0.])
        self.ed.camera(**view, settle=1.)
        image = cv2.imread(meta["front_photo"])
        pts = ae.landmarks(image)
        if pts is None:
            raise ValueError("No reference face")
        target = he.measure(ae.parse_face(image, pts), he.frame(pts))
        fixed = None
        paths = []

        def apply(fields):
            self.ed.apply("hair.set", values=fields)
            self.ed.call("studio.wait_for_idle", timeout_ms=300000)

        def observe(fields):
            nonlocal fixed
            if paths:
                apply(fields)
            name = f"groom_{len(paths):02}"
            for attempt in range(3):
                self.ed.camera(**view, settle=.6)
                path = self.ed.capture(name, self.out / (name + ".png"))
                im = cv2.imread(str(path))
                detected = ae.landmarks(im)
                if detected is None:
                    continue
                if fixed is None:
                    fixed = detected
                # Reject motion of the face relative to the frozen frame.
                # Use inner facial features, never hair or face-outline points.
                ids = [33, 263, 1, 61, 291]
                drift = np.linalg.norm(detected[ids] - fixed[ids], axis=1)
                if np.median(drift) <= .02 * np.linalg.norm(fixed[33] - fixed[263]):
                    break
            else:
                raise ValueError("Native face moved during groom fitting")
            paths.append(str(path))
            return he.measure(ae.parse_face(im, fixed), he.frame(fixed))

        selected = None
        try:
            report = he.fit(spec, observe, target, budget)
            selected = report["fields"]
        finally:
            if paths:
                apply(selected or {k: spec[k] for k in he.CONTROLS})
        report.update(captures=paths, camera=view, target=he.serialise(target))
        return report

    def fit_hair(self, sid, meta_file, meta, budget):
        hp = meta.get("hair_photo", {})
        photo = {"front": hp.get("front"), "sides": [hp[k] for k in ("left", "right") if k in hp]}
        rep = {"photo": photo, "history": []}
        if (hp.get("front") or {}).get("bald"):
            self.ed.apply("hair.set_bald", bald=True)
            rep["status"] = "bald photo: hair hidden, not searched"
            return rep
        if not hp.get("front") or hp["front"].get("hairline_h") is None:
            rep["status"] = "no hair measurement on the photo: groom kept"
            return rep
        self.ed.apply("hair.set_bald", bald=False)
        spec = self.ed.state().get("hair", {}).get("spec", {})
        cur = {k: float(spec.get(k, d)) for k, d in (("lengthTopCm", 10), ("lengthSideCm", 8), ("lengthBackCm", 8), ("taper", 0),
                                                       ("crownVolume", 1), ("sideVolume", 1), ("hairlineOffsetMm", 0), ("curlPattern", 1))}

        def region(p):
            return {"top": {"length_cm": p["lengthTopCm"], "volume": p["crownVolume"]},
                    "sides": {"length_cm": p["lengthSideCm"], "volume": p["sideVolume"], "taper": p["taper"]},
                    "back": {"length_cm": p["lengthBackCm"]}, "hairline_mm": p["hairlineOffsetMm"], "curl": {"pattern": p["curlPattern"]}}

        def ev(p, status="candidate"):
            self.ed.apply("hair.set_region", **region(p))
            self.ed.call("studio.wait_for_idle", timeout_ms=300000)
            time.sleep(2.0)
            fr, sd = self.hair_views(f"{sid}_hair_{self.n}")
            self.n += 1
            rend = hs.metrics(fr, [sd])
            sc = hs.score(photo, rend)
            rep["history"].append({"params": dict(p), "score": sc["total"], "terms": sc["terms"], "status": status,
                                   "mouth_open": mouth_open(cv2.imread(fr))})
            return 99.0 if sc["total"] is None else sc["total"]

        s0 = ev(cur, "start")
        best, bestP = s0, dict(cur)
        steps = [("lengthTopCm", [0.7, 1.4], 0.5, 65, True), ("crownVolume", [-0.3, 0.3], 0, 2, False),
                 ("lengthSideCm", [0.6, 1.5], 0.5, 65, True), ("taper", [0.35, -0.35], 0, 1, False),
                 ("sideVolume", [-0.3, 0.3], 0, 2, False), ("hairlineOffsetMm", [-3, 3], -12, 12, False),
                 ("lengthBackCm", [0.7, 1.4], 0.5, 65, True), ("curlPattern", [-0.6, 0.6], 1.0, 4.0, False)]
        for k, deltas, lo, hi, mul in steps:
            for d in deltas:
                if len(rep["history"]) >= budget:
                    break
                p = dict(bestP)
                p[k] = float(np.clip(p[k] * d if mul else p[k] + d, lo, hi))
                if abs(p[k] - bestP[k]) < 1e-3:
                    continue
                s = ev(p)
                if s < best - 0.01:
                    best, bestP = s, p
                    rep["history"][-1]["status"] = "improved"
                    break
                rep["history"][-1]["status"] = "rejected"
        self.ed.apply("hair.set_region", **region(bestP))
        self.ed.call("studio.wait_for_idle", timeout_ms=300000)
        rep.update({"start_score": s0, "best_score": best, "best_params": bestP, "accepted": best < s0 - 0.01})
        return rep


def fit_cached_groom(args, out):
    """Fit one existing photo head, keeping all generated assets outside its directory."""
    import subprocess
    import cc_testenv
    import hair_envelope as he

    meta_path = Path(args.hair_meta).resolve()
    meta = json.loads(meta_path.read_text())
    editor = Path(cc_testenv.editor_bin()).resolve()
    cli = editor.with_name("hair_cli" + editor.suffix)
    if not cli.is_file():
        raise FileNotFoundError(f"Build the hair_cli target alongside the editor: {cli}")
    if any((out / name).exists() for name in ("baseline", "candidate", "report.json")):
        raise FileExistsError("Choose a fresh fit output directory")

    def audit(folder):
        result = folder / "audit.json"
        subprocess.run([str(cli), "--head", meta["head_obj"], "--sdf-cache", str(HERE.parent / "cache/sdf"),
                        "--audit-project", str(folder), "--audit-json", str(result)], check=True)
        return json.loads(result.read_text())

    extra = ["--from-photo-meta", str(meta_path), "--fbh-style", args.initial_style,
             "--fbh-strands", str(args.strands)]
    if args.allow_research_assets:
        extra.append("--allow-research-assets")
    ed = Editor(out / "editor", extra)
    try:
        ed.call("session.open", client="appearance", lock_input=True)
        ed.apply("body.enable", on=False)
        ed.call("studio.wait_for_idle", timeout_ms=300000)
        base = out / "baseline"
        if ed.call("studio.get_character_state")["state"]["hair"]["spec"]["name"] != args.initial_style:
            raise ValueError("Photo adoption changed the requested initial style")
        ed.call("studio.save_project", dir=str(base), timeout_ms=120000)
        t0 = time.monotonic()
        report = Fitter(ed, out).fit_front_envelope(meta, args.max_hair)
        report["seconds"] = time.monotonic() - t0
        report["project"] = str(base)
        report["baseline_audit"] = audit(base)
        if report["accepted"]:
            candidate = out / "candidate"
            ed.call("studio.save_project", dir=str(candidate), timeout_ms=120000)
            report["candidate_audit"] = audit(candidate)
            if he.safe_groom(report["baseline_audit"], report["candidate_audit"]):
                report["project"] = str(candidate)
            else:
                report.update(accepted=False, selected=0, fields=report["history"][0]["fields"],
                              rejection="Strand or attachment audit failed")
        (out / "report.json").write_text(json.dumps(report, indent=2, allow_nan=False))
        print("Selected project", report["project"])
        return 0
    finally:
        ed.close()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("out")
    ap.add_argument("sids", nargs="*")
    ap.add_argument("--hair-meta", help="Refine a cached single frontal photo build (character_meta.json)")
    ap.add_argument("--initial-style", help="Starting native loose hairstyle ID for --hair-meta")
    ap.add_argument("--strands", type=int, default=24000, help="Strand budget for --hair-meta")
    ap.add_argument("--allow-research-assets", action="store_true")
    ap.add_argument("--max-beard", type=int, default=6)
    ap.add_argument("--max-hair", type=int, default=16)
    ap.add_argument("--max-hair-colour", type=int, default=7)
    ap.add_argument("--no-fit", action="store_true")
    ap.add_argument("--lighting", default="Studio Key")
    a = ap.parse_args()
    out = Path(a.out); out.mkdir(parents=True, exist_ok=True)
    if a.hair_meta:
        if a.sids or not a.initial_style or a.no_fit or a.max_hair < 2 or a.strands < 1:
            ap.error("--hair-meta needs --initial-style, positive strands and at least two trials, without subject IDs")
        return fit_cached_groom(a, out.resolve())
    if not a.sids:
        ap.error("Provide subject IDs or --hair-meta")
    ed = Editor(out / "editor")
    allres = {}
    try:
        for sid in a.sids:
            sout = out / sid; sout.mkdir(exist_ok=True)
            F = Fitter(ed, sout)
            r = {"build": ed.build(sid)}
            ed.apply("render.lighting", name=a.lighting)
            ed.apply("face.expression", name="Neutral", intensity=1.0)   # identity evidence at a controlled expression
            st = ed.call("photo.status")
            meta_file = st.get("meta")
            meta = json.loads(Path(meta_file).read_text()) if meta_file else {}
            r["meta"] = meta_file
            r["facial_hair_photo"] = meta.get("facial_hair")
            photo = cv2.imread(str(subject_dir(sid) / "front.png"))
            t0 = time.time()
            if not a.no_fit:
                r["beard"] = F.fit_beard(sid, meta, photo, a.max_beard)
                r["hair"] = F.fit_hair(sid, meta_file, meta, a.max_hair)
                r["hair_colour"] = F.fit_hair_colour(sid, photo, a.max_hair_colour)
            r["fit_seconds"] = round(time.time() - t0, 1)
            # final evidence: portrait, hair views, skin numbers
            fin = F.portrait(f"{sid}_final")
            r["final_mouth_open"] = mouth_open(fin)
            r["final_beard_regions"] = beard_regions(fin)
            r["final_beard_err"] = beard_err(beard_regions(photo) if (meta.get("facial_hair") or {}).get("detected") else
                                             {k: 0.0 for k in BEARD_REGIONS}, r["final_beard_regions"])
            sp, _ = ae.skin_regions(photo)
            sr, _ = ae.skin_regions(fin)
            r["skin"] = ae.compare_regions(sp, sr) if sp and sr else None
            fr, sd = F.hair_views(f"{sid}_final")
            r["final_hair"] = hs.score({"front": (meta.get("hair_photo") or {}).get("front"),
                                        "sides": [meta["hair_photo"][k] for k in ("left", "right") if k in meta.get("hair_photo", {})]},
                                       hs.metrics(fr, [sd]))
            r["state"] = {"beard": ed.state().get("beard"), "hair_spec": ed.state().get("hair", {}).get("spec"),
                          "hair_visible": ed.state().get("hair", {}).get("visible")}
            allres[sid] = r
            (out / "fit.json").write_text(json.dumps(allres, indent=1, default=str))
            sk = (r.get("skin") or {}).get("mean", {})
            print(sid, "beard err", r.get("final_beard_err"), "hair", (r.get("final_hair") or {}).get("total"),
                  "skin dE00", sk.get("dE00"), flush=True)
    finally:
        ed.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
