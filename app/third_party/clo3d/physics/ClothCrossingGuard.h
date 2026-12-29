#pragma once
// Keeps cloth from passing through cloth within a substep (docs/engineering/CLOTH_CROSSING_GUARD.md).
//
// The contacts of ClothTriangleCollision.h push cloth apart, but nothing there stops a point or an edge that is carried
// through other cloth in one substep, or that a later correction (the body, a seam) pushes through it. This is the last
// step of the substep: for every close vertex-triangle and edge-edge pair it shortens the motion of the substep just enough
// that the pair cannot cross.
//
// The idea is "Divide and Truncate" (DAT) as published in NeDO (Zhou et al., 2026) and Newton (Apache-2.0,
// https://github.com/newton-physics/newton): a plane between two convex elements, and each vertex cut where it would pass the
// plane. This is an independent C++ implementation for the CPU solver, and it differs in what garments need:
//   * a moving plane first. Two layers carried along by a walking body do not approach each other, yet both pass a plane that
//     stands still. A direction n that separates a pair at the start AND at the end of the substep separates it at every moment
//     between, because all paths are straight: min_A n.x(t) - max_B n.x(t) is concave in t. Such a pair is left alone, and a pair
//     that has to be cut is cut against the plane at its end position. Only what is still not separated after `kMovingPasses`
//     gets the standing plane of DAT, which stays valid when other pairs shorten the motion further, so the loop ends.
//   * held points (invMass 0: bands, cloth fixed to the body) keep their motion; the free side gives way.
//   * points sewn together are shortened together, so the guard never opens a seam.
//   * cloth that already passes through cloth is left out until it is free again: a rule that forbids crossing would also
//     forbid the way back.
#include "ClothTriangleCollision.h"
#include <glm/glm.hpp>
#if defined(__SSE2__) || defined(_M_X64)
#include <emmintrin.h>
#define CLO3D_BOX_SSE2 1
#endif

namespace clo3d {

struct ClothCrossingGuardStats {
    size_t pairs = 0;        // pairs whose swept boxes meet
    size_t shortened = 0;    // particles whose motion was shortened
    size_t yielded = 0;      // particles that kept their motion because the body needs them where they go
    size_t standing = 0;     // pairs that needed the standing plane
    size_t tangled = 0;      // particles left out because their cloth already crosses (last frame)
    size_t pushed = 0;       // particles moved ahead of such cloth
    size_t unguarded = 0;    // pairs that held points carry through each other
    size_t unresolved = 0;   // pairs not separated when the pass limit was reached (expected: 0)
    double milliseconds = 0.0;
    void add(const ClothCrossingGuardStats& o) {
        pairs += o.pairs; shortened += o.shortened; yielded += o.yielded; pushed += o.pushed; standing += o.standing; tangled = o.tangled;
        unguarded += o.unguarded; unresolved += o.unresolved; milliseconds += o.milliseconds;
    }
};

// An axis-aligned box. The upper corner is kept negated, so that both corners grow with a minimum and one comparison of four
// numbers does each half of the test.
struct alignas(16) ClothBox {
    std::array<float, 4> low{1e30f, 1e30f, 1e30f, 0.0f}, high{1e30f, 1e30f, 1e30f, 0.0f};   // empty: meets nothing
    static ClothBox of(const Vec3& lo, const Vec3& hi) { return {{lo.x, lo.y, lo.z, 0.0f}, {-hi.x, -hi.y, -hi.z, 0.0f}}; }
#ifdef CLO3D_BOX_SSE2
    ClothBox joined(const ClothBox& o) const {
        ClothBox r;
        _mm_store_ps(r.low.data(), _mm_min_ps(_mm_load_ps(low.data()), _mm_load_ps(o.low.data())));
        _mm_store_ps(r.high.data(), _mm_min_ps(_mm_load_ps(high.data()), _mm_load_ps(o.high.data())));
        return r;
    }
    bool meets(const ClothBox& o) const {   // low <= o's upper corner and o.low <= the upper corner
        const __m128 zero = _mm_setzero_ps();
        const __m128 a = _mm_cmple_ps(_mm_add_ps(_mm_load_ps(low.data()), _mm_load_ps(o.high.data())), zero);
        const __m128 b = _mm_cmple_ps(_mm_add_ps(_mm_load_ps(o.low.data()), _mm_load_ps(high.data())), zero);
        return _mm_movemask_ps(_mm_and_ps(a, b)) == 15;
    }
#else
    ClothBox joined(const ClothBox& o) const {
        ClothBox r;
        for (int k = 0; k < 3; ++k) { r.low[k] = std::min(low[k], o.low[k]); r.high[k] = std::min(high[k], o.high[k]); }
        return r;
    }
    bool meets(const ClothBox& o) const {
        for (int k = 0; k < 3; ++k) if (!(low[k] + o.high[k] <= 0.0f && o.low[k] + high[k] <= 0.0f)) return false;
        return true;
    }
#endif
};

// Pairs of triangles whose boxes meet, from a tree of boxes. Which triangles lie together changes little within a frame, so the
// tree is built once per frame and only its boxes are renewed in every substep.
class ClothTriangleTree {
public:
    void build(const std::vector<std::array<uint32_t, 3>>& tris, const std::vector<Vec3>& X) {
        order_.resize(tris.size());
        center_.resize(tris.size());
        for (uint32_t t = 0; t < tris.size(); ++t) { order_[t] = t; center_[t] = X[tris[t][0]] + X[tris[t][1]] + X[tris[t][2]]; }
        nodes_.clear();
        if (!tris.empty()) split(0, static_cast<uint32_t>(tris.size()));
    }
    // One box per triangle; an empty one takes no part.
    void refit(const std::vector<ClothBox>& box) {
        for (size_t k = nodes_.size(); k-- > 0;) {
            Node& n = nodes_[k];
            if (n.count) {
                n.box = box[order_[n.first]];
                for (uint32_t j = 1; j < n.count; ++j) n.box = n.box.joined(box[order_[n.first + j]]);
            } else n.box = nodes_[k + 1].box.joined(nodes_[n.first].box);
        }
    }
    // Calls f(s, t) once for every two different triangles whose boxes meet.
    template <class F> void pairs(const std::vector<ClothBox>& box, F&& f) {
        if (nodes_.empty()) return;
        auto leaf = [&](uint32_t s, uint32_t t) { if (box[s].meets(box[t])) f(s, t); };
        stack_.assign(1, {0u, 0u});
        while (!stack_.empty()) {
            const auto [a, b] = stack_.back();
            stack_.pop_back();
            const Node &A = nodes_[a], &B = nodes_[b];
            if (a == b) {
                if (A.count) { for (uint32_t i = 0; i < A.count; ++i) for (uint32_t j = i + 1; j < A.count; ++j) leaf(order_[A.first + i], order_[A.first + j]); }
                else { stack_.push_back({a + 1, a + 1}); stack_.push_back({A.first, A.first}); stack_.push_back({a + 1, A.first}); }
                continue;
            }
            if (!A.box.meets(B.box)) continue;
            if (A.count && B.count) { for (uint32_t i = 0; i < A.count; ++i) for (uint32_t j = 0; j < B.count; ++j) leaf(order_[A.first + i], order_[B.first + j]); }
            else if (B.count || (!A.count && A.size >= B.size)) { stack_.push_back({a + 1, b}); stack_.push_back({A.first, b}); }
            else { stack_.push_back({a, b + 1}); stack_.push_back({a, B.first}); }
        }
    }
    bool ready() const { return !nodes_.empty(); }

private:
    struct Node { ClothBox box; uint32_t first = 0, count = 0, size = 0; };   // leaf: its triangles in order_; else the second child (the first follows it)
    void split(uint32_t begin, uint32_t end) {
        const size_t me = nodes_.size();
        nodes_.push_back({ClothBox(), begin, end - begin, end - begin});
        if (end - begin <= 4) return;
        Vec3 a = center_[order_[begin]], b = a;
        for (uint32_t k = begin; k < end; ++k) { a = glm::min(a, center_[order_[k]]); b = glm::max(b, center_[order_[k]]); }
        const Vec3 d = b - a;
        const int axis = d.x >= d.y && d.x >= d.z ? 0 : d.y >= d.z ? 1 : 2;
        const uint32_t mid = begin + (end - begin) / 2;
        std::nth_element(order_.begin() + begin, order_.begin() + mid, order_.begin() + end, [&](uint32_t s, uint32_t t) { return center_[s][axis] != center_[t][axis] ? center_[s][axis] < center_[t][axis] : s < t; });
        nodes_[me].count = 0;
        split(begin, mid);
        nodes_[me].first = static_cast<uint32_t>(nodes_.size());
        split(mid, end);
    }
    std::vector<uint32_t> order_;
    std::vector<Vec3> center_;
    std::vector<Node> nodes_;
    std::vector<std::array<uint32_t, 2>> stack_;
};

class ClothCrossingGuard {
public:
    using D3 = glm::dvec3;
    static constexpr double kGap = 2e-5;       // m, separation kept between two elements (less only if they started closer)
    static constexpr int kMovingPasses = 6;
    static constexpr int kMaxPasses = 200;

    // layer: collision layer per particle. Layers in selfLayers are also guarded against themselves; cloth of different layers
    // always is. weld: a representative per group of particles sewn together (empty: none are).
    void setup(const std::vector<uint32_t>& indices, const std::vector<uint8_t>& layer, const std::vector<uint8_t>& selfLayers,
               std::vector<uint32_t> weld) {
        *this = ClothCrossingGuard();
        layer_ = layer;
        const size_t n = layer.size();
        weld_ = std::move(weld);
        if (weld_.size() != n) { weld_.resize(n); for (uint32_t i = 0; i < n; ++i) weld_[i] = i; }
        self_.assign(256, 0);
        for (uint8_t l : selfLayers) self_[l] = 1;
        for (size_t t = 0; t + 2 < indices.size(); t += 3) tris_.push_back({indices[t], indices[t + 1], indices[t + 2]});
        std::vector<uint8_t> owned(n, 0);
        std::unordered_set<uint64_t> known;
        for (const auto& tr : tris_) {
            firstPoint_.push_back(static_cast<uint32_t>(points_.size()));
            firstEdge_.push_back(static_cast<uint32_t>(edges_.size()));
            for (int k = 0; k < 3; ++k) {
                uint32_t a = tr[k], b = tr[(k + 1) % 3];
                if (!owned[a]) { owned[a] = 1; points_.push_back(a); }
                if (a > b) std::swap(a, b);
                if (known.insert((static_cast<uint64_t>(a) << 32) | b).second) edges_.push_back({a, b});
            }
        }
        firstPoint_.push_back(static_cast<uint32_t>(points_.size()));
        firstEdge_.push_back(static_cast<uint32_t>(edges_.size()));
        for (uint32_t i : points_) pointRoot_.push_back(weld_[i]);
        for (const auto& e : edges_) edgeRoot_.push_back({weld_[e[0]], weld_[e[1]]});
        for (const auto& t : tris_) triRoot_.push_back({weld_[t[0]], weld_[t[1]], weld_[t[2]]});
        std::map<uint32_t, std::vector<uint32_t>> groups;
        for (uint32_t i = 0; i < n; ++i) if (weld_[i] != i) { auto& g = groups[weld_[i]]; if (g.empty()) g.push_back(weld_[i]); g.push_back(i); }
        for (auto& [root, g] : groups) groups_.push_back(std::move(g));
        tangled_.assign(n, 0);
        ready_ = true;
    }
    bool ready() const { return ready_; }

    // Finds the cloth that already passes through cloth. Called once per frame, on the positions the frame starts from.
    void findTangles(const std::vector<Vec3>& X) {
        std::fill(tangled_.begin(), tangled_.end(), uint8_t{0});
        crossings_ = 0;
        const size_t nt = tris_.size();
        triBox_.resize(nt);
        for (size_t t = 0; t < nt; ++t) {
            const auto& v = tris_[t];
            triBox_[t] = ClothBox::of(glm::min(glm::min(X[v[0]], X[v[1]]), X[v[2]]), glm::max(glm::max(X[v[0]], X[v[1]]), X[v[2]]));
        }
        tree_.build(tris_, X);
        tree_.refit(triBox_);
        auto through = [&](uint32_t s, uint32_t t) {   // the edges of s through t
            const auto& tr = tris_[t];
            for (uint32_t k = firstEdge_[s]; k < firstEdge_[s + 1]; ++k) {
                const auto& g = edges_[k];
                if (meets(g.data(), 2, tr.data(), 3) || !pierces(X, g, tr)) continue;
                ++crossings_;
                for (uint32_t v : g) tangled_[v] = 1;
                for (uint32_t v : tr) tangled_[v] = 1;
            }
        };
        tree_.pairs(triBox_, [&](uint32_t s, uint32_t t) { if (guarded(tris_[s][0], tris_[t][0])) { through(s, t); through(t, s); } });
        for (const auto& g : groups_) {
            bool any = false;
            for (uint32_t i : g) any = any || tangled_[i];
            if (any) for (uint32_t i : g) tangled_[i] = 1;
        }
    }
    size_t crossings() const { return crossings_; }   // edges through triangles in the last findTangles

    // `inside(i, x)`: whether particle i may not end at x because it would be in the body. Such a particle keeps its whole motion,
    // which the body gave it, and pushes the cloth against it ahead of it. Only where that cannot give way either is it crossed: a
    // garment that passes through another for a moment is a smaller fault than one that sinks into the wearer.
    //
    // start: positions at the start of the substep. P: positions at its end, shortened where needed. prev: the positions the
    // solver takes the velocity from; the velocity of a shortened particle is shortened by the same factor.
    template <class Inside>
    ClothCrossingGuardStats apply(const std::vector<Vec3>& start, std::vector<Vec3>& P, std::vector<Vec3>& prev, const std::vector<float>& w, Inside&& inside) {
        ClothCrossingGuardStats st;
        if (!ready_ || start.size() != P.size() || P.size() != layer_.size()) return st;
        const auto t0 = std::chrono::steady_clock::now();
        const size_t n = P.size();
        fixed_.resize(n);
        for (size_t i = 0; i < n; ++i) fixed_[i] = w[i] <= 0.0f;
        for (const auto& g : groups_) {
            bool any = false;
            for (uint32_t i : g) any = any || fixed_[i];
            if (any) for (uint32_t i : g) fixed_[i] = 1;
        }
        move_.resize(n);
        factor_.assign(n, 1.0);
        for (size_t i = 0; i < n; ++i) move_[i] = D3(P[i]) - D3(start[i]);
        room_.assign(n, static_cast<float>(kGap));
        gather(start, P);
        yielded_.clear();
        st.pairs = pairs_.size();
        for (uint8_t t : tangled_) st.tangled += t;

        bool everywhere = false, settled = false;
        auto startAgain = [&] {
            factor_.assign(n, 1.0);
            for (size_t i = 0; i < n; ++i) move_[i] = D3(P[i]) - D3(start[i]);
            gather(start, P);
            st.unguarded = 0;
        };
        for (int round = 0;; ++round) {
            separate(start, st, round > 0);
            if (round > 0 && !everywhere) {   // a push that travelled out of the area searched for it: look everywhere
                for (size_t i = 0; i < n && !everywhere; ++i) everywhere = moved_[i] && room_[i] < kPushRoom;
                if (everywhere) {
                    room_.assign(n, kPushRoom);
                    startAgain();
                    separate(start, st, true);
                }
            }
            bool again = false;
            for (size_t i = 0; round < kYieldRounds && i < n; ++i)
                if ((factor_[i] < 1.0 || moved_[i]) && !fixed_[i] && inside(i, Vec3(D3(start[i]) + move_[i]))) { fixed_[i] = 1; yielded_.push_back(static_cast<uint32_t>(i)); again = true; }
            if (!again) { settled = round < kYieldRounds; break; }
            for (const auto& g : groups_) {
                bool any = false;
                for (uint32_t i : g) any = any || fixed_[i];
                if (any) for (uint32_t i : g) fixed_[i] = 1;
            }
            // Pushed cloth can meet what it was clear of: a wider search around the particles that push.
            for (size_t i = 0; i < n && !everywhere; ++i)
                for (uint32_t y : yielded_) { const Vec3 d = P[i] - P[y]; if (glm::dot(d, d) < kPushReach * kPushReach) { room_[i] = kPushRoom; break; } }
            startAgain();
        }
        // Whatever the rounds above did not settle: a particle never ends in the body because of the guard.
        for (size_t i = 0; !settled && i < n; ++i) {
            if ((factor_[i] >= 1.0 && !moved_[i]) || !inside(i, Vec3(D3(start[i]) + move_[i]))) continue;
            released_.assign(1, static_cast<uint32_t>(i));
            for (const auto& g : groups_) if (std::find(g.begin(), g.end(), static_cast<uint32_t>(i)) != g.end()) released_ = g;
            for (uint32_t k : released_) { factor_[k] = 1.0; moved_[k] = 0; move_[k] = D3(P[k]) - D3(start[k]); tangled_[k] = 1; yielded_.push_back(k); }
        }
        st.yielded = yielded_.size();
        for (const Pair& p : pairs_) if (p.crossed) for (uint32_t v : p.v) tangled_[v] = 1;   // no longer on the sides they started on
        for (size_t i = 0; i < n; ++i) {
            if (factor_[i] >= 1.0 && !moved_[i]) continue;
            st.shortened += factor_[i] < 1.0;
            st.pushed += moved_[i];
            const Vec3 velocity = P[i] - prev[i];
            P[i] = Vec3(D3(start[i]) + move_[i]);
            prev[i] = P[i] - velocity * static_cast<float>(factor_[i]);
        }
        st.milliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        return st;
    }
    ClothCrossingGuardStats apply(const std::vector<Vec3>& start, std::vector<Vec3>& P, std::vector<Vec3>& prev, const std::vector<float>& w) {
        return apply(start, P, prev, w, [](size_t, const Vec3&) { return false; });
    }

private:
    static constexpr int kYieldRounds = 3;
    static constexpr int kPushPasses = 20;       // moving planes when cloth is pushed: a push travels from layer to layer
    static constexpr float kPushRoom = 0.008f;   // m, the farthest a particle is pushed in one substep
    static constexpr float kPushReach = 0.05f;   // m around a pushing particle in which the cloth it can move is looked for first
    void separate(const std::vector<Vec3>& start, ClothCrossingGuardStats& st, bool push) {
        const size_t n = layer_.size();
        const int moving = push ? kPushPasses : kMovingPasses;
        moved_.assign(n, 0);
        added_.assign(n, 0.0);
        dirty_.assign(n, 1);
        for (Pair& p : pairs_) p.crossed = false;
        for (int pass = 0; pass < kMaxPasses; ++pass) {
            cut_.assign(n, 1.0);
            push_.assign(n, D3(0.0));
            bool any = false;
            size_t open = 0;
            for (Pair& p : pairs_) {
                if (p.off || !(dirty_[p.v[0]] | dirty_[p.v[1]] | dirty_[p.v[2]] | dirty_[p.v[3]])) continue;
                D3 dir;
                double gap;
                if (separated(p, start, dir, gap)) continue;
                if (gap <= 0.0) { p.off = true; continue; }        // touching at the start: no side to keep
                ++open;
                if (pass >= moving) ++st.standing;
                if (!cut(p, start, dir, gap, pass >= moving, push && pass < moving)) { p.off = p.crossed = true; ++st.unguarded; }
                any = true;
            }
            st.unresolved = open;
            if (!any) break;
            for (const auto& g : groups_) {
                double least = 1.0;
                for (uint32_t i : g) least = std::min(least, cut_[i]);
                if (least < 1.0) for (uint32_t i : g) cut_[i] = least;
                D3 longest(0.0);
                for (uint32_t i : g) if (glm::dot(push_[i], push_[i]) > glm::dot(longest, longest)) longest = push_[i];
                for (uint32_t i : g) push_[i] = longest;
            }
            for (size_t i = 0; i < n; ++i) {
                const double l = glm::length(push_[i]);
                dirty_[i] = cut_[i] < 1.0 || l > 0.0;
                if (l > 0.0) { move_[i] += push_[i]; added_[i] += l; moved_[i] = 1; }
                else if (dirty_[i]) { factor_[i] *= cut_[i]; move_[i] *= cut_[i]; }
            }
        }
    }

    struct Pair { std::array<uint32_t, 4> v; uint8_t first; bool off, crossed = false; };   // first: 1 = vertex and triangle, 2 = two edges

    bool guarded(uint32_t a, uint32_t b) const { return layer_[a] != layer_[b] || self_[layer_[a]]; }
    bool meets(const uint32_t* a, int na, const uint32_t* b, int nb) const {
        for (int i = 0; i < na; ++i) for (int j = 0; j < nb; ++j) if (weld_[a[i]] == weld_[b[j]]) return true;
        return false;
    }
    static bool pierces(const std::vector<Vec3>& X, const std::array<uint32_t, 2>& e, const std::array<uint32_t, 3>& t) {
        const D3 a(X[t[0]]), u = D3(X[t[1]]) - a, v = D3(X[t[2]]) - a, o(X[e[0]]), d = D3(X[e[1]]) - o;
        const D3 q = glm::cross(d, v);
        const double det = glm::dot(u, q);
        if (std::abs(det) < 1e-18) return false;
        const D3 s = o - a;
        const double b = glm::dot(s, q) / det;
        if (b < 0.0 || b > 1.0) return false;
        const D3 r = glm::cross(s, u);
        const double c = glm::dot(d, r) / det, at = glm::dot(v, r) / det;
        return c >= 0.0 && b + c <= 1.0 && at >= 0.0 && at <= 1.0;
    }

    // The pairs whose swept boxes meet; the box of a particle is room_ wider on every side. Tangled cloth takes no part. Every
    // particle and every edge belongs to one of its triangles, so a pair is found with the pair of their triangles, and once.
    void gather(const std::vector<Vec3>& X0, const std::vector<Vec3>& X1) {
        const size_t n = X0.size(), nt = tris_.size();
        pairs_.clear();
        pointBox_.resize(points_.size()); edgeBox_.resize(edges_.size()); triBox_.resize(nt); at_.resize(n);
        for (size_t i = 0; i < n; ++i) { const Vec3 pad(room_[i]); at_[i] = tangled_[i] ? ClothBox() : ClothBox::of(glm::min(X0[i], X1[i]) - pad, glm::max(X0[i], X1[i]) + pad); }
        for (size_t k = 0; k < points_.size(); ++k) pointBox_[k] = at_[points_[k]];
        for (size_t e = 0; e < edges_.size(); ++e) edgeBox_[e] = tangled_[edges_[e][0]] | tangled_[edges_[e][1]] ? ClothBox() : at_[edges_[e][0]].joined(at_[edges_[e][1]]);
        for (size_t t = 0; t < nt; ++t) triBox_[t] = at_[tris_[t][0]].joined(at_[tris_[t][1]]).joined(at_[tris_[t][2]]);
        if (!tree_.ready()) tree_.build(tris_, X0);
        tree_.refit(triBox_);
        // Most triangles that meet are neighbours, whose elements share a point: that is asked first, without a branch for each.
        auto points = [&](uint32_t s, uint32_t t) {   // the particles of s against t
            const auto& r = triRoot_[t];
            for (uint32_t k = firstPoint_[s]; k < firstPoint_[s + 1]; ++k) {
                const uint32_t p = pointRoot_[k];
                if (((p == r[0]) | (p == r[1]) | (p == r[2])) || !pointBox_[k].meets(triBox_[t])) continue;
                const std::array<uint32_t, 4> v{points_[k], tris_[t][0], tris_[t][1], tris_[t][2]};
                if (!(tangled_[v[1]] | tangled_[v[2]] | tangled_[v[3]])) pairs_.push_back({v, 1, false});
            }
        };
        tree_.pairs(triBox_, [&](uint32_t s, uint32_t t) {
            if (!guarded(tris_[s][0], tris_[t][0])) return;
            points(s, t);
            points(t, s);
            for (uint32_t e = firstEdge_[s]; e < firstEdge_[s + 1]; ++e)
                for (uint32_t f = firstEdge_[t]; f < firstEdge_[t + 1]; ++f) {
                    const auto &a = edgeRoot_[e], &b = edgeRoot_[f];
                    if (((a[0] == b[0]) | (a[0] == b[1]) | (a[1] == b[0]) | (a[1] == b[1])) || !edgeBox_[e].meets(edgeBox_[f])) continue;
                    const std::array<uint32_t, 4> v{edges_[e][0], edges_[e][1], edges_[f][0], edges_[f][1]};
                    pairs_.push_back({v, 2, false});
                }
        });
    }

    // From the second element to the first, between their closest points: the direction that separates two convex sets best.
    static D3 between(const std::array<D3, 4>& x, int first) {
        if (first == 1) return x[0] - closestOnTriangle(x[0], x[1], x[2], x[3]);
        const D3 u = x[1] - x[0], v = x[3] - x[2], r = x[0] - x[2];
        const double a = glm::dot(u, u), e = glm::dot(v, v), f = glm::dot(v, r), b = glm::dot(u, v), c = glm::dot(u, r);
        if (a < 1e-18 || e < 1e-18) return r;
        const double den = a * e - b * b;
        double s = den > 1e-12 * a * e ? std::clamp((b * f - c * e) / den, 0.0, 1.0) : 0.0;
        double t = (b * s + f) / e;
        if (t < 0.0) { t = 0.0; s = std::clamp(-c / a, 0.0, 1.0); }
        else if (t > 1.0) { t = 1.0; s = std::clamp((b - c) / a, 0.0, 1.0); }
        return r + u * s - v * t;
    }
    static D3 closestOnTriangle(const D3& p, const D3& a, const D3& b, const D3& c) {   // Ericson, Real-Time Collision Detection 5.1.5
        const D3 ab = b - a, ac = c - a, ap = p - a, bp = p - b, cp = p - c;
        const double d1 = glm::dot(ab, ap), d2 = glm::dot(ac, ap), d3 = glm::dot(ab, bp), d4 = glm::dot(ac, bp), d5 = glm::dot(ab, cp), d6 = glm::dot(ac, cp);
        if (d1 <= 0.0 && d2 <= 0.0) return a;
        if (d3 >= 0.0 && d4 <= d3) return b;
        const double vc = d1 * d4 - d3 * d2;
        if (vc <= 0.0 && d1 >= 0.0 && d3 <= 0.0) return a + ab * (d1 / (d1 - d3));
        if (d6 >= 0.0 && d5 <= d6) return c;
        const double vb = d5 * d2 - d1 * d6;
        if (vb <= 0.0 && d2 >= 0.0 && d6 <= 0.0) return a + ac * (d2 / (d2 - d6));
        const double va = d3 * d6 - d5 * d4, k = (d4 - d3) + (d5 - d6);
        if (va <= 0.0 && d4 >= d3 && d5 >= d6) return b + (c - b) * (k > 0.0 ? (d4 - d3) / k : 0.0);
        const double sum = va + vb + vc;
        if (!(std::abs(sum) > 1e-30)) return a;
        return a + ab * (vb / sum) + ac * (vc / sum);
    }
    static double gapAlong(const D3& n, const std::array<D3, 4>& x, int first) {
        double low = 1e30, high = -1e30;
        for (int k = 0; k < first; ++k) low = std::min(low, glm::dot(n, x[k] - x[first]));
        for (int k = first; k < 4; ++k) high = std::max(high, glm::dot(n, x[k] - x[first]));
        return low - high;
    }
    // Gap the pair must keep: kGap, or what it started with if that is less.
    static double keep(double gap) { return std::min(kGap, gap); }

    // True if one direction separates the pair at the start and at the end. Otherwise dir / gap: the direction between the closest
    // points at the start and the distance there.
    bool separated(const Pair& p, const std::vector<Vec3>& start, D3& dir, double& gap) const {
        std::array<D3, 4> a, b;
        const D3 o(start[p.v[0]]);
        for (int k = 0; k < 4; ++k) { a[k] = D3(start[p.v[k]]) - o; b[k] = a[k] + move_[p.v[k]]; }
        const D3 d = between(a, p.first);
        gap = glm::length(d);
        if (gap < 1e-9) { gap = 0.0; return false; }
        dir = d / gap;
        gap = gapAlong(dir, a, p.first);
        if (gap <= 0.0) return false;
        const double need = keep(gap) * (1.0 - 1e-6);
        if (gapAlong(dir, b, p.first) >= need) return true;
        const D3 e = between(b, p.first);
        const double l = glm::length(e);
        return l > 1e-9 && gapAlong(e / l, b, p.first) >= need && gapAlong(e / l, a, p.first) >= need;
    }

    // Shortens the motion of the free particles so that `dir` separates the pair at the end of the substep. With `push`, free
    // particles in the way of held ones are moved out of it. False if neither helps.
    bool cut(const Pair& p, const std::vector<Vec3>& start, const D3& dir, double gap, bool standing, bool push) {
        const double half = 0.5 * keep(gap);
        const D3 o(start[p.v[p.first]]);
        std::array<double, 4> s, e;
        double base = -1e30;
        for (int k = 0; k < 4; ++k) { s[k] = glm::dot(dir, D3(start[p.v[k]]) - o); e[k] = s[k] + glm::dot(dir, move_[p.v[k]]); }
        for (int k = p.first; k < 4; ++k) base = std::max(base, s[k]);
        // The plane's height along dir: `least` .. `most` is where every particle can still be on its own side.
        double low = 1e30, high = -1e30, most = 1e30, least = -1e30;
        for (int k = 0; k < p.first; ++k) { low = std::min(low, e[k]); most = std::min(most, fixed_[p.v[k]] ? e[k] : standing ? s[k] : std::max(s[k], e[k])); }
        for (int k = p.first; k < 4; ++k) { high = std::max(high, e[k]); least = std::max(least, fixed_[p.v[k]] ? e[k] : standing ? s[k] : std::min(s[k], e[k])); }
        most -= half; least += half;
        if (least > most + 1e-12) {
            if (!push) return false;
            bool heldA = false, heldB = false;   // which side cannot give way
            for (int k = 0; k < 4; ++k) (k < p.first ? heldA : heldB) |= fixed_[p.v[k]] != 0;
            if (heldA && heldB) return false;
            for (int k = heldA ? p.first : 0; k < (heldA ? 4 : p.first); ++k) {
                const double d = heldA ? e[k] - (most - half) : least + half - e[k];
                if (d <= 0.0) continue;
                if (added_[p.v[k]] + d > kPushRoom) return false;
                if (d > glm::length(push_[p.v[k]])) push_[p.v[k]] = dir * (heldA ? -d : d);
            }
            return true;
        }
        double plane = 0.5 * (low + high);
        if (standing) {   // divided in proportion to how fast each side comes
            const double a = std::max(0.0, base + gap - low), b = std::max(0.0, high - base);
            plane = base + gap * std::clamp(a + b > 0.0 ? b / (a + b) : 0.5, 0.05, 0.95);
        }
        plane = std::clamp(plane, least, std::max(least, most));
        for (int k = 0; k < 4; ++k) {
            if (fixed_[p.v[k]]) continue;
            const double limit = k < p.first ? plane + half : plane - half, d = e[k] - s[k];
            const bool past = k < p.first ? e[k] < limit : e[k] > limit;
            if (past && std::abs(d) > 1e-15) cut_[p.v[k]] = std::min(cut_[p.v[k]], std::clamp((limit - s[k]) / d, 0.0, 1.0));
        }
        return true;
    }

    std::vector<uint8_t> layer_, self_, tangled_, fixed_, dirty_;
    std::vector<uint32_t> weld_;
    std::vector<std::vector<uint32_t>> groups_;
    std::vector<std::array<uint32_t, 3>> tris_;
    std::vector<std::array<uint32_t, 2>> edges_;
    std::vector<uint32_t> pointRoot_;                         // weld_ of the particles in points_, of the edges and of the triangles
    std::vector<std::array<uint32_t, 2>> edgeRoot_;
    std::vector<std::array<uint32_t, 3>> triRoot_;
    std::vector<ClothBox> at_, pointBox_, edgeBox_, triBox_;   // per particle; per entry of points_, edge and triangle
    std::vector<float> room_;
    std::vector<uint32_t> yielded_, released_;
    std::vector<Pair> pairs_;
    std::vector<D3> move_;
    std::vector<double> factor_, cut_, added_;
    std::vector<D3> push_;
    std::vector<uint8_t> moved_;
    ClothTriangleTree tree_;
    std::vector<uint32_t> firstPoint_, points_, firstEdge_;   // per triangle, the particles and the edges that belong to it
    size_t crossings_ = 0;
    bool ready_ = false;
};

} // namespace clo3d
