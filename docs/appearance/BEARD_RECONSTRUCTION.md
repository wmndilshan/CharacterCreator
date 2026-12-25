# Beard reconstruction

The facial hair seen in the photo becomes the strand beard in the editor. It is not painted into the skin texture.
Detection is described in FACIAL_HAIR_SEGMENTATION.md; this document covers the path from detection to the rendered
strands.

## Baseline problem

Before this phase:

- The beard pixels were baked into the skin albedo. Dark stubble became a grey-brown tint on the skin, and no strands
  were placed.
- The strand beard (`FBBeardRenderer`) was turned on by hand per subject. It used anatomical zones only (moustache, chin,
  jaw, cheek line), so its coverage did not follow the photo.

## Layers

`pipeline/photo_to_character.py` writes three images next to the skin texture:

| File | Content |
|---|---|
| `skin_albedo` | Skin only. Facial-hair pixels are taken out of the photo projection with `keep *= clip(1 − 2.5·score)`. Those texels are filled from the subject's own nearest clean observed skin, using multi-scale normalised convolution. The lips are kept out of the fill sources, so a removed moustache does not turn into a brown ring. |
| `beard_coverage.png` | UV coverage map, 0–1. It is projected from the photo coverage through the same triangle warp as the skin, and smoothed to about 2 mm. When the full-face skin has a shaved version, `photo_beard.coverage` replaces it: the map is then how much darker the photographed skin is than the skin under it, which also covers the jaw, the sideburns and under the chin. |
| `skin_provenance.png` | R = skin observed in the photo; G = skin inferred under facial hair; B = not observed (base skin). |

### Texels the front camera never saw

The front camera never sees the area under the jaw or behind the jaw angle. Unobserved does not mean clean-shaven, so:

- coverage there continues from the nearest observed texels (σ = 22 texels, a reach of about 7 mm);
- these texels are recorded as **inferred** in the provenance map, not as measured;
- observed texels keep their measured value, including clean cheeks.

Before this rule, S7 rendered with a bare band under the jaw.

## Photo coverage to follicle weight

`FBBeardRenderer::setCoverageMap` samples the map at each skin triangle. Coverage c is apparent coverage, which depends on
both density and length. It becomes a follicle weight with Beer–Lambert inversion:

```
w = −ln(1 − c) / 0.9163      (0.9163 = −ln(0.4); full nominal density at c = 0.6; clamped 0..1.5)
```

Properties of this mapping:

- **Light stubble stays light.** For S6, c ≈ 0.14 gives w ≈ 0.17. The density stays sparse; it is not raised
  indiscriminately.
- **Dense beards are not capped by the old zone weight.** S7's moustache and chin reach w ≈ 1.3.
- **The zones still apply.** The anatomical envelope (`zoneWeightP` with every zone at 1 and `cheekLineMm ≥ 12`) keeps
  strands off the lips, nostrils and eyes even where the map has noise. The final weight is
  `mix(zoneWeight, mapWeight, photoCoverage)`. The `photoCoverage` slider (0–1) blends between pure zones and the photo
  map, and the zone sliders act as gates.

One loader detail: stb's vertical-flip flag is global, and `Texture.cpp` sets it on. The coverage map is loaded with
the flip off and the flag is then restored. Before this, covered triangles landed at eye level.

## Parameters taken from the photo

`applyPhotoFacialHair` in `main.cpp` reads the `facial_hair` block of the photo-build metadata and sets:

- `enabled`, `photoCoverage = 1`, all zones 1, `jawBand 0`, `cheekLine 12`;
- `lengthMm`: from the coverage–length prior (FACIAL_HAIR_SEGMENTATION.md);
- `eumelanin` and `pheomelanin`: from the darkest quartile of beard pixels, converted with the strand renderer's own
  melanin model;
- `grayFraction`: from the grey-pixel share. S1 measures 0.27; S7 and S6 measure 0.

The source is recorded in `gResearch.beardPhotoSource`. Saving a project copies the PNGs and rewrites their paths, so a
reloaded project restores the same beard.

## Why the beard looked grey

There were two causes:

1. **The display mapping** desaturated dark brown strands toward neutral grey. This is fixed by the hue-preserving tone map
   (SKIN_COLOUR_CALIBRATION.md).
2. **The under-hair shadow pass** used to alpha-blend a dark grey over the skin. That lifted dark skin toward grey and
   greyed light skin. It is now multiplicative:
   - blend: `glBlendFuncSeparate(GL_DST_COLOR, GL_ZERO, GL_ZERO, GL_ONE)`;
   - tint: `T = pow(exp(−σ·0.6), 1/2.2)`.

   Skin under the beard darkens in its own hue.

S1's salt-and-pepper look comes from the measured grey fraction, which mixes unpigmented strands into the pigmented ones.
There is no global grey tint.

## Fitting (analysis by synthesis)

`tools/appearance_fit.py` runs the beard stage as follows:

- It searches only `density` and `lengthMm`.
- It renders the front view and measures it with **the same** `facial_hair.py` code as the photo.
- It minimises the mean absolute difference over the six regions (moustache, chin, L/R jaw, L/R cheek).

Constraints:

- Skin albedo is never a variable in this stage. "The optimizer must not darken facial skin to compensate for missing
  beard strands."
- The camera is fixed by the reconstruction.
- An expression change fails the capture. Neutral expression is enforced, and `mouth_open` is recorded for every
  capture.

Results are in SEVEN_SUBJECT_APPEARANCE_BENCHMARK.md.

## Editor and agent

- **Editor:** the Hair → Beard panel has a `Photo coverage` slider. Undo, save/reload and the GLB beard export all work
  through the existing beard state.
- **Agent tools:**
  - `beard.inspect`: coverage per region, photo source and hair count;
  - `beard.from_photo`: reapplies the photo layer;
  - `beard.set` / `beard.zone`: these now include `photoCoverage`.

## Limits

- Only the front view is observed. The jaw underside is inferred, and the provenance map says so.
- Each strand has one colour per follicle. Individual grey strands in S1 are placed at random, not at the positions seen
  in the photo.
- Neck stubble below the jaw line is not modelled, because the zone envelope stops at the jaw band.
