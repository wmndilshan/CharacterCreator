# GPU benchmarks (Windows, final build of `feature/windows-production-hardening`)

```powershell
python tools\bench\gpu_bench.py --vsync both --require-gpu NVIDIA --out artifacts\perf\final
```

The numbers below are from `993df60` (main.cpp at -O2), `artifacts\perf\final\20261215-120039\gpu_bench.json`. The
machine-readable copy is in [evidence/production_hardening_evidence.json](evidence/production_hardening_evidence.json).

## The renderer really is the NVIDIA GPU

A window from GLFW proves nothing, and neither does the Optimus preference export (`NvOptimusEnablement`), which is
only a hint. `--require-gpu NVIDIA` makes the editor refuse to start unless the GL context itself reports NVIDIA. The
benchmark also records:

| Check | Value |
|---|---|
| `GL_RENDERER` | NVIDIA GeForce GTX 950M/PCIe/SSE2 |
| `GL_VERSION` | 3.3.0 NVIDIA 576.28 (core profile) |
| software renderer | false |
| GPU timer queries | available; per-frame GPU times are measured with `GL_TIME_ELAPSED` |
| VRAM (NVX_gpu_memory_info) | 4096 MiB total, 3702 MiB free at start |

[GPU_RENDERING.md](GPU_RENDERING.md) covers how the dGPU is selected and verified.

## Results

10 s per scenario, Girl head, `ponytail_low` groom. There are two definitions of "1 % low": the 99th-percentile
frame, and the mean of the slowest 1 % of frames. The second is more sensitive to single hitches.

| Scenario | VSync | Mean FPS | 1 % low (percentile) | 1 % low (worst-1 % mean) | p50 | p99 | Worst frame |
|---|---|---|---|---|---|---|---|
| head only | off | 288.0 | 168.7 | 123.3 | 3.25 ms | 5.93 ms | 25.8 ms |
| body + cloth | off | 63.5 | 49.9 | 45.0 | 15.77 ms | 20.03 ms | 26.7 ms |
| body static | off | 277.0 | 181.4 | 113.1 | 3.45 ms | 5.51 ms | 38.0 ms |
| **body animation** | off | **33.2** | **26.0** | 25.1 | 30.20 ms | 38.51 ms | 40.9 ms |
| AI panel open (body + cloth) | off | 62.5 | 48.0 | 25.9 | 15.69 ms | 20.85 ms | 114.8 ms |
| head only | on | 59.8 | 54.6 | 24.1 | 16.69 ms | 18.33 ms | 106.8 ms |
| body + cloth | on | 60.1 | 51.6 | 43.2 | 16.64 ms | 19.39 ms | 29.9 ms |
| body static | on | 60.0 | 54.6 | 32.9 | 16.66 ms | 18.30 ms | 54.0 ms |
| **body animation** | on | **33.7** | 25.4 | 22.0 | 29.31 ms | 39.44 ms | 45.9 ms |
| AI panel open (body + cloth) | on | 59.9 | 45.6 | 44.5 | 16.66 ms | 21.92 ms | 24.1 ms |

With VSync on, every scene except body animation holds the 60 Hz refresh at the median. Body animation is
CPU-bound at about 30 ms per frame; see [ANIMATION_PERFORMANCE.md](ANIMATION_PERFORMANCE.md). Single worst frames
of 50–115 ms appear in some runs. They are single hitches, not a pattern: the 99th percentile stays below 22 ms
in those scenes.

## Latency

| Measurement | Final | Baseline `b838639` (interleaved) |
|---|---|---|
| hairstyle switch (`hair.style` → idle, regenerate + upload, 4 styles) | median 3314 ms (2989–4618) in this run; 3084–3292 ms in the A/B | 3069–3272 ms |
| viewport capture (`studio.capture_viewport` round trip incl. PNG write) | median 292 ms (264–315) | 292–313 ms |

Both are at parity with the baseline. A regression found on the way (main.cpp at -O1: +30 % capture, +5 % hair
switch) was fixed before this run; see [BUILD_OPTIMIZATION.md](BUILD_OPTIMIZATION.md). These latencies were not
reduced below the baseline:
- About 2.1 s of the hair switch is groom generation (27k strands, already OpenMP-parallel). The rest is the GL
  upload and the settle.
- About 170–240 ms of the capture is stb's PNG encoder. A faster encoder would cut it, but it would be a new
  third-party dependency and was not added on this branch.

## Baseline vs final (interleaved A/B, 3 pairs, medians)

`artifacts\perf\ab_final\ab_summary.json`:

| Scenario | Baseline FPS | Final FPS | 1 % low (percentile) | p99 | Paired ratios |
|---|---|---|---|---|---|
| body animation | 18.75 | **32.17** | 12.5 → 24.7 | 80.1 → 40.5 ms | 1.69, 1.72, 1.69 |
| body + cloth | 62.12 | 61.24 | 36.5 → 45.1 | 27.4 → 22.2 ms | 0.96, 1.04, 0.99 |
| body static | 258.0 | 266.6 | 157.2 → 161.1 | 6.36 → 6.21 ms | 1.03, 1.04, 1.01 |
