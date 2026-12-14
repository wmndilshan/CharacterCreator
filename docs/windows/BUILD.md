# Building Character Creator on Windows

The editor builds natively on Windows 10/11 with **MinGW-w64 GCC** and **Ninja** through CMake presets. No WSL,
X server, MSYS shell or Visual Studio is needed. (MSVC is not a supported toolchain yet: the code base has only been
built with GCC/Clang; the `windows-msvc-*` presets are intentionally absent until that is verified.)

## Verified toolchain

| Component | Version verified | Notes |
|---|---|---|
| Windows | 10 Home 22H2 (19045) | Windows 11 should behave the same |
| Compiler | MinGW-w64 GCC 12.2.0 (x86_64-ucrt-posix-seh, Brecht Sanders build), binutils 2.40 | UCRT runtime; C++20 |
| CMake | 3.26.4 | presets need ≥ 3.25 |
| Ninja | 1.11.1 | bundled with the MinGW distribution above |
| Python | 3.12.4 | photo pipeline, tests, asset tools |
| Node.js | 24.14.0 (npm 10.9.0) | AI assistant; Node 20+ works |
| GPU driver | NVIDIA 32.0.15.7628 (GTX 950M), Intel 31.0.101.2111 (HD 530) | OpenGL 3.3 core is the minimum |

The binaries are linked with `-static`, so `character-creator.exe` needs no MinGW DLLs next to it.

Dependencies that are not in the repository are fetched by CMake on the first configure (network needed once):
GLFW 3.4, GLM 1.0.1, GLEW 2.2.0 (`cmake/CCDependencies.cmake`). For an offline machine, pass local copies:
`-DFETCHCONTENT_SOURCE_DIR_GLFW=<dir> -DFETCHCONTENT_SOURCE_DIR_GLM=<dir> -DFETCHCONTENT_SOURCE_DIR_GLEW=<dir>`.

## Quick start (PowerShell)

```powershell
cd D:\CC\CharacterCreator

# 1. Python venv, pipeline packages, agent packages, asset check
.\tools\windows\setup.ps1 -Python "C:\Users\User\AppData\Local\Programs\Python\Python312\python.exe"

# 2. configure + build (editor, hair_cli, native tests)
.\tools\windows\build.ps1                      # = cmake --preset windows-mingw-release; cmake --build --preset ...

# 3. native tests
ctest --preset windows-mingw-release -LE slow   # unit tests + garment_engine_quick (~3 min)

# 4. run (assets are read from ..\CharacterCreatorAssets automatically)
.\tools\windows\run_editor.ps1
```

The same steps by hand:

```powershell
& "C:\Users\User\AppData\Local\Programs\Python\Python312\python.exe" -m venv .venv
.\.venv\Scripts\python.exe -m pip install -r requirements\windows-pipeline.txt -r requirements\testing.txt
.\.venv\Scripts\python.exe tools\cc_assets.py verify
cmake --preset windows-mingw-release
cmake --build --preset windows-mingw-release
ctest --preset windows-mingw-release -LE slow
build\windows-mingw-release\bin\character-creator.exe --body
```

## Presets

| Preset | Build dir | Notes |
|---|---|---|
| `windows-mingw-release` | `build/windows-mingw-release` | `-O3 -march=native` (with `-Wa,-muse-unaligned-vector-move`, see below) |
| `windows-mingw-debug` | `build/windows-mingw-debug` | `-O0 -g`, no `-march=native` |
| `linux-release`, `linux-debug` | `build/linux-*` | system GLFW/GLEW/GLM, as before |

`cmake -S app -B app/build` (what `scripts/build.sh` does on Linux) still works; the presets are the supported way on
Windows. Each preset has its own build directory, so object files of different configurations never mix.

## Toolchain notes

- **AVX and MinGW.** The Win64 ABI guarantees only 16-byte stack alignment, and GCC cannot realign the stack for
  32-byte AVX spills, so `-march=native` code can crash at random with aligned moves (`vmovaps`). The build passes
  `-Wa,-muse-unaligned-vector-move` (binutils ≥ 2.38), which makes the assembler emit unaligned moves instead.
  Use `-DCC_NATIVE_ARCH=OFF` for a binary that runs on other CPUs.
- **Big object files.** `main.cpp` is a single ~9k-line translation unit; it is compiled with `-Wa,-mbig-obj` and
  needs about 2.5 GB of RAM. `build.ps1` limits parallel jobs on machines with less than 12 GB.
- **Manifest.** `app/resources/windows/character-creator.rc` embeds an application manifest: UTF-8 active code page
  (narrow file APIs accept UTF-8 paths), per-monitor-v2 DPI awareness, long paths.
- **Console.** The editor keeps its console window so the `[gpu]`, `[assets]` and `[bridge]` log lines are visible.
  `-DCC_WIN32_GUI=ON` builds it as a GUI program without a console.
- **Rebuilding while the editor runs** fails at link time (Windows locks the running `.exe`); quit the editor first.

## Outputs

```
build\windows-mingw-release\bin\
  character-creator.exe     the editor
  hair_cli.exe              headless groom generation / audit
  platform_test.exe         platform layer: paths, assets, processes, bridge transport
  timeline_math_test.exe    animation model
  garment_engine_test.exe   clo3d garment engine (needs the clo3d avatar assets)
```
