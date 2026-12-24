#!/usr/bin/env python3
"""Focused end-to-end verification of procedural-to-manual groom conversion.

Loads the validated hairline-fix baseline project, converts it with
``groom.begin(from="style", reset=True)``, verifies:
  1. Exact ``hair_cli --audit-project`` geometry gates (zero scalp penetrations,
     zero ear-pinna crossings, zero ear roots, zero invalid segments,
     non-negative root clearance).
  2. Manual editing operations (guide list, sculpt comb, live GPU preview,
     mask paint, full regenerate).
  3. Save/reload parity and exit back to procedural hairstyle switching.
"""
import json
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools" / "appearance"))
from editor_session import Editor

BASELINE_PROJECT = ROOT / "artifacts" / "hairline_fix" / "after" / "project"
OUT = ROOT / "artifacts" / "tests" / "manual_conversion"
HAIR_CLI = ROOT / "app" / "build" / "bin" / "hair_cli"
HEAD_OBJ = ROOT / "artifacts" / "hair_fit" / "input" / "head.obj"


def main():
    if not BASELINE_PROJECT.exists() or not HEAD_OBJ.exists():
        print("SKIP: baseline project or head.obj not present")
        return 0
    OUT.mkdir(parents=True, exist_ok=True)
    proj_dir = OUT / "project"
    audit_json = OUT / "audit.json"
    cfg = json.loads((ROOT / "artifacts" / "hair_fit" / "run" / "report.json").read_text())

    ed = Editor(OUT / "editor", ["--allow-research-assets"])

    def idle():
        ed.call("studio.wait_for_idle", timeout_ms=300000)

    try:
        ed.call("session.open", client="manual_conversion_test", lock_input=True)
        ed.call("studio.load_project", dir=str(BASELINE_PROJECT.resolve()), timeout_ms=180000)
        idle()
        ed.apply("body.enable", on=False)
        idle()
        ed.camera(**cfg["camera"], settle=0.6)
        idle()

        # Convert procedural style to editable manual groom
        ed.apply("groom.begin", **{"from": "style", "reset": True})
        idle()
        gs = ed.apply("groom.state")
        build = gs["build"]
        assert gs["manual"] is True, "manual mode did not activate"
        assert build["strands"] > 10000, f"too few strands: {build['strands']}"
        assert build["penetrating_points"] == 0, f"build reported penetrations: {build}"
        assert build["min_root_clearance_mm"] >= 0.0, f"negative root clearance: {build}"
        ed.call("studio.save_project", dir=str(proj_dir.resolve()), timeout_ms=180000)

        # Manual editing: guide list, sculpt comb + live preview, mask paint, regenerate
        guides = ed.apply("groom.guide.list")
        assert len(guides.get("guides", [])) > 10, f"unexpected guide count: {guides}"
        ed.apply(
            "groom.guide.sculpt",
            brush="comb",
            center={"az_deg": 180, "el_deg": 20},
            radius_cm=6.0,
            strength=0.6,
            direction="left",
            distance_cm=3.0,
            regenerate=False,
        )
        pv = ed.apply("groom.preview")
        assert pv.get("preview_valid") is True, f"live GPU preview invalid: {pv}"
        ed.apply("groom.guide.move_cv", id=0, cv=8, delta_cm=[0.0, 0.5, 0.0], regenerate=False)
        ed.apply("groom.generate")
        idle()
        ed.apply("groom.mask.paint", center={"az_deg": 0, "el_deg": 45}, radius_cm=2.0, mode="erase", regenerate=False)
        ed.apply("groom.generate")
        idle()

        # Exit back to procedural & switch style
        ed.apply("groom.exit")
        idle()
        assert ed.state()["hair"]["groom"]["manual"] is False
        ed.apply("hair.style", style="bob_bangs")
        idle()
        assert ed.state()["hair"]["spec"]["name"] == "bob_bangs"
        assert ed.state()["hair"]["strands"] > 0

        # Reload saved manual project and verify exact state
        ed.call("studio.load_project", dir=str(proj_dir.resolve()), timeout_ms=180000)
        idle()
        gs_reload = ed.apply("groom.state")
        assert gs_reload["manual"] is True
        assert gs_reload["build"]["strands"] == build["strands"], (
            gs_reload["build"]["strands"],
            build["strands"],
        )
        assert gs_reload["build"]["penetrating_points"] == 0
    finally:
        ed.close()

    # Exact independent hair_cli audit on the converted manual groom
    cmd = [
        str(HAIR_CLI),
        "--head",
        str(HEAD_OBJ),
        "--audit-project",
        str(proj_dir),
        "--audit-json",
        str(audit_json),
    ]
    res = subprocess.run(cmd, check=True, capture_output=True, text=True)
    audit = json.loads(audit_json.read_text())
    print("MANUAL_CONVERSION_AUDIT:", json.dumps(audit, indent=2))
    assert audit["penetrating"] == 0, audit
    assert audit["ear_pinna"] == 0, audit
    assert audit["ear_roots"] == 0, audit
    assert audit["invalid_segments"] == 0, audit
    assert audit["min_root_mm"] >= 0.0, audit
    print("PASS test_manual_conversion")
    return 0


if __name__ == "__main__":
    sys.exit(main())
