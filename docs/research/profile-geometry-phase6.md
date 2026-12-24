# Phase 6: native profile workflow and profile / outline / cranium geometry

Branch `feature/deca-guided-face-detail`, starting from `e4782fb`. The native workflow (P0) is in sections A–D; the
geometry research (P1) is in sections E–M.

## A. Repository baseline

- HEAD `e4782fb`, branch `feature/deca-guided-face-detail`. The worktree held only the user's unstaged `.gitignore`
  change, which is kept unstaged.
- Protected artifact: `artifacts/photo_builds/studio_photo/` (21 files, the Washington plaster build from the
  phase-5 live test). Its SHA-256 manifest was taken at the start (`recon_research/bench/p6/`) and re-checked after
  every native test: unchanged. No build in this phase wrote there.
- Machine: Intel i5-2400 (4 threads), 7.7 GiB RAM, Intel integrated graphics, no CUDA. One heavy job at a time,
  memory-capped (`systemd-run MemoryMax`), BLAS threads 2 unless stated.

## B. Native UI defect

The dialog had three problems:
- **Clipped status.** The photo dialog opened at a fixed 530 × 286 px (`CharacterCreatorUI.cpp`,
  `ui.showPhotoModal` window). Its rows (two help lines, three path rows, gender) already fill that height. The
  status line and the Generate / Refine / Close buttons sit below, so after a build they were scrolled out of view.
  The phase-5 screenshot shows the status cut off and Generate hidden. The status was one `TextWrapped` string, so
  the reason could only be read by scrolling or resizing.
- **Blank profile slots.** After a build, `syncUiPhotoFields` (`main_loop.inl`) copies only the front photo into the
  dialog, from the landmark preview. Left and Right were never filled, whether the dialog or the bridge started the
  build. Pressing Generate again would therefore silently rebuild front-only. This was a UI synchronisation gap: the
  builder always received the right inputs (bridge `photo.build` → `launchPhotoTo3DWithLandmarks` →
  `runPhotoBuilderSync`).
- **No layout check.** `studio.get_ui_tree` lists controls, not wrapped text, so no test could see the status.

## C. Native UI correction

**Data.** `pipeline/profile_gate.py status()` writes `profile_status` (`cc_profile_status_v1`) to
`character_meta.json`. Per side it records:
- `status`: `used`, `left_out` or `not_used`;
- `step`: `pose_check`, `profile_outline`, `camera_check`, `fit_check` or `gate_off`;
- `reason`, the measured `value` and its `limit`, and the input `path`;
- plus `geometry`: `front_and_profiles` or `front_only`.

`summary()` is now derived from it and gives byte-identical text; it was checked on the saved Washington meta.

**Formatting.** `app/include/photo_status.hpp` `describePhotoResult(meta, inputs)` is pure and header-only. It
produces:
- a one-line headline ("3D Human built from photo - left used, right left out");
- detail lines: each profile's decision, a short reason, "Residual 1.378 x face height (allowed 0.30)", the geometry
  source, and the inputs, tagged "started by the assistant / bridge" or "loaded build";
- a full copy text that includes the raw builder summary and full paths.

It handles older metas (only `profile_summary`, split at top-level "; ", so nested reasons survive), refusals (short
in the headline, long in the details) and malformed fields, and never throws.

**Dialog** (`CharacterCreatorUI.cpp`):
- the height fits the content (`SetNextWindowSize(530, 0)`) and is re-fitted for 3 frames when a result arrives;
- the headline appears in green, or orange for a refusal (`photoStatusError`);
- the details sit in a bordered, wrapped child region. It is capped at 10.5 lines or 35 % of the editor height and
  scrolls beyond that;
- a "Copy details" button copies the full text;
- each frame records its geometry (`photoDialogLayout`: window, headline, details box, Generate button, scroll
  extents).

**Wiring** (`main.cpp`, `main_loop.inl`, `bridge_dispatch.inl`):
- the photo worker records the inputs it was given and who started it (`dialog`, or `agent` for bridge
  `photo.build`);
- completion and `--from-photo-meta` both use `describePhotoResult`;
- after a successful build, empty Left/Right slots are filled with the profiles actually used; a typed path is
  never replaced; loaded builds leave the slots alone;
- `photo.status` adds `profile_status` and `inputs` (with `source`);
- `studio.get_state photo` adds `status`, `fields`, `dialog` (layout) and `last_inputs`;
- `CC_PHOTO_BUILD_DIR` (tests only) redirects the editor's build folder away from `studio_photo`.

Front-only builds close the dialog as before and show no details box.

**Tests:**
- `tests/native/photo_status_test` (ctest `photo_status`, 33 checks): legacy and structured metas, long and multiple
  reasons, nested "; ", front-only from the dialog / loaded / bridge, short and long refusals, malformed metadata, gate
  off, right-only, both used. Mutation-checked: flattening the "; " split and dropping the residual line each fail it.
- `tests/test_photo_dialog.py` (native driver; see D).
- `pytest -q tests/`: 105 passed. The audit-hook probe imported the new driver with no side effects, and the source
  tree hash was unchanged.

## D. Native verification

**Fixture mode, no builder run.** `tests/test_photo_dialog.py`, 79/79 checks. Each fixture build is copied into the
driver's output directory and loaded with `--from-photo-meta`. The dialog is then opened from the Character menu,
like a user would. The checks read the editor's own state and the screenshot:

| Fixture | What it exercises | Result |
|---|---|---|
| `legacy` (read-only copy of the protected Washington build) | meta with only `profile_summary` | headline, 8 detail lines, box 176 px, no scrolling |
| `plaster_lr` (new CLI build) | structured status, left used / right left out | 9 lines, box 196 px, no scrolling |
| `mills_l` | the only profile left out → front-only geometry | "Residual 0.917 x face height (allowed 0.30)", "Geometry: front photo only" |
| `front` | front-only build | no details box; dialog 326 px tall with Generate visible |
| `plaster_lr_long` (synthetic long reasons) | scrolling | box capped at 226 px, scrolls 12 px internally; the dialog itself does not scroll |

The checks for every fixture:
- dialog window `scroll_max_y == 0`: nothing hidden at its fitted size;
- headline, details box and Generate button all inside the window, and the window inside the editor;
- headline above the details box, details box above Generate, with no overlap;
- every detail line present in the copy text;
- editable slots not overwritten by a loaded build.

![long details scroll inside a capped box](img/p6-dialog-long-details.png)

**Bridge mode: one real build, isolated.** `test_photo_dialog.py --bridge-build`, 22/22 checks. A bridge
`photo.build` of Washington plaster (front + left + right, cached prior) ran with `CC_PHOTO_BUILD_DIR` inside
`artifacts/tests/p6_bridge_build/`. The build took 53 s. The checks:
- written to the test folder; `studio_photo` hash unchanged;
- `photo.status.inputs` = the three paths with `source: agent`;
- `profile_status` and `profiles` equal the meta;
- the dialog opened with the result: headline, the decision lines, "Inputs (started by the assistant / bridge)";
- the empty Left/Right slots now show the inputs used;
- nothing hidden; head adopted with the editor vertex count equal to the OBJ; identity prior used.

![bridge-started build: decisions, reasons and inputs, all visible](img/p6-dialog-bridge-build.png)

**Reproducibility finding.** The editor starts the builder with the machine's default BLAS thread count (4 here).
The research builds and the phase-5 live test used 2. At 4 threads the Washington build differs from the 2-thread
build by up to 0.13 mm. The unexplainable right profile's residual is 4.559 instead of 1.378, because no camera fits
it and the rigid solve lands in a different minimum. It is rejected either way. A CLI build at 4 threads is
byte-identical to the editor's, so the cause is the thread count alone, not the editor path. The test checks
"residual above its limit", not the number. Pinning the builder's thread count would make editor builds match the
benchmark; that is noted as a follow-up and not changed here.

**Not observed:**
- the clipboard contents after "Copy details" (no clipboard reader in the harness);
- a front-only build started by clicking Generate (covered by the unit test and the loaded front-only fixture);
- a refusal shown in the new layout natively (unit-tested only: `--from-photo-meta` does not load an `ok=false`
  meta).

**Verdict (P0): NATIVE_PROFILE_UI_VERIFIED_WITH_LIMITATIONS.** The profile decisions, reasons, inputs and layout
were verified in the native editor, including one real bridge build. Three behaviours above were not observed
directly.

## E. Geometry protocol

- **Subjects.** Development: scanstore, lps, lincoln_volk, lincoln_mills. Lincoln Volk and Mills are life masks;
  Mills is bearded. Held out: keller, washington_plaster, washington_marble. Every design choice in this phase was
  made on development builds only.
- **Disclosure.** The held-out subjects are not blind for the outline question. Phase 5 measured the old outline
  stage on them, and ablation C below ran on all seven subjects before the candidate was designed. The candidate's
  thresholds were set without reading held-out numbers, but the reader should weigh the held-out results as
  "seen once before", not as a sealed test.
- **Builds.** Cached MICA prior per subject (`recon_research/bench/mica_cache`, the same deterministic prior as
  phase 5). Every run's meta records `identity_prior.used` and its SHA-256. The harness renames prior-less runs
  `_invalid` and the table scripts refuse them. `CC_PRIOR_YAW_GAIN=4`, jaw fitting and identity/expression
  separation unchanged. 2 BLAS threads, one build at a time, 4 GB cap. Each profile configuration (left, right,
  left + right) is one row; subject-level aggregation averages a subject's three rows first.
- **Metric.** Scan-to-FLAME surface distance (mm) after a 7-landmark similarity alignment refined by ICP on the
  scan's face samples (`p6_ablation_table.py`). Region masks on the scan (forehead above the brows; nose; central
  strip |x| ≤ 35 mm; lateral cheeks; jaw below the mouth line; chin), plus mean / median / p95, the focal error
  against the scan camera, the front landmark RMS, the prior departure and the max face displacement against the
  front-only build.
- **Stage dumps.** `CC_STAGE_DUMP=1` now also saves the parameter vector after each stage (`stage_q.npz`), so camera
  and shape can be traced per stage. Research only; off by default.

## F. Optimizer audit and hypotheses

Stage order in a profile build: 2 joint front fit → 2a front outline → 2d auxiliary views → 2b profile fit (gated)
→ 2c cranium (gated) → RBF detail. Findings from reading the code:
- The outline stage (2a) adds its edge term to `res_joint`, and an accepted outline **stays in every later stage**.
  The profile fit (2b) therefore fits the profile and the old outline correspondences together.
- 2a frees the whole front camera (scale, rotation, translation, focal) and all 50 shape coefficients. Its only
  acceptance test is "edge decreased, landmarks within 1.10× + 0.5 px". Nothing bounds where the face moves.
- The cranium stage (2c) also frees the front camera. Its deformation weight ramps to 1 within 3 cm above the brow
  line, so it reshapes the visible forehead from hair and cast-edge rays.

Hypotheses, each tested before any change:

| | Hypothesis | Test | Result |
|---|---|---|---|
| A | Outline targets are wrong (not the cheek contour) | overlay targets on GT projection | **true for Mills only** (beard, cast edge); right elsewhere |
| B | Contaminated contours make the outline harmful | edge residual before the fit vs harm | **supported**: volk 0.12, mills 0.13 × face height = the harmful ones |
| C | The outline harms through the camera (focal drift) | focal error per stage vs harm | **rejected**: focal moves (keller 0.012 → 0.084) without predicting harm |
| D | Stage order: the outline term persisting into 2b | C vs B per config | **supported**: left + right with outline is the worst combination |
| E | Shared-β coupling moves unobserved regions | per-region C − B | **supported**: lps forehead +0.30, chin +0.28 with no outline rows there |
| F | Cranium reshapes the forehead | D − B forehead | **supported**: harmful on every subject it changed |
| G | The Phase-5 gate rejects useful profiles | gate-off counterfactual | **not supported**: 1 marginal case (section J) |

## G. Ablations (Δ face mean vs front-only, mm; negative = better)

| Variant | Dev mean | Dev rows worse | Held-out mean | Held-out rows worse | Worst row |
|---|---|---|---|---|---|
| B: Phase-5 gate (accepted baseline) | −0.050 | 0/12 | −0.069 | 0/9 | +0.003 |
| C: B + front outline (old stage 2a) | +0.012 | 7/12 | −0.105 | 2/9 | +0.107 |
| D: B + cranium (forehead bound off) | +0.160 | 6/12 | +0.162 | 5/9 | +0.614 |
| E: B + outline + cranium | +0.163 | 8/12 | +0.053 | 2/9 | +0.707 |

A (front-only) is the reference. B is byte-identical to the phase-5 gate builds (checked on scanstore and keller).
Per region, C − B:
- **lps L-R:** forehead +0.30, chin +0.28. This is coupling into rows the outline does not observe.
- **volk:** jaw +0.43 to +0.71.
- **mills:** cheeks +0.57 to +0.63.
- **keller:** cheeks −0.12 to −0.17, chin −0.14.
- **plaster:** jaw −0.12 to −0.16.

The outline helps on real skin contours with little hair, and hurts on cast edges and beards, and through coupling.
On development data it never helps: scanstore +0.007, lps +0.037 (diagnosis on gate-off builds).

## H. Candidate F: anchored outline (`CC_PROFILE_OUTLINE=anchored`, off by default)

One correction, aimed at the mechanisms found in F/G. It is a new stage 2e in `photo_to_character.py`, after the
profile fit and before cranium:
- **Order.** It runs after 2b, and its term is not carried into later stages (fixes D).
- **Camera, expression and jaw frozen.** Only β moves (removes the camera path, C).
- **Unobserved regions anchored.** Forehead, nose, lips, eye region and the central strip (|x| < 30 mm) are held to
  the profile-fit shape by a per-vertex penalty. After the fit they must move ≤ 1 mm (the phase-5 cranium bound).
  This addresses E.
- **Observability gate.** An outline whose edge residual before the fit exceeds 0.10 × face height is left out, as
  an unexplained profile is (fixes B). The threshold lies between lps 0.071 (a real contour) and volk 0.12 /
  mills 0.13 (cast edge, beard); development values only.
- **Acceptance.** The edge residual decreases, front landmarks stay within 1.10× + 0.5 px, and the face moves ≤ 4 mm
  (the phase-5 candidate bounds).
- The decision is recorded in meta `face_outline.anchored` (`profile_gate.outline_observation`).

Development iterations, all on scanstore L:
1. A first version also kept `res_joint` in the objective. It raised the edge residual, because `res_joint` lacks the
   profile terms that set β in 2b and pulls β back toward the pre-profile optimum. It was replaced by
   edge + anchor + a β ridge.
2. The anchor weight was swept on the same build:
   - 0.2: the anchored regions moved 7.4 mm (rejected);
   - 8: the edge could not improve (rejected);
   - 2: frozen.

The design was frozen before any held-out build.

## I. Candidate results

Δ face mean (mm), F against B:

| | Rows accepted | F − B mean | Worst F − B | F − U mean | Rows worse than front-only |
|---|---|---|---|---|---|
| Development (12) | 2 (scanstore L, L-R) | +0.001 | +0.018 (scanstore L) | −0.049 | 0/12 |
| Held out (9) | 0 | 0.000 | 0.000 | −0.069 | 2/9 (marble, = B, +0.003) |

Subject level (F − U, mean of a subject's rows):

| Subject | F − U |
|---|---|
| scanstore | −0.021 |
| lps | −0.106 |
| volk | −0.024 |
| mills | −0.043 |
| keller | −0.177 |
| plaster | −0.032 |
| marble | +0.002 |

Every subject has the same value as under B, except scanstore (+0.006).

Accepted rows, per region (F − B):
- **scanstore L:** jaw +0.06, chin +0.07, cheeks 0.00.
- **scanstore L-R:** cheeks −0.03, chin +0.03.

Even on the cleanest development subject the contour moves the jaw and chin, not the cheeks.

Rejection reasons:
- **volk, mills (6):** observability, 0.125–0.145 × face height. These are the rows where the old stage did the
  most harm.
- **lps (3):** unobserved regions moved 1.36–1.50 mm.
- **keller (3):** face moved 4.75–4.90 mm (and anchored regions 1.07–1.09 mm).
- **plaster (3):** anchored regions moved 1.10–1.58 mm.
- **marble (2):** face moved 5.0 mm and anchored regions 1.86 mm.
- **marble R:** no profile was used, so no outline was tried.

Camera: unchanged by construction. The landmark RMS before and after stays within the bound (for example keller
13.7 → 14.1 px). Prior departure is unchanged in rejected rows.

**Conclusion.** On these data the face contour improves the geometry only through large, coupled shape changes that
also move the forehead, nose and central face. Once those are forbidden, the contour has nothing left to give. F is
safe, a strict superset of B's decisions, but it does not outperform B. Under the pre-registered rule the
baseline is retained.

## J. Runtime gate decisions against GT

`recon_research/src/p6_gate_eval.py` (evaluation only; the gates never see the scans). Tolerance 0.02 mm on the face
mean. Counterfactuals:
- profile: the gate-off build;
- cranium: D;
- outline: the old unconstrained outline stage C.

| Gate | Split | OK | Harmful accepted | Beneficial rejected |
|---|---|---|---|---|
| Profile, accepted views | dev / held | 11 / 7 | 0 / 0 | – |
| Profile, left-out views | dev / held | 2 / 1 | – | 0 / 1 |
| Cranium (rejected everywhere) | dev / held | 12 / 9 | 0 / 0 | 0 / 0 |
| Outline F | dev / held | 12 / 3 | 0 / 0 | 0 / 6 |

- **Profile beneficial-rejected (plaster R, −0.029 mm).** The gate-off counterfactual also includes the old outline and
  cranium stages, so this is an upper bound on what the right profile alone would have given. It is just over
  tolerance.
- **Outline beneficial-rejected (keller ×3, −0.07 to −0.10; plaster ×3, −0.03 to −0.04).** The counterfactual is the
  old stage, which the phase-5 gate already skips, not F's own rejected candidate. Its gain came through the motion F
  forbids (section I). No GT-informed threshold was introduced to recover it: doing so would tune on the held-out
  subjects.

## K. Native compatibility

- **Defaults are inert.** A default profile build (scanstore L-R) is byte-identical to B and to the phase-5 gate build
  (`flame_neutral.npy`). A default front-only build (keller) is byte-identical to `U_p5`. The meta differs only in
  paths and timings. With the option off, `face_outline` has no `anchored` key.
- **The editor reads only `profile_status` / `profile_summary`, both unchanged.** With the option on, the new key is
  extra meta that the native reader ignores.
- **Protected `studio_photo`.** No P1 build wrote there; the SHA-256 manifest was re-checked after the last build.
- **No native rebuild needed for P1.** No C++ changed after f475f2d.

## L. Tests and reproducibility

- `tests/test_profile_gate.py`: 23 tests. New this phase:
  - the outline option is off by default and the thresholds are frozen;
  - the development observability split (0.071 accepted, 0.12 rejected);
  - degenerate inputs are rejected.
- Full `pytest -q tests/`: 110 passed. The test-safety guard (d958c38) is unchanged.
- Reproduce, from `recon_research/`:
  - `src/run_variants.py ... --tag p6F --env CC_STAGE_DUMP=1 CC_PROFILE_OUTLINE=anchored`;
  - `src/p6_ablation_table.py bench/p6/ablation.json F=p6F`;
  - `src/p6_gate_eval.py bench/p6/ablation.json bench/p6/gate_eval.json`.
- Builds are bit-reproducible at a fixed BLAS thread count, and the research builds use 2. The editor does not pin it
  (section D): a follow-up, not changed here.

## M. Verdicts

- **UI: NATIVE_PROFILE_UI_VERIFIED_WITH_LIMITATIONS** (sections B–D, commit f475f2d).
- **Geometry: BASELINE_RETAINED.**
  - The phase-5 gate stays the accepted method: profiles gated, outline skipped in profile builds, cranium bounded at
    1 mm on the forehead.
  - The conflict was measured and explained by four mechanisms:
    - contaminated contours;
    - shared-β coupling into unobserved regions;
    - the outline term persisting into the profile fit;
    - cranium reshaping the forehead from hair rays.
  - The anchored outline removes all four, but on these data it gains nothing (dev +0.001 mm, held out 0.000).
  - It stays in the code as a documented research option, off by default, so the negative result can be reproduced.
- **Not shown:**
  - whether a better contour source (a parser that separates beard and cast edges from skin) would make the outline
    useful;
  - whether a profile-aware joint objective, rather than a sequential stage, would recover the held-out gain without
    the coupled motion.
