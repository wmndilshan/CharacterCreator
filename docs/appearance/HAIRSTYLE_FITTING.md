# Hairstyle fitting

The editor's starting hairstyle is chosen from the subject's photos, using general region parameters, and then refined
against renders. There is no per-subject preset and no S7-specific style.

## Baseline problem

- The photo build took the hairstyle from a style hint (`hair_style_hint`). That hint was built for long hair, so a
  short-haired photo still got a ponytail session style.
- In the previous phase the per-subject renders were **hand-styled**: `subject_build_test.py` applied hand-written
  `scratch_hair` fields and colours per subject. Those renders are not an automatic baseline. The comparison sheets show
  them only for reference.
- The groom had a single length per region and a uniform shell offset. It could not represent short tapered sides with
  a curly top.

## Region model (StyleSpec)

New fields, with defaults that reproduce the previous groom exactly:

| Field | Range | Effect |
|---|---|---|
| `taper` | 0–1 | Sides and back run down to clipper length below the taper line. |
| `taperHeightDeg` | −30–40 | Height of the taper line, as elevation above the ear. |
| `sideVolume` | 0–2 | Shell offset / volume over the sides and back. |
| `crownVolume` | 0–2 | Shell offset / volume over the crown, independent of the sides. |
| `shortCurlDamping` | 0–1 | Curls shorter than about 1.5 periods lie flat instead of forming coils. |
| `curlRadiusScale` | 0.3–2.5 | Curl radius. |

These work together with the existing `lengthTopCm/SideCm/BackCm`, `curlPattern`, `hairlineOffsetMm`, `bulk` and the
bangs fields. A short-tapered-sides / curly-top cut is therefore a parameter set in the general model. Any subject can
receive it, and every field stays editable in the Hair panel and through `hair.set_region`.

The length floor is 0.5 cm when `taper > 0` and 0.8 cm otherwise, so the existing presets are unchanged.

## Photo measurements

`pipeline/hair_analysis.py` uses BiSeNet hair/skin labels with MediaPipe landmarks; all values are in IOD units.

- **Front:**
  - hairline height and curve (see HAIRLINE_RECONSTRUCTION.md);
  - crown height `top_h`;
  - temple and top widths;
  - `bald`;
  - `curl_coherence`: structure-tensor orientation coherence inside the hair mask. Straight hair is coherent; coils are
    not.
- **Sides:**
  - `back_ext`: hair behind the ear;
  - `top_ext`: hair above the skull;
  - `nape_low`: the lowest hair below the ear bottom, over the skin-box height.

The same functions measure renders. `tools/appearance/hair_score.py` compares hair quantities only. It never sees the
face shape, skin or beard, so the fit cannot trade hair error against identity.

## Starting groom (`hair_init`)

| Step | Rule |
|---|---|
| Length class | short if `nape_low < 0.22` and `back_ext < 0.8`; medium if `nape_low < 0.45`; long otherwise. |
| Curl | `curl = clip((0.85 − coherence)/0.30, 0, 1)`, `curlPattern = 1 + 2.3·curl`. |
| Fringe | `hairline_h < 0.30 IOD` and not short. |
| Short | Base `curly_top` (curl > 0.6) or `side_part`. Top length `2 + 12·top_ext` cm, sides 2 cm, back 2.5 cm, taper 0.5, crown volume from the top width, side volume 0.5, short-curl damping `0.8·curl`. |
| Medium | Base `bob_bangs`. Length `16 + 40·(nape − 0.22)` cm, clamped to 16–30; bulk from the top width. |
| Long | Base `long_curly` (curl > 0.6) or `long_straight_layered`. Length `30 + 40·(nape − 0.45)` cm, clamped to 30–55. |
| Bald photo | Hair hidden (`showHair = false`, the same state as `hair.set_bald`). |

The base preset is applied first; the measured fields then override it. The style hint wins only for the long class,
where its finer categories (braids, buns) carry information the silhouette does not.

| Subject | class | curl coherence | fringe | base |
|---|---|---:|---|---|
| S1 | short | 0.75 | no | side_part |
| S2 | medium | 0.68 | yes | bob_bangs |
| S3 | medium | 0.84 | no | bob_bangs |
| S4 | long | 0.90 | no | long_straight_layered |
| S5 | long | 0.86 | no | long_straight_layered |
| S6 | bald | – | – | hidden |
| S7 | short | 0.53 | no | curly_top |

These are tested in `tests/test_appearance.py`: the length classes, fringe only on S2, S7 curly and tapered, and S1 not
curly.

## Fit (analysis by synthesis)

`tools/appearance_fit.py`, hair stage:

- **Renders:** the front view and one side view at the reconstruction camera.
- **Objective:** the `hair_score.py` total. Weighted absolute differences, each divided by a scale:
  - front: hairline height 1.5, hairline curve 0.5, crown height 1.0, temple width 0.8, top width 1.0;
  - side: back extent 0.8, top extent 1.0, nape 0.5.
- **Search:** coordinate descent over, in order:
  - top length, crown volume, side length, taper, side volume;
  - hairline offset (±3 mm steps, within ±12 mm);
  - back length, curl pattern.

  A step is kept only if the total drops by more than 0.01. Every candidate, rejected ones included, is stored in the
  history with its terms and the `mouth_open` measurement.
- **Fixed:** camera, face shape, skin and beard. "The optimizer must not shift the camera to compensate for an incorrect
  hairstyle" and "must not change head shape to match hair volume".
- **Hair colour stage:** it follows the silhouette stage.
  - It renders the front view and matches two values against the photo, both relative to the subject's own cheek:
    `ln(Y_hair/Y_cheek)` (bisection on eumelanin) and `ln(R/B)` (±0.4 pheomelanin).
  - `highlightFraction` is set to 0 during the match.
  - The photo-side colour estimators are biased dark for light hair (S2 reads eumelanin ≈ 3.2), so the render is matched
    instead of trusting the estimator.

## Editor and agent

- **Bridge `hair.set_region`:** takes `top`, `sides` (with `taper` and `taper_height_deg`), `back`, `curl`, `part`,
  `hairline_mm`, `nape_mm`, `density`, `root_lift` and `bulk`. Values are range-checked, an out-of-range value is
  rejected, and each call is one undo step.
- **Agent tools:**
  - `hair.inspect_hairline`: photo against render measurements;
  - `hair.fit_silhouette`: runs the measured comparison; the edits stay ordinary `hair.set_region` calls;
  - `hair.set_bald`: kept.
- **Persistence:** save/reload stores the StyleSpec, new fields included. The GLB export carries the groom exactly as it
  exports the other styles.

## Limits

- One side view is rendered per candidate. Asymmetric cuts are measured from both photo sides but fitted
  symmetrically.
- Silhouettes cannot tell a tight curly top from a short straight top of the same height. Curl comes from the texture
  coherence prior and the `curlPattern` step.
- Parting and fine texture (waves, layers) are not in the score.
