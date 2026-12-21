"""Test-infrastructure safety (phase 5): no test command can delete sources again.

- importing any driver under tests/ has no side effects (no deletion, directory creation, copy, process launch),
  even with pytest's own argv (`pytest -q tests/`, the phase-4 incident);
- pytest collection imports only the allowlisted unit-test modules, however it is invoked: checked by running the
  real pytest in a sandbox copy with tripwire drivers, and the real drivers;
- tests/safe_paths.py refuses the repository, tests/, the project parent, home, /, symlink escapes, '..' traversal,
  empty paths and existing directories it does not own, without ever calling rmtree on them;
- the drivers that took output paths from the command line refuse protected paths before deleting anything.
Every legitimate deletion here happens inside a TemporaryDirectory."""
import hashlib
import importlib
import json
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

TESTS = Path(__file__).resolve().parent
ROOT = TESTS.parent
sys.path.insert(0, str(TESTS))
import safe_paths  # noqa: E402

sys.path.insert(0, str(ROOT))
from conftest import PYTEST_MODULES  # noqa: E402

PY = sys.executable
DRIVERS = sorted(p.name for p in TESTS.glob("*.py") if p.name not in PYTEST_MODULES and p.name not in ("conftest.py",))

IMPORT_PROBE = r"""
import importlib, json, os, sys
sys.argv = ["pytest", "-q", "tests/", "-p", "no:warnings"]          # the phase-4 command line
sys.path.insert(0, os.environ["CC_TESTS_DIR"])
BLOCK = {"os.remove", "os.rmdir", "shutil.rmtree", "os.mkdir", "os.rename", "os.symlink", "os.link", "os.truncate",
         "os.chmod", "os.chown", "os.system", "os.exec", "os.posix_spawn", "os.spawn", "os.fork", "os.kill",
         "subprocess.Popen", "shutil.copytree", "shutil.move", "socket.connect"}
WRITE = os.O_WRONLY | os.O_RDWR | os.O_CREAT | os.O_TRUNC | os.O_APPEND
active, calls = [False], []
def hook(event, args):
    if not active[0]:
        return
    bad = event in BLOCK or (event == "open" and len(args) > 2 and (
        (isinstance(args[1], str) and any(c in args[1] for c in "wax+")) or (isinstance(args[2], int) and args[2] & WRITE)))
    if bad:
        calls.append([event, [str(x) for x in args][:2]])
        raise RuntimeError("side effect at import: " + event)
sys.addaudithook(hook)
res = {}
for name in json.loads(os.environ["CC_DRIVERS"]):
    calls.clear(); active[0] = True
    try:
        importlib.import_module(name[:-3]); err = None
    except SystemExit as e:
        err = f"SystemExit {e.code}"
    except Exception as e:
        err = f"{type(e).__name__}: {e}"
    finally:
        active[0] = False
    res[name] = {"error": err, "calls": list(calls)}
print(json.dumps(res))
"""


def tree_hashes(root: Path) -> dict:
    return {str(p.relative_to(root)): hashlib.sha256(p.read_bytes()).hexdigest()
            for p in sorted(root.rglob("*")) if p.is_file() and "__pycache__" not in p.parts and ".pytest_cache" not in p.parts}


class DriverImportTest(unittest.TestCase):
    def test_importing_drivers_has_no_side_effects(self):
        """every non-pytest file under tests/ imports with the phase-4 argv and trapped filesystem/process calls"""
        env = dict(os.environ, CC_TESTS_DIR=str(TESTS), CC_DRIVERS=json.dumps(DRIVERS), PYTHONDONTWRITEBYTECODE="1")
        out = subprocess.run([PY, "-c", IMPORT_PROBE], env=env, cwd=str(ROOT), capture_output=True, text=True, timeout=300)
        self.assertEqual(out.returncode, 0, out.stderr[-2000:])
        res = json.loads(out.stdout.strip().splitlines()[-1])
        self.assertEqual(sorted(res), DRIVERS)
        offenders = {k: v for k, v in res.items() if v["calls"] or v["error"]}
        self.assertEqual(offenders, {}, "drivers with import-time side effects or failures")


class CollectionTest(unittest.TestCase):
    def sandbox(self, td: Path, real_drivers: bool) -> Path:
        repo = td / "repo"
        (repo / "tests").mkdir(parents=True)
        shutil.copy2(ROOT / "conftest.py", repo / "conftest.py")
        shutil.copy2(ROOT / "pytest.ini", repo / "pytest.ini")
        for name in PYTEST_MODULES:          # stand-ins: the real ones need FLAME assets next to the real repo
            (repo / "tests" / name).write_text("def test_ok():\n    assert True\n")
        for name in DRIVERS:
            if real_drivers:
                shutil.copy2(TESTS / name, repo / "tests" / name)
            else:
                (repo / "tests" / name).write_text(f"open({str(td / 'TRIPPED')!r}, 'a').write({name!r} + '\\n')\n")
        (repo / "tools").mkdir()
        (repo / "tools" / "subject_build_test.py").write_text(f"open({str(td / 'TRIPPED')!r}, 'a').write('tools\\n')\n")
        return repo

    COMMANDS = [[], ["."], ["tests/"], ["-q", "tests/", "-p", "no:warnings"], ["tests/test_photo_workflow.py"],
                ["tests/test_photo_workflow.py", "tests/"], ["--collect-only", "tests/"], ["tests/test_photo_workflow.py::x"],
                ["tests/bench_hair_scenes.py", "tests/ui_review.py"], ["tools/subject_build_test.py"]]

    def run_pytest(self, repo: Path, args, cwd=None):
        return subprocess.run([PY, "-m", "pytest", "-p", "no:cacheprovider", *args], cwd=str(cwd or repo),
                              capture_output=True, text=True, timeout=300, env=dict(os.environ, PYTHONDONTWRITEBYTECODE="1"))

    def test_pytest_never_imports_a_driver(self):
        """tripwire drivers: no pytest invocation (discovery, '.', tests/, explicit driver paths, node ids) imports one"""
        with tempfile.TemporaryDirectory() as t:
            td = Path(t); repo = self.sandbox(td, real_drivers=False)
            for args in self.COMMANDS:
                self.run_pytest(repo, args)
                self.assertFalse((td / "TRIPPED").exists(), f"pytest {args} imported: {(td / 'TRIPPED').read_text() if (td / 'TRIPPED').exists() else ''}")
            r = self.run_pytest(repo, ["repo/tests/"], cwd=td)          # from outside the repository
            self.assertFalse((td / "TRIPPED").exists())
            self.assertIn("passed", r.stdout)

    def test_phase4_command_on_real_drivers_deletes_nothing(self):
        """the exact phase-4 command (and collection) in a sandbox holding the real drivers: every file survives"""
        with tempfile.TemporaryDirectory() as t:
            td = Path(t); repo = self.sandbox(td, real_drivers=True)
            before = tree_hashes(repo)
            for args in (["-q", "tests/", "-p", "no:warnings"], ["--collect-only", "-q", "tests/"], ["tests/test_photo_workflow.py", "tests/"]):
                self.run_pytest(repo, args)
                self.assertEqual(tree_hashes(repo), before, f"pytest {args} changed the sandbox")
            self.assertEqual(sorted(os.listdir(td)), ["repo"])


class SafePathsTest(unittest.TestCase):
    def setUp(self):
        self._td = tempfile.TemporaryDirectory()
        self.td = Path(os.path.realpath(self._td.name))
        self.root = self.td / "approved"; self.root.mkdir()
        self.approved = (self.root,)

    def tearDown(self):
        self._td.cleanup()

    def refused(self, path, **kw):
        with mock.patch.object(safe_paths.shutil, "rmtree") as rm:
            with self.assertRaises(safe_paths.UnsafeOutputPath):
                safe_paths.reset_output_dir(path, "t", approved=kw.get("approved", self.approved), default=kw.get("default", False))
            rm.assert_not_called()

    def test_protected_locations_refused_even_if_approved(self):
        wide = (Path("/"),)                       # approving everything must still not expose these
        for p in (ROOT, TESTS, ROOT / ".git", ROOT / "pipeline", ROOT / "assets", ROOT.parent, Path.home(), Path("/")):
            self.refused(p, approved=wide, default=True)
            with self.assertRaises(safe_paths.UnsafeOutputPath):
                safe_paths.validate_output_dir(p, approved=wide)

    def test_default_roots_refuse_repository_paths(self):
        for p in (ROOT, TESTS, ROOT.parent, Path.home(), ROOT / "artifacts", ROOT / "pipeline" / "x", str(TESTS) + "/"):
            self.refused(p, approved=None, default=True)

    def test_traversal_symlink_and_empty_refused(self):
        self.refused(self.root / "x" / ".." / ".." / "escape")
        self.refused(str(self.root) + "/../outside")
        outside = self.td / "outside"; outside.mkdir(); (outside / "keep.txt").write_text("keep")
        (self.root / "link").symlink_to(outside)
        self.refused(self.root / "link")
        self.refused(self.root / "link" / "sub")
        (self.root / "repo_link").symlink_to(TESTS)
        self.refused(self.root / "repo_link", default=True)
        for p in (None, "", "   "):
            self.refused(p)
        self.refused(self.root)                   # the approved root itself is not disposable
        self.assertEqual((outside / "keep.txt").read_text(), "keep")

    def test_fresh_owned_and_empty_directories(self):
        out = safe_paths.reset_output_dir(self.root / "run1", "drv", approved=self.approved)
        self.assertTrue((out / safe_paths.MARKER).is_file())
        (out / "old.txt").write_text("old")
        out2 = safe_paths.reset_output_dir(self.root / "run1", "drv", approved=self.approved)      # its own: replaced
        self.assertEqual(out2, out); self.assertFalse((out / "old.txt").exists())
        (self.root / "empty").mkdir()
        safe_paths.reset_output_dir(self.root / "empty", "drv", approved=self.approved)
        for _ in range(3):                                                                          # idempotent
            safe_paths.reset_output_dir(self.root / "run1", "drv", approved=self.approved)
        self.assertEqual(sorted(os.listdir(self.root)), ["empty", "run1"])

    def test_existing_unowned_directory_refused_and_kept(self):
        d = self.root / "accepted_result"; d.mkdir(); (d / "result.json").write_text("{}")
        self.refused(d)
        m = self.root / "other"; m.mkdir(); (m / safe_paths.MARKER).write_text("another_driver\n"); (m / "f").write_text("x")
        self.refused(m)
        f = self.root / "afile"; f.write_text("x")
        self.refused(f, default=True)
        self.assertEqual((d / "result.json").read_text(), "{}")
        self.assertTrue((m / "f").exists() and f.exists())

    def test_failed_run_preserves_unrelated_files(self):
        sib = self.root / "previous_accepted"; sib.mkdir(); (sib / "head.obj").write_text("v 0 0 0\n")
        top = self.root / "notes.txt"; top.write_text("n")
        with self.assertRaises(RuntimeError):
            out = safe_paths.reset_output_dir(self.root / "run", "drv", approved=self.approved)
            (out / "partial.txt").write_text("p")
            raise RuntimeError("driver failed midway")
        self.assertEqual((sib / "head.obj").read_text(), "v 0 0 0\n")
        self.assertEqual(top.read_text(), "n")


class DriverCliTest(unittest.TestCase):
    """the drivers that took output paths from the command line refuse protected ones before touching anything"""

    def load(self, name):
        return importlib.import_module(name)

    def guarded(self, fn, *a):
        with mock.patch.object(shutil, "rmtree") as rm, mock.patch.object(shutil, "copytree") as cp, \
             mock.patch("subprocess.Popen") as po:
            try:
                r = fn(*a)
            except (safe_paths.UnsafeOutputPath, SystemExit) as e:
                r = e
            rm.assert_not_called(); cp.assert_not_called(); po.assert_not_called()
        return r

    def test_photo_workflow(self):
        m = self.load("test_photo_workflow")
        self.assertIsInstance(self.guarded(m.parse_args, []), SystemExit)   # missing output argument: usage only
        with tempfile.TemporaryDirectory() as obs:
            self.assertEqual(self.guarded(m.main, [obs, str(ROOT / "artifacts/tests/x")]), 2)     # no overwrite consent
            for bad in (str(TESTS), "tests/", str(ROOT), str(ROOT.parent), str(Path.home())):
                r = self.guarded(m.main, [obs, bad, "--allow-studio-photo-overwrite"])
                self.assertIsInstance(r, safe_paths.UnsafeOutputPath, bad)
        self.assertEqual(self.guarded(m.main, ["/nonexistent_obs_dir", "x", "--allow-studio-photo-overwrite"]), 2)

    def test_recon_integration_and_persistence(self):
        m = self.load("test_recon_integration")
        self.assertEqual(self.guarded(m.main, ["test_recon_integration.py"]), 2)
        r = self.guarded(m.main, ["x", "subj", "female", str(TESTS)])
        self.assertIsInstance(r, safe_paths.UnsafeOutputPath)
        p = self.load("test_photo_persistence")
        with mock.patch.object(sys, "argv", ["x", str(TESTS / "conftest.json"), "", str(TESTS)]):
            self.assertIsInstance(self.guarded(p.main), safe_paths.UnsafeOutputPath)

    def test_subject_name_is_not_a_path(self):
        for name in ("test_face_mesh", "test_accessories"):
            m = self.load(name)
            with mock.patch.object(m, "SUBJ", "../../.."), mock.patch.object(m, "OUT", str(ROOT)):
                r = self.guarded(m.main)
                self.assertIsInstance(r, SystemExit, name)

    def test_capture_drivers_refuse_protected_output(self):
        for name, argv in (("capture_head_views", ["c", "tag", "/tmp", str(ROOT)]), ("ui_review", ["u", "/tmp", str(TESTS)]),
                           ("test_assistant_launch", ["a", "/tmp", str(ROOT / "pipeline")])):
            m = self.load(name)
            self.assertEqual(self.guarded(m.main, ["only_one"]), 2, name)
            with mock.patch("os.makedirs") as mk:
                self.assertIsInstance(self.guarded(m.main, argv), safe_paths.UnsafeOutputPath, name)
                mk.assert_not_called()


if __name__ == "__main__":
    unittest.main()
