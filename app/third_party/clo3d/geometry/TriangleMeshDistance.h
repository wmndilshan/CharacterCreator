#pragma once
// Closest-point / signed-distance queries against a static triangle mesh, accelerated by an AABB BVH WITH pruning.
//
// Phase 7 milestone M0 (audit/phase7_internal_blockers/mesh_body_collision_design.md, component C2). Geometry only;
// not referenced by any solver or by the desktop app. Corrects the defects measured in cpp/physics/BodyBVH.h
// (audit/phase7_internal_blockers/results/D_bodybvh_defects.jsonl): exact closest point on the TRIANGLE (not its plane),
// AABB-distance pruning, a scale-free degeneracy test, and a signed distance.
//
// Signed distance: sign of dot(p - closest, pseudoNormal(feature)) with angle-weighted vertex pseudo-normals and
// edge pseudo-normals = sum of the two face normals (Baerentzen & Aanaes, IEEE TVCG 11(3), 2005). This is correct only
// for a closed, edge-manifold, consistently oriented mesh; signed queries are therefore enabled only when the mesh
// passes those checks (analyzeTriangleMesh), and the sign convention follows the winding (outward winding => positive
// outside). Degenerate triangles are excluded from queries; on a closed manifold every point of a degenerate triangle
// lies on an edge shared with a non-degenerate neighbour, so no surface point is lost.
#include "Mesh.h"
#include "ObjImporter.h"        // analyzeTriangleMesh
#include "TriangleDistance.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <utility>
#include <vector>

namespace clo3d {

struct MeshDistanceQuery {
    bool found = false;                 // false: no triangle within maxDistance
    double distance = 0.0;              // unsigned, >= 0
    double signedDistance = 0.0;        // valid only if hasSign
    bool hasSign = false;
    DVec3 closestPoint{0.0};
    DVec3 normal{0.0};                  // pseudo-normal of the closest feature (unit), oriented by winding
    uint32_t triangle = 0;
    TriangleFeature feature = TriangleFeature::Face;
    size_t trianglesTested = 0;         // instrumentation: proves pruning in tests
};

class TriangleMeshDistance {
public:
    // Returns false (and leaves the object empty) for an empty mesh. Signed queries are enabled iff the mesh is closed,
    // edge-manifold and consistently oriented.
    bool build(const std::vector<Vec3>& vertices, const std::vector<uint32_t>& indices) {
        *this = TriangleMeshDistance();
        if (vertices.empty() || indices.size() < 3) return false;
        m_v.reserve(vertices.size()); for (auto& v : vertices) m_v.push_back(DVec3(v));
        m_report = analyzeTriangleMesh(vertices, indices);
        m_signed = m_report.closed() && m_report.consistentlyOriented();

        const size_t nt = indices.size() / 3;
        std::vector<DVec3> vn(m_v.size(), DVec3(0.0));
        std::map<std::pair<uint32_t, uint32_t>, DVec3> en;
        for (size_t t = 0; t < nt; ++t) {
            uint32_t id[3] = {indices[3 * t], indices[3 * t + 1], indices[3 * t + 2]};
            DVec3 a = m_v[id[0]], b = m_v[id[1]], c = m_v[id[2]];
            DVec3 n = glm::cross(b - a, c - a); double l = glm::length(n);
            double L = std::max({glm::length(b - a), glm::length(c - b), glm::length(a - c)});
            bool degenerate = id[0] == id[1] || id[1] == id[2] || id[2] == id[0] || !(l > 2e-12 * L * L);
            if (degenerate) { m_degenerate++; continue; }
            n /= l;
            Tri tr; tr.v[0] = id[0]; tr.v[1] = id[1]; tr.v[2] = id[2]; tr.n = n; tr.source = (uint32_t)t;
            m_tris.push_back(tr);
            for (int k = 0; k < 3; ++k) {   // angle-weighted vertex pseudo-normal
                DVec3 e1 = m_v[id[(k + 1) % 3]] - m_v[id[k]], e2 = m_v[id[(k + 2) % 3]] - m_v[id[k]];
                double ang = std::acos(glm::clamp(glm::dot(e1, e2) / (glm::length(e1) * glm::length(e2)), -1.0, 1.0));
                vn[id[k]] += ang * n;
                uint32_t u = id[k], w = id[(k + 1) % 3]; en[{std::min(u, w), std::max(u, w)}] += n;
            }
        }
        if (m_tris.empty()) { *this = TriangleMeshDistance(); return false; }
        for (auto& t : m_tris) {
            for (int k = 0; k < 3; ++k) {
                t.vn[k] = safeNormalize(vn[t.v[k]], t.n);
                uint32_t u = t.v[k], w = t.v[(k + 1) % 3]; t.en[k] = safeNormalize(en[{std::min(u, w), std::max(u, w)}], t.n);
            }
        }
        // BVH: centroid-median split along the longest axis, leaves of <= 4 triangles.
        m_order.resize(m_tris.size()); for (size_t i = 0; i < m_order.size(); ++i) m_order[i] = (uint32_t)i;
        m_nodes.reserve(2 * m_tris.size());
        buildNode(0, (uint32_t)m_tris.size());
        return true;
    }

    bool signedQueriesSupported() const { return m_signed; }
    const MeshTopologyReport& report() const { return m_report; }
    size_t degenerateTrianglesExcluded() const { return m_degenerate; }
    size_t triangleCount() const { return m_tris.size(); }

    // Nearest surface point within maxDistance (pass +inf for an unbounded query).
    MeshDistanceQuery query(const Vec3& pf, double maxDistance = std::numeric_limits<double>::infinity()) const {
        MeshDistanceQuery q; if (m_nodes.empty()) return q;
        const DVec3 p(pf);
        double best2 = std::isfinite(maxDistance) ? maxDistance * maxDistance : std::numeric_limits<double>::infinity();
        TriangleClosestPoint bestCp; uint32_t bestTri = UINT32_MAX;
        uint32_t stack[128]; int sp = 0; stack[sp++] = 0;
        while (sp) {
            const Node& nd = m_nodes[stack[--sp]];
            if (boxDistance2(nd, p) > best2) continue;                       // pruning
            if (nd.count) {
                for (uint32_t k = 0; k < nd.count; ++k) {
                    const Tri& t = m_tris[m_order[nd.first + k]]; ++q.trianglesTested;
                    TriangleClosestPoint cp = closestPointOnTriangle(p, m_v[t.v[0]], m_v[t.v[1]], m_v[t.v[2]]);
                    if (cp.distanceSquared < best2) { best2 = cp.distanceSquared; bestCp = cp; bestTri = m_order[nd.first + k]; }
                }
            } else {                                                         // visit the nearer child first
                uint32_t L = nd.left, Rr = nd.right;
                double dl = boxDistance2(m_nodes[L], p), dr = boxDistance2(m_nodes[Rr], p);
                if (dl < dr) std::swap(L, Rr);
                if (sp + 2 > 128) break;   // cannot happen for a median-split tree below 2^60 triangles
                stack[sp++] = L; stack[sp++] = Rr;
            }
        }
        if (bestTri == UINT32_MAX) return q;
        const Tri& t = m_tris[bestTri];
        q.found = true; q.distance = std::sqrt(bestCp.distanceSquared); q.closestPoint = bestCp.point;
        q.triangle = t.source; q.feature = bestCp.feature;
        switch (bestCp.feature) {
            case TriangleFeature::Face: q.normal = t.n; break;
            case TriangleFeature::VertexA: q.normal = t.vn[0]; break;
            case TriangleFeature::VertexB: q.normal = t.vn[1]; break;
            case TriangleFeature::VertexC: q.normal = t.vn[2]; break;
            case TriangleFeature::EdgeAB: q.normal = t.en[0]; break;
            case TriangleFeature::EdgeBC: q.normal = t.en[1]; break;
            case TriangleFeature::EdgeCA: q.normal = t.en[2]; break;
        }
        if (m_signed) { q.hasSign = true; q.signedDistance = glm::dot(p - q.closestPoint, q.normal) < 0.0 ? -q.distance : q.distance; }
        return q;
    }

    // Reference implementation for tests: same per-triangle routine, no BVH.
    MeshDistanceQuery queryBruteForce(const Vec3& pf) const {
        MeshDistanceQuery q; const DVec3 p(pf); double best2 = std::numeric_limits<double>::infinity();
        for (const Tri& t : m_tris) { ++q.trianglesTested;
            TriangleClosestPoint cp = closestPointOnTriangle(p, m_v[t.v[0]], m_v[t.v[1]], m_v[t.v[2]]);
            if (cp.distanceSquared < best2) { best2 = cp.distanceSquared; q.found = true; q.closestPoint = cp.point; q.triangle = t.source; q.feature = cp.feature; } }
        q.distance = std::sqrt(best2); return q;
    }

private:
    struct Tri { uint32_t v[3]; DVec3 n, vn[3], en[3]; uint32_t source; };
    struct Node { DVec3 lo, hi; uint32_t left = 0, right = 0, first = 0, count = 0; };

    static DVec3 safeNormalize(const DVec3& v, const DVec3& fallback) { double l = glm::length(v); return l > 0.0 ? v / l : fallback; }
    static double boxDistance2(const Node& n, const DVec3& p) { DVec3 d = glm::max(glm::max(n.lo - p, p - n.hi), DVec3(0.0)); return glm::dot(d, d); }

    uint32_t buildNode(uint32_t first, uint32_t count) {
        uint32_t idx = (uint32_t)m_nodes.size(); m_nodes.emplace_back();
        DVec3 lo(std::numeric_limits<double>::infinity()), hi(-std::numeric_limits<double>::infinity()), clo = lo, chi = hi;
        for (uint32_t k = 0; k < count; ++k) { const Tri& t = m_tris[m_order[first + k]]; DVec3 c(0.0);
            for (int j = 0; j < 3; ++j) { lo = glm::min(lo, m_v[t.v[j]]); hi = glm::max(hi, m_v[t.v[j]]); c += m_v[t.v[j]] / 3.0; }
            clo = glm::min(clo, c); chi = glm::max(chi, c); }
        m_nodes[idx].lo = lo; m_nodes[idx].hi = hi;
        if (count <= 4) { m_nodes[idx].first = first; m_nodes[idx].count = count; return idx; }
        DVec3 ext = chi - clo; int ax = ext.x >= ext.y && ext.x >= ext.z ? 0 : (ext.y >= ext.z ? 1 : 2);
        auto cen = [&](uint32_t ti) { const Tri& t = m_tris[ti]; return m_v[t.v[0]][ax] + m_v[t.v[1]][ax] + m_v[t.v[2]][ax]; };
        uint32_t mid = first + count / 2;
        std::nth_element(m_order.begin() + first, m_order.begin() + mid, m_order.begin() + first + count,
                         [&](uint32_t a, uint32_t b) { return cen(a) < cen(b); });
        uint32_t l = buildNode(first, mid - first), r = buildNode(mid, first + count - mid);
        m_nodes[idx].left = l; m_nodes[idx].right = r;
        return idx;
    }

    std::vector<DVec3> m_v;
    std::vector<Tri> m_tris;
    std::vector<uint32_t> m_order;
    std::vector<Node> m_nodes;
    MeshTopologyReport m_report;
    bool m_signed = false;
    size_t m_degenerate = 0;
};

} // namespace clo3d
