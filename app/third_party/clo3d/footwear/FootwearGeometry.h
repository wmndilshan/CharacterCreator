#pragma once
// Reusable construction primitives for rigid and hybrid footwear (RIGID_FOOTWEAR_CONSTRUCTION.md), all in foot-local
// coordinates (FootMeasurement.h). No primitive depends on a product: FootwearFactory composes them.
//   SoleOutline      plan outline sized from the measured stations (clearances, margins, rounded ends).
//   buildSole        closed solid: outsole (real tread geometry), side wall, footbed following the foot's underside.
//   hugPath          a path pulled onto / pushed off the actual foot surface at a clearance.
//   addStrap         rectangular section swept along a path, capped.
//   addTube, addBox  small closed solids (toe post, laces, buckle frames).
//   SurfaceGrid      a grid surface pushed clear of the foot, used for vamps and shoe uppers.
#include "FootMeasurement.h"
#include "FootwearDefinition.h"
#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <vector>

namespace clo3d {

namespace footwear_geom {

inline constexpr float kPi = 3.14159265358979f;
inline float smooth01(float a, float b, float x) {
    if (b <= a) return x >= b ? 1.0f : 0.0f;
    const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

// Appends vertices / triangles in foot-local space. UVs are in metres (the cloth shader's weave scale expects that).
struct LocalMesh {
    std::vector<Vec3> v;
    std::vector<Vec2> uv;
    std::vector<uint32_t> i;
    uint32_t add(const Vec3& p, const Vec2& t = Vec2(0.0f)) { v.push_back(p); uv.push_back(t); return static_cast<uint32_t>(v.size() - 1); }
    void tri(uint32_t a, uint32_t b, uint32_t c) { i.insert(i.end(), {a, b, c}); }
    void quad(uint32_t a, uint32_t b, uint32_t c, uint32_t d) { tri(a, b, c); tri(a, c, d); }
    bool empty() const { return i.empty(); }
    void append(const LocalMesh& o) {
        const uint32_t base = static_cast<uint32_t>(v.size());
        v.insert(v.end(), o.v.begin(), o.v.end());
        uv.insert(uv.end(), o.uv.begin(), o.uv.end());
        for (uint32_t k : o.i) i.push_back(base + k);
    }
};

// Region-indexed mesh set for one foot.
struct RegionMeshes {
    std::array<LocalMesh, kFootwearRegionCount> region;
    LocalMesh& operator[](FootwearRegion r) { return region[static_cast<size_t>(r)]; }
    const LocalMesh& operator[](FootwearRegion r) const { return region[static_cast<size_t>(r)]; }
};

// Plan outline of the sole: rows from the heel end to the toe end, each with its transverse extent.
struct SoleOutline {
    std::vector<float> z, minX, maxX;
    float zStart = 0.0f, zEnd = 0.0f;
    int rows() const { return static_cast<int>(z.size()); }
    float widthAt(int r) const { return maxX[r] - minX[r]; }
    // Interpolated extents at any z; zero width outside.
    void extent(float q, float& lo, float& hi) const {
        if (q <= z.front()) { lo = minX.front(); hi = maxX.front(); return; }
        if (q >= z.back()) { lo = minX.back(); hi = maxX.back(); return; }
        size_t k = static_cast<size_t>(std::lower_bound(z.begin(), z.end(), q) - z.begin());
        k = std::clamp<size_t>(k, 1, z.size() - 1);
        const float t = (q - z[k - 1]) / std::max(1e-6f, z[k] - z[k - 1]);
        lo = minX[k - 1] + (minX[k] - minX[k - 1]) * t;
        hi = maxX[k - 1] + (maxX[k] - maxX[k - 1]) * t;
    }

    static SoleOutline fromFoot(const FootMeasurements& m, const FootwearFit& fit, int rowCount = 56, float extraMargin = 0.0f) {
        SoleOutline o;
        // Length: the foot plus clearances; a Paris point (2/3 cm) and lengthAdjust extend the toe end only.
        o.zStart = -fit.heelClearance - extraMargin;
        o.zEnd = m.length + fit.toeClearance + static_cast<float>(fit.sizeDelta) * (2.0f / 300.0f) + fit.lengthAdjust + extraMargin;
        const float margin = fit.soleEdgeMargin + 0.5f * fit.widthAdjust + extraMargin;
        const float L = o.zEnd - o.zStart;
        const float rearRadius = 0.035f, frontRadius = 0.040f;
        // The foot's own tip tapers more than a toe box or a sole does: ahead of 78 % of the length the outline keeps most of the
        // width it has there, and the rounded end closes it.
        float blunt0 = 1e9f, blunt1 = -1e9f;
        { const FootStation t = m.stationAt(0.78f * m.length); blunt0 = t.minX; blunt1 = t.maxX; }
        // Measured extents with a +-1.5 cm envelope: the sole must cover the foot at every station it passes, and the
        // low-resolution sections would otherwise make its edge wavy.
        auto envelope = [&](float z, float& lo, float& hi) {
            lo = 1e9f; hi = -1e9f;
            for (float d = -0.015f; d <= 0.0151f; d += 0.005f) {
                const FootStation s = m.stationAt(std::clamp(z + d, 0.0f, m.length));
                lo = std::min(lo, s.minX); hi = std::max(hi, s.maxX);
            }
            if (z > 0.78f * m.length) {
                const float c = 0.5f * (blunt0 + blunt1), hw = 0.5f * (blunt1 - blunt0) * 0.92f;
                lo = std::min(lo, c - hw); hi = std::max(hi, c + hw);
            }
        };
        for (int r = 0; r < rowCount; ++r) {
            const float u = static_cast<float>(r) / static_cast<float>(rowCount - 1);
            const float z = o.zStart + L * (0.5f - 0.5f * std::cos(kPi * u));   // denser at both rounded ends
            float lo, hi;
            envelope(z, lo, hi);
            lo -= margin; hi += margin;
            const float d0 = z - o.zStart, d1 = o.zEnd - z;
            float f = 1.0f;
            if (d0 < rearRadius) { const float q = 1.0f - d0 / rearRadius; f = std::min(f, std::sqrt(std::max(0.0f, 1.0f - q * q))); }
            if (d1 < frontRadius) { const float q = 1.0f - d1 / frontRadius; f = std::min(f, std::pow(std::max(0.0f, 1.0f - std::pow(q, 2.6f)), 1.0f / 2.6f)); }
            f = std::max(f, 0.012f);
            const float c = 0.5f * (lo + hi), hw = 0.5f * (hi - lo) * f;
            o.z.push_back(z); o.minX.push_back(c - hw); o.maxX.push_back(c + hw);
        }
        // Smooth the centre line and half width (1-2-1), keeping the rounded ends.
        for (int pass = 0; pass < 3; ++pass) {
            std::vector<float> a = o.minX, b = o.maxX;
            for (int r = 2; r + 2 < rowCount; ++r) {
                o.minX[r] = 0.25f * a[r - 1] + 0.5f * a[r] + 0.25f * a[r + 1];
                o.maxX[r] = 0.25f * b[r - 1] + 0.5f * b[r] + 0.25f * b[r + 1];
            }
        }
        return o;
    }
};

// Footbed height: follows the foot's underside (running minimum over +-2 cm) less the clearance.
inline float footbedHeight(const FootMeasurements& m, const FootwearFit& fit, float z) {
    float y = 1e9f;
    const float step = std::max(fit.footbedWindow * 0.25f, 0.001f);
    for (float d = -fit.footbedWindow; d <= fit.footbedWindow + 1e-4f; d += step) y = std::min(y, m.stationAt(std::clamp(z + d, 0.0f, m.length)).bottomY);
    return y - fit.footbedClearance;
}

struct SoleSpec {
    float groundY = 0.0f;        // foot-local height of the ground plane
    float midsoleFraction = 0.55f;   // part of the wall height that is midsole
    bool tread = true;
    float treadDepth = 0.0015f;
    float archRecess = 0.0f;     // bottom raised between heel block and forefoot (shoes)
    // The bare heel is rounded and pivots on a contact point forward of its end, so a square back edge digs into the ground at heel strike
    // (FOOTWEAR_MOTION_RELIABILITY.md). The bottom rises toward both ends instead, as a real sole's does; the foot and the footbed do not move.
    float heelBevelDeg = 10.0f;  // bottom slope behind the heel's contact point
    float toeSpring = 0.006f;    // bottom rise at the toe end
    float minEndThickness = 0.003f;
    // A sole that does not lie flat (a heeled product): foot-local height of the bottom along the foot. Replaces the ground plane, bevel and spring.
    std::function<float(float z)> bottomProfile;
};

// Closed solid. Top grid = Footbed, bottom grid + lower wall = Outsole, upper wall = Midsole. The wall rings share
// positions with the grids, so the welded surface is watertight (tested).
inline void buildSole(const SoleOutline& o, const FootMeasurements& m, const FootwearFit& fit, const SoleSpec& spec, RegionMeshes& out) {
    const int R = o.rows(), C = 12;
    auto topY = [&](float z) { return footbedHeight(m, fit, z); };
    auto xAt = [&](int r, int c) { return o.minX[r] + (o.maxX[r] - o.minX[r]) * static_cast<float>(c) / static_cast<float>(C); };
    // Rise of the bottom along the foot. The contact points come from the foot: the heel's at 12 % of its length, the forefoot's ahead of the ball.
    const float heelContactZ = 0.12f * m.length, springStartZ = m.ballLocal.z + 0.03f;
    auto bottomRise = [&](float z) {
        if (spec.bottomProfile) return spec.bottomProfile(z) - spec.groundY;
        float rise = 0.0f;
        if (z < heelContactZ) {
            const float d = heelContactZ - z;
            rise = std::tan(glm::radians(spec.heelBevelDeg)) * d * smooth01(0.0f, 0.012f, d);
        } else if (z > springStartZ) {
            const float u = std::clamp((z - springStartZ) / std::max(1e-4f, o.zEnd - springStartZ), 0.0f, 1.0f);
            rise = spec.toeSpring * u * u;
        }
        return std::min(rise, std::max(0.0f, topY(z) - spec.groundY - spec.minEndThickness));
    };
    auto bottomY = [&](int r, int c) {
        const float z = o.z[r];
        float y = spec.groundY + bottomRise(z);
        if (c == 0 || c == C || r == 0 || r == R - 1) return y;   // the rim carries no tread
        const float L = o.zEnd - o.zStart;
        const float zz = (z - o.zStart) / L;
        if (spec.archRecess > 0.0f) y += spec.archRecess * smooth01(0.27f, 0.32f, zz) * (1.0f - smooth01(0.50f, 0.55f, zz));
        if (spec.tread) {
            const int chevron = (r + std::abs(c - C / 2)) % 4;
            if (chevron < 2) y += spec.treadDepth;
        }
        return y;
    };
    // Footbed.
    {
        LocalMesh& g = out[FootwearRegion::Footbed];
        const uint32_t base = static_cast<uint32_t>(g.v.size());
        for (int r = 0; r < R; ++r) for (int c = 0; c <= C; ++c) g.add(Vec3(xAt(r, c), topY(o.z[r]), o.z[r]), Vec2(xAt(r, c), o.z[r]));
        auto id = [&](int r, int c) { return base + static_cast<uint32_t>(r * (C + 1) + c); };
        for (int r = 0; r + 1 < R; ++r) for (int c = 0; c < C; ++c) { g.tri(id(r, c), id(r + 1, c), id(r, c + 1)); g.tri(id(r, c + 1), id(r + 1, c), id(r + 1, c + 1)); }
    }
    // Outsole bottom.
    {
        LocalMesh& g = out[FootwearRegion::Outsole];
        const uint32_t base = static_cast<uint32_t>(g.v.size());
        for (int r = 0; r < R; ++r) for (int c = 0; c <= C; ++c) g.add(Vec3(xAt(r, c), bottomY(r, c), o.z[r]), Vec2(xAt(r, c), o.z[r]));
        auto id = [&](int r, int c) { return base + static_cast<uint32_t>(r * (C + 1) + c); };
        for (int r = 0; r + 1 < R; ++r) for (int c = 0; c < C; ++c) { g.tri(id(r, c), id(r, c + 1), id(r + 1, c)); g.tri(id(r, c + 1), id(r + 1, c + 1), id(r + 1, c)); }
    }
    // Side wall: closed perimeter loop, seen from above: rear (+x), +x side (+z), front (-x), -x side (-z).
    std::vector<std::pair<int, int>> loop;
    for (int c = 0; c <= C; ++c) loop.push_back({0, c});
    for (int r = 1; r < R; ++r) loop.push_back({r, C});
    for (int c = C - 1; c >= 0; --c) loop.push_back({R - 1, c});
    for (int r = R - 2; r >= 1; --r) loop.push_back({r, 0});
    float s = 0.0f;
    std::vector<float> arc(loop.size() + 1, 0.0f);
    for (size_t k = 0; k < loop.size(); ++k) {
        const auto [r0, c0] = loop[k]; const auto [r1, c1] = loop[(k + 1) % loop.size()];
        s += glm::length(Vec2(xAt(r1, c1) - xAt(r0, c0), o.z[r1] - o.z[r0]));
        arc[k + 1] = s;
    }
    auto wall = [&](LocalMesh& g, auto lowerY, auto upperY) {
        const uint32_t base = static_cast<uint32_t>(g.v.size());
        for (size_t k = 0; k <= loop.size(); ++k) {
            const auto [r, c] = loop[k % loop.size()];
            const float x = xAt(r, c), z = o.z[r];
            const float y0 = lowerY(r, c), y1 = upperY(r, c);
            g.add(Vec3(x, y0, z), Vec2(arc[k], 0.0f));
            g.add(Vec3(x, y1, z), Vec2(arc[k], y1 - y0));
        }
        for (size_t k = 0; k < loop.size(); ++k) {
            const uint32_t b0 = base + static_cast<uint32_t>(2 * k), t0 = b0 + 1, b1 = b0 + 2, t1 = b0 + 3;
            g.tri(b0, t0, b1); g.tri(b1, t0, t1);
        }
    };
    auto rimY = [&](int r, int c) { (void)c; return spec.groundY + bottomRise(o.z[r]); };
    auto midY = [&](int r, int c) { const float a = rimY(r, c), b = topY(o.z[r]); return a + (b - a) * (1.0f - spec.midsoleFraction); };
    wall(out[FootwearRegion::Outsole], rimY, midY);
    wall(out[FootwearRegion::Midsole], midY, [&](int r, int c) { (void)c; return topY(o.z[r]); });
}

// A heel column lofted from under the seat to the ground. Round, rectangular or between (a superellipse section). The section narrows along a
// curve and its centre runs rearward as it descends, as a real stiletto's does. Closed at both ends. The lowest tipHeight goes to `tip` as a separate
// component with its own flat contact face on the ground.
struct HeelColumnSpec {
    Vec3 topCentre{0.0f};      // foot-local, at the top of the column
    float groundY = 0.0f;
    float topWidth = 0.034f, tipWidth = 0.009f, tipHeight = 0.006f;
    float boxiness = 0.0f;
    float depthRatio = 1.15f;  // section depth along the foot against its width
    float rake = 0.012f;       // centre moves rearward by this much at the ground
    float taperPower = 2.2f;   // narrowing: 1 straight, above 1 narrows early (a stiletto's waist)
};
inline void addHeelColumn(LocalMesh& heel, LocalMesh& tip, const HeelColumnSpec& h) {
    const int rings = 18, sides = 20;
    const float height = h.topCentre.y - h.groundY;
    if (height <= 0.0f) return;
    auto ringAt = [&](float y) {
        const float u = std::clamp((h.topCentre.y - y) / height, 0.0f, 1.0f);
        const float w = h.tipWidth + (h.topWidth - h.tipWidth) * std::pow(1.0f - u, h.taperPower);
        const Vec3 c(h.topCentre.x, y, h.topCentre.z - h.rake * u);
        std::vector<Vec3> ring(sides);
        const float n = 2.0f + 6.0f * h.boxiness;   // superellipse exponent
        for (int s = 0; s < sides; ++s) {
            const float a = 2.0f * kPi * static_cast<float>(s) / static_cast<float>(sides);
            const float cs = std::cos(a), sn = std::sin(a);
            const float x = std::copysign(std::pow(std::abs(cs), 2.0f / n), cs), z = std::copysign(std::pow(std::abs(sn), 2.0f / n), sn);
            ring[s] = c + Vec3(0.5f * w * x, 0.0f, 0.5f * w * h.depthRatio * z);
        }
        return ring;
    };
    auto loft = [&](LocalMesh& g, float yTop, float yBottom, int rows, bool capBottom, bool capTop) {
        const uint32_t base = static_cast<uint32_t>(g.v.size());
        for (int r = 0; r <= rows; ++r) {
            const float y = yTop + (yBottom - yTop) * static_cast<float>(r) / static_cast<float>(rows);
            const std::vector<Vec3> ring = ringAt(y);
            for (int s = 0; s < sides; ++s) g.add(ring[s], Vec2(static_cast<float>(s) * 0.003f, y));
        }
        auto id = [&](int r, int s) { return base + static_cast<uint32_t>(r * sides + ((s + sides) % sides)); };
        for (int r = 0; r < rows; ++r) for (int s = 0; s < sides; ++s) { g.tri(id(r, s), id(r, s + 1), id(r + 1, s)); g.tri(id(r, s + 1), id(r + 1, s + 1), id(r + 1, s)); }
        if (capTop) { const uint32_t c = g.add(Vec3(h.topCentre.x, yTop, ringAt(yTop)[0].z * 0.0f + (h.topCentre.z - h.rake * std::clamp((h.topCentre.y - yTop) / height, 0.0f, 1.0f)))); for (int s = 0; s < sides; ++s) g.tri(c, id(0, s), id(0, s + 1)); }
        if (capBottom) { const uint32_t c = g.add(Vec3(h.topCentre.x, yBottom, h.topCentre.z - h.rake * std::clamp((h.topCentre.y - yBottom) / height, 0.0f, 1.0f))); for (int s = 0; s < sides; ++s) g.tri(c, id(rows, s + 1), id(rows, s)); }
    };
    const float tipTop = h.groundY + std::min(h.tipHeight, 0.5f * height);
    loft(heel, h.topCentre.y, tipTop, rings, true, true);
    loft(tip, tipTop + 0.0005f, h.groundY, 2, true, true);
}

// Rectangular section swept along a path. `up` (one per sample) points away from the foot. The inner face lies on the
// path; the section grows outward by `thickness`. With a surface query, a section whose inner edges reach within `clearance` of the foot
// is lifted as a whole along its `up`: moving vertices individually would turn a thin strap inside out into spikes.
inline void addStrap(LocalMesh& g, const std::vector<Vec3>& path, const std::vector<Vec3>& upIn, float width, float thickness,
                     const FootFrame* frame = nullptr, const FootSurfaceQuery* query = nullptr, float clearance = 0.0018f, bool anchoredEnds = true) {
    if (path.size() < 2) return;
    const size_t n = path.size();
    // The closest-surface normals of a coarse mesh jump: smooth them, or the strap twists between samples.
    std::vector<Vec3> up = upIn;
    for (int pass = 0; pass < 14; ++pass) {
        const std::vector<Vec3> old = up;
        for (size_t k = 1; k + 1 < n; ++k) up[k] = glm::normalize(old[k - 1] + 2.0f * old[k] + old[k + 1]);
    }
    std::vector<std::array<Vec3, 4>> ring(n);
    std::vector<float> lift(n, 0.0f);
    float len = 0.0f;
    std::vector<float> arc(n, 0.0f);
    auto sectionAxes = [&](size_t k, Vec3& u, Vec3& side) {
        const Vec3 t = glm::normalize(path[std::min(k + 1, n - 1)] - path[k > 0 ? k - 1 : 0]);
        u = up[k] - t * glm::dot(up[k], t);
        const float ul = glm::length(u);
        u = ul > 1e-5f ? u / ul : Vec3(0, 1, 0);
        side = glm::normalize(glm::cross(t, u));
    };
    if (frame && query) {
        // Re-checked after lifting: the surface normal at a section's edge is not its lift direction.
        for (int round = 0; round < 4; ++round) {
            for (size_t k = 0; k < n; ++k) {
                Vec3 u, side;
                sectionAxes(k, u, side);
                float need = 0.0f;
                for (float s : {-0.5f, -0.25f, 0.0f, 0.25f, 0.5f}) {
                    const BodyContact c = query->closest(frame->toWorld(path[k] + u * lift[k] + side * (s * width)));
                    if (c.found && c.signedDistance < clearance) need = std::max(need, (clearance - c.signedDistance) / std::max(0.3f, glm::dot(frame->dirToLocal(c.normal), u)));
                }
                lift[k] += need;
            }
            // Lift smoothly, never below what each section needs.
            for (int pass = 0; pass < 3; ++pass) {
                const std::vector<float> old = lift;
                for (size_t k = 1; k + 1 < n; ++k) lift[k] = std::max(old[k], 0.25f * old[k - 1] + 0.5f * old[k] + 0.25f * old[k + 1]);
            }
        }
        // The ends are anchors (on a sole rim, on another strap): they stay where the path puts them.
        if (anchoredEnds) {
            const float fade = std::max(2.0f, 0.10f * static_cast<float>(n));
            for (size_t k = 0; k < n; ++k) lift[k] *= smooth01(0.0f, fade, static_cast<float>(std::min(k, n - 1 - k)));
        }
    }
    for (size_t k = 0; k < n; ++k) {
        Vec3 u, side;
        sectionAxes(k, u, side);
        const Vec3 base = path[k] + u * lift[k];
        ring[k] = {base - side * (0.5f * width), base + side * (0.5f * width),
                   base + side * (0.5f * width) + u * thickness, base - side * (0.5f * width) + u * thickness};
        if (k > 0) { len += glm::length(path[k] - path[k - 1]); arc[k] = len; }
    }
    const float across[4] = {width, thickness, width, thickness};
    for (int f = 0; f < 4; ++f) {
        const int a = f, b = (f + 1) % 4;
        const uint32_t base = static_cast<uint32_t>(g.v.size());
        for (size_t k = 0; k < n; ++k) { g.add(ring[k][a], Vec2(0.0f, arc[k])); g.add(ring[k][b], Vec2(across[f], arc[k])); }
        for (size_t k = 0; k + 1 < n; ++k) {
            const uint32_t i0 = base + static_cast<uint32_t>(2 * k), i1 = i0 + 1, j0 = i0 + 2, j1 = i0 + 3;
            g.tri(i0, i1, j0); g.tri(j0, i1, j1);
        }
    }
    auto cap = [&](const std::array<Vec3, 4>& q, bool flip) {
        uint32_t i[4];
        for (int k = 0; k < 4; ++k) i[k] = g.add(q[k], Vec2(static_cast<float>(k == 1 || k == 2) * width, static_cast<float>(k >= 2) * thickness));
        if (flip) { g.tri(i[0], i[2], i[1]); g.tri(i[0], i[3], i[2]); } else { g.tri(i[0], i[1], i[2]); g.tri(i[0], i[2], i[3]); }
    };
    cap(ring.front(), false);
    cap(ring.back(), true);
}

// Closed round tube along a path (toe post, laces).
inline void addTube(LocalMesh& g, const std::vector<Vec3>& path, const std::vector<float>& radius, int sides = 8) {
    if (path.size() < 2) return;
    const size_t n = path.size();
    const uint32_t base = static_cast<uint32_t>(g.v.size());
    Vec3 ref(1.0f, 0.0f, 0.0f);
    for (size_t k = 0; k < n; ++k) {
        const Vec3 t = glm::normalize(path[std::min(k + 1, n - 1)] - path[k > 0 ? k - 1 : 0]);
        Vec3 a = ref - t * glm::dot(ref, t);
        if (glm::length(a) < 1e-3f) { ref = Vec3(0.0f, 0.0f, 1.0f); a = ref - t * glm::dot(ref, t); }
        a = glm::normalize(a);
        ref = a;
        const Vec3 b = glm::cross(t, a);
        const float r = radius[std::min(k, radius.size() - 1)];
        for (int s = 0; s < sides; ++s) {
            const float th = 2.0f * kPi * static_cast<float>(s) / static_cast<float>(sides);
            g.add(path[k] + (a * std::cos(th) + b * std::sin(th)) * r, Vec2(th * r, static_cast<float>(k) * 0.01f));
        }
    }
    auto id = [&](size_t k, int s) { return base + static_cast<uint32_t>(k * sides + ((s + sides) % sides)); };
    for (size_t k = 0; k + 1 < n; ++k) for (int s = 0; s < sides; ++s) g.quad(id(k, s), id(k, s + 1), id(k + 1, s + 1), id(k + 1, s));
    const uint32_t c0 = g.add(path.front()), c1 = g.add(path.back());
    for (int s = 0; s < sides; ++s) { g.tri(c0, id(0, s + 1), id(0, s)); g.tri(c1, id(n - 1, s), id(n - 1, s + 1)); }
}

// Oriented box (buckle frame bars, keepers).
inline void addBox(LocalMesh& g, const Vec3& c, const Vec3& ax, const Vec3& ay, const Vec3& az) {
    const Vec3 s[3] = {ax, ay, az};
    for (int f = 0; f < 3; ++f) {
        for (int sign = -1; sign <= 1; sign += 2) {
            const Vec3 n = s[f] * static_cast<float>(sign), u = s[(f + 1) % 3], w = s[(f + 2) % 3];
            const uint32_t a = g.add(c + n - u - w), b = g.add(c + n + u - w), d = g.add(c + n + u + w), e = g.add(c + n - u + w);
            if (sign > 0) g.quad(a, b, d, e); else g.quad(a, e, d, b);
        }
    }
}

// Hollow rectangular frame on a surface (buckle): four bars around `c` in the plane (ax, ay), standing along `n`.
inline void addFrame(LocalMesh& g, const Vec3& c, const Vec3& ax, const Vec3& ay, const Vec3& n, float bar, float height) {
    const Vec3 ux = glm::normalize(ax), uy = glm::normalize(ay), un = glm::normalize(n);
    const float hx = glm::length(ax), hy = glm::length(ay);
    const Vec3 lift = un * (0.5f * height);
    addBox(g, c + ux * hx + lift, ux * bar, uy * (hy + bar), un * (0.5f * height));
    addBox(g, c - ux * hx + lift, ux * bar, uy * (hy + bar), un * (0.5f * height));
    addBox(g, c + uy * hy + lift, ux * hx, uy * bar, un * (0.5f * height));
    addBox(g, c - uy * hy + lift, ux * hx, uy * bar, un * (0.5f * height));
}

// A dashed ribbon on a surface path (render-only stitching). `n`: surface normal per sample.
inline void addStitches(LocalMesh& g, const std::vector<Vec3>& path, const std::vector<Vec3>& n, float width, float dash, float gap, float lift) {
    float along = 0.0f;
    for (size_t k = 0; k + 1 < path.size(); ++k) {
        const Vec3 d = path[k + 1] - path[k];
        const float len = glm::length(d);
        if (len < 1e-6f) continue;
        const Vec3 t = d / len;
        float s = std::fmod(along, dash + gap);
        float q = 0.0f;
        while (q < len) {
            const float inDash = dash - s;
            if (s < dash) {
                const float e = std::min(len, q + inDash);
                const float f0 = q / len, f1 = e / len;
                const Vec3 nn0 = glm::normalize(n[k] + (n[k + 1] - n[k]) * f0), nn1 = glm::normalize(n[k] + (n[k + 1] - n[k]) * f1);
                const Vec3 side = glm::cross(t, nn0);
                const float sl = glm::length(side);
                if (sl > 1e-4f) {
                    const Vec3 sd = side / sl * (0.5f * width);
                    const Vec3 p0 = path[k] + d * f0 + nn0 * lift, p1 = path[k] + d * f1 + nn1 * lift;
                    const uint32_t a = g.add(p0 - sd), b = g.add(p0 + sd), c = g.add(p1 + sd), f = g.add(p1 - sd);
                    g.quad(a, b, c, f);
                }
                q = e;
                s = dash;
            } else {
                q += dash + gap - s;
                s = 0.0f;
            }
        }
        along += len;
    }
}

// Pulls a control polyline onto the foot surface at `clearance`, keeping its ends anchored (blending over `endBlend` of
// the length), smooths, then pushes every sample clear. Output: samples and surface normals, foot-local.
struct HugResult { std::vector<Vec3> path, normal; };
// The same with a clearance that depends on where the sample is (foot-local): a strap that must pass over other straps at some heights and lie on the
// skin between them. A constant clearance gives exactly hugPath's result.
inline HugResult hugPathVarying(const std::vector<Vec3>& control, int samples, const std::function<float(const Vec3&)>& clearanceAt, const FootFrame& f, const FootSurfaceQuery& q,
                                float endBlend = 0.15f);
inline HugResult hugPath(const std::vector<Vec3>& control, int samples, float clearance, const FootFrame& f, const FootSurfaceQuery& q, float endBlend = 0.15f) {
    return hugPathVarying(control, samples, [clearance](const Vec3&) { return clearance; }, f, q, endBlend);
}
inline HugResult hugPathVarying(const std::vector<Vec3>& control, int samples, const std::function<float(const Vec3&)>& clearanceAt, const FootFrame& f, const FootSurfaceQuery& q,
                                float endBlend) {
    HugResult r;
    std::vector<float> cum(control.size(), 0.0f);
    for (size_t k = 1; k < control.size(); ++k) cum[k] = cum[k - 1] + glm::length(control[k] - control[k - 1]);
    const float total = std::max(cum.back(), 1e-6f);
    for (int s = 0; s < samples; ++s) {
        const float d = total * static_cast<float>(s) / static_cast<float>(samples - 1);
        size_t k = 1;
        while (k + 1 < control.size() && cum[k] < d) ++k;
        const float t = (d - cum[k - 1]) / std::max(1e-6f, cum[k] - cum[k - 1]);
        r.path.push_back(control[k - 1] + (control[k] - control[k - 1]) * t);
    }
    r.normal.assign(samples, Vec3(0, 1, 0));
    auto hugWeight = [&](int s) {
        const float u = static_cast<float>(s) / static_cast<float>(samples - 1);
        return smooth01(0.0f, endBlend, u) * (1.0f - smooth01(1.0f - endBlend, 1.0f, u));
    };
    for (int pass = 0; pass < 5; ++pass) {
        for (int s = 0; s < samples; ++s) {
            const BodyContact c = q.closest(f.toWorld(r.path[s]));
            if (!c.found) continue;
            const Vec3 pt = f.toLocal(c.point), nl = f.dirToLocal(c.normal);
            r.normal[s] = nl;
            const float clearance = clearanceAt(r.path[s]);
            const Vec3 target = pt + nl * clearance;
            if (c.signedDistance < clearance) r.path[s] = target;
            else r.path[s] += (target - r.path[s]) * hugWeight(s);
        }
        if (pass == 4) break;
        std::vector<Vec3> a = r.path, b = r.normal;
        for (int s = 1; s + 1 < samples; ++s) {
            r.path[s] = 0.25f * a[s - 1] + 0.5f * a[s] + 0.25f * a[s + 1];
            r.normal[s] = glm::normalize(b[s - 1] + 2.0f * b[s] + b[s + 1]);
        }
    }
    // The coarse surface gives a faceted path: smooth it, then restore the clearance. addStrap's section lift keeps the width clear.
    for (int pass = 0; pass < 3; ++pass) {
        for (int smooth = 0; smooth < 2; ++smooth) {
            const std::vector<Vec3> a = r.path;
            for (int s = 1; s + 1 < samples; ++s) r.path[s] = 0.25f * a[s - 1] + 0.5f * a[s] + 0.25f * a[s + 1];
        }
        for (int s = 0; s < samples; ++s) {
            const BodyContact c = q.closest(f.toWorld(r.path[s]));
            const float clearance = clearanceAt(r.path[s]);
            if (c.found && c.signedDistance < clearance) r.path[s] += f.dirToLocal(c.normal) * (clearance - c.signedDistance);
        }
    }
    return r;
}

// Splits a triangle list by a scalar field at the level 0: triangles crossing the level are cut along it, so a region boundary is a clean
// line rather than the mesh's staircase. Vertices are appended to `m` (position and UV interpolated). Returns below / above lists.
inline void splitByField(LocalMesh& m, const std::vector<uint32_t>& tris, const std::function<float(const Vec3&)>& field, std::vector<uint32_t>& below, std::vector<uint32_t>& above) {
    std::map<std::pair<uint32_t, uint32_t>, uint32_t> cut;
    auto crossing = [&](uint32_t a, uint32_t b, float fa, float fb) {
        const std::pair<uint32_t, uint32_t> key{std::min(a, b), std::max(a, b)};
        const auto it = cut.find(key);
        if (it != cut.end()) return it->second;
        const float t = fa / (fa - fb);
        const uint32_t v = m.add(m.v[a] + (m.v[b] - m.v[a]) * t, m.uv[a] + (m.uv[b] - m.uv[a]) * t);
        cut[key] = v;
        return v;
    };
    for (size_t k = 0; k + 2 < tris.size(); k += 3) {
        uint32_t id[3] = {tris[k], tris[k + 1], tris[k + 2]};
        float f[3] = {field(m.v[id[0]]), field(m.v[id[1]]), field(m.v[id[2]])};
        const int neg = (f[0] < 0.0f) + (f[1] < 0.0f) + (f[2] < 0.0f);
        if (neg == 0) { above.insert(above.end(), id, id + 3); continue; }
        if (neg == 3) { below.insert(below.end(), id, id + 3); continue; }
        // Rotate so that vertex 0 is the one alone on its side.
        const bool loneNeg = neg == 1;
        int r = 0;
        for (int q = 0; q < 3; ++q) if ((f[q] < 0.0f) == loneNeg) r = q;
        const uint32_t a = id[r], b = id[(r + 1) % 3], c = id[(r + 2) % 3];
        const float fa = f[r], fb = f[(r + 1) % 3], fc = f[(r + 2) % 3];
        const uint32_t ab = crossing(a, b, fa, fb), ca = crossing(c, a, fc, fa);
        auto& lone = loneNeg ? below : above;
        auto& pair = loneNeg ? above : below;
        lone.insert(lone.end(), {a, ab, ca});
        pair.insert(pair.end(), {ab, b, c, ab, c, ca});
    }
}

// A strap path across the foot that keeps its planned line: x and z run straight between two rim points, and the height drops onto the foot at the clearance.
// hugPath's closest-surface pull slides a path along the slope of the instep, so parallel straps converge; this one keeps spacing exact, and two straps with different
// clearances over the same plan stay separated by that difference.
// How high the surface is over a plan position: going down from above, the first height within the clearance of it. From above, not from below: under the arch a point
// from below would stop in the gap and the strap would run beneath the foot. Returns floorY + cap where the search starts inside the leg: nothing crosses there.
inline float surfaceHeightAt(float x, float z, float floorY, float clearance, const FootFrame& f, const FootSurfaceQuery& q, float cap = 0.16f) {
    const BodyContact start = q.closest(f.toWorld(Vec3(x, floorY + cap, z)));
    if (start.found && start.signedDistance < clearance) return floorY + cap;
    for (float y = floorY + cap; y > floorY; y -= 0.001f) {
        const BodyContact c = q.closest(f.toWorld(Vec3(x, y, z)));
        if (c.found && c.signedDistance < clearance) return y;
    }
    return floorY;
}

// `over`: a strap this one lies on, with the width they share and the height to keep above its centre line where their plans overlap.
struct StrapLayer { const std::vector<Vec3>* path = nullptr; float reach = 0.0f, above = 0.0f; };
inline HugResult dropPath(const Vec3& a, const Vec3& b, int samples, float clearance, const FootFrame& f, const FootSurfaceQuery& q, StrapLayer over = {}) {
    HugResult r;
    r.path.resize(samples);
    r.normal.assign(samples, Vec3(0, 1, 0));
    std::vector<float> height(samples);
    for (int s = 0; s < samples; ++s) {
        const float u = static_cast<float>(s) / static_cast<float>(samples - 1);
        const Vec3 p = a + (b - a) * u;
        height[s] = surfaceHeightAt(p.x, p.z, p.y, clearance, f, q);
    }
    if (over.path) {
        for (int s = 0; s < samples; ++s) {
            const Vec3 p = a + (b - a) * (static_cast<float>(s) / static_cast<float>(samples - 1));
            for (const Vec3& under : *over.path) {
                const float dx = under.x - p.x, dz = under.z - p.z;
                // Same place across the foot, overlapping along it. A round reach would also catch the height further up the side of the foot and float the strap off it.
                if (std::abs(dx) < 0.004f && std::abs(dz) < over.reach) height[s] = std::max(height[s], under.y + over.above);
            }
        }
    }
    // Smooth upward only: never below the surface height. The ends are the anchors on the sole, whatever the clearance over the foot beside them.
    for (int pass = 0; pass < 2; ++pass) {
        const std::vector<float> old = height;
        for (int s = 1; s + 1 < samples; ++s) height[s] = std::max(old[s], 0.25f * old[s - 1] + 0.5f * old[s] + 0.25f * old[s + 1]);
    }
    height.front() = a.y;
    height.back() = b.y;
    // Even along the strap, not across the foot: the sides of the foot are steep, and even plan steps leave them with one long chord.
    std::vector<Vec3> raw(samples);
    std::vector<float> arc(samples, 0.0f);
    for (int s = 0; s < samples; ++s) {
        const Vec3 p = a + (b - a) * (static_cast<float>(s) / static_cast<float>(samples - 1));
        raw[s] = Vec3(p.x, height[s], p.z);
        if (s > 0) arc[s] = arc[s - 1] + glm::length(raw[s] - raw[s - 1]);
    }
    for (int s = 0, seg = 0; s < samples; ++s) {
        const float want = arc.back() * static_cast<float>(s) / static_cast<float>(samples - 1);
        while (seg + 2 < samples && arc[seg + 1] < want) ++seg;
        const float d = std::max(1e-6f, arc[seg + 1] - arc[seg]);
        r.path[s] = raw[seg] + (raw[seg + 1] - raw[seg]) * std::clamp((want - arc[seg]) / d, 0.0f, 1.0f);
    }
    // Section orientation: the strap's width stays level, across its plan line, and its face is square to the curve. Over the instep the face looks up; on the way down
    // the side of the foot it looks outward, because the width is fixed and the tangent turns.
    const Vec3 plan = b - a;
    const Vec3 across = glm::normalize(glm::cross(Vec3(0, 1, 0), Vec3(plan.x, 0.0f, plan.z)));
    for (int s = 0; s < samples; ++s) {
        const Vec3 t = glm::normalize(r.path[std::min(s + 1, samples - 1)] - r.path[std::max(s - 1, 0)]);
        Vec3 n = glm::normalize(glm::cross(t, across));
        // Near the foot the face lies on the surface, so the strap does not stand on one edge on a sloping instep; two straps over the same place then stay separated by their clearance difference.
        const BodyContact c = q.closest(f.toWorld(r.path[s]));
        if (c.found && c.signedDistance < clearance + 0.006f && s > 0 && s + 1 < samples) {
            const Vec3 surface = f.dirToLocal(c.normal);
            const Vec3 tangential = surface - t * glm::dot(surface, t);
            if (glm::length(tangential) > 0.2f && glm::dot(tangential, n) > 0.0f) n = glm::normalize(tangential);
        }
        r.normal[s] = n;
    }
    return r;
}

// Rectangular grid of foot-local points (rows x cols) pushed clear of the foot with alternating smoothing.
struct SurfaceGrid {
    int rows = 0, cols = 0;
    std::vector<Vec3> p;
    Vec3& at(int r, int c) { return p[static_cast<size_t>(r) * cols + c]; }
    const Vec3& at(int r, int c) const { return p[static_cast<size_t>(r) * cols + c]; }
    void init(int r, int c) { rows = r; cols = c; p.assign(static_cast<size_t>(r) * c, Vec3(0.0f)); }

    // fixed(r, c): held in place by the smoothing and the push (rim on the sole). wrapCols: columns close into a ring.
    void clearFoot(float clearance, const FootFrame& f, const FootSurfaceQuery& q, const std::function<bool(int, int)>& fixed, bool wrapCols, int passes = 6) {
        auto push = [&]() {
            for (int r = 0; r < rows; ++r)
                for (int c = 0; c < cols; ++c) {
                    if (fixed(r, c)) continue;
                    const BodyContact h = q.closest(f.toWorld(at(r, c)));
                    if (h.found && h.signedDistance < clearance) at(r, c) += f.dirToLocal(h.normal) * (clearance - h.signedDistance);
                }
        };
        for (int pass = 0; pass < passes; ++pass) {
            push();
            std::vector<Vec3> old = p;
            auto o = [&](int r, int c) -> const Vec3& { return old[static_cast<size_t>(r) * cols + c]; };
            for (int r = 1; r + 1 < rows; ++r)
                for (int c = 0; c < cols; ++c) {
                    if (fixed(r, c)) continue;
                    if (!wrapCols && (c == 0 || c == cols - 1)) continue;
                    const int cm = wrapCols ? (c + cols - 1) % cols : c - 1, cp = wrapCols ? (c + 1) % cols : c + 1;
                    at(r, c) = 0.5f * o(r, c) + 0.125f * (o(r - 1, c) + o(r + 1, c) + o(r, cm) + o(r, cp));
                }
        }
        push();
    }
};

} // namespace footwear_geom

} // namespace clo3d
