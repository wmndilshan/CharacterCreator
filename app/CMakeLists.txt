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

# ---------------------------------------------------------------- CPU frame-stage profiler (cc::perf)
add_library(cc_perf STATIC src/perf/CpuProfiler.cpp)
target_include_directories(cc_perf PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_compile_options(cc_perf PRIVATE ${CC_OPT_FLAGS})
cc_target_warnings(cc_perf)
cc_target_platform_defs(cc_perf)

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
    src/app/AppConfig.cpp
    src/StbImageWrite.cpp
    src/GroomOps.cpp
    src/DetailOps.cpp
    src/Makeup.cpp
    src/Shader.cpp
    src/Camera.cpp
    src/Mesh.cpp
    src/MeshLoader.cpp
    src/Texture.cpp
    src/FaceDetail.cpp
    src/AnatomyController.cpp
    src/ExportManager.cpp
    src/HairRenderer.cpp
    src/FBHairRenderer.cpp
    src/FBHairStudio.cpp
    src/FBBrowRenderer.cpp
    src/FBLashRenderer.cpp
    src/FBBeardRenderer.cpp
    src/CharacterCreatorUI.cpp
    src/BodySystem.cpp
    src/HandFoot.cpp
    src/BodyMotion.cpp
    src/Timeline.cpp
    src/MotionLibrary.cpp
    src/FaceRig.cpp
    src/WrinkleMap.cpp
    src/FaceMuscles.cpp
    src/TimelineChannels.cpp
    src/GltfExporter.cpp
    src/GarmentEngine.cpp
    src/PatternSvg.cpp
    src/GarmentSewing.cpp
    src/WearablesEngine.cpp
    src/MeshEditor.cpp
    src/PreviewService.cpp
    src/body/smpl_body.cpp
    src/body/skin_assets.cpp
    src/body/skin_spectral.cpp
    src/rendering/GpuInfo.cpp
    src/rendering/RenderFeatures.cpp
    src/perf/AllocCounter.cpp
)
set_target_properties(character_creator PROPERTIES OUTPUT_NAME "character-creator")
if(WIN32)
    # manifest (UTF-8 code page, per-monitor DPI, long paths) + version info
    enable_language(RC)
    target_sources(character_creator PRIVATE resources/windows/character-creator.rc)
endif()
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
target_link_libraries(character_creator PRIVATE imgui_native cc_automation cc_platform cc_perf cc::glfw cc::glew cc::glm)
cc_link_openmp(character_creator)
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

# main.cpp is one ~15k-line translation unit (main() with the UI loop, bridge dispatch and scripted modes inlined from
# the .inl files). GCC's -O3 is superlinear on it: measured alone on the i7-6700HQ, -O1 326 s, -O2 647 s, -O3 1059 s.
# The per-vertex hot paths live in their own -O3 translation units (AnatomyController, BodySystem, Mesh, FBHair*,
# clo3d, StbImageWrite). -O2 measured equal to -O3 on FPS, hairstyle switch and capture latency; -O1 kept the FPS but
# made hairstyle switches ~4.5 % slower. docs/windows/BUILD_OPTIMIZATION.md has the A/B behind this default.
set(CC_MAIN_TU_OPT "-O2" CACHE STRING "Optimisation flag for app/src/main.cpp only (empty = the build type's flags)")
if(CC_MAIN_TU_OPT AND NOT MSVC)
    set_property(SOURCE src/main.cpp APPEND PROPERTY COMPILE_OPTIONS "${CC_MAIN_TU_OPT}")
endif()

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
cc_link_openmp(hair_cli)
if(MINGW)
    target_link_options(hair_cli PRIVATE -static-libgcc -static-libstdc++ -static)
endif()

# ---------------------------------------------------------------- native unit tests
if(CC_BUILD_TESTS)
    enable_testing()
    # garment engine: clo3d document -> commands -> fit -> per-garment metrics (no OpenGL)
    add_executable(garment_engine_test "${CC_ROOT}/tests/native/garment_engine_test.cpp" src/GarmentEngine.cpp src/PatternSvg.cpp src/GarmentSewing.cpp)
    target_include_directories(garment_engine_test PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/include" "${CMAKE_CURRENT_SOURCE_DIR}/include/body"
        "${CC_THIRD_PARTY}" "${CC_THIRD_PARTY}/clo3d")
    target_link_libraries(garment_engine_test PRIVATE cc_platform cc::glm cc::glew Threads::Threads)
    cc_link_openmp(garment_engine_test)
    target_compile_options(garment_engine_test PRIVATE ${CC_OPT_FLAGS} -w)
    cc_target_arch_flags(garment_engine_test)
    cc_target_platform_defs(garment_engine_test)
    if(MINGW)
        target_compile_options(garment_engine_test PRIVATE -Wa,-mbig-obj)
        target_link_options(garment_engine_test PRIVATE -static-libgcc -static-libstdc++ -static)
    endif()
    # clo3d garment engine against the real avatar data: every style drapes, converges and stays out of the body
    # It needs the runtime assets (assets/clo3d). Resolved like the editor's asset layers:
    # FB_ASSET_ROOT, then the sibling CharacterCreatorAssets checkout, then the project's own assets/.
    if(DEFINED ENV{FB_ASSET_ROOT})
        set(_cc_asset_default "$ENV{FB_ASSET_ROOT}")
    elseif(EXISTS "${CC_ROOT}/../CharacterCreatorAssets/assets/clo3d")
        get_filename_component(_cc_asset_default "${CC_ROOT}/../CharacterCreatorAssets/assets" ABSOLUTE)
    else()
        set(_cc_asset_default "${CC_ROOT}/assets")
    endif()
    set(CC_TEST_ASSET_ROOT "${_cc_asset_default}" CACHE PATH "Runtime asset directory used by asset-dependent tests")
    file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/test-output")
    add_test(NAME garment_engine_quick
             COMMAND garment_engine_test "${CC_TEST_ASSET_ROOT}/clo3d" "${CMAKE_BINARY_DIR}/test-output/garment_engine_quick.json" quick)
    set_tests_properties(garment_engine_quick PROPERTIES LABELS "assets" TIMEOUT 1800)
    add_test(NAME garment_engine_full
             COMMAND garment_engine_test "${CC_TEST_ASSET_ROOT}/clo3d" "${CMAKE_BINARY_DIR}/test-output/garment_engine_full.json")
    set_tests_properties(garment_engine_full PROPERTIES LABELS "assets;slow" TIMEOUT 3600)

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

    # photo dialog result text: profile decisions, reasons, inputs, refusals, malformed metadata (photo_status.hpp)
    add_executable(photo_status_test "${CC_ROOT}/tests/native/photo_status_test.cpp")
    target_include_directories(photo_status_test PRIVATE include "${CC_THIRD_PARTY}/nlohmann" "${CC_THIRD_PARTY}")
    cc_target_platform_defs(photo_status_test)
    if(MINGW)
        target_link_options(photo_status_test PRIVATE -static-libgcc -static-libstdc++ -static)
    endif()
    add_test(NAME photo_status COMMAND photo_status_test)
    set_tests_properties(photo_status PROPERTIES LABELS "unit")

    # platform layer: project-root discovery, asset overlay resolution, process launch, bridge transport round trip
    add_executable(platform_test "${CC_ROOT}/tests/native/platform_test.cpp")
    target_link_libraries(platform_test PRIVATE cc_automation cc_platform)
    cc_target_platform_defs(platform_test)
    if(MINGW)
        target_link_options(platform_test PRIVATE -static-libgcc -static-libstdc++ -static)
    endif()
    add_test(NAME platform COMMAND platform_test)
    set_tests_properties(platform PROPERTIES LABELS "unit")

    # bridge shutdown hang regression (e5a3af9): stop() must not wait on clients that stopped reading
    add_executable(ipc_shutdown_test "${CC_ROOT}/tests/native/ipc_shutdown_test.cpp")
    target_link_libraries(ipc_shutdown_test PRIVATE cc_platform Threads::Threads)
    cc_target_platform_defs(ipc_shutdown_test)
    if(MINGW)
        target_link_options(ipc_shutdown_test PRIVATE -static-libgcc -static-libstdc++ -static)
    endif()
    add_test(NAME ipc_shutdown COMMAND ipc_shutdown_test)
    set_tests_properties(ipc_shutdown PROPERTIES LABELS "unit" TIMEOUT 60)

    # printable sewing patterns: cut lines against analytic offsets, notches, labels, layout, A4 tiles (no assets)
    add_executable(pattern_svg_test "${CC_ROOT}/tests/native/pattern_svg_test.cpp" src/PatternSvg.cpp)
    target_include_directories(pattern_svg_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
    target_compile_options(pattern_svg_test PRIVATE ${CC_OPT_FLAGS})
    cc_target_platform_defs(pattern_svg_test)
    if(MINGW)
        target_link_options(pattern_svg_test PRIVATE -static-libgcc -static-libstdc++ -static)
    endif()
    add_test(NAME pattern_svg COMMAND pattern_svg_test)
    set_tests_properties(pattern_svg PROPERTIES LABELS "unit")

    # sewing check: seam status (matched / eased / gathered / mismatch), openings, suggested seams, edges by name (no assets)
    add_executable(sewing_report_test "${CC_ROOT}/tests/native/sewing_report_test.cpp" src/GarmentSewing.cpp)
    target_include_directories(sewing_report_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include" "${CC_THIRD_PARTY}")
    target_compile_options(sewing_report_test PRIVATE ${CC_OPT_FLAGS})
    cc_target_platform_defs(sewing_report_test)
    if(MINGW)
        target_link_options(sewing_report_test PRIVATE -static-libgcc -static-libstdc++ -static)
    endif()
    add_test(NAME sewing_report COMMAND sewing_report_test)
    set_tests_properties(sewing_report PROPERTIES LABELS "unit")

    # clo3d body collider: the parallel exterior hull equals its serial definition and is deterministic
    add_executable(body_collider_test "${CC_ROOT}/tests/native/body_collider_test.cpp")
    target_include_directories(body_collider_test PRIVATE "${CC_THIRD_PARTY}/clo3d" "${CC_THIRD_PARTY}")
    target_link_libraries(body_collider_test PRIVATE cc::glm Threads::Threads)
    cc_link_openmp(body_collider_test)
    target_compile_options(body_collider_test PRIVATE ${CC_OPT_FLAGS})
    cc_target_platform_defs(body_collider_test)
    if(MINGW)
        target_link_options(body_collider_test PRIVATE -static-libgcc -static-libstdc++ -static)
    endif()
    add_test(NAME body_collider COMMAND body_collider_test)
    set_tests_properties(body_collider PROPERTIES LABELS "unit")

    # manual (guide-driven) groom core on an analytic sphere: interpolation, modifiers, regions, masks, GPU-preview binding
    add_executable(manual_groom_test "${CC_ROOT}/tests/native/manual_groom_test.cpp")
    target_include_directories(manual_groom_test PRIVATE "${CC_CORE_INCLUDE}" "${CC_THIRD_PARTY}")
    target_link_libraries(manual_groom_test PRIVATE cc::glm)
    cc_link_openmp(manual_groom_test)
    target_compile_options(manual_groom_test PRIVATE ${CC_OPT_FLAGS})
    cc_target_platform_defs(manual_groom_test)
    if(MINGW)
        target_link_options(manual_groom_test PRIVATE -static-libgcc -static-libstdc++ -static)
    endif()
    add_test(NAME manual_groom COMMAND manual_groom_test)
    set_tests_properties(manual_groom PROPERTIES LABELS "unit" TIMEOUT 120)

    # scene lighting features without GL: key-light shadow fitting / texel snapping, pre-integrated skin LUT physics
    add_executable(render_features_test "${CC_ROOT}/tests/native/render_features_test.cpp" src/body/skin_assets.cpp)
    target_include_directories(render_features_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include" "${CMAKE_CURRENT_SOURCE_DIR}/include/body" "${CC_CORE_INCLUDE}")
    target_link_libraries(render_features_test PRIVATE cc::glm)
    cc_link_openmp(render_features_test)
    target_compile_options(render_features_test PRIVATE ${CC_OPT_FLAGS})
    cc_target_platform_defs(render_features_test)
    if(MINGW)
        target_link_options(render_features_test PRIVATE -static-libgcc -static-libstdc++ -static)
    endif()
    add_test(NAME render_features COMMAND render_features_test)
    set_tests_properties(render_features PROPERTIES LABELS "unit" TIMEOUT 120)

    # photographed hair map: decoding, sampling, strength, saved with the style
    add_executable(photo_hair_test "${CC_ROOT}/tests/native/photo_hair_test.cpp")
    target_include_directories(photo_hair_test PRIVATE "${CC_CORE_INCLUDE}" "${CC_THIRD_PARTY}")
    target_link_libraries(photo_hair_test PRIVATE cc::glm)
    target_compile_options(photo_hair_test PRIVATE ${CC_OPT_FLAGS})
    cc_target_platform_defs(photo_hair_test)
    if(MINGW)
        target_link_options(photo_hair_test PRIVATE -static-libgcc -static-libstdc++ -static)
    endif()
    add_test(NAME photo_hair COMMAND photo_hair_test)
    set_tests_properties(photo_hair PROPERTIES LABELS "unit")

    # hair combed as the style says, and its motion (skips without the head mesh)
    add_executable(hair_motion_test "${CC_ROOT}/tests/native/hair_motion_test.cpp")
    target_include_directories(hair_motion_test PRIVATE "${CC_CORE_INCLUDE}" "${CC_THIRD_PARTY}")
    target_link_libraries(hair_motion_test PRIVATE cc::glm)
    cc_link_openmp(hair_motion_test)
    target_compile_options(hair_motion_test PRIVATE ${CC_OPT_FLAGS})
    cc_target_platform_defs(hair_motion_test)
    if(MINGW)
        target_link_options(hair_motion_test PRIVATE -static-libgcc -static-libstdc++ -static)
    endif()
    add_test(NAME hair_motion COMMAND hair_motion_test "${CC_ROOT}/assets/heads/face5_ohp_head.obj")
    set_tests_properties(hair_motion PROPERTIES LABELS "unit")

    # finger / toe joints, hand and foot shape, nails on the body model (skips without the licensed asset)
    add_executable(hand_foot_test "${CC_ROOT}/tests/native/hand_foot_test.cpp" src/HandFoot.cpp src/body/smpl_body.cpp)
    target_include_directories(hand_foot_test PRIVATE include include/body src "${CC_CORE_INCLUDE}" "${CC_THIRD_PARTY}")
    target_link_libraries(hand_foot_test PRIVATE cc::glm)
    target_compile_options(hand_foot_test PRIVATE ${CC_OPT_FLAGS})
    cc_target_platform_defs(hand_foot_test)
    if(MINGW)
        target_link_options(hand_foot_test PRIVATE -static-libgcc -static-libstdc++ -static)
    endif()
    add_test(NAME hand_foot COMMAND hand_foot_test "${CC_ROOT}/assets/body/smpl")
    set_tests_properties(hand_foot PROPERTIES LABELS "unit")

    # groom expression language: grammar, functions, context variables, determinism, errors, limits
    add_executable(groom_expr_test "${CC_ROOT}/tests/native/groom_expr_test.cpp")
    target_include_directories(groom_expr_test PRIVATE "${CC_CORE_INCLUDE}" "${CC_THIRD_PARTY}")
    target_link_libraries(groom_expr_test PRIVATE cc::glm)
    target_compile_options(groom_expr_test PRIVATE ${CC_OPT_FLAGS})
    cc_target_platform_defs(groom_expr_test)
    if(MINGW)
        target_link_options(groom_expr_test PRIVATE -static-libgcc -static-libstdc++ -static)
    endif()
    add_test(NAME groom_expr COMMAND groom_expr_test)
    set_tests_properties(groom_expr PROPERTIES LABELS "unit")

    # CPU frame-stage profiler: stage accounting, percentiles, ring wrap, thread filtering
    add_executable(perf_profiler_test "${CC_ROOT}/tests/native/perf_profiler_test.cpp")
    target_link_libraries(perf_profiler_test PRIVATE cc_perf Threads::Threads)
    cc_target_platform_defs(perf_profiler_test)
    if(MINGW)
        target_link_options(perf_profiler_test PRIVATE -static-libgcc -static-libstdc++ -static)
    endif()
    add_test(NAME perf_profiler COMMAND perf_profiler_test)
    set_tests_properties(perf_profiler PROPERTIES LABELS "unit")

    add_executable(face_detail_test "${CC_ROOT}/tests/native/face_detail_test.cpp" src/FaceDetail.cpp src/Texture.cpp src/StbImageWrite.cpp)
    target_include_directories(face_detail_test PRIVATE include "${CC_THIRD_PARTY}" "${CC_THIRD_PARTY}/stb")
    target_link_libraries(face_detail_test PRIVATE cc::glew OpenGL::GL)
    cc_target_warnings(face_detail_test)
    cc_target_platform_defs(face_detail_test)
    if(MINGW)
        target_link_options(face_detail_test PRIVATE -static-libgcc -static-libstdc++ -static)
    endif()
    add_test(NAME face_detail COMMAND face_detail_test)
    set_tests_properties(face_detail PROPERTIES LABELS "unit" TIMEOUT 60)

    add_executable(photo_expression_test "${CC_ROOT}/tests/native/photo_expression_test.cpp" src/AnatomyController.cpp src/Mesh.cpp)
    target_include_directories(photo_expression_test PRIVATE include "${CC_CORE_INCLUDE}" "${CC_THIRD_PARTY}")
    target_link_libraries(photo_expression_test PRIVATE cc_perf cc::glew cc::glm OpenGL::GL Threads::Threads)
    cc_link_openmp(photo_expression_test)
    cc_target_platform_defs(photo_expression_test)
    if(MINGW)   # like every other test: a libstdc++ DLL on PATH from another toolchain fails with 0xc0000139
        target_link_options(photo_expression_test PRIVATE -static-libgcc -static-libstdc++ -static)
    endif()
    add_test(NAME photo_expression COMMAND photo_expression_test)
    set_tests_properties(photo_expression PROPERTIES LABELS "unit" TIMEOUT 60)

    add_executable(skin_strain_test "${CC_ROOT}/tests/native/skin_strain_test.cpp" src/Mesh.cpp)
    target_include_directories(skin_strain_test PRIVATE include "${CC_THIRD_PARTY}")
    target_link_libraries(skin_strain_test PRIVATE cc::glew cc::glm OpenGL::GL)
    cc_target_platform_defs(skin_strain_test)
    if(MINGW)
        target_link_options(skin_strain_test PRIVATE -static-libgcc -static-libstdc++ -static)
    endif()
    add_test(NAME skin_strain COMMAND skin_strain_test)
    set_tests_properties(skin_strain PROPERTIES LABELS "unit" TIMEOUT 30)
endif()
