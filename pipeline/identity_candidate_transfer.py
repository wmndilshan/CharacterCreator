#!/usr/bin/env python3
"""Transfer an experimental 5023-vertex FLAME candidate into an existing photo head.

This is a research adapter for controlled before/after rendering. It preserves the
baseline topology, UVs, materials, textures, and downstream landmark warp. The
candidate's expression remains a separate PhotoMatchFLAME rig delta.
"""
from __future__ import annotations

import argparse
import json
import shutil
from pathlib import Path

import numpy as np

from photo_to_character import apply_transfer, photo_flame_rig_entry, TRANSFER_NPZ


def load_vertices(path: Path) -> np.ndarray:
    vertices = []
    with path.open() as stream:
        for line in stream:
            if line.startswith("v "):
                vertices.append([float(value) for value in line.split()[1:4]])
    result = np.asarray(vertices, dtype=np.float64)
    if result.ndim != 2 or result.shape[1] != 3 or not np.isfinite(result).all():
        raise ValueError(f"Invalid OBJ vertices: {path}")
    return result


def write_head_like(source: Path, destination: Path, vertices: np.ndarray) -> None:
    lines = []
    index = 0
    with source.open() as stream:
        for line in stream:
            if line.startswith("v "):
                if index >= len(vertices):
                    raise ValueError("Candidate has fewer vertices than the baseline head")
                vertex = vertices[index]
                lines.append(f"v {vertex[0]:.9f} {vertex[1]:.9f} {vertex[2]:.9f}\n")
                index += 1
            else:
                lines.append(line)
    if index != len(vertices):
        raise ValueError(f"Vertex count mismatch: baseline {index}, candidate {len(vertices)}")
    destination.write_text("".join(lines))


def displacement_stats(delta: np.ndarray) -> dict:
    lengths = np.linalg.norm(np.asarray(delta, dtype=np.float64), axis=1)
    return {
        "rms_mm": float(1000.0 * np.sqrt(np.mean(lengths ** 2))),
        "mean_mm": float(1000.0 * np.mean(lengths)),
        "max_mm": float(1000.0 * np.max(lengths)),
        "max_vertex": int(np.argmax(lengths)),
    }


def write_variant(directory: Path, baseline: Path, vertices: np.ndarray, rig: dict,
                  metadata: dict) -> None:
    directory.mkdir(parents=True, exist_ok=True)
    write_head_like(baseline / "head.obj", directory / "head.obj", vertices)
    for name in ("head.mtl", "skin.png", "eye.png"):
        source = baseline / name
        if source.exists():
            shutil.copy2(source, directory / name)
    (directory / "rig.json").write_text(json.dumps(rig) + "\n")
    (directory / "character_meta.json").write_text(json.dumps(metadata, indent=2) + "\n")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--baseline", type=Path, required=True)
    parser.add_argument("--candidate-neutral", type=Path, required=True)
    parser.add_argument("--candidate-posed", type=Path, required=True)
    parser.add_argument("--comparison", type=Path, required=True,
                        help="identity_model_experiment comparison.json")
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()

    baseline = args.baseline.resolve()
    args.out.mkdir(parents=True, exist_ok=True)
    baseline_vertices = load_vertices(baseline / "head.obj")
    flame_neutral = np.load(baseline / "flame_neutral.npy").astype(np.float64)
    candidate_neutral = load_vertices(args.candidate_neutral)
    candidate_posed = load_vertices(args.candidate_posed)
    if flame_neutral.shape != (5023, 3) or candidate_neutral.shape != flame_neutral.shape \
            or candidate_posed.shape != flame_neutral.shape:
        raise ValueError("Expected baseline and candidate FLAME arrays with shape (5023, 3)")

    transfer = np.load(TRANSFER_NPZ)
    identity_delta = apply_transfer(candidate_neutral - flame_neutral, transfer)
    if identity_delta.shape != baseline_vertices.shape or not np.isfinite(identity_delta).all():
        raise ValueError("Transferred identity does not match the production head")

    baseline_rig = json.loads((baseline / "rig.json").read_text())
    baseline_metadata = json.loads((baseline / "character_meta.json").read_text())
    comparison = json.loads(args.comparison.read_text())
    candidate_rig = json.loads(json.dumps(baseline_rig))
    candidate_rig["photo_flame_expression"] = photo_flame_rig_entry(
        candidate_neutral, candidate_posed, transfer)
    for key in ("blink", "blink_left", "blink_right", "gaze_yaw_deg", "gaze_pitch_deg",
                "eye_observation_source"):
        if key in baseline_rig["photo_flame_expression"]:
            candidate_rig["photo_flame_expression"][key] = baseline_rig["photo_flame_expression"][key]
    for side, key in (("left", "eye_l_v"), ("right", "eye_r_v")):
        candidate_rig["eye_rig"][side]["center"] = (
            baseline_vertices[transfer[key]].mean(axis=0) + identity_delta[transfer[key]].mean(axis=0)
        ).tolist()

    current_expression = np.asarray(
        baseline_rig["photo_flame_expression"]["vertex_delta"], dtype=np.float64)
    candidate_expression = np.asarray(
        candidate_rig["photo_flame_expression"]["vertex_delta"], dtype=np.float64)
    expanded_neutral = baseline_vertices + identity_delta
    write_variant(args.out / "current_photo", baseline, baseline_vertices + current_expression,
                  baseline_rig, baseline_metadata)
    candidate_metadata = json.loads(json.dumps(baseline_metadata))
    candidate_metadata["camera"] = comparison["expanded_zero"]["camera"]
    candidate_metadata["experimental_identity"] = {
        "model": "FLAME 100 shape / 50 expression, zero-initialized landmark refinement",
        "research_only": True,
        "source_comparison": str(args.comparison.resolve()),
    }
    write_variant(args.out / "expanded_neutral", baseline, expanded_neutral,
                  candidate_rig, candidate_metadata)
    write_variant(args.out / "expanded_photo", baseline, expanded_neutral + candidate_expression,
                  candidate_rig, candidate_metadata)

    report = {
        "schema": "cc_identity_candidate_transfer_v1",
        "research_only": True,
        "baseline": str(baseline),
        "candidate_neutral": str(args.candidate_neutral.resolve()),
        "candidate_posed": str(args.candidate_posed.resolve()),
        "vertex_count": len(baseline_vertices),
        "topology_uv_materials": "preserved from baseline head.obj and head.mtl",
        "flame_identity_delta": displacement_stats(candidate_neutral - flame_neutral),
        "production_identity_delta": displacement_stats(identity_delta),
        "current_photo_expression": displacement_stats(current_expression),
        "candidate_photo_expression": displacement_stats(candidate_expression),
        "outputs": {
            "current_neutral": str(baseline),
            "current_photo": str((args.out / "current_photo").resolve()),
            "expanded_neutral": str((args.out / "expanded_neutral").resolve()),
            "expanded_photo": str((args.out / "expanded_photo").resolve()),
        },
    }
    (args.out / "transfer_report.json").write_text(json.dumps(report, indent=2) + "\n")
    print(json.dumps(report, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
