#!/usr/bin/env python3
"""Layered, UV-aligned face detail for CharacterCreator.

Identity and expression heights are independent normal-aligned fields in millimetres. PNGs use image
row zero at V=1; tangent +U is image +x and tangent +V is image -y. The native map_Bump and CPU renderer
both consume the resulting RGB tangent normal as linear data.

Usage:
  face_detail.py measured_detail.npz <output_dir> --texel-mm 0.10 0.10 [--install-mtl head.mtl]

The NPZ supplies identity_mm, optional expression_mm, confidence and coverage. No model or network is used.
"""
from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path

import numpy as np
from PIL import Image
from scipy.ndimage import gaussian_filter

SCHEMA = "cc_layered_face_detail_v1"
DISPLACEMENT_RANGE_MM = 8.0


def _field(a, name, shape=None, finite=True):
    x = np.asarray(a, dtype=np.float32)
    if x.ndim != 2 or min(x.shape) < 3:
        raise ValueError(f"{name} must be a non-empty 2D field")
    if shape is not None and x.shape != shape:
        raise ValueError(f"{name} shape {x.shape} does not match {shape}")
    if finite and not np.isfinite(x).all():
        raise ValueError(f"{name} contains non-finite values")
    return x


def _weight(a, name, shape, default=1.0):
    x = _field(np.full(shape, default, np.float32) if a is None else a, name, shape)
    if np.any((x < 0.0) | (x > 1.0)):
        raise ValueError(f"{name} must be in [0, 1]")
    return x


def compose_displacement_mm(identity_mm, expression_mm=None, expression_weight=0.0, confidence=None, coverage=None):
    identity = _field(identity_mm, "identity_mm")
    shape = identity.shape
    expression = _field(np.zeros(shape) if expression_mm is None else expression_mm, "expression_mm", shape)
    confidence = _weight(confidence, "confidence", shape)
    coverage = _weight(coverage, "coverage", shape)
    weight = float(expression_weight)
    if not np.isfinite(weight) or not 0.0 <= weight <= 1.0:
        raise ValueError("expression_weight must be in [0, 1]")
    if np.abs(identity).max(initial=0.0) > DISPLACEMENT_RANGE_MM or np.abs(expression).max(initial=0.0) > DISPLACEMENT_RANGE_MM:
        raise ValueError(f"displacement exceeds +/-{DISPLACEMENT_RANGE_MM:g} mm")
    return (identity + weight * expression) * confidence * coverage


def tangent_normal(identity_mm, expression_mm=None, expression_weight=0.0, texel_mm=(0.1, 0.1), confidence=None, coverage=None):
    """Normal of the composed surface; +Z points out along the undeformed surface normal."""
    conf = _weight(confidence, "confidence", np.asarray(identity_mm).shape)
    cov = _weight(coverage, "coverage", np.asarray(identity_mm).shape)
    height = compose_displacement_mm(identity_mm, expression_mm, expression_weight, conf, cov)
    scale = np.asarray(texel_mm, dtype=np.float32)
    if scale.shape != (2,) or not np.isfinite(scale).all() or np.any(scale <= 0.0):
        raise ValueError("texel_mm must contain positive U/V millimetres per texel")
    dhdu = np.gradient(height.astype(np.float64), axis=1) / float(scale[0])
    dhdv = -np.gradient(height.astype(np.float64), axis=0) / float(scale[1])
    normal = np.stack([-dhdu, -dhdv, np.ones_like(height)], axis=-1)
    normal /= np.maximum(np.linalg.norm(normal, axis=-1, keepdims=True), 1e-12)
    strength = (conf * cov)[..., None]
    normal = normal * strength + np.array([0.0, 0.0, 1.0]) * (1.0 - strength)
    normal /= np.maximum(np.linalg.norm(normal, axis=-1, keepdims=True), 1e-12)
    return normal.astype(np.float32)


def photometric_relief_normal(highpass_rgb, confidence, texel_mm, slope_gain=0.06, blur_texels=0.0):
    """Convert observed fine luminance variation to a conservative normal-only layer.

    This is a shading cue, not a metric height reconstruction. Confidence must exclude eyes, lips,
    hair, facial hair and unobserved/inferred atlas regions before calling this function.
    """
    hp = np.asarray(highpass_rgb, dtype=np.float32)
    if hp.ndim != 3 or hp.shape[2] != 3 or not np.isfinite(hp).all():
        raise ValueError("highpass_rgb must be a finite HxWx3 image in 8-bit intensity units")
    conf = _weight(confidence, "confidence", hp.shape[:2])
    lum = hp @ np.array([0.2126, 0.7152, 0.0722], dtype=np.float32)
    if blur_texels > 0.0:
        lum = gaussian_filter(lum, float(blur_texels))
    scale = np.asarray(texel_mm, dtype=np.float32)
    if scale.shape != (2,) or not np.isfinite(scale).all() or np.any(scale <= 0.0):
        raise ValueError("texel_mm must contain positive U/V millimetres per texel")
    gain = float(slope_gain)
    if not np.isfinite(gain) or gain < 0.0 or gain > 0.25:
        raise ValueError("slope_gain must be in [0, 0.25]")
    dhdu = np.gradient(lum.astype(np.float64), axis=1) / float(scale[0])
    dhdv = -np.gradient(lum.astype(np.float64), axis=0) / float(scale[1])
    normal = np.stack([-gain * dhdu, -gain * dhdv, np.ones_like(lum)], axis=-1)
    normal /= np.maximum(np.linalg.norm(normal, axis=-1, keepdims=True), 1e-12)
    normal = normal * conf[..., None] + np.array([0.0, 0.0, 1.0]) * (1.0 - conf[..., None])
    normal /= np.maximum(np.linalg.norm(normal, axis=-1, keepdims=True), 1e-12)
    return normal.astype(np.float32)


def write_photo_relief(out_dir, highpass_rgb, confidence, texel_mm, slope_gain=0.02):
    out = Path(out_dir)
    out.mkdir(parents=True, exist_ok=True)
    normal = photometric_relief_normal(highpass_rgb, confidence, texel_mm, slope_gain)
    conf = _weight(confidence, "confidence", normal.shape[:2])
    normal_u8 = np.rint((normal * 0.5 + 0.5) * 255.0).astype(np.uint8)
    conf_u8 = np.rint(conf * 255.0).astype(np.uint8)
    _png(out / "photo_relief_normal.png", normal_u8)
    _png(out / "photo_relief_confidence.png", conf_u8)
    stored_normal = normal_u8.astype(np.float32) / 127.5 - 1.0
    stored_conf = conf_u8.astype(np.float32) / 255.0
    tilt = np.degrees(np.arccos(np.clip(stored_normal[..., 2], -1.0, 1.0)))
    observed = stored_conf > 0.25
    report = {
        "schema": "cc_photo_relief_v1", "kind": "photometric normal-only evidence",
        "metric_displacement_recovered": False, "slope_gain": float(slope_gain),
        "texel_mm": [float(x) for x in texel_mm],
        "max_tilt_deg": float(tilt.max(initial=0.0)),
        "mean_tilt_deg_observed": float(tilt[observed].mean()) if np.any(observed) else 0.0,
        "normal_png": "photo_relief_normal.png", "confidence_png": "photo_relief_confidence.png",
    }
    (out / "photo_relief.json").write_text(json.dumps(report, indent=2) + "\n")
    return report


def mesh_texel_size_mm(vertices, faces, uv, face_uv, image_shape):
    """Robust mean UV Jacobian over valid triangles; height fields use local metres per texel."""
    v = np.asarray(vertices, dtype=np.float64)
    f = np.asarray(faces, dtype=np.int64)
    vt = np.asarray(uv, dtype=np.float64)
    ft = np.asarray(face_uv, dtype=np.int64)
    if v.ndim != 2 or v.shape[1] != 3 or f.ndim != 2 or f.shape[1] != 3 or vt.ndim != 2 or vt.shape[1] != 2 or ft.shape != f.shape:
        raise ValueError("invalid mesh or UV arrays")
    if np.any(ft < 0) or np.any(f < 0) or (len(f) and (f.max() >= len(v) or ft.max() >= len(vt))):
        raise ValueError("mesh or UV index out of range")
    h, w = image_shape
    e1, e2 = v[f[:, 1]] - v[f[:, 0]], v[f[:, 2]] - v[f[:, 0]]
    d1, d2 = vt[ft[:, 1]] - vt[ft[:, 0]], vt[ft[:, 2]] - vt[ft[:, 0]]
    det = d1[:, 0] * d2[:, 1] - d2[:, 0] * d1[:, 1]
    good = np.abs(det) > 1e-12
    if not np.any(good):
        raise ValueError("no non-degenerate UV triangles")
    e1, e2, d1, d2, det = e1[good], e2[good], d1[good], d2[good], det[good]
    mu = (e1 * d2[:, 1:2] - e2 * d1[:, 1:2]) / det[:, None]
    mv = (e2 * d1[:, 0:1] - e1 * d2[:, 0:1]) / det[:, None]
    texels = np.stack([np.linalg.norm(mu, axis=1) / w * 1000.0, np.linalg.norm(mv, axis=1) / h * 1000.0], axis=1)
    texels = texels[np.isfinite(texels).all(axis=1) & (texels > 0.0).all(axis=1)]
    if not len(texels):
        raise ValueError("no finite UV scale")
    return np.median(texels, axis=0)


def _png(path, data, mode=None):
    Image.fromarray(data).save(path, mode=mode)


def write_detail_bundle(out_dir, identity_mm, expression_mm=None, confidence=None, coverage=None,
                        texel_mm=(0.1, 0.1), provenance=None, install_mtl=None):
    out = Path(out_dir)
    out.mkdir(parents=True, exist_ok=True)
    identity = _field(identity_mm, "identity_mm")
    expression = _field(np.zeros(identity.shape) if expression_mm is None else expression_mm, "expression_mm", identity.shape)
    conf = _weight(confidence, "confidence", identity.shape)
    cov = _weight(coverage, "coverage", identity.shape)
    neutral = tangent_normal(identity, texel_mm=texel_mm, confidence=conf, coverage=cov)
    posed = tangent_normal(identity, expression, 1.0, texel_mm, conf, cov)
    arrays = {
        "identity_mm": identity.astype(np.float32), "expression_mm": expression.astype(np.float32),
        "confidence": conf.astype(np.float32), "coverage": cov.astype(np.float32),
        "texel_mm": np.asarray(texel_mm, dtype=np.float32),
    }
    np.savez_compressed(out / "face_detail.npz", **arrays)
    _png(out / "identity_normal.png", np.rint((neutral * 0.5 + 0.5) * 255.0).astype(np.uint8))
    _png(out / "expression_normal.png", np.rint((posed * 0.5 + 0.5) * 255.0).astype(np.uint8))
    _png(out / "detail_confidence.png", np.rint(conf * 255.0).astype(np.uint8))
    _png(out / "detail_coverage.png", np.rint(cov * 255.0).astype(np.uint8))
    for name, field in (("identity_displacement.png", identity), ("expression_displacement.png", expression)):
        encoded = np.rint(np.clip(field / DISPLACEMENT_RANGE_MM, -1.0, 1.0) * 32767.0 + 32768.0).astype(np.uint16)
        _png(out / name, encoded)
    manifest = {
        "schema": SCHEMA, "resolution": [int(identity.shape[1]), int(identity.shape[0])],
        "units": "displacement=mm along neutral surface normal; texel=mm; mesh=m",
        "uv_origin": "PNG top-left; tangent +U=image +x; tangent +V=image -y",
        "neutral_expression_weight": 0.0,
        "displacement_png": {"encoding": "uint16(round(32768 + 32767 * displacement_mm / 8))", "range_mm": DISPLACEMENT_RANGE_MM},
        "texel_mm": [float(x) for x in texel_mm],
        "identity_max_abs_mm": float(np.abs(identity * conf * cov).max(initial=0.0)),
        "expression_max_abs_mm": float(np.abs(expression * conf * cov).max(initial=0.0)),
        "provenance": provenance or {},
        "files": {},
    }
    for path in sorted(out.iterdir()):
        if path.is_file() and path.name != "detail_manifest.json":
            manifest["files"][path.name] = hashlib.sha256(path.read_bytes()).hexdigest()
    (out / "detail_manifest.json").write_text(json.dumps(manifest, indent=2) + "\n")
    if install_mtl is not None:
        install_normal_map(Path(install_mtl), out / "identity_normal.png")
    return manifest


def install_material_maps(mtl_path, maps, material="Material_Skin"):
    """Atomically replace selected maps in one material while preserving all other MTL properties."""
    path = Path(mtl_path)
    replacements = {key.lower(): f"{key} {Path(value).as_posix()}" for key, value in maps.items()}
    aliases = {"bump": "map_bump", "norm": "map_bump"}
    lines = path.read_text().splitlines()
    current = None
    material_found = False
    written = set()
    result = []
    for line in lines:
        tokens = line.split()
        if tokens and tokens[0] == "newmtl":
            current = tokens[1] if len(tokens) > 1 else ""
            material_found |= current == material
        key = tokens[0].lower() if tokens else ""
        key = aliases.get(key, key)
        if current == material and key in replacements:
            if key not in written:
                result.append(replacements[key])
                written.add(key)
            continue
        result.append(line)
    if not material_found:
        raise ValueError(f"material {material!r} not found in {path}")
    missing = [key for key in replacements if key not in written]
    if missing:
        for i, line in enumerate(result):
            if line.split()[:2] == ["newmtl", material]:
                result[i + 1:i + 1] = [replacements[key] for key in missing]
                break
    tmp = path.with_suffix(path.suffix + ".tmp")
    tmp.write_text("\n".join(result) + "\n")
    tmp.replace(path)


def install_normal_map(mtl_path, normal_path, material="Material_Skin"):
    install_material_maps(mtl_path, {"map_Bump": normal_path}, material)


def load_and_verify_bundle(directory):
    root = Path(directory)
    manifest = json.loads((root / "detail_manifest.json").read_text())
    if manifest.get("schema") != SCHEMA:
        raise ValueError("unsupported face-detail schema")
    for name, expected in manifest["files"].items():
        if hashlib.sha256((root / name).read_bytes()).hexdigest() != expected:
            raise ValueError(f"face-detail checksum mismatch: {name}")
    data = np.load(root / "face_detail.npz")
    identity = _field(data["identity_mm"], "identity_mm")
    expression = _field(data["expression_mm"], "expression_mm", identity.shape)
    conf = _weight(data["confidence"], "confidence", identity.shape)
    cov = _weight(data["coverage"], "coverage", identity.shape)
    neutral = tangent_normal(identity, texel_mm=data["texel_mm"], confidence=conf, coverage=cov)
    encoded = np.asarray(Image.open(root / "identity_normal.png").convert("RGB"), dtype=np.float32) / 127.5 - 1.0
    if encoded.shape != neutral.shape:
        raise ValueError("normal PNG resolution does not match displacement data")
    if np.abs(encoded - neutral).max(initial=0.0) > 0.012:
        raise ValueError("normal PNG disagrees with displacement data")
    return manifest, {k: data[k] for k in data.files}


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("input", type=Path, help="measured NPZ or a bundle directory to verify")
    ap.add_argument("output", type=Path, nargs="?")
    ap.add_argument("--texel-mm", type=float, nargs=2, default=(0.1, 0.1), metavar=("U", "V"))
    ap.add_argument("--install-mtl", type=Path)
    ap.add_argument("--verify", action="store_true")
    args = ap.parse_args()
    if args.verify:
        manifest, _ = load_and_verify_bundle(args.input)
    else:
        if args.output is None:
            ap.error("output is required when writing a bundle")
        data = np.load(args.input)
        manifest = write_detail_bundle(args.output, data["identity_mm"], data.get("expression_mm"),
                                       data.get("confidence"), data.get("coverage"), args.texel_mm,
                                       {"input_format": "caller-supplied measured UV fields"}, args.install_mtl)
    print(json.dumps(manifest, indent=2))


if __name__ == "__main__":
    main()
