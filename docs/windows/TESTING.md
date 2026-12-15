# Testing on Windows

All tests run natively against the real editor and the real runtime assets. Nothing runs under WSL, and no test
replaces character data with placeholders: a suite whose assets are missing reports **BLOCKED**, not PASS.

## Prerequisites

- A build: `.\tools\windows\build.ps1` (preset `windows-mingw-release`).
- The runtime assets (`..\CharacterCreatorAssets`, or `FB_ASSET_ROOT`), verified with `tools\cc_assets.py verify`.
- `.venv` with `requirements\testing.txt` (Pillow, numpy) for the GUI suites; the agent built (`cd agent; npm ci; npm run build`).
- A local, unlocked desktop session with the GPU. The GUI suites open real windows. Remote Desktop gets a different
  GL driver and is not a valid test environment.

## Native tests (CTest)

```powershell
ctest --preset windows-mingw-release -LE slow     # everything except the full garment run
ctest --preset windows-mingw-release -L slow      # garment_engine_full (every style, long)
```

| Test | Label | What it covers |
|---|---|---|
| `timeline_math` | unit | interpolation, NLA, quaternion joints, JSON round trip (35 checks) |
| `platform` | unit | project-root discovery; asset overlay order with a non-ASCII temp path; process launch with quoting edge cases (quotes, trailing backslash, empty argument, environment); a missing program; the named-pipe bridge round trip (CRLF, unknown method, parse error, a 200 KB request in 4 KB writes, reconnect) |
| `garment_engine_quick` | assets | clo3d garment engine on the real avatar: build, drape and converge a set of styles (~3 min) |
| `garment_engine_full` | assets, slow | the same for every style |

The asset tests find the data through `CC_TEST_ASSET_ROOT` (CMake cache). It defaults to `FB_ASSET_ROOT`, then the
sibling checkout, then `assets/`.

## GUI end-to-end suites

```powershell
.\.venv\Scripts\python.exe tests\run_all.py              # all suites, in sequence (one GPU)
.\.venv\Scripts\python.exe tests\run_all.py studio capture
.\.venv\Scripts\python.exe tests\run_all.py --help       # list suites
```

Each suite starts `character-creator.exe` with `--bridge`, drives it through typed commands and real UI events
(clicks, drags, typing via the bridge's input replay), and checks state, geometry and screenshots. The editor is
stopped with `studio.quit`, which is the Windows equivalent of SIGTERM. Results go to `artifacts\tests\regression\`
(`<suite>.log`, `summary.tsv`, `summary.json`).

### Results (native Windows, GTX 950M, branch `feature/windows-production-hardening`)

| Suite | Result | Notes |
|---|---|---|
| timeline_math | PASS | 35/35 |
| platform | PASS | |
| internal_api | PASS 18/18 | typed `cmd.apply`, camera, timeline, export |
| studio | PASS 23/23 | menus, tools, gizmos, undo, AI panel docking, and the panel → agent → editor loop with the scripted planner, including an approval |
| animation_ui | PASS 16/16 | timeline and graph editor through the UI |
| face_mesh_face5 | PASS 18/18 | Face Mesh editor on Face5, including sculpt → save → reload in a new process |
| face_mesh_girl | PASS 18/18 | including the grazing-angle pick of vertex 815 (depth-aware double-precision picking, see `GUI_REGRESSIONS.md`) |
| feature_editor | PASS 12/12 | `state.features` is the canonical Feature Editor table; edit → state → render → save → new process → load → state |
| animation | PASS 7/7 | |
| previews | PASS 12/12 | preview cache, thumbnails |
| accessories | PASS 4/4 | |
| pose_hd | PASS 5/5 | |
| garment | PASS 15/15 | Garment Studio UI, clo3d engine, fabrics, layering, 2D pattern window. Flaky: 1 failure in 5 runs (see below). |
| capture | PASS 12/12 | sync/async capture, pipelining, cancel, resize, and a clean shutdown with captures in flight. Flaky: 1 failure in 5 runs (see below). |

**14 of 14 suites pass** in the second full run. In the first full run, `garment` and `capture` failed together, both
early (39 s and 23 s instead of about 65 s) with layout errors: `CONTROL_OCCLUDED` on "Fit (final)" and
`CONTROL_CLIPPED` on "Hair". Both suites then passed alone twice and in the second full run, so each failed once in
five runs. The errors match an editor window that came up smaller than its configured size. The run left no evidence
of why, so this stays an open flake, not a fixed bug.

`ctest --preset windows-mingw-release -LE slow` passes 6/6 (garment_engine_quick, timeline_math, platform,
ipc_shutdown, body_collider, perf_profiler).

### Defects found and fixed by these suites during the port

| Found by | Defect | Fix |
|---|---|---|
| visual smoke test | default outfit came up torn (one jeans leg open) | `fix(body)`: body collider replayed stale T→A-pose motion into cloth friction (platform-independent) |
| face_mesh_* | Face Mesh sculpt lost on save → reopen (0 of 808 vertices) | `fix(project)`: the bundle now stores `mesh_sculpt` (bug present since the baseline) |
| capture | editor never exited while a client had unread replies | `fix(bridge)`: no `FlushFileBuffers` on the pipe server |
| agent e2e | harness looked for heads in `<repo>/assets` only | `fix(agent)`: asset-layer lookup |
| photo smoke | pipeline could not find BiSeNet / MediaPipe models | `fix(pipeline)`: asset-layer lookup in `cc_paths` |

## AI agent

```powershell
cd agent
npm test                                   # unit tests: schemas, agentic loop (4/4 pass)
node dist\tests\e2e_agent.js               # scripted planner against the real editor (no model, no key)
```

| e2e scenario | Result | Covers |
|---|---|---|
| A | PASS | UI tree, ambiguous-label error, internal hairstyle command, catalog |
| B | PASS 8/8 | hairstyle, curl, pigment, highlights off, all through internal commands; the rendered hair band loses its auburn tint (`tools/hair_tone.py`) |
| C | PASS | expression channels, blink, gaze, rendered close-up changes |
| D | PASS 7/7 | garments built, coloured, parameterised and saved; both loose garments are dynamic XPBD cloth, as the engine's fit rule says |
| J | PASS | approval-gated research export, project reload (hair, FACS, garments, timeline), two valid GLBs |

**Live model:** one DeepSeek run, `done` with every change verified; see [AGENT_TESTING.md](AGENT_TESTING.md).

## Photo pipeline smoke test

The editor's Photo workspace "Detect" runs `pipeline\prepare_photo_views.py` and then `pipeline\photo_points.py`.
Both were run on Windows on a rendered front view of the Girl head:
- BiSeNet parsing: 14 face classes;
- MediaPipe landmarks;
- 68 alignment points.

BiSeNet downloads its public ResNet-18 backbone weights from download.pytorch.org on first use. The full photo →
head build through the GUI is in [PHOTO_PIPELINE.md](PHOTO_PIPELINE.md).

## Benchmarks

See [PERFORMANCE.md](PERFORMANCE.md) (`tools\bench\gpu_bench.py`).
