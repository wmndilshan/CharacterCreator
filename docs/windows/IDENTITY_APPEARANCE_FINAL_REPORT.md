# Identity-aware appearance reconstruction: final report

## Branch

- **Branch:** `feature/identity-appearance-reconstruction`. Not pushed and not merged.
- **Dependency:** the branch was created from `b608e83`, the tip of the unmerged `feature/multiview-identity-reconstruction`
  branch. Merge that branch first, or merge both together.

**Commits in this phase:**

| Commit | Change |
|---|---|
| `4afaf04` | feat(render): hue-preserving display mapping and colour debug stages |
| `79dc659` | feat(photo): facial-hair layer from the photo drives the strand beard |
| `1729246` | feat(hair): region hairstyle fields, photo hair measurement and hair.set_region |
| `72c8b90` | feat(agent): appearance tools for skin, beard and hair evidence and edits |
| `0192c2b` | feat(hair): automatic starting groom for every length class from the photos |
| `7ad8161` | fix(editor): undo covers the full hair spec and the beard; projects re-save and keep hair visibility |
| `3c13d4c` | perf(beard): report strand count and CPU time per beard rebuild; GPU budget measured |
| `10cb13e` | feat(appearance): analysis-by-synthesis appearance fit, independent evaluation and tests |
| `1702d0c` | fix(render): the legacy display mapping also reaches the scalp hair shaders |
| `9695d00` | test: run render_features, capture, groom_expr and the appearance agent e2e on Windows again |
| (last commit) | docs: appearance phase documentation and final report |

## Verdict

**MEASURABLE_APPEARANCE_ADVANCE_WITH_LIMITATIONS**

**What improved, measured independently on all seven subjects:**

- **Skin colour.** Mean ΔE00 against the photo fell from 7.60 to 3.60, and every subject improved. Under Studio Key, the
  controlled A/B (only the display mapping switched) took the hue error from 12.2° to 1.7°.
- **Facial hair.** It is now a layer of its own, measured on the photo. It drives the strand beard and is no longer
  painted into the skin.
- **Hairstyle.** It starts from measured, general region parameters, and a gated fit then improves every non-bald
  subject's silhouette score.
- **Geometry** is bit-identical to the previous phase.

**Why the higher verdicts are not justified:**

- **Hair against the hand-styled previous renders:** better for four subjects (S2, S3, S5, S7), worse for two (S1, S4).
- **Beard:** improved only for S7. S1's light grey beard and S6's 1 mm stubble render too faint. Their fit could not
  move, because the render-side measurement does not respond to them.
- **S1's grey scalp hair** renders brown.
- **Not implemented:** the eye-makeup layer and expression matching (optional in the brief).
- **Recognisability:** by the assessor's own visual check, none of the seven renders would yet be taken for the person
  in the photo.

The geometry phase already showed that pipeline completion and millimetre gains do not make likeness. This phase moves
the dominant appearance cues, skin colour most of all, but not far enough for a "visual likeness" claim.

## Results (details in SEVEN_SUBJECT_APPEARANCE_BENCHMARK.md)

| | S1 | S2 | S3 | S4 | S5 | S6 | S7 |
|---|---|---|---|---|---|---|---|
| Skin ΔE00, previous → now | 7.79 → **3.15** | 11.02 → **2.16** | 6.27 → **3.52** | 5.83 → **5.05** | 6.47 → **4.80** | 7.60 → **2.99** | 8.23 → **3.56** |
| Beard error, previous¹ → now | 0.078 → 0.184 ✗ | off | off | off | off | 0.046 → 0.083 ✗ | 0.191 → **0.133** |
| Hair score, previous¹ → now | 0.93 → 1.25 ✗ | 2.20 → **1.25** | 2.64 → **1.47** | 1.37 → 1.73 ✗ | 1.71 → **1.24** | bald (correct) | 1.60 → **1.42** |
| Hair score, automatic start → fitted | 1.68 → 1.30 | 1.85 → 1.09 | 2.08 → 1.49 | 2.79 → 1.81 | 2.53 → 1.32 | – | 1.75 → 1.42 |
| Geometry vertex change | 0.000 mm | 0.000 | 0.000 | 0.000 | 0.000 | 0.000 | 0.000 |

¹ The previous phase's renders were **hand-styled** by `subject_build_test.py`: written hair fields and colours, and
hand-set beards. They are a manual reference, not an automatic baseline. Against the automatic start, the fit improved
every searched hair stage. It also improved S7's beard; S1 and S6 did not move.

**S7 is not a holdout in this phase.** It was used during development of the facial-hair and short-hair work, as the
brief specified.

## What was done

**Skin colour** (SKIN_COLOUR_CALIBRATION.md)

- **Audit:** a full colour-chain audit with editor debug stages for albedo, graded albedo, irradiance, pre-tone-map
  and specular, measured stage by stage.
- **Cause:** a per-channel ACES curve rotated skin hue by +8..+18° and removed 7–35 % of its chroma.
- **Fix:** the curve now runs on the largest channel and scales RGB together; greys are unchanged. It applies to every
  character shader. It is not a global tint.
- **Validation:** seven subjects under three lights.

**Facial hair** (FACIAL_HAIR_SEGMENTATION.md, BEARD_RECONSTRUCTION.md)

- **Detector:** a photo detector calibrated on each subject's own clean skin. It uses darkness or greyness, gated by
  strand texture. Women's false positives stay ≤ 0.08 in every region.
- **Layering:** a UV coverage map and colour, length and grey estimates drive `FBBeardRenderer` through a
  Beer–Lambert follicle weight. The beard is removed from the skin albedo, and a provenance map marks the result as
  observed, inferred under hair, or unobserved.
- **Grey-beard fix:** the multiplicative under-hair pass replaces the grey alpha overlay, together with the
  display-mapping fix.

**Hairstyle** (HAIRLINE_RECONSTRUCTION.md, HAIRSTYLE_FITTING.md)

- **Region model:** taper, taper height, side and crown volume, short-curl damping. These are general fields, not an
  S7 style.
- **Photo measurements:** hairline height and shape, crown height and widths, back/top/nape extent, curl coherence.
- **`hair_init`:** a short/medium/long class, curl and fringe from the photos.
- **Gated fit** of lengths, volumes, taper, hairline offset and curl, then a render-matched hair colour stage.
  `hair.set_bald` is kept, and a bald photo uses it automatically.

**Optimisation and evaluation** (OPTIMIZATION.md, PHOTO_RENDER_EVALUATION.md)

- **Stages:** beard, hair and hair colour each have their own objective and parameters. Skin is measured only.
- **Fixed:** camera, face shape and skin are never variables.
- **Records:** neutral expression is enforced and the mouth gap is recorded on every capture. Every candidate is kept
  with its score terms.
- **Evaluation:** photo and render are always measured by the same code, so the evaluator is independent of the fit.

**Editor integration**

- Every fitted quantity is a real renderer parameter, editable in the Hair and Beard panels and through the bridge.
- This phase found and fixed two pre-existing bugs (the "Also fixed" section below).
- `tests/test_appearance_editor.py` covers save/reload with beard map and groom, undo, and GLB export (mode 0).

**Agent**

- **Tools added:** `hair.set_region`, `hair.inspect_hairline`, `hair.fit_silhouette`, `beard.inspect`,
  `beard.from_photo`, `skin.inspect_colour`, `skin.set_display_mapping`, `appearance.inspect`. Each calls real editor
  functionality.
- **Scripted e2e test O** drives them through the real AgentRunner and editor, and checks the editor state afterwards.

## Also fixed (found by the new tests)

- **Undo** restored only a fixed subset of hair fields and no beard state. It reported success but changed nothing for
  region edits or beard edits.
- **Project save** into an existing project failed on Windows: MinGW GCC 12 `copy_file` ignores `overwrite_existing`.
  A reload then silently kept the previous character.
- **Hair visibility** (`hair.set_bald`) was not saved in projects.
- **The legacy tone-map switch** did not reach the scalp hair shaders. This phase introduced that bug, and fixed it
  before the end of the phase.

## Tests

**Builds.** The suites ran on the `7ad8161`–`10cb13e` build. `1702d0c` changes one translation unit: it sets the hair
legacy tone-map uniform, which only matters when the legacy mapping is selected. test_render_features and the shader
A/B below ran on the `1702d0c` build. All runs were on the GTX 950M laptop. Logs are under `artifacts/appearance/regression/`
and `artifacts/tests/regression/` (local).

| Suite | Result |
|---|---|
| `tests/test_appearance.py` (offline, new) | 35/35 |
| `tests/test_appearance_editor.py` (native editor, new) | 16/16 |
| `tests/test_reconstruction_fit.py` | 15/15 |
| `tests/run_all.py`: timeline_math, platform, manual_groom, internal_api, animation_ui, face_mesh ×2, feature_editor, animation, previews, accessories, pose_hd, garment, hair_builder, manual_groom_e2e, groom_expression_e2e | PASS, 16 suites |
| `run_all` groom_expr | PASS once the runner recognised its verdict line; it had been reported as ERROR |
| `run_all` studio | ERROR in the batch (bridge TIMEOUT waiting for the assistant), then **PASS 23/23** run on its own |
| `run_all` capture | ERROR: CONTROL_CLIPPED, because the test clicked a style below the grid fold. With the test fixed: **PASS 12/12** |
| `test_beard.py` | PASS |
| `test_rig_cache.py` | PASS |
| `test_recon_integration.py` S6 and S7 | 7/7 each |
| `test_photo_workflow.py` | PASS |
| `test_photo_workspace.py` (S7 observation copy) | 7/7 |
| `test_garment.py` (in the batch and on its own) | 15/15 |
| `test_render_features.py` | 17/20. The three **legacy-parity** checks fail: **pre-existing, not from this phase** (see below) |
| `test_assistant_launch.py` | **Not run.** It reads `/proc`, which is Linux-only; it was never ported to Windows |
| Agent `npm test` | 4/4 |
| Agent e2e O (new; scripted planner, real editor, S7 photos) | 5/5 |

**Why the render_features legacy-parity failure is pre-existing.**

1. The check compares the legacy render path against a frozen `d52e2b1` binary. That binary had been aborting at
   startup on the v2 preview index since `9350227`, so the check had not actually run since then. It runs again now.
2. With every legacy switch set, this branch's shaders and `b608e83`'s shaders render the face5 scene identically on the
   same binary: mean |d| 0.003–0.006, which is run-to-run noise.
3. The remaining difference from `d52e2b1` is confined to the scalp hair and brows, with skin identical. It matches
   `474bc24 fix(hair): perceptual melanin absorption so browns render brown`, which was merged before this branch.

The threshold was left unchanged. Re-freezing the baseline is the owner's decision.

**Test changes.** No geometry or rendering threshold was weakened. The changes:

- the project-save check is stricter: the bundle must be rewritten;
- render_features pins the legacy tone map in its legacy modes and isolates the old binary from the new preview index;
- capture scrolls to a clipped control instead of clicking it blind;
- the runner recognises one more native verdict line.

## Live model

**Live DeepSeek evaluation: BLOCKED.** `DEEPSEEK_API_KEY` was not available in this session's environment. The agent
results above come from the deterministic `ScriptedModel` (provider "scripted", `live=false`). They prove the tools and
the editor path, not live model reasoning.

## Performance (APPEARANCE_GPU_PERFORMANCE.md)

- **Hardware path:** GTX 950M, OpenGL 3.3, no compute shaders.
- **Calibrated tone map:** no measurable cost.
- **Photo beard:** +0.12 to 0.23 ms per frame.
- **Beard rebuild:** 68–86 ms, on parameter change only.
- **Fit:** an offline build step of 71–467 s per subject.

## Readiness by area

| Area | State |
|---|---|
| Skin colour pipeline | **Ready.** Measured fix on all 7 subjects and 3 lights. Residual: S4/S5 too dark by 4–6 L*; Golden Hour still 7 ΔE00. |
| Facial-hair layer (detection, UV map, provenance, no skin contamination) | **Ready** for dark beards (S7). |
| Beard fitting | **Partial.** Works for dark beards. Light/grey beards and 1 mm stubble render too faint to measure (S1, S6). Needs an isolated beard measurement pass. |
| Region hairstyle model + `hair.set_region` | **Ready.** Undo, save/reload and agent tool verified. |
| Automatic hairstyle start + silhouette fit | **Partial.** Improves every subject from its start. Loses to hand-styling on S1 and S4. Tight-curl vs wave texture is not distinguished. |
| Hair colour fit | **Partial.** Luminance and warmth match; grey scalp hair is not modelled (S1). |
| Hairline | **Ready** as measurement and gated offset. No pixel-driven roots. Fringe handled. |
| Eye makeup layer | **Not implemented** (optional). |
| Expression-matched comparison | **Not implemented.** Expression is controlled at Neutral instead. |
| Geometry preservation | **Verified.** Bit-identical refits on all 7 subjects. |
| Editor integration (undo, save/reload, GLB) | **Ready** after the fixes above. |
| Agent tools | **Ready** with a scripted planner; live-model use is **BLOCKED** by missing credentials. |
| GTX 950M performance | **Ready.** |

## Privacy

- Subject photos, renders, sheets, fit histories and private evaluation data stay under the git-ignored `artifacts/`.
- No image left the machine, and no external service was called.
- The comparison sheets are local only: `artifacts/appearance/sheets/sheet_v4.jpg`.
