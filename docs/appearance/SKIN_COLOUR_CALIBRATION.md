# Skin colour calibration

## Colour chain (audited)

1. **Albedo.** The photo-projected `skin.png` is uploaded as `GL_SRGB8_ALPHA8`, so the hardware decodes it to linear.
2. **Grading.** The skin atlas preset and melanin/brightness grading in `face_pbr.frag` change the albedo; the debug
   stage 30 shows the graded albedo, unlit.
3. **Lighting.** Light rig L0 ("Studio Key"): key 2.65·(1, .96, .92) at az 32° / el 28°, fill 0.85·(0.76, 0.84, 0.98),
   rim 1.15, and a blue-grey hemispheric ambient ×0.34. A front-facing cheek receives about (0.80, 0.78, 0.78);
   debug stage 31 shows the irradiance on white ×0.5.
4. **Scene-referred colour.** Debug stage 32 shows it clamped, before tone mapping.
5. **Tone mapping.** Narkowicz ACES.
6. **Display encoding.** Exact sRGB OETF (`uOutputSrgb`).

Exposure is correct: a 0.18 grey card renders at L* ≈ 51.

## Cause of the hue / chroma error

Step 5 ran per channel. For skin, red sits on the curve's shoulder while green and blue are still on the steep part,
so red is compressed against them. The result: chroma ×0.65–0.93 and hue rotated +8..+18° toward yellow on every
subject. An offline emulator (`tools/appearance/tonemap_emu.py`, photo as albedo, L0 rig) reproduces the measured
shifts.

### Measured stage by stage in the editor (S7, Studio Key)

`tools/appearance/skin_calibration.py --stages all` captures every debug stage and measures the same four skin regions
(cheeks, forehead, nose; means shown). Photo reference: L* 73.1, C* 28.7, h 55.3°.

| Stage | Legacy tone map: L* / C* / h° | Calibrated: L* / C* / h° |
|---|---|---|
| Albedo (stage 7, unlit) | 71.8 / 30.8 / 55.4 | 72.0 / 30.8 / 55.9 |
| Graded albedo (stage 30) | 72.3 / 31.7 / 55.6 | 72.5 / 31.7 / 55.9 |
| Irradiance on white (stage 31) | 72.2 / 1.7 / – | 72.3 / 1.7 / – |
| Pre-tone-map (stage 32, clamped) | 64.8 / 29.4 / 55.2 | 65.0 / 29.2 / 55.3 |
| Specular only | 2.8 / 0.3 / – | 2.8 / 0.2 / – |
| **Final** | **76.2 / 24.7 / 69.5** | **69.9 / 32.6 / 54.1** |

What the stages show:

- The albedo, the grading and the lighting all keep the photo's hue within 1°. The irradiance is neutral (C* 1.7).
- Only the display mapping moved the colour. It rotated hue +14° and dropped chroma by 16 %.
- With the calibrated mapping the final hue is 54.1°, 1.2° from the photo. Two errors remain:
  - L* is 3 too dark on the cheeks; that comes from the lighting rig and shading, and is not a colour fault;
  - chroma is about 10 % high.

Raw data: `artifacts/appearance/calib_stages/calib.json` (local).

## Fix: hue-preserving display mapping (`cc_lighting.glsl ccToneMap`)

- **Curve on the largest channel.** `tm = ACES(max(r, g, b))`; all three channels are scaled by `tm / max`. Hue and
  channel ratios are preserved.
- **Greys unchanged.** For a grey the max equals every channel, so greys map exactly as before (checked over
  0–4 in `tests/test_appearance.py`).
- **Highlights still saturate to white.** Above tm = 0.82 the result blends toward the per-channel curve
  (`smoothstep(0.82, 1, tm)`).
- **Scope.**
  - Every character shader uses it: face, fast face, body, eye and garment, plus hair, brow and beard through
    `uToneMapLegacy`.
  - It is not a global tint, and it is the same for every subject.
  - `render.colour tone_map=legacy` restores the old curve for comparisons.

A luminance-based variant (curve on Y) was rejected: it kept the hue but over-brightened saturated skin by +1..+3 L*
in the emulator. The max-channel variant came out −2..−4 L* against the photo with chroma ≈ 1.

## Validation: seven subjects × three lights

`tools/appearance/skin_calibration.py`; hair hidden, beard off, Neutral expression, portrait camera (yaw 0, 0.55 m,
30°). Each row compares the render to the subject's own front photo, mean of four regions:

| Subject | Light | legacy dL / C ratio / dh / dE00 | calibrated dL / C ratio / dh / dE00 |
|---|---|---|---|
| S1 | Studio Key | +4.9 / 0.89 / +10.5 / 6.3 | −0.3 / 1.13 / −1.8 / **3.1** |
| S1 | Soft Portrait | +7.1 / 0.76 / +9.2 / 7.7 | +1.4 / 1.06 / −2.7 / **3.1** |
| S1 | Golden Hour | +3.4 / 1.24 / +14.8 / 7.8 | −2.4 / 1.45 / −0.1 / **5.9** |
| S2 | Studio Key | +5.6 / 0.81 / +12.2 / 7.1 | +0.0 / 1.10 / +0.8 / **2.3** |
| S2 | Soft Portrait | +8.3 / 0.68 / +11.1 / 9.1 | +2.0 / 1.03 / +0.1 / **2.6** |
| S2 | Golden Hour | +4.3 / 1.15 / +19.1 / 9.1 | −2.0 / 1.42 / +4.2 / **5.6** |
| S3 | Studio Key | +2.7 / 0.85 / +11.7 / 5.3 | −2.6 / 1.21 / −0.8 / **3.5** |
| S3 | Soft Portrait | +5.2 / 0.70 / +10.6 / 6.7 | −0.7 / 1.12 / −1.7 / **2.4** |
| S3 | Golden Hour | +1.3 / 1.29 / +17.1 / 7.4 | −5.0 / 1.65 / +2.0 / 7.3 |
| S4 | Studio Key | −0.5 / 0.79 / +9.3 / **4.8** | −6.0 / 1.15 / −2.7 / 5.0 |
| S4 | Soft Portrait | +2.0 / 0.66 / +8.1 / 5.9 | −4.1 / 1.06 / −3.4 / **3.5** |
| S4 | Golden Hour | −1.7 / 1.20 / +15.8 / **6.7** | −8.5 / 1.57 / +0.4 / 8.5 |
| S5 | Studio Key | +0.7 / 0.80 / +15.8 / 6.5 | −5.1 / 1.26 / +5.1 / **4.8** |
| S5 | Soft Portrait | +2.4 / 0.67 / +12.8 / 6.6 | −3.7 / 1.14 / +3.2 / **3.5** |
| S5 | Golden Hour | −0.8 / 1.25 / +25.5 / 9.4 | −7.7 / 1.74 / +10.3 / 9.3 |
| S6 | Studio Key | +5.1 / 1.04 / +10.7 / 6.6 | +1.3 / 1.16 / −0.1 / **3.0** |
| S6 | Soft Portrait | +7.3 / 0.93 / +10.9 / 7.7 | +2.6 / 1.10 / −0.9 / **2.8** |
| S6 | Golden Hour | +3.8 / 1.33 / +13.0 / 8.4 | −0.3 / 1.42 / +1.0 / **5.3** |
| S7 | Studio Key | +3.2 / 0.86 / +15.0 / 7.1 | −3.2 / 1.14 / −0.8 / **3.4** |
| S7 | Soft Portrait | +5.4 / 0.73 / +14.8 / 8.3 | −1.5 / 1.06 / −1.3 / **2.8** |
| S7 | Golden Hour | +1.8 / 1.20 / +16.9 / 8.2 | −5.5 / 1.46 / −1.1 / **6.8** |

Means over the seven subjects:

| Light | dE00 legacy → calibrated | mean hue error legacy → calibrated | C ratio | dL |
|---|---|---|---|---|
| Studio Key | 6.24 → **3.60** | 12.2° → 1.7° | 0.86 → 1.16 | +3.1 → −2.3 |
| Soft Portrait | 7.43 → **2.96** | 11.1° → 1.9° | 0.73 → 1.08 | +5.4 → −0.6 |
| Golden Hour | 8.14 → **6.98** | 17.5° → 2.7° | 1.24 → 1.53 | +1.7 → −4.5 |

## Reading the results

- **Hue.** Under every light the calibrated mapping removes the systematic yellow shift (mean |dh| 11–18° → 2–3°).
  It is the dominant error removed.
- **Neutral portrait lights** (Studio Key, Soft Portrait): CIEDE2000 drops by 40–60 %. All seven subjects improve
  except S4 under Studio Key, where 4.8 becomes 5.0.
- **Golden Hour** is a deliberately warm light, and the photos were not taken under it. A colour-faithful mapping
  therefore shows the warm cast as extra chroma (×1.5). Its dE00 improves on average, but S4 gets worse
  (6.7 → 8.5). Golden Hour is not a photo-matching light.
- **Remaining errors:**
  - The calibrated mapping renders darker skin tones too dark: S4 and S5 come out −4..−6 L* under Studio Key.
    The legacy curve's per-channel lift used to hide this. The cause is upstream of the display mapping: the
    projected albedo of darker subjects, the rig's irradiance and the skin LUT. Fixing it means de-lighting the
    photo albedo, not brightening the display mapping.
  - Chroma comes out 6–16 % high under neutral light. This is the same upstream issue, plus the rig's warm key.
- **Not done, on purpose:** no global tint, no per-subject gain, and no skin darkening or lightening to compensate
  for any other layer.

## Default

`ColourSettings.toneMap = 1` (calibrated) is the default. Legacy stays available through `render.colour tone_map=legacy`
and the agent tool `skin.set_display_mapping`.
