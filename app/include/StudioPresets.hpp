#pragma once

#include "AnatomyController.hpp"
#include "StudioParams.hpp"

#include <glm/glm.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace fb {

// ============================================================================
// 1. ActorMIXER Archetypes (12 realistic parametric human sculptures + packs)
// ============================================================================
struct MixerArchetypeDef {
    const char* id;
    const char* name;
    const char* thumb;
    float genderBlend;   // -1 = male .. +1 = female
    float ageFactor;     // -0.5 .. +1.0
    float weightFactor;  // -1 .. +1
    float pc[12];
    float noseBridgeMm;
    float noseAlarMm;
    float noseProjMm;
    float lipVol;
    float jawWidthMm;
    float cheekPromMm;
    float eyeSizePct;
    float lidFoldMm;
    float earSizePct;
    float skinMelanin;
    float skinWarmth;
    float skinUndertone;
};

inline constexpr std::array<MixerArchetypeDef, 12> kMixerArchetypes{{
    {"arch_0", "Neutral Base", "mixer/arch_0.png",
     0.00f, 0.00f, 0.00f,
     {0,0,0,0,0,0,0,0,0,0,0,0},
     0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.00f, 0.02f, 0.00f},

    {"arch_1", "Feminine Soft", "mixer/arch_1.png",
     0.92f, -0.15f, -0.15f,
     {-0.45f, 0.10f, -0.20f, 0.42f, -0.28f, -0.35f, -0.25f, 0.30f, 0.0f, 0.15f, -0.20f, -0.15f},
     -0.5f, -0.8f, 0.2f, 0.25f, -2.0f, 2.5f, 4.0f, -0.3f, -4.0f, -0.04f, 0.06f, 0.00f},

    {"arch_2", "Masculine Strong", "mixer/arch_2.png",
     -0.95f, 0.12f, 0.15f,
     {0.65f, 0.20f, 0.30f, -0.15f, 0.20f, 0.88f, 0.72f, -0.10f, 0.25f, 0.20f, 0.30f, 0.55f},
     1.2f, 1.0f, 1.2f, -0.15f, 3.8f, 1.5f, -2.5f, -0.4f, 4.0f, 0.04f, 0.02f, 0.02f},

    {"arch_3", "East Asian", "mixer/arch_3.png",
     0.25f, -0.12f, -0.05f,
     {0.35f, -0.20f, 0.10f, 0.80f, -0.65f, 0.10f, -0.45f, 0.45f, 0.15f, -0.45f, 0.20f, -0.10f},
     -1.8f, 0.8f, -1.2f, 0.15f, 0.5f, 3.5f, 1.0f, 1.15f, 0.0f, -0.02f, 0.02f, 0.14f},

    {"arch_4", "South Asian", "mixer/arch_4.png",
     0.05f, 0.00f, 0.05f,
     {0.15f, 0.25f, 0.20f, 0.20f, 0.45f, 0.15f, 0.20f, 0.35f, -0.10f, 0.35f, 0.0f, 0.15f},
     0.8f, 1.2f, 1.4f, 0.30f, 0.5f, 1.2f, 3.0f, -0.2f, 0.0f, 0.22f, 0.06f, 0.08f},

    {"arch_5", "African Heritage", "mixer/arch_5.png",
     0.00f, 0.00f, 0.10f,
     {0.40f, 0.35f, 0.25f, 0.58f, -0.35f, 0.35f, 0.20f, 0.20f, 0.10f, -0.55f, 0.25f, 0.40f},
     -1.4f, 3.2f, 0.5f, 0.78f, 1.2f, 2.2f, 2.0f, 0.0f, 2.0f, 0.38f, 0.04f, -0.02f},

    {"arch_6", "Nordic Lean", "mixer/arch_6.png",
     0.30f, -0.05f, -0.22f,
     {-0.40f, 0.15f, -0.35f, 0.10f, 0.58f, -0.15f, 0.25f, -0.20f, 0.25f, 0.55f, -0.25f, 0.35f},
     1.6f, -1.2f, 1.5f, -0.10f, -0.8f, 1.0f, 1.5f, -0.3f, -2.0f, -0.20f, 0.08f, -0.04f},

    {"arch_7", "Mediterranean", "mixer/arch_7.png",
     -0.25f, 0.06f, 0.05f,
     {0.35f, 0.25f, 0.15f, 0.15f, 0.62f, 0.38f, 0.40f, 0.10f, 0.05f, 0.55f, 0.10f, 0.25f},
     1.5f, 0.4f, 1.8f, 0.20f, 1.8f, 1.6f, 0.5f, -0.2f, 2.0f, 0.08f, 0.04f, 0.15f},

    {"arch_8", "Mature Male", "mixer/arch_8.png",
     -0.88f, 0.82f, 0.22f,
     {0.45f, 0.50f, 0.75f, 0.25f, 0.55f, 0.65f, 0.85f, -0.45f, 0.30f, 0.45f, 0.50f, 0.65f},
     1.4f, 1.4f, 1.6f, -0.30f, 2.5f, -1.0f, -3.5f, 1.4f, 8.0f, 0.06f, 0.05f, 0.02f},

    {"arch_9", "Youthful Female", "mixer/arch_9.png",
     0.88f, -0.42f, -0.08f,
     {-0.35f, -0.30f, -0.60f, 0.55f, -0.45f, -0.55f, -0.50f, 0.45f, -0.20f, -0.15f, -0.30f, -0.35f},
     -0.8f, -1.0f, -0.3f, 0.42f, -3.0f, 3.0f, 6.0f, -0.4f, -6.0f, -0.06f, 0.08f, -0.01f},

    {"arch_10", "Chiseled Jaw Male", "mixer/arch_10.png",
     -0.98f, 0.08f, -0.30f,
     {0.20f, 0.10f, 0.40f, 0.65f, 0.45f, 1.25f, 0.90f, 0.30f, 0.20f, 0.40f, 0.15f, 0.85f},
     1.6f, 0.2f, 1.8f, -0.05f, 5.2f, 4.5f, -1.5f, -0.5f, 0.0f, 0.02f, 0.03f, 0.03f},

    {"arch_11", "Soft Oval Female", "mixer/arch_11.png",
     0.85f, -0.08f, 0.28f,
     {0.15f, -0.10f, -0.35f, 0.60f, -0.20f, -0.25f, -0.40f, 0.50f, -0.15f, 0.0f, 0.10f, -0.20f},
     -0.3f, 0.3f, 0.0f, 0.48f, -1.2f, 3.8f, 3.0f, -0.1f, -3.0f, 0.02f, 0.05f, 0.04f},
}};

inline constexpr std::array<std::array<int, 6>, 3> kMixerWheelPacks{{
    {2, 1, 3, 5, 4, 6},    // Universal
    {2, 8, 10, 5, 4, 7},   // Male
    {1, 9, 11, 3, 6, 4},   // Female
}};

inline void computeMixerWeights(float mx, float my, float outW[6]) {
    constexpr float kPi = 3.14159265359f;
    float sum = 0.0f;
    for (int i = 0; i < 6; ++i) {
        float ang = float(i) * (kPi / 3.0f) - kPi * 0.5f;
        float px = std::cos(ang);
        float py = std::sin(ang);
        float d2 = (mx - px) * (mx - px) + (my - py) * (my - py);
        outW[i] = std::exp(-d2 / 0.42f);
        sum += outW[i];
    }
    if (sum > 1e-6f) {
        for (int i = 0; i < 6; ++i) outW[i] /= sum;
    } else {
        for (int i = 0; i < 6; ++i) outW[i] = 1.0f / 6.0f;
    }
}

// featureMask: 0=Full Head, 1=Skull/Jaw, 2=Eyes, 3=Nose, 4=Mouth, 5=Ears, 6=Cheeks
inline void applyMixerBlend(
    const int slots[6], float mx, float my, int featureMask, bool blendSkin,
    ExpressionParams& expr, NoseParams& nose, SkinGradingParams* skin)
{
    float w[6]{};
    computeMixerWeights(mx, my, w);

    auto accum = [&](auto fn) {
        float acc = 0.0f;
        for (int i = 0; i < 6; ++i) {
            int idx = std::clamp(slots[i], 0, int(kMixerArchetypes.size()) - 1);
            acc += w[i] * fn(kMixerArchetypes[size_t(idx)]);
        }
        return acc;
    };

    auto& sc = expr.sculpt;
    sc.useParametricBase = true;
    float rMix = std::clamp(std::hypot(mx, my), 0.0f, 1.0f);

    if (featureMask == 0) {
        sc.genderBlend = accum([](const MixerArchetypeDef& a) { return a.genderBlend; }) * rMix;
        sc.ageFactor = accum([](const MixerArchetypeDef& a) { return a.ageFactor; }) * rMix;
        sc.weightFactor = accum([](const MixerArchetypeDef& a) { return a.weightFactor; }) * rMix;
        for (int k = 0; k < 12; ++k) {
            sc.shapePC[k] = accum([k](const MixerArchetypeDef& a) { return a.pc[k]; }) * rMix;
        }
    }
    if (featureMask == 0 || featureMask == 1) { // Skull & Jaw
        sc.shapePC[0] = accum([](const MixerArchetypeDef& a) { return a.pc[0]; }) * rMix;
        sc.shapePC[1] = accum([](const MixerArchetypeDef& a) { return a.pc[1]; }) * rMix;
        sc.shapePC[5] = accum([](const MixerArchetypeDef& a) { return a.pc[5]; }) * rMix;
        sc.shapePC[11] = accum([](const MixerArchetypeDef& a) { return a.pc[11]; }) * rMix;
        sc.jawWidthMm = accum([](const MixerArchetypeDef& a) { return a.jawWidthMm; }) * rMix;
    }
    if (featureMask == 0 || featureMask == 2) { // Eyes
        sc.shapePC[6] = accum([](const MixerArchetypeDef& a) { return a.pc[6]; }) * rMix;
        sc.eyeSizePct = accum([](const MixerArchetypeDef& a) { return a.eyeSizePct; }) * rMix;
        sc.upperLidFoldMm = accum([](const MixerArchetypeDef& a) { return a.lidFoldMm; }) * rMix;
    }
    if (featureMask == 0 || featureMask == 3) { // Nose
        sc.shapePC[4] = accum([](const MixerArchetypeDef& a) { return a.pc[4]; }) * rMix;
        sc.shapePC[9] = accum([](const MixerArchetypeDef& a) { return a.pc[9]; }) * rMix;
        nose.bridgeHeightMm = accum([](const MixerArchetypeDef& a) { return a.noseBridgeMm; }) * rMix;
        nose.alarWidthMm = accum([](const MixerArchetypeDef& a) { return a.noseAlarMm; }) * rMix;
        nose.tipProjectionMm = accum([](const MixerArchetypeDef& a) { return a.noseProjMm; }) * rMix;
    }
    if (featureMask == 0 || featureMask == 4) { // Mouth
        float lv = accum([](const MixerArchetypeDef& a) { return a.lipVol; }) * rMix;
        sc.upperLipVolume = lv;
        sc.lowerLipVolume = lv;
    }
    if (featureMask == 0 || featureMask == 5) { // Ears
        sc.earSizePct = accum([](const MixerArchetypeDef& a) { return a.earSizePct; }) * rMix;
    }
    if (featureMask == 0 || featureMask == 6) { // Cheeks
        sc.shapePC[3] = accum([](const MixerArchetypeDef& a) { return a.pc[3]; }) * rMix;
        sc.shapePC[7] = accum([](const MixerArchetypeDef& a) { return a.pc[7]; }) * rMix;
        sc.cheekboneProminenceMm = accum([](const MixerArchetypeDef& a) { return a.cheekPromMm; }) * rMix;
    }
    if (blendSkin && skin) {
        skin->melaninShift = accum([](const MixerArchetypeDef& a) { return a.skinMelanin; }) * rMix;
        skin->hemoglobinWarmth = 0.02f + (accum([](const MixerArchetypeDef& a) { return a.skinWarmth; }) - 0.02f) * rMix;
        skin->undertoneShift = accum([](const MixerArchetypeDef& a) { return a.skinUndertone; }) * rMix;
    }
}

// ============================================================================
// 2. Categorized Expression Library (6 Categories x 6 Variations = 36)
// ============================================================================
struct ExprStyleDef {
    const char* id;
    int category;     // 0..5
    const char* label;
    const char* thumb;
    float smileW;
    float openSmileW;
    float lipPurseW;
    float jawDeg;
    float browRaise;
    float browAsym;
    float squint;
    float blinkL;
    float blinkR;
    float jawShiftX;
    float gazeYaw;
    float gazePitch;
    // Key FACS indices: 0=JawDrop,1=Wide,2=SmileL,3=SmileR,4=Frown,5=Pucker,6=Funnel,
    // 7=UpLipUp,8=LowLipDn,9=Stretch,10=BrowInUp,11=BrowOutUp,12=BrowDn,13=EyeWide,
    // 14=Squint,15=NoseWrinkle,16=CheekPuff,17=Press,18=ChinRaise,19=Sneer
    float f[20];
};

inline constexpr std::array<const char*, 6> kExprStyleCategories{{
    "01-Happy",
    "02-Sad",
    "03-Angry",
    "04-Surprised",
    "05-Fear & Disgust",
    "06-Brows & Eyes",
}};

inline constexpr std::array<ExprStyleDef, 36> kExprStyleLibrary{{
    // 01-Happy (0..5)
    {"happy_soft", 0, "Soft Smile", "expr_lib/happy_soft.png",
     0.55f, 0.0f, 0.0f, 0.5f, 0.08f, 0.0f, 0.12f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
     {0,0, 0.45f, 0.45f, 0,0,0,0,0,0, 0,0,0,0, 0.15f,0,0,0,0,0}},
    {"happy_warm", 0, "Warm Smile", "expr_lib/happy_warm.png",
     0.88f, 0.15f, 0.0f, 1.5f, 0.15f, 0.0f, 0.25f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
     {0,0, 0.72f, 0.72f, 0,0,0,0,0,0, 0,0.1f,0,0, 0.30f,0,0,0,0,0}},
    {"happy_grin", 0, "Broad Grin", "expr_lib/happy_grin.png",
     0.40f, 0.90f, 0.0f, 5.5f, 0.18f, 0.0f, 0.30f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
     {0, 0.35f, 0.85f, 0.85f, 0,0,0, 0.25f, 0, 0.30f, 0,0,0,0, 0.35f,0,0,0,0,0}},
    {"happy_smirk", 0, "Cheeky Smirk", "expr_lib/happy_smirk.png",
     0.25f, 0.0f, 0.0f, 0.4f, 0.12f, 0.45f, 0.15f, 0.0f, 0.0f, 0.12f, 4.0f, 0.0f,
     {0,0, 0.85f, 0.12f, 0,0,0,0,0,0, 0, 0.25f,0,0, 0.18f,0,0, 0.25f,0,0}},
    {"happy_laugh", 0, "Open Laugh", "expr_lib/happy_laugh.png",
     0.15f, 1.00f, 0.0f, 12.5f, 0.35f, 0.0f, 0.55f, 0.08f, 0.08f, 0.0f, 0.0f, 0.0f,
     {0.25f, 0.45f, 0.95f, 0.95f, 0,0,0, 0.30f, 0.25f, 0.25f, 0,0.2f,0,0, 0.55f,0,0,0,0,0}},
    {"happy_joyful", 0, "Joyful Gleam", "expr_lib/happy_joyful.png",
     0.70f, 0.45f, 0.0f, 4.0f, 0.30f, -0.1f, 0.40f, 0.0f, 0.0f, 0.0f, -2.0f, 2.0f,
     {0, 0.25f, 0.80f, 0.80f, 0,0,0, 0.20f, 0,0, 0.15f, 0.25f, 0,0, 0.42f,0,0,0,0,0}},

    // 02-Sad (6..11)
    {"sad_wistful", 1, "Wistful", "expr_lib/sad_wistful.png",
     0.0f, 0.0f, 0.0f, 0.5f, 0.18f, 0.0f, 0.08f, 0.14f, 0.14f, 0.0f, -4.0f, -4.0f,
     {0,0,0,0, 0.45f, 0,0,0,0,0, 0.55f, 0, 0.15f, 0,0,0,0, 0.20f, 0.25f, 0}},
    {"sad_melancholy", 1, "Melancholy", "expr_lib/sad_melancholy.png",
     0.0f, 0.0f, 0.0f, 1.0f, 0.25f, 0.0f, 0.15f, 0.24f, 0.24f, 0.0f, 0.0f, -6.0f,
     {0,0,0,0, 0.78f, 0,0,0,0,0, 0.85f, 0, 0.25f, 0, 0.20f, 0,0, 0.10f, 0.45f, 0}},
    {"sad_pout", 1, "Pout", "expr_lib/sad_pout.png",
     0.0f, 0.0f, 0.30f, 0.8f, 0.15f, -0.1f, 0.10f, 0.15f, 0.15f, 0.0f, 0.0f, -2.0f,
     {0,0,0,0, 0.65f, 0.50f, 0,0,0,0, 0.65f, 0,0,0,0,0,0, 0.30f, 0.85f, 0}},
    {"sad_sorrow", 1, "Sorrow", "expr_lib/sad_sorrow.png",
     0.0f, 0.0f, 0.0f, 3.0f, 0.30f, 0.0f, 0.30f, 0.35f, 0.35f, 0.0f, 0.0f, -5.0f,
     {0,0,0,0, 0.95f, 0,0,0, 0.25f, 0.20f, 0.95f, 0, 0.35f, 0, 0.35f, 0,0,0, 0.55f, 0}},
    {"sad_grief", 1, "Deep Grief", "expr_lib/sad_grief.png",
     0.0f, 0.0f, 0.15f, 6.5f, 0.35f, 0.0f, 0.45f, 0.50f, 0.50f, 0.0f, 0.0f, -3.0f,
     {0.25f, 0,0,0, 1.05f, 0.25f, 0, 0.15f, 0.35f, 0.30f, 1.05f, 0, 0.45f, 0, 0.55f, 0.25f, 0,0, 0.40f, 0}},
    {"sad_dejected", 1, "Dejected", "expr_lib/sad_dejected.png",
     0.0f, 0.0f, 0.0f, 0.5f, 0.05f, 0.15f, 0.20f, 0.42f, 0.42f, 0.0f, 5.0f, -8.0f,
     {0,0,0,0, 0.70f, 0,0,0,0,0, 0.60f, 0, 0.30f, 0,0,0,0, 0.45f, 0.35f, 0}},

    // 03-Angry (12..17)
    {"angry_stern", 2, "Stern", "expr_lib/angry_stern.png",
     0.0f, 0.0f, 0.0f, 0.0f, -0.55f, 0.0f, 0.22f, 0.05f, 0.05f, 0.0f, 0.0f, 0.0f,
     {0,0,0,0, 0.20f, 0,0,0,0,0, 0,0, 0.65f, 0, 0.25f, 0.20f, 0, 0.50f, 0.25f, 0}},
    {"angry_glare", 2, "Intense Glare", "expr_lib/angry_glare.png",
     0.0f, 0.0f, 0.0f, 0.0f, -0.85f, 0.0f, 0.42f, 0.08f, 0.08f, 0.0f, 2.0f, 2.0f,
     {0,0,0,0, 0.35f, 0,0, 0.15f, 0,0, 0,0, 0.90f, 0, 0.45f, 0.45f, 0, 0.65f, 0.40f, 0.25f}},
    {"angry_frown", 2, "Deep Frown", "expr_lib/angry_frown.png",
     0.0f, 0.0f, 0.0f, 1.5f, -0.95f, 0.0f, 0.35f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
     {0,0,0,0, 0.70f, 0.20f, 0,0,0,0, 0,0, 1.00f, 0, 0.40f, 0.55f, 0, 0.55f, 0.60f, 0.35f}},
    {"angry_snarl", 2, "Snarl", "expr_lib/angry_snarl.png",
     0.0f, 0.0f, 0.0f, 4.5f, -0.85f, 0.25f, 0.48f, 0.0f, 0.0f, 0.15f, 0.0f, 0.0f,
     {0, 0.30f, 0,0, 0.25f, 0,0, 0.78f, 0.35f, 0.30f, 0,0, 0.95f, 0, 0.50f, 0.85f, 0,0,0, 0.88f}},
    {"angry_furious", 2, "Furious Shout", "expr_lib/angry_furious.png",
     0.0f, 0.0f, 0.0f, 13.5f, -1.00f, 0.0f, 0.30f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
     {0.25f, 0.45f, 0,0,0, 0, 0.45f, 0.70f, 0.75f, 0.50f, 0,0, 1.05f, 0.20f, 0.35f, 0.75f, 0,0,0, 0.65f}},
    {"angry_disdain", 2, "Cold Disdain", "expr_lib/angry_disdain.png",
     0.0f, 0.0f, 0.0f, 0.0f, -0.40f, -0.45f, 0.32f, 0.22f, 0.10f, 0.0f, -6.0f, -2.0f,
     {0,0,0,0, 0.40f, 0,0, 0.20f, 0,0, 0,0, 0.55f, 0, 0.35f, 0.40f, 0, 0.45f, 0.30f, 0.55f}},

    // 04-Surprised (18..23)
    {"surp_curious", 3, "Curious Lift", "expr_lib/surp_curious.png",
     0.0f, 0.0f, 0.0f, 3.0f, 0.55f, 0.15f, 0.0f, 0.0f, 0.0f, 0.0f, 5.0f, 2.0f,
     {0,0,0,0,0, 0.25f, 0.20f, 0,0,0, 0.55f, 0.50f, 0, 0.45f, 0,0,0,0,0,0}},
    {"surp_alert", 3, "Alert Wide", "expr_lib/surp_alert.png",
     0.0f, 0.0f, 0.0f, 5.0f, 0.78f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
     {0,0,0,0,0, 0, 0.35f, 0.15f, 0.15f, 0, 0.75f, 0.70f, 0, 0.75f, 0,0,0,0,0,0}},
    {"surp_amazed", 3, "Amazed", "expr_lib/surp_amazed.png",
     0.20f, 0.0f, 0.0f, 8.5f, 0.85f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 2.0f,
     {0, 0.20f, 0.25f, 0.25f, 0,0, 0.40f, 0.20f, 0.25f, 0, 0.85f, 0.75f, 0, 0.82f, 0,0,0,0,0,0}},
    {"surp_gasp", 3, "Gasp Oh", "expr_lib/surp_gasp.png",
     0.0f, 0.0f, 0.45f, 11.5f, 0.88f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
     {0,0,0,0,0, 0.35f, 0.78f, 0,0,0, 0.90f, 0.80f, 0, 0.88f, 0,0,0,0,0,0}},
    {"surp_shocked", 3, "Shocked", "expr_lib/surp_shocked.png",
     0.0f, 0.0f, 0.0f, 15.0f, 0.95f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
     {0,0,0,0,0, 0, 0.45f, 0.25f, 0.40f, 0.25f, 1.00f, 0.90f, 0, 0.95f, 0,0,0,0,0,0}},
    {"surp_awe", 3, "Quiet Awe", "expr_lib/surp_awe.png",
     0.0f, 0.0f, 0.35f, 6.5f, 0.65f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, -4.0f, 5.0f,
     {0,0,0,0,0, 0.30f, 0.55f, 0,0,0, 0.65f, 0.55f, 0, 0.60f, 0,0,0,0,0,0}},

    // 05-Fear & Disgust (24..29)
    {"fear_uneasy", 4, "Uneasy", "expr_lib/fear_uneasy.png",
     0.0f, 0.0f, 0.0f, 2.0f, 0.45f, 0.15f, 0.10f, 0.05f, 0.05f, 0.10f, -5.0f, 0.0f,
     {0, 0.25f, 0,0, 0.25f, 0,0,0,0, 0.45f, 0.55f, 0.15f, 0.20f, 0.45f, 0,0,0,0,0,0}},
    {"fear_worried", 4, "Worried Tense", "expr_lib/fear_worried.png",
     0.0f, 0.0f, 0.0f, 5.5f, 0.65f, 0.0f, 0.15f, 0.0f, 0.0f, 0.0f, 4.0f, 0.0f,
     {0, 0.35f, 0,0, 0.40f, 0,0,0, 0.25f, 0.65f, 0.85f, 0.25f, 0.30f, 0.65f, 0,0,0,0,0,0}},
    {"fear_terror", 4, "Terrified", "expr_lib/fear_terror.png",
     0.0f, 0.0f, 0.0f, 12.0f, 0.80f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
     {0, 0.55f, 0,0, 0.30f, 0,0, 0.25f, 0.45f, 0.90f, 0.95f, 0.55f, 0, 0.95f, 0,0,0,0,0,0}},
    {"disg_distaste", 4, "Distaste", "expr_lib/disg_distaste.png",
     0.0f, 0.0f, 0.0f, 1.0f, -0.35f, 0.20f, 0.35f, 0.15f, 0.15f, 0.0f, 0.0f, -2.0f,
     {0,0,0,0, 0.35f, 0,0, 0.45f, 0,0, 0,0, 0.45f, 0, 0.40f, 0.65f, 0,0, 0.25f, 0.45f}},
    {"disg_scrunch", 4, "Nose Scrunch", "expr_lib/disg_scrunch.png",
     0.0f, 0.0f, 0.0f, 2.0f, -0.55f, 0.0f, 0.65f, 0.22f, 0.22f, 0.0f, 0.0f, 0.0f,
     {0,0,0,0, 0.45f, 0,0, 0.75f, 0,0, 0,0, 0.60f, 0, 0.65f, 1.05f, 0,0, 0.35f, 0.70f}},
    {"disg_revulsion", 4, "Revulsion", "expr_lib/disg_revulsion.png",
     0.0f, 0.0f, 0.0f, 5.5f, -0.60f, -0.15f, 0.60f, 0.25f, 0.25f, 0.0f, 0.0f, 0.0f,
     {0, 0.25f, 0,0, 0.60f, 0,0, 0.85f, 0.25f, 0, 0,0, 0.70f, 0, 0.60f, 1.00f, 0,0,0, 0.85f}},

    // 06-Brows & Eyes (30..35)
    {"be_skeptical", 5, "Skeptical", "expr_lib/be_skeptical.png",
     0.0f, 0.0f, 0.0f, 0.0f, 0.25f, 0.90f, 0.0f, 0.0f, 0.32f, 0.0f, -4.0f, 0.0f,
     {0,0,0,0,0, 0,0,0,0,0, 0, 0.55f, 0.35f, 0,0,0,0, 0.20f, 0, 0.35f}},
    {"be_wink_l", 5, "Wink Left", "expr_lib/be_wink_l.png",
     0.38f, 0.0f, 0.0f, 0.5f, 0.05f, -0.30f, 0.25f, 0.98f, 0.0f, 0.0f, 0.0f, 0.0f,
     {0,0, 0.60f, 0.20f, 0,0,0,0,0,0, 0,0,0,0, 0.25f, 0,0,0,0,0}},
    {"be_wink_r", 5, "Wink Right", "expr_lib/be_wink_r.png",
     0.38f, 0.0f, 0.0f, 0.5f, 0.05f, 0.30f, 0.25f, 0.0f, 0.98f, 0.0f, 0.0f, 0.0f,
     {0,0, 0.20f, 0.60f, 0,0,0,0,0,0, 0,0,0,0, 0.25f, 0,0,0,0,0}},
    {"be_squint", 5, "Eye Squint", "expr_lib/be_squint.png",
     0.0f, 0.0f, 0.0f, 0.0f, -0.22f, 0.0f, 0.88f, 0.25f, 0.25f, 0.0f, 0.0f, 0.0f,
     {0,0,0,0,0,0,0,0,0,0, 0,0, 0.25f, 0, 0.85f, 0.20f, 0,0,0,0}},
    {"be_wide", 5, "Wide Stare", "expr_lib/be_wide.png",
     0.0f, 0.0f, 0.0f, 0.0f, 0.65f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
     {0,0,0,0,0,0,0,0,0,0, 0.45f, 0.50f, 0, 0.90f, 0,0,0,0,0,0}},
    {"be_thinking", 5, "Thinking", "expr_lib/be_thinking.png",
     0.0f, 0.0f, 0.20f, 0.0f, -0.18f, -0.55f, 0.15f, 0.10f, 0.10f, 0.35f, 14.0f, 6.0f,
     {0,0,0,0,0, 0.25f, 0,0,0,0, 0.20f, 0, 0.25f, 0,0,0,0, 0.48f, 0.30f, 0}},
}};

inline void applyExprStyle(int idx, ExpressionParams& ex) {
    if (idx < 0 || idx >= int(kExprStyleLibrary.size())) return;
    const auto& d = kExprStyleLibrary[size_t(idx)];
    ex.preset = ExpressionPreset::Custom;
    ex.photoFlameWeight = 0.0f;
    ex.smileWeight = d.smileW;
    ex.openSmileWeight = d.openSmileW;
    ex.lipPurseWeight = d.lipPurseW;
    ex.speechWeight = 0.0f;
    ex.jawAngleDeg = d.jawDeg;
    ex.jawShiftX = d.jawShiftX;
    ex.jawForward = 0.0f;
    ex.eyeYawDeg = d.gazeYaw;
    ex.eyePitchDeg = d.gazePitch;
    ex.eyelidBlink = 0.0f;
    ex.eyelidBlinkL = d.blinkL;
    ex.eyelidBlinkR = d.blinkR;
    ex.browRaise = d.browRaise;
    ex.browAsym = d.browAsym;
    ex.squintWeight = d.squint;
    ex.useSmileMacro = false;
    ex.smileIntensity = 0.0f;
    for (int k = 0; k < 6; ++k) ex.au[k] = 0.0f;
    for (int k = 0; k < 20; ++k) { ex.facs[k] = d.f[k]; ex.facsL[k] = ex.facsR[k] = 0.0f; }
    for (float& x : ex.rigx) x = 0.0f;
}

// ============================================================================
// 3. HD Eyes Gallery (12 Realistic Iris / Sclera Material Presets)
// ============================================================================
struct HDEyeDef {
    const char* id;
    const char* label;
    const char* thumb;
    glm::vec3 tint;
    float bright;
    float limbus;
    float warm;
    float pupilScale;
    float wetness;
};

struct SkinPresetDef {
    const char* label;
    const char* thumb;
    int atlasPreset;
    float melanin;
    float warmth;
    float undertone;
    float oiliness;
};
inline constexpr std::array<SkinPresetDef, 6> kSkinPresets{{
    {"Natural Matte",  "skin/skin_0.png", 0,  0.00f, 0.02f,  0.00f, 0.14f},
    {"Porcelain Fair", "skin/skin_0.png", 0, -0.20f, 0.01f, -0.03f, 0.12f},
    {"Rosy Fair",      "skin/skin_0.png", 0, -0.12f, 0.06f, -0.04f, 0.14f},
    {"Warm Ivory",     "skin/skin_0.png", 0, -0.05f, 0.04f,  0.04f, 0.15f},
    {"Golden Olive",   "skin/skin_0.png", 0,  0.14f, 0.04f,  0.12f, 0.16f},
    {"Deep Bronze",    "skin/skin_0.png", 0,  0.30f, 0.08f,  0.06f, 0.18f},
}};

// 1-click realistic skin finish presets (does not overwrite identity tone/melanin).
struct RealisticSkinFinishPreset {
    const char* id;
    const char* label;
    const char* tooltip;
    float roughnessScale;
    float oiliness;
    float poreStrength;
    float specScale;
    float sssStrength;
    float vellusSheen;
    float strainWrinkleGain;
    float microRoughnessBreakup;
    float subsurfaceTranslucency;
};
inline constexpr std::array<RealisticSkinFinishPreset, 5> kRealisticSkinFinishes{{
    {"natural_studio",    "Natural Studio",    "Balanced photographic studio skin finish",
     1.06f, 0.14f, 0.45f, 0.74f, 1.10f, 0.45f, 0.75f, 0.45f, 1.00f},
    {"cinematic_sss",     "Cinematic SSS",     "Richer dermal translucency and warm vellus peach-fuzz rim",
     1.02f, 0.18f, 0.48f, 0.80f, 1.35f, 0.68f, 0.85f, 0.55f, 1.45f},
    {"dewy_hydrated",     "Dewy Hydrated",     "Hydrated epidermal sebum sheen and refined grain",
     0.90f, 0.38f, 0.34f, 0.96f, 1.18f, 0.35f, 0.60f, 0.62f, 1.15f},
    {"matte_editorial",   "Matte Editorial",   "Velvety matte finish with visible grazing peach-fuzz",
     1.22f, 0.05f, 0.52f, 0.56f, 0.98f, 0.62f, 0.70f, 0.42f, 0.88f},
    {"expressive_mature", "Expressive Mature", "Deeper elasticity-driven creases and pronounced micro-relief",
     1.14f, 0.12f, 0.76f, 0.66f, 1.04f, 0.55f, 1.35f, 0.78f, 0.95f},
}};
inline void applyRealisticSkinFinish(const RealisticSkinFinishPreset& p, SkinGradingParams& sg) {
    sg.roughnessScale = p.roughnessScale;
    sg.oiliness = p.oiliness;
    sg.poreStrength = p.poreStrength;
    sg.specScale = p.specScale;
    sg.sssStrength = p.sssStrength;
    sg.vellusSheen = p.vellusSheen;
    sg.strainWrinkleGain = p.strainWrinkleGain;
    sg.microRoughnessBreakup = p.microRoughnessBreakup;
    sg.subsurfaceTranslucency = p.subsurfaceTranslucency;
}

inline constexpr std::array<HDEyeDef, 12> kHDEyePresets{{
    {"hd_eye_0",  "Natural Hazel",    "eyes/hd_eye_0.png",  {1.00f, 1.00f, 1.00f}, 0.82f, 1.22f,  0.05f, 1.00f, 0.96f},
    {"hd_eye_1",  "Warm Chestnut",    "eyes/hd_eye_1.png",  {0.94f, 0.74f, 0.50f}, 0.80f, 1.22f,  0.05f, 1.00f, 0.96f},
    {"hd_eye_2",  "Deep Espresso",    "eyes/hd_eye_2.png",  {0.62f, 0.46f, 0.34f}, 0.74f, 1.32f,  0.04f, 1.04f, 0.98f},
    {"hd_eye_3",  "Amber Gold",       "eyes/hd_eye_3.png",  {1.24f, 0.95f, 0.44f}, 0.94f, 1.16f,  0.05f, 0.96f, 0.96f},
    {"hd_eye_4",  "Ocean Blue",       "eyes/hd_eye_4.png",  {0.58f, 0.88f, 1.35f}, 0.94f, 1.15f, -0.02f, 0.96f, 0.98f},
    {"hd_eye_5",  "Ice Blue",         "eyes/hd_eye_5.png",  {0.76f, 1.06f, 1.40f}, 1.04f, 1.12f, -0.04f, 0.92f, 0.98f},
    {"hd_eye_6",  "Steel Grey",       "eyes/hd_eye_6.png",  {0.82f, 0.90f, 0.98f}, 0.88f, 1.20f,  0.00f, 0.98f, 0.95f},
    {"hd_eye_7",  "Emerald Green",    "eyes/hd_eye_7.png",  {0.60f, 1.14f, 0.68f}, 0.92f, 1.16f,  0.01f, 0.98f, 0.96f},
    {"hd_eye_8",  "Moss Olive",       "eyes/hd_eye_8.png",  {0.84f, 1.02f, 0.58f}, 0.86f, 1.18f,  0.04f, 1.00f, 0.96f},
    {"hd_eye_9",  "Sapphire Deep",    "eyes/hd_eye_9.png",  {0.44f, 0.66f, 1.28f}, 0.82f, 1.28f, -0.02f, 1.00f, 0.98f},
    {"hd_eye_10", "Violet Slate",     "eyes/hd_eye_10.png", {0.82f, 0.72f, 1.22f}, 0.86f, 1.22f,  0.00f, 0.98f, 0.96f},
    {"hd_eye_11", "Honey Hazel",      "eyes/hd_eye_11.png", {1.12f, 1.00f, 0.60f}, 0.90f, 1.14f,  0.05f, 0.96f, 0.97f},
}};

// ============================================================================
// 4. Additive Facial Feature Construction Morphs (14 Presets)
// ============================================================================
struct FeatureMorphPreset {
    const char* name;
    const char* category;
    float bridgeH, bridgeW, tipProj, tipRot, tipW, alarW, nostrilW;
    float headW, templeW, cheekProm, cheekFull, jawW, jawDef, chinProj, chinW;
    float eyeSz, eyeDepth, canthal, ipd, lidFold;
    float mouthW, upLipVol, loLipVol, cupids, earSize, earLobe;
};

inline constexpr std::array<FeatureMorphPreset, 14> kFeatureMorphPresets{{
    {"Angular Nose",      "Nose",   1.8f, -1.6f,  2.2f,  0.0f, -1.5f, -1.2f, -0.6f, 0,0,0,0,0,0,0,0, 0,0,0,0,0, 0,0,0,0, 0,0},
    {"Bulbous Nose",      "Nose",  -0.5f,  1.2f,  1.0f, -3.0f,  2.8f,  3.0f,  1.8f, 0,0,0,0,0,0,0,0, 0,0,0,0,0, 0,0,0,0, 0,0},
    {"Upturned Nose",     "Nose",  -0.8f, -0.5f,  1.0f,  9.5f, -0.5f, -0.5f,  0.0f, 0,0,0,0,0,0,0,0, 0,0,0,0,0, 0,0,0,0, 0,0},
    {"Aquiline Bridge",   "Nose",   2.8f, -0.4f,  2.0f, -5.0f, -0.4f,  0.2f,  0.0f, 0,0,0,0,0,0,0,0, 0,0,0,0,0, 0,0,0,0, 0,0},
    {"Baby Face",         "Head",  -1.5f,  0.4f, -1.2f,  4.0f,  1.0f,  0.0f,  0.0f, 2.5f, 1.5f, 1.5f, 4.8f, -2.5f, -0.65f, -2.5f, -1.5f, 9.0f, -1.0f, 1.5f, 1.2f, -0.4f, -1.8f, 0.35f, 0.35f, 0.3f, 0,0},
    {"Chiseled Jaw",      "Jaw",    0.0f,  0.0f,  0.0f,  0.0f,  0.0f,  0.0f,  0.0f, 1.5f, -1.0f, 2.8f, -3.5f, 5.2f, 0.85f, 3.8f, 3.5f, 0,0,0,0,0, 0,0,0,0, 0,0},
    {"High Cheekbones",   "Cheek",  0.0f,  0.0f,  0.0f,  0.0f,  0.0f,  0.0f,  0.0f, 1.0f, -1.2f, 5.5f, -2.0f, -1.5f, 0.25f, 0.5f, 0, 0,0, 2.0f, 0,0, 0,0,0,0, 0,0},
    {"Full Cheeks",       "Cheek",  0.0f,  0.0f,  0.0f,  0.0f,  0.0f,  0.0f,  0.0f, 2.0f,  1.5f, 1.0f,  6.0f,  1.5f, -0.35f, 0,0, 0,0,0,0,0, 0,0,0,0, 0,0},
    {"Almond Eyes",       "Eyes",   0.0f,  0.0f,  0.0f,  0.0f,  0.0f,  0.0f,  0.0f, 0,0,0,0,0,0,0,0, 4.5f, 0.5f, 5.8f, 1.2f, -0.6f, 0,0,0,0, 0,0},
    {"Deep-Set Eyes",     "Eyes",   1.2f,  0.0f,  0.0f,  0.0f,  0.0f,  0.0f,  0.0f, 0,0,0,0,0,0,0,0, -3.0f, -3.2f, 0.0f, -0.8f, -0.8f, 0,0,0,0, 0,0},
    {"Hooded Eyelids",    "Eyes",   0.0f,  0.0f,  0.0f,  0.0f,  0.0f,  0.0f,  0.0f, 0,0,0,0,0,0,0,0, -2.0f, 0.0f, -1.5f, 0.0f, 2.6f, 0,0,0,0, 0,0},
    {"Full Plump Lips",   "Mouth",  0.0f,  0.0f,  0.0f,  0.0f,  0.0f,  0.0f,  0.0f, 0,0,0,0,0,0,0,0, 0,0,0,0,0, 1.5f, 1.05f, 1.15f, 0.55f, 0,0},
    {"Wide Mouth",        "Mouth",  0.0f,  0.0f,  0.0f,  0.0f,  0.0f,  0.0f,  0.0f, 0,0,0,0,0,0,0,0, 0,0,0,0,0, 5.2f, -0.15f, -0.15f, 0.0f, 0,0},
    {"Bulbous Earlobes",  "Ear",    0.0f,  0.0f,  0.0f,  0.0f,  0.0f,  0.0f,  0.0f, 0,0,0,0,0,0,0,0, 0,0,0,0,0, 0,0,0,0, 8.0f, 28.0f},
}};

inline void applyFeatureMorphDelta(int idx, float deltaW, ExpressionParams& expr, NoseParams& nose) {
    if (idx < 0 || idx >= int(kFeatureMorphPresets.size()) || std::abs(deltaW) < 1e-6f) return;
    const auto& p = kFeatureMorphPresets[size_t(idx)];
    auto& sc = expr.sculpt;
    nose.bridgeHeightMm      = std::clamp(nose.bridgeHeightMm      + deltaW * p.bridgeH,   -6.0f,  6.0f);
    nose.bridgeWidthMm       = std::clamp(nose.bridgeWidthMm       + deltaW * p.bridgeW,   -5.0f,  5.0f);
    nose.tipProjectionMm     = std::clamp(nose.tipProjectionMm     + deltaW * p.tipProj,   -6.0f,  6.0f);
    nose.tipRotationDeg      = std::clamp(nose.tipRotationDeg      + deltaW * p.tipRot,   -14.0f, 14.0f);
    nose.tipWidthMm          = std::clamp(nose.tipWidthMm          + deltaW * p.tipW,      -4.0f,  4.0f);
    nose.alarWidthMm         = std::clamp(nose.alarWidthMm         + deltaW * p.alarW,     -5.0f,  5.0f);
    nose.nostrilWidthMm      = std::clamp(nose.nostrilWidthMm      + deltaW * p.nostrilW,  -3.5f,  3.5f);
    sc.headWidthMm           = std::clamp(sc.headWidthMm           + deltaW * p.headW,    -12.0f, 12.0f);
    sc.templeWidthMm         = std::clamp(sc.templeWidthMm         + deltaW * p.templeW,   -8.0f,  8.0f);
    sc.cheekboneProminenceMm = std::clamp(sc.cheekboneProminenceMm + deltaW * p.cheekProm, -8.0f, 10.0f);
    sc.cheekFullnessMm       = std::clamp(sc.cheekFullnessMm       + deltaW * p.cheekFull, -8.0f, 10.0f);
    sc.jawWidthMm            = std::clamp(sc.jawWidthMm            + deltaW * p.jawW,     -10.0f, 10.0f);
    sc.jawlineDefinition     = std::clamp(sc.jawlineDefinition     + deltaW * p.jawDef,    -1.0f,  1.0f);
    sc.chinProjectionMm      = std::clamp(sc.chinProjectionMm      + deltaW * p.chinProj, -10.0f, 10.0f);
    sc.chinWidthMm           = std::clamp(sc.chinWidthMm           + deltaW * p.chinW,     -8.0f,  8.0f);
    sc.eyeSizePct            = std::clamp(sc.eyeSizePct            + deltaW * p.eyeSz,    -15.0f, 15.0f);
    sc.eyeDepthMm            = std::clamp(sc.eyeDepthMm            + deltaW * p.eyeDepth,  -5.0f,  5.0f);
    sc.canthalTiltDeg        = std::clamp(sc.canthalTiltDeg        + deltaW * p.canthal,  -10.0f, 10.0f);
    sc.interpupillaryMm      = std::clamp(sc.interpupillaryMm      + deltaW * p.ipd,       -6.0f,  6.0f);
    sc.upperLidFoldMm        = std::clamp(sc.upperLidFoldMm        + deltaW * p.lidFold,   -3.5f,  3.5f);
    sc.mouthWidthMm          = std::clamp(sc.mouthWidthMm          + deltaW * p.mouthW,    -7.0f,  7.0f);
    sc.upperLipVolume        = std::clamp(sc.upperLipVolume        + deltaW * p.upLipVol,  -1.0f,  1.5f);
    sc.lowerLipVolume        = std::clamp(sc.lowerLipVolume        + deltaW * p.loLipVol,  -1.0f,  1.5f);
    sc.cupidsBow             = std::clamp(sc.cupidsBow             + deltaW * p.cupids,    -1.0f,  1.0f);
    sc.earSizePct            = std::clamp(sc.earSizePct            + deltaW * p.earSize,  -25.0f, 25.0f);
    sc.earLobeSizePct        = std::clamp(sc.earLobeSizePct        + deltaW * p.earLobe,  -30.0f, 40.0f);
}

// the preset weight is character state (HeadSculptParams::featurePresetW), shared by the morph browser cards,
// the typed command face.morph_preset, undo and the bundle. Setting a weight applies the delta from the stored weight.
inline float featureMorphWeight(int idx, const ExpressionParams& expr) {
    return (idx >= 0 && idx < int(kFeatureMorphPresets.size())) ? expr.sculpt.featurePresetW[idx] : 0.0f;
}
inline void setFeatureMorphWeight(int idx, float w, ExpressionParams& expr, NoseParams& nose) {
    if (idx < 0 || idx >= int(kFeatureMorphPresets.size())) return;
    w = std::clamp(w, 0.0f, 1.5f);
    applyFeatureMorphDelta(idx, w - expr.sculpt.featurePresetW[idx], expr, nose);
    expr.sculpt.featurePresetW[idx] = w;
}
inline int featureMorphIndex(const std::string& name) {
    for (size_t i = 0; i < kFeatureMorphPresets.size(); ++i)
        if (name == kFeatureMorphPresets[i].name) return int(i);
    return -1;
}

// ============================================================================
// 5. Refine Face 68-Landmark Metadata (part: 1=Contour, 2=Eyes/Brows, 3=Nose, 4=Mouth)
// ============================================================================
struct Lmk68Meta {
    int part;
    int mirrorIdx;
    const char* desc;
};

inline constexpr std::array<Lmk68Meta, 68> kIbug68Info{{
    {1, 16, "Right temple / upper cheek contour"},
    {1, 15, "Right upper jawline contour"},
    {1, 14, "Right mid-cheek contour"},
    {1, 13, "Right lower cheek contour"},
    {1, 12, "Right gonion / jaw angle"},
    {1, 11, "Right mandibular body"},
    {1, 10, "Right lateral chin border"},
    {1,  9, "Right chin base curve"},
    {1,  8, "Menton (bottom center of chin)"},
    {1,  7, "Left chin base curve"},
    {1,  6, "Left lateral chin border"},
    {1,  5, "Left mandibular body"},
    {1,  4, "Left gonion / jaw angle"},
    {1,  3, "Left lower cheek contour"},
    {1,  2, "Left mid-cheek contour"},
    {1,  1, "Left upper jawline contour"},
    {1,  0, "Left temple / upper cheek contour"},
    {2, 26, "Right eyebrow outer tail"},
    {2, 25, "Right eyebrow outer arch"},
    {2, 24, "Right eyebrow arch peak"},
    {2, 23, "Right eyebrow inner arch"},
    {2, 22, "Right eyebrow medial head"},
    {2, 21, "Left eyebrow medial head"},
    {2, 20, "Left eyebrow inner arch"},
    {2, 19, "Left eyebrow arch peak"},
    {2, 18, "Left eyebrow outer arch"},
    {2, 17, "Left eyebrow outer tail"},
    {3, 27, "Nasal root / sellion between eyes"},
    {3, 28, "Upper nasal bridge"},
    {3, 29, "Lower nasal dorsum"},
    {3, 30, "Nasal tip apex"},
    {3, 35, "Right alar crease / outer nostril wing"},
    {3, 34, "Middle point of the right nostril sill"},
    {3, 33, "Subnasale (columella base center)"},
    {3, 32, "Middle point of the left nostril sill"},
    {3, 31, "Left alar crease / outer nostril wing"},
    {2, 45, "Right eye outer canthus"},
    {2, 44, "Right upper eyelid outer point"},
    {2, 43, "Right upper eyelid inner point"},
    {2, 42, "Right eye inner canthus"},
    {2, 47, "Right lower eyelid inner point"},
    {2, 46, "Right lower eyelid outer point"},
    {2, 39, "Left eye inner canthus"},
    {2, 38, "Left upper eyelid inner point"},
    {2, 37, "Left upper eyelid outer point"},
    {2, 36, "Left eye outer canthus"},
    {2, 41, "Left lower eyelid outer point"},
    {2, 40, "Left lower eyelid inner point"},
    {4, 54, "Right mouth commissure (corner)"},
    {4, 53, "Right upper vermilion slope"},
    {4, 52, "Right Cupid's bow peak"},
    {4, 51, "Center of upper lip tubercle"},
    {4, 50, "Left Cupid's bow peak"},
    {4, 49, "Left upper vermilion slope"},
    {4, 48, "Left mouth commissure (corner)"},
    {4, 59, "Left lower vermilion outer slope"},
    {4, 58, "Left lower lip bottom curve"},
    {4, 57, "Center bottom edge of lower lip"},
    {4, 56, "Right lower lip bottom curve"},
    {4, 55, "Right lower vermilion outer slope"},
    {4, 64, "Right inner mouth corner"},
    {4, 63, "Right upper inner lip margin"},
    {4, 62, "Center upper inner lip margin"},
    {4, 61, "Left upper inner lip margin"},
    {4, 60, "Left inner mouth corner"},
    {4, 67, "Left lower inner lip margin"},
    {4, 66, "Center lower inner lip margin"},
    {4, 65, "Right lower inner lip margin"},
}};

} // namespace fb
