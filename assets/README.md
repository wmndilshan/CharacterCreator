# Assets

Character assets are **not stored in git**. Most cannot be redistributed: FLAME and SMPL derivatives, the scanned
head, and textures baked from people's photos. Only the fonts and the empty example subject registry are tracked.
Every other folder holds a `README.md` that says what goes there and how to get it.

| Folder | Contents | Needed for | How to get it |
|---|---|---|---|
| `external/` | FLAME 2020 model, MediaPipe face landmarker, BiSeNet face parsing, optional ear research code | photo → character pipeline | [external/README.md](external/README.md) |
| `heads/` | studio head (FLAME topology), rig, region map, materials | the editor's default head | [heads/README.md](heads/README.md) |
| `parametric/` | FLAME shape basis for the sculpt sliders, studio transfer | sculpt sliders, photo fit | [parametric/README.md](parametric/README.md) |
| `skin/` | neutral skin atlas, region masks, pore micro-normal | skin shading | [skin/README.md](skin/README.md) |
| `body/` | SMPL body (binary export), ZD-ECN corrective weights, motions | full body, pose, motion | [body/README.md](body/README.md) |
| `garments/` | fitted clo3d garment library (`*.fbgarm`) | wardrobe | [garments/README.md](garments/README.md) |
| `clo3d/` | garment-engine avatar data | garment engine | [clo3d/README.md](clo3d/README.md) |
| `models/` | MediaPipe pose landmarker | video → motion import | [models/README.md](models/README.md) |
| `third_party/` | scanned base head (skin micro-detail), reference heads | scan detail bake | [third_party/README.md](third_party/README.md) |
| `thumbs/`, `ui/` | rendered preset thumbnails and slider pictograms | content browser, sliders | [thumbs/README.md](thumbs/README.md), [ui/README.md](ui/README.md) |
| `custom_parts/` | your saved part presets | Feature Editor | created by the editor |
| `fonts/` | Inter, Open Sans, DejaVu Sans Mono, Lucide icons (**tracked**) | UI | included (licences in `fonts/LICENSES.txt`) |

`subjects.example.json` is an empty subject registry. To register heads you hold the rights to, copy it to
`subjects.json`. Without `subjects.json` every head loads as a custom head.
