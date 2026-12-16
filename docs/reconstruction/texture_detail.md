# Skin texture: baked lighting and detail

## Which atlas is rendered

Each subject has two photo-derived atlases. Which one is used depends on the Studio HD state at load:

| Atlas | When it is used | Verified |
|---|---|---|
| `skin_<subject>_p13.png` ("Studio HD", atlas preset 0) | default editor session; every render and benchmark in this branch | default render vs `FBH_SKIN_ATLAS=p13`: mean abs diff 0.016/255 (identical) |
| `skin_<subject>_p4_v12.png` ("P4 Photo Bake", preset 1) | subject registry `skin_override`; with Studio HD off | forcing it changes the default render by 2.5-3.2/255 |

The p4_v12 bake report (`skin_girl_p4_v12_report.json`, external bake `opus-hp-skin-bake-v1`) records:

| Step | Setting / result |
|---|---|
| Sheets | front, left, right (871k / 309k / 367k observed texels of 3.64M; the rest filled from a 3D solve) |
| De-light model | `k0 + k1*max(n.l, 0) + k2*AO`, fitted light direction (0.383, 0.643, 0.663) in head space |
| De-light quality | low-pass fit R^2 = 0.53, applied at strength 0.8 |
| Side-sheet harmonisation | low-frequency gains, left median ~1.36, right ~0.67 |
| Cast-shadow lift | philtrum / nose shadow region, mean gain 1.23 |

The de-light model explains only about half of the low-frequency shading, so part of the photo's key light remains in
the albedo. When the renderer adds its own shadowed key light, that baked light is applied twice.

## Measurement: broad left/right asymmetry

Metric (`pipeline/delight_symmetric.py`): inside the face region of the UV layout (mirror-symmetric about u = 0.5), the
mean |log| ratio of the 48 px low-passed linear luminance to its mirror image. Natural skin reflectance asymmetry at this
scale is small. A large value means directional light baked into the albedo.

| Atlas | mean abs log | p95 |
|---|---|---|
| Face5 p13 / p4_v12 | 0.030 / 0.030 | 0.074 / 0.074 |
| Girl p13 (rendered by default) | 0.059 | 0.157 |
| Girl p4_v12 | 0.141 | 0.225 |

Girl's p4_v12 residual has the same sign as the bake's fitted photo light (brighter on the subject's left), so it is
leftover photo lighting, not identity. Face5's atlases are close to symmetric and are left as they are.

## Experimental correction (not the default asset)

`pipeline/delight_symmetric.py` removes only the antisymmetric part of the broad log-luminance inside the face:
`albedo' = albedo * exp(-a * mask)`, `a = 0.5 * (log Y_low - mirror(log Y_low))`. Chroma, detail below the low-pass
scale (pores, freckles, moles) and everything outside the face mask are kept. The input atlas is never modified.

**Stated assumption:** the subject's broad skin reflectance is close to left/right symmetric. This is a modelling prior,
not recovered evidence. A genuinely one-sided feature at the same scale would also be reduced, which is why the
variant is not shipped as the default.

| Girl | p13 before | p13 after | p4_v12 before | p4_v12 after |
|---|---|---|---|---|
| mean abs log asymmetry | 0.059 | 0.023 | 0.141 | 0.037 |
| gain range applied | | 0.85 - 1.18 | | 0.79 - 1.26 |
| fine-detail correlation (2 px high-pass) | | 0.998 | | 0.992 |

Rendered A/B with the real app (`FBH_SKIN_ATLAS`, Girl, Still capture, full features): with p13, the face crop changes
by mean 0.7/255 (p99 7/255) in the studio front view. The subject's right cheek and temple come out slightly lighter and
the face reads more evenly lit, with no seam at the mask edge. It is a modest gain on the default atlas. The larger
correction applies to p4_v12, which is not the default.

Outputs: `artifacts/delight/` (local, git-ignored; derived from a personal photograph).

## Not done

- Inverse rendering (albedo + lighting + geometry jointly from the photos): needs the photos, which are not here.
- Micro-detail synthesis: the face shader already tiles a measured-scale pore/furrow normal (`gen_skin_micro.py`). No
  further detail was invented, since that would be texture not supported by the photographs.
