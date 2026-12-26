// Typed manual-groom commands (see GroomOps.hpp). One implementation for the bridge / AI agent and the Groom panel.
#include "GroomOps.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <chrono>
#include <filesystem>
#include <unordered_map>

namespace fb {

namespace {

namespace fs = std::filesystem;

struct OpError {
    std::string code, msg;
    nlohmann::json details = nullptr;   // returned as the result's data (e.g. an expression error's position)
};
[[noreturn]] void fail(const std::string& code, const std::string& msg) { throw OpError{code, msg}; }

std::string fmtRange(double lo, double hi) {
    char b[96];
    std::snprintf(b, sizeof(b), "[%g, %g]", lo, hi);
    return b;
}

struct Args {
    const nlohmann::json& j;
    bool has(const char* k) const { return j.is_object() && j.contains(k) && !j[k].is_null(); }
    double num(const char* k, double def, double lo, double hi) const {
        if (!has(k)) return def;
        if (!j[k].is_number()) fail("INVALID_ARGUMENTS", std::string(k) + " must be a number");
        const double v = j[k].get<double>();
        if (v < lo - 1e-9 || v > hi + 1e-9) fail("OUT_OF_RANGE", std::string(k) + " range is " + fmtRange(lo, hi));
        return v;
    }
    int integer(const char* k, int def, int lo, int hi) const { return int(std::lround(num(k, def, lo, hi))); }
    std::string str(const char* k, const std::string& def = std::string()) const {
        if (!has(k)) return def;
        if (!j[k].is_string()) fail("INVALID_ARGUMENTS", std::string(k) + " must be a string");
        return j[k].get<std::string>();
    }
    bool boolean(const char* k, bool def) const {
        if (!has(k)) return def;
        if (!j[k].is_boolean()) fail("INVALID_ARGUMENTS", std::string(k) + " must be true or false");
        return j[k].get<bool>();
    }
};

struct GrowDefaults {
    float lengthCm, lift, bendCm;
    const char* flow;
    glm::vec3 gravity;
    float clearMm;
    int cv;
};
GrowDefaults growDefaults(fbh::DescKind k) {
    switch (k) {
        case fbh::DescKind::Scalp: return {15.0f, 0.35f, 6.0f, "down", glm::vec3(0, -1, 0), 1.5f, 10};
        case fbh::DescKind::Brows: return {0.9f, 0.08f, 40.0f, "lateral", glm::vec3(0, -1, 0), 0.3f, 5};
        case fbh::DescKind::Lashes: return {0.9f, 0.25f, 1.4f, "forward", glm::vec3(0, 1, 0), 0.3f, 6};
        case fbh::DescKind::Custom: return {3.0f, 0.3f, 10.0f, "out", glm::vec3(0, -1, 0), 0.8f, 6};
    }
    return {15.0f, 0.35f, 6.0f, "down", glm::vec3(0, -1, 0), 1.5f, 10};
}

const fbh::GroomSurface& surfaceOf(FBHairStudio& s) {
    const fbh::GroomSurface* S = s.groomSurface();
    if (!S || !S->valid()) fail("UNAVAILABLE", "no head surface (the hair studio has no head loaded)");
    return *S;
}

fbh::GroomDescription& targetDesc(FBHairStudio& s, const Args& a) {
    auto& doc = s.manualDoc;
    if (a.has("description")) {
        const int i = doc.find(a.str("description"));
        if (i < 0) fail("UNKNOWN_DESCRIPTION", "no description '" + a.str("description") + "' (groom.state lists them)");
        return doc.descs[size_t(i)];
    }
    fbh::GroomDescription* d = doc.activeDesc();
    if (!d) fail("NO_DESCRIPTION", "the groom has no description; add one with groom.description.add");
    return *d;
}

// a point on the head from {"az_deg","el_deg"} | {"point":[x,y,z]} | {"screen":[u,v]}
void resolvePoint(GroomOpContext& c, const nlohmann::json& w, glm::vec3& p, glm::vec3& n, const char* what = "position") {
    const fbh::GroomSurface& S = surfaceOf(*c.studio);
    Args a{w};
    if (!w.is_object()) fail("INVALID_ARGUMENTS", std::string(what) + " must be an object {az_deg, el_deg} | {point} | {screen}");
    if (a.has("az_deg") || a.has("el_deg")) {
        const float az = float(a.num("az_deg", 0.0, -360.0, 360.0)), el = float(a.num("el_deg", 0.0, -90.0, 90.0));
        if (!S.surfacePoint(az, el, p, n)) fail("NO_SURFACE_HIT", std::string(what) + ": no head surface at az " + std::to_string(az) + " el " + std::to_string(el));
        return;
    }
    if (a.has("point")) {
        const auto& v = w["point"];
        if (!v.is_array() || v.size() != 3 || !v[0].is_number() || !v[1].is_number() || !v[2].is_number())
            fail("INVALID_ARGUMENTS", std::string(what) + ".point must be [x, y, z] in metres");
        p = S.projectToSurface(glm::vec3(v[0].get<float>(), v[1].get<float>(), v[2].get<float>()));
        n = S.normalAt(p);
        return;
    }
    if (a.has("screen")) {
        const auto& v = w["screen"];
        if (!v.is_array() || v.size() != 2 || !v[0].is_number() || !v[1].is_number()) fail("INVALID_ARGUMENTS", std::string(what) + ".screen must be [u, v] in 0..1");
        if (!c.viewRay) fail("UNAVAILABLE", "screen positions need the viewport (use az_deg / el_deg)");
        glm::vec3 ro, rd;
        if (!c.viewRay(v[0].get<double>(), v[1].get<double>(), ro, rd) || !S.raycast(ro, rd, p, n))
            fail("NO_SURFACE_HIT", std::string(what) + ": the view ray misses the head");
        return;
    }
    fail("INVALID_ARGUMENTS", std::string(what) + " needs az_deg/el_deg, point or screen");
}

glm::vec3 resolveDir(const fbh::GroomSurface& S, const nlohmann::json& v, const glm::vec3& root, const glm::vec3& n, const char* def) {
    glm::vec3 d;
    if (v.is_null()) { fbh::flowDirection(S, def, root, n, d); return d; }
    if (v.is_string()) {
        if (!fbh::flowDirection(S, v.get<std::string>(), root, n, d))
            fail("INVALID_ARGUMENTS", "unknown flow '" + v.get<std::string>() + "' (down, back, forward, left, right, up, out, radial, lateral or [x,y,z])");
        return d;
    }
    if (v.is_array() && v.size() == 3 && v[0].is_number() && v[1].is_number() && v[2].is_number()) {
        d = glm::vec3(v[0].get<float>(), v[1].get<float>(), v[2].get<float>());
        if (glm::length(d) < 1e-6f) fail("INVALID_ARGUMENTS", "direction vector is zero");
        return glm::normalize(d);
    }
    fail("INVALID_ARGUMENTS", "flow must be a name or [x, y, z]");
}

std::vector<int> resolveIds(const fbh::GroomDescription& d, const nlohmann::json& v) {
    std::vector<int> ids;
    if (v.is_null() || (v.is_string() && v.get<std::string>() == "all")) {
        for (int i = 0; i < int(d.guides.size()); ++i) ids.push_back(i);
        return ids;
    }
    auto one = [&](const nlohmann::json& x) {
        if (!x.is_number_integer()) fail("INVALID_ARGUMENTS", "guide ids are integers (groom.guide.list)");
        const int i = x.get<int>();
        if (i < 0 || i >= int(d.guides.size())) fail("UNKNOWN_GUIDE", "guide " + std::to_string(i) + " does not exist (description has " + std::to_string(d.guides.size()) + ")");
        ids.push_back(i);
    };
    if (v.is_array()) for (const auto& x : v) one(x);
    else one(v);
    std::sort(ids.begin(), ids.end());
    ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
    return ids;
}

fbh::GuideCurve growAt(const fbh::GroomSurface& S, const fbh::GroomDescription& d, const Args& a, const glm::vec3& p, const glm::vec3& n,
                       float lengthCm) {
    const GrowDefaults g = growDefaults(d.kind);
    const glm::vec3 dir = resolveDir(S, a.has("flow") ? a.j["flow"] : nlohmann::json(), p, n, g.flow);
    glm::vec3 grav = g.gravity;
    if (a.has("gravity")) grav = resolveDir(S, a.j["gravity"], p, n, "down");
    fbh::GuideCurve c;
    c.n = n;
    c.cv = fbh::growGuide(S, p, n, dir, lengthCm * 0.01f, a.integer("cv_count", g.cv, 2, 64), float(a.num("lift", g.lift, 0.0, 1.0)),
                          float(a.num("bend_cm", g.bendCm, 0.3, 200.0)) * 0.01f, grav, g.clearMm * 1e-3f);
    return c;
}

nlohmann::json guideJson(const fbh::GroomSurface& S, const fbh::GuideCurve& g, int id) {
    float az, el, taz, tel;
    S.toSph(g.cv.front(), az, el);
    S.toSph(g.cv.back(), taz, tel);
    return {{"id", id}, {"root_az_deg", std::round(az * 10.0f) / 10.0f}, {"root_el_deg", std::round(el * 10.0f) / 10.0f},
            {"tip_az_deg", std::round(taz * 10.0f) / 10.0f}, {"tip_el_deg", std::round(tel * 10.0f) / 10.0f},
            {"length_cm", std::round(fbh::polyLength(g.cv) * 1000.0f) / 10.0f}, {"cvs", g.cv.size()},
            {"root", {g.cv.front().x, g.cv.front().y, g.cv.front().z}}};
}

// iBUG-68 landmark polyline -> spaced points
std::vector<glm::vec3> landmarkLine(GroomOpContext& c, const std::vector<int>& ids, int count) {
    if (!c.landmark) fail("LANDMARKS_UNAVAILABLE", "this head has no facial landmarks: place the guides with groom.guide.add / add_row");
    std::vector<glm::vec3> pts;
    for (int i : ids) {
        glm::vec3 p;
        if (!c.landmark(i, p)) fail("LANDMARKS_UNAVAILABLE", "this head has no facial landmarks: place the guides with groom.guide.add / add_row");
        pts.push_back(p);
    }
    return fbh::resampleByArc(pts, std::max(2, count));
}

// an expression string for attribute `key`: compiled (INVALID_EXPRESSION with the position and reason when it is not
// valid). A lone rand(lo, hi) must stay inside the attribute's range; any other expression is clamped to it per strand.
fbh::Expr checkExpression(const std::string& key, const std::string& text, double lo, double hi) {
    fbh::Expr e;
    fbh::ExprError err;
    if (!e.compile(text, err)) {
        throw OpError{"INVALID_EXPRESSION", key + ": " + err.message + " (at character " + std::to_string(err.pos) + ")",
                      {{"key", key}, {"text", text}, {"position", err.pos}, {"message", err.message}}};
    }
    glm::vec2 r;
    if (e.isPlainRand(r) && (r.x < lo - 1e-6 || r.y > hi + 1e-6)) fail("OUT_OF_RANGE", key + " range is " + fmtRange(lo, hi));
    return e;
}

void modifierValues(const nlohmann::json& v, fbh::GroomModifier& m) {
    if (v.is_null()) return;
    if (!v.is_object()) fail("INVALID_ARGUMENTS", "values must be an object");
    struct R { const char* k; double lo, hi; };
    static const R kR[] = {{"clump", 0, 1}, {"density", 0.05, 100}, {"variance", 0, 1}, {"magnitude_cm", 0, 10}, {"magnitude", 0, 10},
                           {"frequency", 0, 50}, {"correlation", 0, 1}, {"preserve_length", 0, 1}, {"amount", 0, 0.95}, {"random", 0, 1},
                           {"radius_mm", 0, 30}, {"count", 0, 40}, {"period_cm", 0, 30}, {"magnitude_mm", 0, 20}, {"fraction", 0, 1},
                           {"flyaways", 0, 1}, {"coherence", 0, 1}, {"group_mm", 1, 40}, {"seed", 0, 1e6}};
    for (const auto& [k, x] : v.items()) {
        if (k == "enabled" || k == "use_guides") { if (!x.is_boolean()) fail("INVALID_ARGUMENTS", k + " must be true or false"); continue; }
        if (k == "clump_scale" || k == "magnitude_scale" || k == "curl_scale" || k == "frizz_scale") {
            fbh::Ramp r;
            if (!fbh::rampFromJson(x, r)) fail("INVALID_ARGUMENTS", k + " must be [[pos, value], ...] with pos in 0..1");
            continue;
        }
        const R* r = nullptr;
        for (const auto& e : kR) if (k == e.k) r = &e;
        if (!r) fail("UNKNOWN_FIELD", "'" + k + "' is not a " + std::string(fbh::modTypeName(m.type)) + " modifier parameter");
        if (x.is_string()) {   // XGen-style per-strand expression (docs/architecture/groom_expression_language.md)
            static const char* kExpr[] = {"clump", "magnitude_cm", "magnitude", "amount", "radius_mm", "period_cm", "magnitude_mm"};
            if (std::find_if(std::begin(kExpr), std::end(kExpr), [&](const char* e) { return k == e; }) == std::end(kExpr))
                fail("INVALID_ARGUMENTS", k + " must be a number (expressions work for clump, magnitude_cm, amount, radius_mm, period_cm, magnitude_mm)");
            checkExpression(k, x.get<std::string>(), r->lo, r->hi);
            continue;
        }
        if (!x.is_number()) fail("INVALID_ARGUMENTS", k + " must be a number or an expression string");
        if (x.get<double>() < r->lo - 1e-9 || x.get<double>() > r->hi + 1e-9) fail("OUT_OF_RANGE", k + " range is " + fmtRange(r->lo, r->hi));
    }
    std::vector<std::string> unknown;
    fbh::modifierFromJson(v, m, &unknown);
}

std::string safeName(const std::string& n) {
    if (n.empty() || n.size() > 64) fail("INVALID_ARGUMENTS", "name must be 1-64 characters");
    for (char ch : n)
        if (!(std::isalnum(static_cast<unsigned char>(ch)) || ch == '_' || ch == '-')) fail("INVALID_ARGUMENTS", "name may contain only letters, digits, _ and -");
    return n;
}

// Enough Modifier CVs for the description's curl: about 7 points a turn over the longest guide (fewer draws each
// turn as an angular zig-zag, and neighbouring zig-zags cross into a net)
void fitCurlCvCount(fbh::GroomDescription& d) {
    for (const auto& m : d.modifiers) {
        if (!m.enabled || m.type != fbh::ModType::Curl || m.curlPeriodCm <= 0.0f) continue;
        float L = 0.0f;
        for (const auto& g : d.guides) L = std::max(L, fbh::polyLength(g.cv));
        const float turns = L * d.lengthScale / (m.curlPeriodCm * 0.01f);
        d.cvCount = std::clamp(int(std::ceil(turns * 7.0f)) + 8, std::max(24, d.cvCount), 96);
    }
}

// A procedural hairstyle's look as a head-hair description: the guides carry the shape (lengths, flow, part,
// layering); texture, clumps, frizz, flyaways, volume and pigment become the description's modifiers and fields.
fbh::GroomDescription descFromStyle(const fbh::StyleSpec& sp) {
    auto d = fbh::makeDescription(fbh::DescKind::Scalp, "HeadHair_desc", "Hair_coll");
    d.modifiers.clear();
    d.density = 140.0f * glm::clamp(sp.density, 0.4f, 1.6f);
    d.eumelanin = sp.eumelanin;
    d.pheomelanin = sp.pheomelanin;
    d.pigmentVariation = sp.pigmentVariation;
    d.highlightFraction = sp.highlightFraction;
    d.highlightEumelanin = sp.highlightEumelanin;
    d.highlightPheomelanin = sp.highlightPheomelanin;
    d.volumeMm = 1.5f + 2.0f * glm::clamp(sp.bulk, 0.0f, 1.0f);
    d.hairlineSoftness = 0.6f;
    d.stiffness = glm::clamp(0.35f + sp.stiffnessCm / 40.0f, 0.3f, 0.9f);
    // the render wisp width the procedural pipeline uses on this renderer (Multi-Fiber Sheaf: one ribbon resolves
    // several fibres); thinner manual strands read as see-through next to the procedural style
    d.widthMm = fbh::GroomSettings{}.fiberWidthMm;
    auto c = fbh::makeModifier(fbh::ModType::Clump, "Clumping1");
    c.clump = glm::clamp(0.3f + 0.65f * sp.clumping, 0.0f, 1.0f);
    c.clumpDensity = glm::clamp(100.0f / std::max(9.0f, sp.clumpSizeMm * sp.clumpSizeMm), 0.2f, 8.0f);   // centres per cm²
    c.clumpScale = fbh::Ramp{{0.0f, 1.0f}, {0.10f, 1.0f}, {0.40f, 0.55f}, {1.0f, 0.25f}};
    d.modifiers.push_back(c);
    const float curl = sp.curlPattern;
    if (curl > 1.25f) {
        auto cu = fbh::makeModifier(fbh::ModType::Curl, "Curl1");
        // wavy (2): wide slow waves; curly (3): ~7 mm ringlets, ~3.5 cm a turn; coily (4): tight ~3.5 mm coils
        const float t = glm::clamp(curl - 1.0f, 0.0f, 3.0f);
        cu.curlRadiusMm = (t < 1.0f ? glm::mix(3.0f, 9.0f, t) : t < 2.0f ? glm::mix(9.0f, 7.0f, t - 1.0f) : glm::mix(7.0f, 3.5f, t - 2.0f)) * sp.curlRadiusScale;
        cu.curlPeriodCm = t < 1.0f ? glm::mix(9.0f, 6.0f, t) : t < 2.0f ? glm::mix(6.0f, 3.5f, t - 1.0f) : glm::mix(3.5f, 1.6f, t - 2.0f);
        const float on = glm::clamp(sp.curlOnset, 0.0f, 0.8f);
        cu.curlScale = fbh::Ramp{{0.0f, 0.0f}, {on + 0.12f, 1.0f}, {1.0f, 1.0f}};
        // strands coil together in ringlets about a clump wide; looser for irregular curls
        cu.curlCoherence = glm::clamp(0.9f - 0.4f * sp.curlIrregularity, 0.4f, 0.95f);
        cu.curlGroupMm = glm::clamp(sp.clumpSizeMm * 1.1f, 5.0f, 16.0f);
        d.modifiers.push_back(cu);
        d.cvCount = curl > 2.6f ? 72 : 48;
    } else {
        const float maxLenCm = std::max({sp.lengthTopCm, sp.lengthSideCm, sp.lengthBackCm});
        d.cvCount = std::clamp(int(std::ceil(maxLenCm / 1.5f)), 24, 48);
    }
    auto n = fbh::makeModifier(fbh::ModType::Noise, "Noise1");
    n.magnitude = 0.12f + 0.35f * sp.curlIrregularity * (curl > 1.25f ? 1.0f : 0.4f);
    n.frequency = 3.0f;
    n.correlation = 0.35f;
    d.modifiers.push_back(n);
    if (sp.frizz > 0.02f || sp.flyaways > 0.02f) {
        auto f = fbh::makeModifier(fbh::ModType::Frizz, "Frizz1");
        f.frizzMm = 0.8f + 6.0f * sp.frizz;
        f.frizzFraction = glm::clamp(0.1f + 0.8f * sp.frizz, 0.0f, 1.0f);
        f.flyawayFraction = glm::clamp(0.08f * sp.flyaways, 0.0f, 0.2f);
        d.modifiers.push_back(f);
    }
    if (sp.lengthJitter > 0.01f) {
        auto cut = fbh::makeModifier(fbh::ModType::Cut, "Cut1");
        cut.cutAmount = glm::clamp(0.5f * sp.lengthJitter, 0.0f, 0.4f);
        cut.cutRandom = 1.0f;
        d.modifiers.push_back(cut);
    }
    return d;
}

}  // namespace

const std::vector<std::string>& groomOpNames() {
    static const std::vector<std::string> k = {
        "groom.state", "groom.begin", "groom.exit", "groom.generate", "groom.preview", "groom.save", "groom.load",
        "groom.description.add", "groom.description.select", "groom.description.remove", "groom.description.set", "groom.width_ramp",
        "groom.guide.add", "groom.guide.add_row", "groom.guide.auto", "groom.guide.list", "groom.guide.delete", "groom.guide.move_cv",
        "groom.guide.set_length", "groom.guide.normalize", "groom.guide.rebuild", "groom.guide.mirror", "groom.guide.sculpt", "groom.guide.pin",
        "groom.modifier.add", "groom.modifier.set", "groom.modifier.remove", "groom.modifier.move",
        "groom.mask.paint", "groom.mask.fill", "groom.mask.clear", "groom.region.paint", "groom.region.split", "groom.region.clear",
        "groom.tint.paint", "groom.tint.clear", "groom.presets", "groom.render", "groom.settings", "groom.expression.check", "groom.inspect"};
    return k;
}

// Hairline audit of the built groom: where the roots sit relative to the head's natural hairline (signed distance at the
// nearest surface vertex, > 0 inside), and which strands lay points on skin well below it (forehead / temples / face):
// strays that read as dark lines across the face. Read only.
static nlohmann::json groomInspect(FBHairStudio& s, float belowMm, float skinMm, int samples) {
    const fbh::GroomSurface* S = s.groomSurface();
    const auto& g = s.groom();
    if (!S || S->V.empty() || S->hairSd.size() != S->V.size()) fail("UNAVAILABLE", "no head surface with a natural hairline");
    const size_t nS = g.strandFirst.size();
    // 1 cm vertex hash grid for nearest-vertex lookups
    const float cs = 0.01f;
    auto cell = [&](const glm::vec3& p) { return glm::ivec3(glm::floor(p / cs)); };
    auto key = [](const glm::ivec3& c) { return (int64_t(c.x) * 73856093) ^ (int64_t(c.y) * 19349663) ^ (int64_t(c.z) * 83492791); };
    std::unordered_map<int64_t, std::vector<int>> grid;
    for (size_t i = 0; i < S->V.size(); ++i) grid[key(cell(S->V[i]))].push_back(int(i));
    auto nearest = [&](const glm::vec3& p, float maxM) -> int {
        const glm::ivec3 c = cell(p);
        const int r = std::max(1, int(std::ceil(maxM / cs)));
        int bi = -1;
        float bd = maxM * maxM;
        for (int dz = -r; dz <= r; ++dz)
            for (int dy = -r; dy <= r; ++dy)
                for (int dx = -r; dx <= r; ++dx) {
                    auto it = grid.find(key(c + glm::ivec3(dx, dy, dz)));
                    if (it == grid.end()) continue;
                    for (int v : it->second) {
                        const glm::vec3 d = S->V[size_t(v)] - p;
                        const float dd = glm::dot(d, d);
                        if (dd < bd) { bd = dd; bi = v; }
                    }
                }
        return bi;
    };
    const float edges[] = {0.0f, -3.0f, -6.0f, -10.0f, -20.0f};
    int rootBins[6] = {0, 0, 0, 0, 0, 0}, rootsUnknown = 0;
    int faceStrands = 0, faceVellus = 0;
    long long facePoints = 0, faceInside = 0;
    int longSeg = 0;
    std::vector<std::pair<float, int>> worst;
    float maxSegAll = 0.0f;
    nlohmann::json sample = nlohmann::json::array();
    const float skinM = skinMm * 1e-3f, belowM = belowMm * 1e-3f;
    for (size_t i = 0; i < nS; ++i) {
        const uint32_t f = g.strandFirst[i], n = g.strandCount[i];
        if (n == 0 || f + n > g.pos.size()) continue;
        const glm::vec3 root = g.pos[f];
        {
            float mx = 0.0f;
            for (uint32_t k = 1; k < n; ++k) mx = std::max(mx, glm::length(g.pos[f + k] - g.pos[f + k - 1]));
            if (mx > 0.015f) ++longSeg;
            maxSegAll = std::max(maxSegAll, mx);
            worst.push_back({mx, int(i)});
            std::sort(worst.begin(), worst.end(), [](const auto& x, const auto& y) { return x.first > y.first; });
            if (worst.size() > 8) worst.pop_back();
        }
        const int rv = nearest(root, 0.03f);
        float rootSdMm = 0.0f;
        if (rv < 0) ++rootsUnknown;
        else {
            rootSdMm = S->hairSd[size_t(rv)] * 1e3f;
            int b = 0;
            while (b < 5 && rootSdMm < edges[b]) ++b;
            ++rootBins[b];
        }
        int pts = 0, inside = 0;
        uint32_t firstK = 0;
        float firstSd = 0.0f, firstSdf = 0.0f;
        for (uint32_t k = 1; k < n; ++k) {
            const glm::vec3 p = g.pos[f + k];
            if (p.z < S->C.z + 0.02f) continue;                 // the face side only
            const int v = nearest(p, skinM);
            if (v < 0 || !(S->hairSd[size_t(v)] < -belowM)) continue;
            glm::vec3 gr;
            const float sd = S->sdf ? S->sdf(p, gr) : 1.0f;
            if (sd < 0.0f) ++inside;
            if (!pts) { firstK = k; firstSd = S->hairSd[size_t(v)] * 1e3f; firstSdf = sd * 1e3f; }
            ++pts;
        }
        if (!pts) continue;
        ++faceStrands;
        facePoints += pts;
        faceInside += inside;
        const bool vel = i < g.strandVellus.size() && g.strandVellus[i];
        if (vel) ++faceVellus;
        if (int(sample.size()) < samples) {
            float len = 0.0f;
            for (uint32_t k = 1; k < n; ++k) len += glm::length(g.pos[f + k] - g.pos[f + k - 1]);
            const glm::vec3 rr = root - S->C;
            sample.push_back({{"strand", i}, {"guide", i < g.strandGuide.size() ? g.strandGuide[i] : -1},
                              {"root_hairline_mm", rootSdMm}, {"root_rel_head_m", {rr.x, rr.y, rr.z}},
                              {"points", n}, {"face_points", pts}, {"first_face_u", g.u.size() > f + firstK ? g.u[f + firstK] : -1.0f},
                              {"first_face_hairline_mm", firstSd}, {"first_face_skin_mm", firstSdf},
                              {"first_face_rel_head_m", {g.pos[f + firstK].x - S->C.x, g.pos[f + firstK].y - S->C.y, g.pos[f + firstK].z - S->C.z}},
                              {"face_points_inside_head", inside}, {"length_cm", len * 100.0f}, {"vellus", vel},
                              {"width_mm", i < g.strandWidth.size() ? g.strandWidth[i] * 1e3f : 0.0f}});
        }
    }
    nlohmann::json wj = nlohmann::json::array();
    for (const auto& w : worst) wj.push_back({{"strand", w.second}, {"segment_mm", w.first * 1e3f}});
    return {{"strands", nS}, {"strands_with_segment_over_15mm", longSeg}, {"longest_segment_mm", maxSegAll * 1e3f},
            {"longest_segments", wj},
            {"roots_hairline_mm", {{"inside", rootBins[0]}, {"0..-3", rootBins[1]}, {"-3..-6", rootBins[2]}, {"-6..-10", rootBins[3]},
                                   {"-10..-20", rootBins[4]}, {"below_-20", rootBins[5]}, {"no_surface_within_3cm", rootsUnknown}}},
            {"face_strays", {{"strands", faceStrands}, {"points", facePoints}, {"points_inside_head", faceInside}, {"vellus", faceVellus},
                             {"rule", "a point on the face side within skin_mm of a skin vertex that lies more than below_hairline_mm "
                                      "below the natural hairline"}}},
            {"below_hairline_mm", belowMm}, {"skin_mm", skinMm}, {"sample", sample}};
}

nlohmann::json groomState(FBHairStudio& s, bool verbose) {
    const auto& doc = s.manualDoc;
    nlohmann::json ds = nlohmann::json::array();
    const fbh::GroomSurface* S = s.manualMode() || verbose ? s.groomSurface() : nullptr;
    for (size_t i = 0; i < doc.descs.size(); ++i) {
        const auto& d = doc.descs[i];
        nlohmann::json mods = nlohmann::json::array();
        for (const auto& m : d.modifiers) mods.push_back(fbh::modifierToJson(m));
        double maskMean = 1.0;
        if (!d.mask.empty()) {
            double acc = 0.0;
            for (float m : d.mask) acc += m;
            maskMean = acc / double(d.mask.size());
        }
        std::vector<int> regions;
        for (uint8_t r : d.region) if (std::find(regions.begin(), regions.end(), int(r)) == regions.end()) regions.push_back(int(r));
        std::sort(regions.begin(), regions.end());
        nlohmann::json dj = {{"name", d.name}, {"collection", d.collection}, {"kind", fbh::descKindName(d.kind)}, {"visible", d.visible},
                             {"active", int(i) == doc.active}, {"area", fbh::genAreaName(d.area)}, {"density", d.density},
                             {"near_radius_mm", d.nearRadiusMm}, {"seed", d.seed}, {"max_strands", d.maxStrands}, {"cv_count", d.cvCount},
                             {"length_scale", d.lengthScale}, {"width_mm", d.widthMm}, {"width_ramp", fbh::rampToJson(d.widthRamp)},
                             {"volume_mm", d.volumeMm}, {"hairline_softness", d.hairlineSoftness},
                             {"stiffness", d.stiffness}, {"simulate", d.simulate}, {"eumelanin", d.eumelanin}, {"pheomelanin", d.pheomelanin},
                             {"pigment_variation", d.pigmentVariation}, {"highlight_fraction", d.highlightFraction},
                             {"guides", d.guides.size()}, {"modifiers", mods}, {"mask_mean", maskMean}, {"mask_painted", !d.mask.empty()},
                             {"regions", regions}};
        for (const auto& [k, e] : d.expr.r) dj[k] = e.text();   // shown as the expression, like XGen
        for (const auto& st : s.manualStats())
            if (st.name == d.name)
                // requested: density x area; strands: generated (capped by max_strands); kept: after the point budget.
                // How many the viewport draws is in studio.get_performance hair.drawn_strands.
                dj["built"] = {{"requested", st.requested}, {"strands", st.strands}, {"kept", st.kept}, {"points", st.points},
                               {"drivers", st.drivers}, {"area_cm2", st.areaCm2},
                               {"capped_by_max_strands", std::max(0, st.requested - st.strands)},
                               {"dropped_by_point_budget", std::max(0, st.strands - st.kept)}};
        if (verbose && S) {
            nlohmann::json gl = nlohmann::json::array();
            for (size_t g = 0; g < d.guides.size(); ++g) gl.push_back(guideJson(*S, d.guides[g], int(g)));
            dj["guide_list"] = gl;
        }
        ds.push_back(dj);
    }
    const auto& g = s.groom();
    nlohmann::json j = {{"manual", s.manualMode()}, {"name", doc.name}, {"descriptions", ds}, {"busy", s.busy()},
                        {"preview_valid", s.manualPreviewValid()}, {"builds", s.manualBuildCount()}, {"warnings", s.manualWarnings()},
                        {"coordinates", "az_deg 0 = face (+z), 90 = subject's left (+x), 180 = back; el_deg up from the head centre; metres"}};
    if (s.manualMode() && g.manual)
        j["build"] = {{"strands", g.stats.strands}, {"drivers", g.stats.guides}, {"points", g.stats.points}, {"ms", g.stats.ms},
                      {"penetrating_points", g.stats.penetratingPoints}, {"min_root_clearance_mm", g.stats.minRootClearanceMm},
                      {"scalp_verts", g.scalpPos.size()}, {"budget_dropped", g.stats.clampedByBudget},
                      {"vellus", std::count(g.strandVellus.begin(), g.strandVellus.end(), uint8_t(1))}};
    return j;
}

GroomOpResult groomApply(GroomOpContext& c, const std::string& op, const nlohmann::json& argsIn) {
    GroomOpResult R;
    const nlohmann::json args = argsIn.is_object() ? argsIn : nlohmann::json::object();
    Args a{args};
    try {
        if (!c.studio) fail("UNAVAILABLE", "hair studio not active");
        FBHairStudio& s = *c.studio;
        auto& doc = s.manualDoc;
        auto& data = R.data;
        bool regen = false, guidesEdited = false;
        auto requireManual = [&]() { if (!s.manualMode()) fail("NOT_IN_GROOM_MODE", "start a manual groom first with groom.begin"); };

        if (op == "groom.state") {
            data = groomState(s, a.boolean("verbose", false));
            return R;
        } else if (op == "groom.begin") {
            const std::string from = a.str("from", "empty");
            const fbh::GroomSurface& S = surfaceOf(s);
            const bool reset = a.boolean("reset", !s.manualMode());
            if (a.has("style")) {   // a built-in hairstyle, generated now, as the starting point
                if (from != "style") fail("INVALID_ARGUMENTS", "style is only used with from=style");
                if (s.manualMode()) s.exitManualMode();
                if (!s.applyPreset(a.str("style"))) fail("UNKNOWN_STYLE", "no hairstyle '" + a.str("style") + "' (groom.presets lists them)");
                if (!s.regenerateBlocking()) fail("GENERATION_FAILED", "the style could not be generated");
            }
            if (from == "style") {
                if (s.groom().manual || s.groom().guideGroup.empty()) fail("UNAVAILABLE", "from=style needs a procedural style on the head (pick one with hair.style first)");
                const float spacing = float(a.num("spacing_cm", 2.2, 0.8, 8.0)) * 0.01f;
                fbh::ManualGroomDoc d;
                d.name = a.str("name", "groom_" + s.spec.name);
                auto desc = descFromStyle(s.spec);
                d.tipLighten = s.spec.tipLighten;
                desc.guides = fbh::guidesFromGroom(s.groom(), S, spacing, 16);
                desc.hairlineOffsetMm = s.spec.hairlineOffsetMm;
                desc.napeOffsetMm = s.spec.napeOffsetMm;
                if (s.spec.flow == fbh::FlowMode::Fall &&
                    (s.spec.part == fbh::PartType::Center || s.spec.part == fbh::PartType::Side)) {
                    const float offM = (s.spec.part == fbh::PartType::Side)
                                     ? s.spec.partOffset * float(s.head().anat.rx) * 0.75f
                                     : 0.0f;
                    fbh::regionSplitX(S, desc, offM);
                }
                fitCurlCvCount(desc);
                d.descs.push_back(desc);
                doc = d;
            } else if (from == "empty") {
                if (reset) doc = fbh::ManualGroomDoc{};
                if (a.has("name")) doc.name = safeName(a.str("name"));
            } else fail("INVALID_ARGUMENTS", "from must be 'empty' or 'style'");
            s.enterManualMode();
            data["guides"] = doc.activeDesc() ? doc.activeDesc()->guides.size() : 0;
            regen = true;
        } else if (op == "groom.presets") {
            nlohmann::json names = nlohmann::json::array();
            for (const auto& sp : fbh::builtinPresets()) names.push_back(sp.name);
            data["styles"] = names;
            return R;
        } else if (op == "groom.render") {
            // strand shading of the hair renderer (applies to every groom, manual or procedural); no regenerate
            auto& hr = s.renderer();
            struct F { const char* k; float* v; double lo, hi; };
            const F fs[] = {{"specular", &hr.specularScale, 0.0, 3.0}, {"roughness", &hr.roughness, 0.1, 0.9},
                            {"cuticle_tilt_deg", &hr.cuticleTiltDeg, 0.0, 10.0}, {"self_shadow", &hr.shadowStrength, 0.0, 2.0},
                            {"width_scale", &hr.widthScale, 0.3, 3.0}, {"sky_sheen", &hr.envSpecular, 0.0, 1.5},
                            {"lock_opacity", &hr.lockOpacity, 0.0, 1.0}};
            struct B { const char* k; bool* v; };
            // volume_layer: the hair-mass volume of the groom on screen (manual grooms keep their own switch)
            const B bs[] = {{"scalp_layer", &hr.drawScalpBase}, {"volume_layer", s.manualMode() ? &hr.manualHairVolume : &hr.drawHairVolume},
                            {"lock_ribbons", &hr.drawLocks}};
            const nlohmann::json v = args.contains("values") ? args["values"] : nlohmann::json::object();
            if (!v.is_object()) fail("INVALID_ARGUMENTS", "values must be an object");
            for (const auto& [k, x] : v.items()) {
                bool done = false;
                for (const auto& f : fs)
                    if (k == f.k) {
                        if (!x.is_number()) fail("INVALID_ARGUMENTS", k + " must be a number");
                        const double val = x.get<double>();
                        if (val < f.lo - 1e-9 || val > f.hi + 1e-9) fail("OUT_OF_RANGE", k + " range is " + fmtRange(f.lo, f.hi));
                        *f.v = float(val);
                        done = true;
                    }
                for (const auto& b : bs)
                    if (k == b.k) {
                        if (!x.is_boolean()) fail("INVALID_ARGUMENTS", k + " must be true or false");
                        *b.v = x.get<bool>();
                        done = true;
                    }
                if (!done) fail("UNKNOWN_FIELD", "'" + k + "' is not a hair render setting (groom.render without values lists them)");
            }
            nlohmann::json cur = nlohmann::json::object();
            for (const auto& f : fs) cur[f.k] = *f.v;
            for (const auto& b : bs) cur[b.k] = *b.v;
            data["render"] = cur;
            return R;
        } else if (op == "groom.settings") {
            // document-wide: render point budget (strand count vs frame time), tip lightening
            requireManual();
            const nlohmann::json v = args.contains("values") ? args["values"] : nlohmann::json::object();
            if (!v.is_object()) fail("INVALID_ARGUMENTS", "values must be an object");
            Args va{v};
            for (const auto& [k, x] : v.items()) {
                (void)x;
                if (k == "point_budget") doc.pointBudget = va.integer("point_budget", doc.pointBudget, 100000, 8000000);
                else if (k == "tip_lighten") doc.tipLighten = float(va.num("tip_lighten", doc.tipLighten, 0.0, 1.0));
                else fail("UNKNOWN_FIELD", "'" + k + "' is not a groom setting (point_budget, tip_lighten)");
            }
            data["settings"] = {{"point_budget", doc.pointBudget}, {"tip_lighten", doc.tipLighten}};
            regen = !v.empty();
        } else if (op == "groom.expression.check") {
            // compile an expression for an attribute and preview its values over a grid of strand contexts (root_u,
            // root_v, normalized_length, strand ids; value = the given plain value) without touching the document
            const std::string key = a.str("key", "");
            const std::string text = a.str("text", "");
            glm::vec2 lim;
            if (!fbh::exprAttrRange(key, lim))
                fail("INVALID_ARGUMENTS", "key must be one of length_scale, width_mm, clump, magnitude_cm, amount, radius_mm, period_cm, magnitude_mm");
            if (text.empty()) fail("INVALID_ARGUMENTS", "text (the expression) is required");
            const fbh::Expr e = checkExpression(key, text, lim.x, lim.y);
            const float plain = float(a.num("value", 0.5 * (lim.x + lim.y), lim.x, lim.y));
            const uint32_t seed = uint32_t(a.integer("seed", 1, 0, 1000000));
            const uint32_t kh = fbh::Expr::keyHash(key.c_str());
            int n = 0, nonFinite = 0, clamped = 0;
            double sum = 0.0;
            float lo = 1e30f, hi = -1e30f;
            for (int iu = 0; iu < 16; ++iu)
                for (int iv = 0; iv < 8; ++iv)
                    for (int il = 0; il < 4; ++il) {
                        fbh::ExprContext ec;
                        ec.strandId = float(n);
                        ec.guideId = float(n % 24);
                        ec.rootU = (float(iu) + 0.5f) / 16.0f;
                        ec.rootV = (float(iv) + 0.5f) / 8.0f;
                        ec.normalizedLength = (float(il) + 0.5f) / 4.0f;
                        ec.length = ec.normalizedLength * 40.0f;
                        ec.seed = float(seed);
                        ec.value = plain;
                        ++n;
                        float v = 0.0f;
                        if (!e.eval(ec, kh, v)) { ++nonFinite; continue; }
                        if (v < lim.x || v > lim.y) ++clamped;
                        v = glm::clamp(v, lim.x, lim.y);
                        lo = std::min(lo, v); hi = std::max(hi, v); sum += v;
                    }
            const int ok = n - nonFinite;
            data["expression"] = {{"key", key}, {"text", e.text()}, {"valid", true}, {"varies", e.varies()}, {"operations", e.size()},
                                  {"range", {lim.x, lim.y}}, {"samples", n}, {"non_finite", nonFinite}, {"clamped", clamped},
                                  {"min", ok ? lo : 0.0f}, {"max", ok ? hi : 0.0f}, {"mean", ok ? sum / ok : 0.0}};
            return R;
        } else if (op == "groom.inspect") {
            data["inspect"] = groomInspect(s, float(a.num("below_hairline_mm", 15.0, 0.0, 200.0)),
                                           float(a.num("skin_mm", 6.0, 0.5, 50.0)), a.integer("samples", 12, 0, 1000));
            if (args.contains("dump") && args["dump"].is_array()) {   // the points of listed strands (head-relative, m)
                const auto& g = s.groom();
                const fbh::GroomSurface* S = s.groomSurface();
                const glm::vec3 C = S ? S->C : glm::vec3(0.0f);
                nlohmann::json dj = nlohmann::json::object();
                for (const auto& v : args["dump"]) {
                    if (!v.is_number_integer() || dj.size() >= 32) continue;
                    const long long i = v.get<long long>();
                    if (i < 0 || size_t(i) >= g.strandFirst.size()) continue;
                    nlohmann::json pts = nlohmann::json::array();
                    for (uint32_t k = 0; k < g.strandCount[size_t(i)]; ++k) {
                        const glm::vec3 q = g.pos[g.strandFirst[size_t(i)] + k] - C;
                        pts.push_back({q.x, q.y, q.z});
                    }
                    dj[std::to_string(i)] = pts;
                }
                data["inspect"]["dump"] = dj;
            }
            if (args.contains("sdf_probe") && args["sdf_probe"].is_array()) {   // SDF at head-relative points (m)
                const fbh::GroomSurface* S = s.groomSurface();
                nlohmann::json pj = nlohmann::json::array();
                for (const auto& v : args["sdf_probe"]) {
                    if (!S || !S->sdf || !v.is_array() || v.size() != 3 || pj.size() >= 256) continue;
                    const glm::vec3 q = S->C + glm::vec3(v[0].get<float>(), v[1].get<float>(), v[2].get<float>());
                    glm::vec3 gr;
                    const float sd = S->sdf(q, gr);
                    pj.push_back({{"p", v}, {"sd_mm", sd * 1e3f}, {"grad", {gr.x, gr.y, gr.z}}});
                }
                data["inspect"]["sdf_probe"] = pj;
            }
            {   // guides whose control points run inside the head (their strands follow them through it)
                const fbh::GroomSurface* S = s.groomSurface();
                nlohmann::json bad = nlohmann::json::array();
                int total = 0;
                for (const auto& d : s.manualDoc.descs)
                    for (size_t gi = 0; gi < d.guides.size(); ++gi) {
                        const auto& cv = d.guides[gi].cv;
                        ++total;
                        if (!S || !S->sdf || cv.size() < 2) continue;
                        float minSd = 1e9f, maxSeg = 0.0f;
                        int inside = 0;
                        for (size_t k = 1; k < cv.size(); ++k) {
                            glm::vec3 gr;
                            const float sd = S->sdfExact ? S->sdfExact(cv[k], gr) : S->sdf(cv[k], gr);
                            minSd = std::min(minSd, sd);
                            if (sd < -0.001f) ++inside;
                            maxSeg = std::max(maxSeg, glm::length(cv[k] - cv[k - 1]));
                        }
                        if (inside > 0 && bad.size() < 64)
                            bad.push_back({{"description", d.name}, {"guide", gi}, {"cvs_inside", inside}, {"cvs", cv.size()},
                                           {"deepest_mm", minSd * 1e3f}, {"longest_segment_mm", maxSeg * 1e3f},
                                           {"root_rel_head_m", {cv[0].x - S->C.x, cv[0].y - S->C.y, cv[0].z - S->C.z}}});
                    }
                data["inspect"]["guides"] = {{"total", total}, {"penetrating", bad}};
            }
            return R;
        } else if (op == "groom.exit") {
            s.exitManualMode();
            data["manual"] = false;
            data["regenerating"] = true;
            return R;
        } else if (op == "groom.generate") {
            requireManual();
            regen = true;
        } else if (op == "groom.preview") {
            requireManual();
            data["previewed"] = s.previewManualGuides();
            data["preview_valid"] = s.manualPreviewValid();
            return R;
        } else if (op == "groom.save" || op == "groom.load") {
            const std::string name = safeName(a.str("name"));
            if (c.groomDir.empty()) fail("UNAVAILABLE", "no groom directory configured");
            const std::string path = (fs::path(c.groomDir) / (name + ".json")).string();
            std::string err;
            if (op == "groom.save") {
                requireManual();
                if (!s.saveManualDoc(path, err)) fail("IO_ERROR", err);
                data["saved"] = name;
                data["path"] = path;
                return R;
            }
            if (!fs::exists(path)) fail("NOT_FOUND", "no saved groom '" + name + "'");
            if (!s.loadManualDoc(path, err)) fail("IO_ERROR", err);
            data["loaded"] = name;
            regen = true;
        } else if (op == "groom.description.add") {
            requireManual();
            fbh::DescKind k;
            if (!fbh::descKindFromName(a.str("kind", "scalp"), k)) fail("INVALID_ARGUMENTS", "kind is scalp, brows, lashes or custom");
            const std::string defName = std::string(k == fbh::DescKind::Brows ? "Brows" : k == fbh::DescKind::Lashes ? "Lashes" : k == fbh::DescKind::Custom ? "Custom" : "HeadHair") + "_desc";
            std::string name = a.has("name") ? safeName(a.str("name")) : defName;
            if (doc.find(name) >= 0) {
                if (a.has("name")) fail("NAME_EXISTS", "a description named '" + name + "' exists");
                for (int i = 2; doc.find(name) >= 0; ++i) name = defName + std::to_string(i);
            }
            const std::string coll = a.str("collection", k == fbh::DescKind::Scalp || k == fbh::DescKind::Custom ? "Hair_coll" : "Face_coll");
            doc.descs.push_back(fbh::makeDescription(k, name, coll));
            doc.active = int(doc.descs.size()) - 1;
            data["description"] = name;
            data["kind"] = fbh::descKindName(k);
        } else if (op == "groom.description.select") {
            requireManual();
            const int i = doc.find(a.str("name"));
            if (i < 0) fail("UNKNOWN_DESCRIPTION", "no description '" + a.str("name") + "'");
            doc.active = i;
            data["description"] = doc.descs[size_t(i)].name;
            return R;
        } else if (op == "groom.description.remove") {
            requireManual();
            const int i = doc.find(a.str("name"));
            if (i < 0) fail("UNKNOWN_DESCRIPTION", "no description '" + a.str("name") + "'");
            doc.descs.erase(doc.descs.begin() + i);
            doc.active = std::clamp(doc.active >= i ? doc.active - 1 : doc.active, 0, std::max(0, int(doc.descs.size()) - 1));
            data["removed"] = a.str("name");
            regen = true;
        } else if (op == "groom.description.set") {
            requireManual();
            auto& d = targetDesc(s, a);
            const nlohmann::json v = args.contains("values") ? args["values"] : nlohmann::json::object();
            if (!v.is_object() || v.empty()) fail("INVALID_ARGUMENTS", "groom.description.set needs values {field: value}");
            Args va{v};
            nlohmann::json applied = nlohmann::json::object();
            for (const auto& [k, x] : v.items()) {
                (void)x;
                // XGen-style per-strand expression on a primitive attribute
                if ((k == "width_mm" || k == "length_scale") && x.is_string()) {
                    glm::vec2 lim;
                    fbh::exprAttrRange(k, lim);
                    fbh::Expr e = checkExpression(k, x.get<std::string>(), lim.x, lim.y);
                    glm::vec2 r;
                    if (e.isPlainRand(r)) (k == "width_mm" ? d.widthMm : d.lengthScale) = 0.5f * (r.x + r.y);
                    applied[k] = e.text();
                    d.expr.r[k] = std::move(e);
                    continue;
                }
                if (k == "width_mm" || k == "length_scale") d.expr.r.erase(k);
                if (k == "count") {
                    // total strand count (XGen "density 150000 for a full head"): density over the description's eligible
                    // area, computed now from the surface, guides and mask (no prior generate needed). The count is
                    // never changed silently: max_strands is raised to it, and a point budget that would drop strands
                    // or a density clamp is reported in "count_diagnostics".
                    const int n = va.integer("count", 1000, 1, 200000);
                    const fbh::GroomSurface* S = s.groomSurface();
                    if (!S || !S->valid()) fail("UNAVAILABLE", "no groom surface (head not loaded)");
                    const auto t0 = std::chrono::steady_clock::now();
                    const float areaCm2 = fbh::eligibleAreaCm2(*S, d);
                    const double areaMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
                    if (areaCm2 <= 0.0f)
                        fail("NO_ELIGIBLE_AREA", d.name + " has no eligible area (density mask empty, or no guides for near/along-guides generation)");
                    const float want = float(n) / areaCm2;
                    d.density = glm::clamp(want, 0.1f, 3000.0f);
                    d.maxStrands = std::max(d.maxStrands, n);
                    const int expected = d.area == fbh::GenArea::AlongGuides ? std::max(1, int(std::lround(d.density * areaCm2)))
                                                                               : int(std::lround(double(d.density) * double(areaCm2)));
                    // points: about cv_count per strand (curl / frizz resample within that); the budget is document-wide
                    long long otherPts = 0;
                    for (const auto& st : s.manualStats()) if (st.name != d.name) otherPts += st.points;
                    const long long estPts = (long long)std::min(expected, d.maxStrands) * std::max(3, d.cvCount) + otherPts;
                    nlohmann::json diag = {{"requested", n}, {"area_cm2", areaCm2}, {"density", d.density}, {"expected_strands", std::min(expected, d.maxStrands)},
                                           {"max_strands", d.maxStrands}, {"estimated_points", estPts}, {"point_budget", doc.pointBudget},
                                           {"area_ms", areaMs}};
                    nlohmann::json notes = nlohmann::json::array();
                    if (want != d.density) notes.push_back("density clamped to 0.1..3000 per cm2: " + std::to_string(std::min(expected, d.maxStrands)) + " strands instead of " + std::to_string(n));
                    if (estPts > doc.pointBudget)
                        notes.push_back("the point budget (" + std::to_string(doc.pointBudget) + ") would keep roughly " +
                                        std::to_string(int(double(doc.pointBudget - std::min<long long>(otherPts, doc.pointBudget)) / std::max(3, d.cvCount))) +
                                        " of these strands: raise point_budget (groom.settings) or lower cv_count");
                    diag["notes"] = notes;
                    data["count_diagnostics"] = diag;
                    applied["density"] = d.density;
                    applied[k] = n;
                    continue;
                }
                if (k == "density") d.density = float(va.num("density", d.density, 0.1, 3000.0));
                else if (k == "near_radius_mm") d.nearRadiusMm = float(va.num("near_radius_mm", d.nearRadiusMm, 0.1, 30.0));
                else if (k == "seed") d.seed = uint32_t(va.num("seed", d.seed, 0.0, 1e6));
                else if (k == "max_strands") d.maxStrands = va.integer("max_strands", d.maxStrands, 1, 200000);
                else if (k == "cv_count") d.cvCount = va.integer("cv_count", d.cvCount, 3, 96);
                else if (k == "length_scale") d.lengthScale = float(va.num("length_scale", d.lengthScale, 0.05, 4.0));
                else if (k == "width_mm") d.widthMm = float(va.num("width_mm", d.widthMm, 0.005, 0.6));
                else if (k == "stiffness") d.stiffness = float(va.num("stiffness", d.stiffness, 0.0, 1.0));
                else if (k == "volume_mm") d.volumeMm = float(va.num("volume_mm", d.volumeMm, 0.0, 40.0));
                else if (k == "hairline_softness") d.hairlineSoftness = float(va.num("hairline_softness", d.hairlineSoftness, 0.0, 1.0));
                else if (k == "simulate") d.simulate = va.boolean("simulate", d.simulate);
                else if (k == "visible") d.visible = va.boolean("visible", d.visible);
                else if (k == "eumelanin") d.eumelanin = float(va.num("eumelanin", d.eumelanin, 0.0, 14.0));
                else if (k == "pheomelanin") d.pheomelanin = float(va.num("pheomelanin", d.pheomelanin, 0.0, 6.0));
                else if (k == "pigment_variation") d.pigmentVariation = float(va.num("pigment_variation", d.pigmentVariation, 0.0, 0.6));
                else if (k == "highlight_fraction") d.highlightFraction = float(va.num("highlight_fraction", d.highlightFraction, 0.0, 1.0));
                else if (k == "highlight_eumelanin") d.highlightEumelanin = float(va.num("highlight_eumelanin", d.highlightEumelanin, 0.0, 14.0));
                else if (k == "highlight_pheomelanin") d.highlightPheomelanin = float(va.num("highlight_pheomelanin", d.highlightPheomelanin, 0.0, 6.0));
                else if (k == "area") {
                    if (!fbh::genAreaFromName(va.str("area"), d.area)) fail("INVALID_ARGUMENTS", "area is surface, near_guides or along_guides");
                } else if (k == "collection") d.collection = safeName(va.str("collection"));
                else if (k == "name") {
                    const std::string n = safeName(va.str("name"));
                    if (n != d.name && doc.find(n) >= 0) fail("NAME_EXISTS", "a description named '" + n + "' exists");
                    d.name = n;
                } else fail("UNKNOWN_FIELD", "'" + k + "' is not a description field (groom.state shows them)");
                applied[k] = v[k];
            }
            data["applied"] = applied;
            data["description"] = d.name;
            regen = true;
        } else if (op == "groom.width_ramp") {
            requireManual();
            auto& d = targetDesc(s, a);
            fbh::Ramp r;
            if (!a.has("keys") || !fbh::rampFromJson(args["keys"], r)) fail("INVALID_ARGUMENTS", "keys must be [[pos, value], ...] with pos in 0..1");
            for (const auto& k : r.keys) if (k.value < 0.0f || k.value > 1.5f) fail("OUT_OF_RANGE", "width ramp values range is [0, 1.5]");
            d.widthRamp = r;
            data["width_ramp"] = fbh::rampToJson(r);
            regen = true;
        } else if (op == "groom.guide.add") {
            requireManual();
            auto& d = targetDesc(s, a);
            const fbh::GroomSurface& S = surfaceOf(s);
            glm::vec3 p, n;
            resolvePoint(c, args, p, n);
            const float len = float(a.num("length_cm", growDefaults(d.kind).lengthCm, 0.1, 90.0));
            d.guides.push_back(growAt(S, d, a, p, n, len));
            data["id"] = int(d.guides.size()) - 1;
            data["guide"] = guideJson(S, d.guides.back(), int(d.guides.size()) - 1);
            guidesEdited = true;
            regen = true;
        } else if (op == "groom.guide.add_row") {
            requireManual();
            auto& d = targetDesc(s, a);
            const fbh::GroomSurface& S = surfaceOf(s);
            if (!a.has("from") || !a.has("to")) fail("INVALID_ARGUMENTS", "add_row needs from and to positions");
            const int count = a.integer("count", 8, 2, 200);
            const float len0 = float(a.num("length_cm", growDefaults(d.kind).lengthCm, 0.1, 90.0));
            const float len1 = float(a.num("length_end_cm", len0, 0.1, 90.0));
            const Args fa{args["from"]}, ta{args["to"]};
            const bool sph = (fa.has("az_deg") || fa.has("el_deg")) && (ta.has("az_deg") || ta.has("el_deg"));
            glm::vec3 p0, n0, p1, n1;
            resolvePoint(c, args["from"], p0, n0, "from");
            resolvePoint(c, args["to"], p1, n1, "to");
            const int first = int(d.guides.size());
            for (int i = 0; i < count; ++i) {
                const float t = float(i) / float(count - 1);
                glm::vec3 p, n;
                if (sph) {
                    float az0 = float(fa.num("az_deg", 0, -360, 360)), az1 = float(ta.num("az_deg", 0, -360, 360));
                    const float el0 = float(fa.num("el_deg", 0, -90, 90)), el1 = float(ta.num("el_deg", 0, -90, 90));
                    if (!S.surfacePoint(az0 + (az1 - az0) * t, el0 + (el1 - el0) * t, p, n)) continue;
                } else {
                    p = S.projectToSurface(glm::mix(p0, p1, t));
                    n = S.normalAt(p);
                }
                d.guides.push_back(growAt(S, d, a, p, n, len0 + (len1 - len0) * t));
            }
            data["ids"] = nlohmann::json::array();
            for (int i = first; i < int(d.guides.size()); ++i) data["ids"].push_back(i);
            guidesEdited = true;
            regen = true;
        } else if (op == "groom.guide.auto") {
            requireManual();
            auto& d = targetDesc(s, a);
            const fbh::GroomSurface& S = surfaceOf(s);
            const std::string pattern = a.str("pattern", d.kind == fbh::DescKind::Brows ? "brows" : d.kind == fbh::DescKind::Lashes ? "lashes" : "scalp_grid");
            const bool replace = a.boolean("replace", true);
            std::vector<fbh::GuideCurve> made;
            if (pattern == "scalp_grid") {
                const float spacing = float(a.num("spacing_cm", 2.5, 0.6, 8.0)) * 0.01f;
                const float len = float(a.num("length_cm", growDefaults(d.kind).lengthCm, 0.1, 90.0));
                const std::vector<uint8_t>& elig = d.kind == fbh::DescKind::Scalp ? S.triScalp : S.triSkin;

                std::vector<glm::vec3> cand;
                for (size_t t = 0; t < S.T.size(); ++t) {
                    if (!elig[t]) continue;
                    if (fbh::maskAt(S, d, S.T[t].x) + fbh::maskAt(S, d, S.T[t].y) + fbh::maskAt(S, d, S.T[t].z) < 1.5f) continue;
                    cand.push_back(S.triCent[t]);
                }
                for (int i : fbh::spacedSubset(cand, spacing, 17u + d.seed)) {
                    const glm::vec3 p = S.projectToSurface(cand[size_t(i)]);
                    made.push_back(growAt(S, d, a, p, S.normalAt(p), len));
                }
            } else if (pattern == "brows") {
                const int per = a.integer("count", 9, 3, 30);
                for (int side = 0; side < 2; ++side) {
                    // iBUG-68: 17-21 subject's right brow (outer -> inner), 22-26 left brow (inner -> outer); run inner -> outer
                    std::vector<int> ids = side == 0 ? std::vector<int>{21, 20, 19, 18, 17} : std::vector<int>{22, 23, 24, 25, 26};
                    const auto line = landmarkLine(c, ids, per);
                    for (int row = 0; row < 2; ++row) {
                        const float lift = row == 0 ? 0.0022f : -0.0014f;   // upper / lower edge of the brow band
                        for (int i = 0; i < per; ++i) {
                            const float t = float(i) / float(per - 1);   // 0 inner .. 1 outer
                            glm::vec3 p = line[size_t(i)];
                            const glm::vec3 n0 = S.normalAt(p);
                            p = S.projectToSurface(p + fbh::safeNorm(fbh::projT(glm::vec3(0, 1, 0), n0)) * lift);
                            const glm::vec3 n = S.normalAt(p);
                            const glm::vec3 lat(p.x >= S.C.x ? 1.0f : -1.0f, 0.0f, 0.0f);
                            glm::vec3 dir = fbh::safeNorm(glm::mix(glm::vec3(0, 1, 0), lat, glm::smoothstep(0.05f, 0.55f, t)) +
                                                          glm::vec3(0, -0.45f, 0) * glm::smoothstep(0.6f, 1.0f, t));
                            const float lenCm = float(a.num("length_cm", 0.9, 0.2, 3.0)) * (0.75f + 0.35f * std::sin(t * fbh::kPi));
                            fbh::GuideCurve gc;
                            gc.n = n;
                            gc.cv = fbh::growGuide(S, p, n, dir, lenCm * 0.01f, 5, 0.06f, 0.4f, glm::vec3(0, -1, 0), 0.0003f);
                            made.push_back(gc);
                        }
                    }
                }
            } else if (pattern == "lashes") {
                const int per = a.integer("count", 8, 3, 30);
                for (int side = 0; side < 2; ++side) {
                    // upper lids: 36-39 subject's right eye (outer -> inner), 42-45 left eye (inner -> outer)
                    std::vector<int> ids = side == 0 ? std::vector<int>{36, 37, 38, 39} : std::vector<int>{42, 43, 44, 45};
                    const auto line = landmarkLine(c, ids, per);
                    for (int i = 0; i < per; ++i) {
                        const float t = float(i) / float(per - 1);
                        glm::vec3 p = line[size_t(i)];
                        const glm::vec3 n = S.normalAt(p);
                        p = p + n * 0.0004f + glm::vec3(0, 0.0003f, 0);
                        const float mid = std::sin(t * fbh::kPi);
                        const float outer = side == 0 ? 1.0f - t : t;    // 1 at the outer eye corner
                        const glm::vec3 lat(p.x >= S.C.x ? 1.0f : -1.0f, 0.0f, 0.0f);
                        // lashes fan out toward the outer corner and slightly inward at the inner corner
                        glm::vec3 dir = fbh::safeNorm(glm::vec3(0, 0.3f, 1.0f) + lat * (0.55f * glm::smoothstep(0.5f, 1.0f, outer) -
                                                                                      0.15f * glm::smoothstep(0.5f, 1.0f, 1.0f - outer)));
                        const float lenCm = float(a.num("length_cm", 0.95, 0.2, 2.5)) * (0.6f + 0.4f * mid);
                        fbh::GuideCurve gc;
                        gc.n = n;
                        gc.cv = fbh::growGuide(S, p, n, dir, lenCm * 0.01f, 6, 0.0f, 0.014f, glm::vec3(0, 1, 0), 0.0002f);
                        made.push_back(gc);
                    }
                }
            } else fail("INVALID_ARGUMENTS", "pattern is scalp_grid, brows or lashes");
            if (made.empty()) fail("NO_SURFACE_HIT", "no guides could be placed (mask empty?)");
            if (replace) d.guides.clear();
            const int first = int(d.guides.size());
            d.guides.insert(d.guides.end(), made.begin(), made.end());
            data["added"] = int(made.size());
            data["first_id"] = first;
            data["guides"] = d.guides.size();
            guidesEdited = true;
            regen = true;
        } else if (op == "groom.guide.list") {
            requireManual();
            auto& d = targetDesc(s, a);
            const fbh::GroomSurface& S = surfaceOf(s);
            nlohmann::json gl = nlohmann::json::array();
            for (size_t g = 0; g < d.guides.size(); ++g) gl.push_back(guideJson(S, d.guides[g], int(g)));
            data["description"] = d.name;
            data["guides"] = gl;
            return R;
        } else if (op == "groom.guide.delete") {
            requireManual();
            auto& d = targetDesc(s, a);
            auto ids = resolveIds(d, args.contains("ids") ? args["ids"] : nlohmann::json());
            for (auto it = ids.rbegin(); it != ids.rend(); ++it) d.guides.erase(d.guides.begin() + *it);
            data["deleted"] = ids.size();
            data["guides"] = d.guides.size();
            guidesEdited = true;
            regen = true;
        } else if (op == "groom.guide.move_cv") {
            requireManual();
            auto& d = targetDesc(s, a);
            const fbh::GroomSurface& S = surfaceOf(s);
            const auto ids = resolveIds(d, args.contains("id") ? args["id"] : nlohmann::json(-1));
            auto& g = d.guides[size_t(ids[0])];
            const int k = a.integer("cv", int(g.cv.size()) - 1, 0, int(g.cv.size()) - 1);
            glm::vec3 to = g.cv[size_t(k)];
            if (a.has("to")) {
                const auto& v = args["to"];
                if (!v.is_array() || v.size() != 3) fail("INVALID_ARGUMENTS", "to must be [x, y, z] (metres, head space)");
                to = glm::vec3(v[0].get<float>(), v[1].get<float>(), v[2].get<float>());
            } else if (a.has("delta_cm")) {
                const auto& v = args["delta_cm"];
                if (!v.is_array() || v.size() != 3) fail("INVALID_ARGUMENTS", "delta_cm must be [dx, dy, dz]");
                to += glm::vec3(v[0].get<float>(), v[1].get<float>(), v[2].get<float>()) * 0.01f;
            } else fail("INVALID_ARGUMENTS", "move_cv needs to or delta_cm");
            fbh::moveGuideCV(S, g, k, to);
            data["guide"] = guideJson(S, g, ids[0]);
            guidesEdited = true;
            regen = true;
        } else if (op == "groom.guide.set_length") {
            requireManual();
            auto& d = targetDesc(s, a);
            const auto ids = resolveIds(d, args.contains("ids") ? args["ids"] : nlohmann::json());
            if (!a.has("length_cm") && !a.has("scale")) fail("INVALID_ARGUMENTS", "set_length needs length_cm or scale");
            for (int i : ids) {
                auto& g = d.guides[size_t(i)];
                const float L = a.has("length_cm") ? float(a.num("length_cm", 10, 0.1, 90)) * 0.01f : fbh::polyLength(g.cv) * float(a.num("scale", 1, 0.05, 5));
                fbh::setCurveLength(g.cv, L);
                fbh::collideCurve(surfaceOf(s), g.cv, growDefaults(d.kind).clearMm * 1e-3f);
            }
            data["changed"] = ids.size();
            guidesEdited = true;
            regen = true;
        } else if (op == "groom.guide.normalize" || op == "groom.guide.rebuild") {
            requireManual();
            auto& d = targetDesc(s, a);
            const auto ids = resolveIds(d, args.contains("ids") ? args["ids"] : nlohmann::json());
            const int cv = op == "groom.guide.rebuild" ? a.integer("cv_count", 10, 2, 64) : -1;
            for (int i : ids) {
                auto& g = d.guides[size_t(i)];
                g.cv = fbh::resampleByArc(g.cv, cv > 0 ? cv : int(g.cv.size()));
            }
            data["changed"] = ids.size();
            guidesEdited = true;
            regen = true;
        } else if (op == "groom.guide.mirror") {
            requireManual();
            auto& d = targetDesc(s, a);
            const std::string from = a.str("from", "left");
            if (from != "left" && from != "right") fail("INVALID_ARGUMENTS", "from is left (subject's left, +x) or right");
            data["mirrored"] = fbh::mirrorGuides(surfaceOf(s), d, from == "left");
            data["guides"] = d.guides.size();
            guidesEdited = true;
            regen = true;
        } else if (op == "groom.guide.sculpt") {
            requireManual();
            auto& d = targetDesc(s, a);
            const fbh::GroomSurface& S = surfaceOf(s);
            fbh::GuideBrush b;
            if (!fbh::guideBrushFromName(a.str("brush", "comb"), b)) fail("INVALID_ARGUMENTS", "brush is comb, length, cut, smooth, puff, grab, part, pinch or scissors");
            if (!a.has("center")) fail("INVALID_ARGUMENTS", "sculpt needs center {az_deg, el_deg} | {point} | {screen}");
            glm::vec3 p, n;
            resolvePoint(c, args["center"], p, n, "center");
            const float radius = float(a.num("radius_cm", 3.0, 0.2, 30.0)) * 0.01f;
            if (fbh::guideBrushInSpace(b)) {   // the place in the air, or the hair under a screen point
                const auto& ce = args["center"];
                glm::vec3 ro, rd;
                if (ce.contains("point") && ce["point"].size() == 3) p = glm::vec3(ce["point"][0].get<float>(), ce["point"][1].get<float>(), ce["point"][2].get<float>());
                else if (ce.contains("screen") && ce["screen"].size() == 2 && c.viewRay && c.viewRay(ce["screen"][0].get<double>(), ce["screen"][1].get<double>(), ro, rd))
                    fbh::guidePointNearRay(d, ro, rd, radius, p);
            }
            const float strength = float(a.num("strength", 0.5, 0.0, 1.0));
            glm::vec3 vec(0.0f);
            if (b == fbh::GuideBrush::Comb || b == fbh::GuideBrush::Grab || b == fbh::GuideBrush::Part) {
                const glm::vec3 dir = resolveDir(S, args.contains("direction") ? args["direction"] : nlohmann::json(), p, n, "back");
                vec = dir * float(a.num("distance_cm", 3.0, 0.0, 40.0)) * 0.01f;
            }
            data["changed"] = fbh::sculptGuides(S, d, p, radius, b, vec, strength, a.boolean("symmetry", false), growDefaults(d.kind).clearMm * 1e-3f);
            guidesEdited = true;
            regen = true;
        } else if (op == "groom.guide.pin") {   // brushes leave pinned guides alone
            requireManual();
            auto& d = targetDesc(s, a);
            const bool on = a.boolean("on", true);
            int n = 0;
            if (a.has("ids")) {
                for (const auto& i : args["ids"]) {
                    const int k = i.get<int>();
                    if (k < 0 || k >= int(d.guides.size())) fail("UNKNOWN_GUIDE", "no guide " + std::to_string(k) + " (groom.guide.list)");
                    d.guides[size_t(k)].pinned = on; ++n;
                }
            } else if (a.has("center")) {
                glm::vec3 p, nr;
                resolvePoint(c, args["center"], p, nr, "center");
                const float radius = float(a.num("radius_cm", 2.0, 0.1, 30.0)) * 0.01f;
                const float cx = surfaceOf(s).C.x;
                const glm::vec3 m(2.0f * cx - p.x, p.y, p.z);
                for (auto& g : d.guides)
                    if (!g.cv.empty() && (glm::length(g.cv[0] - p) < radius || (a.boolean("symmetry", false) && glm::length(g.cv[0] - m) < radius))) { g.pinned = on; ++n; }
            } else if (a.boolean("all", false)) {
                for (auto& g : d.guides) { g.pinned = on; ++n; }
            } else fail("INVALID_ARGUMENTS", "pin needs ids, center + radius_cm, or all: true");
            data["changed"] = n;
            data["pinned"] = std::count_if(d.guides.begin(), d.guides.end(), [](const auto& g) { return g.pinned; });
        } else if (op == "groom.tint.paint") {
            requireManual();
            auto& d = targetDesc(s, a);
            const fbh::GroomSurface& S = surfaceOf(s);
            if (!a.has("center")) fail("INVALID_ARGUMENTS", "tint needs center {az_deg, el_deg} | {point} | {screen}");
            glm::vec3 p, n, col(0.62f, 0.18f, 0.16f);
            resolvePoint(c, args["center"], p, n, "center");
            if (a.has("color")) {
                if (!args["color"].is_array() || args["color"].size() != 3) fail("INVALID_ARGUMENTS", "color is [r, g, b], 0 to 1");
                for (int k = 0; k < 3; ++k) col[k] = std::clamp(args["color"][size_t(k)].get<float>(), 0.0f, 1.0f);
            }
            const float amount = a.boolean("erase", false) ? 0.0f : float(a.num("amount", 1.0, 0.0, 1.0));
            const float radius = float(a.num("radius_cm", 3.0, 0.1, 30.0)) * 0.01f, k = float(a.num("strength", 1.0, 0.0, 1.0));
            data["vertices"] = fbh::paintTint(S, d, p, n, radius, col, amount, k);
            if (a.boolean("symmetry", false)) fbh::paintTint(S, d, glm::vec3(2.0f * S.C.x - p.x, p.y, p.z), glm::vec3(-n.x, n.y, n.z), radius, col, amount, k);
            doc.surfaceVerts = S.V.size();
            regen = true;
        } else if (op == "groom.tint.clear") {
            requireManual();
            targetDesc(s, a).tint.clear();
            regen = true;
        } else if (op == "groom.modifier.add") {
            requireManual();
            auto& d = targetDesc(s, a);
            fbh::ModType t;
            if (!fbh::modTypeFromName(a.str("type"), t)) fail("INVALID_ARGUMENTS", "type is clump, noise, cut or curl");
            std::string name = a.has("name") ? safeName(a.str("name")) : fbh::nextModifierName(d, t);
            for (const auto& m : d.modifiers) if (m.name == name) fail("NAME_EXISTS", "modifier '" + name + "' exists");
            auto m = fbh::makeModifier(t, name);
            modifierValues(args.contains("values") ? args["values"] : nlohmann::json(), m);
            d.modifiers.push_back(m);
            data["modifier"] = fbh::modifierToJson(m);
            regen = true;
        } else if (op == "groom.modifier.set" || op == "groom.modifier.remove" || op == "groom.modifier.move") {
            requireManual();
            auto& d = targetDesc(s, a);
            const std::string name = a.str("name");
            int mi = -1;
            for (size_t i = 0; i < d.modifiers.size(); ++i) if (d.modifiers[i].name == name) mi = int(i);
            if (mi < 0) fail("UNKNOWN_MODIFIER", "no modifier '" + name + "' on " + d.name + " (groom.state lists them)");
            if (op == "groom.modifier.set") {
                modifierValues(args.contains("values") ? args["values"] : nlohmann::json(), d.modifiers[size_t(mi)]);
                data["modifier"] = fbh::modifierToJson(d.modifiers[size_t(mi)]);
            } else if (op == "groom.modifier.remove") {
                d.modifiers.erase(d.modifiers.begin() + mi);
                data["removed"] = name;
            } else {
                const int to = a.integer("index", 0, 0, std::max(0, int(d.modifiers.size()) - 1));
                auto m = d.modifiers[size_t(mi)];
                d.modifiers.erase(d.modifiers.begin() + mi);
                d.modifiers.insert(d.modifiers.begin() + to, m);
                data["index"] = to;
            }
            regen = true;
        } else if (op == "groom.mask.paint" || op == "groom.region.paint") {
            requireManual();
            auto& d = targetDesc(s, a);
            const fbh::GroomSurface& S = surfaceOf(s);
            if (!a.has("center")) fail("INVALID_ARGUMENTS", "paint needs center {az_deg, el_deg} | {point} | {screen}");
            glm::vec3 p, n;
            resolvePoint(c, args["center"], p, n, "center");
            const float radius = float(a.num("radius_cm", 2.0, 0.1, 30.0)) * 0.01f;
            if (op == "groom.mask.paint") {
                const std::string mode = a.str("mode", "paint");
                fbh::PaintMode pm = mode == "erase" ? fbh::PaintMode::Erase : mode == "smooth" ? fbh::PaintMode::Smooth : fbh::PaintMode::Paint;
                if (mode != "paint" && mode != "erase" && mode != "smooth") fail("INVALID_ARGUMENTS", "mode is paint, erase or smooth");
                data["vertices"] = fbh::paintMask(S, d, p, n, radius, float(a.num("value", 1.0, 0.0, 1.0)), pm, float(a.num("strength", 1.0, 0.0, 1.0)));
            } else {
                data["vertices"] = fbh::paintRegion(S, d, p, n, radius, a.integer("region", 1, 0, 255));
            }
            doc.surfaceVerts = S.V.size();
            regen = true;
        } else if (op == "groom.mask.fill") {
            requireManual();
            auto& d = targetDesc(s, a);
            const fbh::GroomSurface& S = surfaceOf(s);
            fbh::paintMask(S, d, glm::vec3(0.0f), glm::vec3(0, 1, 0), 0.0f, float(a.num("value", 1.0, 0.0, 1.0)), fbh::PaintMode::Flood);
            doc.surfaceVerts = S.V.size();
            regen = true;
        } else if (op == "groom.mask.clear") {
            requireManual();
            targetDesc(s, a).mask.clear();
            regen = true;
        } else if (op == "groom.region.split") {
            requireManual();
            auto& d = targetDesc(s, a);
            const fbh::GroomSurface& S = surfaceOf(s);
            fbh::regionSplitX(S, d, float(a.num("offset_cm", 0.0, -8.0, 8.0)) * 0.01f);
            doc.surfaceVerts = S.V.size();
            data["regions"] = {1, 2};
            regen = true;
        } else if (op == "groom.region.clear") {
            requireManual();
            targetDesc(s, a).region.clear();
            regen = true;
        } else {
            fail("UNKNOWN_OP", "unknown groom op '" + op + "' (cmd.catalog ops)");
        }

        if (guidesEdited) data["previewed"] = s.previewManualGuides();
        if (regen && a.boolean("regenerate", true)) { s.requestRegenerate(); data["regenerating"] = true; }
        else data["regenerating"] = false;
        if (const auto* d = doc.activeDesc()) { data["active_description"] = d->name; data["active_guides"] = d->guides.size(); }
    } catch (const OpError& e) {
        R.ok = false;
        R.code = e.code;
        R.message = e.msg;
        if (!e.details.is_null()) R.data = e.details;
    } catch (const std::exception& e) {
        R.ok = false;
        R.code = "INVALID_ARGUMENTS";
        R.message = e.what();
    }
    return R;
}

}  // namespace fb
