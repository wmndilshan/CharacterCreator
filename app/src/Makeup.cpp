#include "Makeup.hpp"
#include "Texture.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

namespace fb {
namespace {

float sat(float x) { return std::clamp(x, 0.0f, 1.0f); }
float sm(float a, float b, float x) { const float t = sat((x - a) / (b - a)); return t * t * (3.0f - 2.0f * t); }
float bell(float t) { return std::exp(-t * t); }
float band(float h, float a, float b, float sa, float sb) { return sm(a - sa, a + sa, h) * (1.0f - sm(b - sb, b + sb, h)); }

struct Curves {
    std::array<float, 256> lin{};
    std::array<uint8_t, 16384> srgb{};
    Curves() {
        for (int i = 0; i < 256; ++i) { const float c = float(i) / 255.0f; lin[size_t(i)] = c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f); }
        for (int i = 0; i < 16384; ++i) {
            const float l = float(i) / 16383.0f, c = l <= 0.0031308f ? 12.92f * l : 1.055f * std::pow(l, 1.0f / 2.4f) - 0.055f;
            srgb[size_t(i)] = uint8_t(std::lround(sat(c) * 255.0f));
        }
    }
};
const Curves& curves() { static const Curves c; return c; }
glm::vec3 toLinear(const glm::vec3& c) {
    glm::vec3 o;
    for (int k = 0; k < 3; ++k) o[k] = c[k] <= 0.04045f ? c[k] / 12.92f : std::pow((c[k] + 0.055f) / 1.055f, 2.4f);
    return o;
}
glm::vec3 read(const uint8_t* q) { const auto& L = curves().lin; return {L[q[0]], L[q[1]], L[q[2]]}; }
// one layer of paint over a texel. shine 0 = matt, 1 = wet; it goes to the alpha channel (see the header)
// film: how much of the finish shows, for sheer paint that changes the shine more than the colour
void coat(uint8_t* q, const glm::vec3& paint, float amount, float shine, float film = -1.0f) {
    if (amount < 0.003f) return;
    const glm::vec3 c = read(q) * (1.0f - amount) + paint * amount;
    const auto& S = curves().srgb;
    for (int k = 0; k < 3; ++k) q[k] = S[size_t(sat(c[k]) * 16383.0f + 0.5f)];
    film = film < 0.0f ? amount : sat(film);
    q[3] = uint8_t(std::lround(float(q[3]) * (1.0f - film) + 255.0f * 0.75f * (1.0f - sat(shine)) * film));
}
float shineOf(float roughness, float metal) { return std::max(sat((0.62f - roughness) / 0.50f), 0.85f * metal); }
float luma(const glm::vec3& c) { return 0.2126f * c.x + 0.7152f * c.y + 0.0722f * c.z; }

// the shared face layout (as pipeline/skin_generate.py): x from the left, y from the top
constexpr float kMid = 0.4985f;
constexpr float kMouth[4] = {0.5025f, 0.590f, 0.054f, 0.043f};

float lipShape(int style, float x, float y) {
    const float u = (x - kMouth[0]) / (kMouth[2] + 0.006f), au = std::abs(u);
    if (au >= 1.03f) return 0.0f;
    const float a = std::sqrt(std::max(0.0f, 1.0f - u * u));
    float up = 0.0155f * std::pow(a, 0.8f), low = 0.0215f * std::pow(a, 0.7f);
    if (style == 2) {              // Hollywood: fuller, the dip in the middle filled in
        up = up * 1.10f + 0.0030f * a; low = low * 1.06f + 0.0022f * a;
    } else if (style == 3) {       // Cupid: two sharp peaks
        const float peak = std::max(0.0f, 1.0f - std::abs(au - 0.20f) / 0.17f);
        up *= 0.90f + 0.34f * peak - 0.14f * bell(u / 0.10f);
    } else {
        up *= 1.0f - 0.20f * bell(u / 0.13f) + 0.10f * bell((au - 0.27f) / 0.14f);
    }
    const float top = kMouth[1] - kMouth[3] * a - up, bottom = kMouth[1] + kMouth[3] * a + low;
    const float e = style == 1 ? 0.0045f : 0.0026f;
    const float in = std::hypot((x - kMouth[0]) / kMouth[2], (y - kMouth[1]) / kMouth[3]);
    return sm(-e, e, y - top) * sm(-e, e, bottom - y) * (1.0f - sm(0.96f, 1.03f, au)) * sm(0.40f, 0.70f, in);
}

// a stroke of the brush: from (x0, y0) to (x1, y1), distance from the middle of the face outwards
struct Stroke { float x0, y0, x1, y1, r0, r1, bend; };
float blushShape(int style, float d, float y) {
    static const Stroke S[4] = {{0.120f, 0.500f, 0.232f, 0.430f, 0.052f, 0.036f, 0.000f},     // Angled
                                {0.128f, 0.482f, 0.150f, 0.474f, 0.056f, 0.056f, 0.000f},     // Apple
                                {0.120f, 0.545f, 0.250f, 0.468f, 0.036f, 0.042f, 0.010f},     // Low sweep
                                {0.150f, 0.455f, 0.252f, 0.352f, 0.034f, 0.040f, 0.022f}};    // High curve
    if (style < 1 || style > 4) return 0.0f;
    const Stroke& s = S[style - 1];
    const float dx = s.x1 - s.x0, dy = s.y1 - s.y0, t = sat(((d - s.x0) * dx + (y - s.y0) * dy) / (dx * dx + dy * dy));
    const float b = s.bend * 4.0f * t * (1.0f - t), n = std::hypot(dx, dy);
    const float q = std::hypot(d - s.x0 - dx * t + b * dy / n, y - s.y0 - dy * t - b * dx / n) / (s.r0 + (s.r1 - s.r0) * t);
    return bell(q * 0.95f);
}
float ellipse(float x, float y, float cx, float cy, float rx, float ry) { return std::hypot((x - cx) / rx, (y - cy) / ry); }
float foundationShape(float x, float y) {
    const float d = std::abs(x - kMid), q = ellipse(d, y, 0.0f, 0.460f, 0.285f, y < 0.46f ? 0.300f : 0.335f);
    if (q > 1.05f) return 0.0f;
    float m = 1.0f - sm(0.72f, 1.02f, q);
    m *= sm(0.75f, 1.15f, ellipse(d, y, 0.017f, 0.503f, 0.014f, 0.012f));      // nostrils
    return m;
}

}  // namespace

// ------------------------------------------------------------------------------------------------ what can be chosen
const char* makeupPartId(MakeupPart p) { static const char* n[] = {"foundation", "eyes", "blush", "lips"}; return n[size_t(p)]; }
const std::vector<MakeupStyle>& makeupStyles(MakeupPart p) {
    static const std::vector<MakeupStyle> S[4] = {
        {{"none", "None", "Bare skin"}, {"natural", "Natural", "Evens the skin colour, keeps pores and marks a little"}},
        {{"none", "None", "No eye makeup"},
         {"thin_liner", "Thin Liner", "A fine line along the upper lashes"},
         {"soft_smokey", "Soft Smokey", "Soft powder on the outer lid, a thin line"},
         {"full_thin_liner", "Full Thin Liner", "A fine line round the eye with a short tip"},
         {"cat_eye", "Cat Eye", "A line that grows into a wing, powder in the crease"},
         {"panda_smudge", "Panda Smudge", "One soft dark cloud all round the eye"},
         {"dramatic_smudge", "Dramatic Smudge", "Wide powder with a dark smudged core"},
         {"double_mod", "Double Mod", "Thick line and wing with a second line above the crease"},
         {"classic_bar", "Classic Bar", "A clear block of colour on the outer lid"}},
        {{"none", "None", "No blush"},
         {"angled", "Angled", "From the cheek up towards the ear"},
         {"apple", "Apple", "Round, on the front of the cheek"},
         {"low_sweep", "Low Sweep", "Below the cheekbone"},
         {"high_curve", "High Curve", "On the cheekbone, curved up to the temple"}},
        {{"none", "None", "No lipstick"},
         {"natural", "Natural", "The lip as it is, with a soft edge"},
         {"hollywood", "Hollywood", "Fuller, with a smooth upper line"},
         {"cupid", "Cupid", "Two sharp peaks in the upper line"}}};
    return S[size_t(p)];
}
int& makeupStyle(MakeupParams& p, MakeupPart part) {
    return part == MakeupPart::Foundation ? p.foundation : part == MakeupPart::Eyes ? p.eyes : part == MakeupPart::Blush ? p.blush : p.lips;
}
int makeupStyleIndex(MakeupPart p, const std::string& id) {
    const auto& S = makeupStyles(p);
    for (size_t i = 0; i < S.size(); ++i) if (id == S[i].id) return int(i);
    return -1;
}
const std::vector<MakeupField>& makeupFields() {
    using P = MakeupPart; using M = MakeupParams;
    static const std::vector<MakeupField> F = {
        {"foundation_intensity", "Intensity", P::Foundation, 0, 1, &M::foundationIntensity, "How much of the bare skin it covers"},
        {"foundation_roughness", "Roughness", P::Foundation, 0.2f, 1, &M::foundationRoughness, "Low = dewy, high = matt powder"},
        {"concealer", "Concealer", P::Foundation, 0, 1, &M::concealer, "Lighter paint under the eyes"},
        {"eye_roughness", "Roughness", P::Eyes, 0.05f, 1, &M::eyeRoughness, "Low = glossy, high = matt"},
        {"eye_opacity", "Opacity", P::Eyes, 0, 1, &M::eyeOpacity, "How strong the paint is"},
        {"eye_edge", "Edge definition", P::Eyes, 0, 1, &M::eyeEdge, "Low = blended wide, high = tight and clear"},
        {"eye_line_strength", "Secondary strength", P::Eyes, 0, 1, &M::eyeSecondaryStrength, "Strength of the line, apart from the powder"},
        {"eye_metalness", "Metalness", P::Eyes, 0, 1, &M::eyeMetalness, "Shimmer"},
        {"blush_intensity", "Intensity", P::Blush, 0, 1, &M::blushIntensity, "How strong the colour is"},
        {"blush_roughness", "Roughness", P::Blush, 0.05f, 1, &M::blushRoughness, "Low = dewy, high = matt"},
        {"lip_roughness", "Roughness", P::Lips, 0.12f, 0.75f, &M::lipRoughness, "Low = gloss, high = matt"},
        {"lip_opacity", "Opacity", P::Lips, 0, 1, &M::lipOpacity, "How much of the bare lip it covers"},
        {"lip_metalness", "Metalness", P::Lips, 0, 1, &M::lipMetalness, "Shimmer"}};
    return F;
}
const std::vector<MakeupColour>& makeupColours() {
    using P = MakeupPart; using M = MakeupParams;
    static const std::vector<MakeupColour> C = {{"foundation_color", "Colour", P::Foundation, &M::foundationColor},
                                                {"eye_primary", "Primary", P::Eyes, &M::eyePrimary}, {"eye_secondary", "Secondary", P::Eyes, &M::eyeSecondary},
                                                {"blush_color", "Colour", P::Blush, &M::blushColor}, {"lip_color", "Colour", P::Lips, &M::lipColor}};
    return C;
}
std::vector<glm::vec3> foundationPalette() {
    static const glm::vec3 depth[7] = {{0.965f, 0.850f, 0.765f}, {0.925f, 0.775f, 0.665f}, {0.865f, 0.680f, 0.545f}, {0.780f, 0.575f, 0.430f},
                                       {0.655f, 0.450f, 0.320f}, {0.495f, 0.320f, 0.225f}, {0.330f, 0.210f, 0.155f}};
    std::vector<glm::vec3> out;
    for (int t = 0; t < 5; ++t) for (const glm::vec3& c : depth) {
        const float w = float(t - 2) / 2.0f;      // -1 rosy, +1 golden
        out.push_back(glm::clamp(c * glm::vec3(1.0f + 0.005f * w, 1.0f + 0.035f * w, 1.0f - 0.105f * w), 0.0f, 1.0f));
    }
    return out;
}
MakeupParams defaultMakeup() { MakeupParams p; p.foundation = 1; p.eyes = 1; p.blush = 1; p.lips = 1; p.blushIntensity = 0.3f; p.lipOpacity = 0.55f; return p; }

bool operator==(const MakeupParams& a, const MakeupParams& b) {
    if (a.foundation != b.foundation || a.eyes != b.eyes || a.blush != b.blush || a.lips != b.lips || a.foundationMatch != b.foundationMatch) return false;
    for (const auto& f : makeupFields()) if (a.*(f.ptr) != b.*(f.ptr)) return false;
    for (const auto& c : makeupColours()) if (a.*(c.ptr) != b.*(c.ptr)) return false;
    return true;
}

nlohmann::json makeupToJson(const MakeupParams& p) {
    nlohmann::json j = {{"foundation_match", p.foundationMatch != 0}};
    MakeupParams q = p;
    for (int k = 0; k < int(MakeupPart::Count); ++k) { const auto part = MakeupPart(k); j[makeupPartId(part)] = makeupStyles(part)[size_t(makeupStyle(q, part))].id; }
    for (const auto& f : makeupFields()) j[f.id] = p.*(f.ptr);
    for (const auto& c : makeupColours()) { const glm::vec3& v = p.*(c.ptr); j[c.id] = {v.r, v.g, v.b}; }
    return j;
}
MakeupParams makeupFromJson(const nlohmann::json& j) {
    MakeupParams p;
    if (!j.is_object()) return p;
    for (int k = 0; k < int(MakeupPart::Count); ++k) {
        const auto part = MakeupPart(k);
        if (j.contains(makeupPartId(part)) && j[makeupPartId(part)].is_string()) makeupStyle(p, part) = std::max(0, makeupStyleIndex(part, j[makeupPartId(part)].get<std::string>()));
    }
    if (j.contains("foundation_match") && j["foundation_match"].is_boolean()) p.foundationMatch = j["foundation_match"].get<bool>() ? 1 : 0;
    for (const auto& f : makeupFields()) if (j.contains(f.id) && j[f.id].is_number()) p.*(f.ptr) = std::clamp(j[f.id].get<float>(), f.lo, f.hi);
    for (const auto& c : makeupColours())
        if (j.contains(c.id) && j[c.id].is_array() && j[c.id].size() == 3 && j[c.id][0].is_number() && j[c.id][1].is_number() && j[c.id][2].is_number())
            for (int k = 0; k < 3; ++k) (p.*(c.ptr))[k] = sat(j[c.id][size_t(k)].get<float>());
    return p;
}

// ------------------------------------------------------------------------------------------------ where the paint goes
// For every texel round one eye: where it lies along the eye (s: 0 inner, 1 outer corner), how far it is from the upper and
// the lower lid edge, on which side, how far beyond the outer corner, how high above it. Lengths are millimetres of an eye
// 22 mm wide. The lid edges are where the skin ends in front of the eyeball, seen from the front, on the head at rest.
void MakeupLayer::eyeChart(const FaceMeshData& mesh, int e) {
    eye_[e].clear();
    const auto& P = mesh.restPositions;
    const float side = e == 0 ? 1.0f : -1.0f;
    using Tri = std::array<glm::vec3, 3>;
    std::vector<Tri> ball, skin;
    glm::vec3 lo(1e9f), hi(-1e9f);
    auto good = [&](const SourceFace& f) { for (const auto& c : f.corners) if (c.vIdx < 0 || size_t(c.vIdx) >= P.size()) return false; return true; };
    auto isSkin = [](const std::string& n) { return n == "Material_Skin"; };
    for (const auto& f : mesh.sourceFaces) {
        if (f.materialName.find("Eye") == std::string::npos || f.materialName.find("Eyelash") != std::string::npos || !good(f)) continue;
        const Tri t{P[size_t(f.corners[0].vIdx)], P[size_t(f.corners[1].vIdx)], P[size_t(f.corners[2].vIdx)]};
        if (t[0].x * side < 0.0f) continue;
        for (const auto& q : t) { lo = glm::min(lo, q); hi = glm::max(hi, q); }
        ball.push_back(t);
    }
    if (ball.empty()) return;
    const glm::vec3 G = 0.5f * (lo + hi);
    const float R = 0.5f * (hi.x - lo.x);
    if (R < 0.006f || R > 0.022f) return;
    for (const auto& f : mesh.sourceFaces) {
        if (!isSkin(f.materialName) || !good(f)) continue;
        const Tri t{P[size_t(f.corners[0].vIdx)], P[size_t(f.corners[1].vIdx)], P[size_t(f.corners[2].vIdx)]};
        const glm::vec3 c = (t[0] + t[1] + t[2]) / 3.0f - G;
        if (std::abs(c.x) < 0.022f && std::abs(c.y) < 0.014f && std::max({t[0].z, t[1].z, t[2].z}) > G.z) skin.push_back(t);
    }
    constexpr int NY = 100;
    const float y0 = G.y - 0.010f, dy = 0.0002f;
    auto column = [&](const std::vector<Tri>& T, float x, std::array<float, NY>& z) {
        z.fill(-1.0f);
        for (const auto& t : T) {
            const glm::vec3 &a = t[0], &b = t[1], &c = t[2];
            if (x < std::min({a.x, b.x, c.x}) || x > std::max({a.x, b.x, c.x})) continue;
            const float det = (b.x - a.x) * (c.y - a.y) - (c.x - a.x) * (b.y - a.y);
            if (std::abs(det) < 1e-12f) continue;
            const int j0 = std::max(0, int(std::ceil((std::min({a.y, b.y, c.y}) - y0) / dy))), j1 = std::min(NY - 1, int((std::max({a.y, b.y, c.y}) - y0) / dy));
            for (int j = j0; j <= j1; ++j) {
                const float y = y0 + dy * float(j);
                const float u = ((x - a.x) * (c.y - a.y) - (c.x - a.x) * (y - a.y)) / det, w = ((b.x - a.x) * (y - a.y) - (x - a.x) * (b.y - a.y)) / det;
                if (u >= -1e-4f && w >= -1e-4f && u + w <= 1.0001f) z[size_t(j)] = std::max(z[size_t(j)], a.z + u * (b.z - a.z) + w * (c.z - a.z));
            }
        }
    };
    std::vector<glm::vec3> up, low;
    std::array<float, NY> zs, zb;
    for (int i = 0; i <= 66; ++i) {
        const float x = G.x + side * (-0.0165f + 0.0005f * float(i));
        column(skin, x, zs); column(ball, x, zb);
        int a = -1, b = -1;
        for (int j = 0; j < NY; ++j) if (zb[size_t(j)] > zs[size_t(j)] && zb[size_t(j)] > -0.9f) { if (a < 0) a = j; b = j; }
        if (a < 0) continue;
        a = std::max(a - 1, 0); b = std::min(b + 1, NY - 1);
        if (zs[size_t(a)] < -0.9f || zs[size_t(b)] < -0.9f) continue;
        low.push_back({x, y0 + dy * float(a), zs[size_t(a)]});
        up.push_back({x, y0 + dy * float(b), zs[size_t(b)]});
    }
    if (up.size() < 16) return;
    for (int end = 0; end < 2; ++end) {      // both lids meet in the corner
        const glm::vec3 a = end ? up.back() : up.front(), b = end ? low.back() : low.front();
        const glm::vec3 q(a.x + side * (end ? 0.0008f : -0.0006f), 0.5f * (a.y + b.y), std::min(a.z, b.z));
        if (end) { up.push_back(q); low.push_back(q); } else { up.insert(up.begin(), q); low.insert(low.begin(), q); }
    }
    for (auto* L : {&up, &low}) for (int it = 0; it < 3; ++it) {
        const std::vector<glm::vec3> o = *L;
        for (size_t i = 1; i + 1 < o.size(); ++i) (*L)[i] = 0.25f * (o[i - 1] + 2.0f * o[i] + o[i + 1]);
    }
    const glm::vec3 I = up.front(), O = up.back();
    const float W = glm::length(O - I);
    if (W < 0.010f) return;
    const float mm = 22.0f / W;             // metres to millimetres of the 22 mm eye
    const glm::vec3 ax = (O - I) / W;
    auto heightAt = [&](const std::vector<glm::vec3>& L, float x) {
        if ((x - L.front().x) * side <= 0.0f) return L.front().y;
        for (size_t i = 1; i < L.size(); ++i) if ((x - L[i].x) * side <= 0.0f) {
            const float d = L[i].x - L[i - 1].x;
            return std::abs(d) < 1e-7f ? L[i].y : L[i - 1].y + (L[i].y - L[i - 1].y) * (x - L[i - 1].x) / d;
        }
        return L.back().y;
    };
    auto away = [&](const std::vector<glm::vec3>& L, const glm::vec3& q) {
        float best = 1e9f;
        for (size_t i = 1; i < L.size(); ++i) {
            const glm::vec3 ab = L[i] - L[i - 1], aq = q - L[i - 1];
            const float t = sat(glm::dot(aq, ab) / std::max(glm::dot(ab, ab), 1e-12f));
            const glm::vec3 d = aq - ab * t;
            best = std::min(best, glm::dot(d, d));
        }
        return std::sqrt(best);
    };
    for (const auto& f : mesh.sourceFaces) {
        if (!isSkin(f.materialName) || !good(f)) continue;
        glm::vec3 p[3]; glm::vec2 t[3];
        bool uv = true;
        for (int k = 0; k < 3; ++k) {
            p[k] = P[size_t(f.corners[size_t(k)].vIdx)];
            const int32_t vt = f.corners[size_t(k)].vtIdx;
            if (vt < 0 || size_t(vt) >= mesh.texCoords.size()) { uv = false; break; }
            t[k] = mesh.texCoords[size_t(vt)] * glm::vec2(float(w_), float(h_)) - 0.5f;
        }
        const glm::vec3 c = (p[0] + p[1] + p[2]) / 3.0f;
        if (!uv || glm::length(c - G) > 0.045f || c.z < G.z - 0.012f) continue;
        const float det = (t[1].x - t[0].x) * (t[2].y - t[0].y) - (t[2].x - t[0].x) * (t[1].y - t[0].y);
        if (std::abs(det) < 1e-6f) continue;
        const int i0 = std::max(0, int(std::floor(std::min({t[0].x, t[1].x, t[2].x})))), i1 = std::min(w_ - 1, int(std::ceil(std::max({t[0].x, t[1].x, t[2].x}))));
        const int j0 = std::max(0, int(std::floor(std::min({t[0].y, t[1].y, t[2].y})))), j1 = std::min(h_ - 1, int(std::ceil(std::max({t[0].y, t[1].y, t[2].y}))));
        for (int j = j0; j <= j1; ++j) for (int i = i0; i <= i1; ++i) {
            const float x = float(i), y = float(j);
            const float u = ((x - t[0].x) * (t[2].y - t[0].y) - (t[2].x - t[0].x) * (y - t[0].y)) / det, v = ((t[1].x - t[0].x) * (y - t[0].y) - (x - t[0].x) * (t[1].y - t[0].y)) / det;
            if (u < 0.0f || v < 0.0f || u + v > 1.0f) continue;
            const glm::vec3 q = p[0] * (1.0f - u - v) + p[1] * u + p[2] * v;
            const float yU = heightAt(up, q.x), yL = heightAt(low, q.x);
            if (q.z < G.z - 0.006f) continue;
            const bool lining = (q.y < yU - 0.0002f && q.y > yL + 0.0002f) || glm::length(q - G) < R + 0.0005f;
            Texel T;
            T.at = uint32_t(j) * uint32_t(w_) + uint32_t(i);
            T.up = away(up, q) * mm; T.low = away(low, q) * mm;
            if (lining) {      // a lid that opens wider than at rest shows its edge: the paint goes a little way over it
                if (std::min(T.up, T.low) > 3.5f) continue;
                T.up = 2.0f * std::max(0.0f, T.up - 1.8f); T.low = 1.0f + 2.0f * std::max(0.0f, T.low - 0.8f);
            }
            if (std::min(T.up, T.low) > 17.0f) continue;
            T.s = glm::dot(q - I, ax) / W;
            T.upper = sm(-1.5f, 1.5f, (q.y - 0.5f * (yU + yL)) * mm);
            const float bx = (q.x - O.x) * side;
            T.beyond = bx > 0.0f ? std::hypot(bx, std::min(q.z - O.z, 0.0f)) * mm : 0.0f;
            T.y = (q.y - O.y) * mm;
            eye_[e].push_back(T);
        }
    }
    // a texel on a shared edge belongs to one triangle only
    std::sort(eye_[e].begin(), eye_[e].end(), [](const Texel& a, const Texel& b) { return a.at < b.at; });
    eye_[e].erase(std::unique(eye_[e].begin(), eye_[e].end(), [](const Texel& a, const Texel& b) { return a.at == b.at; }), eye_[e].end());
}

namespace {
// powder and line of one style at one place; lengths in millimetres (see eyeChart)
template <class T> void eyeStyle(int style, const T& c, float& powder, float& line) {
    const float s = c.s, X = c.beyond, u = c.upper;
    const float hU = u > 0.5f ? c.up : 99.0f, hL = u > 0.5f ? 99.0f : c.low, h = std::min(c.up, c.low);
    auto liner = [&](float w0, float w1, float soft = 0.3f) { const float w = w0 + (w1 - w0) * sm(0.1f, 0.9f, s); return (1.0f - sm(w - soft, w + soft, hU)) * sm(0.03f, 0.22f, s) * (1.0f - sm(0.99f, 1.05f, s)); };
    auto lower = [&](float w, float s0 = 0.2f, float soft = 0.4f) { return (1.0f - sm(w - soft, w + soft, hL)) * sm(s0, s0 + 0.35f, s) * (1.0f - sm(1.0f, 1.06f, s)); };
    auto wing = [&](float len, float deg, float w) {       // from the outer corner up and out, to a point
        if (X <= 0.0f || X >= len) return 0.0f;
        const float t = X / len, y = std::tan(glm::radians(deg)) * X * (0.7f + 0.3f * t), wd = 0.55f * w * std::pow(1.0f - t, 0.75f);
        return 1.0f - sm(wd - 0.3f, wd + 0.2f, std::abs(c.y - y - 0.35f * w * (1.0f - t)));
    };
    auto around = [&](float ru, float rl, float k = 1.0f) { return bell(std::pow(h / (rl + (ru - rl) * u), k)); };
    const float outer = bell((s - 0.62f) / 0.55f);
    powder = line = 0.0f;
    switch (style) {
        case 1: case 3:       // thin liner, full thin liner
            powder = 0.18f * bell(hU / 5.0f) * outer + 0.12f * bell(hL / 2.5f) * sm(0.3f, 0.9f, s);
            line = style == 1 ? liner(0.7f, 1.3f) : std::max({liner(0.7f, 1.5f), 0.9f * lower(0.6f), wing(3.0f, 24.0f, 1.2f)});
            break;
        case 2: powder = 0.95f * around(7.0f, 3.2f) * bell((s - 0.70f) / 0.60f) * (0.55f + 0.45f * u); line = 0.9f * liner(0.7f, 1.4f, 0.5f); break;
        case 4:
            powder = 0.62f * bell((hU - 6.0f) / 3.4f) * bell((s - 0.80f) / 0.36f) + 0.30f * bell(hL / 1.8f) * sm(0.4f, 0.9f, s);
            line = std::max(liner(0.8f, 2.0f), wing(6.5f, 30.0f, 1.9f));
            break;
        case 5: powder = 0.97f * around(7.5f, 5.5f, 1.5f); break;
        case 6: {
            const float r = 6.5f + 4.5f * u, r2 = 3.2f + 2.8f * u;
            powder = 0.95f * (1.0f - sm(0.45f, 1.15f, h / r)); line = 1.0f - sm(0.4f, 1.1f, h / r2);
            break;
        }
        case 7: {
            const float fold = band(hU, 5.4f, 6.8f, 0.5f, 0.7f) * sm(0.08f, 0.32f, s) * (1.0f - sm(0.98f, 1.12f, s));
            powder = 0.5f * around(7.0f, 2.0f) * outer;
            line = std::max({liner(0.9f, 1.9f), wing(5.0f, 26.0f, 2.0f), 0.92f * fold, 0.8f * lower(0.8f, 0.25f)});
            break;
        }
        case 8:
            powder = 0.9f * band(hU, 1.2f, 7.0f, 0.6f, 1.1f) * sm(0.30f, 0.62f, s) * (1.0f - sm(1.0f, 1.14f, s));
            line = std::max(liner(0.7f, 1.3f), 0.6f * lower(0.7f, 0.35f));
            break;
        default: break;
    }
}
}  // namespace

// ------------------------------------------------------------------------------------------------ painting
glm::vec3 MakeupLayer::lowAt(float u, float v) const {
    constexpr int N = 128;
    const float x = std::clamp(u * N - 0.5f, 0.0f, float(N) - 1.001f), y = std::clamp(v * N - 0.5f, 0.0f, float(N) - 1.001f);
    const int i = int(x), j = int(y);
    const float fx = x - float(i), fy = y - float(j);
    const glm::vec3* q = &low_[size_t(j * N + i)];
    return (q[0] * (1.0f - fx) + q[1] * fx) * (1.0f - fy) + (q[N] * (1.0f - fx) + q[N + 1] * fx) * fy;
}

void MakeupLayer::paintFace(const MakeupParams& p) {
    face_ = base_;
    if (p.foundation) {
        const glm::vec3 F = p.foundationMatch ? tone_ : toLinear(p.foundationColor);
        const float shine = 0.5f * shineOf(p.foundationRoughness, 0.0f), keep = 0.85f - 0.45f * p.foundationIntensity;
        for (int j = 0; j < h_; ++j) {
            const float v = (float(j) + 0.5f) / float(h_), y = 1.0f - v;
            if (y < 0.14f || y > 0.83f) continue;
            for (int i = int(0.19f * float(w_)); i < int(0.81f * float(w_)); ++i) {
                const float x = (float(i) + 0.5f) / float(w_);
                float m = foundationShape(x, y);
                if (m < 0.01f) continue;
                if (y > 0.51f && y < 0.67f) m *= 1.0f - lipShape(1, x, y) * 0.9f;
                uint8_t* q = &face_[4 * (size_t(j) * size_t(w_) + size_t(i))];
                const glm::vec3 b = read(q), l = lowAt(x, v);
                const float d = std::clamp(luma(b) / std::max(luma(l), 1e-3f), 0.5f, 1.4f);     // pores, creases and marks stay a little
                coat(q, F * (1.0f + keep * (d - 1.0f)), 0.95f * p.foundationIntensity * m, shine);
            }
        }
        if (p.concealer > 0.0f) for (const auto& E : eye_) for (const Texel& t : E) {
            if (t.upper > 0.5f) continue;
            const float m = sm(0.8f, 2.4f, t.low) * (1.0f - sm(6.0f, 13.0f, t.low)) * sm(-0.05f, 0.18f, t.s) * (1.0f - sm(0.80f, 1.08f, t.s));
            coat(&face_[4 * size_t(t.at)], F * 1.10f, 0.55f * p.concealer * m, shine);
        }
    }
    if (p.blush) {
        const glm::vec3 C = toLinear(p.blushColor);
        const float shine = 0.6f * shineOf(p.blushRoughness, 0.0f);
        for (int j = 0; j < h_; ++j) {
            const float y = 1.0f - (float(j) + 0.5f) / float(h_);
            if (y < 0.26f || y > 0.66f) continue;
            for (int i = 0; i < w_; ++i) {
                const float d = std::abs((float(i) + 0.5f) / float(w_) - kMid);
                if (d < 0.02f || d > 0.36f) continue;
                const float m = blushShape(p.blush, d, y);
                if (m < 0.01f) continue;
                uint8_t* q = &face_[4 * (size_t(j) * size_t(w_) + size_t(i))];
                const glm::vec3 b = read(q);
                // powder lets the skin through: half paint, half filter
                coat(q, 0.5f * C + 0.5f * b * glm::mix(glm::vec3(1.0f), C / std::max(C.x, 0.05f), 0.8f), 0.85f * p.blushIntensity * m, shine, std::sqrt(p.blushIntensity) * m);
            }
        }
    }
}

void MakeupLayer::paintEyes(const MakeupParams& p) {
    if (!p.eyes) return;
    const glm::vec3 A = toLinear(p.eyePrimary), B = toLinear(p.eyeSecondary);
    const float k = std::exp2((p.eyeEdge - 0.5f) * 2.6f), shine = shineOf(p.eyeRoughness, p.eyeMetalness);
    for (const auto& E : eye_) for (const Texel& t : E) {
        float powder, line;
        eyeStyle(p.eyes, t, powder, line);
        uint8_t* q = &out_[4 * size_t(t.at)];
        if (powder > 0.003f) coat(q, A, std::pow(sat(powder), k) * p.eyeOpacity, shine);
        if (line > 0.003f) coat(q, B, std::pow(sat(line), k) * p.eyeOpacity * p.eyeSecondaryStrength, shine);
    }
}

void MakeupLayer::paintLips(const MakeupParams& p) {
    if (!p.lips) return;
    const glm::vec3 C = toLinear(p.lipColor);
    const int i0 = int(0.43f * float(w_)), i1 = int(0.575f * float(w_)), j0 = int((1.0f - 0.672f) * float(h_)), j1 = int((1.0f - 0.512f) * float(h_));
    double sum = 0.0, n = 1e-6;
    for (int j = j0; j < j1; j += 3) for (int i = i0; i < i1; i += 3)
        if (lipShape(1, (float(i) + 0.5f) / float(w_), 1.0f - (float(j) + 0.5f) / float(h_)) > 0.9f) { sum += luma(read(&base_[4 * (size_t(j) * size_t(w_) + size_t(i))])); n += 1.0; }
    const float mean = std::max(0.02f, float(sum / n));
    for (int j = j0; j < j1; ++j) for (int i = i0; i < i1; ++i) {
        const float m = lipShape(p.lips, (float(i) + 0.5f) / float(w_), 1.0f - (float(j) + 0.5f) / float(h_));
        if (m < 0.01f) continue;
        uint8_t* q = &out_[4 * (size_t(j) * size_t(w_) + size_t(i))];
        const float crease = std::clamp(luma(read(&base_[4 * (size_t(j) * size_t(w_) + size_t(i))])) / mean, 0.7f, 1.25f);
        coat(q, C * (0.25f + 0.75f * crease), p.lipOpacity * m, 0.8f * p.lipMetalness);     // the gloss itself is the lip's own roughness
    }
}

GLuint MakeupLayer::update(const Texture2D& skin, const FaceMeshData& mesh, const MakeupParams& p) {
    if (!p.any()) { if (valid_) release(); return 0; }
    if (!skin.isValid() || skin.width() < 256 || skin.height() < 256) return 0;
    const auto& P = mesh.restPositions;
    if (P.empty()) return 0;
    const glm::vec3 probe = P[P.size() / 2] + P[P.size() / 3] * 0.37f + P[P.size() / 7] * 0.11f;
    const bool newSkin = skin.serial() != skinSerial_ || skin.width() != w_ || skin.height() != h_;
    const bool newHead = newSkin || probe != probe_ || P.size() != probeN_;
    if (!newHead && valid_ && p == done_) return tex_;
    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
    if (newSkin) {
        w_ = skin.width(); h_ = skin.height(); skinSerial_ = skin.serial();
        base_.resize(size_t(w_) * size_t(h_) * 4);
        glBindTexture(GL_TEXTURE_2D, skin.id());
        glPixelStorei(GL_PACK_ALIGNMENT, 4);
        glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, base_.data());      // as stored, not decoded
        for (size_t i = 3; i < base_.size(); i += 4) base_[i] = 255;
        constexpr int N = 128;
        std::vector<glm::vec3> a(size_t(N * N), glm::vec3(0.0f)), b;
        for (int j = 0; j < N; ++j) for (int i = 0; i < N; ++i) {
            int n = 0;
            for (int y = j * h_ / N; y < (j + 1) * h_ / N; y += 2) for (int x = i * w_ / N; x < (i + 1) * w_ / N; x += 2, ++n) a[size_t(j * N + i)] += read(&base_[4 * (size_t(y) * size_t(w_) + size_t(x))]);
            a[size_t(j * N + i)] /= float(std::max(n, 1));
        }
        for (int it = 0; it < 4; ++it) {
            b = a;
            for (int j = 1; j + 1 < N; ++j) for (int i = 1; i + 1 < N; ++i) {
                const size_t k = size_t(j * N + i);
                a[k] = 0.25f * b[k] + 0.125f * (b[k - 1] + b[k + 1] + b[k - N] + b[k + N]) + 0.0625f * (b[k - N - 1] + b[k - N + 1] + b[k + N - 1] + b[k + N + 1]);
            }
        }
        low_ = std::move(a);
        tone_ = glm::vec3(0.0f);      // cheeks, forehead, jaw: the cheeks alone are too rosy beside the neck
        for (const glm::vec2& q : {glm::vec2(0.14f, 0.50f), glm::vec2(0.06f, 0.24f), glm::vec2(0.17f, 0.64f)})
            for (float k : {-1.0f, 1.0f}) tone_ += lowAt(kMid + k * q.x, 1.0f - q.y) / 6.0f;
        if (tex_) { glDeleteTextures(1, &tex_); tex_ = 0; }
    }
    if (newHead) {
        probe_ = probe; probeN_ = P.size();
        for (int e = 0; e < 2; ++e) eyeChart(mesh, e);
    }
    MakeupParams a = p, b = done_;      // eyes and lips lie on top: a change there leaves the painted face as it is
    a.eyes = b.eyes = a.lips = b.lips = 0;
    for (const auto& f : makeupFields()) if (f.part == MakeupPart::Eyes || f.part == MakeupPart::Lips) a.*(f.ptr) = b.*(f.ptr) = 0.0f;
    for (const auto& c : makeupColours()) if (c.part == MakeupPart::Eyes || c.part == MakeupPart::Lips) a.*(c.ptr) = b.*(c.ptr) = glm::vec3(0.0f);
    if (newHead || !valid_ || !(a == b)) paintFace(p);
    out_ = face_;
    paintEyes(p);
    paintLips(p);
    if (!tex_) {
        glGenTextures(1, &tex_);
        glBindTexture(GL_TEXTURE_2D, tex_);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_SRGB8_ALPHA8, w_, h_, 0, GL_RGBA, GL_UNSIGNED_BYTE, out_.data());
    } else {
        glBindTexture(GL_TEXTURE_2D, tex_);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w_, h_, GL_RGBA, GL_UNSIGNED_BYTE, out_.data());
    }
    glGenerateMipmap(GL_TEXTURE_2D);
    glBindTexture(GL_TEXTURE_2D, 0);
    done_ = p;
    valid_ = true;
    return tex_;
}

void MakeupLayer::release() {
    if (tex_) glDeleteTextures(1, &tex_);
    tex_ = 0;
    valid_ = false;
    skinSerial_ = 0;
    for (auto* v : {&base_, &face_, &out_}) std::vector<uint8_t>().swap(*v);
}

}  // namespace fb
