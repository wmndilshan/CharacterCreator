# Body animation performance (Windows)

Baseline: `b838639` (main after the native Windows port). Candidate: `feature/windows-production-hardening`.
Machine: i7-6700HQ (4 cores / 8 threads), GTX 950M (driver 576.28), on AC power, vsync off. Background load
during the runs was 35–60 % CPU (IDE, browser, Windows Defender). Those processes were not stopped, so every
comparison is an interleaved A/B (baseline, candidate, baseline, candidate...) and the tables use medians.

## Result

Body animation scenario (`gpu_bench.py`, full body, cloth, walking motion, Girl head, `ponytail_low`). The final
build of the branch (`993df60`, main.cpp at -O2) was measured in three interleaved pairs
(`artifacts/perf/ab_final/ab_summary.json`):

| | Baseline | Final | Change |
|---|---|---|---|
| Mean FPS | 18.75 | **32.17** | ×1.72 (paired: 1.69, 1.72, 1.69) |
| 1 % low FPS (99th-percentile frame) | 12.5 | 24.7 | ×2.0 |
| p99 frame time | 80.1 ms | 40.5 ms | −49 % |

An earlier round on the same changes, with main.cpp still at -O3 (`artifacts/perf/ab_round5/`), gave 19.3 → 32.2 FPS
and a 1 % low of 12.6 → 25.2.

The standalone full benchmark of the final build (`artifacts/perf/final/`) measured:
- VSync off: mean 33.2 FPS; 1 % low 26.0 as a percentile, 25.1 as the mean of the worst 1 %.
- VSync on: mean 33.7 FPS.

- **Mean ≥ 30 FPS: met** (32.2 median of the A/B, 33.2 in the standalone run).
- **1 % low ≥ 30 FPS: not met** (24.7–26.0). The remaining bottleneck is below.

Collision detection, cloth quality, substep count and rig quality are unchanged. Every change is either exact
(identical results) or moves work off the main thread; see "Quality" below.

The other body scenarios show no significant change. They vary by about ±8 % between runs under this
background load. A dedicated five-pair cloth run (`artifacts/perf/cloth_ab`) gave a median of 57.5 FPS for the
baseline and 58.4 FPS for the candidate. In the final A/B, cloth was 62.1 → 61.2 FPS (paired 0.96, 1.04, 0.99; its
1 % low rose 36.5 → 45.1) and static was 258 → 267 FPS (paired 1.03, 1.04, 1.01).

## How it was found

The editor now has a CPU frame profiler (`app/include/cc/perf/CpuProfiler.hpp`). It records:

- per-stage mean, p50, p95, p99 and max (ms), active frames and calls per frame;
- bytes uploaded and heap allocations per stage;
- frame mean, p50, p95, p99 and max over a 4,096-frame ring.

`studio.get_performance` returns it under `cpu`, and `gpu_bench.py` stores it per scenario. Allocation counting
replaces the global `operator new`. An on/off A/B (`FB_NO_ALLOC_COUNT=1`, `artifacts/perf/alloc_ab`) showed no
measurable cost.

The first profile of the instrumented baseline put 24 ms of the 49 ms median animation frame in
`body.pose.collider`. That is the clo3d deformable body collider's exterior-hull mask: winding-number ray casts
on 6,890 SMPL vertices, recomputed every animated frame.

## Changes

| Stage | Before | After | Change |
|---|---|---|---|
| `body.pose.collider` | 24.1 ms | 6.3 ms | Exterior-mask candidate, buried-vertex and triangle loops, plus `updateArmFacing`, run as OpenMP loops (vendored `DeformableBodyCollider.h`; recorded in `app/third_party/clo3d/PROVENANCE.md` and the patch file). |
| `face.evaluate_upload` spike (blink / gaze frames) | 13–22 ms | 7 ms | 16 independent per-vertex passes in `AnatomyController::evaluate` run in parallel. The identity/sculpt stage result is cached, so a blink or jaw frame skips it. |
| `hair.update` | 4.4 ms | 1.7 ms | With physics off and the head moving, the light-volume march (2.8 ms) runs on the existing volume worker, as the physics path already does. The march itself is OpenMP-parallel. |
| `body.cloth.body_collision.post` | serial | 0.3 ms / 4 calls | Copy-in, trunk-mask and post-projection loops around the collider projection are parallel. |

### Quality: why the results are unchanged

- **Collider and rig loops.** Each iteration writes only its own element, and reads only constant inputs or
  the BVH through its non-mutating query path. `tests/native/body_collider_test.cpp` checks the parallel
  exterior mask against its serial definition, which gives 0 mismatches on 3,552 triangles. It also checks
  that the mask is identical with 1, 2, 4 and 8 threads.
- **Sculpt-stage cache.** The cache is keyed on every input of that stage:
  - the owner and mesh pointers;
  - the rest-mesh and subunit bytes;
  - the variant indices and identity blend;
  - every `HeadSculptParams` field;
  - a loader epoch;
  - the member buffer pointers.

  `static_assert`s pin the struct layout the comparison relies on. `tests/test_rig_cache.py` drives sculpt,
  blink, jaw and expression changes in the real editor. It checks that the cached and uncached
  (`FB_NO_SCULPT_CACHE=1`) evaluations give identical positions at every step, and that restoring a state
  returns the identical mesh.
- **Hair light volume.** It is asynchronous only while the head is moving, and may lag the pose by one frame.
  The physics path refreshes it every 3–5 frames, which is already the accepted quality there. Static changes,
  such as a groom upload or a light change, stay synchronous, so a capture after them is exact. The volume
  always converges to the final pose.

## Remaining bottleneck (candidate, median stage means in ms)

```
body.sync.update                  24.1   (pose 11.9 + cloth 12.2)
  body.cloth.body_collision        9.3   (4 substeps; collider project 5.8, post-seam pass 2.8)
  body.pose.collider               6.3   (exterior-hull winding-number tests, already parallel)
  body.pose.display_normals        1.9
  body.cloth.xpbd_solve            1.5   (serial Gauss-Seidel; parallelising changes results)
  body.pose.skinning               1.4
  body.pose.garment_binding        1.4
hair.update                        1.7   (pose_reset_guides 1.6)
ui                                 1.9
body.sync.neck_weld                1.3
render.scene                       0.9
```

The frame is CPU-bound in the cloth/body collision chain. Collider projection and the exterior mask are already
parallel. On this 4-core laptop under 35–60 % background load, the 8 OpenMP threads compete with other
processes, which shows up as frame-time variance (the 1 % low). Reaching a 1 % low of 30 FPS needs about 7 ms
less work per frame. The options all need a quality or architecture decision:

- an incremental exterior mask, recomputed only for regions whose joints moved;
- running cloth on a worker thread one frame behind;
- fewer collision substeps (a quality change, not made).

## Reproduce

```
set FB_EDITOR_EXE=<path to exe>
python tools\bench\gpu_bench.py --vsync 0 --require-gpu NVIDIA --skip head_only,ai_panel,hair_switch,capture --out <dir>\candidate_1
python tools\bench\ab_summary.py <dir>
```

## Video takes playing on the body (2026-12-31)

Measured with the 22.7 s solo dance take (`dance_8929228`) on the bare body, with the Video capture tab open,
on a GTX 950M laptop. nvidia-smi showed the GPU 11–15 % busy, so the frame was CPU-bound.

| Step | FPS mean | 1 % low | Frame p50 / p99 |
|---|---|---|---|
| Before | 23.3 | 13.2 | 43 ms / - |
| Body collider skipped while no garment is shown (`body.pose` 10.2 → 4.4 ms) | 31 | - | - |
| Unsaved-changes check cached (it took a full snapshot every frame: 10 ms in the top bar) | 44.4 | 28.6 | - |
| Head signature read once a frame (each preview card read four file times: 4.5 ms) | 49 | 12.5 | - / 58 ms |
| Reference-video frames decoded off the UI thread (`stbi_load` caused 40–105 ms spikes) | 52.5 | 32.6 | 18.5 / 25 ms |
| Final build, skin light spread on by default | 54.7 | 33.6 | 17.8 / 29.8 ms |

The remaining time is in `body.sync` (about 7 ms), `hair.update` (4.5 ms) and `body.pose` (4.8 ms). The `ui.*` profiler
stages name the panel that takes the time.

With clothes on, the cloth step costs 11–14 ms and playback runs at 20–21 FPS (measured while capturing the viewport every
0.4 s). Across the three take × outfit runs, penetration stayed between 0.04 % and 2 % of particles. It is about
1.5 % already at the start of the take, so it is not caused by the motion. `tests/test_cloth_motion.py` has a check
("at least three times closer than when only dragged") that sits near its threshold (ratio 2.98–3.02). Expect it
to fail now and then because of frame timing.
