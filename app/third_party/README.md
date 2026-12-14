# Vendored third-party code

These libraries are bundled so the editor builds offline with no extra downloads.

| Library | Version | Licence | Notice |
|---|---|---|---|
| [Dear ImGui](https://github.com/ocornut/imgui) | 1.92.9 WIP (docking branch) | MIT | `imgui/LICENSE.txt` |
| [nlohmann/json](https://github.com/nlohmann/json) | 3.11.3 (single header) | MIT | SPDX header in `nlohmann/json.hpp` |
| [stb_image / stb_image_write](https://github.com/nothings/stb) | 2.x | MIT / public domain | end of each header |
| clo3d garment engine | header subset | owned by this project's author | `clo3d/PROVENANCE.md` |

The UI probe hooks in `../src/UiProbe.cpp` extend ImGui. They are compiled in only with `IMGUI_ENABLE_TEST_ENGINE`,
which the CMake build sets.

System libraries resolved at build time are listed in the top-level README: GLFW (zlib), GLEW (BSD/MIT), GLM (MIT),
OpenGL and X11.
