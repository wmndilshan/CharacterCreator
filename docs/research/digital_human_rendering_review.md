# Digital-human rendering and reconstruction: research review for CharacterCreator

This review covers the techniques the GPU photorealism work drew on. For each one it gives what the project already
had, what the reference proposes, and what was implemented, measured or rejected, and why. The hardware target is a
GTX 950M (Maxwell, compute capability 5.0) under an OpenGL 3.3 core context, built with MinGW GCC 12.2.

Sources were read on 2026-12-16:
- NVIDIA *GPU Gems 3*, ch. 14 (d'Eon & Luebke), from developer.nvidia.com.
- Google Filament PBR documentation (living document).
- The project pages for FLAME, DECA and glTF PBR. Their content comes from general knowledge, not a fresh read, and is
  marked as such where it matters.

Figures that GPU Gems gives only inside images, such as the skin Gaussian table, are quoted from the copy already
vendored in `app/include/body/skin_assets.hpp`. That table matches the published Figure 14-13. The page's own text
was not checked for those numbers.

## Summary table

| # | Technique | Existing project capability | Implemented here | Visual benefit | GPU cost (GTX 950M) | CPU cost | Memory | OpenGL 3.3 | Main risks | Licence / provenance |
|---|---|---|---|---|---|---|---|---|---|---|
| A1 | Key-light shadow map, PCSS soft shadows | None. Skin was shadowed only by heuristic AO boxes and the hair light volume. Eyes got lid "AO" from a fixed angular formula. | **Yes**: `cc::rendering::RenderFeatures`, `cc_lighting.glsl` | Nose, eyelid-on-eyeball, chin-on-neck, collar and garment-on-body cast shadows | Measured on the GTX 950M: shadow pass 0.16 ms at 2048 / 1.03 ms at 4096; whole feature set +0.3 ms per frame interactive, +2.2 ms at the still tier (`docs/windows/GPU_PHOTOREALISM_BENCHMARK.md`); 16 / 64 MiB depth texture | One extra depth pass of the visible meshes | 4/16/64 MB at 1024/2048/4096 | Depth texture plus two sampler objects (core 3.3) | Acne, peter-panning, shimmer: normal offset, slope bias, texel snapping (tested) | Original code |
| A2 | Pre-integrated skin diffusion (Penner & Borshukov 2011) on the d'Eon & Luebke six-Gaussian profile | The LUT was already built for the body, bound and never sampled. Face and body used an ad-hoc wrap term plus an orange terminator tint. | **Yes**: face and body read the same LUT | Physically shaped terminator, red-shifted on high-curvature regions (nose, lips, ears, eyelids), the same model across the neck seam | One LUT fetch per light | Shared cached integration | 256 KB | Yes | Derivative-based face curvature is noisy at grazing angles (clamped). The LUT ignores thickness (ear transmission is kept separate). | Published model; original code |
| A3 | Penumbra scattering | None | **Approximation**: per-channel exponent on shadow visibility | Red fringe at shadow edges instead of grey | Negligible | None | None | Yes | Not a diffusion solve. Strength is exposed (0 = off). | Original |
| A4 | Texture-space diffusion (GPU Gems 3 §14.4) | None | **No** | The best skin quality in the chapter | GPU Gems: "84 texture accesses per output texel" per Gaussian pair, 6 Gaussians, at about 4 texels/mm; "most of the resources" of an 8800 Ultra | — | Several 2K–4K RGBA16F targets | Possible | Too expensive for a 950M laptop next to 60k-strand hair; UV seams on the FLAME atlas | — |
| A5 | Screen-space separable SSS (Jimenez 2009/2015) | None | **No** (deferred) | Smooth diffusion of fine shading detail | Two full-screen passes plus a diffuse/specular split (MRT) | — | Two full-resolution RGBA16F targets | Possible | Needs a diffuse-only target. The forward head shader writes tone-mapped colour, so this is a large refactor. | — |
| B1 | GGX microfacet specular, Schlick Fresnel, Smith G | Present in every shader. The skin shader uses a dual-lobe GGX (84 % broad plus 16 % sharp sebum lobe) with Schlick-GGX k = (r+1)²/8. | Kept | — | — | — | — | — | Filament recommends height-correlated Smith visibility. The difference at skin roughness (0.4–0.6) is small, so it was not changed. | — |
| B2 | Skin F0 | Face F0 = 0.04 × specScale. Fresnel is capped at 0.28 in studio-HD mode. | Kept | — | — | — | — | — | GPU Gems uses F0 = 0.028 for skin. The project's effective F0 after specScale (about 0.72) is about 0.029, consistent. | — |
| B3 | Energy compensation (Lagarde/Turquin, Kulla-Conty) | None | No | Brighter rough highlights | — | — | — | — | Negligible at skin F0. Relevant for metals (jewellery). | — |
| B4 | Exposure (EV100), white balance | Body only (`uExposure`, a multiplier). The head has none. | No | — | — | — | — | — | Recorded as a colour-management gap (see `docs/rendering/lighting_colour_management.md`). | — |
| B5 | Tone mapping and OETF | Every shader applies ACES (Narkowicz fit). The OETF is pow(1/2.2) in the head and a sqrt-polynomial in the eye, fast head, body and garment shaders. | Audited, unchanged | — | — | — | — | — | The approximations differ by at most about 1 % from the sRGB curve at mid-grey (computed in the colour doc). No textures are double-decoded: albedo is `GL_SRGB8_ALPHA8`. | — |
| B6 | Image-based lighting | None. A hemisphere ambient term only. | No | Environment reflections, outdoor HDR | Prefiltered cubemaps | — | About 6 MB | Cubemaps are fine in 3.3 | No HDR environment asset in the repo, and creating one is out of scope. The outdoor-HDR test is SKIPPED. | Would need a licensed HDRI |
| B7 | Cloth (Charlie sheen, Neubelt visibility) | Garment shader: GGX plus an ad-hoc sheen. The weave is procedural. | No | Softer grazing sheen on fabric | Small | — | — | Yes | The page text for the Charlie and Neubelt formulas was only summarised. Left for later. | — |
| C1 | FLAME identity fitting | Multi-sheet fits from earlier phases. Held-out sheets are recorded in the rig provenance. | No change | — | — | — | — | — | **The original subject photographs are not on this machine.** Refitting without them would be unsupported. | FLAME: non-commercial licence |
| C2 | DECA detail displacement | None | No | Expression-dependent wrinkles | — | — | — | — | Needs the photos and DECA's pretrained models. DECA and its models are research-licensed, so they cannot be redistributed. | Research only |
| D1 | glTF PBR mapping | `GltfExporter` writes baseColor, roughness and metallic for garments and accessories | Audited | — | — | — | — | — | Skin LUT, AO and region masks do not map onto core glTF. `KHR_materials_volume` / `KHR_materials_diffuse_transmission` would be needed. | — |
| E1 | GPU facial morphs (vertex-shader blending, texture buffers) | CPU rig evaluation (`AnatomyController::evaluate`) then upload | Measured, not moved | — | — | See `docs/rendering/body_gpu_deformation.md` | — | TBOs are core in 3.1 | The CPU geometry is authoritative for picking, collision, hair roots, export and the neck weld. Moving it to the GPU would need a readback or a duplicate CPU path. | — |
| E2 | GPU skinning of the SMPL body | CPU LBS plus ZD-ECN correctives, then upload | Measured, not moved | — | — | Same doc | — | Yes | The same authority problem: garments collide against the CPU body. | SMPL: non-commercial |

## Notes per reference

### GPU Gems 3, chapter 14 (d'Eon & Luebke)
- **Diffusion profile.** A sum of six Gaussians fits the three-layer skin model. All channels share the same six
  variances; only the weights differ, and each channel's weights sum to 1. The project's table
  (`zdskin::SkinProfile`) has variances 0.0064, 0.0484, 0.187, 0.567, 1.99 and 7.41 mm². Its red weights are
  0.233, 0.100, 0.118, 0.113, 0.358 and 0.078.
- **Specular.** Kelemen/Szirmay-Kalos with a Beckmann distribution, and F0 = 0.028 for skin. The page evaluates Fresnel
  with H rather than N. The project uses GGX, which has a wider tail than Beckmann. That is within the measured
  variation of skin and was not changed.
- **Energy.** Diffuse light is scaled by 1 − ρs·ρdt (the integrated specular term). The project's skin shader uses
  `kD = 1 − F` per light, a common approximation.
- **Albedo pre-/post-scatter.** The chapter's "mix" of pow(albedo, 0.5) before and after the blur only applies to blur
  methods. A LUT method multiplies albedo after the transfer (post-scatter), which preserves texture detail. That fits
  the photo-baked atlases, whose detail must stay sharp.
- **Visual priorities named on the page.** Stretch correction ("red glow around shadows"), translucency of thin
  regions (ears), and silhouette energy. Cast shadows are the precondition for each: without a shadow there is no
  penumbra to scatter into.

### Filament
- Standard model: f_r = D·V·F with GGX D, height-correlated Smith V and Schlick F (f90 = 1). Lambert diffuse, chosen as
  "extremely efficient" and close enough.
- Exposure: EV100 = log2(N²/t) − log2(S/100), exposure = 1 / (1.2 · 2^EV100). This is a useful reference if the head
  gets an exposure control. Today only the body has one.
- F0 = 0.16·reflectance², so reflectance 0.5 gives 4 % for dielectrics.
- Filament marks its colour-space section TODO. The imaging pipeline it describes runs scene luminance → white
  balance → grading → tone map → OETF, all post-processing in linear light.

### Why shadows and the shared skin LUT come first
The baseline captures (see `docs/windows/PHOTOREALISM_FINAL_REPORT.md`) show the gap: faces lit by a strong key light
have no cast shadow under the nose, chin or upper eyelid. A real face always has one, and it is one of the strongest
depth cues for the eye area. The fix is cheap on this GPU, works for every material at once (skin, eyes, body,
garments), and needs no new assets.

Making the face use the LUT the body already computed removes a second inconsistency: the face and neck used different
diffusion terms on either side of the weld.

Both changes keep a switch that restores the previous image bit for bit (`render.shadows enabled=false`,
`render.skin_model model=legacy`). The parity test in `tests/test_render_features.py` relies on it.
