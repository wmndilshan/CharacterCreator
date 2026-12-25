#pragma once
// The user's own beard styles: one JSON file per style in cache/beards. A style holds every beard field and the brush
// edits, not the colour (it keeps the head's own) and not the photographed beard. Shared by the Hair panel and the
// typed command face.beard (save_style / style / delete_style).
#include "FBBeardRenderer.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace fb::beardlib {

// letters, digits, space, - and _; empty when nothing usable is left
inline std::string cleanName(const std::string& s) {
    std::string o;
    for (char c : s) if (std::isalnum((unsigned char)c) || c == ' ' || c == '-' || c == '_') o += c;
    while (!o.empty() && o.front() == ' ') o.erase(o.begin());
    if (o.size() > 40) o.resize(40);
    while (!o.empty() && o.back() == ' ') o.pop_back();
    return o;
}

inline std::vector<std::string> list(const std::filesystem::path& dir) {
    std::vector<std::string> out;
    std::error_code ec;
    for (std::filesystem::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
        if (it->path().extension() == ".json") out.push_back(it->path().stem().string());
    std::sort(out.begin(), out.end());
    return out;
}

inline bool isColour(const BeardField& f) {
    return f.ptr == &FBBeardParams::eumelanin || f.ptr == &FBBeardParams::pheomelanin || f.ptr == &FBBeardParams::gray ||
           f.ptr == &FBBeardParams::photoCoverage || f.ptr == &FBBeardParams::photoSkin;
}

inline bool save(const std::filesystem::path& dir, const std::string& name, const FBBeardParams& p, std::string& err) {
    const std::string n = cleanName(name);
    if (n.empty()) { err = "a beard style needs a name (letters, digits, spaces)"; return false; }
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    nlohmann::json j = {{"version", 1}, {"preset", FBBeardRenderer::presetId(p.preset)}};
    for (const auto& f : beardFields()) if (!isColour(f)) j[f.name] = p.*(f.ptr);
    if (p.paint && !p.paint->empty()) j["paint"] = p.paint->toArray();
    std::ofstream o(dir / (n + ".json"));
    o << j.dump();
    if (!o) { err = "cannot write " + (dir / (n + ".json")).string(); return false; }
    return true;
}

inline bool load(const std::filesystem::path& dir, const std::string& name, FBBeardParams& p, std::string& err) {
    std::ifstream in(dir / (cleanName(name) + ".json"));
    if (!in) { err = "no saved beard style '" + name + "'"; return false; }
    try {
        const nlohmann::json j = nlohmann::json::parse(in);
        FBBeardParams n = p;
        FBBeardRenderer::applyPreset(std::max(1, FBBeardRenderer::presetIndex(j.value("preset", std::string("full_beard")))), n);
        for (const auto& f : beardFields())
            if (!isColour(f) && j.contains(f.name)) n.*(f.ptr) = std::clamp(j[f.name].get<float>(), f.lo, f.hi);
        if (j.contains("paint")) n.paint = BeardPaint::fromArray(j["paint"].get<std::vector<float>>());
        n.enabled = true;
        p = n;
    } catch (const std::exception& e) { err = std::string("damaged beard style: ") + e.what(); return false; }
    return true;
}

inline bool remove(const std::filesystem::path& dir, const std::string& name) {
    std::error_code ec;
    const std::string n = cleanName(name);
    return !n.empty() && std::filesystem::remove(dir / (n + ".json"), ec);
}

}  // namespace fb::beardlib
