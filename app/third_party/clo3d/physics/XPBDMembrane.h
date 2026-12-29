#pragma once
// Stretch and shear of cloth measured per triangle (docs/engineering/TRIANGLE_MEMBRANE.md).
//
// The springs along mesh edges (XPBDDistanceConstraintData) have no shear of their own: the length of a diagonal edge answers to
// stretch along both threads as well as to shear, so the shear stiffness of a fabric is not a separate property there and the
// result depends on how the mesh lies in the cloth. Here every triangle measures its deformation along the two thread directions:
//     w = F warp, f = F weft          (F: the deformation gradient, constant in the triangle)
//     C_warp = |w| - 1,  C_weft = |f| - 1,  C_shear = w . f
// with the energy  area / 2 (K_warp C_warp^2 + K_weft C_weft^2 + G C_shear^2),  each solved as one XPBD constraint with the
// compliance 1 / (K area).
//
// Measuring warp, weft and shear in the triangle's thread frame follows Baraff & Witkin (1998) and the orthotropic membrane of
// FashionCraft (MIT licence, src/energy.rs); this is an independent implementation. FashionCraft takes Green's strain (w.w - 1)/2;
// here it is the engineering strain |w| - 1, so that the stiffnesses in N/m keep the meaning they have for the springs, the
// fabric presets and the laboratory records.
#include "../geometry/Mesh.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace clo3d {

struct XPBDMembraneData {
    std::array<uint32_t, 3> v{};
    std::array<float, 3> warp{}, weft{};   // w = sum warp[k] x_k, f = sum weft[k] x_k
    float area = 0.0f;                     // m^2, of the flat triangle
    float warpK = 0.0f, weftK = 0.0f, shearK = 0.0f;   // N/m; 0: the direction is not resisted
    std::array<float, 3> lambda{};
};

namespace membrane {

// flat: the triangle in the pattern; grain: the warp direction there. False for a triangle without area.
inline bool make(const std::array<uint32_t, 3>& v, const std::array<Vec2, 3>& flat, const Vec2& grain, float warpK, float weftK, float shearK, XPBDMembraneData& m) {
    const Vec2 a = flat[1] - flat[0], b = flat[2] - flat[0];
    const float det = a.x * b.y - a.y * b.x;
    if (!(std::fabs(det) > 1e-12f) || !(glm::length(grain) > 1e-6f)) return false;
    const Vec2 u = glm::normalize(grain), t(-u.y, u.x);
    // F d = p (x1 - x0) + q (x2 - x0), with (p, q) the coordinates of d in the basis (a, b).
    auto weights = [&](const Vec2& d) { const float p = (d.x * b.y - d.y * b.x) / det, q = (a.x * d.y - a.y * d.x) / det; return std::array<float, 3>{-p - q, p, q}; };
    m = {};
    m.v = v;
    m.warp = weights(u);
    m.weft = weights(t);
    m.area = 0.5f * std::fabs(det);
    m.warpK = warpK; m.weftK = weftK; m.shearK = shearK;
    return true;
}

struct Strain { float warp = 0.0f, weft = 0.0f, shear = 0.0f; };
struct Frame { Vec3 w{0.0f}, f{0.0f}; float lw = 0.0f, lf = 0.0f; };
inline Frame frame(const XPBDMembraneData& m, const std::vector<Vec3>& x) {
    Frame r;
    for (int k = 0; k < 3; ++k) { r.w += m.warp[k] * x[m.v[k]]; r.f += m.weft[k] * x[m.v[k]]; }
    r.lw = glm::length(r.w); r.lf = glm::length(r.f);
    return r;
}
inline Strain strain(const XPBDMembraneData& m, const std::vector<Vec3>& x) { const Frame r = frame(m, x); return {r.lw - 1.0f, r.lf - 1.0f, glm::dot(r.w, r.f)}; }
inline float energy(const XPBDMembraneData& m, const std::vector<Vec3>& x) {
    const Strain s = strain(m, x);
    return 0.5f * m.area * (m.warpK * s.warp * s.warp + m.weftK * s.weft * s.weft + m.shearK * s.shear * s.shear);
}
// Adds the elastic force of the triangle to each of its particles, N. onlyTension: slack directions do not push.
inline void addForce(const XPBDMembraneData& m, const std::vector<Vec3>& x, std::vector<Vec3>& force, bool onlyTension) {
    const Frame r = frame(m, x);
    const float cw = r.lw - 1.0f, cf = r.lf - 1.0f, cs = glm::dot(r.w, r.f);
    const Vec3 sw = r.lw > 1e-6f && !(onlyTension && cw < 0.0f) ? r.w * (m.warpK * cw / r.lw) : Vec3(0.0f);
    const Vec3 sf = r.lf > 1e-6f && !(onlyTension && cf < 0.0f) ? r.f * (m.weftK * cf / r.lf) : Vec3(0.0f);
    for (int k = 0; k < 3; ++k)
        force[m.v[k]] -= m.area * (m.warp[k] * (sw + m.shearK * cs * r.f) + m.weft[k] * (sf + m.shearK * cs * r.w));
}

// One Gauss-Seidel visit: warp, weft, shear, each against the positions the one before left.
inline void solve(XPBDMembraneData& m, std::vector<Vec3>& x, const std::vector<float>& invMass, float h) {
    const std::array<float, 3> w{invMass[m.v[0]], invMass[m.v[1]], invMass[m.v[2]]};
    if (w[0] + w[1] + w[2] <= 0.0f) return;
    auto visit = [&](int which, float K, float C, const std::array<Vec3, 3>& g) {
        float sum = 0.0f;
        for (int k = 0; k < 3; ++k) sum += w[k] * glm::dot(g[k], g[k]);
        const float alpha = 1.0f / (K * m.area * h * h);
        if (!(sum + alpha > 0.0f)) return;
        const float d = (-C - alpha * m.lambda[which]) / (sum + alpha);
        m.lambda[which] += d;
        for (int k = 0; k < 3; ++k) x[m.v[k]] += g[k] * (w[k] * d);
    };
    for (int which = 0; which < 2; ++which) {
        const float K = which == 0 ? m.warpK : m.weftK;
        if (K <= 0.0f) continue;
        const auto& c = which == 0 ? m.warp : m.weft;
        const Vec3 d = c[0] * x[m.v[0]] + c[1] * x[m.v[1]] + c[2] * x[m.v[2]];
        const float l = glm::length(d);
        if (l < 1e-6f) continue;
        const Vec3 n = d / l;
        visit(which, K, l - 1.0f, {c[0] * n, c[1] * n, c[2] * n});
    }
    if (m.shearK > 0.0f) {
        const Frame r = frame(m, x);
        visit(2, m.shearK, glm::dot(r.w, r.f), {m.warp[0] * r.f + m.weft[0] * r.w, m.warp[1] * r.f + m.weft[1] * r.w, m.warp[2] * r.f + m.weft[2] * r.w});
    }
}

}   // namespace membrane
}   // namespace clo3d
