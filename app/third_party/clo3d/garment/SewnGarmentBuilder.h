#pragma once
// Builds a simulation-ready sewn garment from 2D pattern panels (Garment: panels with semantic edges + seams).
//
//  1. Each semantic edge is resampled at a target spacing; the two edges of every seam get the SAME number of
//     samples so seam vertices pair 1:1.
//  2. Each panel is meshed with a Bowyer-Watson Delaunay triangulation of its boundary samples plus interior points
//     on a triangular lattice; triangles outside the panel outline are discarded. Every boundary segment must be
//     present in the result (reported in missingBoundarySegments; tests require zero).
//  3. flatMesh keeps the 2D pattern coordinates (z = 0): constraint rest lengths and flat bending rest angles come
//     from the pattern, as in garment CAD. placedMesh holds the 3D arrangement around the body.
//  4. Seams become vertex pairs (sewing constraints). Pairing direction (t <-> t or t <-> 1 - t) is chosen per seam
//     by the smaller summed 3D distance in the arrangement.
//
// The existing GarmentMeshBuilder (boundary-only ear clipping, rigid panel offsets) is unchanged; this builder is the
// path used for simulation because boundary-only triangles are slivers that cannot drape.
#include "ConstrainedTriangulation.h"
#include "Garment.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace clo3d {

// Arrangement of a flat panel around the body: (x, y) -> (x, y + yOffset, z(x)), with
// z(x) = zCenter + towardBody * curvature * min(|x|, curveLimitX)^2. Front panels curve back toward the body sides
// (towardBody = -1), back panels forward (+1). flipWinding makes back panels face outward (-z).
struct PanelArrangement {
    float zCenter = 0.0f;
    float curvature = 0.0f;
    float curveLimitX = 1.0f;
    float yOffset = 0.0f;
    bool back = false;
    // Optional custom arrangement (e.g. a sleeve wrapped on a cylinder around the arm). When set, `mapping` replaces
    // the curved-plane placement and `outwardHint` (outward direction at a placed point) decides the winding so that
    // panel normals face away from the body.
    std::function<Vec3(const Vec2&)> mapping;
    std::function<Vec3(const Vec3&)> outwardHint;

    Vec3 place(const Vec2& p) const {
        if (mapping) return mapping(p);
        const float x = std::min(std::abs(p.x), curveLimitX);
        const float z = zCenter + (back ? 1.0f : -1.0f) * curvature * x * x;
        return Vec3(p.x, p.y + yOffset, z);
    }
};

struct SewingPair { uint32_t a = 0, b = 0; uint32_t seam = 0; };

struct SewnGarment {
    std::string name;
    GarmentMesh flatMesh;                 // pattern-space rest geometry (z = 0)
    GarmentMesh placedMesh;               // 3D arrangement (same topology)
    std::vector<SewingPair> sewing;
    // CharacterCreator: tacking thread. Pairs held `bastingGap` metres apart while the seams close and gravity comes on, then cut (an open
    // jacket front, which otherwise folds back over the shoulder while the sleeves are sewn). Empty = none.
    std::vector<SewingPair> basting;
    float bastingGap = 0.0f;
    // Vertices an open garment hangs from (the back of the neck), held where they lie once the tacking is cut: with no closed
    // front and little friction it otherwise slides off the shoulders when the arms come down.
    std::vector<uint32_t> hangers;
    std::vector<uint32_t> vertexPanel;
    // Vertex indices along each semantic edge (keyed by panel index, edge id), in curve parameter order.
    std::map<std::pair<size_t, uint64_t>, std::vector<uint32_t>> edgeVertices;
    std::map<std::pair<size_t, uint64_t>, std::string> edgeNames;
    size_t missingBoundarySegments = 0;
    std::vector<size_t> panelMissing;     // missing boundary segments per panel
    size_t recoveredPanels = 0;           // panels meshed with the outline as constraints (build's recoverOutline)
    size_t seamsBuilt = 0;
    std::vector<std::string> warnings;
    // Edges of the outline that a gathered seam draws up, with the length they are drawn up to (empty: no gathered seam).
    struct GatheredEdge { uint32_t a = 0, b = 0; float length = 0.0f; };
    std::vector<GatheredEdge> gathered;
    // Optional: vertices whose placed position is already a fitted state (e.g. the blouse inside a saree outfit);
    // GarmentSimulation does not march them out of the body at setup. Empty = none (default).
    std::vector<uint8_t> settled;
    // Optional multi-layer outfit data (all empty by default = one layer, one material, no cloth attachments):
    // collision layer per vertex (ClothSimSettings::collision), physical material per triangle (index into
    // ClothSimSettings::materials), and particles attached to points of other cloth triangles (a saree tucked into a
    // petticoat waistband): barycentric point of triangle (a, b, c) plus `offset` along its normal.
    std::vector<uint8_t> vertexLayer;
    std::vector<uint8_t> triangleMaterial;
    // kinematic (default): the particle follows the triangle at its exact offset in the triangle's local frame (no
    // reaction on the triangle); otherwise a two-way XPBD point-triangle constraint (offset along the normal; only
    // stable for offsets small against the triangle size, as its gradient ignores the normal's rotation).
    struct ClothPointAttachment { uint32_t particle, a, b, c; Vec3 bary; float offset; float compliance; bool kinematic = true; Vec3 local{0.0f}; };
    std::vector<ClothPointAttachment> clothAttachments;

    std::vector<uint32_t> verticesOfEdgeNamed(const std::string& edgeName) const {
        std::vector<uint32_t> out;
        for (auto& [key, name] : edgeNames) {
            if (name != edgeName) continue;
            auto it = edgeVertices.find(key);
            if (it != edgeVertices.end()) out.insert(out.end(), it->second.begin(), it->second.end());
        }
        std::sort(out.begin(), out.end());
        out.erase(std::unique(out.begin(), out.end()), out.end());
        return out;
    }
};

namespace sewn_detail {

struct Tri { int a, b, c; Vec2 cc; float r2; };

inline bool circumcircle(const std::vector<Vec2>& P, int a, int b, int c, Vec2& center, float& r2) {
    const double ax = P[a].x, ay = P[a].y, bx = P[b].x, by = P[b].y, cx = P[c].x, cy = P[c].y;
    const double d = 2.0 * (ax * (by - cy) + bx * (cy - ay) + cx * (ay - by));
    if (std::abs(d) < 1e-14) return false;
    const double a2 = ax * ax + ay * ay, b2 = bx * bx + by * by, c2 = cx * cx + cy * cy;
    const double ux = (a2 * (by - cy) + b2 * (cy - ay) + c2 * (ay - by)) / d;
    const double uy = (a2 * (cx - bx) + b2 * (ax - cx) + c2 * (bx - ax)) / d;
    center = Vec2(static_cast<float>(ux), static_cast<float>(uy));
    r2 = static_cast<float>((ux - ax) * (ux - ax) + (uy - ay) * (uy - ay));
    return true;
}

inline bool pointInPolygon(const Vec2& p, const std::vector<Vec2>& poly) {
    bool inside = false;
    for (size_t i = 0, j = poly.size() - 1; i < poly.size(); j = i++) {
        if (((poly[i].y > p.y) != (poly[j].y > p.y)) &&
            (p.x < (poly[j].x - poly[i].x) * (p.y - poly[i].y) / (poly[j].y - poly[i].y) + poly[i].x)) inside = !inside;
    }
    return inside;
}

inline float distanceToSegment(const Vec2& p, const Vec2& a, const Vec2& b) {
    const Vec2 ab = b - a; const float l2 = glm::dot(ab, ab);
    const float t = l2 > 0.0f ? std::clamp(glm::dot(p - a, ab) / l2, 0.0f, 1.0f) : 0.0f;
    return glm::length(p - (a + t * ab));
}

// Bowyer-Watson; returns CCW triangles over P (indices), super-triangle removed.
inline std::vector<std::array<int, 3>> delaunay(std::vector<Vec2> P) {
    const int n = static_cast<int>(P.size());
    Vec2 lo(1e30f), hi(-1e30f);
    for (auto& p : P) { lo = glm::min(lo, p); hi = glm::max(hi, p); }
    const float span = std::max(hi.x - lo.x, hi.y - lo.y) * 20.0f + 1.0f;
    const Vec2 mid = 0.5f * (lo + hi);
    P.push_back(mid + Vec2(-span, -span)); P.push_back(mid + Vec2(span, -span)); P.push_back(mid + Vec2(0.0f, span));
    std::vector<Tri> tris;
    { Tri t{n, n + 1, n + 2}; circumcircle(P, t.a, t.b, t.c, t.cc, t.r2); tris.push_back(t); }
    for (int i = 0; i < n; ++i) {
        const Vec2 p = P[i];
        std::vector<std::pair<int, int>> edges;
        std::vector<Tri> keep; keep.reserve(tris.size() + 4);
        for (const Tri& t : tris) {
            const Vec2 d = p - t.cc;
            if (glm::dot(d, d) < t.r2 * (1.0f + 1e-6f)) {
                edges.push_back({t.a, t.b}); edges.push_back({t.b, t.c}); edges.push_back({t.c, t.a});
            } else {
                keep.push_back(t);
            }
        }
        // Boundary of the cavity: edges that appear once.
        std::map<std::pair<int, int>, int> count;
        for (auto& e : edges) count[{std::min(e.first, e.second), std::max(e.first, e.second)}]++;
        for (auto& e : edges) {
            if (count[{std::min(e.first, e.second), std::max(e.first, e.second)}] != 1) continue;
            Tri t{e.first, e.second, i};
            if (!circumcircle(P, t.a, t.b, t.c, t.cc, t.r2)) continue;
            keep.push_back(t);
        }
        tris.swap(keep);
    }
    std::vector<std::array<int, 3>> out;
    for (const Tri& t : tris) {
        if (t.a >= n || t.b >= n || t.c >= n) continue;
        const Vec2 e1 = P[t.b] - P[t.a], e2 = P[t.c] - P[t.a];
        const float cr = e1.x * e2.y - e1.y * e2.x;
        if (std::abs(cr) < 1e-12f) continue;
        out.push_back(cr > 0.0f ? std::array<int, 3>{t.a, t.b, t.c} : std::array<int, 3>{t.a, t.c, t.b});
    }
    return out;
}

} // namespace sewn_detail

class SewnGarmentBuilder {
public:
    // arrangements[i] places garment.panels[i]. spacing is the target edge length in metres.
    // recoverOutline (off by default): a panel whose outline the Delaunay mesh does not reproduce is meshed again with the
    // outline as constraints (ConstrainedTriangulation.h). Panels that mesh completely are the same with and without it.
    static SewnGarment build(const Garment& garment, const std::vector<PanelArrangement>& arrangements, float spacing, bool recoverOutline = false) {
        SewnGarment out;
        out.name = garment.name;
        if (arrangements.size() != garment.panels.size() || !(spacing > 0.0f)) {
            out.warnings.push_back("arrangement count must match panel count and spacing must be > 0");
            return out;
        }
        // Sample counts per edge; seam partners share the larger count.
        std::map<std::pair<size_t, uint64_t>, int> segments;
        auto panelIndex = [&](PanelId id) -> int {
            for (size_t i = 0; i < garment.panels.size(); ++i) if (garment.panels[i].id == id) return static_cast<int>(i);
            return -1;
        };
        auto findEdge = [&](size_t panel, uint64_t edge) -> const Edge* {
            for (const auto& e : garment.panels[panel].semanticEdges) if (e.id.value == edge) return &e;
            return nullptr;
        };
        for (size_t p = 0; p < garment.panels.size(); ++p)
            for (const auto& e : garment.panels[p].semanticEdges)
                segments[{p, e.id.value}] = std::max(1, static_cast<int>(std::ceil(e.getLength() / (0.85f * spacing))));
        // Repeated until nothing changes: an edge may be sewn into more than one seam (several plies on one seam line),
        // and then all the edges connected through it need the same count. One round settles edges that are sewn once.
        for (bool changed = true; changed;) {
            changed = false;
            for (const auto& s : garment.seams) {
                const int pa = panelIndex(s.panelA), pb = panelIndex(s.panelB);
                if (pa < 0 || pb < 0 || !findEdge(pa, s.edgeA.value) || !findEdge(pb, s.edgeB.value)) continue;
                int& na = segments[{(size_t)pa, s.edgeA.value}];
                int& nb = segments[{(size_t)pb, s.edgeB.value}];
                if (na == nb) continue;
                na = nb = std::max(na, nb);
                changed = true;
            }
        }

        for (size_t p = 0; p < garment.panels.size(); ++p) meshPanel(garment.panels[p], p, arrangements[p], segments, spacing, recoverOutline, out);

        uint32_t seamIndex = 0;
        std::set<std::pair<uint32_t, uint32_t>> seen;
        for (const auto& s : garment.seams) {
            const int pa = panelIndex(s.panelA), pb = panelIndex(s.panelB);
            auto ia = out.edgeVertices.find({(size_t)std::max(pa, 0), s.edgeA.value});
            auto ib = out.edgeVertices.find({(size_t)std::max(pb, 0), s.edgeB.value});
            if (pa < 0 || pb < 0 || ia == out.edgeVertices.end() || ib == out.edgeVertices.end() || ia->second.size() != ib->second.size()) {
                out.warnings.push_back("seam " + std::to_string(s.id.value) + " could not be paired");
                continue;
            }
            const auto& A = ia->second; const auto& B = ib->second;
            float forward = 0.0f, reverse = 0.0f;
            for (size_t k = 0; k < A.size(); ++k) {
                forward += glm::length(out.placedMesh.vertices[A[k]] - out.placedMesh.vertices[B[k]]);
                reverse += glm::length(out.placedMesh.vertices[A[k]] - out.placedMesh.vertices[B[B.size() - 1 - k]]);
            }
            for (size_t k = 0; k < A.size(); ++k) {
                const uint32_t a = A[k], b = forward <= reverse ? B[k] : B[B.size() - 1 - k];
                if (a == b || !seen.insert({std::min(a, b), std::max(a, b)}).second) continue;
                out.sewing.push_back({a, b, seamIndex});
            }
            ++seamIndex;
            ++out.seamsBuilt;
        }
        out.flatMesh.computeNormals();
        out.placedMesh.computeNormals();
        return out;
    }

private:
    // Curve parameters of n + 1 points equally spaced in ARC LENGTH (Bezier parameterisation is not uniform, which
    // would otherwise produce millimetre-scale boundary segments near strongly curved ends).
    static std::vector<float> arcLengthParameters(const Curve2D& curve, int n) {
        constexpr int dense = 256;
        std::vector<float> cumulative(dense + 1, 0.0f);
        Vec2 prev = curve.evaluate(0.0f);
        for (int i = 1; i <= dense; ++i) {
            const Vec2 p = curve.evaluate(static_cast<float>(i) / dense);
            cumulative[i] = cumulative[i - 1] + glm::length(p - prev);
            prev = p;
        }
        std::vector<float> out(n + 1, 0.0f);
        out[n] = 1.0f;
        const float total = cumulative[dense];
        for (int k = 1; k < n; ++k) {
            const float target = total * static_cast<float>(k) / static_cast<float>(n);
            const auto it = std::lower_bound(cumulative.begin(), cumulative.end(), target);
            const int i = std::clamp(static_cast<int>(it - cumulative.begin()), 1, dense);
            const float span = std::max(cumulative[i] - cumulative[i - 1], 1e-12f);
            out[k] = (static_cast<float>(i - 1) + (target - cumulative[i - 1]) / span) / dense;
        }
        return out;
    }

    static void meshPanel(const Panel& panel, size_t panelIndex, const PanelArrangement& arrangement,
                          const std::map<std::pair<size_t, uint64_t>, int>& segments, float spacing, bool recoverOutline, SewnGarment& out) {
        std::vector<Vec2> points;                    // boundary first, then interior
        std::vector<Vec2> outline;
        std::vector<std::pair<int, int>> boundarySegments;
        for (const auto& e : panel.semanticEdges) {
            if (!e.curve) continue;
            const int n = segments.at({panelIndex, e.id.value});
            const std::vector<float> params = arcLengthParameters(*e.curve, n);
            std::vector<int> local;
            for (int k = 0; k <= n; ++k) {
                const Vec2 q = e.curve->evaluate(params[k]);
                int idx = -1;
                // Edge endpoints coincide with the neighbouring edge's endpoints: reuse those points.
                for (int j = 0; j < static_cast<int>(points.size()); ++j)
                    if (glm::length(points[j] - q) < 1e-5f) { idx = j; break; }
                if (idx < 0) { idx = static_cast<int>(points.size()); points.push_back(q); outline.push_back(q); }
                if (!local.empty() && local.back() != idx) boundarySegments.push_back({local.back(), idx});
                local.push_back(idx);
            }
            out.edgeVertices[{panelIndex, e.id.value}] = std::vector<uint32_t>(local.begin(), local.end());  // remapped below
            out.edgeNames[{panelIndex, e.id.value}] = e.name;
        }
        const size_t boundaryCount = points.size();
        if (boundaryCount < 3) { out.warnings.push_back("panel " + panel.name + " has no outline"); return; }

        // Interior lattice, kept away from the outline.
        Vec2 lo(1e30f), hi(-1e30f);
        for (auto& p : outline) { lo = glm::min(lo, p); hi = glm::max(hi, p); }
        const float dy = spacing * 0.8660254f;
        int row = 0;
        for (float y = lo.y + 0.5f * dy; y < hi.y; y += dy, ++row) {
            for (float x = lo.x + ((row & 1) ? 0.5f * spacing : 0.0f); x < hi.x; x += spacing) {
                const Vec2 q(x, y);
                if (!sewn_detail::pointInPolygon(q, outline)) continue;
                float dmin = 1e30f;
                for (auto& s : boundarySegments) dmin = std::min(dmin, sewn_detail::distanceToSegment(q, points[s.first], points[s.second]));
                if (dmin > 0.6f * spacing) points.push_back(q);
            }
        }

        auto tris = sewn_detail::delaunay(points);
        std::vector<std::array<int, 3>> kept;
        for (auto& t : tris) {
            const Vec2 c = (points[t[0]] + points[t[1]] + points[t[2]]) / 3.0f;
            if (sewn_detail::pointInPolygon(c, outline)) kept.push_back(t);
        }
        auto missingSegments = [&]() {
            std::set<std::pair<int, int>> present;
            for (auto& t : kept) for (int k = 0; k < 3; ++k) present.insert({std::min(t[k], t[(k + 1) % 3]), std::max(t[k], t[(k + 1) % 3])});
            size_t n = 0;
            for (auto& s : boundarySegments)
                if (!present.count({std::min(s.first, s.second), std::max(s.first, s.second)})) ++n;
            return n;
        };
        size_t missing = missingSegments();
        if (missing > 0 && recoverOutline) {
            std::vector<int> ring;
            for (const auto& s : boundarySegments) ring.push_back(s.first);
            cdt::Triangulation constrained;
            if (constrained.build(points, ring)) {
                kept = constrained.triangles();
                missing = missingSegments();
                ++out.recoveredPanels;
            }
        }
        out.missingBoundarySegments += missing;
        out.panelMissing.push_back(missing);

        const uint32_t base = static_cast<uint32_t>(out.flatMesh.vertices.size());
        for (const Vec2& q : points) {
            out.flatMesh.vertices.push_back(Vec3(q.x, q.y, 0.0f));
            out.flatMesh.uvs.push_back(q);
            out.placedMesh.vertices.push_back(arrangement.place(q));
            out.placedMesh.uvs.push_back(q);
            out.vertexPanel.push_back(static_cast<uint32_t>(panelIndex));
        }
        bool flip = arrangement.back;
        if (arrangement.outwardHint) {
            float facing = 0.0f;
            for (auto& t : kept) {
                const Vec3 a = arrangement.place(points[t[0]]), b = arrangement.place(points[t[1]]), c = arrangement.place(points[t[2]]);
                facing += glm::dot(glm::cross(b - a, c - a), arrangement.outwardHint((a + b + c) / 3.0f));
            }
            flip = facing < 0.0f;
        }
        for (auto& t : kept) {
            const std::array<uint32_t, 3> tri = flip
                ? std::array<uint32_t, 3>{base + t[0], base + t[2], base + t[1]}
                : std::array<uint32_t, 3>{base + t[0], base + t[1], base + t[2]};
            for (uint32_t v : tri) { out.flatMesh.indices.push_back(v); out.placedMesh.indices.push_back(v); }
        }
        for (const auto& e : panel.semanticEdges) {
            auto it = out.edgeVertices.find({panelIndex, e.id.value});
            if (it == out.edgeVertices.end()) continue;
            for (auto& v : it->second) v += base;
        }
    }
};

} // namespace clo3d
