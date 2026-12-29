#pragma once
// Triangle-based cloth collision (docs/engineering/CONTINUOUS_CLOTH_SELF_COLLISION.md).
//
// Complements the solver's particle self-collision (XPBDClothSolver::resolveSelfCollisions: particles >= 2 r apart),
// which cannot stop a particle or an edge passing through the interior of a triangle of another cloth layer: with a
// 5 cm saree grid, layers 9 mm apart cross freely between the particles. Two mechanisms, both position based and run
// once per XPBD substep after body projection (GarmentSimulation substep hook):
//
//  * Layer collision (explicit collision matrix, ClothLayerPair{inner, outer}): every particle of the outer layer is
//    kept at >= thickness on the outward side of the inner layer's surface. The closest point may lie inside a
//    triangle, on an interior edge or at an interior vertex (the earlier face-only test let particles pass at
//    triangle edges); the side is measured along the inner layer's smooth (vertex-interpolated) outward normal.
//    Closest points on the inner layer's BOUNDARY (neckline, hem, sleeve openings) are skipped: the outer cloth may
//    legitimately pass around a boundary. A continuous test catches particles that crossed a triangle within the
//    substep (segment start -> end against the triangle). One-way: the inner garment is supported by the body; the
//    outer particle is moved and its inward normal velocity removed (inelastic contact).
//  * Self-collision of a layer (vertex-triangle + edge-edge): pairs closer than `selfThickness` are separated,
//    mass-weighted, on the side they were on at the start of the substep (history-based side, so a pair that crossed
//    within the substep is moved back rather than pushed through). Topology-aware exclusion: elements of the same
//    panel closer than `restExclusion` in the flat pattern never collide (a fold, or neighbouring triangles,
//    legitimately bring them together); elements sharing a vertex are always excluded. The push moves the start-of-
//    substep positions by the same amount (no velocity is injected) and then removes the approaching relative normal
//    velocity (inelastic).
//
// Broad phase: uniform spatial hash of triangle / edge bounding boxes rebuilt every pass (cloth moves every substep).
#include "../geometry/Mesh.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <map>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace clo3d {

struct ClothLayerPair { uint8_t inner = 0, outer = 1; float thickness = 0.006f; float friction = 0.0f; };

// Contact solve (CONTACT_AWARE_XPBD_ANALYSIS.md). Projection: contacts are position projections (the original
// behaviour). XPBD: unilateral XPBD constraints C = d - thickness >= 0 with an accumulated multiplier clamped to
// lambda >= 0 (a push applied in one iteration can be released in a later one when the cloth constraints move the pair
// apart), optional compliance, and position-based Coulomb friction per contact.
enum class ContactSolve : int { Projection = 0, XPBD = 1 };

struct ClothCollisionConfig {
    std::vector<ClothLayerPair> layerPairs;   // collision matrix entries (empty: no layer collision)
    std::vector<uint8_t> selfLayers;          // layers with triangle self-collision
    float selfThickness = 0.003f;
    float restExclusion = 0.02f;              // flat-pattern distance below which same-panel elements do not collide
    float queryRadius = 0.02f;                // layer contact search radius
    float layerRecoveryDepth = 0.75f;         // particles up to this x queryRadius behind the inner layer are recovered
    int passes = 1;
    // Self-collision of a sewn garment (phase 17): particles sewn together count as one point, so a sewn particle is not
    // pushed off the piece it is sewn to, and restExclusion is measured across seams as it is within a piece.
    // false = the original behaviour (only the elements' own particles are neighbours; other panels are never excluded).
    bool weldSeams = false;
    // Self-collision as contact constraints: detected once per substep after prediction (detectSelfContacts) and
    // solved after every constraint iteration (solveSelfContacts), interleaved with stretch / bending. false: one
    // projection per substep after the iterations (leaves the stretch violated where layers rest on each other).
    bool selfInIterations = false;
    bool edgeEdge = true;                     // edge-edge self contacts (vertex-triangle always)
    bool crossingResponse = true;             // also resolve pairs found crossed within a substep (history side)
    // Contact-aware mode (all off by default = the original behaviour):
    ContactSolve contactSolve = ContactSolve::Projection;   // for contacts solved inside the iterations
    float contactCompliance = 0.0f;           // XPBD contact compliance (m/N); 0 = hard
    // Layer pairs also keep the outer cloth off the inner garment's own points, its edges included: without it the edge of a
    // waistband can stand through the middle of a triangle of the top worn over it (phase 19).
    bool layerInnerPoints = false;
    bool layerInIterations = false;           // layer-pair contacts detected per substep, solved in every iteration
    float selfFriction = 0.0f;                // position-based friction coefficient of self contacts (XPBD mode)
    bool contactBeforeStretch = false;        // solve the in-iteration contacts before the stretch constraints
    float detectMargin = 0.5f;                // contacts recorded up to thickness x (1 + margin)
    bool enabled() const { return !layerPairs.empty() || !selfLayers.empty(); }
};

struct ClothCollisionStats {
    size_t layerContacts = 0, layerCrossings = 0, vertexTriangle = 0, edgeEdge = 0;
    double milliseconds = 0.0;
    void add(const ClothCollisionStats& o) {
        layerContacts += o.layerContacts; layerCrossings += o.layerCrossings; vertexTriangle += o.vertexTriangle; edgeEdge += o.edgeEdge;
        milliseconds += o.milliseconds;
    }
};

namespace clothcollision {

// Closest point on triangle abc to p with barycentric coordinates; region: 0 face, 1..3 edge ab / bc / ca,
// 4..6 vertex a / b / c (Ericson, Real-Time Collision Detection 5.1.5).
struct TriPoint { Vec3 q; Vec3 bary; int region; };
inline TriPoint closestOnTriangle(const Vec3& p, const Vec3& a, const Vec3& b, const Vec3& c) {
    const Vec3 ab = b - a, ac = c - a, ap = p - a;
    const float d1 = glm::dot(ab, ap), d2 = glm::dot(ac, ap);
    if (d1 <= 0.0f && d2 <= 0.0f) return {a, Vec3(1, 0, 0), 4};
    const Vec3 bp = p - b;
    const float d3 = glm::dot(ab, bp), d4 = glm::dot(ac, bp);
    if (d3 >= 0.0f && d4 <= d3) return {b, Vec3(0, 1, 0), 5};
    const float vc = d1 * d4 - d3 * d2;
    if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f) { const float v = d1 / (d1 - d3); return {a + ab * v, Vec3(1 - v, v, 0), 1}; }
    const Vec3 cp = p - c;
    const float d5 = glm::dot(ab, cp), d6 = glm::dot(ac, cp);
    if (d6 >= 0.0f && d5 <= d6) return {c, Vec3(0, 0, 1), 6};
    const float vb = d5 * d2 - d1 * d6;
    if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f) { const float w = d2 / (d2 - d6); return {a + ac * w, Vec3(1 - w, 0, w), 3}; }
    const float va = d3 * d6 - d5 * d4;
    if (va <= 0.0f && (d4 - d3) >= 0.0f && (d5 - d6) >= 0.0f) {
        const float sum = (d4 - d3) + (d5 - d6);
        const float w = sum > 0.0f ? (d4 - d3) / sum : 0.0f;   // b == c: no division by zero
        return {b + (c - b) * w, Vec3(0, 1 - w, w), 2};
    }
    // Zero-area (collapsed) triangle: the face formula divides by zero and returned NaN barycentrics, which every
    // caller's "closer than best" test then accepted (NaN compares false). Nearest corner instead.
    const float area = va + vb + vc;
    if (!(std::abs(area) > 1e-30f)) {
        const float da = glm::dot(p - a, p - a), db = glm::dot(p - b, p - b), dc = glm::dot(p - c, p - c);
        if (da <= db && da <= dc) return {a, Vec3(1, 0, 0), 4};
        if (db <= dc) return {b, Vec3(0, 1, 0), 5};
        return {c, Vec3(0, 0, 1), 6};
    }
    const float denom = 1.0f / area;
    const float v = vb * denom, w = vc * denom;
    return {a + ab * v + ac * w, Vec3(1 - v - w, v, w), 0};
}

// Closest points of segments p1q1 and p2q2: parameters s, t in [0, 1] (Ericson 5.1.9).
inline void closestSegments(const Vec3& p1, const Vec3& q1, const Vec3& p2, const Vec3& q2, float& s, float& t) {
    const Vec3 d1 = q1 - p1, d2 = q2 - p2, r = p1 - p2;
    const float a = glm::dot(d1, d1), e = glm::dot(d2, d2), f = glm::dot(d2, r);
    if (a <= 1e-14f && e <= 1e-14f) { s = t = 0.0f; return; }
    if (a <= 1e-14f) { s = 0.0f; t = std::clamp(f / e, 0.0f, 1.0f); return; }
    const float c = glm::dot(d1, r);
    if (e <= 1e-14f) { t = 0.0f; s = std::clamp(-c / a, 0.0f, 1.0f); return; }
    const float b = glm::dot(d1, d2), denom = a * e - b * b;
    s = denom > 1e-14f ? std::clamp((b * f - c * e) / denom, 0.0f, 1.0f) : 0.0f;
    t = (b * s + f) / e;
    if (t < 0.0f) { t = 0.0f; s = std::clamp(-c / a, 0.0f, 1.0f); }
    else if (t > 1.0f) { t = 1.0f; s = std::clamp((b - c) / a, 0.0f, 1.0f); }
}

// Segment x0 -> x1 against triangle abc (Moller-Trumbore); returns the parameter in [0, 1] or -1.
inline float segmentTriangle(const Vec3& x0, const Vec3& x1, const Vec3& a, const Vec3& b, const Vec3& c) {
    const Vec3 d = x1 - x0, e1 = b - a, e2 = c - a, pv = glm::cross(d, e2);
    const float det = glm::dot(e1, pv);
    if (std::abs(det) < 1e-14f) return -1.0f;
    const float inv = 1.0f / det;
    const Vec3 tv = x0 - a;
    const float u = glm::dot(tv, pv) * inv;
    if (u < 0.0f || u > 1.0f) return -1.0f;
    const Vec3 qv = glm::cross(tv, e1);
    const float v = glm::dot(d, qv) * inv;
    if (v < 0.0f || u + v > 1.0f) return -1.0f;
    const float t = glm::dot(e2, qv) * inv;
    return t >= 0.0f && t <= 1.0f ? t : -1.0f;
}

// Flat hashed grid rebuilt by counting sort (no per-cell allocations): items are inserted over the cells of their
// box, cells map to 2^k buckets. Different cells may share a bucket (extra candidates only); callers dedupe.
class SpatialHash {
public:
    explicit SpatialHash(float cell = 0.05f) : cell_(cell) {}
    void begin(float cell, size_t expectedItems) {
        cell_ = cell;
        size_t b = 1024;
        while (b < 2 * expectedItems) b <<= 1;
        mask_ = static_cast<uint32_t>(b - 1);
        pairs_.clear();
    }
    void insert(const Vec3& lo, const Vec3& hi, uint32_t id) {
        auto a = cellOf(lo), b = cellOf(hi);
        clampBox(a, b, hi);
        for (int64_t x = a[0]; x <= b[0]; ++x) for (int64_t y = a[1]; y <= b[1]; ++y) for (int64_t z = a[2]; z <= b[2]; ++z)
            pairs_.push_back({bucket(x, y, z), id});
    }
    void finish() {
        start_.assign(static_cast<size_t>(mask_) + 2, 0);
        for (const auto& p : pairs_) ++start_[p.first + 1];
        for (size_t k = 1; k < start_.size(); ++k) start_[k] += start_[k - 1];
        items_.resize(pairs_.size());
        fill_.assign(start_.begin(), start_.end() - 1);
        for (const auto& p : pairs_) items_[fill_[p.first]++] = p.second;
    }
    template <class F> void forEachCell(const Vec3& lo, const Vec3& hi, F&& f) const {
        if (start_.empty()) return;
        auto a = cellOf(lo), b = cellOf(hi);
        clampBox(a, b, hi);
        for (int64_t x = a[0]; x <= b[0]; ++x) for (int64_t y = a[1]; y <= b[1]; ++y) for (int64_t z = a[2]; z <= b[2]; ++z) {
            const uint32_t k = bucket(x, y, z);
            for (uint32_t i = start_[k]; i < start_[k + 1]; ++i) f(items_[i]);
        }
    }
private:
    std::array<int64_t, 3> cellOf(const Vec3& p) const {
        return {static_cast<int64_t>(std::floor(p.x / cell_)), static_cast<int64_t>(std::floor(p.y / cell_)), static_cast<int64_t>(std::floor(p.z / cell_))};
    }
    // Boxes covering more than 65,536 cells (a particle that jumped, or non-finite input) are reduced to the cell of
    // their upper corner: bounded cost, never an unbounded loop. Large legitimate elements (up to ~40 cells per axis)
    // are kept whole.
    void clampBox(std::array<int64_t, 3>& a, std::array<int64_t, 3>& b, const Vec3& hi) const {
        double cells = 1.0;
        for (int k = 0; k < 3; ++k) {
            const int64_t span = b[k] - a[k];
            if (!(span >= 0 && span < (1 << 20))) { cells = 1e30; break; }
            cells *= static_cast<double>(span + 1);
        }
        if (cells > 65536.0) { a = cellOf(hi); b = a; }
    }
    uint32_t bucket(int64_t x, int64_t y, int64_t z) const {
        return static_cast<uint32_t>((x * 73856093) ^ (y * 19349663) ^ (z * 83492791)) & mask_;
    }
    float cell_;
    uint32_t mask_ = 1023;
    std::vector<std::pair<uint32_t, uint32_t>> pairs_;
    std::vector<uint32_t> start_, fill_, items_;
};

} // namespace clothcollision

class ClothTriangleCollision {
public:
    using Tri = std::array<uint32_t, 3>;
    // Largest separation (m) at which a self pair counts as having crossed within one substep (both ends).
    static constexpr float kMaxCrossing = 0.02f;

    // indices: the garment triangles; rest: flat-pattern positions; panel: panel per vertex; layer: layer per vertex;
    // positions / outward: current positions and an outward direction per vertex (used once to orient each inner
    // layer's triangles outward).
    void setup(const std::vector<uint32_t>& indices, const std::vector<Vec3>& rest, const std::vector<uint32_t>& panel,
               const std::vector<uint8_t>& layer, const std::vector<Vec3>& positions, const std::vector<Vec3>& outward,
               const ClothCollisionConfig& cfg) {
        *this = ClothTriangleCollision();
        cfg_ = cfg;
        rest_ = rest;
        panel_ = panel;
        layer_ = layer;
        const size_t n = positions.size();
        uint8_t maxLayer = 0;
        for (uint8_t l : layer) maxLayer = std::max(maxLayer, l);
        layerTris_.resize(maxLayer + 1);
        layerVerts_.resize(maxLayer + 1);
        boundaryVertex_.assign(n, 0);
        for (uint32_t i = 0; i < n; ++i) layerVerts_[layer[i]].push_back(i);
        std::unordered_map<uint64_t, int> edgeCount;
        auto ek = [](uint32_t a, uint32_t b) { if (a > b) std::swap(a, b); return (static_cast<uint64_t>(a) << 32) | b; };
        for (size_t t = 0; t + 2 < indices.size(); t += 3) {
            Tri tr{indices[t], indices[t + 1], indices[t + 2]};
            if (layer[tr[0]] != layer[tr[1]] || layer[tr[0]] != layer[tr[2]]) continue;
            // Orient outward.
            const Vec3 fn = glm::cross(positions[tr[1]] - positions[tr[0]], positions[tr[2]] - positions[tr[0]]);
            const Vec3 out = outward.size() == n ? outward[tr[0]] + outward[tr[1]] + outward[tr[2]] : Vec3(0.0f);
            if (glm::dot(fn, out) < 0.0f) std::swap(tr[1], tr[2]);
            tris_.push_back(tr);
            layerTris_[layer[tr[0]]].push_back(static_cast<uint32_t>(tris_.size() - 1));
            for (int k = 0; k < 3; ++k) edgeCount[ek(tr[k], tr[(k + 1) % 3])]++;
        }
        for (const auto& [key, count] : edgeCount) {
            const uint32_t a = static_cast<uint32_t>(key >> 32), b = static_cast<uint32_t>(key & 0xffffffffu);
            if (count == 1) { boundaryVertex_[a] = 1; boundaryVertex_[b] = 1; boundaryEdge_.push_back(key); }
            edges_.push_back({a, b});
        }
        std::sort(boundaryEdge_.begin(), boundaryEdge_.end());
        for (uint8_t l = 0; l < layerTris_.size(); ++l) layerEdges_.emplace_back();
        for (uint32_t e = 0; e < edges_.size(); ++e) layerEdges_[layer[edges_[e][0]]].push_back(e);
        vertexNormal_.assign(n, Vec3(0.0f));
        ready_ = true;
    }

    bool ready() const { return ready_ && cfg_.enabled(); }
    // Particles held by an attachment to another cloth layer (e.g. a saree tuck on the petticoat) keep their offset
    // through that constraint and are not pushed by layer collision (the two would fight every substep).
    void setLayerExempt(const std::vector<uint8_t>& exempt) { layerExempt_ = exempt; }
    const std::vector<std::vector<uint32_t>>& weldGroups() const { return weldGroups_; }
    // One representative per group of particles sewn together (weldSeams).
    void setWeld(std::vector<uint32_t> representative) {
        weld_ = std::move(representative);
        across_.clear();
        weldGroups_.clear();
        std::map<uint32_t, std::vector<uint32_t>> groups;
        for (uint32_t i = 0; i < weld_.size(); ++i) if (weld_[i] != i) { auto& g = groups[weld_[i]]; if (g.empty()) g.push_back(weld_[i]); g.push_back(i); }
        for (const auto& [root, g] : groups) weldGroups_.push_back(g);
        for (const auto& [root, g] : groups)
            for (uint32_t a : g) for (uint32_t b : g) if (a != b) across_[{panel_[a], panel_[b]}].push_back({rest_[a], rest_[b]});
    }

    // Self pairs already in contact (or interpenetrating) in the given state - an initial drape is not guaranteed
    // intersection-free - are exempted: history-based contacts cannot untangle a pair that starts tangled and would
    // fight it every substep (measured: about 650 edge pairs of the initial Nivi drape within 3 mm, stretch p95 rising
    // from 17% to 50% in the settle). An exempt pair is released, and collides normally from then on, once it has
    // separated by more than twice the thickness. Returns the number of exempted pairs.
    size_t exemptCurrentContacts(const std::vector<Vec3>& positions) {
        if (!ready()) return 0;
        std::vector<Vec3> P = positions, P0 = positions;
        const std::vector<float> w(P.size(), 1.0f);
        ClothCollisionStats st;
        detecting_ = true;
        for (uint8_t l : cfg_.selfLayers) selfPass(l, P, P0, w, st);
        detecting_ = false;
        return exemptVT_.size() + exemptEE_.size();
    }
    size_t exemptPairs() const { return exemptVT_.size() + exemptEE_.size(); }

    // Contact-constraint mode (selfInIterations / layerInIterations). P: predicted positions, P0: start of substep.
    bool contactsInIterations() const { return ready() && ((cfg_.selfInIterations && !cfg_.selfLayers.empty()) || (cfg_.layerInIterations && !cfg_.layerPairs.empty())); }
    ClothCollisionStats detectSelfContacts(std::vector<Vec3>& P, std::vector<Vec3>& P0, const std::vector<float>& w) {
        ClothCollisionStats st;
        contacts_.clear();
        if (!contactsInIterations()) return st;
        const auto t0 = std::chrono::steady_clock::now();
        recording_ = true;
        if (cfg_.selfInIterations) for (uint8_t l : cfg_.selfLayers) selfPass(l, P, P0, w, st);
        if (cfg_.layerInIterations) for (const ClothLayerPair& lp : cfg_.layerPairs) detectLayerContacts(lp, P, P0, w, st);
        recording_ = false;
        st.milliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        return st;
    }
    // One solve over the recorded contacts (called after - or before - every constraint iteration). h: substep;
    // P0: start-of-substep positions (friction).
    void solveSelfContacts(std::vector<Vec3>& P, const std::vector<float>& w, const std::vector<Vec3>* P0 = nullptr, float h = 0.0f) {
        const bool xpbd = cfg_.contactSolve == ContactSolve::XPBD;
        const float alpha = xpbd && h > 0.0f ? cfg_.contactCompliance / (h * h) : 0.0f;
        for (Contact& c : contacts_) {
            float d = 0.0f;
            for (int k = 0; k < 4; ++k) d += c.coef[k] * glm::dot(P[c.id[k]], c.dir);
            float wsum = 0.0f, peak = 0.0f;
            std::array<float, 4> wk;
            for (int k = 0; k < 4; ++k) {
                wk[k] = c.oneWay && k > 0 ? 0.0f : w[c.id[k]];
                wsum += c.coef[k] * c.coef[k] * wk[k];
                peak = std::max(peak, std::abs(c.coef[k]) * wk[k]);
            }
            if (wsum <= 1e-12f) continue;
            float dlambda;
            if (!xpbd) {
                if (d >= c.th) continue;
                dlambda = (c.th - d) / wsum;
                if (peak * dlambda > c.th - d) dlambda = (c.th - d) / peak;
            } else {
                // Unilateral XPBD: C = d - th >= 0; accumulated lambda >= 0 (push only, releasable).
                const float C = d - c.th;
                if (C >= 0.0f && c.lambda <= 0.0f) continue;
                float dl = (-C - alpha * c.lambda) / (wsum + alpha);
                if (c.lambda + dl < 0.0f) dl = -c.lambda;
                const float maxStep = std::max(c.th, std::abs(C));   // displacement cap (see separate())
                if (peak * std::abs(dl) > maxStep) dl *= maxStep / (peak * std::abs(dl));
                c.lambda += dl;
                dlambda = dl;
            }
            for (int k = 0; k < 4; ++k) if (wk[k] > 0.0f) P[c.id[k]] += c.dir * (dlambda * c.coef[k] * wk[k]);
            // Position-based friction (XPBD mode): remove the relative tangential displacement over the substep, up to
            // mu x the accumulated normal correction.
            if (xpbd && P0 && c.friction > 0.0f && c.lambda > 0.0f) {
                Vec3 rel(0.0f);
                for (int k = 0; k < 4; ++k) rel += c.coef[k] * (P[c.id[k]] - (*P0)[c.id[k]]);
                Vec3 tan = rel - c.dir * glm::dot(rel, c.dir);
                const float tl = glm::length(tan);
                if (tl < 1e-9f) continue;
                const float normalMove = c.lambda * wsum;
                const float remove = std::min(tl, c.friction * normalMove);
                const Vec3 corr = tan * (remove / tl);
                for (int k = 0; k < 4; ++k) if (wk[k] > 0.0f) P[c.id[k]] -= corr * (c.coef[k] * wk[k] / wsum);
            }
        }
    }
    // Contact residual over the recorded contacts: max and sum of penetration below thickness (diagnostics).
    void contactResidual(const std::vector<Vec3>& P, float& maxPen, double& sumPen, size_t& active) const {
        maxPen = 0.0f; sumPen = 0.0; active = 0;
        for (const Contact& c : contacts_) {
            float d = 0.0f;
            for (int k = 0; k < 4; ++k) d += c.coef[k] * glm::dot(P[c.id[k]], c.dir);
            if (d < c.th) { ++active; maxPen = std::max(maxPen, c.th - d); sumPen += c.th - d; }
        }
    }
    size_t contactCount() const { return contacts_.size(); }
    const ClothCollisionConfig& config() const { return cfg_; }

    // positions: end of substep (modified); start: start-of-substep positions (modified with the pushes so no velocity
    // is injected); h: substep.
    ClothCollisionStats solve(std::vector<Vec3>& P, std::vector<Vec3>& P0, const std::vector<float>& w, float h) {
        ClothCollisionStats st;
        if (!ready() || h <= 0.0f) return st;
        const auto t0 = std::chrono::steady_clock::now();
        for (int pass = 0; pass < std::max(1, cfg_.passes); ++pass) {
            // Stitches move as one here too when the inner points take part (phase 19); pushed one by one their seams open.
            const bool together = cfg_.layerInnerPoints && !cfg_.layerPairs.empty() && !weldGroups_.empty();
            if (together) { beforeP_ = P; beforeP0_ = P0; }
            for (const ClothLayerPair& lp : cfg_.layerPairs) layerPass(lp, P, P0, w, h, st, cfg_.layerInIterations);
            if (together) moveWeldsTogether(P, P0, w);
            if (cfg_.selfInIterations) continue;
            if (weldGroups_.empty()) { for (uint8_t l : cfg_.selfLayers) selfPass(l, P, P0, w, st); continue; }
            beforeP_ = P; beforeP0_ = P0;
            for (uint8_t l : cfg_.selfLayers) selfPass(l, P, P0, w, st);
            moveWeldsTogether(P, P0, w);
        }
        st.milliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        return st;
    }

    // Number of (vertex, triangle) pairs of the given layers that currently intersect: the vertex lies within
    // `tolerance` of a triangle interior on the side opposite to `reference` (start positions). Test helper.
    const std::vector<Tri>& triangles() const { return tris_; }

private:
    bool isBoundaryEdge(uint32_t a, uint32_t b) const {
        if (a > b) std::swap(a, b);
        return std::binary_search(boundaryEdge_.begin(), boundaryEdge_.end(), (static_cast<uint64_t>(a) << 32) | b);
    }

    void computeNormals(uint8_t layer, const std::vector<Vec3>& P) {
        for (uint32_t v : layerVerts_[layer]) vertexNormal_[v] = Vec3(0.0f);
        for (uint32_t t : layerTris_[layer]) {
            const Tri& tr = tris_[t];
            const Vec3 fn = glm::cross(P[tr[1]] - P[tr[0]], P[tr[2]] - P[tr[0]]);   // area weighted
            for (uint32_t v : tr) vertexNormal_[v] += fn;
        }
        for (uint32_t v : layerVerts_[layer]) {
            const float l = glm::length(vertexNormal_[v]);
            vertexNormal_[v] = l > 1e-20f ? vertexNormal_[v] / l : Vec3(0, 1, 0);
        }
    }

    // Layer contact candidates of outer particle i against the inner layer (hash built by buildLayerHash): closest
    // interior face / edge / vertex point within the query radius with its smooth normal and signed distance.
    void buildLayerHash(const ClothLayerPair& lp, const std::vector<Vec3>& P) {
        const float r = cfg_.queryRadius;
        computeNormals(lp.inner, P);
        hash_.begin(std::max(0.03f, 1.5f * r), layerTris_[lp.inner].size() * 8);
        for (uint32_t t : layerTris_[lp.inner]) {
            const Tri& tr = tris_[t];
            hash_.insert(glm::min(glm::min(P[tr[0]], P[tr[1]]), P[tr[2]]) - Vec3(r), glm::max(glm::max(P[tr[0]], P[tr[1]]), P[tr[2]]) + Vec3(r), t);
        }
        hash_.finish();
        stamp_.assign(tris_.size(), UINT32_MAX);
    }
    void detectLayerContacts(const ClothLayerPair& lp, std::vector<Vec3>& P, std::vector<Vec3>& P0, const std::vector<float>& w, ClothCollisionStats& st) {
        if (lp.inner >= layerTris_.size() || lp.outer >= layerVerts_.size()) return;
        const float r = cfg_.queryRadius, th = lp.thickness, reach = th * (1.0f + cfg_.detectMargin);
        buildLayerHash(lp, P);
        for (uint32_t i : layerVerts_[lp.outer]) {
            if (w[i] <= 0.0f || (i < layerExempt_.size() && layerExempt_[i])) continue;
            cand_.clear();
            hash_.forEachCell(glm::min(P0[i], P[i]), glm::max(P0[i], P[i]), [&](uint32_t t) { if (stamp_[t] != i) { stamp_[t] = i; cand_.push_back(t); } });
            float best = r;
            int bestT = -1;
            Vec3 bestBary(0.0f), bestN(0.0f);
            for (uint32_t t : cand_) {
                const Tri& tr = tris_[t];
                const clothcollision::TriPoint cp = clothcollision::closestOnTriangle(P[i], P[tr[0]], P[tr[1]], P[tr[2]]);
                const float dist = glm::length(P[i] - cp.q);
                if (!(dist < best)) continue;   // also rejects NaN
                if (cp.region >= 1 && cp.region <= 3) {
                    const int k = cp.region - 1;
                    if (isBoundaryEdge(tr[k == 0 ? 0 : (k == 1 ? 1 : 2)], tr[k == 0 ? 1 : (k == 1 ? 2 : 0)])) continue;
                } else if (cp.region >= 4 && boundaryVertex_[tr[cp.region - 4]]) continue;
                Vec3 n = cp.bary.x * vertexNormal_[tr[0]] + cp.bary.y * vertexNormal_[tr[1]] + cp.bary.z * vertexNormal_[tr[2]];
                const float nl = glm::length(n);
                if (nl < 1e-12f) continue;
                n /= nl;
                const float d = glm::dot(P[i] - cp.q, n);
                if (d >= reach || d < -cfg_.layerRecoveryDepth * r) continue;
                best = dist; bestT = static_cast<int>(t); bestBary = cp.bary; bestN = n;
            }
            if (bestT < 0) continue;
            const Tri& tr = tris_[bestT];
            contacts_.push_back({{i, tr[0], tr[1], tr[2]}, {1.0f, -bestBary.x, -bestBary.y, -bestBary.z}, bestN, th, 0.0f, lp.friction, true});
            ++st.layerContacts;
        }
    }

    // crossingOnly: the layer contacts are solved in the iterations; the post-iteration pass keeps the continuous
    // crossing test and recovers only particles deeper than the thickness (no projection of resting contacts).
    void layerPass(const ClothLayerPair& lp, std::vector<Vec3>& P, std::vector<Vec3>& P0, const std::vector<float>& w, float h,
                   ClothCollisionStats& st, bool crossingOnly = false) {
        if (lp.inner >= layerTris_.size() || lp.outer >= layerVerts_.size()) return;
        const float r = cfg_.queryRadius, th = lp.thickness;
        computeNormals(lp.inner, P);
        hash_.begin(std::max(0.03f, 1.5f * r), layerTris_[lp.inner].size() * 8);
        for (uint32_t t : layerTris_[lp.inner]) {
            const Tri& tr = tris_[t];
            const Vec3 lo = glm::min(glm::min(P[tr[0]], P[tr[1]]), P[tr[2]]) - Vec3(r), hi = glm::max(glm::max(P[tr[0]], P[tr[1]]), P[tr[2]]) + Vec3(r);
            hash_.insert(lo, hi, t);
        }
        hash_.finish();
        stamp_.assign(tris_.size(), UINT32_MAX);
        for (uint32_t i : layerVerts_[lp.outer]) {
            if (w[i] <= 0.0f || (i < layerExempt_.size() && layerExempt_[i])) continue;
            Vec3& p = P[i];
            float best = r;
            Vec3 bestTarget(0.0f), bestN(0.0f);
            bool found = false, crossing = false;
            // Candidates over the swept segment's box (proximity at the end position, crossing along the segment).
            cand_.clear();
            hash_.forEachCell(glm::min(P0[i], p), glm::max(P0[i], p), [&](uint32_t t) { if (stamp_[t] != i) { stamp_[t] = i; cand_.push_back(t); } });
            for (uint32_t t : cand_) {
                const Tri& tr = tris_[t];
                const clothcollision::TriPoint cp = clothcollision::closestOnTriangle(p, P[tr[0]], P[tr[1]], P[tr[2]]);
                const float dist = glm::length(p - cp.q);
                if (!(dist < best)) continue;   // also rejects NaN
                // Boundary closest points: the outer cloth may pass around the inner layer's edge.
                if (cp.region >= 1 && cp.region <= 3) {
                    const int k = cp.region - 1;
                    const uint32_t a = tr[k == 0 ? 0 : (k == 1 ? 1 : 2)], b = tr[k == 0 ? 1 : (k == 1 ? 2 : 0)];
                    if (isBoundaryEdge(a, b)) continue;
                } else if (cp.region >= 4 && boundaryVertex_[tr[cp.region - 4]]) continue;
                Vec3 n = cp.bary.x * vertexNormal_[tr[0]] + cp.bary.y * vertexNormal_[tr[1]] + cp.bary.z * vertexNormal_[tr[2]];
                const float nl = glm::length(n);
                if (nl < 1e-12f) continue;
                n /= nl;
                const float d = glm::dot(p - cp.q, n);
                if (d >= (crossingOnly ? -th : th) || d < -cfg_.layerRecoveryDepth * r) continue;
                best = dist; bestTarget = cp.q + n * th; bestN = n; found = true;
            }
            if (!found) {
                // Continuous test: crossed a triangle interior during the substep (from its outer side).
                float tBest = 2.0f;
                for (uint32_t t : cand_) {
                    const Tri& tr = tris_[t];
                    const float s = clothcollision::segmentTriangle(P0[i], p, P[tr[0]], P[tr[1]], P[tr[2]]);
                    if (s < 0.0f || s >= tBest) continue;
                    Vec3 fn = glm::cross(P[tr[1]] - P[tr[0]], P[tr[2]] - P[tr[0]]);
                    const float l = glm::length(fn);
                    if (l < 1e-20f) continue;
                    fn /= l;
                    if (glm::dot(P0[i] - P[tr[0]], fn) < 0.0f) continue;   // started inside: not a crossing from outside
                    tBest = s;
                    bestTarget = P0[i] + (p - P0[i]) * s + fn * th;
                    bestN = fn;
                    found = crossing = true;
                }
            }
            if (!found) continue;
            // Inelastic: onto the layer surface; the inward normal velocity is removed, the rest kept.
            Vec3 v = (p - P0[i]) / h;
            const float vn = glm::dot(v, bestN);
            if (vn < 0.0f) v -= bestN * vn;
            p = bestTarget;
            P0[i] = bestTarget - v * h;
            if (crossing) ++st.layerCrossings; else ++st.layerContacts;
        }
        if (cfg_.layerInnerPoints) innerPointPass(lp, P, P0, w, h, st);
    }

    // The other half of a layer contact: along the outward normal of every point of the inner garment, the outer cloth is at
    // least the pair's thickness away. The outer triangle moves as a whole, like a particle of layerPass.
    void innerPointPass(const ClothLayerPair& lp, std::vector<Vec3>& P, std::vector<Vec3>& P0, const std::vector<float>& w, float h, ClothCollisionStats& st) {
        const float r = cfg_.queryRadius, th = lp.thickness;
        hash_.begin(std::max(0.03f, 1.5f * r), layerTris_[lp.outer].size() * 8);
        for (uint32_t t : layerTris_[lp.outer]) {
            const Tri& tr = tris_[t];
            hash_.insert(glm::min(glm::min(P[tr[0]], P[tr[1]]), P[tr[2]]), glm::max(glm::max(P[tr[0]], P[tr[1]]), P[tr[2]]), t);
        }
        hash_.finish();
        stamp_.assign(tris_.size(), UINT32_MAX);
        for (uint32_t i : layerVerts_[lp.inner]) {
            const Vec3 n = vertexNormal_[i], from = P[i] - n * (cfg_.layerRecoveryDepth * r), to = P[i] + n * th;
            cand_.clear();
            hash_.forEachCell(glm::min(from, to), glm::max(from, to), [&](uint32_t t) { if (stamp_[t] != i) { stamp_[t] = i; cand_.push_back(t); } });
            int bestT = -1;
            float best = 1e9f, gap = 0.0f;
            for (uint32_t t : cand_) {
                const Tri& tr = tris_[t];
                const float s = clothcollision::segmentTriangle(from, to, P[tr[0]], P[tr[1]], P[tr[2]]);
                if (s < 0.0f) continue;
                const float d = glm::dot(from + (to - from) * s - P[i], n);
                if (std::abs(d) < best) { best = std::abs(d); gap = d; bestT = static_cast<int>(t); }
            }
            if (bestT < 0 || gap >= th) continue;
            const Tri& tr = tris_[bestT];
            const Vec3 b = clothcollision::closestOnTriangle(P[i] + n * gap, P[tr[0]], P[tr[1]], P[tr[2]]).bary;
            float sum = 0.0f;
            for (int k = 0; k < 3; ++k) if (w[tr[k]] > 0.0f) sum += b[k] * b[k];
            if (sum < 0.05f) continue;   // the corner that would have to move is held
            for (int k = 0; k < 3; ++k) {
                const uint32_t v = tr[k];
                if (w[v] <= 0.0f || (v < layerExempt_.size() && layerExempt_[v])) continue;
                Vec3 speed = (P[v] - P0[v]) / h;
                const float vn = glm::dot(speed, n);
                if (vn < 0.0f) speed -= n * (vn * b[k]);
                P[v] += n * std::min((th - gap) * b[k] / sum, th - gap);
                P0[v] = P[v] - speed * h;
            }
            ++st.layerContacts;
        }
    }

    // Whether the way from a point of one piece to the nearest point of an element of another, through a point where the
    // two are sewn together, is shorter than restExclusion on the flat pattern.
    template <class Nearest>
    bool acrossSeam(uint32_t panelA, const Vec3& p, uint32_t panelB, Nearest&& nearest) const {
        const auto it = across_.find({panelA, panelB});
        if (it == across_.end()) return false;
        for (const auto& [here, there] : it->second) {
            const float way = glm::length(p - here);
            if (way < cfg_.restExclusion && way + glm::length(there - nearest(there)) < cfg_.restExclusion) return true;
        }
        return false;
    }
    bool restExcluded(uint32_t v, const Tri& t) const {
        if (!weld_.empty() && acrossSeam(panel_[v], rest_[v], panel_[t[0]], [&](const Vec3& q) { return clothcollision::closestOnTriangle(q, rest_[t[0]], rest_[t[1]], rest_[t[2]]).q; })) return true;
        if (panel_[v] != panel_[t[0]]) return false;
        const clothcollision::TriPoint cp = clothcollision::closestOnTriangle(rest_[v], rest_[t[0]], rest_[t[1]], rest_[t[2]]);
        return glm::length(rest_[v] - cp.q) < cfg_.restExclusion;
    }
    bool restExcludedEdges(uint32_t a, uint32_t b, uint32_t c, uint32_t d) const {
        if (!weld_.empty()) {
            // Edge a-b against edge c-d by way of a sewn point: nearest rest points on both.
            auto onSegment = [&](const Vec3& q, uint32_t p, uint32_t r) {
                const Vec3 e = rest_[r] - rest_[p];
                return rest_[p] + e * std::clamp(glm::dot(q - rest_[p], e) / std::max(glm::dot(e, e), 1e-14f), 0.0f, 1.0f);
            };
            const auto it = across_.find({panel_[a], panel_[c]});
            if (it != across_.end())
                for (const auto& [here, there] : it->second)
                    if (glm::length(here - onSegment(here, a, b)) + glm::length(there - onSegment(there, c, d)) < cfg_.restExclusion) return true;
        }
        if (panel_[a] != panel_[c]) return false;
        float s, t;
        clothcollision::closestSegments(rest_[a], rest_[b], rest_[c], rest_[d], s, t);
        return glm::length((rest_[a] + (rest_[b] - rest_[a]) * s) - (rest_[c] + (rest_[d] - rest_[c]) * t)) < cfg_.restExclusion;
    }

    // Mass-weighted separation along dir by `amount` (coefficients: +1 / barycentric weights on one side, negative on
    // the other); start positions move with the push (no velocity injected), then the approaching normal velocity is
    // removed (inelastic). Each participant's displacement is capped at `amount`: with an immovable participant (a
    // kinematic tuck or pin particle) and a small barycentric weight on the movable one, the exact mass-weighted
    // solution would move that particle by amount / weight (measured: 400 m/s spikes).
    template <size_t N>
    static void separate(const std::array<uint32_t, N>& id, const std::array<float, N>& coef, const Vec3& dir, float amount,
                         std::vector<Vec3>& P, std::vector<Vec3>& P0, const std::vector<float>& w) {
        float wsum = 0.0f;
        for (size_t k = 0; k < N; ++k) wsum += coef[k] * coef[k] * w[id[k]];
        if (wsum <= 1e-12f) return;
        float lambda = amount / wsum, peak = 0.0f;
        for (size_t k = 0; k < N; ++k) peak = std::max(peak, std::abs(coef[k]) * w[id[k]]);
        if (peak * lambda > amount) lambda = amount / peak;
        // Relative normal velocity (displacement over the substep) before the push.
        float rel = 0.0f;
        for (size_t k = 0; k < N; ++k) rel += coef[k] * glm::dot(P[id[k]] - P0[id[k]], dir);
        for (size_t k = 0; k < N; ++k) {
            const Vec3 dx = dir * (lambda * coef[k] * w[id[k]]);
            P[id[k]] += dx;
            P0[id[k]] += dx;
        }
        if (rel < 0.0f) {   // approaching: remove the relative normal displacement (inelastic), same cap
            float mu = -rel / wsum;
            if (peak * mu > -rel) mu = -rel / peak;
            for (size_t k = 0; k < N; ++k) P0[id[k]] -= dir * (mu * coef[k] * w[id[k]]);
        }
    }

    // Swept box (start and end of the substep) of a set of vertices, inflated by `pad`.
    void sweptBox(const uint32_t* v, int n, const std::vector<Vec3>& P, const std::vector<Vec3>& P0, float pad, Vec3& lo, Vec3& hi) const {
        lo = glm::min(P[v[0]], P0[v[0]]); hi = glm::max(P[v[0]], P0[v[0]]);
        for (int k = 1; k < n; ++k) { lo = glm::min(lo, glm::min(P[v[k]], P0[v[k]])); hi = glm::max(hi, glm::max(P[v[k]], P0[v[k]])); }
        lo -= Vec3(pad); hi += Vec3(pad);
    }

    // Points sewn together are one point of the garment: the contact pushes of a group are replaced by their mean, so
    // contact moves a seam but never opens (or closes) it. A group with a fixed particle stays where it was.
    void moveWeldsTogether(std::vector<Vec3>& P, std::vector<Vec3>& P0, const std::vector<float>& w) const {
        for (const auto& g : weldGroups_) {
            Vec3 d(0.0f), d0(0.0f);
            bool fixed = false;
            for (uint32_t i : g) { d += P[i] - beforeP_[i]; d0 += P0[i] - beforeP0_[i]; fixed = fixed || w[i] <= 0.0f; }
            const float k = fixed ? 0.0f : 1.0f / static_cast<float>(g.size());
            for (uint32_t i : g) { P[i] = beforeP_[i] + d * k; P0[i] = beforeP0_[i] + d0 * k; }
        }
    }

    void releaseSeparated(const std::vector<Vec3>& P) {
        const float th = cfg_.selfThickness;
        for (auto it = exemptVT_.begin(); it != exemptVT_.end();) {
            const uint32_t i = static_cast<uint32_t>(*it >> 32), t = static_cast<uint32_t>(*it & 0xffffffffu);
            const Tri& tr = tris_[t];
            const float d = glm::length(P[i] - clothcollision::closestOnTriangle(P[i], P[tr[0]], P[tr[1]], P[tr[2]]).q);
            it = d > 2.0f * th ? exemptVT_.erase(it) : std::next(it);
        }
        for (auto it = exemptEE_.begin(); it != exemptEE_.end();) {
            const auto& e = edges_[static_cast<uint32_t>(*it >> 32)], &f = edges_[static_cast<uint32_t>(*it & 0xffffffffu)];
            float s, t;
            clothcollision::closestSegments(P[e[0]], P[e[1]], P[f[0]], P[f[1]], s, t);
            const float d = glm::length((P[e[0]] + (P[e[1]] - P[e[0]]) * s) - (P[f[0]] + (P[f[1]] - P[f[0]]) * t));
            it = d > 2.0f * th ? exemptEE_.erase(it) : std::next(it);
        }
    }

    void selfPass(uint8_t l, std::vector<Vec3>& P, std::vector<Vec3>& P0, const std::vector<float>& w, ClothCollisionStats& st) {
        if (l >= layerTris_.size()) return;
        const float th = recording_ ? cfg_.selfThickness * (1.0f + cfg_.detectMargin) : cfg_.selfThickness;
        if (!detecting_ && (!exemptVT_.empty() || !exemptEE_.empty())) releaseSeparated(P);
        const float cell = 0.03f;
        // Vertex-triangle: triangles over their swept boxes + thickness; each vertex queries its swept box. A pair is
        // tested when the boxes overlap, so a vertex that crossed a triangle within the substep is found.
        hash_.begin(cell, layerTris_[l].size() * 4);
        for (uint32_t t : layerTris_[l]) {
            Vec3 lo, hi;
            sweptBox(tris_[t].data(), 3, P, P0, th, lo, hi);
            hash_.insert(lo, hi, t);
        }
        hash_.finish();
        stamp_.assign(tris_.size(), UINT32_MAX);
        for (uint32_t i : layerVerts_[l]) {
            Vec3 lo, hi;
            sweptBox(&i, 1, P, P0, 0.0f, lo, hi);
            cand_.clear();
            hash_.forEachCell(lo, hi, [&](uint32_t t) { if (stamp_[t] != i) { stamp_[t] = i; cand_.push_back(t); } });
            for (uint32_t t : cand_) {
                const Tri& tr = tris_[t];
                if (tr[0] == i || tr[1] == i || tr[2] == i) continue;
                if (!weld_.empty() && (weld_[tr[0]] == weld_[i] || weld_[tr[1]] == weld_[i] || weld_[tr[2]] == weld_[i])) continue;
                if (w[i] <= 0.0f && w[tr[0]] <= 0.0f && w[tr[1]] <= 0.0f && w[tr[2]] <= 0.0f) continue;
                const clothcollision::TriPoint cp = clothcollision::closestOnTriangle(P[i], P[tr[0]], P[tr[1]], P[tr[2]]);
                if (cp.region != 0) continue;   // edge / vertex contacts are handled by edge-edge
                Vec3 n = glm::cross(P[tr[1]] - P[tr[0]], P[tr[2]] - P[tr[0]]);
                const float nl = glm::length(n);
                if (nl < 1e-20f) continue;
                n /= nl;
                const float dNow = glm::dot(P[i] - cp.q, n);
                // Start-of-substep configuration: valid as a side reference only if the vertex projected inside the
                // same triangle then too and the triangle did not flip (otherwise a sign change of the plane distance
                // means the vertex passed BESIDE the triangle, not through it).
                Vec3 n0 = glm::cross(P0[tr[1]] - P0[tr[0]], P0[tr[2]] - P0[tr[0]]);
                const float n0l = glm::length(n0);
                float side0 = 0.0f;
                bool history = false;
                if (n0l > 1e-20f) {
                    n0 /= n0l;
                    const clothcollision::TriPoint cp0 = clothcollision::closestOnTriangle(P0[i], P0[tr[0]], P0[tr[1]], P0[tr[2]]);
                    side0 = glm::dot(P0[i] - cp0.q, n0);
                    history = cp0.region == 0 && glm::dot(n, n0) > 0.5f && std::abs(side0) < th + kMaxCrossing;
                }
                const bool close = std::abs(dNow) < th;
                const bool crossed = cfg_.crossingResponse && history && (side0 > 0.0f) != (dNow > 0.0f) && std::abs(dNow) < kMaxCrossing;
                if (!close && !crossed) continue;
                const float side = history && std::abs(side0) > 1e-9f ? side0 : dNow;
                const Vec3 dir = side >= 0.0f ? n : -n;
                const float d = glm::dot(P[i] - cp.q, dir);
                if (d >= th) continue;
                if (restExcluded(i, tr)) continue;
                const uint64_t key = (static_cast<uint64_t>(i) << 32) | t;
                if (detecting_) { exemptVT_.insert(key); continue; }
                if (!exemptVT_.empty() && exemptVT_.count(key)) continue;
                if (recording_) { contacts_.push_back({{i, tr[0], tr[1], tr[2]}, {1.0f, -cp.bary.x, -cp.bary.y, -cp.bary.z}, dir, cfg_.selfThickness, 0.0f, cfg_.selfFriction, false}); ++st.vertexTriangle; continue; }
                separate<4>({i, tr[0], tr[1], tr[2]}, {1.0f, -cp.bary.x, -cp.bary.y, -cp.bary.z}, dir, th - d, P, P0, w);
                ++st.vertexTriangle;
            }
        }
        // Edge-edge: edges over their swept boxes + thickness.
        if (!cfg_.edgeEdge) return;
        const auto& E = layerEdges_[l];
        hash_.begin(cell, E.size() * 3);
        for (uint32_t k = 0; k < E.size(); ++k) {
            Vec3 lo, hi;
            sweptBox(edges_[E[k]].data(), 2, P, P0, 0.5f * th, lo, hi);
            hash_.insert(lo, hi, k);
        }
        hash_.finish();
        stamp_.assign(E.size(), UINT32_MAX);
        for (uint32_t k = 0; k < E.size(); ++k) {
            const auto& e = edges_[E[k]];
            Vec3 lo, hi;
            sweptBox(e.data(), 2, P, P0, 0.5f * th, lo, hi);
            cand_.clear();
            hash_.forEachCell(lo, hi, [&](uint32_t m) { if (m > k && stamp_[m] != k) { stamp_[m] = k; cand_.push_back(m); } });
            for (uint32_t m : cand_) {
                const auto& f = edges_[E[m]];
                if (e[0] == f[0] || e[0] == f[1] || e[1] == f[0] || e[1] == f[1]) continue;
                if (!weld_.empty() && (weld_[e[0]] == weld_[f[0]] || weld_[e[0]] == weld_[f[1]] || weld_[e[1]] == weld_[f[0]] || weld_[e[1]] == weld_[f[1]])) continue;
                if (w[e[0]] <= 0.0f && w[e[1]] <= 0.0f && w[f[0]] <= 0.0f && w[f[1]] <= 0.0f) continue;
                // Edge-pair normal n = e x f (now and at the start of the substep, same orientation). Near-parallel
                // pairs (< ~10 degrees) are left to vertex-triangle: their closest points are ill-defined.
                const Vec3 de = P[e[1]] - P[e[0]], df = P[f[1]] - P[f[0]];
                Vec3 n = glm::cross(de, df);
                const float nl = glm::length(n);
                if (nl < 0.17f * glm::length(de) * glm::length(df) || nl < 1e-14f) continue;
                n /= nl;
                float s, t;
                clothcollision::closestSegments(P[e[0]], P[e[1]], P[f[0]], P[f[1]], s, t);
                if (s <= 0.0f || s >= 1.0f || t <= 0.0f || t >= 1.0f) continue;   // interior points only
                const Vec3 pa = P[e[0]] + de * s, pb = P[f[0]] + df * t;
                const float dist = glm::length(pa - pb), dNow = glm::dot(pa - pb, n);
                // Start-of-substep configuration: a valid side reference only if the edges were not near-parallel,
                // their closest points were interior and close, and the pair normal kept its orientation.
                const Vec3 de0 = P0[e[1]] - P0[e[0]], df0 = P0[f[1]] - P0[f[0]];
                Vec3 n0 = glm::cross(de0, df0);
                const float n0l = glm::length(n0);
                float d0 = 0.0f;
                bool history = false;
                if (n0l >= 0.17f * glm::length(de0) * glm::length(df0) && n0l > 1e-14f) {
                    n0 /= n0l;
                    float s0, t0;
                    clothcollision::closestSegments(P0[e[0]], P0[e[1]], P0[f[0]], P0[f[1]], s0, t0);
                    const Vec3 a0 = P0[e[0]] + de0 * s0, b0 = P0[f[0]] + df0 * t0;
                    d0 = glm::dot(a0 - b0, n0);
                    history = s0 > 0.0f && s0 < 1.0f && t0 > 0.0f && t0 < 1.0f && glm::dot(n, n0) > 0.5f && glm::length(a0 - b0) < th + kMaxCrossing;
                }
                const bool close = dist < th;
                const bool crossed = cfg_.crossingResponse && history && (d0 > 0.0f) != (dNow > 0.0f) && dist < kMaxCrossing;
                if (!close && !crossed) continue;
                const Vec3 dir = (history && std::abs(d0) > 1e-9f ? d0 : dNow) >= 0.0f ? n : -n;
                const float d = glm::dot(pa - pb, dir);
                if (d >= th) continue;
                if (restExcludedEdges(e[0], e[1], f[0], f[1])) continue;
                const uint64_t key = (static_cast<uint64_t>(E[k]) << 32) | E[m];   // edge numbers of the mesh: the set is shared by all layers
                if (detecting_) { exemptEE_.insert(key); continue; }
                if (!exemptEE_.empty() && exemptEE_.count(key)) continue;
                if (recording_) { contacts_.push_back({{e[0], e[1], f[0], f[1]}, {1.0f - s, s, -(1.0f - t), -t}, dir, cfg_.selfThickness, 0.0f, cfg_.selfFriction, false}); ++st.edgeEdge; continue; }
                separate<4>({e[0], e[1], f[0], f[1]}, {1.0f - s, s, -(1.0f - t), -t}, dir, th - d, P, P0, w);
                ++st.edgeEdge;
            }
        }
    }

    ClothCollisionConfig cfg_;
    std::vector<Vec3> rest_;
    std::vector<uint32_t> panel_;
    std::vector<uint8_t> layer_;
    std::vector<Tri> tris_;
    std::vector<std::vector<uint32_t>> layerTris_, layerVerts_, layerEdges_;
    std::vector<std::array<uint32_t, 2>> edges_;
    std::vector<uint64_t> boundaryEdge_;
    std::vector<uint8_t> boundaryVertex_, layerExempt_;
    std::vector<uint32_t> weld_;
    std::vector<std::vector<uint32_t>> weldGroups_;   // groups of two or more particles sewn together
    std::vector<Vec3> beforeP_, beforeP0_;
    std::map<std::pair<uint32_t, uint32_t>, std::vector<std::pair<Vec3, Vec3>>> across_;   // (panel, panel) -> rest positions of points sewn together
    std::unordered_set<uint64_t> exemptVT_, exemptEE_;
    bool detecting_ = false, recording_ = false;
    struct Contact { std::array<uint32_t, 4> id; std::array<float, 4> coef; Vec3 dir; float th; float lambda; float friction; bool oneWay; };
    std::vector<Contact> contacts_;
    std::vector<Vec3> vertexNormal_;
    std::vector<uint32_t> stamp_, cand_;
    clothcollision::SpatialHash hash_;
    bool ready_ = false;
};

} // namespace clo3d
