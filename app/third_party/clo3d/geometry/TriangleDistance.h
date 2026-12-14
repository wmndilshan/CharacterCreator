#pragma once
// Exact closest point on a triangle (Ericson, "Real-Time Collision Detection", 2005, sec. 5.1.5), evaluated in double
// precision, reporting WHICH feature (vertex / edge / face) the closest point lies on. The feature is needed for
// pseudo-normal signed distance (TriangleMeshDistance.h).
//
// Phase 7 milestone M0 (audit/phase7_internal_blockers/mesh_body_collision_design.md): geometry only. Not referenced
// by any solver or by the desktop app. Unlike BodyCollisionBVHCPP::queryClosestPoint (cpp/physics/BodyBVH.h), which
// projects onto the triangle's PLANE, this clamps to the triangle itself.
#include <glm/glm.hpp>
#include <cstdint>

namespace clo3d {

using DVec3 = glm::dvec3;

// Feature codes: vertices 0..2 (A, B, C), edges 3..5 (AB, BC, CA), face 6.
enum class TriangleFeature : uint8_t { VertexA = 0, VertexB = 1, VertexC = 2, EdgeAB = 3, EdgeBC = 4, EdgeCA = 5, Face = 6 };

struct TriangleClosestPoint {
    DVec3 point{0.0};
    DVec3 barycentric{1.0, 0.0, 0.0};   // weights of A, B, C (sum to 1)
    TriangleFeature feature = TriangleFeature::VertexA;
    double distanceSquared = 0.0;
};

// Handles degenerate (zero-area or collinear) triangles: the region tests then resolve to a vertex or an edge.
inline TriangleClosestPoint closestPointOnTriangle(const DVec3& p, const DVec3& a, const DVec3& b, const DVec3& c) {
    TriangleClosestPoint r;
    auto finish = [&](const DVec3& q, double u, double v, double w, TriangleFeature f) {
        r.point = q; r.barycentric = DVec3(u, v, w); r.feature = f; DVec3 d = p - q; r.distanceSquared = glm::dot(d, d); return r;
    };
    const DVec3 ab = b - a, ac = c - a, ap = p - a;
    // Degenerate (collinear / coincident) triangles: Ericson's region tests depend on the SIGNS of the cross terms
    // va, vb, vc, which are pure rounding noise when the triangle has no well-defined plane. Measured: 1.2% wrong
    // results (up to 0.41 x triangle size) on floating-point-collinear triangles before this guard
    // (audit/phase7_internal_blockers/src/check_collinear_truth.cpp). If sin(angle(ab, ac)) <= 1e-10 the point set is
    // the union of the three edges to within a width of 1e-10 x edge length, so take the exact minimum over the edges.
    {
        const DVec3 n = glm::cross(ab, ac);
        const double nn = glm::dot(n, n), s = glm::dot(ab, ab) * glm::dot(ac, ac);
        if (!(nn > 1e-20 * s)) {
            auto seg = [&](const DVec3& s0, const DVec3& s1, double& t) {
                DVec3 d = s1 - s0; double L = glm::dot(d, d); t = L > 0.0 ? glm::clamp(glm::dot(p - s0, d) / L, 0.0, 1.0) : 0.0; return s0 + t * d;
            };
            double t0, t1, t2; DVec3 q0 = seg(a, b, t0), q1 = seg(b, c, t1), q2 = seg(c, a, t2);
            double e0 = glm::dot(p - q0, p - q0), e1 = glm::dot(p - q1, p - q1), e2 = glm::dot(p - q2, p - q2);
            if (e0 <= e1 && e0 <= e2) return finish(q0, 1 - t0, t0, 0, TriangleFeature::EdgeAB);
            if (e1 <= e2) return finish(q1, 0, 1 - t1, t1, TriangleFeature::EdgeBC);
            return finish(q2, t2, 0, 1 - t2, TriangleFeature::EdgeCA);
        }
    }
    const double d1 = glm::dot(ab, ap), d2 = glm::dot(ac, ap);
    if (d1 <= 0.0 && d2 <= 0.0) return finish(a, 1, 0, 0, TriangleFeature::VertexA);

    const DVec3 bp = p - b;
    const double d3 = glm::dot(ab, bp), d4 = glm::dot(ac, bp);
    if (d3 >= 0.0 && d4 <= d3) return finish(b, 0, 1, 0, TriangleFeature::VertexB);

    const double vc = d1 * d4 - d3 * d2;
    if (vc <= 0.0 && d1 >= 0.0 && d3 <= 0.0) {
        const double v = d1 / (d1 - d3);
        return finish(a + v * ab, 1 - v, v, 0, TriangleFeature::EdgeAB);
    }

    const DVec3 cp = p - c;
    const double d5 = glm::dot(ab, cp), d6 = glm::dot(ac, cp);
    if (d6 >= 0.0 && d5 <= d6) return finish(c, 0, 0, 1, TriangleFeature::VertexC);

    const double vb = d5 * d2 - d1 * d6;
    if (vb <= 0.0 && d2 >= 0.0 && d6 <= 0.0) {
        const double w = d2 / (d2 - d6);
        return finish(a + w * ac, 1 - w, 0, w, TriangleFeature::EdgeCA);
    }

    const double va = d3 * d6 - d5 * d4;
    if (va <= 0.0 && (d4 - d3) >= 0.0 && (d5 - d6) >= 0.0) {
        const double w = (d4 - d3) / ((d4 - d3) + (d5 - d6));
        return finish(b + w * (c - b), 0, 1 - w, w, TriangleFeature::EdgeBC);
    }

    const double denom = va + vb + vc;
    if (!(denom > 0.0)) {
        // Defensive only: degenerate triangles are handled by the guard at the top, so a non-positive denominator
        // here would indicate an unforeseen numerical case; fall back to the exact edge minimum rather than divide by it.
        auto seg = [&](const DVec3& s0, const DVec3& s1, double& t) {
            DVec3 d = s1 - s0; double L = glm::dot(d, d); t = L > 0.0 ? glm::clamp(glm::dot(p - s0, d) / L, 0.0, 1.0) : 0.0; return s0 + t * d;
        };
        double t0, t1, t2; DVec3 q0 = seg(a, b, t0), q1 = seg(b, c, t1), q2 = seg(c, a, t2);
        double e0 = glm::dot(p - q0, p - q0), e1 = glm::dot(p - q1, p - q1), e2 = glm::dot(p - q2, p - q2);
        if (e0 <= e1 && e0 <= e2) return finish(q0, 1 - t0, t0, 0, TriangleFeature::EdgeAB);
        if (e1 <= e2) return finish(q1, 0, 1 - t1, t1, TriangleFeature::EdgeBC);
        return finish(q2, t2, 0, 1 - t2, TriangleFeature::EdgeCA);
    }
    const double v = vb / denom, w = vc / denom;
    return finish(a + ab * v + ac * w, 1 - v - w, v, w, TriangleFeature::Face);
}

} // namespace clo3d
