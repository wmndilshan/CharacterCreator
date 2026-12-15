# GUI regressions fixed on Windows

## Feature Editor: `state.features`

**Symptom.** `tests/test_feature_editor.py` read `studio.get_state` → `state.features`, which the editor never
exposed (also absent at `a89b496`). Every Feature Editor check failed before it could test anything.

**Representation chosen.** `state.features` is now the canonical, complete Feature Editor table. It is built
from the same field tables the Feature Editor, `face.morph` and `face.brow` use:

- `fb::featureFields()` covers the head/jaw/ear/eye/mouth/teeth sculpt fields and the `nose.*` fields;
- `fb::browFields()` covers the `brow.*` groom fields.

Every value is read through `fb::featurePtr` from the live parameter structs (`exprParams.sculpt`, `noseParams`,
`gResearch.browParams`). So the table can't drift from what the GUI edits and the renderer evaluates. It is not
an empty or duplicated field. The older `state.sculpt` stays as the legacy six-field subset.

**Persistence.** The project bundle already saved the sculpt, nose and brow structs. The test now checks the
whole loop:

```
GUI handle drag / slider / face.morph  ->  state.features  ->  evaluated mesh (landmarks)
-> studio.save_project -> quit -> new editor process -> studio.load_project
-> state.features (every field equal) -> evaluated mesh (landmarks 30/48/54 within 0.01 mm)
```

## Face Mesh: grazing-angle pick on the Girl mesh (vertex 815)

**Symptom.** `tests/test_face_mesh.py girl` could not pick vertex 815 from its own projected window position.
Face5 passed.

**Cause.** Vertex 815 is an ordinary interior vertex: all six of its edges are shared. It sits on the
silhouette in the test view, so the camera ray through its projected pixel grazes its incident triangles. The
ray was built in single precision from a pixel-rounded position. It missed those triangles by a fraction of a
pixel and hit the surface behind.

**Fix (depth- and mesh-aware, no larger hitboxes).**

- `fb::MeshEditor::viewRay` and `projectNdc` use double-precision unprojection. `face.mesh.pick` takes
  sub-pixel coordinates, and `face.mesh.project` returns sub-pixel window positions.
- `MeshEditor::pick` intersects in double precision (Möller–Trumbore over the BVH).
- An optional silhouette snap, `snap_px` (default 0.5 px; the viewport hover uses 0.5 px):
  - a vertex within that pixel angle of the ray is taken only if it is strictly nearer than the surface hit,
    or there is no hit;
  - it must belong to a pickable skin triangle;
  - an occlusion ray toward it, excluding its own triangles, must reach it unobstructed;
  - an eyeball hit still blocks picks unless such a visible vertex exists.

  The hit reports `snapped`. Hidden vertices are never selected, and ordinary picks still return the hit
  triangle's nearest corner.
- Result: `test_face_mesh.py girl` 18/18 and `test_face_mesh.py face5` 18/18.

## Test fix: Feature Editor inspector scroll

`reveal()` in `test_feature_editor.py` scrolled at a fixed window point (1110, 500). In the current dock
layout that point is inside the 3D viewport, so the wheel zoomed the camera and "Hair colour" stayed clipped.
The helper now scrolls at the centre of the inspector's own scroll area, taken from the UI tree. This is a test
input fix: the checks themselves are unchanged.

## Hair colour edits in the GUI

The Hair inspector's colour sliders and pickers changed the spec, but the groom only regenerated on "Update".
The pigment is baked per strand at generation, so the viewport kept the old colour. Colour edits now queue a
regeneration, and requests coalesce through the existing queue. The Highlights slider range is 0–1. Subject
profiles use values up to 0.92, and the old 0–0.6 slider clamped them.
