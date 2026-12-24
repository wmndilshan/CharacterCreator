// timeline channel registry (binds timeline track ids to live character parameters).
#include "AnatomyController.hpp"
#include "BodySystem.hpp"
#include "Timeline.hpp"

#include <cstdio>

namespace fb {

std::vector<TimelineChannel> buildCharacterChannels(ExpressionParams* expr, BodySystem* body) {
    std::vector<TimelineChannel> ch;
    if (body) {
        static const char* kAx[3] = {"x", "y", "z"};
        static const char* kAxL[3] = {"Pitch", "Yaw", "Roll"};
        for (int j = 0; j < kBodyJoints; ++j)
            for (int a = 0; a < 3; ++a) {
                char id[32], lbl[64];
                std::snprintf(id, sizeof(id), "body.j%d.%s", j, kAx[a]);
                std::snprintf(lbl, sizeof(lbl), "%s %s", smplJointName(j), kAxL[a]);
                const glm::vec3 lo = jointLimitMinDeg(j), hi = jointLimitMaxDeg(j);
                ch.push_back({id, lbl, "Body", lo[a], hi[a], [body, j, a]() { return body->pose.e[j][a]; },
                              [body, j, a](float v) { body->pose.e[j][a] = v; }});
            }
        ch.push_back({"body.root.x", "Root side", "Body", -3.0f, 3.0f, [body]() { return body->pose.rootOffset.x; },
                      [body](float v) { body->pose.rootOffset.x = v; }});
        ch.push_back({"body.root.z", "Root forward", "Body", -3.0f, 3.0f, [body]() { return body->pose.rootOffset.z; },
                      [body](float v) { body->pose.rootOffset.z = v; }});
        ch.push_back({"body.root.y", "Root height", "Body", -0.5f, 0.5f, [body]() { return body->pose.rootOffset.y; },
                      [body](float v) { body->pose.rootOffset.y = v; }});
    }
    if (expr) {
        auto add = [&](const char* id, const char* lbl, const char* grp, float lo, float hi, float* p) {
            ch.push_back({id, lbl, grp, lo, hi, [p]() { return *p; }, [p](float v) { *p = v; }});
        };
        add("face.smile", "Smile (closed)", "Face", 0.0f, 1.0f, &expr->smileWeight);
        add("face.openSmile", "Smile (open)", "Face", 0.0f, 1.0f, &expr->openSmileWeight);
        add("face.purse", "Lip purse", "Face", 0.0f, 1.0f, &expr->lipPurseWeight);
        add("face.speech", "Vowel /a/", "Face", 0.0f, 1.0f, &expr->speechWeight);
        add("face.jaw", "Jaw open (deg)", "Face", 0.0f, 24.0f, &expr->jawAngleDeg);
        add("face.jawShift", "Jaw shift", "Face", -1.0f, 1.0f, &expr->jawShiftX);
        add("face.jawFwd", "Jaw forward", "Face", -1.0f, 1.0f, &expr->jawForward);
        add("face.browRaise", "Brow raise", "Face", -1.0f, 1.0f, &expr->browRaise);
        add("face.browAsym", "Brow asymmetry", "Face", -1.0f, 1.0f, &expr->browAsym);
        add("face.squint", "Squint", "Face", 0.0f, 1.0f, &expr->squintWeight);
        add("face.blink", "Blink", "Eyes", 0.0f, 1.0f, &expr->eyelidBlink);
        add("face.blinkL", "Blink L", "Eyes", 0.0f, 1.0f, &expr->eyelidBlinkL);
        add("face.blinkR", "Blink R", "Eyes", 0.0f, 1.0f, &expr->eyelidBlinkR);
        add("gaze.yaw", "Gaze yaw (deg)", "Eyes", -26.0f, 26.0f, &expr->eyeYawDeg);
        add("gaze.pitch", "Gaze pitch (deg)", "Eyes", -16.0f, 16.0f, &expr->eyePitchDeg);
        static const char* kFacs[20] = {"JawDrop", "MouthWide", "SmileL", "SmileR", "Frown", "Pucker", "Funnel", "LipUpperUp", "LipLowerDn",
                                        "LipStretch", "BrowUpIn", "BrowUpOut", "BrowDown", "EyeWide", "Squint", "NoseWrinkle", "CheekPuff",
                                        "MouthPress", "ChinRaise", "Sneer"};
        for (int k = 0; k < 20; ++k) {
            static char ids[20][24], lbls[20][32];
            std::snprintf(ids[k], sizeof(ids[k]), "facs.%d", k);
            std::snprintf(lbls[k], sizeof(lbls[k]), "FACS %s", kFacs[k]);
            add(ids[k], lbls[k], "FACS", 0.0f, 1.0f, &expr->facs[k]);
        }
        static const char* const kAuId[6] = {"au.0", "au.1", "au.2", "au.3", "au.4", "au.5"};
        static const char* const kAuLbl[6] = {"Lip corner L", "Lip corner R", "Cheek raiser L", "Cheek raiser R", "Upper lip raiser", "Lower lip"};
        for (int k = 0; k < 6; ++k) add(kAuId[k], kAuLbl[k], "FACS", 0.0f, 1.5f, &expr->au[k]);
    }
    for (auto& c : ch) c.unit = channelUnit(c.id);   // Phase 20
    return ch;
}

}  // namespace fb
