# Character Creator

A desktop character creator for realistic digital humans: build a head from photos, sculpt it with
hundreds of sliders, groom strand hair, dress it with simulated garments, pose and animate the full body, and export to
glTF. An optional AI assistant edits the character from plain-language requests through the editor's typed commands.

Native C++20 / OpenGL 3.3 editor with a Python photo pipeline and a TypeScript (LangGraph) agent. Runs natively on
**Windows 10/11** (MinGW-w64 GCC, no WSL) and **Linux** (X11).

## Features

- **Photo → character**: 1–4 photos of a person produce an editable head (FLAME topology), photo-baked skin, iris
  colour, optional real-scan ears and scanned skin micro-detail (pores, fine lines). A 4-view Photo workspace lets you
  correct landmarks and segmentation by hand before building.
- **Sculpt**: Feature Editor with pictogram sliders for head, brows, eyes, nose, cheeks, mouth, teeth, jaw and ears;
  FLAME shape basis; Face Mesh editor with region masks; expressions, FACS action units, visemes.
- **Skin**: physically based skin shading with albedo, tangent normal, roughness and specular maps, procedural pore
  detail and layered skin generation.
- **Hair**: strand-based groom generator (styles from bobs to braids and buns), live simulation, wind, hair cards and
  a ray-marched hair-volume pass.
- **Body and motion**: SMPL body with ZD-ECN correctives, pose presets, IK, a motion-graph state machine, and
  video → motion import (MediaPipe Pose).
- **Wardrobe**: garment engine based on clo3d. It has parametric and free-form 2D patterns, sewing, fabrics, layering,
  XPBD fitting, accessories and footwear.
- **Animation**: timeline with keyframes and interpolation, NLA strips, graph editor, turntable.
- **Studio UX**: workspaces, command palette (Ctrl+K), undo/redo, A/B compare, quality tiers, still capture.
- **AI assistant**: chat panel with plan and step display, approvals for destructive edits, and budgets. Start it
  from the panel. It supports DeepSeek or any OpenAI-compatible model.
- **Automation bridge**: local JSON-RPC socket with typed commands for scripting and end-to-end tests.
- **Export**: glTF 2.0 (`.glb`) with rig and animation; every node carries its licence in `extras`.

## Repository layout

```
CharacterCreator/
├── app/                 C++ editor: CMakeLists.txt, src/, include/, shaders/, third_party/ (ImGui, json, stb, clo3d)
├── core/include/        header-only hair and simulation core (fbhair)
├── pipeline/            Python: photo → character, scan-detail bake, video → motion, look-dev renderer
├── agent/               TypeScript AI agent (LangGraph) that drives the editor through the bridge
├── tests/               GUI end-to-end suites (Python), native unit tests (tests/native)
├── scripts/             Linux: install_deps.sh, build.sh, run.sh, maintenance scripts
├── tools/               cc_assets.py (asset verify/restore), bench/gpu_bench.py, windows/*.ps1 (setup, build, run)
├── cmake/               shared CMake modules (compiler options, fetched dependencies)
├── assets/              runtime assets: fonts tracked, everything else fetched (see assets/README.md)
└── docs/                architecture/, development/, windows/, photo pipeline, testing
```

## Requirements

| Component | Version |
|---|---|
| OS | Windows 10/11, or Ubuntu 22.04+ / Debian (X11) |
| Compiler | Windows: MinGW-w64 GCC 12+ (UCRT). Linux: GCC 11+ or Clang 14+ (C++20) |
| CMake | 3.25+ for the presets (Ninja) |
| Libraries | Windows: none to install (GLFW, GLEW, GLM are fetched by CMake). Linux: GLFW 3.3, GLEW 2.x, GLM 0.9.9, X11 |
| Python | 3.10+ (photo pipeline) |
| Node.js | 20+ (AI assistant) |
| GPU | OpenGL 3.3 core |
| RAM | 8 GB minimum; compiling `main.cpp` and the scan bake each need ~2.5 GB |

Bundled in `app/third_party`: Dear ImGui, nlohmann/json and stb (see `app/third_party/README.md`).

## Quick start

### Windows

```powershell
cd CharacterCreator      # with the runtime assets checked out next to it as ..\CharacterCreatorAssets
.\tools\windows\setup.ps1     # .venv, pipeline + agent packages, asset verification
.\tools\windows\build.ps1     # cmake --preset windows-mingw-release + build
.\tools\windows\run_editor.ps1 -RequireGpu NVIDIA   # full body; -Bridge for the AI assistant
```

Details: [docs/windows/BUILD.md](docs/windows/BUILD.md), [ASSETS](docs/windows/ASSETS.md),
[GPU rendering](docs/windows/GPU_RENDERING.md), [AI bridge](docs/windows/AI_BRIDGE.md),
[testing](docs/windows/TESTING.md), [performance](docs/windows/PERFORMANCE.md),
[known limitations](docs/windows/KNOWN_LIMITATIONS.md).

### Linux

```bash
git clone <repository-url> CharacterCreator && cd CharacterCreator

# 1. dependencies: apt packages, .venv for the pipeline, agent node packages
scripts/install_deps.sh

# 2. build (memory-safe on small machines; JOBS=<n> to override)
scripts/build.sh

# 3. assets: download the models listed in assets/README.md and assets/external/README.md

# 4. run
scripts/run.sh --body
```

### Common editor options

| Option | Meaning |
|---|---|
| `--obj <head.obj>` | load a head; the rig next to it (`rig.json` or `<name>_rig.json`) is found automatically |
| `--rig <rig.json>` | explicit rig |
| `--body` | full body (SMPL) with wardrobe and motion |
| `--bridge` | open the automation bridge (Linux: Unix socket; Windows: per-user named pipe) for scripts, tests and the agent |
| `--assets <dir>` | runtime asset folder; default order `FB_ASSET_ROOT`, `../CharacterCreatorAssets`, `assets/` |
| `--require-gpu <text>` | exit with code 3 unless the OpenGL renderer contains `<text>` (e.g. `NVIDIA`) |
| `--gpu-report <file.json>` | write the OpenGL device record |
| `--fbh-style <style>` | initial hairstyle, e.g. `ponytail_low`, `french_bob` |

`FBH_SKIN_ATLAS=<png>` overrides the skin atlas, which helps when comparing bakes.

## Build a character from photos

1. Open the **Photo workspace**: Content panel → *Headshot & Direct 3D Sculpt* → **Photo views**, or press Ctrl+K and
   choose *Photo to Character*.
2. Load the front photo and, if you have them, the left, right and back views. Run **Detect**, correct the 68 points
   and the segmentation if needed, then press **Build head**.
3. The build runs in the background for about 2–4 minutes, then the new head is loaded automatically.

From the command line, or for batches, see [docs/photo-pipeline.md](docs/photo-pipeline.md).

Photos stay on your machine. Use only photos of people who have agreed to it.

## AI assistant

Open **Assistant** in the top bar and press **Start Assistant**. The editor starts its bridge and the agent. To use a
model, set its key in the environment that launches the editor:

```bash
export DEEPSEEK_API_KEY=...          # or OPENAI_COMPAT_BASE_URL / OPENAI_COMPAT_MODEL / OPENAI_COMPAT_API_KEY
scripts/run.sh --body
```

Example requests:
- "Make a warm subtle smile"
- "Switch to a dark brown French bob"
- "Build her head from ~/photos/front.jpg and ~/photos/left.jpg"

The last one asks for your approval first. See [agent/README.md](agent/README.md).

## Configuration

| Variable | Purpose |
|---|---|
| `CC_EXTERNAL_DIR`, `CC_FLAME_DIR`, `CC_FACE_LANDMARKER`, `CC_FACE_PARSING_DIR`, `CC_POSE_LANDMARKER` | pipeline model locations (`pipeline/cc_paths.py`) |
| `CC_SCAN_HEAD_DIR` | scanned base head for skin micro-detail |
| `CC_EAR_RESEARCH_SRC`, `CC_EAR_FIT` | optional real-scan ear code and fit |
| `FB_MEM_MAX` | memory cap for heavy pipeline steps (default `2600M`) |
| `FB_ASSET_ROOT` | runtime asset folder(s) (`;`-separated on Windows, `:` on Linux), searched before `../CharacterCreatorAssets` |
| `FB_BRIDGE_SOCKET` | bridge endpoint (socket path or `\\.\pipe\...` name) |
| `FBH_SKIN_ATLAS` | skin atlas override |

## Testing

```bash
scripts/build.sh timeline_math_test && app/build/bin/timeline_math_test
tests/run_all.sh                     # GUI suites (needs a display and the assets)
python tests/run_all.py              # the same, on Windows and Linux
cd agent && npm test
```

Details: [docs/testing.md](docs/testing.md).

## Assets and data use

Most character data **cannot be redistributed**, so this repository ships none of it:
- FLAME 2020 and SMPL are research and non-commercial licences;
- the scanned head is personal-use;
- photo-derived textures are personal data.

[assets/README.md](assets/README.md) lists each asset, its licence and how to get or regenerate it. glTF exports tag
every node with its licence. *Garments + accessories* exports contain no FLAME or SMPL geometry; *full character*
exports are for research use.

## Troubleshooting

| Symptom | Fix |
|---|---|
| `subject registry missing` | `assets/subjects.example.json` must exist (it is tracked) |
| Head loads without skin detail | the photo build skipped the scan stage: see `character_meta.json` → `scan_detail` |
| `not enough free memory` from a pipeline step | close other heavy programs; the step refuses to start rather than freeze the desktop |
| Assistant shows *Node.js not found* | install Node 20+ (system package or nvm), then `cd agent && npm ci && npm run build` |
| Assistant connected but *no AI model* | set `DEEPSEEK_API_KEY` (or the OpenAI-compatible variables) before starting the editor |
