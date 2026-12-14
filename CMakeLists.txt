cmake_minimum_required(VERSION 3.20)
# Repository entry point for CMake presets (CMakePresets.json). The editor, its platform layer and the native tests are
# defined in app/CMakeLists.txt, which can still be configured directly (cmake -S app; scripts/build.sh on Linux).
project(CharacterCreatorRepo LANGUAGES C CXX)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
enable_testing()
add_subdirectory(app)
