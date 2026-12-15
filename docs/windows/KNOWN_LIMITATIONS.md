# Known limitations (Windows port)

What does not work, or has not been verified, on the native Windows build. Each item says whether it is
specific to Windows or was already present in the Linux baseline (`a89b496`, tag `baseline/linux-a89b496`).

## Toolchain and build

| Item | Status | Notes |
|---|---|---|
| MSVC | **Not supported** | The code has only been built with GCC/Clang. No MSVC compiler was available to verify it, so there are no `windows-msvc-*` presets. |
| Clang on Windows | Not verified | `D:\mingw64` ships clang 15, but the presets use GCC 12.2. |
| POSIX platform code on Linux | **Not compiled in this port** | `Platform_posix.cpp` and `LocalIpcServer_posix.cpp` hold the original Linux logic, moved behind the platform interface. No Linux machine was available, so the `linux-*` presets have not been built since the refactor. |
| `main.cpp` compile time | ~15–20 min at `-O3` | A single ~9,000-line translation unit (`-Wa,-mbig-obj`). Any change to a header it includes (for example `BodySystem.hpp`) rebuilds it. Splitting it up is tracked in `docs/architecture/module_boundaries.md`. |
| `-march=native` | Machine-specific binaries | Release builds target the build machine's CPU. Do not copy them to an older CPU. |

## Rendering

| Item | Status | Notes |
|---|---|---|
| Hybrid GPUs | Request, not guarantee | The exe exports `NvOptimusEnablement` / `AmdPowerXpressRequestHighPerformance`. A per-app override in the NVIDIA Control Panel or Windows Graphics settings wins. Use `--require-gpu NVIDIA` to fail fast (see `GPU_RENDERING.md`). |
| Remote Desktop | Not supported | RDP sessions usually get a software or limited GL context. |
| Face Mesh vertex pick at grazing angles | 1 of ~130 samples | `test_face_mesh.py girl`: one upper-eyelid vertex (815) at a grazing angle hits a surface behind the target. The Face5 head passes 18/18. Not determined whether this is specific to Windows or to the driver. |

## Performance

| Item | Status | Notes |
|---|---|---|
| Body animation | ~32 FPS mean, 1 % low (percentile) ~25 FPS | Was ~19 FPS at `b838639`. Still CPU-bound per posed frame: cloth body collision (~9 ms) and the pose collider (~6 ms) remain the largest stages, and the 30 FPS 1 % low target is **not** met. See `ANIMATION_PERFORMANCE.md`. |
| Cloth simulation | ~10 ms per step (CPU) | Holds 60 FPS with VSync; ~76 FPS uncapped. |

## Tests

Results of `tests/run_all.py` are in `TESTING.md`. The three failures that predated the port (`test_feature_editor`
`state.features`, agent e2e B's missing `tools/hair_tone.py`, agent e2e D's garment expectation) are fixed on
`feature/windows-production-hardening`; see `GUI_REGRESSIONS.md` and `AGENT_TESTING.md`.

| Suite / scenario | Failure | Cause |
|---|---|---|
| `test_garment.py`, `test_capture.py` | `CONTROL_OCCLUDED` / `CONTROL_CLIPPED` together, once in five runs | Layout errors consistent with an editor window that came up smaller than configured. Not reproduced; open. |

## AI assistant

| Item | Status | Notes |
|---|---|---|
| Live model (DeepSeek / OpenAI-compatible) | Verified once | One live DeepSeek run completed with every change verified (`AGENT_TESTING.md`). Text only: viewport images are not sent to the cloud (`FB_CLOUD_VISION` unset). One run is not a model-quality evaluation. |
| Bridge reach | Local only, by design | Named pipe with `PIPE_REJECT_REMOTE_CLIENTS` and a DACL for the current user only. There is no network listener. |

## Photo pipeline

| Item | Status | Notes |
|---|---|---|
| GPU acceleration | CPU only | The GTX 950M is compute capability 5.0, which current PyTorch CUDA wheels do not support. The pipeline uses `torch` CPU wheels. Photo builds are slower than on a CUDA machine. |
| Memory caps | Job Objects | `pipeline/safe_run.py` caps each step with a Windows Job Object. A cap hit exits with 137 (like an OOM kill on Linux), and not enough free memory to start exits with 75. |

## Licensing

Building and running on Windows changes nothing about the asset licences. FLAME 2020 and SMPL are
**non-commercial research** licences, and the editor marks exports accordingly. A working Windows build does not
make the project commercially distributable.
