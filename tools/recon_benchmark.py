#!/usr/bin/env python3
"""Six-subject (or any) reconstruction benchmark: fit variants per subject, score each with tools/identity_eval.py.

    recon_benchmark.py <work_dir> NAME=SUBJECT_DIR:GENDER [...] [--variants baseline,mv,mvc] [--force]

SUBJECT_DIR holds front.png, side_a.png, side_b.png (and optionally back.png). Nothing is written into it: per subject
the observation folder (BiSeNet parsing + alignment points) and every fit go to <work_dir>/<NAME>/.

variants
  baseline  the bridge's photo.build path before this work: front + side photos, no alignment folder
            (the side photos only feed the legacy single-PC depth hint)
  mv        + the multi-view stage (profile points and profile silhouette); face-outline and cranium stages off
  full      + the front face-outline stage (cheek / jaw silhouette) and the cranium silhouette stage (head outline
            above the brows, front camera refined)

Writes <work_dir>/benchmark.json and benchmark.md (one table, the evaluator's summary per subject and variant) and
times every step. Subject photos stay where they are; the work dir must be git-ignored (artifacts/ is).
"""
import argparse, json, os, subprocess, sys, time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
PY = sys.executable
sys.path.insert(0, str(ROOT / "tools"))


def run(args, env=None, log=None):
    t = time.time()
    e = dict(os.environ, MPLCONFIGDIR=os.environ.get("TEMP", "/tmp"), PYTHONUTF8="1", **(env or {}))
    p = subprocess.run([PY] + [str(a) for a in args], cwd=ROOT, env=e, capture_output=True, text=True, encoding="utf-8", errors="replace")
    if log:
        Path(log).write_text(p.stdout + "\n--- stderr ---\n" + p.stderr, encoding="utf-8")
    if p.returncode != 0:
        raise RuntimeError(f"{args[0]} exited {p.returncode}: {p.stderr[-800:]}")
    return time.time() - t


def prepare(sdir: Path, wd: Path, force: bool) -> dict:
    al = wd / "align"
    if (al / "alignment.json").exists() and not force:
        return {"cached": True}
    views = [f"front={sdir / 'front.png'}", f"left={sdir / 'side_a.png'}", f"right={sdir / 'side_b.png'}"]
    if (sdir / "back.png").exists():
        views.append(f"back={sdir / 'back.png'}")
    t1 = run([ROOT / "pipeline/prepare_photo_views.py", al] + views, log=wd / "prepare.log")
    t2 = run([ROOT / "pipeline/photo_points.py", al], log=wd / "points.log")
    return {"prepare_s": t1, "points_s": t2}


def fit(sdir: Path, wd: Path, gender: str, variant: str) -> float:
    out = wd / variant
    args = [ROOT / "pipeline/photo_to_character.py", "--front", sdir / "front.png", "--left", sdir / "side_a.png",
            "--right", sdir / "side_b.png", "--gender", gender, "--ears", "flame", "--scan-detail", "off", "--out", out]
    env = {"FB_PHOTO_AUTO_ALIGN": "0"}
    if variant != "baseline":
        args += ["--alignment-dir", wd / "align"]
    if variant == "mv":
        env["FB_CRANIUM_FIT"] = "0"
        env["FB_FACE_OUTLINE_FIT"] = "0"
    return run(args, env=env, log=wd / f"{variant}.log")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("work_dir")
    ap.add_argument("subjects", nargs="+", help="NAME=SUBJECT_DIR:GENDER")
    ap.add_argument("--variants", default="baseline,mv,full")
    ap.add_argument("--force", action="store_true")
    ap.add_argument("--rescore", action="store_true", help="score the existing fits again (evaluator changed), no fitting")
    a = ap.parse_args()
    import identity_eval as ie
    work = Path(a.work_dir)
    res = json.loads((work / "benchmark.json").read_text()) if (work / "benchmark.json").exists() else {}
    for spec in a.subjects:
        name, rest = spec.split("=", 1)
        sdir, gender = rest.rsplit(":", 1)
        sdir, wd = Path(sdir), work / name
        wd.mkdir(parents=True, exist_ok=True)
        r = res.setdefault(name, {"gender": gender})
        if not a.rescore:
            r["prepare"] = prepare(sdir, wd, a.force)
        for v in a.variants.split(","):
            t = r.get(v, {}).get("fit_s", 0.0) if a.rescore else fit(sdir, wd, gender, v)
            meta = json.loads((wd / v / "character_meta.json").read_text())
            ev = ie.evaluate(wd / v, wd / "align")
            (wd / v / "eval.json").write_text(json.dumps(ev, indent=1))
            r[v] = {"fit_s": t, "summary": ev["summary"], "lmk_rms_px_fitter": meta.get("lmk_rms_px"),
                    "multiview": meta.get("multiview")}
            print(name, v, f"{t:.0f}s", json.dumps(ev["summary"]), flush=True)
        (work / "benchmark.json").write_text(json.dumps(res, indent=1))
    write_md(work, res)


COLS = [("front_lmk_rms_iod", "front lmk RMS /IOD"), ("front_jaw_rms_iod", "jaw RMS /IOD"),
        ("front_outline_mean_iod", "face outline /IOD"), ("front_width_err_pct", "width err %"),
        ("left_contour_mean_fh", "L profile /FH"), ("right_contour_mean_fh", "R profile /FH"),
        ("left_cranium_skin_mean_fh", "L cranium /FH"), ("right_cranium_skin_mean_fh", "R cranium /FH"),
        ("left_cranium_hair_out_fh", "L skull out of hair /FH"), ("right_cranium_hair_out_fh", "R skull out of hair /FH")]


def write_md(work: Path, res: dict):
    lines = ["| subject | variant | " + " | ".join(c[1] for c in COLS) + " | fit s |", "|" + "---|" * (len(COLS) + 3)]
    for name, r in res.items():
        for v in ("baseline", "mv", "full"):
            if v not in r:
                continue
            s = r[v]["summary"]
            cells = [("-" if s.get(k) is None else (f"{s[k]:+.1f}" if k.endswith("pct") else f"{s[k]:.3f}")) for k, _ in COLS]
            lines.append(f"| {name} | {v} | " + " | ".join(cells) + f" | {r[v]['fit_s']:.0f} |")
    (work / "benchmark.md").write_text("\n".join(lines) + "\n", encoding="utf-8")
    print("\n".join(lines))


if __name__ == "__main__":
    main()
