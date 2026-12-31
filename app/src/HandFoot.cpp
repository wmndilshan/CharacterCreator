#include "HandFoot.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <queue>

namespace fb {

namespace {
float ss(float a, float b, float x) { const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f); return t * t * (3.0f - 2.0f * t); }
glm::vec3 at(const std::vector<float>& v, uint32_t i) { return {v[size_t(i) * 3], v[size_t(i) * 3 + 1], v[size_t(i) * 3 + 2]}; }
void put(std::vector<float>& v, uint32_t i, const glm::vec3& p) { v[size_t(i) * 3] = p.x; v[size_t(i) * 3 + 1] = p.y; v[size_t(i) * 3 + 2] = p.z; }
glm::vec3 unit(const glm::vec3& a) { const float l = glm::length(a); return l > 1e-9f ? a / l : glm::vec3(1, 0, 0); }
// rotation by angle (rad) that turns `from` towards `to`
glm::mat3 toward(const glm::vec3& from, const glm::vec3& to, float a) {
    const glm::vec3 k = unit(glm::cross(from, to));
    const float c = std::cos(a), s = std::sin(a), t = 1.0f - c;
    return glm::mat3(glm::vec3(t * k.x * k.x + c, t * k.x * k.y + s * k.z, t * k.x * k.z - s * k.y),
                     glm::vec3(t * k.x * k.y - s * k.z, t * k.y * k.y + c, t * k.y * k.z + s * k.x),
                     glm::vec3(t * k.x * k.z + s * k.y, t * k.y * k.z - s * k.x, t * k.z * k.z + c));
}
constexpr float kRad = 0.01745329252f;

// sections of a digit in metres of surface distance from its tip: end joint, middle joint, last clean section before the
// web, and the knuckle itself (inside the palm)
struct Cut { uint32_t tip[2]; float end, middle, web, knuckle; };
constexpr Cut kHand[kDigits] = {{{2746, 6191}, 0.030f, 0.056f, 0.062f, 0.096f}, {{2319, 5782}, 0.026f, 0.048f, 0.070f, 0.093f},
                                {{2445, 5905}, 0.027f, 0.053f, 0.074f, 0.098f}, {{2556, 6016}, 0.026f, 0.050f, 0.068f, 0.093f},
                                {{2673, 6133}, 0.021f, 0.038f, 0.050f, 0.073f}};
constexpr Cut kFoot[kDigits] = {{{3216, 6618}, 0.016f, 0.024f, 0.028f, 0.055f}, {{3219, 6619}, 0.011f, 0.017f, 0.021f, 0.046f},
                                {{3214, 6612}, 0.010f, 0.015f, 0.018f, 0.042f}, {{3227, 6627}, 0.010f, 0.014f, 0.017f, 0.040f},
                                {{3223, 6623}, 0.009f, 0.013f, 0.016f, 0.036f}};
// degrees per joint at curl = 1
constexpr float kFlexHand[kDigits][3] = {{38, 46, 62}, {82, 102, 66}, {86, 104, 68}, {88, 104, 68}, {90, 100, 66}};
constexpr float kFlexFoot[3] = {-12, 46, 40};
constexpr float kLiftFoot[3] = {46, 8, 4};    // curl below zero lifts the toes from the knuckle
}  // namespace

const std::vector<LimbField<HandShape>>& handFields() {
    using H = HandShape;
    static const std::vector<LimbField<H>> f = {
        {"size_pct", "Overall size", -20, 20, "%", "Shape", &H::sizePct, "The whole hand from the wrist"},
        {"palm_width_pct", "Palm width", -18, 22, "%", "Shape", &H::palmWidthPct, "Across the knuckles"},
        {"palm_thickness_pct", "Palm thickness", -18, 25, "%", "Shape", &H::palmThicknessPct, "Back of the hand to the palm"},
        {"finger_length_pct", "Finger length", -20, 28, "%", "Shape", &H::fingerLengthPct, "The four fingers"},
        {"thumb_length_pct", "Thumb length", -20, 28, "%", "Shape", &H::thumbLengthPct, ""},
        {"finger_width_pct", "Finger thickness", -25, 35, "%", "Shape", &H::fingerWidthPct, "Slim to strong fingers"},
        {"tip_taper", "Tip taper", -1, 1, "", "Shape", &H::tipTaper, "Pointed (+) or blunt (-) finger ends"},
        {"knuckle_mm", "Knuckle height", -1, 4, "mm", "Shape", &H::knuckleMm, "Knuckles on the back of the hand"},
        {"joint_mm", "Joint thickness", -1, 2.5f, "mm", "Shape", &H::jointMm, "Finger joints thicker than the bones between"},
        {"knuckle_crease", "Joint creases", 0, 1.5f, "", "Surface", &H::knuckleCrease, "Skin folds over the finger joints"},
        {"knuckle_tone", "Knuckle colour", 0, 1, "", "Surface", &H::knuckleTone, "Knuckles redder and darker than the skin around"},
        {"knuckle_sheen", "Knuckle sheen", 0, 1, "", "Surface", &H::knuckleSheen, "Stretched skin shines"},
        {"tendons", "Tendons", 0, 1.5f, "", "Surface", &H::tendons, "Cords on the back of the hand"},
        {"tendon_response", "Tendon response", 0, 1, "", "Surface", &H::tendonResponse, "Stretched or bent fingers bring the cords out"},
        {"veins", "Veins", 0, 1.5f, "", "Surface", &H::veins, "Veins on the back of the hand"}};
    return f;
}

const std::vector<LimbField<FootShape>>& footFields() {
    using F = FootShape;
    static const std::vector<LimbField<F>> f = {
        {"size_pct", "Overall size", -18, 18, "%", "Shape", &F::sizePct, "The whole foot from the ankle"},
        {"width_pct", "Width", -18, 22, "%", "Shape", &F::widthPct, "Across the ball of the foot"},
        {"toe_length_pct", "Toe length", -25, 40, "%", "Shape", &F::toeLengthPct, ""},
        {"toe_width_pct", "Toe thickness", -25, 35, "%", "Shape", &F::toeWidthPct, ""},
        {"big_toe_pct", "Big toe", -25, 35, "%", "Shape", &F::bigToePct, "Length of the big toe alone"},
        {"toe_taper", "Toe taper", -1, 1, "", "Shape", &F::toeTaper, "Pointed (+) or blunt (-) toe tips"},
        {"arch_mm", "Arch", -6, 10, "mm", "Shape", &F::archMm, "Height of the hollow under the inner side"},
        {"instep_mm", "Instep", -6, 10, "mm", "Shape", &F::instepMm, "Height of the top of the foot"},
        {"heel_mm", "Heel", -4, 8, "mm", "Shape", &F::heelMm, "Heel to the back"},
        {"ankle_mm", "Ankle bones", -2, 5, "mm", "Shape", &F::ankleMm, ""},
        {"knuckle_crease", "Joint creases", 0, 1.5f, "", "Surface", &F::knuckleCrease, "Skin folds over the toe joints"},
        {"knuckle_tone", "Joint colour", 0, 1, "", "Surface", &F::knuckleTone, ""},
        {"tendons", "Tendons", 0, 1.5f, "", "Surface", &F::tendons, "Cords on the top of the foot"},
        {"veins", "Veins", 0, 1.5f, "", "Surface", &F::veins, ""}};
    return f;
}

const char* nailShapeId(int s) {
    static const char* n[] = {"round", "square", "oval", "almond", "stiletto", "coffin"};
    return s >= 0 && s < int(NailShape::Count) ? n[s] : "round";
}

const char* digitName(bool foot, int d) {
    static const char* h[] = {"thumb", "index", "middle", "ring", "little"};
    static const char* f[] = {"big", "second", "third", "fourth", "little"};
    return d >= 0 && d < kDigits ? (foot ? f[d] : h[d]) : "";
}

const std::vector<LimbPosePreset>& handPoses() {
    using D = DigitPose;
    static const std::vector<LimbPosePreset> p = {
        {"flat", "Flat", {}},
        {"relaxed", "Relaxed", {{D{0.22f, 2}, D{0.20f, 1}, D{0.27f, 0}, D{0.33f, 0}, D{0.36f, 3}}}},
        {"open", "Spread", {{D{-0.15f, 16}, D{-0.08f, 12}, D{-0.08f, 0}, D{-0.06f, 9}, D{-0.05f, 20}}}},
        {"fist", "Fist", {{D{0.88f, -8}, D{1, -2}, D{1, 0}, D{1, -2}, D{1, -4}}}},
        {"point", "Point", {{D{0.75f, -4}, D{0, 0}, D{0.95f, 0}, D{1, 0}, D{1, -2}}}},
        {"thumbs_up", "Thumb up", {{D{-0.25f, 14}, D{1, 0}, D{1, 0}, D{1, 0}, D{1, -2}}}},
        {"peace", "Peace", {{D{0.85f, -6}, D{0, 10}, D{0, -8}, D{1, 0}, D{1, -2}}}},
        {"ok", "OK", {{D{0.52f, 0, {8, 0, 0}}, D{0.52f, 0, {8, 0, 0}}, D{0.18f, 0}, D{0.10f, 3}, D{0.02f, 10}}}},
        {"pinch", "Pinch", {{D{0.5f, 0, {8, 0, 0}}, D{0.50f, 0, {8, 0, 0}}, D{0.55f, 0}, D{0.62f, 0}, D{0.68f, 0}}}},
        {"grip", "Grip", {{D{0.5f, 6}, D{0.60f, 2}, D{0.62f, 0}, D{0.64f, 0}, D{0.66f, 2}}}},
        {"claw", "Claw", {{D{0.3f, 14, {0, 10, 20}}, D{0.42f, 8, {-38, 12, 14}}, D{0.42f, 0, {-38, 12, 14}}, D{0.42f, 6, {-38, 12, 14}}, D{0.42f, 14, {-38, 12, 14}}}}},
        {"rock", "Horns", {{D{0.85f, -6}, D{0, 3}, D{1, 0}, D{1, 0}, D{0, 8}}}}};
    return p;
}

const std::vector<LimbPosePreset>& footPoses() {
    using D = DigitPose;
    static const std::vector<LimbPosePreset> p = {
        {"flat", "Flat", {}},
        {"relaxed", "Relaxed", {{D{0.08f, 0}, D{0.18f, 0}, D{0.22f, 0}, D{0.24f, 0}, D{0.26f, 0}}}},
        {"curled", "Curled", {{D{0.75f, 0}, D{0.95f, 0}, D{1, 0}, D{1, 0}, D{1, 0}}}},
        {"lifted", "Toes up", {{D{-0.25f, 0}, D{-0.25f, 0}, D{-0.25f, 0}, D{-0.25f, 0}, D{-0.25f, 0}}}},
        {"spread", "Spread", {{D{0, 9}, D{0, 0}, D{0, 5}, D{0, 10}, D{0, 15}}}},
        {"forefoot", "On the ball", {{D{-0.25f, 0, {12, 0, 0}}, D{-0.25f, 0, {12, 0, 0}}, D{-0.25f, 0, {12, 0, 0}}, D{-0.25f, 0, {12, 0, 0}}, D{-0.25f, 0, {12, 0, 0}}}}}};
    return p;
}

// ---- finding the digits ----
void HandFootRig::init(const std::vector<float>& rest, const std::vector<uint16_t>& faces, const std::vector<float>& joints) {
    const size_t nV = rest.size() / 3;
    std::vector<std::vector<uint32_t>> adj(nV);
    for (size_t f = 0; f + 2 < faces.size(); f += 3)
        for (int k = 0; k < 3; ++k) {
            const uint32_t a = faces[f + size_t(k)], b = faces[f + size_t((k + 1) % 3)];
            adj[a].push_back(b);
            adj[b].push_back(a);
        }
    auto geodesic = [&](uint32_t s, float maxD) {
        std::vector<float> d(nV, 1e9f);
        std::priority_queue<std::pair<float, uint32_t>, std::vector<std::pair<float, uint32_t>>, std::greater<>> q;
        d[s] = 0.0f;
        q.push({0.0f, s});
        while (!q.empty()) {
            const auto [x, i] = q.top();
            q.pop();
            if (x > d[i]) continue;
            for (uint32_t j : adj[i]) {
                const float n = x + glm::length(at(rest, i) - at(rest, j));
                if (n < maxD && n < d[j]) { d[j] = n; q.push({n, j}); }
            }
        }
        return d;
    };
    for (int li = 0; li < 4; ++li) {
        Limb& l = limb_[size_t(li)];
        l.foot = li >= 2;
        l.side = li % 2 ? -1.0f : 1.0f;
        setRoot(l, li, joints);
        l.digits.assign(kDigits, {});
        std::vector<std::vector<float>> geo;
        for (int d = 0; d < kDigits; ++d) {
            const Cut& c = l.foot ? kFoot[d] : kHand[d];
            Digit& g = l.digits[size_t(d)];
            g.tip = c.tip[li % 2];
            geo.push_back(geodesic(g.tip, 0.14f));
            const float w = l.foot ? 0.0045f : 0.006f, cut[3] = {c.web, c.middle, c.end};
            for (int k = 0; k < 3; ++k)
                for (uint32_t i = 0; i < nV; ++i) if (std::abs(geo.back()[i] - cut[k]) < w) g.ring[k].push_back(i);
            g.reach = c.knuckle - c.web;
        }
        locateLimb(l, rest);
        // ---- which vertices follow which digit ----
        for (uint32_t i = 0; i < nV; ++i) {
            const glm::vec3 p = at(rest, i);
            if (glm::length(p - l.root) > 0.24f || p.x * l.side < 0.0f) continue;
            int own = -1;
            for (int d = 0; d < kDigits; ++d) if (geo[size_t(d)][i] < (l.foot ? kFoot[d] : kHand[d]).web - 0.004f && (own < 0 || geo[size_t(d)][i] < geo[size_t(own)][i])) own = d;
            if (own >= 0) {
                Digit& g = l.digits[size_t(own)];
                g.v.push_back(i); g.m.push_back(1.0f); g.shaft.push_back(1);
                continue;
            }
            // web and palm: shared by the rays next to it, fading out behind the knuckles
            float w[kDigits], sum = 1e-6f;
            for (int d = 0; d < kDigits; ++d) {
                const Digit& g = l.digits[size_t(d)];
                const glm::vec3 a = unit(g.q[1] - g.q[0]);
                const float t = glm::dot(p - g.q[0], a), lat = glm::length(p - g.q[0] - a * t);
                const float s = l.foot ? 0.0075f : (d == 0 ? 0.017f : 0.0105f);
                const float ahead = d == 0 && !l.foot ? ss(-0.012f, 0.028f, t) : ss(l.foot ? -0.010f : -0.012f, l.foot ? 0.012f : 0.014f, t);
                w[d] = std::exp(-lat * lat / (2.0f * s * s)) * ahead * (t > glm::length(g.q[1] - g.q[0]) + 0.03f ? 0.0f : 1.0f);
                sum += std::exp(-lat * lat / (2.0f * s * s));
            }
            for (int d = 0; d < kDigits; ++d) {
                const float m = w[d] / std::max(sum, 0.25f);
                if (m < 0.01f) continue;
                Digit& g = l.digits[size_t(d)];
                g.v.push_back(i); g.m.push_back(m); g.shaft.push_back(0);
            }
        }
        // even the shares out over the mesh so no single vertex of the web is left behind
        std::vector<std::array<float, kDigits>> m(nV);
        std::vector<uint8_t> fixed(nV, 0), in(nV, 0);
        for (int d = 0; d < kDigits; ++d)
            for (size_t k = 0; k < l.digits[size_t(d)].v.size(); ++k) {
                const uint32_t i = l.digits[size_t(d)].v[k];
                m[i][size_t(d)] = l.digits[size_t(d)].m[k];
                in[i] = 1;
                if (l.digits[size_t(d)].shaft[k]) fixed[i] = 1;
            }
        for (int it = 0; it < 3; ++it) {
            const auto o = m;
            for (uint32_t i = 0; i < nV; ++i) {
                if (!in[i] || fixed[i]) continue;
                for (int d = 0; d < kDigits; ++d) {
                    float s = 0.0f;
                    for (uint32_t j : adj[i]) s += o[j][size_t(d)];
                    m[i][size_t(d)] = 0.5f * o[i][size_t(d)] + 0.5f * s / float(std::max<size_t>(adj[i].size(), 1));
                }
            }
        }
        for (int d = 0; d < kDigits; ++d) {
            Digit& g = l.digits[size_t(d)];
            g.v.clear(); g.m.clear(); g.shaft.clear();
            for (uint32_t i = 0; i < nV; ++i) if (in[i] && m[i][size_t(d)] > 0.008f) { g.v.push_back(i); g.m.push_back(m[i][size_t(d)]); g.shaft.push_back(fixed[i]); }
        }
    }
    slot_.assign(nV, -1);
    touched_.clear();
    for (const Limb& l : limb_) for (const Digit& g : l.digits) for (uint32_t i : g.v) if (slot_[i] < 0) { slot_[i] = int32_t(touched_.size()); touched_.push_back(i); }
}

void HandFootRig::locateLimb(Limb& l, const std::vector<float>& v) const {
    for (size_t d = 0; d < l.digits.size(); ++d) {
        Digit& g = l.digits[d];
        glm::vec3 c[3];
        for (int k = 0; k < 3; ++k) {
            glm::vec3 lo(1e9f), hi(-1e9f);
            for (uint32_t i : g.ring[k]) { lo = glm::min(lo, at(v, i)); hi = glm::max(hi, at(v, i)); }
            c[k] = 0.5f * (lo + hi);
        }
        g.q[3] = at(v, g.tip);
        g.q[2] = c[2];
        g.q[1] = c[1];
        if (!l.foot && d == 0) {   // the thumb turns from its root next to the wrist
            g.q[0] = glm::mix(c[0], l.root, 0.52f);
            g.q[0].y -= 0.004f;
        } else {
            g.q[0] = c[0] + unit(c[0] - c[2]) * g.reach;
        }
    }
}

void HandFootRig::setRoot(Limb& l, int li, const std::vector<float>& J) {
    const size_t j = size_t(l.foot ? 7 + li % 2 : 20 + li % 2) * 3;
    l.root = glm::vec3(J[j], J[j + 1], J[j + 2]);
}

void HandFootRig::locate(const std::vector<float>& v, const std::vector<float>& J) {
    for (int i = 0; i < 4; ++i) { setRoot(limb_[size_t(i)], i, J); locateLimb(limb_[size_t(i)], v); }
}

// the direction the digit bends to
glm::vec3 HandFootRig::palm(const Limb& l, int digit, int joint, const glm::vec3& dir) {
    glm::vec3 p(0.0f, -1.0f, 0.0f);
    if (!l.foot && digit == 0) p = joint == 0 ? glm::vec3(0.0f, -0.80f, -0.60f) : glm::vec3(l.side * 0.30f, -0.42f, -0.85f);
    return unit(p - dir * glm::dot(p, dir));
}

// ---- shape ----
void HandFootRig::applyShape(std::vector<float>& v, const std::vector<float>& joints, const HandFootState& s) const {
    if (!ready()) return;
    const HandShape h0;
    const FootShape f0;
    for (int li = 0; li < 4; ++li) {
        Limb l = limb_[size_t(li)];
        const HandShape& h = s.hand[size_t(li % 2)];
        const FootShape& f = s.foot[size_t(li % 2)];
        float change = 0.0f;
        if (!l.foot) { for (const auto& x : handFields()) if (x.group[0] == 'S' && x.group[1] == 'h') change += std::abs(h.*x.ptr - h0.*x.ptr); }
        else for (const auto& x : footFields()) if (x.group[0] == 'S' && x.group[1] == 'h') change += std::abs(f.*x.ptr - f0.*x.ptr);
        if (change < 1e-5f) continue;
        setRoot(l, li, joints);
        locateLimb(l, v);
        const std::vector<float> src = v;
        // digits: longer or shorter from the knuckle, thicker around their own axis
        for (int d = 0; d < kDigits; ++d) {
            const Digit& g = l.digits[size_t(d)];
            const float len = l.foot ? (1.0f + 0.01f * f.toeLengthPct) * (d == 0 ? 1.0f + 0.01f * f.bigToePct : 1.0f)
                                     : 1.0f + 0.01f * (d == 0 ? h.thumbLengthPct : h.fingerLengthPct);
            const float wid = 1.0f + 0.01f * (l.foot ? f.toeWidthPct : h.fingerWidthPct), taper = l.foot ? f.toeTaper : h.tipTaper;
            const float jt = l.foot ? 0.0f : h.jointMm * 1e-3f;
            float seg[3], total = 0.0f;
            for (int k = 0; k < 3; ++k) { seg[k] = glm::length(g.q[k + 1] - g.q[k]); total += seg[k]; }
            for (size_t k = 0; k < g.v.size(); ++k) {
                const uint32_t i = g.v[k];
                const glm::vec3 p = at(src, i);
                // nearest point of the bone line
                float best = 1e9f, arc = 0.0f, run = 0.0f;
                glm::vec3 c = g.q[0];
                for (int b = 0; b < 3; ++b) {
                    const glm::vec3 a = (g.q[b + 1] - g.q[b]) / std::max(seg[b], 1e-6f);
                    const float t = std::clamp(glm::dot(p - g.q[b], a), 0.0f, seg[b]);
                    const glm::vec3 e = g.q[b] + a * t;
                    const float dd = glm::length(p - e);
                    if (dd < best) { best = dd; c = e; arc = run + t; }
                    run += seg[b];
                }
                const float along = arc / std::max(total, 1e-6f), on = g.m[k] * ss(0.05f, l.foot ? 0.35f : 0.42f, along);
                const float tip = ss(0.62f, 1.0f, along);
                float r = 1.0f + (wid - 1.0f) * on - 0.22f * taper * tip * g.m[k];
                if (jt != 0.0f && best > 1e-5f)
                    for (int b = 1; b < 3; ++b) { const float q = arc - (b == 1 ? seg[0] : seg[0] + seg[1]); r += g.m[k] * jt * std::exp(-q * q / (2.0f * 0.0042f * 0.0042f)) / best; }
                const glm::vec3 c2 = g.q[0] + (c - g.q[0]) * (1.0f + (len - 1.0f) * g.m[k]);
                put(v, i, at(v, i) + (c2 + (p - c) * r - p));
            }
        }
        if (!l.foot) {
            const glm::vec3 dir = unit(l.digits[2].q[0] - l.root);   // wrist to the middle knuckle
            const float palmLen = glm::length(l.digits[2].q[0] - l.root);
            const glm::vec3 up = unit(glm::vec3(0, 1, 0) - dir * dir.y), lat = glm::cross(dir, up);
            for (size_t n = 0; n < v.size() / 3; ++n) {
                const uint32_t i = uint32_t(n);
                glm::vec3 p = at(v, i);
                const glm::vec3 r0 = p - l.root;
                if (glm::length(r0) > 0.27f || p.x * l.side < 0.0f) continue;
                const float t = glm::dot(r0, dir);
                if (t < -0.012f) continue;
                const float grow = ss(-0.010f, 0.030f, t), palmW = ss(0.0f, 0.75f * palmLen, t), palmT = ss(0.0f, 0.5f * palmLen, t) * (1.0f - ss(0.9f * palmLen, 1.25f * palmLen, t));
                glm::vec3 q = p;
                q += lat * (glm::dot(r0, lat) * 0.01f * h.palmWidthPct * palmW);
                q += up * (glm::dot(r0, up) * 0.01f * h.palmThicknessPct * palmT);
                if (h.knuckleMm != 0.0f)
                    for (int d = 1; d < kDigits; ++d) {
                        const glm::vec3 e = at(src, i) - l.digits[size_t(d)].q[0];
                        const float el = glm::dot(e, lat), et = glm::dot(e, dir);
                        q += up * (h.knuckleMm * 1e-3f * ss(-0.001f, 0.006f, glm::dot(e, up)) * std::exp(-(el * el + 0.7f * et * et) / (2.0f * 0.0062f * 0.0062f)));
                    }
                put(v, i, l.root + (q - l.root) * (1.0f + 0.01f * h.sizePct * grow));
            }
        } else {
            const glm::vec3 ball = 0.5f * (l.digits[0].q[0] + l.digits[4].q[0]);
            float sole = 1e9f, heelZ = 1e9f;
            for (size_t n = 0; n < v.size() / 3; ++n) {
                const glm::vec3 p = at(src, uint32_t(n));
                if (glm::length(p - l.root) < 0.24f && p.x * l.side > 0.0f && p.y < l.root.y + 0.03f) { sole = std::min(sole, p.y); heelZ = std::min(heelZ, p.z); }
            }
            const float inner = l.digits[0].q[0].x;
            for (size_t n = 0; n < v.size() / 3; ++n) {
                const uint32_t i = uint32_t(n);
                const glm::vec3 p = at(v, i), o = at(src, i);
                if (glm::length(o - l.root) > 0.26f || o.x * l.side < 0.0f || o.y > l.root.y + 0.05f) continue;
                const float down = 1.0f - ss(l.root.y - 0.02f, l.root.y + 0.045f, o.y);
                glm::vec3 q = p;
                q.x += (p.x - ball.x) * 0.01f * f.widthPct * down * ss(l.root.z - 0.02f, ball.z, o.z);
                const float mid = std::exp(-std::pow((o.z - 0.5f * (l.root.z + ball.z) - 0.005f) / 0.034f, 2.0f));
                const float in = 1.0f - ss(0.0f, 0.045f, (o.x - inner) * l.side);           // the arch is on the inner side
                q.y += f.archMm * 1e-3f * mid * in * (1.0f - ss(sole + 0.012f, sole + 0.040f, o.y));
                q.y += f.instepMm * 1e-3f * mid * ss(sole + 0.030f, sole + 0.060f, o.y) * down;
                q.z -= f.heelMm * 1e-3f * (1.0f - ss(heelZ + 0.005f, heelZ + 0.040f, o.z)) * (1.0f - ss(sole + 0.02f, sole + 0.06f, o.y));
                const float ay = o.y - l.root.y, az = o.z - l.root.z;
                q.x += (o.x > l.root.x ? 1.0f : -1.0f) * f.ankleMm * 1e-3f * std::exp(-(ay * ay + az * az) / (2.0f * 0.013f * 0.013f)) * ss(0.012f, 0.026f, std::abs(o.x - l.root.x));
                const float k = 0.01f * f.sizePct * down;
                q.x += (q.x - l.root.x) * k; q.z += (q.z - l.root.z) * k; q.y += (q.y - sole) * k;   // stays on the floor
                put(v, i, q);
            }
        }
    }
}

// ---- pose ----
bool HandFootRig::posed(const HandFootState& s) const {
    if (!ready()) return false;
    for (int side = 0; side < 2; ++side)
        for (const LimbPose* p : {&s.fingers[size_t(side)], &s.toes[size_t(side)]})
            for (const DigitPose& d : *p) if (d.curl != 0.0f || d.spread != 0.0f || d.bend[0] != 0.0f || d.bend[1] != 0.0f || d.bend[2] != 0.0f) return true;
    return false;
}

void HandFootRig::applyPose(std::vector<float>& v, const HandFootState& s, std::vector<glm::mat3>& rot) const {
    rot.assign(touched_.size(), glm::mat3(1.0f));
    if (!ready()) return;
    std::vector<glm::vec3> move(touched_.size(), glm::vec3(0.0f));
    std::vector<float> lead(touched_.size(), 0.0f);
    for (int li = 0; li < 4; ++li) {
        const Limb& l = limb_[size_t(li)];
        const LimbPose& P = l.foot ? s.toes[size_t(li % 2)] : s.fingers[size_t(li % 2)];
        for (int d = 0; d < kDigits; ++d) {
            const DigitPose& dp = P[size_t(d)];
            const Digit& g = l.digits[size_t(d)];
            float ang[3];
            bool any = dp.spread != 0.0f;
            for (int k = 0; k < 3; ++k) {
                const float full = l.foot ? (dp.curl >= 0.0f ? kFlexFoot[k] : 4.0f * kLiftFoot[k]) : kFlexHand[d][k];
                const float base = l.foot && dp.curl < 0.0f ? full * dp.curl : full * dp.curl * (l.foot || dp.curl >= 0.0f ? 1.0f : 0.9f);
                ang[k] = std::clamp(base + dp.bend[size_t(k)], -60.0f, 125.0f) * kRad;
                any |= ang[k] != 0.0f;
            }
            if (!any) continue;
            glm::vec3 dir[3];
            for (int k = 0; k < 3; ++k) dir[k] = unit(g.q[k + 1] - g.q[k]);
            // + = away from the middle finger (thumb and index to the front, the others to the back); toes from the second
            const float away = l.foot ? (d == 0 ? -l.side : l.side) : (d <= 2 ? 1.0f : -1.0f);
            const glm::vec3 sideways = l.foot ? glm::vec3(away, 0, 0) : glm::vec3(0, 0, away);
            const glm::mat3 S = dp.spread != 0.0f ? toward(dir[0], unit(sideways - dir[0] * glm::dot(sideways, dir[0])), dp.spread * kRad) : glm::mat3(1.0f);
            for (size_t k = 0; k < g.v.size(); ++k) {
                const uint32_t i = g.v[k];
                const glm::vec3 o = at(v, i);
                glm::vec3 p = o;
                glm::mat3 M(1.0f);
                // from the end joint inwards: each joint turns everything beyond it, softly over the width of the joint
                for (int j = 2; j >= 0; --j) {
                    const glm::vec3 a = j == 0 ? dir[0] : unit(dir[j - 1] + dir[j]);
                    const float band = l.foot ? 0.0045f : (j == 0 ? 0.0085f : 0.0050f);
                    const float t = glm::dot(o - g.q[j], a);
                    const float w = j == 0 && !g.shaft[k] ? 1.0f : ss(-band, band, t);
                    if (w <= 0.0f || (ang[j] == 0.0f && (j != 0 || dp.spread == 0.0f))) continue;
                    glm::mat3 R = toward(dir[j], palm(l, d, j, dir[j]), ang[j] * w);
                    if (j == 0 && dp.spread != 0.0f) R = (w >= 1.0f ? S : toward(dir[0], unit(sideways - dir[0] * glm::dot(sideways, dir[0])), dp.spread * kRad * w)) * R;
                    p = g.q[j] + R * (p - g.q[j]);
                    M = R * M;
                }
                const size_t n = size_t(slot_[i]);
                move[n] += g.m[k] * (p - o);
                if (g.m[k] > lead[n]) {   // normals follow the digit with the largest share
                    lead[n] = g.m[k];
                    if (g.m[k] > 0.98f) rot[n] = M;
                    else {
                        glm::mat3 B = glm::mat3(1.0f) * (1.0f - g.m[k]) + M * g.m[k];
                        B[0] = unit(B[0]);
                        B[1] = unit(B[1] - B[0] * glm::dot(B[0], B[1]));
                        B[2] = glm::cross(B[0], B[1]);
                        rot[n] = B;
                    }
                }
            }
        }
    }
    for (size_t n = 0; n < touched_.size(); ++n) if (lead[n] > 0.0f) put(v, touched_[n], at(v, touched_[n]) + move[n]);
}

// ---- nails ----
NailMesh HandFootRig::buildNails(const std::vector<float>& surf, const std::vector<uint32_t>& F, const std::vector<float>& base,
                                 const HandFootState& s) const {
    NailMesh out;
    if (!ready()) return out;
    out.place.assign(4 * kDigits, {});
    constexpr int NU = 9, NV = 12, BED = 7;   // rows 0..BED on the finger, the rest is the free edge
    for (int li = 0; li < 4; ++li) {
        const Limb& l = limb_[size_t(li)];
        const NailStyle& st = l.foot ? s.toenails : s.fingernails;
        if (!st.enabled) continue;
        for (int d = 0; d < kDigits; ++d) {
            const Digit& g = l.digits[size_t(d)];
            const glm::vec3 a0 = unit(g.q[3] - g.q[2]);
            const glm::vec3 up0 = -palm(l, d, 2, a0);
            // triangles of this finger end only
            std::vector<std::array<glm::vec3, 3>> T;
            const float endLen = glm::length(g.q[3] - g.q[2]);
            for (size_t f = 0; f + 2 < F.size(); f += 3) {
                const glm::vec3 A = at(surf, F[f]);
                if (glm::length(A - g.q[3]) > endLen + 0.012f) continue;
                const glm::vec3 B = at(surf, F[f + 1]), C = at(surf, F[f + 2]);
                const glm::vec3 n = glm::cross(B - A, C - A);
                if (glm::dot(n, up0) <= 0.0f) continue;
                T.push_back({A, B, C});
            }
            auto drop = [&](const glm::vec3& o, const glm::vec3& up, float& h) {   // height of the skin over o along up
                float best = -1e9f;
                for (const auto& t : T) {
                    const glm::vec3 e1 = t[1] - t[0], e2 = t[2] - t[0], q = glm::cross(up, e2);
                    const float det = glm::dot(e1, q);
                    if (std::abs(det) < 1e-14f) continue;
                    const glm::vec3 r = o - t[0], w = glm::cross(r, e1);
                    const float u = glm::dot(r, q) / det, x = glm::dot(up, w) / det;
                    if (u < -1e-4f || x < -1e-4f || u + x > 1.0001f) continue;
                    best = std::max(best, glm::dot(e2, w) / det);
                }
                h = best;
                return best > -1e8f;
            };
            // the finger's own middle and width at two places: the tip vertex and the joint need not lie on its middle line
            const bool big = l.foot && d == 0;
            glm::vec3 lat0 = unit(glm::cross(a0, up0)), org = g.q[2];
            float half = 0.0f, hc = 0.0f, off[2] = {0.0f, 0.0f};
            const float where[2] = {0.35f, 0.70f};
            bool found = false;
            for (int k = 0; k < 2; ++k) {
                const glm::vec3 o = g.q[2] + a0 * (endLen * where[k]);
                float h0c, edge[2] = {0.0f, 0.0f};
                if (!drop(o, up0, h0c)) continue;
                for (int e = 0; e < 2; ++e) {
                    float last = h0c;
                    for (float x = 0.0004f; x < (big ? 0.0125f : l.foot ? 0.0065f : 0.0105f); x += 0.0004f) {
                        float h;
                        // over the side, or already on the next toe
                        if (!drop(o + lat0 * (e ? x : -x), up0, h) || std::abs(h - last) > 0.0016f || h < h0c - (big ? 0.008f : 0.0055f)) break;
                        last = h;
                        edge[e] = x;
                    }
                }
                off[k] = 0.5f * (edge[1] - edge[0]);
                half = std::max(half, 0.5f * (edge[0] + edge[1]));
                hc = h0c;
                found = true;
            }
            if (!found) continue;
            half = std::max(half, big ? 0.0070f : l.foot ? 0.0036f : 0.0042f);
            const float skew = l.foot ? 0.0f : std::clamp((off[1] - off[0]) / ((where[1] - where[0]) * endLen), -0.15f, 0.15f);
            const float reach = l.foot && !big ? 0.0010f : 0.004f;                       // next to a small toe lies the next one
            org += lat0 * std::clamp(off[1] - skew * where[1] * endLen, -reach, reach);
            const glm::vec3 a1 = unit(a0 + lat0 * skew);
            lat0 = unit(glm::cross(a1, up0));
            const float w = half * (l.foot ? 0.76f : 0.77f) * (1.0f + 0.01f * st.widthPct);
            const float bedLen = std::min(endLen * (l.foot ? 0.78f : 0.66f), w * (big ? 1.7f : l.foot ? 1.5f : 2.35f));
            const float bedEnd = endLen - (l.foot ? 0.0010f : 0.0014f);                   // stops cleanly before the rounded tip
            const float freeLen = st.lengthMm * 1e-3f;
            // The plate is stiff: along the finger every column is a straight line through the skin below its first half, across it
            // takes the skin's own arch, evened out. What the skin does at the tip does not bend it.
            std::array<float, NU> h0{}, sl{};
            for (int i = 0; i < NU; ++i) {
                const float wu = w * (-1.0f + 2.0f * float(i) / float(NU - 1));
                float sx = 0, sy = 0, sxx = 0, sxy = 0, n = 0;
                for (int j = 0; j <= 8; ++j) {
                    const float x = 0.70f * float(j) / 8.0f;
                    float h;
                    if (!drop(org + a1 * (bedEnd - bedLen * (1.0f - x)) + lat0 * wu, up0, h) || h < hc - 0.8f * w) continue;
                    sx += x; sy += h; sxx += x * x; sxy += x * h; n += 1.0f;
                }
                const float det = n * sxx - sx * sx;
                sl[size_t(i)] = n >= 3.0f && det > 1e-6f ? std::clamp((n * sxy - sx * sy) / det, -0.35f * bedLen, 0.15f * bedLen) : 0.0f;
                h0[size_t(i)] = n >= 1.0f ? (sy - sl[size_t(i)] * sx) / n : hc - 0.5f * w;
            }
            {   // even arch: height and slope as c0 + c1 u + c2 u^2
                auto arch = [&](std::array<float, NU>& q, float lo, float hi) {
                    float m = 0.0f, t1 = 0.0f, u2 = 0.0f, u4 = 0.0f, t2 = 0.0f;
                    for (int i = 0; i < NU; ++i) { const float u = -1.0f + 2.0f * float(i) / float(NU - 1), y = q[size_t(i)]; m += y; t1 += y * u; t2 += y * u * u; u2 += u * u; u4 += u * u * u * u; }
                    const float c2 = std::clamp((t2 - m * u2 / NU) / (u4 - u2 * u2 / NU), lo, hi), c1 = t1 / u2, c0 = (m - c2 * u2) / NU;
                    for (int i = 0; i < NU; ++i) { const float u = -1.0f + 2.0f * float(i) / float(NU - 1); q[size_t(i)] = c0 + c1 * u + c2 * u * u; }
                };
                arch(h0, -(0.34f + 0.30f * st.curve) * w, -(0.12f + 0.20f * st.curve) * w);
                arch(sl, 0.0f, 0.0f);
            }
            // lift it, more towards the tip, until the skin stays under its middle
            float push = 0.0f;
            for (int j = 1; j <= 8; ++j)
                for (int i = 2; i < NU - 2; ++i) {
                    const float x = 0.10f * float(j) + 0.15f, u = -1.0f + 2.0f * float(i) / float(NU - 1);
                    float h;
                    if (drop(org + a1 * (bedEnd - bedLen * (1.0f - x)) + lat0 * (w * u), up0, h)) push = std::max(push, (h - h0[size_t(i)] - sl[size_t(i)] * x + 0.10f * bedLen * std::max(0.0f, x - 0.55f) * std::max(0.0f, x - 0.55f)) / (0.35f + 0.65f * ss(0.0f, 0.9f, x)));
                }
            push = std::min(push, 0.0022f);
            // the body vertex on the back of the end joint carries the plate
            uint32_t anc = g.tip;
            float bd = 1e9f;
            const glm::vec3 want = org + a1 * (bedEnd - 0.5f * bedLen) + up0 * hc;
            for (size_t k = 0; k < g.v.size(); ++k) if (g.shaft[k]) { const float q = glm::length(at(base, g.v[k]) - want); if (q < bd && glm::dot(at(base, g.v[k]) - g.q[2], a0) > (l.foot ? 0.55f : 0.35f) * endLen) { bd = q; anc = g.v[k]; } }
            out.place[size_t(li * kDigits + d)] = {org + a1 * (bedEnd - bedLen) + up0 * hc, a1, w, bedLen};
            const uint32_t first = uint32_t(out.rest.size());
            for (int j = 0; j < NV; ++j) {
                const float vv = j <= BED ? std::pow(float(j) / BED, 1.4f) : 1.0f + float(j - BED) / float(NV - 1 - BED);
                const float t = bedEnd - bedLen + (vv <= 1.0f ? bedLen * vv : bedLen + freeLen * (vv - 1.0f));
                const float x = (t - (bedEnd - bedLen)) / bedLen;                    // in bed lengths
                // outline: rounded cuticle, then the chosen shape of the free edge
                float o = 1.0f;
                if (vv < 0.35f) { const float c = 1.0f - vv / 0.35f; o = std::sqrt(std::max(0.0f, 1.0f - 0.88f * c * c)); }
                const float e = std::clamp(vv - 1.0f, 0.0f, 1.0f), longer = std::clamp(freeLen / std::max(w, 1e-4f), 0.0f, 3.0f);
                float cut = 0.0f;                                                     // how far the corner runs back
                switch (NailShape(st.shape)) {
                    case NailShape::Square: o *= 1.0f - 0.02f * e; cut = 0.03f; break;
                    case NailShape::Oval: o *= 1.0f - std::min(0.42f, 0.22f * longer + 0.1f) * e * e; cut = 0.62f; break;
                    case NailShape::Almond: o *= 1.0f - std::min(0.74f, 0.34f * longer + 0.12f) * std::pow(e, 1.4f); cut = 0.80f; break;
                    case NailShape::Stiletto: o *= 1.0f - std::min(0.95f, 0.55f * longer + 0.1f) * std::pow(e, 1.05f); cut = 0.55f; break;
                    case NailShape::Coffin: o *= 1.0f - std::min(0.55f, 0.30f * longer) * std::pow(e, 1.1f); cut = 0.02f; break;
                    default: o *= 1.0f - 0.12f * e * e; cut = 0.80f; break;
                }
                for (int i = 0; i < NU; ++i) {
                    const float u = -1.0f + 2.0f * float(i) / float(NU - 1), wu = w * o * u;
                    const float back = cut * std::min(w * o, freeLen + 0.0012f) * (1.0f - std::sqrt(std::max(0.0f, 1.0f - u * u))) * (vv > 1.0f ? e : 0.0f);
                    const float tt = t - back;
                    const float bow = -0.10f * bedLen * std::max(0.0f, x - 0.55f) * std::max(0.0f, x - 0.55f) * (freeLen > 0.004f ? 0.45f : 1.0f);
                    // the root and the sides dive under the skin, the middle lies a little above it
                    const float tuck = 0.0006f * (1.0f - ss(0.0f, 0.14f, vv)) + 0.0003f * u * u * u * u;
                    // the arch belongs to the place on the plate, so a narrower end is also flatter
                    const float iu = 0.5f * (o * u + 1.0f) * float(NU - 1);
                    const int i0 = std::clamp(int(iu), 0, NU - 2);
                    const float f = iu - float(i0), h = glm::mix(h0[size_t(i0)], h0[size_t(i0 + 1)], f), k = glm::mix(sl[size_t(i0)], sl[size_t(i0 + 1)], f);
                    const float hgt = h + k * (x - back / bedLen) + push * (0.35f + 0.65f * ss(0.0f, 0.9f, x)) + bow + 0.0003f - tuck;
                    out.rest.push_back({org + a1 * tt + lat0 * wu + up0 * hgt, up0, glm::vec2(u, vv)});
                    out.anchor.push_back(anc);
                    out.toe.push_back(l.foot ? 1 : 0);
                }
            }
            for (int j = 0; j + 1 < NV; ++j)
                for (int i = 0; i + 1 < NU; ++i) {
                    const uint16_t p = uint16_t(first + uint32_t(j * NU + i)), q = uint16_t(p + 1), r = uint16_t(p + NU), t = uint16_t(r + 1);
                    // the same winding on both sides of the body: outward = up
                    const glm::vec3 n = glm::cross(out.rest[q].p - out.rest[p].p, out.rest[r].p - out.rest[p].p);
                    if (glm::dot(n, up0) >= 0.0f) out.idx.insert(out.idx.end(), {p, q, r, q, t, r});
                    else out.idx.insert(out.idx.end(), {p, r, q, q, r, t});
                }
        }
    }
    std::vector<glm::vec3> n(out.rest.size(), glm::vec3(0.0f));
    for (size_t k = 0; k + 2 < out.idx.size(); k += 3) {
        const uint16_t a = out.idx[k], b = out.idx[k + 1], c = out.idx[k + 2];
        const glm::vec3 fn = glm::cross(out.rest[b].p - out.rest[a].p, out.rest[c].p - out.rest[a].p);
        n[a] += fn; n[b] += fn; n[c] += fn;
    }
    for (size_t k = 0; k < n.size(); ++k) if (glm::length(n[k]) > 1e-14f) out.rest[k].n = glm::normalize(n[k]);
    return out;
}

}  // namespace fb
