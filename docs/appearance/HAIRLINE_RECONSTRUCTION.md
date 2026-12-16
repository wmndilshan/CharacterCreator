# Hairline reconstruction

The hairline is measured on the photo and fitted against renders that use the same measurement. Roots are never placed
from image pixels.

## Measurement (`pipeline/hair_analysis.py front_metrics`)

All values are in IOD units, from MediaPipe landmarks and BiSeNet hair (17) / skin (1) labels:

- `hairline_h`: brow top to the lowest hair pixel of the hair run reaching down from above. Median over 15 columns of
  the central forehead (±0.25 IOD).
- `hairline_temple`: the same over the outer eye corners.
- `hairline_curve` = temple − centre. Positive means receding corners.
- `bald`: hair area above the brows < 0.16 IOD².

| Subject | hairline_h | hairline_curve | Note |
|---|---:|---:|---|
| S1 | 0.67 | −0.02 | |
| S2 | 0.12 | +0.07 | the fringe covers the forehead: a fringe, not a low hairline |
| S3 | 0.65 | −0.26 | hair falls over the temples |
| S4 | 0.62 | −0.07 | |
| S5 | 0.60 | −0.21 | |
| S6 | – | – | bald |
| S7 | 0.44 | −0.13 | low hairline with the top swept up |

## Fitting

`hairlineOffsetMm` is one of the hair-fit parameters, searched in ±3 mm steps within ±12 mm. Its effect is judged by the
render's own `hairline_h`, together with the other silhouette terms. Safeguards:

- **No pixel-driven roots.** The offset moves the existing scalp follicle boundary. Roots are never grown on the
  forehead to cover dark pixels.
- **No global raise.** Each subject is fitted on its own measurement. A step is kept only if the whole silhouette score
  improves. A fringe (S2) moves the measured hairline without the follicles moving, and the score then prefers the
  fringe parameters to a lowered hairline.
- **Bald subjects** (S6) are never searched.

## Limits

- Front view only. The temple measurement uses the outer eye corners as anchors, so a strongly receding M-shape beyond
  them is not seen.
- Curly hair at the hairline (S7) makes the lowest hair pixel noisy; the column median absorbs most of it.
- When hair falls over the forehead (fringe), the follicle hairline cannot be observed. That is reported as a fringe,
  not fitted as a hairline.
