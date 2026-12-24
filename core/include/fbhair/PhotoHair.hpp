#pragma once
// Hair measured on photographs (pipeline/photo_hair.py), as a map over directions from the head centre.
//
// The map refines a parametric style, it does not replace it: hairline, outer hair surface, relative length, combing direction
// and density each carry a confidence, and where the photos saw nothing the style decides alone. It travels inside
// StyleSpec as text, so projects, undo and the groom cache need no extra file; StyleSpec::photoHairStrength blends it out.
//
// Text: "ccph1:" + base64 of { float32 centre[3]; uint8 value[kCh][kEl][kAz] }; "ccph2:" has kTint more channels, the
// absorption (rgb) relative to the style's pigment, so grey temples or lighter lengths survive a change of hair colour; "ccph3:" is
// ccph2 followed by uint8 outline[4][kRow], the outline of hanging hair at kRow heights (see Outline). Azimuth 0 = face, +90 = +x, wraps around;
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
    static constexpr int kAz = 90, kEl = 46, kCh = 8, kTint = 3;
    static constexpr float kStep = 4.0f;            // degrees per cell
    static constexpr int kSide = 4;                 // outline sides: -x, +x, back, front
    static constexpr int kRow = 32;                 // outline rows, 1 cm apart, the first 6 cm above the centre
    enum Channel { Hairline, HairlineW, Height, HeightW, LengthK, FlowE, FlowN, Density, TintR };

    struct Sample {
        float hairline = 0.0f, hairlineW = 0.0f;    // m inside the photographed hairline; confidence
        float height = 0.0f, heightW = 0.0f;        // m from the scalp to the outer hair surface; confidence
        float lengthK = 1.0f;                       // length relative to the style's own length field
        glm::vec3 flow{0.0f};                       // combing direction, tangent to the sphere; length = confidence
        float density = 1.0f;                       // 0 = the photos show that no hair comes here (below the hem)
    };

    glm::vec3 centre{0.0f};
    float strength = 1.0f;
    std::vector<uint8_t> v;

    bool valid() const { return v.size() >= size_t(kCh) * kEl * kAz && strength > 0.0f; }

    static PhotoHair decode(const std::string& text, float strength) {
        PhotoHair h;
        const bool rows = text.compare(0, 6, "ccph3:") == 0, tint = rows || text.compare(0, 6, "ccph2:") == 0;
        if (!tint && text.compare(0, 6, "ccph1:") != 0) return h;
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
        const size_t n = size_t(kCh + (tint ? kTint : 0)) * kEl * kAz + (rows ? kSide * kRow : 0);
        if (raw.size() != n + 12) return h;
        std::memcpy(&h.centre[0], raw.data(), 12);
        if (!std::isfinite(h.centre.x + h.centre.y + h.centre.z)) return h;
        h.v.assign(raw.begin() + 12, raw.end());
        h.strength = glm::clamp(strength, 0.0f, 1.0f);
        return h;
    }

    // how far hanging hair reaches at the height of p: sideways on both sides, to the back and to the front, metres from the centre.
    // Values are 1.5 mm steps around 128; 0 = not known, 1 = the photos show no hair this low
    struct Outline { bool x = false, back = false, front = false, none = false; float lo = 0.0f, hi = 0.0f, zlo = 0.0f, zhi = 0.0f; };
    Outline outline(const glm::vec3& p) const {
        Outline o;
        const size_t at = size_t(kCh + kTint) * kEl * kAz;
        if (!valid() || v.size() != at + kSide * kRow || strength < 0.5f) return o;
        const float f = (centre.y + 0.06f - p.y) * 100.0f;
        if (f < 0.0f || f > float(kRow - 1)) return o;
        const int i = std::min(int(f), kRow - 2);
        const float w = f - float(i);
        const uint8_t* q = v.data() + at;
        o.none = q[w < 0.5f ? i : i + 1] == 1;
        auto two = [&](int k, float& out) {
            const uint8_t a = q[k * kRow + i], b = q[k * kRow + i + 1];
            if (a < 2 || b < 2) return false;
            out = ((1.0f - w) * float(a) + w * float(b) - 128.0f) * 1.5e-3f;
            return true;
        };
        o.x = two(0, o.lo) && two(1, o.hi);
        o.back = two(2, o.zlo);
        o.front = two(3, o.zhi);
        return o;
    }

    // bilinear weights and cells of the direction of p
    struct Cell { float w[4]; size_t c[4]; glm::vec3 d; };
    Cell cell(const glm::vec3& p) const {
        const glm::vec3 d = glm::normalize(p - centre);
        const float az = glm::degrees(std::atan2(d.x, d.z)), el = glm::degrees(std::asin(glm::clamp(d.y, -1.0f, 1.0f)));
        float fx = (az + 180.0f) / kStep, fy = (el + 90.0f) / kStep;
        const int y0 = std::clamp(int(fy), 0, kEl - 2), xi = int(std::floor(fx));
        fx -= float(xi); fy = glm::clamp(fy - float(y0), 0.0f, 1.0f);
        const int x0 = ((xi % kAz) + kAz) % kAz, x1 = (x0 + 1) % kAz;
        return {{(1 - fx) * (1 - fy), fx * (1 - fy), (1 - fx) * fy, fx * fy},
                {size_t(y0) * kAz + x0, size_t(y0) * kAz + x1, size_t(y0 + 1) * kAz + x0, size_t(y0 + 1) * kAz + x1}, d};
    }
    float get(const Cell& k, int ch) const {
        const uint8_t* q = v.data() + size_t(ch) * kEl * kAz;
        return k.w[0] * q[k.c[0]] + k.w[1] * q[k.c[1]] + k.w[2] * q[k.c[2]] + k.w[3] * q[k.c[3]];
    }

    // absorption relative to the style's pigment at the direction of p (1 without a colour map)
    glm::vec3 tint(const glm::vec3& p) const {
        if (!valid() || v.size() < size_t(kCh + kTint) * kEl * kAz) return glm::vec3(1.0f);
        const Cell k = cell(p);
        glm::vec3 t;
        for (int i = 0; i < kTint; ++i) t[i] = std::exp2((get(k, TintR + i) - 128.0f) / 64.0f * strength);
        return t;
    }

    Sample at(const glm::vec3& p) const {
        const Cell k = cell(p);
        const glm::vec3& d = k.d;
        auto get = [&](Channel ch) { return this->get(k, ch); };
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
