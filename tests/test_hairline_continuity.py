"""Structural hairline and temple continuity tests for procedural grooms.

Uses the native `hair_cli` binary to generate real `.fbhg` grooms and checks:
- zero empty guides (every guide owns at least one strand)
- continuous anterior temple follicle coverage below the midline hairline height
- frontal first-segment tangent continuity across x = H.C.x on side-part styles
- downward/back anatomical flow on the lower temples (no upward brow lift)
- smooth scalp-base hairline transition without boundary zero-clamping cuts
- exact anatomical safety (0 penetrating, 0 ear pinna, 0 ear roots) and determinism
"""
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import unittest

import numpy as np

ROOT = Path(__file__).resolve().parents[1]
HAIR_CLI = ROOT / "app" / "build" / "bin" / "hair_cli"
SDF_CACHE = ROOT / "cache" / "sdf"


def find_head():
    candidates = [
        ROOT / "artifacts" / "hair_fit" / "input" / "head.obj",
        ROOT.parent / "CharacterCreatorAssets" / "heads" / "girl_ohp_head.obj",
    ]
    for path in candidates:
        if path.exists():
            return path
    return None


def load_fbhg(path):
    with open(path, "rb") as f:
        assert f.read(4) == b"FBHG"
        header_len = int.from_bytes(f.read(4), "little")
        hdr = json.loads(f.read(header_len))

        def rvec(cols=1, dtype="f4"):
            n = int.from_bytes(f.read(8), "little")
            arr = np.fromfile(f, dtype, n * cols)
            return arr if cols == 1 else arr.reshape(n, cols)

        M = hdr["guide_points"]
        guide_rest = rvec(3).reshape(-1, M, 3)
        guide_rest_frame = rvec(4)
        guide_group = rvec(1, "i4")
        guide_pinned = rvec(1, "i4")
        guide_stiff = rvec(1)
        guide_local_stiff = rvec(1)
        guide_seg_len = rvec(1)
        strand_first = rvec(1, "u4")
        strand_count = rvec(1, "u4")
        strand_guide = rvec(1, "i4")
        guide_strand_begin = rvec(1, "u4")
        pos = rvec(3)
        u = rvec(1)
        g_param = rvec(1)
        strand_seed = rvec(1)
        strand_width = rvec(1)
        strand_sigma = rvec(3)
        strand_vellus = rvec(1, "u1")
        scalp_pos = rvec(3)
        scalp_nrm = rvec(3)
        scalp_flow = rvec(3)
        scalp_alpha = rvec(1)
        scalp_idx = rvec(1, "u4").reshape(-1, 3)
        tie_centers = rvec(3)
        tie_axes = rvec(3)
        tie_radii = rvec(1)
        f.read(12 + 12 + 4)  # baseSigma, hiSigma, tipLighten
        strand_highlight = rvec(1)
        strand_blunt = rvec(1, "u1")
        vert_shade = rvec(1, "u1")
        scalp_sd = rvec(1)
        scalp_aux = rvec(1)
    return dict(
        hdr=hdr,
        guide_rest=guide_rest,
        guide_group=guide_group,
        strand_first=strand_first,
        strand_count=strand_count,
        strand_guide=strand_guide,
        guide_strand_begin=guide_strand_begin,
        pos=pos,
        u=u,
        strand_vellus=strand_vellus,
        scalp_pos=scalp_pos,
        scalp_idx=scalp_idx,
        scalp_sd=scalp_sd,
        scalp_aux=scalp_aux,
    )


def head_metrics_from_obj(head_path):
    verts = []
    with open(head_path) as f:
        for line in f:
            if line.startswith("v "):
                verts.append([float(x) for x in line.split()[1:4]])
    v = np.asarray(verts, float)
    # Use the canonical hair_cli reported centre when available; otherwise bbox midpoint fallback.
    c = np.array([0.0, 0.052, -0.057]) if head_path.name == "head.obj" else (v.min(0) + v.max(0)) * 0.5
    return c, v


def parse_hair_cli_stdout(text):
    out = {}
    for line in text.splitlines():
        if line.startswith("head ") and "C=(" in line:
            part = line.split("C=(")[1].split(")")[0]
            out["C"] = np.array([float(x) for x in part.split()])
        if "penetrating=" in line and "earOcc=" in line:
            for k, val in re.findall(r"(\w+)=\s*(-?\d+(?:\.\d+)?)", line):
                if k in ("strands", "guides", "points", "vellus", "penetrating", "earOcc"):
                    out[k] = int(val)
                elif k == "minRoot":
                    out[k] = float(val)
        if "front hairline y=" in line:
            val = line.split("front hairline y=")[1].split(",")[0]
            out["front_hairline_y"] = float(val)
    return out


class HairlineContinuityTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not HAIR_CLI.exists():
            raise unittest.SkipTest(f"hair_cli not built: {HAIR_CLI}")
        cls.head = find_head()
        if cls.head is None:
            raise unittest.SkipTest("No head OBJ available for hairline continuity test")
        cls.tmp = tempfile.TemporaryDirectory()
        cls.out_dir = Path(cls.tmp.name)

    @classmethod
    def tearDownClass(cls):
        if hasattr(cls, "tmp"):
            cls.tmp.cleanup()

    def run_cli(self, style_arg, name, strands=24000):
        sub = self.out_dir / name
        sub.mkdir(parents=True, exist_ok=True)
        env = dict(os.environ, OMP_NUM_THREADS="2")
        proc = subprocess.run(
            [
                str(HAIR_CLI),
                "--head", str(self.head),
                "--style", str(style_arg),
                "--sdf-cache", str(SDF_CACHE),
                "--strands", str(strands),
                "--out", str(sub),
            ],
            env=env,
            cwd=str(ROOT),
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            check=True,
        )
        fbhg = next(sub.glob("*.fbhg"))
        return load_fbhg(fbhg), fbhg, parse_hair_cli_stdout(proc.stdout)

    def make_side_part_spec(self, filename, hairline_offset_mm=-10.0, part_offset=0.5):
        spec = dict(
            name="side_part",
            lengthTopCm=5.4,
            lengthSideCm=2.5,
            lengthBackCm=2.5,
            layering=0.4,
            hairlineOffsetMm=hairline_offset_mm,
            part="side",
            partOffset=part_offset,
            flow="fall",
            rootLift=0.45,
            bulk=0.10,
            stiffnessCm=5.0,
            clumping=0.5,
            frizz=0.05,
            flyaways=0.03,
            crownVolume=0.53,
            sideVolume=0.71,
        )
        path = self.out_dir / filename
        path.write_text(json.dumps(spec))
        return path

    def test_side_part_temple_and_hairline_continuity(self):
        spec_path = self.make_side_part_spec("side_part_neg10.json", -10.0, 0.5)
        data, fbhg, info = self.run_cli(spec_path, "side_part_1", strands=24000)

        # 1. Anatomical safety gates
        self.assertGreater(info["strands"], 15000)
        self.assertEqual(info["penetrating"], 0)
        self.assertEqual(info["earOcc"], 0)
        self.assertGreaterEqual(info["minRoot"], 0.0)

        # 2. Zero empty guides
        gsb = data["guide_strand_begin"]
        counts = np.diff(gsb)
        empty = int(np.sum(counts == 0))
        self.assertEqual(empty, 0, f"Found {empty} empty guides with 0 bound strands")

        C = info["C"]
        front_y = info["front_hairline_y"]
        sf = data["strand_first"]
        sc = data["strand_count"]
        pos = data["pos"]
        vel = data["strand_vellus"]
        reg = np.flatnonzero(vel == 0)
        roots = pos[sf[reg]]
        seg1 = pos[sf[reg] + 1] - roots
        tips = pos[sf[reg] + sc[reg] - 1]
        delta = tips - roots

        # 3. Continuous temple follicle coverage below midline frontHairlineY
        temple_mask = (
            (roots[:, 1] < front_y)
            & (np.abs(roots[:, 0] - C[0]) > 0.035)
            & (np.abs(roots[:, 0] - C[0]) < 0.060)
            & (roots[:, 2] - C[2] > 0.062)
        )
        self.assertGreater(
            int(temple_mask.sum()), 40,
            f"Expected continuous anterior temple strands below midline hairline, got {int(temple_mask.sum())}",
        )

        # 4. Frontal direction continuity across x = H.C.x on side-part style (true split is at partX > 0)
        front_band = (roots[:, 2] - C[2] > 0.082) & (roots[:, 1] >= front_y - 0.002) & (roots[:, 1] <= front_y + 0.016)
        left_bin = front_band & (roots[:, 0] - C[0] >= -0.010) & (roots[:, 0] - C[0] < 0.0)
        right_bin = front_band & (roots[:, 0] - C[0] >= 0.0) & (roots[:, 0] - C[0] < 0.010)
        self.assertGreater(int(left_bin.sum()), 10)
        self.assertGreater(int(right_bin.sum()), 10)
        d0 = seg1 / np.clip(np.linalg.norm(seg1, axis=1, keepdims=True), 1e-9, None)
        m_left = d0[left_bin].mean(0)
        m_right = d0[right_bin].mean(0)
        m_left /= np.linalg.norm(m_left)
        m_right /= np.linalg.norm(m_right)
        angle_deg = float(np.degrees(np.arccos(np.clip(m_left @ m_right, -1.0, 1.0))))
        self.assertLess(
            angle_deg, 18.0,
            f"Discontinuous midline first-segment tangent jump at x=C.x: {angle_deg:.2f} deg "
            f"(left={m_left.round(2)}, right={m_right.round(2)})",
        )

        # 5. Anatomical downward/back flow on lower temples (no upward anti-gravity lift)
        low_temple = (
            (roots[:, 1] < front_y - 0.008)
            & (np.abs(roots[:, 0] - C[0]) > 0.042)
            & (roots[:, 2] - C[2] > 0.055)
        )
        self.assertGreater(int(low_temple.sum()), 20)
        mean_dy_mm = float(delta[low_temple, 1].mean() * 1000.0)
        self.assertLess(
            mean_dy_mm, 0.0,
            f"Lower temple strands should flow downward/back, got mean dy={mean_dy_mm:.2f} mm",
        )

        # 6. Smooth scalp-base hairline transition without boundary zero-clamp notches away from ears
        sp = data["scalp_pos"]
        sidx = data["scalp_idx"]
        ssd = data["scalp_sd"]
        saux = data["scalp_aux"]
        tris = sp[sidx]
        tsd = ssd[sidx]
        taux = saux[sidx]
        cent = tris.mean(1)
        # Central forehead & anterior upper temple well away from the auricle
        fore_transition = (
            (cent[:, 2] - C[2] > 0.068)
            & (cent[:, 1] > front_y - 0.030)
            & (tsd.max(1) > -0.002)
            & (tsd.min(1) < 0.016)
        )
        bad_clamped = fore_transition & (taux.min(1) == 0.0) & (tsd.max(1) > 0.002)
        self.assertEqual(
            int(bad_clamped.sum()), 0,
            f"Found {int(bad_clamped.sum())} hairline triangles with boundary aux=0 clamp inside sd>2mm",
        )

        # 7. Determinism check (identical header except timing + byte-identical binary payload)
        def split_fbhg(path):
            raw = path.read_bytes()
            hl = int.from_bytes(raw[4:8], "little")
            hdr = json.loads(raw[8:8 + hl])
            hdr.get("stats", {}).pop("generate_ms", None)
            return hdr, raw[8 + hl:]

        _, fbhg2, _ = self.run_cli(spec_path, "side_part_2", strands=24000)
        self.assertEqual(split_fbhg(fbhg), split_fbhg(fbhg2), "Groom generation is not deterministic")

    def test_other_styles_safe_and_no_empty_guides(self):
        for style_name in ("crew_cut", "long_straight_layered"):
            with self.subTest(style=style_name):
                data, _, info = self.run_cli(style_name, style_name, strands=18000)
                self.assertEqual(info["penetrating"], 0)
                self.assertEqual(info["earOcc"], 0)
                self.assertGreaterEqual(info["minRoot"], 0.0)
                empty = np.flatnonzero(np.diff(data["guide_strand_begin"]) == 0)
                # Zero empty guides in the front/temple hairline zone for every style
                C = info["C"]
                front_empty = [int(g) for g in empty if data["guide_rest"][g, 0, 2] - C[2] > 0.035]
                self.assertEqual(front_empty, [], f"{style_name} has empty front/temple guides: {front_empty}")
                if style_name == "crew_cut":
                    self.assertEqual(len(empty), 0, f"{style_name} has {len(empty)} empty guides")
                else:
                    self.assertLessEqual(len(empty), max(5, len(data["guide_group"]) // 100))


if __name__ == "__main__":
    unittest.main()
