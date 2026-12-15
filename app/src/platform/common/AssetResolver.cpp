#include "cc/assets/AssetResolver.hpp"

#include "cc/platform/Platform.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <system_error>

namespace cc::assets {

namespace {

std::vector<Layer> gLayers;   // written by configure() on the main thread before any reader exists

#ifdef _WIN32
constexpr char kListSep = ';';   // ':' is part of drive letters
#else
constexpr char kListSep = ':';
#endif

// Accept either the asset folder itself (has heads/ or skin/ or body/ ...) or a parent that contains "assets/".
fs::path normaliseRoot(const fs::path& dir) {
    std::error_code ec;
    if (dir.empty() || !fs::is_directory(dir, ec)) return {};
    fs::path abs = fs::weakly_canonical(dir, ec);
    if (ec) abs = fs::absolute(dir, ec);
    if (fs::is_directory(abs / "assets", ec) && !fs::is_directory(abs / "heads", ec)) return abs / "assets";
    return abs;
}

void addLayer(std::vector<Layer>& out, const fs::path& dir, const char* origin) {
    const fs::path root = normaliseRoot(dir);
    if (root.empty()) return;
    std::error_code ec;
    for (const Layer& l : out)
        if (fs::equivalent(l.dir, root, ec)) return;   // same folder reached twice (e.g. env == sibling)
    out.push_back({root, origin});
}

std::string stripAssetsPrefix(std::string_view rel) {
    std::string s(rel);
    std::replace(s.begin(), s.end(), '\\', '/');
    while (s.rfind("./", 0) == 0) s.erase(0, 2);
    if (s.rfind("assets/", 0) == 0) s.erase(0, 7);
    return s;
}

}  // namespace

std::vector<Layer> discoverLayers(const ResolverConfig& cfg) {
    std::vector<Layer> out;
    for (const fs::path& p : cfg.explicitRoots) addLayer(out, p, "cli");

    if (cfg.readEnvironment) {
        if (const char* env = std::getenv("FB_ASSET_ROOT"); env && *env) {
            std::stringstream ss(env);
            std::string item;
            while (std::getline(ss, item, kListSep))
                if (!item.empty()) addLayer(out, platform::fromUtf8(item), "env");
        }
    }

    if (cfg.readUserConfig) {
        const fs::path conf = platform::userConfigDir() / "config.json";
        std::error_code ec;
        if (fs::exists(conf, ec)) {
            try {
                std::ifstream f(conf);
                const nlohmann::json j = nlohmann::json::parse(f);
                if (j.contains("asset_root") && j["asset_root"].is_string())
                    addLayer(out, platform::fromUtf8(j["asset_root"].get<std::string>()), "config");
            } catch (...) {
                // A broken user config must not stop the editor; the remaining layers still apply.
            }
        }
    }

    if (!cfg.projectRoot.empty()) {
        addLayer(out, cfg.projectRoot.parent_path() / "CharacterCreatorAssets" / "assets", "sibling");
        addLayer(out, cfg.projectRoot / "assets", "project");
    }
    if (!cfg.executableDir.empty()) addLayer(out, cfg.executableDir / "assets", "install");
    return out;
}

void configure(std::vector<Layer> layers) { gLayers = std::move(layers); }

const std::vector<Layer>& layers() { return gLayers; }

fs::path resolve(std::string_view relative) {
    const fs::path rel = platform::fromUtf8(stripAssetsPrefix(relative));
    if (rel.is_absolute()) return rel;
    std::error_code ec;
    for (const Layer& l : gLayers)
        if (fs::exists(l.dir / rel, ec)) return l.dir / rel;
    if (!gLayers.empty()) return gLayers.front().dir / rel;
    return fs::path("assets") / rel;   // not configured (unit tests): the historical cwd-relative location
}

bool exists(std::string_view relative) {
    std::error_code ec;
    return fs::exists(resolve(relative), ec);
}

std::vector<fs::path> resolveAll(std::string_view relative) {
    const fs::path rel = platform::fromUtf8(stripAssetsPrefix(relative));
    std::vector<fs::path> out;
    std::error_code ec;
    for (const Layer& l : gLayers)
        if (fs::is_directory(l.dir / rel, ec)) out.push_back(l.dir / rel);
    return out;
}

std::string describe() {
    std::string s;
    for (size_t i = 0; i < gLayers.size(); ++i)
        s += "  [" + std::to_string(i) + "] " + gLayers[i].origin + ": " + platform::toUtf8(gLayers[i].dir) + "\n";
    return s.empty() ? std::string("  (no asset folders found)\n") : s;
}

}  // namespace cc::assets
