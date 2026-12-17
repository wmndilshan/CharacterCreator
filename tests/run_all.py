#!/usr/bin/env python3
"""Regression runner (Windows and Linux): native unit tests, then every GUI suite in sequence (one GPU), recording
exit status, the suite's own PASS/FAIL line and duration -> artifacts/tests/regression/<suite>.log + summary.tsv/json.

Results are classified honestly:
    PASS     suite exited 0 and printed PASS
    FAIL     suite printed FAIL or exited non-zero
    BLOCKED  a prerequisite is missing (editor binary, assets, Node agent build); the suite was not run
    ERROR    the suite crashed or timed out without a verdict

usage: python tests/run_all.py [suite ...]        (default: all)
"""
from __future__ import annotations

import json
import os
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import cc_testenv  # noqa: E402

ROOT = cc_testenv.ROOT
OUT = os.environ.get("OUT", os.path.join(ROOT, "artifacts", "tests", "regression"))
PY = sys.executable
BIN_DIR = os.path.dirname(cc_testenv.editor_bin())
EXE = ".exe" if cc_testenv.IS_WINDOWS else ""


def native(name):
    return [os.path.join(BIN_DIR, name + EXE)]


def py(script, *args):
    return [PY, os.path.join(ROOT, "tests", script), *args]


SUITES = [
    ("timeline_math", native("timeline_math_test"), ["native"]),
    ("platform", native("platform_test"), ["native"]),
    ("manual_groom", native("manual_groom_test"), ["native"]),
    ("groom_expr", native("groom_expr_test"), ["native"]),
    ("internal_api", py("test_internal_api.py"), ["editor", "assets"]),
    ("studio", py("test_studio.py"), ["editor", "assets"]),
    ("animation_ui", py("test_animation_ui.py"), ["editor", "assets"]),
    ("face_mesh_girl", py("test_face_mesh.py", "girl"), ["editor", "assets"]),
    ("face_mesh_face5", py("test_face_mesh.py", "face5"), ["editor", "assets"]),
    ("feature_editor", py("test_feature_editor.py"), ["editor", "assets"]),
    ("animation", py("test_animation.py"), ["editor", "assets"]),
    ("previews", py("test_previews.py"), ["editor", "assets"]),
    ("accessories", py("test_accessories.py", "girl"), ["editor", "assets"]),
    ("pose_hd", py("test_pose_hd.py"), ["editor", "assets"]),
    ("garment", py("test_garment.py"), ["editor", "assets"]),
    ("capture", py("test_capture.py"), ["editor", "assets"]),
    ("hair_builder", py("test_hair_builder.py"), ["editor", "assets"]),
    ("manual_groom_e2e", py("test_manual_groom.py"), ["editor", "assets"]),
    ("groom_expression_e2e", py("test_groom_expression.py"), ["editor", "assets"]),
]


def missing_prereqs(reqs, cmd):
    why = []
    if "native" in reqs and not os.path.exists(cmd[0]):
        why.append(f"{os.path.basename(cmd[0])} not built")
    if "editor" in reqs and not os.path.exists(cc_testenv.editor_bin()):
        why.append("editor not built")
    if "assets" in reqs and not os.path.exists(cc_testenv.asset("heads/girl_ohp_head.obj")):
        why.append("runtime assets not found (FB_ASSET_ROOT / ../CharacterCreatorAssets)")
    return why


def verdict(rc, log):
    """Suites end with "PASS n/m" / "FAIL n/m"; timeline_math prints {"pass": n, "fail": m}; platform_test prints
    "platform_test: OK". Anything else with a non-zero exit is an ERROR (crash, timeout, missing verdict)."""
    lines = [l.strip() for l in log.splitlines() if l.strip()]
    for l in reversed(lines):
        if l.startswith('{"pass"'):
            try:
                j = json.loads(l)
                return ("PASS" if j.get("fail", 1) == 0 and rc == 0 else "FAIL"), l
            except ValueError:
                break
        if l.startswith("PASS"):
            return ("PASS" if rc == 0 else "FAIL"), l
        if l.startswith("FAIL") or l.endswith(": FAILED") or "FAILED (" in l:
            return "FAIL", l
        if l.endswith(": OK") or l.endswith(": all checks passed"):   # native tests' verdict lines (groom_expr_test)
            return ("PASS" if rc == 0 else "FAIL"), l
    return "ERROR", (lines[-1] if lines else "") + f" [exit {rc}, no verdict line]"


def main(argv):
    if any(a in ("-h", "--help") for a in argv):
        print("usage: run_all.py [suite ...]\n\nRuns every suite, or only the named ones. Suites:")
        for name, _cmd, reqs in SUITES:
            print(f"  {name:<18} {','.join(reqs)}")
        return 0
    want = set(argv)
    unknown = want - {name for name, _cmd, _reqs in SUITES}
    if unknown:
        print("unknown suite(s): " + ", ".join(sorted(unknown)) + " (see --help)")
        return 2
    os.makedirs(OUT, exist_ok=True)
    rows = []
    for name, cmd, reqs in SUITES:
        if want and name not in want:
            continue
        why = missing_prereqs(reqs, cmd)
        if why:
            rows.append({"suite": name, "result": "BLOCKED", "detail": "; ".join(why), "rc": None, "seconds": 0})
            print(f"BLOCKED {name}: {'; '.join(why)}", flush=True)
            continue
        t0 = time.time()
        log_path = os.path.join(OUT, name + ".log")
        try:
            p = subprocess.run(cmd, cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=3600,
                               text=True, encoding="utf-8", errors="replace")
            rc, log = p.returncode, p.stdout
        except subprocess.TimeoutExpired as ex:
            rc, log = -9, (ex.stdout or "") + "\n[run_all] TIMEOUT after 3600 s"
        open(log_path, "w", encoding="utf-8").write(log)
        res, detail = verdict(rc, log)
        rows.append({"suite": name, "result": res, "detail": detail, "rc": rc, "seconds": round(time.time() - t0, 1)})
        print(f"{res:7} {name} ({rows[-1]['seconds']} s) {detail}", flush=True)
    with open(os.path.join(OUT, "summary.tsv"), "w", encoding="utf-8") as f:
        for r in rows:
            f.write(f"{r['suite']}\t{r['result']}\t{r['rc']}\t{r['seconds']}s\t{r['detail']}\n")
    json.dump({"platform": sys.platform, "editor": cc_testenv.editor_bin(), "suites": rows},
              open(os.path.join(OUT, "summary.json"), "w"), indent=1)
    counts = {k: sum(r["result"] == k for r in rows) for k in ("PASS", "FAIL", "BLOCKED", "ERROR")}
    print("summary:", counts)
    return 0 if counts["FAIL"] == 0 and counts["ERROR"] == 0 else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
