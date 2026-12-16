# Facial-hair segmentation

`pipeline/facial_hair.py` measures facial hair on the front photo. The same code measures renders, so the beard fit
compares like with like.

## Why not a segmentation network

- **BiSeNet face parser** (Photo Workspace, already in use): labels S7's beard as skin (1). Long hair is 17; there is
  no beard class.
- **MediaPipe selfie multiclass segmenter** (`selfie_multiclass_256x256.tflite`, Apache 2.0, kept outside Git):
  tested on all seven subjects. Its hair class covers scalp hair only; beards come out as face skin.
- No permissively licensed beard segmenter of reasonable size was available. A large model would add a dependency for
  one class, so the detector is image-based and calibrated on the subject's own clean skin.

## Score per pixel

Each pixel gets `score = max(darkness, grey) × texture`, where:

- **darkness**: how far L* falls below the subject's own clean upper-cheek skin (median of the 15–85 % band, two
  0.10·IOD discs below the eyes). Using the subject's own skin makes the cue independent of skin tone.
- **grey**: desaturation relative to the same skin reference, which catches grey and white hairs that are not darker
  than the skin.
- **texture**: a gate. It is the median-filtered |difference of Gaussians| at strand scale over a ~0.065·IOD window, so
  a single edge (lip line, jaw shadow, nasolabial fold) drops out and only the dense small-scale texture of hair
  remains. The absolute floor is `max(1.6 × skin texture, 1.0 L*)`.

## Region of interest

- **Included**: the anatomical lower face plus sideburn strips.
- **Excluded**: lips and mouth interior, nostrils (dilated 0.09·IOD), nasolabial lines, and everything outside the
  face outline.
- **BiSeNet restriction**: labels {1 skin, 14 neck}, eroded by 0.06·IOD so the hairline and collar never count.
- **Removed earlier**: a "very dark" bypass of the texture gate. It caught under-jaw shadow on S6.

## Outputs

- **coverage**: score blurred with σ = 0.035·IOD, inside the ROI.
- **regions**: mean coverage in landmark hulls for the moustache, chin, left/right jaw and left/right cheek.
- **colour**: median linear RGB of the darkest quartile of pixels with score > 0.6. Sub-pixel strands mix with skin,
  so the median of all hair pixels is too light. The pipeline converts it to eumelanin/pheomelanin with the strand
  renderer's own melanin model (`melanin_from_colour`).
- **grey_fraction**: share of hair pixels with C* < 0.45 × skin C* **and** L* > 0.55 × skin L*. Near-black hair is
  achromatic too, so the lightness bound is absolute (relative to the clean skin), not relative to the darkest hair.
- **detected**: the highest region coverage is ≥ 0.10.

## Seven-subject check (front photos)

| Subject | detected | peak region | coverage mean | grey fraction | length estimate |
|---|---|---:|---:|---:|---:|
| S1 | yes | moustache 0.50 | 0.19 | 0.17 → grey 0.27 | 5.7 mm |
| S2 | no | 0.03 | 0.009 | – | – |
| S3 | no | 0.08 | 0.052 | – | – |
| S4 | no | 0.07 | 0.038 | – | – |
| S5 | no | 0.05 | 0.039 | – | – |
| S6 | yes | moustache 0.15 | 0.05 | 0.0 | 1.3 mm (light stubble) |
| S7 | yes | moustache 0.70 | 0.43 | 0.00 | 9.7 mm |

All four female subjects measure ≤ 0.08 in every region, so the 0.10 threshold has a small margin. S3's 0.078 is the
closest; it comes from shading around the mouth corners.

## Length estimate

Stubble cannot hide the skin, so the densest region's apparent coverage bounds the length. The estimate is
interpolated from the peak coverage:

- 0.10 → 0.8 mm
- 0.20 → 1.8 mm
- 0.35 → 3.5 mm
- 0.55 → 6.5 mm
- 0.80 → 12 mm

This is a prior. The beard fit then adjusts length and density against the render's own measured coverage.

## Limits

- Front photo only, so the area under the jaw is not observed. The UV map extrapolates into it and marks it as
  inferred (see BEARD_RECONSTRUCTION.md).
- Heavy shadow under a strong top light would raise the darkness cue. The texture gate is the safeguard, but it has
  not been tested under such lighting.
- Calibrated on seven subjects. Thresholds are not validated beyond them, so generalisation is unverified.

Tests: `tests/test_appearance.py` (facial hair section) runs the seven local photos when present and skips otherwise.
