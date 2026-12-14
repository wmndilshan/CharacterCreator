#pragma once
// Footwear materials: physical and render data kept separate (FOOTWEAR_MATERIALS_AND_RENDERING.md).
//
// ALL VALUES ARE ESTIMATED ENGINEERING / VISUAL PRESETS. No material here was measured. Knit stiffnesses are an
// ordering for the XPBD solver, not moduli; the solver's distance constraints are isotropic, so the knit's strong
// course/wale anisotropy is NOT represented (limitation documented in SOCK_PATTERN_AND_SIMULATION.md). Rigid materials
// carry only a nominal areal mass for reference: rigid parts have no dynamics.
//
// Surface response comes from the existing cloth shader (roughness, sheen, procedural weave); the skin shader is not
// touched and no material is glossy unless its roughness says so.
#include "../rendering/PBRMaterial.h"
#include "FootwearTypes.h"
#include <algorithm>
#include <array>

namespace clo3d {

enum class FootwearMaterialId : int {
    CottonKnit = 0, CottonElastaneKnit, SportsSyntheticKnit, RubberSole, EvaFoam, LeatherLike, SyntheticLeather, Canvas,
    TextileStrap, MetalHardware, LaceCord, StitchThread, TextileLining, Suede, PatentLeather, WovenStrap, BrushedMetal, HeelResin, Count
};
// Surface response of the footwear shader (FootwearShaders.h). Cloth uses the garment model's look through the same shader.
enum class FootwearFinish : int { Cloth = 0, Rubber, Leather, Suede, Patent, Metal };
inline constexpr int kFootwearMaterialCount = static_cast<int>(FootwearMaterialId::Count);

struct FootwearPhysicalMaterial {
    float density = 0.2f;              // kg/m^2 (soft) or nominal areal mass (rigid, informational)
    float stretchStiffness = 0.0f;     // N/m (knits only; 0 = not simulated)
    float bendingStiffness = 0.0f;     // N*m (knits only)
    float friction = 0.0f;             // solver slip damping, not a Coulomb coefficient (knits only)
    bool simulated = false;
};

struct FootwearRenderMaterial {
    Vec3 color{0.5f, 0.5f, 0.5f};      // sRGB
    float roughness = 0.8f;
    float sheen = 0.0f;
    int weave = 0;                     // cloth shader: 0 none, 1 knit, 2 twill, 3 plain
    float weaveScaleMm = 1.0f;
    float weaveStrength = 0.0f;
    FootwearFinish finish = FootwearFinish::Cloth;
    float metallic = 0.0f;             // 0..1
    float bumpStrength = 0.0f;         // procedural surface relief (leather grain, suede nap)
    float bumpScaleMm = 1.0f;
};

struct FootwearMaterialPreset {
    FootwearMaterialId id = FootwearMaterialId::CottonKnit;
    const char* key = "";
    const char* name = "";
    const char* provenance = "estimated preset (not measured)";
    FootwearPhysicalMaterial physical;
    FootwearRenderMaterial render;
};

class FootwearMaterials {
public:
    static const std::array<FootwearMaterialPreset, kFootwearMaterialCount>& all() {
        static const std::array<FootwearMaterialPreset, kFootwearMaterialCount> table = [] {
            std::array<FootwearMaterialPreset, kFootwearMaterialCount> t{};
            auto set = [&](FootwearMaterialId id, const char* key, const char* name, FootwearPhysicalMaterial ph, FootwearRenderMaterial r) {
                auto& m = t[static_cast<size_t>(id)];
                m.id = id; m.key = key; m.name = name; m.physical = ph; m.render = r;
            };
            // Knits: areal masses typical of the class; stiffness is an ordering (elastane softest, synthetic firmest).
            set(FootwearMaterialId::CottonKnit, "cotton_knit", "Cotton knit (estimated)",
                {0.26f, 900.0f, 6e-6f, 0.25f, true}, {{0.88f, 0.87f, 0.84f}, 0.92f, 0.22f, 1, 1.4f, 0.22f});
            set(FootwearMaterialId::CottonElastaneKnit, "cotton_elastane_knit", "Cotton-elastane knit (estimated)",
                {0.24f, 600.0f, 5e-6f, 0.30f, true}, {{0.88f, 0.87f, 0.84f}, 0.88f, 0.26f, 1, 1.2f, 0.20f});
            set(FootwearMaterialId::SportsSyntheticKnit, "sports_synthetic_knit", "Sports synthetic knit (estimated)",
                {0.22f, 1100.0f, 5e-6f, 0.20f, true}, {{0.90f, 0.90f, 0.92f}, 0.72f, 0.34f, 1, 1.0f, 0.18f});
            set(FootwearMaterialId::RubberSole, "rubber", "Rubber sole (estimated look)",
                {2.5f}, {{0.07f, 0.07f, 0.075f}, 0.82f, 0.02f, 0, 1.0f, 0.0f, FootwearFinish::Rubber});
            set(FootwearMaterialId::EvaFoam, "eva_foam", "EVA foam (estimated look)",
                {1.2f}, {{0.82f, 0.82f, 0.80f}, 0.95f, 0.0f, 0, 1.0f, 0.0f, FootwearFinish::Rubber});
            set(FootwearMaterialId::LeatherLike, "leather", "Leather-like upper (estimated look)",
                {0.9f}, {{0.035f, 0.03f, 0.03f}, 0.38f, 0.06f, 0, 1.0f, 0.0f, FootwearFinish::Leather, 0.0f, 0.35f, 0.8f});
            set(FootwearMaterialId::SyntheticLeather, "synthetic_leather", "Synthetic leather (estimated look)",
                {0.7f}, {{0.30f, 0.19f, 0.11f}, 0.50f, 0.05f, 0, 1.0f, 0.0f, FootwearFinish::Leather, 0.0f, 0.25f, 0.6f});
            set(FootwearMaterialId::Canvas, "canvas", "Canvas (estimated look)",
                {0.45f}, {{0.16f, 0.22f, 0.34f}, 0.93f, 0.12f, 3, 1.3f, 0.30f});
            set(FootwearMaterialId::TextileStrap, "textile_strap", "Textile strap (estimated look)",
                {0.5f}, {{0.20f, 0.20f, 0.22f}, 0.90f, 0.18f, 2, 1.6f, 0.30f});
            set(FootwearMaterialId::MetalHardware, "metal", "Metal hardware (estimated look)",
                {5.0f}, {{0.70f, 0.70f, 0.72f}, 0.28f, 0.0f, 0, 1.0f, 0.0f, FootwearFinish::Metal, 1.0f});
            set(FootwearMaterialId::LaceCord, "lace_cord", "Lace cord (estimated look)",
                {0.1f}, {{0.06f, 0.06f, 0.06f}, 0.85f, 0.15f, 0, 1.0f, 0.0f});
            set(FootwearMaterialId::StitchThread, "thread", "Stitch thread (estimated look)",
                {0.1f}, {{0.72f, 0.70f, 0.64f}, 0.70f, 0.20f, 0, 1.0f, 0.0f});
            set(FootwearMaterialId::TextileLining, "lining", "Textile lining (estimated look)",
                {0.3f}, {{0.45f, 0.42f, 0.38f}, 0.92f, 0.10f, 3, 0.9f, 0.14f});
            set(FootwearMaterialId::Suede, "suede", "Suede (estimated look)",
                {0.8f}, {{0.42f, 0.26f, 0.17f}, 0.96f, 0.30f, 0, 1.0f, 0.0f, FootwearFinish::Suede, 0.0f, 0.5f, 0.5f});
            set(FootwearMaterialId::PatentLeather, "patent_leather", "Patent leather (estimated look)",
                {0.9f}, {{0.04f, 0.035f, 0.04f}, 0.10f, 0.0f, 0, 1.0f, 0.0f, FootwearFinish::Patent});
            set(FootwearMaterialId::WovenStrap, "woven_strap", "Woven strap (estimated look)",
                {0.5f}, {{0.36f, 0.25f, 0.15f}, 0.88f, 0.14f, 2, 2.4f, 0.55f});
            set(FootwearMaterialId::BrushedMetal, "brushed_metal", "Brushed metal (estimated look)",
                {5.0f}, {{0.78f, 0.62f, 0.36f}, 0.34f, 0.0f, 0, 1.0f, 0.0f, FootwearFinish::Metal, 1.0f});
            set(FootwearMaterialId::HeelResin, "heel_resin", "Heel resin (estimated look)",
                {1.5f}, {{0.05f, 0.05f, 0.055f}, 0.30f, 0.0f, 0, 1.0f, 0.0f, FootwearFinish::Patent});
            return t;
        }();
        return table;
    }
    static const FootwearMaterialPreset& get(FootwearMaterialId id) { return all()[static_cast<size_t>(id)]; }
    static FootwearMaterialId fromKey(const std::string& key, FootwearMaterialId fallback) {
        for (const auto& m : all()) if (key == m.key) return m.id;
        return fallback;
    }
};

// One region's assignment: a preset plus optional appearance overrides. Physics never reads the overrides.
struct FootwearMaterialSlot {
    FootwearMaterialId material = FootwearMaterialId::RubberSole;
    bool overrideColor = false;
    Vec3 color{0.5f};
    float roughnessOffset = 0.0f;      // added to the preset roughness, clamped
    float textureScale = 1.0f;         // multiplies the preset weave and relief scale
    bool operator==(const FootwearMaterialSlot&) const = default;

    FootwearRenderMaterial resolve() const {
        FootwearRenderMaterial r = FootwearMaterials::get(material).render;
        if (overrideColor) r.color = color;
        r.roughness = std::clamp(r.roughness + roughnessOffset, 0.05f, 1.0f);
        r.weaveScaleMm *= textureScale;
        r.bumpScaleMm *= textureScale;
        return r;
    }
};

// Maps a render material to the cloth shader's parameters.
inline FabricRenderMaterial toFabricRenderMaterial(const FootwearRenderMaterial& r, const char* name) {
    FabricRenderMaterial m = FabricRenderMaterial::getPreset(FabricVisualPreset::CUSTOM);
    m.name = name;
    m.baseColor = r.color;
    m.roughness = r.roughness;
    m.sheen = r.sheen;
    m.weaveType = r.weave;
    m.weaveScale = r.weaveScaleMm;
    m.weaveStrength = r.weaveStrength;
    m.metallic = r.metallic;
    m.skinShading = false;
    m.enableTwoSided = true;
    return m;
}

} // namespace clo3d
