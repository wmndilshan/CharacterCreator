# Testing
\nWindows: see [windows/TESTING.md](windows/TESTING.md) (`tests/run_all.py`, CTest presets, current results).

## Native unit tests

```bash
scripts/build.sh timeline_math_test garment_engine_test
app/build/bin/timeline_math_test           # interpolation, NLA, quaternion joints, JSON round trip
ctest --test-dir app/build
```

`garment_engine_test` needs the garment-engine avatar data (`assets/clo3d`).

## GUI end-to-end tests

The GUI suites start the real editor with `--bridge` and drive it through typed commands and the UI probe. Each suite
writes logs and screenshots to `artifacts/tests/<suite>/`. They need a display and the local assets; some suites take a
registered subject head id as an argument.

```bash
tests/run_all.sh                           # every suite in sequence -> artifacts/tests/regression/summary.tsv
.venv/bin/python tests/test_studio.py      # one suite
.venv/bin/python tests/test_assistant_launch.py <head_dir> artifacts/tests/assistant
```

| Suite | Covers |
|---|---|
| `test_internal_api.py` | typed bridge commands (`cmd.apply`, camera, timeline, export) |
| `test_studio.py`, `test_animation_ui.py` | studio panels, timeline and graph editors through the UI |
| `test_face_mesh.py`, `test_feature_editor.py` | Face Mesh editor, Feature Editor and teeth |
| `test_animation.py`, `test_pose_hd.py` | animation model, pose, HD face |
| `test_previews.py` | preview cache and thumbnails |
| `test_accessories.py`, `test_garment.py`, `test_pattern_window.py` | wardrobe, garment engine, 2D pattern window |
| `test_hair_builder.py` | hair builder |
| `test_photo_workspace.py`, `test_photo_workflow.py` | photo workspace and the photo → head build |
| `test_capture.py` | asynchronous capture |
| `test_assistant_launch.py` | AI panel offline card, Start Assistant, command palette, `photo.status` |

Helpers: `tests/bridge_client.py` (socket client), `tests/e2e_harness.py` (launch, wait, capture),
`tests/capture_head_views.py` and `tests/ui_review.py` (screenshots for review).

## AI agent

```bash
cd agent && npm test                       # unit tests
node dist/tests/e2e_agent.js               # scripted planner against the real editor (no model)
```
