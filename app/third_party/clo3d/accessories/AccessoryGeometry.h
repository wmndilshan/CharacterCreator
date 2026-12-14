#pragma once
// Procedural geometry kernel for accessories (ACCESSORIES_ARCHITECTURE.md, "Geometry"). Every primitive produces a CLOSED,
// edge-manifold, outward-oriented triangle mesh (each component's signed volume is made positive at construction), so the same
// validation applies to every product:
//   sweep         - a 2D profile swept along a polyline on rotation-minimising (parallel-transport) frames; closed loops give a
//                   torus-like tube (rims, ring bands, straps), open polylines get flat end caps (temples, bridges, chain wire)
//   extrude       - a convex 2D outline extruded between two depths (lenses, dials, buckles, signet tables)
//   ellipsoid     - UV ellipsoid (nose pads, beads, gem approximations)
//   box           - axis-aligned box, transformable (end pieces, lugs)
// Lengths are metres. Nothing here knows about the avatar.
#include "../geometry/Mesh.h"
#include "../geometry/ObjImporter.h"   // analyzeTriangleMesh
#include <algorithm>
#include <cmath>
#include <glm/gtc/constants.hpp>
#include <optional>
#include <vector>

namespace clo3d {

namespace accessory_geometry {

inline constexpr float kPi = glm::pi<float>();

// Signed volume of a triangle set (divergence theorem); > 0 for outward winding of a closed surface.
inline double signedVolume(const std::vector<Vec3>& v, const std::vector<uint32_t>& idx, size_t firstTri = 0) {
    double vol = 0.0;
    for (size_t t = firstTri * 3; t + 2 < idx.size(); t += 3) {
        const glm::dvec3 a(v[idx[t]]), b(v[idx[t + 1]]), c(v[idx[t + 2]]);
        vol += glm::dot(a, glm::cross(b, c)) / 6.0;
    }
    return vol;
}

// Appends `add` to `mesh`; flips the appended triangles if they enclose a negative volume.
inline void appendOriented(GarmentMesh& mesh, GarmentMesh add) {
    if (add.vertices.empty()) return;
    if (signedVolume(add.vertices, add.indices) < 0.0)
        for (size_t t = 0; t + 2 < add.indices.size(); t += 3) std::swap(add.indices[t + 1], add.indices[t + 2]);
    const uint32_t base = static_cast<uint32_t>(mesh.vertices.size());
    mesh.vertices.insert(mesh.vertices.end(), add.vertices.begin(), add.vertices.end());
    if (add.uvs.size() != add.vertices.size()) add.uvs.assign(add.vertices.size(), Vec2(0.0f));
    mesh.uvs.resize(base);
    mesh.uvs.insert(mesh.uvs.end(), add.uvs.begin(), add.uvs.end());
    for (uint32_t i : add.indices) mesh.indices.push_back(base + i);
}

inline void transform(GarmentMesh& m, const Mat4& M) {
    for (Vec3& p : m.vertices) p = Vec3(M * Vec4(p, 1.0f));
}

// ---- 2D profiles (counter-clockwise) ----
inline std::vector<Vec2> circleProfile(float r, int segments) {
    std::vector<Vec2> p;
    for (int i = 0; i < segments; ++i) { const float a = 2.0f * kPi * i / segments; p.push_back(Vec2(r * std::cos(a), r * std::sin(a))); }
    return p;
}
inline std::vector<Vec2> ellipseProfile(float rx, float ry, int segments) {
    std::vector<Vec2> p;
    for (int i = 0; i < segments; ++i) { const float a = 2.0f * kPi * i / segments; p.push_back(Vec2(rx * std::cos(a), ry * std::sin(a))); }
    return p;
}
// Rectangle with rounded corners: width along the first axis, height along the second.
inline std::vector<Vec2> roundedRectProfile(float width, float height, float radius, int cornerSegments = 3) {
    radius = std::min({radius, 0.5f * width, 0.5f * height});
    const float hx = 0.5f * width - radius, hy = 0.5f * height - radius;
    std::vector<Vec2> p;
    const Vec2 centres[4] = {{hx, hy}, {-hx, hy}, {-hx, -hy}, {hx, -hy}};
    for (int c = 0; c < 4; ++c)
        for (int k = 0; k <= cornerSegments; ++k) {
            const float a = 0.5f * kPi * (c + static_cast<float>(k) / cornerSegments);
            const Vec2 q = centres[c] + radius * Vec2(std::cos(a), std::sin(a));
            if (p.empty() || glm::length(q - p.back()) > 1e-7f) p.push_back(q);
        }
    if (glm::length(p.front() - p.back()) < 1e-7f) p.pop_back();
    return p;
}
// Ring band "comfort fit" profile: in (radial outward, axial) coordinates around the profile centre. The inner face (negative radial)
// is a shallow arc, the outer face a fuller arc. `crown` 0 = flat outer face, 1 = half-round.
inline std::vector<Vec2> bandProfile(float thickness, float width, float crown, float comfort, int segments = 8) {
    std::vector<Vec2> p;
    const float ht = 0.5f * thickness, hw = 0.5f * width;
    // Outer face: from (+axial edge) over the crown to (-axial edge), radial in [0, ht]
    for (int i = 0; i <= segments; ++i) {
        const float s = -1.0f + 2.0f * i / segments;         // axial -1..1
        const float bulge = crown * std::sqrt(std::max(0.0f, 1.0f - s * s)) + (1.0f - crown);
        p.push_back(Vec2(ht * (0.35f + 0.65f * bulge), -hw * s));
    }
    // Inner face: back again, radial in [-ht, ...]
    for (int i = 0; i <= segments; ++i) {
        const float s = 1.0f - 2.0f * i / segments;
        const float bulge = comfort * std::sqrt(std::max(0.0f, 1.0f - s * s));
        p.push_back(Vec2(-ht * (0.35f + 0.65f * (1.0f - comfort) + 0.65f * bulge), -hw * s));
    }
    // The two arcs share their end points' axial coordinates; drop exact duplicates.
    std::vector<Vec2> out;
    for (const Vec2& q : p) if (out.empty() || glm::length(q - out.back()) > 1e-7f) out.push_back(q);
    if (glm::length(out.front() - out.back()) < 1e-7f) out.pop_back();
    // Ensure counter-clockwise.
    float area = 0.0f;
    for (size_t i = 0; i < out.size(); ++i) { const Vec2& a = out[i]; const Vec2& b = out[(i + 1) % out.size()]; area += a.x * b.y - b.x * a.y; }
    if (area < 0.0f) std::reverse(out.begin(), out.end());
    return out;
}

// Superellipse |x/a|^n + |y/b|^n = 1 (n = 2: ellipse; larger: squarer), resampled to `count` points of equal arc length, CCW,
// starting at (+a, 0).
inline std::vector<Vec2> superellipse(float a, float b, float n, int count) {
    const int dense = std::max(count * 16, 256);
    std::vector<Vec2> d;
    for (int i = 0; i < dense; ++i) {
        const float t = 2.0f * kPi * i / dense;
        const float c = std::cos(t), s = std::sin(t);
        d.push_back(Vec2(a * std::copysign(std::pow(std::abs(c), 2.0f / n), c), b * std::copysign(std::pow(std::abs(s), 2.0f / n), s)));
    }
    std::vector<float> cum(dense + 1, 0.0f);
    for (int i = 0; i < dense; ++i) cum[i + 1] = cum[i] + glm::length(d[(i + 1) % dense] - d[i]);
    std::vector<Vec2> out;
    int k = 0;
    for (int i = 0; i < count; ++i) {
        const float target = cum[dense] * i / count;
        while (k + 1 < dense && cum[k + 1] < target) ++k;
        const float seg = cum[k + 1] - cum[k];
        const float f = seg > 0.0f ? (target - cum[k]) / seg : 0.0f;
        out.push_back(d[k] + (d[(k + 1) % dense] - d[k]) * f);
    }
    return out;
}

inline float polylineLength(const std::vector<Vec3>& p, bool closed) {
    float L = 0.0f;
    for (size_t i = 0; i + 1 < p.size(); ++i) L += glm::length(p[i + 1] - p[i]);
    if (closed && p.size() > 2) L += glm::length(p.front() - p.back());
    return L;
}

// Rotation-minimising frames along a polyline. With `fixedUp` the normal is `fixedUp` made perpendicular to the tangent at every
// point (planar loops: exact, no seam twist); otherwise parallel transport from `startUp`.
struct SweepFrames { std::vector<Vec3> t, n, b; };
inline SweepFrames sweepFrames(const std::vector<Vec3>& p, bool closed, const Vec3& startUp, bool fixedUp) {
    SweepFrames f;
    const size_t n = p.size();
    f.t.resize(n); f.n.resize(n); f.b.resize(n);
    for (size_t i = 0; i < n; ++i) {
        Vec3 d;
        if (closed) d = p[(i + 1) % n] - p[(i + n - 1) % n];
        else if (i == 0) d = p[1] - p[0];
        else if (i + 1 == n) d = p[n - 1] - p[n - 2];
        else d = p[i + 1] - p[i - 1];
        f.t[i] = glm::normalize(d);
    }
    Vec3 up = startUp;
    for (size_t i = 0; i < n; ++i) {
        const Vec3 ref = fixedUp ? startUp : up;
        Vec3 nn = ref - f.t[i] * glm::dot(ref, f.t[i]);
        if (glm::length(nn) < 1e-6f) nn = glm::cross(f.t[i], std::abs(f.t[i].x) < 0.9f ? Vec3(1, 0, 0) : Vec3(0, 1, 0));
        f.n[i] = glm::normalize(nn);
        f.b[i] = glm::cross(f.t[i], f.n[i]);
        up = f.n[i];
    }
    return f;
}

// Sweeps `profile` (x along the frame normal, y along the binormal) along `path`. Optional per-point profile scale.
inline GarmentMesh sweep(const std::vector<Vec3>& path, const std::vector<Vec2>& profile, bool closed, const Vec3& up, bool fixedUp = false,
                         const std::vector<float>* scale = nullptr) {
    GarmentMesh m;
    const size_t n = path.size(), k = profile.size();
    if (n < 2 || k < 3) return m;
    const SweepFrames f = sweepFrames(path, closed, up, fixedUp);
    const float total = std::max(polylineLength(path, closed), 1e-6f);
    float run = 0.0f;
    for (size_t i = 0; i < n; ++i) {
        if (i > 0) run += glm::length(path[i] - path[i - 1]);
        const float s = scale ? (*scale)[i] : 1.0f;
        for (size_t j = 0; j < k; ++j) {
            m.vertices.push_back(path[i] + s * (f.n[i] * profile[j].x + f.b[i] * profile[j].y));
            m.uvs.push_back(Vec2(run / total, static_cast<float>(j) / k));
        }
    }
    auto at = [&](size_t i, size_t j) { return static_cast<uint32_t>((i % n) * k + (j % k)); };
    const size_t rings = closed ? n : n - 1;
    for (size_t i = 0; i < rings; ++i)
        for (size_t j = 0; j < k; ++j) {
            const uint32_t a = at(i, j), b = at(i, j + 1), c = at(i + 1, j + 1), d = at(i + 1, j);
            m.indices.insert(m.indices.end(), {a, b, c, a, c, d});
        }
    if (!closed) {
        const uint32_t c0 = static_cast<uint32_t>(m.vertices.size());
        m.vertices.push_back(path.front()); m.uvs.push_back(Vec2(0.0f, 0.5f));
        const uint32_t c1 = static_cast<uint32_t>(m.vertices.size());
        m.vertices.push_back(path.back()); m.uvs.push_back(Vec2(1.0f, 0.5f));
        for (size_t j = 0; j < k; ++j) {
            m.indices.insert(m.indices.end(), {c0, at(0, j + 1), at(0, j)});
            m.indices.insert(m.indices.end(), {c1, at(n - 1, j), at(n - 1, j + 1)});
        }
    }
    GarmentMesh out;
    appendOriented(out, std::move(m));
    return out;
}

// Convex outline (CCW, in the xy plane) extruded from z0 to z1.
inline GarmentMesh extrude(const std::vector<Vec2>& outline, float z0, float z1) {
    GarmentMesh m;
    const size_t k = outline.size();
    if (k < 3) return m;
    Vec2 c(0.0f);
    for (const Vec2& p : outline) c += p;
    c /= static_cast<float>(k);
    for (const Vec2& p : outline) { m.vertices.push_back(Vec3(p, z0)); m.uvs.push_back(p); }
    for (const Vec2& p : outline) { m.vertices.push_back(Vec3(p, z1)); m.uvs.push_back(p); }
    const uint32_t c0 = static_cast<uint32_t>(m.vertices.size()); m.vertices.push_back(Vec3(c, z0)); m.uvs.push_back(c);
    const uint32_t c1 = static_cast<uint32_t>(m.vertices.size()); m.vertices.push_back(Vec3(c, z1)); m.uvs.push_back(c);
    for (uint32_t j = 0; j < k; ++j) {
        const uint32_t j1 = static_cast<uint32_t>((j + 1) % k);
        m.indices.insert(m.indices.end(), {j, j1, static_cast<uint32_t>(k + j1), j, static_cast<uint32_t>(k + j1), static_cast<uint32_t>(k + j)});
        m.indices.insert(m.indices.end(), {c0, j1, j});
        m.indices.insert(m.indices.end(), {c1, static_cast<uint32_t>(k + j), static_cast<uint32_t>(k + j1)});
    }
    GarmentMesh out;
    appendOriented(out, std::move(m));
    return out;
}

inline GarmentMesh ellipsoid(const Vec3& radii, int slices = 12, int stacks = 8) {
    GarmentMesh m;
    m.vertices.push_back(Vec3(0.0f, radii.y, 0.0f)); m.uvs.push_back(Vec2(0.5f, 1.0f));
    for (int s = 1; s < stacks; ++s) {
        const float phi = kPi * s / stacks;
        for (int i = 0; i < slices; ++i) {
            const float th = 2.0f * kPi * i / slices;
            m.vertices.push_back(Vec3(radii.x * std::sin(phi) * std::cos(th), radii.y * std::cos(phi), radii.z * std::sin(phi) * std::sin(th)));
            m.uvs.push_back(Vec2(static_cast<float>(i) / slices, 1.0f - static_cast<float>(s) / stacks));
        }
    }
    const uint32_t bottom = static_cast<uint32_t>(m.vertices.size());
    m.vertices.push_back(Vec3(0.0f, -radii.y, 0.0f)); m.uvs.push_back(Vec2(0.5f, 0.0f));
    auto ring = [&](int s, int i) { return static_cast<uint32_t>(1 + (s - 1) * slices + (i % slices)); };
    for (int i = 0; i < slices; ++i) m.indices.insert(m.indices.end(), {0u, ring(1, i + 1), ring(1, i)});
    for (int s = 1; s + 1 < stacks; ++s)
        for (int i = 0; i < slices; ++i) m.indices.insert(m.indices.end(), {ring(s, i), ring(s, i + 1), ring(s + 1, i + 1), ring(s, i), ring(s + 1, i + 1), ring(s + 1, i)});
    for (int i = 0; i < slices; ++i) m.indices.insert(m.indices.end(), {bottom, ring(stacks - 1, i), ring(stacks - 1, i + 1)});
    GarmentMesh out;
    appendOriented(out, std::move(m));
    return out;
}

inline GarmentMesh box(const Vec3& halfExtent) {
    GarmentMesh m;
    for (int i = 0; i < 8; ++i) m.vertices.push_back(Vec3((i & 1) ? halfExtent.x : -halfExtent.x, (i & 2) ? halfExtent.y : -halfExtent.y, (i & 4) ? halfExtent.z : -halfExtent.z));
    m.uvs.assign(8, Vec2(0.0f));
    const uint32_t f[6][4] = {{0, 2, 3, 1}, {4, 5, 7, 6}, {0, 1, 5, 4}, {2, 6, 7, 3}, {0, 4, 6, 2}, {1, 3, 7, 5}};
    for (auto& q : f) m.indices.insert(m.indices.end(), {q[0], q[1], q[2], q[0], q[2], q[3]});
    GarmentMesh out;
    appendOriented(out, std::move(m));
    return out;
}

// ---- validation ----
struct MeshValidation {
    bool finite = true;
    size_t triangles = 0, degenerate = 0, boundaryEdges = 0, nonManifoldEdges = 0, inconsistentEdges = 0, components = 0;
    double volume = 0.0;
    float minEdge = 1e9f, maxEdge = 0.0f;
    bool ok() const { return finite && triangles > 0 && degenerate == 0 && boundaryEdges == 0 && nonManifoldEdges == 0 && inconsistentEdges == 0 && volume > 0.0; }
};

inline MeshValidation validate(const GarmentMesh& m) {
    MeshValidation v;
    for (const Vec3& p : m.vertices) if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) v.finite = false;
    if (!v.finite || m.indices.empty()) { v.finite = v.finite && !m.indices.empty(); return v; }
    const MeshTopologyReport r = analyzeTriangleMesh(m.vertices, m.indices);
    v.triangles = r.triangles; v.degenerate = r.degenerateTriangles; v.boundaryEdges = r.boundaryEdges;
    v.nonManifoldEdges = r.nonManifoldEdges; v.inconsistentEdges = r.inconsistentEdges; v.components = r.components;
    v.volume = signedVolume(m.vertices, m.indices);
    for (size_t t = 0; t + 2 < m.indices.size(); t += 3)
        for (int k = 0; k < 3; ++k) {
            const float e = glm::length(m.vertices[m.indices[t + k]] - m.vertices[m.indices[t + (k + 1) % 3]]);
            v.minEdge = std::min(v.minEdge, e); v.maxEdge = std::max(v.maxEdge, e);
        }
    return v;
}

} // namespace accessory_geometry

} // namespace clo3d
