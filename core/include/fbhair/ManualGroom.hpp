#pragma once
// Manual (guide-driven) grooming — an XGen-style interactive workflow on top of the fbh::Groom data model.
//
//   ManualGroomDoc
//     └─ GroomDescription (collection / description, kind: scalp hair, brows, lashes, custom)
//          ├─ guides           hand-placed guide curves (CVs in head space, metres)
//          ├─ generator        roots "randomly across the surface" (density per cm², painted density mask),
//          │                   near the guide roots, or along the guide-root line (lashes, brow rows)
//          ├─ primitive attrs  Modifier CV count, length scale, width + width ramp, region map
//          ├─ modifiers        ordered stack: Clump, Noise, Cut, Curl (each with its own ramp)
//          └─ shading          melanin pigment, highlights
//
// buildManualGroom() interpolates every generated strand from its nearest guides (same region only; region maps keep
// partings clean), runs the modifier stack, collides the result against the surface SDF and emits an fbh::Groom that
// the existing GPU strand renderer and guide simulation consume unchanged. Render strands are bound to "driver" guides
// (a Poisson subset of interpolated curves); ManualBinding records how each driver is interpolated from the hand
// guides, so while a guide is being edited manualDriverCurves() re-derives every driver on the CPU (a few thousand
// points) and the GPU re-skins all render strands from them in the vertex shader — no regeneration until release.
//
// The surface is abstract (GroomSurface): makeHeadSurface() adapts a HeadModel, tests use an analytic sphere.

#include "Groom.hpp"
#include "GroomExpr.hpp"

#include <glm/gtc/quaternion.hpp>

#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <functional>
#include <map>
#include <unordered_map>
#include <memory>
#include <string>
#include <vector>

namespace fbh {

// ------------------------------------------------------------------------------------------------ ramps
struct RampKey {
    float pos = 0.0f;
    float value = 1.0f;
};

struct Ramp {
    std::vector<RampKey> keys;
    Ramp() = default;
    Ramp(std::initializer_list<RampKey> k) : keys(k) { sortKeys(); }
    void sortKeys() {
        std::stable_sort(keys.begin(), keys.end(), [](const RampKey& a, const RampKey& b) { return a.pos < b.pos; });
    }
    float eval(float t) const {
        if (keys.empty()) return 1.0f;
        t = glm::clamp(t, 0.0f, 1.0f);
        if (t <= keys.front().pos) return keys.front().value;
        if (t >= keys.back().pos) return keys.back().value;
        for (size_t i = 1; i < keys.size(); ++i) {
            if (t <= keys[i].pos) {
                const float span = std::max(1e-6f, keys[i].pos - keys[i - 1].pos);
                return glm::mix(keys[i - 1].value, keys[i].value, (t - keys[i - 1].pos) / span);
            }
        }
        return keys.back().value;
    }
};

// ------------------------------------------------------------------------------------------------ modifiers
enum class ModType : int { Clump = 0, Noise = 1, Cut = 2, Curl = 3, Frizz = 4 };

inline const char* modTypeName(ModType t) {
    switch (t) {
        case ModType::Clump: return "clump";
        case ModType::Noise: return "noise";
        case ModType::Cut: return "cut";
        case ModType::Curl: return "curl";
        case ModType::Frizz: return "frizz";
    }
    return "clump";
}
inline bool modTypeFromName(const std::string& s, ModType& out) {
    if (s == "clump" || s == "clumping") { out = ModType::Clump; return true; }
    if (s == "noise") { out = ModType::Noise; return true; }
    if (s == "cut") { out = ModType::Cut; return true; }
    if (s == "curl" || s == "coil") { out = ModType::Curl; return true; }
    if (s == "frizz" || s == "flyaways") { out = ModType::Frizz; return true; }
    return false;
}

// XGen-style per-primitive expressions (GroomExpr.hpp, docs/architecture/groom_expression_language.md): a numeric
// attribute written as an expression - "rand(0.05, 0.09)", "value * rand(0.8, 1.2)", "lerp(0.6, 1, root_v)" -
// takes a different value for every strand, stable for a given seed. Breaking uniformity per hair is what keeps a
// groom from looking CG. Only attributes evaluated per strand accept one (exprAttrRange lists them).
struct RandExprs {
    std::map<std::string, Expr> r;   // attribute key -> compiled expression
    bool has(const std::string& k) const { return r.count(k) != 0; }
    bool empty() const { return r.empty(); }
    // compile and store; false (nothing changed) with err filled when the text is invalid
    bool set(const std::string& key, const std::string& text, ExprError& err) {
        Expr e;
        if (!e.compile(text, err)) return false;
        r[key] = std::move(e);
        return true;
    }
    // a lone rand(lo, hi) (what the range slider edits); false for any other expression
    bool range(const std::string& key, glm::vec2& out) const {
        const auto it = r.find(key);
        return it != r.end() && it->second.isPlainRand(out);
    }
    void setRange(const std::string& key, const glm::vec2& range);   // below randExprText
    std::string text(const std::string& key) const {
        const auto it = r.find(key);
        return it == r.end() ? std::string() : it->second.text();
    }
};
// the attributes that accept an expression, with the range their per-strand values are clamped to
inline bool exprAttrRange(const std::string& key, glm::vec2& range) {
    static const std::map<std::string, glm::vec2> k = {
        {"length_scale", {0.05f, 4.0f}}, {"width_mm", {0.005f, 0.6f}}, {"clump", {0.0f, 1.0f}},
        {"magnitude_cm", {0.0f, 10.0f}}, {"amount", {0.0f, 0.95f}}, {"radius_mm", {0.0f, 30.0f}},
        {"period_cm", {0.0f, 30.0f}}, {"magnitude_mm", {0.0f, 20.0f}}};   // the same ranges groom ops accept
    const auto it = k.find(key);
    if (it == k.end()) return false;
    range = it->second;
    return true;
}
// "rand(0.05, 0.09)" (spaces optional) -> (lo, hi); false if the text is not such an expression
inline bool parseRandExpr(const std::string& t, glm::vec2& out) {
    std::string s;
    for (char c : t) if (!std::isspace(static_cast<unsigned char>(c))) s += c;
    if (s.size() < 8 || s.compare(0, 5, "rand(") != 0 || s.back() != ')') return false;
    const std::string body = s.substr(5, s.size() - 6);
    const size_t comma = body.find(',');
    if (comma == std::string::npos) return false;
    try {
        size_t u = 0, v = 0;
        const float a = std::stof(body.substr(0, comma), &u), b = std::stof(body.substr(comma + 1), &v);
        if (u != comma || v != body.size() - comma - 1 || !std::isfinite(a) || !std::isfinite(b)) return false;
        out = glm::vec2(std::min(a, b), std::max(a, b));
        return true;
    } catch (...) { return false; }
}
inline std::string randExprText(const glm::vec2& r) {
    char b[64];
    std::snprintf(b, sizeof b, "rand(%g, %g)", double(r.x), double(r.y));
    return b;
}
inline void RandExprs::setRange(const std::string& key, const glm::vec2& range) {
    ExprError err;
    Expr e;
    if (e.compile(randExprText(glm::vec2(std::min(range.x, range.y), std::max(range.x, range.y))), err)) r[key] = std::move(e);
}

struct GroomModifier {
    ModType type = ModType::Clump;
    std::string name;
    bool enabled = true;
    uint32_t seed = 7;
    // Clump: strands converge on clump-centre strands. clumpScale is the remaining spread along the strand
    // (1 = untouched, 0 = on the centre strand), XGen "Clump Scale".
    float clump = 1.0f;
    Ramp clumpScale{{0.0f, 1.0f}, {1.0f, 0.2f}};
    float clumpDensity = 1.2f;     // clump centres per cm²
    float clumpVariance = 0.25f;   // random per-clump strength reduction 0..1
    bool clumpUseGuides = false;   // clump centres at the guides (XGen clump "setup maps" from guides) instead of by density
    // Noise: displacement perpendicular to the strand
    float magnitude = 0.3f;        // cm
    float frequency = 3.0f;        // undulations along the strand
    Ramp magScale{{0.0f, 0.0f}, {1.0f, 1.0f}};
    float correlation = 0.2f;      // 0 every strand differs .. 1 neighbouring strands move together
    float preserveLength = 1.0f;   // 0..1
    // Cut: shorten strands (mean fraction removed, randomised per strand)
    float cutAmount = 0.12f;
    float cutRandom = 1.0f;
    // Curl: helix around the strand
    float curlRadiusMm = 3.0f;
    float curlCount = 4.0f;        // turns along the full strand (used when curlPeriodCm == 0)
    float curlPeriodCm = 0.0f;     // > 0: one turn per this length, so short and long strands curl alike
    // neighbouring strands coil together into ringlets: roots in the same ~curlGroupMm cell share the curl phase
    // and turn count (1 = locked ringlets, 0 = every strand curls on its own, which reads as a wiry net)
    float curlCoherence = 0.75f;
    float curlGroupMm = 8.0f;
    Ramp curlScale{{0.0f, 0.0f}, {0.2f, 1.0f}, {1.0f, 1.0f}};
    // Frizz: fine uncorrelated kinks on a fraction of the strands, growing toward the tip (XGen Frizz); a few of
    // them become flyaways (larger, lower-frequency strays)
    float frizzMm = 2.0f;
    float frizzFrequency = 9.0f;   // kinks along the strand
    float frizzFraction = 0.35f;   // strands affected
    float flyawayFraction = 0.04f; // strands that stray (of all strands)
    Ramp frizzScale{{0.0f, 0.0f}, {0.4f, 0.4f}, {1.0f, 1.0f}};
    RandExprs expr;                // per-strand rand(lo, hi) attributes (clump, magnitude_cm, amount, radius_mm, period_cm, magnitude_mm)
};

// ------------------------------------------------------------------------------------------------ descriptions
enum class DescKind : int { Scalp = 0, Brows = 1, Lashes = 2, Custom = 3 };
enum class GenArea : int { Surface = 0, NearGuides = 1, AlongGuides = 2 };

inline const char* descKindName(DescKind k) {
    switch (k) {
        case DescKind::Scalp: return "scalp";
        case DescKind::Brows: return "brows";
        case DescKind::Lashes: return "lashes";
        case DescKind::Custom: return "custom";
    }
    return "scalp";
}
inline bool descKindFromName(const std::string& s, DescKind& out) {
    if (s == "scalp" || s == "hair" || s == "head_hair") { out = DescKind::Scalp; return true; }
    if (s == "brows" || s == "brow" || s == "eyebrows") { out = DescKind::Brows; return true; }
    if (s == "lashes" || s == "lash" || s == "eyelashes") { out = DescKind::Lashes; return true; }
    if (s == "custom") { out = DescKind::Custom; return true; }
    return false;
}
inline const char* genAreaName(GenArea a) {
    switch (a) {
        case GenArea::Surface: return "surface";
        case GenArea::NearGuides: return "near_guides";
        case GenArea::AlongGuides: return "along_guides";
    }
    return "surface";
}
inline bool genAreaFromName(const std::string& s, GenArea& out) {
    if (s == "surface" || s == "random") { out = GenArea::Surface; return true; }
    if (s == "near_guides" || s == "near") { out = GenArea::NearGuides; return true; }
    if (s == "along_guides" || s == "along") { out = GenArea::AlongGuides; return true; }
    return false;
}

// absorption that gives a dyed fibre this colour (sRGB); the inverse of melaninAlbedo's exp(-1.6 sigma)
inline glm::vec3 dyeSigma(const glm::vec3& srgb) {
    glm::vec3 s;
    for (int c = 0; c < 3; ++c) s[c] = -std::log(std::clamp(std::pow(std::clamp(srgb[c], 0.0f, 1.0f), 2.2f), 0.004f, 0.92f)) / 1.6f;
    return s;
}

struct GuideCurve {
    std::vector<glm::vec3> cv;     // cv[0] = root on the surface; head space, metres
    glm::vec3 n{0.0f, 1.0f, 0.0f}; // surface normal at the root
    bool pinned = false;           // brushes leave it alone
};

struct GroomDescription {
    std::string name = "HeadHair_desc";
    std::string collection = "Hair_coll";
    DescKind kind = DescKind::Scalp;
    bool visible = true;
    // generator
    GenArea area = GenArea::Surface;
    float density = 140.0f;        // strands per cm² (AlongGuides: per cm of guide-root line)
    float nearRadiusMm = 5.0f;     // NearGuides: root area around the guide roots; AlongGuides: row jitter
    uint32_t seed = 0;
    int maxStrands = 60000;
    float hairlineOffsetMm = 0.0f; // shifts the natural hairline (negative = lower); keeps the mask empty so the hairline stays a continuous signed distance
    float napeOffsetMm = 0.0f;
    std::vector<float> mask;       // density mask per surface vertex (empty = 1 everywhere)
    std::vector<uint8_t> region;   // region map per surface vertex (empty = region 0 everywhere)
    std::vector<uint8_t> tint;     // painted dye per surface vertex: r, g, b (sRGB), amount (empty = none)
    // primitive attributes
    int cvCount = 20;              // points per generated strand (XGen "Modifier CV Count")
    float lengthScale = 1.0f;
    float widthMm = 0.07f;
    Ramp widthRamp{{0.0f, 1.0f}, {0.85f, 0.75f}, {1.0f, 0.15f}};
    RandExprs expr;                // per-strand rand(lo, hi) attributes (width_mm, length_scale)
    float volumeMm = 0.0f;         // root lift / body: strands stand off the head by up to this much (layered)
    float hairlineSoftness = 0.0f; // 0..1: fine, short vellus hairs and thinner strands where the mask fades (hairline)
    float stiffness = 0.55f;       // simulation shape stiffness 0..1
    bool simulate = true;          // false: kinematic (brows, lashes)
    // shading
    float eumelanin = 6.0f;
    float pheomelanin = 0.6f;
    float pigmentVariation = 0.10f;
    float highlightFraction = 0.0f;
    float highlightEumelanin = 2.0f;
    float highlightPheomelanin = 2.5f;
    std::vector<GroomModifier> modifiers;
    std::vector<GuideCurve> guides;
};

struct ManualGroomDoc {
    std::string name = "manual_groom";
    std::vector<GroomDescription> descs;
    int active = 0;
    size_t surfaceVerts = 0;       // vertex count the masks / region maps were painted on
    int guidePoints = 20;          // driver-guide resolution (simulation / GPU skinning)
    float tipLighten = 0.08f;
    // total render points: strands past it are dropped (reported as budget_dropped). 2M kept 26k of long_curly's 60k
    // requested strands; 5M keeps all of them (4.6M points; GTX 950M: +~0.5 GB RAM, +~0.45 GB VRAM; the interactive
    // tier's adaptive budget decides how many are drawn)
    int pointBudget = 5000000;

    GroomDescription* activeDesc() { return (active >= 0 && active < int(descs.size())) ? &descs[size_t(active)] : nullptr; }
    const GroomDescription* activeDesc() const { return (active >= 0 && active < int(descs.size())) ? &descs[size_t(active)] : nullptr; }
    int find(const std::string& name) const {
        for (size_t i = 0; i < descs.size(); ++i) if (descs[i].name == name) return int(i);
        return -1;
    }
};

inline GroomModifier makeModifier(ModType t, const std::string& name) {
    GroomModifier m;
    m.type = t;
    m.name = name;
    return m;
}

// next free modifier name ("Clumping1", "Noise2", ...)
inline std::string nextModifierName(const GroomDescription& d, ModType t) {
    const char* base = t == ModType::Clump ? "Clumping" : t == ModType::Noise ? "Noise" : t == ModType::Cut ? "Cut" : t == ModType::Curl ? "Curl" : "Frizz";
    for (int i = 1; i < 1000; ++i) {
        std::string n = std::string(base) + std::to_string(i);
        bool used = false;
        for (const auto& m : d.modifiers) used = used || m.name == n;
        if (!used) return n;
    }
    return base;
}

// Starting values per kind (artist presets; every value stays editable).
inline GroomDescription makeDescription(DescKind kind, const std::string& name, const std::string& collection) {
    GroomDescription d;
    d.kind = kind;
    d.name = name;
    d.collection = collection;
    switch (kind) {
        case DescKind::Scalp: {
            d.area = GenArea::Surface;
            d.density = 140.0f;
            d.cvCount = 20;
            d.widthMm = 0.07f;
            d.volumeMm = 5.0f;
            d.hairlineSoftness = 0.6f;
            d.simulate = true;
            d.stiffness = 0.55f;
            auto c = makeModifier(ModType::Clump, "Clumping1");
            c.clump = 0.85f;
            c.clumpDensity = 1.2f;
            auto n = makeModifier(ModType::Noise, "Noise1");
            n.magnitude = 0.2f;
            n.frequency = 3.0f;
            n.correlation = 0.3f;
            d.modifiers = {c, n};
        } break;
        case DescKind::Brows: {
            d.area = GenArea::NearGuides;
            d.nearRadiusMm = 3.5f;
            d.density = 260.0f;
            d.maxStrands = 2400;
            d.cvCount = 8;
            d.widthMm = 0.06f;
            d.widthRamp = Ramp{{0.0f, 1.0f}, {1.0f, 0.2f}};
            d.simulate = false;
            d.eumelanin = 7.0f;
            d.pheomelanin = 0.5f;
            auto c = makeModifier(ModType::Clump, "Clumping1");
            c.clump = 0.45f;
            c.clumpDensity = 8.0f;
            c.clumpScale = Ramp{{0.0f, 1.0f}, {1.0f, 0.45f}};
            auto n = makeModifier(ModType::Noise, "Noise1");
            n.magnitude = 0.04f;
            n.frequency = 1.5f;
            n.correlation = 0.0f;
            d.modifiers = {c, n};
        } break;
        case DescKind::Lashes: {
            d.area = GenArea::AlongGuides;
            d.nearRadiusMm = 0.6f;
            d.density = 55.0f;          // lashes per cm of lid margin
            d.maxStrands = 600;
            d.cvCount = 8;
            d.widthMm = 0.09f;
            d.widthRamp = Ramp{{0.0f, 1.0f}, {1.0f, 0.15f}};
            d.simulate = false;
            d.eumelanin = 10.0f;
            d.pheomelanin = 0.2f;
            auto c = makeModifier(ModType::Clump, "Clumping1");
            c.clump = 0.6f;
            c.clumpDensity = 30.0f;
            c.clumpScale = Ramp{{0.0f, 1.0f}, {1.0f, 0.35f}};
            auto n = makeModifier(ModType::Noise, "Noise1");
            n.magnitude = 0.02f;
            n.frequency = 1.0f;
            n.correlation = 0.0f;
            d.modifiers = {c, n};
        } break;
        case DescKind::Custom: {
            d.area = GenArea::Surface;
            d.density = 80.0f;
            d.cvCount = 12;
            d.widthMm = 0.06f;
            d.simulate = false;
        } break;
    }
    return d;
}

// ------------------------------------------------------------------------------------------------ surface
struct GroomSurface {
    std::vector<glm::vec3> V, N;           // vertices, unit normals
    std::vector<glm::uvec3> T;             // triangles
    std::vector<float> triArea;            // m²
    std::vector<glm::vec3> triCent;
    std::vector<float> triRad;             // bounding-sphere radius about triCent
    std::vector<uint8_t> triScalp;         // 1 = scalp hair can grow here
    std::vector<uint8_t> triSkin;          // 1 = skin (face descriptions)
    std::vector<float> hairPrior;          // per vertex: default scalp density 0..1 (the head's natural hairline); empty = 1
    std::vector<float> hairSd;             // per vertex: signed distance to the natural hairline (m, > 0 inside); may be empty
    std::vector<float> earAux;             // per vertex: 0 at the ear .. 1 away from it (scalp layer fade); may be empty
    glm::vec3 C{0.0f};                     // head centre (spherical coordinates)
    std::function<float(const glm::vec3&, glm::vec3&)> sdf;        // signed distance (> 0 outside), gradient
    std::function<float(const glm::vec3&, glm::vec3&)> sdfExact;   // optional exact SDF (BVH + body solids)
    std::function<bool(const glm::vec3&, float)> onAuricle;        // optional auricle / concha exclusion
    std::function<bool(const glm::vec3&, const glm::vec3&)> segEntersEarPinna;   // optional outer-ear crossing test
    std::function<bool(const glm::vec3&, const glm::vec3&, glm::vec3&, glm::vec3&)> segmentCrossesSkin;   // optional exact skin crossing above bust cut
    std::function<bool(glm::vec3&, float)> earMaskPushOut;         // optional 2D silhouette push out of ear
    std::function<bool(glm::vec3&, const glm::vec3&)> clampEar;    // optional high-res auricle volume clamp
    std::function<bool(std::vector<glm::vec3>&)> clearOuterEar;    // optional smooth whole-strand ear clearance
    std::function<float(const glm::vec3&, const glm::vec3&, float, float)> scalpDist;   // optional hairline signed distance with offsets (m)

    bool valid() const { return !T.empty() && bool(sdf); }

    void finalize() {
        triArea.resize(T.size());
        triCent.resize(T.size());
        triRad.resize(T.size());
        for (size_t i = 0; i < T.size(); ++i) {
            const glm::vec3 &a = V[T[i].x], &b = V[T[i].y], &c = V[T[i].z];
            triArea[i] = 0.5f * glm::length(glm::cross(b - a, c - a));
            triCent[i] = (a + b + c) / 3.0f;
            triRad[i] = std::max({glm::length(a - triCent[i]), glm::length(b - triCent[i]), glm::length(c - triCent[i])});
        }
        if (triScalp.size() != T.size()) triScalp.assign(T.size(), 1);
        if (triSkin.size() != T.size()) triSkin.assign(T.size(), 1);
    }

    // azimuth 0 = face (+z), 90 = +x (subject's left), 180 = back; elevation up
    static glm::vec3 sphDir(float azDeg, float elDeg) {
        const float az = glm::radians(azDeg), el = glm::radians(elDeg);
        return glm::vec3(std::sin(az) * std::cos(el), std::sin(el), std::cos(az) * std::cos(el));
    }
    void toSph(const glm::vec3& p, float& azDeg, float& elDeg) const {
        const glm::vec3 d = safeNorm(p - C, glm::vec3(0, 1, 0));
        azDeg = glm::degrees(std::atan2(d.x, d.z));
        elDeg = glm::degrees(std::asin(glm::clamp(d.y, -1.0f, 1.0f)));
    }

    // nearest triangle hit along the ray (Möller–Trumbore); triangles filtered by `allow` when given
    bool raycast(const glm::vec3& ro, const glm::vec3& rd, glm::vec3& hitP, glm::vec3& hitN, int* triOut = nullptr,
                 const std::vector<uint8_t>* allow = nullptr) const {
        float best = 1e30f;
        int bi = -1;
        glm::vec3 bb(0.0f);
        const glm::vec3 d = safeNorm(rd, glm::vec3(0, 0, -1));
        for (size_t i = 0; i < T.size(); ++i) {
            if (allow && !(*allow)[i]) continue;
            // bounding-sphere reject
            const glm::vec3 oc = triCent[i] - ro;
            const float tc = glm::dot(oc, d);
            if (tc < -triRad[i]) continue;
            const float d2 = glm::dot(oc, oc) - tc * tc;
            if (d2 > triRad[i] * triRad[i]) continue;
            const glm::vec3 &a = V[T[i].x], &b = V[T[i].y], &c = V[T[i].z];
            const glm::vec3 e1 = b - a, e2 = c - a;
            const glm::vec3 pv = glm::cross(d, e2);
            const float det = glm::dot(e1, pv);
            if (std::abs(det) < 1e-12f) continue;
            const float inv = 1.0f / det;
            const glm::vec3 tv = ro - a;
            const float u = glm::dot(tv, pv) * inv;
            if (u < 0.0f || u > 1.0f) continue;
            const glm::vec3 qv = glm::cross(tv, e1);
            const float v = glm::dot(d, qv) * inv;
            if (v < 0.0f || u + v > 1.0f) continue;
            const float t = glm::dot(e2, qv) * inv;
            if (t > 1e-6f && t < best) { best = t; bi = int(i); bb = glm::vec3(1.0f - u - v, u, v); }
        }
        if (bi < 0) return false;
        const glm::uvec3& t = T[size_t(bi)];
        hitP = ro + d * best;
        hitN = safeNorm(N[t.x] * bb.x + N[t.y] * bb.y + N[t.z] * bb.z, glm::cross(V[t.y] - V[t.x], V[t.z] - V[t.x]));
        if (triOut) *triOut = bi;
        return true;
    }

    // outermost surface point along a head-spherical direction (a ray from outside toward the centre)
    bool surfacePoint(float azDeg, float elDeg, glm::vec3& p, glm::vec3& n) const {
        const glm::vec3 dir = sphDir(azDeg, elDeg);
        return raycast(C + dir * 0.45f, -dir, p, n);
    }

    int nearestVertex(const glm::vec3& p) const {
        int bi = -1;
        float bd = 1e30f;
        for (size_t i = 0; i < V.size(); ++i) {
            const glm::vec3 d = V[i] - p;
            const float dd = glm::dot(d, d);
            if (dd < bd) { bd = dd; bi = int(i); }
        }
        return bi;
    }
    glm::vec3 normalAt(const glm::vec3& p) const {
        glm::vec3 g(0.0f, 1.0f, 0.0f);
        if (sdf) sdf(p, g);
        return safeNorm(g, glm::vec3(0, 1, 0));
    }
    // project a point onto the surface along the SDF gradient (a few Newton steps)
    glm::vec3 projectToSurface(glm::vec3 p, float liftM = 0.0f) const {
        if (!sdf) return p;
        for (int it = 0; it < 4; ++it) {
            glm::vec3 g;
            const float d = sdf(p, g);
            p -= safeNorm(g, glm::vec3(0, 1, 0)) * (d - liftM);
        }
        return p;
    }
};

// density mask a description uses at vertex v: the painted mask, else the natural hairline (scalp) or 1
inline float maskAt(const GroomSurface& S, const GroomDescription& D, size_t v) {
    if (D.mask.size() == S.V.size()) return D.mask[v];
    if (D.kind == DescKind::Scalp && S.hairPrior.size() == S.V.size()) return S.hairPrior[v];
    return 1.0f;
}

// natural hairline prior from a signed distance (m, > 0 inside): full density inside, fading out over 6 mm past it
inline float hairPriorFromSd(float sd) { return glm::smoothstep(-0.006f, 0.0f, sd); }

// density mask inside triangle t at barycentric (w0, w1, w2). The natural hairline interpolates the signed distance and
// fades it there, so the 6 mm band holds whatever the triangle size (interpolating the per-vertex prior instead smeared a
// coarse forehead triangle's one hairline vertex across its whole area); a painted mask interpolates linearly.
inline float maskInTri(const GroomSurface& S, const GroomDescription& D, const glm::uvec3& t, float w0, float w1, float w2) {
    if (D.mask.size() != S.V.size() && D.kind == DescKind::Scalp && S.hairPrior.size() == S.V.size() &&
        S.hairSd.size() == S.V.size())
        return hairPriorFromSd(w0 * S.hairSd[t.x] + w1 * S.hairSd[t.y] + w2 * S.hairSd[t.z]);
    return w0 * maskAt(S, D, t.x) + w1 * maskAt(S, D, t.y) + w2 * maskAt(S, D, t.z);
}

// mean density mask over triangle t (7-point quadrature where the vertices differ; exact for a linear mask)
inline float maskMeanTri(const GroomSurface& S, const GroomDescription& D, const glm::uvec3& t) {
    const float m0 = maskAt(S, D, t.x), m1 = maskAt(S, D, t.y), m2 = maskAt(S, D, t.z);
    if (std::max(m0, std::max(m1, m2)) - std::min(m0, std::min(m1, m2)) <= 1e-4f) return (m0 + m1 + m2) / 3.0f;
    const float c = 9.0f / 20.0f, e = 1.0f / 20.0f, mid = 2.0f / 15.0f;   // centroid, vertices, edge midpoints
    return c * maskInTri(S, D, t, 1.f / 3, 1.f / 3, 1.f / 3) +
           e * (maskInTri(S, D, t, 1, 0, 0) + maskInTri(S, D, t, 0, 1, 0) + maskInTri(S, D, t, 0, 0, 1)) +
           mid * (maskInTri(S, D, t, .5f, .5f, 0) + maskInTri(S, D, t, 0, .5f, .5f) + maskInTri(S, D, t, .5f, 0, .5f));
}

// Head adapter: the head mesh skin triangles, scalp triangles inside the hairline (same eligibility as
// HeadModel::sampleScalp, with a 1 cm margin so painting decides the final hairline), the exact union SDF.
inline std::shared_ptr<GroomSurface> makeHeadSurface(const HeadModel& H) {
    auto S = std::make_shared<GroomSurface>();
    const auto& bv = H.bvh;
    S->V.resize(bv.V.size());
    S->N.resize(bv.V.size());
    for (size_t i = 0; i < bv.V.size(); ++i) {
        S->V[i] = toGlm(bv.V[i]);
        S->N[i] = i < bv.vnorm.size() ? safeNorm(toGlm(bv.vnorm[i]), glm::vec3(0, 1, 0)) : glm::vec3(0, 1, 0);
    }
    S->T.reserve(bv.tris.size());
    S->triScalp.reserve(bv.tris.size());
    S->triSkin.reserve(bv.tris.size());
    for (const auto& t : bv.tris) {
        S->T.push_back(glm::uvec3(uint32_t(t.i0), uint32_t(t.i1), uint32_t(t.i2)));
        const bool skin = t.region == 0;
        S->triSkin.push_back(skin ? 1 : 0);
        bool scalp = skin;
        if (scalp) {
            const glm::vec3 c = toGlm(t.cent), fn = toGlm(t.fnorm);
            scalp = c.y >= H.C.y - 0.155f && H.scalpDist(c, fn, 0.0f, 0.0f) >= -0.025f &&
                    !H.onAuricle(c) &&
                    glm::dot(fn, safeNorm(c - H.C, glm::vec3(0, 1, 0))) >= 0.15f;
        }
        S->triScalp.push_back(scalp ? 1 : 0);
    }
    S->C = H.C;
    const HeadModel* hp = &H;
    S->sdf = [hp](const glm::vec3& p, glm::vec3& g) { return hp->sdf(p, g); };
    S->sdfExact = [hp](const glm::vec3& p, glm::vec3& g) { return hp->sdfExact(p, g); };
    S->onAuricle = [hp](const glm::vec3& p, float pad) { return hp->onAuricle(p, pad); };
    S->segEntersEarPinna = [hp](const glm::vec3& a, const glm::vec3& b) {
        return hp->anat.segmentEntersOuterEarPinna(toV(a), toV(b), true);
    };
    S->segmentCrossesSkin = [hp](const glm::vec3& a, const glm::vec3& b, glm::vec3& hitP, glm::vec3& hitN) {
        double t = 0.0;
        v5h7::Vec3 nrm;
        double tMin = 1e-4;
        const v5h7::Vec3 va = toV(a), vb = toV(b);
        for (int tries = 0; tries < 4 && tMin < 1.0 - 1e-4; ++tries) {
            if (!hp->bvh.segmentCrosses(va, vb, t, nrm, tMin, 1.0 - 1e-4)) return false;
            const glm::vec3 hp3 = glm::mix(a, b, float(t));
            if (hp3.y >= hp->meshBottomY + 0.015f) {
                hitP = hp3;
                hitN = safeNorm(toGlm(nrm), glm::vec3(0, 1, 0));
                return true;
            }
            tMin = t + 1e-4;
        }
        return false;
    };
    S->earMaskPushOut = [hp](glm::vec3& p, float pad) { return hp->earMaskPushOut(p, pad); };
    S->clampEar = [hp](glm::vec3& p, const glm::vec3& prev) { return hp->clampEar(p, prev); };
    S->scalpDist = [hp](const glm::vec3& p, const glm::vec3& n, float hl, float np) { return hp->scalpDist(p, n, hl, np); };
    S->clearOuterEar = [hp](std::vector<glm::vec3>& sp) {
        if (sp.size() < 2) return false;
        std::vector<v5h7::Vec3> vp(sp.size());
        for (size_t k = 0; k < sp.size(); ++k) vp[k] = toV(sp[k]);
        if (!v5h7::smoothClearStrandFromOuterEar(hp->bvh, hp->anat, vp, false, true)) return false;
        for (size_t k = 1; k < sp.size(); ++k) sp[k] = toGlm(vp[k]);
        return true;
    };
    S->finalize();
    // the collision SDF is a union with the ears and body capsules (neck): skin buried in it (nape under the neck capsule)
    // grows no roots, or the strands would start inside a collider
    for (size_t t = 0; t < S->T.size(); ++t) {
        glm::vec3 g;
        if ((S->triScalp[t] || S->triSkin[t]) && S->sdf(S->triCent[t], g) < -0.0015f) S->triScalp[t] = S->triSkin[t] = 0;
    }
    // natural hairline: scalp eligibility keeps a 1 cm margin so a painted mask can move the hairline; an unpainted scalp
    // description grows inside the head's own hairline only
    S->hairPrior.resize(S->V.size());
    S->hairSd.resize(S->V.size());
    S->earAux.resize(S->V.size());
    for (size_t i = 0; i < S->V.size(); ++i) {
        S->hairSd[i] = H.scalpDist(S->V[i], S->N[i], 0.0f, 0.0f);
        S->hairPrior[i] = hairPriorFromSd(S->hairSd[i]);
        S->earAux[i] = glm::smoothstep(0.002f, 0.015f, H.earMaskDist(S->V[i], true));
    }
    return S;
}

// ------------------------------------------------------------------------------------------------ guide tools
// Flow direction names understood by growGuide / the typed command API.
inline bool flowDirection(const GroomSurface& S, const std::string& mode, const glm::vec3& root, const glm::vec3& n, glm::vec3& out) {
    glm::vec3 d(0.0f);
    if (mode == "down" || mode == "fall" || mode.empty()) d = glm::vec3(0, -1, 0);
    else if (mode == "back" || mode == "swept_back") d = glm::vec3(0, 0, -1);
    else if (mode == "forward" || mode == "front") d = glm::vec3(0, 0, 1);
    else if (mode == "left") d = glm::vec3(1, 0, 0);           // subject's left (+x)
    else if (mode == "right") d = glm::vec3(-1, 0, 0);
    else if (mode == "up") d = glm::vec3(0, 1, 0);
    else if (mode == "out" || mode == "normal") d = n;
    else if (mode == "radial") {                                // away from the crown, then down
        const glm::vec3 crown = S.C + glm::vec3(0.0f, 0.09f, -0.03f);
        d = safeNorm(projT(root - crown, n), glm::vec3(0, -1, 0));
    } else if (mode == "lateral") {                             // away from the mid-sagittal plane (brows: toward the temple)
        d = glm::vec3(root.x >= S.C.x ? 1.0f : -1.0f, 0.0f, 0.0f);
    } else return false;
    out = d;
    return true;
}

// Grow a guide from `root` along `dir` (tangent-plane projected, lifted off the surface by `lift`), bending toward
// `gravity` with bending length bendLenM, collided against the surface SDF. cvCount >= 2.
inline std::vector<glm::vec3> growGuide(const GroomSurface& S, const glm::vec3& root, const glm::vec3& n, const glm::vec3& dir,
                                        float lengthM, int cvCount, float lift = 0.3f, float bendLenM = 0.06f,
                                        const glm::vec3& gravity = glm::vec3(0, -1, 0), float clearanceM = 0.0015f) {
    cvCount = std::max(2, cvCount);
    lengthM = std::max(0.001f, lengthM);
    std::vector<glm::vec3> cv;
    cv.reserve(size_t(cvCount));
    const glm::vec3 nn = safeNorm(n, glm::vec3(0, 1, 0));
    cv.push_back(root);
    const float seg = lengthM / float(cvCount - 1);
    glm::vec3 t = projT(dir, nn);
    glm::vec3 d = glm::length(t) > 1e-4f ? glm::normalize(t) : nn;
    d = safeNorm(d * (1.0f - glm::clamp(lift, 0.0f, 1.0f)) + nn * glm::clamp(lift, 0.0f, 1.0f), nn);
    const glm::vec3 grav = safeNorm(gravity, glm::vec3(0, -1, 0));
    for (int k = 1; k < cvCount; ++k) {
        const float s = float(k) * seg;
        d = safeNorm(d + grav * (seg / std::max(1e-3f, bendLenM)), d);
        glm::vec3 p = cv.back() + d * seg;
        if (S.sdf) {
            glm::vec3 g;
            const float clear = clearanceM * glm::clamp(s / 0.02f, 0.25f, 1.0f);
            const float sd = S.sdf(p, g);
            if (sd < clear) {
                p += safeNorm(g, nn) * (clear - sd);
                p = cv.back() + safeNorm(p - cv.back(), d) * seg;
                d = safeNorm(p - cv.back(), d);
            }
        }
        cv.push_back(p);
    }
    return cv;
}

inline std::vector<float> segLengths(const std::vector<glm::vec3>& c) {
    std::vector<float> s;
    for (size_t i = 1; i < c.size(); ++i) s.push_back(glm::length(c[i] - c[i - 1]));
    return s;
}
// follow-the-leader: restore segment lengths from the root outward, keeping each segment's direction
inline void restoreLengths(std::vector<glm::vec3>& c, const std::vector<float>& seg) {
    for (size_t k = 1; k < c.size() && k - 1 < seg.size(); ++k) {
        const glm::vec3 dir = safeNorm(c[k] - c[k - 1], k >= 2 ? safeNorm(c[k - 1] - c[k - 2]) : glm::vec3(0, -1, 0));
        c[k] = c[k - 1] + dir * seg[k - 1];
    }
}
// Push point p out of the surface to `clear`. `prev` is its predecessor, already resolved; segLen the segment's length
// before collision. A few projections along the SDF gradient handle concave junctions of the sampled union SDF (neck /
// shoulder). The gradient only leads back out the way the point went in when it is shallow: from deep inside, the
// nearest surface may be an inner one (the orbits, the mouth) 10+ cm away, and following it drew straight segments
// through the head that showed as dark strokes on the forehead. A push that would leave the point further than 1.5
// segment lengths (+ 2 mm) from its predecessor is refused: the point is placed from the predecessor instead, at the
// segment length with its inward component removed, so it slides along the skin.
inline void collidePointExact(const GroomSurface& S, const glm::vec3& prev, glm::vec3& p, float clear,
                              const glm::vec3& fallbackN) {
    if (!S.sdfExact) return;
    glm::vec3 g;
    const bool nearEar = S.onAuricle && S.onAuricle(p, 0.012f);
    if (!nearEar && S.sdf(p, g) >= clear + 0.016f) return;
    for (int it = 0; it < 6; ++it) {
        const float sd = S.sdfExact(p, g);
        if (sd >= clear) break;
        if (glm::length(g) < 0.5f) g = safeNorm(p - S.C, fallbackN);
        p += safeNorm(g, fallbackN) * (clear + 0.0002f - sd);
    }
    if (S.clampEar) S.clampEar(p, prev);
    if (S.sdfExact(p, g) < 0.0f && S.sdfExact(prev, g) >= clear) {
        float lo = 0.0f, hi = 1.0f;
        for (int it = 0; it < 8; ++it) {
            const float mid = 0.5f * (lo + hi);
            if (S.sdfExact(glm::mix(prev, p, mid), g) >= clear) lo = mid; else hi = mid;
        }
        p = glm::mix(prev, p, lo);
    }
}

inline void collidePoint(const GroomSurface& S, const glm::vec3& prev, glm::vec3& p, float segLen, float clear,
                         const glm::vec3& fallbackN) {
    glm::vec3 g;
    float sd = S.sdf(p, g);
    if (sd < clear - 1e-5f) {
        glm::vec3 q = p;
        for (int it = 0; it < 4 && sd < clear - 1e-5f; ++it) {
            q += safeNorm(g, fallbackN) * (clear - sd);
            sd = S.sdf(q, g);
        }
        if (glm::length(q - prev) <= 1.5f * segLen + 0.002f) {
            p = q;
        } else {
            glm::vec3 gp;
            S.sdf(prev, gp);
            const glm::vec3 n = safeNorm(gp, fallbackN);
            const glm::vec3 d = p - prev;
            glm::vec3 t = d - n * std::min(0.0f, glm::dot(d, n));
            t = glm::length(t) > 1e-7f ? glm::normalize(t) : n;
            q = prev + t * segLen;
            for (int it = 0; it < 3; ++it) {   // settle onto the clearance shell (shallow now)
                sd = S.sdf(q, g);
                if (sd >= clear - 1e-5f) break;
                q += safeNorm(g, n) * (clear - sd);
            }
            if (sd < clear - 1e-5f && S.sdf(prev, gp) >= clear) {
                float lo = 0.0f, hi = 1.0f;
                for (int it = 0; it < 8; ++it) {
                    const float mid = 0.5f * (lo + hi);
                    if (S.sdf(glm::mix(prev, q, mid), g) >= clear) lo = mid; else hi = mid;
                }
                q = glm::mix(prev, q, lo);
            }
            p = q;
        }
    }
    collidePointExact(S, prev, p, clear, fallbackN);
}

// push points (except the root) out of the surface
inline void collideCurve(const GroomSurface& S, std::vector<glm::vec3>& c, float clearanceM) {
    if (!S.sdf) return;
    glm::vec3 prevOrig = c.empty() ? glm::vec3(0.0f) : c[0];
    for (size_t k = 1; k < c.size(); ++k) {
        const glm::vec3 orig = c[k];
        collidePoint(S, c[k - 1], c[k], glm::length(orig - prevOrig), clearanceM, glm::vec3(0, 1, 0));
        prevOrig = orig;
    }
}
// change a curve's length: trim, or extend along the tip direction; keeps the point count
inline void setCurveLength(std::vector<glm::vec3>& c, float lengthM) {
    if (c.size() < 2) return;
    const int n = int(c.size());
    lengthM = std::max(0.001f, lengthM);
    const float L = polyLength(c);
    std::vector<glm::vec3> src = c;
    if (lengthM > L) {
        const glm::vec3 tipDir = safeNorm(c[size_t(n - 1)] - c[size_t(n - 2)]);
        src.push_back(c.back() + tipDir * (lengthM - L));
    } else {
        // trim at arc length lengthM
        std::vector<glm::vec3> t{c[0]};
        float acc = 0.0f;
        for (int k = 1; k < n; ++k) {
            const float s = glm::length(c[size_t(k)] - c[size_t(k - 1)]);
            if (acc + s >= lengthM) {
                t.push_back(glm::mix(c[size_t(k - 1)], c[size_t(k)], (lengthM - acc) / std::max(1e-9f, s)));
                break;
            }
            acc += s;
            t.push_back(c[size_t(k)]);
        }
        src = t;
    }
    c = resampleByArc(src, n);
}

inline glm::quat rotBetween(const glm::vec3& a, const glm::vec3& b) {
    const glm::vec3 an = safeNorm(a), bn = safeNorm(b);
    const float d = glm::dot(an, bn);
    if (d > 0.99999f) return glm::quat(1, 0, 0, 0);
    if (d < -0.99999f) {
        glm::vec3 ax = glm::cross(glm::vec3(1, 0, 0), an);
        if (glm::length(ax) < 1e-4f) ax = glm::cross(glm::vec3(0, 1, 0), an);
        return glm::angleAxis(kPi, glm::normalize(ax));
    }
    const glm::vec3 ax = glm::cross(an, bn);
    return glm::normalize(glm::quat(1.0f + d, ax.x, ax.y, ax.z));
}

enum class GuideBrush : int { Comb = 0, Length = 1, Smooth = 2, Puff = 3, Cut = 4, Grab = 5, Part = 6, Pinch = 7, Scissors = 8 };
// these work where the hair is, not where it is rooted: their centre is a point in space
inline bool guideBrushInSpace(GuideBrush b) { return b == GuideBrush::Grab || b == GuideBrush::Pinch || b == GuideBrush::Scissors; }
inline const char* guideBrushName(GuideBrush b) {
    switch (b) {
        case GuideBrush::Comb: return "comb";
        case GuideBrush::Length: return "length";
        case GuideBrush::Smooth: return "smooth";
        case GuideBrush::Puff: return "puff";
        case GuideBrush::Cut: return "cut";
        case GuideBrush::Grab: return "grab";
        case GuideBrush::Part: return "part";
        case GuideBrush::Pinch: return "pinch";
        case GuideBrush::Scissors: return "scissors";
    }
    return "comb";
}
inline bool guideBrushFromName(const std::string& s, GuideBrush& out) {
    if (s == "comb" || s == "move") { out = GuideBrush::Comb; return true; }
    if (s == "length" || s == "grow") { out = GuideBrush::Length; return true; }
    if (s == "smooth") { out = GuideBrush::Smooth; return true; }
    if (s == "puff" || s == "lift") { out = GuideBrush::Puff; return true; }
    if (s == "cut" || s == "trim") { out = GuideBrush::Cut; return true; }
    if (s == "grab") { out = GuideBrush::Grab; return true; }
    if (s == "part") { out = GuideBrush::Part; return true; }
    if (s == "pinch" || s == "lock") { out = GuideBrush::Pinch; return true; }
    if (s == "scissors") { out = GuideBrush::Scissors; return true; }
    return false;
}

// One sculpt dab on the guides of a description. center/radius select guides by root distance (smooth falloff);
// vec: comb direction (metres per unit strength) for Comb; strength: 0..1 (Length / Cut: relative change).
// symmetry mirrors the dab across the head's mid-sagittal plane (x = C.x). Returns the number of guides changed.
inline int sculptGuides(const GroomSurface& S, GroomDescription& D, const glm::vec3& center, float radiusM, GuideBrush brush,
                        const glm::vec3& vec, float strength, bool symmetry, float clearanceM = 0.0012f) {
    int changed = 0;
    strength = glm::clamp(strength, 0.0f, 1.0f);
    auto spaceDab = [&](const glm::vec3& c0, const glm::vec3& v0) {
        auto weight = [&](const glm::vec3& p) { return glm::smoothstep(radiusM, 0.15f * radiusM, glm::length(p - c0)) * strength; };
        glm::vec3 axis(0.0f), mid(0.0f);   // the lock that a pinch gathers: a line through the caught points
        if (brush == GuideBrush::Pinch) {
            float sum = 0.0f;
            for (const auto& g : D.guides) {
                if (g.pinned) continue;
                for (size_t k = 1; k < g.cv.size(); ++k) {
                    const float w = weight(g.cv[k]);
                    mid += g.cv[k] * w; axis += (g.cv[k] - g.cv[k - 1]) * w; sum += w;
                }
            }
            if (sum <= 1e-5f) return;
            mid /= sum;
            axis = safeNorm(axis, glm::vec3(0, -1, 0));
        }
        for (auto& g : D.guides) {
            if (g.cv.size() < 2 || g.pinned) continue;
            const auto seg = segLengths(g.cv);
            bool hit = false;
            if (brush == GuideBrush::Scissors) {   // off at the first place inside the brush
                float acc = 0.0f;
                for (size_t k = 1; k < g.cv.size() && !hit; ++k) {
                    for (int s = 1; s <= 4 && !hit; ++s) {
                        const float t = 0.25f * float(s);
                        if (glm::length(glm::mix(g.cv[k - 1], g.cv[k], t) - c0) >= radiusM) continue;
                        setCurveLength(g.cv, std::max(0.004f, acc + t * seg[k - 1]));
                        hit = true;
                    }
                    if (!hit) acc += seg[k - 1];
                }
            } else {
                for (size_t k = 1; k < g.cv.size(); ++k) {
                    const float w = weight(g.cv[k]);
                    if (w <= 1e-4f) continue;
                    hit = true;
                    if (brush == GuideBrush::Grab) g.cv[k] += v0 * w;
                    else g.cv[k] = glm::mix(g.cv[k], mid + axis * glm::dot(g.cv[k] - mid, axis), 0.6f * w);
                }
                if (hit) restoreLengths(g.cv, seg);
            }
            if (!hit) continue;
            collideCurve(S, g.cv, clearanceM);
            ++changed;
        }
    };
    auto dab = [&](const glm::vec3& c0, const glm::vec3& v0) {
        if (guideBrushInSpace(brush)) { spaceDab(c0, v0); return; }
        for (auto& g : D.guides) {
            if (g.cv.size() < 2 || g.pinned) continue;
            const float dist = glm::length(g.cv[0] - c0);
            if (dist >= radiusM) continue;
            const float w = glm::smoothstep(radiusM, 0.0f, dist) * glm::clamp(strength, 0.0f, 1.0f);
            if (w <= 1e-5f) continue;
            const auto seg = segLengths(g.cv);
            const int n = int(g.cv.size());
            switch (brush) {
                case GuideBrush::Comb:
                    for (int k = 1; k < n; ++k) g.cv[size_t(k)] += v0 * w * std::pow(float(k) / float(n - 1), 0.7f);
                    restoreLengths(g.cv, seg);
                    break;
                case GuideBrush::Length:
                    setCurveLength(g.cv, polyLength(g.cv) * (1.0f + w));
                    break;
                case GuideBrush::Cut:
                    setCurveLength(g.cv, polyLength(g.cv) * std::max(0.05f, 1.0f - w));
                    break;
                case GuideBrush::Smooth: {
                    for (int it = 0; it < 2; ++it) {
                        auto c = g.cv;
                        for (int k = 1; k + 1 < n; ++k) c[size_t(k)] = glm::mix(g.cv[size_t(k)], 0.5f * (g.cv[size_t(k - 1)] + g.cv[size_t(k + 1)]), w);
                        if (n >= 3) c[size_t(n - 1)] = glm::mix(g.cv[size_t(n - 1)], 2.0f * g.cv[size_t(n - 2)] - g.cv[size_t(n - 3)], 0.5f * w);
                        g.cv = c;
                    }
                    restoreLengths(g.cv, seg);
                } break;
                case GuideBrush::Puff: {
                    std::vector<glm::vec3> dirs;
                    for (int k = 1; k < n; ++k) dirs.push_back(safeNorm(g.cv[size_t(k)] - g.cv[size_t(k - 1)]));
                    for (int k = 1; k < n; ++k) {
                        const float u = float(k - 1) / float(std::max(1, n - 2));
                        const float a = w * (1.0f - u) * (1.0f - u);
                        dirs[size_t(k - 1)] = safeNorm(glm::mix(dirs[size_t(k - 1)], g.n, a), dirs[size_t(k - 1)]);
                        g.cv[size_t(k)] = g.cv[size_t(k - 1)] + dirs[size_t(k - 1)] * seg[size_t(k - 1)];
                    }
                } break;
                case GuideBrush::Part: {   // the hair falls away to both sides of the stroke
                    const glm::vec3 up = S.normalAt(c0), along = safeNorm(v0 - up * glm::dot(v0, up), glm::vec3(0, 0, 1));
                    const glm::vec3 across = safeNorm(glm::cross(up, along), glm::vec3(1, 0, 0));
                    const float side = glm::dot(g.cv[0] - c0, across) >= 0.0f ? 1.0f : -1.0f;
                    const float L = polyLength(g.cv);
                    for (int k = 1; k < n; ++k) {
                        const float u = float(k) / float(n - 1);
                        g.cv[size_t(k)] += across * side * w * std::min(0.6f * L, 0.05f) * std::sqrt(u);
                    }
                    restoreLengths(g.cv, seg);
                } break;
                default: break;
            }
            collideCurve(S, g.cv, clearanceM);
            ++changed;
        }
    };
    dab(center, vec);
    if (symmetry) {
        glm::vec3 mc = center, mv = vec;
        mc.x = 2.0f * S.C.x - mc.x;
        mv.x = -mv.x;
        if (std::abs(center.x - S.C.x) > radiusM * 0.5f) dab(mc, mv);
    }
    return changed;
}

// The guide point nearest to a view ray (within reachM of it): where a brush that works in space takes hold.
inline bool guidePointNearRay(const GroomDescription& D, const glm::vec3& ro, const glm::vec3& rd, float reachM, glm::vec3& out) {
    float best = reachM, bestT = 1e9f;
    bool found = false;
    for (const auto& g : D.guides)
        for (size_t k = 1; k < g.cv.size(); ++k) {
            const float t = glm::dot(g.cv[k] - ro, rd);
            if (t <= 0.0f) continue;
            const float d = glm::length(g.cv[k] - (ro + rd * t));
            // nearest to the ray, and of those the one in front
            if (d < 0.6f * reachM ? (t < bestT - 0.01f || (t < bestT + 0.01f && d < best)) : (!found && d < best)) { best = d; bestT = t; out = g.cv[k]; found = true; }
        }
    return found;
}

// Move CV k of guide gi to `p`; the CVs beyond follow (lengths kept); the root is moved along the surface.
inline void moveGuideCV(const GroomSurface& S, GuideCurve& g, int k, const glm::vec3& p, float clearanceM = 0.0012f) {
    if (k < 0 || k >= int(g.cv.size())) return;
    if (k == 0) {
        const glm::vec3 d = S.projectToSurface(p) - g.cv[0];
        for (auto& c : g.cv) c += d;
        g.cv[0] = S.projectToSurface(g.cv[0]);
        g.n = S.normalAt(g.cv[0]);
        collideCurve(S, g.cv, clearanceM);
        return;
    }
    // CVs before k stay, CV k goes to p, the CVs after k follow the leader with their segment lengths
    const auto seg = segLengths(g.cv);
    g.cv[size_t(k)] = p;
    for (size_t j = size_t(k) + 1; j < g.cv.size(); ++j) {
        const glm::vec3 dir = safeNorm(g.cv[j] - g.cv[j - 1]);
        g.cv[j] = g.cv[j - 1] + dir * seg[j - 1];
    }
    collideCurve(S, g.cv, clearanceM);
}

// Mirror the guides on the +x side (subject's left) onto -x (or the reverse), replacing guides already there.
inline int mirrorGuides(const GroomSurface& S, GroomDescription& D, bool fromLeft = true) {
    const float sgn = fromLeft ? 1.0f : -1.0f;
    std::vector<GuideCurve> keep, src;
    for (const auto& g : D.guides) {
        if (g.cv.empty()) continue;
        const float x = (g.cv[0].x - S.C.x) * sgn;
        if (x >= -0.002f) keep.push_back(g);
        if (x > 0.002f) src.push_back(g);
    }
    for (auto g : src) {
        for (auto& c : g.cv) c.x = 2.0f * S.C.x - c.x;
        g.n.x = -g.n.x;
        keep.push_back(g);
    }
    D.guides = keep;
    return int(src.size());
}

// Starting guides from an existing (procedural) groom: a spaced subset of its guide rest curves.
inline std::vector<GuideCurve> guidesFromGroom(const Groom& g, const GroomSurface& S, float spacingM, int cvCount, int maxGuides = 400) {
    std::vector<GuideCurve> out;
    const int M = g.M, nG = int(g.guideGroup.size());
    if (nG == 0 || M < 2) return out;
    std::vector<glm::vec3> roots;
    for (int gi = 0; gi < nG && int(out.size()) < maxGuides; ++gi) {
        const glm::vec3 r = g.guideRest[size_t(gi) * size_t(M)];
        bool far = true;
        for (const auto& q : roots) if (glm::length(q - r) < spacingM) { far = false; break; }
        if (!far) continue;
        roots.push_back(r);
        std::vector<glm::vec3> c(g.guideRest.begin() + long(size_t(gi) * size_t(M)), g.guideRest.begin() + long(size_t(gi + 1) * size_t(M)));
        GuideCurve gc;
        gc.cv = resampleByArc(c, std::max(2, cvCount));
        gc.n = S.normalAt(gc.cv[0]);
        if (S.sdf) collideCurve(S, gc.cv, 0.0012f);
        out.push_back(gc);
    }
    return out;
}

// ------------------------------------------------------------------------------------------------ interpolation
// Guides of one description resampled to a fixed point count, plus root data.
struct GuideSet {
    int n = 0;                                  // points per curve
    std::vector<std::vector<glm::vec3>> c;
    std::vector<glm::vec3> root, nrm;
    std::vector<int> region;
};
inline int regionAt(const GroomDescription& D, const GroomSurface& S, const glm::vec3& p, int nearestVertex = -1) {
    if (D.region.empty() || D.region.size() != S.V.size()) return 0;
    const int v = nearestVertex >= 0 ? nearestVertex : S.nearestVertex(p);
    return v >= 0 ? int(D.region[size_t(v)]) : 0;
}
inline GuideSet makeGuideSet(const GroomDescription& D, const GroomSurface& S, int n) {
    GuideSet G;
    G.n = std::max(2, n);
    for (const auto& g : D.guides) {
        if (g.cv.size() < 2) continue;
        G.c.push_back(resampleByArc(g.cv, G.n));
        G.root.push_back(g.cv[0]);
        G.nrm.push_back(safeNorm(g.n, glm::vec3(0, 1, 0)));
        G.region.push_back(regionAt(D, S, g.cv[0]));
    }
    return G;
}

struct InterpW {
    int n = 0;
    int g[4] = {-1, -1, -1, -1};
    float w[4] = {0, 0, 0, 0};
    glm::quat q[4];
};

// Modified Shepard weights over the 4 nearest guides (same region when the region has any guide): a guide's weight
// falls to zero at the 5th-nearest distance, so the interpolation stays continuous where the neighbour set changes.
inline InterpW interpWeights(const GuideSet& G, const glm::vec3& root, const glm::vec3& nrm, int region) {
    InterpW W;
    const int nG = int(G.root.size());
    if (nG == 0) return W;
    bool regionHas = false;
    for (int i = 0; i < nG && !regionHas; ++i) regionHas = G.region[size_t(i)] == region;
    int cand[5] = {-1, -1, -1, -1, -1};
    float cd[5] = {1e30f, 1e30f, 1e30f, 1e30f, 1e30f};
    for (int i = 0; i < nG; ++i) {
        if (regionHas && G.region[size_t(i)] != region) continue;
        const float d = glm::length(G.root[size_t(i)] - root);
        if (d >= cd[4]) continue;
        int c = 4;
        while (c > 0 && cd[c - 1] > d) { cd[c] = cd[c - 1]; cand[c] = cand[c - 1]; --c; }
        cd[c] = d;
        cand[c] = i;
    }
    int k = 0;
    while (k < 4 && cand[k] >= 0) ++k;
    if (k == 0) return W;
    const float R = (k < 4 || cand[4] < 0) ? std::max(cd[k - 1] * 1.5f, cd[0] + 0.004f) : cd[4];
    float sum = 0.0f;
    for (int i = 0; i < k; ++i) {
        const float d = std::max(cd[i], 2e-4f);
        const float a = std::max(0.0f, R - d) / (R * d);
        W.g[i] = cand[i];
        W.w[i] = a * a;
        W.q[i] = rotBetween(G.nrm[size_t(cand[i])], nrm);
    }
    // a parting: neighbours that leave in opposite directions (one combed left, one right) must not be averaged; the
    // blend ran straight down through the head and the collision then dragged its points to whatever surface was
    // nearest inside (the orbits), leaving straight segments through the forehead. Each guide is compared with the
    // dominant (nearest) one by its root-frame offset at mid-length: full weight within 60 degrees, none past 90.
    if (k > 1 && G.n >= 3) {
        const int mid = G.n / 2;
        auto sig = [&](int i) {
            const auto& c = G.c[size_t(cand[i])];
            return W.q[i] * (c[size_t(mid)] - c[0]);
        };
        const glm::vec3 s0 = sig(0);
        const float l0 = glm::length(s0);
        if (l0 > 1e-6f)
            for (int i = 1; i < k; ++i) {
                const glm::vec3 si = sig(i);
                const float li = glm::length(si);
                if (li <= 1e-6f) continue;
                W.w[i] *= glm::smoothstep(0.0f, 0.5f, glm::dot(si, s0) / (li * l0));
            }
    }
    for (int i = 0; i < k; ++i) sum += W.w[i];
    W.n = k;
    if (sum <= 0.0f) { W.n = 1; W.w[0] = 1.0f; return W; }
    for (int i = 0; i < k; ++i) W.w[i] /= sum;
    return W;
}

// Strand shape at `root` from the weighted guides: guide offsets rotated into the strand's root frame, blended, then
// segment lengths restored to the blended guide lengths (averaging divergent guides would otherwise shorten it).
inline void interpolateShape(const GuideSet& G, const InterpW& W, const glm::vec3& root, const glm::vec3& nrm, float lengthScale,
                             std::vector<glm::vec3>& out) {
    const int n = G.n;
    out.assign(size_t(n), root);
    if (W.n == 0) return;
    std::vector<float> seg(size_t(n - 1), 0.0f);
    for (int k = 1; k < n; ++k) {
        glm::vec3 p(0.0f);
        float sl = 0.0f;
        for (int i = 0; i < W.n; ++i) {
            const auto& c = G.c[size_t(W.g[i])];
            p += W.w[i] * (W.q[i] * (c[size_t(k)] - c[0]));
            sl += W.w[i] * glm::length(c[size_t(k)] - c[size_t(k - 1)]);
        }
        out[size_t(k)] = root + p * lengthScale;
        seg[size_t(k - 1)] = sl * lengthScale;
    }
    out[0] = root;
    // keep the first segment leaving the surface on the strand's own side
    if (n >= 2) {
        const glm::vec3 d0 = out[1] - out[0];
        if (glm::dot(d0, nrm) < 0.0f) out[1] -= nrm * glm::dot(d0, nrm) * 1.05f;
    }
    restoreLengths(out, seg);
}

// ------------------------------------------------------------------------------------------------ build
struct ManualBinding {
    int M = 20;
    std::vector<int> driverDesc;          // description of each driver guide
    std::vector<InterpW> driverW;         // weights into that description's (non-empty) guides
    std::vector<glm::vec3> driverRoot, driverN;
    std::vector<float> driverLenScale;
    std::vector<size_t> guideCounts;      // guides per description at build time (preview validity)
    bool valid() const { return !driverDesc.empty(); }
};

struct ManualDescStats {
    std::string name;
    int strands = 0, points = 0, drivers = 0, guides = 0;   // strands: generated (roots sampled), before the point budget
    int requested = 0;      // density x eligible area (before max_strands)
    int kept = 0;           // strands left after the document's point budget (what the renderer receives)
    float areaCm2 = 0.0f;   // eligible area (cm2; cm of line for along_guides)
};

struct ManualBuildResult {
    Groom groom;
    ManualBinding binding;
    std::vector<ManualDescStats> descStats;
    std::vector<std::string> warnings;
};

inline glm::vec3 hash3(uint32_t s) {
    return glm::vec3(hash11(s * 3u + 1u), hash11(s * 3u + 2u), hash11(s * 3u + 3u));
}

// Poisson-style subset of points (greedy, random order, grid accelerated); returns kept indices.
inline std::vector<int> spacedSubset(const std::vector<glm::vec3>& p, float spacingM, uint32_t seed) {
    std::vector<int> ord(p.size());
    std::iota(ord.begin(), ord.end(), 0);
    std::mt19937 rng(seed);
    std::shuffle(ord.begin(), ord.end(), rng);
    std::unordered_map<int64_t, std::vector<int>> grid;
    const float cs = std::max(1e-4f, spacingM);
    auto key = [&](const glm::ivec3& c) { return (int64_t(c.x) * 73856093) ^ (int64_t(c.y) * 19349663) ^ (int64_t(c.z) * 83492791); };
    std::vector<int> kept;
    for (int i : ord) {
        const glm::ivec3 c = glm::ivec3(glm::floor(p[size_t(i)] / cs));
        bool ok = true;
        for (int dz = -1; dz <= 1 && ok; ++dz)
            for (int dy = -1; dy <= 1 && ok; ++dy)
                for (int dx = -1; dx <= 1 && ok; ++dx) {
                    auto it = grid.find(key(c + glm::ivec3(dx, dy, dz)));
                    if (it == grid.end()) continue;
                    for (int j : it->second)
                        if (glm::length(p[size_t(j)] - p[size_t(i)]) < spacingM) { ok = false; break; }
                }
        if (!ok) continue;
        grid[key(c)].push_back(i);
        kept.push_back(i);
    }
    std::sort(kept.begin(), kept.end());
    return kept;
}

namespace manual_detail {

struct Root {
    glm::vec3 p, n;
    int region = 0;
    float edge = 1.0f;   // density mask at the root (low = at the hairline / mask border)
};

// roots for one description
inline std::vector<Root> sampleRoots(const GroomSurface& S, const GroomDescription& D, const GuideSet& G, std::mt19937& rng,
                                     float& areaCm2, std::vector<std::string>& warn) {
    std::vector<Root> out;
    std::uniform_real_distribution<float> u01(0.0f, 1.0f);
    const bool maskOk = !D.mask.empty() && D.mask.size() == S.V.size();
    if (!D.mask.empty() && !maskOk) warn.push_back(D.name + ": density mask was painted on another head (ignored)");
    if (D.area == GenArea::AlongGuides) {
        // roots along the polyline through the guide roots (in guide order); jitter across the line
        if (G.root.size() < 2) {
            for (size_t i = 0; i < G.root.size(); ++i) out.push_back({G.root[i], G.nrm[i], G.region[i]});
            areaCm2 = 0.0f;
            return out;
        }
        // the line breaks where consecutive guide roots are far apart (two eyes in one description: no lashes
        // across the nose bridge): a gap is longer than 3x the median spacing and over 8 mm
        std::vector<float> segL;
        for (size_t i = 1; i < G.root.size(); ++i) segL.push_back(glm::length(G.root[i] - G.root[i - 1]));
        std::vector<float> sorted = segL;
        std::sort(sorted.begin(), sorted.end());
        const float med = sorted[sorted.size() / 2];
        const float gap = std::max(3.0f * med, 0.008f);
        std::vector<float> acc{0.0f};     // arc length over the kept segments only
        for (float l : segL) acc.push_back(acc.back() + (l > gap ? 0.0f : l));
        if (acc.back() <= 0.0f) {
            for (size_t i = 0; i < G.root.size(); ++i) out.push_back({G.root[i], G.nrm[i], G.region[i]});
            areaCm2 = 0.0f;
            return out;
        }
        const float Lcm = acc.back() * 100.0f;
        areaCm2 = Lcm;   // "per cm of line"
        const int count = std::min(D.maxStrands, std::max(1, int(std::lround(D.density * Lcm))));
        for (int k = 0; k < count; ++k) {
            const float s = (float(k) + 0.5f + 0.35f * (u01(rng) - 0.5f)) / float(count) * acc.back();
            size_t j = 1;
            while (j + 1 < acc.size() && (acc[j] < s || acc[j] == acc[j - 1])) ++j;
            const float t = glm::clamp((s - acc[j - 1]) / std::max(1e-9f, acc[j] - acc[j - 1]), 0.0f, 1.0f);
            glm::vec3 p = glm::mix(G.root[j - 1], G.root[j], t);
            const glm::vec3 nn = safeNorm(glm::mix(G.nrm[j - 1], G.nrm[j], t));
            const glm::vec3 along = safeNorm(G.root[j] - G.root[j - 1]);
            const glm::vec3 across = safeNorm(glm::cross(nn, along), glm::vec3(0, 1, 0));
            p += across * (u01(rng) - 0.5f) * 2.0f * D.nearRadiusMm * 1e-3f;
            p = S.projectToSurface(p);
            out.push_back({p, S.normalAt(p), t < 0.5f ? G.region[j - 1] : G.region[j]});
        }
        return out;
    }
    const std::vector<uint8_t>& elig = D.kind == DescKind::Scalp ? S.triScalp : S.triSkin;
    const float R = D.nearRadiusMm * 1e-3f;
    std::vector<int> tri;
    std::vector<double> cdf;
    double acc = 0.0;
    for (size_t i = 0; i < S.T.size(); ++i) {
        if (!elig[i] || S.triArea[i] < 1e-12f) continue;
        double w = S.triArea[i];
        {
            const auto& t = S.T[i];
            w *= double(maskMeanTri(S, D, t));
        }
        if (D.area == GenArea::NearGuides) {
            float dmin = 1e30f;
            for (const auto& r : G.root) dmin = std::min(dmin, glm::length(r - S.triCent[i]));
            if (dmin > R) continue;
            w *= double(glm::smoothstep(R, 0.6f * R, dmin));
        }
        if (w <= 0.0) continue;
        acc += w;
        tri.push_back(int(i));
        cdf.push_back(acc);
    }
    areaCm2 = float(acc * 1e4);
    if (tri.empty()) return out;
    const int count = std::min(D.maxStrands, int(std::lround(double(D.density) * acc * 1e4)));
    std::uniform_real_distribution<double> ud(0.0, 1.0);
    out.reserve(size_t(std::max(0, count)));
    for (int k = 0; k < count; ++k) {
        const size_t j = size_t(std::lower_bound(cdf.begin(), cdf.end(), ud(rng) * acc) - cdf.begin());
        const auto& t = S.T[size_t(tri[std::min(j, tri.size() - 1)])];
        // the triangle was picked by its mask integral (area x mean mask); inside it the root follows the mask (accept
        // with mask(x) / max vertex mask, redrawn in the same triangle so the count holds). Placing it uniformly let a
        // large triangle with one vertex at the hairline grow roots at its far corner, 1-4 cm down the forehead or temple.
        const float m0 = maskAt(S, D, t.x), m1 = maskAt(S, D, t.y), m2 = maskAt(S, D, t.z);
        const float mMax = std::max(m0, std::max(m1, m2));   // the mask's maximum over the triangle is at a vertex
        const bool varies = mMax - std::min(m0, std::min(m1, m2)) > 1e-4f;
        double r1 = 0.0, r2 = 0.0;
        float w0 = 0.0f, w1 = 0.0f, w2 = 0.0f;
        glm::vec3 p(0.0f), nn(0.0f, 1.0f, 0.0f);
        bool skipRoot = false;
        const bool rejectAuricle = (D.kind == DescKind::Scalp && bool(S.onAuricle));
        for (int aurTry = 0; aurTry < (rejectAuricle ? 16 : 1); ++aurTry) {
            if (!varies) { r1 = std::sqrt(ud(rng)); r2 = ud(rng); }
            else {   // a sliver of a coarse triangle may hold the whole band: past the try budget, the best position drawn
                float best = -1.0f;
                for (int tries = 0; tries < 256; ++tries) {
                    const double a = std::sqrt(ud(rng)), b = ud(rng);
                    const float mx = maskInTri(S, D, t, float(1 - a), float(a * (1 - b)), float(a * b));
                    if (mx > best) { best = mx; r1 = a; r2 = b; }
                    if (ud(rng) * mMax <= mx) { r1 = a; r2 = b; break; }
                }
            }
            w0 = float(1 - r1); w1 = float(r1 * (1 - r2)); w2 = float(r1 * r2);
            p = S.V[t.x] * w0 + S.V[t.y] * w1 + S.V[t.z] * w2;
            if (!rejectAuricle || !S.onAuricle(p, 0.0005f)) break;
            if (aurTry == 15) skipRoot = true;
        }
        if (skipRoot) continue;
        nn = safeNorm(S.N[t.x] * w0 + S.N[t.y] * w1 + S.N[t.z] * w2, glm::vec3(0, 1, 0));
        if (D.kind == DescKind::Scalp && S.sdfExact) {
            const glm::vec3 p0 = p;
            p += nn * 0.0004f;
            glm::vec3 g;
            const float sd = S.sdfExact(p, g);
            if (sd < 0.0002f) {
                p += safeNorm(g, nn) * (0.0003f - sd);
                const glm::vec3 d = p - p0;
                const float dl = glm::length(d);
                if (dl > 0.0008f) p = p0 + d * (0.0008f / dl);
            }
        }
        int region = 0;
        if (!D.region.empty() && D.region.size() == S.V.size()) {
            const uint32_t v = (w0 >= w1 && w0 >= w2) ? t.x : (w1 >= w2 ? t.y : t.z);
            region = D.region[v];
        }
        const float edge = maskInTri(S, D, t, w0, w1, w2);
        out.push_back({p, nn, region, edge});
    }
    return out;
}

// eligible area of a description (cm2; cm of line for along_guides) without generating it: the same weighting as
// sampleRoots (surface class, density mask, near-guides falloff), which it runs with density 0 so no root is drawn
inline float eligibleAreaCm2(const GroomSurface& S, const GroomDescription& D) {
    if (!S.valid()) return 0.0f;
    GroomDescription q = D;
    q.density = 0.0f;
    const GuideSet G = makeGuideSet(q, S, 2);
    std::mt19937 rng(1u);
    std::vector<std::string> warn;
    float area = 0.0f;
    sampleRoots(S, q, G, rng, area, warn);
    return area;
}

// per-strand context of one description for its expressions, and the count of strands whose expression did not
// give a finite number (those use the plain value; the build reports them)
struct StrandExprInfo {
    float guideId = 0.0f, rootU = 0.5f, rootV = 0.5f, length = 0.0f, normLength = 0.0f, region = 0.0f;
};
struct ExprScope {
    const std::vector<StrandExprInfo>* info = nullptr;
    std::map<std::string, std::atomic<int>>* failures = nullptr;   // pre-populated with every expression key
};

// value of an attribute for one strand: the plain value, or its expression evaluated for that strand (clamped to the
// attribute's range). `hashId` keys rand() of a lone rand(lo, hi) exactly as before the expression engine (clump
// draws per clump, the rest per strand); `ctxStrand` is the strand whose context the expression reads.
inline float exprAt(const RandExprs& e, const char* key, float plain, uint32_t hashId, uint32_t seed,
                    const ExprScope* sc = nullptr, size_t ctxStrand = size_t(-1), bool* failed = nullptr) {
    if (e.r.empty()) return plain;
    const auto it = e.r.find(key);
    if (it == e.r.end()) return plain;
    uint32_t h = 2166136261u;
    for (const char* c = key; *c; ++c) h = (h ^ uint32_t(uint8_t(*c))) * 16777619u;
    glm::vec2 range;
    if (it->second.isPlainRand(range)) {   // unchanged draws for documents written before general expressions
        const float t = hash11(hashId * 2654435761u ^ h ^ (seed * 374761393u + 0x2bu));
        return glm::mix(range.x, range.y, t);
    }
    if (ctxStrand == size_t(-1)) ctxStrand = hashId;
    ExprContext c;
    c.strandId = float(ctxStrand);
    c.seed = float(seed);
    c.value = plain;
    if (sc && sc->info && ctxStrand < sc->info->size()) {
        const StrandExprInfo& si = (*sc->info)[ctxStrand];
        c.guideId = si.guideId; c.rootU = si.rootU; c.rootV = si.rootV;
        c.length = si.length; c.normalizedLength = si.normLength; c.regionId = si.region;
    }
    float v = plain;
    if (!it->second.eval(c, h, v)) {
        if (failed) *failed = true;
        if (sc && sc->failures) {
            const auto f = sc->failures->find(key);
            if (f != sc->failures->end()) f->second.fetch_add(1, std::memory_order_relaxed);
        }
        return plain;
    }
    glm::vec2 lim;
    return exprAttrRange(key, lim) ? glm::clamp(v, lim.x, lim.y) : v;
}

inline void applyClump(const GroomModifier& m, std::vector<std::vector<glm::vec3>>& P, const std::vector<Root>& roots, float areaCm2,
                       const std::vector<glm::vec3>* guideRoots = nullptr, const ExprScope* sc = nullptr) {
    const size_t nS = P.size();
    if (nS < 2) return;
    // clump centres: spacing from the clump density (centres per cm²)
    const float spacing = 0.01f / std::sqrt(std::max(0.01f, m.clumpDensity)) * 0.95f;
    std::vector<glm::vec3> rp(nS);
    for (size_t i = 0; i < nS; ++i) rp[i] = roots[i].p;
    std::vector<int> centres;
    float reach = spacing * 3.0f;
    if (m.clumpUseGuides && guideRoots && !guideRoots->empty()) {
        // one clump per guide: the strand rooted nearest each guide carries the clump shape
        float maxNN = 0.0f;
        for (size_t g = 0; g < guideRoots->size(); ++g) {
            int bi = -1;
            float bd = 1e30f, nn = 1e30f;
            for (size_t i = 0; i < nS; ++i) {
                const float d = glm::length(rp[i] - (*guideRoots)[g]);
                if (d < bd) { bd = d; bi = int(i); }
            }
            for (size_t h = 0; h < guideRoots->size(); ++h)
                if (h != g) nn = std::min(nn, glm::length((*guideRoots)[h] - (*guideRoots)[g]));
            if (nn < 1e29f) maxNN = std::max(maxNN, nn);
            if (bi >= 0 && std::find(centres.begin(), centres.end(), bi) == centres.end()) centres.push_back(bi);
        }
        reach = maxNN > 0.0f ? maxNN * 1.5f : 1e30f;
    } else {
        centres = spacedSubset(rp, spacing, m.seed * 7919u + 11u);
    }
    (void)areaCm2;
    if (centres.empty()) return;
    std::vector<std::vector<glm::vec3>> C(centres.size());
    for (size_t c = 0; c < centres.size(); ++c) C[c] = P[size_t(centres[c])];
    std::vector<float> strength(centres.size());
    for (size_t c = 0; c < centres.size(); ++c)
        strength[c] = glm::clamp(exprAt(m.expr, "clump", m.clump, uint32_t(c), m.seed, sc, size_t(centres[c])), 0.0f, 1.0f) * (1.0f - glm::clamp(m.clumpVariance, 0.0f, 1.0f) * hash11(uint32_t(c) * 2654435761u + m.seed));
    #pragma omp parallel for schedule(static)
    for (int i = 0; i < int(nS); ++i) {
        int best = -1;
        float bd = 1e30f;
        for (size_t c = 0; c < centres.size(); ++c) {
            if (roots[size_t(centres[c])].region != roots[size_t(i)].region) continue;
            const float d = glm::length(rp[size_t(centres[c])] - rp[size_t(i)]);
            if (d < bd) { bd = d; best = int(c); }
        }
        if (best < 0 || bd > reach) continue;
        auto& s = P[size_t(i)];
        const auto& cc = C[size_t(best)];
        const int n = int(std::min(s.size(), cc.size()));
        for (int k = 1; k < n; ++k) {
            const float u = float(k) / float(std::max(1, int(s.size()) - 1));
            const float spread = glm::mix(1.0f, glm::clamp(m.clumpScale.eval(u), 0.0f, 1.0f), strength[size_t(best)]);
            s[size_t(k)] = cc[size_t(k)] + (s[size_t(k)] - cc[size_t(k)]) * spread;
        }
    }
}

inline void applyNoise(const GroomModifier& m, std::vector<std::vector<glm::vec3>>& P, const std::vector<Root>& roots,
                       const ExprScope* sc = nullptr) {
    const float corr = glm::clamp(m.correlation, 0.0f, 1.0f);
    #pragma omp parallel for schedule(static)
    for (int i = 0; i < int(P.size()); ++i) {
        auto& s = P[size_t(i)];
        const int n = int(s.size());
        if (n < 2) continue;
        const auto seg = segLengths(s);
        const float mag = exprAt(m.expr, "magnitude_cm", m.magnitude, uint32_t(i), m.seed, sc) * 0.01f;
        const glm::vec3 own = hash3(uint32_t(i) * 2246822519u + m.seed) * 97.0f * (1.0f - corr);
        const glm::vec3 base = roots[size_t(i)].p * (30.0f * (1.0f - 0.8f * corr)) + own;
        for (int k = 1; k < n; ++k) {
            const float u = float(k) / float(n - 1);
            const glm::vec3 tan = safeNorm(s[size_t(std::min(k + 1, n - 1))] - s[size_t(k - 1)]);
            glm::vec3 d = vnoise3(base + glm::vec3(0.0f, 0.0f, u * m.frequency)) * 2.0f;
            d = projT(d, tan);
            s[size_t(k)] += d * mag * m.magScale.eval(u);
        }
        if (m.preserveLength > 0.0f) {
            auto t = s;
            restoreLengths(t, seg);
            for (int k = 1; k < n; ++k) s[size_t(k)] = glm::mix(s[size_t(k)], t[size_t(k)], glm::clamp(m.preserveLength, 0.0f, 1.0f));
        }
    }
}

inline void applyCut(const GroomModifier& m, std::vector<std::vector<glm::vec3>>& P, const ExprScope* sc = nullptr) {
    #pragma omp parallel for schedule(static)
    for (int i = 0; i < int(P.size()); ++i) {
        auto& s = P[size_t(i)];
        if (s.size() < 3) continue;
        const float r = hash11(uint32_t(i) * 374761393u + m.seed * 668265263u);
        const float cut = glm::clamp(exprAt(m.expr, "amount", m.cutAmount, uint32_t(i), m.seed, sc), 0.0f, 0.95f) * glm::mix(1.0f, 2.0f * r, glm::clamp(m.cutRandom, 0.0f, 1.0f));
        setCurveLength(s, polyLength(s) * std::max(0.05f, 1.0f - cut));
    }
}

inline void applyCurl(const GroomModifier& m, std::vector<std::vector<glm::vec3>>& P, const std::vector<Root>& roots,
                      const ExprScope* sc = nullptr) {
    #pragma omp parallel for schedule(static)
    for (int i = 0; i < int(P.size()); ++i) {
        auto& s = P[size_t(i)];
        const int n = int(s.size());
        if (n < 3) continue;
        std::vector<glm::mat3> F;
        transportFrames(s, roots[size_t(i)].n, F);
        // ringlet group: nearest jittered cell centre (Voronoi) to the root
        const float cell = std::max(0.5f, m.curlGroupMm) * 1e-3f;
        const glm::vec3 q = roots[size_t(i)].p / cell;
        const glm::ivec3 c0 = glm::ivec3(glm::floor(q));
        uint32_t gid = 0;
        float best = 1e30f;
        for (int dz = -1; dz <= 1; ++dz)
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx) {
                    const glm::ivec3 c = c0 + glm::ivec3(dx, dy, dz);
                    const uint32_t h = uint32_t(c.x) * 73856093u ^ uint32_t(c.y) * 19349663u ^ uint32_t(c.z) * 83492791u;
                    const glm::vec3 jit = glm::vec3(hash11(h), hash11(h * 31u + 7u), hash11(h * 131u + 13u));
                    const float d2 = glm::dot(glm::vec3(c) + jit - q, glm::vec3(c) + jit - q);
                    if (d2 < best) { best = d2; gid = h; }
                }
        const float coh = glm::clamp(m.curlCoherence, 0.0f, 1.0f);
        const float gPhase = hash11(gid * 2654435761u + m.seed), sPhase = hash11(uint32_t(i) * 2654435761u + m.seed);
        // shortest-arc blend of the group and strand phases (0..1 turn)
        float dp = sPhase - gPhase;
        dp -= std::round(dp);
        const float phase = (gPhase + (1.0f - coh) * dp) * 2.0f * kPi;
        const float jit = glm::mix(hash11(uint32_t(i) * 40503u + m.seed), hash11(gid * 40503u + m.seed), coh);
        const float period = exprAt(m.expr, "period_cm", m.curlPeriodCm, uint32_t(i), m.seed, sc);
        const float turns = period > 0.0f ? polyLength(s) / (period * 0.01f) : m.curlCount;
        const float cnt = turns * (0.85f + 0.3f * jit);
        const float radius = exprAt(m.expr, "radius_mm", m.curlRadiusMm, uint32_t(i), m.seed, sc);
        const auto base = s;
        for (int k = 1; k < n; ++k) {
            const float u = float(k) / float(n - 1);
            const float th = 2.0f * kPi * cnt * u + phase;
            const float r = radius * 1e-3f * m.curlScale.eval(u);
            s[size_t(k)] = base[size_t(k)] + (F[size_t(k)][1] * std::cos(th) + F[size_t(k)][2] * std::sin(th)) * r;
        }
    }
}

inline void applyFrizz(const GroomModifier& m, std::vector<std::vector<glm::vec3>>& P, const ExprScope* sc = nullptr) {
    #pragma omp parallel for schedule(static)
    for (int i = 0; i < int(P.size()); ++i) {
        auto& s = P[size_t(i)];
        const int n = int(s.size());
        if (n < 3) continue;
        const float h = hash11(uint32_t(i) * 2654435761u + m.seed * 97u);
        const bool flyaway = hash11(uint32_t(i) * 1597334677u + m.seed) < glm::clamp(m.flyawayFraction, 0.0f, 1.0f);
        if (!flyaway && h >= glm::clamp(m.frizzFraction, 0.0f, 1.0f)) continue;
        const float mag = (flyaway ? 4.0f : 1.0f) * exprAt(m.expr, "magnitude_mm", m.frizzMm, uint32_t(i), m.seed, sc) * 1e-3f * (0.5f + h);
        const float freq = flyaway ? std::max(1.0f, m.frizzFrequency * 0.25f) : m.frizzFrequency;
        const glm::vec3 base = hash3(uint32_t(i) * 2246822519u + m.seed) * 131.0f;
        for (int k = 1; k < n; ++k) {
            const float u = float(k) / float(n - 1);
            const glm::vec3 tan = safeNorm(s[size_t(std::min(k + 1, n - 1))] - s[size_t(k - 1)]);
            const glm::vec3 d = projT(vnoise3(base + glm::vec3(u * freq, 0.0f, 0.0f)) * 2.0f, tan);
            s[size_t(k)] += d * mag * m.frizzScale.eval(u);
        }
    }
}

}  // namespace manual_detail
using manual_detail::eligibleAreaCm2;   // public: the area a count is spread over (groom_strand_distribution.md)

inline float driverClearanceM(DescKind k) { return k == DescKind::Scalp || k == DescKind::Custom ? 0.0012f : 0.0003f; }

// A driver guide's rest curve: the interpolated (unmodified) shape, collided. Shared by the build and the live preview so
// that an unedited preview reproduces the built drivers exactly.
inline void driverShape(const GroomSurface& S, const GuideSet& G, const InterpW& w, const glm::vec3& root, const glm::vec3& n,
                        float lengthScale, DescKind kind, std::vector<glm::vec3>& out) {
    interpolateShape(G, w, root, n, lengthScale, out);
    collideCurve(S, out, driverClearanceM(kind));
}

// Clear outer ear on a driver guide without changing its point count M. Shared by buildManualGroom() and
// manualDriverCurves() so the live GPU preview matches the built drivers exactly.
inline void clearDriverEar(const GroomSurface& S, std::vector<glm::vec3>& dc, const glm::vec3& driverN, DescKind kind) {
    if (kind != DescKind::Scalp || (!S.segEntersEarPinna && !S.onAuricle)) return;
    bool hitsEar = false;
    for (size_t k = 1; k < dc.size() && !hitsEar; ++k) {
        if (S.onAuricle && S.onAuricle(dc[k], 0.003f)) hitsEar = true;
        else if (S.segEntersEarPinna && S.segEntersEarPinna(dc[k - 1], dc[k])) hitsEar = true;
    }
    if (!hitsEar) return;
    const std::vector<float> origSeg = segLengths(dc);
    if (S.clearOuterEar) S.clearOuterEar(dc);
    const float clr = driverClearanceM(kind);
    for (size_t k = 1; k < dc.size(); ++k) {
        if (S.onAuricle && S.onAuricle(dc[k], 0.003f) && S.earMaskPushOut) S.earMaskPushOut(dc[k], 0.0045f);
        collidePointExact(S, dc[k - 1], dc[k], clr, driverN);
    }
    // Preserve smooth curvature and bounded segment lengths after ear clearance
    for (int it = 0; it < 4; ++it) {
        std::vector<glm::vec3> tmp = dc;
        for (size_t k = 1; k + 1 < dc.size(); ++k)
            dc[k] = 0.5f * tmp[k] + 0.25f * (tmp[k - 1] + tmp[k + 1]);
        restoreLengths(dc, origSeg);
        for (size_t k = 1; k < dc.size(); ++k) {
            if (S.onAuricle && S.onAuricle(dc[k], 0.003f) && S.earMaskPushOut) S.earMaskPushOut(dc[k], 0.0045f);
            collidePointExact(S, dc[k - 1], dc[k], clr, driverN);
        }
    }
    restoreLengths(dc, origSeg);
    bool pushedFinal = false;
    for (size_t k = 1; k < dc.size(); ++k) {
        if (S.onAuricle && S.onAuricle(dc[k], 0.003f) && S.earMaskPushOut) {
            if (S.earMaskPushOut(dc[k], 0.0045f)) pushedFinal = true;
        }
        collidePointExact(S, dc[k - 1], dc[k], clr, driverN);
        if (glm::length(dc[k] - dc[k - 1]) < 1e-5f) {
            const glm::vec3 dir = k >= 2 ? safeNorm(dc[k - 1] - dc[k - 2], driverN)
                                         : safeNorm(driverN);
            dc[k] = dc[k - 1] + dir * std::max(1e-4f, origSeg[k - 1]);
        }
    }
    if (pushedFinal) {
        restoreLengths(dc, origSeg);
        for (size_t k = 1; k < dc.size(); ++k) {
            collidePointExact(S, dc[k - 1], dc[k], clr, driverN);
            if (glm::length(dc[k] - dc[k - 1]) < 1e-5f) {
                const glm::vec3 dir = k >= 2 ? safeNorm(dc[k - 1] - dc[k - 2], driverN)
                                             : safeNorm(driverN);
                dc[k] = dc[k - 1] + dir * std::max(1e-4f, origSeg[k - 1]);
            }
        }
    }
}

inline float driverSpacingM(DescKind k) {
    switch (k) {
        case DescKind::Scalp: return 0.009f;
        case DescKind::Brows: return 0.0025f;
        case DescKind::Lashes: return 0.0012f;
        case DescKind::Custom: return 0.006f;
    }
    return 0.009f;
}

// Curl class (1 straight .. 4 coily) of a groom, from the head hair's enabled curl modifiers: tight radius and short
// period read as coily, wide and long as wavy.
inline float manualCurlPattern(const ManualGroomDoc& doc) {
    float best = 1.0f;
    for (const auto& D : doc.descs) {
        if (!D.visible || D.kind != DescKind::Scalp) continue;
        for (const auto& m : D.modifiers) {
            if (!m.enabled || m.type != ModType::Curl || m.curlRadiusMm <= 0.2f) continue;
            const float per = m.curlPeriodCm > 0.0f ? m.curlPeriodCm : 6.0f;
            // period 6 cm -> 2 (wavy), 2.2 -> 3 (curly), 0.9 -> 4 (coily)
            const float c = glm::clamp(2.0f + 2.0f * std::log(6.0f / std::max(0.3f, per)) / std::log(6.0f / 0.9f), 1.5f, 4.0f);
            best = std::max(best, c);
        }
    }
    return best;
}

// Per-point self-shadowing ("vertShade", 110 = unoccluded): optical depth through the hair's own density along the
// outward and upward directions, from a point-density grid. Inner layers and clump cores darken like real hair
// instead of every strand being lit as if it were on the surface.
inline void bakeManualShade(Groom& out, const glm::vec3& C) {
    const size_t nP = out.pos.size();
    if (nP == 0) return;
    glm::vec3 lo(1e9f), hi(-1e9f);
    for (const auto& p : out.pos) { lo = glm::min(lo, p); hi = glm::max(hi, p); }
    lo -= glm::vec3(0.01f);
    hi += glm::vec3(0.01f);
    const float cell = std::max(0.004f, std::max(hi.x - lo.x, std::max(hi.y - lo.y, hi.z - lo.z)) / 96.0f);
    const glm::ivec3 N = glm::max(glm::ivec3(1), glm::ivec3(glm::ceil((hi - lo) / cell)));
    std::vector<float> dens(size_t(N.x) * N.y * N.z, 0.0f);
    auto idx = [&](const glm::vec3& p, glm::ivec3& c) {
        c = glm::ivec3(glm::floor((p - lo) / cell));
        return c.x >= 0 && c.y >= 0 && c.z >= 0 && c.x < N.x && c.y < N.y && c.z < N.z;
    };
    // splat strand length (not point count: simplified strands have uneven spacing)
    for (size_t s = 0; s < out.strandFirst.size(); ++s) {
        const uint32_t a = out.strandFirst[s], n = out.strandCount[s];
        for (uint32_t k = 1; k < n; ++k) {
            const glm::vec3 p0 = out.pos[a + k - 1], p1 = out.pos[a + k];
            const float L = glm::length(p1 - p0);
            const int steps = std::max(1, int(L / (cell * 0.5f)));
            for (int t = 0; t < steps; ++t) {
                glm::ivec3 c;
                if (idx(glm::mix(p0, p1, (float(t) + 0.5f) / float(steps)), c)) dens[(size_t(c.z) * N.y + c.y) * N.x + c.x] += L / float(steps);
            }
        }
    }
    // normalise by a dense-but-not-extreme cell (90th percentile of the occupied cells)
    std::vector<float> occ;
    for (float d : dens) if (d > 0.0f) occ.push_back(d);
    if (occ.empty()) return;
    std::nth_element(occ.begin(), occ.begin() + long(occ.size() * 9 / 10), occ.end());
    const float ref = std::max(1e-6f, occ[occ.size() * 9 / 10]);
    for (float& d : dens) d /= ref;
    out.vertShade.assign(nP, 110);
    #pragma omp parallel for schedule(static)
    for (int i = 0; i < int(nP); ++i) {
        const glm::vec3 p = out.pos[size_t(i)];
        glm::vec3 r = p - C;
        r.y = std::max(r.y, -0.25f * glm::length(r));
        const glm::vec3 dirs[2] = {safeNorm(r, glm::vec3(0, 1, 0)), safeNorm(safeNorm(r, glm::vec3(0, 1, 0)) + glm::vec3(0, 1.2f, 0))};
        float tau = 0.0f;
        for (const auto& d : dirs)
            for (int st = 1; st <= 6; ++st) {
                glm::ivec3 c;
                if (idx(p + d * (cell * 1.1f * float(st)), c)) tau += dens[(size_t(c.z) * N.y + c.y) * N.x + c.x];
            }
        const float vis = std::exp(-0.22f * tau);
        // same range as the procedural lock / crevice micro-AO (0.6 .. 1.04); bit 0 is the renderer's "woven" flag
        out.vertShade[size_t(i)] = uint8_t(std::lround(110.0f * glm::mix(0.62f, 1.04f, vis))) & 0xFEu;
    }
}

// Scalp coverage layer (the renderer's scalp base pass): the skin under the head hair is tinted with the hair colour
// and fibre-striated along the local strand flow, so the scalp does not show through as bare skin between strands.
// Hairline: the natural hairline distance, or the painted density mask where one is painted.
template <class DescOutT>
inline void buildManualScalpBase(const GroomSurface& S, const ManualGroomDoc& doc, const std::vector<DescOutT>& per, Groom& out) {
    const size_t nV = S.V.size();
    std::vector<float> m(nV, -1.0f);
    bool painted = false, any = false;
    std::vector<glm::vec3> roots, flows;
    for (size_t di = 0; di < doc.descs.size(); ++di) {
        const auto& D = doc.descs[di];
        if (!D.visible || D.kind != DescKind::Scalp || per[di].strands.empty()) continue;
        any = true;
        painted = painted || D.mask.size() == nV;
        for (size_t v = 0; v < nV; ++v) m[v] = std::max(m[v], maskAt(S, D, v));
        for (size_t i = 0; i < per[di].strands.size(); i += 2) {
            const auto& sp = per[di].strands[i];
            if (sp.size() < 2) continue;
            // flow: the strand's direction over its first ~8 mm
            glm::vec3 q = sp.back();
            float arc = 0.0f;
            for (size_t k = 1; k < sp.size(); ++k) { arc += glm::length(sp[k] - sp[k - 1]); if (arc >= 0.008f) { q = sp[k]; break; } }
            roots.push_back(sp[0]);
            flows.push_back(q - sp[0]);
        }
    }
    if (!any || roots.empty()) return;
    // root grid for the nearest-flow lookup
    const float cell = 0.01f;
    std::unordered_map<int64_t, std::vector<int>> grid;
    auto key = [&](const glm::ivec3& c) { return (int64_t(c.x + 512) << 40) | (int64_t(c.y + 512) << 20) | int64_t(c.z + 512); };
    for (size_t i = 0; i < roots.size(); ++i) grid[key(glm::ivec3(glm::floor(roots[i] / cell)))].push_back(int(i));
    std::vector<float> sd(nV, -1.0f);
    for (size_t v = 0; v < nV; ++v) {
        if (m[v] < 0.0f) continue;
        sd[v] = (!painted && S.hairSd.size() == nV) ? S.hairSd[v] : (m[v] - 0.4f) * 0.03f;
    }
    std::vector<int64_t> remap(nV, -1);
    for (size_t t = 0; t < S.T.size(); ++t) {
        if (!S.triScalp[t]) continue;
        const glm::uvec3 tr = S.T[t];
        if (std::max(sd[tr.x], std::max(sd[tr.y], sd[tr.z])) < -0.002f) continue;
        if (S.onAuricle && (S.onAuricle(S.V[tr.x], 0.0012f) || S.onAuricle(S.V[tr.y], 0.0012f) || S.onAuricle(S.V[tr.z], 0.0012f))) continue;
        if (S.earAux.size() == nV && (S.earAux[tr.x] + S.earAux[tr.y] + S.earAux[tr.z]) / 3.0f < 0.08f) continue;
        for (int c = 0; c < 3; ++c) {
            const uint32_t v = tr[c];
            if (remap[v] < 0) {
                remap[v] = int64_t(out.scalpPos.size());
                const glm::vec3 p = S.V[v], n = S.N[v];
                // nearest strand root's flow, projected on the tangent plane
                glm::vec3 fl(0.0f, -1.0f, 0.0f);
                float bd = 1e30f;
                const glm::ivec3 c0 = glm::ivec3(glm::floor(p / cell));
                for (int dz = -1; dz <= 1; ++dz)
                    for (int dy = -1; dy <= 1; ++dy)
                        for (int dx = -1; dx <= 1; ++dx) {
                            auto it = grid.find(key(c0 + glm::ivec3(dx, dy, dz)));
                            if (it == grid.end()) continue;
                            for (int ri : it->second) {
                                const float d = glm::length(roots[size_t(ri)] - p);
                                if (d < bd) { bd = d; fl = flows[size_t(ri)]; }
                            }
                        }
                fl = safeNorm(projT(fl, n), safeNorm(projT(glm::vec3(0, -1, 0), n), glm::vec3(0, 0, -1)));
                const float aux = S.earAux.size() == nV ? S.earAux[v] : 1.0f;
                out.scalpPos.push_back(p + n * 0.00035f);
                out.scalpNrm.push_back(n);
                out.scalpFlow.push_back(fl);
                out.scalpSd.push_back(sd[v]);
                out.scalpAux.push_back(aux);
                out.scalpAlpha.push_back(glm::smoothstep(-0.002f, 0.010f, sd[v]) * aux);
            }
            out.scalpIdx.push_back(uint32_t(remap[v]));
        }
    }
}

// Interpolate, modify, collide and assemble every visible description into one Groom.
inline ManualBuildResult buildManualGroom(const GroomSurface& Sin, const ManualGroomDoc& doc) {
    using namespace manual_detail;
    // a description with a hairline / nape offset (a converted style): the natural hairline signed distance is recomputed
    // with that offset (continuous, interpolated per barycentric point), instead of freezing it into a painted mask
    GroomSurface Soff;
    const GroomSurface* Sp = &Sin;
    for (const auto& Dh : doc.descs) {
        if (!Dh.visible || Dh.kind != DescKind::Scalp) continue;
        if (Sin.scalpDist && Sin.hairSd.size() == Sin.V.size() && (std::abs(Dh.hairlineOffsetMm) > 0.01f || std::abs(Dh.napeOffsetMm) > 0.01f)) {
            Soff = Sin;
            const float hl = Dh.hairlineOffsetMm * 1e-3f, np = Dh.napeOffsetMm * 1e-3f;
            #pragma omp parallel for schedule(static)
            for (int i = 0; i < int(Soff.V.size()); ++i) {
                Soff.hairSd[size_t(i)] = Sin.scalpDist(Soff.V[size_t(i)], Soff.N[size_t(i)], hl, np);
                Soff.hairPrior[size_t(i)] = hairPriorFromSd(Soff.hairSd[size_t(i)]);
            }
            Sp = &Soff;
        }
        break;
    }
    const GroomSurface& S = *Sp;
    const auto t0 = std::chrono::steady_clock::now();
    ManualBuildResult R;
    Groom& out = R.groom;
    const int M = std::max(4, doc.guidePoints);
    out.M = M;
    out.manual = true;
    R.binding.M = M;
    R.binding.guideCounts.resize(doc.descs.size(), 0);
    if (!S.valid()) { R.warnings.push_back("no groom surface (head not loaded)"); return R; }

    struct DescOut {
        std::vector<std::vector<glm::vec3>> strands;
        std::vector<Root> roots;
        std::vector<int> strandDriver;        // global driver index
        std::vector<float> widthK;            // per strand width factor (hairline)
        std::vector<uint8_t> vellus;          // short fine hairline strands
        std::vector<StrandExprInfo> exprInfo; // per strand context for expressions
        int widthExprFails = 0;               // width_mm expression evaluations without a finite value
    };
    std::vector<DescOut> per(doc.descs.size());
    std::vector<std::vector<glm::vec3>> driverCurves;
    std::vector<int> driverRegion;
    std::vector<int> descDrvBase(doc.descs.size(), 0), descDrvCount(doc.descs.size(), 0);

    for (size_t di = 0; di < doc.descs.size(); ++di) {
        const GroomDescription& D = doc.descs[di];
        R.binding.guideCounts[di] = D.guides.size();
        ManualDescStats st;
        st.name = D.name;
        st.guides = int(D.guides.size());
        if (!D.visible || D.guides.empty()) { R.descStats.push_back(st); continue; }
        const int nCv = std::max(3, D.cvCount);
        const GuideSet Gs = makeGuideSet(D, S, nCv);     // strand resolution
        const GuideSet Gm = makeGuideSet(D, S, M);       // driver resolution
        if (Gs.root.empty()) { R.descStats.push_back(st); continue; }
        std::mt19937 rng(0x9e3779b9u ^ (D.seed * 2654435761u) ^ uint32_t(di * 40503u));
        float area = 0.0f;
        auto& o = per[di];
        o.roots = sampleRoots(S, D, Gs, rng, area, R.warnings);
        st.areaCm2 = area;
        if (o.roots.empty()) { R.warnings.push_back(D.name + ": no roots (mask empty or no eligible surface)"); R.descStats.push_back(st); continue; }
        // interpolate
        const size_t nS = o.roots.size();
        o.strands.assign(nS, {});
        std::vector<InterpW> W(nS);
        // expression context: root position around / up the head (in the description's own root frame), the
        // dominant guide and, for length_scale, the guide-weighted length before scaling
        std::map<std::string, std::atomic<int>> exprFails;
        for (const auto& m : D.modifiers) for (const auto& kv : m.expr.r) exprFails[kv.first];
        for (const auto& kv : D.expr.r) exprFails[kv.first];
        const bool anyExpr = !exprFails.empty();
        o.exprInfo.clear();
        std::vector<float> guideLen;
        if (anyExpr) {
            o.exprInfo.assign(nS, {});
            glm::vec3 c0(0.0f);
            float y0 = 1e30f, y1 = -1e30f;
            for (const auto& r : o.roots) { c0 += r.p; y0 = std::min(y0, r.p.y); y1 = std::max(y1, r.p.y); }
            c0 /= float(nS);
            for (size_t i = 0; i < nS; ++i) {
                const glm::vec3 d = o.roots[i].p - c0;
                float u = std::atan2(d.x, d.z) / (2.0f * kPi);
                if (u < 0.0f) u += 1.0f;
                o.exprInfo[i].rootU = u;
                o.exprInfo[i].rootV = y1 > y0 ? (o.roots[i].p.y - y0) / (y1 - y0) : 0.5f;
                o.exprInfo[i].region = float(o.roots[i].region);
            }
            for (const auto& g : Gs.c) guideLen.push_back(polyLength(g));
        }
        ExprScope scope{anyExpr ? &o.exprInfo : nullptr, anyExpr ? &exprFails : nullptr};
        #pragma omp parallel for schedule(dynamic, 256)
        for (int i = 0; i < int(nS); ++i) {
            W[size_t(i)] = interpWeights(Gs, o.roots[size_t(i)].p, o.roots[size_t(i)].n, o.roots[size_t(i)].region);
            if (anyExpr) {
                const InterpW& w = W[size_t(i)];
                int gBest = w.n > 0 ? w.g[0] : 0;
                float wBest = -1.0f, lenW = 0.0f, wSum = 0.0f;
                for (int k = 0; k < w.n; ++k) {
                    if (w.g[k] < 0) continue;
                    if (w.w[k] > wBest) { wBest = w.w[k]; gBest = w.g[k]; }
                    if (size_t(w.g[k]) < guideLen.size()) { lenW += w.w[k] * guideLen[size_t(w.g[k])]; wSum += w.w[k]; }
                }
                o.exprInfo[size_t(i)].guideId = float(std::max(0, gBest));
                o.exprInfo[size_t(i)].length = wSum > 0.0f ? lenW / wSum * 100.0f : 0.0f;   // pre-scale, cm
            }
            interpolateShape(Gs, W[size_t(i)], o.roots[size_t(i)].p, o.roots[size_t(i)].n,
                             exprAt(D.expr, "length_scale", D.lengthScale, uint32_t(i), D.seed, &scope), o.strands[size_t(i)]);
        }
        if (anyExpr) {   // from here on `length` is the interpolated strand's own length (cm), before modifiers
            float Lmax = 0.0f;
            for (size_t i = 0; i < nS; ++i) {
                o.exprInfo[i].length = polyLength(o.strands[i]) * 100.0f;
                Lmax = std::max(Lmax, o.exprInfo[i].length);
            }
            for (auto& si : o.exprInfo) si.normLength = Lmax > 0.0f ? si.length / Lmax : 0.0f;
        }
        // drivers: spaced subset of the roots, un-modified interpolated curves at the driver resolution
        std::vector<glm::vec3> rp(nS);
        for (size_t i = 0; i < nS; ++i) rp[i] = o.roots[i].p;
        std::vector<int> drv = spacedSubset(rp, driverSpacingM(D.kind), D.seed * 31u + 5u);
        if (drv.empty()) drv.push_back(0);
        const int drvBase = int(driverCurves.size());
        descDrvBase[di] = drvBase;
        descDrvCount[di] = int(drv.size());
        for (int i : drv) {
            const auto& r = o.roots[size_t(i)];
            const InterpW w = interpWeights(Gm, r.p, r.n, r.region);
            std::vector<glm::vec3> c;
            driverShape(S, Gm, w, r.p, r.n, D.lengthScale, D.kind, c);
            driverCurves.push_back(c);
            driverRegion.push_back(r.region);
            R.binding.driverDesc.push_back(int(di));
            R.binding.driverW.push_back(w);
            R.binding.driverRoot.push_back(r.p);
            R.binding.driverN.push_back(r.n);
            R.binding.driverLenScale.push_back(D.lengthScale);
        }
        // bind strands to the nearest driver of the same region (falls back to any driver of the description)
        o.strandDriver.assign(nS, drvBase);
        #pragma omp parallel for schedule(dynamic, 256)
        for (int i = 0; i < int(nS); ++i) {
            int best = -1, bestAny = -1;
            float bd = 1e30f, bdAny = 1e30f;
            for (size_t j = 0; j < drv.size(); ++j) {
                const float d = glm::length(rp[size_t(drv[j])] - rp[size_t(i)]);
                if (d < bdAny) { bdAny = d; bestAny = int(j); }
                if (o.roots[size_t(drv[j])].region == o.roots[size_t(i)].region && d < bd) { bd = d; best = int(j); }
            }
            o.strandDriver[size_t(i)] = drvBase + (best >= 0 ? best : std::max(0, bestAny));
        }
        // modifier stack
        for (const auto& m : D.modifiers) {
            if (!m.enabled) continue;
            switch (m.type) {
                case ModType::Clump: applyClump(m, o.strands, o.roots, area, &Gs.root, &scope); break;
                case ModType::Noise: applyNoise(m, o.strands, o.roots, &scope); break;
                case ModType::Cut: applyCut(m, o.strands, &scope); break;
                case ModType::Curl: {
                    // too few points a turn draws each curl as a zig-zag (neighbours cross into a net): say so
                    double Lm = 0.0;   // longest strand before curling (axis length)
                    for (size_t i = 0; i < o.strands.size(); i += 16) Lm = std::max(Lm, double(polyLength(o.strands[i])));
                    applyCurl(m, o.strands, o.roots, &scope);
                    const float per = m.curlPeriodCm > 0.0f ? m.curlPeriodCm * 0.01f : 0.0f;
                    const float turns = per > 0.0f ? float(Lm) / per : m.curlCount;
                    if (turns > 0.5f && float(D.cvCount) / turns < 5.0f) {
                        char msg[200];
                        std::snprintf(msg, sizeof msg, ": curl under-sampled (%.1f CVs a turn): raise cv_count toward %d or lengthen period_cm",
                                      double(float(D.cvCount) / turns), std::min(96, int(std::ceil(turns * 7.0f)) + 8));
                        R.warnings.push_back(D.name + msg);
                    }
                    break;
                }
                case ModType::Frizz: applyFrizz(m, o.strands, &scope); break;
            }
        }
        // expressions that gave a non-finite value: those strands used the plain value. width_mm is evaluated when the
        // strands are emitted (below) and reported there.
        for (const auto& [k, n] : exprFails) {
            const int c = n.load();
            if (c <= 0 || k == "width_mm") continue;
            const bool onDesc = D.expr.has(k);
            std::string txt = onDesc ? D.expr.text(k) : std::string();
            if (!onDesc) for (const auto& m : D.modifiers) if (m.expr.has(k)) { txt = m.expr.text(k); break; }
            char msg[160];
            std::snprintf(msg, sizeof msg, ": %s expression gave no finite value for %d of %zu strands (their plain value was used): ",
                          k.c_str(), c, nS);
            R.warnings.push_back(D.name + msg + txt);
        }
        // root volume (body): each strand stands off the head by its own layer height, reached over the first
        // centimetres; the push is radial from the head centre (horizontal below it), so hanging lengths widen
        // the silhouette instead of growing longer
        o.widthK.assign(nS, 1.0f);
        o.vellus.assign(nS, 0);
        if (D.volumeMm > 0.0f && (D.kind == DescKind::Scalp || D.kind == DescKind::Custom)) {
            #pragma omp parallel for schedule(static)
            for (int i = 0; i < int(nS); ++i) {
                auto& sp = o.strands[size_t(i)];
                const float h = D.volumeMm * 1e-3f * (0.12f + 0.88f * std::sqrt(hash11(uint32_t(i) * 668265263u + D.seed + 3u)));
                float arc = 0.0f;
                for (size_t k = 1; k < sp.size(); ++k) {
                    arc += glm::length(sp[k] - sp[k - 1]);
                    glm::vec3 d = sp[k] - S.C;
                    d.y = std::max(d.y, 0.0f);
                    const glm::vec3 dir = safeNorm(glm::mix(o.roots[size_t(i)].n, safeNorm(d, o.roots[size_t(i)].n), 0.6f), o.roots[size_t(i)].n);
                    sp[k] += dir * h * glm::smoothstep(0.0f, 0.035f, arc);
                }
            }
        }
        // hairline: thinner strands where the mask fades; a share of them become short fine vellus hairs
        if (D.kind == DescKind::Scalp) {
            for (int i = 0; i < int(nS); ++i) {
                const float ef = glm::smoothstep(0.2f, 0.9f, o.roots[size_t(i)].edge);
                o.widthK[size_t(i)] = glm::mix(0.5f, 1.0f, ef);
                if (D.hairlineSoftness > 0.0f && hash11(uint32_t(i) * 374761393u + D.seed + 17u) < D.hairlineSoftness * (1.0f - ef)) {
                    auto& sp = o.strands[size_t(i)];
                    const float L = polyLength(sp);
                    // vellus / baby hairs are 6-28 mm whatever the style's length (a share of a 50 cm curly strand
                    // left 2-15 cm hairs lying across the forehead), never more than a quarter of the strand
                    const float vl = glm::mix(0.006f, 0.028f, hash11(uint32_t(i) * 40503u + D.seed));
                    setCurveLength(sp, std::max(0.004f, std::min(vl, 0.25f * L)));
                    o.vellus[size_t(i)] = 1;
                    o.widthK[size_t(i)] *= 0.6f;
                }
            }
        }
        // collide & clear outer ear pinna
        const float clearBase = D.kind == DescKind::Scalp ? 0.0004f : 0.0001f;
        const float clearRise = D.kind == DescKind::Scalp ? 0.0012f : 0.0002f;
        const bool checkEar = D.kind == DescKind::Scalp && (bool(S.segEntersEarPinna) || bool(S.onAuricle));
        std::vector<uint8_t> dropStrand(nS, 0);
        #pragma omp parallel for schedule(static)
        for (int i = 0; i < int(nS); ++i) {
            auto& s = o.strands[size_t(i)];
            const glm::vec3 rootN = o.roots[size_t(i)].n;
            glm::vec3 prevOrig = s.empty() ? glm::vec3(0.0f) : s[0];
            for (size_t k = 1; k < s.size(); ++k) {
                const float u = float(k) / float(s.size() - 1);
                const float clear = clearBase + clearRise * std::min(1.0f, u * 4.0f);
                const glm::vec3 orig = s[k];
                collidePoint(S, s[k - 1], s[k], glm::length(orig - prevOrig), clear, rootN);
                prevOrig = orig;
            }
            if (checkEar && s.size() >= 2) {
                bool hitsEar = false;
                for (size_t k = 1; k < s.size() && !hitsEar; ++k) {
                    if (S.onAuricle && S.onAuricle(s[k], 0.003f)) hitsEar = true;
                    else if (S.segEntersEarPinna && S.segEntersEarPinna(s[k - 1], s[k])) hitsEar = true;
                }
                if (hitsEar) {
                    const std::vector<float> origSeg = segLengths(s);
                    if (S.clearOuterEar) S.clearOuterEar(s);
                    for (size_t k = 1; k < s.size(); ++k) {
                        const float u = float(k) / float(s.size() - 1);
                        const float clear = clearBase + clearRise * std::min(1.0f, u * 4.0f);
                        if (S.onAuricle && S.onAuricle(s[k], 0.003f) && S.earMaskPushOut) S.earMaskPushOut(s[k], 0.0045f);
                        collidePointExact(S, s[k - 1], s[k], clear, rootN);
                    }
                    bool stretched = false;
                    for (size_t k = 1; k < s.size(); ++k) {
                        if (glm::length(s[k] - s[k - 1]) > std::max(0.024f, origSeg[k - 1] * 1.8f)) {
                            stretched = true;
                            break;
                        }
                    }
                    if (stretched && s.size() >= 3) {
                        for (int it = 0; it < 3; ++it) {
                            std::vector<glm::vec3> tmp = s;
                            for (size_t k = 1; k + 1 < s.size(); ++k)
                                s[k] = 0.5f * tmp[k] + 0.25f * (tmp[k - 1] + tmp[k + 1]);
                            restoreLengths(s, origSeg);
                        }
                        for (size_t k = 1; k < s.size(); ++k) {
                            const float u = float(k) / float(s.size() - 1);
                            const float clear = clearBase + clearRise * std::min(1.0f, u * 4.0f);
                            if (S.onAuricle && S.onAuricle(s[k], 0.003f) && S.earMaskPushOut) S.earMaskPushOut(s[k], 0.0045f);
                            collidePointExact(S, s[k - 1], s[k], clear, rootN);
                        }
                    }
                    // Residual strands rooted directly on the ear crease: trim before the crossing
                    for (size_t k = 1; k < s.size(); ++k) {
                        const bool bad = (S.segEntersEarPinna && S.segEntersEarPinna(s[k - 1], s[k])) ||
                                         (S.onAuricle && S.onAuricle(s[k], 0.003f)) ||
                                         glm::length(s[k] - s[k - 1]) > 0.022f;
                        if (bad) {
                            if (k < 2) dropStrand[size_t(i)] = 1;
                            else s.resize(k);
                            break;
                        }
                    }
                }
            }
            if (!dropStrand[size_t(i)] && D.kind == DescKind::Scalp && S.segmentCrossesSkin && s.size() >= 2) {
                int subs = 0;
                for (size_t k = 1; k < s.size() && subs < 8; ) {
                    glm::vec3 hitP, hitN;
                    if (S.segmentCrossesSkin(s[k - 1], s[k], hitP, hitN)) {
                        const float u = float(k) / float(s.size());
                        const float clear = clearBase + clearRise * std::min(1.0f, u * 4.0f);
                        const glm::vec3 nPos = safeNorm(hitN, rootN);
                        const float off = clear + 0.0006f;
                        glm::vec3 mid = hitP + nPos * off;
                        if (S.sdfExact) {
                            glm::vec3 g;
                            const float sdPos = S.sdfExact(mid, g);
                            const glm::vec3 midNeg = hitP - nPos * off;
                            const float sdNeg = S.sdfExact(midNeg, g);
                            if (sdNeg > sdPos) mid = midNeg;
                        }
                        collidePointExact(S, s[k - 1], mid, clear, rootN);
                        if (glm::length(mid - s[k - 1]) >= 1e-4f && glm::length(s[k] - mid) >= 1e-4f) {
                            s.insert(s.begin() + long(k), mid);
                            ++subs;
                            continue;
                        }
                    }
                    ++k;
                }
            }
        }
        if (checkEar && std::find(dropStrand.begin(), dropStrand.end(), uint8_t(1)) != dropStrand.end()) {
            std::vector<std::vector<glm::vec3>> s2;
            std::vector<Root> r2;
            std::vector<int> d2;
            std::vector<float> w2;
            std::vector<uint8_t> v2;
            std::vector<StrandExprInfo> e2;
            s2.reserve(nS); r2.reserve(nS); d2.reserve(nS); w2.reserve(nS); v2.reserve(nS);
            if (!o.exprInfo.empty()) e2.reserve(nS);
            for (size_t i = 0; i < nS; ++i) {
                if (dropStrand[i]) continue;
                s2.push_back(std::move(o.strands[i]));
                r2.push_back(o.roots[i]);
                d2.push_back(o.strandDriver[i]);
                w2.push_back(o.widthK[i]);
                v2.push_back(o.vellus[i]);
                if (!o.exprInfo.empty()) e2.push_back(o.exprInfo[i]);
            }
            o.strands.swap(s2); o.roots.swap(r2); o.strandDriver.swap(d2); o.widthK.swap(w2); o.vellus.swap(v2);
            if (!o.exprInfo.empty()) o.exprInfo.swap(e2);
        }
        st.strands = int(o.strands.size());
        st.requested = D.area == GenArea::AlongGuides ? std::max(1, int(std::lround(D.density * area)))
                                                      : int(std::lround(double(D.density) * double(area)));
        st.drivers = int(drv.size());
        R.descStats.push_back(st);
    }

    const int nG = int(driverCurves.size());
    if (nG == 0) {
        R.warnings.push_back("nothing to generate: add guides to a visible description");
        out.stats.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        return R;
    }
    // ---- guides (drivers): clear outer ear without changing point count M
    for (int g = 0; g < nG; ++g) {
        const GroomDescription& D = doc.descs[size_t(R.binding.driverDesc[size_t(g)])];
        clearDriverEar(S, driverCurves[size_t(g)], R.binding.driverN[size_t(g)], D.kind);
    }
    // ---- trajectory-aware strand-to-driver re-binding (keeps R.binding live-preview untouched)
    // Strands near flow discontinuities (bangs/side, ear wrap) previously bound by root distance alone,
    // yielding |offW| up to 185 mm so wind swung strands through the crown/temple. Re-bind using root + mid + tip.
    {
        std::vector<float> drvLen(size_t(nG), 1e-4f);
        for (int g = 0; g < nG; ++g) drvLen[size_t(g)] = std::max(1e-4f, polyLength(driverCurves[size_t(g)]));
        auto sampleCurveAt = [M](const std::vector<glm::vec3>& dc, float arc, float Lg) {
            const float gp = glm::clamp(arc / Lg, 0.0f, 1.0f) * float(M - 1);
            const int k0 = std::min(int(gp), M - 2);
            const float t = gp - float(k0);
            return glm::mix(dc[size_t(k0)], dc[size_t(k0 + 1)], t);
        };
        for (size_t di = 0; di < doc.descs.size(); ++di) {
            if (descDrvCount[di] <= 1) continue;
            const int base = descDrvBase[di];
            const int cnt = descDrvCount[di];
            auto& o = per[di];
            #pragma omp parallel for schedule(dynamic, 256)
            for (int i = 0; i < int(o.strands.size()); ++i) {
                const auto& sp = o.strands[size_t(i)];
                if (sp.size() < 2) continue;
                const glm::vec3 p0 = sp.front();
                const glm::vec3 pMid = sp[sp.size() / 2];
                const glm::vec3 pTip = sp.back();
                const float L = polyLength(sp);
                const int gCur = o.strandDriver[size_t(i)];
                bool hadCur = false;
                float curScore = 1e30f;
                if (gCur >= base && gCur < base + cnt) {
                    hadCur = true;
                    const auto& dc0 = driverCurves[size_t(gCur)];
                    const float Lg0 = std::max(drvLen[size_t(gCur)], L);
                    const glm::vec3 dMid0 = sampleCurveAt(dc0, 0.5f * L, Lg0);
                    const glm::vec3 dTip0 = sampleCurveAt(dc0, L, Lg0);
                    const float curMid = glm::length(pMid - dMid0);
                    const float curTip = glm::length(pTip - dTip0);
                    const glm::vec3 sDir = safeNorm(pTip - p0, glm::vec3(0, -1, 0));
                    const glm::vec3 gDir = safeNorm(dTip0 - dc0[0], sDir);
                    if (std::max(curMid, curTip) <= 0.028f && glm::dot(sDir, gDir) >= 0.80f) continue;
                    curScore = glm::length(dc0[0] - p0) + 0.8f * curMid + 0.8f * curTip;
                }
                const int sReg = o.roots[size_t(i)].region;
                int bestLocal = -1, bestLocalAny = -1, bestFar = -1, bestFarAny = -1;
                float bScore = 1e30f, bScoreAny = 1e30f, bFar = 1e30f, bFarAny = 1e30f;
                for (int j = 0; j < cnt; ++j) {
                    const int g = base + j;
                    const auto& dc = driverCurves[size_t(g)];
                    const float dRoot = glm::length(dc[0] - p0);
                    const bool sameReg = (driverRegion[size_t(g)] == sReg);
                    if (dRoot < 0.045f) {
                        const float Lg = std::max(drvLen[size_t(g)], L);
                        const float score = dRoot
                            + 0.8f * glm::length(pMid - sampleCurveAt(dc, 0.5f * L, Lg))
                            + 0.8f * glm::length(pTip - sampleCurveAt(dc, L, Lg));
                        if (score < bScoreAny) { bScoreAny = score; bestLocalAny = g; }
                        if (sameReg && score < bScore) { bScore = score; bestLocal = g; }
                    }
                    if (dRoot < bFarAny) { bFarAny = dRoot; bestFarAny = g; }
                    if (sameReg && dRoot < bFar) { bFar = dRoot; bestFar = g; }
                }
                if (bestLocal >= 0 && (!hadCur || bScore < 0.85f * curScore)) o.strandDriver[size_t(i)] = bestLocal;
                else if (bestLocalAny >= 0 && (!hadCur || bScoreAny < 0.85f * curScore)) o.strandDriver[size_t(i)] = bestLocalAny;
                else if (!hadCur && bestFar >= 0) o.strandDriver[size_t(i)] = bestFar;
                else if (!hadCur && bestFarAny >= 0) o.strandDriver[size_t(i)] = bestFarAny;
            }
        }
    }
    out.guideRest.resize(size_t(nG) * M);
    out.guideRestFrame.resize(size_t(nG) * M);
    out.guideGroup.assign(size_t(nG), 0);
    out.guidePinned.resize(size_t(nG));
    out.guideStiff.resize(size_t(nG));
    out.guideLocalStiff.resize(size_t(nG));
    out.guideSegLen.resize(size_t(nG));
    for (int g = 0; g < nG; ++g) {
        const GroomDescription& D = doc.descs[size_t(R.binding.driverDesc[size_t(g)])];
        std::vector<glm::mat3> F;
        transportFrames(driverCurves[size_t(g)], R.binding.driverN[size_t(g)], F);
        for (int k = 0; k < M; ++k) {
            out.guideRest[size_t(g) * M + size_t(k)] = driverCurves[size_t(g)][size_t(k)];
            out.guideRestFrame[size_t(g) * M + size_t(k)] = glm::quat_cast(F[size_t(k)]);
        }
        out.guideSegLen[size_t(g)] = polyLength(driverCurves[size_t(g)]) / float(M - 1);
        out.guidePinned[size_t(g)] = D.simulate ? 2 : M;
        out.guideStiff[size_t(g)] = D.simulate ? glm::clamp(D.stiffness, 0.0f, 1.0f) : 1.0f;
        out.guideLocalStiff[size_t(g)] = D.simulate ? 0.4f + 0.5f * glm::clamp(D.stiffness, 0.0f, 1.0f) : 1.0f;
    }

    // ---- per-strand point reduction: Douglas-Peucker keeps curl and frizz extremes and drops redundant points on
    // straight runs, so the point budget holds far more strands (coverage) at the same render cost.
    // Near the ear pinna, tighten segments to <= 7-8 mm so animated chords cannot bridge over the 3-4 mm helix ridge.
    for (size_t di = 0; di < per.size(); ++di) {
        const GroomDescription& D = doc.descs[di];
        auto& o = per[di];
        const bool checkEarSeg = (D.kind == DescKind::Scalp && bool(S.onAuricle));
        const float clrEar = D.kind == DescKind::Scalp ? 0.0016f : 0.0003f;
        #pragma omp parallel for schedule(dynamic, 512)
        for (int i = 0; i < int(o.strands.size()); ++i) {
            auto& sp = o.strands[size_t(i)];
            {   // collision bisection can park a point exactly on its predecessor: drop zero-length segments
                std::vector<glm::vec3> dd;
                dd.reserve(sp.size());
                for (const auto& q : sp)
                    if (dd.empty() || glm::length(q - dd.back()) >= 1e-5f) dd.push_back(q);
                if (dd.size() >= 2 && dd.size() < sp.size()) sp.swap(dd);
            }
            bool nearEar = false;
            if (checkEarSeg && sp.size() >= 2) {
                for (const auto& q : sp) {
                    if (S.onAuricle(q, 0.025f)) { nearEar = true; break; }
                }
                if (nearEar) {
                    const glm::vec3 rootN = size_t(i) < o.roots.size() ? o.roots[size_t(i)].n : glm::vec3(0, 1, 0);
                    int subs = 0;
                    for (size_t k = 1; k < sp.size() && subs < 16; ) {
                        const float segL = glm::length(sp[k] - sp[k - 1]);
                        if (segL > 0.008f) {
                            glm::vec3 mid = 0.5f * (sp[k - 1] + sp[k]);
                            if (S.onAuricle(sp[k - 1], 0.025f) || S.onAuricle(sp[k], 0.025f) || S.onAuricle(mid, 0.025f)) {
                                if (S.onAuricle(mid, 0.003f) && S.earMaskPushOut) S.earMaskPushOut(mid, 0.0045f);
                                collidePointExact(S, sp[k - 1], mid, clrEar, rootN);
                                const bool earBad = S.segEntersEarPinna &&
                                    (S.segEntersEarPinna(sp[k - 1], mid) || S.segEntersEarPinna(mid, sp[k]));
                                if (!earBad && glm::length(mid - sp[k - 1]) >= 1e-4f && glm::length(sp[k] - mid) >= 1e-4f) {
                                    sp.insert(sp.begin() + long(k), mid);
                                    ++subs;
                                    continue;
                                }
                            }
                        }
                        ++k;
                    }
                }
            }
            if (sp.size() <= 5) continue;
            std::vector<int> keep;
            simplifyDP(sp, 0.00030f, keep, nearEar ? 0.007f : 0.018f);
            if (keep.size() < 4 || keep.size() >= sp.size()) continue;
            std::vector<glm::vec3> r;
            r.reserve(keep.size());
            for (int k : keep) r.push_back(sp[size_t(k)]);
            bool chordBad = false;
            if (S.sdfExact || S.segEntersEarPinna || S.segmentCrossesSkin) {
                for (size_t k = 1; k < r.size() && !chordBad; ++k) {
                    glm::vec3 hitP, hitN;
                    if (S.segEntersEarPinna && S.segEntersEarPinna(r[k - 1], r[k])) chordBad = true;
                    else if (S.segmentCrossesSkin && S.segmentCrossesSkin(r[k - 1], r[k], hitP, hitN)) chordBad = true;
                    else if (S.sdfExact) {
                        glm::vec3 g;
                        if (S.sdfExact(0.5f * (r[k - 1] + r[k]), g) < -0.0002f) chordBad = true;
                    }
                }
            }
            if (!chordBad) sp.swap(r);
        }
    }

    // ---- render strands sorted by driver; point budget
    struct Item { int driver; int desc; int idx; };
    std::vector<Item> items;
    size_t totalPts = 0;
    for (size_t di = 0; di < per.size(); ++di)
        for (size_t i = 0; i < per[di].strands.size(); ++i) {
            items.push_back({per[di].strandDriver[i], int(di), int(i)});
            totalPts += per[di].strands[i].size();
        }
    float widthComp = 1.0f;
    if (totalPts > size_t(doc.pointBudget) && doc.pointBudget > 0) {
        std::mt19937 rng(1234567u);
        std::shuffle(items.begin(), items.end(), rng);
        std::vector<Item> kept;
        size_t acc = 0;
        for (const auto& it : items) {
            const size_t c = per[size_t(it.desc)].strands[size_t(it.idx)].size();
            if (acc + c > size_t(doc.pointBudget)) continue;
            acc += c;
            kept.push_back(it);
        }
        widthComp = std::sqrt(float(items.size()) / float(std::max<size_t>(1, kept.size())));
        out.stats.clampedByBudget = int(items.size() - kept.size());
        R.warnings.push_back("point budget: kept " + std::to_string(kept.size()) + " of " + std::to_string(items.size()) + " strands");
        items.swap(kept);
    }
    std::stable_sort(items.begin(), items.end(), [](const Item& a, const Item& b) {
        return a.driver != b.driver ? a.driver < b.driver : a.idx < b.idx;
    });
    out.guideStrandBegin.assign(size_t(nG) + 1, 0);
    glm::vec3 hiSig(0.0f);
    bool hiSet = false;
    for (const auto& D : doc.descs)
        if (!hiSet && D.kind == DescKind::Scalp) { hiSig = melaninSigma(D.highlightEumelanin, D.highlightPheomelanin); hiSet = true; }
    if (!hiSet && !doc.descs.empty()) hiSig = melaninSigma(doc.descs[0].highlightEumelanin, doc.descs[0].highlightPheomelanin);
    int curG = -1;
    std::vector<int> descPts(doc.descs.size(), 0), descKept(doc.descs.size(), 0);
    for (size_t si = 0; si < items.size(); ++si) {
        const auto& it = items[si];
        while (curG < it.driver) { ++curG; out.guideStrandBegin[size_t(curG)] = uint32_t(si); }
        const GroomDescription& D = doc.descs[size_t(it.desc)];
        const auto& P = per[size_t(it.desc)].strands[size_t(it.idx)];
        const uint32_t key = uint32_t(it.idx) * 9781u + uint32_t(it.desc) * 7919u + D.seed;
        out.strandFirst.push_back(uint32_t(out.pos.size()));
        out.strandCount.push_back(uint32_t(P.size()));
        out.strandGuide.push_back(it.driver);
        out.strandSeed.push_back(hash11(key));
        const auto& PO = per[size_t(it.desc)];
        const bool vel = size_t(it.idx) < PO.vellus.size() && PO.vellus[size_t(it.idx)];
        out.strandVellus.push_back(vel ? 1 : 0);
        out.strandBlunt.push_back(0);
        out.strandLoose.push_back(0);
        out.strandFace.push_back((D.kind == DescKind::Brows || D.kind == DescKind::Lashes) ? 1 : 0);
        const float wk = size_t(it.idx) < PO.widthK.size() ? PO.widthK[size_t(it.idx)] : 1.0f;
        const ExprScope wScope{&PO.exprInfo, nullptr};
        float wPlain = D.widthMm;
        if (D.expr.has("width_mm")) {
            bool failed = false;
            wPlain = exprAt(D.expr, "width_mm", D.widthMm, uint32_t(it.idx), D.seed, &wScope, size_t(-1), &failed);
            if (failed) ++per[size_t(it.desc)].widthExprFails;
        }
        const float w = (D.expr.has("width_mm") ? wPlain
                                                 : D.widthMm * (0.85f + 0.3f * hash11(key ^ 0x51u))) * 1e-3f * std::min(widthComp, 2.6f) * wk;
        out.strandWidth.push_back(w);
        glm::vec3 sig = melaninSigma(D.eumelanin, D.pheomelanin) * (1.0f + D.pigmentVariation * (hash11(key ^ 0xa7u) * 2.0f - 1.0f));
        if (D.tint.size() == S.V.size() * 4 && !P.empty()) {   // painted dye, by where the strand is rooted
            const int nv = S.nearestVertex(P[0]);
            const float a = nv >= 0 ? float(D.tint[size_t(nv) * 4 + 3]) / 255.0f : 0.0f;
            if (a > 0.004f) sig = glm::mix(sig, dyeSigma(glm::vec3(D.tint[size_t(nv) * 4], D.tint[size_t(nv) * 4 + 1], D.tint[size_t(nv) * 4 + 2]) / 255.0f), a);
        }
        out.strandSigma.push_back(sig);
        out.strandHighlight.push_back(hash11(key ^ 0x3cu) < D.highlightFraction ? 0.75f + 0.25f * hash11(key ^ 0x77u) : 0.0f);
        const float L = polyLength(P);
        const float Lg = std::max(1e-4f, out.guideSegLen[size_t(it.driver)] * float(M - 1));
        const float gDenom = std::max(Lg, L);
        float acc = 0.0f;
        for (size_t k = 0; k < P.size(); ++k) {
            if (k) acc += glm::length(P[k] - P[k - 1]);
            const float u = L > 0.0f ? acc / L : 0.0f;
            out.pos.push_back(P[k]);
            out.u.push_back(u);
            out.gParam.push_back(glm::clamp(acc / gDenom, 0.0f, 1.0f) * float(M - 1));
            out.vertShade.push_back(110);
            out.ptWidth.push_back(w * std::max(0.02f, D.widthRamp.eval(u)));
        }
        descPts[size_t(it.desc)] += int(P.size());
        ++descKept[size_t(it.desc)];
    }
    while (curG < nG) { ++curG; out.guideStrandBegin[size_t(curG)] = uint32_t(items.size()); }
    for (size_t di = 0; di < per.size() && di < doc.descs.size(); ++di) {
        if (per[di].widthExprFails <= 0) continue;
        char msg[160];
        std::snprintf(msg, sizeof msg, ": width_mm expression gave no finite value for %d strands (their plain value was used): ",
                      per[di].widthExprFails);
        R.warnings.push_back(doc.descs[di].name + msg + doc.descs[di].expr.text("width_mm"));
    }
    for (auto& st : R.descStats) {
        const int di = doc.find(st.name);
        if (di >= 0) { st.points = descPts[size_t(di)]; st.kept = descKept[size_t(di)]; }
    }

    bakeManualShade(out, S.C);
    buildManualScalpBase(S, doc, per, out);

    // ---- spec: no ties, so the renderer takes the plain strand path; the curl class follows the head hair's
    // curl modifier (the renderer picks its curly lock / volume paths from it)
    StyleSpec spec;
    spec.name = "groom:" + doc.name;
    spec.curlPattern = manualCurlPattern(doc);
    spec.flyaways = 0.0f;
    spec.tipLighten = doc.tipLighten;
    for (const auto& D : doc.descs)
        if (D.kind == DescKind::Scalp) { spec.eumelanin = D.eumelanin; spec.pheomelanin = D.pheomelanin; break; }
    out.spec = spec;
    out.baseSigma = melaninSigma(spec.eumelanin, spec.pheomelanin);
    out.hiSigma = hiSig;
    out.tipLighten = doc.tipLighten;

    // ---- audit: render points inside the surface, ear pinna crossings, root clearance
    const auto& auditSdf = S.sdfExact ? S.sdfExact : S.sdf;
    int pen = 0, earOcc = 0;
    float minRoot = 1e9f;
    #pragma omp parallel for reduction(+:pen,earOcc) schedule(static)
    for (int s = 0; s < int(out.strandFirst.size()); ++s) {
        const uint32_t f0 = out.strandFirst[size_t(s)], cnt = out.strandCount[size_t(s)];
        for (uint32_t k = 1; k < cnt; ++k) {
            const size_t pi = f0 + k;
            if (out.u[pi] >= 0.02f) {
                glm::vec3 g;
                if (auditSdf(out.pos[pi], g) < -0.0005f) pen++;
            }
            if (S.segEntersEarPinna && S.segEntersEarPinna(out.pos[pi - 1], out.pos[pi])) earOcc++;
        }
    }
    for (size_t s = 0; s < out.strandFirst.size(); ++s) {
        glm::vec3 g;
        minRoot = std::min(minRoot, auditSdf(out.pos[out.strandFirst[s]], g));
    }
    out.stats.penetratingPoints = pen;
    out.stats.earPinnaOccludingPts = earOcc;
    out.stats.minRootClearanceMm = out.strandFirst.empty() ? 0.0f : minRoot * 1000.0f;
    out.stats.strands = int(out.strandFirst.size());
    out.stats.guides = nG;
    out.stats.points = int(out.pos.size());
    out.stats.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    return R;
}

// Driver curves (head space, nDrivers * M) re-derived from the document's current guides with the build's weights:
// the live GPU preview while guides are edited. Returns false when guides were added / removed since the build
// (the binding no longer matches; regenerate instead).
inline bool manualDriverCurves(const GroomSurface& S, const ManualGroomDoc& doc, const ManualBinding& b, std::vector<glm::vec3>& out) {
    if (!b.valid() || b.guideCounts.size() != doc.descs.size()) return false;
    for (size_t di = 0; di < doc.descs.size(); ++di)
        if (doc.descs[di].guides.size() != b.guideCounts[di]) return false;
    std::vector<GuideSet> sets(doc.descs.size());
    std::vector<uint8_t> made(doc.descs.size(), 0);
    out.resize(b.driverDesc.size() * size_t(b.M));
    std::vector<glm::vec3> c;
    for (size_t g = 0; g < b.driverDesc.size(); ++g) {
        const size_t di = size_t(b.driverDesc[g]);
        if (!made[di]) { sets[di] = makeGuideSet(doc.descs[di], S, b.M); made[di] = 1; }
        const GuideSet& G = sets[di];
        const InterpW& w = b.driverW[g];
        for (int i = 0; i < w.n; ++i) if (w.g[i] < 0 || w.g[i] >= int(G.c.size())) return false;
        driverShape(S, G, w, b.driverRoot[g], b.driverN[g], b.driverLenScale[g], doc.descs[di].kind, c);
        clearDriverEar(S, c, b.driverN[g], doc.descs[di].kind);
        std::copy(c.begin(), c.end(), out.begin() + long(g * size_t(b.M)));
    }
    return true;
}

// ------------------------------------------------------------------------------------------------ painting
enum class PaintMode : int { Paint = 0, Erase = 1, Smooth = 2, Flood = 3 };

// Paint the density mask (value 0..1) of a description with a spherical brush (surface distance approximated by
// Euclidean distance; vertices facing away from the brush normal are skipped).
inline int paintMask(const GroomSurface& S, GroomDescription& D, const glm::vec3& center, const glm::vec3& nrm, float radiusM,
                     float value, PaintMode mode, float strength = 1.0f) {
    if (D.mask.size() != S.V.size()) {   // start from what the description grows now
        std::vector<float> m(S.V.size());
        for (size_t i = 0; i < m.size(); ++i) m[i] = maskAt(S, D, i);
        D.mask.swap(m);
    }
    int n = 0;
    if (mode == PaintMode::Flood) { std::fill(D.mask.begin(), D.mask.end(), glm::clamp(value, 0.0f, 1.0f)); return int(D.mask.size()); }
    const glm::vec3 nn = safeNorm(nrm, glm::vec3(0, 1, 0));
    std::vector<int> touched;
    for (size_t i = 0; i < S.V.size(); ++i) {
        const float d = glm::length(S.V[i] - center);
        if (d >= radiusM || glm::dot(S.N[i], nn) < 0.0f) continue;
        touched.push_back(int(i));
    }
    const float target = mode == PaintMode::Erase ? 0.0f : glm::clamp(value, 0.0f, 1.0f);
    float mean = 0.0f;
    for (int i : touched) mean += D.mask[size_t(i)];
    mean /= float(std::max<size_t>(1, touched.size()));
    for (int i : touched) {
        const float w = glm::smoothstep(radiusM, radiusM * 0.35f, glm::length(S.V[size_t(i)] - center)) * glm::clamp(strength, 0.0f, 1.0f);
        float& m = D.mask[size_t(i)];
        m = mode == PaintMode::Smooth ? glm::mix(m, mean, w) : glm::mix(m, target, w);
        ++n;
    }
    return n;
}

// Paint region ids (hard brush; region maps are categorical).
inline int paintRegion(const GroomSurface& S, GroomDescription& D, const glm::vec3& center, const glm::vec3& nrm, float radiusM, int region) {
    if (D.region.size() != S.V.size()) D.region.assign(S.V.size(), 0);
    const glm::vec3 nn = safeNorm(nrm, glm::vec3(0, 1, 0));
    int n = 0;
    for (size_t i = 0; i < S.V.size(); ++i) {
        if (glm::length(S.V[i] - center) >= radiusM || glm::dot(S.N[i], nn) < 0.0f) continue;
        D.region[i] = uint8_t(std::clamp(region, 0, 255));
        ++n;
    }
    return n;
}

// Paint a dye on the scalp: every strand takes the colour of the place it grows from. amount 0 takes the dye out again.
inline int paintTint(const GroomSurface& S, GroomDescription& D, const glm::vec3& center, const glm::vec3& nrm, float radiusM, const glm::vec3& srgb,
                     float amount, float strength = 1.0f) {
    if (D.tint.size() != S.V.size() * 4) D.tint.assign(S.V.size() * 4, 0);
    const glm::vec3 nn = safeNorm(nrm, glm::vec3(0, 1, 0));
    int n = 0;
    for (size_t i = 0; i < S.V.size(); ++i) {
        const float d = glm::length(S.V[i] - center);
        if (d >= radiusM || glm::dot(S.N[i], nn) < 0.0f) continue;
        const float w = glm::smoothstep(radiusM, radiusM * 0.5f, d) * glm::clamp(strength, 0.0f, 1.0f);
        uint8_t* t = &D.tint[i * 4];
        const float a0 = float(t[3]) / 255.0f, a1 = glm::mix(a0, glm::clamp(amount, 0.0f, 1.0f), w);
        if (amount > 0.0f) {
            const float k = a0 < 0.004f ? 1.0f : w;     // the first dab sets the colour, later ones blend
            for (int c = 0; c < 3; ++c) t[c] = uint8_t(std::lround(glm::mix(float(t[c]), glm::clamp(srgb[c], 0.0f, 1.0f) * 255.0f, k)));
        }
        t[3] = uint8_t(std::lround(a1 * 255.0f));
        ++n;
    }
    return n;
}

// Region split by a plane through the head centre (x = C.x + offset): left side region 1, right side region 2 —
// the usual centre/side parting, as a starting point for painting.
inline void regionSplitX(const GroomSurface& S, GroomDescription& D, float offsetM) {
    D.region.assign(S.V.size(), 0);
    for (size_t i = 0; i < S.V.size(); ++i) D.region[i] = (S.V[i].x >= S.C.x + offsetM) ? 1 : 2;
}

// ------------------------------------------------------------------------------------------------ JSON
// uint8 run-length encoding for masks / region maps ([value, count, value, count, ...])
inline nlohmann::json rleEncode(const std::vector<uint8_t>& v) {
    nlohmann::json a = nlohmann::json::array();
    size_t i = 0;
    while (i < v.size()) {
        size_t j = i;
        while (j < v.size() && v[j] == v[i]) ++j;
        a.push_back(int(v[i]));
        a.push_back(int(j - i));
        i = j;
    }
    return a;
}
inline std::vector<uint8_t> rleDecode(const nlohmann::json& a) {
    std::vector<uint8_t> v;
    if (!a.is_array()) return v;
    for (size_t i = 0; i + 1 < a.size(); i += 2) v.insert(v.end(), size_t(a[i + 1].get<int>()), uint8_t(a[i].get<int>()));
    return v;
}

inline nlohmann::json rampToJson(const Ramp& r) {
    nlohmann::json a = nlohmann::json::array();
    for (const auto& k : r.keys) a.push_back({k.pos, k.value});
    return a;
}
inline bool rampFromJson(const nlohmann::json& a, Ramp& r) {
    if (!a.is_array() || a.empty()) return false;
    Ramp t;
    for (const auto& k : a) {
        if (k.is_array() && k.size() >= 2 && k[0].is_number() && k[1].is_number())
            t.keys.push_back({glm::clamp(k[0].get<float>(), 0.0f, 1.0f), k[1].get<float>()});
        else if (k.is_object() && k.contains("pos") && k.contains("value"))
            t.keys.push_back({glm::clamp(k["pos"].get<float>(), 0.0f, 1.0f), k["value"].get<float>()});
        else return false;
    }
    t.sortKeys();
    r = t;
    return true;
}

inline nlohmann::json modifierToJson(const GroomModifier& m) {
    nlohmann::json j = {{"type", modTypeName(m.type)}, {"name", m.name}, {"enabled", m.enabled}, {"seed", m.seed}};
    switch (m.type) {
        case ModType::Clump:
            j["clump"] = m.clump; j["clump_scale"] = rampToJson(m.clumpScale); j["density"] = m.clumpDensity; j["variance"] = m.clumpVariance;
            j["use_guides"] = m.clumpUseGuides;
            break;
        case ModType::Noise:
            j["magnitude_cm"] = m.magnitude; j["frequency"] = m.frequency; j["magnitude_scale"] = rampToJson(m.magScale);
            j["correlation"] = m.correlation; j["preserve_length"] = m.preserveLength;
            break;
        case ModType::Cut: j["amount"] = m.cutAmount; j["random"] = m.cutRandom; break;
        case ModType::Curl:
            j["radius_mm"] = m.curlRadiusMm; j["count"] = m.curlCount; j["period_cm"] = m.curlPeriodCm; j["coherence"] = m.curlCoherence; j["group_mm"] = m.curlGroupMm; j["curl_scale"] = rampToJson(m.curlScale);
            break;
        case ModType::Frizz:
            j["magnitude_mm"] = m.frizzMm; j["frequency"] = m.frizzFrequency; j["fraction"] = m.frizzFraction;
            j["flyaways"] = m.flyawayFraction; j["frizz_scale"] = rampToJson(m.frizzScale);
            break;
    }
    for (const auto& [k, e] : m.expr.r) j[k] = e.text();   // the expression replaces the plain value
    return j;
}

// Apply modifier parameters from JSON (unknown keys are reported in `unknown`). Ranges are clamped by the caller.
// An invalid expression leaves its attribute unchanged and is reported in `invalid` ("key: message @pos").
inline void modifierFromJson(const nlohmann::json& j, GroomModifier& m, std::vector<std::string>* unknown = nullptr,
                             std::vector<std::string>* invalid = nullptr) {
    for (const auto& [k, v] : j.items()) {
        // a number sets the attribute (and drops its expression); a string is a per-strand expression. A lone
        // rand(lo, hi) also sets the plain value to its midpoint (shown by UIs that know no expressions); any other
        // expression keeps the plain value, which it can read as `value`.
        auto f = [&](float& dst) {
            const std::string key = k == "magnitude" ? "magnitude_cm" : k;
            if (v.is_number()) { dst = v.get<float>(); m.expr.r.erase(key); return; }
            if (!v.is_string()) return;
            ExprError err;
            if (!m.expr.set(key, v.get<std::string>(), err)) {
                if (invalid) invalid->push_back(key + ": " + err.message + " (at " + std::to_string(err.pos) + ")");
                return;
            }
            glm::vec2 r;
            if (m.expr.range(key, r)) dst = 0.5f * (r.x + r.y);
        };
        if (k == "type" || k == "name") continue;
        else if (k == "enabled") m.enabled = v.is_boolean() ? v.get<bool>() : m.enabled;
        else if (k == "seed") m.seed = v.is_number() ? uint32_t(v.get<double>()) : m.seed;
        else if (k == "clump") f(m.clump);
        else if (k == "clump_scale") rampFromJson(v, m.clumpScale);
        else if (k == "density") f(m.clumpDensity);
        else if (k == "variance") f(m.clumpVariance);
        else if (k == "use_guides") m.clumpUseGuides = v.is_boolean() ? v.get<bool>() : m.clumpUseGuides;
        else if (k == "magnitude_cm" || k == "magnitude") f(m.magnitude);
        else if (k == "frequency") f(m.type == ModType::Frizz ? m.frizzFrequency : m.frequency);
        else if (k == "magnitude_mm") f(m.frizzMm);
        else if (k == "fraction") f(m.frizzFraction);
        else if (k == "flyaways") f(m.flyawayFraction);
        else if (k == "frizz_scale") rampFromJson(v, m.frizzScale);
        else if (k == "period_cm") f(m.curlPeriodCm);
        else if (k == "coherence") f(m.curlCoherence);
        else if (k == "group_mm") f(m.curlGroupMm);
        else if (k == "magnitude_scale") rampFromJson(v, m.magScale);
        else if (k == "correlation") f(m.correlation);
        else if (k == "preserve_length") f(m.preserveLength);
        else if (k == "amount") f(m.cutAmount);
        else if (k == "random") f(m.cutRandom);
        else if (k == "radius_mm") f(m.curlRadiusMm);
        else if (k == "count") f(m.curlCount);
        else if (k == "curl_scale") rampFromJson(v, m.curlScale);
        else if (unknown) unknown->push_back(k);
    }
}

inline nlohmann::json descToJson(const GroomDescription& d, bool withMaps = true) {
    nlohmann::json g = nlohmann::json::array();
    for (const auto& c : d.guides) {
        nlohmann::json cv = nlohmann::json::array();
        for (const auto& p : c.cv) cv.push_back({p.x, p.y, p.z});
        g.push_back({{"cv", cv}, {"n", {c.n.x, c.n.y, c.n.z}}});
        if (c.pinned) g.back()["pinned"] = true;
    }
    nlohmann::json mods = nlohmann::json::array();
    for (const auto& m : d.modifiers) mods.push_back(modifierToJson(m));
    nlohmann::json j = {{"name", d.name}, {"collection", d.collection}, {"kind", descKindName(d.kind)}, {"visible", d.visible},
                        {"area", genAreaName(d.area)}, {"density", d.density}, {"near_radius_mm", d.nearRadiusMm}, {"seed", d.seed},
                        {"max_strands", d.maxStrands}, {"cv_count", d.cvCount}, {"length_scale", d.lengthScale}, {"width_mm", d.widthMm},
                        {"width_ramp", rampToJson(d.widthRamp)}, {"volume_mm", d.volumeMm}, {"hairline_offset_mm", d.hairlineOffsetMm}, {"nape_offset_mm", d.napeOffsetMm},
                        {"hairline_softness", d.hairlineSoftness}, {"stiffness", d.stiffness}, {"simulate", d.simulate},
                        {"eumelanin", d.eumelanin}, {"pheomelanin", d.pheomelanin}, {"pigment_variation", d.pigmentVariation},
                        {"highlight_fraction", d.highlightFraction}, {"highlight_eumelanin", d.highlightEumelanin},
                        {"highlight_pheomelanin", d.highlightPheomelanin}, {"modifiers", mods}, {"guides", g}};
    for (const auto& [k, e] : d.expr.r) j[k] = e.text();
    if (withMaps) {
        if (!d.mask.empty()) {
            std::vector<uint8_t> q(d.mask.size());
            for (size_t i = 0; i < q.size(); ++i) q[i] = uint8_t(std::lround(glm::clamp(d.mask[i], 0.0f, 1.0f) * 255.0f));
            j["mask_rle"] = rleEncode(q);
        }
        if (!d.region.empty()) j["region_rle"] = rleEncode(d.region);
        for (int c = 0; c < 4 && !d.tint.empty(); ++c) {   // channel by channel, painted areas are flat
            std::vector<uint8_t> q(d.tint.size() / 4);
            for (size_t i = 0; i < q.size(); ++i) q[i] = d.tint[i * 4 + size_t(c)];
            j["tint_rle"].push_back(rleEncode(q));
        }
    }
    return j;
}

inline bool descFromJson(const nlohmann::json& j, GroomDescription& d, std::string& err) {
    try {
        DescKind k = DescKind::Scalp;
        if (j.contains("kind") && !descKindFromName(j["kind"].get<std::string>(), k)) { err = "unknown kind"; return false; }
        d = makeDescription(k, j.value("name", std::string("desc")), j.value("collection", std::string("Hair_coll")));
        d.modifiers.clear();
        d.visible = j.value("visible", true);
        if (j.contains("area")) genAreaFromName(j["area"].get<std::string>(), d.area);
        d.density = j.value("density", d.density);
        d.nearRadiusMm = j.value("near_radius_mm", d.nearRadiusMm);
        d.seed = j.value("seed", d.seed);
        d.maxStrands = j.value("max_strands", d.maxStrands);
        d.cvCount = j.value("cv_count", d.cvCount);
        // length_scale / width_mm: a number or a per-strand expression (an invalid one fails the load)
        for (const char* k : {"length_scale", "width_mm"}) {
            float& dst = std::string(k) == "width_mm" ? d.widthMm : d.lengthScale;
            if (!j.contains(k)) continue;
            if (j[k].is_number()) { dst = j[k].get<float>(); d.expr.r.erase(k); continue; }
            if (!j[k].is_string()) continue;
            ExprError xe;
            if (!d.expr.set(k, j[k].get<std::string>(), xe)) {
                err = d.name + "." + k + ": invalid expression: " + xe.message + " (at " + std::to_string(xe.pos) + ")";
                return false;
            }
            glm::vec2 r;
            if (d.expr.range(k, r)) dst = 0.5f * (r.x + r.y);
        }
        if (j.contains("width_ramp")) rampFromJson(j["width_ramp"], d.widthRamp);
        d.volumeMm = j.value("volume_mm", 0.0f);                 // documents before these fields: unchanged look
        d.hairlineSoftness = j.value("hairline_softness", 0.0f);
        d.hairlineOffsetMm = j.value("hairline_offset_mm", 0.0f);
        d.napeOffsetMm = j.value("nape_offset_mm", 0.0f);
        d.stiffness = j.value("stiffness", d.stiffness);
        d.simulate = j.value("simulate", d.simulate);
        d.eumelanin = j.value("eumelanin", d.eumelanin);
        d.pheomelanin = j.value("pheomelanin", d.pheomelanin);
        d.pigmentVariation = j.value("pigment_variation", d.pigmentVariation);
        d.highlightFraction = j.value("highlight_fraction", d.highlightFraction);
        d.highlightEumelanin = j.value("highlight_eumelanin", d.highlightEumelanin);
        d.highlightPheomelanin = j.value("highlight_pheomelanin", d.highlightPheomelanin);
        if (j.contains("modifiers"))
            for (const auto& mj : j["modifiers"]) {
                ModType t;
                if (!modTypeFromName(mj.value("type", std::string()), t)) { err = "unknown modifier type"; return false; }
                GroomModifier m = makeModifier(t, mj.value("name", nextModifierName(d, t)));
                std::vector<std::string> bad;
                modifierFromJson(mj, m, nullptr, &bad);
                if (!bad.empty()) { err = d.name + "." + m.name + ": invalid expression: " + bad.front(); return false; }
                d.modifiers.push_back(m);
            }
        if (j.contains("guides"))
            for (const auto& gj : j["guides"]) {
                GuideCurve c;
                for (const auto& p : gj["cv"]) c.cv.push_back(glm::vec3(p[0].get<float>(), p[1].get<float>(), p[2].get<float>()));
                if (gj.contains("n")) c.n = glm::vec3(gj["n"][0].get<float>(), gj["n"][1].get<float>(), gj["n"][2].get<float>());
                c.pinned = gj.value("pinned", false);
                if (c.cv.size() >= 2) d.guides.push_back(c);
            }
        if (j.contains("mask_rle")) {
            auto q = rleDecode(j["mask_rle"]);
            d.mask.resize(q.size());
            for (size_t i = 0; i < q.size(); ++i) d.mask[i] = float(q[i]) / 255.0f;
        }
        if (j.contains("region_rle")) d.region = rleDecode(j["region_rle"]);
        if (j.contains("tint_rle") && j["tint_rle"].size() == 4)
            for (size_t c = 0; c < 4; ++c) {
                const auto q = rleDecode(j["tint_rle"][c]);
                if (c == 0) d.tint.assign(q.size() * 4, 0);
                for (size_t i = 0; i < q.size() && i * 4 + c < d.tint.size(); ++i) d.tint[i * 4 + c] = q[i];
            }
    } catch (const std::exception& e) {
        err = e.what();
        return false;
    }
    return true;
}

inline nlohmann::json docToJson(const ManualGroomDoc& doc, bool withMaps = true) {
    nlohmann::json ds = nlohmann::json::array();
    for (const auto& d : doc.descs) ds.push_back(descToJson(d, withMaps));
    return {{"format", "cc.manual_groom/1"}, {"name", doc.name}, {"active", doc.active}, {"surface_verts", doc.surfaceVerts},
            {"guide_points", doc.guidePoints}, {"tip_lighten", doc.tipLighten}, {"point_budget", doc.pointBudget}, {"descriptions", ds}};
}

inline bool docFromJson(const nlohmann::json& j, ManualGroomDoc& doc, std::string& err) {
    if (j.value("format", std::string()) != "cc.manual_groom/1") { err = "not a cc.manual_groom/1 document"; return false; }
    ManualGroomDoc d;
    d.name = j.value("name", d.name);
    d.active = j.value("active", 0);
    d.surfaceVerts = j.value("surface_verts", size_t(0));
    d.guidePoints = std::clamp(j.value("guide_points", d.guidePoints), 4, 48);
    d.tipLighten = j.value("tip_lighten", d.tipLighten);
    d.pointBudget = j.value("point_budget", d.pointBudget);
    if (j.contains("descriptions"))
        for (const auto& dj : j["descriptions"]) {
            GroomDescription g;
            if (!descFromJson(dj, g, err)) return false;
            d.descs.push_back(g);
        }
    d.active = std::clamp(d.active, 0, std::max(0, int(d.descs.size()) - 1));
    doc = d;
    return true;
}

}  // namespace fbh
