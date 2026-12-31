#pragma once

#include <nlohmann/json.hpp>
#include <glm/glm.hpp>

namespace fb {

struct SkinGradingParams {
    int skinAtlasPreset = 0;         // 0=Studio HD, 1=P4 Photo Bake, 2=Carbon3 Base, 3=Forensic S110, 4=Custom
    float melaninShift = 0.0f;       // [-0.5, 0.5]
    float hemoglobinWarmth = 0.02f;  // [-0.5, 0.5]
    float undertoneShift = 0.0f;     // [-0.5, 0.5] (- cool/olive .. + golden)
    float contrast = 1.02f;          // [0.7, 1.4]
    float brightness = 1.0f;         // [0.7, 1.4]
    float shadowLift = 0.22f;        // [0.0, 1.0] soft de-light lift of baked darks
    float roughnessScale = 1.08f;     // [0.6, 1.5]
    float oiliness = 0.14f;          // [0.0, 1.0] T-zone dual-lobe sebum sheen
    float poreStrength = 0.42f;      // [0.0, 1.5]
    float poreScale = 14.0f;         // [6.0, 28.0]
    float specScale = 0.72f;         // [0.2, 2.0]
    float freckleContrast = 1.0f;    // [0.5, 1.6]
    float sssStrength = 1.08f;       // [0.0, 2.0]
    float underEyeConcealer = 0.50f; // [0.0, 1.0]
    float blushStrength = 0.12f;     // [0.0, 1.0]
    glm::vec3 blushColor{0.78f, 0.35f, 0.33f};
    float noseRedness = 0.06f;       // [-0.5, 1.0]
    float bakedBrowShadow = 0.0f;    // [0.0, 1.0]
    float earToneMatch = 0.38f;      // [0.0, 1.0] harmonizes ear chroma/luma to cheek skin
    float earRedness = 0.10f;        // [-0.5, 1.0]
    float earTranslucency = 1.05f;   // [0.0, 2.0]
    float earCavityAO = 1.24f;       // [0.2, 1.8]
    float vellusSheen = 0.45f;       // [0.0, 1.5] facial peach-fuzz grazing backscatter
    float strainWrinkleGain = 0.75f; // [0.0, 2.0] automatic mesh-elasticity wrinkle/pore/flush coupling
    float microRoughnessBreakup = 0.45f; // [0.0, 1.5] multi-scale sebum/roughness & dermal micro-variation
    float subsurfaceTranslucency = 1.00f; // [0.0, 2.0] thin-tissue nose/ear/eyelid/lip warm transmission
    float photoMarks = 1.0f;         // [0.0, 2.0] moles, pimples and freckles found on the photo (heads with a generated skin)
    float photoSkin = 0.0f;          // >= 0.5: the photograph projected on the head instead of the generated skin
};

struct EyeGradingParams {
    glm::vec3 irisTint{1.0f, 1.0f, 1.0f};
    float irisBrightness = 0.80f;    // [0.5, 1.6]
    float irisScale = 1.0f;          // [0.8, 1.25]
    float limbusDarkness = 1.22f;    // [0.0, 2.0]
    float corneaWetness = 0.95f;     // [0.2, 2.0]
    float scleraBrightness = 0.94f;  // [0.7, 1.3]
    float scleraWarmth = 0.05f;      // [-0.5, 0.5]
    float pupilScale = 1.0f;         // [0.65, 1.4]
    float refractionStrength = 1.0f; // [0.0, 2.0]
    float lashDarkness = 1.0f;       // [0.3, 1.5]
};

struct LipDentalParams {
    glm::vec3 lipTintColor{0.58f, 0.24f, 0.25f};
    float lipTintStrength = 0.10f;   // [0.0, 1.0]
    float lipRoughness = 0.42f;      // [0.12, 0.75]
    float lipCreaseDepth = 0.65f;    // [0.0, 1.5]
    float lipWetline = 0.16f;        // [0.0, 1.0]
    float teethWhiteness = 1.02f;    // [0.6, 1.5]
    float teethGloss = 1.05f;        // [0.3, 2.0]
    float gumPinkness = 1.0f;        // [0.5, 1.5]
    glm::vec3 teethColor{1.0f};      // tint of the enamel
    glm::vec3 gumColor{1.0f};        // tint of the gums
    glm::vec3 plaqueColor{0.86f, 0.68f, 0.36f};
    float plaque = 0.0f;             // [0, 1] film along the gum line and between the teeth
};

// How this person smiles. Used by the smile and laugh previews and by "Use as expression"; saved with the character.
struct SmileStyle {
    float gumExposure = 0.0f;   // [-0.3, 1] upper lip lift: teeth, then gums
    float width = 0.0f;         // [-0.5, 1]
    float cornerLift = 0.0f;    // [-1, 1]
    float lowerTeeth = 0.0f;    // [-0.2, 1] lower lip down
    float asymmetry = 0.0f;     // [-1, 1] + = the character's left corner leads
    float lipThinning = 0.0f;   // [0, 1] stretched lips get thinner
    float cheekLift = 0.0f;     // [-0.5, 1]
    float jawOpen = 0.0f;       // [-1, 1] less or more jaw than usual
};
struct SmileField { const char* id; const char* label; float lo, hi; float SmileStyle::*ptr; const char* help; };
inline constexpr SmileField kSmileFields[] = {
    {"gum_exposure", "Gum exposure", -0.3f, 1.0f, &SmileStyle::gumExposure, "How far the upper lip lifts: teeth first, then gums"},
    {"width", "Smile width", -0.5f, 1.0f, &SmileStyle::width, "How far the corners go apart"},
    {"corner_lift", "Corner lift", -1.0f, 1.0f, &SmileStyle::cornerLift, "How far the corners go up"},
    {"lower_teeth", "Lower teeth", -0.2f, 1.0f, &SmileStyle::lowerTeeth, "How much of the lower teeth shows"},
    {"asymmetry", "Asymmetry", -1.0f, 1.0f, &SmileStyle::asymmetry, "One corner leads: + the character's left"},
    {"lip_thinning", "Lip thinning", 0.0f, 1.0f, &SmileStyle::lipThinning, "Lips get thinner as they stretch"},
    {"cheek_lift", "Cheek lift", -0.5f, 1.0f, &SmileStyle::cheekLift, "How much the cheeks push up under the eyes"},
    {"jaw_open", "Jaw", -1.0f, 1.0f, &SmileStyle::jawOpen, "Less or more open than usual"}};

// the mouth colours in saved characters (missing = no tint, as in files from before)
inline nlohmann::json oralToJson(const LipDentalParams& d) {
    auto c = [](const glm::vec3& v) { return nlohmann::json{v.r, v.g, v.b}; };
    return {{"teeth", c(d.teethColor)}, {"gums", c(d.gumColor)}, {"plaque", c(d.plaqueColor)}, {"plaque_amount", d.plaque}};
}
inline void oralFromJson(const nlohmann::json& j, LipDentalParams& d) {
    const LipDentalParams def;
    auto c = [&](const char* k, const glm::vec3& f) {
        if (!j.is_object() || !j.contains(k) || !j[k].is_array() || j[k].size() != 3) return f;
        return glm::vec3(j[k][0].get<float>(), j[k][1].get<float>(), j[k][2].get<float>());
    };
    d.teethColor = c("teeth", def.teethColor); d.gumColor = c("gums", def.gumColor); d.plaqueColor = c("plaque", def.plaqueColor);
    d.plaque = j.is_object() ? j.value("plaque_amount", 0.0f) : 0.0f;
}

} // namespace fb
