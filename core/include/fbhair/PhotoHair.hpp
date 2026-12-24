#pragma once
// Hair measured on photographs (pipeline/photo_hair.py), as a map over directions from the head centre.
//
// The map refines a parametric style, it does not replace it: hairline, outer hair surface, relative length, combing direction
// and density each carry a confidence, and where the photos saw nothing the style decides alone. It travels inside
// StyleSpec as text, so projects, undo and the groom cache need no extra file; StyleSpec::photoHairStrength blends it out.
//
// Text: "ccph1:" + base64 of { float32 centre[3]; uint8 value[kCh][kEl][kAz] }. Azimuth 0 = face, +90 = +x, wraps around;
// elevation -90 .. 90. Same convention as HeadModel::toSph.

#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace fbh {

struct PhotoHair {
    static constexpr int kAz = 90, kEl = 46, kCh = 8;
    static constexpr float kStep = 4.0f;            // degrees per cell
    enum Channel { Hairline, HairlineW, Height, HeightW, LengthK, FlowE, FlowN, Density };

    struct Sample {
        float hairline = 0.0f, hairlineW = 0.0f;    // m inside the photographed hairline; confidence
        float height = 0.0f, heightW = 0.0f;        // m from the scalp to the outer hair surface; confidence
        float lengthK = 1.0f;                       // length relative to the style's own length field
        glm::vec3 flow{0.0f};                       // combing direction, tangent to the sphere; length = confidence
        float density = 1.0f;
    };

    glm::vec3 centre{0.0f};
    float strength = 1.0f;
    std::vector<uint8_t> v;

    bool valid() const { return v.size() == size_t(kCh) * kEl * kAz && strength > 0.0f; }

    static PhotoHair decode(const std::string& text, float strength) {
        PhotoHair h;
        static const char kTag[] = "ccph1:";
        if (text.compare(0, 6, kTag) != 0) return h;
        std::vector<uint8_t> raw;
        raw.reserve(text.size() * 3 / 4);
        uint32_t acc = 0; int bits = 0;
        for (size_t i = 6; i < text.size(); ++i) {
            const char c = text[i];
            int d = c >= 'A' && c <= 'Z' ? c - 'A' : c >= 'a' && c <= 'z' ? c - 'a' + 26 : c >= '0' && c <= '9' ? c - '0' + 52
                  : c == '+' ? 62 : c == '/' ? 63 : -1;
            if (d < 0) { if (c == '=') break; return h; }
            acc = (acc << 6) | uint32_t(d); bits += 6;
            if (bits >= 8) { bits -= 8; raw.push_back(uint8_t((acc >> bits) & 0xff)); }
        }
        const size_t n = size_t(kCh) * kEl * kAz;
        if (raw.size() != n + 12) return h;
        std::memcpy(&h.centre[0], raw.data(), 12);
        if (!std::isfinite(h.centre.x + h.centre.y + h.centre.z)) return h;
        h.v.assign(raw.begin() + 12, raw.end());
        h.strength = glm::clamp(strength, 0.0f, 1.0f);
        return h;
    }

    Sample at(const glm::vec3& p) const {
        const glm::vec3 d = glm::normalize(p - centre);
        const float az = glm::degrees(std::atan2(d.x, d.z)), el = glm::degrees(std::asin(glm::clamp(d.y, -1.0f, 1.0f)));
        float fx = (az + 180.0f) / kStep, fy = (el + 90.0f) / kStep;
        const int y0 = std::clamp(int(fy), 0, kEl - 2), xi = int(std::floor(fx));
        fx -= float(xi); fy = glm::clamp(fy - float(y0), 0.0f, 1.0f);
        const int x0 = ((xi % kAz) + kAz) % kAz, x1 = (x0 + 1) % kAz;
        const float w[4] = {(1 - fx) * (1 - fy), fx * (1 - fy), (1 - fx) * fy, fx * fy};
        const size_t c[4] = {size_t(y0) * kAz + x0, size_t(y0) * kAz + x1, size_t(y0 + 1) * kAz + x0, size_t(y0 + 1) * kAz + x1};
        auto get = [&](Channel ch) {
            const uint8_t* q = v.data() + size_t(ch) * kEl * kAz;
            return w[0] * q[c[0]] + w[1] * q[c[1]] + w[2] * q[c[2]] + w[3] * q[c[3]];
        };
        Sample s;
        s.hairline = (get(Hairline) - 128.0f) * 0.5e-3f;
        s.hairlineW = get(HairlineW) / 255.0f * strength;
        s.height = get(Height) * 0.4e-3f;
        s.heightW = get(HeightW) / 255.0f * strength;
        s.lengthK = std::exp2((get(LengthK) - 128.0f) / 32.0f * strength);
        const float cr = std::sqrt(std::max(1e-6f, d.x * d.x + d.z * d.z));
        const glm::vec3 east(d.z / cr, 0.0f, -d.x / cr), north = glm::cross(d, east);
        s.flow = (east * ((get(FlowE) - 128.0f) / 127.0f) + north * ((get(FlowN) - 128.0f) / 127.0f)) * strength;
        s.density = 1.0f + (get(Density) / 255.0f - 1.0f) * strength;
        return s;
    }
};

}  // namespace fbh
