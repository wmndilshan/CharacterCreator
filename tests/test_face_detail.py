#!/usr/bin/env python3
"""Known-field tests and a bounded CPU benchmark for pipeline/face_detail.py."""
import argparse
import json
import resource
import sys
import tempfile
import time
from pathlib import Path

import numpy as np
from PIL import Image

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "pipeline"))
import face_detail as fd  # noqa: E402


def close(a, b, tol=1e-5):
    return np.allclose(a, b, atol=tol, rtol=0.0)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--benchmark-out", type=Path)
    args = parser.parse_args()
    n = 64
    yy, xx = np.mgrid[:n, :n].astype(np.float32)
    identity = 0.12 * xx - 0.06 * yy
    identity -= identity.mean()
    expression = np.exp(-((xx - 31.0) ** 2 + (yy - 24.0) ** 2) / 50.0) * 0.4
    normal = fd.tangent_normal(identity, expression, 0.0, texel_mm=(1.0, 1.0))
    expected = np.array([-0.12, -0.06, 1.0]); expected /= np.linalg.norm(expected)
    assert close(normal[3:-3, 3:-3], expected, 2e-6)
    assert close(fd.compose_displacement_mm(identity, expression, 0.0), identity)
    assert close(fd.compose_displacement_mm(identity, expression, 0.25), identity + 0.25 * expression)
    assert np.array_equal(normal, fd.tangent_normal(identity, texel_mm=(1.0, 1.0)))

    conf = np.ones_like(identity); conf[:4] = 0.0
    cov = np.ones_like(identity); cov[:, -4:] = 0.0
    masked = fd.tangent_normal(identity, expression, 1.0, (1.0, 1.0), conf, cov)
    assert close(masked[0, 0], [0.0, 0.0, 1.0])
    assert close(masked[10, -1], [0.0, 0.0, 1.0])
    assert np.isfinite(masked).all()
    assert np.max(np.abs(np.linalg.norm(masked, axis=-1) - 1.0)) < 2e-6

    vertices = np.array([[0.0, 0.0, 0.0], [0.01, 0.0, 0.0], [0.0, 0.01, 0.0]])
    uv = np.array([[0.0, 0.0], [1.0, 0.0], [0.0, 1.0]])
    scale = fd.mesh_texel_size_mm(vertices, [[0, 1, 2]], uv, [[0, 1, 2]], (100, 200))
    assert close(scale, [0.05, 0.1])
    assert close(fd.mesh_texel_size_mm(vertices, [[0, 2, 1]], uv, [[0, 2, 1]], (100, 200)), scale)

    hp = np.stack([2.0 * xx - 3.0 * yy] * 3, axis=-1)
    photo_n = fd.photometric_relief_normal(hp, np.ones((n, n)), (0.5, 0.5), slope_gain=0.02)
    photo_expected = np.array([-0.08, -0.12, 1.0]); photo_expected /= np.linalg.norm(photo_expected)
    assert close(photo_n[3:-3, 3:-3], photo_expected, 2e-6)
    assert close(fd.photometric_relief_normal(hp, np.zeros((n, n)), (0.5, 0.5)), [0.0, 0.0, 1.0])

    for operation in (
        lambda: fd.compose_displacement_mm(np.full((8, 8), np.nan)),
        lambda: fd.compose_displacement_mm(identity, expression, -0.1),
        lambda: fd.compose_displacement_mm(identity, expression, 1.1),
        lambda: fd.compose_displacement_mm(identity, confidence=conf * 2.0),
        lambda: fd.tangent_normal(identity, texel_mm=(0.0, 1.0)),
        lambda: fd.photometric_relief_normal(hp, np.ones((n, n)), (0.5, 0.5), slope_gain=0.3),
    ):
        try:
            operation()
        except ValueError:
            pass
        else:
            raise AssertionError("invalid detail input was accepted")

    with tempfile.TemporaryDirectory() as td:
        root = Path(td)
        mtl = root / "head.mtl"
        mtl.write_text("newmtl Material_Skin\nmap_Kd skin.png\nmap_Pr rough.png\nmap_Ks spec.png\nmap_Bump old.png\nbump duplicate.png\nnewmtl Material_EyeLeft\nmap_Pr eye_rough.png\nmap_Bump eye.png\n")
        relief = fd.write_photo_relief(root / "photo", hp, conf, (0.5, 0.5), 0.02)
        assert relief["metric_displacement_recovered"] is False
        assert np.asarray(Image.open(root / "photo/photo_relief_normal.png")).shape == (n, n, 3)
        stored_n = np.asarray(Image.open(root / "photo/photo_relief_normal.png"), dtype=np.float32) / 127.5 - 1.0
        stored_c = np.asarray(Image.open(root / "photo/photo_relief_confidence.png"), dtype=np.float32) / 255.0
        stored_tilt = np.degrees(np.arccos(np.clip(stored_n[..., 2], -1.0, 1.0)))
        observed = stored_c > 0.25
        assert abs(relief["max_tilt_deg"] - float(stored_tilt.max())) < 1e-6
        assert abs(relief["mean_tilt_deg_observed"] - float(stored_tilt[observed].mean())) < 1e-6
        manifest = fd.write_detail_bundle(root / "detail", identity, expression, conf, cov, (0.1, 0.1),
                                         {"kind": "synthetic known field"}, mtl)
        assert manifest["schema"] == fd.SCHEMA
        assert manifest["neutral_expression_weight"] == 0.0
        loaded_manifest, data = fd.load_and_verify_bundle(root / "detail")
        assert loaded_manifest == manifest
        assert close(data["identity_mm"], identity)
        neutral_png = np.asarray(Image.open(root / "detail/identity_normal.png"))
        posed_png = np.asarray(Image.open(root / "detail/expression_normal.png"))
        assert np.any(neutral_png != posed_png)
        text = mtl.read_text()
        assert text.count("map_Bump") == 2 and "old.png" not in text and "duplicate.png" not in text
        assert "map_Pr rough.png" in text and "map_Bump eye.png" in text
        fd.install_normal_map(mtl, root / "detail/identity_normal.png")
        assert mtl.read_text() == text
        fd.install_material_maps(mtl, {"map_Bump": "skin_normal.png", "map_Pr": "skin_rough.png", "map_Ks": "skin_spec.png"})
        text = mtl.read_text()
        assert text.count("map_Pr") == 2 and "map_Pr skin_rough.png" in text and "map_Pr eye_rough.png" in text
        assert text.count("map_Ks") == 1 and "map_Ks skin_spec.png" in text and "map_Ks spec.png" not in text
        fd.install_material_maps(mtl, {"map_Bump": "skin_normal.png", "map_Pr": "skin_rough.png", "map_Ks": "skin_spec.png"})
        assert mtl.read_text() == text
        (root / "detail/identity_normal.png").write_bytes(b"damaged")
        try:
            fd.load_and_verify_bundle(root / "detail")
        except ValueError:
            pass
        else:
            raise AssertionError("checksum mismatch was accepted")

    size = 1024
    y, x = np.mgrid[:size, :size].astype(np.float32)
    u = x / (size - 1); v = 1.0 - y / (size - 1)
    bump = 0.6 * np.exp(-((u - 0.52) ** 2 + (v - 0.55) ** 2) / 0.015)
    fold = 0.08 * np.sin(2.0 * np.pi * 18.0 * u) * np.exp(-((v - 0.45) ** 2) / 0.008)
    expr = 0.25 * np.exp(-((u - 0.5) ** 2 + (v - 0.30) ** 2) / 0.004)
    confidence = np.ones((size, size), np.float32)
    coverage = np.ones((size, size), np.float32)
    t0 = time.perf_counter()
    normals = fd.tangent_normal(bump + fold, expr, 0.0, (0.12, 0.12), confidence, coverage)
    normal_ms = (time.perf_counter() - t0) * 1000.0
    t0 = time.perf_counter()
    with tempfile.TemporaryDirectory() as td:
        fd.write_detail_bundle(td, bump + fold, expr, confidence, coverage, (0.12, 0.12), {"kind": "synthetic benchmark"})
        fd.load_and_verify_bundle(td)
    bundle_ms = (time.perf_counter() - t0) * 1000.0
    texel = 0.12
    du = 0.6 * np.exp(-((u - 0.52) ** 2 + (v - 0.55) ** 2) / 0.015) * (-2.0 * (u - 0.52) / 0.015) / ((size - 1) * texel)
    du += 0.08 * (2.0 * np.pi * 18.0) * np.cos(2.0 * np.pi * 18.0 * u) * np.exp(-((v - 0.45) ** 2) / 0.008) / ((size - 1) * texel)
    dv = 0.6 * np.exp(-((u - 0.52) ** 2 + (v - 0.55) ** 2) / 0.015) * (-2.0 * (v - 0.55) / 0.015) / ((size - 1) * texel)
    dv += 0.08 * np.sin(2.0 * np.pi * 18.0 * u) * np.exp(-((v - 0.45) ** 2) / 0.008) * (-2.0 * (v - 0.45) / 0.008) / ((size - 1) * texel)
    exact = np.stack([-du, -dv, np.ones_like(u)], -1); exact /= np.linalg.norm(exact, axis=-1, keepdims=True)
    dot = np.clip((normals * exact).sum(-1), -1.0, 1.0)
    angle = np.degrees(np.arccos(dot))[4:-4, 4:-4]
    flat_angle = np.degrees(np.arccos(np.clip(exact[..., 2], -1.0, 1.0)))[4:-4, 4:-4]
    report = {
        "fixture": "analytic Gaussian bump + sinusoidal fold; not a human identity claim",
        "resolution": [size, size], "threads": 1,
        "normal_ms": normal_ms, "bundle_write_verify_ms": bundle_ms,
        "peak_rss_mib": resource.getrusage(resource.RUSAGE_SELF).ru_maxrss / 1024.0,
        "normal_mean_angle_deg": float(angle.mean()), "normal_p95_angle_deg": float(np.percentile(angle, 95)),
        "flat_mean_angle_deg": float(flat_angle.mean()),
        "neutral_identity_rmse_mm": float(np.sqrt(np.mean((fd.compose_displacement_mm(bump + fold, expr, 0.0) - (bump + fold)) ** 2))),
        "half_expression_rmse_mm": float(np.sqrt(np.mean((fd.compose_displacement_mm(bump + fold, expr, 0.5) - (bump + fold + 0.5 * expr)) ** 2))),
    }
    assert report["normal_mean_angle_deg"] < report["flat_mean_angle_deg"]
    assert report["normal_mean_angle_deg"] < 1.0
    assert report["neutral_identity_rmse_mm"] == 0.0 and report["half_expression_rmse_mm"] == 0.0
    if args.benchmark_out:
        args.benchmark_out.parent.mkdir(parents=True, exist_ok=True)
        args.benchmark_out.write_text(json.dumps(report, indent=2) + "\n")
    print("face detail: orientation, layers, validation, bundle and MTL checks passed")
    print(json.dumps(report, indent=2))


if __name__ == "__main__":
    main()
