# Manual guide groom (XGen-style workflow)

The Hair tab has three pages:

- **Style** (style builder): the existing procedural hairstyle, driven by a few shape controls.
- **Guides** (guide groom): a manual groom you build the way you would in Maya XGen. You place and sculpt guide curves, and the app generates render strands ("primitives") from them through a stack of modifiers.
- **Beard** (facial hair): see [BEARD_GROOM.md](../appearance/BEARD_GROOM.md).

Both the UI and the AI agent drive the guide groom through the same typed commands (`groom.*`).

## Concepts

| XGen | Here |
|---|---|
| Collection / Description | `ManualGroomDoc::descs`. Each description has a `collection` name and a kind: `scalp` (head hair), `brows`, `lashes` or `custom` (any skin). |
| Generate primitives: randomly across the surface / near guides / along the guide line | `GenArea::Surface` / `NearGuides` / `AlongGuides`. Use `AlongGuides` for brows and lashes. |
| Density, mask (3D paint) | `density` is strands per cm² (per cm along guides). `mask` is a per-vertex 0..1 value painted on the head. |
| Region map (Region Control) | `region` is a per-vertex id. Strands only interpolate guides of their own region, which gives clean partings. |
| Modifier CV count, length, width + width ramp | `cvCount`, `lengthScale`, `widthMm`, `widthRamp`. |
| Clump / Noise / Cut / Coil / Frizz modifiers with ramps | `GroomModifier` types, applied in stack order: <ul><li>Clump: clump, density, variance, scale ramp, `use_guides`.</li><li>Noise: magnitude, frequency, correlation, preserve length, magnitude ramp.</li><li>Cut: amount, random.</li><li>Curl: radius, period or turns, ringlet coherence and size, scale ramp.</li><li>Frizz: magnitude, frequency, fraction, flyaways, scale ramp.</li></ul> |
| Clump "Setup Maps" from guides | Clump `use_guides`: one clump per guide, instead of clumps placed by density. |
| Density as a total count (for example 150,000 for a full head) | `count` on a description sets the density from the eligible area of its last build. The UI calls it **Total count**. |
| Expressions in attribute fields, such as `rand(0, 1)` per hair | `"rand(lo, hi)"` on per-strand attributes: description `width_mm` and `length_scale`; Clump `clump`; Noise `magnitude_cm`; Cut `amount`; Curl `radius_mm` and `period_cm`; Frizz `magnitude_mm`. Each strand draws its own value, stable for a given seed. The **rand** toggle beside these fields sets it in the UI; saved files and `groom.state` keep the text form. |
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

## Realism layers

A plain interpolation of guides reads as CG: uniform strands, a hard hairline, bald gaps between strands and flat shading. The build adds the layers the procedural pipeline has.

- **Scalp coverage layer.** Scalp triangles under the hair get a hair-coloured base. It flows along the nearest strand roots and fades out at the hairline. This stops skin from showing between strands; `groom.render {scalp_layer}` turns it off.
- **Self-shadow bake.** Each point's `vertShade` comes from strand density marched outward from the head, so inner hair is darker than the outer layer.
- **Root volume.** `volume_mm` lifts each strand off the head by its own layer height. The lift is radial, so long hair widens the silhouette instead of lying flat.
- **Soft hairline.** `hairline_softness` thins strands near the hairline and turns some of them into short, fine vellus hairs.
- **Frizz and flyaways.** Fine kinks on a fraction of the strands, plus a few large strays.
- **Curl.** `period_cm` makes short and long strands curl alike.
  - *Ringlet coherence:* `coherence` and `group_mm` make roots in the same ringlet-sized cell share their curl phase, so neighbours coil together. Independent phases read as a wiry net.
  - *Under-sampling warning:* the build warns when a curl gets fewer than 5 CVs a turn.
- **Point reduction.** Straight runs are simplified (Douglas-Peucker, 0.3 mm). Long and curly hair can then keep more strands inside the point budget.
- **Point budget.** The default is 2,000,000 points; `groom.settings {point_budget}` changes it. When strands are dropped, the remaining ones widen to keep the coverage.

### Starting from a hairstyle

`groom.begin {from: "style", style: "<preset>"}` converts the hairstyle into an editable groom:

- guides from the procedural groom;
- clump, curl, noise, frizz and cut modifiers set from its style parameters;
- volume, pigment and highlights.

The wisp width is the procedural pipeline's 0.168 mm Multi-Fiber Sheaf width. The curl CV count is fitted to about 7 CVs a turn. `groom.presets` lists the styles.

### Render controls

`groom.render` (and the Shading tab's Render section) sets the strand shading live, without a regenerate: `specular`, `roughness`, `cuticle_tilt_deg`, `self_shadow`, `width_scale`, `sky_sheen`, `lock_opacity`. It also toggles the `scalp_layer`, `volume_layer` and `lock_ribbons` layers. The hair-mass volume layer is off for manual grooms by default, because built from guide density it reads as a dark halo around curls.

## Live GPU preview

Dragging a CV or a sculpt brush does not regenerate the strands. Instead:
- `FBHairStudio::previewManualGuides()` re-derives only the driver guides from the edited guides and poses the hair simulation to them;
- the renderer re-skins every render strand on the GPU.

When the mouse is released, an async regenerate rebuilds the strands exactly.

The preview is invalid after an edit that changes the number of guides (an added or deleted guide). Those edits show only after the regenerate.

## UI

To start, go to the Hair tab, switch to **Guides**, and choose whether to start from the current style or from an empty groom.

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
| `groom.begin {from: empty\|style, style?}` / `groom.exit` | Enter or leave guide groom mode. |
| `groom.description.add\|select\|remove\|set` | Manage descriptions and their fields. |
| `groom.guide.auto {pattern: scalp_grid\|brows\|lashes}` | Place guides automatically. Brows and lashes use the 68 face landmarks. |
| `groom.guide.add`, `add_row`, `delete`, `move_cv`, `set_length`, `normalize`, `rebuild`, `mirror`, `sculpt`, `list` | Guide editing. |
| `groom.modifier.add\|set\|remove\|move` | Modifier stack. |
| `groom.mask.paint\|fill\|clear`, `groom.region.paint\|split\|clear` | Paint maps. |
| `groom.presets`, `groom.render`, `groom.settings` | Built-in styles to start from, strand shading and layers, point budget and tip lightening. |
| `groom.width_ramp`, `groom.generate`, `groom.preview`, `groom.save`, `groom.load`, `groom.state` | Everything else. |

The TypeScript agent wraps these commands as the `groom` tool group: `groom.begin`, `groom.state`, `groom.description`, `groom.guides`, `groom.modifier`, `groom.paint`, `groom.width_ramp`, `groom.presets`, `groom.render`, `groom.settings`, `groom.generate`, `groom.file` and `groom.exit`. Numeric values may be numbers or `"rand(lo, hi)"` where the attribute is per strand; the bridge checks both bounds against the field's range (`OUT_OF_RANGE`). Every editing tool waits for the asynchronous regenerate to finish before it returns.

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
| Head hair: 88 auto guides, density 160/cm², clump + noise + cut | 60,000 strands, all kept by the 2M point budget (1,042,166 points after point reduction); scalp layer 2,597 vertices; 1,062 hairline vellus |
| Build (core) | about 950 ms |
| Regenerate round trip through the bridge | about 1.7 s |
| Render points inside a collider after the build | 3 of 1,042,166 (12,474 before the iterated projection) |
| Lowest root | 1.4 mm under the sampled SDF surface |
| Brows (36 landmark guides) | 1,804 strands |
| Lashes (16 landmark guides) | 372 strands |
| Guide sculpt with live GPU preview (no regenerate), bridge round trip | median 22 ms |
| Viewport FPS with 62,176 strands on screen (3/4 face view) | mean 72.5, 1% low 55.7, p99 frame 16.1 ms |

The test checks that the GPU preview image is closer to the rebuilt result than to the pre-comb image. It measures the centre of the frame, where the head is; the background is static. Before the comb, that area differs from the rebuilt image by 2.47 mean |ΔRGB|; the preview differs by 1.80. The whole-frame difference is 0.90: the denser groom covers the back evenly, so a comb changes fewer pixels.

### Point budget (long_curly converted to guides, 3/4 view, about 8 s each)

| Point budget | Strands kept of 60,000 | FPS mean | 1% low | p99 frame |
|---|---|---|---|---|
| 900k (old default) | 12,754 | 60.6 | 35.5 | 23.2 ms |
| 1.4M | 19,839 | 61.5 | 18.9 | 26.2 ms |
| 2.0M (default) | 28,321 | 64.0 | 42.6 | 22.2 ms |

These are single runs, and the 1% low is noisy. Mean FPS did not drop with the larger budget, so the default is now 2M.

### Fidelity of style conversion

Each procedural style is compared with its own guide-groom conversion (`groom.begin {from: style}`). The figure is the mean |ΔRGB| over a centre crop at front, 3/4 and back views; lower is closer.

| Style | First conversion (no realism layers) | Now |
|---|---|---|
| long_straight_layered | 5.73 | 4.10 |
| wavy_shoulder | 7.99 | 5.98 |
| bob_bangs | 7.31 | 5.53 |
| long_curly | (not converted) | 5.35 |

What the numbers do not show:
- **long_curly:** the back of the conversion is now a dense mass of ringlets. Before ringlet coherence, the 0.168 mm wisp width and the fitted CV count, it rendered as a see-through net of zig-zag curls over the neck.
- **long_straight_layered:** the conversion keeps all 60,000 strands at full wisp width, so it reads fuller than the procedural original. Its score was 3.5 at the thinner 0.07 mm width, and is 4.1 now.

Agent scenario K (`agent/tests/e2e_agent.ts K`, scripted planner) builds head hair, a centre parting, brows and lashes through the `groom.*` tools, using only internal commands.

## Limitations

- Long curly hair needs about 7 CVs per curl turn. At the 2M point budget, a converted long_curly keeps about 26,000 of its 60,000 strands; the survivors are widened to compensate. A larger `point_budget` keeps more strands, at a frame-time cost that has not been measured beyond 2M.
- `rand()` is the only expression supported. XGen's SeExpr language (maps, `$cLength` and so on) is not implemented.
- `count` converts to a density using the area of the last build, so it needs one generate first.

- Brow and lash fibres follow the rigid head only. They do not follow facial-expression deformation.
- The live preview skins each strand to its nearest single driver; the exact interpolation arrives with the regenerate on release.
- With hair physics on, the simulation can pull a previewed guide edit back toward its rest pose until the regenerate lands.
- Region and mask maps are stored per head vertex. If the head mesh topology changes, the maps reset.
- A root within about one triangle of a region border can take the neighbouring region.
