"""pytest collection allowlist for CharacterCreator.

pytest imports every file it collects. Most files under tests/ are standalone drivers (native editor launchers,
benchmarks, CLI tools); importing one must never be what a test command does. Only the modules in PYTEST_MODULES
are collected, wherever pytest is pointed (`pytest`, `pytest .`, `pytest tests/`, or a driver named explicitly); every
other Python file is ignored. Add a module here only after checking it has no import-time side effects
(tests/test_test_safety.py checks the listed ones)."""
from pathlib import Path

import pytest

TESTS = Path(__file__).resolve().parent / "tests"
PYTEST_MODULES = frozenset({
    "test_agent_design_loop.py",
    "test_appearance.py",
    "test_aux_views.py",
    "test_hair_envelope.py",
    "test_hairline_continuity.py",
    "test_identity_fusion.py",
    "test_identity_prior.py",
    "test_numerics.py",
    "test_photo_beard.py",
    "test_skin_generate.py",
    "test_skin_clean.py",
    "test_skin_regions.py",
    "test_photo_warp.py",
    "test_ear_surface.py",
    "test_profile_refine.py",
    "test_photo_dense.py",
    "test_photo_expression.py",
    "test_photo_hair_ears.py",
    "test_photo_around.py",
    "test_photo_observations.py",
    "test_photo_orbit.py",
    "test_photo_stereo.py",
    "test_photo_view.py",
    "test_profile_gate.py",
    "test_profile_observations.py",
    "test_profile_routing.py",
    "test_landmark_embedding.py",
    "test_profile_silhouette.py",
    "test_reconstruction_fit.py",
    "test_test_safety.py",
})


def allowed(path) -> bool:
    p = Path(path)
    return p.parent.resolve() == TESTS and p.name in PYTEST_MODULES


def pytest_ignore_collect(collection_path, config):
    """directory and discovery runs: never even look at a non-allowlisted Python file"""
    p = Path(collection_path)
    if p.suffix == ".py" and p.name != "conftest.py":
        return not allowed(p)
    return None


class _DriverSkip(pytest.Item):
    def runtest(self):
        pytest.skip(f"{self.path.name} is a standalone driver, not a pytest module: run it with python "
                    f"(docs/testing.md); it was not imported")


class _NotImported(pytest.File):
    """stands in for a driver named explicitly on the command line (pytest bypasses ignore hooks for those):
    reports one skipped item and never imports the file"""
    def collect(self):
        yield _DriverSkip.from_parent(self, name="not_collected")


def pytest_pycollect_makemodule(module_path, parent):
    if not allowed(module_path):
        return _NotImported.from_parent(parent, path=Path(module_path))
    return None
