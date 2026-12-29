#pragma once
// Editable pattern model (2026-12-04; docs/engineering/UNIFIED_PATTERN_DESIGN_ARCHITECTURE.md).
//
// The authoritative, persistent representation of a free-form (non-generator) garment pattern inside a
// GarmentDocument (garmentKind "pattern"). One representation serves the desktop pattern editor, the engine CLI and the
// agent tools; all edits go through PatternCommands.h.
//
//   piece    closed outline of vertices (stable ids); edge k runs from vertex k to vertex k+1 (mod n), straight or
//            cubic Bezier (two absolute control points); per edge: name, seam allowance, notches, band flag
//   seam     (piece, edge) <-> (piece, edge); the sewing DIRECTION is chosen by SewnGarmentBuilder (smaller summed 3D
//            distance in the arrangement), as for every registered garment
//   line     internal construction line (dart, fold, marking): drawn and persisted, NOT simulated
//   placement  how the flat piece is arranged around the avatar before simulation (serializable; cone = cylinder with
//            optional flare, around the body axis; plane = the curved plane of PanelArrangement; sleeve = around the arm;
//            leg = trouser panel around trunk and leg, the wrap of TrouserGarments; wrap = a front or back panel laid
//            around the measured trunk, from side seam to side seam)
//
// Pattern coordinates are metres, x to the right, y up; a piece's top is usually at y = 0 (waist reference).
// toGarment() produces the same clo3d::Garment + PanelArrangement types the registered generators produce, so the
// existing SewnGarmentBuilder, GarmentSimulation and fitting code build and simulate it unchanged.
#include "../avatar/BodyLandmarks.h"
#include "../avatar/ProceduralClips.h"
#include "../garment/Garment.h"
#include "../garment/SewnGarmentBuilder.h"
#include "../geometry/Curve2D.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace clo3d::pat {

struct Vertex { uint64_t id = 0; Vec2 p{0.0f}; };

struct EdgeData {
    uint64_t id = 0;
    std::string name;
    bool curved = false;
    Vec2 c1{0.0f}, c2{0.0f};          // cubic control points (absolute pattern coordinates), when curved
    float seamAllowanceMm = 10.0f;
    std::vector<float> notches;       // positions along the edge, (0, 1)
    bool band = false;                // bound to the body during the fit (an elastic band / waistband)
    bool faced = false;               // a facing: a second layer of the cloth, kFacingWidth deep, along this edge
};
inline constexpr float kFacingWidth = 0.04f;

struct InternalLine { uint64_t id = 0; std::string type = "dart"; std::vector<Vec2> points; };

struct Placement {
    std::string mode = "cone";        // "cone" | "plane" | "sleeve" | "leg" | "wrap"
    // cone: the piece is wrapped around a vertical axis; x (relative to the piece's horizontal centre) becomes arc
    // length at radius r(y) = radius + flare * max(0, -y); angleDeg = where the piece's centre faces (0 = front, +z).
    float radius = 0.18f, flare = 0.0f, angleDeg = 0.0f;
    bool autoCenter = true;           // axis through the body's waist centre (landmarks); else (centerX, centerZ)
    float centerX = 0.0f, centerZ = 0.0f;
    std::string yReference = "waist"; // "waist": y = 0 at the waistband height (landmarks); "absolute": world y
    float yOffset = 0.0f;
    // plane: PanelArrangement curved plane (absolute world values)
    float zCenter = 0.12f, curvature = 0.0f, curveLimitX = 1.0f;
    bool back = false;
    // sleeve: wrapped with `radius` around the upper arm of `side`; pattern y = capHeight sits at the shoulder joint and y
    // decreases along the arm. The arm is that of the fitting pose (A-pose, or the bind pose's horizontal arm).
    // leg: one of four trouser panels (`side`, `back`): x from the outseam to the centre seam / inseam wraps the trunk down
    // to `rise` below the waist reference and the leg below it, in the trouser fitting pose. Widths follow the outline.
    int side = 1;                     // +1 the wearer's left, -1 the right
    float capHeight = 0.0f;
    float rise = 0.27f, legShare = 0.5f, clearance = 0.02f;   // legShare: this panel's part of the leg girth
    // wrap: the piece is one half of a panel cut open at x = 0 (a centre-front or centre-back opening); it is arranged as
    // that half of the whole panel.
    bool half = false;
};

struct Piece {
    uint64_t id = 0;
    std::string name;
    std::vector<Vertex> vertices;
    std::vector<EdgeData> edges;      // edges[k]: vertices[k] -> vertices[(k + 1) % n]
    std::vector<InternalLine> lines;
    Vec2 grainStart{0.0f, -0.1f}, grainEnd{0.0f, 0.1f};
    std::string fabricId;             // fabric library id; empty = the document's default fabric
    // Layers of cloth the piece is made of (a waistband, cuff or collar is cut double). Simulated as one sheet with the
    // mass, stretch and bending stiffness of that many loose layers; interfacing and quilting are not modelled.
    int layers = 1;
    Placement placement;
};

struct SeamEnd { uint64_t piece = 0, edge = 0; };
// ply: sews one more layer onto an edge that another seam already joins (a strap or an overlay caught in a seam). An edge
// takes part in at most one ordinary seam; every further seam on it has to say that it adds a ply.
// gather: the longer edge is drawn up to the length of the shorter one along the stitch line; its cloth keeps its width and
// folds. Without it an edge can only be eased in by a few per cent.
// closure "zip": the seam is a zip fastener. It is simulated closed, as any other seam; it is what lets the garment be put on.
struct SeamData { uint64_t id = 0; SeamEnd a, b; bool ply = false, gather = false; std::string closure; };
constexpr float kMaxGather = 2.5f;    // longer edge / shorter edge

struct PatternData {
    std::vector<Piece> pieces;
    std::vector<SeamData> seams;
    uint64_t nextId = 1;
    std::string fitPose = "bind";     // "bind" | "a_pose" | "trouser_fit" | "a_pose+trouser_fit"
    // The design the pieces were drafted from (GarmentComposer.h), null for hand-drafted patterns. The pieces are the
    // garment; this only lets a design be adjusted and drafted again. "edited": true once a piece or seam was changed by hand.
    nlohmann::json design;
    uint64_t allocId() { return nextId++; }
};

// ---- lookup -------------------------------------------------------------------------------------------------------
inline Piece* findPiece(PatternData& d, uint64_t id) { for (auto& p : d.pieces) if (p.id == id) return &p; return nullptr; }
inline const Piece* findPiece(const PatternData& d, uint64_t id) { for (auto& p : d.pieces) if (p.id == id) return &p; return nullptr; }
inline int edgeIndex(const Piece& p, uint64_t edgeId) { for (size_t k = 0; k < p.edges.size(); ++k) if (p.edges[k].id == edgeId) return static_cast<int>(k); return -1; }
inline int vertexIndex(const Piece& p, uint64_t vid) { for (size_t k = 0; k < p.vertices.size(); ++k) if (p.vertices[k].id == vid) return static_cast<int>(k); return -1; }

// ---- geometry -----------------------------------------------------------------------------------------------------
inline std::shared_ptr<Curve2D> edgeCurve(const Piece& p, size_t k) {
    const Vec2 a = p.vertices[k].p, b = p.vertices[(k + 1) % p.vertices.size()].p;
    const EdgeData& e = p.edges[k];
    if (e.curved) return std::make_shared<BezierCubic2D>(a, e.c1, e.c2, b);
    return std::make_shared<LineSegment2D>(a, b);
}
// Accurate arc length (dense sampling; Curve2D::length of the Bezier uses only 10 segments).
inline float edgeLength(const Piece& p, size_t k) {
    const auto c = edgeCurve(p, k);
    if (!p.edges[k].curved) return c->length();
    float L = 0.0f;
    Vec2 prev = c->evaluate(0.0f);
    for (int i = 1; i <= 128; ++i) { const Vec2 q = c->evaluate(i / 128.0f); L += glm::length(q - prev); prev = q; }
    return L;
}
inline Vec2 edgePoint(const Piece& p, size_t k, float t) { return edgeCurve(p, k)->evaluate(std::clamp(t, 0.0f, 1.0f)); }
// Closed outline sampled along every edge (curved edges 24 segments), first point not repeated.
inline std::vector<Vec2> outline(const Piece& p) {
    std::vector<Vec2> out;
    for (size_t k = 0; k < p.edges.size() && k < p.vertices.size(); ++k) {
        const auto c = edgeCurve(p, k);
        const int n = p.edges[k].curved ? 24 : 1;
        for (int i = 0; i < n; ++i) out.push_back(c->evaluate(static_cast<float>(i) / n));
    }
    return out;
}
inline double signedArea(const std::vector<Vec2>& poly) {
    double a = 0.0;
    for (size_t i = 0, j = poly.size() - 1; i < poly.size(); j = i++) a += double(poly[j].x) * poly[i].y - double(poly[i].x) * poly[j].y;
    return 0.5 * a;
}
inline Vec2 bboxCenter(const Piece& p) {
    Vec2 lo(1e30f), hi(-1e30f);
    for (const Vec2& q : outline(p)) { lo = glm::min(lo, q); hi = glm::max(hi, q); }
    return 0.5f * (lo + hi);
}
inline bool segmentsCross(const Vec2& a, const Vec2& b, const Vec2& c, const Vec2& d) {
    auto orient = [](const Vec2& p, const Vec2& q, const Vec2& r) { return double(q.x - p.x) * (r.y - p.y) - double(q.y - p.y) * (r.x - p.x); };
    const double o1 = orient(a, b, c), o2 = orient(a, b, d), o3 = orient(c, d, a), o4 = orient(c, d, b);
    return ((o1 > 0) != (o2 > 0)) && ((o3 > 0) != (o4 > 0)) && o1 != 0 && o2 != 0 && o3 != 0 && o4 != 0;
}

// ---- validation ---------------------------------------------------------------------------------------------------
struct Issue {
    std::string severity;             // "error" (blocks build / commit) | "warning"
    std::string code;
    uint64_t piece = 0, edge = 0;
    std::string message;
};

// Structural and geometric checks. `fabricIds`: ids present in the document's fabric library.
inline std::vector<Issue> validate(const PatternData& d, const std::set<std::string>& fabricIds) {
    std::vector<Issue> is;
    auto err = [&](const std::string& c, uint64_t p, uint64_t e, const std::string& m) { is.push_back({"error", c, p, e, m}); };
    auto warn = [&](const std::string& c, uint64_t p, uint64_t e, const std::string& m) { is.push_back({"warning", c, p, e, m}); };
    if (d.pieces.empty()) err("NO_PIECES", 0, 0, "the pattern has no pieces");
    if (d.fitPose != "bind" && d.fitPose != "a_pose" && d.fitPose != "trouser_fit" && d.fitPose != "a_pose+trouser_fit") err("INVALID_FIT_POSE", 0, 0, "fitPose must be bind, a_pose, trouser_fit or a_pose+trouser_fit");
    std::set<uint64_t> pieceIds;
    for (const Piece& p : d.pieces) {
        if (!pieceIds.insert(p.id).second || p.id == 0) err("DUPLICATE_ID", p.id, 0, "piece id is zero or not unique");
        if (p.name.empty()) err("MISSING_NAME", p.id, 0, "piece has no name");
        if (p.vertices.size() < 3) { err("TOO_FEW_VERTICES", p.id, 0, "a piece needs at least 3 vertices"); continue; }
        if (p.edges.size() != p.vertices.size()) { err("EDGE_COUNT", p.id, 0, "edge count must equal vertex count"); continue; }
        std::set<uint64_t> ids;
        bool finite = true;
        for (const Vertex& v : p.vertices) {
            if (!ids.insert(v.id).second || v.id == 0) err("DUPLICATE_ID", p.id, 0, "vertex id is zero or not unique");
            if (!std::isfinite(v.p.x) || !std::isfinite(v.p.y) || std::fabs(v.p.x) > 3.0f || std::fabs(v.p.y) > 3.0f) { finite = false; }
        }
        for (const EdgeData& e : p.edges) {
            if (!ids.insert(e.id).second || e.id == 0) err("DUPLICATE_ID", p.id, e.id, "edge id is zero or not unique");
            if (e.curved && (!std::isfinite(e.c1.x) || !std::isfinite(e.c1.y) || !std::isfinite(e.c2.x) || !std::isfinite(e.c2.y))) finite = false;
            if (!(e.seamAllowanceMm >= 0.0f && e.seamAllowanceMm <= 50.0f)) err("OUT_OF_RANGE", p.id, e.id, "seam allowance must be 0-50 mm");
            for (float t : e.notches) if (!(t > 0.0f && t < 1.0f)) err("OUT_OF_RANGE", p.id, e.id, "notch position must be in (0, 1)");
        }
        if (p.layers < 1 || p.layers > 4) err("OUT_OF_RANGE", p.id, 0, "a piece has 1 to 4 layers of cloth");
        if (!finite) { err("NON_FINITE", p.id, 0, "coordinates must be finite and within 3 m of the origin"); continue; }
        for (size_t i = 0; i < p.vertices.size(); ++i)
            for (size_t j = i + 1; j < p.vertices.size(); ++j)
                if (glm::length(p.vertices[i].p - p.vertices[j].p) < 0.001f) err("DUPLICATE_POINT", p.id, 0, "two vertices are closer than 1 mm");
        for (size_t k = 0; k < p.edges.size(); ++k)
            if (edgeLength(p, k) < 0.005f) err("DEGENERATE_EDGE", p.id, p.edges[k].id, "edge shorter than 5 mm");
        const std::vector<Vec2> ol = outline(p);
        if (std::fabs(signedArea(ol)) < 1e-4) err("ZERO_AREA", p.id, 0, "piece area below 1 cm^2");
        bool crossing = false;
        for (size_t i = 0; i < ol.size() && !crossing; ++i)
            for (size_t j = i + 2; j < ol.size() && !crossing; ++j) {
                if (i == 0 && j == ol.size() - 1) continue;   // adjacent through the closing segment
                crossing = segmentsCross(ol[i], ol[(i + 1) % ol.size()], ol[j], ol[(j + 1) % ol.size()]);
            }
        if (crossing) err("SELF_INTERSECTION", p.id, 0, "the outline crosses itself");
        if (!p.fabricId.empty() && !fabricIds.count(p.fabricId)) err("UNKNOWN_FABRIC", p.id, 0, "fabric '" + p.fabricId + "' is not in the library");
        const Placement& pl = p.placement;
        if (pl.mode != "cone" && pl.mode != "plane" && pl.mode != "sleeve" && pl.mode != "leg" && pl.mode != "wrap") err("INVALID_PLACEMENT", p.id, 0, "placement mode must be cone, plane, sleeve, leg or wrap");
        if (pl.side != 1 && pl.side != -1) err("INVALID_PLACEMENT", p.id, 0, "placement side must be 1 (left) or -1 (right)");
        if (pl.mode == "sleeve" && !(pl.radius >= 0.03f && pl.radius <= 0.3f)) err("INVALID_PLACEMENT", p.id, 0, "sleeve radius must be 0.03-0.3 m");
        if (pl.mode == "leg" && !(pl.rise >= 0.12f && pl.rise <= 0.7f && pl.legShare >= 0.3f && pl.legShare <= 0.7f && pl.clearance >= 0.0f && pl.clearance <= 0.1f))
            err("INVALID_PLACEMENT", p.id, 0, "leg placement needs rise 0.12-0.7 m, legShare 0.3-0.7 and clearance 0-0.1 m");
        if (pl.mode == "wrap" && !(pl.clearance >= 0.0f && pl.clearance <= 0.1f)) err("INVALID_PLACEMENT", p.id, 0, "wrap placement needs clearance 0-0.1 m");
        if (pl.mode == "leg" && d.fitPose != "trouser_fit" && d.fitPose != "a_pose+trouser_fit") err("INVALID_FIT_POSE", p.id, 0, "leg placement needs the trouser_fit pose");
        if (pl.mode == "cone" && !(pl.radius >= 0.03f && pl.radius <= 1.0f)) err("INVALID_PLACEMENT", p.id, 0, "cone radius must be 0.03-1.0 m");
        if (pl.mode == "cone" && !(pl.flare >= 0.0f && pl.flare <= 3.0f)) err("INVALID_PLACEMENT", p.id, 0, "cone flare must be 0-3");
        if (pl.yReference != "waist" && pl.yReference != "absolute") err("INVALID_PLACEMENT", p.id, 0, "yReference must be waist or absolute");
        for (const InternalLine& l : p.lines)
            if (l.points.size() < 2) err("INVALID_LINE", p.id, 0, "internal line needs at least 2 points");
    }
    std::set<std::pair<uint64_t, uint64_t>> used;
    std::set<uint64_t> seamIds;
    for (const SeamData& s : d.seams) {
        if (!seamIds.insert(s.id).second || s.id == 0) err("DUPLICATE_ID", 0, 0, "seam id is zero or not unique");
        const Piece* pa = findPiece(d, s.a.piece);
        const Piece* pb = findPiece(d, s.b.piece);
        const int ea = pa ? edgeIndex(*pa, s.a.edge) : -1, eb = pb ? edgeIndex(*pb, s.b.edge) : -1;
        if (ea < 0 || eb < 0) { err("MISSING_SEAM_EDGE", s.a.piece, s.a.edge, "seam " + std::to_string(s.id) + " references a missing piece or edge"); continue; }
        if (s.a.piece == s.b.piece && s.a.edge == s.b.edge) { err("SELF_SEAM", s.a.piece, s.a.edge, "an edge cannot be sewn to itself"); continue; }
        for (const SeamEnd& e : {s.a, s.b})
            if (!used.insert({e.piece, e.edge}).second && !s.ply) err("EDGE_ALREADY_SEWN", e.piece, e.edge, "edge is used by more than one seam (a further layer on a seam needs ply = true)");
        const float la = edgeLength(*pa, ea), lb = edgeLength(*pb, eb);
        const float mismatch = std::fabs(la - lb) / std::max(la, lb);
        if (!s.closure.empty() && s.closure != "zip") err("INVALID_CLOSURE", s.a.piece, s.a.edge, "seam closure must be zip or empty");
        if (s.gather) {
            if (std::max(la, lb) > kMaxGather * std::min(la, lb)) err("SEAM_LENGTH_MISMATCH", s.a.piece, s.a.edge, "gathered seam " + std::to_string(s.id) + " draws up more than 2.5 times its length");
        } else if (mismatch > 0.25f) err("SEAM_LENGTH_MISMATCH", s.a.piece, s.a.edge, "seam " + std::to_string(s.id) + " edge lengths differ by " + std::to_string(int(mismatch * 100)) + "% (limit 25%)");
        else if (mismatch > 0.05f) warn("SEAM_LENGTH_MISMATCH", s.a.piece, s.a.edge, "seam " + std::to_string(s.id) + " edge lengths differ by " + std::to_string(int(mismatch * 100)) + "% (eased in when sewn)");
    }
    for (const Piece& p : d.pieces)
        for (const EdgeData& e : p.edges)
            if (!used.count({p.id, e.id}) && !e.band) warn("UNSEWN_EDGE", p.id, e.id, "edge '" + e.name + "' is open (not sewn, not a band)");
    return is;
}
inline bool hasErrors(const std::vector<Issue>& is) { for (const auto& i : is) if (i.severity == "error") return true; return false; }

// ---- conversion to the engine's pattern types ---------------------------------------------------------------------
// Unique edge name used by the sewn garment (FitSettings::bandEdges refers to edges by name).
inline std::string engineEdgeName(const Piece& p, const EdgeData& e) { return p.name + "/" + e.name; }

// Horizontal extent of a piece's outline at each height (the smallest and largest x), for placements that follow it.
struct OutlineWidth {
    float top = 0.0f, step = 0.004f;
    std::vector<float> lo, hi;
    explicit OutlineWidth(const Piece& p) {
        std::vector<Vec2> ol;
        for (size_t k = 0; k < p.edges.size(); ++k) {
            const auto c = edgeCurve(p, k);
            for (int i = 0; i < 48; ++i) ol.push_back(c->evaluate(i / 48.0f));
        }
        float bottom = 1e30f;
        top = -1e30f;
        for (const Vec2& q : ol) { top = std::max(top, q.y); bottom = std::min(bottom, q.y); }
        const int n = std::max(2, static_cast<int>(std::ceil((top - bottom) / step)) + 1);
        for (int i = 0; i < n; ++i) {
            const float y = std::clamp(top - step * static_cast<float>(i), bottom + 1e-5f, top - 1e-5f);
            float a = 1e30f, b = -1e30f;
            for (size_t k = 0, j = ol.size() - 1; k < ol.size(); j = k++) {
                if ((ol[k].y > y) == (ol[j].y > y)) continue;
                const float x = ol[j].x + (ol[k].x - ol[j].x) * (y - ol[j].y) / (ol[k].y - ol[j].y);
                a = std::min(a, x); b = std::max(b, x);
            }
            if (a > b) { a = lo.empty() ? 0.0f : lo.back(); b = hi.empty() ? 0.0f : hi.back(); }
            lo.push_back(a); hi.push_back(b);
        }
    }
    void at(float y, float& a, float& b) const {
        const float f = std::clamp((top - y) / step, 0.0f, static_cast<float>(lo.size() - 1));
        const size_t i = std::min(static_cast<size_t>(f), lo.size() - 1), j = std::min(i + 1, lo.size() - 1);
        const float t = f - static_cast<float>(i);
        a = lo[i] + (lo[j] - lo[i]) * t;
        b = hi[i] + (hi[j] - hi[i]) * t;
    }
};

// Point at arc-length fraction f of the quarter superellipse (exponent 2.5, half axes a and c) from (a, 0) to (0, c);
// `perimeter`: receives the quarter's length. Trunk sections are closer to it than to an ellipse (TrouserGarments).
inline Vec2 superQuarter(float a, float c, float f, float* perimeter = nullptr) {
    constexpr int n = 48;
    std::array<Vec2, n + 1> q;
    std::array<float, n + 1> len{};
    for (int k = 0; k <= n; ++k) {
        const float psi = 0.5f * 3.14159265f * static_cast<float>(k) / n;
        q[k] = Vec2(a * std::pow(std::max(0.0f, std::cos(psi)), 0.8f), c * std::pow(std::max(0.0f, std::sin(psi)), 0.8f));
        if (k > 0) len[k] = len[k - 1] + glm::length(q[k] - q[k - 1]);
    }
    if (perimeter) *perimeter = len[n];
    const float target = std::clamp(f, 0.0f, 1.0f) * len[n];
    int k = 1;
    while (k < n && len[k] < target) ++k;
    const float t = (target - len[k - 1]) / std::max(1e-9f, len[k] - len[k - 1]);
    return q[k - 1] + (q[k] - q[k - 1]) * t;
}

// A front (back) panel around the measured trunk: its side edges lie at the body's sides, where they meet the other
// panel's. Below the natural waist the section is held at the fullest one above it (a skirt falls from the hips); a panel
// wider than the body's section stands off it evenly.
inline PanelArrangement wrapArrangement(const Piece& p, const BodyLandmarks& L) {
    const Placement pl = p.placement;
    const float clr = pl.clearance, front = pl.back ? -1.0f : 1.0f;
    const float y0 = (pl.yReference == "waist" ? L.waistBandY : 0.0f) + pl.yOffset;
    const auto width = std::make_shared<const OutlineWidth>(p);
    const auto T = std::make_shared<const GirthProfile>(L.trunk);
    const float natural = L.naturalWaistY, lowest = L.crotchY + 0.01f;
    // Rows beyond the corners of the piece cross only the bulge of a curved hem or top edge: they are as wide as the row
    // through the corners. (Spreading that short chord around the whole body arranged the hem inside out.)
    float x0 = 1e30f, x1 = -1e30f;
    for (const Vertex& v : p.vertices) { x0 = std::min(x0, v.p.x); x1 = std::max(x1, v.p.x); }
    float low[2] = {1e30f, 1e30f}, high[2] = {-1e30f, -1e30f};
    for (const Vertex& v : p.vertices) { const int k = v.p.x < 0.5f * (x0 + x1) ? 0 : 1; low[k] = std::min(low[k], v.p.y); high[k] = std::max(high[k], v.p.y); }
    const bool half = pl.half;
    const float rowLow = std::max(low[0], low[1]) + 0.002f, rowHigh = std::max(rowLow, std::min(high[0], high[1]) - 0.002f);
    PanelArrangement a;
    a.mapping = [=](const Vec2& q) {
        float x0, x1;
        width->at(std::clamp(q.y, rowLow, rowHigh), x0, x1);
        if (half) { x1 = std::max(std::fabs(x0), std::fabs(x1)); x0 = -x1; }   // the row of the whole panel
        const float w = std::max(1e-4f, x1 - x0), y = y0 + q.y, yy = std::clamp(y, lowest, T->topY);
        float ax = T->sample(T->halfX, yy), az = T->sample(T->halfZ, yy);
        const float cz = T->sample(T->cz, yy);
        for (float h = yy; h < natural; h += 0.01f) { ax = std::max(ax, T->sample(T->halfX, h)); az = std::max(az, T->sample(T->halfZ, h)); }
        ax += clr; az += clr;
        float quarter = 0.0f;
        superQuarter(ax, az, 0.0f, &quarter);
        const float extra = std::max(0.0f, (2.0f * w - 4.0f * quarter) / (2.0f * 3.14159265f));
        const float s = 2.0f * (q.x - 0.5f * (x0 + x1)) / w;   // -1 .. 1 from side to side
        const Vec2 e = superQuarter(ax + extra, az + extra, 1.0f - std::fabs(s));
        return Vec3(s < 0.0f ? -e.x : e.x, y, cz + front * e.y);
    };
    a.outwardHint = [=](const Vec3& x) { return Vec3(x.x, 0.0f, x.z - T->sample(T->cz, std::clamp(x.y, lowest, T->topY))); };
    return a;
}

// The trouser wrap of TrouserGarments::arrangements (the registered trousers), with the panel widths read from the piece's
// outline instead of a TrouserBlock, so an edited panel is still wrapped around the body it is meant for.
inline PanelArrangement legArrangement(const Piece& p, const BodyLandmarks& L) {
    const Placement pl = p.placement;
    const float pi = 3.14159265f, clr = pl.clearance, rise = pl.rise, share = pl.legShare;
    const float side = static_cast<float>(pl.side), front = pl.back ? -1.0f : 1.0f;
    const float waistY = (pl.yReference == "waist" ? L.waistBandY : 0.0f) + pl.yOffset;
    const float blendTop = rise - 0.06f, crotchY = L.crotchY;
    const bool outseamRight = side * front > 0.0f;   // the front left panel has its outseam at the largest x
    const auto width = std::make_shared<const OutlineWidth>(p);
    // A waist edge that rises towards the centre back: rows above its low end cross only that wedge. They are as wide as the
    // row at the low end, or the wedge would be spread around half the body.
    float left = -1e30f, right = -1e30f, xl = 1e30f, xr = -1e30f;
    for (const Vertex& v : p.vertices) { xl = std::min(xl, v.p.x); xr = std::max(xr, v.p.x); }
    for (const Vertex& v : p.vertices) { float& h = v.p.x < 0.5f * (xl + xr) ? left : right; h = std::max(h, v.p.y); }
    const float topRow = std::fabs(left - right) > 0.001f ? std::min(left, right) - 0.002f : 1e30f;
    const auto T = std::make_shared<const GirthProfile>(L.trunk), G = std::make_shared<const GirthProfile>(L.leftLeg);
    auto trunkPoint = [=](float y, float u) {
        const float yy = std::clamp(y, crotchY + 0.01f, T->topY);
        const Vec2 e = superQuarter(T->sample(T->halfX, yy) + clr, T->sample(T->halfZ, yy) + clr, u);
        return Vec3(side * e.x, y, T->sample(T->cz, yy) + front * e.y);
    };
    auto legPoint = [=](float y, float w, float u) {
        const float yy = std::clamp(y, G->bottomY(), G->topY);
        const float r = w / share / (2.0f * pi);
        const float hx = G->sample(G->halfX, yy) + clr, hz = G->sample(G->halfZ, yy) + clr;
        const float rx = std::max(hx, std::min(r, 2.0f * r - hz)), rz = std::max(hz, 2.0f * r - rx);
        const float phi = front * u * 2.0f * pi * share;
        return Vec3(side * (G->sample(G->cx, yy) + rx * std::cos(phi)), y, G->sample(G->cz, yy) + rz * std::sin(phi));
    };
    const float abduction = ProceduralClipLibrary::kTrouserFitAbduction;
    const Vec3 hip = L.leftHip;
    const float wBottom = crotchY - 0.04f;
    auto toFitPose = [=](const Vec3& q, float sign) {
        float t = std::clamp((hip.y - q.y) / (hip.y - wBottom), 0.0f, 1.0f);
        t = t * t * (3.0f - 2.0f * t);
        const float a = sign * side * abduction * t, dx = q.x - side * hip.x, dy = q.y - hip.y;
        return Vec3(side * hip.x + std::cos(a) * dx - std::sin(a) * dy, hip.y + std::sin(a) * dx + std::cos(a) * dy, q.z);
    };
    PanelArrangement a;
    a.mapping = [=](const Vec2& q) {
        float x0, x1, r0, r1;
        width->at(std::min(q.y, topRow), x0, x1);
        width->at(-rise, r0, r1);
        const float w = std::max(1e-4f, x1 - x0), d = -q.y, y = waistY - d;
        const float u = std::clamp((outseamRight ? x1 - q.x : q.x - x0) / w, 0.0f, 1.0f);
        Vec3 b;
        if (d <= blendTop) b = trunkPoint(y, u);
        else if (d >= rise) b = legPoint(y, w, u);
        else {
            float t = (d - blendTop) / (rise - blendTop);
            t = t * t * (3.0f - 2.0f * t);
            const Vec3 bulge = glm::normalize(Vec3(0.0f, -0.5f, front)) * (0.035f * std::sin(pi * t) * u * u);
            b = trunkPoint(y, u) * (1.0f - t) + legPoint(y, r1 - r0, u) * t + bulge;
        }
        Vec3 out = toFitPose(b, 1.0f);
        // Own side of the midline, in the crotch region only: above it both halves meet exactly at the centre seam, also
        // where a waist edge is bound to the body before the seams close.
        if (d > blendTop && side * out.x < 0.004f) out.x = side * 0.004f;
        return out;
    };
    a.outwardHint = [=](const Vec3& placed) {
        const Vec3 x = toFitPose(placed, -1.0f);
        if (x.y > crotchY + 0.03f) return Vec3(x.x, 0.0f, x.z - T->sample(T->cz, x.y));
        const float yy = std::clamp(x.y, G->bottomY(), G->topY);
        return Vec3(x.x - side * G->sample(G->cx, yy), 0.0f, x.z - G->sample(G->cz, yy));
    };
    return a;
}

// `aPoseJoints`: needed by sleeves fitted in the A-pose; in the other poses the arms are the bind pose's.
inline PanelArrangement arrangement(const Piece& p, const BodyLandmarks& L, const std::array<Vec3, kSmplJointCount>* aPoseJoints = nullptr) {
    const Placement pl = p.placement;
    PanelArrangement a;
    if (pl.mode == "leg") return legArrangement(p, L);
    if (pl.mode == "wrap") return wrapArrangement(p, L);
    if (pl.mode == "sleeve") {   // AvatarGarments::setInSleeveTee's sleeve cylinder
        const float side = static_cast<float>(pl.side);
        Vec3 S(side * L.leftShoulder.x, L.leftShoulder.y, L.leftShoulder.z), E(side * L.leftElbow.x, L.leftElbow.y, L.leftElbow.z);
        if (aPoseJoints) { S = (*aPoseJoints)[pl.side > 0 ? kLeftShoulder : kRightShoulder]; E = (*aPoseJoints)[pl.side > 0 ? kLeftElbow : kRightElbow]; }
        const Vec3 axis = glm::normalize(E - S);
        const Vec3 up = glm::normalize(Vec3(0, 1, 0) - axis * axis.y);
        const Vec3 frontDir = glm::normalize(Vec3(0, 0, 1) - axis * axis.z - up * up.z);
        const float radius = pl.radius, cap = pl.capHeight;
        a.mapping = [=](const Vec2& q) {
            const float theta = side * q.x / radius;
            return S + axis * (cap - q.y) + radius * (std::cos(theta) * up + std::sin(theta) * frontDir);
        };
        a.outwardHint = [=](const Vec3& x) { const Vec3 d = x - S; return d - axis * glm::dot(d, axis); };
        return a;
    }
    if (pl.mode == "plane") {
        a.zCenter = pl.zCenter; a.curvature = pl.curvature; a.curveLimitX = pl.curveLimitX; a.back = pl.back;
        a.yOffset = (pl.yReference == "waist" ? L.waistBandY : 0.0f) + pl.yOffset;
        return a;
    }
    const float cx = pl.autoCenter ? 0.0f : pl.centerX;
    const float cz = pl.autoCenter ? 0.5f * (L.waistFrontZ + L.waistBackZ) : pl.centerZ;
    const float y0 = (pl.yReference == "waist" ? L.waistBandY : 0.0f) + pl.yOffset;
    const float xMid = bboxCenter(p).x;
    const float th0 = pl.angleDeg * 3.14159265f / 180.0f;
    const float R = pl.radius, flare = pl.flare;
    a.mapping = [=](const Vec2& q) {
        const float r = R + flare * std::max(0.0f, -q.y);
        const float th = th0 + (q.x - xMid) / r;
        return Vec3(cx + r * std::sin(th), y0 + q.y, cz + r * std::cos(th));
    };
    a.outwardHint = [=](const Vec3& x) { return Vec3(x.x - cx, 0.0f, x.z - cz); };
    return a;
}

// clo3d::Garment (panels with semantic edges, seams) plus one arrangement per panel, in piece order.
// `meshAngleDeg[i]` (optional): piece i is handed to the mesher rotated rigidly by this angle about its bounding-box
// centre, and its arrangement is wrapped with the inverse rotation, so the 3D placement is unchanged. A rigid rotation
// changes no rest length; it only moves SewnGarmentBuilder's interior lattice off a degenerate alignment (exactly
// symmetric outlines give cocircular boundary / lattice points on which its Bowyer-Watson mesher can drop a boundary
// segment). doc::buildGarment rotates the flat mesh and UVs back afterwards (unrotateFlat), so the stored pattern-space
// geometry is the piece's own.
inline Vec2 rotateAbout(const Vec2& q, const Vec2& c, float deg) {
    const float a = deg * 3.14159265f / 180.0f, cs = std::cos(a), sn = std::sin(a);
    const Vec2 v = q - c;
    return c + Vec2(cs * v.x - sn * v.y, sn * v.x + cs * v.y);
}
inline Garment toGarment(const PatternData& d, const std::string& name, const BodyLandmarks& L, std::vector<PanelArrangement>& arrangements,
                         const std::vector<float>& meshAngleDeg = {}, const std::array<Vec3, kSmplJointCount>* aPoseJoints = nullptr) {
    Garment g;
    g.name = name;
    arrangements.clear();
    for (size_t pi = 0; pi < d.pieces.size(); ++pi) {
        const Piece& original = d.pieces[pi];
        const float angle = pi < meshAngleDeg.size() ? meshAngleDeg[pi] : 0.0f;
        const Vec2 centre = bboxCenter(original);
        Piece p = original;
        if (angle != 0.0f) {
            for (auto& v : p.vertices) v.p = rotateAbout(v.p, centre, angle);
            for (auto& e : p.edges) if (e.curved) { e.c1 = rotateAbout(e.c1, centre, angle); e.c2 = rotateAbout(e.c2, centre, angle); }
        }
        Panel panel;
        panel.id.value = p.id;
        panel.name = p.name;
        for (size_t k = 0; k < p.edges.size(); ++k) {
            Edge e;
            e.id.value = p.edges[k].id;
            e.name = engineEdgeName(p, p.edges[k]);
            e.curve = edgeCurve(p, k);
            e.seamAllowanceMM = p.edges[k].seamAllowanceMm;
            e.notchPositions = p.edges[k].notches;
            panel.semanticEdges.push_back(e);
        }
        for (const InternalLine& l : p.lines) {
            InternalLine il = l;   // keeps markings in the engine model too (not simulated)
            clo3d::InternalLine el;
            el.id = il.id;
            el.name = il.type;
            el.type = il.type == "fold" ? InternalLineType::FOLD_LINE : il.type == "dart" ? InternalLineType::DART : InternalLineType::CUT_LINE;
            if (il.points.size() >= 2) el.curve = std::make_shared<LineSegment2D>(il.points.front(), il.points.back());
            panel.internalLines.push_back(el);
        }
        panel.grainline.start = p.grainStart;
        panel.grainline.end = p.grainEnd;
        panel.updateBoundaryFromEdges();
        g.panels.push_back(std::move(panel));
        PanelArrangement a = arrangement(original, L, d.fitPose == "a_pose" || d.fitPose == "a_pose+trouser_fit" ? aPoseJoints : nullptr);   // placement from the unrotated piece
        if (angle != 0.0f) {
            const PanelArrangement base = a;
            a.mapping = [base, centre, angle](const Vec2& q) { return base.place(rotateAbout(q, centre, -angle)); };
            if (!base.outwardHint) {   // curved plane: winding by the plane's own rule (front +z, back -z)
                const bool back = base.back;
                a.outwardHint = [back](const Vec3&) { return Vec3(0.0f, 0.0f, back ? -1.0f : 1.0f); };
            }
        }
        arrangements.push_back(a);
    }
    for (const SeamData& s : d.seams) {
        Seam seam;
        seam.id.value = s.id;
        seam.panelA.value = s.a.piece; seam.edgeA.value = s.a.edge;
        seam.panelB.value = s.b.piece; seam.edgeB.value = s.b.edge;
        g.seams.push_back(seam);
    }
    return g;
}

// Undo the meshing rotation of toGarment on the built flat mesh (pattern-space positions and UVs), per panel.
inline void unrotateFlat(const PatternData& d, const std::vector<float>& meshAngleDeg, SewnGarment& s) {
    for (size_t v = 0; v < s.flatMesh.vertices.size() && v < s.vertexPanel.size(); ++v) {
        const size_t pi = s.vertexPanel[v];
        if (pi >= meshAngleDeg.size() || meshAngleDeg[pi] == 0.0f || pi >= d.pieces.size()) continue;
        const Vec2 c = bboxCenter(d.pieces[pi]);
        const Vec2 q = rotateAbout(Vec2(s.flatMesh.vertices[v].x, s.flatMesh.vertices[v].y), c, -meshAngleDeg[pi]);
        s.flatMesh.vertices[v] = Vec3(q.x, q.y, 0.0f);
        if (v < s.flatMesh.uvs.size()) s.flatMesh.uvs[v] = q;
        if (v < s.placedMesh.uvs.size()) s.placedMesh.uvs[v] = q;
    }
    s.flatMesh.computeNormals();
}

// ---- JSON ---------------------------------------------------------------------------------------------------------
inline nlohmann::json v2j(const Vec2& v) { return nlohmann::json::array({v.x, v.y}); }
inline bool j2v(const nlohmann::json& j, Vec2& out) {
    if (!j.is_array() || j.size() != 2 || !j[0].is_number() || !j[1].is_number()) return false;
    out = Vec2(j[0].get<float>(), j[1].get<float>());
    return true;
}

inline nlohmann::json toJson(const PatternData& d) {
    nlohmann::json pieces = nlohmann::json::array();
    for (const Piece& p : d.pieces) {
        nlohmann::json vs = nlohmann::json::array(), es = nlohmann::json::array(), ls = nlohmann::json::array();
        for (const Vertex& v : p.vertices) vs.push_back({{"id", v.id}, {"p", v2j(v.p)}});
        for (const EdgeData& e : p.edges) {
            nlohmann::json je = {{"id", e.id}, {"name", e.name}, {"curved", e.curved}, {"seamAllowanceMm", e.seamAllowanceMm},
                                 {"notches", e.notches}, {"band", e.band}};
            if (e.faced) je["faced"] = true;
            if (e.curved) { je["c1"] = v2j(e.c1); je["c2"] = v2j(e.c2); }
            es.push_back(je);
        }
        for (const InternalLine& l : p.lines) {
            nlohmann::json pts = nlohmann::json::array();
            for (const Vec2& q : l.points) pts.push_back(v2j(q));
            ls.push_back({{"id", l.id}, {"type", l.type}, {"points", pts}});
        }
        const Placement& pl = p.placement;
        pieces.push_back({{"id", p.id}, {"name", p.name}, {"vertices", vs}, {"edges", es}, {"lines", ls},
                          {"grainline", {v2j(p.grainStart), v2j(p.grainEnd)}}, {"fabricId", p.fabricId},
                          {"placement", {{"mode", pl.mode}, {"radius", pl.radius}, {"flare", pl.flare}, {"angleDeg", pl.angleDeg},
                                         {"autoCenter", pl.autoCenter}, {"centerX", pl.centerX}, {"centerZ", pl.centerZ},
                                         {"yReference", pl.yReference}, {"yOffset", pl.yOffset}, {"zCenter", pl.zCenter},
                                         {"curvature", pl.curvature}, {"curveLimitX", pl.curveLimitX}, {"back", pl.back}}}});
        if (p.layers != 1) pieces.back()["layers"] = p.layers;
        if (pl.mode == "wrap") pieces.back()["placement"]["clearance"] = pl.clearance;
        if (pl.half) pieces.back()["placement"]["half"] = true;
        if (pl.mode == "sleeve" || pl.mode == "leg") {
            nlohmann::json& q = pieces.back()["placement"];
            q["side"] = pl.side;
            if (pl.mode == "sleeve") q["capHeight"] = pl.capHeight;
            else { q["rise"] = pl.rise; q["legShare"] = pl.legShare; q["clearance"] = pl.clearance; }
        }
    }
    nlohmann::json seams = nlohmann::json::array();
    for (const SeamData& s : d.seams) {
        seams.push_back({{"id", s.id}, {"a", {{"piece", s.a.piece}, {"edge", s.a.edge}}}, {"b", {{"piece", s.b.piece}, {"edge", s.b.edge}}}});
        if (s.ply) seams.back()["ply"] = true;
        if (s.gather) seams.back()["gather"] = true;
        if (!s.closure.empty()) seams.back()["closure"] = s.closure;
    }
    nlohmann::json j = {{"pieces", pieces}, {"seams", seams}, {"nextId", d.nextId}, {"fitPose", d.fitPose}};
    if (d.design.is_object()) j["design"] = d.design;
    return j;
}

// Strict reader: wrong types are errors (returned as a message), never silently defaulted. Geometry checks are
// validate()'s job.
inline bool fromJson(const nlohmann::json& j, PatternData& out, std::string& error) {
    try {
        PatternData d;
        if (!j.is_object() || !j.contains("pieces") || !j["pieces"].is_array()) { error = "pattern.pieces must be an array"; return false; }
        d.nextId = j.value("nextId", uint64_t(1));
        d.fitPose = j.value("fitPose", std::string("bind"));
        if (j.contains("design") && j["design"].is_object()) d.design = j["design"];
        uint64_t maxId = 0;
        for (const auto& jp : j["pieces"]) {
            Piece p;
            p.id = jp.at("id").get<uint64_t>();
            p.name = jp.at("name").get<std::string>();
            for (const auto& jv : jp.at("vertices")) {
                Vertex v; v.id = jv.at("id").get<uint64_t>();
                if (!j2v(jv.at("p"), v.p)) { error = "vertex position must be [x, y]"; return false; }
                maxId = std::max(maxId, v.id);
                p.vertices.push_back(v);
            }
            for (const auto& je : jp.at("edges")) {
                EdgeData e;
                e.id = je.at("id").get<uint64_t>();
                e.name = je.at("name").get<std::string>();
                e.curved = je.value("curved", false);
                if (e.curved && (!j2v(je.at("c1"), e.c1) || !j2v(je.at("c2"), e.c2))) { error = "curved edge needs c1 and c2 as [x, y]"; return false; }
                e.seamAllowanceMm = je.value("seamAllowanceMm", 10.0f);
                if (je.contains("notches")) e.notches = je["notches"].get<std::vector<float>>();
                e.band = je.value("band", false);
                e.faced = je.value("faced", false);
                maxId = std::max(maxId, e.id);
                p.edges.push_back(e);
            }
            if (jp.contains("lines"))
                for (const auto& jl : jp["lines"]) {
                    InternalLine l; l.id = jl.at("id").get<uint64_t>(); l.type = jl.value("type", std::string("dart"));
                    for (const auto& q : jl.at("points")) { Vec2 v; if (!j2v(q, v)) { error = "line point must be [x, y]"; return false; } l.points.push_back(v); }
                    maxId = std::max(maxId, l.id);
                    p.lines.push_back(l);
                }
            if (jp.contains("grainline")) { const auto& g = jp["grainline"]; if (!g.is_array() || g.size() != 2 || !j2v(g[0], p.grainStart) || !j2v(g[1], p.grainEnd)) { error = "grainline must be [[x, y], [x, y]]"; return false; } }
            p.fabricId = jp.value("fabricId", std::string());
            p.layers = jp.value("layers", 1);
            if (jp.contains("placement")) {
                const auto& pl = jp["placement"];
                Placement& q = p.placement;
                q.mode = pl.value("mode", q.mode); q.radius = pl.value("radius", q.radius); q.flare = pl.value("flare", q.flare);
                q.angleDeg = pl.value("angleDeg", q.angleDeg); q.autoCenter = pl.value("autoCenter", q.autoCenter);
                q.centerX = pl.value("centerX", q.centerX); q.centerZ = pl.value("centerZ", q.centerZ);
                q.yReference = pl.value("yReference", q.yReference); q.yOffset = pl.value("yOffset", q.yOffset);
                q.zCenter = pl.value("zCenter", q.zCenter); q.curvature = pl.value("curvature", q.curvature);
                q.curveLimitX = pl.value("curveLimitX", q.curveLimitX); q.back = pl.value("back", q.back);
                q.side = pl.value("side", q.side); q.capHeight = pl.value("capHeight", q.capHeight); q.rise = pl.value("rise", q.rise);
                q.legShare = pl.value("legShare", q.legShare); q.clearance = pl.value("clearance", q.clearance); q.half = pl.value("half", q.half);
            }
            maxId = std::max(maxId, p.id);
            d.pieces.push_back(std::move(p));
        }
        if (j.contains("seams"))
            for (const auto& js : j["seams"]) {
                SeamData s;
                s.id = js.at("id").get<uint64_t>();
                s.a = {js.at("a").at("piece").get<uint64_t>(), js.at("a").at("edge").get<uint64_t>()};
                s.b = {js.at("b").at("piece").get<uint64_t>(), js.at("b").at("edge").get<uint64_t>()};
                s.ply = js.value("ply", false);
                s.gather = js.value("gather", false);
                s.closure = js.value("closure", std::string());
                maxId = std::max(maxId, s.id);
                d.seams.push_back(s);
            }
        d.nextId = std::max(d.nextId, maxId + 1);
        out = std::move(d);
        return true;
    } catch (const std::exception& e) {
        error = std::string("malformed pattern: ") + e.what();
        return false;
    }
}

// ---- construction helpers (used by commands and templates) --------------------------------------------------------
// A piece from a closed polygon (counter-clockwise preferred; clockwise input is reversed so outlines are CCW).
inline Piece makePolygonPiece(PatternData& d, const std::string& name, std::vector<Vec2> pts, const std::vector<std::string>& edgeNames = {}) {
    if (signedArea(pts) < 0.0) std::reverse(pts.begin(), pts.end());
    Piece p;
    p.id = d.allocId();
    p.name = name;
    for (size_t k = 0; k < pts.size(); ++k) p.vertices.push_back({d.allocId(), pts[k]});
    for (size_t k = 0; k < pts.size(); ++k) {
        EdgeData e;
        e.id = d.allocId();
        e.name = k < edgeNames.size() ? edgeNames[k] : ("e" + std::to_string(k + 1));
        p.edges.push_back(e);
    }
    return p;
}

// Two-panel A-line skirt sized from the body: front and back trapezoids wrapped on a cone around the waist centre.
// Waist girth = the measured waistband girth x (1 + `ease`); the cone flare clears the hips. Edges: top
// "Waist" (band), "Hem", "Side L", "Side R"; seams join front and back at both sides.
inline PatternData templateAlineSkirt(const BodyLandmarks& L, float length = 0.55f, float ease = 0.04f) {
    PatternData d;
    const float girth = L.waistGirth * (1.0f + ease);   // the measured waistband girth, as the registered circle skirt
    const float rTop = girth / (2.0f * 3.14159265f);
    // Hips: BodyLandmarks::hipGirth is the largest section girth 0-25 cm below the waistband; the cone reaches that
    // girth (plus clearance) 20 cm below the waist.
    const float hipDepth = 0.20f;
    const float rHip = L.hipGirth / (2.0f * 3.14159265f) + 0.035f;
    const float flare = std::max(0.05f, (rHip - rTop) / hipDepth);
    const float halfTop = 0.5f * girth * 0.5f;                      // each panel spans half the girth
    const float halfHem = 3.14159265f * (rTop + flare * length) * 0.5f;
    for (int back = 0; back < 2; ++back) {
        // CCW: top-left, bottom-left, bottom-right, top-right -> edges: Side L, Hem, Side R, Waist
        Piece p = makePolygonPiece(d, back ? "Back" : "Front",
                                   {Vec2(-halfTop, 0.0f), Vec2(-halfHem, -length), Vec2(halfHem, -length), Vec2(halfTop, 0.0f)},
                                   {"Side L", "Hem", "Side R", "Waist"});
        p.edges[3].band = true;
        p.placement.mode = "cone";
        p.placement.radius = rTop;
        p.placement.flare = flare;
        p.placement.angleDeg = back ? 180.0f : 0.0f;
        p.grainStart = Vec2(0.0f, -length + 0.05f);
        p.grainEnd = Vec2(0.0f, -0.05f);
        d.pieces.push_back(p);
    }
    // Front "Side R" (x = +half, theta = +90 deg) meets back "Side L" (theta = 180 - 90 = 90 deg) and vice versa.
    const Piece& f = d.pieces[0];
    const Piece& b = d.pieces[1];
    d.seams.push_back({d.allocId(), {f.id, f.edges[2].id}, {b.id, b.edges[0].id}});
    d.seams.push_back({d.allocId(), {f.id, f.edges[0].id}, {b.id, b.edges[2].id}});
    d.fitPose = "bind";
    return d;
}

} // namespace clo3d::pat
