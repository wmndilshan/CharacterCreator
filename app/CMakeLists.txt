cmake_minimum_required(VERSION 3.20)
project(CharacterCreator VERSION 1.0 LANGUAGES C CXX)

# This file can be configured on its own (cmake -S app, as scripts/build.sh does on Linux) or through the
# repository-root CMakeLists.txt / CMakePresets.json (Windows and the presets).

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_RUNTIME_OUTPUT_DIRECTORY)
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
endif()
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release)
endif()

option(CC_BUILD_TESTS "Build the native unit tests" ON)

set(CC_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/..")
set(CC_CORE_INCLUDE "${CC_ROOT}/core/include")
set(CC_THIRD_PARTY "${CMAKE_CURRENT_SOURCE_DIR}/third_party")

list(APPEND CMAKE_MODULE_PATH "${CC_ROOT}/cmake")
include(CCCompilerOptions)
include(CCDependencies)
find_package(OpenMP)

# The editor is a GUI program on Windows only in release packaging; during development the console stays visible
# so the [bridge]/[gpu] log lines can be read. CC_WIN32_GUI=ON hides it.
option(CC_WIN32_GUI "Build the Windows editor without a console window" OFF)

# Release flags: the editor's per-vertex skin/hair loops rely on -O3 (the old build hard-coded it).
set(CC_OPT_FLAGS $<$<AND:$<NOT:$<CONFIG:Debug>>,$<CXX_COMPILER_ID:GNU,Clang>>:-O3>)

# ---------------------------------------------------------------- platform layer (cc::platform, cc::assets)
# Everything that differs between Windows and Linux lives here; the editor sources call only these interfaces.
add_library(cc_platform STATIC
    src/platform/common/AssetResolver.cpp
    src/platform/common/ProjectPaths.cpp
    $<IF:$<BOOL:${WIN32}>,src/platform/windows/Platform_win32.cpp,src/platform/posix/Platform_posix.cpp>
    $<IF:$<BOOL:${WIN32}>,src/platform/windows/LocalIpcServer_win32.cpp,src/platform/posix/LocalIpcServer_posix.cpp>
)
target_include_directories(cc_platform PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include" "${CC_THIRD_PARTY}")
target_link_libraries(cc_platform PUBLIC cc::os_libs)
cc_target_warnings(cc_platform)
cc_target_platform_defs(cc_platform)

# ---------------------------------------------------------------- automation bridge (JSON-RPC framing over LocalIpcServer)
add_library(cc_automation STATIC src/AutomationBridge.cpp)
target_include_directories(cc_automation PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include" "${CC_THIRD_PARTY}")
target_link_libraries(cc_automation PUBLIC cc_platform)
cc_target_warnings(cc_automation)
cc_target_platform_defs(cc_automation)

# ---------------------------------------------------------------- Dear ImGui (vendored, third_party/imgui)
set(IMGUI_DIR "${CC_THIRD_PARTY}/imgui")
add_library(imgui_native STATIC
    "${IMGUI_DIR}/imgui.cpp"
    "${IMGUI_DIR}/imgui_draw.cpp"
    "${IMGUI_DIR}/imgui_tables.cpp"
    "${IMGUI_DIR}/imgui_widgets.cpp"
    "${IMGUI_DIR}/backends/imgui_impl_glfw.cpp"
    "${IMGUI_DIR}/backends/imgui_impl_opengl3.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/UiProbe.cpp"
)
target_include_directories(imgui_native PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${IMGUI_DIR}"
    "${IMGUI_DIR}/backends"
)
target_link_libraries(imgui_native PUBLIC cc::glfw cc::glew OpenGL::GL)
# UI probe hooks (src/UiProbe.cpp) used by the automation bridge and the GUI tests
target_compile_definitions(imgui_native PUBLIC IMGUI_IMPL_OPENGL_LOADER_GLEW IMGUI_ENABLE_TEST_ENGINE)

# ---------------------------------------------------------------- Character Creator editor
add_executable(character_creator
    src/main.cpp
    src/Shader.cpp
    src/Camera.cpp
    src/Mesh.cpp
    src/MeshLoader.cpp
    src/Texture.cpp
    src/AnatomyController.cpp
    src/ExportManager.cpp
    src/HairRenderer.cpp
    src/FBHairRenderer.cpp
    src/FBHairStudio.cpp
    src/FBBrowRenderer.cpp
    src/CharacterCreatorUI.cpp
    src/BodySystem.cpp
    src/BodyMotion.cpp
    src/Timeline.cpp
    src/TimelineChannels.cpp
    src/GltfExporter.cpp
    src/GarmentEngine.cpp
    src/WearablesEngine.cpp
    src/MeshEditor.cpp
    src/PreviewService.cpp
    src/body/smpl_body.cpp
    src/body/skin_assets.cpp
    src/body/skin_spectral.cpp
    src/rendering/GpuInfo.cpp
)
set_target_properties(character_creator PROPERTIES OUTPUT_NAME "character-creator")
if(WIN32 AND CC_WIN32_GUI)
    set_target_properties(character_creator PROPERTIES WIN32_EXECUTABLE ON)
endif()
target_include_directories(character_creator PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/include/body"
    "${CC_CORE_INCLUDE}"
    "${CC_THIRD_PARTY}"
    "${CC_THIRD_PARTY}/stb"
)
target_link_libraries(character_creator PRIVATE imgui_native cc_automation cc_platform cc::glfw cc::glew cc::glm)
if(OpenMP_CXX_FOUND)
    target_link_libraries(character_creator PRIVATE OpenMP::OpenMP_CXX)
endif()
target_compile_options(character_creator PRIVATE ${CC_OPT_FLAGS})
cc_target_arch_flags(character_creator)
cc_target_warnings(character_creator)
cc_target_platform_defs(character_creator)
if(MINGW)
    # main.cpp is one very large translation unit (≈2.5 GB peak in GCC); big-obj lifts the COFF section limit.
    target_compile_options(character_creator PRIVATE -Wa,-mbig-obj)
    # A self-contained .exe: no libstdc++-6.dll / libgcc / libwinpthread next to it.
    target_link_options(character_creator PRIVATE -static-libgcc -static-libstdc++ -static)
endif()
# vendored clo3d garment engine (header-only, third_party/clo3d)
set_source_files_properties(src/main.cpp src/GarmentEngine.cpp src/BodySystem.cpp src/WearablesEngine.cpp src/CharacterCreatorUI.cpp PROPERTIES
    INCLUDE_DIRECTORIES "${CC_THIRD_PARTY}/clo3d"
    COMPILE_OPTIONS "-Wno-unused-parameter;-Wno-sign-compare;-Wno-unused-variable;-Wno-unused-function")

# Shaders and fonts are read at run time from the source tree (see cc::assets / docs/windows/ASSETS.md), so a
# rebuilt shader needs no re-link.

# ---------------------------------------------------------------- command-line tools
# Headless groom generation / audit (hair core without OpenGL)
add_executable(hair_cli tools/hair_cli.cpp)
target_include_directories(hair_cli PRIVATE "${CC_CORE_INCLUDE}" "${CC_THIRD_PARTY}" "${CC_THIRD_PARTY}/stb")
target_link_libraries(hair_cli PRIVATE cc::glm)
target_compile_options(hair_cli PRIVATE $<$<NOT:$<CONFIG:Debug>>:-O2>)
cc_target_arch_flags(hair_cli)
cc_target_platform_defs(hair_cli)
if(OpenMP_CXX_FOUND)
    target_link_libraries(hair_cli PRIVATE OpenMP::OpenMP_CXX)
endif()
if(MINGW)
    target_link_options(hair_cli PRIVATE -static-libgcc -static-libstdc++ -static)
endif()

# ---------------------------------------------------------------- native unit tests
if(CC_BUILD_TESTS)
    enable_testing()
    # garment engine: clo3d document -> commands -> fit -> per-garment metrics (no OpenGL)
    add_executable(garment_engine_test "${CC_ROOT}/tests/native/garment_engine_test.cpp" src/GarmentEngine.cpp)
    target_include_directories(garment_engine_test PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/include" "${CMAKE_CURRENT_SOURCE_DIR}/include/body"
        "${CC_THIRD_PARTY}" "${CC_THIRD_PARTY}/clo3d")
    target_link_libraries(garment_engine_test PRIVATE cc_platform cc::glm Threads::Threads)
    if(OpenMP_CXX_FOUND)
        target_link_libraries(garment_engine_test PRIVATE OpenMP::OpenMP_CXX)
    endif()
    target_compile_options(garment_engine_test PRIVATE ${CC_OPT_FLAGS} -w)
    cc_target_arch_flags(garment_engine_test)
    cc_target_platform_defs(garment_engine_test)
    if(MINGW)
        target_compile_options(garment_engine_test PRIVATE -Wa,-mbig-obj)
        target_link_options(garment_engine_test PRIVATE -static-libgcc -static-libstdc++ -static)
    endif()
    # needs the garment-engine avatar (assets/clo3d); the test locates it through cc::assets
    add_test(NAME garment_engine COMMAND garment_engine_test)
    set_tests_properties(garment_engine PROPERTIES LABELS "assets" TIMEOUT 1800)

    # animation model: interpolation, NLA, quaternion joints, JSON round trip
    add_executable(timeline_math_test "${CC_ROOT}/tests/native/timeline_math_test.cpp" src/Timeline.cpp)
    target_include_directories(timeline_math_test PRIVATE include "${CC_THIRD_PARTY}/nlohmann" "${CC_THIRD_PARTY}")
    target_link_libraries(timeline_math_test PRIVATE cc::glm)
    cc_target_platform_defs(timeline_math_test)
    if(MINGW)
        target_link_options(timeline_math_test PRIVATE -static-libgcc -static-libstdc++ -static)
    endif()
    add_test(NAME timeline_math COMMAND timeline_math_test)
    set_tests_properties(timeline_math PROPERTIES LABELS "unit")

    # platform layer: project-root discovery, asset overlay resolution, process launch, bridge transport round trip
    add_executable(platform_test "${CC_ROOT}/tests/native/platform_test.cpp")
    target_link_libraries(platform_test PRIVATE cc_automation cc_platform)
    cc_target_platform_defs(platform_test)
    if(MINGW)
        target_link_options(platform_test PRIVATE -static-libgcc -static-libstdc++ -static)
    endif()
    add_test(NAME platform COMMAND platform_test)
    set_tests_properties(platform PROPERTIES LABELS "unit")
endif()
