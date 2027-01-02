# Skin shading: pre-integrated diffusion

## What changed

| | Legacy (baseline d52e2b1) | This branch (`render.skin_model preintegrated`, default) |
|---|---|---|
| Face diffuse | wrap lighting `(N.L + w)/(1 + w)` with a per-region `w` (0.06-0.50) plus a warm terminator tint | Penner & Borshukov pre-integrated sphere LUT, indexed by N.L and curvature |
| Body diffuse | wrap + tint in `body_skin.frag` | same LUT, curvature from the body's per-vertex attribute |
| Diffusion profile | none (wrap is a shape, not a profile) | d'Eon & Luebke six-Gaussian skin profile (GPU Gems 3, ch. 14), integrated on the CPU |
| Shadow edges | n/a (no shadows) | penumbra scatter: per-channel exponent keeps more red in partial shadow |
| Face / body consistency | two different wrap models | one LUT for both |

The LUT is 256 x 128 RGBA16F, 0-0.2 mm^-1 curvature (radius >= 5 mm). The body already built it
(cached in `cache/body/preintegrated_lut.zdcache`) but never sampled it; the face now shares the same cached data.
Face curvature comes from screen-space derivatives of the geometric normal and position, so it needs no new vertex
data. It is noisy at grazing angles, but the LUT changes slowly with curvature, so the noise does not show.

## Validation

The spec asked for three arms: existing, PBR without SSS, PBR with SSS. The renderer's arms map as follows.

- **existing**: legacy wrap, no shadows, legacy encoding. Matches the frozen baseline binary within the
  baseline's own launch-to-launch noise (`test_render_features.py`, three views: mean |d| 0.0036 / 0.0025 / 0.0082 vs
  noise 0.0114 / 0.0042 / 0.0040; the profile view's ratio is within the 1.5x + 0.02 allowance).
- **PBR without SSS**: the LUT's zero-curvature row is Lambert (native test: flat row within 0.03 of max(N.L, 0)).
  Planar regions under the LUT are therefore "PBR without SSS". The isolation renders below show it.
- **PBR with SSS**: the LUT at the surface's curvature, plus penumbra scatter.

Native tests (`render_features_test`): flat row equals Lambert within 0.03; values in [0, 1]; monotone in N.L;
red >= green >= blue past the terminator; the cache key is unchanged, so the body's cached LUT is reused.

Isolation on Girl, front, Studio Key (legacy / shadows only / LUT only / both), reviewed visually:
- The LUT alone darkens the face about 5-6 % in mean luma and raises saturation slightly. The legacy wrap's
  `w` of 0.32-0.50 on the nose and lips lit surfaces facing away from the light, which read as flat and over-bright under
  the nose; the LUT gives them the physical fall-off.
- The red band along a nose side under side light is present with shadows off and with penumbra scatter 0. It is the
  pre-integrated terminator at the LUT's curvature ceiling, not the penumbra term. Penumbra scatter 0.5 vs 1.0 is barely
  visible, so the default stays 1.0.
- Ears read warmer than in the baseline under front light. The ear's curvature is above the LUT ceiling, so the ear gets
  the strongest scatter the LUT holds. This is within what thin cartilage does, but a separate ear transmission term
  would be more faithful than clamping.

## Light spreading on screen (`render.skin_model scatter`: on for NVIDIA / AMD, off for Intel; `CC_SKIN_SPREAD=1` / `=0` forces it)

On 2026-12-31 a PC with an Intel HD 2000 froze on the first High frame with this effect. The cause is not known; the blur was then
rewritten without branches and has run only on the software renderer (`LIBGL_ALWAYS_SOFTWARE=1`). On a GTX 950M (2026-12-31) it costs nothing measurable: 153.0 against 152.8 FPS on the head and 202.1 against 201.5 on the
body, with p99 frame times within 0.1 ms. On the face it softens the shading around the nose, the eye sockets and the cheek. On a
whole body seen from a distance it barely changes the picture. It is therefore on by default for NVIDIA and AMD. Intel stays off
until an Intel GPU has been measured. Where it is off, the skin shaders compile to what they were before.

The LUT knows a sphere in full light. It cannot carry light sideways into a cast shadow, so a hard lamp left the shadow edge
black. `cc::rendering::renderSkinScatter` adds that for the key light, before the main draw:

1. Head, eyes, body and worn things are drawn at half size (a quarter of the pixels). Skin writes `N.L x soft shadow`; the rest only hides.
2. Two blur passes (separable subsurface scattering, Jimenez et al. 2015) with 15 taps each. The weights are the same d'Eon &
   Luebke profile, integrated per tap (`zdskin::scatterKernel`), so red spreads about 1.2 mm (RMS) and blue 0.2 mm. The step is in
   millimetres at any distance; a depth jump stops it.
3. `face_pbr.frag` and `body_skin.frag` read the result. Pores, folds and wrinkles return as the ratio of the detailed LUT to the
   smooth one, stronger in blue than in red. The ratio has a floor of 0.15 and a ceiling of 1.6. With 0.04 and 2.0, the ratio jumped
   between 0 and 2 from one skin cell to the next along the shadow edge. Close-ups of the hand showed those cells as bright-rimmed cracks. The highlight uses the unblurred shadow from the same picture.

The soft shadow (32 taps) is then computed at half size instead of at full size. Fill and rim light keep the LUT.
`scatter_width` scales the distances. The interactive tier's head shader does not use it.

## Hands, feet and nails

- Nail plates (`HandFootRig::buildNails`) are centred on the finger's measured width, straight along the finger and evenly arched
  across. The body shader gets their place (`uNail`) and draws the skin wall and groove round each plate.
- Cords and veins on the back of hand and foot are laid out for the whole limb. Per-finger zones gave stripes.
- Blood and pigment vary at about 4 cm and 8 mm (`mottling` scales both).

## Limits

- Neither the LUT nor the screen-space pass blurs albedo detail. Pores stay as sharp as the albedo; real skin softens them slightly.
- No IBL. The only fill is the hemisphere ambient term, so regions facing away from all three lights (under the nose,
  inside the nostrils) get darker than in a real studio with bounce. The legacy wrap partly hid this.
- The curvature ceiling (5 mm radius) under-represents nostril rims, ear helices and lid margins.
- Baked lighting in the albedo (see [../reconstruction/texture_detail.md](../reconstruction/texture_detail.md)) is lit
  again by the LUT. That is the main remaining photorealism limit for Girl.

## Body skin close up (2027-01-02)

In hand close-ups (0.3 m away, 30° field of view), the body skin looked like reptile scales. The medium relief layer reuses the
0.55 mm skin cells 3.7 times larger so that skin does not look flat at 1-2.5 m. Close up, those cells became 2 mm scales.
`body_skin.frag` now fades that layer out when a pixel covers less than about 0.3 mm, where the real-size cells
can be seen (`fwidth` of the rest position). The palm's heart, head and life lines were about 0.5 mm wide and read as scratches.
They are now 1.4-1.6 mm wide, soft-edged folds. Before and after close-ups: `artifacts/perf/body_skin/{before,after}`.
