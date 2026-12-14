# Performance on Windows

Measured on the native Windows build, rendering on the **NVIDIA GeForce GTX 950M**. Every number on this page comes
from `tools/bench/gpu_bench.py`. That script stores the GPU record (`studio.gpu`), the OS and the power state next
to the results, so a number cannot be separated from the hardware it was measured on. No numbers from earlier
Linux/Intel runs are reused here.

## How to measure

```powershell
.\.venv\Scripts\python.exe tools\bench\gpu_bench.py --vsync both --seconds 12 --require-gpu NVIDIA
# -> artifacts\perf\<timestamp>\gpu_bench.json (+ an editor log per session)
```

For each scenario the script resets the editor's frame-time window (`studio.get_performance reset=true`), waits
`--seconds`, then reads the editor's own counters. The window holds the last 900 frames.

| Metric | Meaning |
|---|---|
| mean FPS | frames ÷ total frame time over the window |
| 1 % low | mean FPS of the slowest 1 % of frames (`fps_1pct_low_mean`) |
| p50 / p99 | median and 99th-percentile frame time (ms) |

`--require-gpu NVIDIA` makes every editor session exit with code 3 if it is not rendering on the NVIDIA GPU, so a
run on the wrong GPU cannot be recorded.

## Test system

| | |
|---|---|
| GPU | NVIDIA GeForce GTX 950M, 4 GiB; driver 32.0.15.7628 (`3.3.0 NVIDIA 576.28`); Optimus laptop with Intel HD 530 |
| CPU | 8 logical cores; 16 GB RAM |
| OS | Windows 10 Home 22H2 (10.0.19045) |
| Power | on AC power (recorded by the script) |
| Build | `windows-mingw-release` (GCC 12.2, `-O3 -march=native`, static) |
| Scene | Girl head, `ponytail_low` groom (27,280 strands), 1440×900 window; full-body scenes wear the default outfit (tee, jeans, shoes) |

## Results

Run `artifacts/perf/20261215-035747` (12 s per scenario). The earlier run `20261215-033756` agrees within a few
percent and is shown in the last column for repeatability.

### VSync off

| Scenario | mean FPS | 1 % low | p50 ms | p99 ms | earlier run, mean FPS |
|---|---:|---:|---:|---:|---:|
| Head + hair only | 316.6 | 134.7 | 2.91 | 5.16 | 324.6 |
| Full body, outfit, cloth simulation **off** | 302.8 | 206.3 | 3.25 | 4.53 | 295.8 |
| Full body, outfit, cloth simulation **on** | 76.5 | 55.3 | 12.96 | 16.77 | 73.3 |
| Full body, cloth on, AI Assistant panel open | 75.6 | 28.5 | 12.81 | 32.94 | 74.6 |
| Full body, cloth on, motion "Idle (breathing)" playing | 20.3 | 13.7 | 48.24 | 71.47 | 19.9 |

### VSync on (60 Hz panel)

| Scenario | mean FPS | 1 % low | p50 ms | p99 ms |
|---|---:|---:|---:|---:|
| Head + hair only | 60.2 | 55.3 | 16.68 | 17.82 |
| Full body, cloth off | 60.0 | 58.7 | 16.66 | 16.88 |
| Full body, cloth on | 60.2 | 45.3 | 16.66 | 17.96 |
| Full body, cloth on, AI panel open | 59.5 | 29.3 | 16.66 | 33.09 |
| Full body, cloth on, motion playing | 20.7 | 13.8 | 47.49 | 72.24 |

### Latencies

| Operation | Median | Notes |
|---|---:|---|
| Hairstyle switch (`hair.style` → idle) | 2.71 s | 4 switches: 2.34–3.70 s; strand generation and upload with the full body in the scene |
| Viewport capture (`studio.capture_viewport` round trip, PNG written) | 254 ms | 6 captures: 240–264 ms |

## What limits the frame rate

- **The GPU is not the bottleneck.** The full clothed body with hair renders at ~300 FPS (3.3 ms p50) when nothing
  is simulated. The GPU's share of any frame below is at most about that.
- **Cloth simulation is CPU-bound.** With cloth on, the median frame is 13 ms, and
  `body.cloth.stats.step_ms` reports ~10–11 ms per cloth step. With VSync on, this still holds 60 FPS, with
  1 % lows of about 45 FPS.
- **The AI panel adds occasional 33 ms frames.** The mean is unchanged, but the 1 % low halves (≈ 29 FPS). This
  happens with the assistant not started, so it is the panel's own UI work, not model calls.
- **Body animation is the weak spot: ~20 FPS.** This is not mainly the cloth: with cloth simulation off it is still
  only 24 FPS (40 ms per frame; `artifacts/perf/anim_probe/anim_probe.json`). Eight main-thread samples taken with
  gdb while animating show the time spread over CPU stages that run on every posed frame:

  | Samples | Stage |
  |---:|---|
  | 2 | `clo3d::DeformableBodyCollider::updateExteriorMask` (ray-winding inside tests) in `BodySystem::poseNow`, even when no garment is simulated |
  | 2 | `FBHairRenderer::computeLightVolume` (CPU hair light volume, recomputed as the head moves) |
  | 1 | `zdskin::computeVertexNormals` (body normals) |
  | 1 | `AnatomyController::evaluate` (face rig) |
  | 2 | driver waits inside `glUniform*` during draw, a CPU/GPU synchronisation point |

  These stages are platform-neutral CPU work. Likely first steps, not yet done:
  - skip the collider's exterior-mask update when no dynamic garment is visible;
  - update the hair light volume at a lower rate;
  - find the synchronising GL call.

Nothing on this page is a target that has been met. It is the measured state of the Windows build on this laptop.
