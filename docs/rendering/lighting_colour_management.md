# Lighting and colour management of the character renderer

## The path from texture to pixel

```text
skin atlas PNG (sRGB) --GL_SRGB8_ALPHA8 upload--> hardware sRGB decode --> linear albedo
                                                                         |
   key / fill / rim directional lights (linear RGB, LightingConfig) -----+--> per-light BRDF (linear)
   key-light shadow map (PCSS) ------------------------------------------+     skin: pre-integrated LUT (linear)
   hemisphere ambient x AO x hair-light-volume ---------------------------+
                                                                         v
                                                         ACES filmic fit (Narkowicz), per shader
                                                                         v
                                                  output encoding (OETF) --> 8-bit sRGB framebuffer --> PNG capture
```

All lighting is computed in linear light. Albedo textures are decoded by the hardware (`Texture.cpp` uploads them as
`GL_SRGB8_ALPHA8`). The eye shader samples the same kind of texture. Normal, roughness, mask and LUT textures are
linear (`GL_RGBA8` / `GL_RGBA16F`). No shader applies a second decode to a hardware-decoded texture.

`garment.frag` decodes its sRGB uniform colours in the shader with pow(2.2), which is correct for uniforms. The
framebuffer is not `GL_FRAMEBUFFER_SRGB`. Every shader writes encoded values itself, so nothing encodes twice.

## Output encoding: audit and fix

Before this work, each shader family encoded with its own curve. Compared with the exact sRGB OETF on 8-bit output
(computed over 100,001 samples):

| Shader | Curve | Max deviation from sRGB | At 18 % grey | At 1 % (deep shadow) |
|---|---|---|---|---|
| `face_pbr.frag` (head) | pow(x, 1/2.2) | 8.6/255 at x = 0.002 | −0.7 | +6.0 |
| `body_skin.frag`, `garment.frag`, `face_pbr_fast.frag` | sqrt(x)·(1.135 − 0.135·sqrt(x)) | 6.3/255 | −1.1 | +3.1 |
| `eye_pbr.frag` | mix(sqrt x, x^¼, 0.157) | 11.5/255 | −0.4 | +8.7 |

The head and the body curves differ by up to **2.9/255 at 1.4 % linear**, which is deep shadow.

That did not matter while nothing cast a shadow onto the neck. With the key-light shadow map, the chin's shadow
crosses the face/body weld. There, 3 levels out of about 20 is a 15 % brightness step along the seam.

`cc_lighting.glsl` now provides one `ccLinearToSrgb()`, the IEC 61966-2-1 piecewise curve. Head, eyes, body skin and
garments use it when `uOutputSrgb = 1`:
- Default on: `render.colour output=srgb`, Render tab → *Exact sRGB output*.
- Off restores each shader's legacy curve exactly.

## Key-light shadow softness

The key light's shadow uses PCSS: the penumbra radius is the blocker-to-receiver distance times `light_size` (the tan of
the key's angular half-size; default 0.10, about a 0.3 m box at 1.5 m). The first version capped the radius at 24
shadow-map texels. Because the shadow map follows the camera framing, a texel is 0.07 mm in a nose close-up and 0.6 mm at
full body, so the same nose shadow was about eight times sharper in the close-up than in a wide shot. In the close-up it
showed as a hard, streaky band beside the nose.

The cap is now a world-space radius, `max_penumbra_mm` (default 3 mm), bounded by a 64-texel kernel ceiling. Isolation
renders of Girl's nose (Studio Key, same session settings) compared four variants:

| Cap | Nose shadow on the lip |
|---|---|
| 24 texels (old) | hard edge, streaks |
| 2 mm | soft, clearly readable |
| 3 mm | soft, readable; chosen |
| 6 mm | washed out (blur wider than the shadow) |

With a 3 mm cap, `light_size` above about 0.10 changes little at portrait distances, because the cap dominates.

## Still open

- **Exposure.** Only the body has a scalar exposure (`BodyLook::exposure`). Filament's photometric exposure
  (EV100 = log2(N²/t) − log2(S/100), exposure = 1/(1.2·2^EV100)) would make light intensities physical. It needs
  every light preset re-expressed in physical units, which was not done.
- **White balance.** Light presets carry colour tints. There is no camera white-balance step.
- **Image-based lighting / HDR environments.** None, and no licensed HDR environment is in the repository. The
  "outdoor HDR" capture of the test plan is SKIPPED, not imitated with a tinted directional light.
- **Hair shaders.** The strand shaders (`fbh_strand*.frag`) keep their own output encoding. They were left untouched
  so the merged grooming work does not regress. Hair over skin is blended in its own pass.
- **Tone mapping.** Every shader applies ACES independently (forward rendering, no HDR target). Moving to one
  post-process tone map needs an RGBA16F scene target and is part of the deferred screen-space SSS refactor.

## Lighting presets for evaluation

`tests/render_matrix.py` uses fixed presets, so before/after renders are comparable:
- `studio`: "Studio Key". Key at azimuth 32°, elevation 28°.
- `side`: "Dramatic Rim". Key at azimuth −68°, elevation 22°, low fill.
- `raking`: "Raking Light" (called "Neutral Daylight" before 2026-12-27; that name is now a soft daylight). Key at azimuth 52°, elevation 18°, low ambient.
- `back`: "Studio Key" with the whole rig rotated 180° (`render.light_rig yaw_deg=180`).

These are **presentation and inspection lights**. They make shape and material defects visible. They are not
calibrated to the lighting of the source photographs, so a good-looking render under them is no evidence of identity
accuracy. Identity is measured separately with landmarks (see `docs/reconstruction/identity_fidelity.md`).
