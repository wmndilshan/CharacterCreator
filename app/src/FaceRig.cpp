#include "FaceRig.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <map>

namespace fb {

const char* const kRigXName[kRxCount] = {
    "mouthX", "mouthY", "lipRollUpper", "lipRollLower", "lipThickUpper", "lipThickLower", "lipBite", "lipsToward", "lipsTogether",
    "nostrilFlareL", "nostrilFlareR", "smileLineL", "smileLineR", "dimpleL", "dimpleR", "cheekSuckL", "cheekSuckR", "lowerLidL", "lowerLidR",
    "neckTighten", "swallow", "earUpL", "earUpR", "tongueOut", "tongueUp", "tongueSide", "eyeTurnL", "eyeTurnR", "eyeLiftL", "eyeLiftR"};

using EP = ExpressionParams;

const std::vector<FaceControl>& faceControls() {
    static const std::vector<FaceControl> t = [] {
        std::vector<FaceControl> c;
        const auto F = FaceControl::Facs;
        const auto X = FaceControl::Rig;
        auto facs = [&](const char* idL, const char* idR, const char* label, const char* grp, int k, const char* what) {
            c.push_back({idL, label, grp, 'L', 0, 1.2f, what, F, k, nullptr, ""});
            c.push_back({idR, label, grp, 'R', 0, 1.2f, what, F, k, nullptr, ""});
        };
        auto pair = [&](const char* idL, const char* idR, const char* label, const char* grp, float lo, float hi, int kl, int kr, const char* what) {
            c.push_back({idL, label, grp, 'L', lo, hi, what, X, kl, nullptr, ""});
            c.push_back({idR, label, grp, 'R', lo, hi, what, X, kr, nullptr, ""});
        };
        auto facC = [&](const char* id, const char* label, const char* grp, int k, const char* what) { c.push_back({id, label, grp, 'C', 0, 1.2f, what, F, k, nullptr, ""}); };
        auto rig = [&](const char* id, const char* label, const char* grp, float lo, float hi, int k, const char* what) { c.push_back({id, label, grp, 'C', lo, hi, what, X, k, nullptr, ""}); };
        auto fld = [&](const char* id, const char* label, const char* grp, char side, float lo, float hi, float EP::* p, const char* what, const char* unit = "") {
            c.push_back({id, label, grp, side, lo, hi, what, FaceControl::Field, 0, p, unit});
        };
        facs("brow.inner.L", "brow.inner.R", "Inner brow up", "Brow", 10, "Raises the inner end of the brow (AU1)");
        facs("brow.outer.L", "brow.outer.R", "Outer brow up", "Brow", 11, "Raises the outer end of the brow (AU2)");
        facs("brow.lower.L", "brow.lower.R", "Brow down", "Brow", 12, "Lowers the brow and draws it inwards (AU4)");
        fld("brow.height", "Both brows", "Brow", 'C', -1, 1, &EP::browRaise, "Up raises both brows with the forehead, down furrows them");
        fld("eye.close.L", "Close eye", "Eyes", 'L', 0, 1, &EP::eyelidBlinkL, "Closes the upper lid (AU43)");
        fld("eye.close.R", "Close eye", "Eyes", 'R', 0, 1, &EP::eyelidBlinkR, "Closes the upper lid (AU43)");
        facs("eye.wide.L", "eye.wide.R", "Eye wide", "Eyes", 13, "Lifts the upper lid (AU5)");
        facs("eye.squint.L", "eye.squint.R", "Squint", "Eyes", 14, "Tightens both lids (AU7)");
        pair("eye.lowerlid.L", "eye.lowerlid.R", "Lower lid up", "Eyes", -0.6f, 1, kRxLowLidL, kRxLowLidR, "Pushes the lower lid up, down opens it");
        fld("eye.look.side", "Look sideways", "Eyes", 'C', -24, 24, &EP::eyeYawDeg, "Both eyes turn to the character's left (+) or right (-)", "deg");
        fld("eye.look.up", "Look up / down", "Eyes", 'C', -16, 16, &EP::eyePitchDeg, "Both eyes look up (+) or down (-)", "deg");
        pair("eye.turn.L", "eye.turn.R", "Turn one eye", "Eyes", -1, 1, kRxEyeTurnL, kRxEyeTurnR, "Turns this eye alone, 1 = 20 degrees to the character's left");
        pair("eye.lift.L", "eye.lift.R", "Lift one eye", "Eyes", -0.8f, 0.8f, kRxEyeLiftL, kRxEyeLiftR, "Lifts this eye alone, 1 = 20 degrees up");
        facs("nose.wrinkle.L", "nose.wrinkle.R", "Wrinkle nose", "Nose", 15, "Wrinkles the side of the nose (AU9)");
        facs("nose.sneer.L", "nose.sneer.R", "Sneer", "Nose", 19, "Lifts the nose wing and the lip under it");
        pair("nose.flare.L", "nose.flare.R", "Nostril", "Nose", -0.8f, 1.2f, kRxFlareL, kRxFlareR, "Widens the nostril (AU38), low end pinches it");
        c.push_back({"cheek.raise.L", "Raise cheek", "Cheeks", 'L', 0, 1.5f, "Lifts the cheek under the eye (AU6)", FaceControl::Au, 2, nullptr, ""});
        c.push_back({"cheek.raise.R", "Raise cheek", "Cheeks", 'R', 0, 1.5f, "Lifts the cheek under the eye (AU6)", FaceControl::Au, 3, nullptr, ""});
        facs("cheek.puff.L", "cheek.puff.R", "Puff cheek", "Cheeks", 16, "Blows the cheek up (AU34)");
        pair("cheek.suck.L", "cheek.suck.R", "Suck cheek in", "Cheeks", 0, 1.2f, kRxSuckL, kRxSuckR, "Draws the cheek in between the teeth (AU35)");
        pair("cheek.fold.L", "cheek.fold.R", "Smile line", "Cheeks", -0.5f, 1.2f, kRxFoldL, kRxFoldR, "Deepens the fold from the nose to the mouth corner (AU11)");
        facs("mouth.smile.L", "mouth.smile.R", "Smile", "Mouth", 2, "Pulls the corner up and out (AU12)");
        c.push_back({"mouth.pull.L", "Pull corner", "Mouth", 'L', 0, 1.5f, "Fine corner pull of the photo rig (AU12)", FaceControl::Au, 0, nullptr, ""});
        c.push_back({"mouth.pull.R", "Pull corner", "Mouth", 'R', 0, 1.5f, "Fine corner pull of the photo rig (AU12)", FaceControl::Au, 1, nullptr, ""});
        facs("mouth.frown.L", "mouth.frown.R", "Frown", "Mouth", 4, "Pulls the corner down (AU15)");
        facs("mouth.stretch.L", "mouth.stretch.R", "Stretch", "Mouth", 9, "Pulls the corner sideways (AU20)");
        pair("mouth.dimple.L", "mouth.dimple.R", "Dimple", "Mouth", 0, 1.2f, kRxDimpleL, kRxDimpleR, "Tucks the corner into the cheek (AU14)");
        facs("mouth.upper.L", "mouth.upper.R", "Upper lip up", "Mouth", 7, "Lifts the upper lip and shows the teeth (AU10)");
        facs("mouth.lower.L", "mouth.lower.R", "Lower lip down", "Mouth", 8, "Lowers the lower lip (AU16)");
        rig("mouth.side", "Mouth sideways", "Mouth", -1, 1, kRxMouthX, "Shifts the whole mouth to the character's left (+) or right (-)");
        rig("mouth.updown", "Mouth up / down", "Mouth", -1, 1, kRxMouthY, "Shifts the whole mouth up (+) or down (-)");
        facC("mouth.wide", "Wide mouth", "Mouth", 1, "Widens the mouth");
        rig("mouth.together", "Lips together", "Lips", 0, 1, kRxTogether, "The lips stay together while the jaw opens");
        facC("lips.pucker", "Pucker", "Lips", 5, "Rounds the lips to a kiss (AU18)");
        fld("lips.purse", "Purse", "Lips", 'C', 0, 1, &EP::lipPurseWeight, "Draws the lips tight together");
        facC("lips.funnel", "Funnel", "Lips", 6, "Opens the lips to a funnel, as in \"oh\" (AU22)");
        rig("lips.toward", "Toward / back", "Lips", -0.8f, 1, kRxToward, "Pushes both lips forward, low end draws them back");
        facC("lips.press", "Press", "Lips", 17, "Presses the lips on each other (AU24)");
        rig("lips.bite", "Bite lower lip", "Lips", 0, 1, kRxBite, "Tucks the lower lip under the upper teeth (AU32)");
        rig("lips.roll.upper", "Roll upper lip", "Lips", -1, 1, kRxRollUp, "Rolls the upper lip in (+) or out (-)");
        rig("lips.roll.lower", "Roll lower lip", "Lips", -1, 1, kRxRollLow, "Rolls the lower lip in (+) or out (-)");
        rig("lips.thick.upper", "Upper lip fullness", "Lips", -1, 1, kRxThickUp, "Fuller (+) or thinner (-)");
        rig("lips.thick.lower", "Lower lip fullness", "Lips", -1, 1, kRxThickLow, "Fuller (+) or thinner (-)");
        fld("jaw.open", "Open jaw", "Jaw", 'C', 0, 24, &EP::jawAngleDeg, "Opens the jaw", "deg");
        fld("jaw.side", "Jaw sideways", "Jaw", 'C', -1, 1, &EP::jawShiftX, "Shifts the jaw to the character's left (+) or right (-)");
        fld("jaw.forward", "Jaw forward", "Jaw", 'C', -1, 1, &EP::jawForward, "Pushes the jaw forward (+) or back (-)");
        facC("jaw.chin", "Raise chin", "Jaw", 18, "Pushes the chin and the lower lip up (AU17)");
        rig("tongue.out", "Tongue out", "Tongue", 0, 1, kRxTongueOut, "Sticks the tongue out; the jaw opens for it");
        rig("tongue.up", "Tongue up / down", "Tongue", -0.6f, 1, kRxTongueUp, "Lifts the tip of the tongue");
        rig("tongue.side", "Tongue sideways", "Tongue", -1, 1, kRxTongueSide, "Moves the tip to the character's left (+) or right (-)");
        rig("neck.tighten", "Tighten neck", "Neck", 0, 1.2f, kRxNeck, "Stretches the neck cords (AU21)");
        rig("neck.swallow", "Swallow", "Neck", -1, 1, kRxSwallow, "Moves the larynx up (+) or down (-)");
        pair("ear.up.L", "ear.up.R", "Ear up", "Ears", -0.5f, 1, kRxEarUpL, kRxEarUpR, "Lifts the ear");
        fld("head.turn", "Turn head", "Head", 'C', -60, 60, &EP::headYawDeg, "Turns to the character's left (+) or right (-)", "deg");
        fld("head.nod", "Nod head", "Head", 'C', -35, 35, &EP::headPitchDeg, "Bows the head (+) or lifts it (-)", "deg");
        fld("head.tilt", "Tilt head", "Head", 'C', -30, 30, &EP::headRollDeg, "Tilts towards the character's left (-) or right (+) shoulder", "deg");
        return c;
    }();
    return t;
}

static std::string lower(const std::string& s) {
    std::string o;
    for (char c : s) o += char(std::tolower((unsigned char)c));
    return o;
}

int faceControlIndex(const std::string& id) {
    static const std::map<std::string, int> m = [] {
        std::map<std::string, int> r;
        const auto& t = faceControls();
        for (int i = 0; i < int(t.size()); ++i) {
            const std::string k = lower(t[size_t(i)].id);
            r.emplace(k, i);
            if (t[size_t(i)].side != 'C') r.emplace(k.substr(0, k.size() - 2), i);
        }
        return r;
    }();
    const auto it = m.find(lower(id));
    return it == m.end() ? -1 : it->second;
}

int faceControlMirror(int c) {   // pairs stand side by side in the table, L first
    const auto& t = faceControls();
    if (c < 0 || c >= int(t.size())) return -1;
    return t[size_t(c)].side == 'L' ? c + 1 : t[size_t(c)].side == 'R' ? c - 1 : c;
}

// smile has a channel per side; the other FACS channels are shared and the sides are offsets from them
static bool sidedFacs(int k) { return k == 2; }

float faceControlGet(const ExpressionParams& ex, int i) {
    const FaceControl& c = faceControls()[size_t(i)];
    switch (c.kind) {
        case FaceControl::Facs:
            if (c.side == 'C') return ex.facs[c.k];
            if (sidedFacs(c.k)) return ex.facs[c.side == 'L' ? 2 : 3];
            return ex.facs[c.k] + (c.side == 'L' ? ex.facsL : ex.facsR)[c.k];
        case FaceControl::Rig: return ex.rigx[c.k];
        case FaceControl::Au: return ex.au[c.k];
        default: return ex.*c.field;
    }
}

void faceControlSet(ExpressionParams& ex, int i, float v, bool symmetric) {
    const FaceControl& c = faceControls()[size_t(i)];
    v = std::clamp(v, c.lo, c.hi);
    if (c.group != std::string("Head")) ex.preset = ExpressionPreset::Custom;
    switch (c.kind) {
        case FaceControl::Facs:
            if (c.side == 'C') ex.facs[c.k] = v;
            else if (sidedFacs(c.k)) ex.facs[c.side == 'L' ? 2 : 3] = v;
            else {   // keep the shared part as large as both sides allow, so that equal sides are plain FACS again
                const float other = symmetric ? v : ex.facs[c.k] + (c.side == 'L' ? ex.facsR : ex.facsL)[c.k], both = std::min(v, other);
                ex.facs[c.k] = both;
                (c.side == 'L' ? ex.facsL : ex.facsR)[c.k] = v - both;
                (c.side == 'L' ? ex.facsR : ex.facsL)[c.k] = other - both;
            }
            break;
        case FaceControl::Rig: ex.rigx[c.k] = v; break;
        case FaceControl::Au: ex.au[c.k] = v; break;
        default: ex.*c.field = v; break;
    }
    // both eyes turning the same way is a look, not a mirror image: mirrored, the eyes cross
    if (symmetric && c.side != 'C') faceControlSet(ex, faceControlMirror(i), (c.kind == FaceControl::Rig && (c.k == kRxEyeTurnL || c.k == kRxEyeTurnR)) ? -v : v, false);
}

void faceControlsReset(ExpressionParams& ex) {
    for (int i = 0; i < int(faceControls().size()); ++i) faceControlSet(ex, i, 0.0f, false);
    ex.eyelidBlink = ex.browAsym = ex.squintWeight = ex.smileWeight = ex.openSmileWeight = ex.speechWeight = ex.facs[0] = 0.0f;
    ex.au[4] = ex.au[5] = 0.0f;
    for (int k = 0; k < 20; ++k) ex.facs[k] = ex.facsL[k] = ex.facsR[k] = 0.0f;
    ex.photoFlameWeight = 0.0f;
    ex.preset = ExpressionPreset::Neutral;
}

const WrinkleRegion kWrinkleRegion[kWrinkleRegions] = {
    {"forehead", "Forehead lines", "raised brows"},        {"frown", "Frown lines", "lowered brows"},
    {"undereye", "Tear troughs", "squint, raised cheeks"}, {"bunny", "Bunny lines", "wrinkled nose"},
    {"crow.L", "Crow's feet L", "smile, squint"},          {"crow.R", "Crow's feet R", "smile, squint"},
    {"fold.L", "Smile line L", "smile, upper lip"},        {"fold.R", "Smile line R", "smile, upper lip"},
    {"cheek", "Cheek lines", "wide smile"},                {"lip", "Lip lines", "pucker, purse"},
    {"marionette", "Marionette lines", "frown"},           {"chin", "Chin dimples", "raised chin"},
    {"neck", "Neck lines", "tight neck, bowed head"},
};

int wrinkleRegionIndex(const std::string& id) {
    const std::string k = lower(id);
    for (int i = 0; i < kWrinkleRegions; ++i) if (k == lower(kWrinkleRegion[i].id) || k == lower(kWrinkleRegion[i].label)) return i;
    return -1;
}

void wrinkleAmounts(const ExpressionParams& ex, float out[kWrinkleRegions]) {
    const float e = std::clamp(ex.expressiveness, 0.0f, 1.5f);
    auto L = [&](int k) { return std::max(0.0f, ex.facs[k] + ex.facsL[k]) * e; };
    auto R = [&](int k) { return std::max(0.0f, ex.facs[k] + ex.facsR[k]) * e; };
    auto M = [&](int k) { return 0.5f * (L(k) + R(k)); };
    const float smileL = std::max({ex.facs[2] * e, 0.7f * ex.au[0], 0.8f * ex.smileWeight, 0.8f * ex.openSmileWeight});
    const float smileR = std::max({ex.facs[3] * e, 0.7f * ex.au[1], 0.8f * ex.smileWeight, 0.8f * ex.openSmileWeight});
    const float squint = std::max(0.0f, ex.squintWeight);
    float a[kWrinkleRegions];
    a[0] = std::max(0.0f, ex.browRaise) + 0.45f * (M(10) + M(11));
    a[1] = M(12) + 0.9f * std::max(0.0f, -ex.browRaise);
    a[2] = 0.45f * (squint + M(14)) + 0.35f * 0.5f * (ex.au[2] + ex.au[3]) + 0.15f * (smileL + smileR);
    a[3] = M(15) + 0.4f * M(19);
    a[4] = 0.55f * smileL + 0.35f * (squint + L(14)) + 0.35f * ex.au[2];
    a[5] = 0.55f * smileR + 0.35f * (squint + R(14)) + 0.35f * ex.au[3];
    a[6] = 0.8f * smileL + 0.4f * L(7) + 0.5f * L(19) + 0.8f * std::max(0.0f, ex.rigx[kRxFoldL]);
    a[7] = 0.8f * smileR + 0.4f * R(7) + 0.5f * R(19) + 0.8f * std::max(0.0f, ex.rigx[kRxFoldR]);
    a[8] = std::max(0.0f, 0.5f * (smileL + smileR) - 0.45f) * 1.4f;
    a[9] = 0.8f * ex.facs[5] * e + 0.8f * ex.lipPurseWeight + 0.3f * ex.facs[17] * e;
    a[10] = 0.8f * M(4) + 0.2f * M(9);
    a[11] = ex.facs[18] * e + 0.25f * ex.facs[17] * e;
    a[12] = 0.7f * std::max(0.0f, ex.rigx[kRxNeck]) + 0.6f * std::max(0.0f, ex.headPitchDeg - 8.0f) / 27.0f;
    const float g = std::clamp(ex.wrinkleAuto, 0.0f, 2.0f);
    for (int i = 0; i < kWrinkleRegions; ++i) out[i] = std::clamp(std::max(g * std::max(0.0f, a[i]), ex.wrinkle[i]), 0.0f, 1.2f);
}

}  // namespace fb
