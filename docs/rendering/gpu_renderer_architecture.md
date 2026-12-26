# GPU renderer architecture (character lighting)

The editor is a forward OpenGL 3.3 core renderer. This branch adds a small, separately compiled module for the
lighting that every character shader shares, instead of growing `main.cpp`.

## Device and capability baseline

| Item | Value on the test machine | Requirement |
|---|---|---|
| GPU | NVIDIA GeForce GTX 950M (Maxwell, 4096 MiB) | any GL 3.3 core device |
| Driver / context | 3.3.0 NVIDIA 576.28, GLSL 3.30 | 3.3 core: depth textures, sampler objects, `GL_TIMESTAMP` queries |
| Verified at runtime | `studio.gpu` and the startup log line `[gpu] ... | VRAM 4096 MiB` | tests fail if the renderer string is not NVIDIA (`test_render_features.py`, "GPU context") |

Nothing in the module needs an extension beyond GL 3.3 core. Sampler objects (core since 3.3) give the shadow map two
views of one depth texture: a hardware comparison sampler for filtering and a raw sampler for the blocker search.
`--require-gpu NVIDIA` was not added: the editor already logs the device at startup, and the tests assert it. Refusing
to start on another vendor would only block Intel and AMD laptops that run the same GL 3.3 path.

## Module

```
app/include/cc/rendering/ShadowMath.hpp      GL-free: directional shadow fit, texel snapping, framing radius, tier resolution
app/include/cc/rendering/RenderFeatures.hpp  settings (shadow, skin, colour) + GL objects + per-frame stats
app/src/rendering/RenderFeatures.cpp         init (FBO, depth texture, samplers, LUT upload), shadow pass, uniform binding, timers
app/shaders/shadow_depth.vert/.frag          depth-only caster pass
app/shaders/cc_lighting.glsl                 shared GLSL: PCSS key shadow, skin LUT lookup, penumbra scatter, exact sRGB
```

`cc_lighting.glsl` is pulled into `face_pbr.frag`, `eye_pbr.frag`, `body_skin.frag` and `garment.frag` with
`#include` (resolved by `Shader.cpp`). Each shader keeps its original expression when the features are off
(`uShadowOn == 0`, `uSkinModel == 0`, `uOutputSrgb == 0`), so the legacy look stays reachable and testable.

## Frame

```
drawScene
  |-- fitDirectionalShadow(key dir, framing centre, framing radius, resolution)   CPU, ~0.01 ms
  |-- shadow pass (depth only, 2048^2 interactive / 4096^2 still)                  GPU, timed with GL_TIMESTAMP pairs
  |     head groups (skin, mouth, brows; not eyes, lashes, scalp cap, hair tie)
  |     body + visible garments + head accessories (BodySystem::drawShadowCasters)
  |-- head, eyes, body, garments: forward shading, bindLightingUniforms() per program
  |     units 13 (compare sampler), 14 (raw depth), 15 (skin LUT); unbound after the frame
  '-- hair (FBHairRenderer, unchanged; it keeps its own light volume on unit 8)
```

The shadow frustum follows the camera framing (radius from distance, fov and aspect, 0.14-1.30 m), and its centre is
snapped to whole texels in light space so the shadow does not shimmer when the camera orbits. A close-up therefore gets
a fine map (0.07 mm/texel at 4096 for an eye close-up) and a full-body view a coarse one.

## Agent and UI surface

Every control changes the renderer state that the shaders read on the next frame; none of them only stores a value.

| Bridge op (`cmd.apply`) | Agent tool | Render tab control |
|---|---|---|
| `render.shadows {enabled, resolution, light_size, strength, max_penumbra_mm}` | `render.set_shadows` | Key-light shadows, Light size, Max penumbra, Shadow strength |
| `render.skin_model {model, penumbra_scatter}` | `render.set_skin_model` | Physical skin diffusion, Penumbra scatter |
| `render.colour {output}` | `render.set_colour_output` | Exact sRGB output |
| `render.light_rig {yaw_deg}` | `render.rotate_light_rig` | Rig rotation |
| `render.features` (read) | `render.features` | stats line (map size, mm/texel, GPU ms) |
| `render.quality` (also sets the shadow resolution by tier) | `render.set_quality` | tier buttons |
| `render.still_view {on}` | `render.still_view` | Refine when still |

`render.features` returns measured values: last shadow-pass GPU and CPU time, caster batches, mm per texel and the
depth texture's memory.

## Refine when still

The interactive tier draws a small, budgeted share of the hair so that the view stays fluid. Once nothing has changed for
0.45 s, [StillView](../../app/include/StillView.hpp) draws the scene once with the High preview settings (all strands as
ribbons, the full skin shaders, the larger shadow map), keeps that picture in a texture, and only the UI is drawn over it.
A hash of everything the picture depends on (camera, lights, materials, geometry and hair serials, undo version) brings the
live tier back in the same frame; clicks, keys and commands that the hash cannot see make it draw a new picture. The live
hair budget is put back as it was. Playback, automatic blinking, mesh editing, wireframe and photo views are never refined.
`FB_STILL_VIEW=0` turns it off at launch; the test drivers do that, so that every capture has one known quality.

The soft shadow filter compares depths in the shader: Mesa's driver for the Intel HD 2000 returns 0 for every hardware
depth comparison, which made faces dark with bright squares in the higher tiers.

## What was not changed, and why

- **Hair** (`FBHairRenderer`): not a shadow caster and does not receive the key shadow map. It has its own light
  volume and the merged manual-grooming work depends on its exact look. Hair casting into the face map is the obvious
  next step (strands as thin depth lines at 2048 cost little); it needs its own regression pass against `groom.inspect`.
- **XPBD cloth and the CPU reference solver**: untouched.
- **Per-shader ACES**: each shader still tone-maps itself. With exact sRGB everywhere the seams are gone, but a single
  scene-referred HDR buffer and one tone-map pass would be cleaner. That is a larger refactor of the forward path.
- **GPU skinning and deformation**: see [body_gpu_deformation.md](body_gpu_deformation.md) for the measurement that
  decides whether it is worth it.
