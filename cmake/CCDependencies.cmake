# Third-party libraries for the editor.
#
# Linux (default): GLFW, GLEW and GLM come from the system packages (scripts/install_deps.sh), as before.
# Windows: no system packages exist for these, so they are fetched at configure time and built with the
# project's own compiler (no ABI mixing between MinGW and MSVC builds). The fetched versions are pinned.
#
# Offline builds: point FetchContent at local copies, e.g.
#   -DFETCHCONTENT_SOURCE_DIR_GLFW=D:/clo3d/build/_deps/glfw-src
#   -DFETCHCONTENT_SOURCE_DIR_GLM=D:/clo3d/build/_deps/glm-src
#   -DFETCHCONTENT_SOURCE_DIR_GLEW=<unpacked glew-2.2.0>
#
# Every caller links the same three interface targets, whichever way they were found:
#   cc::glfw  cc::glew  cc::glm

include_guard(GLOBAL)

if(WIN32)
    set(_cc_fetch_default ON)
else()
    set(_cc_fetch_default OFF)
endif()
option(CC_FETCH_DEPS "Fetch GLFW, GLEW and GLM instead of using system packages" ${_cc_fetch_default})

find_package(OpenGL REQUIRED)
find_package(Threads REQUIRED)

if(CC_FETCH_DEPS)
    include(FetchContent)

    # ---- GLFW 3.4 (same release the clo3d engine builds against)
    set(GLFW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
    set(GLFW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(GLFW_INSTALL OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(glfw
        URL https://github.com/glfw/glfw/releases/download/3.4/glfw-3.4.zip
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE)

    # ---- GLM 1.0.1 (header-only; only its include directory is used)
    FetchContent_Declare(glm
        URL https://github.com/g-truc/glm/archive/refs/tags/1.0.1.zip
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE)

    # ---- GLEW 2.2.0 release archive (contains the generated glew.c; the git tree does not)
    FetchContent_Declare(glew
        URL https://github.com/nigels-com/glew/releases/download/glew-2.2.0/glew-2.2.0.zip
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE)

    FetchContent_MakeAvailable(glfw)
    FetchContent_GetProperties(glm)
    if(NOT glm_POPULATED)
        FetchContent_Populate(glm)
    endif()
    FetchContent_GetProperties(glew)
    if(NOT glew_POPULATED)
        FetchContent_Populate(glew)
    endif()

    add_library(cc_glfw INTERFACE)
    target_link_libraries(cc_glfw INTERFACE glfw)

    add_library(cc_glm INTERFACE)
    target_include_directories(cc_glm SYSTEM INTERFACE "${glm_SOURCE_DIR}")

    # GLEW is compiled into the program (GLEW_STATIC): no glew32.dll to ship or to mismatch.
    add_library(cc_glew_static STATIC "${glew_SOURCE_DIR}/src/glew.c")
    target_include_directories(cc_glew_static SYSTEM PUBLIC "${glew_SOURCE_DIR}/include")
    target_compile_definitions(cc_glew_static PUBLIC GLEW_STATIC GLEW_NO_GLU)
    target_link_libraries(cc_glew_static PUBLIC OpenGL::GL)
    set_target_properties(cc_glew_static PROPERTIES POSITION_INDEPENDENT_CODE ON)
    add_library(cc_glew INTERFACE)
    target_link_libraries(cc_glew INTERFACE cc_glew_static)
else()
    find_package(glfw3 3.3 REQUIRED)
    find_package(GLEW REQUIRED)
    find_path(GLM_INCLUDE_DIR glm/glm.hpp)
    if(NOT GLM_INCLUDE_DIR)
        message(FATAL_ERROR "GLM headers not found (install libglm-dev)")
    endif()
    add_library(cc_glfw INTERFACE)
    target_link_libraries(cc_glfw INTERFACE glfw)
    add_library(cc_glm INTERFACE)
    target_include_directories(cc_glm SYSTEM INTERFACE "${GLM_INCLUDE_DIR}")
    add_library(cc_glew INTERFACE)
    target_link_libraries(cc_glew INTERFACE GLEW::GLEW)
endif()

add_library(cc::glfw ALIAS cc_glfw)
add_library(cc::glm ALIAS cc_glm)
add_library(cc::glew ALIAS cc_glew)

# ---- operating-system libraries used by the platform layer (app/src/platform)
add_library(cc_os_libs INTERFACE)
if(WIN32)
    # advapi32: user SID + security descriptor for the bridge pipe; shell32/ole32: known folders.
    target_link_libraries(cc_os_libs INTERFACE advapi32 shell32 ole32 psapi OpenGL::GL)
else()
    find_package(X11 REQUIRED)
    target_link_libraries(cc_os_libs INTERFACE X11::X11 ${CMAKE_DL_LIBS} OpenGL::GL)
endif()
target_link_libraries(cc_os_libs INTERFACE Threads::Threads)
add_library(cc::os_libs ALIAS cc_os_libs)
