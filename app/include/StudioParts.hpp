#pragma once
// From-scratch character part builders (SkinGen layers, procedural Eyes, Hair, Brow, Nose, Ears, Lips, Teeth, Body, Garment)
// plus a disk-backed CustomPartAsset library supporting both Drag-and-Drop fitting onto FLAME/SMPL and typed AI Agent commands.

#include "AnatomyController.hpp"
#include "FBBrowRenderer.hpp"
#include "StudioParams.hpp"
#include "BodySystem.hpp"
#include "nlohmann/json.hpp"

#include <glm/glm.hpp>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace fb {

struct SkinLayer {
    std::string id;
    std::string name;
    std::string kind = "pores";   // base_tone, pores, freckles, moles, blush, under_eye, lip_vermilion, age_lines, blemish, body_hair
    bool visible = true;
    bool locked = false;
    float opacity = 0.5f;
    float scale = 1.0f;
    int seed = 17;
    glm::vec3 color{0.76f, 0.56f, 0.46f};
};

struct SkinBuilderState {
    bool useProceduralBase = false;
    bool syncBodySkin = true;
    glm::vec3 baseTone{0.79f, 0.61f, 0.52f};
    std::vector<SkinLayer> layers;
    bool dirty = false;
};

inline std::vector<SkinLayer> defaultSkinLayers() {
    return {
        {"layer_pores", "Epidermal Pores", "pores", true, false, 0.45f, 1.0f, 11, {0.42f, 0.28f, 0.24f}},
        {"layer_freckles", "Freckle scatter", "freckles", true, false, 0.28f, 1.0f, 23, {0.44f, 0.24f, 0.16f}},
        {"layer_blush", "Cheek & Nose Flush", "blush", true, false, 0.32f, 1.0f, 31, {0.78f, 0.34f, 0.32f}},
        {"layer_undereye", "Under-Eye Tone", "under_eye", true, false, 0.25f, 1.0f, 47, {0.62f, 0.48f, 0.44f}},
        {"layer_lips", "Lip Vermilion", "lip_vermilion", true, false, 0.65f, 1.0f, 59, {0.64f, 0.26f, 0.27f}},
        {"layer_moles", "Natural Moles", "moles", false, false, 0.45f, 1.0f, 73, {0.22f, 0.13f, 0.09f}},
        {"layer_age", "Fine Lines", "age_lines", false, false, 0.25f, 1.0f, 89, {0.36f, 0.24f, 0.20f}},
    };
}

struct EyeBuilderState {
    bool useProceduralEye = false;
    glm::vec3 irisBaseColor{0.34f, 0.25f, 0.16f};
    glm::vec3 irisOuterColor{0.18f, 0.14f, 0.10f};
    glm::vec3 collaretteColor{0.56f, 0.42f, 0.24f};
    float cryptDepth = 0.45f;
    float fibreDensity = 1.0f;
    float limbalWidth = 0.22f;
    float limbalDarkness = 0.85f;
    float pupilRadius = 0.088f;
    glm::vec3 scleraColor{0.93f, 0.90f, 0.88f};
    float scleraVeins = 0.28f;
    int seed = 19;
    bool dirty = false;
};

namespace detail_proc {

inline float hash2(int x, int y, uint32_t seed) {
    uint32_t h = uint32_t(x) * 374761393u ^ uint32_t(y) * 668265263u ^ (seed * 1274126177u);
    h = (h ^ (h >> 13)) * 1274126177u;
    h ^= (h >> 16);
    return float(h & 0xffffffu) / float(0x1000000u);
}

inline float vnoise(float x, float y, uint32_t seed) {
    int ix = int(std::floor(x)), iy = int(std::floor(y));
    float fx = x - float(ix), fy = y - float(iy);
    fx = fx * fx * (3.0f - 2.0f * fx);
    fy = fy * fy * (3.0f - 2.0f * fy);
    float a = hash2(ix, iy, seed), b = hash2(ix + 1, iy, seed);
    float c = hash2(ix, iy + 1, seed), d = hash2(ix + 1, iy + 1, seed);
    return (a * (1.0f - fx) + b * fx) * (1.0f - fy) + (c * (1.0f - fx) + d * fx) * fy;
}

inline float fbm(float x, float y, uint32_t seed, int oct = 3) {
    float s = 0.0f, amp = 0.5f, norm = 0.0f;
    for (int i = 0; i < oct; ++i) {
        s += amp * vnoise(x, y, seed + uint32_t(i) * 97u);
        norm += amp;
        x *= 2.03f; y *= 2.03f; amp *= 0.5f;
    }
    return s / std::max(norm, 1e-5f);
}

inline float smoothstep(float a, float b, float x) {
    float t = std::clamp((x - a) / std::max(1e-6f, b - a), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

inline float gauss2(float dx, float dy, float sx, float sy) {
    float vx = dx / std::max(1e-4f, sx), vy = dy / std::max(1e-4f, sy);
    return std::exp(-0.5f * (vx * vx + vy * vy));
}

} // namespace detail_proc

inline void bakeProceduralSkinRGBA8(const SkinBuilderState& sb, int w, int h, std::vector<uint8_t>& rgba) {
    rgba.assign(size_t(w) * size_t(h) * 4, 255);
    using namespace detail_proc;

    for (int py = 0; py < h; ++py) {
        float v = float(py) / float(std::max(1, h - 1));   // 0 bottom (neck) .. 1 top (scalp) matching flip=1 GL upload
        for (int px = 0; px < w; ++px) {
            float u = float(px) / float(std::max(1, w - 1));
            glm::vec3 col = sb.baseTone;
            // Subtle large-scale blood/melanin natural variance
            float nMacro = fbm(u * 6.5f, v * 6.5f, 3u, 3);
            float nMid = fbm(u * 18.0f, v * 18.0f, 41u, 3);
            col *= (0.94f + 0.10f * nMacro);
            col += glm::vec3(0.025f, -0.008f, -0.012f) * (nMid - 0.5f);

            // FLAME UV anatomical masks (verified from girl_ohp_regions.json)
            float earR = smoothstep(0.08f, 0.12f, u) * (1.0f - smoothstep(0.22f, 0.26f, u)) *
                         smoothstep(0.36f, 0.40f, v) * (1.0f - smoothstep(0.54f, 0.58f, v));
            float earL = smoothstep(0.74f, 0.78f, u) * (1.0f - smoothstep(0.88f, 0.92f, u)) *
                         smoothstep(0.36f, 0.40f, v) * (1.0f - smoothstep(0.54f, 0.58f, v));
            float earMask = std::max(earR, earL);
            col = glm::mix(col, col * glm::vec3(1.04f, 0.95f, 0.92f), earMask * 0.25f);

            float lipZone = gauss2(u - 0.496f, (v - 0.415f) * 1.45f, 0.044f, 0.028f);
            float cheekZone = std::max(gauss2(u - 0.355f, v - 0.482f, 0.082f, 0.062f),
                                       gauss2(u - 0.640f, v - 0.482f, 0.082f, 0.062f));
            float noseZone = gauss2(u - 0.497f, v - 0.545f, 0.036f, 0.055f);
            float underEyeZone = std::max(gauss2(u - 0.400f, v - 0.587f, 0.042f, 0.018f),
                                          gauss2(u - 0.600f, v - 0.587f, 0.042f, 0.018f));
            float tZone = std::max(noseZone, gauss2(u - 0.497f, v - 0.715f, 0.11f, 0.055f));

            for (const auto& ly : sb.layers) {
                if (!ly.visible || ly.opacity <= 1e-4f) continue;
                float op = std::clamp(ly.opacity, 0.0f, 1.0f);
                float sc = std::max(0.2f, ly.scale);
                uint32_t sd = uint32_t(std::max(1, ly.seed));
                if (ly.kind == "base_tone") {
                    col = glm::mix(col, ly.color, op);
                } else if (ly.kind == "pores") {
                    float pore = fbm(u * 180.0f * sc, v * 180.0f * sc, sd, 2);
                    float dimple = smoothstep(0.62f, 0.85f, pore) * (0.35f + 0.65f * std::max(tZone, cheekZone));
                    col = glm::mix(col, col * (0.88f + 0.12f * ly.color), dimple * op * 0.40f);
                } else if (ly.kind == "freckles") {
                    float fZone = std::clamp(cheekZone * 1.05f + noseZone * 0.85f, 0.0f, 1.0f);
                    if (fZone > 0.02f) {
                        float n1 = vnoise(u * 235.0f * sc, v * 235.0f * sc, sd);
                        float n2 = vnoise(u * 390.0f * sc, v * 390.0f * sc, sd + 19u);
                        float dotM = (smoothstep(0.84f, 0.94f, n1) * 0.65f + smoothstep(0.86f, 0.95f, n2) * 0.45f) * fZone;
                        col = glm::mix(col, ly.color, std::clamp(dotM * op * 0.45f, 0.0f, 0.55f));
                    }
                } else if (ly.kind == "moles") {
                    // Deterministic sparse skin moles seeded from ly.seed
                    float mMask = 0.0f;
                    for (int m = 0; m < 6; ++m) {
                        float mu = 0.28f + 0.44f * hash2(m, 1, sd);
                        float mv = 0.36f + 0.34f * hash2(m, 2, sd);
                        float mr = (0.0032f + 0.0025f * hash2(m, 3, sd)) * sc;
                        mMask = std::max(mMask, gauss2(u - mu, v - mv, mr, mr));
                    }
                    col = glm::mix(col, ly.color, std::clamp(mMask * op * 0.90f, 0.0f, 0.80f));
                } else if (ly.kind == "blush") {
                    float b = std::clamp(cheekZone * 0.85f + noseZone * 0.20f, 0.0f, 1.0f);
                    col = glm::mix(col, ly.color, b * op * 0.24f);
                } else if (ly.kind == "under_eye") {
                    col = glm::mix(col, ly.color, underEyeZone * op * 0.32f);
                } else if (ly.kind == "lip_vermilion") {
                    col = glm::mix(col, ly.color, lipZone * op * 0.55f);
                } else if (ly.kind == "age_lines") {
                    float crow = std::max(gauss2(u - 0.325f, v - 0.605f, 0.028f, 0.016f),
                                          gauss2(u - 0.675f, v - 0.605f, 0.028f, 0.016f));
                    float nasolab = std::max(gauss2(u - 0.42f, v - 0.46f, 0.014f, 0.045f),
                                             gauss2(u - 0.58f, v - 0.46f, 0.014f, 0.045f));
                    float brow = gauss2(u - 0.497f, v - 0.71f, 0.08f, 0.024f) * std::abs(std::sin(v * 140.0f * sc));
                    float amt = std::clamp((crow * 0.6f + nasolab * 0.7f + brow * 0.3f) * op, 0.0f, 0.45f);
                    col = glm::mix(col, ly.color, amt);
                } else if (ly.kind == "blemish") {
                    float b = smoothstep(0.84f, 0.95f, fbm(u * 95.0f * sc, v * 95.0f * sc, sd, 2)) *
                              std::clamp(cheekZone + tZone, 0.0f, 1.0f);
                    col = glm::mix(col, ly.color, b * op * 0.32f);
                } else if (ly.kind == "body_hair") {
                    float jawPerim = (1.0f - smoothstep(0.18f, 0.40f, std::abs(u - 0.5f))) * (1.0f - smoothstep(0.08f, 0.28f, v));
                    col = glm::mix(col, ly.color, jawPerim * op * 0.18f);
                }
            }

            size_t idx = (size_t(py) * size_t(w) + size_t(px)) * 4;
            rgba[idx + 0] = uint8_t(std::clamp(col.r, 0.0f, 1.0f) * 255.0f + 0.5f);
            rgba[idx + 1] = uint8_t(std::clamp(col.g, 0.0f, 1.0f) * 255.0f + 0.5f);
            rgba[idx + 2] = uint8_t(std::clamp(col.b, 0.0f, 1.0f) * 255.0f + 0.5f);
            rgba[idx + 3] = 255;
        }
    }
}

inline void syncSkinBuilderToBody(const SkinBuilderState& sb, BodyLook& bl) {
    float luma = 0.2126f * sb.baseTone.r + 0.7152f * sb.baseTone.g + 0.0722f * sb.baseTone.b;
    // Match nearest Fitzpatrick skin tone preset in zdskin, while relying on uFaceSkinLinear + uSeamCol calibration
    // so body albedo matches the live face tone without stacking double melanin darkening.
    if (luma > 0.68f) bl.tonePreset = 0;
    else if (luma > 0.54f) bl.tonePreset = 1;
    else if (luma > 0.42f) bl.tonePreset = 2;
    else if (luma > 0.30f) bl.tonePreset = 4;
    else bl.tonePreset = 5;
    bl.melanin = 0.0f;
    bl.hemoglobin = 0.0f;
    bl.suntan = 0.0f;
    bl.euPheo = 0.0f;
    bl.roughness = 0.96f;
    bl.mottling = 0.16f;
    bl.photoDetail = sb.useProceduralBase ? 0.0f : 0.65f;
    for (const auto& ly : sb.layers) {
        if (!ly.visible) continue;
        if (ly.kind == "freckles") bl.freckles = std::clamp(ly.opacity * 1.4f, 0.0f, 1.2f);
        else if (ly.kind == "moles") bl.moles = std::clamp(ly.opacity * 1.3f, 0.0f, 1.2f);
        else if (ly.kind == "blush") bl.mottling = std::clamp(0.14f + ly.opacity * 0.65f, 0.0f, 1.0f);
        else if (ly.kind == "pores") bl.microRelief = std::clamp(0.20f + ly.opacity * 1.0f, 0.0f, 1.6f);
        else if (ly.kind == "body_hair") bl.hairDensity = std::clamp(0.15f + ly.opacity * 0.85f, 0.0f, 1.2f);
    }
    bl.syncToFace = 1.0f;
}

inline void bakeProceduralEyeRGBA8(const EyeBuilderState& eb, int w, int h, std::vector<uint8_t>& rgba) {
    rgba.assign(size_t(w) * size_t(h) * 4, 255);
    using namespace detail_proc;
    uint32_t sd = uint32_t(std::max(1, eb.seed));

    for (int py = 0; py < h; ++py) {
        float v = float(py) / float(std::max(1, h - 1));
        for (int px = 0; px < w; ++px) {
            float u = float(px) / float(std::max(1, w - 1));
            float dx = u - 0.5f, dy = v - 0.5f;
            float r = std::hypot(dx, dy);
            float ang = std::atan2(dy, dx);

            // Sclera base + delicate peripheral veins
            glm::vec3 col = eb.scleraColor;
            if (r > 0.245f) {
                float edgeRed = smoothstep(0.27f, 0.48f, r);
                col = glm::mix(col, eb.scleraColor * glm::vec3(0.95f, 0.78f, 0.74f), edgeRed * (0.35f + 0.5f * eb.scleraVeins));
                if (eb.scleraVeins > 0.01f) {
                    float vn = std::abs(std::sin(ang * 14.0f + fbm(dx * 16.0f, dy * 16.0f, sd + 5u, 3) * 5.2f));
                    float vessel = (1.0f - smoothstep(0.0f, 0.11f, vn)) * smoothstep(0.27f, 0.42f, r);
                    col = glm::mix(col, glm::vec3(0.68f, 0.16f, 0.15f), vessel * eb.scleraVeins * 0.45f);
                }
            }

            // Iris region
            if (r < 0.262f) {
                float rn = std::clamp((r - eb.pupilRadius) / std::max(0.03f, 0.252f - eb.pupilRadius), 0.0f, 1.0f);
                float radialFibres = fbm(std::cos(ang) * 14.0f * eb.fibreDensity + r * 8.0f,
                                         std::sin(ang) * 14.0f * eb.fibreDensity + r * 8.0f, sd, 3);
                float fineRays = 0.5f + 0.5f * std::sin(ang * 64.0f * eb.fibreDensity + radialFibres * 4.5f);
                float crypt = fbm(ang * 4.0f, rn * 7.0f, sd + 17u, 2);

                glm::vec3 irisC = glm::mix(eb.irisBaseColor, eb.irisOuterColor, smoothstep(0.18f, 0.92f, rn));
                float collarette = gauss2(rn - 0.34f, 0.0f, 0.13f, 1.0f);
                irisC = glm::mix(irisC, eb.collaretteColor, collarette * 0.78f);
                irisC *= (0.78f + 0.38f * fineRays);
                irisC *= (1.0f - eb.cryptDepth * 0.48f * smoothstep(0.50f, 0.85f, crypt));

                // Limbal dark ring
                float limbus = smoothstep(0.252f - eb.limbalWidth * 0.12f, 0.252f, r);
                irisC *= (1.0f - limbus * eb.limbalDarkness * 0.72f);

                // Pupil
                float pupilM = 1.0f - smoothstep(eb.pupilRadius - 0.008f, eb.pupilRadius + 0.006f, r);
                irisC = glm::mix(irisC, glm::vec3(0.015f, 0.014f, 0.016f), pupilM);

                float irisEdge = 1.0f - smoothstep(0.244f, 0.260f, r);
                col = glm::mix(col, irisC, irisEdge);
            }

            size_t idx = (size_t(py) * size_t(w) + size_t(px)) * 4;
            rgba[idx + 0] = uint8_t(std::clamp(col.r, 0.0f, 1.0f) * 255.0f + 0.5f);
            rgba[idx + 1] = uint8_t(std::clamp(col.g, 0.0f, 1.0f) * 255.0f + 0.5f);
            rgba[idx + 2] = uint8_t(std::clamp(col.b, 0.0f, 1.0f) * 255.0f + 0.5f);
            rgba[idx + 3] = 255;
        }
    }
}

struct CustomPartAsset {
    std::string id;
    std::string name;
    std::string kind;          // hair, eye, ear, eyebrows, nose, lips, teeth, skin, body, garment
    std::string targetModel;   // "FLAME" or "SMPL"
    bool fromScratch = true;
    glm::vec3 swatch{0.45f, 0.55f, 0.68f};
    nlohmann::json params = nlohmann::json::object();
};

inline bool isValidPartKind(const std::string& k) {
    return k == "hair" || k == "eye" || k == "ear" || k == "eyebrows" || k == "nose" ||
           k == "lips" || k == "teeth" || k == "skin" || k == "body" || k == "garment" || k == "head";
}

inline std::string targetModelForKind(const std::string& k) {
    return (k == "body" || k == "garment") ? "SMPL" : "FLAME";
}

class PartAssetLibrary {
public:
    void setRootDir(const std::string& dir) {
        rootDir_ = dir;
        reload();
    }
    const std::string& rootDir() const { return rootDir_; }
    const std::vector<CustomPartAsset>& assets() const { return assets_; }

    void reload() {
        assets_.clear();
        if (rootDir_.empty()) return;
        namespace fs = std::filesystem;
        std::error_code ec;
        if (!fs::exists(rootDir_, ec)) return;
        for (const auto& dirEnt : fs::recursive_directory_iterator(rootDir_, ec)) {
            if (!dirEnt.is_regular_file(ec) || dirEnt.path().extension() != ".json") continue;
            std::ifstream in(dirEnt.path());
            nlohmann::json j = nlohmann::json::parse(in, nullptr, false);
            if (!j.is_object() || !j.contains("id") || !j.contains("kind")) continue;
            CustomPartAsset a;
            a.id = j.value("id", std::string());
            a.name = j.value("name", a.id);
            a.kind = j.value("kind", std::string("hair"));
            a.targetModel = j.value("targetModel", targetModelForKind(a.kind));
            a.fromScratch = j.value("fromScratch", true);
            if (j.contains("swatch") && j["swatch"].is_array() && j["swatch"].size() == 3) {
                a.swatch = {j["swatch"][0].get<float>(), j["swatch"][1].get<float>(), j["swatch"][2].get<float>()};
            }
            if (j.contains("params") && j["params"].is_object()) a.params = j["params"];
            if (isValidPartKind(a.kind) && !a.id.empty()) assets_.push_back(std::move(a));
        }
        std::sort(assets_.begin(), assets_.end(), [](const CustomPartAsset& a, const CustomPartAsset& b) {
            return a.kind == b.kind ? (a.name < b.name) : (a.kind < b.kind);
        });
    }

    const CustomPartAsset* find(const std::string& idOrName, const std::string& optKind = "") const {
        for (const auto& a : assets_) {
            if (!optKind.empty() && a.kind != optKind) continue;
            if (a.id == idOrName || a.name == idOrName) return &a;
        }
        return nullptr;
    }

    bool saveAsset(const CustomPartAsset& inAsset) {
        if (rootDir_.empty() || !isValidPartKind(inAsset.kind) || inAsset.name.empty()) return false;
        CustomPartAsset a = inAsset;
        if (a.id.empty()) {
            std::string slug;
            for (char ch : a.name) {
                unsigned char uc = static_cast<unsigned char>(ch);
                if (std::isalnum(uc)) slug.push_back(char(std::tolower(uc)));
                else if (!slug.empty() && slug.back() != '_') slug.push_back('_');
            }
            if (slug.empty()) slug = "part";
            a.id = a.kind + "_" + slug;
        }
        if (a.targetModel.empty()) a.targetModel = targetModelForKind(a.kind);
        namespace fs = std::filesystem;
        std::error_code ec;
        fs::path dir = fs::path(rootDir_) / a.kind;
        fs::create_directories(dir, ec);
        nlohmann::json j = {
            {"id", a.id},
            {"name", a.name},
            {"kind", a.kind},
            {"targetModel", a.targetModel},
            {"fromScratch", a.fromScratch},
            {"swatch", {a.swatch.r, a.swatch.g, a.swatch.b}},
            {"params", a.params}
        };
        std::ofstream out(dir / (a.id + ".json"));
        if (!out) return false;
        out << j.dump(2);
        bool updated = false;
        for (auto& existing : assets_) {
            if (existing.id == a.id) { existing = a; updated = true; break; }
        }
        if (!updated) assets_.push_back(a);
        return true;
    }

    bool removeAsset(const std::string& id) {
        for (size_t i = 0; i < assets_.size(); ++i) {
            if (assets_[i].id == id) {
                namespace fs = std::filesystem;
                std::error_code ec;
                fs::remove(fs::path(rootDir_) / assets_[i].kind / (id + ".json"), ec);
                assets_.erase(assets_.begin() + i);
                return true;
            }
        }
        return false;
    }

private:
    std::string rootDir_;
    std::vector<CustomPartAsset> assets_;
};

} // namespace fb
