# Module boundaries

Target layering of the editor (`app/`). Lower layers never include higher ones.

```
            ┌───────────────────────────────────────────────────────────────┐
  app       │ main.cpp + main_loop.inl: lifecycle, window, frame loop       │
            │ CharacterCreatorUI.cpp + *_ui.inl: ImGui presentation         │
            │ bridge_dispatch.inl / command_apply.inl: typed commands       │
            ├───────────────────────────────────────────────────────────────┤
  domain    │ head (AnatomyController, MeshEditor), body (BodySystem,       │
            │ BodyMotion, body/), hair (FBHairStudio, core/include/fbhair), │
            │ clothing (GarmentEngine, WearablesEngine, third_party/clo3d), │
            │ animation (Timeline, TimelineChannels), export (Gltf*)        │
            ├───────────────────────────────────────────────────────────────┤
  rendering │ Shader, Texture, Mesh, *Renderer, GpuProfiler,                │
            │ cc::rendering::GpuInfo                                        │
            ├───────────────────────────────────────────────────────────────┤
  services  │ cc::assets (AssetResolver)   cc_automation (AutomationBridge) │
            ├───────────────────────────────────────────────────────────────┤
  platform  │ cc::platform: Platform.hpp, ProjectPaths.hpp,                 │
            │ LocalIpcServer.hpp   (src/platform/windows | posix)           │
            └───────────────────────────────────────────────────────────────┘
```

## Static libraries (CMake targets)

| Target | Contents | May depend on |
|---|---|---|
| `cc_platform` | `app/src/platform/**`: executable/runtime paths, processes, memory, termination, local IPC, asset resolver | OS libraries only (`cc::os_libs`), nlohmann/json |
| `cc_automation` | `AutomationBridge.cpp`: JSON-RPC framing over `LocalIpcServer` | `cc_platform` |
| `imgui_native` | Dear ImGui + GLFW/OpenGL backends + UI probe | GLFW, GLEW |
| `character_creator` | everything else (editor) | all of the above |

`platform_test` links only `cc_platform` + `cc_automation`, which keeps those two free of editor dependencies: if a
change makes them need OpenGL or editor headers, that test stops linking.

## Rules

1. **OS code stays in `cc_platform`.** Character, hair, garment and rendering code call `cc/platform/Platform.hpp`; they
   do not include `<windows.h>`, `<unistd.h>` or `<sys/*.h>`. Remaining exceptions are Linux-only diagnostics guarded by
   `#ifdef __linux__` (`/proc/vmstat` stall counters, `prctl` debugging aid).
2. **Assets via `cc::assets`.** Domain code receives resolved paths (or calls `cc::assets::resolve`). It never builds
   paths from the executable location or the working directory.
3. **One state model for UI and automation.** Manual edits and AI commands both go through the typed command tables
   (`command_apply.inl`) and the same undo history (`studioHistoryVersion`), so an AI edit is undoable and visible
   like a manual one. The bridge must not grow a parallel state path.
4. **The renderer does not know about the AI.** No model/provider code in the editor; the agent is a separate process
   reached only through the bridge.
5. **Main-thread ownership.** OpenGL and ImGui calls happen on the main thread (plus the capture worker's shared
   context). Background threads (bridge I/O, hair sim, garment fitting, pipeline jobs) hand results to the main thread.

## Known debt (not yet split)

| File | Lines | Mixed concerns | Next extraction |
|---|---|---|---|
| `src/main.cpp` (+ `main_loop.inl`, `bridge_dispatch.inl`, `fbh_scripted_modes.inl`) | ~8.7k (+2.6k, 2.4k, 1.1k) | startup, CLI, asset resolution, GL init, scripted benchmark modes, render loop, bridge dispatch | GL context + GPU identification (`cc/rendering`), CLI parsing (`cc/app/AppConfig`), scripted benchmark modes into their own TU |
| `src/CharacterCreatorUI.cpp` (+ 15 `*_ui.inl`) | ~4.9k | all panels in one TU | one TU per workspace panel |
| `src/BodySystem.cpp` | ~4.2k | SMPL deformation, garments, rendering, pose | body rendering vs body model |

These files are compiled as single translation units that include `.inl` fragments, which share local variables of
`main()`. Splitting them needs those locals turned into explicit state objects first; that is the next refactoring
step and should go in small, separately tested commits (see `docs/development/git_workflow.md`).
