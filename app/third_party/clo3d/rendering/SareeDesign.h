#pragma once
// Saree decorative design (SAREE_PATTERN_DESIGN_ENGINE.md): data only. The cloth shader evaluates it procedurally in
// the fabric's UV space (u along the length, v across, metres), so a design change never touches the simulation mesh
// and the decoration cannot swim: it is a function of the cloth's own (u, v), with a deterministic integer seed.
#include "../geometry/Math.h"
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace clo3d {

enum class SareePatternFamily { ZariBorder = 0, Floral = 1, Geometric = 2, PlainContrast = 3, Contemporary = 4 };
inline const char* sareePatternFamilyName(SareePatternFamily f) {
    switch (f) {
        case SareePatternFamily::ZariBorder: return "Traditional zari border";
        case SareePatternFamily::Floral: return "Floral";
        case SareePatternFamily::Geometric: return "Geometric";
        case SareePatternFamily::PlainContrast: return "Plain with contrast border";
        case SareePatternFamily::Contemporary: return "Contemporary";
    }
    return "?";
}
enum class SareePalluDesign { Motifs = 0, Stripes = 1, Lattice = 2 };
enum class MotifSymmetry { None = 0, Mirror = 1, HalfDrop = 2 };

struct SareeDesign {
    SareePatternFamily family = SareePatternFamily::ZariBorder;
    Vec3 bodyColor{0.55f, 0.06f, 0.12f};      // sRGB
    Vec3 secondaryColor{0.85f, 0.45f, 0.10f}; // motifs / gradient end
    Vec3 borderColor{0.20f, 0.05f, 0.25f};
    Vec3 palluColor{0.45f, 0.05f, 0.10f};
    Vec3 zariColor{0.86f, 0.68f, 0.30f};      // metallic gold-like
    float borderWidth = 0.10f;                // long edges
    float innerBorderWidth = 0.012f;          // thin inner border line (0: none)
    float innerBorderGap = 0.015f;
    float palluEndBorder = 0.12f;             // decorative band at the pallu end
    float motifScale = 0.045f;                // motif size (m)
    float motifSpacing = 0.12f;               // grid pitch (m)
    float zari = 0.8f;                        // metallic strength of zari regions (0..1)
    SareePalluDesign pallu = SareePalluDesign::Motifs;
    MotifSymmetry symmetry = MotifSymmetry::HalfDrop;
    uint32_t seed = 1;
    // Visibility (inspection).
    bool showBorders = true, showMotifs = true;
    // Fabric layout (from the saree definition), set by the outfit.
    float length = 5.0f, width = 0.95f, palluStart = 4.1f;
    float tuckedTopUntil = 0.0f;   // the upper edge is tucked in (border hidden) for u below this (set by the drape)

    static SareeDesign preset(SareePatternFamily f) {
        SareeDesign d;
        d.family = f;
        switch (f) {
            case SareePatternFamily::ZariBorder: break;
            case SareePatternFamily::Floral:
                d.bodyColor = Vec3(0.95f, 0.80f, 0.55f); d.secondaryColor = Vec3(0.75f, 0.15f, 0.30f); d.borderColor = Vec3(0.10f, 0.40f, 0.25f);
                d.palluColor = Vec3(0.85f, 0.35f, 0.40f); d.zari = 0.35f; d.motifScale = 0.05f; d.motifSpacing = 0.14f; d.pallu = SareePalluDesign::Motifs;
                break;
            case SareePatternFamily::Geometric:
                d.bodyColor = Vec3(0.08f, 0.18f, 0.40f); d.secondaryColor = Vec3(0.90f, 0.85f, 0.70f); d.borderColor = Vec3(0.70f, 0.10f, 0.10f);
                d.palluColor = Vec3(0.70f, 0.10f, 0.10f); d.zari = 0.5f; d.motifScale = 0.035f; d.motifSpacing = 0.09f; d.pallu = SareePalluDesign::Lattice;
                d.symmetry = MotifSymmetry::Mirror;
                break;
            case SareePatternFamily::PlainContrast:
                d.bodyColor = Vec3(0.92f, 0.88f, 0.78f); d.borderColor = Vec3(0.60f, 0.05f, 0.08f); d.palluColor = Vec3(0.60f, 0.05f, 0.08f);
                d.zari = 0.6f; d.borderWidth = 0.08f; d.pallu = SareePalluDesign::Stripes;
                break;
            case SareePatternFamily::Contemporary:
                d.bodyColor = Vec3(0.10f, 0.45f, 0.55f); d.secondaryColor = Vec3(0.55f, 0.20f, 0.55f); d.borderColor = Vec3(0.05f, 0.05f, 0.08f);
                d.palluColor = Vec3(0.55f, 0.20f, 0.55f); d.zari = 0.25f; d.borderWidth = 0.06f; d.motifScale = 0.06f; d.motifSpacing = 0.18f;
                d.pallu = SareePalluDesign::Stripes; d.symmetry = MotifSymmetry::None;
                break;
        }
        return d;
    }
};

// CPU reference of the shader's layout (same formulas as CharacterShaders.h sareeSurface, without anti-aliasing):
// used by tests and tools. Region of a fabric point and the motif cell / per-cell hash of the deterministic grid.
enum class SareeRegionMask { Body = 0, Border = 1, InnerBorder = 2, Pallu = 3, PalluEndBorder = 4 };
struct SareePatternLayout {
    static float fract(float x) { return x - std::floor(x); }
    static float hash21(float px, float py) {   // GLSL: p = fract(p * vec2(123.34, 456.21)); p += dot(p, p + 45.32); fract(p.x * p.y)
        float x = fract(px * 123.34f), y = fract(py * 456.21f);
        const float d = x * (x + 45.32f) + y * (y + 45.32f);
        x += d; y += d;
        return fract(x * y);
    }
    static SareeRegionMask region(const SareeDesign& d, float u, float v) {
        const bool topVisible = u >= d.tuckedTopUntil;
        const float dEdge = topVisible ? std::min(v, d.width - v) : v;
        if (d.showBorders && dEdge < d.borderWidth) return SareeRegionMask::Border;
        if (d.showBorders && d.innerBorderWidth > 0.0f && dEdge >= d.borderWidth + d.innerBorderGap &&
            dEdge < d.borderWidth + d.innerBorderGap + d.innerBorderWidth) return SareeRegionMask::InnerBorder;
        if (u >= d.length - d.palluEndBorder) return SareeRegionMask::PalluEndBorder;
        if (u >= d.palluStart) return SareeRegionMask::Pallu;
        return SareeRegionMask::Body;
    }
    // Motif grid cell (with half-drop) and its hash for a given pitch (the body uses motifSpacing).
    static void motifCell(const SareeDesign& d, float u, float v, float spacing, int& cx, int& cy, float& hash) {
        float gx = u / spacing, gy = v / spacing;
        cx = static_cast<int>(std::floor(gx));
        if (d.symmetry == MotifSymmetry::HalfDrop && (cx % 2 + 2) % 2 == 1) gy += 0.5f;
        cy = static_cast<int>(std::floor(gy));
        const float seed = static_cast<float>(d.seed % 997u);
        hash = hash21(static_cast<float>(cx) + seed * 0.37f, static_cast<float>(cy) + seed * 0.37f);
    }
};

} // namespace clo3d
