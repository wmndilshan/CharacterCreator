#!/usr/bin/env python3
"""Appearance integration in the native editor (needs the built editor and the local subject photos; skipped, not
failed, without the photos):

  * photo build of S7 applies the photo layers: beard from the coverage map (photoCoverage 1, hairs > 0), short-hair
    groom from the hair measurements (taper, curl), hair visible
  * colour debug stages and both display mappings are selectable and reported
  * hair.set_region edits real spec fields, range-checked; history.undo restores them
  * face.beard density changes the rebuilt strand count; undo restores it
  * project save -> build a different subject (S6: bald, light stubble) -> project load restores S7's beard map,
    photo coverage and regional groom
  * GLB export (mode 0, no research geometry) still succeeds

-> exit 0 when every check passes. Run: python tests/test_appearance_editor.py
"""
import json, os, sys, time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools" / "appearance"))

checks = []


def check(name, ok, detail=None):
    checks.append({"name": name, "pass": bool(ok), "detail": detail})
    print(("ok   " if ok else "FAIL ") + name + ("" if ok else f"  {json.dumps(detail, default=str)[:400]}"), flush=True)


def main():
    from editor_session import Editor, subject_dir
    if not all((subject_dir(s) / f).exists() for s in ("S7", "S6") for f in ("front.png", "side_a.png", "side_b.png")):
        print("skip: the local subject photos are not present")
        return 0
    out = ROOT / "artifacts" / "appearance" / "test_editor"
    proj = out / "project"
    ed = Editor(out / "editor")
    try:
        b = ed.build("S7")
        check("S7 build completed", b.get("ok", b.get("completed")), b)
        time.sleep(3)
        st = ed.state()
        bd, hs = st.get("beard", {}), st.get("hair", {})
        check("photo beard applied (enabled, photoCoverage 1, strands built)",
              bd.get("enabled") and abs(bd.get("photoCoverage", 0) - 1) < 1e-3 and (bd.get("hairs") or 0) > 500, bd)
        sp = hs.get("spec", {})
        check("short-hair groom from the measurements (taper, curly top, short sides)",
              sp.get("taper", 0) > 0 and sp.get("curlPattern", 1) >= 2.5 and sp.get("lengthSideCm", 99) < 5 and hs.get("visible") is not False,
              {k: sp.get(k) for k in ("name", "taper", "curlPattern", "lengthTopCm", "lengthSideCm")})

        stages = {}
        for stg in ("albedo", "graded_albedo", "irradiance", "pre_tonemap", "final"):
            r = ed.apply("render.debug_view", stage=stg)
            stages[stg] = r.get("render_mode")
        check("colour debug stages selectable", stages == {"albedo": 7, "graded_albedo": 30, "irradiance": 31, "pre_tonemap": 32, "final": 0}, stages)
        ed.apply("render.colour", tone_map="legacy")
        f1 = json.dumps(ed.call("cmd.apply", op="render.features", args={}, timeout_ms=60000))
        ed.apply("render.colour", tone_map="calibrated")
        f2 = json.dumps(ed.call("cmd.apply", op="render.features", args={}, timeout_ms=60000))
        check("display mapping switch reported (legacy / calibrated)", "legacy" in f1 and "calibrated" in f2 and f1 != f2)

        before = ed.state()["hair"]["spec"]
        ed.apply("hair.set_region", top={"length_cm": 6.0, "volume": 0.9}, sides={"taper": 0.8})
        ed.call("studio.wait_for_idle", timeout_ms=300000)
        after = ed.state()["hair"]["spec"]
        check("hair.set_region edits the spec fields", abs(after["lengthTopCm"] - 6.0) < 1e-3 and abs(after["crownVolume"] - 0.9) < 1e-3
              and abs(after["taper"] - 0.8) < 1e-3, {k: after.get(k) for k in ("lengthTopCm", "crownVolume", "taper")})
        try:
            ed.apply("hair.set_region", sides={"taper": 3.0})
            check("hair.set_region rejects out-of-range values", False, "accepted taper 3.0")
        except Exception as e:
            check("hair.set_region rejects out-of-range values", "range" in str(e).lower() or "OUT_OF_RANGE" in str(e), str(e)[:200])
        ed.apply("history.undo")
        ed.call("studio.wait_for_idle", timeout_ms=300000)
        und = ed.state()["hair"]["spec"]
        check("undo restores the hair regions", abs(und["lengthTopCm"] - before["lengthTopCm"]) < 1e-3 and abs(und["taper"] - before["taper"]) < 1e-3,
              {k: (before.get(k), und.get(k)) for k in ("lengthTopCm", "taper", "crownVolume")})

        b0 = ed.state()["beard"]
        h0, d0 = b0["hairs"], b0["density"]
        ed.apply("face.beard", values={"density": 1.6})
        time.sleep(2.5)
        h1 = ed.state()["beard"]["hairs"]
        check("beard density rebuilds more strands from the map", h1 > h0 * 1.2, [h0, h1])
        ed.apply("history.undo")
        time.sleep(2.5)
        h2 = ed.state()["beard"]
        check("undo restores the beard density", abs(h2["density"] - d0) < 1e-4 and abs(h2["hairs"] - h0) <= max(5, 0.02 * h0),
              [d0, h2.get("density"), h0, h2.get("hairs")])

        saved = ed.state()
        t_save = time.time() - 2.0
        r = ed.call("studio.save_project", dir=str(proj))
        # the project dir is kept from earlier runs on purpose: saving over an existing project must rewrite it
        # (a stale bundle from a previous run must not pass this check)
        cov_dst, meta_dst = proj / "photo_head" / "beard_coverage.png", proj / "photo_head" / "character_meta.json"
        src_meta = json.loads(Path(ed.call("photo.status")["meta"]).read_text())
        cov_src = Path((src_meta.get("facial_hair") or {}).get("beard_coverage_png", ""))
        fresh = meta_dst.exists() and meta_dst.stat().st_mtime >= t_save and cov_dst.exists() and cov_src.is_file() \
            and cov_dst.read_bytes() == cov_src.read_bytes()
        check("project saved with the photo head and its facial-hair maps (rewritten over an existing project)",
              fresh and (proj / "character.json").exists(),
              {"files": r.get("files"), "meta_mtime_ok": meta_dst.exists() and meta_dst.stat().st_mtime >= t_save})

        ed.build("S6")
        time.sleep(3)
        s6 = ed.state()
        check("S6 build: bald photo hides the hair", s6["hair"].get("visible") is False, s6["hair"].get("visible"))
        check("S6 build: light stubble only (short, sparse)", s6["beard"].get("enabled") and s6["beard"].get("lengthMm", 99) <= 1.5
              and (s6["beard"].get("hairs") or 0) < saved["beard"]["hairs"], {k: s6["beard"].get(k) for k in ("enabled", "lengthMm", "hairs")})

        ed.call("studio.load_project", dir=str(proj))
        ed.call("studio.wait_for_idle", timeout_ms=600000)
        time.sleep(6)
        ld = ed.state()
        check("reload restores the beard map and photo coverage",
              ld["beard"].get("enabled") and abs(ld["beard"].get("photoCoverage", 0) - 1) < 1e-3
              and abs(ld["beard"].get("hairs", 0) - saved["beard"]["hairs"]) <= max(10, 0.03 * saved["beard"]["hairs"]),
              [saved["beard"].get("hairs"), ld["beard"].get("hairs"), ld["beard"].get("photoCoverage")])
        check("reload restores the regional groom", all(abs(ld["hair"]["spec"].get(k, -1) - saved["hair"]["spec"].get(k, -2)) < 1e-3
                                                         for k in ("taper", "crownVolume", "sideVolume", "lengthTopCm", "curlPattern"))
              and ld["hair"].get("visible") is not False,
              {k: (saved["hair"]["spec"].get(k), ld["hair"]["spec"].get(k)) for k in ("taper", "crownVolume", "lengthTopCm")})

        g = ed.call("cmd.export_glb", mode=0)
        check("GLB export (mode 0) still succeeds", (g.get("bytes") or 0) > 0, g)
    finally:
        ed.close()
    n = sum(c["pass"] for c in checks)
    print(f"\n{n}/{len(checks)} passed")
    (out / "report.json").write_text(json.dumps(checks, indent=1, default=str))
    return 0 if n == len(checks) else 1


if __name__ == "__main__":
    sys.exit(main())
