# Photo-to-render appearance evaluation

The evaluator compares the subject's photo with a render of the character using the **same measurement code on both
images**. It never reads the optimiser's internal state, so it is independent of the fit. All images stay local, under
git-ignored `artifacts/`.

| Area | Measure | Code |
|---|---|---|
| Skin colour | Four regions (cheeks, forehead, nose) from MediaPipe landmarks, restricted to BiSeNet skin/nose labels. Each region uses its 10–90 % luminance band and the median in linear light, then exact sRGB → CIELAB (D65). Reports dL*, dC*, chroma ratio, hue-angle difference, dE76 and CIEDE2000. | `tools/appearance_eval.py skin`, `pipeline/appearance_lab.py` |
| Facial hair | Per-region coverage (moustache, chin, left/right jaw, left/right cheek) and grey fraction from the facial-hair detector. Error is the mean absolute region difference. | `pipeline/facial_hair.py` |
| Hair | Hairline height and curve, crown height, temple and top widths (front), back/top extent and nape (side). Error is the weighted, normalised absolute difference; a bald mismatch is rejected outright. | `pipeline/hair_analysis.py`, `tools/appearance/hair_score.py` |
| Expression control | Inner-lip gap / IOD on every evidence capture. Captures with the mouth open are flagged, not scored as likeness. | `tools/appearance_fit.py mouth_open` |

## Fairness rules

- **Camera.** Renders use a fixed portrait camera (yaw 0, 0.55 m, 30° FOV) for skin and beard, and fixed front/side
  cameras (0.7 m, 34°) for hair. The fit cannot move the camera.
- **Normalisation.** Photo and render are normalised by their own IOD (front) or skin-box height (side), so framing
  differences between photo and render cancel.
- **Isolation.** Skin regions never include beard or hair pixels: the cheek discs sit below the eyes, above any beard
  line on these subjects.
- **Expression.** Evaluation renders are taken at the Neutral expression. S7 smiles in the photo, so mouth-adjacent
  beard regions (moustache, chin) carry an expression error that geometry cannot remove. This is documented per
  subject, not hidden.
- **What counts as likeness.** Geometry metrics are kept separate (`tools/identity_eval.py`, previous phase). A
  geometry gain is never reported as appearance likeness.

## Known limits

- The skin regions measure colour, not texture (pores, specular micro-detail).
- The hair score sees outline quantities only: two different styles with the same outline score the same.
- BiSeNet's hair label on a render depends on the hair looking like hair. Curly strand clumps parse well; very thin
  stubble on the scalp does not.
- Seven subjects only. S7 is not a holdout in this phase, so generalisation is unverified.
