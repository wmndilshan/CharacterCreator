# Identity reconstruction: final report

Branch `feature/multiview-identity-reconstruction`, based on `main` at `cbe058c`. Not pushed or merged.

## Verdict

**MEASURABLE_GEOMETRY_ADVANCE_WITH_LIMITATIONS**

On the independent evaluator, the new fitter measurably improves skull shape, profile contour and face outline:

* Profile error fell on 12 of 14 profile views.
* Cranium error fell on every view where it can be measured.
* Face outline error fell on 5 of 7 subjects.

These hold on a holdout subject (S7) that was added after the code was frozen. The reconstructed head stays fully
compatible with the rig: expressions, visemes, GLB export and save/reload all work.

Subjective likeness has **not** improved: 3,2,2,2,2,2 before and 3,2,2,2,2,2 (S7: 2) after. The gains are millimetres
of outline. They do not touch what dominates recognition here:

* rendered skin colour;
* eye region;
* hairstyle and hairline;
* facial hair.

The higher verdicts are therefore not justified. The method is not a pipeline-only change either: the geometry change
is real, measured independently, and gated per subject.

## What changed

| Area | Change | Where |
|---|---|---|
| Alignment | Profile views are parsed full-frame, so the parse box no longer crops the skull. The parse box is stored so outline points at a crop edge are rejected. Auto-alignment runs when no alignment folder is given. | `pipeline/prepare_photo_views.py`, `pipeline/photo_points.py`, `pipeline/photo_to_character.py` |
| Profile gate | A view is used as a profile only if one eye blob is visible; three-quarter views are refused rather than mis-fitted | `pipeline/fit_silhouette.py` `is_profile` |
| Face outline stage | Front face-edge targets from the skin parse; hair, ear and hat rows are skipped. Gated on outline error falling with landmark RMS ≤ 1.1× + 0.5 px. | `photo_to_character.py` stage 2a |
| Cranium stage | 8-parameter smooth deformation (width + 7 radial arc bumps behind the brow). Face, eye, nose and lips are pinned; weights are diffused, so there is no crease. Fitted jointly with the front camera against outline rays from front and profiles; rays ending in hair are one-sided hinges. Gated on cranium RMS < 0.9× with landmark RMS ≤ 1.1× + 0.5 px. | `photo_to_character.py` `CraniumDeform`, `fit_cranium` |
| Evaluation | Independent evaluator: re-detected landmarks, its own bounded profile camera, region statistics (mean / median / RMS / P90 / P95 / max, px and normalised), outline width, cranium rays, skull-out-of-hair | `tools/identity_eval.py` |
| Benchmark | baseline / mv / full variants per subject on identical alignment | `tools/recon_benchmark.py` |
| Editor | `hair.set_bald` typed op (real renderer switch, reported in studio state). The photo head is saved into the project bundle and restored on load. | `app/src/bridge_dispatch.inl`, `app/src/main.cpp`, `app/src/main_loop.inl` |
| Agent | `face.fit.inspect`, `face.fit.validate`, `face.fit.compare`, `hair.set_bald` | `agent/src/tools/catalog.ts` |
| Harness | Camera yaw verified before each capture (fixes repeated front captures) | `tools/subject_build_test.py` |

Topology, UVs, rig, FACS and expression blendshapes are untouched. The cranium deformation changes neutral vertex
positions only, and the first 5023 vertices remain FLAME's, so the existing transfer stays lossless.

## Results

The full table is in `docs/windows/SIX_SUBJECT_BENCHMARK.md`. In summary (baseline → full, lower is better):

| | S1 | S2 | S3 | S4 | S5 | S6 | S7 (holdout) |
|---|---|---|---|---|---|---|---|
| Face outline /IOD | 0.024 → **0.010** | 0.030 → 0.037 ✗ | 0.061 → **0.040** | 0.058 → **0.039** | 0.047 → **0.025** | 0.026 → **0.016** | 0.026 → 0.024 (stage gated off) |
| L profile /FH | 0.018 → **0.008** | 0.017 → **0.010** | 0.024 → **0.015** | 0.026 → **0.018** | 0.024 → **0.010** | 0.020 → **0.008** | 0.033 → **0.019** |
| R profile /FH | 0.013 → **0.006** | 0.015 → 0.022 ✗ | 0.017 → 0.016 | 0.018 → 0.023 ✗ | 0.026 → **0.011** | 0.021 → **0.007** | 0.027 → **0.015** |
| Cranium /FH (measurable side) | 0.022 → **0.008** (R) | – | – | 0.091 → **0.042** (R) | 0.058 → **0.008** (R) | 0.040/0.037 → **0.023/0.007** | 0.131 → **0.044** (L) |
| Front landmark RMS /IOD | 0.043 → 0.051 | 0.041 → 0.044 | 0.039 → 0.041 | 0.042 → 0.045 | 0.041 → 0.046 | 0.043 → 0.051 | 0.040 → 0.044 |
| Subjective 1–5 | 3 → 3 | 2 → 2 | 2 → 2 | 2 → 2 | 2 → 2 | 2 → 2 | – → 2 |

How to read the landmark row:

* Front landmark RMS rises 5–19%. This is the cost of fitting profiles, outline and skull together.
* Per the acceptance principle, landmark RMS alone does not decide acceptance in either direction.
* Every stage is gated: a stage that makes its own target worse, or raises landmark RMS beyond 1.1× + 0.5 px, is
  rejected, and the previous reconstruction is kept. On S7 the outline stage was rejected this way.

The **regressions** are S2's outline and S2/S4's right profiles. In each case hair hides much of the face edge or
profile. The fitter then fits a band that is too narrow or partial.

**The multi-view stage on its own is not safe.** Without the cranium stage:

* S6's skull got worse: 0.040 → 0.118;
* S5's skull pushed out through the hair: 0.146 FH.

Both are corrected only with the cranium stage, so the stages ship together.

## Per-subject acceptance (S1–S7)

All per-subject evidence is local (git-ignored), under `artifacts/recon/<S>/` and `artifacts/photo_*/`.

| # | Item | Status | Evidence (local) |
|---|---|---|---|
| 1 | Original reference views | ✓ all | `artifacts/photo_*/` (unmodified) |
| 2 | Previous baseline renders | ✓ S1–S6; S7 has baseline *fit* overlays only (it arrived after the baseline binary was replaced) | `artifacts/photo_*/test_baseline/`, `artifacts/recon/S7/baseline/eval/` |
| 3 | New fitted renders | ✓ all | `artifacts/photo_*/test/compare.png` |
| 4 | Landmark overlays | ✓ all | `artifacts/recon/<S>/full/eval/front.png` |
| 5 | Silhouette overlays | ✓ all | `artifacts/recon/<S>/full/crane_fit_*.png`, `eval/left.png`, `eval/right.png` |
| 6 | Region-specific error summaries | ✓ all | `artifacts/recon/<S>/full/eval.json` |
| 7 | Camera diagnostics | ✓ all | build meta `multiview` / `cranium` / `face_outline` blocks (`face.fit.inspect`) |
| 8 | Geometry validity | ✓ S6, S7 in the editor (7/7 each: expression, viseme, neutral restore, GLB, save/reload); all subjects pass the fitter's own gates and the synthetic tests | `tests/test_recon_integration.py`, `tests/test_reconstruction_fit.py` |
| 9 | Hairline / hairstyle report | ✗ qualitative only (below); no hairline fitting was implemented | comparison sheets |
| 10 | Final visual comparison | ✓ all | `artifacts/recon/S*_before_after.png`, `artifacts/photo_*/test/compare.png` |

## Readiness by area

| Area | Readiness | Basis |
|---|---|---|
| Camera estimation | **Improved, ready** | Joint front + profile cameras; the front camera is freed in the cranium stage. The evaluator fits its own bounded profile camera. Capture-angle verification is in the harness. |
| Landmarks | **Unchanged / slightly worse by design** | Front RMS +5–19%, gated. iBUG-68 from MediaPipe, re-detected by the evaluator. |
| Head shape (cranium) | **Improved, ready with limits** | Better on every measurable view. Unmeasurable under long hair, where hinge constraints only stop the skull from protruding. |
| Nose | **Partially improved** | Profile midline error (which includes the nose bridge and tip) fell; there is no nose-specific metric. |
| Eyes | **Not improved** | Pinned; no eye-region fitting or texture work. |
| Brows | **Not improved** | Pinned by the cranium stage (the brow line is excluded from the deformation). |
| Cheeks | **Improved on 5/7** | Face-outline width; worse on S2 (fringe). |
| Jaw | **Mixed** | The outline improved, but jaw landmark RMS rose 6–23%. |
| Chin | **Improved** | Profile contour error fell on 12/14 views. |
| Ears | **Unchanged** | FLAME ears (`--ears flame`). |
| Skin | **Not ready** | Albedo matches the photo cheek within ~3 L*. The *rendered* cheek is +3..+8 L* lighter, with chroma ×0.58–0.75 (ΔE76 8.7–11.8): the shared lighting path desaturates it. No global tint was added. |
| Hair | **Not ready** | Style specs are approximations. There is no hairline fitting and no tapered short-sides cut (S7 reads round), and S4's hairline is too high. |
| Multi-view consistency | **Improved, ready** | Profiles and skull are consistent with the front fit; three-quarter views are refused. |
| Rig compatibility | **Verified** | Topology, UV, FACS and blendshapes are unchanged. Expression, viseme and neutral restore were tested in the editor. |
| Animation | **Verified (facial)** | Expression and viseme deform the reconstructed head; neutral restores it within 0.01 mm. |
| GPU performance | **Not used** | The fit is CPU-only (24–42 s). The GTX 950M (sm_50, 2 GB) cannot run current differentiable rasterisers on Windows; this is assessed in `docs/reconstruction/RESEARCH.md` (no GPU fit was attempted). |
| Generalisation | **Indicated, small sample** | The S7 holdout behaves like the development set. Seven subjects is not a population. |
| Licensing | **Constrained** | FLAME is non-commercial. Only GLB mode 0 was exported (no research-mode FLAME geometry without explicit licence acknowledgement). DECA, EMOCA, MICA and photometric trackers were not added. |

## Holdout honesty

* S6 was the development subject for the cranium stage. S1–S5 were then used to find failure modes:
  * crop rejection;
  * the three-quarter gate;
  * skull-out-of-hair hinges;
  * the evaluator's own camera.

  These fixes were general, not per-subject. Even so, S1–S6 are development data.
* S7 was added after the fitter was frozen, and none of its parameters were changed. It is the only true holdout.
* The evaluator is independent of the fitter: separate landmark detection, separate camera, separate parse
  sampling. Its design was nevertheless refined while looking at S1–S6.

## Limitations (complete list)

1. **No likeness gain.** The subjective ratings are unchanged; see the verdict.
2. **Rendered skin is lighter and less red than the photo.** The albedo is correct. The loss is in the shared face
   shader's lighting path: blue-grey hemispheric ambient, ACES tonemapping and the output curve. Fixing it is a
   global look change for every character, and that was out of scope under the "no arbitrary global tint" rule.
3. **The photo's own beard and shadows bake into the skin texture**, for example the orange-brown smear around
   S7's mouth.
4. **Facial hair reads grey on pale skin.** The strands are near-black, but they are sub-pixel and sparse even at
   density 1.9 / thickness 1.5.
5. **Hairline and hairstyle are not fitted** to the photos. Styles are hand-written specs, and the hair builder has
   no tapered short-sides cut.
6. **No eye-makeup layer or eye-region texture correction** (S4).
7. **No de-lighting beyond the existing pipeline.** It was not evaluated separately.
8. **No residual (per-vertex) geometry.** The cranium deformation is the only non-PCA shape change; facial residuals
   were not justified by the measurements.
9. **`face.fit.configure`, `face.fit.start`, `face.fit.status`, `face.fit.cancel`, `face.fit.apply` were not
   implemented as separate ops.** Builds start, report status and apply through `photo.build_character` /
   `photo.status`. There is no mid-fit cancellation and no checkpoint/resume.
10. **Hair-covered regions remain unconstrained.** Cranium error cannot be measured under long hair, and hinges
    only bound it.
11. **The photo build is slower:** 180–210 s against 151–158 s at baseline.
12. **No live-AI verification.** The agent path was verified with a scripted model (e2e N), not an authenticated
    LLM.
13. **Seven subjects, one rater.**

## Verification run on this branch

| Suite | Result |
|---|---|
| `tests/test_reconstruction_fit.py` (synthetic fixtures with known answers) | 15/15 |
| `tests/test_internal_api.py` (includes bald checks) | 20/20 |
| `tests/test_recon_integration.py` S6 and S7 (build with sides, expression, viseme, neutral, GLB, save → reload in a new process) | 7/7 each |
| `tools/subject_build_test.py` S1–S7 | 7 × 6/6 |
| Agent unit tests | 4/4 |
| Agent e2e N (scripted model: build → status → face.fit.inspect → face.fit.validate → bald → restore) | 4/4 |
| `tests/test_photo_workflow.py` (single-photo build with scan detail, 5 captures) | pass (172 s build, scan reached 98%) |
| `tests/test_beard.py` | 9/9 |
| `tests/test_hair_builder.py` | 8/8 |
| `tests/test_manual_groom.py` | 14/14 |
| `tests/test_face_mesh.py` | 18/18 |
| `tests/test_animation.py` | 7/7 |
| `tests/test_garment.py` | 15/15 |
| Native `ctest` | 10/10 |

## Commits

```
60e512d feat(photo): multi-view identity fitting with face-outline and cranium stages
ae83b55 test(photo): independent identity evaluator, benchmark runner, synthetic fit tests
0ec00a9 feat(editor): hair.set_bald op and photo-head persistence in projects
cb50d64 feat(agent): face.fit inspect/validate/compare and hair.set_bald tools
e29ea39 test(photo): verify the camera reached each capture angle in subject_build_test
```

Documentation: `docs/reconstruction/{PIPELINE_REVIEW,RESEARCH,MULTIVIEW_FITTING,EVALUATION}.md`, this report, and
`SIX_SUBJECT_BENCHMARK.md`.
