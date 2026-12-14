# Architecture overview

Character Creator has three programs that talk through files and one local IPC endpoint:

```
┌──────────────────────── app/  (C++20, OpenGL 3.3 core, Dear ImGui, GLFW) ────────────────────────┐
│  Studio UI (CharacterCreatorUI + *_ui.inl)        Viewport renderer (app/shaders, GLSL 330 core)   │
│  Head: FLAME-topology mesh, rig, sculpt basis     Hair: core/include/fbhair (groom, sim, render)   │
│  Body: SMPL + ZD-ECN correctives, motion graph    Garments: vendored clo3d engine (XPBD fit)       │
│  Timeline / NLA / Graph editor, glTF export       Automation bridge (JSON-RPC 2.0)                 │
│  ───────────────────────────────────────────────────────────────────────────────────────────────  │
│  cc::platform  (Win32 | POSIX)      cc::assets  (asset overlay)      cc::rendering::GpuInfo         │
└──────────────┬───────────────────────────────────────────────────┬───────────────────────────────┘
               │ child process (argument vector, memory-capped)     │ named pipe (Windows) /
               │                                                     │ Unix socket (Linux)
┌──────────────▼──────────────┐                          ┌───────────▼─────────────────┐
│ pipeline/ (Python 3.12)      │                          │ agent/ (TypeScript, Node)    │
│ photo → FLAME head + skin    │                          │ LangGraph planner, typed     │
│ scan micro-detail bake       │                          │ tools, approvals, budgets    │
│ video → motion graph         │                          │ (DeepSeek / OpenAI-compat.)  │
└──────────────────────────────┘                          └──────────────────────────────┘
        runtime data: ..\CharacterCreatorAssets\assets (not in git; MANIFEST.sha256)
```

- **Editor** (`app/`): see [module_boundaries.md](module_boundaries.md) for the layering and the CMake targets.
- **Platform layer** (`app/include/cc/platform`, `app/src/platform/{windows,posix}`): executable and runtime paths,
  processes, memory, termination, local IPC. The only place with OS-specific code.
- **Assets** (`cc::assets`): resolves relative asset paths across the configured folders
  ([../windows/ASSETS.md](../windows/ASSETS.md)).
- **Automation bridge**: typed JSON-RPC commands (`cmd.*`, `garment.*`, `studio.*`, `photo.*`) executed on the main
  thread ([../windows/AI_BRIDGE.md](../windows/AI_BRIDGE.md)).
- **Pipeline** (`pipeline/`): started by the editor with the project's `.venv` interpreter; heavy steps run under
  `pipeline/safe_run.py` (cgroup scope on Linux, Job Object on Windows).
- **Agent** (`agent/`): a separate process that only uses the bridge ([../../agent/README.md](../../agent/README.md)).
- **Garment engine**: vendored clo3d headers ([clo3d_integration.md](clo3d_integration.md)).

The editor writes only to `artifacts/` (outputs, logs, captures) and `cache/` (previews, SDFs, garment fits), both
git-ignored, plus the user's saved Feature Editor presets.

Platform-specific details: [../windows/BUILD.md](../windows/BUILD.md),
[../windows/GPU_RENDERING.md](../windows/GPU_RENDERING.md), [../windows/TESTING.md](../windows/TESTING.md),
[../windows/KNOWN_LIMITATIONS.md](../windows/KNOWN_LIMITATIONS.md).
