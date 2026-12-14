#pragma once
// Accessory material presets (ACCESSORIES_ARCHITECTURE.md, "Materials and rendering"). Render-only description: no material here
// affects geometry, fit or motion. Values are ESTIMATED visual approximations for the existing preview renderer, not measured BRDFs:
// there is no environment map, no transparency and no refraction in the current pipeline.
//
// `finish` uses the same codes as the footwear surface shader's u_Finish (FootwearShaders.h: 0 cloth, 1 rubber, 2 leather, 3 suede,
// 4 patent / gloss coat, 5 metal), so an accessory renderer can reuse that registered shader at integration without a new shader or a
// change to any existing one. `transparent` marks surfaces the current renderer cannot show correctly (lenses, crystals): they are
// built and measured, but drawing them is opt-in and they render opaque when drawn.
#include "../geometry/Math.h"
#include <array>
#include <string>

namespace clo3d {

enum class AccessoryMaterialId : uint8_t {
    MatteAcetate = 0, GlossAcetate, PolishedSteel, BrushedSteel, YellowGold, RoseGold, Silver, Leather, Rubber, CottonTwill,
    LensClear, LensTinted, DialEnamel, Gemstone, Count
};
inline constexpr int kAccessoryMaterialCount = static_cast<int>(AccessoryMaterialId::Count);

struct AccessoryMaterial {
    const char* key;
    const char* name;
    Vec3 color;          // sRGB base colour
    float roughness;
    float metallic;
    int finish;          // footwear shader finish code
    bool transparent;    // not representable by the current renderer
};

class AccessoryMaterials {
public:
    static const AccessoryMaterial& get(AccessoryMaterialId id) {
        static const std::array<AccessoryMaterial, kAccessoryMaterialCount> table = {{
            {"matte_acetate", "Matte acetate", Vec3(0.08f, 0.07f, 0.07f), 0.55f, 0.0f, 2, false},
            {"gloss_acetate", "Gloss acetate", Vec3(0.30f, 0.16f, 0.08f), 0.20f, 0.0f, 4, false},
            {"polished_steel", "Polished steel (approx.)", Vec3(0.78f, 0.78f, 0.80f), 0.15f, 1.0f, 5, false},
            {"brushed_steel", "Brushed steel (approx.)", Vec3(0.66f, 0.66f, 0.68f), 0.40f, 1.0f, 5, false},
            {"yellow_gold", "Gold colour (approx.)", Vec3(0.92f, 0.74f, 0.36f), 0.18f, 1.0f, 5, false},
            {"rose_gold", "Rose-gold colour (approx.)", Vec3(0.90f, 0.62f, 0.52f), 0.20f, 1.0f, 5, false},
            {"silver", "Silver colour (approx.)", Vec3(0.86f, 0.86f, 0.88f), 0.12f, 1.0f, 5, false},
            {"leather", "Leather-like", Vec3(0.30f, 0.17f, 0.09f), 0.55f, 0.0f, 2, false},
            {"rubber", "Rubber-like", Vec3(0.10f, 0.10f, 0.11f), 0.70f, 0.0f, 1, false},
            {"cotton_twill", "Cotton twill", Vec3(0.12f, 0.18f, 0.34f), 0.85f, 0.0f, 0, false},
            {"lens_clear", "Clear lens (not renderable)", Vec3(0.90f, 0.93f, 0.95f), 0.05f, 0.0f, 4, true},
            {"lens_tinted", "Tinted lens (not renderable)", Vec3(0.18f, 0.20f, 0.18f), 0.05f, 0.0f, 4, true},
            {"dial_enamel", "Dial", Vec3(0.94f, 0.93f, 0.90f), 0.35f, 0.0f, 4, false},
            {"gemstone", "Gemstone colour (no refraction)", Vec3(0.75f, 0.85f, 0.95f), 0.05f, 0.0f, 4, true},
        }};
        return table[static_cast<size_t>(id) < table.size() ? static_cast<size_t>(id) : 0];
    }
    static AccessoryMaterialId fromKey(const std::string& key, AccessoryMaterialId fallback) {
        for (int i = 0; i < kAccessoryMaterialCount; ++i)
            if (key == get(static_cast<AccessoryMaterialId>(i)).key) return static_cast<AccessoryMaterialId>(i);
        return fallback;
    }
};

// A part's material choice with an optional colour override.
struct AccessoryMaterialSlot {
    AccessoryMaterialId material = AccessoryMaterialId::MatteAcetate;
    bool overrideColor = false;
    Vec3 color{0.5f};
    Vec3 resolvedColor() const { return overrideColor ? color : AccessoryMaterials::get(material).color; }
    bool operator==(const AccessoryMaterialSlot&) const = default;
};

} // namespace clo3d
