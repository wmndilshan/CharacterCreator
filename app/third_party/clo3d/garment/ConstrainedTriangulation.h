#pragma once
// Constrained triangulation of a simple polygon with interior points (phase 17).
//
// Unlike the plain Delaunay triangulation of SewnGarmentBuilder, every outline segment is an edge of the result by
// construction: the outline is ear-clipped, the interior points are inserted by splitting the triangle (or the edge)
// they lie in, and edges are flipped to the Delaunay criterion except the outline's own. It is used only for patterns
// whose outline the plain mesher cannot reproduce (SewnGarmentBuilder's recoverOutline), so the meshes of all other
// garments are unchanged. Deterministic: no hashing order, no randomness.
#include "../geometry/Mesh.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <map>
#include <utility>
#include <vector>

namespace clo3d::cdt {

using Tri = std::array<int, 3>;

inline double orient(const Vec2& a, const Vec2& b, const Vec2& c) {
    return (double(b.x) - a.x) * (double(c.y) - a.y) - (double(b.y) - a.y) * (double(c.x) - a.x);
}
// > 0: d is inside the circumcircle of the counter-clockwise triangle a, b, c.
inline double inCircle(const Vec2& a, const Vec2& b, const Vec2& c, const Vec2& d) {
    const double ax = double(a.x) - d.x, ay = double(a.y) - d.y, bx = double(b.x) - d.x, by = double(b.y) - d.y, cx = double(c.x) - d.x, cy = double(c.y) - d.y;
    const double a2 = ax * ax + ay * ay, b2 = bx * bx + by * by, c2 = cx * cx + cy * cy;
    return a2 * (bx * cy - by * cx) - b2 * (ax * cy - ay * cx) + c2 * (ax * by - ay * bx);
}

class Triangulation {
public:
    // `points`: the outline's `outline` indices (a simple closed polygon) plus interior points, which are all the others.
    // False: the outline is not a simple polygon.
    bool build(const std::vector<Vec2>& points, std::vector<int> outline) {
        P_ = &points;
        tris_.clear(); at_.clear(); fixed_.clear();
        if (outline.size() < 3) return false;
        double area = 0.0;
        for (size_t i = 0; i < outline.size(); ++i) {
            const Vec2& a = points[outline[i]]; const Vec2& b = points[outline[(i + 1) % outline.size()]];
            area += double(a.x) * b.y - double(b.x) * a.y;
        }
        if (area < 0.0) std::reverse(outline.begin(), outline.end());
        std::vector<char> onOutline(points.size(), 0);
        for (size_t i = 0; i < outline.size(); ++i) {
            if (onOutline[outline[i]]) return false;
            onOutline[outline[i]] = 1;
            fixed_[key(outline[i], outline[(i + 1) % outline.size()])] = 1;
        }
        if (!clipEars(outline)) return false;
        for (size_t t = 0; t < tris_.size(); ++t)
            for (int k = 0; k < 3; ++k) legalize(tris_[t][k], tris_[t][(k + 1) % 3]);
        for (int p = 0; p < static_cast<int>(points.size()); ++p)
            if (!onOutline[p]) insert(p);
        return true;
    }
    const std::vector<Tri>& triangles() const { return tris_; }   // counter-clockwise

private:
    static std::pair<int, int> key(int a, int b) { return {std::min(a, b), std::max(a, b)}; }
    const Vec2& pt(int i) const { return (*P_)[i]; }
    void put(int t, const Tri& v) {
        tris_[t] = v;
        for (int k = 0; k < 3; ++k) at_[{v[k], v[(k + 1) % 3]}] = t;
    }
    int add(const Tri& v) { tris_.push_back(v); put(static_cast<int>(tris_.size()) - 1, v); return static_cast<int>(tris_.size()) - 1; }
    void forget(int t) { for (int k = 0; k < 3; ++k) at_.erase({tris_[t][k], tris_[t][(k + 1) % 3]}); }
    int apex(int t, int a, int b) const { for (int v : tris_[t]) if (v != a && v != b) return v; return -1; }

    bool clipEars(std::vector<int> ring) {
        while (ring.size() > 3) {
            const size_t n = ring.size();
            size_t best = n;
            double bestQuality = 0.0;
            for (size_t i = 0; i < n; ++i) {
                const int a = ring[(i + n - 1) % n], b = ring[i], c = ring[(i + 1) % n];
                const double o = orient(pt(a), pt(b), pt(c));
                const double lab = glm::length(pt(b) - pt(a)), lbc = glm::length(pt(c) - pt(b)), lca = glm::length(pt(a) - pt(c));
                const double longest = std::max({lab, lbc, lca});
                const double quality = o / std::max(1e-18, longest * longest);   // 0: flat
                if (quality <= std::max(1e-7, bestQuality)) continue;
                bool empty = true;
                for (size_t j = 0; j < n && empty; ++j) {
                    const int q = ring[j];
                    if (q == a || q == b || q == c) continue;
                    // Closed test: a vertex on the new edge a-c would end up inside another triangle's side.
                    const double tol = -1e-9 * longest * longest;
                    empty = !(orient(pt(a), pt(b), pt(q)) >= tol && orient(pt(b), pt(c), pt(q)) >= tol && orient(pt(c), pt(a), pt(q)) >= tol);
                }
                if (empty) { best = i; bestQuality = quality; }
            }
            if (best == n) return false;
            add({ring[(best + n - 1) % n], ring[best], ring[(best + 1) % n]});
            ring.erase(ring.begin() + static_cast<std::ptrdiff_t>(best));
        }
        if (orient(pt(ring[0]), pt(ring[1]), pt(ring[2])) <= 0.0) return false;
        add({ring[0], ring[1], ring[2]});
        return true;
    }

    // Flips edge a-b if its two triangles violate the Delaunay criterion, then checks the edges around it.
    void legalize(int a0, int b0) {
        std::vector<std::pair<int, int>> stack{{a0, b0}};
        size_t guard = 0;
        while (!stack.empty() && ++guard < 200000) {
            const auto [a, b] = stack.back();
            stack.pop_back();
            if (fixed_.count(key(a, b))) continue;
            const auto i1 = at_.find({a, b}), i2 = at_.find({b, a});
            if (i1 == at_.end() || i2 == at_.end()) continue;
            const int t1 = i1->second, t2 = i2->second, p = apex(t1, a, b), q = apex(t2, a, b);
            const double scale = std::max({double(glm::length(pt(a) - pt(b))), double(glm::length(pt(p) - pt(q))), 1e-9});
            if (inCircle(pt(a), pt(b), pt(p), pt(q)) <= 1e-9 * scale * scale * scale * scale) continue;
            // Both new triangles must be proper (the quadrilateral strictly convex).
            if (orient(pt(p), pt(a), pt(q)) <= 1e-9 * scale * scale || orient(pt(q), pt(b), pt(p)) <= 1e-9 * scale * scale) continue;
            forget(t1); forget(t2);
            put(t1, {p, a, q});
            put(t2, {q, b, p});
            stack.push_back({a, q}); stack.push_back({q, b}); stack.push_back({b, p}); stack.push_back({p, a});
        }
    }

    void insert(int p) {
        for (int t = 0; t < static_cast<int>(tris_.size()); ++t) {
            const Tri v = tris_[t];
            double o[3], scale = 0.0;
            for (int k = 0; k < 3; ++k) {
                o[k] = orient(pt(v[k]), pt(v[(k + 1) % 3]), pt(p));
                scale = std::max(scale, double(glm::length(pt(v[k]) - pt(v[(k + 1) % 3]))));
            }
            const double eps = 1e-7 * scale * scale;
            if (o[0] < -eps || o[1] < -eps || o[2] < -eps) continue;
            for (int k = 0; k < 3; ++k) {
                if (o[k] > eps) continue;
                // On the edge a-b: split both of its triangles (an outline edge is never split: interior points keep away).
                const int a = v[k], b = v[(k + 1) % 3], c = v[(k + 2) % 3];
                const auto other = at_.find({b, a});
                if (other == at_.end()) return;
                const int t2 = other->second, d = apex(t2, a, b);
                forget(t); forget(t2);
                put(t, {a, p, c}); put(t2, {b, p, d});
                add({p, b, c}); add({p, a, d});
                for (auto e : {std::pair<int, int>{b, c}, {c, a}, {a, d}, {d, b}}) legalize(e.first, e.second);
                return;
            }
            forget(t);
            put(t, {v[0], v[1], p});
            add({v[1], v[2], p});
            add({v[2], v[0], p});
            for (int k = 0; k < 3; ++k) legalize(v[k], v[(k + 1) % 3]);
            return;
        }
    }

    const std::vector<Vec2>* P_ = nullptr;
    std::vector<Tri> tris_;
    std::map<std::pair<int, int>, int> at_;       // directed edge -> its triangle
    std::map<std::pair<int, int>, char> fixed_;   // outline segments
};

} // namespace clo3d::cdt
