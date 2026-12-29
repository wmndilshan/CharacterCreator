#pragma once
// Drafts a garment pattern from a short design description and the avatar's measurements (phases 17 and 18;
// docs/engineering/GARMENT_COMPOSER.md).
//
//   design (JSON)  type, neckline, shoulders, sleeves, lengths, ease, flare ... -> Design (validated, nothing guessed silently)
//   draft()        Design + BodyLandmarks -> pat::PatternData: ordinary editable pieces, seams and placements
//
// The result is what a person would have drawn in the pattern workspace: the same pieces, validated, built, fitted and
// edited by the same code (applyDesignCommand's compose_garment is the way in, for the desktop, the CLI and the agent).
// The drafting reuses the registered constructions: the set-in sleeve and armscye of SetInSleeveTeePatternGenerator, the
// trouser block of TrouserGarments with its crotch curves.
//
// Sizing: pattern girth = body girth x (1 + ease) + 2 pi x the 8 mm collision offset (the cloth rests that far off the
// skin), as TrouserStyle. It is a simplified block: no facings, linings, pockets or grading.
//
// Construction (phase 18), every part of it pieces and seams that can be edited like any other:
//   darts     a wedge cut into the waist edge whose two legs are sewn together: it takes width out at the waist only
//   gathers   a waist or cuff edge cut longer than the edge it is sewn to (a `gather` seam draws it up)
//   band      a waistband, cuff or stand collar cut double, a piece of its own
//   opening   the centre back (or front) cut open and closed with a zip (a seam with closure "zip")
//   seat      the back waist rises towards the centre back: the length a seat needs to bend forward
#include "GarmentDocument.h"
#include "../pattern/SetInSleeveTeePatternGenerator.h"
#include <map>
#include <set>
#include <string>
#include <vector>

namespace clo3d::compose {

struct Design {
    std::string type = "dress";            // top | dress | skirt | trousers | jumpsuit
    std::string neckline = "scoop";        // crew | scoop | v | boat | square
    std::string shoulders = "both";        // both | left | right (one shoulder) | none (strapless)
    std::string sleeveLeft = "none", sleeveRight = "none";   // none | cap | short | elbow | long
    float neckDepth = 0.0f;                // m below the neck base at centre front; 0: the neckline's usual depth
    float strapWidth = 0.055f;             // shoulder seam length without a sleeve
    float chestEase = 0.08f, waistEase = 0.08f, hipEase = 0.08f, legEase = 0.16f;   // legs: see parse() for the ease they get when none is given
    float torsoEase = 0.04f;               // jumpsuit: extra length from shoulder to crotch, m (nothing can slip to give it)
    float length = 0.0f;                   // skirt: waist to hem; top: natural waist to hem; 0: the type's usual length
    float inseam = 0.10f;                  // legs: crotch to hem; >= 0.70 full length
    float seatRise = 0.04f;                // legs: extra length at the centre back above the side seams, m (0.04: the registered jeans)
    std::string legShape = "straight";     // full-length legs: straight | slim (close at the thigh, tapered below the knee)
    std::string waistHeight = "mid";       // skirt, trousers: mid (at the hip bones) | high (the natural waist)
    std::string waistFinish = "elastic";   // skirt, trousers: elastic (the cloth's own edge) | band (a double waistband)
    std::string darts = "none";            // none | waist (front and back, both halves of a waist seam)
    std::string bustDart = "auto";         // auto | none | side (from the side seam towards the bust). auto: woven cloth over a bust that needs it
    float gather = 1.0f;                   // skirt: its waist edge is cut this many times as long as the waist it is sewn to
    std::string cuffs = "none";            // none | band: sleeves are gathered into a double cuff
    std::string collar = "none";           // none | stand
    std::string closure = "none";          // none | zip_back | zip_front
    float flare = 0.30f;                   // skirt: hem girth minus hip girth, m
    std::string fabric, bottomFabric;      // physical presets; empty: the document's
    bool hasColor = false, hasBottomColor = false;
    Vec3 color{0.6f}, bottomColor{0.6f};

    bool hasBodice() const { return type == "top" || type == "dress" || type == "jumpsuit"; }
    bool hasSkirt() const { return type == "skirt" || type == "dress"; }
    bool hasLegs() const { return type == "trousers" || type == "jumpsuit"; }
};

struct Range { float lo, hi; };
inline const std::map<std::string, Range>& numericRanges() {
    static const std::map<std::string, Range> r = {
        {"neck_depth", {0.02f, 0.24f}}, {"strap_width", {0.03f, 0.12f}}, {"chest_ease", {0.0f, 0.40f}}, {"waist_ease", {0.0f, 0.60f}},
        {"hip_ease", {0.0f, 0.40f}}, {"leg_ease", {0.08f, 0.60f}}, {"torso_ease", {0.0f, 0.12f}}, {"length", {0.10f, 1.10f}}, {"inseam", {0.05f, 0.80f}}, {"flare", {0.0f, 2.0f}},
        {"seat_rise", {0.0f, 0.08f}}, {"gather", {1.0f, 1.5f}}};
    return r;
}
inline const std::map<std::string, std::vector<std::string>>& choices() {
    static const std::vector<std::string> sleeve = {"none", "cap", "short", "elbow", "long"};
    static const std::map<std::string, std::vector<std::string>> c = {
        {"type", {"top", "dress", "skirt", "trousers", "jumpsuit"}}, {"neckline", {"crew", "scoop", "v", "boat", "square"}},
        {"shoulders", {"both", "left", "right", "none"}}, {"sleeve_left", sleeve}, {"sleeve_right", sleeve},
        {"leg_shape", {"straight", "slim"}}, {"waist_height", {"mid", "high"}}, {"waist_finish", {"elastic", "band"}}, {"darts", {"none", "waist"}}, {"bust_dart", {"auto", "none", "side"}}, {"cuffs", {"none", "band"}}, {"collar", {"none", "stand"}}, {"closure", {"none", "zip_back", "zip_front"}}};
    return c;
}

// Unknown keys, unknown choices and out-of-range numbers are errors: a request the composer cannot meet must be visible.
inline bool parse(const nlohmann::json& j, Design& d, std::string& error) {
    if (!j.is_object()) { error = "the design must be an object"; return false; }
    if (!j.contains("type")) { error = "the design needs a 'type' (top, dress, skirt, trousers or jumpsuit)"; return false; }
    std::map<std::string, std::string*> text = {{"type", &d.type}, {"neckline", &d.neckline}, {"shoulders", &d.shoulders},
                                                {"sleeve_left", &d.sleeveLeft}, {"sleeve_right", &d.sleeveRight},
                                                {"leg_shape", &d.legShape}, {"waist_height", &d.waistHeight}, {"waist_finish", &d.waistFinish}, {"darts", &d.darts}, {"bust_dart", &d.bustDart}, {"cuffs", &d.cuffs}, {"collar", &d.collar}, {"closure", &d.closure}};
    std::map<std::string, float*> number = {{"neck_depth", &d.neckDepth}, {"strap_width", &d.strapWidth}, {"chest_ease", &d.chestEase},
                                            {"waist_ease", &d.waistEase}, {"hip_ease", &d.hipEase}, {"leg_ease", &d.legEase}, {"torso_ease", &d.torsoEase},
                                            {"length", &d.length}, {"inseam", &d.inseam}, {"flare", &d.flare}, {"seat_rise", &d.seatRise}, {"gather", &d.gather}};
    for (const auto& [k, v] : j.items()) {
        if (k == "edited") continue;
        if (text.count(k)) {
            const auto& allowed = choices().at(k);
            if (!v.is_string() || std::find(allowed.begin(), allowed.end(), v.get<std::string>()) == allowed.end()) {
                error = "'" + k + "' must be one of:";
                for (const auto& a : allowed) error += " " + a;
                return false;
            }
            *text[k] = v.get<std::string>();
        } else if (number.count(k)) {
            const Range r = numericRanges().at(k);
            const float x = v.is_number() ? v.get<float>() : NAN;
            if (!(x >= r.lo - 1e-6f && x <= r.hi + 1e-6f)) {
                char b[120];
                std::snprintf(b, sizeof b, "'%s' must be a number from %.2f to %.2f", k.c_str(), r.lo, r.hi);
                error = b;
                return false;
            }
            *number[k] = x;
        } else if (k == "fabric" || k == "bottom_fabric") {
            FabricPresetId id{};
            if (!v.is_string() || !doc::parseFabricPresetId(v.get<std::string>(), id)) { error = "'" + k + "' must be a fabric preset"; return false; }
            (k == "fabric" ? d.fabric : d.bottomFabric) = v.get<std::string>();
        } else if (k == "color" || k == "bottom_color") {
            Vec3 c;
            if (!v.is_array() || v.size() != 3) { error = "'" + k + "' must be [r, g, b] in 0-1"; return false; }
            for (int i = 0; i < 3; ++i) {
                if (!v[i].is_number() || !(v[i].get<float>() >= 0.0f && v[i].get<float>() <= 1.0f)) { error = "'" + k + "' must be [r, g, b] in 0-1"; return false; }
                c[i] = v[i].get<float>();
            }
            (k == "color" ? d.color : d.bottomColor) = c;
            (k == "color" ? d.hasColor : d.hasBottomColor) = true;
        } else {
            error = "unknown design property '" + k + "'";
            return false;
        }
    }
    // Legs move: a seat grows about 6 % round and a bent knee 8 %, and woven cloth does not give that. What the design does
    // not say about the ease of the legs is therefore cut for sitting and squatting (PHASE_18_IMPLEMENTATION_REPORT.md).
    if (d.hasLegs()) {
        const bool full = d.inseam >= 0.70f, trousers = d.type == "trousers";   // a one-piece garment gives at the waist seam as well
        const bool slim = d.legShape == "slim";   // PHASE_19_IMPLEMENTATION_REPORT.md: the least a woven leg takes to squat in
        if (slim && !full) { error = "a slim leg shape needs full-length legs (inseam 0.70 or more); shorts are cut with leg_ease"; return false; }
        if (!j.contains("leg_ease")) d.legEase = !full ? 0.30f : slim ? 0.28f : trousers ? 0.50f : 0.42f;
        if (!j.contains("hip_ease")) d.hipEase = !full ? 0.18f : slim ? 0.16f : trousers ? 0.23f : 0.20f;
        if (!j.contains("torso_ease")) d.torsoEase = 0.06f;
    }
    else if (j.contains("leg_shape")) { error = "a " + d.type + " has no legs to shape"; return false; }
    if (d.hasBodice()) {
        if (d.sleeveLeft != "none" && (d.shoulders == "right" || d.shoulders == "none")) { error = "a left sleeve needs a left shoulder"; return false; }
        if (d.sleeveRight != "none" && (d.shoulders == "left" || d.shoulders == "none")) { error = "a right sleeve needs a right shoulder"; return false; }
    } else if (j.contains("neckline") || j.contains("shoulders") || d.sleeveLeft != "none" || d.sleeveRight != "none") {
        error = "a " + d.type + " has no neckline, shoulders or sleeves";
        return false;
    }
    // A part of the construction the garment has no place for is an error too, never dropped.
    const bool bottomOnly = d.type == "skirt" || d.type == "trousers";
    if (d.waistHeight == "high" && !bottomOnly) { error = "waist_height is for skirts and trousers (the others have their waist at the natural waist)"; return false; }
    if (d.waistFinish == "band" && !bottomOnly) { error = "a waistband needs a skirt or trousers (a dress has a waist seam)"; return false; }
    if (d.gather > 1.0f + 1e-4f && !(d.type == "dress" || (d.type == "skirt" && d.waistFinish == "band"))) { error = "gathers need a waist seam or a waistband to hold them: a dress, or a skirt with waist_finish band"; return false; }
    if (d.gather > 1.0f + 1e-4f && d.darts != "none") { error = "a gathered waist takes its width in gathers, not in darts"; return false; }
    if (d.darts != "none" && d.type != "skirt" && d.type != "dress") { error = "waist darts are drafted for skirts and dresses"; return false; }
    if (d.bustDart == "side" && !d.hasBodice()) { error = "a bust dart needs a bodice: a top, dress or jumpsuit"; return false; }
    if (d.cuffs != "none" && d.sleeveLeft == "none" && d.sleeveRight == "none") { error = "cuffs need sleeves"; return false; }
    if (d.collar != "none" && !(d.hasBodice() && d.shoulders == "both" && d.neckline == "crew")) { error = "a stand collar needs both shoulders and a crew neckline"; return false; }
    if (d.closure == "zip_front" && d.hasBodice() && d.neckline == "v") { error = "a front opening is drafted for crew, scoop, boat and square necklines"; return false; }
    if ((!d.bottomFabric.empty() || d.hasBottomColor) && !(d.type == "dress" || d.type == "jumpsuit")) { error = "a separate bottom fabric needs a dress or a jumpsuit"; return false; }
    return true;
}

struct Draft {
    bool ok = false;
    std::string error;
    pat::PatternData pattern;
    std::vector<uint64_t> bottomPieces;       // pieces of the skirt or legs (for a separate bottom fabric)
    std::vector<std::string> decisions;       // what was chosen and why, in plain words with the numbers used
};

namespace detail {

// Collects the edges of one piece, counter-clockwise; each edge starts where the previous one ended.
struct Outline {
    struct E { std::string name; bool curved; Vec2 c1, c2, to; bool band; };
    Vec2 start{0.0f};
    std::vector<E> edges;
    void line(const char* n, Vec2 to, bool band = false) { edges.push_back({n, false, {}, {}, to, band}); }
    void curve(const char* n, Vec2 c1, Vec2 c2, Vec2 to, bool band = false) { edges.push_back({n, true, c1, c2, to, band}); }
};

inline pat::Piece makePiece(pat::PatternData& d, const std::string& name, const Outline& o) {
    pat::Piece p;
    p.id = d.allocId();
    p.name = name;
    Vec2 at = o.start, lo = o.start, hi = o.start;
    for (const auto& e : o.edges) {
        p.vertices.push_back({d.allocId(), at});
        pat::EdgeData x;
        x.id = d.allocId();
        x.name = e.name;
        x.curved = e.curved;
        x.c1 = e.c1; x.c2 = e.c2;
        x.band = e.band;
        p.edges.push_back(x);
        at = e.to;
        lo = glm::min(lo, at); hi = glm::max(hi, at);
    }
    const float x = 0.5f * (lo.x + hi.x), h = hi.y - lo.y;
    p.grainStart = Vec2(x, lo.y + 0.25f * h);
    p.grainEnd = Vec2(x, lo.y + 0.75f * h);
    return p;
}

// Mirror image (x -> -x), still counter-clockwise.
inline Outline mirrored(const Outline& o) {
    Outline m;
    auto f = [](const Vec2& q) { return Vec2(-q.x, q.y); };
    std::vector<Vec2> from{o.start};
    for (const auto& e : o.edges) from.push_back(e.to);
    m.start = f(from.back());
    for (size_t k = o.edges.size(); k-- > 0;) {
        const auto& e = o.edges[k];
        m.edges.push_back({e.name, e.curved, f(e.c2), f(e.c1), f(from[k]), e.band});
    }
    return m;
}

// The part of an outline on one side of x = 0 (side +1: x > 0), closed by a "Centre" edge along the cut. The outline must
// cross x = 0 exactly twice. Edges that are cut keep their name with " L" (x > 0, the wearer's left on a front piece) or " R".
inline bool halfOf(const Outline& o, float side, Outline& h) {
    struct Part { Outline::E e; Vec2 from; };
    std::vector<Part> parts;                       // the edges on this side, in order
    std::vector<size_t> breaks;                    // indices in `parts` before which the outline was on the other side
    Vec2 at = o.start;
    bool away = false;
    auto inside = [&](const Vec2& a, const Vec2& b) { return side * (a.x + b.x) > 0.0f; };
    auto push = [&](const Outline::E& e, const Vec2& from) { if (away) { breaks.push_back(parts.size()); away = false; } parts.push_back({e, from}); };
    for (const auto& e : o.edges) {
        const Vec2 a = at, b = e.to;
        at = b;
        if ((a.x < -1e-5f && b.x > 1e-5f) || (a.x > 1e-5f && b.x < -1e-5f)) {   // cut at x = 0 (de Casteljau)
            const BezierCubic2D z = e.curved ? BezierCubic2D(a, e.c1, e.c2, b) : BezierCubic2D(a, a + (b - a) / 3.0f, b - (b - a) / 3.0f, b);
            float lo = 0.0f, hi = 1.0f;
            for (int k = 0; k < 40; ++k) { const float m = 0.5f * (lo + hi); if ((z.evaluate(m).x > 0.0f) == (a.x > 0.0f)) lo = m; else hi = m; }
            const float t = 0.5f * (lo + hi);
            const Vec2 q0 = z.p0 + (z.p1 - z.p0) * t, q1 = z.p1 + (z.p2 - z.p1) * t, q2 = z.p2 + (z.p3 - z.p2) * t;
            const Vec2 r0 = q0 + (q1 - q0) * t, r1 = q1 + (q2 - q1) * t;
            Vec2 c = r0 + (r1 - r0) * t;
            c.x = 0.0f;
            const std::string n = e.name + (side > 0.0f ? " L" : " R");
            if (side * a.x > 0.0f) { push({n, e.curved, q0, r0, c, e.band}, a); away = true; }
            else { away = true; push({n, e.curved, r1, q2, b, e.band}, c); }
        } else if (inside(a, b)) push(e, a);
        else away = true;
    }
    if (parts.size() < 2) return false;
    // Start after the cut: the piece runs from one end of the centre line round to the other.
    size_t first = 0;
    for (size_t b : breaks) if (b > 0) first = b;
    if (breaks.size() > 2) return false;
    h = Outline();
    h.start = parts[first].from;
    for (size_t k = 0; k < parts.size(); ++k) h.edges.push_back(parts[(first + k) % parts.size()].e);
    if (std::fabs(h.start.x) > 1e-4f || std::fabs(h.edges.back().to.x) > 1e-4f) return false;
    h.line("Centre", h.start);
    return true;
}

inline void sew(pat::PatternData& d, const pat::Piece& a, const std::string& ea, const pat::Piece& b, const std::string& eb) {
    auto id = [](const pat::Piece& p, const std::string& n) { for (const auto& e : p.edges) if (e.name == n) return e.id; return uint64_t(0); };
    d.seams.push_back({d.allocId(), {a.id, id(a, ea)}, {b.id, id(b, eb)}});
}
inline bool hasEdge(const pat::Piece& p, const std::string& n) { for (const auto& e : p.edges) if (e.name == n) return true; return false; }

inline float lengthOf(const pat::Piece& p, const std::string& n) {
    for (size_t k = 0; k < p.edges.size(); ++k) if (p.edges[k].name == n) return pat::edgeLength(p, k);
    return 0.0f;
}

// Cubic through a width profile at the depths d0, d0 + h/3, d0 + 2h/3, d0 + h (control points by interpolation).
template <class Width>
inline void profileControls(const Width& w, float d0, float d1, Vec2& c1, Vec2& c2) {
    const Vec2 p0(-w(d0), -d0), p3(-w(d1), -d1);
    const float a = d0 + (d1 - d0) / 3.0f, b = d0 + 2.0f * (d1 - d0) / 3.0f;
    const Vec2 q1(-w(a), -a), q2(-w(b), -b);
    c1 = (-5.0f * p0 + 18.0f * q1 - 9.0f * q2 + 2.0f * p3) / 6.0f;
    c2 = (2.0f * p0 - 9.0f * q1 + 18.0f * q2 - 5.0f * p3) / 6.0f;
}

inline std::string cm(float m) { char b[24]; std::snprintf(b, sizeof b, "%.1f cm", 100.0f * m); return b; }

} // namespace detail

// `nextId`: the first id to hand out (a design drafted again must not reuse the ids of the pieces it replaces).
inline Draft draft(const Design& s, const BodyLandmarks& L, uint64_t nextId = 1) {
    using namespace detail;
    Draft r;
    pat::PatternData& d = r.pattern;
    d.nextId = nextId;
    const float pi = 3.14159265f, allowance = 2.0f * pi * 0.008f;
    auto wear = [&](float girth, float ease) { return girth * (1.0f + ease) + allowance; };
    auto note = [&](const std::string& t) { r.decisions.push_back(t); };

    // ---- heights and widths ------------------------------------------------------------------------------------------
    const bool banded = s.waistFinish == "band";
    const float bandHeight = banded ? 0.035f : 0.0f;
    // A waistband sits where the elastic edge would; the skirt or the legs hang from its lower edge.
    const float waistY = ((s.type == "skirt" || s.type == "trousers") && s.waistHeight == "mid" ? L.waistBandY : L.naturalWaistY) - bandHeight;
    const bool zipBack = s.closure == "zip_back", zipFront = s.closure == "zip_front";
    auto opened = [&](int back) { return back ? zipBack : zipFront; };   // this side's panels are cut at the centre
    const float hipY = [&] {
        float best = 0.0f, at = L.crotchY + 0.05f;
        for (float y = L.waistBandY; y >= L.crotchY + 0.02f; y -= 0.005f) if (L.trunk.girthAt(y) > best) { best = L.trunk.girthAt(y); at = y; }
        return at;
    }();
    const float hipGirth = L.trunk.girthAt(hipY);
    const float waistGirth = wear(L.trunk.girthAt(waistY), s.waistEase);
    float waistFront = 0.25f * waistGirth, waistBack = waistFront;   // half widths of the front and back at the waist
    // Waist darts: one in each half of the front and the back. They take the waist in where the body is wider above and
    // below it, so that the side seams need not do all of it; a quarter of the difference each, 0.8 to 3 cm.
    float dart = 0.0f;
    if (s.darts == "waist") {
        const float below = 0.25f * wear(hipGirth, s.hipEase), above = s.hasBodice() ? 0.25f * wear(L.chestCircumference, s.chestEase) : below;
        const float excess = std::min(above, below) - waistFront;
        dart = std::clamp(0.5f * excess, 0.0f, 0.03f);
        if (dart < 0.008f) {
            note("No darts were cut: with this ease the waist is only " + cm(4.0f * std::max(0.0f, excess)) + " narrower than the body around it, which the side seams take.");
            dart = 0.0f;
        } else note("Waist darts: " + cm(dart) + " in each half of the front and back.");
    }
    const float dartUp = 0.11f, dartDown = 0.10f;      // lengths above and below the waist
    // Cuts the darts and, in an opened panel, nothing else into a waist edge that runs in +x (above: the piece lies above it).
    // `sag`: the edge dips by this much towards the centre (a skirt panel's curved waist).
    auto waistEdge = [&](Outline& o, float half, float level, bool above, float dartWidth, float sag = 0.0f) {
        // names from the wearer's right (x < 0): Waist R2, Waist R1 | Waist L1, Waist L2; without darts the caller draws "Waist"
        const float x = 0.5f * half, w = 0.5f * dartWidth, tip = above ? level + dartUp : level - dartDown;
        auto at = [&](float q) { return Vec2(q, level - sag * (1.0f - (q / half) * (q / half))); };
        if (above) {
            // On a sloping edge the dart leans with it, so that its two legs stay equal.
            const Vec2 across = at(x + w) - at(x - w), mid = 0.5f * (at(x + w) + at(x - w)), point = mid + Vec2(-across.y, across.x) * ((tip - level) / glm::length(across));
            const Vec2 leaning = sag > 0.0f ? point : Vec2(x, tip);
            o.line("Waist R2", at(-x - w)); o.line("Dart R a", Vec2(-leaning.x, leaning.y)); o.line("Dart R b", at(-x + w));
            o.line("Waist M", at(x - w)); o.line("Dart L a", leaning); o.line("Dart L b", at(x + w)); o.line("Waist L2", at(half));
        } else {
            o.line("Waist L2", at(x + w)); o.line("Dart L b", Vec2(x, tip)); o.line("Dart L a", at(x - w));
            const float dip = sag * (1.0f - ((x - w) / half) * ((x - w) / half)) * 4.0f / 3.0f;   // the middle stretch keeps the curve
            o.curve("Waist M", Vec2((x - w) / 3.0f, level - dip * 1.0f), Vec2(-(x - w) / 3.0f, level - dip * 1.0f), at(-x + w));
            o.line("Dart R b", Vec2(-x, tip)); o.line("Dart R a", at(-x - w)); o.line("Waist R2", at(-half));
        }
    };
    auto sewDarts = [&](const pat::Piece& p) {
        for (const char* side : {"Dart L", "Dart R", "Bust Dart L", "Bust Dart R"}) if (hasEdge(p, std::string(side) + " a")) sew(d, p, std::string(side) + " a", p, std::string(side) + " b");
    };
    // One panel, or the two halves of an opened one. The centre edge is the zip down to `zipTo` and an ordinary seam below.
    auto panels = [&](const std::string& name, const Outline& o, int back, const std::string& mode, float zipTo) {
        std::vector<pat::Piece> out;
        if (!opened(back)) { out.push_back(makePiece(d, name, o)); return out; }
        for (float side : {1.0f, -1.0f}) {
            Outline h;
            if (!halfOf(o, side, h)) { r.error = "the " + name + " could not be opened at the centre"; return out; }
            const Vec2 a = h.edges.size() > 1 ? h.edges[h.edges.size() - 2].to : h.start, b = h.start;   // the cut runs a -> b
            const float hi = std::max(a.y, b.y), lo = std::min(a.y, b.y);
            h.edges.back().name = "Zip";
            if (zipTo > lo + 0.03f && zipTo < hi - 0.03f) {
                h.edges.pop_back();
                h.line(a.y > b.y ? "Zip" : "Centre", Vec2(0.0f, zipTo));
                h.line(a.y > b.y ? "Centre" : "Zip", b);
            }
            pat::Piece p = makePiece(d, name + (side > 0.0f ? " Left" : " Right"), h);
            p.placement.half = mode == "wrap";
            out.push_back(p);
        }
        for (const char* e : {"Zip", "Centre"})
            if (hasEdge(out[0], e) && hasEdge(out[1], e)) { sew(d, out[0], e, out[1], e); if (std::string(e) == "Zip") d.seams.back().closure = "zip"; }
        return out;
    };
    // The waist edges of one side (front or back) from the wearer's left to the right, whatever pieces they lie on.
    struct EdgeRef { const pat::Piece* piece; std::string name; float x; };
    auto waistEdges = [&](const std::vector<pat::Piece>& pieces) {
        std::vector<EdgeRef> out;
        for (const auto& p : pieces)
            for (size_t k = 0; k < p.edges.size(); ++k)
                if (p.edges[k].name.rfind("Waist", 0) == 0) out.push_back({&p, p.edges[k].name, pat::edgePoint(p, k, 0.5f).x});
        std::sort(out.begin(), out.end(), [](const EdgeRef& a, const EdgeRef& b) { return a.x > b.x; });
        return out;
    };
    auto sewWaist = [&](const std::vector<pat::Piece>& upper, const std::vector<pat::Piece>& lower, bool gathered) {
        const auto a = waistEdges(upper), b = waistEdges(lower);
        if (a.size() != b.size()) { r.error = "the waist edges do not correspond"; return; }
        for (size_t k = 0; k < a.size(); ++k) { sew(d, *a[k].piece, a[k].name, *b[k].piece, b[k].name); d.seams.back().gather = gathered; }
    };
    auto sewSides = [&](const std::vector<pat::Piece>& front, const std::vector<pat::Piece>& back, const std::vector<std::string>& names) {
        for (const auto& n : names) for (const auto& f : front) for (const auto& b : back) if (hasEdge(f, n) && hasEdge(b, n)) sew(d, f, n, b, n);
    };

    // ---- legs --------------------------------------------------------------------------------------------------------
    std::vector<pat::Piece> legs;   // front left, front right, back left, back right
    if (s.hasLegs()) {
        TrouserStyle st;
        st.waistDrop = L.waistBandY - waistY;
        st.waistEase = s.waistEase; st.hipEase = s.hipEase; st.thighEase = s.legEase;
        if (s.type == "jumpsuit") st.riseBelowCrotch += s.torsoEase;
        st.centreBackRaise = s.seatRise;
        const bool full = s.inseam >= 0.70f;
        st.inseam = full ? 0.0f : s.inseam;
        st.openingEase = full ? 0.0f : s.legEase + 0.04f;
        if (full) {   // the hem ends above the instep and heel, which would catch it in a squat
            st.hemY = std::max(0.10f, L.crotchY - st.riseBelowCrotch - s.inseam);
            st.openingGirth = 0.44f;
            if (s.legShape == "slim") { st.openingGirth = 0.38f; st.kneeMinGirth = 0.55f; }
        }
        const TrouserBlock b = TrouserGarments::block(L, st);
        waistFront = b.upperWidth(true, 0.0f);
        waistBack = b.upperWidth(false, 0.0f);
        for (int back = 0; back < 2; ++back) {
            const bool front = back == 0;
            const float dA = b.riseDepth - (front ? b.crotchCurveHeightFront : b.crotchCurveHeightBack);
            const BezierCubic2D crotch = TrouserPatternGenerator::crotchCurve(b, front);
            auto upper = [&](float x) { return b.upperWidth(front, x); };
            auto leg = [&](float x) { return b.legWidth(front, x); };
            Outline o;   // the wearer's front left (back right): outseam at x = 0, centre seam and inseam at x < 0
            Vec2 c1, c2;
            const float raise = front ? 0.0f : s.seatRise;
            o.start = Vec2(0.0f, 0.0f);
            o.line("Waist", Vec2(-upper(0.0f), raise), s.type == "trousers" && !banded);
            profileControls(upper, -raise, dA, c1, c2);
            o.curve("Centre", c1, c2, Vec2(-upper(dA), -dA));
            o.curve("Crotch", crotch.p1, crotch.p2, Vec2(-leg(b.riseDepth), -b.riseDepth));
            profileControls(leg, b.riseDepth, b.length, c1, c2);
            o.curve("Inseam", c1, c2, Vec2(-leg(b.length), -b.length));
            o.line("Hem", Vec2(0.0f, -b.length));
            o.line("Outseam", Vec2(0.0f, 0.0f));
            for (int right = 0; right < 2; ++right) {
                pat::Piece p = makePiece(d, std::string(front ? "Front " : "Back ") + (right ? "Right Leg" : "Left Leg"), (right == 1) == front ? mirrored(o) : o);
                p.placement.mode = "leg";
                p.placement.side = right ? -1 : 1;
                p.placement.back = !front;
                p.placement.yReference = "absolute";
                p.placement.yOffset = waistY;
                p.placement.rise = b.riseDepth;
                p.placement.legShare = b.legWidth(front, b.riseDepth) / (b.legWidth(true, b.riseDepth) + b.legWidth(false, b.riseDepth));
                legs.push_back(p);
            }
        }
        for (int k : {0, 2}) {
            sew(d, legs[k], "Centre", legs[k + 1], "Centre");
            if (opened(k == 2 ? 1 : 0)) d.seams.back().closure = "zip";
            sew(d, legs[k], "Crotch", legs[k + 1], "Crotch");
        }
        for (int k : {0, 1}) {
            sew(d, legs[k], "Inseam", legs[k + 2], "Inseam");
            sew(d, legs[k], "Outseam", legs[k + 2], "Outseam");
        }
        note("Legs: four panels with shaped front and back crotch curves, crotch point " + cm(st.riseBelowCrotch) + " below the body for room to move, " +
             (full ? "full length" : "inseam " + cm(s.inseam)) + ", " + std::to_string(int(std::lround(100 * s.legEase))) + "% ease at the thigh.");
        if (full && s.legShape == "slim") note("Slim legs: 38 cm at the hem, with room left at the knee and the seat, where the body grows when it bends.");
        if (full && s.legEase < 0.22f && s.fabric != "cotton_jersey")
            note("The legs are cut very close for a cloth that does not stretch: they fit standing, but in a deep squat the cloth is strained beyond the engine's limit. 25% ease at the thigh is about the least that lets a woven leg squat.");
        if (s.seatRise > 0.0f) note("Seat: the back waist rises " + cm(s.seatRise) + " to the centre back, the extra length the seat needs when the hips bend.");
    }

    // ---- skirt -------------------------------------------------------------------------------------------------------
    std::vector<pat::Piece> skirt, skirtFront, skirtBack;
    if (s.hasSkirt()) {
        const float length = s.length > 0.0f ? s.length : 0.55f;
        const float hip = 0.25f * wear(hipGirth, s.hipEase), hem = hip + 0.25f * s.flare, hipDepth = waistY - hipY;
        if (length < hipDepth + 0.05f) { r.error = "the skirt must reach at least " + cm(hipDepth + 0.05f) + " below the waist to cover the hips"; return r; }
        // Panels are sectors: waist and hem curve so that the hem hangs level. phi: the side seam's angle.
        // Gathered: the same skirt cut wider by what the gathers take up.
        const float w0 = waistFront * s.gather, phi = std::atan2(std::max(hem, w0 + 0.01f) - w0, length), rise = 0.5f * w0 * phi;
        const float hemW = std::max(hem, w0 + 0.01f);
        const Vec2 top(w0 + dart, rise), bottom(hemW, rise - length * std::cos(phi));
        const float hipX = std::max(hip, w0 + (hemW - w0) * hipDepth / length);
        const Vec2 hipPoint(hipX, rise - hipDepth);
        const Vec2 low = (bottom - hipPoint) / 3.0f;
        const float curveW = 2.0f * w0 / 3.0f, curveH = 2.0f * hemW / 3.0f;
        Outline o;
        o.start = Vec2(-bottom.x, bottom.y);
        o.curve("Hem", o.start + curveH * Vec2(std::cos(phi), -std::sin(phi)), bottom + curveH * Vec2(-std::cos(phi), -std::sin(phi)), bottom);
        o.line("Side Lower L", hipPoint);
        o.curve("Side Upper L", hipPoint - glm::normalize(low) * (0.4f * hipDepth), top + Vec2(0.45f * (hipX - top.x), -0.35f * hipDepth), top);
        if (dart > 0.0f) waistEdge(o, top.x, top.y, false, dart, rise);
        else o.curve("Waist", top + curveW * Vec2(-std::cos(phi), -std::sin(phi)), Vec2(-top.x, top.y) + curveW * Vec2(std::cos(phi), -std::sin(phi)), Vec2(-top.x, top.y),
                s.type == "skirt" && !banded);
        if (dart > 0.0f && s.type == "skirt" && !banded) for (auto& e : o.edges) if (e.name.rfind("Waist", 0) == 0) e.band = true;
        o.curve("Side Upper R", Vec2(-top.x - 0.45f * (hipX - top.x), top.y - 0.35f * hipDepth),
                Vec2(-hipPoint.x, hipPoint.y) + Vec2(1.0f, -1.0f) * glm::normalize(low) * (0.4f * hipDepth), Vec2(-hipPoint.x, hipPoint.y));
        o.line("Side Lower R", o.start);
        for (int back = 0; back < 2; ++back) {
            auto& group = back ? skirtBack : skirtFront;
            group = panels(back ? "Skirt Back" : "Skirt Front", o, back, "wrap", rise - (s.type == "dress" ? hipDepth : std::min(0.18f, length - 0.06f)));
            if (!r.error.empty()) return r;
            for (auto& p : group) {
                p.placement.mode = "wrap";
                p.placement.back = back == 1;
                p.placement.yReference = "absolute";
                p.placement.yOffset = waistY;
                sewDarts(p);
                skirt.push_back(p);
            }
        }
        // Front and back are the same shape seen from the front, so equal names meet at the same side of the body.
        sewSides(skirtFront, skirtBack, {"Side Upper L", "Side Lower L", "Side Upper R", "Side Lower R"});
        if (s.gather > 1.0f + 1e-4f) { char g[24]; std::snprintf(g, sizeof g, "%.1f", s.gather); note("Gathers: the skirt's waist edge is cut " + std::string(g) + " times as long as the waist and drawn up."); }
        note("Skirt: two panels, " + cm(length) + " from the waist, hip width with " + std::to_string(int(std::lround(100 * s.hipEase))) + "% ease and " +
             cm(s.flare) + " extra girth at the hem; waist and hem are curved so that the hem hangs level.");
    }

    // ---- bodice ------------------------------------------------------------------------------------------------------
    std::vector<pat::Piece> bodice, sleeves, bodiceFront, bodiceBack, bands;
    float neckRingY = 0.0f;
    if (s.hasBodice()) {
        const bool left = s.shoulders == "both" || s.shoulders == "left", right = s.shoulders == "both" || s.shoulders == "right";
        const float chest = 0.25f * wear(L.chestCircumference, s.chestEase);
        const bool anySleeve = s.sleeveLeft != "none" || s.sleeveRight != "none";
        const float armpitY = L.leftShoulder.y - (anySleeve ? 0.18f : 0.16f);
        const float neckHalf = s.neckline == "boat" ? 0.105f : s.neckline == "square" ? 0.09f : s.collar == "stand" ? 0.097f : 0.08f;
        // The seam runs over the top of the shoulder, 8 mm off the skin: front and back each need that much more length. A
        // single shoulder carries the whole garment and is cut a little higher again.
        const float lift = left != right ? 0.028f : 0.015f;
        const float neckY = L.neckBaseY + 0.015f + lift;
        neckRingY = neckY - 0.02f - lift;
        const Vec2 tip(L.leftShoulder.x + 0.035f, L.leftShoulder.y + L.upperArmRadius + 0.012f + lift);   // of a full shoulder
        auto onShoulder = [&](float x) { return Vec2(x, neckY + (tip.y - neckY) * std::clamp((x - 0.075f) / (tip.x - 0.075f), 0.0f, 1.0f)); };
        const Vec2 neckL = onShoulder(neckHalf);
        float hemY = waistY;
        if (s.type == "top") hemY = waistY - (s.length > 0.0f ? s.length : 0.20f);
        const float usual = s.neckline == "crew" ? (s.collar == "stand" ? 0.045f : 0.07f) : s.neckline == "scoop" ? 0.12f : s.neckline == "v" ? 0.16f : s.neckline == "boat" ? 0.04f : 0.12f;
        const float depth = s.neckDepth > 0.0f ? s.neckDepth : usual;
        const auto shoulderPoint = [&](const std::string& sleeve) { return sleeve != "none" ? tip : onShoulder(std::min(tip.x, neckHalf + s.strapWidth)); };

        // Length over the bust and the shoulder blades: from the shoulder (without one: the top edge) to the waist the cloth
        // runs over the fullest point, taut like a tape, not straight down. The front and the back are that much longer at the
        // centre than at the side seams; cut level, the waist seam is pulled up and the sides stand out under the arms.
        float toBust = 0.0f;   // of the front: from the top of the bodice to the bust point, over the body
        auto over = [&](bool back) {
            auto z = [&](float y) { return (back ? -1.0f : 1.0f) * L.trunk.sample(L.trunk.cz, y) + L.trunk.sample(L.trunk.halfZ, y); };
            const bool hung = left || right;
            const float topY = hung ? neckL.y - lift : armpitY;
            const Vec2 from(0.0f, hung ? (back ? -1.0f : 1.0f) * L.leftShoulder.z : z(armpitY));   // (down, out of the body)
            std::vector<Vec2> tape{from};
            for (float y = std::min(topY - 0.04f, L.trunk.topY); y > waistY - 0.005f; y -= 0.01f) {
                const Vec2 q(topY - y, z(y));
                while (tape.size() > 1) {   // the outer hull: a taut tape bridges the hollows
                    const Vec2 a = tape[tape.size() - 2], b = tape.back();
                    if ((b.x - a.x) * (q.y - a.y) - (b.y - a.y) * (q.x - a.x) < 0.0f) break;
                    tape.pop_back();
                }
                tape.push_back(q);
            }
            float length = 0.0f;
            for (size_t k = 1; k < tape.size(); ++k) {
                const float part = glm::length(tape[k] - tape[k - 1]), bust = topY - L.bustPoint.y;
                if (!back) toBust += part * std::clamp((bust - tape[k - 1].x) / std::max(tape[k].x - tape[k - 1].x, 1e-6f), 0.0f, 1.0f);
                length += part;
            }
            return std::clamp(length - (tape.back().x - tape.front().x), 0.0f, 0.10f);
        };
        const float overFront = over(false), overBack = over(true);
        // Laid out for sewing, the skirt lies below the bodice's lowest point; above it the waist seam would start folded under.
        if (s.type == "dress") for (auto* group : {&skirt, &skirtFront, &skirtBack}) for (auto& p : *group) p.placement.yOffset -= p.placement.back ? overBack : overFront;
        // Bust dart: the extra length of the front is needed over the bust, not along the centre only. A wedge from the side
        // seam towards the bust gives it there: below the dart the front is cut lower by the wedge, and the sewn side seam is
        // as long as the back's. What the dart does not take stays in the curve of the waist edge.
        const float bustSpare = 0.02f;   // the dart ends this far from the bust point
        float bust = s.bustDart == "side" ? overFront : s.bustDart == "auto" && s.fabric != "cotton_jersey" && overFront > 0.02f ? overFront : 0.0f;
        bust = std::min(bust, 0.045f);
        const float bustTop = (left || right ? neckL.y : armpitY) - toBust;                          // height of the bust on the pattern
        const float bustAt = std::min(bustTop + 0.5f * bust, armpitY - 0.035f);   // of the dart's upper leg at the seam; below the armhole the dart slants up
        const float bustTipX = L.bustPoint.x + bustSpare;
        if (bust < 0.008f || bustAt < hemY + 0.05f) {
            if (s.bustDart == "side") note("No bust dart was cut: the front needs only " + cm(overFront) + " of extra length over the bust.");
            bust = 0.0f;
        } else note("Bust darts: " + cm(bust) + " deep, from the side seams to " + cm(bustSpare) + " beside the bust. They give the front its length over the bust, where the body needs it.");
        for (int back = 0; back < 2; ++back) {
            const float drop = back ? 0.0f : bust;   // the front below its darts lies this much lower
            const float waist = (back ? waistBack : waistFront) + dart, sag = (back ? overBack : overFront) - drop;
            const float baseY = hemY - drop;
            const float neckLow = neckY - lift - (back ? std::min(depth, s.neckline == "boat" ? 0.03f : 0.025f) : depth);
            Outline o;
            // Hem or waist seam.
            float bottomX = waist;
            if (s.type == "top") {
                float g = 0.0f;
                for (float y = std::max(hemY, L.crotchY + 0.02f); y <= waistY; y += 0.01f) g = std::max(g, L.trunk.girthAt(y));
                bottomX = std::max(waist, 0.25f * wear(g, s.hipEase));
            }
            o.start = Vec2(-bottomX, baseY);
            if (dart > 0.0f) waistEdge(o, bottomX, baseY, true, dart, sag);
            else if (s.type == "jumpsuit" && !opened(back)) { o.line("Waist R", Vec2(0.0f, baseY - sag)); o.line("Waist L", Vec2(bottomX, baseY)); }
            else o.curve(s.type == "top" ? "Hem" : "Waist", Vec2(-bottomX / 3.0f, baseY - sag * 4.0f / 3.0f), Vec2(bottomX / 3.0f, baseY - sag * 4.0f / 3.0f), Vec2(bottomX, baseY));
            // Without a sleeve nothing fills the cloth beside the bust: the side seam narrows above it, towards the armhole.
            const bool bare = !anySleeve && (left || right);
            // Without shoulders the top edge holds the garment up: it has the girth of the body right there.
            const Vec2 pit(left || right ? chest - (bare ? 0.018f : 0.0f) : 0.25f * wear(L.trunk.girthAt(armpitY), s.chestEase), armpitY);
            // The side seam from a (waist) to z (armhole), in two edges when the front has a bust dart; the back is cut at the
            // same height so that equal lengths meet.
            auto sideEdge = [&](const char* side, float sgn, bool up, const Vec2& a, const Vec2& c1, const Vec2& c2, const Vec2& z) {
                const std::string name = std::string("Side ") + side, top = "Side Top " + std::string(side), wedge = "Bust Dart " + std::string(side);
                if (bust <= 0.0f) { if (up) o.curve(name.c_str(), c1, c2, z); else o.curve(name.c_str(), c2, c1, a); return; }
                const BezierCubic2D q(a, c1, c2, z);
                float lo = 0.0f, hi = 1.0f;
                for (int k = 0; k < 40; ++k) { const float m = 0.5f * (lo + hi); if (q.evaluate(m).y < bustAt) lo = m; else hi = m; }
                const float t = 0.5f * (lo + hi);
                const Vec2 q0 = a + (c1 - a) * t, q1 = c1 + (c2 - c1) * t, q2 = c2 + (z - c2) * t, r0 = q0 + (q1 - q0) * t, r1 = q1 + (q2 - q1) * t, at = r0 + (r1 - r0) * t;
                const Vec2 tip(sgn * bustTipX, std::max(at.y - 0.5f * drop, bustTop));
                // Both legs of the dart are equally long: a slanting dart has its upper end a little further out (its lower end
                // further in would take the width away beside the bust).
                const Vec2 straight(0.0f, -drop);
                const float leg = std::max(glm::length(at - tip), glm::length(at + straight - tip));
                auto level = [&](float y) { return sgn * std::sqrt(std::max(leg * leg - y * y, 1e-6f)) + tip.x - at.x; };
                const Vec2 upper(level(at.y - tip.y), 0.0f), down(level(at.y - drop - tip.y), -drop);
                if (up) {
                    o.curve(name.c_str(), q0 + straight, r0 + down, at + down);
                    if (drop > 0.0f) { o.line((wedge + " a").c_str(), tip); o.line((wedge + " b").c_str(), at + upper); }
                    o.curve(top.c_str(), r1 + upper, q2, z);
                } else {
                    o.curve(top.c_str(), q2, r1 + upper, at + upper);
                    if (drop > 0.0f) { o.line((wedge + " b").c_str(), tip); o.line((wedge + " a").c_str(), at + down); }
                    o.curve(name.c_str(), r0 + down, q0 + straight, a + straight);
                }
            };
            auto sideCurve = [&](const char* name, float sgn, bool up) {
                const Vec2 a(sgn * bottomX, hemY), z(sgn * pit.x, pit.y);
                if (s.type != "top") {
                    // The seam follows the body: at a third and two thirds of its height the panel has the girth measured there
                    // plus the ease (and what a waist dart still takes in), so no width is left to stand out under the arm.
                    const float h = pit.y - hemY;
                    auto wide = [&](float u) {
                        const float y = hemY + u * h, ease = s.waistEase + (s.chestEase - s.waistEase) * u;
                        return 0.25f * wear(L.trunk.girthAt(y), ease) + dart * std::max(0.0f, 1.0f - u * h / dartUp);
                    };
                    const float w1 = wide(1.0f / 3.0f), w2 = wide(2.0f / 3.0f);
                    const Vec2 low(sgn * (-5.0f * bottomX + 18.0f * w1 - 9.0f * w2 + 2.0f * pit.x) / 6.0f, hemY + h / 3.0f);
                    const Vec2 full(sgn * (2.0f * bottomX - 9.0f * w1 + 18.0f * w2 - 5.0f * pit.x) / 6.0f, hemY + 2.0f * h / 3.0f);
                    sideEdge(name, sgn, up, a, low, full, z);
                    return;
                }
                const float inner = std::min({waist, bottomX, chest});   // drawn in towards the waist
                const Vec2 ca(sgn * inner, hemY + 0.45f * (pit.y - hemY)), cz(sgn * inner, hemY + 0.70f * (pit.y - hemY));
                sideEdge(name, sgn, up, a, ca, cz, z);
            };
            sideCurve("L", 1.0f, true);
            // Top edge, from the left armpit over to the right one.
            auto armscye = [&](const char* name, float sgn, const std::string& sleeve, bool up) {
                const Vec2 a(sgn * pit.x, pit.y), q = shoulderPoint(sleeve), z(sgn * q.x, q.y);
                const float inward = std::min(pit.x, q.x) - (sleeve != "none" ? 0.025f : 0.005f);
                const Vec2 c1(sgn * inward, pit.y + (sleeve != "none" ? 0.03f : 0.012f)), c2(sgn * inward, q.y - 0.09f);
                if (up) o.curve(name, c1, c2, z); else o.curve(name, c2, c1, a);
            };
            const Vec2 neckR(-neckL.x, neckL.y);
            if (left) { armscye("Armscye L", 1.0f, s.sleeveLeft, true); o.line("Shoulder L", neckL); }
            if (left && right) {
                if (s.neckline == "v" && !back) { o.line("Neckline L", Vec2(0.0f, neckLow)); o.line("Neckline R", neckR); }
                else if (s.neckline == "square" && !back) {
                    const float x = neckL.x - 0.004f;
                    o.line("Neckline L", Vec2(x, neckLow)); o.line("Neckline", Vec2(-x, neckLow)); o.line("Neckline R", neckR);
                } else {   // the Bezier's middle lies 3/4 of the way to its control points
                    const float c = neckL.y - (neckL.y - neckLow) / 0.75f;
                    o.curve("Neckline", Vec2(0.62f * neckL.x, c), Vec2(-0.62f * neckL.x, c), neckR);
                }
            } else if (left) {
                o.curve("Neckline", Vec2(0.45f * neckL.x, neckL.y - 0.55f * (neckL.y - armpitY)), Vec2(-0.45f * pit.x, armpitY + 0.035f), Vec2(-pit.x, pit.y));
            } else if (right) {
                o.curve("Neckline", Vec2(0.45f * pit.x, armpitY + 0.035f), Vec2(-0.45f * neckL.x, neckL.y - 0.55f * (neckL.y - armpitY)), neckR);
            } else {
                const float raise = back ? 0.0f : 0.03f;
                o.curve("Top Edge", Vec2(0.45f * pit.x, pit.y + raise), Vec2(-0.45f * pit.x, pit.y + raise), Vec2(-pit.x, pit.y), true);
            }
            if (right) {
                const Vec2 q = shoulderPoint(s.sleeveRight);
                o.line("Shoulder R", Vec2(-q.x, q.y));
                armscye("Armscye R", -1.0f, s.sleeveRight, false);
            }
            sideCurve("R", -1.0f, false);
            auto& group = back ? bodiceBack : bodiceFront;
            group = panels(back ? "Bodice Back" : "Bodice Front", o, back, left || right ? "plane" : "wrap", s.type == "top" ? -1.0f : hemY);
            if (!r.error.empty()) return r;
            for (auto& p : group) {
            pat::Placement& pl = p.placement;
            pl.yReference = "absolute";
            pl.yOffset = 0.0f;
            pl.back = back == 1;
            if (!left && !right) {
                pl.mode = "wrap";
            } else {   // the T-shirt's curved planes, clear of the arms
                const float arm = L.upperArmRadius + 0.05f;
                pl.mode = "plane";
                pl.curveLimitX = pit.x;
                pl.zCenter = back ? L.torsoBackZ - 0.05f : L.torsoFrontZ + 0.05f;
                const float drop = back ? (L.armCenterZ - arm) - pl.zCenter : pl.zCenter - (L.armCenterZ + arm);
                pl.curvature = std::max(0.0f, drop / (pit.x * pit.x));
            }
            sewDarts(p);
            bodice.push_back(p);
            }
        }
        sewSides(bodiceFront, bodiceBack, {"Side L", "Side R", "Side Top L", "Side Top R", "Shoulder L", "Shoulder R"});
        // The piece of the front or back that has a given edge (an opened panel is two pieces).
        auto with = [&](const std::vector<pat::Piece>& group, const std::string& edge) -> const pat::Piece& {
            for (const auto& p : group) if (hasEdge(p, edge)) return p;
            return group.front();
        };
        note("Length over the body: the front is " + cm(overFront) + " and the back " + cm(overBack) + " longer at the centre than at the side seams, measured over the bust and the shoulder blades.");
        note("Bodice: chest " + cm(L.chestCircumference) + " with " + std::to_string(int(std::lround(100 * s.chestEase))) + "% ease; " +
             (left && right ? s.neckline + " neckline " + cm(depth) + " deep"
              : left ? "one shoulder (the wearer's left), the top edge runs to the right underarm"
              : right ? "one shoulder (the wearer's right), the top edge runs to the left underarm"
                      : "strapless: the top edge is held to the body like an elastic band") + ".");

        for (int k = 0; k < 2; ++k) {
            const float side = k == 0 ? 1.0f : -1.0f;
            const std::string& kind = k == 0 ? s.sleeveLeft : s.sleeveRight;
            if (kind == "none") continue;
            const float upperArm = glm::length(L.leftElbow - L.leftShoulder), foreArm = glm::length(L.leftWrist - L.leftElbow);
            const float whole = kind == "cap" ? 0.04f : kind == "short" ? 0.14f : kind == "elbow" ? upperArm - 0.09f : upperArm + foreArm - 0.13f;
            const float width = 2.0f * pi * L.upperArmRadius * 1.25f, half = 0.5f * width;
            const bool cuffed = s.cuffs == "band";
            const float cuffHalf = half * (kind == "long" ? 0.78f : kind == "elbow" ? 0.94f : 1.0f), cuffHeight = kind == "long" ? 0.05f : 0.025f;
            const float under = cuffed ? std::max(0.02f, whole - cuffHeight) : whole;   // the cuff is part of the sleeve's length
            const float hemHalf = cuffed ? 1.30f * cuffHalf : half * (kind == "long" ? 0.68f : kind == "elbow" ? 0.90f : 0.94f);
            const std::string arm = k == 0 ? "Armscye L" : "Armscye R";
            const pat::Piece &armFront = with(bodiceFront, arm), &armBack = with(bodiceBack, arm);
            const float target = 0.5f * (lengthOf(armFront, arm) + lengthOf(armBack, arm)) * 1.04f;
            const float cap = SetInSleeveTeePatternGenerator::solveCapHeight(half, target);
            Outline o;   // left sleeve: cap front at +x
            o.start = Vec2(-hemHalf, -under);
            o.line("Sleeve Hem", Vec2(hemHalf, -under));
            o.line("Underarm Front", Vec2(half, 0.0f));
            o.curve("Cap Front", Vec2(0.55f * half, 0.15f * cap), Vec2(0.30f * half, cap), Vec2(0.0f, cap));
            o.curve("Cap Back", Vec2(-0.30f * half, cap), Vec2(-0.55f * half, 0.15f * cap), Vec2(-half, 0.0f));
            o.line("Underarm Back", o.start);
            pat::Piece p = makePiece(d, k == 0 ? "Left Sleeve" : "Right Sleeve", k == 0 ? o : mirrored(o));
            p.placement.mode = "sleeve";
            p.placement.side = k == 0 ? 1 : -1;
            p.placement.capHeight = cap;
            p.placement.radius = std::max(L.upperArmRadius + 0.025f, width / (2.0f * pi));
            sew(d, armFront, arm, p, "Cap Front");
            sew(d, armBack, arm, p, "Cap Back");
            sew(d, p, "Underarm Front", p, "Underarm Back");
            sleeves.push_back(p);
            if (cuffed) {   // in the sleeve's own frame, so that it is arranged at the end of it
                Outline c;
                c.start = Vec2(-cuffHalf, -under - cuffHeight);
                c.line("Cuff Edge", Vec2(cuffHalf, -under - cuffHeight));
                c.line("Cuff End Front", Vec2(cuffHalf, -under));
                c.line("Cuff Top", Vec2(-cuffHalf, -under));
                c.line("Cuff End Back", c.start);
                pat::Piece q = makePiece(d, k == 0 ? "Left Cuff" : "Right Cuff", k == 0 ? c : mirrored(c));
                q.placement = p.placement;
                q.placement.radius = std::max(L.upperArmRadius + 0.012f, cuffHalf / pi);
                q.layers = 2;
                q.grainStart = Vec2(-0.6f * cuffHalf, -under - 0.5f * cuffHeight); q.grainEnd = Vec2(0.6f * cuffHalf, -under - 0.5f * cuffHeight);
                sew(d, p, "Sleeve Hem", q, "Cuff Top");
                d.seams.back().gather = true;
                sew(d, q, "Cuff End Front", q, "Cuff End Back");
                bands.push_back(q);
                note(std::string(side > 0 ? "Left" : "Right") + " cuff: a double band " + cm(2.0f * cuffHalf) + " round and " + cm(cuffHeight) + " deep; the sleeve is gathered into it.");
            }
            note(std::string(side > 0 ? "Left" : "Right") + " sleeve: set in, " + kind + ", cap height " + cm(cap) + " solved so that the cap is 4% longer than its armhole.");
        }
        if (!skirt.empty()) {
            sewWaist(bodiceFront, skirtFront, s.gather > 1.0f + 1e-4f);
            sewWaist(bodiceBack, skirtBack, s.gather > 1.0f + 1e-4f);
            if (!r.error.empty()) return r;
            note("Waist seam at the natural waist (" + cm(waistY) + " above the floor).");
        }
        if (!legs.empty()) {
            sew(d, with(bodiceFront, "Waist L"), "Waist L", legs[0], "Waist"); sew(d, with(bodiceFront, "Waist R"), "Waist R", legs[1], "Waist");
            sew(d, with(bodiceBack, "Waist L"), "Waist L", legs[2], "Waist"); sew(d, with(bodiceBack, "Waist R"), "Waist R", legs[3], "Waist");
            note("Waist seam at the natural waist joins the bodice and all four legs into one garment.");
        }
    } else if (!banded) {
        note("Held at the waist: the waist edge follows the body like an elastic band.");
    }

    // ---- waistband ---------------------------------------------------------------------------------------------------
    if (banded) {
        for (int back = 0; back < 2; ++back) {
            const float w = back ? waistBack : waistFront, raise = back && s.hasLegs() ? s.seatRise : 0.0f;
            Outline o;   // front or back half of the band; the back one follows the rise of the seat
            o.start = Vec2(-w, 0.0f);
            if (dart > 0.0f) {   // one stretch of the band for each stretch of the darted waist edge
                const float x = 0.5f * (w + dart) - 0.5f * dart;
                o.line("Waist R2", Vec2(-x, 0.0f)); o.line("Waist M", Vec2(x, 0.0f)); o.line("Waist L2", Vec2(w, 0.0f));
            } else if (s.hasLegs() && !opened(back)) { o.line("Waist R", Vec2(0.0f, raise)); o.line("Waist L", Vec2(w, 0.0f)); }
            else if (s.hasLegs()) { o.line("Waist R", Vec2(0.0f, raise)); o.line("Waist L", Vec2(w, 0.0f)); }
            else o.line("Waist", Vec2(w, 0.0f));
            o.line("Band End L", Vec2(w, bandHeight));
            if (raise > 0.0f || opened(back)) { o.line("Band Top L", Vec2(0.0f, raise + bandHeight), true); o.line("Band Top R", Vec2(-w, bandHeight), true); }
            else o.line("Band Top", Vec2(-w, bandHeight), true);
            o.line("Band End R", o.start);
            std::vector<pat::Piece> group = panels(back ? "Waistband Back" : "Waistband Front", o, back, "wrap", -1.0f);
            if (!r.error.empty()) return r;
            for (auto& p : group) {
                p.layers = 2;
                p.placement.mode = "wrap";
                p.placement.back = back == 1;
                p.placement.yReference = "absolute";
                p.placement.yOffset = waistY;
                bands.push_back(p);
            }
        }
        std::vector<pat::Piece> front, back;
        for (const auto& p : bands) (p.placement.back ? back : front).push_back(p);
        sewSides(front, back, {"Band End L", "Band End R"});
        if (s.hasLegs()) {
            auto side = [&](const std::vector<pat::Piece>& group, const std::string& e) -> const pat::Piece& { for (const auto& p : group) if (hasEdge(p, e)) return p; return group.front(); };
            sew(d, side(front, "Waist L"), "Waist L", legs[0], "Waist"); sew(d, side(front, "Waist R"), "Waist R", legs[1], "Waist");
            sew(d, side(back, "Waist L"), "Waist L", legs[2], "Waist"); sew(d, side(back, "Waist R"), "Waist R", legs[3], "Waist");
        } else {
            sewWaist(front, skirtFront, s.gather > 1.0f + 1e-4f);
            sewWaist(back, skirtBack, s.gather > 1.0f + 1e-4f);
            if (!r.error.empty()) return r;
        }
        note("Waistband: " + cm(bandHeight) + " deep, cut double, " + cm(2.0f * (waistFront + waistBack)) + " round; its top edge is held at the waist.");
    }

    // ---- stand collar ------------------------------------------------------------------------------------------------
    if (s.collar == "stand") {
        // A ring around the neck, one piece for each neckline edge, in the order they lie around it.
        const float height = 0.03f;
        struct Part { const pat::Piece* body; std::string edge; float length; bool back; int half; };
        std::vector<Part> ring;
        float round = 0.0f;
        for (int back = 0; back < 2; ++back)
            for (const auto& b : back ? bodiceBack : bodiceFront)
                for (size_t k = 0; k < b.edges.size(); ++k)
                    if (b.edges[k].name.rfind("Neckline", 0) == 0) {
                        const float x = pat::edgePoint(b, k, 0.5f).x;
                        ring.push_back({&b, b.edges[k].name, pat::edgeLength(b, k), back == 1, x > 0.005f ? 1 : x < -0.005f ? -1 : 0});
                        round += ring.back().length;
                    }
        const float radius = round / (2.0f * pi);
        std::vector<pat::Piece> collar;
        for (const Part& c : ring) {
            Outline o;
            o.start = Vec2(-0.5f * c.length, 0.0f);
            o.line("Collar Seam", Vec2(0.5f * c.length, 0.0f));
            o.line("Collar End B", Vec2(0.49f * c.length, height));
            o.line("Collar Edge", Vec2(-0.49f * c.length, height));
            o.line("Collar End A", o.start);
            pat::Piece p = makePiece(d, std::string("Collar ") + (c.back ? "Back" : "Front") + (c.half > 0 ? " Left" : c.half < 0 ? " Right" : ""), o);
            p.layers = 2;
            const float turn = static_cast<float>(c.half) * 0.5f * c.length / radius * 180.0f / pi;   // a half lies beside the centre
            p.placement.mode = "cone";
            p.placement.radius = std::max(0.05f, radius);
            p.placement.angleDeg = c.back ? 180.0f - turn : turn;
            p.placement.autoCenter = false;
            p.placement.centerX = 0.0f;
            p.placement.centerZ = L.leftShoulder.z;
            p.placement.yReference = "absolute";
            p.placement.yOffset = neckRingY;
            sew(d, *c.body, c.edge, p, "Collar Seam");
            collar.push_back(p);
        }
        // Neighbours around the neck: the ends that face each other. x of a piece grows with the angle.
        std::vector<size_t> order(collar.size());
        for (size_t k = 0; k < order.size(); ++k) order[k] = k;
        auto angle = [&](size_t k) { return std::fmod(collar[k].placement.angleDeg + 360.0f + 0.01f, 360.0f); };
        std::sort(order.begin(), order.end(), [&](size_t a, size_t b) { return angle(a) < angle(b); });
        for (size_t k = 0; k < order.size(); ++k) {
            const pat::Piece &a = collar[order[k]], &b = collar[order[(k + 1) % order.size()]];
            sew(d, a, "Collar End B", b, "Collar End A");
            const bool sameSide = a.placement.back == b.placement.back && ring[order[k]].back == ring[order[(k + 1) % order.size()]].back;
            if (sameSide) d.seams.back().closure = "zip";
        }
        for (const auto& p : collar) bands.push_back(p);
        note("Stand collar: a double band " + cm(height) + " high round the neckline (" + cm(round) + ").");
    }

    // Getting into it: the smallest girth of a one-piece garment has to pass the largest girth of the body above or below it.
    if ((s.type == "dress" || s.type == "jumpsuit") && s.closure == "none") {
        const float narrow = 2.0f * (waistFront + waistBack), wide = std::max(L.chestCircumference, hipGirth), give = wide / narrow - 1.0f;
        if (give > 0.03f) note("No opening: the waist is " + cm(narrow) + " round and has to pass " + cm(wide) + " of body, so the cloth would have to stretch by " +
                               std::to_string(int(std::lround(100 * give))) + "% to put it on. A woven cloth does not: choose a zip.");
    }

    // Raw neck and armhole edges are finished with a facing, except where a collar or sleeve is sewn on, and on knits.
    if (s.hasBodice() && s.fabric != "cotton_jersey") {
        std::set<std::pair<uint64_t, uint64_t>> sewn;
        for (const auto& x : d.seams) { sewn.insert({x.a.piece, x.a.edge}); sewn.insert({x.b.piece, x.b.edge}); }
        bool any = false;
        for (auto& p : bodice)
            for (auto& e : p.edges)
                if ((e.name.rfind("Neckline", 0) == 0 || e.name.rfind("Armscye", 0) == 0 || e.name.rfind("Top Edge", 0) == 0) && !sewn.count({p.id, e.id})) e.faced = any = true;
        if (any) note("Facings: a second layer of cloth, " + cm(pat::kFacingWidth) + " deep, along the open neck and armhole edges keeps them from stretching and folding.");
    }

    for (auto* group : {&skirt, &legs}) for (auto& p : *group) r.bottomPieces.push_back(p.id);
    for (auto* group : {&bodice, &sleeves, &bands, &skirt, &legs}) for (auto& p : *group) d.pieces.push_back(p);
    const bool sleeved = s.hasBodice() && (s.sleeveLeft != "none" || s.sleeveRight != "none");   // sleeves are placed on lowered arms
    d.fitPose = s.hasLegs() ? (sleeved ? "a_pose+trouser_fit" : "trouser_fit") : s.hasBodice() ? "a_pose" : "bind";
    r.ok = true;
    return r;
}

} // namespace clo3d::compose
