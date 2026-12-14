#pragma once
// Footwear in contact with cloth, and exact intersection measures (FOOTWEAR_COLLISION_INTEGRATION.md).
//
// Response. A garment or sock is simulated by the existing GarmentSimulation against the body. Footwear joins through the solver's existing
// substep hook, with the existing DeformableBodyCollider as the query and projection structure over the posed footwear. No collision system is
// added, and no global threshold, solver default or body-collision behaviour changes: a simulation with no footwear hook runs as before. Rigid
// footwear stays geometry: it pushes cloth and is never moved by it (one-way contact, since it is a function of the pose).
//
// Relationships:
//   garment -> shoe, strap, sole, heel   kept outside (FootwearClothContact::outside)
//   garment -> sock                      kept outside the sock's current surface (a proxy refreshed each frame)
//   sock    -> footbed                   kept above it
//   sock    -> closed shell              kept inside it (FootwearClothContact::contain), only for particles the shell contained at the fit
// Components designed to overlap (a strap on its sole, a sock on the skin) are simply not paired. Nothing is exempted from the measures below.
//
// Measures. countIntersections is an exact triangle-triangle test: two surfaces cross, or they do not. It is not a proximity measure.
#include "../physics/XPBDClothSolver.h"
#include "FootwearCollision.h"
#include <memory>
#include <unordered_map>

namespace clo3d {

// Separating-axis test for two triangles (Akenine-Moller's axes). Touching counts as not intersecting within `eps`.
inline bool trianglesIntersect(const Vec3& a0, const Vec3& a1, const Vec3& a2, const Vec3& b0, const Vec3& b1, const Vec3& b2, float eps = 1e-7f) {
    const Vec3 ea[3] = {a1 - a0, a2 - a1, a0 - a2}, eb[3] = {b1 - b0, b2 - b1, b0 - b2};
    const Vec3 na = glm::cross(ea[0], -ea[2]), nb = glm::cross(eb[0], -eb[2]);
    auto separated = [&](const Vec3& axis) {
        const float pa0 = glm::dot(axis, a0), pa1 = glm::dot(axis, a1), pa2 = glm::dot(axis, a2);
        const float pb0 = glm::dot(axis, b0), pb1 = glm::dot(axis, b1), pb2 = glm::dot(axis, b2);
        const float mina = std::min({pa0, pa1, pa2}), maxa = std::max({pa0, pa1, pa2});
        const float minb = std::min({pb0, pb1, pb2}), maxb = std::max({pb0, pb1, pb2});
        return maxa <= minb + eps * glm::length(axis) || maxb <= mina + eps * glm::length(axis);
    };
    if (glm::length(na) < 1e-12f || glm::length(nb) < 1e-12f) return false;   // degenerate triangles cross nothing
    if (separated(na) || separated(nb)) return false;
    for (const Vec3& u : ea)
        for (const Vec3& v : eb) {
            const Vec3 axis = glm::cross(u, v);
            if (glm::dot(axis, axis) > 1e-20f && separated(axis)) return false;
        }
    return true;
}

struct IntersectionCount {
    size_t pairs = 0;          // crossing triangle pairs
    size_t trianglesA = 0;     // triangles of A that cross B
    Vec3 first{0.0f};          // a point on the first crossing found (centroid of its triangle in A)
};

// Exact crossings between two triangle sets, with a uniform grid over B. Early out when the bounding boxes are apart.
inline IntersectionCount countIntersections(const std::vector<Vec3>& va, const std::vector<uint32_t>& ia, const std::vector<Vec3>& vb, const std::vector<uint32_t>& ib, float cell = 0.02f) {
    IntersectionCount out;
    if (ia.empty() || ib.empty()) return out;
    Vec3 loB(1e9f), hiB(-1e9f);
    for (uint32_t i : ib) { loB = glm::min(loB, vb[i]); hiB = glm::max(hiB, vb[i]); }
    auto cellOf = [cell](float v) { return static_cast<int64_t>(std::floor(v / cell)); };
    auto key = [](int64_t x, int64_t y, int64_t z) { return (x * 73856093) ^ (y * 19349663) ^ (z * 83492791); };
    std::unordered_map<int64_t, std::vector<uint32_t>> grid;
    for (uint32_t t = 0; t + 2 < ib.size(); t += 3) {
        const Vec3 lo = glm::min(glm::min(vb[ib[t]], vb[ib[t + 1]]), vb[ib[t + 2]]), hi = glm::max(glm::max(vb[ib[t]], vb[ib[t + 1]]), vb[ib[t + 2]]);
        for (int64_t x = cellOf(lo.x); x <= cellOf(hi.x); ++x)
            for (int64_t y = cellOf(lo.y); y <= cellOf(hi.y); ++y)
                for (int64_t z = cellOf(lo.z); z <= cellOf(hi.z); ++z) grid[key(x, y, z)].push_back(t);
    }
    std::vector<uint32_t> stamp(ib.size() / 3 + 1, UINT32_MAX);
    for (uint32_t t = 0; t + 2 < ia.size(); t += 3) {
        const Vec3& a0 = va[ia[t]]; const Vec3& a1 = va[ia[t + 1]]; const Vec3& a2 = va[ia[t + 2]];
        const Vec3 lo = glm::min(glm::min(a0, a1), a2), hi = glm::max(glm::max(a0, a1), a2);
        if (hi.x < loB.x || lo.x > hiB.x || hi.y < loB.y || lo.y > hiB.y || hi.z < loB.z || lo.z > hiB.z) continue;
        bool crossed = false;
        for (int64_t x = cellOf(lo.x); x <= cellOf(hi.x); ++x)
            for (int64_t y = cellOf(lo.y); y <= cellOf(hi.y); ++y)
                for (int64_t z = cellOf(lo.z); z <= cellOf(hi.z); ++z) {
                    const auto it = grid.find(key(x, y, z));
                    if (it == grid.end()) continue;
                    for (uint32_t tb : it->second) {
                        if (stamp[tb / 3] == t) continue;
                        stamp[tb / 3] = t;
                        if (!trianglesIntersect(a0, a1, a2, vb[ib[tb]], vb[ib[tb + 1]], vb[ib[tb + 2]])) continue;
                        ++out.pairs;
                        if (!crossed && out.trianglesA == 0) out.first = (a0 + a1 + a2) / 3.0f;
                        crossed = true;
                    }
                }
        if (crossed) ++out.trianglesA;
    }
    return out;
}

// One foot's footwear as query surfaces over its posed geometry. Render-only regions never collide.
class FootwearContactSurfaces {
public:
    // What cloth over the footwear is kept outside of. A closed shoe: all of it but the footbed and tongue. An open product (sandal, flip-flop, Roman, ankle-strap
    // heel): nothing. Measured, jeans over the sandal in Walk (FOOTWEAR_COLLISION_INTEGRATION.md):
    //   whole product as the outer surface   10254 crossing pairs, 503 particles inside, strain p95 1.39
    //   the sole solid only                   1455 crossing pairs,   2 inside,            strain p95 0.81
    //   no footwear contact                     22 crossing pairs,  27 inside,            strain p95 0.178
    // A strap is a thin tube on the skin: cloth between it and the foot finds the strap's inner face as its closest surface and is pushed toward the foot,
    // against the body collider; with the sole alone, the hem is pushed up the sole's side and over the straps. On a closed shoe contact helps (jeans over the
    // school shoe: 116 crossing pairs and 1 particle inside with it, 357 and 8 without, same strain), so it stays.
    bool isOuter(FootwearRegion r) const {
        if (!closed_ || footwearRegionRenderOnly(r) || r == FootwearRegion::Footbed || r == FootwearRegion::Tongue) return false;
        return true;
    }
    bool closedProduct() const { return closed_; }
    // What a sock inside the shoe is kept within: the shoe's walls. Not the collar binding: it is a closed tube around the opening, double-sided, so
    // its nearest-surface normal says nothing about the shoe's inside. A sock particle at the opening, nearest to the binding, was projected along
    // that normal into or across the tube on the first substep (958 of 993 sock/shoe crossing pairs, school shoe, ankle sock, Walk; 0 at fit).
    static bool isShellWall(FootwearRegion r) { return r == FootwearRegion::Upper || r == FootwearRegion::ToeCap || r == FootwearRegion::HeelCounter; }
    void build(const FootwearFootBuild& f) {
        closed_ = f.part(FootwearRegion::HeelCounter) != nullptr;
        const auto outer = [this](FootwearRegion r) { return isOuter(r); };
        hasOuter_ = buildOne(outer_, outerMesh_, f, outer);
        hasBed_ = buildOne(bed_, bedMesh_, f, [](FootwearRegion r) { return r == FootwearRegion::Footbed; });
        hasShell_ = f.part(FootwearRegion::HeelCounter) != nullptr && buildOne(shell_, shellMesh_, f, isShellWall);
    }
    // Takes the current pose. The surfaces interpolate from the previous one inside a frame, as the body collider does.
    void update(const FootwearFootBuild& f) {
        const auto outer = [this](FootwearRegion r) { return isOuter(r); };
        refit(outer_, hasOuter_, f, outer);
        refit(bed_, hasBed_, f, [](FootwearRegion r) { return r == FootwearRegion::Footbed; });
        refit(shell_, hasShell_, f, isShellWall);
        lo_ = Vec3(1e9f); hi_ = Vec3(-1e9f);
        for (const FootwearPart& p : f.parts) for (const Vec3& v : p.posed.vertices) { lo_ = glm::min(lo_, v); hi_ = glm::max(hi_, v); }
    }
    void snap() { if (hasOuter_) outer_.snapToCurrent(); if (hasBed_) bed_.snapToCurrent(); if (hasShell_) shell_.snapToCurrent(); }
    void interpolate(float alpha) { if (hasOuter_) outer_.setInterpolation(alpha); if (hasBed_) bed_.setInterpolation(alpha); if (hasShell_) shell_.setInterpolation(alpha); }
    bool isNear(const Vec3& p, float margin) const {
        return p.x > lo_.x - margin && p.x < hi_.x + margin && p.y > lo_.y - margin && p.y < hi_.y + margin && p.z > lo_.z - margin && p.z < hi_.z + margin;
    }
    const DeformableBodyCollider& outer() const { return outer_; }
    const DeformableBodyCollider& bed() const { return bed_; }
    const DeformableBodyCollider& shell() const { return shell_; }
    bool hasShell() const { return hasShell_; }
    bool hasBed() const { return hasBed_; }
    bool hasOuter() const { return hasOuter_; }

private:
    template <typename Pred>
    static bool buildOne(DeformableBodyCollider& c, GarmentMesh& m, const FootwearFootBuild& f, Pred&& pred) {
        m = FootwearCollision::combined(f, pred, false);
        return !m.indices.empty() && c.build(m);
    }
    template <typename Pred>
    void refit(DeformableBodyCollider& c, bool has, const FootwearFootBuild& f, Pred&& pred) {
        if (!has) return;
        scratch_.clear();
        for (const FootwearPart& p : f.parts) if (pred(p.region)) scratch_.insert(scratch_.end(), p.posed.vertices.begin(), p.posed.vertices.end());
        c.update(scratch_);
    }
    DeformableBodyCollider outer_, bed_, shell_;
    GarmentMesh outerMesh_, bedMesh_, shellMesh_;
    bool closed_ = true;
    bool hasOuter_ = false, hasBed_ = false, hasShell_ = false;
    Vec3 lo_{0.0f}, hi_{0.0f};
    std::vector<Vec3> scratch_;
};

// The particles of one sock that a closed shell contains in the current state (winding number over shell and footbed). Only these are held inside it:
// the leg of a sock leaves through the opening and is free.
inline std::vector<uint32_t> particlesInsideShell(const FootwearFootBuild& f, const std::vector<Vec3>& positions, const std::vector<uint32_t>& vertexPanel, size_t footIndex, const GarmentMesh& body, const CharacterRig& rig) {
    std::vector<uint32_t> out;
    if (!f.part(FootwearRegion::HeelCounter)) return out;
    FootwearCollision::FootQuery q;
    FootwearCollision::buildQuery(q, f, body, rig);
    q.soleVerts.clear(); q.upperVerts.clear();
    for (const FootwearPart& p : f.parts) {
        if (p.region == FootwearRegion::Footbed) q.soleVerts.insert(q.soleVerts.end(), p.posed.vertices.begin(), p.posed.vertices.end());
        if (FootwearCollision::isClosedShell(p.region)) q.upperVerts.insert(q.upperVerts.end(), p.posed.vertices.begin(), p.posed.vertices.end());
    }
    for (uint32_t i = 0; i < positions.size(); ++i)
        if (vertexPanel[i] / 2 == footIndex && FootwearCollision::windingNumber(positions[i], q) > 0.5f) out.push_back(i);
    return out;
}

struct FootwearContactStats { size_t corrected = 0, contained = 0; float maxCorrection = 0.0f; };

// A substep hook wrapping the simulation's own: body collision first, then footwear. Identified by type, so a session can see whether a
// simulation that was set up again has lost it (GarmentSimulation installs its own hook at setup).
class FootwearClothContact {
public:
    struct State {
        std::array<FootwearContactSurfaces*, 2> surfaces{nullptr, nullptr};
        std::function<void()> refresh;     // at the first substep of a frame: pose the footwear for this frame's end
        float thickness = 0.002f, friction = 0.2f, nearMargin = 0.08f;
        bool outside = true;               // garments: stay outside the outer surface
        bool footbed = false;              // socks: stay above the footbed
        std::array<std::vector<uint32_t>, 2> contained;   // socks: particles kept inside the closed shell
        float containMargin = 0.0005f;
        const DeformableBodyCollider* extraOutside = nullptr;   // garments: the sock's surface
        FootwearContactStats stats;
        std::vector<char> mask;
        DeformableBodyCollider::ProjectionCache cache;
    };

    FootwearClothContact(XPBDClothSolver& solver, std::function<void(int, int)> base, std::shared_ptr<State> state) : solver_(&solver), base_(std::move(base)), state_(std::move(state)) {}

    static std::shared_ptr<State> install(XPBDClothSolver& solver, std::shared_ptr<State> state) {
        auto base = solver.substepHook;
        solver.substepHook = FootwearClothContact(solver, std::move(base), state);
        return state;
    }
    static bool installed(XPBDClothSolver& solver) { return solver.substepHook.target<FootwearClothContact>() != nullptr; }

    void operator()(int s, int n) {
        if (base_) base_(s, n);
        State& st = *state_;
        if (s == 0 && st.refresh) st.refresh();
        const float alpha = static_cast<float>(s + 1) / static_cast<float>(n);
        auto& P = solver_->positions;
        auto& W = solver_->invMass;
        for (size_t side = 0; side < 2; ++side) {
            FootwearContactSurfaces* surf = st.surfaces[side];
            if (!surf) continue;
            surf->interpolate(alpha);
            st.mask.assign(P.size(), 0);
            bool any = false;
            for (size_t i = 0; i < P.size(); ++i) if (W[i] > 0.0f && surf->isNear(P[i], st.nearMargin)) { st.mask[i] = 1; any = true; }
            if (!any) continue;
            st.cache.only = &st.mask;
            if (st.outside && surf->hasOuter()) {
                const ProjectionStats ps = surf->outer().project(P, W, st.thickness, &solver_->prevPositions, st.friction, &st.cache);
                st.stats.corrected += ps.corrected;
                st.stats.maxCorrection = std::max(st.stats.maxCorrection, ps.maxCorrection);
            }
            if (st.footbed && surf->hasBed()) {
                const ProjectionStats ps = surf->bed().project(P, W, st.thickness, &solver_->prevPositions, st.friction, &st.cache);
                st.stats.corrected += ps.corrected;
                st.stats.maxCorrection = std::max(st.stats.maxCorrection, ps.maxCorrection);
            }
            st.cache.only = nullptr;
            if (surf->hasShell()) {
                for (uint32_t i : st.contained[side]) {
                    if (W[i] <= 0.0f) continue;
                    const BodyContact c = surf->shell().closest(P[i]);
                    if (!c.found || c.signedDistance <= -st.containMargin) continue;
                    P[i] = c.point - c.normal * st.containMargin;
                    ++st.stats.contained;
                }
            }
        }
        if (st.extraOutside) {
            st.mask.assign(P.size(), 0);
            for (size_t i = 0; i < P.size(); ++i) {
                if (W[i] <= 0.0f) continue;
                for (size_t side = 0; side < 2; ++side)
                    if (st.surfaces[side] && st.surfaces[side]->isNear(P[i], 0.5f)) st.mask[i] = 1;
            }
            st.cache.only = &st.mask;
            const ProjectionStats ps = st.extraOutside->project(P, W, st.thickness, nullptr, 0.0f, &st.cache);
            st.stats.corrected += ps.corrected;
            st.cache.only = nullptr;
        }
    }

private:
    XPBDClothSolver* solver_;
    std::function<void(int, int)> base_;
    std::shared_ptr<State> state_;
};

} // namespace clo3d
