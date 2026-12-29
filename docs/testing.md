# Testing

Windows: see [windows/TESTING.md](windows/TESTING.md) (`tests/run_all.py`, CTest presets, current results).

## Running tests safely (read first)

`tests/` holds two kinds of files:
- **pytest unit tests**: a short, reviewed allowlist;
- **standalone drivers**: scripts that launch the native editor, run benchmarks or build heads, and take paths on the
  command line.

In phase 4, a driver that deleted `sys.argv[2]` at import time was imported by `pytest -q tests/`. That deleted the
whole tests directory and permanently lost uncommitted work. Three layers now prevent this.

1. **Collection allowlist** (`conftest.py`, `pytest.ini` at the repository root). pytest collects only the modules
   listed in `PYTEST_MODULES`, however it is invoked: `pytest`, `pytest .`, `pytest tests/`, from outside the repo,
   or with a driver named explicitly. A driver named explicitly is reported as one skipped item and is never imported.
2. **No import-time work.** Every driver keeps its work behind `if __name__ == "__main__":`. Importing one deletes,
   creates, launches and connects nothing. `tests/test_test_safety.py` imports every driver with the phase-4 argv
   under an audit hook that aborts any such call.
3. **Guarded output directories** (`tests/safe_paths.py`). Every driver that deletes or recreates an output directory
   calls `reset_output_dir`; drivers that only write call `validate_output_dir`.
   - **Allowed locations:** strictly inside `artifacts/`, `cache/` or the system temp directory, after canonical
     resolution (symlinks included).
   - **Refused:** the filesystem root, home, the project parent, the repository, `.git`, every source and asset
     directory, `tests/`, `../CharacterCreatorAssets` and `../recon_research`, anything containing one of these, `..`
     traversal and empty paths.
   - **Ownership:** an existing directory is replaced only if it is the driver's own built-in default, carries the
     driver's `.cc_test_output` marker, or is empty. Otherwise the driver stops with
     `UnsafeOutputPath … choose a new output directory`, and the directory is left untouched.

### Unit tests (safe to run with pytest)

```
python -m pytest -q tests/                       # the allowlist only (~200 tests, ~1-3 min)
python -m pytest -q tests/test_photo_view.py     # one module
```

The allowlist:
- `test_appearance`
- `test_aux_views`
- `test_hair_envelope`
- `test_hairline_continuity`
- `test_identity_fusion` (several photos to one identity: weights, order, duplicates, a different person, the fusion switch, three-quarter photos in a side slot; no model is loaded)
- `test_identity_prior`
- `test_numerics` (the builder's thread contract; starts short-lived Python processes, no reconstruction)
- `test_skin_clean` (the photographed skin keeps marks and lip colour; brows, beard, thin hairs, glare, coloured and one-sided light are taken out)
- `test_skin_regions` (each area of the face has its own relief and pigment, as strong as the photos show it; lashes leave no patches round the eyes)
- `test_photo_warp` (calibrated dense points: a wider eye comes back, lids stay on the eyeball, ears and neck do not move, wrong points change nothing)
- `test_skin_generate` (round spots are copied as marks, creases, shade and covered skin are not; tone stays human under coloured light; brows are followed with their hair direction; the photo's light is divided out of the regional colour, creases become relief; a smile leaves no folds on the resting face; glossy black hair is black; a stated skin colour is used; a mole opposite a shadow is kept, pimples stand up, small spots stay faint; a dark iris has no coloured rings)
- `test_ear_surface` (smoothing the ears of photo heads removes jagged edges, keeps their size and moves nothing else; skin patterns keep their proportions where the texture layout is stretched)
- `test_profile_refine` (a side photo whose face parse loses the nose is parsed again on crops; nothing better changes nothing)
- `test_photo_beard` (the shaved skin: a painted beard is replaced by skin tone while lips, nose and upper face stay; a beardless skin is left alone; an unseen patch under the chin is continued)
- `test_photo_expression`
- `test_photo_observations`
- `test_photo_orbit`
- `test_photo_dense` (a known face seen through a known camera comes back; an overdriven smile is brought back to the photo's; turned photos and nonsense points change nothing; the base head's own skin relief does not reach another face)
- `test_photo_stereo` (skin stereo on a synthetic head: shape recovered, one-sided and mismatched photos rejected; the full-face skin atlas, eyelid opening and tied-hair class)
- `test_photo_hair_ears` (personal ears on a synthetic head: moved ears recovered, the unseen one mirrored, covered or broken ear masks change nothing; the hair map: photographed hairline, bald crown, no sideburn made of loose strands)
- `test_photo_around` (side and back photos: camera behind the head from the mirrored outline, a face in the back photo refused, the outline table of hanging hair, a photo cropped above the hem gives no hem, the three text forms of the hair map)
- `test_photo_view`
- `test_profile_gate`
- `test_profile_observations` (the side-profile point validator, menton re-derivation, side-camera prior and profile status on a synthetic parse; no reconstruction)
- `test_profile_routing` (phase-10 research routing switches: defaults reproduce the current decisions, parsing, forced rejection record, builder hook sites; no reconstruction)
- `test_landmark_embedding` (phase-10 optional FLAME landmark embedding: default load unchanged, alternative round-trip, invalid files raise; needs the FLAME asset)
- `test_profile_silhouette` (the Stage 2b silhouette term on synthetic contours; no reconstruction)
- `test_reconstruction_fit`
- `test_test_safety`

They write only inside `tempfile` directories. To add a module, check it for import-time side effects and add it to
`PYTEST_MODULES`. `test_test_safety` then imports it under the audit hook.

### Drivers (run explicitly with python, one at a time)

| Kind | Files | Output |
|---|---|---|
| Native editor drivers (fixed output under `artifacts/`) | `test_animation`, `test_animation_ui`, `test_beard`, `test_body_proportions` (bone lengths and soft tissue: skeleton, height, save, limits), `test_capture`, `test_cloth_motion`, `test_detail_tools [commands, makeup, panels or groom] [character_meta.json]` (eyelashes, live eyes, teeth, makeup, markers, hands, feet, nails, fabric), `test_face_rig`, `test_feature_editor`, `test_garment`, `test_groom_expression`, `test_hair_builder`, `test_hair_physics [character_meta.json]` (hair motion, wind, sleep, hair on clothes, save and load, panel), `test_internal_api`, `test_limb_pose [character_meta.json]` (hand and foot goals keep the limbs out of the body, untangle), `test_manual_groom`, `test_motion_studio`, `test_outfit_layers` (tucked tee, open shirt, plaid, shoe colours, save and load), `test_pattern_window`, `test_pose_hd`, `test_previews` (also clears `cache/previews`), `test_rig_cache`, `test_skin_brows [character_meta.json]` (generated skin, marks, strand brows, save and load), `test_still_view [character_meta.json]` (the refined still view), `test_studio`, `test_appearance_editor`, `test_render_features`, `test_manual_conversion`, `bench_hair_scenes`, `bench_render_features`, `hair_style_sheet`, `render_matrix`, `render_compare`, `e2e_harness`, `run_all` | built-in default, replaced on each run |
| Subject-name argument | `test_face_mesh [subject]`, `test_accessories [subject]` | `artifacts/tests/<name>/<subject>`; subject must match `[A-Za-z0-9_-]+` |
| Output path argument | `test_photo_workflow <obs> <out> --allow-studio-photo-overwrite`, `test_recon_integration <subject_dir> <gender> <out>`, `test_photo_persistence <meta> [rig] [out]`, `test_photo_dialog <out> <build_dir>[=name] ...` (or `<out> --bridge-build <front> <left> <right> [--prior <json>]`), `test_photo_workspace <src>`, `capture_head_views <tag> <head> [out_root]`, `ui_review <head> <out>`, `test_assistant_launch <head> <out>` | must be new, or created earlier by the same driver |
| Temporary directory | `test_neck_weld [character_meta.json]` (edit + undo leaves every head vertex in place) | a new `tempfile` directory |
| Temporary directory | `test_photo_hair_editor <character_meta.json>` (photographed hair: adopted, editable, undo, save/reload, replaced by a style) | a new `tempfile` directory |
| Helpers (no entry point of their own) | `bridge_client`, `bridge_inventory`, `cc_testenv`, `safe_paths` | none |
| Native unit tests | `tests/native/*.cpp` | built and run by CMake |

**Shared state outside the output directory.** These drivers also change things beyond their output path:
- `test_photo_workflow` and `test_recon_integration` click or call the editor's photo build, which replaces
  `artifacts/photo_builds/studio_photo`. The workflow driver refuses to start without
  `--allow-studio-photo-overwrite`.
- Every native driver opens a window and needs a display.

`test_photo_dialog` never touches `studio_photo`:
- fixture mode loads existing builds with `--from-photo-meta`;
- `--bridge-build` runs one real bridge `photo.build` with `CC_PHOTO_BUILD_DIR` set inside its output directory, and
  checks that the `studio_photo` hashes do not change.

`CC_PHOTO_BUILD_DIR` (tests only) redirects the editor's photo builds away from the shared folder.

Run drivers sequentially: each one starts the editor, and on this 8 GB machine two at once can exhaust memory.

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
| `test_accessories.py`, `test_garment.py`, `test_outfit_layers.py`, `test_pattern_window.py` | wardrobe, garment engine, 2D pattern window |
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
