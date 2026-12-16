# GPU photorealism benchmark (GTX 950M)

Cost of the new lighting features (key-light shadow map + pre-integrated skin + exact sRGB) against the legacy
renderer, in the same binary and session, on the real Face5 character (long curly strand hair, SMPL body, garments).

## Setup

| | |
|---|---|
| GPU | NVIDIA GeForce GTX 950M/PCIe/SSE2, 4096 MiB, GL 3.3.0 NVIDIA 576.28 (verified by `studio.gpu`, `kind: nvidia`, `software: false`) |
| Binary | `build/windows-mingw-release/bin/character-creator.exe`, this branch, Release (MinGW GCC 12.2) |
| Script | `tests/bench_render_features.py` (default: 3 repetitions x 6 s windows per arm) |
| Arms | **legacy**: shadows off, legacy skin, legacy output. **full**: shadows on, pre-integrated skin, exact sRGB |
| Order | interleaved A/B, alternating which arm goes first, so background load affects both |
| Metrics | `studio.get_performance`: mean FPS, 1 % low (= 1000 / p99 frame time), p50 / p99 frame ms, CPU stages; shadow pass GPU ms from GL timestamp queries |
| Raw data | `artifacts/bench/render_features/bench.json` (local) |

Viewport 868 x 838. Medians over the three windows are shown.

## Results

| Scene | Tier | Arm | FPS mean | 1 % low | p50 ms | p99 ms | Shadow pass GPU ms |
|---|---|---|---|---|---|---|---|
| Face close-up | Interactive (2048 map) | legacy | 115.8 | 61.6 | 8.32 | 16.23 | - |
| | | full | 112.8 | 60.0 | 8.60 | 16.67 | 0.16 |
| Face close-up | Still capture (4096 map) | legacy | 81.3 | 42.4 | 12.10 | 23.60 | - |
| | | full | 69.2 | 35.8 | 14.29 | 27.97 | 1.03 |
| Full body, walk + garments | Interactive | legacy | 35.0 | 28.3 | 27.83 | 35.35 | - |
| | | full | 33.5 | 26.3 | 28.99 | 38.08 | 0.70 |
| Facial animation (expression every 0.25 s) | Interactive | legacy | 120.2 | 64.6 | 7.95 | 15.48 | - |
| | | full | 117.1 | 62.7 | 8.18 | 15.94 | 0.16 |

Reading:
- **Interactive tier: +0.3 ms per frame** (about 3 % FPS). The shadow pass itself is 0.16 ms at 2048.
- **Still-capture tier: +2.2 ms at p50** (81 to 69 FPS). 1.03 ms is the 4096 shadow pass; the rest is the 16+16-tap PCSS
  lookup in the face, eye, body and garment shaders at full resolution. This tier is for stills, and 69 FPS is well
  above the 30 FPS floor.
- **Full-body walk is CPU-bound** (about 30 ms CPU per frame, the same in both arms). GPU features are within run-to-run
  spread there (window FPS 32-36 in both arms).
- In the face scenes `present.swap` is the largest CPU stage (3-11 ms): the CPU waits for the GPU. Those scenes are
  GPU-bound, which is where the feature cost shows.

## Memory

The driver's NVX counter reports the same available VRAM in both arms, because the depth texture stays allocated once
created, so the counter cannot isolate the feature. Computed sizes: shadow depth texture 16 MiB at 2048, 64 MiB at 4096
(DEPTH_COMPONENT24, stored as 4 B/texel); skin LUT 256 KiB (256 x 128 RGBA16F). `render.features` reports the
allocated map size as `memory_mb`. Total available VRAM stayed at 3.66-3.73 GiB of 4 GiB in all scenes.

## CPU stages relevant to GPU deformation

From the same windows (legacy and full alike):

| Scene | Stage | mean ms / frame |
|---|---|---|
| Body walk | `body.sync` (pose + cloth + upload) | 23.6 |
| | `body.pose` (skinning + collider update) | 11.0, of which `body.pose.collider` 6.1 |
| | `body.cloth` (XPBD) | 11.3, of which `body.cloth.body_collision` 8.4 |
| Facial animation | `face.evaluate_upload` (rig evaluate + VBO upload) | 0.44 (rig 0.35) |

The decision these numbers support is in [../rendering/body_gpu_deformation.md](../rendering/body_gpu_deformation.md).

## Caveats

- One laptop, mains power, one run of 3 x 6 s windows per arm and scene. The interleaving controls for drift, not for
  thermal state across the whole run.
- 1 % low here is 1000 / p99. The editor also reports a mean-of-slowest-1 % variant (`fps_1pct_low_mean`), which is
  lower.
- No other GPUs were measured, so no number here applies to other hardware.
