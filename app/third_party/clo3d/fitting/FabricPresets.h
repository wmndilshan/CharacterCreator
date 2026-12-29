#pragma once
// Fabric presets: simulation parameters plus render appearance for the garments in the desktop app
// (FABRIC_MATERIAL_PRESETS.md).
//
// ESTIMATED SIMULATION PRESETS, NOT CALIBRATED. No fabric in this table was measured. The values are order-of-
// magnitude estimates chosen so the XPBD solver behaves plausibly for the fabric class:
//   * density: typical areal mass of the fabric class (jersey ~160 g/m^2; 12 oz/yd^2 denim = 0.407 kg/m^2 by unit
//     conversion; lightweight blouse woven ~100 g/m^2);
//   * stretch and bending stiffness: relative ordering (woven > knit in stretch, denim >> blouse > jersey in bending),
//     not measured moduli. With 6 Gauss-Seidel iterations the solver's effective stretch stiffness saturates well
//     below these values, so stretch results are governed more by iterations/substeps than by this number.
// The measured-calibration path (FabricCalibration*, test_fabric_measurement_ingestion) is separate and requires
// laboratory records with provenance; none of these presets claim that status.
//
// Jersey reproduces the ClothSimSettings defaults exactly, so garments that used the defaults (tees, skirts) are
// unchanged. No XPBD equation, iteration count, substep count or collision setting is changed by a preset.
#include "../rendering/PBRMaterial.h"
#include "GarmentSimulation.h"
#include <array>

namespace clo3d {

enum class FabricPresetId { CottonJersey = 0, Denim = 1, WovenBlouse = 2, SilkLike = 3, CottonSaree = 4, SyntheticSaree = 5,
                            CottonPetticoat = 6, ZariBorder = 7, SchoolCotton = 8, TieWoven = 9 };
constexpr size_t kFabricPresetCount = 10;

// Procedural weave drawn by the cloth shader in pattern space (UVs are pattern coordinates in metres).
enum class WeavePattern { None = 0, Knit = 1, Twill = 2, Plain = 3 };

struct FabricPreset {
    FabricPresetId id = FabricPresetId::CottonJersey;
    const char* name = "";
    const char* provenance = "estimated simulation preset (not calibrated)";
    // Simulation (applied to ClothSimSettings).
    float density = 0.16f;            // kg/m^2
    float stretchStiffness = 1500.0f; // N/m
    float bendingStiffness = 4e-6f;   // N*m
    float friction = 0.3f;            // slip damping: fraction of slip removed per substep (every registered garment)
    float skinFriction = 0.4f;        // Coulomb coefficient against the body (documents with contactFriction); estimated:
                                      // published cloth-on-dry-skin values lie roughly between 0.2 (silk, synthetics) and 0.6
    // Appearance.
    Vec3 baseColor{0.16f, 0.30f, 0.62f};   // sRGB
    float roughness = 0.85f;
    float sheen = 0.35f;
    WeavePattern weave = WeavePattern::None;
    float weaveScaleMm = 1.0f;        // one weave repeat in millimetres
    float weaveStrength = 0.0f;       // 0..1 contrast of the procedural weave
    Vec3 threadColor{0.85f, 0.85f, 0.85f};   // topstitching (render-only details)
};

class FabricPresets {
public:
    static const std::array<FabricPreset, kFabricPresetCount>& all() {
        static const std::array<FabricPreset, kFabricPresetCount> presets = [] {
            std::array<FabricPreset, kFabricPresetCount> p{};
            FabricPreset& jersey = p[0];
            jersey.id = FabricPresetId::CottonJersey;
            jersey.name = "Cotton jersey (estimated)";
            jersey.density = 0.16f; jersey.stretchStiffness = 1500.0f; jersey.bendingStiffness = 4e-6f; jersey.friction = 0.3f;
            jersey.baseColor = Vec3(0.16f, 0.30f, 0.62f);
            jersey.roughness = 0.85f; jersey.sheen = 0.35f;
            jersey.weave = WeavePattern::Knit; jersey.weaveScaleMm = 1.2f; jersey.weaveStrength = 0.10f;
            jersey.threadColor = Vec3(0.20f, 0.32f, 0.60f);

            FabricPreset& denim = p[1];
            denim.id = FabricPresetId::Denim;
            denim.name = "Denim, 12 oz (estimated)";
            // friction is the solver's slip damping (fraction of tangential slip removed per substep), not a Coulomb
            // coefficient. Measured on the jeans (Walk, 8 substeps): 0.4 -> stretch p95 22.9%, 0.1 -> 19.7%; a tight
            // leg tube that cannot slide over the skin stretches with the skinned surface.
            denim.density = 0.40f; denim.stretchStiffness = 6000.0f; denim.bendingStiffness = 4e-5f; denim.friction = 0.1f;
            denim.baseColor = Vec3(0.11f, 0.18f, 0.32f);   // indigo
            denim.roughness = 0.92f; denim.sheen = 0.12f;
            denim.weave = WeavePattern::Twill; denim.weaveScaleMm = 2.2f; denim.weaveStrength = 0.35f;
            denim.threadColor = Vec3(0.83f, 0.58f, 0.24f);   // classic gold topstitch

            FabricPreset& blouse = p[2];
            blouse.id = FabricPresetId::WovenBlouse;
            blouse.name = "Lightweight woven blouse fabric (estimated)";
            blouse.density = 0.10f; blouse.stretchStiffness = 3000.0f; blouse.bendingStiffness = 2e-6f; blouse.friction = 0.25f;
            blouse.baseColor = Vec3(0.90f, 0.88f, 0.84f);
            blouse.roughness = 0.70f; blouse.sheen = 0.30f;
            blouse.weave = WeavePattern::Plain; blouse.weaveScaleMm = 0.8f; blouse.weaveStrength = 0.12f;
            blouse.threadColor = Vec3(0.86f, 0.84f, 0.80f);

            // Saree fabrics (SAREE_MATERIAL_AND_RENDERING.md). Estimated presets: densities are typical areal masses of
            // the fabric class (light silk ~80 g/m^2, saree cotton ~120 g/m^2, polyester georgette ~90 g/m^2); stretch
            // and bending are an ordering only (silk most fluid in bending, cotton stiffest, synthetic least stretch-
            // resistant), not measured moduli. Not calibrated; no measured textile is represented.
            FabricPreset& silk = p[3];
            silk.id = FabricPresetId::SilkLike;
            silk.name = "Silk-like saree fabric (estimated)";
            silk.skinFriction = 0.25f; silk.density = 0.08f; silk.stretchStiffness = 2500.0f; silk.bendingStiffness = 1e-6f; silk.friction = 0.2f;
            silk.baseColor = Vec3(0.55f, 0.06f, 0.12f);
            silk.roughness = 0.45f; silk.sheen = 0.60f;
            silk.weave = WeavePattern::Plain; silk.weaveScaleMm = 0.5f; silk.weaveStrength = 0.05f;
            silk.threadColor = Vec3(0.80f, 0.62f, 0.25f);

            FabricPreset& cotton = p[4];
            cotton.id = FabricPresetId::CottonSaree;
            cotton.name = "Cotton saree fabric (estimated)";
            cotton.density = 0.12f; cotton.stretchStiffness = 3000.0f; cotton.bendingStiffness = 3e-6f; cotton.friction = 0.3f;
            cotton.baseColor = Vec3(0.85f, 0.78f, 0.62f);
            cotton.roughness = 0.88f; cotton.sheen = 0.15f;
            cotton.weave = WeavePattern::Plain; cotton.weaveScaleMm = 0.9f; cotton.weaveStrength = 0.12f;
            cotton.threadColor = Vec3(0.40f, 0.25f, 0.15f);

            FabricPreset& synth = p[5];
            synth.id = FabricPresetId::SyntheticSaree;
            synth.name = "Lightweight synthetic saree fabric (estimated)";
            synth.skinFriction = 0.25f; synth.density = 0.09f; synth.stretchStiffness = 2000.0f; synth.bendingStiffness = 1.5e-6f; synth.friction = 0.15f;
            synth.baseColor = Vec3(0.10f, 0.35f, 0.45f);
            synth.roughness = 0.50f; synth.sheen = 0.40f;
            synth.weave = WeavePattern::Plain; synth.weaveScaleMm = 0.6f; synth.weaveStrength = 0.06f;
            synth.threadColor = Vec3(0.85f, 0.85f, 0.85f);

            // Saree underlayer and border (PETTICOAT_AND_SAREE_TUCK.md, PER_GARMENT_MATERIALS.md). Estimated: a plain
            // cotton petticoat (~110 g/m^2, firmer than saree silk) and a silk border with metallic zari weft, assumed
            // heavier and stiffer in bending than the body silk. Not calibrated; no measured textile is represented.
            FabricPreset& petticoat = p[6];
            petticoat.id = FabricPresetId::CottonPetticoat;
            petticoat.name = "Cotton petticoat fabric (estimated)";
            petticoat.density = 0.11f; petticoat.stretchStiffness = 3500.0f; petticoat.bendingStiffness = 4e-6f; petticoat.friction = 0.3f;
            petticoat.baseColor = Vec3(0.78f, 0.72f, 0.66f);
            petticoat.roughness = 0.90f; petticoat.sheen = 0.10f;
            petticoat.weave = WeavePattern::Plain; petticoat.weaveScaleMm = 0.9f; petticoat.weaveStrength = 0.10f;
            petticoat.threadColor = Vec3(0.70f, 0.66f, 0.60f);

            FabricPreset& zari = p[7];
            zari.id = FabricPresetId::ZariBorder;
            zari.name = "Silk with zari border weave (estimated)";
            zari.skinFriction = 0.3f; zari.density = 0.12f; zari.stretchStiffness = 3500.0f; zari.bendingStiffness = 4e-6f; zari.friction = 0.2f;
            zari.baseColor = Vec3(0.80f, 0.62f, 0.25f);
            zari.roughness = 0.35f; zari.sheen = 0.50f;
            zari.weave = WeavePattern::Twill; zari.weaveScaleMm = 0.6f; zari.weaveStrength = 0.15f;
            zari.threadColor = Vec3(0.80f, 0.62f, 0.25f);

            // School uniform (SCHOOL_UNIFORM_IMPLEMENTATION_REPORT.md). Estimated: a plain-weave cotton / poly-cotton
            // uniform fabric (~130 g/m^2, firmer than the blouse fabric) and a woven tie (~200 g/m^2 incl. interlining,
            // stiff in bending). Not calibrated; no measured textile is represented.
            FabricPreset& uniform = p[8];
            uniform.id = FabricPresetId::SchoolCotton;
            uniform.name = "White school-uniform cotton (estimated)";
            uniform.density = 0.13f; uniform.stretchStiffness = 3500.0f; uniform.bendingStiffness = 6e-6f; uniform.friction = 0.3f;
            uniform.baseColor = Vec3(0.93f, 0.93f, 0.91f);
            uniform.roughness = 0.86f; uniform.sheen = 0.18f;
            uniform.weave = WeavePattern::Plain; uniform.weaveScaleMm = 0.6f; uniform.weaveStrength = 0.10f;
            uniform.threadColor = Vec3(0.88f, 0.88f, 0.86f);

            FabricPreset& tie = p[9];
            tie.id = FabricPresetId::TieWoven;
            tie.name = "Woven tie fabric with interlining (estimated)";
            tie.density = 0.20f; tie.stretchStiffness = 6000.0f; tie.bendingStiffness = 4e-5f; tie.friction = 0.3f;
            tie.baseColor = Vec3(0.08f, 0.16f, 0.42f);
            tie.roughness = 0.55f; tie.sheen = 0.30f;
            tie.weave = WeavePattern::Twill; tie.weaveScaleMm = 0.8f; tie.weaveStrength = 0.15f;
            tie.threadColor = Vec3(0.08f, 0.16f, 0.42f);
            return p;
        }();
        return presets;
    }
    static const FabricPreset& get(FabricPresetId id) { return all()[static_cast<size_t>(id)]; }

    // Simulation fields only; collision, iterations, substeps and the seam pass are left as they are.
    static void apply(const FabricPreset& f, ClothSimSettings& s) {
        s.density = f.density;
        s.stretchStiffness = f.stretchStiffness;
        s.bendingStiffness = f.bendingStiffness;
        s.friction = f.friction;
    }

    // Physical part only, for per-triangle materials (ClothSimSettings::materials).
    static ClothSimSettings::PhysicalMaterial physical(const FabricPreset& f) { return {f.density, f.stretchStiffness, f.bendingStiffness}; }

    static FabricRenderMaterial renderMaterial(const FabricPreset& f, const Vec3& color, float roughness) {
        FabricRenderMaterial m = FabricRenderMaterial::getPreset(FabricVisualPreset::CUSTOM);
        m.name = f.name;
        m.baseColor = color;
        m.roughness = roughness;
        m.sheen = f.sheen;
        m.weaveType = static_cast<int>(f.weave);
        m.weaveScale = f.weaveScaleMm;
        m.weaveStrength = f.weaveStrength;
        m.skinShading = false;
        m.enableTwoSided = true;
        return m;
    }
};

} // namespace clo3d
