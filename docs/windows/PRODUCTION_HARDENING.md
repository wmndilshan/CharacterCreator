# Windows production hardening: overview

Branch `feature/windows-production-hardening`, from `b838639` (main after the native Windows port). It has not been
pushed or merged. Machine: i7-6700HQ, GTX 950M, Windows 10, MinGW-w64 GCC 12.2.

| Area | Outcome | Detail |
|---|---|---|
| Body animation FPS | **Mean 18.75 → 32.17 FPS** (×1.72); 1 % low 12.5 → 24.7; p99 80 → 40 ms. Mean ≥ 30 met; **1 % low ≥ 30 not met.** | [ANIMATION_PERFORMANCE.md](ANIMATION_PERFORMANCE.md) |
| CPU profiler | `cc_perf`: per-stage mean, p50, p95, p99, max, calls, allocations and upload bytes per frame, over the bridge (`studio.get_performance` → `cpu`) | [ANIMATION_PERFORMANCE.md](ANIMATION_PERFORMANCE.md) |
| GPU benchmarks | All scenes, VSync on and off, NVIDIA renderer verified from the GL context | [GPU_BENCHMARKS.md](GPU_BENCHMARKS.md) |
| GUI regressions | `state.features` canonical and persisted; vertex 815 grazing-angle pick on Girl and Face5 | [GUI_REGRESSIONS.md](GUI_REGRESSIONS.md) |
| Agent | e2e A, B, C, D, J all pass; B's hair-colour defect fixed; one live DeepSeek run verified | [AGENT_TESTING.md](AGENT_TESTING.md) |
| Photo → head | GUI workflow end to end; 3 pipeline bugs fixed (the scan-detail bake had never completed) | [PHOTO_PIPELINE.md](PHOTO_PIPELINE.md) |
| clo3d | Read-only audit; 44 uncommitted entries in `D:\clo3d` untouched, none overlap the vendored subset; the vendored patch is regenerated | [CLO3D_COMPATIBILITY.md](CLO3D_COMPATIBILITY.md) |
| Build | main.cpp rebuild 18–20 → ~10 min (`CC_MAIN_TU_OPT=-O2`), with no measured runtime cost | [BUILD_OPTIMIZATION.md](BUILD_OPTIMIZATION.md) |
| Modularisation | `cc/app/AppConfig`, `cc_perf`, `StbImageWrite.cpp` out of main.cpp; next steps ordered | [MODULE_REFACTOR.md](../architecture/MODULE_REFACTOR.md) |
| Stability | Bridge shutdown-hang regression test; three full GUI regression runs; one open layout flake | [TESTING.md](TESTING.md) |
| Linux | **Not verified on this branch** (no Linux machine was available) | below |
| Final verdict | | [FINAL_VERIFICATION.md](FINAL_VERIFICATION.md) |

## Commits

| Commit | Change |
|---|---|
| `bc3bd75` feat(perf) | CPU frame-stage profiler, allocation counter, frame instrumentation, `ab_summary.py` |
| `60f7e75` perf(body) | parallel collider exterior hull / arm facing and cloth collision loops (exact results) |
| `5ebec4d` perf(face) | parallel rig passes; identity/sculpt stage cache with an exactness test |
| `f811eae` perf(hair) | moving-head light-volume march on the worker thread; parallel march |
| `7d85f9d` fix(editor) | `state.features` as the canonical Feature Editor table; save/reload round trip test |
| `3edef3d` fix(face-mesh) | depth-aware double-precision picking with a silhouette snap |
| `63abe39` fix(hair) | colour edits regenerate the groom; highlight pigment in the typed command and agent tool; `tools/hair_tone.py` |
| `fe8d7c2` test(agent) | scenario D checks the engine's documented fit rule |
| `08eb4e0` test(bridge) | regression test for the shutdown hang with unread replies |
| `7665f8c` build | main.cpp at a separate optimisation level (first -O1) |
| `f6b6233` refactor(app) | command line into `cc/app/AppConfig` |
| `74f6e9f` fix(pipeline) | scan-detail bake: recursion, import-time exit, self-recursive copy |
| `993df60` perf(build) | -O2 default and stb_image_write in its own -O3 TU; fixes the -O1 latency regression |

## Security and licensing

- **Restricted assets.** The Girl scan, FLAME, SMPL, the scan base and the photo-build outputs are not in Git.
  `artifacts\` is git-ignored. The committed evidence (`evidence/production_hardening_evidence.json`) contains numbers,
  test names and relative paths only.
- **No uploads.** No restricted asset, render or photograph was sent to an external service. The live agent run sent
  text only (`FB_CLOUD_VISION` unset).
- **Credentials.** The DeepSeek key was used only as an environment variable. A grep of `artifacts\` and
  `agent\dist\` found no trace of it, and no commit contains it.
- **Bridge.** Local named pipe only (`PIPE_REJECT_REMOTE_CLIENTS`, a current-user DACL), with no network listener.
- **Licences.** Building and running on Windows does not change the asset licences. FLAME 2020 and SMPL are
  non-commercial research licences, and the scan base is personal/non-commercial. The project is **not** commercially
  distributable on the strength of this work.

## Linux

The changes use the existing platform layer (`cc::platform`) and portable C++/OpenMP. The three pipeline bugs are
platform-independent in the code. The import-time exit only triggers where the optional ear research code is
missing. Nothing on this branch was built or run
on Linux, so Linux compatibility is **unverified**. No Linux result is reported as a Windows pass, or the other way
round.
