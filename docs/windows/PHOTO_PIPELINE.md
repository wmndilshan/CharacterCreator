# Photo → head pipeline on Windows

The pipeline runs locally: MediaPipe landmarks, BiSeNet face parsing, a FLAME fit, texture projection, and an
optional scan-detail bake. No photograph or render leaves the machine. BiSeNet downloads its public ResNet-18
backbone weights from download.pytorch.org once; that is the only network access.

## End-to-end run (GUI, as a user runs it)

```powershell
python tests\test_photo_workflow.py artifacts\photo_smoke artifacts\tests\photo_workflow
```

The test runs these steps:

1. Opens the Photo Workspace with a prepared observation cache (`FB_PHOTO_OBS`).
2. Presses **Build head**.
3. Waits until the editor has adopted the result.
4. Captures five fixed views: front, 3/4, close-up, and both ears.

The editor runs `pipeline\photo_to_character.py` with the interpreter from `.venv`. It passes the corrected 68 points
(`landmarks_68.json`) and `alignment.json`.

| Run | Build time | Head vertices | Scan detail | Real ears |
|---|---|---|---|---|
| before the fixes below | 116–118 s | 26805 | **failed** (`scan wrap / bake failed (exit 1); photo-only skin kept`) | FLAME ears kept |
| after the fixes | 240 s | 26805 | **ok**: 98.1 % of skin texels reached by the scan, distance p50 0.62 mm, p90 2.46 mm | FLAME ears kept (see limits) |

The captures are in `artifacts\tests\photo_workflow\captures\`. They are local and must not be uploaded, because
they show a restricted head.

## Bugs found and fixed (`fix(pipeline)`, all present since the initial commit and on all platforms)

The scan-detail step never completed. It failed silently: every photo build fell back to the photo-only skin
and only recorded an error string in `character_meta.json`. There were three separate causes.

| Script | Defect | Fix |
|---|---|---|
| `scan_wrap.py` | It imported `cc_paths.flame_model` and then defined its own `flame_model()` under the same name, so the function called itself until `RecursionError`. | The path helper is imported as `flame_model_path`. |
| `real_ears.py` | `sys.exit()` at import when the optional AE-SSM ear research code is missing. This also killed `scan_detail_bake.py` and `head_render.py`, which only import `parse_obj_full`. | The guard and the ear-code imports moved into `real_ears.main()`. |
| `scan_detail_bake.py` | It copied the build directory into its output directory. `bake_scan_detail` places that output inside the build directory, so the copy recursed into itself until `WinError 206` (`ENAMETOOLONG` on Linux). | The top-level entry that holds the output directory is skipped. |

## Limits

- **Real-scan ears.** The AE-SSM ear research code (`CC_EAR_RESEARCH_SRC`) is not installed on the test machine.
  `real_ears.py` exits with a clear message, and the head keeps FLAME's ears. Nothing was substituted for it.
- **Test input.** The smoke cache's front "photo" (`artifacts\win_smoke2\captures\0004_girl_face.png`) is a viewport
  capture that still shows five white Face Mesh point markers on the nose and upper lip. They are projected into the
  skin and show as white dots in the captures. This is a test-input defect, not a pipeline defect: the photo-only
  build shows the same dots. Use a clean render or a real (authorised) photo for likeness work.
- **Scan-detail seams.** The bake adds pore-level colour and normal detail. It also adds three visible artefacts on
  this input:
  - a ridge along the scan base's hairline on the forehead;
  - seams along the neck boundary;
  - a darker patch beside the nose.

  These come from the scan base and its registration, not from the Windows port. They are recorded here as a quality
  limitation of the scan-detail feature, which had never run before these fixes.
- **CPU only.** The GTX 950M (compute capability 5.0) is not supported by current PyTorch CUDA wheels.
- **Memory caps.** `pipeline\safe_run.py` puts the wrap and bake steps under a Job Object memory cap. Exit 137 means
  the cap was hit, and 75 means there was not enough free memory to start.
