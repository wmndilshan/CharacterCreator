#!/usr/bin/env python3
"""Photo dialog after a build, in the native editor, without running the photo builder.

Each fixture is an existing build (character_meta.json + its files), copied into the output directory and loaded with
--from-photo-meta. The driver opens "Build Human from Photo" like a user (Character menu) and checks, from the
editor's own state (studio.get_state photo.status / photo.dialog) and a screenshot:
  - the headline and every detail line the dialog draws (data binding; the UI tree does not list wrapped text);
  - nothing in the dialog is hidden: window_scroll_max_y == 0 at its fitted size, inside the viewport;
  - the details box sits between the headline and the Generate button, inside the window, without overlap;
  - long details scroll inside the capped box instead of growing the dialog;
  - a front-only build shows no details box;
  - the editable path fields are not overwritten by a loaded build.
It never writes artifacts/photo_builds/ (a build there replaces the user's last photo character).

usage: test_photo_dialog.py <out_dir> <build_dir>[=name] ...     (name defaults to the build directory's name)
       test_photo_dialog.py <out_dir> --bridge-build <front> <left> <right> [--prior <identity_prior.json>]
The second form runs ONE real photo.build through the bridge, with CC_PHOTO_BUILD_DIR pointing inside <out_dir> (the
shared studio_photo folder is hashed before and after and must not change). It checks the result the dialog shows for
an assistant-started build: details, the profile slots filled with the inputs used, photo.status profile_status.
"""
import hashlib
import json
import os
import shutil
import sys
import time
from pathlib import Path

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import safe_paths

ROOT = Path(__file__).resolve().parents[1]
checks = []


def check(name, ok, detail=None):
    checks.append({"name": name, "pass": bool(ok), "detail": detail})
    print(("ok   " if ok else "FAIL ") + name + ("" if ok else "  " + json.dumps(detail, default=str)[:600]), flush=True)


def copy_fixture(src: Path, dst: Path, mutate=None) -> Path:
    dst.mkdir(parents=True)
    for f in src.iterdir():
        if f.is_file() and f.suffix.lower() in (".obj", ".mtl", ".json", ".png", ".jpg", ".npy"):
            shutil.copy2(f, dst / f.name)
    meta_p = dst / "character_meta.json"
    meta = json.loads(meta_p.read_text())
    for key in ("head_obj", "rig_json", "skin_png", "eye_png"):
        if meta.get(key):
            meta[key] = str(dst / Path(meta[key]).name)
    if isinstance(meta.get("facial_hair"), dict):
        for key in ("beard_coverage_png", "skin_provenance_png"):
            if meta["facial_hair"].get(key):
                meta["facial_hair"][key] = str(dst / Path(meta["facial_hair"][key]).name)
    if mutate:
        mutate(meta)
    meta_p.write_text(json.dumps(meta, indent=1))
    return meta_p


def long_status(meta):
    """synthetic: both profiles rejected with long, multiple reasons (exercises the scrolling details box)"""
    r1 = ("front landmark RMS 15.49 -> 17.04 px; left: residual 0.367 x face height after the fit; face moved 11.28 mm "
          "(> 4.0) - the profile outline and the front photo disagree about the nose and chin depth")
    r2 = "profile not explained by any camera (residual 1.378 x face height > 0.3)"
    meta["profile_summary"] = f"Side profiles - left: not used ({r1}); right: left out ({r2})"
    meta["profile_status"] = {"schema": "cc_profile_status_v1", "supplied": ["left", "right"], "used": [],
                              "geometry": "front_only", "views": [
        {"side": "left", "path": "/synthetic/very/long/directory/name/for/a/left/profile/photograph_left_profile.png",
         "status": "not_used", "step": "fit_check", "reason": r1, "value": None, "limit": None},
        {"side": "right", "path": "/synthetic/right.png", "status": "left_out", "step": "camera_check", "reason": r2,
         "value": 1.3778, "limit": 0.3}]}


def inside(inner, outer, tol=1.0):
    return (inner[0] >= outer[0] - tol and inner[1] >= outer[1] - tol and
            inner[0] + inner[2] <= outer[0] + outer[2] + tol and inner[1] + inner[3] <= outer[1] + outer[3] + tol)


def run_fixture(name, meta_p, out: Path, expect: dict):
    from bridge_inventory import launch
    run_dir = out / name
    run_dir.mkdir()
    p, b = launch(str(run_dir), ("--from-photo-meta", str(meta_p), "--allow-research-assets"))
    b.s.settimeout(300)
    res = {}
    try:
        b.call("session.open", client="photo-dialog-test", lock_input=True)
        b.call("studio.wait_for_idle", timeout_ms=240000)
        b.call("studio.click_control", selector={"label": "Character", "panel": "FBTopBar"})   # menu, like a user
        b.call("studio.wait_for_idle", timeout_ms=60000)
        try:
            b.call("studio.click_control", selector={"label": "Build from Photo (Headshot)..."})
            opened = True
        except Exception as e:                       # noqa: BLE001
            opened = False
            res["open_error"] = str(e)
        check(f"{name}: dialog opened from the Character menu", opened, res.get("open_error"))
        if not opened:
            return res
        for _ in range(6):                           # the dialog re-fits over a few frames
            b.call("studio.wait_for_idle", timeout_ms=60000)
            time.sleep(0.3)
        st = b.call("studio.get_state")["state"]["photo"]
        res["photo_state"] = st
        res["shot"] = b.call("studio.capture_screenshot", name=f"dialog_{name}")
        vp = b.call("studio.get_state")["state"].get("viewport") or {}
        res["viewport"] = vp
    finally:
        try:
            b.call("studio.quit")
        except Exception:                            # noqa: BLE001
            pass
        time.sleep(2)
        p.terminate()

    s, d = st.get("status") or {}, st.get("dialog") or {}
    check(f"{name}: dialog open and drawn", d.get("open") and d.get("drawn"), d)
    check(f"{name}: headline", s.get("headline") == expect["headline"], s.get("headline"))
    for line in expect.get("detail", []):
        check(f"{name}: detail line {line.strip()[:50]!r}", line in (s.get("detail") or []), s.get("detail"))
    if expect.get("no_detail"):
        check(f"{name}: no details box", not s.get("detail") and d.get("detail", [0, 0, 0, 0])[3] == 0, s.get("detail"))
    check(f"{name}: nothing hidden in the dialog (window_scroll_max_y == 0)", d.get("window_scroll_max_y", 1) <= 0.5, d)
    win, gen, head, det = d.get("window"), d.get("generate"), d.get("headline"), d.get("detail")
    check(f"{name}: Generate button inside the dialog", inside(gen, win), {"generate": gen, "window": win})
    check(f"{name}: headline inside the dialog", inside(head, win), {"headline": head, "window": win})
    disp = res.get("shot") or {}
    if disp.get("width") and disp.get("height"):
        check(f"{name}: dialog inside the editor window", inside(win, [0, 0, disp["width"], disp["height"]]),
              {"window": win, "screen": [disp["width"], disp["height"]]})
    if not expect.get("no_detail"):
        check(f"{name}: details box inside the dialog", inside(det, win), {"detail": det, "window": win})
        check(f"{name}: headline above details, details above Generate (no overlap)",
              head[1] + head[3] <= det[1] + 0.5 and det[1] + det[3] <= gen[1] + 0.5, {"h": head, "d": det, "g": gen})
        line_h = 20.0   # ImGui text line height with spacing at the editor's default font (measured)
        check(f"{name}: details box compact (<= 11 lines, <= 35 % of the editor)",
              det[3] <= 11 * line_h + 24 and det[3] <= 0.35 * (disp.get("height") or 900) + 1, det)
        if expect.get("scrolls"):
            check(f"{name}: long details scroll inside the box", d.get("detail_scroll_max_y", 0) > 0, d)
        else:
            check(f"{name}: all details visible without scrolling", d.get("detail_scroll_max_y", 1) <= 0.5, d)
    check(f"{name}: editable path fields untouched by the loaded build",
          (st.get("fields") or {}).get("left", "") == "" and (st.get("fields") or {}).get("right", "") == "", st.get("fields"))
    check(f"{name}: copy text has every detail line", all(x in (s.get("full") or "") for x in (s.get("detail") or [])))
    return res


def tree_hash(d: Path):
    if not d.exists():
        return None
    h = hashlib.sha256()
    for f in sorted(x for x in d.rglob("*") if x.is_file()):
        h.update(str(f.relative_to(d)).encode()); h.update(f.read_bytes())
    return h.hexdigest()


def bridge_build(out: Path, front: str, left: str, right: str, prior: str | None):
    from bridge_inventory import launch
    studio = ROOT / "artifacts/photo_builds/studio_photo"
    h0 = tree_hash(studio)
    build_dir = safe_paths.validate_output_dir(out / "build")
    os.environ["CC_PHOTO_BUILD_DIR"] = str(build_dir)
    if prior:
        os.environ["CC_IDENTITY_PRIOR"] = prior        # deterministic, avoids the memory-sensitive MICA step
    run_dir = out / "bridge"
    run_dir.mkdir()
    p, b = launch(str(run_dir))
    b.s.settimeout(600)
    res = {}
    try:
        b.call("session.open", client="photo-dialog-bridge", lock_input=True)
        b.call("studio.wait_for_idle", timeout_ms=240000)
        st0 = b.call("studio.get_state")["state"]["photo"]
        t0 = time.time()
        res["reply"] = b.call("photo.build", front=front, left=left, right=right, gender="auto")
        s = {}
        while time.time() - t0 < 480:
            s = b.call("photo.status")
            if s.get("completed") and not s.get("busy"):
                break
            time.sleep(1.0)
        res["seconds"] = round(time.time() - t0, 1)
        for _ in range(60):
            if not b.call("studio.get_state")["state"]["photo"].get("busy"):
                break
            time.sleep(1.0)
        for _ in range(6):
            b.call("studio.wait_for_idle", timeout_ms=60000)
            time.sleep(0.3)
        s = b.call("photo.status")
        st = b.call("studio.get_state")["state"]["photo"]
        res.update(status=s, photo_state=st, before=st0)
        res["shot"] = b.call("studio.capture_screenshot", name="bridge_build_dialog")
    finally:
        try:
            b.call("studio.quit")
        except Exception:                            # noqa: BLE001
            pass
        time.sleep(2)
        p.terminate()
    meta = json.loads((build_dir / "character_meta.json").read_text())
    d, ui = st.get("dialog") or {}, st.get("status") or {}
    check("bridge: build ok", s.get("ok") is True and meta.get("ok") is True, s)
    check("bridge: written to the test folder, not studio_photo", Path(s.get("meta", "")).resolve().parent == build_dir.resolve(), s.get("meta"))
    check("bridge: studio_photo unchanged (hash)", tree_hash(studio) == h0, {"before": h0})
    check("bridge: photo.status inputs + source agent", s.get("inputs") == {"front": front, "left": left, "right": right, "source": "agent"}, s.get("inputs"))
    check("bridge: photo.status profile_status equals meta", s.get("profile_status") == meta.get("profile_status") and meta.get("profile_status"), s.get("profile_status"))
    check("bridge: photo.status profiles equals meta summary", s.get("profiles") == meta.get("profile_summary"), s.get("profiles"))
    check("bridge: dialog opened with the result", d.get("open") and d.get("drawn"), d)
    check("bridge: headline", ui.get("headline") == "3D Human built from photo - left used, right left out", ui.get("headline"))
    for line in ("Left profile: used", "Right profile: left out", "    Reason: profile not explained by any camera",
                 "Geometry: front photo + left profile",
                 "Inputs (started by the assistant / bridge):", "    left: left.png", "    right: right.png"):
        check(f"bridge: detail {line.strip()!r}", line in (ui.get("detail") or []), ui.get("detail"))
    # the rejected view's residual depends on the maths thread count (1.378 at 2 threads, 4.559 at 4: no camera
    # explains it, so the rigid fit lands in different minima). The builder now pins the count (pipeline/numerics.py,
    # 1.378 at the default); the check stays "above the limit" so an explicit CC_NUM_THREADS still passes
    import re
    rv = [float(m.group(1)) for x in (ui.get("detail") or []) for m in [re.match(r"    Residual ([0-9.]+) x face height \(allowed 0\.30\)$", x)] if m]
    check("bridge: rejected view's residual shown above its 0.30 limit", len(rv) == 1 and rv[0] > 0.30, ui.get("detail"))
    check("bridge: empty profile slots now show the inputs used",
          (st.get("fields") or {}).get("left") == left and (st.get("fields") or {}).get("right") == right, st.get("fields"))
    check("bridge: nothing hidden in the dialog", d.get("window_scroll_max_y", 1) <= 0.5 and d.get("detail_scroll_max_y", 1) <= 0.5, d)
    check("bridge: details between headline and Generate",
          d["headline"][1] + d["headline"][3] <= d["detail"][1] + 0.5 and d["detail"][1] + d["detail"][3] <= d["generate"][1] + 0.5, d)
    check("bridge: head adopted from the test folder", Path(str(st.get("head"))).resolve() == (build_dir / "head.obj").resolve(), st.get("head"))
    n_obj = sum(1 for ln in open(build_dir / "head.obj") if ln.startswith("v "))
    check("bridge: editor vertex count equals the OBJ", st.get("head_vertices") == n_obj, [st.get("head_vertices"), n_obj])
    check("bridge: identity prior used", (meta.get("identity_prior") or {}).get("used") is True, meta.get("identity_prior"))
    return res


def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    if len(argv) < 2:
        print(__doc__)
        return 2
    out = safe_paths.reset_output_dir(argv[0], "test_photo_dialog")
    if argv[1] == "--bridge-build":
        if len(argv) not in (5, 7) or (len(argv) == 7 and argv[5] != "--prior"):
            print(__doc__)
            return 2
        front, left, right = (str(Path(x).resolve()) for x in argv[2:5])
        res = bridge_build(out, front, left, right, str(Path(argv[6]).resolve()) if len(argv) == 7 else None)
        n_fail = sum(not c["pass"] for c in checks)
        (out / "result.json").write_text(json.dumps({"checks": checks, "result": res}, indent=1, default=str))
        print(f"{'PASS' if not n_fail else 'FAIL'} {len(checks) - n_fail}/{len(checks)}")
        return 1 if n_fail else 0
    fixtures = []
    for a in argv[1:]:
        path, _, name = a.partition("=")
        src = Path(path).resolve()
        if not (src / "character_meta.json").is_file():
            print(f"no character_meta.json in {src}")
            return 2
        fixtures.append((name or src.name, src))
    results = {}
    for name, src in fixtures:
        meta = json.loads((src / "character_meta.json").read_text())
        mutate = long_status if name.endswith("_long") else None
        meta_p = copy_fixture(src, out / "input" / name, mutate)
        if mutate:
            meta = json.loads(meta_p.read_text())
        st = meta.get("profile_status") or {}
        has_prof = bool(meta.get("profile_summary")) or bool(st.get("views"))
        expect = {"no_detail": not has_prof}
        if not has_prof:
            expect["headline"] = "3D Human built from photo"
        exp = expect_for(name)
        expect.update(exp)
        results[name] = run_fixture(name, meta_p, out, expect)
    n_fail = sum(not c["pass"] for c in checks)
    (out / "result.json").write_text(json.dumps({"checks": checks, "results": results}, indent=1, default=str))
    print(f"{'PASS' if not n_fail else 'FAIL'} {len(checks) - n_fail}/{len(checks)}")
    return 1 if n_fail else 0


def expect_for(name):
    """expected headline / detail lines per fixture name (the builds' known profile decisions)"""
    if name.endswith("_long"):
        return {"headline": "3D Human built from photo - left not used, right left out", "scrolls": True,
                "detail": ["Left profile: not used (the profile fit was rejected)",
                           "    Residual 1.378 x face height (allowed 0.30)",
                           "Geometry: front photo only (no side profile was used)"]}
    if name.startswith("plaster_lr"):
        return {"headline": "3D Human built from photo - left used, right left out",
                "detail": ["Left profile: used", "Right profile: left out", "    Reason: profile not explained by any camera",
                           "Geometry: front photo + left profile", "Inputs (loaded build):"]}
    if name.startswith("legacy"):
        return {"headline": "3D Human built from photo - left used, right left out",
                "detail": ["Left profile: used", "Right profile: left out",
                           "    Reason: profile not explained by any camera (residual 1.378 x face height > 0.3)",
                           "Geometry: front photo + left profile", "    left: left.png", "    right: right.png"]}
    if name.startswith("mills_l"):
        return {"headline": "3D Human built from photo - left left out",
                "detail": ["Left profile: left out", "    Residual 0.917 x face height (allowed 0.30)",
                           "Geometry: front photo only (no side profile was used)"]}
    return {}


if __name__ == "__main__":
    sys.exit(main())
