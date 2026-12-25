#include "FaceMuscles.hpp"

#include <algorithm>
#include <cctype>

namespace fb {

const FaceMuscle kFaceMuscles[kFaceMuscleCount] = {
    {"Inner brow", "Up raises the inner brow, down lowers it", 0},
    {"Outer brow L", "Up raises the outer brow, down lowers it", 2},
    {"Outer brow R", "Up raises the outer brow, down lowers it", 1},
    {"Upper lid L", "Down closes the eye, up opens it wide", 4},
    {"Upper lid R", "Down closes the eye, up opens it wide", 3},
    {"Cheek raiser L", "Up raises the cheek and squints", 6},
    {"Cheek raiser R", "Up raises the cheek and squints", 5},
    {"Nose", "Up wrinkles the nose, sideways sneers", 7},
    {"Upper lip", "Up raises the upper lip, inwards puckers", 8},
    {"Mouth corner L", "Up smiles, down frowns, outwards stretches", 10},
    {"Mouth corner R", "Up smiles, down frowns, outwards stretches", 9},
    {"Lower lip", "Down lowers the lower lip, inwards purses", 11},
    {"Jaw", "Down opens the jaw, sideways shifts it", 12},
    {"Brow squeeze", "Down frowns the brows together", 13},
    {"Lower lid L", "Up squints", 15},
    {"Lower lid R", "Up squints", 14},
    {"Cheek puff L", "Outwards or up puffs the cheeks", 17},
    {"Cheek puff R", "Outwards or up puffs the cheeks", 16},
    {"Chin", "Up raises the chin", 18},
    {"Nostril L", "Outwards widens the nostril, up sneers", 20},
    {"Nostril R", "Outwards widens the nostril, up sneers", 19},
    {"Eye L", "Drag to look: both eyes follow", 22},
    {"Eye R", "Drag to look: both eyes follow", 21},
    {"Neck", "Up tightens the neck, sideways turns the head", 23},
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

const std::vector<int>& faceMuscleControls(int z) {
    static const std::vector<std::vector<int>> t = [] {
        const std::vector<std::vector<const char*>> ids = {
            {"brow.inner.L", "brow.inner.R", "brow.height"},
            {"brow.outer.L", "brow.lower.L", "brow.height"}, {"brow.outer.R", "brow.lower.R", "brow.height"},
            {"eye.close.L", "eye.wide.L"}, {"eye.close.R", "eye.wide.R"},
            {"cheek.raise.L", "eye.squint.L"}, {"cheek.raise.R", "eye.squint.R"},
            {"nose.wrinkle.L", "nose.wrinkle.R", "nose.sneer.L", "nose.sneer.R"},
            {"mouth.upper.L", "mouth.upper.R", "lips.pucker", "lips.funnel", "lips.roll.upper", "lips.thick.upper"},
            {"mouth.smile.L", "mouth.pull.L", "mouth.frown.L", "mouth.stretch.L", "mouth.dimple.L", "cheek.fold.L"},
            {"mouth.smile.R", "mouth.pull.R", "mouth.frown.R", "mouth.stretch.R", "mouth.dimple.R", "cheek.fold.R"},
            {"mouth.lower.L", "mouth.lower.R", "lips.purse", "lips.press", "lips.roll.lower", "lips.thick.lower", "lips.bite"},
            {"jaw.open", "jaw.side", "jaw.forward", "mouth.together"},
            {"brow.lower.L", "brow.lower.R"},
            {"eye.lowerlid.L", "eye.squint.L"}, {"eye.lowerlid.R", "eye.squint.R"},
            {"cheek.puff.L", "cheek.suck.L"}, {"cheek.puff.R", "cheek.suck.R"},
            {"jaw.chin", "jaw.forward"},
            {"nose.flare.L", "nose.sneer.L"}, {"nose.flare.R", "nose.sneer.R"},
            {"eye.look.side", "eye.look.up", "eye.turn.L", "eye.lift.L"}, {"eye.look.side", "eye.look.up", "eye.turn.R", "eye.lift.R"},
            {"neck.tighten", "neck.swallow", "head.turn", "head.nod", "head.tilt"},
        };
        std::vector<std::vector<int>> r;
        for (const auto& v : ids) { r.emplace_back(); for (const char* id : v) r.back().push_back(faceControlIndex(id)); }
        return r;
    }();
    static const std::vector<int> none;
    return z >= 0 && z < int(t.size()) ? t[size_t(z)] : none;
}

void moveFaceMuscle(ExpressionParams& ex, int z, float up, float side, bool sym) {
    if (z < 0 || z >= kFaceMuscleCount) return;
    const bool left = kFaceMuscles[z].mirror > z;                 // pairs: L first
    const std::string sd = kFaceMuscles[z].mirror == z ? ".L" : left ? ".L" : ".R";
    auto idx = [&](const char* id) { const int i = faceControlIndex(id); return i >= 0 && faceControls()[size_t(i)].side != 'C' ? faceControlIndex(id + sd) : i; };
    const bool both = sym || kFaceMuscles[z].mirror == z;         // a muscle in the middle moves its two halves together
    auto add = [&](const char* id, float d) { if (d != 0.0f) { const int i = idx(id); faceControlSet(ex, i, faceControlGet(ex, i) + d, both); } };
    // a pair that works against each other: lifting first lets go of the opposite, then contracts
    auto pair = [&](const char* pos, const char* neg, float d, float gain = 1.0f) {
        const char* rel = d > 0 ? neg : pos;
        const float a = std::abs(d), used = std::min(a, std::max(0.0f, faceControlGet(ex, idx(rel))));
        add(rel, -used);
        add(d > 0 ? pos : neg, (a - used) * gain);
    };
    switch (z) {
        case 0: pair("brow.inner", "brow.lower", up); break;
        case 1: case 2: pair("brow.outer", "brow.lower", up); break;
        case 3: case 4: pair("eye.wide", "eye.close", up); break;
        case 5: case 6: add("cheek.raise", 1.5f * up); add("eye.squint", 0.4f * up); break;
        case 7: add("nose.wrinkle", up); add("nose.sneer", side); break;
        case 8: add("mouth.upper", up); pair("lips.funnel", "lips.pucker", side); break;
        case 9: case 10: pair("mouth.smile", "mouth.frown", up); add("mouth.pull", 0.35f * up); pair("mouth.stretch", "lips.pucker", side); break;
        case 11: add("mouth.lower", -up); add("lips.purse", -side); break;
        case 12: add("jaw.open", -24.0f * up); add("jaw.side", side); break;
        case 13: add("brow.lower", -up); break;
        case 14: case 15: add("eye.lowerlid", up); add("eye.squint", 0.5f * up); break;
        case 16: case 17: pair("cheek.puff", "cheek.suck", std::abs(side) > std::abs(up) ? side : up); break;
        case 18: add("jaw.chin", up); break;
        case 19: case 20: add("nose.flare", side); add("nose.sneer", up); break;
        case 21: case 22: add("eye.look.up", 16.0f * up); add("eye.look.side", (left ? 24.0f : -24.0f) * side); break;
        case 23: add("neck.tighten", up); add("head.turn", 40.0f * side); break;
        default: break;
    }
}

void resetFaceMuscle(ExpressionParams& ex, int z, bool sym) {
    for (int c : faceMuscleControls(z)) {
        faceControlSet(ex, c, 0.0f, sym);
        if (sym && faceControls()[size_t(c)].side != 'C') faceControlSet(ex, faceControlMirror(c), 0.0f, false);
    }
}

}  // namespace fb
