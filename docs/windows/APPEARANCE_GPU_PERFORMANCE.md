# Appearance phase: GPU performance

**Hardware:** NVIDIA GeForce GTX 950M (4 GiB), driver 576.28, OpenGL 3.3 core, GLSL 3.30 (reported by the editor's
`[gpu]` line).

**Requirements check:** no compute shaders and no new GL extensions. Every addition is a fragment-shader change or a
CPU rebuild step.

**Tool:** `tools/appearance/gpu_perf.py artifacts/appearance/perf S7` (raw data in `perf/gpu_perf.json`, local).

**Measurement setup:**

- the editor's own frame statistics (`studio.get_performance`, reset before each run);
- about 1,300 frames per configuration;
- subject S7 after the photo build, front portrait, Studio Key lighting, 1440×900 window, MSAA 4×.

## Frame time per configuration

| Configuration | Mean ms | p50 ms | p99 ms | Mean fps | 1 %-low fps |
|---|---:|---:|---:|---:|---:|
| Everything on, calibrated tone map | 6.27 | 5.91 | 11.21 | 159 | 89 |
| Everything on, legacy tone map | 6.25 | 5.92 | 11.23 | 160 | 89 |
| Beard off (hair on) | 6.04 | 5.73 | 10.78 | 166 | 92 |
| Hair off, beard on | 5.63 | 5.55 | 7.30 | 178 | 137 |
| Hair and beard off | 5.51 | 5.41 | 7.41 | 181 | 135 |

**Scene contents:**

- scalp hair: S7's `curly_top` groom, 67,703 strands and 466,648 points;
- beard: 5,583 strands at the photo build's starting density. The fitted beard has 10,366; see below.

**No frame exceeded 100 ms, and none exceeded twice the median.**

## Reading the numbers

- **Calibrated tone map:** no measurable cost (+0.02 ms mean, within noise). It is a few ALU operations per fragment in
  the existing shaders.
- **Strand beard:**
  - with hair on, the beard costs 0.23 ms mean;
  - with hair off, 0.12 ms.
  - Both include the multiplicative under-hair pass, which is one extra draw of the same strands.
- **Scalp hair:** the largest appearance cost, 0.5 ms mean, and it dominates the p99. The fitted short grooms
  (S1, S7) have fewer points than the previous phase's long session style, so their hair costs less than before.
- **UI:** ImGui takes 4.5–4.9 ms of the 6 ms frame, so the viewport is far from GPU-bound at this size.

## Beard rebuild (CPU)

`FBBeardRenderer::rebuild` logs one line per rebuild:

```
[beard] rebuild: N hairs in X ms (photo coverage P)
```

| Case | Hairs | Rebuild |
|---|---:|---:|
| S7 fit, density 1.0 → 1.82 | 7,673 / 8,523 / 10,366 | 72 / 86 / 68 ms |
| Measured round trip through the bridge (`beard_rebuild_wall_s`) | 5,583 | 0.07 s |

A rebuild runs only when a beard parameter or the mesh changes, never per frame. A slider drag rebuilds once per
changed value, at well under 0.1 s.

## Cost of the fitted beard

S7's fitted beard has 10,366 strands, 1.86× the measured 5,583. If the cost scales linearly with strand count, it would
be about 0.4 ms with hair on. That figure is an extrapolation and was not measured. Even so, the frame stays around
6.5 ms on the GTX 950M.

## Photo-build additions (CPU, offline)

Measured on S7, 623×623 front photo, CPU:

- **Facial-hair detection** (`facial_hair.analyse`): 1.6 s. The UV coverage projection reuses the skin projection's
  triangle warps.
- **Hair measurement** (`hair_analysis.analyse`, three views):
  - 10.4 s when run on its own, because it parses every view itself;
  - inside the photo build the front parse is reused, but the two side views are parsed again, so it adds roughly 7 s.
  Reusing the alignment step's side parses would remove most of that. That change has not been made.
- **Whole S7 photo builds:** 148–178 s in this phase. Facial-hair and hair measurement are about 9 s of that.

No model was added. The detector reuses MediaPipe landmarks and BiSeNet parses that the build already computes.
