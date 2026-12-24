# Phase 10: profile objective, oracle reconstruction and 3D identity accuracy

**Verdicts:**
- **MULTIPLE_IDENTITY_BOTTLENECKS_CONFIRMED**, made up of:
  - **PROFILE_OBJECTIVE_LIMITATION_CONFIRMED**;
  - **OBSERVATION_LIMITATION_CONFIRMED**.
- **BASELINE_RETAINED** for identity.
- Not confirmed: shape representation, studio transfer.
- **NO_FRESH_UNSEEN_SCAN_VALIDATION.**

Why better profile observations, cameras and convergence did not improve 3D identity:

- **The identity is the prior's.** The builder ends within 0.05 mm of the MICA prior (A0 1.570 against MICA 1.624 mm). It realises a median 7 % of the displacement a GT fit makes in the same 50 coefficients, which reach 0.873 mm.
- **The objective's minimum is not the true face.** In 40/40 cases the production objective costs more at the scan's best builder-space identity than at its own solution.
  - Mostly this is the MICA shape regulariser (4.9× its value at the solution).
  - The front landmark term also prefers a wrong face: FLAME's static iBUG embedding misses the detector's definitions by 16–27 px (brows 6–9 mm, jaw 15–35 mm in 3D).
  - Lowering the descent's cost tracks GT error only weakly (median Spearman +0.41).
- **Perfect sparse observations are worth little.** Perfect side points, silhouettes and cameras: −0.048 mm. Perfect front landmarks: −0.045. Everything perfect: −0.100 mm (6 %). Beyond 90° yaw, automatic extraction fails outright, and the gate catches it.
- **What is not the problem:**
  - representation: 0.70 mm headroom inside the builder's own basis;
  - studio transfer: under 0.01 mm;
  - the optimiser: finite-difference Jacobian accurate to about 2e-6;
  - the candidate gate: no good fits rejected;
  - routing: the current routing is the best of 11.
- **Defaults are unchanged.** A default build is byte-identical to Phase 9 on all 21 rows.
- **Practical candidates fail.** The learned landmark embedding (G1/G1nj) and outline-first routing fail the frozen gates; the deployable expression-freeze probes stay below noise (≤ 1 %).

## A. What changed

| Piece | File | Switch (default) |
|---|---|---|
| Routing switches that decouple the front-outline stage, the Stage 2b profile solve, the Stage 1/2 side depth ratios, the legacy left-profile hint and a forced profile rejection | `pipeline/profile_routing.py` | `CC_ROUTE_OUTLINE=auto\|on\|off`, `CC_ROUTE_PROFILE_FIT=on\|off`, `CC_ROUTE_SIDE_RATIOS=on\|off`, `CC_ROUTE_LEGACY_HINT=auto\|off`, `CC_ROUTE_FORCE_REJECT=off\|on` (all = current behaviour) |
| Validated landmark-embedding loader: the default iBUG embedding, or a research file (faces + barycentrics) with provenance and checks | `pipeline/landmark_embedding.py` | `CC_LMK_EMBEDDING=<path>` (unset = the original arrays, byte-identical) |
| Hooks: six call sites in the builder, plus `meta.routing` / `meta.landmark_embedding`, written only when a switch is not at its default | `pipeline/photo_to_character.py` | follows the switches |
| 18 deterministic tests | `tests/test_profile_routing.py`, `tests/test_landmark_embedding.py` (allowlisted) | — |
| Research harness: oracle observations, ceilings, transfer, objective diagnostics, landmark gap and embedding, tables, galleries | `recon_research/src/p10_*.py` (workspace, not in git) | — |

Default builds are unchanged. The default A0 build gives a byte-identical `flame_neutral.npy` to Phase 9 (p9A) on all 21 rows, re-verified on the final code (p10A0v, 21/21). The explicit `CC_ROUTE_OUTLINE=off` build (A7) is byte-identical to A0 on the 7 L-R rows.

## B. Scope, safety, data status

- Branch `feature/deca-guided-face-detail`, continued from 659c6d0. There was no reset, rebase, merge or push. The user's `.gitignore` change stays unstaged.
- **`artifacts/photo_builds/studio_photo/` was not touched.** Every Phase 10 build used its own tag (`p10*`) under `recon_research/bench/runs/`.
- **Data.** Seven scan subjects with 21 side-profile rows. All of them are development data that earlier phases had already inspected, so **no number here is held-out validation**.
- **Unseen data.** No fresh scan-plus-photo identity is available without registration, a licence application or an account. Access restrictions were not bypassed (`recon_research/bench/p10/unseen_search.md`). The status is **NO_FRESH_UNSEEN_SCAN_VALIDATION**.
- **No GT at inference.** Oracle observations, cameras and ceilings live only in `recon_research`. They enter no deployable code path.
  - The learned landmark embedding (G1) is trained leave-one-identity-out: Lincoln (2 scans) and Washington (2 scans) each count as one identity.
- **Resources.** 217 full builds ran sequentially (161 routing, 56 G1), each under systemd-run MemoryMax=3G with `CC_NUM_THREADS=2`.
  - Peak 1.64 GB, median 35 s per build, 2.3 h of build time in total.
  - In-process objective runs were capped at 1.6 GB; ceiling fits and galleries at 1.2–2.2 GB.
  - A free-memory guard (≥ 3 GB available) gated every job.
  - Two gallery renders were killed by their own 1.2 GB cap (the Washington scans) and reran at 2.2 GB. There were no OS freezes.

## C. Audit: where the identity comes from

Build stages that touch geometry, in order:

| Stage | What moves | Notes |
|---|---|---|
| MICA prior | `vt' = vt + D_prior + S50·(β_p − clip(β_p))`; β starts at clip(β_p) | 300-dim MICA coefficients folded into the template; the builder optimises 50 |
| Stage 1 | similarity camera | rigid |
| Stage 2 (joint) | log s, Rodrigues r, t, log f, β50, ψ15, jaw | front landmarks plus regularisers (below) |
| Stage 2a (front outline) | β, ψ | skipped on gated profile builds; runs on front-only builds only with `CC_FRONT_PARSE` / an alignment parse |
| Stage 2d (auxiliary views) | per-view camera | |
| Stage 2b (profile) | β, ψ, per-side orthographic camera + ψ10 | soft_l1 on side points/ears/silhouette; the candidate gate decides acceptance |
| Stage 2c (cranium) | vertices above the brows | |
| Legacy β4 hint | β4 | MediaPipe left-profile depth nudge |
| Cheek-width fallback | β | front-only and no alignment folder only |
| Neutral | `vt' + S50·β` (ψ discarded) | |
| Studio transfer | harmonic; FLAME vertices kept exactly, eyeballs rigid | Stage 3 RBF warp off (`FB_RBF_CAP_MM=0`) |

**Stage 2 objective.** Variables are q = [log s, r(3), tx, ty, log f, β(50), ψ(15), jaw]. With iod the inter-ocular distance in pixels, the residual vector stacks:

- front landmarks: `w_k · (π(q)_k − o_k)` for 68 points, with jaw weight 0.65, nose 1.45, eyes 1.35, lips 1.15;
- shape: `0.022·iod · 4 (prior weight) · g_yaw · (β − β_p)`;
- expression: `0.04·iod · ψ`;
- focal: `0.25·iod · (log f − log f0)`;
- side depth ratios: 0.35 / 0.25·iod;
- outline: `W_OUTLINE = 0.35`.

Projection is perspective: `d = f/s`, `p = f/(d − z)`, `u = p·x + tx`, `v = −p·y + ty`. The loss is linear, bounds are β ±3.4, ψ ±3.5, log f ±0.65, and `max_nfev` is 95.

**Stage 2b objective.** Each side view has an orthographic camera (r3, log s, tx, ty) and ψ10. The residuals are:

- side points: `1.3·Δ` for nasion, pronasale, subnasale, upper lip, lower lip, menton and stomion;
- ears: `0.5·Δ`;
- silhouette: `0.55·Δ` inside a hard window;
- ψ: `0.06·iod`;
- a pitch/roll regulariser.

The front landmark and shape rows above are kept. The loss is soft_l1 with f_scale 8 and `max_nfev` 220. There is no analytic Jacobian (scipy 2-point finite differences).

The gates are:
- the observation check: rms / face height ≤ 0.30;
- the candidate gate: front RMS rises by at most 10 % + 0.5 px, view residuals ≤ 0.30, face displacement ≤ 4 mm.

**Baseline reproduction.** A0 (production default with profiles) gives 1.5701 mm, subject mean over 21 rows. It is byte-identical to p9A on 21/21 rows and to p5G2 (spot-checked).

## D. Protocol

`recon_research/bench/p10/protocol.md` was frozen before any Phase 10 scoring. It sets out:
- the metric: the phases 4–9 GT surface error, plus 12 regions, fixed alignment (no ICP), landmark error, held-out and signed errors;
- the variant matrices and the acceptance gates.

The acceptance gates are unchanged: ≥ 5 % aggregate improvement, ≥ 5/7 subjects better, no subject worse by more than 0.10 mm, no region worse by more than 0.05 mm, and no mesh-integrity failure.

The revision log records four changes, R1–R4:
- the ceiling fit was revised after the first fit turned out landmark-biased; the first fit is kept as an ablation;
- the objective queue was reduced: full diagnostics on the left-profile rows only;
- G1 was designed after the diagnostics, so it is a development iteration;
- mesh checks without a self-intersection probe.

## E. Stage C: routing matrix (full builds; GT surface error, mm)

Subject means over each variant's rows. A5/A6 replicate the L-R build and A1/A2 the U build to all three rows; A7 covers the L-R rows only (equal to A0 there). "fixed" is the error after the 7-landmark alignment without ICP; "lmk" is the 3D landmark error.

| variant | scan | lps | volk | mills | keller | plaster | marble | mean | Δ vs A0 | better | worst Δ | fixed | lmk mm |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| A0 | 0.956 | 1.203 | 1.252 | 3.523 | 1.537 | 1.188 | 1.332 | **1.5701** | — | — | — | 2.305 | 4.93 |
| A7 | 0.956 | 1.182 | 1.238 | 3.550 | 1.464 | 1.174 | 1.333 | 1.5567 | +0.0000 | 0/7 | +0.000 | 2.313 | 4.91 |
| A9 | 0.968 | 1.224 | 1.254 | 3.579 | 1.537 | 1.192 | 1.332 | 1.5837 | +0.0135 | 0/7 | +0.056 | 2.302 | 4.97 |
| A3 | 0.981 | 1.237 | 1.277 | 3.490 | 1.702 | 1.200 | 1.332 | 1.6026 | +0.0325 | 1/7 | +0.164 | 2.333 | 4.96 |
| A3r | 0.977 | 1.228 | 1.273 | 3.490 | 1.702 | 1.219 | 1.332 | 1.6029 | +0.0328 | 1/7 | +0.164 | 2.349 | 4.97 |
| A8 | 0.975 | 1.279 | 1.341 | 3.585 | 1.453 | 1.154 | 1.345 | 1.5903 | +0.0201 | 2/7 | +0.089 | 2.261 | 4.86 |
| A4 | 0.989 | 1.277 | 1.364 | 3.626 | 1.613 | 1.171 | 1.345 | 1.6266 | +0.0564 | 1/7 | +0.112 | 2.308 | 4.88 |
| A1 | 0.982 | 1.308 | 1.276 | 3.566 | 1.715 | 1.220 | 1.330 | 1.6284 | +0.0583 | 1/7 | +0.177 | 2.359 | 4.98 |
| A2 | 0.982 | 1.249 | 1.279 | 3.482 | 1.715 | 1.220 | 1.330 | 1.6081 | +0.0380 | 2/7 | +0.177 | 2.341 | 4.96 |
| A5 | 0.989 | 1.277 | 1.364 | 3.626 | 1.613 | 1.185 | 1.352 | 1.6296 | +0.0595 | 1/7 | +0.112 | 2.312 | 4.88 |
| A6 | 0.981 | 1.237 | 1.277 | 3.490 | 1.702 | 1.216 | 1.333 | 1.6051 | +0.0350 | 1/7 | +0.164 | 2.337 | 4.97 |

Regional Δ (regions6, subject average) against the base:

| variant | forehead | nose | central | cheeks | jaw | chin |
|---|---|---|---|---|---|---|
| A9 | +0.019 | +0.017 | +0.015 | +0.003 | +0.006 | +0.023 |
| A3 | +0.016 | +0.062 | +0.027 | +0.047 | -0.013 | +0.028 |
| A8 | -0.004 | +0.003 | -0.019 | +0.085 | +0.113 | -0.042 |
| A1 | +0.056 | +0.053 | +0.028 | +0.110 | +0.041 | +0.030 |
| A5 | +0.046 | +0.055 | +0.018 | +0.120 | +0.145 | -0.007 |
| G1 | +0.092 | +0.000 | +0.064 | +0.074 | +0.075 | +0.050 |
| G1nj | +0.060 | -0.017 | +0.042 | +0.052 | +0.055 | +0.029 |
| G1U | +0.052 | -0.010 | +0.041 | +0.022 | +0.054 | -0.024 |
| G1njU | +0.027 | -0.023 | +0.033 | -0.006 | +0.060 | +0.024 |

**Readout.**
- **Skipping the front outline helps.** Turning the outline on before 2b (A8) costs +0.020 mm. Turning it on without 2b (A4 against A3) costs +0.024. The cheek-width fallback costs +0.020 on front-only builds (A1 against A2).
  - The exception is keller: A8 −0.085.
- **Profile fitting helps, but only a little.** The whole profile path (2b plus ratios) is worth −0.0325 mm (A0 against A3), and keller contributes most of that (−0.164).
  - On the other six subjects it is −0.025 to +0.032.
  - Ratios without 2b (A3r) do nothing (+0.0003). 2b without ratios (A9) gives back 0.014 of the gain.
- **Forced rejection is harmful.** A rejected profile sends the build through the alignment parse into Stage 2a (A5): +0.060 mm, worse than ignoring the profile (A6, +0.035) and worse than front-only (A1, +0.058).
- **The candidate gate is not the problem.** Wherever 2b ran, the accepted geometry equals the raw 2b solution. The only rejection in the matrix (A9, lincoln_mills L, raw +0.61 mm) was a correct rejection.

## F. Stage D: oracle matrix (in-process on the production objective; diagnostic upper bounds)

`p10_objective.py` captures the builder's own Stage 2b objective (`res_mv`) from an A0-equivalent run. It then re-solves that objective with some inputs replaced by GT:

- **Points:** the 7 midline points projected from the scan with the true camera.
- **Silhouette:** the scan's own outline in that view.
- **Camera:** the true relative side rotation, `C·R_s·R_fᵀ·C` with C = diag(1, −1, −1).

Checks on the oracle observations:
- the true cameras reproduce the renders to 0.71 px;
- the orthographic residual is ≤ 0.0014 face heights on benchmark views, ≤ 0.006 off-angle;
- facing agrees with the yaw sign on 14/14 views.

Every variant starts from the same Stage 2 solution.
- **"Raw"** is the solution's GT error.
- **"Gated"** is what a build would keep: the solution if the production candidate gate accepts it, otherwise the Stage 2 geometry.
- **Gated B0 (1.586) is not the full-build A0 (1.570).** The harness also fits profiles that the build's observation check removes.
- Oracle effects are therefore read inside the harness.

**Core oracle matrix, 20 rows** (L, R and LR for every subject; washington_marble R has no usable side view). Subject means in mm; the per-subject columns are gated Δ vs B0.

| variant | what is oracle / changed | raw mean | raw Δ vs B0 | gate accepts | **gated mean** | **gated Δ vs B0** (better) | scan | lps | volk | mills | keller | plaster | marble |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| Bc | Stage 2 only (no profile solve) | 1.605 | -0.008 | 90 % | **1.605** | **+0.020** (1/7) | +0.013 | +0.013 | +0.023 | -0.088 | +0.164 | +0.013 | +0.000 |
| B0 | production 2b objective, estimated points/silhouette/camera | 1.613 | +0.000 | 85 % | **1.586** | **+0.000** (0/7) | +0.000 | +0.000 | +0.000 | +0.000 | +0.000 | +0.000 | +0.000 |
| B1 | oracle points | 1.597 | -0.016 | 90 % | **1.597** | **+0.011** (3/7) | -0.016 | -0.036 | +0.029 | -0.069 | +0.105 | +0.007 | +0.058 |
| B2 | oracle camera | 1.678 | +0.065 | 80 % | **1.591** | **+0.005** (3/7) | -0.055 | +0.007 | +0.019 | +0.122 | -0.042 | -0.015 | +0.000 |
| B3 | oracle points + camera | 1.579 | -0.034 | 75 % | **1.556** | **-0.029** (4/7) | -0.085 | -0.170 | +0.023 | -0.058 | +0.104 | -0.042 | +0.024 |
| B4 | oracle silhouette + camera | 1.582 | -0.031 | 70 % | **1.557** | **-0.029** (5/7) | -0.060 | -0.015 | +0.017 | -0.088 | -0.023 | -0.034 | +0.001 |
| B5 | all oracle (points, silhouette, camera) | 1.521 | -0.092 | 75 % | **1.538** | **-0.048** (5/7) | -0.086 | -0.090 | +0.023 | -0.124 | +0.105 | -0.089 | -0.072 |
| B6 | B5 + smooth anatomical silhouette | 1.515 | -0.098 | 75 % | **1.537** | **-0.048** (5/7) | -0.087 | -0.089 | +0.023 | -0.137 | +0.099 | -0.080 | -0.068 |
| B0p | deployable phase-9 camera prior | 1.635 | +0.022 | 70 % | **1.572** | **-0.013** (4/7) | -0.019 | -0.028 | +0.010 | -0.053 | +0.002 | -0.006 | +0.000 |
| F1 | front-only, perfect FLAME-embedding front landmarks | 1.540 | -0.072 | 90 % | **1.541** | **-0.045** (5/7) | -0.010 | -0.042 | -0.022 | -0.254 | -0.077 | +0.010 | +0.082 |

**Separation and diagnostic variants, the 7 left-profile rows**

| variant | what is oracle / changed | raw mean | raw Δ vs B0 | gate accepts | **gated mean** | **gated Δ vs B0** (better) | scan | lps | volk | mills | keller | plaster | marble |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| B0 | production 2b objective, estimated points/silhouette/camera | 1.659 | +0.000 | 86 % | **1.572** | **+0.000** (0/7) | +0.000 | +0.000 | +0.000 | +0.000 | +0.000 | +0.000 | +0.000 |
| B0m | no ear points | 1.629 | -0.029 | 100 % | **1.629** | **+0.058** (2/7) | -0.003 | +0.235 | +0.035 | +0.127 | +0.000 | -0.015 | +0.025 |
| B5e | oracle points + silhouette, estimated camera | 1.575 | -0.084 | 100 % | **1.575** | **+0.003** (2/7) | +0.003 | -0.013 | +0.024 | -0.080 | +0.060 | +0.022 | +0.003 |
| B5p | B5e + camera prior | 1.567 | -0.092 | 100 % | **1.567** | **-0.005** (5/7) | -0.026 | -0.038 | +0.013 | -0.053 | +0.075 | -0.001 | -0.004 |
| B5_psi0 | B5, side expression frozen | 1.542 | -0.116 | 86 % | **1.532** | **-0.040** (5/7) | -0.070 | -0.140 | +0.029 | -0.053 | +0.058 | -0.040 | -0.062 |
| B5_fpsi | B5, front expression frozen | 1.527 | -0.131 | 71 % | **1.529** | **-0.043** (5/7) | -0.068 | -0.163 | +0.029 | +0.000 | -0.011 | -0.044 | -0.043 |
| B5_staged | B5, camera then shape | 1.545 | -0.114 | 86 % | **1.535** | **-0.037** (5/7) | -0.066 | -0.128 | +0.029 | -0.038 | +0.059 | -0.042 | -0.071 |
| B0_staged | B0, camera then shape | 1.666 | +0.007 | 86 % | **1.574** | **+0.002** (2/7) | +0.004 | -0.009 | +0.024 | +0.000 | +0.002 | -0.008 | +0.000 |
| B0_reg025 | B0, shape regulariser x0.25 | 1.814 | +0.156 | 43 % | **1.573** | **+0.001** (3/7) | +0.028 | -0.015 | +0.029 | +0.000 | -0.071 | +0.038 | -0.000 |
| B5_reg025 | B5, shape regulariser x0.25 | 1.447 | -0.212 | 14 % | **1.602** | **+0.030** (0/7) | +0.028 | +0.023 | +0.029 | +0.000 | +0.089 | +0.038 | +0.000 |
| B5_reg010 | B5, shape regulariser x0.10 | 1.960 | +0.301 | 0 % | **1.605** | **+0.033** (0/7) | +0.028 | +0.023 | +0.029 | +0.000 | +0.116 | +0.038 | +0.000 |
| F0 | front-only re-solve, estimated landmarks (control) | 1.605 | -0.053 | 100 % | **1.605** | **+0.033** (0/7) | +0.028 | +0.023 | +0.029 | +0.000 | +0.116 | +0.038 | +0.000 |
| F1 | front-only, perfect FLAME-embedding front landmarks | 1.540 | -0.118 | 100 % | **1.540** | **-0.031** (4/7) | +0.004 | -0.032 | -0.015 | -0.166 | -0.125 | +0.031 | +0.082 |
| F1B5 | F1 front landmarks + B5 | 1.472 | -0.187 | 100 % | **1.472** | **-0.100** (6/7) | -0.041 | -0.137 | -0.013 | -0.287 | -0.242 | -0.028 | +0.048 |


**Readout.**
- **Perfect side points alone do not help** (B1: gated +0.011).
- **A perfect camera alone does not help either** (B2: +0.005). With the estimated points, the true camera makes inconsistent points pull harder: washington_marble's raw error goes to 1.95 mm, but the gate rejects it.
- **Points, silhouette and camera all perfect gain 0.048 mm** (B5/B6, 3 %). Keller gets worse (+0.105 mm), the one subject where every oracle side input hurts. The cause was not isolated; a likely one is that its partial scan gives a midline the photo-based front fit cannot follow.
- **Perfect front landmarks gain 0.045 mm** (F1, front-only; −0.065 against its own front-only control Bc/F0). They fix lincoln_mills and keller most, and make washington_marble worse.
- **Everything perfect at once gains 0.100 mm** (F1B5, 6.4 %, 6/7 subjects). That is 14 % of the 0.70 mm headroom inside the same 50 coefficients.
- **Separation tests change almost nothing.** Freezing the front or side expression, or solving camera-then-shape, moves the oracle result by under 0.01 mm. Ear points matter: dropping them (B0m) costs +0.06, with lps +0.24.
- **The regulariser is protective with real data and over-strong with perfect data.** At ×0.25 with estimated observations it costs +0.156 raw. With perfect observations it gains 0.21 raw (B5_reg025: lps 0.91, plaster 0.92, mills 2.89), but the front term then rises enough that the gate rejects 6/7 rows.

### Off-angle side views (Stage D extension; 3 subjects, left slot)

New renders of scanstore, lps and keller cover yaw 60–110° and yaw 90° with ±10° camera elevation (`p10_offangle_render.py`). Each one went through the builder's own auto-alignment and pose router, then through the same in-process harness. These are new views of existing identities, not new people.

Each cell gives camera error (°) / side-point residual (px) / gate decision / gated GT error (mm).
- Bc is the Stage 2 result.
- B0 uses the estimated camera, B0p the phase-9 prior, B2 the oracle camera, B5 every input oracle.

| subject | view | routed | Bc | B0 cam err ° / pts px / gate / gated GT | B0p cam err ° / pts px / gate / gated GT | B2 cam err ° / pts px / gate / gated GT | B5 cam err ° / pts px / gate / gated GT |
|---|---|---|---|---|---|---|---|
| scanstore | yaw 60 | no (side_not_profile) | — | — | — | — | — |
| scanstore | yaw 70 | yes | 0.981 | 7.1 / 5 / acc / 0.943 | 4.0 / 5 / acc / 0.935 | 0.0 / 5 / acc / 0.900 | 0.0 / 11 / acc / 0.888 |
| scanstore | yaw 80 | yes | 0.981 | 6.5 / 6 / acc / 0.947 | 5.1 / 6 / acc / 0.945 | 0.0 / 7 / acc / 0.906 | 0.0 / 11 / acc / 0.889 |
| scanstore | yaw 90, pitch +10 | yes | 0.981 | 5.4 / 14 / acc / 0.979 | 4.4 / 14 / acc / 0.965 | 0.0 / 13 / acc / 0.919 | 0.0 / 10 / acc / 0.896 |
| scanstore | yaw 90, pitch −10 | yes | 0.981 | 13.9 / 11 / acc / 0.942 | 5.8 / 12 / acc / 0.933 | 0.0 / 12 / acc / 0.892 | 0.0 / 11 / acc / 0.881 |
| scanstore | yaw 100 | yes | 0.981 | 169.5 / 320 / rej / 0.981 | 170.0 / 115 / rej / 0.981 | 0.0 / 111 / rej / 0.981 | 0.0 / 10 / acc / 0.881 |
| scanstore | yaw 110 | yes | 0.981 | 128.5 / 234 / rej / 0.981 | 124.7 / 234 / rej / 0.981 | 0.0 / 247 / acc / 0.950 | 0.0 / 10 / acc / 0.889 |
| lps | yaw 60 | yes | 1.237 | 15.8 / 25 / acc / 1.172 | 8.4 / 23 / acc / 1.127 | 0.0 / 22 / acc / 1.129 | 0.0 / 7 / acc / 1.079 |
| lps | yaw 70 | yes | 1.237 | 6.1 / 22 / acc / 1.170 | 4.1 / 20 / acc / 1.149 | 0.0 / 20 / acc / 1.157 | 0.0 / 8 / acc / 1.099 |
| lps | yaw 80 | yes | 1.237 | 14.6 / 64 / acc / 1.303 | 6.9 / 72 / acc / 1.181 | 0.0 / 68 / acc / 1.176 | 0.0 / 8 / acc / 1.099 |
| lps | yaw 90, pitch +10 | yes | 1.237 | 50.7 / 16 / acc / 1.256 | 45.9 / 18 / acc / 1.260 | 0.0 / 21 / acc / 1.262 | 0.0 / 7 / acc / 1.109 |
| lps | yaw 90, pitch −10 | yes | 1.237 | 29.4 / 52 / acc / 1.200 | 29.1 / 52 / acc / 1.236 | 0.0 / 61 / acc / 1.169 | 0.0 / 8 / rej / 1.237 |
| lps | yaw 100 | yes | 1.237 | 63.0 / 365 / rej / 1.237 | 113.6 / 226 / rej / 1.237 | 0.0 / 312 / rej / 1.237 | 0.0 / 7 / acc / 1.056 |
| lps | yaw 110 | yes | 1.237 | 19.6 / 48 / rej / 1.237 | 21.7 / 56 / rej / 1.237 | 0.0 / 59 / rej / 1.237 | 0.0 / 7 / acc / 1.035 |
| keller | yaw 60 | no (side_not_profile) | — | — | — | — | — |
| keller | yaw 70 | no (side_not_profile) | — | — | — | — | — |
| keller | yaw 80 | no (side_not_profile) | — | — | — | — | — |
| keller | yaw 90, pitch +10 | yes | 1.702 | 12.2 / 16 / acc / 1.557 | 8.2 / 17 / acc / 1.585 | 0.0 / 16 / acc / 1.549 | 0.0 / 7 / acc / 1.632 |
| keller | yaw 90, pitch −10 | yes | 1.702 | 22.8 / 28 / acc / 1.497 | 37.9 / 25 / acc / 1.564 | 0.0 / 28 / acc / 1.486 | 0.0 / 7 / acc / 1.642 |
| keller | yaw 100 | yes | 1.702 | 25.9 / 17 / rej / 1.702 | 54.1 / 11 / acc / 1.695 | 0.0 / 20 / rej / 1.702 | 0.0 / 7 / acc / 1.639 |
| keller | yaw 110 | yes | 1.702 | 70.4 / 39 / rej / 1.702 | 15.8 / 62 / rej / 1.702 | 0.0 / 48 / rej / 1.702 | 0.0 / 7 / acc / 1.717 |

- **Routing acceptance.** The phase-7 pose router leaves out the views it estimates as high-yaw rather than profile (`side_not_profile`): scanstore at 60°, keller at 60–80°. Keller's partial scan makes its yaw estimate low. The views it routes are 70–110°.
- **70–90°.**
  - The estimated side camera is off by 5–16° at zero elevation, and by 5–51° at ±10° elevation.
  - The prior roughly halves the yaw-only errors (lps 80°: 14.6 → 6.9°) but does not fix elevation (lps pitch +10: 50.7 → 45.9°).
  - The gated GT change from Bc with estimated inputs is −0.21 to +0.07 mm. As on the benchmark, keller gains most (−0.15/−0.21 at ±10°).
- **Past 90° (100–110°, the far side turning away).**
  - The automatic profile points miss by 11–365 px, and the estimated camera is off by 16–170°.
  - The candidate gate rejects 11 of the 12 such estimated-camera solves (B0 and B0p). The one it accepted (keller 100°, B0p, camera 54° off) changed the GT error by only −0.007 mm.
  - With oracle inputs (B5) the gate accepts every view except lps at pitch −10. The result improves on Bc by up to 0.20 mm (lps 110°); keller 110° is the exception (+0.015).
- **Conclusion.** Beyond the 70–90° band, observation extraction, not the objective, is the first failure. Inside the band the same small-gain pattern as the benchmark holds.

## G. Stage E: objective diagnostics

**GT-minimiser test (40 cases: B0 and B5 on 20 rows).** At the scan's best builder-space β (basis residual < 1e-5 mm), the production objective costs more than at its own solution in **40/40** cases. Median excess at GT: front landmarks +131, side terms -61, shape regulariser +2079. The regulariser at GT is 4.9× its value at the solution. **The objective's minimum is not near the true face, even with perfect side inputs** (see also section J).

**Convergence traces** (accepted iterates of the 2b solve, left-profile rows; Spearman correlation between the objective and GT error along the path):

| row | B0: iterates, GT start → end, Spearman | B6 (oracle, smooth silhouette) |
|---|---|---|
| scanstore | 25, 0.981 → 0.953, −0.12 | 7, 0.981 → 0.887, −0.25 |
| lps | 108, 1.237 → 1.214, +0.09 | 6, 1.237 → 1.083, +1.00 |
| lincoln_volk | 32, 1.277 → 1.247, +0.59 | 11, 1.277 → 1.343, −0.88 |
| lincoln_mills | 40, 3.490 → 4.097, +0.59 | 30, 3.490 → 3.417, +0.45 |
| keller | 24, 1.702 → 1.586, −0.22 | 12, 1.702 → 1.639, −0.44 |
| washington_plaster | 68, 1.218 → 1.180, +0.41 | 9, 1.218 → 1.143, +0.98 |
| washington_marble | 15, 1.333 → 1.333, +0.63 | 40, 1.333 → 1.265, +0.99 |

A positive Spearman means cost and GT error fall together.
- The production objective's descent tracks GT error weakly at best: median +0.41, and negative on 2 of 7 rows.
- On lincoln_mills it drives the face 0.61 mm the wrong way.
- With oracle inputs the agreement is better (4/7 rows ≥ +0.45), but still not consistent.

**Jacobian.**
- Two-point finite differences in β agree with narrow-step central differences to a median relative error of 1.2–2.8e-6 on every row.
- The side-camera columns are discontinuous: the relative error is up to 1.0 at wide steps, because the hard silhouette window switches samples on and off.
- Singular values over β:
  - front landmarks alone: condition number 300–354;
  - with the regulariser rows: 3.1–18;
  - effective rank of the side terms over β: 10–21 of 50 at 1 % of the top singular value.
- The optimiser is numerically sound. The β directions the data cannot see are fixed by the prior.

**Bottleneck classification (Stage E question).**
- **Objective design:** yes (front-landmark semantics, prior dominance).
- **Observation quality:** yes. Perfect sparse observations recover 0.05–0.10 mm.
- **Camera estimation:** minor on its own.
- **Conditioning:** no; it is handled by the prior, at the cost of identity.
- **Shape representation:** no (section H).
- **Transfer:** no (section I).
- **Post-processing:** no. The cranium stage and transfer move the face by under 0.01 mm.
- **Result: a combination.** The sparse 2D observations carry too little identity information, and the objective that combines them with the MICA prior is biased towards the prior and the wrong landmark definitions.


## H. Stage F: what the representation can reach (ceilings; GT-fitted, diagnostic)

The scan is fitted directly, in builder space with builder bounds (BUILDER50) and with the generic basis (GENk: k identity coefficients, E10 = plus 10 expressions).
- Robust fit: 98th-percentile trim, 60° normal check; landmarks only for the first 5 iterations.
- Held-out errors (fit and score on disjoint halves) match fit errors within 0.01–0.03 mm, so the ceilings are not overfitted.

| subject | MICA | BUILDER50 | BUILDER50_E10 | GEN10 | GEN20 | GEN50 | GEN100 | GEN300 | GEN300_E10 |
|---|---|---|---|---|---|---|---|---|---|
| scanstore | 0.968 | 0.572 | 0.541 | 0.746 | 0.660 | 0.600 | 0.563 | 0.535 | 0.508 |
| lps | 1.220 | 0.549 | 0.530 | 0.849 | 0.801 | 0.661 | 0.592 | 0.572 | 0.554 |
| lincoln_volk | 1.237 | 1.022 | 0.990 | 1.504 | 1.328 | 1.080 | 0.998 | 0.930 | 0.906 |
| lincoln_mills | 3.602 | 1.592 | 1.526 | 2.559 | 2.054 | 1.672 | 1.424 | 1.317 | 1.282 |
| keller | 1.720 | 0.729 | 0.689 | 0.891 | 0.839 | 0.674 | 0.602 | 0.570 | 0.550 |
| washington_plaster | 1.240 | 0.699 | 0.649 | 1.031 | 0.949 | 0.767 | 0.694 | 0.665 | 0.635 |
| washington_marble | 1.384 | 0.950 | 0.909 | 1.324 | 1.185 | 1.025 | 0.974 | 0.938 | 0.907 |
| **mean** | **1.624** | **0.873** | **0.833** | **1.272** | **1.117** | **0.925** | **0.835** | **0.790** | **0.763** |

For comparison, A0 is 1.570 mm.

- **FLAME is not the bottleneck.** The builder's own 50-coefficient space reaches 0.873 mm against the 1.570 achieved: 0.70 mm of headroom is left inside the representation the builder already optimises. GEN300 adds only 0.08 mm more.
- **lincoln_mills is the hard case.** Even GEN300 reaches only 1.32 mm, and MICA starts at 3.60 mm.
- **The nose must be observed.** Holding the nose out of the ceiling fit raises nose error from 0.775 to 1.001 mm (keller BUILDER50) and from 0.55 to 0.67 mm (GEN300). Shape statistics alone do not predict the nose from the rest of the face.
- **Landmark semantics alone cost about 0.3 mm.** The first, landmark-dominated ceiling fit (kept in `bench/p10/ceiling_v1`) gave scanstore BUILDER50 0.869 against 0.572 for the surface-dominated fit. FLAME's static iBUG embedding is not where the scan's anatomical landmarks are.

## I. Studio transfer

Measured with the same metric on each built head's own skin triangles:

| | studio − FLAME (subject mean) | range |
|---|---|---|
| A0 builds | +0.0026 mm | −0.006 … +0.013 |
| BUILDER50 ceiling | +0.0001 mm | |
| GEN300 ceiling | +0.0025 mm | |

FLAME vertices pass through exactly: `head.obj` equals the transferred A0 to within 2.7e-5 mm. Studio-only vertices deviate by 0.23 mm mean (max about 2.2 mm), but they lie outside the scored face. **Transfer loses less than 0.01 mm. It is not a bottleneck.** The production-default real-ear builds (C6) were not run; ears are outside the 95 mm face crop.

## J. Why the objective prefers the wrong face

**1. The landmark definitions do not match FLAME's embedding.** The GT-fitted GEN300 surface was projected with the true front camera and its embedded landmarks compared with the builder's own front observations (`p10_lmk_gap.py`).
- They differ by 16–27 px RMS (0.05–0.09 IOD), more than the builder's own final front RMS (about 13–17 px).
- In 3D: brows 6–9 mm, nose bridge about 4.5 mm, outer lips 3–5 mm, jaw outline 15–35 mm. The jaw points are image contours, not surface points.
- Even the true face therefore pays more front cost than the fitted one.

**2. The prior term dominates, and the data alone is ill-conditioned.** At the scan's best builder-space β, the shape regulariser costs a median 4.9× its value at the solution (40 cases, section G).
- The front-landmark Jacobian alone has condition number 300–354 over β. With the regulariser rows the condition number is 3.1–18.
- In other words, the regulariser, not the data, decides most β directions.

**3. The builder barely leaves the prior, and not in the right direction.** `p10_direction.py` compares, on the face vertices, the build's displacement from MICA with the ceiling's displacement from MICA:

| | build RMS from MICA | ceiling RMS from MICA | cosine | share of ceiling displacement realised |
|---|---|---|---|---|
| A0 (21 rows) | 0.24–1.26 mm | 1.49–3.53 mm | −0.09 … +0.57 (median 0.20) | −4 … +15 % (median 7 %) |

A0 (1.570 mm) is only 0.054 mm better than MICA alone (1.624 mm). Most of the reachable identity correction (0.70 mm) is never attempted.

## K. Stage G: candidates

### G1: learned landmark embedding (leave-one-identity-out)

From the GT fits and the builder's front observations, a per-landmark embedding (FLAME face index + barycentric) was learned. It reproduces where the MediaPipe-derived detector actually puts each point.
- Training is leave-one-identity-out, giving 5 folds.
- The learned shifts are consistent across folds: jaw about 19 mm, brows about 7 mm, bridge about 4 mm, others 2–3 mm.
- But they vary across subjects: jaw 16 mm, brows 3.4, bridge 2.5, lips 2.4.
- Landmark-to-surface offsets are 0.7–1.4 mm.
- G1nj resets the jaw contour (points 0–16) to the default.

With profiles (against A0):

| variant | scan | lps | volk | mills | keller | plaster | marble | mean | Δ vs A0 | better | worst Δ | fixed | lmk mm |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| A0 | 0.956 | 1.203 | 1.252 | 3.523 | 1.537 | 1.188 | 1.332 | **1.5701** | — | — | — | 2.305 | 4.93 |
| G1 | 0.940 | 1.328 | 1.307 | 3.876 | 1.386 | 1.182 | 1.378 | 1.6282 | +0.0580 | 3/7 | +0.353 | 2.332 | 4.98 |
| G1nj | 0.962 | 1.382 | 1.281 | 3.684 | 1.401 | 1.173 | 1.361 | 1.6063 | +0.0362 | 2/7 | +0.179 | 2.320 | 4.96 |

Front-only (against A1):

| variant | scan | lps | volk | mills | keller | plaster | marble | mean | Δ vs A1 | better | worst Δ | fixed | lmk mm |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| A1 | 0.982 | 1.308 | 1.276 | 3.566 | 1.715 | 1.220 | 1.330 | **1.6284** | — | — | — | 2.359 | 4.98 |
| G1U | 0.967 | 1.388 | 1.313 | 3.760 | 1.506 | 1.207 | 1.373 | 1.6448 | +0.0164 | 3/7 | +0.194 | 2.328 | 4.97 |
| G1njU | 0.996 | 1.409 | 1.340 | 3.665 | 1.520 | 1.204 | 1.359 | 1.6419 | +0.0135 | 2/7 | +0.100 | 2.352 | 4.99 |

Regional deltas are in the routing section's regional table (rows G1, G1nj, G1U, G1njU).

**Neither candidate qualifies.**
- G1 helps keller strongly (−0.15 to −0.21) and scanstore slightly, but makes lps, lincoln_mills and washington_marble worse.
- The cross-subject spread of the learned offsets (2–3 mm on brows, bridge and lips) is as large as the bias it removes. A population-average embedding does not transfer from 4 identities to a 5th.
- Lowering the jaw weight (G1nj) halves the damage but does not change the sign.

### Identity/expression separation probes (deployable, in-process, 20 rows)

B5_fpsi was the best separation variant under oracle inputs. Its deployable counterpart holds the front expression at its Stage 2 value during 2b, with estimated inputs, with and without the phase-9 camera prior:

| probe | raw mean | gated mean | gated Δ vs B0 | better | scan | lps | volk | mills | keller | plaster | marble |
|---|---|---|---|---|---|---|---|---|---|---|---|
| B0 (production objective) | 1.613 | 1.586 | — | — | | | | | | | |
| B0p (camera prior) | 1.635 | 1.572 | −0.014 | 4/7 | −0.019 | −0.028 | +0.010 | −0.053 | +0.002 | −0.006 | +0.000 |
| B0_fpsi | 1.605 | 1.607 | +0.021 | 4/7 | −0.014 | +0.009 | +0.013 | +0.174 | −0.035 | −0.000 | −0.000 |
| B0p_fpsi | 1.576 | 1.570 | −0.016 | 4/7 | −0.025 | +0.012 | +0.012 | −0.072 | −0.031 | −0.006 | +0.000 |

The best, B0p_fpsi, gains 1 %, below both the 5 % gate and the 0.03 mm noise floor, so neither was promoted to a full-build candidate.

### Approaches not implemented, and why

- **Local anatomical correction fields / studio-head residual geometry (items 9–10).** The representation is not the limit: there is 0.70 mm of headroom inside the builder's own space. A local field driven by the same sparse observations would face the same objective bias with more freedom.
- **Improved FLAME-to-studio transfer (item 11).** Transfer costs less than 0.01 mm.
- **Camera-first fitting (item 3).** B0_staged ≈ B0, and B5_staged ≈ B5 (section G).
- **Restricting updates to observable directions (item 7).** The builder already realises only about 7 % of the needed displacement. Restricting it further cannot help.
- **Weaker identity regularisation.** Weakening the regulariser lets the biased front term take over (B0_reg025, section G). It is also an explicit Phase 9 restriction, used here only as a labelled diagnostic.

## L. Visual evidence

One sheet per subject (`recon_research/bench/p10/gallery/<subject>.png`), all seven, failures included. Every sheet uses identical cameras, light, framing and clay material.

- **Columns:** front, yaw +40°, left and right profiles.
- **Rows:**
  - input render and GT clay;
  - for the BUILDER50 ceiling, A1 front-only, G1nj and A0: a clay render and a signed error map (±3 mm, greyed outside the metric's crop);
  - a GT contour overlay for all four;
  - a displacement map from G1nj to A0.

The ceiling sheets show what a correct identity looks like in the same basis. On scanstore it removes the red under-chin / blue lower-cheek pattern that every build shares.

Files: `scanstore.png`, `lps.png`, `lincoln_volk.png`, `lincoln_mills.png`, `keller.png`, `washington_plaster.png`, `washington_marble.png` (2048 × 6144 px each).

On the two sheets inspected in detail, scanstore and keller, A0, A1 and G1nj share one error pattern, and the ceiling largely removes it:
- the scan lies outside the prediction (red) at the under-chin and mid-cheek;
- the scan lies inside the prediction (blue) at the lower cheeks and jaw.

The differences between the three practical builds are small next to their shared error. The displacement row (G1nj against A0) is mostly the cranium and neck, outside the scored crop. - **lincoln_mills** (also inspected) is a bearded bust. The beard's volume (red under the chin in every column, the ceiling included) cannot be represented by FLAME skin. This is why its ceiling stays at 1.3–1.6 mm and its builds at 3.5 mm.
  - The builds also put the whole mid-face and cheeks too far forward (deep blue), and the ceiling largely removes this. The builds start from MICA's 3.60 mm and keep most of it.

The other four sheets were produced the same way and were not individually reviewed for this report.

## M. Mesh integrity

`recon_research/src/p10_mesh.py` checks every candidate row against its baseline (A0 with profiles, A1 front-only). The candidates fail the identity gates anyway, so this is for completeness.

| candidate | rows | non-finite | flipped faces (worst rise vs base, of 9976) | edge-length ratio to template (min / max; base 0.20 / 8.51) | verdict |
|---|---|---|---|---|---|
| G1 | 21 + 7 | 0 | +4 | 0.23 / 8.55 | pass |
| G1nj | 21 + 7 | 0 | +3 | 0.25 / 8.41 | pass |

Self-intersection was not probed (protocol R4).

## N. Answers

**1. Does skipping front-outline refinement improve identity?** Yes, on average.
- Outline before 2b on profile builds (A8 against A0): +0.020 mm.
- Outline without 2b (A4 against A3): +0.024 mm.
- The front-only cheek-width fallback (A1 against A2): +0.020 mm.
- A rejected profile that falls into the outline stage (A5): +0.060 mm, against +0.035 when the profile is simply ignored (A6).
- Keller is the one exception (A8 −0.085). The current skip rule stays correct.

**2. Does profile fitting itself provide measurable improvement?** Yes, but it is small and concentrated.
- The whole profile path is worth −0.0325 mm (2.1 %; A0 against A3).
- Keller provides −0.164 of that. The other six subjects range from −0.034 to +0.032.
- Ratios add nothing without 2b. The candidate gate accepts exactly the raw 2b result wherever 2b runs.

**3. Do perfect landmarks improve actual 3D identity?** Only slightly.
- Perfect side points alone: +0.011 mm, gated (B1).
- Perfect front landmarks following FLAME's own embedding: −0.045 mm against B0, −0.065 against their front-only control (F1).
- All landmarks plus silhouettes plus cameras perfect: −0.100 mm, 6.4 % (F1B5, left rows).
- That is 14 % of the 0.70 mm that the builder's own 50 coefficients could still remove.

**4. Do perfect cameras improve actual 3D identity?** Not on their own.
- Perfect camera alone: +0.005 mm (B2). It hurts badly when the points are wrong (washington_marble raw 1.95 mm, gate-rejected).
- With perfect points: −0.040 mm more (B3 against B1).
- The deployable phase-9 prior: −0.013 mm in the harness, below the 0.03 mm noise floor.

**5. Do perfect silhouettes improve actual 3D identity?** A little.
- With the true camera: −0.034 mm (B4 against B2).
- On top of perfect points and camera: −0.019 mm (B5 against B3).
- The smooth anatomical silhouette (B6) is equivalent to the row silhouette (B5).

**6. Does reducing the current objective correlate with reducing true 3D error?** No, not reliably.
- In 40/40 cases the objective costs more at the scan's best builder-space identity than at its own solution. Median excess: shape regulariser +2079, front landmarks +131, side −61.
- Along the 2b descent, the Spearman correlation between cost and GT error has median +0.41 and is negative on 2/7 rows. On lincoln_mills the descent adds 0.61 mm of error.

**7. How accurately can FLAME represent these identities?**
- In builder space (50 coefficients, builder bounds): 0.873 mm (0.55–1.59 by subject).
- With 300 identity coefficients: 0.790 mm. Adding 10 expressions: 0.763 mm.
- MICA alone is 1.624 mm, and A0 reaches 1.570.
- FLAME is adequate for everything except beard and life-mask surface detail (lincoln_mills about 1.3–1.6 mm).

**8. How much accuracy is lost during studio-head transfer?** Less than 0.01 mm: +0.0026 mm mean, −0.006 to +0.013 by subject. FLAME vertices pass through exactly.

**9. Which stage introduces the largest identity error?**
- None of the stages adds much. The error is inherited from the MICA prior (1.62 mm) and is not removed: Stage 2 and 2b together recover 0.054 mm.
- The largest single-stage additions are the outline stage on rejected profiles (+0.025 against ignoring the profile) and 2b on lincoln_mills (+0.06).
- The largest missed reduction is Stage 2's identity fit: it realises a median 7 % of the displacement toward the ceiling, at cosine 0.20.

**10. Is localized geometry refinement necessary?** Not yet.
- Inside FLAME there is 0.70 mm of fitting headroom, against 0.08 mm from 50 → 300 coefficients and 0.04 mm from expressions.
- A local correction field would only pay once the observations constrain more than the global coefficients already do. With today's sparse observations it would fit the same biased residuals with more freedom.

**11. What is the best practical candidate?** The current production default, A0. No practical candidate passed the frozen gates:
- G1 (+0.058 mm, 3/7);
- G1nj (+0.036, 2/7);
- the front-only versions (+0.016 / +0.014);
- outline-first routing A8 (+0.020);
- the deployable expression-freeze probes (B0_fpsi +0.021; B0p_fpsi −0.016, 1 %, below noise).
- The phase-9 camera prior is the best deployable probe in the harness (−0.013 mm), below noise.

**12. What remains unverified?**
- **No unseen subject.** All seven subjects (five identities) are development data, mostly busts, masks and scans rendered synthetically. Real photographs with matched GT were not tested.
- **Off-angle coverage is partial:** three subjects, left slot only.
- **Harness against build:** the in-process harness and the full builds differ on rows where the build's observation check removes the profile.
- **Mesh:** no self-intersection probe.
- **Ears:** the production-default real-ear builds (C6) were not run; ears are outside the scored crop.
- **Native editor:** not exercised, because no candidate qualified.
- **Oracle observation correctness:** the oracle lip and chin points on the marble and plaster busts lie 0.02–0.06 face heights inside the GT silhouette.

**13. What should Phase 11 investigate?**
- **The prior.** The identity is set by MICA: 1.62 mm, and the builder moves only 0.05 mm from it. Evaluate a stronger or multi-image prior, for example MICA aggregated over front and three-quarter crops, or a newer metric regressor, scored with this protocol.
- **Dense observations.** 68 sparse iBUG-style points plus 7 profile points carry too little identity even when perfect (−0.10 mm). Replace or augment them with dense correspondence (hundreds of surface-anchored points or a UV-correspondence predictor), photometric/normal terms, or a calibrated multi-view silhouette.
- **Reweighting.** Re-weight the prior per direction by observability only after denser data exists. Weakening it now hurts (B0_reg025 +0.156 raw).
- **Validation data.** Obtain a real held-out set, such as NoW or FaceScape, through the user's own registration, so that a candidate can be VERIFIED.

## O. Tests

- `tests/test_profile_routing.py` (12 tests): defaults are inert; value parsing; unknown values raise; each switch's decision; forced rejection reaches `profile_gate.status` as a rejected view; `unsolved()` keeps the start; regex checks of each builder hook; no GT path in the module.
- `tests/test_landmark_embedding.py` (6 tests): the default loader returns the exact original arrays; validation of face indices and barycentrics; invalid files raise; the provenance report.
- Both modules are in `conftest.py` PYTEST_MODULES and in `docs/testing.md`.

**Full allowlisted suite (17 modules, run after all builds):** 182 passed, 18 subtests passed, 39.9 s.

**Default-output compatibility on the final code.** 21 default builds (`recon_research/bench/p10/verify_default.sh`, tag `p10A0v`) are byte-identical to Phase 9 p9A: `flame_neutral.npy` 21/21.

**Protected data.** `artifacts/photo_builds/studio_photo/` matches its Phase 6 manifest (`sha256sum -c`).

## P. Reproduction

All research commands run from `recon_research/`, one job at a time.

```bash
# Stage C routing matrix and G1 builds (resumable)
bench/p10/queue_routing.sh > bench/p10/queue_routing.log 2>&1
bench/p10/queue_g1.sh      > bench/p10/queue_g1.log 2>&1        # needs bench/p10/lmk_embed/heldout_*.npz
# tables (GT metric; cached in bench/p10/eval_cache.json)
../venv/bin/python src/p10_table.py bench/p10/routing.json A0=p10A0 A3=p10A3 A9=p10A9 A3r=p10A3r A1=p10A1:U* \
  A2=p10A2:U* A5=p10A5:AUX_L-R* A6=p10A6:AUX_L-R* A7=p10A7:AUX_L-R A8=p10A8 A4=p10A4 --base A0
../venv/bin/python src/p10_table.py bench/p10/g1_prof.json A0=p10A0 G1=p10G1 G1nj=p10G1nj --base A0
../venv/bin/python src/p10_table.py bench/p10/g1_front.json A1=p10A1:U* G1U=p10G1:U* G1njU=p10G1nj:U* --base A1
# oracle observations, off-angle renders, ceilings, transfer, landmark gap / embedding
../venv/bin/python src/p10_oracle.py ; ../venv/bin/python src/p10_offangle_render.py
bench/p10/run_ceiling.sh ; ../venv/bin/python src/p10_transfer.py
../venv/bin/python src/p10_lmk_gap.py ; ../venv/bin/python src/p10_lmk_embed.py
# Stage D/E (in-process on the production objective) and off-angle routing
bench/p10/queue_objective.sh > bench/p10/queue_objective.log 2>&1
bench/p10/queue_offangle.sh  > bench/p10/queue_offangle.log 2>&1
bench/p10/queue_fpsi.sh      > bench/p10/queue_fpsi.log 2>&1
../venv/bin/python src/p10_objective_table.py
# diagnostics, tables, galleries, mesh checks
../venv/bin/python src/p10_direction.py ; ../venv/bin/python src/p10_report_tables.py
bench/p10/run_gallery.sh ; ../venv/bin/python src/p10_mesh.py bench/p10/mesh_G1nj.json p10G1nj
```

Each research build runs with `CC_IDENTITY_PRIOR_REQUIRED=1`, `CC_NUM_THREADS=2` and the cached MICA priors (`bench/mica_cache`), under systemd-run with a memory cap. A single G1 build in the app is `CC_LMK_EMBEDDING=<file.npz>`; the other switches are listed in section A.

## Q. Limitations

- **All results are development data.** The seven subjects (five identities) were inspected in earlier phases, and G1 was designed after the Stage E diagnostics. Only gate failures are informative here; nothing in this report is validation.
- **The ceilings are GT fits** with a robust but tunable procedure (protocol R1). They bound what the basis can represent, not what any photo method can recover.
- **Oracle observations come from the scans.** On the busts, part of the oracle lip/chin signal sits inside the silhouette.
- **Off-angle coverage is partial:** 3 subjects, left slot, renders of known identities.
- **Measurement noise** is about 0.03 mm per row (phase 8). Effects below 0.03 mm in aggregate are noise.
- **An earlier session lost about 80 lines of `tests/test_rig_cache.py`.** They are not recovered or reconstructed here.
