# Subject benchmark: photo → 3D head identity fidelity

Branch `feature/multiview-identity-reconstruction`. Six development subjects (S1–S6) plus one holdout (S7).
Subject photographs, renders and per-subject outputs stay local in `artifacts/` (git-ignored) and are never
committed or uploaded. Subjects are referred to by ID only.

## Subjects

| ID | Views | Notes |
|---|---|---|
| S1 | front, two profiles, back | man; wavy salt-and-pepper hair, stubble |
| S2 | front, two profiles, back | woman; short feathered hair with a fringe |
| S3 | front, two profiles, back | woman; short wavy hair, side part covering one face edge |
| S4 | front, two profiles, back | woman; long near-black waves, centre part; pale skin; eye makeup |
| S5 | front, two profiles, back | woman; long dark-brown waves |
| S6 | front, two profiles, back | man; bald, light stubble (the cranium stage was developed against this subject first) |
| S7 | front, two profiles, back | man; short curly black hair, short beard. **Holdout**: added after the fitter code was frozen; no parameter was tuned on it |

## Variants

`tools/recon_benchmark.py` runs each subject through three fitter variants on the same alignment. All variants use
`FB_PHOTO_AUTO_ALIGN=0`, `--ears flame` and `--scan-detail off`, so only the fitting stages differ.

* **baseline**: the fitter as merged on `main` (`cbe058c`).
* **mv**: camera-aware multi-view fitting (front + profile landmarks, midline contour), with `FB_CRANIUM_FIT=0` and `FB_FACE_OUTLINE_FIT=0`.
* **full**: mv plus the face-outline stage and the cranium stage, each with a closed-loop accept/reject gate.

## Metrics

All metrics come from `tools/identity_eval.py`. This evaluator is independent of the fitter: it re-detects
landmarks, re-parses the photos and fits its own bounded camera per profile. See
`docs/reconstruction/EVALUATION.md` for definitions.

Front-view metrics are normalised by inter-ocular distance (IOD). Profile metrics are normalised by face height (FH).
For every metric, lower is better.

| subject | variant | front lmk RMS /IOD | jaw RMS /IOD | face outline /IOD | width err % | L profile /FH | R profile /FH | L cranium /FH | R cranium /FH | L skull out of hair /FH | R skull out of hair /FH | fit s |
|---|---|---|---|---|---|---|---|---|---|---|---|---|
| S1 | baseline | 0.043 | 0.067 | 0.024 | -2.5 | 0.018 | 0.013 | 0.011 | 0.022 | 0.000 | 0.000 | 24 |
| S1 | mv | 0.048 | 0.077 | 0.036 | -5.5 | 0.006 | 0.005 | 0.007 | 0.011 | 0.000 | 0.009 | 27 |
| S1 | full | 0.051 | 0.082 | **0.010** | **-0.3** | **0.008** | **0.006** | 0.009 | **0.008** | 0.000 | 0.000 | 29 |
| S2 | baseline | 0.041 | 0.055 | 0.030 | +7.3 | 0.017 | 0.015 | - | - | 0.000 | 0.000 | 27 |
| S2 | mv | 0.044 | 0.060 | 0.044 | +10.6 | 0.009 | 0.022 | - | - | 0.000 | 0.000 | 30 |
| S2 | full | 0.044 | 0.061 | 0.037 ✗ | +9.0 ✗ | **0.010** | 0.022 ✗ | - | - | 0.000 | 0.000 | 33 |
| S3 | baseline | 0.039 | 0.054 | 0.061 | +16.4 | 0.024 | 0.017 | - | - | 0.000 | 0.000 | 27 |
| S3 | mv | 0.041 | 0.057 | 0.051 | +13.6 | 0.015 | 0.016 | - | - | 0.000 | 0.000 | 42 |
| S3 | full | 0.041 | 0.057 | **0.040** | **+10.7** | **0.015** | 0.016 | - | - | 0.000 | 0.000 | 40 |
| S4 | baseline | 0.042 | 0.058 | 0.058 | +14.1 | 0.026 | 0.018 | - | 0.091 | 0.000 | 0.000 | 26 |
| S4 | mv | 0.045 | 0.065 | 0.051 | +12.6 | 0.018 | 0.023 | - | 0.054 | 0.000 | 0.000 | 31 |
| S4 | full | 0.045 | 0.064 | **0.039** | **+9.5** | **0.018** | 0.023 ✗ | - | **0.042** | 0.000 | 0.000 | 32 |
| S5 | baseline | 0.041 | 0.057 | 0.047 | +13.3 | 0.024 | 0.026 | - | 0.058 | 0.000 | 0.000 | 27 |
| S5 | mv | 0.046 | 0.067 | 0.039 | +11.1 | 0.010 | 0.012 | - | 0.013 | 0.146 | 0.135 | 31 |
| S5 | full | 0.046 | 0.067 | **0.025** | **+7.0** | **0.010** | **0.011** | - | **0.008** | 0.000 | 0.000 | 32 |
| S6 | baseline | 0.043 | 0.064 | 0.026 | -0.1 | 0.020 | 0.021 | 0.040 | 0.037 | - | - | 25 |
| S6 | mv | 0.048 | 0.075 | 0.020 | -2.4 | 0.008 | 0.007 | 0.118 | 0.118 | - | - | 30 |
| S6 | full | 0.051 | 0.079 | **0.016** | -0.6 | **0.008** | **0.007** | **0.023** | **0.007** | - | - | 32 |
| S7 (holdout) | baseline | 0.040 | 0.057 | 0.026 | -1.4 | 0.033 | 0.027 | 0.131 | - | 0.000 | 0.000 | 29 |
| S7 (holdout) | mv | 0.044 | 0.064 | 0.023 | -2.2 | 0.019 | 0.015 | 0.057 | - | 0.004 | 0.001 | 34 |
| S7 (holdout) | full | 0.044 | 0.064 | 0.024 | -2.4 | **0.019** | **0.015** | **0.044** | - | 0.001 | 0.000 | 31 |

**Bold** marks a full-variant improvement over baseline. ✗ marks a regression. A dash means the metric is not
measurable: the region is covered by hair, or there are too few skin rays.

### Reading the table

* **Profiles improved for every subject on at least one side.** 12 of 14 profile measurements improved, typically
  by 40–65%. The two regressions are S2 R (0.015 → 0.022) and S4 R (0.018 → 0.023); in both, hair partly
  occludes the right profile.
* **Cranium shape improved wherever it is measurable.**
  * S4 R: 0.091 → 0.042.
  * S5 R: 0.058 → 0.008.
  * S6: 0.040 / 0.037 → 0.023 / 0.007.
  * S7 L: 0.131 → 0.044.

  The multi-view stage alone made S6 worse (0.118) and pushed S5's skull out through the hair (0.146). The cranium
  stage fixes both, so it is not optional.
* **The front face outline improved for 5 of 7 subjects:** S1 0.024 → 0.010, S3 0.061 → 0.040, S4 0.058 → 0.039,
  S5 0.047 → 0.025, S6 0.026 → 0.016.
  * S2 is worse: 0.030 → 0.037, and width error +7.3% → +9.0%. Its fringe and feathered sides hide much of the
    face edge, so the stage fits a narrower band.
  * On S7 the outline gate rejected the outline stage. The small change shown (0.026 → 0.024) comes from the
    multi-view stage.
* **Front landmark RMS rises by 5–19% for all subjects.** This trade is expected: landmarks were previously fitted
  alone, and the shape now has to satisfy profiles, outline and cranium as well. The closed-loop gates cap the rise
  at 1.1× + 0.5 px per stage.
  * Per the task rule, a candidate is **not** accepted just because landmark RMS falls.
  * Likewise, a landmark RMS rise alone is not treated as a regression when silhouette, profile and cranium errors
    fall by much more.
* **The S7 holdout behaves like the development set.** Profiles improved 42–44%, the cranium improved 66%, and one
  stage was correctly rejected by its gate. Nothing was tuned on S7.

## Editor runs (`tools/subject_build_test.py`)

Each subject is built in the real editor from its photos through the bridge, then styled from a per-subject spec
with typed ops only. The harness then captures front, both profiles and back, and assembles a photo/render
comparison sheet.

| subject | checks | photo build | whole run | notes |
|---|---|---|---|---|
| S1 | 6/6 | 180 s | 246 s | |
| S2 | 6/6 | 184 s | 250 s | |
| S3 | 6/6 | 187 s | 255 s | |
| S4 | 6/6 | 210 s | 282 s | |
| S5 | 6/6 | 203 s | 276 s | |
| S6 | 6/6 | 188 s | 248 s | bald via the typed `hair.set_bald` op (previously a UI click) |
| S7 | 6/6 | 196 s | 260 s | captures 3/4 used to repeat the front view; fixed by verifying the camera yaw before each capture |

The whole run also includes editor start (9–13 s), styling (20–30 s) and four captures (~26 s).
The baseline photo build took 151–158 s. The added time is the cranium and outline stages plus a second
auto-alignment pass. Offline fit time without scan detail is 24–42 s per subject; see the table above.

## Subjective likeness (1–5)

These are a single rater's judgements from the comparison sheets, not a panel. They are reported because the task
asks for them, and because they disagree with the geometry numbers.

| | S1 | S2 | S3 | S4 | S5 | S6 | S7 |
|---|---|---|---|---|---|---|---|
| baseline | 3 | 2 | 2 | 2 | 2 | 2 | – |
| full | 3 | 2 | 2 | 2 | 2 | 2 (skull shape visibly closer) | 2 |

**Likeness is unchanged.** The measured geometry gains are real but small in absolute terms: a few millimetres of
skull and jaw outline. Recognition is dominated by things this branch did not solve:

* Rendered skin is pale and desaturated relative to the photo, while the albedo itself matches; see the final report.
* Hairstyles are approximated: no tapered short-sides cut (S7), and the hairline is too high (S4).
* Eye-region detail is generic, including S4's eye makeup.
* Facial hair renders as sparse dark strands over pale skin, so it reads grey (S7).

## Reproducing

```
.venv/Scripts/python.exe tools/recon_benchmark.py <subject dirs...>        # fits + evaluates, writes artifacts/recon/benchmark.{json,md}
.venv/Scripts/python.exe tools/recon_benchmark.py --rescore                # re-evaluate existing fits only
.venv/Scripts/python.exe tools/subject_build_test.py <subject dir> <spec>  # editor build + styling + captures
.venv/Scripts/python.exe tests/test_recon_integration.py <subject dir> <gender> <out dir>
```
