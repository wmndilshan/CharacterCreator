# Final verification: `feature/windows-production-hardening`

Final build `993df60`, measured on 2026-12-15 (i7-6700HQ, GTX 950M driver 576.28, Windows 10, MinGW GCC 12.2, AC
power, 35–60 % uncontrolled background CPU load). Baseline `b838639`. Machine-readable:
[evidence/production_hardening_evidence.json](evidence/production_hardening_evidence.json).

## Verdict: **MAJOR_ANIMATION_PERFORMANCE_AND_RELIABILITY_ADVANCE**

It is not `WINDOWS_PRODUCTION_HARDENING_VERIFIED`, for three reasons:
- the body-animation 1 % low is 24.7–26.0 FPS, short of the 30 FPS target;
- one GUI layout flake is still open;
- Linux was not verified.

Every other target listed below was met and measured.

## Per area

| Area | Target | Result | Status |
|---|---|---|---|
| Body animation mean FPS | ≥ 30 | 18.75 → **32.17** (interleaved A/B, ×1.72); 33.2 standalone | **met** |
| Body animation 1 % low | ≥ 30 | 12.5 → **24.7** (percentile; 26.0 standalone) | **not met**. Remaining: cloth body collision ~9 ms, pose collider ~6 ms per frame |
| Other scenes | no regression | cloth 62.1 → 61.2 (paired 0.96–1.04, 1 % low 36 → 45), static 258 → 267, head 288 | met |
| Latency | no regression | capture 292 ms (baseline 292–313); hair switch 3084–3292 ms (baseline 3069–3272) | met, after fixing an -O1 regression this branch had introduced |
| Collision / quality | unchanged | collision on; exact parallel loops; the sculpt cache matches cache-off output (`test_rig_cache.py` 5/5) | met |
| CPU profiler | per-stage stats | mean/p50/p95/p99/max, calls, allocations, upload bytes; `perf_profiler` unit test | met |
| GPU proof | real dGPU | `GL_RENDERER` NVIDIA GTX 950M, not software, timer queries; `--require-gpu NVIDIA` enforced | met |
| `state.features` | coherent, round trip | `test_feature_editor` 12/12 incl. save → new process → load | met |
| Girl vertex 815 pick | depth/mesh-aware | `face_mesh_girl` 18/18, `face_mesh_face5` 18/18; no hitbox enlargement | met |
| Agent B / D | real checks | B 8/8 (rendered hair redness 21.9 → 2.1), D 7/7 (engine fit rule) | met |
| Agent live | real model | DeepSeek: done, all verified, 3 tool errors self-recovered, text only | met (one run) |
| Photo → head | end to end | GUI build 240 s; scan detail now completes (98 % coverage); real ears unavailable | met, with the limits in PHOTO_PIPELINE.md |
| GLB | valid | research (62,416 v, 24 joints, 3 images, 1 animation) and redistributable (2,562 v) exports: structural check and trimesh reload PASS | met |
| Bridge shutdown hang | regression test | `ipc_shutdown` catches the old `FlushFileBuffers` hang (watchdog exit 2), passes with the fix | met |
| clo3d | preserve local work | 44 uncommitted entries in `D:\clo3d` untouched before and after; no overlap with the vendored `cpp/` | met |
| Build time | shorter | main.cpp rebuild 18–20 → ~10 min | met |
| Modularisation | start | AppConfig, cc_perf, StbImageWrite out of main.cpp; StudioContext plan | started |
| Linux | only if verified | not built or run | **unverified** |

## Test runs on the final build

| Run | Result |
|---|---|
| `ctest --preset windows-mingw-release -LE slow` | 6/6 pass |
| `tests/run_all.py` run 3 | 14/14 pass |
| `gpu_bench.py --vsync both --require-gpu NVIDIA` | completed; all scenarios measured |
| body A/B against `b838639` | 3 interleaved pairs |

On earlier builds of this branch, with the same test sources:

| Run | Result |
|---|---|
| `tests/run_all.py` run 1 | 12/14: `garment` + `capture` layout errors |
| `tests/run_all.py` run 2 | 14/14 |
| garment + capture alone, twice | pass, pass |
| agent unit | 4/4 |
| agent e2e A B C D J | all pass |
| `test_rig_cache.py` | 5/5 |
| `test_photo_workflow.py` | build and five captures, scan detail ok |

**Flake.** `garment` and `capture` failed together once in five runs, each early and with a layout error
(`CONTROL_OCCLUDED` / `CONTROL_CLIPPED`). This is consistent with an editor window that came up smaller than
configured. It is open: not reproduced and not explained.

## Not done

- **1 % low ≥ 30 FPS.** The next work is the cloth body-collision projection and the pose collider. The CPU profile
  in ANIMATION_PERFORMANCE.md lists the stages.
- **Faster hair switch and capture.** Both are now at the baseline, not below it:
  - groom generation is about 2.1 s of the switch and is already parallel;
  - PNG encoding is about 200 ms of the capture.
- **Further main.cpp extraction** (StudioContext and BridgeDispatch), planned in MODULE_REFACTOR.md.
- **Linux verification.**
