#pragma once
// Bone lengths and soft-tissue shapes of the body, beyond the ten SMPL shape numbers and the regional morphs: displacement
// fields on the rest body read from assets/body/proportions.bin (tools/body_proportions.py, from GNM Body, Apache 2.0).
// Unlike the regional morphs they move the joints too, so a longer thigh really has its knee further down.
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

namespace fb {

constexpr int kProportions = 14;
struct ProportionDef { const char* id; const char* label; const char* tip; };

inline const std::array<ProportionDef, kProportions>& proportionDefs() {
    static const std::array<ProportionDef, kProportions> d{{
        {"torso_length", "Torso length", "Hips to neck"}, {"neck_length", "Neck length", "Neck and base of the skull"},
        {"shoulder_width", "Shoulder width", "Bone width, not muscle"}, {"upper_arm_length", "Upper arm length", "Shoulder to elbow"},
        {"forearm_length", "Forearm length", "Elbow to wrist"}, {"hand_size", "Hand size", "All finger bones"},
        {"hip_width", "Hip width", "Distance of the hip joints"}, {"thigh_length", "Thigh length", "Hip to knee"},
        {"shin_length", "Shin length", "Knee to ankle"}, {"foot_length", "Foot length", "Ankle to toes"},
        {"body_fat", "Lean / full", "Fat under the skin of the whole body"}, {"build", "Flat / curvy", "Chest, waist and hips together"},
        {"weight_high", "Pear / apple", "Weight on the hips, or on the belly and chest"}, {"curves", "Waist to hip curve", "How far the waist draws in"}}};
    return d;
}
constexpr float kProportionRange = 3.0f;   // standard deviations of real people

inline int proportionIndex(const std::string& id) {
    for (int i = 0; i < kProportions; ++i) if (id == proportionDefs()[size_t(i)].id) return i;
    return -1;
}

inline float halfToFloat(uint16_t h) {
    const int e = (h >> 10) & 31, m = h & 1023;
    const float v = e == 0 ? std::ldexp(float(m), -24) : std::ldexp(float(m | 1024), e - 25);
    return (h & 0x8000) ? -v : v;
}

class BodyProportions {
public:
    // jointReg: joints x verts; false when the file is missing or of another body (the sliders then do nothing)
    bool load(const std::string& path, int verts, int joints, const std::vector<float>& jointReg) {
        std::ifstream f(path, std::ios::binary);
        char magic[6] = {0};
        int32_t n = 0, nv = 0;
        if (!f.read(magic, 6) || std::memcmp(magic, "CCBP1", 6) != 0 || !f.read(reinterpret_cast<char*>(&n), 4) || !f.read(reinterpret_cast<char*>(&nv), 4) || nv != verts || n < 1 || n > 256) return false;
        std::vector<uint16_t> raw(size_t(verts) * 3);
        int found = 0;
        for (int k = 0; k < n; ++k) {
            char id[25] = {0};
            if (!f.read(id, 24) || !f.read(reinterpret_cast<char*>(raw.data()), std::streamsize(raw.size() * 2))) return false;
            const int i = proportionIndex(id);
            if (i < 0) continue;
            auto& v = field_[size_t(i)];
            v.resize(raw.size());
            for (size_t q = 0; q < raw.size(); ++q) v[q] = halfToFloat(raw[q]);
            auto& j = joint_[size_t(i)];
            j.assign(size_t(joints) * 3, 0.0f);
            for (int a = 0; a < joints; ++a)
                for (int b = 0; b < verts; ++b)
                    if (const float w = jointReg[size_t(a) * size_t(verts) + size_t(b)]; w != 0.0f)
                        for (int c = 0; c < 3; ++c) j[size_t(a) * 3 + size_t(c)] += w * v[size_t(b) * 3 + size_t(c)];
            ++found;
        }
        ready_ = found == kProportions;
        return ready_;
    }
    bool ready() const { return ready_; }
    void apply(const float* amount, std::vector<float>& verts, std::vector<float>& joints) const {
        if (!ready_) return;
        for (int i = 0; i < kProportions; ++i) {
            const float a = amount[i];
            if (std::abs(a) < 1e-4f || field_[size_t(i)].size() != verts.size() || joint_[size_t(i)].size() != joints.size()) continue;
            for (size_t q = 0; q < verts.size(); ++q) verts[q] += a * field_[size_t(i)][q];
            for (size_t q = 0; q < joints.size(); ++q) joints[q] += a * joint_[size_t(i)][q];
        }
    }

private:
    std::array<std::vector<float>, kProportions> field_, joint_;
    bool ready_ = false;
};

}  // namespace fb
