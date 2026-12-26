#pragma once
// Eyes that keep looking at a point (the viewer): each eye aims at it from its own centre, so near points converge. The aim
// is written to the ordinary gaze controls of the face, which stay editable, keyable and exportable; switching it off puts
// back the gaze from before.
#include "AnatomyController.hpp"

#include <algorithm>
#include <cmath>

namespace fb {

struct GazeAngles { float yaw = 0.0f, pitch = 0.0f; bool seen = false; };   // degrees; + = the character's left, up

// head space: +x the character's left, +y up, +z out of the face
inline GazeAngles gazeAt(const glm::vec3& eye, const glm::vec3& target) {
    const glm::vec3 d = target - eye;
    GazeAngles g;
    g.yaw = glm::degrees(std::atan2(d.x, d.z));
    g.pitch = glm::degrees(std::atan2(d.y, std::sqrt(d.x * d.x + d.z * d.z)));
    g.seen = std::abs(g.yaw) < 70.0f && std::abs(g.pitch) < 55.0f;   // beyond that a person looks ahead again
    return g;
}

class GazeTarget {
public:
    // true when the gaze changed enough to show. Eyes jump rather than glide, so the follow is quick
    bool step(bool on, ExpressionParams& e, const glm::vec3& left, const glm::vec3& right, const glm::vec3& targetHead, float dt) {
        float* v[6] = {&e.eyeYawDeg, &e.eyePitchDeg, &e.rigx[kRxEyeTurnL], &e.rigx[kRxEyeTurnR], &e.rigx[kRxEyeLiftL], &e.rigx[kRxEyeLiftR]};
        if (!on) {
            if (!was_) return false;
            was_ = false;
            for (int i = 0; i < 6; ++i) *v[i] = saved_[i];
            return true;
        }
        if (!was_) {
            was_ = true;
            for (int i = 0; i < 6; ++i) { saved_[i] = *v[i]; cur_[i] = *v[i]; }
        }
        float want[6] = {};
        const GazeAngles m = gazeAt(0.5f * (left + right), targetHead);
        if (m.seen) {
            want[0] = std::clamp(m.yaw, -24.0f, 24.0f);
            want[1] = std::clamp(m.pitch, -16.0f, 16.0f);
            const GazeAngles l = gazeAt(left, targetHead), r = gazeAt(right, targetHead);
            want[2] = std::clamp((l.yaw - m.yaw) / 20.0f, -0.6f, 0.6f);   // the single-eye controls span 20 degrees
            want[3] = std::clamp((r.yaw - m.yaw) / 20.0f, -0.6f, 0.6f);
        }
        const float k = 1.0f - std::exp(-std::max(dt, 0.0f) / 0.07f);
        bool changed = false;
        for (int i = 0; i < 6; ++i) {
            const float unit = i < 2 ? 1.0f : 20.0f, d = (want[i] - cur_[i]) * unit;
            cur_[i] = std::abs(d) < 0.3f ? want[i] : cur_[i] + (want[i] - cur_[i]) * k;
            if (std::abs(cur_[i] - *v[i]) * unit > (cur_[i] == want[i] ? 0.02f : 0.25f)) changed = true;
        }
        if (changed) for (int i = 0; i < 6; ++i) *v[i] = cur_[i];
        return changed;
    }

private:
    bool was_ = false;
    float saved_[6] = {}, cur_[6] = {};
};

}  // namespace fb
