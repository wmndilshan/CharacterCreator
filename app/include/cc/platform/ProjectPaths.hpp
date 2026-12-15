#pragma once
/// @file ProjectPaths.hpp
/// Locating the repository (the "project root") from the running executable.
///
/// The old Linux build assumed the binary is always <root>/app/build/bin/<exe> and walked exactly four levels up.
/// CMake presets now put binaries in build/<preset>/bin (three levels) and an installed copy may live anywhere, so the
/// root is found by searching upward for a marker instead.
#include <filesystem>

namespace cc::platform {

/// Walk up from `start` (a file or directory) to the first directory that holds both app/CMakeLists.txt and
/// pipeline/. Returns an empty path if no such directory exists (packaged install without sources).
std::filesystem::path findProjectRoot(const std::filesystem::path& start);

/// findProjectRoot(executablePath()), falling back to the executable's directory for a packaged install.
/// Computed once and cached.
const std::filesystem::path& projectRoot();

}  // namespace cc::platform
