#include "FaceMuscles.hpp"

#include <algorithm>
#include <cctype>

namespace fb {

// places from pipeline/gen_face_map.py
const FaceMuscle kFaceMuscles[kFaceMuscleCount] = {
    {"Inner brow", "Up raises the inner brow, down lowers it", 0, 0.500f, 0.296f, 0.108f, 0.058f},
    {"Outer brow L", "Up raises the outer brow, down lowers it", 2, 0.684f, 0.308f, 0.095f, 0.083f},
    {"Outer brow R", "Up raises the outer brow, down lowers it", 1, 0.314f, 0.309f, 0.097f, 0.084f},
    {"Upper lid L", "Down closes the eye, up opens it wide", 4, 0.643f, 0.397f, 0.075f, 0.030f},
    {"Upper lid R", "Down closes the eye, up opens it wide", 3, 0.354f, 0.397f, 0.075f, 0.030f},
    {"Cheek raiser L", "Up raises the cheek and squints", 6, 0.674f, 0.552f, 0.070f, 0.059f},
    {"Cheek raiser R", "Up raises the cheek and squints", 5, 0.319f, 0.553f, 0.072f, 0.059f},
    {"Nose", "Up wrinkles the nose, sideways sneers", 7, 0.498f, 0.535f, 0.066f, 0.105f},
    {"Upper lip", "Up raises the upper lip, inwards puckers", 8, 0.498f, 0.650f, 0.090f, 0.030f},
    {"Mouth corner L", "Up smiles, down frowns, outwards stretches", 10, 0.622f, 0.686f, 0.040f, 0.040f},
    {"Mouth corner R", "Up smiles, down frowns, outwards stretches", 9, 0.372f, 0.685f, 0.040f, 0.040f},
    {"Lower lip", "Down lowers the lower lip, inwards purses", 11, 0.497f, 0.723f, 0.080f, 0.020f},
    {"Jaw", "Down opens the jaw, sideways shifts it", 12, 0.700f, 0.735f, 0.050f, 0.060f},
    {"Brow squeeze", "Down frowns the brows together", 13, 0.499f, 0.381f, 0.042f, 0.027f},
    {"Lower lid L", "Up squints", 15, 0.643f, 0.469f, 0.072f, 0.022f},
    {"Lower lid R", "Up squints", 14, 0.354f, 0.470f, 0.071f, 0.022f},
    {"Cheek puff L", "Outwards or up puffs the cheeks", 17, 0.688f, 0.653f, 0.034f, 0.040f},
    {"Cheek puff R", "Outwards or up puffs the cheeks", 16, 0.303f, 0.656f, 0.036f, 0.043f},
    {"Chin", "Up raises the chin", 18, 0.496f, 0.797f, 0.107f, 0.063f},
};

int faceMuscleIndex(const std::string& name) {
    auto key = [](const std::string& s) {
        std::string o;
        for (char c : s) if (std::isalnum((unsigned char)c)) o += char(std::tolower((unsigned char)c));
        return o;
    };
    const std::string k = key(name);
    for (int i = 0; i < kFaceMuscleCount; ++i) if (key(kFaceMuscles[i].name) == k) return i;
    return -1;
}

MuscleControls faceMuscleControls(ExpressionParams& ex, int z, bool sym) {
    MuscleControls c;
    auto add = [&](const char* l, float* v, float lo, float hi, float* other = nullptr) { c.own.push_back({l, v, lo, hi}); c.mirror.push_back(sym ? other : nullptr); };
    switch (z) {
        case 0: add("Raise inner brow", &ex.facs[10], 0, 1); add("Brow height", &ex.browRaise, -1, 1); break;
        case 1: case 2: add("Raise outer brow", &ex.facs[11], 0, 1); add("Brow height", &ex.browRaise, -1, 1); add("Left / right difference", &ex.browAsym, -1, 1); break;
        case 3: add(sym ? "Close eyes" : "Close left eye", &ex.eyelidBlinkL, 0, 1, &ex.eyelidBlinkR); add("Open wide", &ex.facs[13], 0, 1); break;
        case 4: add(sym ? "Close eyes" : "Close right eye", &ex.eyelidBlinkR, 0, 1, &ex.eyelidBlinkL); add("Open wide", &ex.facs[13], 0, 1); break;
        case 5: add("Raise cheek", &ex.au[2], 0, 1.5f, &ex.au[3]); add("Squint", &ex.squintWeight, 0, 1); break;
        case 6: add("Raise cheek", &ex.au[3], 0, 1.5f, &ex.au[2]); add("Squint", &ex.squintWeight, 0, 1); break;
        case 7: add("Wrinkle nose", &ex.facs[15], 0, 1); add("Sneer", &ex.facs[19], 0, 1); break;
        case 8: add("Raise upper lip", &ex.facs[7], 0, 1); add("Show upper teeth", &ex.au[4], 0, 1.5f); add("Pucker", &ex.facs[5], 0, 1); add("Funnel", &ex.facs[6], 0, 1); break;
        case 9: add("Smile", &ex.facs[2], 0, 1, &ex.facs[3]); add("Pull corner", &ex.au[0], 0, 1.5f, &ex.au[1]); add("Frown", &ex.facs[4], 0, 1); add("Stretch", &ex.facs[9], 0, 1); break;
        case 10: add("Smile", &ex.facs[3], 0, 1, &ex.facs[2]); add("Pull corner", &ex.au[1], 0, 1.5f, &ex.au[0]); add("Frown", &ex.facs[4], 0, 1); add("Stretch", &ex.facs[9], 0, 1); break;
        case 11: add("Lower the lip", &ex.facs[8], 0, 1); add("Purse", &ex.lipPurseWeight, 0, 1); add("Press lips", &ex.facs[17], 0, 1); break;
        case 12: add("Open jaw (deg)", &ex.jawAngleDeg, 0, 24); add("Shift sideways", &ex.jawShiftX, -1, 1); add("Push forward", &ex.jawForward, -1, 1); break;
        case 13: add("Squeeze brows", &ex.facs[12], 0, 1); break;
        case 14: case 15: add("Squint", &ex.squintWeight, 0, 1); add("Tighten lids", &ex.facs[14], 0, 1); break;
        case 16: case 17: add("Puff cheeks", &ex.facs[16], 0, 1); break;
        case 18: add("Raise chin", &ex.facs[18], 0, 1); add("Push jaw forward", &ex.jawForward, -1, 1); break;
        default: break;
    }
    return c;
}

void moveFaceMuscle(ExpressionParams& ex, int z, float up, float side, bool sym) {
    if (z < 0 || z >= kFaceMuscleCount) return;
    ex.preset = ExpressionPreset::Custom;
    auto add = [](float& v, float d, float lo, float hi) { v = std::clamp(v + d, lo, hi); };
    // a pair that works against each other: lifting first lets go of the opposite, then contracts
    auto pair = [&](float& pos, float& neg, float d, float hiPos, float hiNeg) {
        float& rel = d > 0 ? neg : pos;
        const float a = std::abs(d), used = std::min(a, rel);
        rel -= used;
        add(d > 0 ? pos : neg, a - used, 0.0f, d > 0 ? hiPos : hiNeg);
    };
    const bool left = z == 1 || z == 3 || z == 5 || z == 9 || z == 14 || z == 16;
    switch (z) {
        case 0: pair(ex.facs[10], ex.facs[12], up, 1, 1); add(ex.browRaise, 0.5f * up, -1, 1); break;
        case 1: case 2:
            if (sym) { add(ex.facs[11], up, 0, 1); add(ex.browRaise, up, -1, 1); }
            else add(ex.browAsym, left ? up : -up, -1, 1);
            break;
        case 3: case 4: {
            float &a = left ? ex.eyelidBlinkL : ex.eyelidBlinkR, &b = left ? ex.eyelidBlinkR : ex.eyelidBlinkL;
            pair(ex.facs[13], a, up, 1, 1);
            if (sym) b = a;
            break;
        }
        case 5: case 6: {
            float &a = left ? ex.au[2] : ex.au[3], &b = left ? ex.au[3] : ex.au[2];
            add(a, 1.5f * up, 0, 1.5f);
            if (sym) { b = a; add(ex.squintWeight, 0.5f * up, 0, 1); }
            break;
        }
        case 7: add(ex.facs[15], up, 0, 1); add(ex.facs[19], side, 0, 1); break;
        case 8: add(ex.facs[7], up, 0, 1); add(ex.au[4], up, 0, 1.5f); add(ex.facs[5], -side, 0, 1); break;
        case 9: case 10: {
            float &a = left ? ex.facs[2] : ex.facs[3], &b = left ? ex.facs[3] : ex.facs[2];
            float &p = left ? ex.au[0] : ex.au[1], &q = left ? ex.au[1] : ex.au[0];
            if (sym) { pair(a, ex.facs[4], up, 1, 1); b = a; } else add(a, up, 0, 1);
            p = std::min(p, a);
            add(p, 0.6f * up, 0, 1.5f);
            if (sym) q = p;
            pair(ex.facs[9], ex.facs[5], side, 1, 1);
            break;
        }
        case 11: add(ex.facs[8], -up, 0, 1); add(ex.lipPurseWeight, -side, 0, 1); break;
        case 12: add(ex.jawAngleDeg, -24.0f * up, 0, 24); add(ex.jawShiftX, side, -1, 1); break;
        case 13: add(ex.facs[12], -up, 0, 1); break;
        case 14: case 15: add(ex.squintWeight, up, 0, 1); break;
        case 16: case 17: add(ex.facs[16], std::abs(side) > std::abs(up) ? side : up, 0, 1); break;
        case 18: add(ex.facs[18], up, 0, 1); break;
        default: break;
    }
}

void resetFaceMuscle(ExpressionParams& ex, int z, bool sym) {
    const MuscleControls c = faceMuscleControls(ex, z, sym);
    for (const auto& m : c.own) *m.value = 0.0f;
    for (float* m : c.mirror) if (m) *m = 0.0f;
}

}  // namespace fb
