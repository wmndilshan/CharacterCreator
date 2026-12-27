#pragma once
// The user's own fabric settings, on top of what the garment was made with. They are kept per garment and region and applied
// when the garment is drawn, so a new cut, a new size or a reload never loses them.
#include <glm/glm.hpp>

#include <algorithm>
#include <cctype>
#include <map>
#include <string>
#include <vector>

namespace fb {

struct FabricValues {
    glm::vec3 color{0.5f}, patternColor{0.9f};   // sRGB
    float roughness = 0.85f, sheen = 0.35f, metalness = 0.0f, opacity = 1.0f;
    float weave = 0.0f, weaveScaleMm = 1.0f, weaveStrength = 0.0f, relief = 1.0f, grainDeg = 0.0f;
    float pattern = 0.0f, patternScaleCm = 2.5f, patternAngleDeg = 0.0f;
};

struct FabricField { const char* id; const char* label; const char* group; float lo, hi; const char* unit; float FabricValues::*ptr; const char* help; };
inline const std::vector<FabricField>& fabricFields() {
    using F = FabricValues;
    static const std::vector<FabricField> f = {
        {"opacity", "Opacity", "Surface", 0.05f, 1, "", &F::opacity, "Sheer fabric lets the skin through"},
        {"roughness", "Roughness", "Surface", 0.2f, 1, "", &F::roughness, "Low is satin or leather, high is wool"},
        {"metalness", "Metalness", "Surface", 0, 1, "", &F::metalness, "Metal thread, foil"},
        {"sheen", "Fibre sheen", "Surface", 0, 1, "", &F::sheen, "Soft light at the edges, as on velvet"},
        {"grain_deg", "Grain rotation", "Weave", -180, 180, "deg", &F::grainDeg, "Turns the threads against the pattern piece"},
        {"thread_mm", "Thread size", "Weave", 0.3f, 12, "mm", &F::weaveScaleMm, "Width of one repeat"},
        {"contrast", "Weave contrast", "Weave", 0, 1, "", &F::weaveStrength, "Light and dark threads"},
        {"relief", "Weave relief", "Weave", 0, 3, "", &F::relief, "How far the threads stand out"},
        {"pattern_scale_cm", "Print size", "Print", 0.5f, 30, "cm", &F::patternScaleCm, ""},
        {"pattern_angle_deg", "Print angle", "Print", -180, 180, "deg", &F::patternAngleDeg, ""}};
    return f;
}
inline const std::vector<const char*>& weaveNames() {   // the numbers are saved in projects: append only
    static const std::vector<const char*> n = {"none", "knit", "twill", "plain", "satin", "herringbone", "rib", "leather", "mesh"};
    return n;
}
inline const std::vector<const char*>& printNames() {
    static const std::vector<const char*> n = {"solid", "stripes", "check", "heather", "dots", "plaid"};
    return n;
}

struct FabricPreset { const char* id; const char* label; std::map<std::string, float> v; };
inline const std::vector<FabricPreset>& fabricPresets() {
    static const std::vector<FabricPreset> p = {
        {"cotton", "Cotton", {{"weave", 3}, {"thread_mm", 0.8f}, {"contrast", 0.25f}, {"relief", 0.8f}, {"roughness", 0.88f}, {"sheen", 0.2f}, {"metalness", 0}, {"opacity", 1}}},
        {"denim", "Denim", {{"weave", 2}, {"thread_mm", 1.2f}, {"contrast", 0.55f}, {"relief", 1.3f}, {"roughness", 0.9f}, {"sheen", 0.12f}, {"metalness", 0}, {"opacity", 1}}},
        {"jersey", "Jersey", {{"weave", 1}, {"thread_mm", 1.0f}, {"contrast", 0.22f}, {"relief", 0.8f}, {"roughness", 0.86f}, {"sheen", 0.3f}, {"metalness", 0}, {"opacity", 1}}},
        {"wool", "Wool", {{"weave", 5}, {"thread_mm", 7}, {"contrast", 0.4f}, {"relief", 1.0f}, {"roughness", 0.95f}, {"sheen", 0.55f}, {"metalness", 0}, {"opacity", 1}}},
        {"satin", "Satin", {{"weave", 4}, {"thread_mm", 0.6f}, {"contrast", 0.12f}, {"relief", 0.4f}, {"roughness", 0.32f}, {"sheen", 0.35f}, {"metalness", 0.12f}, {"opacity", 1}}},
        {"silk", "Silk", {{"weave", 4}, {"thread_mm", 0.4f}, {"contrast", 0.06f}, {"relief", 0.25f}, {"roughness", 0.40f}, {"sheen", 0.45f}, {"metalness", 0.05f}, {"opacity", 0.94f}}},
        {"chiffon", "Chiffon", {{"weave", 3}, {"thread_mm", 0.6f}, {"contrast", 0.1f}, {"relief", 0.4f}, {"roughness", 0.75f}, {"sheen", 0.35f}, {"metalness", 0}, {"opacity", 0.45f}}},
        {"velvet", "Velvet", {{"weave", 0}, {"contrast", 0}, {"relief", 0}, {"roughness", 0.95f}, {"sheen", 1.0f}, {"metalness", 0}, {"opacity", 1}}},
        {"corduroy", "Corduroy", {{"weave", 6}, {"thread_mm", 3.2f}, {"contrast", 0.6f}, {"relief", 2.0f}, {"roughness", 0.93f}, {"sheen", 0.6f}, {"metalness", 0}, {"opacity", 1}}},
        {"leather", "Leather", {{"weave", 7}, {"thread_mm", 2.6f}, {"contrast", 0.35f}, {"relief", 1.2f}, {"roughness", 0.42f}, {"sheen", 0.05f}, {"metalness", 0}, {"opacity", 1}}},
        {"net", "Net", {{"weave", 8}, {"thread_mm", 3.0f}, {"contrast", 0.5f}, {"relief", 0.8f}, {"roughness", 0.7f}, {"sheen", 0.2f}, {"metalness", 0}, {"opacity", 1}}},
        {"lame", "Lamé", {{"weave", 2}, {"thread_mm", 0.8f}, {"contrast", 0.2f}, {"relief", 0.8f}, {"roughness", 0.35f}, {"sheen", 0.1f}, {"metalness", 0.85f}, {"opacity", 1}}}};
    return p;
}

// only the values the user changed
using FabricSet = std::map<std::string, float>;                 // field id -> value; colours as color.r, color.g, color.b
using FabricRegions = std::map<std::string, FabricSet>;         // "" = the whole garment, "front", "back", or a panel name

inline void fabricApply(FabricValues& v, const FabricSet& s) {
    for (const auto& [k, x] : s) {
        if (k == "weave") v.weave = x;
        else if (k == "pattern") v.pattern = x;
        else if (k == "color.r") v.color.r = x;
        else if (k == "color.g") v.color.g = x;
        else if (k == "color.b") v.color.b = x;
        else if (k == "pattern_color.r") v.patternColor.r = x;
        else if (k == "pattern_color.g") v.patternColor.g = x;
        else if (k == "pattern_color.b") v.patternColor.b = x;
        else for (const FabricField& f : fabricFields()) if (k == f.id) v.*f.ptr = std::clamp(x, f.lo, f.hi);
    }
}
inline bool fabricRegionHas(const std::string& region, const std::string& panel) {
    if (region.empty() || region == panel) return true;
    if (region != "front" && region != "back") return false;
    std::string p = panel;
    for (char& c : p) c = char(std::tolower((unsigned char)c));
    return p.find(region) != std::string::npos;
}

}  // namespace fb
