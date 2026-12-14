#pragma once
// Exact plane sections of the avatar surface, for accessory sizing (ACCESSORIES_ARCHITECTURE.md, "Body measurement").
//
// A plane cuts every triangle whose vertices straddle it; each cut triangle contributes one segment between two mesh-edge
// intersection points. Segments that share a mesh edge are joined, so each connected component is one closed loop of the
// surface (a finger, the wrist, the neck). Loops are reported with:
//   pathLength    - length of the cut polyline: the surface's true perimeter in that plane (follows concavities)
//   hullPerimeter - perimeter of the loop's 2D convex hull: what a tape measure or a rigid band would span
//   centroid      - mean of the loop's points (world)
// This is measurement only: nothing here changes the avatar or any other subsystem.
#include "../avatar/BodyLandmarks.h"
#include <algorithm>
#include <cmath>
#include <map>
#include <numeric>
#include <utility>
#include <vector>

namespace clo3d {

struct SectionLoop {
    std::vector<Vec3> points;          // world positions, unordered
    std::vector<Vec2> planar;          // the same points in the plane's (u, v) basis, relative to the plane origin
    float pathLength = 0.0f;
    float hullPerimeter = 0.0f;
    Vec3 centroid{0.0f};
    bool closed = false;               // every mesh edge on the loop is shared by exactly two cut triangles
    float minRadius = 0.0f, maxRadius = 0.0f;   // distances of the points from the centroid, in the plane
};

struct PlaneSection {
    Vec3 origin{0.0f}, normal{0.0f, 1.0f, 0.0f}, u{1.0f, 0.0f, 0.0f}, v{0.0f, 0.0f, 1.0f};
    std::vector<SectionLoop> loops;
};

// Orthonormal (u, v) basis of a plane with normal n.
inline void planeBasis(const Vec3& n, Vec3& u, Vec3& v) {
    const Vec3 ref = std::abs(n.y) < 0.9f ? Vec3(0.0f, 1.0f, 0.0f) : Vec3(1.0f, 0.0f, 0.0f);
    u = glm::normalize(glm::cross(ref, n));
    v = glm::cross(n, u);
}

// Sections `vertices`/`indices` by the plane (origin, normal). Only triangles with every vertex inside `radius` of the origin
// are cut (keeps a finger section from also cutting the torso), and only triangles allowed by `triangleMask` (empty: all).
inline PlaneSection sectionSurface(const std::vector<Vec3>& vertices, const std::vector<uint32_t>& indices, const Vec3& origin, Vec3 normal,
                                   float radius, const std::vector<char>& triangleMask = {}) {
    PlaneSection s;
    normal = glm::normalize(normal);
    s.origin = origin; s.normal = normal;
    planeBasis(normal, s.u, s.v);
    using Edge = std::pair<uint32_t, uint32_t>;
    std::map<Edge, int> edgeId;
    std::vector<Vec3> edgePoint;
    std::vector<int> edgeUses;
    std::vector<std::pair<int, int>> segments;
    const float r2 = radius * radius;
    auto side = [&](uint32_t i) { return glm::dot(vertices[i] - origin, normal); };
    auto idOf = [&](uint32_t a, uint32_t b) {
        const Edge e = a < b ? Edge(a, b) : Edge(b, a);
        auto it = edgeId.find(e);
        if (it != edgeId.end()) { edgeUses[it->second]++; return it->second; }
        const float da = side(e.first), db = side(e.second);
        const float t = da / (da - db);
        edgePoint.push_back(vertices[e.first] + (vertices[e.second] - vertices[e.first]) * t);
        edgeUses.push_back(1);
        const int id = static_cast<int>(edgePoint.size()) - 1;
        edgeId[e] = id;
        return id;
    };
    for (size_t t = 0; t + 2 < indices.size(); t += 3) {
        if (!triangleMask.empty() && !triangleMask[t / 3]) continue;
        const uint32_t id[3] = {indices[t], indices[t + 1], indices[t + 2]};
        bool withinRadius = true;
        for (uint32_t i : id) { const Vec3 d = vertices[i] - origin; withinRadius = withinRadius && glm::dot(d, d) <= r2; }
        if (!withinRadius) continue;
        // A vertex exactly on the plane counts as positive, so each crossing edge is unambiguous.
        bool pos[3];
        for (int k = 0; k < 3; ++k) pos[k] = side(id[k]) >= 0.0f;
        if (pos[0] == pos[1] && pos[1] == pos[2]) continue;
        int hit[2], n = 0;
        for (int k = 0; k < 3 && n < 2; ++k) {
            const uint32_t a = id[k], b = id[(k + 1) % 3];
            if (pos[k] != pos[(k + 1) % 3]) hit[n++] = idOf(a, b);
        }
        if (n == 2) segments.push_back({hit[0], hit[1]});
    }
    // Union-find over edge points.
    std::vector<int> parent(edgePoint.size());
    std::iota(parent.begin(), parent.end(), 0);
    auto find = [&](int x) { while (parent[x] != x) { parent[x] = parent[parent[x]]; x = parent[x]; } return x; };
    for (auto [a, b] : segments) parent[find(a)] = find(b);
    std::map<int, size_t> loopOf;
    for (size_t i = 0; i < edgePoint.size(); ++i) {
        const int r = find(static_cast<int>(i));
        if (!loopOf.count(r)) { loopOf[r] = s.loops.size(); s.loops.emplace_back(); s.loops.back().closed = true; }
        SectionLoop& L = s.loops[loopOf[r]];
        L.points.push_back(edgePoint[i]);
        const Vec3 d = edgePoint[i] - origin;
        L.planar.push_back(Vec2(glm::dot(d, s.u), glm::dot(d, s.v)));
        if (edgeUses[i] != 2) L.closed = false;
    }
    for (auto [a, b] : segments) s.loops[loopOf[find(a)]].pathLength += glm::length(edgePoint[a] - edgePoint[b]);
    for (SectionLoop& L : s.loops) {
        for (const Vec3& p : L.points) L.centroid += p;
        L.centroid /= static_cast<float>(L.points.size());
        L.hullPerimeter = convexHullPerimeter(L.planar);
        const Vec3 dc = L.centroid - origin;
        const Vec2 c(glm::dot(dc, s.u), glm::dot(dc, s.v));
        L.minRadius = 1e9f; L.maxRadius = 0.0f;
        for (const Vec2& p : L.planar) { const float r = glm::length(p - c); L.minRadius = std::min(L.minRadius, r); L.maxRadius = std::max(L.maxRadius, r); }
    }
    return s;
}

// Ordered convex hull (counter-clockwise, Andrew's monotone chain).
inline std::vector<Vec2> convexHull(std::vector<Vec2> pts) {
    if (pts.size() < 3) return pts;
    std::sort(pts.begin(), pts.end(), [](const Vec2& a, const Vec2& b) { return a.x < b.x || (a.x == b.x && a.y < b.y); });
    auto cross = [](const Vec2& o, const Vec2& a, const Vec2& b) { return (a.x - o.x) * (b.y - o.y) - (a.y - o.y) * (b.x - o.x); };
    std::vector<Vec2> h(2 * pts.size());
    size_t k = 0;
    for (size_t i = 0; i < pts.size(); ++i) { while (k >= 2 && cross(h[k - 2], h[k - 1], pts[i]) <= 0.0f) --k; h[k++] = pts[i]; }
    for (size_t i = pts.size() - 1, t = k + 1; i-- > 0;) { while (k >= t && cross(h[k - 2], h[k - 1], pts[i]) <= 0.0f) --k; h[k++] = pts[i]; }
    h.resize(k - 1);
    return h;
}

// Closed polygon offset outward by `d` along averaged edge normals (CCW input), resampled to `count` points of equal spacing.
inline std::vector<Vec2> offsetResample(const std::vector<Vec2>& poly, float d, int count) {
    const size_t n = poly.size();
    std::vector<Vec2> off(n);
    for (size_t i = 0; i < n; ++i) {
        const Vec2 a = poly[(i + n - 1) % n], b = poly[i], c = poly[(i + 1) % n];
        auto outward = [](Vec2 e) { e = glm::normalize(e); return Vec2(e.y, -e.x); };   // CCW: right-hand normal points out
        const Vec2 nrm = glm::normalize(outward(b - a) + outward(c - b));
        off[i] = b + nrm * d;
    }
    std::vector<float> cum(n + 1, 0.0f);
    for (size_t i = 0; i < n; ++i) cum[i + 1] = cum[i] + glm::length(off[(i + 1) % n] - off[i]);
    std::vector<Vec2> out;
    size_t k = 0;
    for (int i = 0; i < count; ++i) {
        const float target = cum[n] * i / count;
        while (k + 1 < n && cum[k + 1] < target) ++k;
        const float seg = cum[k + 1] - cum[k];
        out.push_back(off[k] + (off[(k + 1) % n] - off[k]) * (seg > 0.0f ? (target - cum[k]) / seg : 0.0f));
    }
    return out;
}

// Smallest circle containing every point (incremental Welzl, deterministic order; points are few). Used where a rigid round band
// must contain a body section: centring on the section's centroid overstates the radius for a flattened or asymmetric section.
struct Circle2 { Vec2 c{0.0f}; float r = 0.0f; };
inline Circle2 minEnclosingCircle(const std::vector<Vec2>& p) {
    auto from2 = [](Vec2 a, Vec2 b) { return Circle2{0.5f * (a + b), 0.5f * glm::length(a - b)}; };
    auto from3 = [&](Vec2 a, Vec2 b, Vec2 c) {
        const float d = 2.0f * (a.x * (b.y - c.y) + b.x * (c.y - a.y) + c.x * (a.y - b.y));
        if (std::abs(d) < 1e-14f) { Circle2 m = from2(a, b); for (Circle2 o : {from2(a, c), from2(b, c)}) if (o.r > m.r) m = o; return m; }
        const float a2 = glm::dot(a, a), b2 = glm::dot(b, b), c2 = glm::dot(c, c);
        const Vec2 o((a2 * (b.y - c.y) + b2 * (c.y - a.y) + c2 * (a.y - b.y)) / d, (a2 * (c.x - b.x) + b2 * (a.x - c.x) + c2 * (b.x - a.x)) / d);
        return Circle2{o, glm::length(a - o)};
    };
    auto inside = [](const Circle2& c, Vec2 q) { return glm::length(q - c.c) <= c.r * (1.0f + 1e-5f) + 1e-9f; };
    Circle2 c;
    if (p.empty()) return c;
    c = Circle2{p[0], 0.0f};
    for (size_t i = 1; i < p.size(); ++i) {
        if (inside(c, p[i])) continue;
        c = Circle2{p[i], 0.0f};
        for (size_t j = 0; j < i; ++j) {
            if (inside(c, p[j])) continue;
            c = from2(p[i], p[j]);
            for (size_t k = 0; k < j; ++k) if (!inside(c, p[k])) c = from3(p[i], p[j], p[k]);
        }
    }
    return c;
}

// The loop whose centroid is closest to `p` (nullptr if none).
inline const SectionLoop* nearestLoop(const PlaneSection& s, const Vec3& p) {
    const SectionLoop* best = nullptr;
    float bd = 1e9f;
    for (const SectionLoop& L : s.loops) { const float d = glm::length(L.centroid - p); if (d < bd) { bd = d; best = &L; } }
    return best;
}

// Nearest ray hit (both faces) against the masked triangles (Moller-Trumbore). Brute force: fitting-time only, never per frame.
struct RayHit { bool hit = false; float t = 0.0f; Vec3 point{0.0f}; uint32_t triangle = 0; };
inline RayHit rayCast(const std::vector<Vec3>& V, const std::vector<uint32_t>& I, const std::vector<char>& mask, const Vec3& o, Vec3 d) {
    RayHit best;
    d = glm::normalize(d);
    best.t = 1e9f;
    for (size_t t = 0; t + 2 < I.size(); t += 3) {
        if (!mask.empty() && !mask[t / 3]) continue;
        const Vec3 a = V[I[t]], b = V[I[t + 1]], c = V[I[t + 2]];
        const Vec3 e1 = b - a, e2 = c - a, p = glm::cross(d, e2);
        const float det = glm::dot(e1, p);
        if (std::abs(det) < 1e-12f) continue;
        const float inv = 1.0f / det;
        const Vec3 s = o - a;
        const float u = glm::dot(s, p) * inv;
        if (u < 0.0f || u > 1.0f) continue;
        const Vec3 q = glm::cross(s, e1);
        const float v = glm::dot(d, q) * inv;
        if (v < 0.0f || u + v > 1.0f) continue;
        const float h = glm::dot(e2, q) * inv;
        if (h > 0.0f && h < best.t) { best.hit = true; best.t = h; best.point = o + d * h; best.triangle = static_cast<uint32_t>(t / 3); }
    }
    return best;
}

// Per-triangle mask: true where every vertex's dominant segment joint is in `joints`.
inline std::vector<char> segmentTriangleMask(const GarmentMesh& mesh, const CharacterRig& rig, std::initializer_list<int> joints) {
    std::vector<char> m(mesh.indices.size() / 3, 0);
    for (size_t t = 0; t < m.size(); ++t) {
        bool in = true;
        for (int k = 0; k < 3 && in; ++k) {
            const int s = rig.vertexSegment[mesh.indices[3 * t + k]];
            in = std::find(joints.begin(), joints.end(), s) != joints.end();
        }
        m[t] = in ? 1 : 0;
    }
    return m;
}

} // namespace clo3d
