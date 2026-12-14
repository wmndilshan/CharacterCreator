cmake_minimum_required(VERSION 3.16)
project(CharacterCreator VERSION 1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

option(CC_NATIVE_ARCH "Optimise for the build machine (-march=native)" ON)
option(CC_BUILD_TESTS "Build the native unit tests" ON)

set(CC_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/..")
set(CC_CORE_INCLUDE "${CC_ROOT}/core/include")
set(CC_THIRD_PARTY "${CMAKE_CURRENT_SOURCE_DIR}/third_party")

find_package(OpenGL REQUIRED)
find_package(Threads REQUIRED)
find_package(X11 REQUIRED)
find_package(glfw3 3.3 REQUIRED)
find_package(GLEW REQUIRED)
find_package(OpenMP)

# GLM is header-only (system package)
find_path(GLM_INCLUDE_DIR glm/glm.hpp)
if(NOT GLM_INCLUDE_DIR)
    message(FATAL_ERROR "GLM headers not found (install libglm-dev)")
endif()

set(CC_ARCH_FLAGS "")
if(CC_NATIVE_ARCH)
    set(CC_ARCH_FLAGS -march=native)
endif()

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
target_link_libraries(imgui_native PUBLIC glfw OpenGL::GL GLEW::GLEW)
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
    src/AutomationBridge.cpp
    src/TimelineChannels.cpp
    src/GltfExporter.cpp
    src/GarmentEngine.cpp
    src/WearablesEngine.cpp
    src/MeshEditor.cpp
    src/PreviewService.cpp
    src/body/smpl_body.cpp
    src/body/skin_assets.cpp
    src/body/skin_spectral.cpp
)
set_target_properties(character_creator PROPERTIES OUTPUT_NAME "character-creator")
target_include_directories(character_creator PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/include/body"
    "${CC_CORE_INCLUDE}"
    "${CC_THIRD_PARTY}"
    "${CC_THIRD_PARTY}/stb"
    "${GLM_INCLUDE_DIR}"
)
target_link_libraries(character_creator PRIVATE
    imgui_native glfw GLEW::GLEW OpenGL::GL X11::X11 Threads::Threads ${CMAKE_DL_LIBS})
if(OpenMP_CXX_FOUND)
    target_link_libraries(character_creator PRIVATE OpenMP::OpenMP_CXX)
endif()
target_compile_options(character_creator PRIVATE -O3 ${CC_ARCH_FLAGS} -Wall -Wextra)
# vendored clo3d garment engine (header-only, third_party/clo3d)
set_source_files_properties(src/main.cpp src/GarmentEngine.cpp src/BodySystem.cpp src/WearablesEngine.cpp src/CharacterCreatorUI.cpp PROPERTIES
    INCLUDE_DIRECTORIES "${CC_THIRD_PARTY}/clo3d"
    COMPILE_OPTIONS "-Wno-unused-parameter;-Wno-sign-compare;-Wno-unused-variable;-Wno-unused-function")

# ---------------------------------------------------------------- command-line tools
# Headless groom generation / audit (hair core without OpenGL)
add_executable(hair_cli tools/hair_cli.cpp)
target_include_directories(hair_cli PRIVATE "${CC_CORE_INCLUDE}" "${CC_THIRD_PARTY}" "${CC_THIRD_PARTY}/stb" "${GLM_INCLUDE_DIR}")
target_compile_options(hair_cli PRIVATE -O2 ${CC_ARCH_FLAGS})
if(OpenMP_CXX_FOUND)
    target_link_libraries(hair_cli PRIVATE OpenMP::OpenMP_CXX)
endif()

# ---------------------------------------------------------------- native unit tests
if(CC_BUILD_TESTS)
    enable_testing()
    # garment engine: clo3d document -> commands -> fit -> per-garment metrics (no OpenGL)
    add_executable(garment_engine_test "${CC_ROOT}/tests/native/garment_engine_test.cpp" src/GarmentEngine.cpp)
    target_include_directories(garment_engine_test PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/include" "${CMAKE_CURRENT_SOURCE_DIR}/include/body"
        "${CC_THIRD_PARTY}" "${CC_THIRD_PARTY}/clo3d" "${GLM_INCLUDE_DIR}")
    target_link_libraries(garment_engine_test PRIVATE Threads::Threads)
    if(OpenMP_CXX_FOUND)
        target_link_libraries(garment_engine_test PRIVATE OpenMP::OpenMP_CXX)
    endif()
    target_compile_options(garment_engine_test PRIVATE -O3 ${CC_ARCH_FLAGS} -w)

    # animation model: interpolation, NLA, quaternion joints, JSON round trip
    add_executable(timeline_math_test "${CC_ROOT}/tests/native/timeline_math_test.cpp" src/Timeline.cpp)
    target_include_directories(timeline_math_test PRIVATE include "${CC_THIRD_PARTY}/nlohmann" "${CC_THIRD_PARTY}" "${GLM_INCLUDE_DIR}")
    add_test(NAME timeline_math COMMAND timeline_math_test)
endif()
