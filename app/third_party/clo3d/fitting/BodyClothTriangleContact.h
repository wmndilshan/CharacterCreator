#pragma once
// Triangle-level body-cloth contact response (SCHOOL_UNIFORM_TRIANGLE_CONTACT_IMPLEMENTATION.md).
//
// Body projection (DeformableBodyCollider::project) moves cloth PARTICLES out of the body. A body feature narrower than
// the particle spacing - a finger, the edge of a hand - can pass through a cloth triangle between its particles while
// every particle stays outside (test_arm_cloth_intersection: 52 intersecting pairs, vertex penetration 0). This pass
// resolves those crossings on the cloth's side, the body being kinematic:
//
//  * Body vertex vs cloth face. For a body vertex q with outward normal n, the cloth point p under q (orthogonal
//    projection onto a cloth triangle, inside it) must satisfy n . (p - q) >= thickness: the cloth lies outside the
//    body at q. Only when the cloth faces the vertex (|n . n_cloth| >= kFacing) and the violation is shallower than
//    maxDepth: a deeper "violation" is cloth on the other side of the limb (behind the palm, seen from the back of
//    the hand), which must not be pulled through it.
//  * Body edge vs cloth edge. The closest points of a body edge and a cloth edge closer than thickness, with the cloth
//    point inside the body side of both adjacent body faces' normal (the averaged edge normal n): the same constraint
//    along n.
//
// Corrections move the cloth triangle's (or edge's) particles with barycentric weights b_k and inverse masses w_k
// (dx_k = b_k w_k / sum(b_j^2 w_j) * C * n, the XPBD/PBD point constraint with a kinematic partner). Of the contacts of
// a pass, each particle takes the largest correction only, so adjacent contacts on one particle do not add up to an
// overcorrection (an average was measured to fall behind a finger moving 6 mm per substep: the many small contacts of
// its sides diluted the tip's). Passes repeat until no contact is violated (at most `passes`). Deterministic: fixed
// iteration order, no threads.
#include "../geometry/Mesh.h"
#include "../scene/DeformableBodyCollider.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace clo3d {

struct BodyClothTriangleContactStats {
    size_t vertexFace = 0, edgeEdge = 0;   // contacts corrected in the last solve
    size_t particlesMoved = 0;
    float maxCorrection = 0.0f;
};

class BodyClothTriangleContact {
public:
    float thickness = 0.003f;       // clearance kept between a body feature and the cloth surface
    float maxDepth = 0.008f;        // violations deeper than this are not this pass's (see the header)
    float facing = 0.5f;            // |n_body . n_cloth| needed for a vertex-face contact
    int passes = 4;
    // > 0: a body vertex takes part only if it has at least this clearance to the rest of the body (a hand sunk in or
    // pressed against the thigh leaves no valid place for the cloth: SCHOOL_UNIFORM_HAND_SKIRT_CONTACT_FEASIBILITY.md).
    float minBodyClearance = 0.0f;
    float maxStep = 0.0f;           // > 0: largest displacement of one particle per application (the rest follows in later iterations)

    // bodyVertex: proxy vertices that take part (e.g. the arms); clothTriangles: cloth triangles (particle indices).
    void configure(const std::vector<uint32_t>& bodyVertex, const std::vector<uint32_t>& bodyTriangles, const std::vector<uint32_t>& clothTriangles) {
        bodyVertex_ = bodyVertex;
        cloth_ = clothTriangles;
        // Body edges among the selected triangles (each once), with their two faces for the edge normal.
        std::unordered_map<uint64_t, size_t> index;
        edges_.clear();
        for (size_t t = 0; t + 2 < bodyTriangles.size(); t += 3)
            for (int k = 0; k < 3; ++k) {
                uint32_t a = bodyTriangles[t + k], b = bodyTriangles[t + (k + 1) % 3];
                if (a > b) std::swap(a, b);
                const uint64_t key = (static_cast<uint64_t>(a) << 32) | b;
                const auto it = index.find(key);
                if (it == index.end()) { index.emplace(key, edges_.size()); edges_.push_back({a, b}); }
            }
        clothEdges_.clear();
        std::unordered_map<uint64_t, char> seen;
        for (size_t t = 0; t + 2 < cloth_.size(); t += 3)
            for (int k = 0; k < 3; ++k) {
                uint32_t a = cloth_[t + k], b = cloth_[t + (k + 1) % 3];
                if (a > b) std::swap(a, b);
                if (seen.emplace((static_cast<uint64_t>(a) << 32) | b, 1).second) clothEdges_.push_back({a, b});
            }
    }
    bool configured() const { return !cloth_.empty() && !bodyVertex_.empty(); }
    // Per particle: moved by any pass of the last solve.
    const std::vector<char>& lastMoved() const { return moved_; }

    // Full solve (end of a substep): detection and correction, repeated until no contact is violated (at most `passes`).
    BodyClothTriangleContactStats solve(const DeformableBodyCollider& body, std::vector<Vec3>& P, const std::vector<float>& w) {
        BodyClothTriangleContactStats st;
        if (!configured()) return st;
        moved_.assign(P.size(), 0);
        updateFeasible(body);
        for (int pass = 0; pass < std::max(1, passes); ++pass) {
            buildClothHash(P, 0.0f);
            beginPass(P.size());
            for (uint32_t v : bodyVertex_)
                forCandidates(body.queryVertexPosition(v), [&](uint32_t t) { evalVertexFace(body, v, t, P, w, st, 0.0f, true); });
            for (uint32_t e = 0; e < edges_.size(); ++e) {
                const Vec3 p1 = body.queryVertexPosition(edges_[e][0]), q1 = body.queryVertexPosition(edges_[e][1]);
                forCandidateEdges(glm::min(p1, q1) - Vec3(thickness), glm::max(p1, q1) + Vec3(thickness), [&](uint32_t ce) { evalEdgeEdge(body, e, ce, P, w, st, 0.0f, true); });
            }
            if (!apply(P, st)) break;   // converged: no contact violated
        }
        return st;
    }

    // Predictive contacts (in the constraint iterations): candidate pairs within `margin` of contact are found once per
    // substep against the end-of-substep body pose (detect), then re-evaluated with the current cloth positions after
    // every constraint iteration (iterate), so stretch and bending cannot drag the cloth through a finger between
    // collision passes (measured: without this a 3 mm/substep finger was crossed after 8 substeps through the solver).
    // The constraint and its normal are the same as solve()'s; the body normal fixes the side.
    void detect(const DeformableBodyCollider& body, const std::vector<Vec3>& P, float margin) {
        vfPairs_.clear(); eePairs_.clear();
        if (!configured()) return;
        updateFeasible(body);
        buildClothHash(P, margin);
        BodyClothTriangleContactStats dummy;
        for (uint32_t v : bodyVertex_)
            forCandidates(body.queryVertexPosition(v), [&](uint32_t t) { if (evalVertexFace(body, v, t, P, w0_, dummy, margin, false)) vfPairs_.push_back({v, t}); });
        for (uint32_t e = 0; e < edges_.size(); ++e) {
            const Vec3 p1 = body.queryVertexPosition(edges_[e][0]), q1 = body.queryVertexPosition(edges_[e][1]);
            forCandidateEdges(glm::min(p1, q1) - Vec3(thickness + margin), glm::max(p1, q1) + Vec3(thickness + margin),
                              [&](uint32_t ce) { if (evalEdgeEdge(body, e, ce, P, w0_, dummy, margin, false)) eePairs_.push_back({e, ce}); });
        }
    }
    BodyClothTriangleContactStats iterate(const DeformableBodyCollider& body, std::vector<Vec3>& P, const std::vector<float>& w) {
        BodyClothTriangleContactStats st;
        if (vfPairs_.empty() && eePairs_.empty()) return st;
        beginPass(P.size());
        for (const auto& pr : vfPairs_) evalVertexFace(body, pr[0], pr[1], P, w, st, 0.0f, true);
        for (const auto& pr : eePairs_) evalEdgeEdge(body, pr[0], pr[1], P, w, st, 0.0f, true);
        apply(P, st);
        return st;
    }
    size_t predictedPairs() const { return vfPairs_.size() + eePairs_.size(); }

private:
    void updateFeasible(const DeformableBodyCollider& body) {
        if (minBodyClearance <= 0.0f) { infeasible_.clear(); return; }
        infeasible_.assign(body.vertexCount(), 0);
        for (uint32_t v : bodyVertex_) infeasible_[v] = body.clearanceToNonArm(v, minBodyClearance + 0.01f) < minBodyClearance ? 1 : 0;
    }
    bool feasibleVertex(uint32_t v) const { return infeasible_.empty() || !infeasible_[v]; }
    void beginPass(size_t n) { delta_.assign(n, Vec3(0.0f)); count_.assign(n, 0); if (moved_.size() != n) moved_.assign(n, 0); }
    // Applies the largest correction of each particle; false if nothing was violated.
    bool apply(std::vector<Vec3>& P, BodyClothTriangleContactStats& st) {
        bool any = false;
        for (size_t i = 0; i < P.size(); ++i) {
            if (!count_[i]) continue;
            any = true;
            const float len = glm::length(delta_[i]);
            if (maxStep > 0.0f && len > maxStep) delta_[i] *= maxStep / len;
            P[i] += delta_[i];
            moved_[i] = 1;
            ++st.particlesMoved;
            st.maxCorrection = std::max(st.maxCorrection, glm::length(delta_[i]));
        }
        return any;
    }

    // Body vertex v vs cloth triangle t. correct: violated contacts (C > 0) are added; otherwise returns whether the pair
    // is within `margin` of being one (predictive candidate).
    bool evalVertexFace(const DeformableBodyCollider& body, uint32_t v, uint32_t t, const std::vector<Vec3>& P, const std::vector<float>& w,
                        BodyClothTriangleContactStats& st, float margin, bool correct) {
        if (!feasibleVertex(v)) return false;
        const Vec3 q = body.queryVertexPosition(v), n = body.queryVertexNormal(v);
        const uint32_t i0 = cloth_[3 * t], i1 = cloth_[3 * t + 1], i2 = cloth_[3 * t + 2];
        const Vec3 a = P[i0], b = P[i1], c = P[i2];
        Vec3 nc = glm::cross(b - a, c - a);
        const float l = glm::length(nc);
        if (l < 1e-12f) return false;
        nc /= l;
        if (std::abs(glm::dot(n, nc)) < facing) return false;
        // Orthogonal projection of q onto the cloth plane, inside the triangle.
        const Vec3 foot = q - nc * glm::dot(q - a, nc);
        Vec3 bary;
        if (!barycentricInside(foot, a, b, c, bary)) return false;
        // Contact normal: the face normal, turned to the outside of the body at q (the body normal picks the side). The
        // signed distance is measured along it: the true clearance between the vertex and the face.
        const Vec3 dir = glm::dot(nc, n) >= 0.0f ? nc : -nc;
        const float d = glm::dot(foot - q, dir);
        const float C = thickness - d;          // > 0: violated
        const float window = maxDepth + thickness;
        if (!correct) return C > -margin && C <= window + margin;
        if (C <= 0.0f || C > window) return false;
        addPoint({i0, i1, i2}, bary, dir, C, w);
        ++st.vertexFace;
        return true;
    }

    // Body edge e vs cloth edge ce (interior closest points; the ends are vertex-face cases).
    bool evalEdgeEdge(const DeformableBodyCollider& body, uint32_t e, uint32_t ce, const std::vector<Vec3>& P, const std::vector<float>& w,
                      BodyClothTriangleContactStats& st, float margin, bool correct) {
        if (!feasibleVertex(edges_[e][0]) || !feasibleVertex(edges_[e][1])) return false;
        const Vec3 p1 = body.queryVertexPosition(edges_[e][0]), q1 = body.queryVertexPosition(edges_[e][1]);
        Vec3 n = body.queryVertexNormal(edges_[e][0]) + body.queryVertexNormal(edges_[e][1]);
        const float nl = glm::length(n);
        if (nl < 1e-9f) return false;
        n /= nl;
        const uint32_t i0 = clothEdges_[ce][0], i1 = clothEdges_[ce][1];
        float s, t;
        closestSegments(p1, q1, P[i0], P[i1], s, t);
        if (s <= 0.0f || s >= 1.0f || t <= 0.0f || t >= 1.0f) return false;
        const Vec3 pb = p1 + (q1 - p1) * s, pc = P[i0] + (P[i1] - P[i0]) * t;
        // Contact normal: perpendicular to both edges, turned to the outside of the body (edge normal n picks the side).
        Vec3 dir = glm::cross(q1 - p1, P[i1] - P[i0]);
        const float dl = glm::length(dir);
        if (dl < 1e-12f) return false;   // parallel edges: vertex-face covers them
        dir /= dl;
        if (glm::dot(dir, n) < 0.0f) dir = -dir;
        if (std::abs(glm::dot(dir, n)) < facing) return false;   // n nearly along the edges' common normal plane: ambiguous side
        const float d = glm::dot(pc - pb, dir);
        const float C = thickness - d;
        const float window = maxDepth + thickness;
        if (!correct) return C > -margin && C <= window + margin;
        if (C <= 0.0f || C > window) return false;
        addPoint({i0, i1, i1}, Vec3(1.0f - t, t, 0.0f), dir, C, w);
        ++st.edgeEdge;
        return true;
    }

    void addPoint(std::array<uint32_t, 3> id, const Vec3& bary, const Vec3& n, float C, const std::vector<float>& w) {
        float denom = 0.0f;
        for (int k = 0; k < 3; ++k) if (bary[k] > 0.0f) denom += bary[k] * bary[k] * w[id[k]];
        if (denom <= 1e-12f) return;
        for (int k = 0; k < 3; ++k) {
            if (bary[k] <= 0.0f || w[id[k]] <= 0.0f) continue;
            if (k == 2 && id[2] == id[1]) continue;   // edge contact: two particles
            const Vec3 dx = n * (C * bary[k] * w[id[k]] / denom);
            if (!count_[id[k]] || glm::dot(dx, dx) > glm::dot(delta_[id[k]], delta_[id[k]])) delta_[id[k]] = dx;
            ++count_[id[k]];
        }
    }

    static bool barycentricInside(const Vec3& p, const Vec3& a, const Vec3& b, const Vec3& c, Vec3& bary) {
        const Vec3 v0 = b - a, v1 = c - a, v2 = p - a;
        const float d00 = glm::dot(v0, v0), d01 = glm::dot(v0, v1), d11 = glm::dot(v1, v1), d20 = glm::dot(v2, v0), d21 = glm::dot(v2, v1);
        const float den = d00 * d11 - d01 * d01;
        if (!(std::abs(den) > 1e-20f)) return false;
        const float v = (d11 * d20 - d01 * d21) / den, u = (d00 * d21 - d01 * d20) / den;
        bary = Vec3(1.0f - v - u, v, u);
        return bary.x >= 0.0f && bary.y >= 0.0f && bary.z >= 0.0f;
    }

    static void closestSegments(const Vec3& p1, const Vec3& q1, const Vec3& p2, const Vec3& q2, float& s, float& t) {
        const Vec3 d1 = q1 - p1, d2 = q2 - p2, r = p1 - p2;
        const float a = glm::dot(d1, d1), e = glm::dot(d2, d2), f = glm::dot(d2, r), c = glm::dot(d1, r), b = glm::dot(d1, d2);
        const float den = a * e - b * b;
        if (a <= 1e-14f || e <= 1e-14f || den <= 1e-14f) { s = t = -1.0f; return; }   // degenerate or parallel: vertex-face covers it
        s = std::clamp((b * f - c * e) / den, 0.0f, 1.0f);
        t = (b * s + f) / e;
        if (t < 0.0f) { t = 0.0f; s = std::clamp(-c / a, 0.0f, 1.0f); }
        else if (t > 1.0f) { t = 1.0f; s = std::clamp((b - c) / a, 0.0f, 1.0f); }
    }

    // Uniform hash of cloth triangles and edges (cell 2 cm), rebuilt per pass.
    static constexpr float kCell = 0.02f;
    static int64_t key(int64_t x, int64_t y, int64_t z) { return (x * 73856093) ^ (y * 19349663) ^ (z * 83492791); }
    static int64_t cell(float v) { return static_cast<int64_t>(std::floor(v / kCell)); }
    void buildClothHash(const std::vector<Vec3>& P, float margin) {
        triHash_.clear(); edgeHash_.clear();
        const float r = maxDepth + thickness + margin;
        for (uint32_t t = 0; 3 * t + 2 < cloth_.size(); ++t) {
            const Vec3 a = P[cloth_[3 * t]], b = P[cloth_[3 * t + 1]], c = P[cloth_[3 * t + 2]];
            insert(triHash_, glm::min(glm::min(a, b), c) - Vec3(r), glm::max(glm::max(a, b), c) + Vec3(r), t);
        }
        for (uint32_t e = 0; e < clothEdges_.size(); ++e) {
            const Vec3 a = P[clothEdges_[e][0]], b = P[clothEdges_[e][1]];
            insert(edgeHash_, glm::min(a, b) - Vec3(r), glm::max(a, b) + Vec3(r), e);
        }
    }
    static void insert(std::unordered_map<int64_t, std::vector<uint32_t>>& h, const Vec3& lo, const Vec3& hi, uint32_t item) {
        for (int64_t x = cell(lo.x); x <= cell(hi.x); ++x)
            for (int64_t y = cell(lo.y); y <= cell(hi.y); ++y)
                for (int64_t z = cell(lo.z); z <= cell(hi.z); ++z) h[key(x, y, z)].push_back(item);
    }
    template <class F> void forCandidates(const Vec3& q, F&& f) const {
        const auto it = triHash_.find(key(cell(q.x), cell(q.y), cell(q.z)));
        if (it == triHash_.end()) return;
        for (uint32_t t : it->second) f(t);
    }
    template <class F> void forCandidateEdges(const Vec3& lo, const Vec3& hi, F&& f) {
        if (stamp_.size() != clothEdges_.size()) { stamp_.assign(clothEdges_.size(), 0); epoch_ = 0; }
        if (++epoch_ == 0) { std::fill(stamp_.begin(), stamp_.end(), 0u); epoch_ = 1; }
        for (int64_t x = cell(lo.x); x <= cell(hi.x); ++x)
            for (int64_t y = cell(lo.y); y <= cell(hi.y); ++y)
                for (int64_t z = cell(lo.z); z <= cell(hi.z); ++z) {
                    const auto it = edgeHash_.find(key(x, y, z));
                    if (it == edgeHash_.end()) continue;
                    for (uint32_t e : it->second) if (stamp_[e] != epoch_) { stamp_[e] = epoch_; f(e); }
                }
    }

    std::vector<uint32_t> bodyVertex_;
    std::vector<std::array<uint32_t, 2>> edges_;
    std::vector<uint32_t> cloth_;
    std::vector<std::array<uint32_t, 2>> clothEdges_;
    std::unordered_map<int64_t, std::vector<uint32_t>> triHash_, edgeHash_;
    std::vector<uint32_t> stamp_;
    uint32_t epoch_ = 0;
    std::vector<Vec3> delta_;
    std::vector<int> count_;
    std::vector<char> moved_;
    std::vector<char> infeasible_;   // per proxy vertex: below minBodyClearance in the current pose
    std::vector<std::array<uint32_t, 2>> vfPairs_, eePairs_;   // predictive candidates (body vertex, cloth triangle) / (body edge, cloth edge)
    std::vector<float> w0_;
};

}  // namespace clo3d
