# Architecture

Character Creator has three parts. They talk through files and one local socket:

```
┌──────────────────────────── app/ (C++20, OpenGL 3.3, Dear ImGui) ────────────────────────────┐
│  Studio UI (CharacterCreatorUI + *_ui.inl)      Viewport renderer (shaders/)                   │
│  Head: FLAME-topology mesh, rig, sculpt basis    Hair: core/include/fbhair (groom, sim, render) │
│  Body: SMPL + ZD-ECN correctives, motion graph   Garments: vendored clo3d engine (XPBD fit)     │
│  Timeline / NLA / Graph editor, glTF export      Automation bridge (Unix socket, JSON-RPC 2.0)  │
└──────────────┬───────────────────────────────────────────────────────┬───────────────────────┘
               │ subprocess (memory-capped)                            │ fb-automation/1 socket
┌──────────────▼──────────────┐                          ┌─────────────▼──────────────┐
│ pipeline/ (Python)           │                          │ agent/ (TypeScript)         │
│ photo → FLAME head + skin    │                          │ LangGraph planner, typed    │
│ scan micro-detail bake       │                          │ tools, approvals, budgets   │
│ video → motion graph         │                          │ (DeepSeek / OpenAI-compat.) │
└──────────────────────────────┘                          └─────────────────────────────┘
```

## Editor (`app/`)

| Area | Main files |
|---|---|
| Entry point, render loop, asset resolution | `src/main.cpp`, `src/main_loop.inl` |
| Studio UI: top bar, docks, panels, command palette | `src/CharacterCreatorUI.cpp`, `src/ui_kit.inl`, `src/*_ui.inl` |
| Photo workspace (4-view alignment, segmentation, build) | `src/photo_workspace_ui.inl`, `src/photo_adopt.inl` |
| AI assistant panel | `src/assistant_ui.inl`, `include/Assistant.hpp` |
| Automation bridge (typed commands, UI probe) | `src/AutomationBridge.cpp`, `src/bridge_dispatch.inl`, `src/bridge_state.inl`, `src/UiProbe.cpp` |
| Hair studio (groom generation, simulation, strand renderer) | `src/FBHairStudio.cpp`, `src/FBHairRenderer.cpp`, `../core/include/fbhair/` |
| Body, pose, motion | `src/BodySystem.cpp`, `src/BodyMotion.cpp`, `src/body/` |
| Garments and wearables | `src/GarmentEngine.cpp`, `src/WearablesEngine.cpp`, `third_party/clo3d/` |
| Timeline, NLA, channels | `src/Timeline.cpp`, `src/TimelineChannels.cpp` |
| Export | `src/GltfExporter.cpp`, `src/ExportManager.cpp` |
| Shaders (loaded at run time) | `shaders/` (`face_pbr_fast.frag` is the default head shader) |

The editor finds the repository root by walking up from its own binary (any build directory: `app/build/bin`,
`build/<preset>/bin`) and resolves character data through `cc::assets` (sibling `..\CharacterCreatorAssets`,
`FB_ASSET_ROOT`, `--assets`; see [windows/ASSETS.md](windows/ASSETS.md)). It writes to `artifacts/` (outputs) and
`cache/` (previews, SDFs), and both are git-ignored. OS-specific code lives only in `cc::platform`
(`app/src/platform/{windows,posix}`); see [architecture/overview.md](architecture/overview.md) and
[architecture/module_boundaries.md](architecture/module_boundaries.md). The panels for eyes, lashes, teeth, hands, feet and
fabric: [architecture/detail_tools.md](architecture/detail_tools.md).

## Automation bridge

Start the editor with `--bridge` to open a private local endpoint: a Unix socket at
`$XDG_RUNTIME_DIR/character-creator/<pid>.sock` on Linux, a named pipe `\\.\pipe\character-creator-<user>-<pid>`
restricted to the current user on Windows ([windows/AI_BRIDGE.md](windows/AI_BRIDGE.md)). The **Start Assistant**
button in the AI panel also opens it on demand. Requests are newline-delimited JSON-RPC 2.0. The
method groups are:
- `studio.*`: state, UI tree, capture, wait;
- `cmd.*`: typed edits, camera, timeline, export;
- `garment.*`, `footwear.*`, `wearable.*`: wardrobe;
- `photo.build` and `photo.status`: the photo → character pipeline;
- `assistant.*`: the agent link.

A client can hold an exclusive session (`session.open`); while it does, other clients get read-only access.

## Photo → character pipeline (`pipeline/`)

See [photo-pipeline.md](photo-pipeline.md).

## AI agent (`agent/`)

See [../agent/README.md](../agent/README.md). The agent only ever calls typed bridge commands. Destructive commands need
the user's approval, and every task has budgets for model calls, tool calls, tokens, cost and wall time.
