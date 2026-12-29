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
| **Opt-in physics per pattern garment (new in the editor)** | `pressedSeams` (seams resist bending like pressed cloth), `contactFriction` (friction in proportion to contact pressure), `joinedSeams` (a stitch meets the body as one point), `movingFit` (cloth and a closed waist slide when pulled), `crossingGuard` (cloth cannot pass through cloth while it moves), `threadStretch` (stretch and shear measured along the threads of each triangle) | checkboxes in the selected garment's parameters; `set_garment_parameter` |
| Fitting | Worker-thread fit on the character's SMPL shape; inner layers first; preview and final quality; fit cache; live XPBD cloth after the fit | `GarmentEngine::requestFit` |
| Footwear, accessories | Procedural shoes and socks, glasses, earrings, belt, necklace | `WearablesEngine` |

All six opt-in physics features are clo3d phase 18-21 work and stay **off by default**, as clo3d's own rules require:
each is validated in clo3d on its own garments, not yet on CharacterCreator's characters and motions.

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

1. **Open shirt over a tucked tee (regression in `main`).** `tests/test_outfit_layers.py` B "the open shirt sits on
   both shoulders" fails on Windows: the shirt's left half disappears behind the tee although the fit gates pass.
   Status and findings: see "Open shirt investigation" below.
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

## Open shirt investigation

Recorded in the "Tests" section of the branch report; updated as it progresses.
