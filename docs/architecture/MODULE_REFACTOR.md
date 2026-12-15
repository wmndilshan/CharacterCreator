# Module refactor: main.cpp (production-hardening branch)

## Starting point

`app/src/main.cpp` is a single translation unit:

- `main.cpp` itself, 8,726 lines;
- `main_loop.inl` (2,705), `bridge_dispatch.inl` (2,457), `fbh_scripted_modes.inl` (1,150), `command_apply.inl`,
  `bridge_state.inl` and `photo_adopt.inl`.

That is about 15,000 lines, and `main()` alone runs from its start through the frame loop, the bridge dispatch
and the scripted modes. The bridge and UI handlers are lambdas that capture `main()`'s locals by reference, such
as `meshData`, `controller`, `exprParams`, `camera` and `gpuMesh`. That is why the code can't be split by cutting
files: every extraction first needs those locals turned into an explicit context object.

Compile time measured alone (same flags as the build; i7-6700HQ, MinGW GCC 12.2):

| main.cpp at | Time |
|---|---|
| -O3 (before) | 1,059 s |
| -O2 | 647 s |
| -O1 | 326 s |

## Done on this branch

| Step | Effect |
|---|---|
| **Optimisation level of the glue TU.** `CC_MAIN_TU_OPT` (CMake cache, default `-O2`) applies to `main.cpp` only. The per-vertex hot paths live in their own TUs, which stay at -O3: `AnatomyController`, `BodySystem`, `Mesh`, `FBHair*`, clo3d and `MeshEditor`. -O1 was tried first. It cost 30 % capture and 5 % hairstyle-switch latency, which is why the default is -O2; the A/B is in `docs/windows/BUILD_OPTIMIZATION.md`. | A rebuild after a main.cpp change takes about 10 min, down from about 20. |
| **`StbImageWrite.cpp`.** The stb_image_write implementation moved out of main.cpp into its own -O3 TU. The PNG encoder dominates `studio.capture_viewport`. | Capture latency no longer depends on main.cpp's optimisation level. |
| **`cc/app/AppConfig`.** `AppConfig` (startup configuration), `parseArgs`, `configureAssetRoots`, `resolveExistingPath` and `parsePresetName` moved to `include/cc/app/AppConfig.hpp` and `src/app/AppConfig.cpp` (namespace `cc::app`). Behaviour is unchanged, and `main.cpp` imports them with using-declarations. | main.cpp 8,726 → 8,206 lines. The command line can now be unit-tested and changed without the 15k-line TU. |
| **`cc_perf`** static library (`CpuProfiler`), outside main.cpp. main.cpp only calls `CC_PERF_SCOPE` and `frameEnd`. | Profiling has no main.cpp dependency. |

## Next extractions (ordered by value and risk)

1. **`StudioContext`.** A struct holding references to the editor state now captured by the lambdas:
   `meshData`, `controller`, `exprParams`, `noseParams`, `camera`, `gpuMesh`, `browRenderer`, `timeline`, `light`,
   the research state, `gBody` and `gFBH`. Create it once in `main()`. This is the enabling step for everything
   below.
2. **`bridge_dispatch.inl` → `src/app/BridgeDispatch.cpp`.** It takes `StudioContext&`. It is 2.5k lines, the
   largest block, and the one that changes most often with the agent work.
3. **`fbh_scripted_modes.inl` → `src/app/ScriptedModes.cpp`.** These are benchmark and capture-suite modes,
   which run only from the command line.
4. **GL context and window creation → `cc/rendering/Context`.** This sits next to `GpuInfo`.
5. **`evaluateAndUpload` / `syncBody` → `src/app/FaceBodyCoupling.cpp`.** These are the per-frame glue. They are
   small, but they are what the frame profiler reports as `face.evaluate_upload` and `body.sync`.

Each step must keep `ctest -L unit`, `tests/run_all.py` and the agent e2e suite green. Each step should land as
its own commit with a build-time measurement.
