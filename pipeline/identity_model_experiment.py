#!/usr/bin/env python3
"""Compare CharacterCreator's FLAME fit with a local DECA research checkpoint.

The input must already be an aligned 224x224 face image. DECA is loaded from a
caller-supplied checkout and checkpoint; neither is a CharacterCreator runtime
dependency. Outputs are research artifacts and are not production assets.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import math
import resource
import sys
import time
from pathlib import Path

import cv2
import numpy as np
from PIL import Image
from scipy.optimize import least_squares

ROOT = Path(__file__).resolve().parents[1]
REGIONS = {
    "all_68": np.arange(0, 68),
    "jaw": np.arange(0, 17),
    "brows": np.arange(17, 27),
    "nose": np.arange(27, 36),
    "eyes": np.arange(36, 48),
    "mouth": np.arange(48, 68),
}


def sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


def deca_project(points: np.ndarray, camera: np.ndarray, width: int, height: int) -> np.ndarray:
    points = np.asarray(points, dtype=np.float64)
    camera = np.asarray(camera, dtype=np.float64)
    xy = camera[0] * (points[..., :2] + camera[1:3])
    xy[..., 1] *= -1.0
    return np.stack(((xy[..., 0] + 1.0) * width * 0.5,
                     (xy[..., 1] + 1.0) * height * 0.5), axis=-1)


def current_project(points: np.ndarray, camera: dict) -> np.ndarray:
    points = np.asarray(points, dtype=np.float64)
    rotated = points @ np.asarray(camera["R"], dtype=np.float64).T
    scale = float(camera["sc"])
    focal = float(camera["f_px"])
    distance = max(0.05, focal / max(scale, 1e-3))
    projection_scale = focal / np.maximum(0.25 * distance, distance - rotated[:, 2])
    return np.stack((projection_scale * rotated[:, 0] + float(camera["tx"]),
                     -projection_scale * rotated[:, 1] + float(camera["ty"])), axis=-1)


def landmark_metrics(predicted: np.ndarray, observed: np.ndarray) -> dict:
    observed = np.asarray(observed, dtype=np.float64)
    predicted = np.asarray(predicted, dtype=np.float64)
    iod = float(np.linalg.norm(observed[45] - observed[36]))
    result = {"interocular_px": iod}
    for name, indices in REGIONS.items():
        error = np.linalg.norm(predicted[indices] - observed[indices], axis=1)
        result[name] = {
            "rms_px": float(np.sqrt(np.mean(error ** 2))),
            "mean_px": float(np.mean(error)),
            "max_px": float(np.max(error)),
            "rms_percent_interocular": float(100.0 * np.sqrt(np.mean(error ** 2)) / max(iod, 1e-9)),
        }
    return result


def overlay_landmarks(image: np.ndarray, observed: np.ndarray, predicted: np.ndarray,
                      title: str, colour: tuple[int, int, int]) -> np.ndarray:
    canvas = cv2.resize(image, (672, 672), interpolation=cv2.INTER_NEAREST).copy()
    obs = observed * 3.0
    pred = predicted * 3.0
    for target, estimate in zip(obs, pred):
        a = tuple(np.round(target).astype(int))
        b = tuple(np.round(estimate).astype(int))
        cv2.line(canvas, a, b, (60, 60, 60), 1, cv2.LINE_AA)
        cv2.circle(canvas, a, 3, (40, 220, 40), -1, cv2.LINE_AA)
        cv2.circle(canvas, b, 2, colour, -1, cv2.LINE_AA)
    cv2.rectangle(canvas, (0, 0), (671, 32), (20, 20, 20), -1)
    cv2.putText(canvas, title, (10, 23), cv2.FONT_HERSHEY_SIMPLEX, 0.55, (255, 255, 255), 1, cv2.LINE_AA)
    return canvas


def render_clay(vertices_camera: np.ndarray, faces: np.ndarray, projected: np.ndarray,
                width: int = 448, height: int = 448) -> np.ndarray:
    scale_x = width / 224.0
    scale_y = height / 224.0
    points = projected * np.array([scale_x, scale_y])
    depths = vertices_camera[:, 2]
    normals = np.cross(vertices_camera[faces[:, 1]] - vertices_camera[faces[:, 0]],
                       vertices_camera[faces[:, 2]] - vertices_camera[faces[:, 0]])
    normals /= np.maximum(np.linalg.norm(normals, axis=1, keepdims=True), 1e-12)
    vertex_normals = np.zeros_like(vertices_camera)
    for corner in range(3):
        np.add.at(vertex_normals, faces[:, corner], normals)
    vertex_normals /= np.maximum(np.linalg.norm(vertex_normals, axis=1, keepdims=True), 1e-12)

    image = np.full((height, width, 3), 238, dtype=np.uint8)
    depth_buffer = np.full((height, width), -np.inf, dtype=np.float64)
    light = np.array([-0.35, 0.45, 1.0])
    light /= np.linalg.norm(light)
    for face_index, face in enumerate(faces):
        triangle = points[face]
        if not np.isfinite(triangle).all():
            continue
        x0 = max(0, int(math.floor(triangle[:, 0].min())))
        x1 = min(width - 1, int(math.ceil(triangle[:, 0].max())))
        y0 = max(0, int(math.floor(triangle[:, 1].min())))
        y1 = min(height - 1, int(math.ceil(triangle[:, 1].max())))
        if x0 > x1 or y0 > y1:
            continue
        area = ((triangle[1, 0] - triangle[0, 0]) * (triangle[2, 1] - triangle[0, 1])
                - (triangle[2, 0] - triangle[0, 0]) * (triangle[1, 1] - triangle[0, 1]))
        if abs(area) < 1e-10:
            continue
        yy, xx = np.mgrid[y0:y1 + 1, x0:x1 + 1]
        px = xx + 0.5
        py = yy + 0.5
        w0 = ((triangle[1, 0] - px) * (triangle[2, 1] - py)
              - (triangle[2, 0] - px) * (triangle[1, 1] - py)) / area
        w1 = ((triangle[2, 0] - px) * (triangle[0, 1] - py)
              - (triangle[0, 0] - px) * (triangle[2, 1] - py)) / area
        w2 = 1.0 - w0 - w1
        inside = (w0 >= -1e-8) & (w1 >= -1e-8) & (w2 >= -1e-8)
        if not inside.any():
            continue
        z = w0 * depths[face[0]] + w1 * depths[face[1]] + w2 * depths[face[2]]
        target_depth = depth_buffer[y0:y1 + 1, x0:x1 + 1]
        update = inside & (z > target_depth)
        if not update.any():
            continue
        target_depth[update] = z[update]
        normal = (w0[..., None] * vertex_normals[face[0]]
                  + w1[..., None] * vertex_normals[face[1]]
                  + w2[..., None] * vertex_normals[face[2]])
        normal /= np.maximum(np.linalg.norm(normal, axis=2, keepdims=True), 1e-12)
        diffuse = np.abs(np.sum(normal * light, axis=2))
        intensity = np.clip(0.32 + 0.68 * diffuse, 0.0, 1.0)
        colour = np.stack((222 * intensity, 202 * intensity, 190 * intensity), axis=-1)
        target = image[y0:y1 + 1, x0:x1 + 1]
        target[update] = np.clip(colour[update], 0, 255).astype(np.uint8)
    return image


def write_obj(path: Path, vertices: np.ndarray, faces: np.ndarray) -> None:
    with path.open("w") as stream:
        for vertex in vertices:
            stream.write(f"v {vertex[0]:.9f} {vertex[1]:.9f} {vertex[2]:.9f}\n")
        for face in faces:
            stream.write(f"f {face[0] + 1} {face[1] + 1} {face[2] + 1}\n")


def refine_deca_identity(flame, shape: np.ndarray, expression: np.ndarray, camera: np.ndarray,
                         observed: np.ndarray, faces: np.ndarray, embedding: dict,
                         baseline_camera: dict, initialize_from_baseline: bool = False) -> tuple[dict, np.ndarray, np.ndarray, np.ndarray]:
    shapedirs = flame.shapedirs.numpy().astype(np.float64)
    template = flame.v_template.numpy().astype(np.float64)
    shape_dirs = shapedirs[:, :, :100]
    expression_dirs = shapedirs[:, :, 100:150]
    landmark_faces = np.asarray(embedding["full_lmk_faces_idx"]).reshape(-1)
    landmark_bary = np.asarray(embedding["full_lmk_bary_coords"]).reshape(-1, 3)
    landmark_template = np.einsum("lk,lkc->lc", landmark_bary, template[faces[landmark_faces]])
    landmark_shape = np.einsum("lk,lkcj->lcj", landmark_bary, shape_dirs[faces[landmark_faces]])
    landmark_expression = np.einsum("lk,lkcj->lcj", landmark_bary, expression_dirs[faces[landmark_faces]])
    iod = float(np.linalg.norm(observed[45] - observed[36]))
    focal_prior = math.log(2.5 * 224.0)
    initial_camera = np.array([
        math.log(112.0 * camera[0]), 0.0, 0.0, 0.0,
        112.0 * (1.0 + camera[0] * camera[1]),
        112.0 * (1.0 - camera[0] * camera[2]),
        math.log(float(baseline_camera["f_px"])),
    ])
    if initialize_from_baseline:
        initial_camera = np.concatenate([
            [math.log(float(baseline_camera["sc"]))],
            cv2.Rodrigues(np.asarray(baseline_camera["R"], dtype=np.float64))[0].reshape(-1),
            [float(baseline_camera["tx"]), float(baseline_camera["ty"]),
             math.log(float(baseline_camera["f_px"]))],
        ])
    initial = np.concatenate([initial_camera, shape, expression])
    lower = np.concatenate([np.full(7, -np.inf), np.full(100, -3.4), np.full(50, -3.5)])
    upper = np.concatenate([np.full(7, np.inf), np.full(100, 3.4), np.full(50, 3.5)])
    lower[6], upper[6] = focal_prior - 0.65, focal_prior + 0.65
    initial = np.clip(initial, lower + 1e-9, upper - 1e-9)
    weights = np.ones(68, dtype=np.float64)
    weights[:17] = 0.65
    weights[27:36] = 1.45
    weights[36:48] = 1.35
    weights[48:68] = 1.15

    def camera_dict(q):
        return {"R": cv2.Rodrigues(q[1:4])[0].tolist(), "sc": math.exp(q[0]),
                "f_px": math.exp(q[6]), "tx": q[4], "ty": q[5]}

    def residual(q):
        landmarks = landmark_template + landmark_shape @ q[7:107] + landmark_expression @ q[107:157]
        projected = current_project(landmarks, camera_dict(q))
        return np.concatenate([
            ((projected - observed) * weights[:, None]).ravel(),
            0.022 * iod * q[7:107],
            0.040 * iod * q[107:157],
            [0.25 * iod * (q[6] - focal_prior)],
        ])

    started = time.perf_counter()
    solution = least_squares(residual, initial, bounds=(lower, upper), max_nfev=120)
    q = solution.x
    neutral = template + shape_dirs @ q[7:107]
    posed = neutral + expression_dirs @ q[107:157]
    landmarks = landmark_template + landmark_shape @ q[7:107] + landmark_expression @ q[107:157]
    projected = current_project(landmarks, camera_dict(q))
    report = {
        "camera": camera_dict(q),
        "shape": q[7:107],
        "expression": q[107:157],
        "landmarks_px": projected,
        "solve_s": time.perf_counter() - started,
        "evaluations": int(solution.nfev),
        "optimality": float(solution.optimality),
        "shape_coefficient_max_abs": float(np.max(np.abs(q[7:107]))),
        "expression_coefficient_max_abs": float(np.max(np.abs(q[107:157]))),
    }
    return report, neutral, posed, projected


def load_deca(deca_root: Path, checkpoint_path: Path, flame_model: Path):
    import torch
    from photo_to_character import install_chumpy_shim

    install_chumpy_shim()
    sys.path.insert(0, str(deca_root))
    from decalib.models.decoders import Generator
    from decalib.models.encoders import ResnetEncoder
    from decalib.models.FLAME import FLAME
    from decalib.utils.config import cfg

    config = cfg.clone()
    config.model.flame_model_path = str(flame_model)
    config.model.flame_lmk_embedding_path = str(deca_root / "data" / "landmark_embedding.npy")
    config.model.use_tex = False
    checkpoint = torch.load(checkpoint_path, map_location="cpu", weights_only=False)
    coarse_encoder = ResnetEncoder(outsize=236)
    detail_encoder = ResnetEncoder(outsize=128)
    detail_decoder = Generator(latent_dim=181, out_channels=1, out_scale=config.model.max_z)
    coarse_encoder.load_state_dict(checkpoint["E_flame"], strict=True)
    detail_encoder.load_state_dict(checkpoint["E_detail"], strict=True)
    detail_decoder.load_state_dict(checkpoint["D_detail"], strict=True)
    flame = FLAME(config.model)
    for model in (coarse_encoder, detail_encoder, detail_decoder, flame):
        model.eval()
    return config, coarse_encoder, detail_encoder, detail_decoder, flame


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--input", type=Path, required=True, help="Aligned 224x224 input image")
    parser.add_argument("--baseline", type=Path, required=True, help="Current photo_to_character output directory")
    parser.add_argument("--deca-root", type=Path, required=True)
    parser.add_argument("--checkpoint", type=Path, required=True)
    parser.add_argument("--flame-model", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--threads", type=int, default=1)
    args = parser.parse_args()

    started = time.perf_counter()
    import torch
    torch.set_num_threads(args.threads)
    torch.set_num_interop_threads(1)
    image = np.asarray(Image.open(args.input).convert("RGB"), dtype=np.uint8)
    if image.shape[:2] != (224, 224):
        raise ValueError(f"DECA experiment requires an aligned 224x224 image, got {image.shape[1]}x{image.shape[0]}")
    baseline_meta = json.loads((args.baseline / "character_meta.json").read_text())
    observed = np.asarray(baseline_meta["landmarks_68_px"], dtype=np.float64)
    if observed.shape != (68, 2):
        raise ValueError("Baseline must contain 68 observed landmarks")

    args.out.mkdir(parents=True, exist_ok=True)
    config, coarse_encoder, detail_encoder, detail_decoder, flame = load_deca(
        args.deca_root.resolve(), args.checkpoint.resolve(), args.flame_model.resolve())
    tensor = torch.from_numpy(image.copy()).permute(2, 0, 1).unsqueeze(0).float() / 255.0
    inference_started = time.perf_counter()
    with torch.no_grad():
        parameters = coarse_encoder(tensor)
        detail_code = detail_encoder(tensor)
        shape, _, expression, pose, camera, _ = torch.split(parameters, [100, 50, 50, 6, 3, 27], dim=1)
        vertices, landmarks, _ = flame(shape_params=shape, expression_params=expression, pose_params=pose)
        neutral, _, _ = flame(shape_params=shape, expression_params=torch.zeros_like(expression),
                              pose_params=torch.zeros_like(pose))
        displacement = detail_decoder(torch.cat([pose[:, 3:], expression, detail_code], dim=1))
    inference_seconds = time.perf_counter() - inference_started

    vertices_np = vertices[0].numpy().astype(np.float64)
    neutral_np = neutral[0].numpy().astype(np.float64)
    landmarks_np = landmarks[0].numpy().astype(np.float64)
    camera_np = camera[0].numpy().astype(np.float64)
    deca_landmarks = deca_project(landmarks_np, camera_np, 224, 224)
    deca_points = deca_project(vertices_np, camera_np, 224, 224)

    current_vertices = np.load(args.baseline / "flame_posed.npy").astype(np.float64)
    current_camera = baseline_meta["camera"]
    current_points = current_project(current_vertices, current_camera)
    embedding = np.load(args.deca_root / "data" / "landmark_embedding.npy", allow_pickle=True, encoding="latin1").item()
    faces = flame.faces_tensor.numpy()
    landmark_faces = np.asarray(embedding["full_lmk_faces_idx"]).reshape(-1)
    landmark_bary = np.asarray(embedding["full_lmk_bary_coords"]).reshape(-1, 3)
    current_landmarks_3d = np.einsum("lk,lkc->lc", landmark_bary, current_vertices[faces[landmark_faces]])
    current_landmarks = current_project(current_landmarks_3d, current_camera)

    hybrid, hybrid_neutral, hybrid_posed, hybrid_landmarks = refine_deca_identity(
        flame, shape[0].numpy(), expression[0].numpy(), camera_np, observed, faces, embedding, current_camera)
    expanded, expanded_neutral, expanded_posed, expanded_landmarks = refine_deca_identity(
        flame, np.zeros(100), np.zeros(50), camera_np, observed, faces, embedding, current_camera,
        initialize_from_baseline=True)
    hybrid_points = current_project(hybrid_posed, hybrid["camera"])
    expanded_points = current_project(expanded_posed, expanded["camera"])
    np.savez_compressed(args.out / "deca_hybrid_reconstruction.npz",
                        shape=hybrid["shape"], expression=hybrid["expression"],
                        vertices=hybrid_posed.astype(np.float32), neutral=hybrid_neutral.astype(np.float32),
                        landmarks_px=hybrid_landmarks.astype(np.float32))
    write_obj(args.out / "deca_hybrid_photo.obj", hybrid_posed, faces)
    write_obj(args.out / "deca_hybrid_neutral.obj", hybrid_neutral, faces)
    write_obj(args.out / "expanded_zero_photo.obj", expanded_posed, faces)
    write_obj(args.out / "expanded_zero_neutral.obj", expanded_neutral, faces)

    np.savez_compressed(args.out / "deca_reconstruction.npz",
                        shape=shape[0].numpy(), expression=expression[0].numpy(), pose=pose[0].numpy(),
                        camera=camera_np, detail=detail_code[0].numpy(),
                        vertices=vertices_np.astype(np.float32), neutral=neutral_np.astype(np.float32),
                        displacement=displacement[0, 0].numpy().astype(np.float32),
                        landmarks_px=deca_landmarks.astype(np.float32))
    write_obj(args.out / "deca_photo.obj", vertices_np, faces)
    write_obj(args.out / "deca_neutral.obj", neutral_np, faces)

    current_render = render_clay(current_vertices @ np.asarray(current_camera["R"]).T, faces, current_points)
    deca_render = render_clay(vertices_np, faces, deca_points)
    hybrid_render = render_clay(hybrid_posed @ np.asarray(hybrid["camera"]["R"]).T, faces, hybrid_points)
    expanded_render = render_clay(expanded_posed @ np.asarray(expanded["camera"]["R"]).T, faces, expanded_points)
    current_overlay = overlay_landmarks(image, observed, current_landmarks, "Current FLAME fit (blue)", (40, 100, 240))
    deca_overlay = overlay_landmarks(image, observed, deca_landmarks, "DECA 2021 (red)", (240, 50, 50))
    hybrid_overlay = overlay_landmarks(image, observed, hybrid_landmarks, "DECA-init + refinement (yellow)", (240, 220, 40))
    expanded_overlay = overlay_landmarks(image, observed, expanded_landmarks, "Expanded basis, zero init (magenta)", (240, 40, 240))
    source_panel = cv2.resize(image, (448, 448), interpolation=cv2.INTER_NEAREST)
    cv2.putText(source_panel, "Source", (12, 30), cv2.FONT_HERSHEY_SIMPLEX, 0.7, (30, 30, 30), 2, cv2.LINE_AA)
    cv2.putText(current_render, "Current FLAME", (12, 30), cv2.FONT_HERSHEY_SIMPLEX, 0.7, (30, 30, 30), 2, cv2.LINE_AA)
    cv2.putText(deca_render, "DECA coarse geometry", (12, 30), cv2.FONT_HERSHEY_SIMPLEX, 0.7, (30, 30, 30), 2, cv2.LINE_AA)
    cv2.putText(hybrid_render, "DECA-init refined", (12, 30), cv2.FONT_HERSHEY_SIMPLEX, 0.7, (30, 30, 30), 2, cv2.LINE_AA)
    cv2.putText(expanded_render, "Expanded basis, zero init", (12, 30), cv2.FONT_HERSHEY_SIMPLEX, 0.55, (30, 30, 30), 2, cv2.LINE_AA)
    comparison = np.concatenate([source_panel, current_render, deca_render, hybrid_render, expanded_render], axis=1)
    Image.fromarray(comparison).save(args.out / "geometry_comparison.png")
    Image.fromarray(np.concatenate([current_overlay, deca_overlay, hybrid_overlay, expanded_overlay], axis=1)).save(args.out / "landmark_comparison.png")

    metrics = {
        "schema": "cc_identity_model_experiment_v1",
        "research_only": True,
        "input": {"path": str(args.input.resolve()), "sha256": sha256(args.input), "resolution": [224, 224]},
        "checkpoint": {"path": str(args.checkpoint.resolve()), "sha256": sha256(args.checkpoint)},
        "deca_root": str(args.deca_root.resolve()),
        "baseline": str(args.baseline.resolve()),
        "observed_landmarks": "CharacterCreator MediaPipe 478 to iBUG68 mapping; green in overlays",
        "current": landmark_metrics(current_landmarks, observed),
        "deca": landmark_metrics(deca_landmarks, observed),
        "deca_hybrid": {
            **landmark_metrics(hybrid_landmarks, observed),
            "solve_s": hybrid["solve_s"],
            "evaluations": hybrid["evaluations"],
            "optimality": hybrid["optimality"],
            "shape_coefficient_max_abs": hybrid["shape_coefficient_max_abs"],
            "expression_coefficient_max_abs": hybrid["expression_coefficient_max_abs"],
            "camera": hybrid["camera"],
        },
        "expanded_zero": {
            **landmark_metrics(expanded_landmarks, observed),
            "solve_s": expanded["solve_s"],
            "evaluations": expanded["evaluations"],
            "optimality": expanded["optimality"],
            "shape_coefficient_max_abs": expanded["shape_coefficient_max_abs"],
            "expression_coefficient_max_abs": expanded["expression_coefficient_max_abs"],
            "camera": expanded["camera"],
        },
        "performance": {
            "threads": args.threads,
            "inference_and_decode_s": inference_seconds,
            "total_s": time.perf_counter() - started,
            "max_rss_mib": resource.getrusage(resource.RUSAGE_SELF).ru_maxrss / 1024.0,
        },
        "limitations": [
            "Single public aligned image; no ground-truth scan or identity holdout.",
            "Landmark agreement measures image correspondence, not metric shape accuracy.",
            "Clay renders show coarse geometry; the DECA displacement field is saved but not rendered as native geometry.",
            "DECA code and checkpoint are used locally under their non-commercial research licence.",
        ],
    }
    (args.out / "comparison.json").write_text(json.dumps(metrics, indent=2) + "\n")
    print(json.dumps({"current_rms_px": metrics["current"]["all_68"]["rms_px"],
                      "deca_rms_px": metrics["deca"]["all_68"]["rms_px"],
                      "deca_hybrid_rms_px": metrics["deca_hybrid"]["all_68"]["rms_px"],
                      "expanded_zero_rms_px": metrics["expanded_zero"]["all_68"]["rms_px"],
                      "inference_and_decode_s": inference_seconds,
                      "hybrid_solve_s": hybrid["solve_s"],
                      "max_rss_mib": metrics["performance"]["max_rss_mib"],
                      "out": str(args.out)}, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
