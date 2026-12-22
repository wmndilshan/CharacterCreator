# Phase 7: numerical reproducibility of the photo-to-3D builder

Branch `feature/deca-guided-face-detail`, starting from `2458971`. Phase 6 found that the editor's photo builds (4
maths threads) and the research benchmark (2 threads) give geometry up to 0.13 mm apart. This phase finds where
that difference comes from, sets one numerical execution contract for every entry point, and rechecks which earlier
accuracy claims survive.

## A. Repository baseline

- HEAD `2458971`, branch `feature/deca-guided-face-detail`. The worktree held only the user's unstaged `.gitignore`
  change, which stays unstaged.
- Protected `artifacts/photo_builds/studio_photo/`: SHA-256 manifest from phase 6
  (`recon_research/bench/p6/studio_photo_p6_start.sha256`), re-checked at the start and after every build. No build
  in this phase wrote there. All phase-7 builds went to `recon_research/bench/p7/` or `recon_research/bench/runs/*_p7*`.
- Machine: Intel i5-2400 (Sandy Bridge, 4 cores, AVX but no AVX2/FMA), 7.7 GiB RAM, no CUDA. One build at a time,
  4 GB memory cap (`systemd-run MemoryMax`).

## B. Numerical environment inventory

| Component | Version / build | Threads controlled by |
|---|---|---|
| Python | 3.10.12, `../venv` (the editor resolves the same interpreter: `pythonExecutable` → `../venv/bin/python`) | – |
| NumPy | 2.2.6, bundled `scipy-openblas64` 0.3.29 (pthreads, DYNAMIC_ARCH → `Sandybridge` kernels) | `OPENBLAS_NUM_THREADS`, else `OMP_NUM_THREADS` |
| SciPy | 1.15.3, its own bundled `scipy-openblas` 0.3.28 (32-bit ints, pthreads, `Sandybridge`) | same variables, read separately |
| PyTorch | 2.12.1+cpu, MKL 2024.2 + GNU OpenMP | `OMP_NUM_THREADS` / `MKL_NUM_THREADS`, `torch.set_num_threads` |
| ONNX Runtime | 1.23.2 (MICA's SCRFD detector) | `intra_op_num_threads` (set to 2 in `identity_prior.py`) |
| MediaPipe | face landmarker (TFLite, own thread pool) | not affected by the BLAS variables |

Two separate OpenBLAS libraries are loaded into every builder process, one for NumPy and one for SciPy. Both read
their thread count once, when they are loaded. The effective counts were read from the loaded libraries
(`scipy_openblas_get_num_threads[64_]` via ctypes, `pipeline/numerics.py`):
- nothing set (the editor's case): 4 / 4, and torch 4;
- `OMP_NUM_THREADS=3`: 3 / 3 (OpenBLAS falls back to the OpenMP variable);
- a variable set after `import numpy`: ignored.

The fit is float64 throughout (`least_squares`, trust-region reflective, plus Levenberg–Marquardt for the first pose
solve). It uses no random numbers: there is no seed to fix, and repeated runs at one thread count are byte-identical
(section H).

## C. Execution entry points

Every editor path that builds a head ends in one function, `runPhotoBuilderSync` (`app/src/main.cpp`):
- the photo dialog (Generate / Refine);
- the bridge / AI agent `photo.build`;
- the Photo Workspace "Build head" (`launchPhotoTo3DWithLandmarks`);
- `--from-photo` at startup.

| Entry point | Interpreter | Thread environment (before this phase) | Prior | Arguments that differ |
|---|---|---|---|---|
| Editor (all paths above) | `../venv` | inherited from the editor: unset → **4** | `auto` (MICA in a capped child, which gets **2**) | defaults: `--ears real --scan-detail on` |
| CLI `photo_to_character.py` | caller's | caller's shell (usually unset → 4) | `auto` | caller's |
| Research `run_variants.py` | `../venv` | forced **2**; a thread override via `--env` crashed (bug, fixed in this phase) | cached MICA JSON (`bench/mica_cache`) | `--ears flame --scan-detail off` |
| Builder children: `prepare_photo_views.py` (BiSeNet, torch), `photo_points.py` | `sys.executable` | inherited from the builder | – | – |
| Editor Photo Workspace "Detect" (the same two scripts, run directly) | `../venv` | inherited from the editor → 4 | – | – |
| `safe_run.py` jobs (MICA prior, scan wrap / bake) | `sys.executable` | forced 2 | – | – |

Before this phase there was therefore no single contract: the same photo ran with 4 threads from the editor, 2 in
the benchmark and 2 in the MICA child. `--ears` / `--scan-detail` act after the FLAME fit. They change `head.obj`, not
the fitted identity (`flame_neutral.npy`), which is what the benchmark scores.

## D. Reproduction of the original discrepancy

Fixture: Washington plaster front + left + right profiles, cached MICA prior (SHA-256 `80f53abe…`), research
arguments, `CC_STAGE_DUMP=1`. Driver: `recon_research/src/p7_matrix.py`, one build at a time; output
`recon_research/bench/p7/P/`.

| Run | Wall | CPU (user) | Peak RSS | `flame_neutral` vs 2-thread run 1 |
|---|---|---|---|---|
| 2 threads, ×4 | 37.5–41.3 s | 41.6 s | 1.63 GB | **byte-identical** (all 4) |
| 4 threads, ×3 | 36.3–37.1 s | 48.1–49.2 s | 1.65 GB | max 0.171 mm, mean 0.046 mm (all 3 identical to each other) |
| 1 thread | 42.0 s | 39.4 s | 1.63 GB | max 0.232 mm, mean 0.085 mm |

This reproduces phase 6's 0.13–0.17 mm. It is not run-to-run noise: every thread count gives its own geometry,
exactly, on every repeat.

## E. First-divergence diagnosis

`p7_compare.py` compares, in pipeline order, every checkpoint of a run against the 2-thread reference:
- the face parses of all three views (BiSeNet, torch / MKL);
- the profile observations and alignment points;
- the prior hash;
- the parameter vector and neutral mesh after each stage;
- the final mesh and `head.obj`.

| Checkpoint | 1 vs 2 threads | 4 vs 2 threads |
|---|---|---|
| Face parses (3 views), `alignment.json`, `obs.json` | identical | identical |
| Prior SHA-256 | identical | identical |
| Stage 2 joint front fit, parameters | max 2.4e-6 | max 3.7e-6 |
| Stage 2 neutral mesh | < 0.00005 mm | < 0.00005 mm |
| **Stage 2b profile fit**, parameters | **max 0.051** | **max 0.016** |
| Stage 2b neutral mesh and everything after | 0.232 mm | 0.171 mm |

Every input to the fit is identical. The first difference is the Stage-2 least-squares solution, at the 1e-6 level:
ordinary floating-point reduction order in the BLAS calls (the OpenBLAS kernels split sums differently per thread
count). Stage 2b amplifies it about 10⁴×.

**The face parse is not the cause.** The BiSeNet parses (torch at 1, 2 and 4 threads) are pixel-identical, as are
MICA's inputs.

## F. Root-cause analysis

A solver trace now records every `least_squares` call (status, evaluations, cost, first-order optimality) in
`meta.numerics.solver`. Plaster, 2 vs 4 threads:

| Solve | 2 threads | 4 threads |
|---|---|---|
| Joint front fit (72 parameters) | status 2 (ftol), cost 6845.527284 | status 2, cost 6845.527285 |
| Rigid side cameras, both views | status 3 (xtol), 41 evaluations, cost **4707.7**, optimality 2783 | status 3, 78 evaluations, cost **5637.7**, optimality 3529 |
| Same, after the gate drops the unexplained view | status 3, cost 1666.40430 | status 3, cost 1666.40434 |
| Joint profile fit (88 parameters) | status 3, cost **5969.0**, optimality 645 | status 3, cost **6032.3**, optimality 366 |

The profile solves report convergence by the step-size test (xtol) while their gradient is still large: they stop at
non-stationary points. Every Stage-2b solve in the benchmark ends this way (status 3, optimality 12–36 000). The
objective is not smooth:
- the profile-silhouette residual uses a hard trusted-row window (`inr`), so a midline vertex crossing its edge
  switches its residual between 0 and its full value;
- the contour is piecewise linear (`np.interp`).

At such points the trust region collapses, and where it collapses depends on the exact path. A 1e-6 difference
upstream then picks a different stopping point. Phase 6's unexplained right profile (residual 1.378 at 2 threads, 4.559 at 4) is the same
effect in the rigid camera solve.

Hypotheses:

| Suspected cause | Evidence | Verdict |
|---|---|---|
| Run-to-run nondeterminism (seeds, threads racing) | 4 repeats at 2 threads and 3 at 4 threads byte-identical; no random numbers in the fit | **rejected** |
| BLAS reduction order changes the arithmetic | Stage-2 parameters differ by 1e-6 between thread counts | **confirmed, as the trigger** (harmless alone) |
| Nonlinear solver lands in different solutions | Stage-2b costs 5969 vs 6032, xtol stops with optimality 365–3740 | **confirmed, as the amplifier** |
| Discontinuous profile-silhouette window | a continuous taper removes the amplification on the 3 sensitive rows but makes 3 other rows sensitive, up to 3.5 mm (section H) | **one cause, not the only one** |
| Poor variable scaling of the profile solve | `x_scale='jac'`: still 3.2 mm on the marble row (section H) | **not the fix** |
| MICA prior differs | same SHA-256 in every run; MICA runs at a fixed 2 threads in production and is cached in research | rejected |
| PyTorch / ONNX inference varies | BiSeNet parses pixel-identical at 1/2/4 threads | rejected |
| Thread variables applied too late | the builder imported numpy before reading anything; the variables only worked because they were inherited from the parent process | **confirmed** as a design defect (no contract), fixed in G |
| Native and research pass different arguments | `--ears` / `--scan-detail` differ, but both act after the fit | real, harmless to the fitted identity |
| Front-only builds affected | keller 1/2/4 threads: < 0.00005 mm; all 7 subjects 2 vs 4 threads: ≤ 0.000021 mm | **rejected**: the front-only path is effectively thread-invariant |

## G. Numerical execution contract

`pipeline/numerics.py` is the one source of truth (schema `cc_numerics_v1`):
- **`CC_NUM_THREADS`** is the only knob: default 2, valid 1–64. It is written to `OPENBLAS_NUM_THREADS`,
  `OMP_NUM_THREADS` and `MKL_NUM_THREADS`, the variables the loaded libraries actually read.
- **Initialization order.** `configure()` runs before NumPy, SciPy, cv2 or torch is imported in:
  - `photo_to_character.py`;
  - `prepare_photo_views.py` and `photo_points.py` (also started directly by the Photo Workspace);
  - `identity_prior.py`.

  A static test guards the order. Run as a program, it refuses a late call (the setting would be ignored). Imported
  as a library (tests), it records `configured_before_import: false` instead.
- **Children inherit it.** The builder's children get the contract from `os.environ`. `safe_run.thread_env()` now
  returns `numerics.child_env()`, so the MICA job follows the same knob. MICA's torch and ONNX thread counts follow
  it too, instead of a hard-coded 2.
- **Inherited variables do not matter.** The editor starts the builder unchanged. The builder applies the contract
  itself, so an editor started from any shell builds with the same count. An inherited `OMP_NUM_THREADS` no longer
  changes a build.
- **Failure rules.**
  - An invalid `CC_NUM_THREADS` stops the builder with exit 2 before any work.
  - On a platform without `/proc/self/maps`, the effective count is not claimed: `consistent: false`.
  - Strict prior mode (`CC_IDENTITY_PRIOR_REQUIRED=1`, set by the research runner) refuses a build without the prior
    (exit 3, `identity_prior_missing`), before the fit or after it if the prior file was rejected.
  - The production default keeps the documented fallback: fit without a prior, recorded in the meta.

**Why 2 and not 4.**
- Speed: 4 threads is only 2–3 % faster in wall time (plaster 36.6 vs 37.6 s; keller 21.6 vs 22.1 s) and uses
  14–17 % more CPU time.
- Accuracy: the thread count does not change it systematically (section J).
- Continuity: every accepted benchmark result since phase 5, and the MICA step in production, already ran at 2.
- Responsiveness: 2 leaves the editor's render thread and the desktop responsive on this 4-core machine.

No accuracy reason prefers either count. The value is fixed for reproducibility and continuity.

**Meta.** `character_meta.json` → `numerics`:
- `requested_threads`;
- `effective`, the thread count per loaded library, read from the library itself;
- `versions` and `machine`;
- `configured_before_import` and `consistent`;
- `solver`, every nonlinear solve with its status, evaluations, max evaluations, cost and optimality.

`identity_prior.coeff_sha256` is new. It hashes the 300 coefficients; the old `sha256` hashes the file, which also
holds MICA's timings, so two identical priors had different file hashes. Additive keys only: old metas and old saved
characters load as before, because the editor reads none of these keys.

## H. Repeatability results

**Within one thread count, everything is byte-identical.**
- Plaster profile build: ×5 at 2 threads (including after every code change in this phase) and ×3 at 4.
- Keller front-only: ×2 at 2 threads.

**Between thread counts** (current builder; 2-thread rows are the accepted phase-5 builds, `bench/p7/noise_table.json`):

| Path | Rows | Max displacement 2 vs 4 threads | GT mean spread over 1/2/4 threads | Gate decisions changed |
|---|---|---|---|---|
| Front-only | 7 subjects | ≤ 0.000021 mm | < 0.0001 mm | – |
| Profiles (left, right, left + right) | 21 | median 0.00002 mm; **3 rows 0.17–1.04 mm** (volk L at 4 threads; plaster L and L + R) | median 0.000001, max 0.0136 mm (volk L) | 0 / 21 |
| Auxiliary ±40° views | 2 subjects | ≤ 0.000021 mm | 0.0000 | – |

The rows that are sensitive change with the solver set-up, not with the subject:

| Solver variant (all subjects, 2 vs 4 threads) | Rows > 0.01 mm | Worst row |
|---|---|---|
| Accepted (hard window, unit scaling) | 3 / 21 | 1.04 mm (volk L) |
| Continuous silhouette window, taper 0.03 | 3 / 21, different rows | **3.53 mm** (marble L: 4-thread solve stopped after 24 evaluations at cost 38 938 vs 25 281) |
| Jacobian variable scaling (4 sensitive rows tested) | 2 / 4 | 3.17 mm (marble L) |

**Accuracy of the taper, 2 threads, against the accepted gate.**
- Development: +0.016 mm subject mean. lps L + R got worse by +0.170 mm: the inner taper down-weights the forehead
  and chin ends of the window.
- Held out: +0.004 mm.
- Front-only comparison: 4 rows worse than front-only, against 2 for the accepted gate.

Neither variant is promoted. Both stay as research switches, off by default:
- `CC_PROFILE_SILHOUETTE_TAPER`;
- `CC_PROFILE_X_SCALE=jac`.

**Conclusion.** The Stage-2b profile solve is path-sensitive. It stops on the step-size test at non-stationary points
in every benchmark row, and in roughly 1 row in 7 a last-digit change upstream selects a visibly different stopping
point. That is a property of the objective. A smooth reformulation of the silhouette term, for example distance-field
residuals, would be the real fix, and it is a geometry redesign outside this phase. What this phase does guarantee is
that the stopping point is the same for every entry point on a given installation.

## I. Benchmark integrity

- **MICA prior.**
  - Every scored run records `identity_prior.used = true` and the prior's hash. The harness renames prior-less
    runs `_invalid`.
  - The builder now refuses them in strict mode, which the runner sets.
  - The live MICA step at 2 threads reproduces the cached prior's coefficients exactly (keller). At 1 and 4 threads
    it differs by at most 3.6e-7 (float32 torch).
  - The checkpoint is the same file (`mica.tar`, 502 647 880 bytes). Its output is FLAME-2020 generic shape,
    re-expressed in the fitted basis by `load_identity_prior`, unchanged.
  - `CC_PRIOR_YAW_GAIN=4` and `CC_IDENTITY_PRIOR_WEIGHT=4` are unchanged.
- **Research-runner bug.** `run_variants.py` built its environment with `dict(os.environ, OMP_NUM_THREADS="2", …,
  **env)`, so any thread override raised. Every research build therefore ran at 2 threads, a hidden but consistent
  condition. Fixed; it now sets `CC_NUM_THREADS`.
- **Earlier reports with mismatched conditions.** Phase 6's editor build (4 threads) against benchmark builds
  (2 threads), section D of that report: the 0.13–0.17 mm difference was the thread count, not the editor path. Now
  measured exactly: 0.1706 mm.

## J. Scientific baseline replay (matched conditions)

| Claim (report) | Path | Replay | Status |
|---|---|---|---|
| MICA prior: 1.69 → 1.09 mm, and the yaw gain (identity-accuracy / -generalization) | front-only | front-only builds at 2 and 4 threads identical to ≤ 0.000021 mm on all 7 subjects; GT means unchanged to 4 decimals; a fresh default CLI build is byte-identical to `U_p5` | **holds**; thread-independent |
| Profile gate, held-out −0.069 mm, 0 rows worse than front-only beyond +0.003 (profile-gate) | profiles | held-out subject mean −0.0701 / −0.0692 / −0.0688 mm at 1 / 2 / 4 threads; dev −0.050 / −0.050 / −0.051; rows worse 2 / 9 (marble, +0.003) at every count; gate decisions identical | **holds**; the spread is ≤ 0.002 mm at subject level |
| Anchored outline: no gain, dev +0.001 (phase 6) | profiles | +0.001 is below the per-row thread spread (up to 0.014 mm) | **holds as "no measurable gain"**; it was never a claimed improvement |
| Aux ±40°: held-out change ≈ 0, keller 1.715 → 1.748 (multiview-identity) | aux | keller 1.7149 → 1.7482, scanstore 0.9811, identical at 2 and 4 threads | **holds exactly** |

**Noise floor for future claims on the profile path.**
- Per row, a geometry change below about **0.015 mm** of face mean, or a max-vertex change below about 1 mm, can be
  produced by the solver path alone.
- At subject level (the mean of three configurations), the thread-induced spread is ≤ 0.005 mm (plaster).
- Claims must be paired, at a fixed `CC_NUM_THREADS`. A difference should be reported against this floor, not
  against zero.

The phase-5 profile-gate gain (−0.069 mm held out) is about 14× the subject-level floor.

## K. Native integration

- **Editor bridge build.** One real `photo.build` through the editor bridge: Washington plaster front + left + right,
  cached prior, output in `artifacts/tests/p7_bridge_build/` via `CC_PHOTO_BUILD_DIR`, editor started with no thread
  variables. All 22/22 dialog and adoption checks pass.
- **Parity.** Its `flame_neutral.npy` is **byte-identical** to the CLI / research build at 2 threads
  (`bench/p7/P/t2_r1`). It differs from phase 6's editor build by exactly the 4-thread result (0.1706 mm max). The
  rejected right view's residual is now the 2-thread value (1.378).
- **Recorded contract.** The meta shows 2 effective threads in both OpenBLAS copies and in torch,
  `configured_before_import: true` and `consistent: true`.
- **Front-only.** A default CLI build with no thread variables is byte-identical to the phase-5 front-only baseline.
- **Unchanged.** No C++ changed. The editor already resolves the same interpreter. The builder applies the contract,
  so dialog, bridge/agent, Photo Workspace and `--from-photo` all get it.
- **Topology, rig and UVs.** At 2 threads, the head topology, rig, UVs, jaw and studio-head transfer are what they
  were (byte-identical neutral). Builds that used to run at 4 threads in the editor now match the benchmark instead.
  That is the one intended behaviour change: for 3 of 21 benchmark rows the editor head moves by 0.17–1.04 mm,
  toward the benchmarked result.
- **Protected folder.** `studio_photo` was not touched (hash checked after every build).
- **Not verified here.** The native defaults `--ears real --scan-detail on` failed in this run, as in phase 6:
  `real_ears.py` exited 1, and scan wrap reported "not enough free memory". Both run after the fit and are
  pre-existing; they were not investigated in this phase.

## L. Performance and tests

| Build | 1 thread | 2 threads | 4 threads |
|---|---|---|---|
| Plaster, 3 views: wall / CPU (user) | 42.0 / 39.4 s | 37.5–41.3 / 41.6 s | 36.3–37.1 / 48.1–49.2 s |
| Keller, front-only: wall / CPU (user) | 22.7 / 21.4 s | 21.9–22.2 / 22.2–22.3 s | 21.6 / 24.0 s |
| Peak RSS | 1.55–1.63 GB at every count | | |

The solver trace costs nothing measurable, and builds stay byte-identical with it.

Tests:
- `pytest -q tests/`: 126 passed. The tests tree hash is unchanged after the run.
- New `tests/test_numerics.py`, 11 tests:
  - default and valid override;
  - invalid overrides;
  - child environment;
  - effective threads in fresh processes at the default, 1 and 3;
  - inherited library variables overridden;
  - late configure refused or recorded;
  - builder exits 2 on an invalid value;
  - configure precedes numerical imports in all four entry scripts (mutation-checked: a numpy import moved first
    fails it);
  - safe_run children follow the contract;
  - no thread query available;
  - unreadable library.
- `test_identity_prior.py`, +4:
  - the coefficient hash ignores timings;
  - strict mode refuses a missing prior before the fit;
  - strict mode refuses a prior the fit rejected;
  - the default fallback is kept and recorded.
- `test_profile_gate.py`, +1: the phase-7 switches default off.
- Covered by builds, not unit tests:
  - repeated identical reconstruction;
  - native subprocess parity;
  - the research runner;
  - fresh-process persistence (the editor adopted the bridge build's head; vertex count equals the OBJ).

**Not run:**
- a fresh-process reload of a saved character built under the contract (the meta change is additive);
- cross-machine reproducibility;
- the native unit test binary (no C++ changed).

## M. Final verdict

**NATIVE_RESEARCH_RECONSTRUCTION_PARITY_VERIFIED** (editor bridge build byte-identical to the CLI and research builds),
**with DETERMINISTIC_RECONSTRUCTION_WITH_LIMITATIONS**:
- **Reproducible.** The same photo, the same MICA prior, the same FLAME model and the same `CC_NUM_THREADS` give a
  byte-identical identity on every supported entry point of this installation, and the build records the
  configuration it ran with.
- **Limitation 1.** The profile solve stays path-sensitive. A different thread count, CPU or library build can move
  about 1 in 7 profile rows by 0.2–1 mm, up to 3.5 mm with the taper variant. Two candidate fixes, a continuous
  window and Jacobian scaling, did not remove it, and the taper cost accuracy on development subjects.
- **Limitation 2.** Reproducibility is verified on one machine, with one interpreter and one set of library builds.
- **Corrected conclusions.**
  - The thread count explains phase 6's editor/benchmark gap exactly (0.1706 mm).
  - Every earlier accuracy claim survives matched replay: MICA prior, yaw gain, profile gate, aux views, anchored
    outline.
  - Small profile-path differences below about 0.015 mm per row are solver noise.
- **Next research target.** A smooth Stage-2b silhouette objective (distance-field correspondences instead of the
  hard row window plus interpolation), so the profile solve converges to stationary points. Accept it only if it is
  thread-stable across the benchmark and no worse in paired GT.
