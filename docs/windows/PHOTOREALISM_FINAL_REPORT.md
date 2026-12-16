# GPU photorealism work: final report

Branch `feature/gpu-photorealistic-human-rendering`, from main d52e2b1. Not merged; for owner review.

## Verdict: MAJOR_GPU_RENDERING_ADVANCE_WITH_LIMITATIONS

What supports it:
- The renderer gained the lighting cues a photograph has and the baseline lacked:
  - key-light shadows with soft, physically sized penumbrae on face, eyes, body and garments;
  - a skin diffusion profile shared by face and body;
  - one exact colour encoding across all character shaders.
- It runs on the GTX 950M. The device was verified at runtime and the GPU workload measured with GL timestamp queries:
  - +0.3 ms per frame at the interactive tier;
  - +2.2 ms per frame at the still tier.
- The legacy look is still reachable and matches the frozen baseline binary within the allowance of the baseline-noise
  test. One view (front) sits above the baseline's own noise floor; see the test table.

Why not a higher verdict:
- **Identity did not move.** Geometry is unchanged, and the original photographs are not on this machine, so no refit
  or held-out validation was possible.
- **Indirect light is missing.** There is no IBL or bounce: close-ups are 10-15 % darker and the nostrils go near-black.
- **Hair is not in the shadow system.**
- **Girl's atlas still carries baked lighting.** An experimental correction exists but is not the default.

## What was done

| Area | Change | Evidence |
|---|---|---|
| Research | technique review (GPU Gems 3 ch. 14, Filament, glTF PBR, FLAME, DECA, GPU deformation) with cost, risk and licence per technique | `docs/research/digital_human_rendering_review.md` |
| Audit | photo-to-render data flow, stage-by-stage accuracy, provenance of the shipped heads and atlases | `docs/research/face_reconstruction_audit.md` |
| Shadows | directional shadow map fitted to the camera framing, texel-snapped; PCSS with a world-space penumbra cap (3 mm) | native tests; `test_render_features.py`; isolation renders |
| Skin | pre-integrated LUT (d'Eon-Luebke profile) on face and body; penumbra scatter | native LUT tests; `docs/rendering/skin_sss.md` |
| Colour | exact sRGB in face, eye, body and garment shaders (legacy curves differed by up to 11.5/255) | `docs/rendering/lighting_colour_management.md` |
| Module | `cc::rendering` (ShadowMath, RenderFeatures, `cc_lighting.glsl`); nothing added to `main.cpp` beyond the call sites | `docs/rendering/gpu_renderer_architecture.md` |
| Control | bridge ops `render.shadows / skin_model / colour / light_rig / features`; agent tools `render.set_shadows`, `render.set_skin_model`, `render.set_colour_output`, `render.rotate_light_rig`, `render.features`; Render tab controls | argument-rejection tests; agent build and tests |
| Identity | Girl landmark reprojection: RMS 3.9 % of the outer-canthus distance; brows identified as the main structured error | `docs/reconstruction/identity_fidelity.md` |
| Texture | baked-light measurement for both subjects; experimental symmetric de-light tool (new file, input never modified) | `docs/reconstruction/texture_detail.md` |
| Validation | 2 subjects x 13 views x 3 lights, baseline vs candidate, all cameras matched; visual review | `docs/validation/photo_render_comparison.md` |
| Performance | interleaved A/B on 4 scenes | `docs/windows/GPU_PHOTOREALISM_BENCHMARK.md` |
| GPU deformation | measured, then declined with reasons (CPU-bound on cloth collision; the face rig costs 0.44 ms) | `docs/rendering/body_gpu_deformation.md` |

## Tests (this branch, GTX 950M)

| Suite | Result |
|---|---|
| `ctest -L unit` (incl. new `render_features_test`) | PASS 8/8 |
| `tests/test_render_features.py` | PASS 20/20 (run twice across the session: 18/18 before the penumbra change, 20/20 after; two checks added) |
| legacy vs baseline binary (front / eyes / profile) | PASS on the noise-allowance test; mean abs diff 0.0135 / 0.0060 / 0.0000 vs baseline-to-baseline 0.0042 / 0.0060 / 0.0033. The front view is about 3x the noise floor, though inside the fixed allowance (1.5 x noise + 0.02) |
| `tests/test_manual_groom.py` | PASS 14/14 |
| `tests/test_groom_expression.py` | PASS 16/16 |
| `tests/test_garment.py` (incl. save/load) | PASS 15/15 |
| `tests/test_animation.py` (incl. save/load) | PASS 7/7 |
| `tests/test_face_mesh.py` | PASS 18/18 |
| `tests/test_photo_workflow.py` | PASS (head built in 172 s, 5 captures). A first attempt failed because it was started without its arguments, not because of the app |
| agent `npm run build && npm test` | PASS 4/4 |
| render matrix repeatability | two full candidate runs (before and after the cap change): per-view statistics within 0.3 luma where the cap does not apply |
| live DeepSeek agent scenario | not run (no claim made) |
| export | SKIPPED: not exercised separately |

None of the shader changes touch the hair shaders. The grooming suites, which include the `groom.inspect` audit, pass
unchanged.

## Readiness by area

| Area | Readiness | Note |
|---|---|---|
| Face shape | unchanged | geometry not modified |
| Identity | measured, not improved | Girl 3.9 % IOD RMS; Face5 BLOCKED (no overlay, no photos) |
| Texture | partial | baked light measured; correction experimental, not default |
| Eyes | improved | lid shadow on the eyeball; consistent encoding |
| Ears | unchanged geometry; shading warmer | LUT curvature ceiling |
| Hair | unchanged | not a shadow caster or receiver yet; grooming regressions pass |
| Body | improved shading | shared skin LUT, receives and casts shadows |
| Clothing | improved shading | receives and casts shadows; materials unchanged |
| Lighting | major improvement, incomplete | no IBL or bounce; no outdoor HDR |
| GPU performance | verified | +0.3 ms interactive, +2.2 ms still tier, 16 / 64 MiB |
| Animation | unaffected | 7/7; facial deformation cost measured at 0.44 ms |
| Reconstruction accuracy | BLOCKED | photographs and held-out sheets absent; no metric claims (uncalibrated cameras) |
| Export | not separately verified | |
| Licensing | unchanged | FLAME and SMPL non-commercial; heads RESEARCH_INTERNAL / PRODUCTION_CLEARED_INTERNAL per provenance; no new third-party assets or models; DECA not used |

## Recommended next steps, in order of visual return

1. **Hair in the shadow map.** Strands as depth lines into the same map, with a hair-specific opacity. This needs a
   `groom.inspect` regression pass.
2. **Indirect light.** A small irradiance probe (SH9) from a studio HDR environment, replacing the hemisphere ambient.
   This removes the near-black under the nose and the overall darkening.
3. **De-lighting at the source.** Rerun the atlas bake with an inverse-rendering de-light when the photographs are
   available, then validate against the held-out sheets.
4. **Brow correction for Girl,** constrained by a second calibrated view.
