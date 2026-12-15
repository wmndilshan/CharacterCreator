# GPU rendering on Windows

This page explains how the editor picks a GPU on Windows, how to prove which
GPU is actually rendering, and which OpenGL features the renderer relies on.

## Requirements

The renderer needs an **OpenGL 3.3 core profile** context. All 49 shaders
start with `#version 330 core`. Every GL feature the editor uses is part of
GL 3.3 core:

| Feature | Used for |
|---|---|
| Texture buffer objects (`GL_TEXTURE_BUFFER`) | skinning / morph data on the GPU |
| 3D textures | lookup tables |
| `RGBA16F` / `RGBA32F` render targets | HDR passes |
| Multisample framebuffers | 4x MSAA viewport |
| Timer queries (`GL_TIME_ELAPSED`) | GPU frame timing |
| Fence sync, `glMapBufferRange` | asynchronous capture readback |

GL 4.x is not required. Extension loading uses GLEW 2.2.0, built statically
(`GLEW_STATIC`).

## Choosing the discrete GPU on hybrid laptops

Laptops with NVIDIA Optimus or AMD switchable graphics run OpenGL applications
on the integrated GPU unless the application asks otherwise. The editor asks by
exporting two symbols from `character-creator.exe` (see
`app/src/rendering/GpuInfo.cpp`):

```cpp
extern "C" __declspec(dllexport) DWORD NvOptimusEnablement = 1;
extern "C" __declspec(dllexport) int   AmdPowerXpressRequestHighPerformance = 1;
```

The drivers read these exports from the **executable** (not from a DLL) when
the process starts. To confirm they are present in a build:

```powershell
objdump -p build\windows-mingw-release\bin\character-creator.exe | Select-String "NvOptimus|PowerXpress"
```

The exports are a request, not a guarantee. A per-application setting in the
NVIDIA Control Panel or in Windows *Graphics settings* overrides them. Only the
runtime check below proves which GPU rendered.

## Proving which GPU is rendering

After the GL context is created, the editor queries `GL_VENDOR`,
`GL_RENDERER`, `GL_VERSION` and the context limits. It logs them at startup
and exposes them three ways:

1. **Log line** at startup, for example:
   `[gpu] NVIDIA GeForce GTX 950M/PCIe/SSE2 | NVIDIA Corporation | GL 3.3.0 NVIDIA 576.28 | GLSL 3.30 ... | VRAM 4096 MiB`
2. **`--gpu-report <file.json>`** writes the full record, including VRAM
   from `GL_NVX_gpu_memory_info` when available.
3. **AI bridge:** `studio.hello` includes a `gpu` summary, and `studio.gpu`
   (read-only) returns the full record.

To fail fast when the wrong GPU is active, pass **`--require-gpu <substring>`**.
The editor exits with code **3** if the renderer string does not contain the
substring (case-insensitive):

```powershell
tools\windows\run_editor.ps1 -RequireGpu NVIDIA
# or
character-creator.exe --require-gpu NVIDIA --gpu-report artifacts\gpu\probe.json
```

The record also flags known software rasterisers (renderer strings containing
`GDI Generic`, `llvmpipe`, `softpipe` or `Basic Render`) as `"software": true`.

## Verified on this machine

| Item | Value |
|---|---|
| GPU | NVIDIA GeForce GTX 950M (4 GiB), Optimus with Intel HD Graphics 530 |
| Driver | 32.0.15.7628 (GL reports `3.3.0 NVIDIA 576.28`) |
| Context | 3.3 core, GLSL 3.30, 359 extensions, 4x MSAA |
| Report | `artifacts/gpu/probe_default.json` (`"kind": "nvidia"`, `"software": false`) |

Control experiment: a minimal GLFW program built with the same toolchain
reported **Intel(R) HD Graphics 530** without the exports and **NVIDIA
GeForce GTX 950M** with them. On this laptop the exports are what moves
rendering to the NVIDIA GPU.

## Troubleshooting

| Symptom | Likely cause | Fix |
|---|---|---|
| Renderer is `Intel(R) HD Graphics …` | Windows or NVIDIA settings force the integrated GPU | NVIDIA Control Panel → Manage 3D settings → Program settings → add `character-creator.exe` → *High-performance NVIDIA processor*; or Windows Settings → Display → Graphics → *High performance* |
| Renderer is `GDI Generic` | No vendor OpenGL driver (remote desktop session or missing driver) | Run locally; install the vendor driver |
| `glfwInit` / window creation fails | Driver lacks GL 3.3 core | Update the GPU driver |
| Exit code 3 at startup | `--require-gpu` did not match | Check the logged renderer string; see the first row |

Remote Desktop sessions usually get a software or limited GL context. Run the
editor and its GPU tests from a local console session.

## Notes for CUDA / PyTorch

The photo pipeline uses **CPU** PyTorch on Windows. The GTX 950M is compute
capability 5.0 (sm_50), which current PyTorch CUDA builds no longer support.
This does not affect editor rendering, which uses only OpenGL.
