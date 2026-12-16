# Evaluating a reconstruction

## Independent evaluator: `tools/identity_eval.py`

```
python tools/identity_eval.py <build_dir> <align_dir> [--json out.json] [--no-overlays]
```

The evaluator never reuses the fitter's residuals:

- it re-detects the front landmarks;
- it projects and rasterises the fitted FLAME mesh itself, one convex fill per triangle;
- for each profile it fits its own rigid orthographic camera to the profile points and the face profile contour.

The cranium is not used for that alignment, so the skull error is measured after a face-only alignment.

### Metrics

| Group | Metric | Normalised by |
|---|---|---|
| Front landmarks | mean / median / RMS / P90 / P95 / max, all points and per region (jaw, brows, nose, eyes, mouth) | outer-eye-corner distance (IOD) |
| Front outline | lateral skin-edge error per row, eye line → above the chin, rows next to hair or ears skipped; signed width error % | IOD |
| Profile | profile-point residual, profile contour error (glabella → menton) | nasion–menton height (FH) |
| Cranium (skin) | outline error along rays from the tragus, above the brows, where the outline is skin; needs ≥ 5 such rays | FH |
| Cranium (hair) | how far the model skull pokes **out of** the hair outline. Inside is not an error, since the skull is unseen. | FH |

Overlays go to `<build_dir>/eval/{front,left,right}.png`:

- photo mask green, model blue;
- landmark pairs;
- cranium rays (red for skin, orange for hair).

### Limits (honest reading)

- **Same detector family.** Front landmarks come from MediaPipe, which the fitter also uses, so they are not an
  independent ground truth. The outline and cranium metrics come from BiSeNet parsing, which is only partly
  independent of the fitter's silhouette targets: the same parser feeds both. A model can therefore look better on
  these numbers by overfitting the parser. The visual comparison in the editor and the subjective rating remain
  necessary. Do not accept a candidate on landmark RMS alone.
- **No hold-out views per subject.** Each subject has four photos and all three non-back views are used for fitting. The
  back view is not used by either the fitter or the evaluator. A strict hold-out would need a fifth view.
- **Not metric.** Errors are relative to the subject's own face size, not millimetres. No calibrated cameras exist.

## Benchmark: `tools/recon_benchmark.py`

```
python tools/recon_benchmark.py <work_dir> NAME=SUBJECT_DIR:GENDER [...] [--variants baseline,mv,full]
```

Per subject it observes the photos once (cached in `<work_dir>/<NAME>/align`). It then fits each variant:

- **baseline:** the old bridge path;
- **mv:** the multi-view stage only;
- **full:** multi-view plus face outline plus cranium.

Every variant is scored with the evaluator. Results go to `<work_dir>/benchmark.{json,md}`, with step timings. Subject
photos are never copied into the repository: `artifacts/` is git-ignored.

## Agent ops

| Op | What it does |
|---|---|
| `face.fit.inspect` | the last build's fitter report (stages, gates, side views used) |
| `face.fit.validate` | runs the evaluator on a build |
| `face.fit.compare` | per-metric before/after verdict between two scored builds. "Better" means no metric got clearly worse. |

Starting a build is `photo.build_character`, then `photo.status`. A build cannot be cancelled once it has started. The
pipeline keeps the previous stage's result whenever a gate rejects a stage. The `face.fit.*` tools load with the agent's
`photo` tool group, so a photo request can reach them without loading the face-editing group.

## Synthetic tests

`tests/test_reconstruction_fit.py` (no photos, no editor) checks:

- ray and edge targets, including crop-border and off-frame rejection;
- that the skull reshaping never moves the 68 landmarks or the face, and is crease-free;
- that a known reshaping is recovered from its own rendered outline.

The FLAME parts skip cleanly when the restricted model is not installed.
