# Phase 8: stable profile-silhouette optimisation

Branch `feature/deca-guided-face-detail`, starting from `61178d1`. Phase 7 made builds reproducible at a fixed thread
count, but found that the side-profile fit (Stage 2b) amplifies ~1e-6 floating-point differences into up to ~1 mm of
face change. This phase finds the mathematical cause, builds and evaluates reformulations of the profile-silhouette
term, and decides whether one replaces the accepted term.

## A. Repository and baseline

- HEAD `61178d1` on `feature/deca-guided-face-detail`. The worktree held only the user's unstaged `.gitignore` change,
  which stays unstaged. A recovery snapshot of it (`git diff`, `git status`) is in `recon_research/bench/p8/snapshot/`.
- Protected `artifacts/photo_builds/studio_photo/`: content hash `8804cb3b…a8efa0` (sorted per-file SHA-256) at the
  start of the phase; re-checked after every native step (section L). No build in this phase wrote there.
- Machine: Intel i5-2400 (4 cores, AVX, no AVX2/FMA), 7.7 GiB RAM, no swap, no CUDA. One heavy process at a time,
  4 GB cap (`systemd-run --user --scope -p MemoryMax=4G`).
- Numerical contract of phase 7 kept: `CC_NUM_THREADS=2` default, cached MICA priors, `CC_IDENTITY_PRIOR_REQUIRED=1`
  in every research build and probe (a probe that lost the prior stops).

## B. Stage 2b source audit

From the profile photo to the fitted head (`pipeline/photo_to_character.py`, `photo_points.py`, `profile_gate.py`):

1. **Observation.** BiSeNet parses the side photo; `photo_points.py` places the named profile points (nasion,
   pronasale, subnasale, lips, stomion, menton, ear top / bottom, tragus). `build_side_targets` keeps a view only if
   `fit_silhouette.is_profile` holds and nasion, pronasale and menton exist; it derives the facing from pronasale vs
   tragus and the **target contour**: for each image row, the most forward pixel of the face labels
   (`photo_points._rows_front`, an integer x per row; rows with no face pixel are dropped). The trusted row window is
   `[y_lo, y_hi] = [glabella − 0.15 h, menton − 0.03 h]` with h the nasion–menton height in pixels.
2. **Model side.** A fixed set of FLAME midline vertices (`mid_idx`, |x| < 1.5 mm, in front of the ears, between
   4 mm below the menton landmark and 55 mm above the nasion landmark), minus vertices hidden behind another within
   ±3 mm height (lip interior). 52 vertices on the generic male model. The set is chosen once, on the template; there
   is no visibility switching during the fit.
3. **Parameters** (`res_mv`, 72 + 16 per side view on the benchmark): front perspective camera (log scale, rotation,
   translation, log focal), 50 shape coefficients β, expression ψ (and jaw pitch when the mouth is open); per side
   view an orthographic camera (Rodrigues rotation, log scale, translation) and its own 10 expression coefficients.
4. **Residuals.**
   - Front (`res_joint`): 68 weighted landmarks under perspective projection; the identity regulariser
     `shape_reg · (β − β_prior)` toward the MICA prior with the yaw-aware weight; expression and focal priors; any
     accepted auxiliary views.
   - Per side view (`view_residuals`): 1.3 × named profile points; 0.5 × ear points; **silhouette**
     `0.55 · (x_i − interp(y_i; rows, front))` for each midline vertex whose projected row `y_i` lies inside
     `[y_lo, y_hi]`, 0 otherwise; 0.06 · IOD · ψ_side; 0.1 · IOD · (pitch, roll).
5. **Solver.** `init_cameras` first fits each side camera rigidly (identity fixed; `soft_l1`, f_scale 6, ≤ 200
   evaluations). The Phase 5 observation gate drops views whose rigid residual RMS exceeds 0.30 × face height. Then
   the joint solve: `scipy.optimize.least_squares`, trust-region reflective, `loss="soft_l1"`, `f_scale=8`,
   `max_nfev=220`, default tolerances (ftol = xtol = gtol = 1e-8), 2-point finite-difference Jacobian, bounds on β,
   ψ and the focal; side expression bounded to ±2.5.
6. **Candidate gate** (`profile_gate.profile_candidate`): front landmark RMS rise ≤ 10 % + fixed px, every view's
   geometric residual RMS ≤ 0.30 × face height after the fit, face vertices moved ≤ 4 mm. A rejected candidate
   restores the pre-2b identity. The gate measures the silhouette with the same row-window horizontal residual
   (`geometric=True`), unweighted.

## C. Root-cause investigation

Method: an exact-fidelity probe (`recon_research/src/p8_probe.py`). It runs the production builder in-process on a
benchmark case, replaces the builder's `least_squares` wrapper, captures the Stage 2b residual closure and start
point, and aborts the build. Re-solving the captured closure reproduces the 2-thread benchmark build's Stage 2b head
to 7e-6 mm (float32 storage precision; the 4-thread build differs by 0.80 mm), so every measurement below is on the
production objective, not a re-implementation.

**Which block is non-smooth.** Per residual block, the 2-point Jacobian the solver uses (step 1e-9 … 1e-6) was
compared with a wide central difference (h = 1e-3). lincoln_volk, left profile, at the Stage 2b start point:

| parameter | silhouette block | profile points | front landmarks |
|---|---|---|---|
| side ty (vertical shift) | 45 % | 1e-8 | – |
| side log scale | 62 % | 1e-5 | – |
| side pitch | 36 % | 2e-7 | – |
| side yaw | 18 % | 3e-7 | – |
| β0 / β1 | 32 % / 25 % | 7e-7 | 8e-7 |
| β5, β20, side ψ0 | ≤ 4e-6 | ≤ 5e-6 | ≤ 2e-6 |
| **side tx (horizontal shift)** | **1e-9** | 1e-9 | – |

Only the silhouette block is non-smooth. It is non-smooth exactly for the parameters that move projected midline
vertices *vertically*, and perfectly smooth for a horizontal shift. Over the same perturbations the number of
vertices inside the row window stayed at 46 (it changes only at offsets ≈ 0.1): the hard window is not what the
solver sees at this solution.

**The term responsible.** `interp(y_i; rows, front)`. The target is an integer staircase in x (one pixel per row,
jumping by up to 38 px between rows under the nose and chin), interpolated linearly between integer rows. Its slope
in y changes at every pixel row, so the residual is C0 with a kink every row. The solver's finite-difference step
(~1e-8) measures the slope of a single row segment, which can be 20–60 % off the local trend. The trust-region
model then repeatedly mispredicts the reduction, the radius shrinks, and the solve ends on `xtol` (status 3) with
optimality 10²–10⁴: the non-stationary stops phase 7 recorded.

Three further defects of the same term, each measured separately in section I:
- the residual is **horizontal**, so its gain to a vertical error is |dx/dy| of the contour: up to 38 px per px
  under the nose base, where a vertex is in fact within a pixel or two of the contour;
- the vertex set is chosen by **projected row**, so a vertex crossing `y_lo` / `y_hi` switches its residual on or
  off: a jump in the objective whenever an edge vertex carries a large residual (observed on scanstore L, below);
- **crop**: `interp` clamps outside the contour's rows. washington_marble's photo crops the forehead (nasion at row
  40, window top at row −96), so midline vertices above the image top are pulled toward the first row's x, a
  constraint the photo does not contain. Parse holes inside the window (lincoln_volk: rows 414–415 at the brow and
  524–529 under the nose) are bridged by straight lines.

## D. Minimal reproduction

The same probe, one view, one subject (lincoln_volk, left profile, 2 threads): re-solve Stage 2b from
`x0 + eps · N(0, 1) · max(1, |x0|)`, 3 seeds per eps. Face displacement against the unperturbed solve (inside the
FLAME face mask) and the similarity-aligned GT surface error of the Stage 2b head:

| eps | face max displacement | GT mean (mm) | status | optimality |
|---|---|---|---|---|
| 0 | – | 1.2597 | 3 (xtol) | 3741 |
| 1e-9 | 0.0000 mm | 1.2597 | 3 | 3741 |
| 1e-7 | 0.0001 mm | 1.2597 | 3 | ~9970 |
| 1e-5 | 0.70 – 1.32 mm | 1.246 – 1.285 | 3 | 25 – 5739 |
| 1e-3 | 0.94 – 1.39 mm | 1.276 – 1.305 | 3 | 344 – 2085 |

A 1e-5 relative change of the start point moves the face by up to 1.3 mm, and every solve stops on `xtol` far from
stationarity. Equally plausible start points give GT errors 0.06 mm apart. That is four times the per-row noise floor
phase 7 derived from thread changes alone: the true optimisation noise of the accepted profile path is larger than
phase 7 reported.

A synthetic version (a profile-like contour with a steep nose base, rasterised the way `_rows_front` does it; a
3-parameter camera fit) is in `tests/test_profile_silhouette.py`. It shows the legacy kink (second difference O(dt)
instead of O(dt²); 2-point derivative error 29× the smoothed term's), and the smoothed term's convergence and
stability under start perturbations.

## E. Mathematical candidate

`pipeline/profile_silhouette.py`, switch `CC_PROFILE_SILHOUETTE` (research; default `row` is the accepted term,
byte-identical builds). Each defect gets an independent fix, so the ablation can separate them:

1. **Smooth contour** (all phase-8 modes). The per-row front x on the contiguous row grid (holes filled linearly) is
   smoothed with a Gaussian of σ = max(1 px, 0.012 h), 4–9 px on the benchmark (frozen on the development subjects,
   section I; 0.006 h was the first choice), and represented as a natural cubic spline x_s(y). x_s is C², so every residual built on it is C¹ or better in all parameters. σ is below the
   scale of any facial feature (nose / lip structures span 0.05–0.1 h) and above the 1-px quantisation.
2. **Normal distance** (`normal*` modes). r = (x − x_s(y)) / √(1 + x_s′(y)²), the signed distance to the contour
   along its normal, to first order (exact for a straight contour). Its gain to a vertical error is ≤ 1 near the
   contour, where the horizontal residual's gain is |x_s′|.
3. **Fixed anatomical weights** (`*_anat` modes). The image window is mapped into the model: a midline vertex's
   height t between the model menton (0) and nasion (1), from the identity entering Stage 2b, against the window's
   heights `t_lo = (menton − y_hi)/h`, `t_hi = (menton − y_lo)/h`. A smoothstep ramp of width 0.03 is centred on each
   edge. The weights are constant during the solve, so no residual switches on or off.
4. **Crop fade** (`*_anat` modes). A smoothstep factor of the projected row fades a vertex out over 0.03 h beyond the
   contour's first / last row, instead of holding it to a clamped target.

Modes: `smooth` (1), `smooth_anat` (1, 3, 4), `normal` (1, 2), `normal_anat` (1–4). The gate keeps measuring the
legacy geometric residual in every mode, so its frozen thresholds keep their meaning.

## F. Solver diagnostics and camera / shape conditioning

**Termination.** Every probe run records scipy's status, message, evaluation counts, cost and first-order
optimality; every build records the same per solve in `character_meta.json` → `numerics.solver` (phase 7). On the
12 dev rows (Stage 2b, 2 threads):

| mode | rows reaching 2b | status 1/2 (converged) | 3 (xtol) | 0 (budget) | median optimality |
|---|---|---|---|---|---|
| row (accepted) | 11 | 0 | 11 | 0 | 1250 |
| smooth_anat, σ = 0.012 h | 12 | **12** | 0 | 0 | 0.4 |

On the accepted term, no solve converged: each stopped on `xtol` with a large gradient. That is the signature of a
trust-region model that keeps mispredicting a kinked objective (section C), not a tolerance problem. Loosening
`xtol` or raising `max_nfev` would hide it, not fix it, so neither was changed. With the candidate, every solve ends
on `ftol` within 6–46 evaluations, at optimality ≤ 15 (≤ 6 at the frozen σ). One σ = 0.006 run (mills L) hit the
220-evaluation budget; it is reported as such (status 0), not as converged.

**Camera / shape ambiguity** (`p8_probe.py … ambig`, 5 dev rows, row and smooth_anat; run before σ was frozen, so at
σ = 0.006). The render
cameras are known, so the fitted side yaw relative to the front camera can be compared with the true ±90°. The
experiment also forces one side-camera parameter off its fitted value, re-solves everything else, and computes a
linearised compensation ratio: the share of a camera column's effect on the residuals that no shape step can
reproduce.

| row (smooth_anat) | yaw error | joint GT | yaw fixed at truth | staged (camera, then shape) | ±3° pitch: face moves / GT | ±2 % scale: face moves / GT |
|---|---|---|---|---|---|---|
| scanstore L | 4.1° | 0.9514 | 0.9447 | 0.9512 | 0.42–0.45 mm / −0.018 … +0.018 | 0.22–0.28 mm / ±0.005 |
| scanstore L+R | 3.6° / 2.3° | 0.9504 | 0.9375 / 0.9448 | 0.9396 | 0.44 mm / ±0.016 | 0.26–0.31 mm / ±0.004 |
| lps R | 34° | 1.2313 | 1.2160 | 1.2447 | 0.07 mm / ±0.004 | 0.13–0.18 mm / ±0.000 |
| lincoln_volk L | 6.2° | 1.2648 | 1.2686 | 1.2606 | 0.56–0.62 mm / ±0.02 | 0.78–1.01 mm / +0.002 … +0.007 |
| lincoln_mills L | 24° | 3.5434 | 3.5415 | 3.5108 | (solve at budget; not interpretable) | |

- **Yaw** of an orthographic profile camera near ±90° is first-order unobservable from the midline. The midline is
  a planar curve, so a yaw error δ only scales its projected depth by cos δ. Only the ear points pin yaw. Forcing
  ±3° raises the cost by 8–20 and moves the face ≤ 0.35 mm. Fitted yaw errors were 2–8° on clean views and 24–34°
  on two. Holding the yaw at the true value improved the GT on 3 of 4 interpretable rows (by up to 0.015 mm), so part
  of the yaw error does leak into shape.
- **Pitch and scale** of the side camera are the directions coupled to shape. ±3° of pitch trades against forehead
  / chin inclination (0.4–0.6 mm face change, GT ±0.02 mm); ±2 % of scale against face proportions (0.2–1.0 mm). A
  shape step reproduces 10–45 % of their residual effect (compensation ratio 0.55–0.90), against 3–20 % for yaw.
- **Staged versus joint**: no consistent winner (better on scanstore L+R, worse on lps R). The shape Jacobian itself
  is well conditioned (condition number 3–10 over the 50 coefficients).
- On the accepted term, several forced-camera re-solves ended with a *lower* cost than the "solution" (−35 … −2455):
  the accepted solves were not at a minimum.

These directions are not fixed in this phase. A justified fix is a prior tying the side camera to the front camera
(the views share one head, so their relative yaw should be ±90° up to the photo's measured head turn) and a pitch
prior from the same relation. Neither the fix nor its validation is in scope here; it is the recommended next
target (section N).

## G. Numerical stability

Frozen candidate (`smooth_anat`, σ = 0.012 h) against the accepted term. Every number is a matched comparison:
same inputs, same cached MICA prior (strict mode), same builder revision.

**Start perturbations** (probe, Stage 2b head, relative perturbation 1e-5 and 1e-3, 3 seeds each). Largest face
displacement against the unperturbed solve:

| rows | accepted term: @1e-5 / @1e-3 | candidate: @1e-5 / @1e-3 | candidate status |
|---|---|---|---|
| dev, 12 rows (11 reach 2b with the accepted term) | 0.06–1.41 mm / 0.29–1.81 mm, all status 3 | ≤ 0.0002 mm on 12 / 12 (1e-3 not run at the frozen σ) | 2 on 12 / 12 |
| eval: Keller L, R, L+R; plaster L (= L+R, the right view is refused) | 0.04–0.15 / 0.07–0.15 mm, status 3 | 0.000 / 0.000 mm | 2 |
| eval: marble L (= L+R) | 0.001 / 1.62 mm, status 3 | **2.30 / 4.50 mm** | **0 (budget)** |

**Threads** (full builds at 1, 2 and 4 threads, final neutral head, largest face-vertex distance between any two):
candidate ≤ 0.00025 mm on 19 of 21 rows, 3.38 mm on marble L and L+R. The accepted term: 0.95 mm (volk L), 0.22 mm
(plaster L, L+R), ≤ 0.0007 mm elsewhere.

**Repeatability**: the default build after this phase's code changes is byte-identical to the accepted baseline
(`flame_neutral.npy`, `flame_posed.npy`, `head.obj`, `rig.json`; lincoln_volk L, 2 threads), and front-only builds
are byte-identical with and without the candidate switch (keller).

Against the pre-registered stability criteria (protocol, `recon_research/bench/p8/protocol.md`):
- S1 (≤ 0.05 mm at 1e-5): dev 12 / 12, passed; eval 5 of 7 rows, failed (marble L and L+R, one view).
- S2 (converged): dev 12 / 12, passed.
- S3 (thread spread ≤ 0.05 mm on every eval row): failed on the same two rows.

The candidate removes the amplification wherever the observations are consistent. Where the profile points are
wrong (section J), the objective itself is badly posed and no smoothing fixes that.

## H. Scan-ground-truth accuracy

Final accepted geometry of full builds (gate, cranium stage and every later step included), similarity-aligned
surface error against the scan in mm; U = front-only, B = accepted profile path (row term + gate), C = frozen
candidate + the same gate. All at 2 threads with the cached prior in strict mode. The 7 scans are 5 identities: the
two Lincolns are one person, as are the two Washingtons. Sculptures and life masks, not a real-photo population.
Keller and the Washingtons were seen in phases 5–7, so the eval split is a robustness study on previously observed
identities, not blind generalisation.

| subject | split | config | front-only U | accepted B | candidate C | C − B | nose | chin | forehead | B / C accepted | thread spread B / C (mm) |
|---|---|---|---|---|---|---|---|---|---|---|---|
| scanstore | dev | L | 0.9823 | 0.9492 | 0.9511 | +0.0019 | +0.001 | +0.003 | -0.001 | 1 / 1 | 0.0000 / 0.0000 |
| scanstore | dev | R | 0.9823 | 0.9616 | 0.9410 | -0.0206 | -0.072 | +0.026 | -0.049 | 1 / 1 | 0.0000 / 0.0000 |
| scanstore | dev | L-R | 0.9823 | 0.9559 | 0.9501 | -0.0059 | -0.011 | +0.025 | -0.012 | 1 / 1 | 0.0000 / 0.0000 |
| lps | dev | L | 1.3084 | 1.2000 | 1.1973 | -0.0027 | +0.011 | -0.010 | -0.010 | 1 / 1 | 0.0000 / 0.0000 |
| lps | dev | R | 1.3084 | 1.2262 | 1.2312 | +0.0049 | -0.006 | +0.022 | +0.008 | 1 / 1 | 0.0000 / 0.0000 |
| lps | dev | L-R | 1.3084 | 1.1816 | 1.2156 | +0.0340 | +0.178 | +0.056 | +0.090 | 1 / 1 | 0.0007 / 0.0000 |
| lincoln_volk | dev | L | 1.2764 | 1.2597 | 1.2657 | +0.0060 | +0.019 | -0.016 | +0.025 | 1 / 1 | 0.9491 / 0.0000 |
| lincoln_volk | dev | R | 1.2764 | 1.2580 | 1.2576 | -0.0003 | +0.033 | -0.011 | +0.015 | 1 / 1 | 0.0000 / 0.0000 |
| lincoln_volk | dev | L-R | 1.2764 | 1.2384 | 1.2694 | +0.0309 | +0.047 | +0.020 | +0.067 | 1 / 1 | 0.0000 / 0.0000 |
| lincoln_mills | dev | L | 3.5661 | 3.4899 | 3.5415 | +0.0516 | -0.042 | +0.009 | +0.140 | 0 / 1 | 0.0000 / 0.0002 |
| lincoln_mills | dev | R | 3.5661 | 3.5285 | 3.5851 | +0.0565 | -0.066 | +0.090 | +0.007 | 1 / 1 | 0.0000 / 0.0000 |
| lincoln_mills | dev | L-R | 3.5661 | 3.5500 | 3.5771 | +0.0272 | -0.072 | +0.007 | -0.028 | 1 / 1 | 0.0000 / 0.0000 |
| keller | eval | L | 1.7149 | 1.5861 | 1.5788 | -0.0073 | -0.012 | -0.007 | -0.003 | 1 / 1 | 0.0001 / 0.0000 |
| keller | eval | R | 1.7149 | 1.5628 | 1.5685 | +0.0057 | +0.009 | +0.002 | -0.001 | 1 / 1 | 0.0000 / 0.0000 |
| keller | eval | L-R | 1.7149 | 1.4636 | 1.4570 | -0.0066 | -0.005 | -0.011 | -0.015 | 1 / 1 | 0.0000 / 0.0000 |
| washington_plaster | eval | L | 1.2204 | 1.1743 | 1.1781 | +0.0038 | +0.002 | -0.008 | +0.005 | 1 / 1 | 0.2218 / 0.0000 |
| washington_plaster | eval | R | 1.2204 | 1.2162 | 1.2162 | +0.0000 | +0.000 | +0.000 | +0.000 | 0 / 0 | 0.0000 / 0.0000 |
| washington_plaster | eval | L-R | 1.2204 | 1.1743 | 1.1781 | +0.0038 | +0.002 | -0.008 | +0.005 | 1 / 1 | 0.2218 / 0.0000 |
| washington_marble | eval | L | 1.3303 | 1.3330 | 1.4545 | +0.1214 | +0.150 | +0.166 | +0.217 | 1 / 1 | 0.0000 / 3.3796 |
| washington_marble | eval | R | 1.3303 | 1.3303 | 1.3303 | +0.0000 | +0.000 | +0.000 | +0.000 | 0 / 0 | 0.0000 / 0.0000 |
| washington_marble | eval | L-R | 1.3303 | 1.3330 | 1.4545 | +0.1214 | +0.150 | +0.166 | +0.217 | 1 / 1 | 0.0000 / 3.3796 |

Per identity (statistical unit; the mean of a person's scans):

| split | identity | C − B (mm) | profile gain B vs U | profile gain C vs U |
|---|---|---|---|---|
| dev | lincoln | +0.0286 | -0.0338 | -0.0052 |
| dev | lps | +0.0121 | -0.1058 | -0.0937 |
| dev | scanstore | -0.0082 | -0.0267 | -0.0348 |
| dev | **mean** | **+0.0108** | -0.0554 | -0.0446 |
| eval | keller | -0.0027 | -0.1774 | -0.1801 |
| eval | washington | +0.0417 | -0.0151 | +0.0266 |
| eval | **mean** | **+0.0195** | -0.0963 | -0.0768 |

Regions (identity means of C − B; positive = candidate worse):

| split | forehead | nose | central | cheeks | jaw | chin |
|---|---|---|---|---|---|---|
| dev | +0.0153 | +0.0067 | +0.0039 | +0.0157 | -0.0043 | +0.0190 |
| eval | +0.0336 | +0.0240 | +0.0176 | +0.0142 | +0.0020 | +0.0236 |


Against the pre-registered accuracy criteria:
- **A1 (eval identity mean ≤ +0.010 mm): failed, +0.0195.**
- **A2 (no eval identity worse than +0.030 mm): failed, Washington +0.042.** The regions pass (worst forehead
  +0.034 < 0.05).
- **A3 (dev identity mean ≤ +0.010 mm): failed, +0.0108.**

What drives it: washington_marble L (+0.121 mm, the view whose points are wrong), lincoln_mills L and R (wrong or
misleading points, phase 5), and lps / volk L+R (+0.034 / +0.031). The L+R pair is partly the baseline's luck: its
single solve sits at the minimum of its own start-point distribution (lps L+R 1.1816 in [1.1816, 1.2512]; volk L+R
1.2384 in [1.2384, 1.2628]). Against the expected value of the accepted term over 7 equally plausible starts
(Stage 2b head, probe), the candidate is −0.0006 mm on the 9 dev rows without Lincoln-Mills, +0.0056 mm on all 11
dev rows, and +0.0033 mm on the 6 distinct eval rows (Keller −0.011 / +0.006 / −0.007, plaster +0.006, marble
+0.019). On consistent observations the candidate is therefore as accurate as the accepted term, at one stable
answer instead of a distribution. Where the observations are wrong, it is worse, because it actually fits them.

A lower objective did not mean better geometry. The candidate reaches far lower costs on every row (it converges;
the accepted term stalls), and its GT is not better.

## I. Ablation study

Development rows only (12 = 4 subjects × L / R / L+R), Stage 2b head before the gate, probe runs at 2 threads.
"Stable" = largest face displacement ≤ 0.05 mm across 3 start perturbations of relative size 1e-5. GT is the change
of the similarity-aligned surface error against the accepted term's own (single) solve, over the 11 rows where both
reach Stage 2b.

| variant | defects fixed (section C) | converged | stable | max displacement @1e-5 / @1e-3 | max Jacobian error | GT vs row |
|---|---|---|---|---|---|---|
| row (accepted) | – | 0/11 | 0/11 | 1.41 / 1.81 mm | 200 % | – |
| smooth | 1 | 7/12 | 9/12 | 1.15 / 3.09 mm | 9e5 (window switching) | +0.010 |
| normal_anat (σ 0.006) | 1–4 | 6/12 | 6/12 | 0.91 / 2.97 mm | 50 % | +0.016 |
| smooth_anat σ 0.003 | 1, 3, 4 | 11/12 | 10/12 | 0.61 mm / – | – | +0.013 |
| smooth_anat σ 0.006 | 1, 3, 4 | 11/12 | 11/12 | 2.87 / 2.60 mm (mills L only) | 6 % | +0.012 |
| **smooth_anat σ 0.012 (frozen)** | 1, 3, 4 | **12/12** | **12/12** | **0.0002 mm** / – | – | +0.012 |

- **Smoothing (1)** removes most of the amplification on its own. The old window then dominates whatever
  sensitivity remains: residuals switch on and off (`smooth` stalls on scanstore L, volk L+R, mills).
- **Fixed anatomical weights + crop fade (3, 4)** remove the switching. With them, every dev solve converges.
- **The normal distance (2) makes things worse.** Its first-order form changes quickly where the contour turns sharply
  (the nose base, where the smoothed contour's curvature radius is a few pixels). The objective becomes non-convex
  there: budget stops, and up to 1.5 mm spread at eps 1e-3. A distance with correct curvature handling (exact
  closest point, or a smoothed distance field) could fix this, but it would cost more and is untested.
- **σ:** wider smoothing is more robust. 0.012 h (4–9 px on these photos) is still below facial-feature scale. GT is
  unchanged between σ values on average (+0.0003 mm vs 0.006).
- **"GT vs row" understates the candidate.** The accepted term's value is one draw from its start-point
  distribution. Against that distribution's mean (7 solves per row), the frozen candidate is +0.0056 mm over the 11
  rows, and −0.0006 mm without the two Lincoln-Mills rows. Mills' left profile points are wrong (phase 5) and its
  right profile was a documented harmful acceptance. The candidate fits those misleading silhouettes more closely
  (+0.017 / +0.049 mm on mills L+R / R).

## J. Profile-gate interaction

The gate's thresholds and its measured quantities (the legacy geometric residual) are unchanged.

| | accepted term | candidate |
|---|---|---|
| views refused by the observation gate | mills L (0.917), plaster R, marble R | plaster R, marble R; **mills L now passes (0.298, limit 0.30)** |
| candidates refused after the fit | none | none |
| harmful acceptances (accepted, final head worse than front-only U) | marble L, L+R (+0.003) | marble L, L+R (+0.124); mills R, L+R (+0.019 / +0.011) |
| a refusal turned into an acceptance | – | mills L: +0.052 against the accepted path's refusal (still 0.025 better than U) |
| rows worse than front-only | 2 / 21 | 4 / 21 |

The observation gate kept mills L out because the accepted term's camera initialisation stalls on it: residual
0.917. The candidate's initialisation finds a camera with a residual of 0.298, just under the limit. On marble, the
observation gate passed the view in both modes (0.216 / 0.269). The accepted term's Stage 2b then accepted no step
at all: 16 evaluations and a face change of 2.6e-6 mm, so the "profile build" was the front-only head. The
candidate fits the view: 3.2 mm of face change, front landmark RMS 15.18 → 16.29 px (within the gate's +10 %), GT
+0.12 mm.

Both views have wrong automatic profile points. On marble the nasion is at x = 816 and the pronasale at x = 466
(the nose tip behind the bridge), and the ear points sit at chin height. On mills L the tragus is near the eye
(phase 5). Much of the protection on these rows came from the stall, not from a decision. The gate never checks the
anatomical consistency of the profile points, only how well the silhouette and points can be fitted together. A
solver that converges therefore needs a point-consistency check before it can be the default. Designing that check
needs unseen subjects to validate it, and none exist in this benchmark (protocol: every scan has now been
inspected). It is the recommended next target (section N), not part of this phase.

Fallback: a refused view or a refused candidate restores the front fit exactly as before (verified on plaster R and
marble R in both modes, and mills L with the accepted term: identical to front-only).

## K. Native compatibility

The candidate is not promoted, so the editor's behaviour is unchanged. Every native path runs the CLI builder
(`runPhotoBuilderSync`, phase 7) with the default `row` term. The default build is byte-identical to the accepted
baseline: neutral, posed, mesh, rig. So FLAME topology, neutral identity, PhotoMatchFLAME, jaw, eyes, UVs, rig and
persistence see exactly the files they saw at `61178d1`. No native code changed. A live editor build was therefore
not repeated: it could only reproduce phase 7's verified byte-identical result, and the protected `studio_photo`
needed no new write. The candidate itself writes the same files (same topology, same metadata schema plus
`multiview.silhouette`), so selecting it through the environment changes geometry values only.

Metadata: every profile build now records `multiview.silhouette` (the mode; for the phase-8 modes, also σ, ramp and
crop fade) next to the phase-7 `numerics` record (thread counts, library versions, per-solve status / cost /
optimality).

## L. Performance and safety

- Stage 2b solve: accepted term median 1.13 s (23 evaluations); candidate median 1.38 s (11 evaluations, dev) and
  18.7 s on the budget-stopped marble. The spline costs more per evaluation; the candidate needs fewer evaluations.
- Full builds (21 profile rows, 2 threads): accepted median 33.6 s, peak 1.59 GB; candidate median 34.5 s (max 52.1
  s, marble), peak 1.58 GB.
- Every build and probe ran alone under a 4 GB cap; no freeze or swap episode (the machine has no swap).
- Tests: `pytest tests/` (allowlist) 141 passed. The new `tests/test_profile_silhouette.py` has 15 tests: legacy
  expression, mode switch, C¹ continuity, derivative agreement, window switching, parse gaps, normal distance, steep
  segments, outlier attenuation, facing mirror, invalid contours, anatomical weights, crop fade, provenance, and a
  camera fit's convergence / perturbation stability. The tests tree hash was identical before and after the run.
  d958c38's safety allowlist is intact; the new module was added to it.
- Protected `studio_photo`: every file matches the phase-6 manifest (`recon_research/bench/p6/studio_photo_p6_start.sha256`).
  The content hash is unchanged from the start of the phase; nothing in the folder is newer than the session start.
- One mistake, caught and undone: the first probe run used a relative output path that resolved inside
  `CharacterCreator/bench/p8/` (16 new files). They were removed; the pre-existing ignored `bench/runs` content
  there was not touched.

## M. Ear and scan-detail diagnostic

Phase 7's editor build recorded `real_ears: real_ears.py exited 1; FLAME ears kept` and `scan_detail: scan wrap /
bake failed (not enough free memory (close other heavy apps)); photo-only skin kept`.

- **Real ears: asset resolution.** The log says `real_ears: ear research code not found at
  …/CharacterCreatorAssets/assets/external/ear_research/src (set CC_EAR_RESEARCH_SRC)`. `cc_paths.EAR_RESEARCH_SRC`
  defaults to `<assets>/external/ear_research/src`, which does not exist on this machine. The code is in
  `ear_realism_research/phase_er3_production/src` (`er1_common`, `er2_attach`, `aessm`, `aeshell`). On an isolated
  copy of a build, `real_ears.py` exits 1 with the default path. With `CC_EAR_RESEARCH_SRC` pointing at that folder
  it exits 0 (343 s, AE-SSM mean ear attached, 117 UV-chart fallback faces). No code defect: the fix is a
  configuration choice (set the variable, or link or copy the code into the assets tree). That is the user's asset
  layout decision and was not made here.
- **Scan detail: a deliberate memory refusal.** `safe_run.py` refuses to start (exit 75) when free memory is below
  its cap plus headroom (2600 MB + 800 MB). With the editor open on this 7.7 GB machine there was less. On the same
  isolated copy, with nothing else running, the wrap succeeded (28 s) and the bake succeeded (73 s, peak 2.0 GB,
  98 % of texels reached). Not a defect; the guard exists because uncapped bakes froze this machine. It was not
  weakened.

## N. Final verdict and Git status

**Verdict: PROFILE_SOLVER_RESEARCH_ONLY. The accepted baseline is retained as the default.**

- Question A (stability): answered. The cause is the integer-staircase contour linearly interpolated between rows,
  then the projected-row window. Smoothing the contour and fixing the per-vertex weights makes the solve converge
  and be insensitive to start and thread perturbations, on all dev rows and on all eval rows whose profile points
  are right.
- Question B (accuracy): not improved. Equal to the accepted term's expected value on consistent observations,
  worse where the automatic profile points are wrong. Measured against the accepted term's single reported solve,
  it fails all three pre-registered accuracy criteria.
- Question C (generalisation): no unseen subjects exist. On the previously observed eval identities, one of two
  people (Washington, through the marble bust) regresses.

The candidate stays available for research: `CC_PROFILE_SILHOUETTE=smooth_anat`.

Recommended next target: **a profile-point consistency gate plus a side-camera prior.** Check the automatic points'
anatomical order (pronasale most forward, subnasale behind and below it, ears behind the face and at eye-to-nose
height). Tie the side camera to the front camera (relative yaw near ±90° within the measured head turn; a pitch
prior from the same relation, section F). Then re-evaluate `smooth_anat` behind that gate on subjects not yet seen.
New scans are needed for that; the current seven have all been inspected.

Unresolved limitations:
- The accepted term's results depend on where its solve happens to stall. Phase 7's thread noise floor (0.015 mm
  per row) understates its real start-point noise: 0.03–0.06 mm GT spread per row, up to 1.8 mm of face change.
- Only one machine, one interpreter and one set of library builds.
- No real front + profile photo set exists. The protected `studio_photo` build is a scan render, so no real-photo
  evaluation was possible.

Reproduce (from `recon_research/`, one process at a time):

```bash
# exact-fidelity probe of the production Stage 2b objective (info: fidelity + solve; jac: kinks; perturb: stability)
systemd-run --user --scope -q -p MemoryMax=4G ../venv/bin/python src/p8_probe.py lincoln_volk L bench/p8/probe/X info,jac,perturb \
    CC_PROFILE_SILHOUETTE=row P8_EPS=1e-5,1e-3 P8_SEEDS=3 P8_GT=1
# same with the candidate
... CC_PROFILE_SILHOUETTE=smooth_anat CC_PROFILE_SIL_SIGMA=0.012 ...
# camera / shape ambiguity
... src/p8_probe.py lincoln_volk L bench/p8/probe/Y ambig CC_PROFILE_SILHOUETTE=smooth_anat
# full builds, scoring, comparison, thread spread
bench/p8/queue_dev_builds.sh; bench/p8/queue_eval.sh
../venv/bin/python src/p6_ablation_table.py bench/p8/ablation_p8.json B=p5G2,F=p8B
../venv/bin/python src/p8_eval.py bench/p8/ablation_p8.json F p8B
../venv/bin/python src/p8_threads.py
../venv/bin/python src/p8_expected.py smooth_anat SSL SSR SSLR LPL LPR LPLR VOL VOR VOLR MIR MILR
```

Git: branch `feature/deca-guided-face-detail`. One commit on top of `61178d1` with `pipeline/profile_silhouette.py`,
the `CC_PROFILE_SILHOUETTE` switch (`profile_gate.py`, `photo_to_character.py`; default unchanged), the tests, the
allowlist entry, this report, and doc notes. The user's `.gitignore` change stays unstaged. Nothing pushed or merged.
Research scripts and data stay in `recon_research/` (not in git).
