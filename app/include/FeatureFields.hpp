#pragma once
// (tooth presets and the mouth colours' save format are at the end)
// the ONE table of editable facial-feature parameters, shared by the Feature Editor (manual sliders and viewport
// handles, mesh20/feature20 UI) and the typed command face.morph (apply19 / bridge). Names, ranges, labels and units live
// here only, so a GUI edit and an agent edit of the same field are the same state change.
#include "AnatomyController.hpp"
#include "FBBrowRenderer.hpp"
#include "StudioParams.hpp"

#include <map>
#include <string>
#include <vector>

namespace fb {

struct FeatureField {
    const char* name;    // command name ("nose.tipProjectionMm")
    const char* group;   // feature: head, forehead, brows, eyes, nose, cheeks, mouth, teeth, jaw, ears, identity
    float lo, hi;
    const char* label;   // inspector label
    const char* unit;    // "mm", "deg", "%", "" (normalised)
};

inline const std::vector<FeatureField>& featureFields() {
    static const std::vector<FeatureField> f = {
        {"headWidthMm", "head", -8, 8, "Head width", "mm"}, {"craniumHeightMm", "head", -8, 8, "Cranium height", "mm"},
        {"templeWidthMm", "head", -6, 6, "Temple width", "mm"},
        {"cheekboneProminenceMm", "cheeks", -5, 6, "Cheekbone prominence", "mm"}, {"cheekFullnessMm", "cheeks", -5, 6, "Cheek fullness", "mm"},
        {"jawWidthMm", "jaw", -8, 8, "Jaw width", "mm"}, {"jawlineDefinition", "jaw", -1, 1, "Jawline definition", ""},
        {"chinProjectionMm", "jaw", -6, 6, "Chin projection", "mm"}, {"chinHeightMm", "jaw", -5, 5, "Chin height", "mm"},
        {"chinWidthMm", "jaw", -6, 6, "Chin width", "mm"},
        {"earProtrusionDeg", "ears", -18, 20, "Ear protrusion", "deg"}, {"earSizePct", "ears", -25, 25, "Ear size", "%"},
        {"earVerticalMm", "ears", -8, 8, "Ear height", "mm"}, {"earTiltDeg", "ears", -15, 15, "Ear tilt", "deg"},
        {"earLobeSizePct", "ears", -30, 40, "Lobe size", "%"}, {"earHelixFlareMm", "ears", -4, 5, "Helix flare", "mm"},
        {"earCartilageRelief", "ears", 0, 1.5f, "Cartilage relief", ""},
        {"eyeSizePct", "eyes", -15, 15, "Eye size", "%"}, {"eyeDepthMm", "eyes", -3, 3, "Eye depth", "mm"},
        {"canthalTiltDeg", "eyes", -8, 8, "Canthal tilt", "deg"}, {"interpupillaryMm", "eyes", -3.5f, 3.5f, "Eye spacing", "mm"},
        {"upperLidFoldMm", "eyes", -2, 3, "Upper lid fold", "mm"}, {"tearTroughSmooth", "eyes", 0, 1, "Tear trough", ""},
        {"mouthWidthMm", "mouth", -6, 6, "Mouth width", "mm"}, {"upperLipVolume", "mouth", -1, 1.5f, "Upper lip volume", ""},
        {"lowerLipVolume", "mouth", -1, 1.5f, "Lower lip volume", ""}, {"cupidsBow", "mouth", -1, 1, "Cupid's bow", ""},
        {"lipCornerLiftMm", "mouth", -4, 4, "Corner lift", "mm"}, {"philtrumDepthMm", "mouth", -2, 2, "Philtrum depth", "mm"},
        {"teeth.sizePct", "teeth", -20, 20, "Tooth size", "%"}, {"teeth.lengthPct", "teeth", -25, 30, "Tooth length", "%"},
        {"teeth.archWidthMm", "teeth", -4, 4, "Arch width", "mm"}, {"teeth.upperProtrusionMm", "teeth", -3, 4, "Upper overjet", "mm"},
        {"teeth.lowerProtrusionMm", "teeth", -3, 4, "Lower underbite", "mm"},
        {"teeth.worn", "teeth", 0, 1, "Worn down", ""},
        {"teeth.lowerShiftMm", "teeth", -3, 3, "Lower shift", "mm"},
        {"teeth.gapMm", "teeth", 0, 3, "Front gap", "mm"},
        {"teeth.crowding", "teeth", 0, 1, "Crowding", ""},
        {"teeth.canineMm", "teeth", -1, 2, "Canine length", "mm"},
        {"teeth.gumLineMm", "teeth", -1.5f, 2, "Gum line", "mm"},
        {"teeth.spacingMm", "teeth", 0, 1.5f, "Spacing", "mm"},
        {"teeth.frontPairMm", "teeth", -0.8f, 1.6f, "Front pair", "mm"},
        {"teeth.roundness", "teeth", -1, 1, "Roundness", ""},
        {"teeth.overbiteMm", "teeth", -2, 3, "Overbite", "mm"},
        {"teeth.upperShiftMm", "teeth", -3, 3, "Upper shift", "mm"},
        {"teeth.upperDropMm", "teeth", -3, 5, "Upper teeth shown", "mm"},
        {"genderBlend", "identity", -1, 1, "Gender", ""}, {"ageFactor", "identity", -0.5f, 1, "Age", ""},
        {"weightFactor", "identity", -1, 1, "Facial weight", ""},
        {"nose.bridgeHeightMm", "nose", -6, 6, "Bridge height", "mm"}, {"nose.bridgeWidthMm", "nose", -5, 5, "Bridge width", "mm"},
        {"nose.dorsumCurvatureMm", "nose", -4, 4, "Dorsum hump", "mm"}, {"nose.tipProjectionMm", "nose", -6, 6, "Tip projection", "mm"},
        {"nose.tipRotationDeg", "nose", -14, 14, "Tip rotation", "deg"}, {"nose.tipWidthMm", "nose", -4, 4, "Tip width", "mm"},
        {"nose.alarWidthMm", "nose", -5, 5, "Alar (wing) width", "mm"}, {"nose.alarFlareMm", "nose", -3, 3, "Alar flare", "mm"},
        {"nose.nostrilWidthMm", "nose", -3.5f, 3.5f, "Nostril width", "mm"}, {"nose.nostrilOrientationDeg", "nose", -10, 10, "Nostril orientation", "deg"},
        {"nose.columellaProjectionMm", "nose", -3, 3, "Columella", "mm"}};
    return f;
}

inline const FeatureField* featureField(const std::string& name) {
    for (const auto& x : featureFields()) if (name == x.name) return &x;
    return nullptr;
}

inline float* featurePtr(HeadSculptParams& s, NoseParams& n, const std::string& k) {
    static const std::map<std::string, float HeadSculptParams::*> S = {
        {"headWidthMm", &HeadSculptParams::headWidthMm}, {"craniumHeightMm", &HeadSculptParams::craniumHeightMm},
        {"templeWidthMm", &HeadSculptParams::templeWidthMm}, {"cheekboneProminenceMm", &HeadSculptParams::cheekboneProminenceMm},
        {"cheekFullnessMm", &HeadSculptParams::cheekFullnessMm}, {"jawWidthMm", &HeadSculptParams::jawWidthMm},
        {"jawlineDefinition", &HeadSculptParams::jawlineDefinition}, {"chinProjectionMm", &HeadSculptParams::chinProjectionMm},
        {"chinHeightMm", &HeadSculptParams::chinHeightMm}, {"chinWidthMm", &HeadSculptParams::chinWidthMm},
        {"earProtrusionDeg", &HeadSculptParams::earProtrusionDeg}, {"earSizePct", &HeadSculptParams::earSizePct},
        {"earVerticalMm", &HeadSculptParams::earVerticalMm}, {"earTiltDeg", &HeadSculptParams::earTiltDeg},
        {"earLobeSizePct", &HeadSculptParams::earLobeSizePct}, {"earHelixFlareMm", &HeadSculptParams::earHelixFlareMm},
        {"earCartilageRelief", &HeadSculptParams::earCartilageRelief}, {"eyeSizePct", &HeadSculptParams::eyeSizePct},
        {"eyeDepthMm", &HeadSculptParams::eyeDepthMm}, {"canthalTiltDeg", &HeadSculptParams::canthalTiltDeg},
        {"interpupillaryMm", &HeadSculptParams::interpupillaryMm}, {"upperLidFoldMm", &HeadSculptParams::upperLidFoldMm},
        {"tearTroughSmooth", &HeadSculptParams::tearTroughSmooth}, {"mouthWidthMm", &HeadSculptParams::mouthWidthMm},
        {"upperLipVolume", &HeadSculptParams::upperLipVolume}, {"lowerLipVolume", &HeadSculptParams::lowerLipVolume},
        {"cupidsBow", &HeadSculptParams::cupidsBow}, {"lipCornerLiftMm", &HeadSculptParams::lipCornerLiftMm},
        {"philtrumDepthMm", &HeadSculptParams::philtrumDepthMm}, {"genderBlend", &HeadSculptParams::genderBlend},
        {"ageFactor", &HeadSculptParams::ageFactor}, {"weightFactor", &HeadSculptParams::weightFactor},
        {"teeth.sizePct", &HeadSculptParams::teethSizePct}, {"teeth.lengthPct", &HeadSculptParams::teethLengthPct},
        {"teeth.archWidthMm", &HeadSculptParams::teethArchWidthMm}, {"teeth.upperProtrusionMm", &HeadSculptParams::teethUpperProtrusionMm},
        {"teeth.lowerProtrusionMm", &HeadSculptParams::teethLowerProtrusionMm},
        {"teeth.worn", &HeadSculptParams::teethWorn},
        {"teeth.lowerShiftMm", &HeadSculptParams::teethLowerShiftMm},
        {"teeth.gapMm", &HeadSculptParams::teethGapMm},
        {"teeth.crowding", &HeadSculptParams::teethCrowding},
        {"teeth.canineMm", &HeadSculptParams::teethCanineMm},
        {"teeth.gumLineMm", &HeadSculptParams::teethGumLineMm},
        {"teeth.spacingMm", &HeadSculptParams::teethSpacingMm},
        {"teeth.frontPairMm", &HeadSculptParams::teethFrontPairMm},
        {"teeth.roundness", &HeadSculptParams::teethRoundness},
        {"teeth.overbiteMm", &HeadSculptParams::teethOverbiteMm},
        {"teeth.upperShiftMm", &HeadSculptParams::teethUpperShiftMm},
        {"teeth.upperDropMm", &HeadSculptParams::teethUpperDropMm}};
    static const std::map<std::string, float NoseParams::*> N = {
        {"nose.bridgeHeightMm", &NoseParams::bridgeHeightMm}, {"nose.bridgeWidthMm", &NoseParams::bridgeWidthMm},
        {"nose.dorsumCurvatureMm", &NoseParams::dorsumCurvatureMm}, {"nose.tipProjectionMm", &NoseParams::tipProjectionMm},
        {"nose.tipRotationDeg", &NoseParams::tipRotationDeg}, {"nose.tipWidthMm", &NoseParams::tipWidthMm},
        {"nose.alarWidthMm", &NoseParams::alarWidthMm}, {"nose.alarFlareMm", &NoseParams::alarFlareMm},
        {"nose.nostrilWidthMm", &NoseParams::nostrilWidthMm}, {"nose.nostrilOrientationDeg", &NoseParams::nostrilOrientationDeg},
        {"nose.columellaProjectionMm", &NoseParams::columellaProjectionMm}};
    if (auto it = S.find(k); it != S.end()) return &(s.*(it->second));
    if (auto it = N.find(k); it != N.end()) return &(n.*(it->second));
    return nullptr;
}

// eyebrow groom + shape (FBBrowParams), same pattern
struct BrowField { const char* name; float lo, hi; const char* label; const char* unit; float FBBrowParams::*ptr; };
inline const std::vector<BrowField>& browFields() {
    static const std::vector<BrowField> f = {
        {"brow.verticalOffsetMm", -4, 4, "Brow height", "mm", &FBBrowParams::verticalOffsetMm},
        {"brow.archHeight", 0.2f, 2.0f, "Arch height", "", &FBBrowParams::archHeight},
        {"brow.archPeakPos", 0.45f, 0.82f, "Arch peak position", "", &FBBrowParams::archPeakPos},
        {"brow.innerSlant", 0.2f, 1.0f, "Inner slant", "", &FBBrowParams::innerSlant},
        {"brow.tailLength", 0.55f, 1.35f, "Tail length", "", &FBBrowParams::tailLength},
        {"brow.thickness", 0.4f, 1.8f, "Thickness", "", &FBBrowParams::thickness},
        {"brow.density", 0.25f, 2.0f, "Density", "", &FBBrowParams::density},
        {"brow.hairLengthMm", 3.0f, 11.0f, "Hair length", "mm", &FBBrowParams::hairLengthMm},
        {"brow.widthScale", 0.4f, 2.2f, "Hair thickness", "", &FBBrowParams::widthScale},
        {"brow.taper", 0.2f, 1.0f, "Taper", "", &FBBrowParams::taper},
        {"brow.clumping", 0.0f, 1.0f, "Clumping", "", &FBBrowParams::clumping},
        {"brow.messiness", 0.0f, 1.0f, "Messiness", "", &FBBrowParams::messiness},
        {"brow.photoShape", 0.0f, 1.0f, "Photo shape", "", &FBBrowParams::photoShape},
        {"brow.curve", 0.0f, 1.0f, "Hair curve", "", &FBBrowParams::curve},
        {"brow.lift", 0.0f, 1.0f, "Hair lift", "", &FBBrowParams::lift},
        {"brow.strays", 0.0f, 1.0f, "Stray hairs", "", &FBBrowParams::strays},
        {"brow.eumelanin", 0.5f, 12.0f, "Eumelanin (dark)", "", &FBBrowParams::eumelanin},
        {"brow.pheomelanin", 0.0f, 6.0f, "Pheomelanin (red)", "", &FBBrowParams::pheomelanin}};
    return f;
}

struct SkinField {
    const char* name;
    float lo, hi;
    const char* label;
    float SkinGradingParams::*ptr;
};
// how the skin looks: the sliders of the Skin tab and the command skin.look
inline const std::vector<SkinField>& skinFields() {
    using S = SkinGradingParams;
    static const std::vector<SkinField> f = {
        {"photo_marks", 0.0f, 2.0f, "Moles and marks from the photo", &S::photoMarks}, {"photo_skin", 0.0f, 1.0f, "1: the photograph as skin", &S::photoSkin},
        {"melanin", -0.5f, 0.5f, "Melanin tone shift", &S::melaninShift}, {"warmth", -0.5f, 0.5f, "Hemoglobin warmth", &S::hemoglobinWarmth},
        {"undertone", -0.5f, 0.5f, "Undertone, olive to gold", &S::undertoneShift}, {"brightness", 0.7f, 1.4f, "Brightness", &S::brightness},
        {"contrast", 0.7f, 1.4f, "Contrast", &S::contrast}, {"shadow_lift", 0.0f, 1.0f, "Shadow lift", &S::shadowLift},
        {"pores", 0.0f, 1.5f, "Pore relief", &S::poreStrength}, {"pore_scale", 6.0f, 28.0f, "Pore pattern repeats", &S::poreScale},
        {"roughness", 0.6f, 1.5f, "Surface roughness", &S::roughnessScale}, {"specular", 0.2f, 1.6f, "Specular balance", &S::specScale},
        {"oiliness", 0.0f, 1.0f, "T-zone oil", &S::oiliness}, {"scatter", 0.0f, 2.0f, "Subsurface scatter", &S::sssStrength},
        {"under_eye", 0.0f, 1.0f, "Under-eye concealer", &S::underEyeConcealer}, {"blush", 0.0f, 1.0f, "Cheek blush", &S::blushStrength},
        {"nose_redness", -0.5f, 1.0f, "Nose redness", &S::noseRedness}, {"ear_tone", 0.0f, 1.0f, "Ear tone match", &S::earToneMatch},
        {"ear_translucency", 0.0f, 2.0f, "Ear translucency", &S::earTranslucency},
        {"vellus_sheen", 0.0f, 1.5f, "Vellus peach-fuzz sheen", &S::vellusSheen},
        {"strain_wrinkles", 0.0f, 2.0f, "Elasticity wrinkle coupling", &S::strainWrinkleGain},
        {"micro_breakup", 0.0f, 1.5f, "Micro-roughness breakup", &S::microRoughnessBreakup},
        {"thin_translucency", 0.0f, 2.0f, "Thin-tissue translucency", &S::subsurfaceTranslucency}};
    return f;
}

// Starting points for the teeth. They set the shape of the teeth, never the bite or the size of the arch.
struct ToothPreset { const char* id; const char* label; const char* help; float frontPair, roundness, spacing, gap, canine, crowding, worn, length; };
inline const std::vector<ToothPreset>& toothPresets() {
    static const std::vector<ToothPreset> p = {
        {"natural", "Natural", "Even teeth", 0, 0, 0, 0, 0, 0, 0, 0},
        {"front_pair", "Front pair", "The two front teeth are longer", 1.0f, 0.35f, 0, 0, -0.2f, 0.1f, 0, 0},
        {"spaced", "Spaced", "Small gaps between the teeth", 0, 0.2f, 0.7f, 0.8f, 0, 0.05f, 0, 0},
        {"pointed", "Pointed", "Long canines", 0, -0.2f, 0, 0, 1.4f, 0.1f, 0, 0},
        {"uneven", "Uneven", "Turned and crossed teeth", 0.2f, 0.1f, 0, 0, 0.3f, 0.75f, 0.1f, 0},
        {"rounded", "Rounded", "Soft corners", 0.2f, 0.9f, 0.1f, 0, -0.3f, 0, 0, -4},
        {"worn", "Worn", "Short, ground flat", -0.2f, -0.3f, 0.1f, 0, -0.5f, 0.2f, 0.75f, -6}};
    return p;
}
inline void applyToothPreset(const ToothPreset& t, HeadSculptParams& s) {
    s.teethFrontPairMm = t.frontPair; s.teethRoundness = t.roundness; s.teethSpacingMm = t.spacing; s.teethGapMm = t.gap;
    s.teethCanineMm = t.canine; s.teethCrowding = t.crowding; s.teethWorn = t.worn; s.teethLengthPct = t.length;
}

}  // namespace fb
