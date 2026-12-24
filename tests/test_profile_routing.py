"""Independent profile-routing switches (pipeline/profile_routing.py, phase 10; docs/research/profile-objective-phase10.md).

Deterministic and asset-free. Covers: the defaults reproduce the pre-phase-10 decisions (every switch off = current
behaviour), value parsing and rejection of unknown values, the outline / cheek-fallback / legacy-hint / force-reject
decisions, the record a forced rejection leaves (readable by profile_observations.summary and profile_gate.status),
the unsolved stand-in for a disabled profile fit, and the builder's hook sites (each switch guards exactly the stage
it names). Builds on the scan benchmark (default output byte-identical on 21/21 rows) are in the phase-10 report."""
import importlib
import os
import re
import sys
import unittest
from pathlib import Path
from unittest import mock

import numpy as np

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "pipeline"))
import profile_observations as po  # noqa: E402

VARS = ("CC_ROUTE_OUTLINE", "CC_ROUTE_PROFILE_FIT", "CC_ROUTE_SIDE_RATIOS", "CC_ROUTE_LEGACY_HINT", "CC_ROUTE_FORCE_REJECT")


def load(**env):
    clean = {k: v for k, v in os.environ.items() if k not in VARS}
    clean.update(env)
    with mock.patch.dict(os.environ, clean, clear=True):
        import profile_routing
        return importlib.reload(profile_routing)


class Defaults(unittest.TestCase):
    def test_default_is_current_behaviour(self):
        r = load()
        self.assertTrue(r.is_default())
        self.assertEqual((r.OUTLINE, r.PROFILE_FIT, r.SIDE_RATIOS, r.LEGACY_HINT, r.FORCE_REJECT),
                         ("auto", True, True, True, False))
        p = r.provenance()
        self.assertTrue(p["default"])
        self.assertEqual(p["schema"], "cc_profile_routing_v1")

    def test_default_outline_rule_unchanged(self):
        r = load()
        # the pre-phase-10 rule decides: skipped on gated profile builds, runs otherwise
        self.assertEqual(r.outline_skip_reason(True, "profile build (CC_PROFILE_GATE)"), "profile build (CC_PROFILE_GATE)")
        self.assertEqual(r.outline_skip_reason(False, "profile build (CC_PROFILE_GATE)"), "")
        self.assertTrue(r.cheek_fallback_allowed())


class Parsing(unittest.TestCase):
    def test_values(self):
        r = load(CC_ROUTE_OUTLINE="ON", CC_ROUTE_PROFILE_FIT="0", CC_ROUTE_SIDE_RATIOS="no",
                 CC_ROUTE_LEGACY_HINT="off", CC_ROUTE_FORCE_REJECT="true")
        self.assertEqual(r.OUTLINE, "on")
        self.assertFalse(r.PROFILE_FIT)
        self.assertFalse(r.SIDE_RATIOS)
        self.assertFalse(r.LEGACY_HINT)
        self.assertTrue(r.FORCE_REJECT)
        self.assertFalse(r.is_default())
        self.assertFalse(r.provenance()["default"])

    def test_empty_means_default(self):
        self.assertTrue(load(CC_ROUTE_OUTLINE="", CC_ROUTE_PROFILE_FIT=" ").is_default())

    def test_unknown_values_raise(self):
        for k, v in (("CC_ROUTE_OUTLINE", "maybe"), ("CC_ROUTE_PROFILE_FIT", "auto"), ("CC_ROUTE_SIDE_RATIOS", "2"),
                     ("CC_ROUTE_LEGACY_HINT", "on"), ("CC_ROUTE_FORCE_REJECT", "auto")):
            with self.subTest(k=k), self.assertRaises(ValueError):
                load(**{k: v})
        load()        # leave a default module for the other tests


class Decisions(unittest.TestCase):
    def test_outline_switch_overrides_the_rule(self):
        on, off = load(CC_ROUTE_OUTLINE="on"), None
        self.assertEqual(on.outline_skip_reason(True, "rule"), "")
        self.assertTrue(on.cheek_fallback_allowed())
        off = load(CC_ROUTE_OUTLINE="off")
        self.assertIn("CC_ROUTE_OUTLINE", off.outline_skip_reason(False, "rule"))
        self.assertIn("CC_ROUTE_OUTLINE", off.outline_skip_reason(True, "rule"))
        self.assertFalse(off.cheek_fallback_allowed())
        load()

    def test_explicit_argument_wins(self):
        r = load()
        self.assertEqual(r.outline_skip_reason(True, "rule", outline="on"), "")
        self.assertFalse(r.cheek_fallback_allowed(outline="off"))

    def test_forced_rejection_record(self):
        r = load()
        rec = r.forced_rejection(po.SCHEMA)
        self.assertFalse(rec["accept"])
        s = po.summary(rec)
        self.assertFalse(s["accept"])
        self.assertIn("CC_ROUTE_FORCE_REJECT", s["reason"])
        self.assertEqual(s["confidence"], "unavailable (uncalibrated)")
        import profile_gate as pg
        st = pg.status(None, {"enabled": True, "views": {"left": {"points": s}}}, sides=("left",))
        v = [x for x in st["views"] if x["side"] == "left"][0]
        self.assertEqual(v["status"], "left_out")
        self.assertEqual(v["step"], "observation_check")
        self.assertIn("CC_ROUTE_FORCE_REJECT", v["reason"])

    def test_unsolved_keeps_the_start(self):
        r = load()
        x0 = np.arange(5.0)
        sol = r.unsolved(x0)
        np.testing.assert_array_equal(sol.x, x0)
        sol.x[0] = 99.0
        self.assertEqual(x0[0], 0.0)          # a copy: the caller may edit it without touching the start point
        self.assertEqual(sol.status, 0)
        self.assertEqual(sol.nfev, 0)


class BuilderHooks(unittest.TestCase):
    """each switch guards the stage it names in photo_to_character.py (static: a build is the benchmark's job)"""

    @classmethod
    def setUpClass(cls):
        cls.src = (ROOT / "pipeline" / "photo_to_character.py").read_text()

    def test_hooks_present(self):
        s = self.src
        self.assertIn("for _, _, spts in (side_views_data if proute.SIDE_RATIOS else []):", s)
        self.assertRegex(s, r"if not side_ratios and left_path and left_path\.exists\(\) and not obs_reports and proute\.LEGACY_HINT:")
        self.assertRegex(s, r"if proute\.PROFILE_FIT:\s+solm = least_squares\(res_mv")
        self.assertIn("proute.cheek_fallback_allowed()", s)
        self.assertRegex(s, r"outline_skip = proute\.outline_skip_reason\(bool\(pg\.ENABLED and not pg\.OUTLINE_IN_PROFILE and side_views_data\)")
        self.assertRegex(s, r"if sbgr is not None and proute\.FORCE_REJECT:\s+obs_reports\[sname\] = proute\.forced_rejection")

    def test_meta_unchanged_by_default(self):
        # the routing record is written only for non-default routing, so default metas keep their keys
        self.assertRegex(self.src, r"if not proute\.is_default\(\):[^\n]*\n\s+meta\[\"routing\"\] = proute\.provenance\(\)")

    def test_no_ground_truth_in_routing(self):
        src = (ROOT / "pipeline" / "profile_routing.py").read_text()
        for word in ("cameras.json", "gt_mesh", "gt_lmk", "_pos.npy", "oracle"):
            self.assertNotIn(word, src)


if __name__ == "__main__":
    unittest.main()
