#pragma once
#include <string>
#include "../geometry/Math.h"
#include "SareeDesign.h"

namespace clo3d {

enum class AlphaMode {
    OPAQUE_MODE,
    MASK_MODE,
    BLEND_MODE
};

struct PBRMaterial {
    std::string name = "PBR Base Material";
    Vec3 baseColor = {0.8f, 0.8f, 0.8f};
    float metallic = 0.0f;
    float roughness = 0.5f;
    float ambientOcclusion = 1.0f;
    float alpha = 1.0f;
    AlphaMode alphaMode = AlphaMode::OPAQUE_MODE;
};

enum class FabricVisualPreset {
    COTTON,
    DENIM,
    SILK,
    WOOL,
    POLYESTER,
    JERSEY,
    CUSTOM
};

struct FabricRenderMaterial {
    std::string name = "Cotton Visual";
    FabricVisualPreset preset = FabricVisualPreset::COTTON;
    Vec3 baseColor = {0.85f, 0.85f, 0.85f};
    float roughness = 0.7f;
    float metallic = 0.0f;
    float sheen = 0.1f;
    float weaveScale = 1.0f; // mm per weave unit
    float weaveStrength = 0.5f;
    int weaveType = 0;
    const SareeDesign* saree = nullptr;   // saree pattern engine (cloth shader); null = off        // procedural weave in the cloth shader: 0 none, 1 knit, 2 twill, 3 plain (FabricPresets.h)
    int clothPattern = 0;                        // 0 off, 1 diagonal stripes, 2 small check (cloth shader)
    Vec3 clothPatternColor{1.0f};                // sRGB
    Vec3 clothPatternParams{0.008f, 0.032f, 0.785f};   // stripe width, period (m), angle (rad)
    float foldShading = 0.0f;                    // 0 off: approximate fold cavity term (white fabric)
    float normalStrength = 1.0f;
    float thicknessVisualMm = 0.8f;
    bool enableTwoSided = true;
    bool skinShading = false;
    // Optional fabric texture (render-only; Phase 12): GL texture name (0 = none), repeat size in metres of pattern
    // space (cloth UVs are in metres) and rotation. The texture colour is multiplied by baseColor.
    unsigned int textureId = 0;
    float textureScaleM = 0.10f;
    float textureRotationRad = 0.0f;

    static FabricRenderMaterial getPreset(FabricVisualPreset p) {
        FabricRenderMaterial mat;
        mat.preset = p;
        switch (p) {
            case FabricVisualPreset::COTTON:
                mat.name = "Cotton Standard";
                mat.baseColor = {0.85f, 0.82f, 0.78f};
                mat.roughness = 0.75f;
                mat.sheen = 0.05f;
                mat.weaveScale = 1.2f;
                break;
            case FabricVisualPreset::DENIM:
                mat.name = "Indigoid Denim";
                mat.baseColor = {0.15f, 0.25f, 0.45f};
                mat.roughness = 0.85f;
                mat.sheen = 0.02f;
                mat.weaveScale = 2.5f;
                break;
            case FabricVisualPreset::SILK:
                mat.name = "Mulberry Silk";
                mat.baseColor = {0.92f, 0.90f, 0.95f};
                mat.roughness = 0.25f;
                mat.sheen = 0.85f;
                mat.weaveScale = 0.5f;
                break;
            case FabricVisualPreset::WOOL:
                mat.name = "Woven Wool";
                mat.baseColor = {0.40f, 0.38f, 0.35f};
                mat.roughness = 0.90f;
                mat.sheen = 0.01f;
                mat.weaveScale = 3.0f;
                break;
            case FabricVisualPreset::POLYESTER:
                mat.name = "Technical Polyester";
                mat.baseColor = {0.20f, 0.60f, 0.80f};
                mat.roughness = 0.40f;
                mat.sheen = 0.30f;
                mat.weaveScale = 0.8f;
                break;
            case FabricVisualPreset::JERSEY:
                mat.name = "Cotton Jersey";
                mat.baseColor = {0.70f, 0.70f, 0.72f};
                mat.roughness = 0.65f;
                mat.sheen = 0.10f;
                mat.weaveScale = 1.0f;
                break;
            default:
                break;
        }
        return mat;
    }
};

} // namespace clo3d
