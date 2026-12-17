# Eye region, makeup and expression

## Status

**Not implemented this phase.** The prompt made both of the following optional:

- **Makeup layer (S4 eyeliner / lash darkening).** No separate makeup layer exists. S4's eye makeup stays baked into
  the projected skin texture around the eye, as before. No change was made, so nothing regressed and nothing improved.
- **Separate expression matching (S7 smiles).** Not implemented. Evaluation instead controls the expression: every
  evidence render is taken at the Neutral expression, and the fit records the mouth opening of every capture
  (`mouth_open`, inner-lip gap / IOD).

## What the evidence shows

- **Eyes.** The rendered eye is unchanged from the baseline: very dark irises, clean sclera. The eye shader now uses
  the calibrated display mapping, and a side-by-side crop of the baseline and current renders shows no difference.
- **S7's moustache and chin regions** are compared at a neutral mouth against a smiling photo. The smile stretches the
  moustache region horizontally and lifts the cheeks, so part of the remaining beard-coverage error in those regions
  is expression, not beard. A smile-matched comparison would separate the two. That needs FACS fitting to the photo,
  left for later work.

## Recommended next step

1. Estimate the photo's smile from the existing `expression_psi`, or from FACS fitting on the MediaPipe blendshapes.
2. Apply it only for comparison renders, never as the character's rest expression.
3. Add an eye-makeup layer (eyeliner and lash density) as its own UV mask, measured the way the facial-hair layer is:
   darkness against the subject's own lid skin, inside a lid-margin ROI. Keep it out of the skin albedo.
