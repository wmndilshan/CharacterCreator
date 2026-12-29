# Clothing system: state, research and plan (2026-12-29)

CharacterCreator dresses the character with the clo3d garment engine (vendored headers in `app/third_party/clo3d`,
wrapped by `GarmentEngine`), plus procedural accessories and footwear (`WearablesEngine`). This page records what the
clothing system can do after the `feature/clothing-system` work, where the ideas came from, and what is left.

## What the system does

| Area | Capability | Where |
|---|---|---|
| Garments | Parametric generators (jeans, shorts, briefs, boxer briefs, tees, blouse/open shirt, skirts, saree outfit, school uniform) and free 2D patterns in one outfit document, layered, with undo/redo | `GarmentEngine`, `garment_ui.inl` |
| **Garment composer (new)** | A garment drafted from a short design and sized from the character's body: top, dress, skirt, trousers, jumpsuit; necklines, one-shoulder/strapless, sleeves, waist darts, side bust dart, gathers, waistband, cuffs, stand collar, back/front zip, slim legs, seat rise. The result is an ordinary editable pattern | Wardrobe: Add garment > Editable pattern > Template "Designed"; selected garment > "Design (garment composer)" > Draft again; bridge `garment.command` `add_garment {style: "pattern", design}`; agent `garment.design` |
| 2D patterns | Pieces with straight or cubic edges, per-edge seam allowance, notches, band edges, internal lines, grainline; sew/unsew, split edges, mirror copies; avatar silhouette behind the canvas | Pattern window (`pattern_ui.inl`) |
| **Printable patterns (new)** | 1:1 SVG in millimetres: cut line offset by each edge's own allowance (mitred, bevelled beyond 4 allowances), dashed stitch line, notches through the allowance, seam numbers for matching, grainline through each piece, labels, 100 mm calibration square and ruler; pieces laid out as a cutting marker; optional A4 tiles with overlap and alignment marks | selected garment > "Export pattern (SVG 1:1)"; bridge `garment.export_pattern`; agent `garment.export_pattern`; `PatternSvg.hpp` |
| Sewing physics | XPBD sewing constraints, seam re-projection, tacking thread (basting) for open fronts, waistband bands | clo3d `GarmentSimulation.h` |
| **Outfit cloth physics (new in the editor)** | `selfCollision`, `surfaceContact`, `pressedSeams` (seams resist bending like pressed cloth), `contactFriction` (friction in proportion to contact pressure), `joinedSeams` (a stitch meets the body as one point), `movingFit` (cloth and a closed waist slide when pulled), `crossingGuard` (cloth cannot pass through cloth while it moves), `threadStretch` (stretch and shear measured along the threads of each triangle). In an outfit every garment is simulated with the outfit's settings, so they are switched for the outfit; clo3d applies them to pattern garments | Wardrobe > "Cloth Physics"; engine command `set_outfit_simulation {parameter, value}` (undoable, refits); `garment.state` `status.simulation`; agent `garment.physics` |
| Fitting | Worker-thread fit on the character's SMPL shape; inner layers first; preview and final quality; fit cache; live XPBD cloth after the fit | `GarmentEngine::requestFit` |
| Footwear, accessories | Procedural shoes and socks, glasses, earrings, belt, necklace | `WearablesEngine` |

The switches are clo3d phase 13-21 work and stay **off by default**, as clo3d's own rules require: each is validated in
clo3d on its own garments, not yet on CharacterCreator's characters and motions. clo3d builds them into pattern garments
only (`buildGarment`, pattern branch; the outfit combines what its parts carry), so they change nothing for an outfit of
generator garments.

## Sources studied

- **clo3d (`D:\clo3d`, read only).** Phases 14-21 were consumed (`docs/architecture/clo3d_integration.md`): composer
  (phases 17-19), constrained triangulation for outlines the Delaunay mesh loses, measured-fabric data paths, the
  crossing guard (phase 20/21: cloth that is pushed out of a crossing must also stay out of the body, 37-40 % faster) and
  the thread-aligned membrane. clo3d's own limits still apply: estimated fabrics, slim trousers fail its motion gate,
  no grading, no facings or linings in the composer.
- **fashioncraft (`D:\clo3d-refernces\fashioncraft`, MIT).** A Rust garment-authoring tool. Useful for priorities rather
  than code: its roadmap puts reliable documents, partial and 1:N sewing, pins, measurements, printable patterns with a
  ruler (IO-04) and DXF-AAMA/ASTM exchange (IO-03) ahead of new solvers, and asks for evidence (seam gap, stretch,
  intersections, step P50/P95) before a solver becomes a default. Its solver work implements Vertex Block Descent and
  Offset Geometric Contact.
- **nedo (`D:\clo3d-refernces\nedo`).** Self-supervised neural garment simulation; CUDA 12 and PyTorch only. Kept as a
  reference: it does not fit the GTX 950M / OpenGL 3.3 target or the no-CUDA rule.
- **Literature.**
  - Vertex Block Descent (Chen, Liu, Yang, Yuksel; ACM TOG 43(4), SIGGRAPH 2024): vertex-level Gauss-Seidel on the
    variational form of implicit Euler. It stays stable when the iteration count is capped.
  - Offset Geometric Contact (Chen et al., ACM TOG 44(4), SIGGRAPH 2025): offset face volumes with per-vertex
    displacement bounds. Penetration-free without continuous collision detection, local and parallel.
  - ASTM D6673 / AAMA-292A (DXF pattern interchange): numbered layers (1 boundary, 4 notches, 7 grain line, 8 internal
    lines, ...). The grainline is parallel to the selvage.

## Gaps and next steps (in order)

1. **Open shirt over other garments**: fixed (below). Other layered combinations have not been surveyed for the same
   failure; `behind_inner_layer` in the fit report is the first thing to look at.
2. **Validate the opt-in physics on CharacterCreator garments.** Run tee + jeans, open shirt, composed dress and gathered
   skirt with each option on and off through `test_cloth_motion` / `test_outfit_layers`; switch a feature on by
   default for a garment kind only with measured seam gap, stretch, penetration and fit time.
3. **DXF-AAMA export** next to the SVG (layers 1/4/7/8/14 from the same `PatternSvgPiece` data). Needs an independent
   reader to check it before it is called compatible.
4. **Pattern tools from fashioncraft's backlog:** partial-edge and 1:N sewing, numeric piece dimensions, pins, 3D
   measurements, linked mirror pieces.
5. **Composer coverage:** facings, linings, pockets, grading between sizes (none exist upstream yet).
6. **Solvers:** a VBD or OGC-style contact path would need a CPU implementation that runs on the target hardware, and
   matched evidence against the XPBD path; not started.

## Darts in the live cloth

The editor's live cloth (BodySystem, when the clo3d live simulation is not running) stitched only boundary vertices of
*different* pattern islands. Darts are sewn within one piece, so with cloth dynamics on the composed dress's side bust
darts opened into slits while the static fit showed them closed. The stitch search now also pairs same-island boundary
vertices that lie on the sewn boundary (the engine's seam edges), are not mesh neighbours and coincide (< 1.5 mm) in the
fitted shape. The seam ids on those edges cannot do it: a dart's two legs carry different ids. On the composed V-neck
dress this adds 18 dart pairs (308 -> 326 stitches) and leaves no coincident seam vertex unpaired. These pairs join the seam weld, so a dart renders as one line.

## Open shirt investigation (fixed by the clo3d update)

`tests/test_outfit_layers.py` (jeans, a tee tucked into them, a shirt worn open over both) failed B "the open shirt sits
on both shoulders" on the merged `main` (red pixels left/right 12314 / 1348) while every fit gate (A) passed.

| Case (same machine) | Result |
|---|---|
| Shirt alone | both fronts and sleeves hang from the shoulders |
| Outfit, editor of `main` (clo3d `8dc35d5`), fit cache off | the shirt's left front and sleeve fold through the garments under it and collapse at the left shoulder; shirt `behind_inner_layer` 9, stretch max 0.65; nothing inside the body, so no gate fails |
| Outfit, this branch (clo3d `e251ab8`), fresh fit | both fronts hang from the shoulders; `test_outfit_layers` 11/11 |

The fix is the clo3d update itself (its outfit sewing and cloth-cloth changes of phases 19-21). Two traps found on
the way:

- **Stale fit cache.** Finished fits are cached under the document's build key (`cache/garment_fits`). The key does not
  contain the engine version, so after the update the editor kept showing fits made by the old engine.
  `kFitCacheVersion` is raised to 9: every older entry is ignored.
- **Outfit switches and generator garments.** Switching `crossingGuard` on changes the build key, which forces a fresh
  fit; it looked like the guard was the fix, but clo3d does not give it to generator garments. Probe comparisons must
  run with `FB_GARMENT_NO_CACHE=1`.
