# Manual guide groom (XGen-style workflow)

The Hair tab has two modes:

- **Style builder**: the existing procedural hairstyle, driven by a few shape controls.
- **Guide groom**: a manual groom you build the way you would in Maya XGen. You place and sculpt guide curves, and the app generates render strands ("primitives") from them through a stack of modifiers.

Both the UI and the AI agent drive the guide groom through the same typed commands (`groom.*`).

## Concepts

| XGen | Here |
|---|---|
| Collection / Description | `ManualGroomDoc::descs`. Each description has a `collection` name and a kind: `scalp` (head hair), `brows`, `lashes` or `custom` (any skin). |
| Generate primitives: randomly across the surface / near guides / along the guide line | `GenArea::Surface` / `NearGuides` / `AlongGuides`. Use `AlongGuides` for brows and lashes. |
| Density, mask (3D paint) | `density` is strands per cm² (per cm along guides). `mask` is a per-vertex 0..1 value painted on the head. |
| Region map (Region Control) | `region` is a per-vertex id. Strands only interpolate guides of their own region, which gives clean partings. |
| Modifier CV count, length, width + width ramp | `cvCount`, `lengthScale`, `widthMm`, `widthRamp`. |
| Clump / Noise / Cut / Coil modifiers with ramps | `GroomModifier` types Clump (clump, density, variance, scale ramp), Noise (magnitude, frequency, correlation, preserve length, magnitude ramp), Cut (amount, random) and Curl (radius, turns, scale ramp). They are applied in stack order. |
| Guide tools: rebuild, normalize, set length, mirror, sculpt (comb, length, cut, smooth, puff) | The same, in `ManualGroom.hpp`. |

The core lives in `core/include/fbhair/ManualGroom.hpp`. It is header-only, has no GL, and is unit tested in `tests/native/manual_groom_test.cpp`.

## Generation

1. Roots are sampled on the eligible part of the head surface:
   - scalp descriptions use the scalp triangles;
   - other descriptions use the skin triangles;
   - the density mask and the generator area also restrict where roots go.
2. Each root blends the four nearest guides in its own region. The weights are modified Shepard; each guide is rotated from its root normal onto the strand's root normal, and segment lengths are restored after blending.
3. The modifiers run, then collision against the head SDF pushes points out.
4. The per-point width (width ramp) and pigment are written into the `fbh::Groom`.
5. The existing GPU renderer draws the result. Strand geometry is uploaded once. Every frame, the vertex shader re-skins all strands from the driver-guide positions it reads from a texture buffer.

**Driver guides.** A Poisson-spaced subset of the interpolated curves becomes the simulation and driver guides. This is what makes physics and the live preview work.

## Live GPU preview

Dragging a CV or a sculpt brush does not regenerate the strands. Instead:
- `FBHairStudio::previewManualGuides()` re-derives only the driver guides from the edited guides and poses the hair simulation to them;
- the renderer re-skins every render strand on the GPU.

When the mouse is released, an async regenerate rebuilds the strands exactly.

The preview is invalid after an edit that changes the number of guides (an added or deleted guide). Those edits show only after the regenerate.

## UI

To start, go to the Hair tab, switch to **Guide groom**, and choose whether to start from the current style or from an empty groom.

| Area | Contents |
|---|---|
| Header | Collection and Description combos; `+` adds a description (head hair, eyebrows, eyelashes, custom); visibility toggle; delete. |
| Tools | Select/move CVs (Del deletes a guide), add guide, sculpt (`[` `]` change the radius), paint density mask, paint regions, generate, mirror. Alt+drag orbits the camera. |
| Primitives tab | Generator attributes (area, seed, density, near radius); primitive attributes (CV count, length, width, editable width ramp); guide tools (rebuild, normalize, set length, auto guides, delete); region control. |
| Modifiers tab | The stack: enable, add, reorder, remove, with each modifier's parameters and ramps. |
| Shading tab | Melanin pigment and highlights for each description. |
| Utilities tab | Save and load under `cache/grooms/<name>.json`, plus build statistics and warnings. |

To edit a ramp: drag a key, double-click to add one, right-click to remove one.

## Agent commands

All commands go through the bridge `cmd.apply`: `{op: "groom.<name>", args: {...}}`.

- Positions are given as `{az_deg, el_deg}`, `{point: [x, y, z]}` (head space, metres) or `{screen: [u, v]}`.
- Azimuth 0 is the face, 90 is the subject's left, 180 is the back.
- `cmd.catalog` returns the `groom` section with the ops, kinds, modifiers, flows and brushes.

| Op | Purpose |
|---|---|
| `groom.begin {from: empty\|style}` / `groom.exit` | Enter or leave guide groom mode. |
| `groom.description.add\|select\|remove\|set` | Manage descriptions and their fields. |
| `groom.guide.auto {pattern: scalp_grid\|brows\|lashes}` | Place guides automatically. Brows and lashes use the 68 face landmarks. |
| `groom.guide.add`, `add_row`, `delete`, `move_cv`, `set_length`, `normalize`, `rebuild`, `mirror`, `sculpt`, `list` | Guide editing. |
| `groom.modifier.add\|set\|remove\|move` | Modifier stack. |
| `groom.mask.paint\|fill\|clear`, `groom.region.paint\|split\|clear` | Paint maps. |
| `groom.width_ramp`, `groom.generate`, `groom.preview`, `groom.save`, `groom.load`, `groom.state` | Everything else. |

The TypeScript agent wraps these commands as the `groom` tool group: `groom.begin`, `groom.state`, `groom.description`, `groom.guides`, `groom.modifier`, `groom.paint`, `groom.width_ramp`, `groom.generate`, `groom.file` and `groom.exit`. Every editing tool waits for the asynchronous regenerate to finish before it returns.

`hair.set`, `hair.new`, `hair.layout` and `hair.ties` return `MANUAL_GROOM_ACTIVE` while guide groom mode is on.

## Collision and hairline

- **Collision SDF.** The SDF is a sampled union of the head, the ears and the body capsules. Guides and strands get up to four projections along its gradient, because one step can stop short in a concave junction such as the neck and shoulder.
- **Buried skin.** Skin buried more than 1.5 mm inside the union (the nape under the neck capsule) grows no roots.
- **Hairline.** Scalp eligibility keeps a 1 cm margin outside the head's hairline, so that a painted mask can move the hairline.
  - An unpainted scalp description grows only inside the head's natural hairline (`GroomSurface::hairPrior`).
  - Painting starts from that prior (`maskAt`).

## Measured (Windows, GeForce GTX 950M, Girl head with full body)

All figures come from `tests/test_manual_groom.py` (`artifacts/tests/manual_groom/report.json`), on a single run.

| Measurement | Value |
|---|---|
| GL renderer | NVIDIA GeForce GTX 950M/PCIe/SSE2, 3.3 core (reported by the editor, not inferred) |
| Head hair: 88 auto guides, density 160/cm², clump + noise + cut | 60,000 strands generated; 45,000 kept by the 900k point budget (the build warns) |
| Build (core) | about 800 ms |
| Regenerate round trip through the bridge | about 1.4 s |
| Render points inside a collider after the build | 5 of 900,000 (12,474 before the iterated projection) |
| Lowest root | 1.4 mm under the sampled SDF surface |
| Brows (36 landmark guides) | 1,804 strands |
| Lashes (16 landmark guides) | 372 strands |
| Guide sculpt with live GPU preview (no regenerate), bridge round trip | median 25 ms |
| Viewport FPS with about 46k strands on screen (3/4 face view) | mean 64.9, 1% low 43.5, p99 frame 19.9 ms |

The test checks that the GPU preview image is closer to the rebuilt result than to the pre-comb image. Before the comb it differs from the rebuilt image by 1.10 mean |ΔRGB|; the preview differs by 0.74.

Agent scenario K (`agent/tests/e2e_agent.ts K`, scripted planner) builds head hair, a centre parting, brows and lashes through the `groom.*` tools, using only internal commands.

## Limitations

- At the default width and density, scalp skin can show through between strands that lie close to the head, especially at the crown. Raise the density or the width, or use guides with more lift.

- Brow and lash fibres follow the rigid head only. They do not follow facial-expression deformation.
- The live preview skins each strand to its nearest single driver; the exact interpolation arrives with the regenerate on release.
- With hair physics on, the simulation can pull a previewed guide edit back toward its rest pose until the regenerate lands.
- Region and mask maps are stored per head vertex. If the head mesh topology changes, the maps reset.
- A root within about one triangle of a region border can take the neighbouring region.
