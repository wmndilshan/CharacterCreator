"""Numerical execution contract of the photo builder (pipeline/numerics.py,
docs/research/numerical-reproducibility-phase7.md). Import-order behaviour is checked in fresh interpreters, because
the maths libraries read their thread settings once, when loaded. No reconstruction runs here."""
import json
import os
import subprocess
import sys
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
PIPE = ROOT / "pipeline"
sys.path.insert(0, str(PIPE))
import numerics  # noqa: E402

CLEAN = {k: v for k, v in os.environ.items() if k not in numerics.THREAD_VARS + ("CC_NUM_THREADS",)}


def run_py(code: str, **env) -> subprocess.CompletedProcess:
    e = dict(CLEAN, PYTHONPATH=str(PIPE), **env)
    return subprocess.run([sys.executable, "-c", code], env=e, capture_output=True, text=True, timeout=120)


class RequestTest(unittest.TestCase):
    def test_default_and_valid_override(self):
        self.assertEqual(numerics.requested_threads({}), numerics.DEFAULT_THREADS)
        self.assertEqual(numerics.requested_threads({"CC_NUM_THREADS": " 3 "}), 3)

    def test_invalid_override_is_an_error(self):
        for bad in ("abc", "0", "-2", "1.5", str(numerics.MAX_THREADS + 1)):
            with self.assertRaises(numerics.NumericsError, msg=bad):
                numerics.requested_threads({"CC_NUM_THREADS": bad})

    def test_child_env_carries_the_contract(self):
        e = numerics.child_env({"CC_NUM_THREADS": "3", "OMP_NUM_THREADS": "8", "PATH": "/bin"}, PYTHONUTF8=1)
        self.assertEqual([e[k] for k in numerics.THREAD_VARS], ["3"] * 3)
        self.assertEqual((e["PATH"], e["PYTHONUTF8"]), ("/bin", "1"))
        self.assertEqual(numerics.child_env({})["OPENBLAS_NUM_THREADS"], str(numerics.DEFAULT_THREADS))


class ProcessTest(unittest.TestCase):
    PROBE = ("import numerics, json; n = numerics.configure(); import numpy, scipy.linalg; "
             "print(json.dumps(numerics.report()))")

    def test_configured_before_import_is_effective(self):
        for req, want in (("", numerics.DEFAULT_THREADS), ("1", 1), ("3", 3)):
            r = run_py(self.PROBE, **({"CC_NUM_THREADS": req} if req else {}))
            self.assertEqual(r.returncode, 0, r.stderr)
            rep = json.loads(r.stdout)
            self.assertEqual(rep["schema"], "cc_numerics_v1")
            self.assertEqual(rep["requested_threads"], want)
            self.assertTrue(rep["consistent"], rep)
            self.assertTrue(rep["configured_before_import"])
            if rep["effective"]:          # Linux: both OpenBLAS copies (numpy's and scipy's) report the count
                self.assertEqual({v["threads"] for v in rep["effective"].values()}, {want})

    def test_contract_overrides_inherited_library_variables(self):
        # the editor starts the builder with whatever the shell had; CC_NUM_THREADS is the only knob
        r = run_py(self.PROBE, OMP_NUM_THREADS="4", OPENBLAS_NUM_THREADS="4")
        self.assertEqual(json.loads(r.stdout)["requested_threads"], numerics.DEFAULT_THREADS)
        self.assertTrue(json.loads(r.stdout)["consistent"])

    def test_late_configure_refused_when_strict_recorded_when_not(self):
        r = run_py("import numpy, numerics\ntry:\n numerics.configure()\nexcept numerics.NumericsError as e: print('refused')",
                   OMP_NUM_THREADS="3")
        self.assertIn("refused", r.stdout, r.stderr)
        r = run_py("import numpy, numerics, json; numerics.configure(strict=False); print(json.dumps(numerics.report()))",
                   OMP_NUM_THREADS="3")
        rep = json.loads(r.stdout)
        self.assertFalse(rep["configured_before_import"])
        self.assertFalse(rep["consistent"])                # numpy really runs 3 threads, not the requested 2

    def test_invalid_override_stops_the_builder_before_any_work(self):
        r = subprocess.run([sys.executable, str(PIPE / "photo_to_character.py"), "--help"],
                           env=dict(CLEAN, CC_NUM_THREADS="zero"), capture_output=True, text=True, timeout=120)
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("CC_NUM_THREADS", r.stderr)


class EntryPointTest(unittest.TestCase):
    # every script the editor or the builder starts as its own process applies the contract before loading numpy,
    # scipy, cv2 or torch (a later setting is ignored by those libraries)
    SCRIPTS = ("photo_to_character.py", "prepare_photo_views.py", "photo_points.py", "identity_prior.py")
    HEAVY = ("numpy", "scipy", "cv2", "torch", "onnxruntime", "mediapipe")

    def test_configure_precedes_numerical_imports(self):
        import ast
        for name in self.SCRIPTS:
            tree = ast.parse((PIPE / name).read_text())
            cfg_line, first_heavy = None, None
            for node in tree.body:                      # module level only: function-local imports run later
                if isinstance(node, (ast.Import, ast.ImportFrom)):
                    mods = [a.name for a in node.names] if isinstance(node, ast.Import) else [node.module or ""]
                    if first_heavy is None and any(m.split(".")[0] in self.HEAVY for m in mods):
                        first_heavy = node.lineno
                src = ast.unparse(node)
                if cfg_line is None and "numerics.configure(" in src:
                    cfg_line = node.lineno
            self.assertIsNotNone(cfg_line, f"{name}: no numerics.configure()")
            self.assertTrue(first_heavy is None or cfg_line < first_heavy, f"{name}: configure at {cfg_line}, numpy-class import at {first_heavy}")

    def test_safe_run_children_follow_the_contract(self):
        import safe_run
        with mock.patch.dict(os.environ, {"CC_NUM_THREADS": "3", "OMP_NUM_THREADS": "8"}):
            env = safe_run.thread_env()
        self.assertEqual([env[k] for k in numerics.THREAD_VARS], ["3"] * 3)
        with mock.patch.dict(os.environ, CLEAN, clear=True):
            self.assertEqual(safe_run.thread_env()["OMP_NUM_THREADS"], str(numerics.DEFAULT_THREADS))


class CapabilityTest(unittest.TestCase):
    def test_no_thread_query_available(self):
        # not Linux (no /proc/self/maps) or no OpenBLAS loaded: nothing effective is claimed
        with mock.patch.object(numerics, "_openblas_libs", return_value=[]):
            rep = numerics.report()
        self.assertFalse(rep["consistent"])
        self.assertNotIn("numpy_openblas", rep["effective"])

    def test_unreadable_library_is_reported_not_raised(self):
        with mock.patch.object(numerics, "_openblas_libs", return_value=["/nonexistent/libscipy_openblas64_-x.so"]):
            eff = numerics.effective_threads()
        self.assertIsNone(eff["numpy_openblas"]["threads"])


if __name__ == "__main__":
    unittest.main()
