#pragma once
/// @file AssetResolver.hpp
/// Locates the editor's run-time data (heads, skins, SMPL body, garments, fonts, ...).
///
/// The character assets are not in git (FLAME/SMPL licences, personal photo data). They usually sit in a separate
/// folder that mirrors the repository's assets/ layout, e.g. D:\CC\CharacterCreatorAssets\assets. The resolver
/// treats every configured folder as one layer of an overlay: a relative asset path such as "heads/girl_ohp_head.obj"
/// resolves to the first layer that contains it. The repository's own assets/ (tracked fonts, README stubs, the
/// example subject registry) is always the last layer.
///
/// Search order (first match wins; see docs/windows/ASSETS.md):
///   1. --assets <dir> on the command line
///   2. FB_ASSET_ROOT environment variable (several dirs separated by ';' on Windows, ':' elsewhere)
///   3. "asset_root" in <user config dir>/config.json
///   4. <project>/../CharacterCreatorAssets/assets   (sibling asset checkout)
///   5. <project>/assets                             (development tree; restored or partial)
///   6. <exe dir>/assets                             (installed / packaged layout)
///
/// Each <dir> may be either the asset folder itself or its parent (a folder that contains "assets/").
///
/// The resolver is configured once on the main thread before any asset is loaded and is read-only afterwards, which
/// is why a process-wide instance is acceptable here: asset paths are needed from many free functions (pictograms,
/// photo workspace, preview cache) that have no editor context to thread it through.
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace cc::assets {

namespace fs = std::filesystem;

struct ResolverConfig {
    fs::path projectRoot;              ///< repository root (contains app/ and pipeline/)
    fs::path executableDir;            ///< directory of the running program
    std::vector<fs::path> explicitRoots;  ///< from --assets (highest priority)
    bool readEnvironment = true;       ///< honour FB_ASSET_ROOT
    bool readUserConfig = true;        ///< honour <user config dir>/config.json
};

struct Layer {
    fs::path dir;          ///< absolute asset folder (the one that holds heads/, skin/, ...)
    std::string origin;    ///< "cli", "env", "config", "sibling", "project", "install"
};

/// Build the layer list. Returns the layers that exist, in priority order.
std::vector<Layer> discoverLayers(const ResolverConfig& cfg);

/// Install the process-wide layer list (main thread, once at startup).
void configure(std::vector<Layer> layers);

/// Current layers (empty before configure()).
const std::vector<Layer>& layers();

/// Absolute path of an asset given relative to the asset root ("heads/x.obj"; a leading "assets/" is accepted and
/// stripped). Returns the first layer containing it; if none does, the path inside the highest-priority layer (so
/// error messages and writes name a sensible location). Never returns a path relative to the working directory.
fs::path resolve(std::string_view relative);

/// True if some layer contains the asset.
bool exists(std::string_view relative);

/// Directory form: every existing "<layer>/<relative>" directory, highest priority first (for listing a library
/// such as garments/ or thumbs/hair/ that may be split across layers).
std::vector<fs::path> resolveAll(std::string_view relative);

/// Human-readable summary for the startup log.
std::string describe();

}  // namespace cc::assets
