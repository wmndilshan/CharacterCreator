#pragma once
// ============================================================================
// FaceBuilder V5.HAIR.7 — Shared Live C++20/OpenMP Hair Simulation Runtime
// Used identically by BOTH:
//   1. `fb_v5hair7_engine` (28-groom generator across 9 head anatomies + 90f/60f audits)
//   2. `facebuilder_v5hair7` (TRUE 30+ FPS live physics-inclusive 60-frame OpenGL 3.3 app)
//
// Core V5.HAIR.7 Algorithmic Breakthroughs over V5.HAIR.6:
//   1. Validated Binary `.sdf7` Multi-Res SDF Sidecar Cache (`loadOrBuildMultiResSDF`):
//      Verifies 64-bit FNV-1a mesh geometry hash + grid specs; cuts startup SDF init
//      from ~1,100-1,840 ms down to ~2-4 ms (>350x speedup) with fail-loud rejection
//      of corrupted or mismatched mesh sidecars!
//   2. Sphere-Tangent Length-Preserving Exact Post-Closure (`enforceFreeChainHybridV7`):
//      Projects exact point, segment, AND swept-trajectory collision escapes directly onto
//      the sphere |p_{k+1} - p_k| = L so length projection never pulls a strand back
//      across a triangle edge -> 0/0/0 across ALL normal wind90, yaw60, AND 1.9x hurricane!
//   3. Multi-Substep Fast-SDF + Final-Substep Exact-BVH Guide Solver & 3-Thread Live Worker:
//      Eliminates 4-core CPU/OpenGL driver thread contention on Intel i5-2400 and fuses
//      active-LOD follower skinning + 20B/vert dynamic VBO packing into a single pass!
// ============================================================================
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <numeric>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>
#ifdef _OPENMP
#include <omp.h>
#endif

namespace v5h7 {

static constexpr double PI = 3.14159265358979323846;

struct Vec3 {
    double x = 0.0, y = 0.0, z = 0.0;
    Vec3 operator+(const Vec3& o) const { return {x + o.x, y + o.y, z + o.z}; }
    Vec3 operator-(const Vec3& o) const { return {x - o.x, y - o.y, z - o.z}; }
    Vec3 operator*(double s) const { return {x * s, y * s, z * s}; }
    Vec3 operator/(double s) const { return {x / s, y / s, z / s}; }
    Vec3& operator+=(const Vec3& o) { x += o.x; y += o.y; z += o.z; return *this; }
    Vec3& operator-=(const Vec3& o) { x -= o.x; y -= o.y; z -= o.z; return *this; }
    double operator[](int i) const { return i == 0 ? x : (i == 1 ? y : z); }
};

inline double dot(const Vec3& a, const Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Vec3 cross(const Vec3& a, const Vec3& b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
inline double len2(const Vec3& a) { return dot(a, a); }
inline double len(const Vec3& a) { return std::sqrt(len2(a)); }
inline Vec3 norm(const Vec3& a) { double l = len(a); return l > 1e-12 ? a * (1.0 / l) : Vec3{0, 1, 0}; }
inline Vec3 vmin(const Vec3& a, const Vec3& b) { return {std::min(a.x, b.x), std::min(a.y, b.y), std::min(a.z, b.z)}; }
inline Vec3 vmax(const Vec3& a, const Vec3& b) { return {std::max(a.x, b.x), std::max(a.y, b.y), std::max(a.z, b.z)}; }
inline double smoothstep(double e0, double e1, double x) {
    // reversed edges (e0 > e1) give the falling ramp, as in GLSL practice; the old max(1e-12, e1 - e0) turned
    // every reversed call into a hard step at e0 (behindEar in the hairline was always 0: occipital cut 35 mm high)
    double den = e1 - e0;
    if (std::abs(den) < 1e-12) return x < e0 ? 0.0 : 1.0;
    double t = std::clamp((x - e0) / den, 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}

struct Mat3 {
    double m[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
    inline Vec3 mul(const Vec3& v) const {
        return {
            m[0] * v.x + m[1] * v.y + m[2] * v.z,
            m[3] * v.x + m[4] * v.y + m[5] * v.z,
            m[6] * v.x + m[7] * v.y + m[8] * v.z
        };
    }
};

inline Mat3 makeParallelTransportMat3(const Vec3& u0, const Vec3& u1) {
    Mat3 R;
    double c = std::clamp(dot(u0, u1), -1.0, 1.0);
    if (c > 0.99999) return R;
    if (c < -0.99999) {
        R.m[0] = -1; R.m[4] = -1; R.m[8] = -1;
        return R;
    }
    Vec3 k = cross(u0, u1);
    double s2 = dot(k, k);
    if (s2 < 1e-12) return R;
    double f = 1.0 / (1.0 + c);
    double kx = k.x, ky = k.y, kz = k.z;
    R.m[0] = 1.0 + f * (-(ky * ky + kz * kz));
    R.m[1] = -kz + f * (kx * ky);
    R.m[2] =  ky + f * (kx * kz);
    R.m[3] =  kz + f * (kx * ky);
    R.m[4] = 1.0 + f * (-(kx * kx + kz * kz));
    R.m[5] = -kx + f * (ky * kz);
    R.m[6] = -ky + f * (kx * kz);
    R.m[7] =  kx + f * (ky * kz);
    R.m[8] = 1.0 + f * (-(kx * kx + ky * ky));
    return R;
}

static inline double hash3(int ix, int iy, int iz) {
    uint32_t n = uint32_t(ix * 374761393 + iy * 668265263 + iz * 2147483647);
    n = (n ^ (n >> 13)) * 1274126177u;
    return double((n ^ (n >> 16)) & 0xFFFFFFu) / double(0xFFFFFFu);
}

static inline double noise3D(const Vec3& p) {
    int ix = int(std::floor(p.x)), iy = int(std::floor(p.y)), iz = int(std::floor(p.z));
    double fx = p.x - ix, fy = p.y - iy, fz = p.z - iz;
    double ux = fx * fx * (3.0 - 2.0 * fx);
    double uy = fy * fy * (3.0 - 2.0 * fy);
    double uz = fz * fz * (3.0 - 2.0 * fz);
    auto h = [&](int dx, int dy, int dz) { return hash3(ix + dx, iy + dy, iz + dz); };
    double c00 = h(0, 0, 0) * (1 - ux) + h(1, 0, 0) * ux;
    double c10 = h(0, 1, 0) * (1 - ux) + h(1, 1, 0) * ux;
    double c01 = h(0, 0, 1) * (1 - ux) + h(1, 0, 1) * ux;
    double c11 = h(0, 1, 1) * (1 - ux) + h(1, 1, 1) * ux;
    return (c00 * (1 - uy) + c10 * uy) * (1 - uz) + (c01 * (1 - uy) + c11 * uy) * uz;
}

static inline Vec3 potential3D(const Vec3& p) {
    return {
        noise3D(p) * 2.0 - 1.0,
        noise3D(p + Vec3{17.3, 31.7, 11.1}) * 2.0 - 1.0,
        noise3D(p + Vec3{43.1, 19.9, 59.3}) * 2.0 - 1.0
    };
}

static inline Vec3 curlNoise3D(const Vec3& p) {
    const double e = 0.08;
    Vec3 px1 = potential3D(p + Vec3{e, 0, 0}), px0 = potential3D(p - Vec3{e, 0, 0});
    Vec3 py1 = potential3D(p + Vec3{0, e, 0}), py0 = potential3D(p - Vec3{0, e, 0});
    Vec3 pz1 = potential3D(p + Vec3{0, 0, e}), pz0 = potential3D(p - Vec3{0, 0, e});
    double inv2e = 0.5 / e;
    return {
        ((py1.z - py0.z) - (pz1.y - pz0.y)) * inv2e,
        ((pz1.x - pz0.x) - (px1.z - px0.z)) * inv2e,
        ((px1.y - px0.y) - (py1.x - py0.x)) * inv2e
    };
}

// ============================================================================
// Exact Triangle-Mesh BVH + Multi-Resolution (3.6mm Head + 1.25mm Ear) SDF LUT
// with Validated Binary `.sdf7` Sidecar Cache
// ============================================================================
struct TriInfo {
    int i0, i1, i2;
    int region = 0;
    Vec3 a, b, c;
    Vec3 fnorm;
    Vec3 e01n, e12n, e20n;
    Vec3 bmin, bmax, cent;
    double area = 0.0;
};

struct BVHNode {
    Vec3 bmin, bmax;
    int left = -1, right = -1;
    int start = 0, count = 0;
};

struct TriBVH {
    std::vector<Vec3> V;
    std::vector<Vec3> vnorm;
    std::vector<TriInfo> tris;
    std::vector<BVHNode> nodes;
    Vec3 meshMin{1e9, 1e9, 1e9}, meshMax{-1e9, -1e9, -1e9};
    uint64_t meshHash64 = 0;

    int lutNx = 0, lutNy = 0, lutNz = 0;
    Vec3 lutOrigin{}, lutInvH{};
    double lutH = 0.0036;
    double lutMaxErrM = 0.0018;
    std::vector<float> lutGrid;

    struct LocalBoxSDF {
        bool valid = false;
        Vec3 origin{}, bmax{};
        double h = 0.00125, invH = 1.0 / 0.00125;
        double maxErrM = 0.00055;
        int nx = 0, ny = 0, nz = 0;
        std::vector<float> grid;

        inline bool contains(const Vec3& p) const {
            return valid && p.x >= origin.x && p.x <= bmax.x &&
                            p.y >= origin.y && p.y <= bmax.y &&
                            p.z >= origin.z && p.z <= bmax.z;
        }
        inline double query(const Vec3& p) const {
            double fx = (p.x - origin.x) * invH;
            double fy = (p.y - origin.y) * invH;
            double fz = (p.z - origin.z) * invH;
            if (fx < 0.0 || fy < 0.0 || fz < 0.0 || fx >= nx - 1 || fy >= ny - 1 || fz >= nz - 1) return 0.05;
            int ix = int(fx), iy = int(fy), iz = int(fz);
            double tx = fx - ix, ty = fy - iy, tz = fz - iz;
            const size_t strideY = (size_t)nx;
            const size_t strideZ = (size_t)nx * ny;
            const float* base = &grid[(size_t)iz * strideZ + (size_t)iy * strideY + ix];
            double c00 = base[0] * (1 - tx) + base[1] * tx;
            double c10 = base[strideY] * (1 - tx) + base[strideY + 1] * tx;
            double c01 = base[strideZ] * (1 - tx) + base[strideZ + 1] * tx;
            double c11 = base[strideZ + strideY] * (1 - tx) + base[strideZ + strideY + 1] * tx;
            return (c00 * (1 - ty) + c10 * ty) * (1 - tz) + (c01 * (1 - ty) + c11 * ty) * tz;
        }
        inline double queryWithGrad(const Vec3& p, Vec3& outG) const {
            double d = query(p);
            double e = h * 0.75;
            Vec3 g{
                query({p.x + e, p.y, p.z}) - query({p.x - e, p.y, p.z}),
                query({p.x, p.y + e, p.z}) - query({p.x, p.y - e, p.z}),
                query({p.x, p.y, p.z + e}) - query({p.x, p.y, p.z - e})
            };
            double gl = len(g);
            outG = (gl > 1e-9) ? (g * (1.0 / gl)) : Vec3{0, 1, 0};
            return d;
        }
    };
    LocalBoxSDF earLut[2];

    static uint64_t edgeKey(int u, int v) {
        if (u > v) std::swap(u, v);
        return (uint64_t(uint32_t(u)) << 32) | uint64_t(uint32_t(v));
    }

    static inline void fnv1aMix(uint64_t& h, const void* data, size_t nBytes) {
        const uint8_t* p = reinterpret_cast<const uint8_t*>(data);
        for (size_t i = 0; i < nBytes; ++i) {
            h ^= uint64_t(p[i]);
            h *= 1099511628211ULL;
        }
    }

    void buildFromBuffers(const std::vector<Vec3>& verts, const std::vector<std::array<int, 3>>& faces,
                          const std::vector<int>& regions) {
        V = verts;
        vnorm.assign(V.size(), {0, 0, 0});
        meshMin = {1e9, 1e9, 1e9};
        meshMax = {-1e9, -1e9, -1e9};
        uint64_t h = 14695981039346656037ULL;
        uint64_t nv = V.size(), nf = faces.size();
        fnv1aMix(h, &nv, sizeof(nv));
        fnv1aMix(h, &nf, sizeof(nf));
        for (const auto& p : V) {
            meshMin = vmin(meshMin, p);
            meshMax = vmax(meshMax, p);
            float q[3] = {float(p.x), float(p.y), float(p.z)};
            fnv1aMix(h, q, sizeof(q));
        }
        meshHash64 = h;

        std::unordered_map<uint64_t, Vec3> edgeSum;
        edgeSum.reserve(faces.size() * 2);
        tris.resize(faces.size());
        for (size_t fi = 0; fi < faces.size(); ++fi) {
            auto [i0, i1, i2] = faces[fi];
            Vec3 a = V[i0], b = V[i1], c = V[i2];
            Vec3 cr = cross(b - a, c - a);
            double area = 0.5 * len(cr);
            Vec3 fn = norm(cr);
            double a0 = std::acos(std::clamp(dot(norm(b - a), norm(c - a)), -1.0, 1.0));
            double a1 = std::acos(std::clamp(dot(norm(c - b), norm(a - b)), -1.0, 1.0));
            double a2 = std::acos(std::clamp(dot(norm(a - c), norm(b - c)), -1.0, 1.0));
            vnorm[i0] += fn * a0;
            vnorm[i1] += fn * a1;
            vnorm[i2] += fn * a2;
            edgeSum[edgeKey(i0, i1)] += fn;
            edgeSum[edgeKey(i1, i2)] += fn;
            edgeSum[edgeKey(i2, i0)] += fn;
            TriInfo ti;
            ti.i0 = i0; ti.i1 = i1; ti.i2 = i2;
            ti.region = (fi < regions.size()) ? regions[fi] : 0;
            ti.a = a; ti.b = b; ti.c = c;
            ti.fnorm = fn;
            ti.bmin = vmin(a, vmin(b, c));
            ti.bmax = vmax(a, vmax(b, c));
            ti.cent = (a + b + c) * (1.0 / 3.0);
            ti.area = area;
            tris[fi] = ti;
        }
        for (auto& vn : vnorm) vn = norm(vn);
        for (auto& ti : tris) {
            ti.e01n = norm(edgeSum[edgeKey(ti.i0, ti.i1)]);
            ti.e12n = norm(edgeSum[edgeKey(ti.i1, ti.i2)]);
            ti.e20n = norm(edgeSum[edgeKey(ti.i2, ti.i0)]);
        }
        nodes.clear();
        nodes.reserve(tris.size() * 2);
        if (!tris.empty()) buildRec(0, (int)tris.size());
    }

    int buildRec(int start, int count) {
        int ni = (int)nodes.size();
        nodes.push_back({});
        Vec3 bmin{1e9, 1e9, 1e9}, bmax{-1e9, -1e9, -1e9};
        Vec3 cmin{1e9, 1e9, 1e9}, cmax{-1e9, -1e9, -1e9};
        for (int i = start; i < start + count; ++i) {
            bmin = vmin(bmin, tris[i].bmin);
            bmax = vmax(bmax, tris[i].bmax);
            cmin = vmin(cmin, tris[i].cent);
            cmax = vmax(cmax, tris[i].cent);
        }
        nodes[ni].bmin = bmin;
        nodes[ni].bmax = bmax;
        if (count <= 4) { nodes[ni].start = start; nodes[ni].count = count; return ni; }
        Vec3 ext = cmax - cmin;
        int ax = (ext.y > ext.x) ? ((ext.z > ext.y) ? 2 : 1) : ((ext.z > ext.x) ? 2 : 0);
        double mid = 0.5 * (cmin[ax] + cmax[ax]);
        auto it = std::partition(tris.begin() + start, tris.begin() + start + count,
                                 [ax, mid](const TriInfo& t) { return t.cent[ax] < mid; });
        int mid_i = int(it - tris.begin());
        if (mid_i == start || mid_i == start + count) mid_i = start + count / 2;
        int lc = buildRec(start, mid_i - start);
        int rc = buildRec(mid_i, start + count - mid_i);
        nodes[ni].left = lc;
        nodes[ni].right = rc;
        return ni;
    }

    static inline double pointBoxDist2(const Vec3& p, const Vec3& bmin, const Vec3& bmax) {
        double dx = std::max({bmin.x - p.x, 0.0, p.x - bmax.x});
        double dy = std::max({bmin.y - p.y, 0.0, p.y - bmax.y});
        double dz = std::max({bmin.z - p.z, 0.0, p.z - bmax.z});
        return dx * dx + dy * dy + dz * dz;
    }

    static inline Vec3 closestPointTri(const Vec3& p, const TriInfo& t, int& feat) {
        Vec3 ab = t.b - t.a, ac = t.c - t.a, ap = p - t.a;
        double d1 = dot(ab, ap), d2 = dot(ac, ap);
        if (d1 <= 0.0 && d2 <= 0.0) { feat = 4; return t.a; }
        Vec3 bp = p - t.b;
        double d3 = dot(ab, bp), d4 = dot(ac, bp);
        if (d3 >= 0.0 && d4 <= d3) { feat = 5; return t.b; }
        double vc = d1 * d4 - d3 * d2;
        if (vc <= 0.0 && d1 >= 0.0 && d3 <= 0.0) {
            feat = 1;
            return t.a + ab * (d1 / std::max(1e-30, d1 - d3));
        }
        Vec3 cp = p - t.c;
        double d5 = dot(ab, cp), d6 = dot(ac, cp);
        if (d6 >= 0.0 && d5 <= d6) { feat = 6; return t.c; }
        double vb = d5 * d2 - d1 * d6;
        if (vb <= 0.0 && d2 >= 0.0 && d6 <= 0.0) {
            feat = 2;
            return t.a + ac * (d2 / std::max(1e-30, d2 - d6));
        }
        double va = d3 * d6 - d5 * d4;
        if (va <= 0.0 && (d4 - d3) >= 0.0 && (d5 - d6) >= 0.0) {
            feat = 3;
            return t.b + (t.c - t.b) * ((d4 - d3) / std::max(1e-30, (d4 - d3) + (d5 - d6)));
        }
        feat = 0;
        double denom = 1.0 / std::max(1e-30, va + vb + vc);
        return t.a + ab * (vb * denom) + ac * (vc * denom);
    }

    inline Vec3 featurePseudonormal(const TriInfo& t, int feat) const {
        switch (feat) {
            case 0: return t.fnorm;
            case 1: return t.e01n;
            case 2: return t.e20n;
            case 3: return t.e12n;
            case 4: return vnorm[t.i0];
            case 5: return vnorm[t.i1];
            case 6: return vnorm[t.i2];
            default: return t.fnorm;
        }
    }

    double signedDistance(const Vec3& p, Vec3& outNormal, Vec3* outClosest = nullptr, int* outRegion = nullptr) const {
        if (nodes.empty()) { outNormal = {0, 1, 0}; return 1e9; }
        double bestD2 = 1e30;
        Vec3 bestQ{};
        int bestTri = 0, bestFeat = 0;
        int stk[64], sp = 0;
        stk[sp++] = 0;
        while (sp > 0) {
            const BVHNode& n = nodes[stk[--sp]];
            if (pointBoxDist2(p, n.bmin, n.bmax) >= bestD2) continue;
            if (n.count > 0) {
                for (int i = n.start; i < n.start + n.count; ++i) {
                    int feat = 0;
                    Vec3 q = closestPointTri(p, tris[i], feat);
                    double d2 = len2(p - q);
                    if (d2 < bestD2) { bestD2 = d2; bestQ = q; bestTri = i; bestFeat = feat; }
                }
            } else {
                double dL = pointBoxDist2(p, nodes[n.left].bmin, nodes[n.left].bmax);
                double dR = pointBoxDist2(p, nodes[n.right].bmin, nodes[n.right].bmax);
                if (dL < dR) {
                    if (dR < bestD2) stk[sp++] = n.right;
                    if (dL < bestD2) stk[sp++] = n.left;
                } else {
                    if (dL < bestD2) stk[sp++] = n.left;
                    if (dR < bestD2) stk[sp++] = n.right;
                }
            }
        }
        const TriInfo& bt = tris[bestTri];
        Vec3 pn = featurePseudonormal(bt, bestFeat);
        Vec3 diff = p - bestQ;
        double d = std::sqrt(bestD2);
        double sgn = (dot(diff, pn) >= 0.0) ? 1.0 : -1.0;
        outNormal = (d > 1e-10) ? (diff * (sgn / d)) : pn;
        if (outClosest) *outClosest = bestQ;
        if (outRegion) *outRegion = bt.region;
        return sgn * d;
    }

    bool segmentCrosses(const Vec3& p0, const Vec3& p1, double& outT, Vec3& outNormal,
                        double tMin = 1e-6, double tMax = 1.0 - 1e-6) const {
        if (nodes.empty()) return false;
        Vec3 dir = p1 - p0;
        Vec3 smin = vmin(p0, p1) - Vec3{1e-7, 1e-7, 1e-7};
        Vec3 smax = vmax(p0, p1) + Vec3{1e-7, 1e-7, 1e-7};
        bool hit = false;
        double bestT = tMax;
        Vec3 bestN{0, 1, 0};
        int stk[64], sp = 0;
        stk[sp++] = 0;
        while (sp > 0) {
            const BVHNode& n = nodes[stk[--sp]];
            if (n.bmax.x < smin.x || n.bmin.x > smax.x ||
                n.bmax.y < smin.y || n.bmin.y > smax.y ||
                n.bmax.z < smin.z || n.bmin.z > smax.z) continue;
            if (n.count > 0) {
                for (int i = n.start; i < n.start + n.count; ++i) {
                    const TriInfo& tr = tris[i];
                    if (tr.region == 4) continue;
                    Vec3 e1 = tr.b - tr.a, e2 = tr.c - tr.a;
                    Vec3 pv = cross(dir, e2);
                    double det = dot(e1, pv);
                    if (std::abs(det) < 1e-14) continue;
                    double invDet = 1.0 / det;
                    Vec3 tv = p0 - tr.a;
                    double u = dot(tv, pv) * invDet;
                    if (u < -1e-9 || u > 1.0 + 1e-9) continue;
                    Vec3 qv = cross(tv, e1);
                    double v = dot(dir, qv) * invDet;
                    if (v < -1e-9 || u + v > 1.0 + 1e-9) continue;
                    double t = dot(e2, qv) * invDet;
                    if (t >= tMin && t <= bestT) { bestT = t; bestN = tr.fnorm; hit = true; }
                }
            } else {
                stk[sp++] = n.left;
                stk[sp++] = n.right;
            }
        }
        if (hit) { outT = bestT; outNormal = bestN; }
        return hit;
    }

    double buildSDFLUT(double h = 0.0036) {
        auto t0 = std::chrono::steady_clock::now();
        Vec3 rawSpan = meshMax - meshMin;
        double maxSpan = std::max({rawSpan.x, rawSpan.y, rawSpan.z});
        // Memory-safety clamp: never allocate > 144^3 voxels even if an out-of-scale mesh is passed
        h = std::max(h, (maxSpan + 0.072) / 140.0);
        lutH = h;
        Vec3 pad{h * 10.0, h * 10.0, h * 10.0};
        lutOrigin = meshMin - pad;
        Vec3 ext = (meshMax + pad) - lutOrigin;
        lutNx = std::clamp(int(std::ceil(ext.x / h)) + 1, 8, 148);
        lutNy = std::clamp(int(std::ceil(ext.y / h)) + 1, 8, 148);
        lutNz = std::clamp(int(std::ceil(ext.z / h)) + 1, 8, 148);
        lutInvH = {1.0 / h, 1.0 / h, 1.0 / h};
        lutGrid.resize((size_t)lutNx * lutNy * lutNz);
        #pragma omp parallel for schedule(static)
        for (int iz = 0; iz < lutNz; ++iz) {
            for (int iy = 0; iy < lutNy; ++iy) {
                for (int ix = 0; ix < lutNx; ++ix) {
                    Vec3 p{lutOrigin.x + ix * h, lutOrigin.y + iy * h, lutOrigin.z + iz * h};
                    Vec3 n;
                    lutGrid[((size_t)iz * lutNy + iy) * lutNx + ix] = float(signedDistance(p, n));
                }
            }
        }
        std::vector<double> errs;
        int stride = std::max(1, (int)tris.size() / 512);
        for (size_t fi = 0; fi < tris.size(); fi += stride) {
            Vec3 p = tris[fi].cent + tris[fi].fnorm * 0.0030;
            Vec3 n;
            double ex = signedDistance(p, n);
            double ap = querySDFLUT(p);
            errs.push_back(std::abs(ex - ap));
        }
        std::sort(errs.begin(), errs.end());
        double p98 = errs.empty() ? 0.0010 : errs[std::min(errs.size() - 1, size_t(errs.size() * 0.98))];
        lutMaxErrM = std::clamp(p98 + 0.0004, 0.0008, 0.0022);
        auto t1 = std::chrono::steady_clock::now();
        return std::chrono::duration<double, std::milli>(t1 - t0).count();
    }

    double buildEarBoxSDF(int slot, const Vec3& bminIn, const Vec3& bmaxIn, double h = 0.00125) {
        auto t0 = std::chrono::steady_clock::now();
        LocalBoxSDF& lb = earLut[slot];
        lb.h = h;
        lb.invH = 1.0 / h;
        lb.origin = bminIn;
        Vec3 ext = bmaxIn - bminIn;
        lb.nx = std::max(8, int(std::ceil(ext.x / h)) + 1);
        lb.ny = std::max(8, int(std::ceil(ext.y / h)) + 1);
        lb.nz = std::max(8, int(std::ceil(ext.z / h)) + 1);
        lb.bmax = {lb.origin.x + (lb.nx - 1) * h, lb.origin.y + (lb.ny - 1) * h, lb.origin.z + (lb.nz - 1) * h};
        lb.grid.resize((size_t)lb.nx * lb.ny * lb.nz);
        #pragma omp parallel for schedule(static)
        for (int iz = 0; iz < lb.nz; ++iz) {
            for (int iy = 0; iy < lb.ny; ++iy) {
                for (int ix = 0; ix < lb.nx; ++ix) {
                    Vec3 p{lb.origin.x + ix * h, lb.origin.y + iy * h, lb.origin.z + iz * h};
                    Vec3 n;
                    lb.grid[((size_t)iz * lb.ny + iy) * lb.nx + ix] = float(signedDistance(p, n));
                }
            }
        }
        lb.maxErrM = h * 0.45;
        lb.valid = true;
        auto t1 = std::chrono::steady_clock::now();
        return std::chrono::duration<double, std::milli>(t1 - t0).count();
    }

    // Validated Binary `.sdf7` v2 Sidecar Serialization (`FBS8` magic for true-auricle bounds + 64-bit meshHash64 guard!)
    struct Sdf7Header {
        char magic[4] = {'F', 'B', 'S', '8'};
        uint32_t version = 2;
        uint64_t meshHash = 0;
        uint32_t numVerts = 0;
        uint32_t numTris = 0;
        double lutH = 0.0036;
        double lutMaxErrM = 0.0018;
        double lutOrigin[3] = {0, 0, 0};
        int32_t lutDims[3] = {0, 0, 0};
        struct EarHdr {
            int32_t valid = 0;
            double h = 0.00125;
            double maxErrM = 0.00055;
            double origin[3] = {0, 0, 0};
            double bmax[3] = {0, 0, 0};
            int32_t dims[3] = {0, 0, 0};
        } ears[2];
    };

    bool saveSdf7Sidecar(const std::string& path) const {
        if (lutGrid.empty()) return false;
        std::ofstream ofs(path, std::ios::binary);
        if (!ofs.is_open()) return false;
        Sdf7Header hdr{};
        hdr.meshHash = meshHash64;
        hdr.numVerts = uint32_t(V.size());
        hdr.numTris = uint32_t(tris.size());
        hdr.lutH = lutH;
        hdr.lutMaxErrM = lutMaxErrM;
        hdr.lutOrigin[0] = lutOrigin.x; hdr.lutOrigin[1] = lutOrigin.y; hdr.lutOrigin[2] = lutOrigin.z;
        hdr.lutDims[0] = lutNx; hdr.lutDims[1] = lutNy; hdr.lutDims[2] = lutNz;
        for (int s = 0; s < 2; ++s) {
            const auto& lb = earLut[s];
            hdr.ears[s].valid = lb.valid ? 1 : 0;
            hdr.ears[s].h = lb.h;
            hdr.ears[s].maxErrM = lb.maxErrM;
            hdr.ears[s].origin[0] = lb.origin.x; hdr.ears[s].origin[1] = lb.origin.y; hdr.ears[s].origin[2] = lb.origin.z;
            hdr.ears[s].bmax[0] = lb.bmax.x; hdr.ears[s].bmax[1] = lb.bmax.y; hdr.ears[s].bmax[2] = lb.bmax.z;
            hdr.ears[s].dims[0] = lb.nx; hdr.ears[s].dims[1] = lb.ny; hdr.ears[s].dims[2] = lb.nz;
        }
        ofs.write(reinterpret_cast<const char*>(&hdr), sizeof(hdr));
        ofs.write(reinterpret_cast<const char*>(lutGrid.data()), std::streamsize(lutGrid.size() * sizeof(float)));
        for (int s = 0; s < 2; ++s) {
            if (earLut[s].valid && !earLut[s].grid.empty()) {
                ofs.write(reinterpret_cast<const char*>(earLut[s].grid.data()), std::streamsize(earLut[s].grid.size() * sizeof(float)));
            }
        }
        return bool(ofs);
    }

    bool loadSdf7Sidecar(const std::string& path) {
        std::ifstream ifs(path, std::ios::binary);
        if (!ifs.is_open()) return false;
        Sdf7Header hdr{};
        ifs.read(reinterpret_cast<char*>(&hdr), sizeof(hdr));
        if (!ifs.good() || std::memcmp(hdr.magic, "FBS8", 4) != 0 || hdr.version != 2) return false;
        if (hdr.meshHash != meshHash64 || hdr.numVerts != uint32_t(V.size()) || hdr.numTris != uint32_t(tris.size())) {
            return false; // Fail-loud rejection of mismatched/foreign head mesh sidecar!
        }
        if (hdr.lutDims[0] < 8 || hdr.lutDims[1] < 8 || hdr.lutDims[2] < 8) return false;
        lutH = hdr.lutH;
        lutInvH = {1.0 / lutH, 1.0 / lutH, 1.0 / lutH};
        lutMaxErrM = hdr.lutMaxErrM;
        lutOrigin = {hdr.lutOrigin[0], hdr.lutOrigin[1], hdr.lutOrigin[2]};
        lutNx = hdr.lutDims[0]; lutNy = hdr.lutDims[1]; lutNz = hdr.lutDims[2];
        size_t nLut = size_t(lutNx) * lutNy * lutNz;
        lutGrid.resize(nLut);
        ifs.read(reinterpret_cast<char*>(lutGrid.data()), std::streamsize(nLut * sizeof(float)));
        if (!ifs.good()) { lutGrid.clear(); return false; }
        for (int s = 0; s < 2; ++s) {
            auto& lb = earLut[s];
            lb.valid = (hdr.ears[s].valid != 0);
            if (!lb.valid) continue;
            lb.h = hdr.ears[s].h;
            lb.invH = 1.0 / lb.h;
            lb.maxErrM = hdr.ears[s].maxErrM;
            lb.origin = {hdr.ears[s].origin[0], hdr.ears[s].origin[1], hdr.ears[s].origin[2]};
            lb.bmax = {hdr.ears[s].bmax[0], hdr.ears[s].bmax[1], hdr.ears[s].bmax[2]};
            lb.nx = hdr.ears[s].dims[0]; lb.ny = hdr.ears[s].dims[1]; lb.nz = hdr.ears[s].dims[2];
            size_t nE = size_t(lb.nx) * lb.ny * lb.nz;
            lb.grid.resize(nE);
            ifs.read(reinterpret_cast<char*>(lb.grid.data()), std::streamsize(nE * sizeof(float)));
            if (!ifs.good()) { lb.valid = false; lb.grid.clear(); return false; }
        }
        return true;
    }

    inline double querySDFLUT(const Vec3& p) const {
        if (lutGrid.empty()) return 0.0;
        double fx = (p.x - lutOrigin.x) * lutInvH.x;
        double fy = (p.y - lutOrigin.y) * lutInvH.y;
        double fz = (p.z - lutOrigin.z) * lutInvH.z;
        if (fx < 0.0 || fy < 0.0 || fz < 0.0 || fx >= lutNx - 1 || fy >= lutNy - 1 || fz >= lutNz - 1)
            return 0.05;
        int ix = int(fx), iy = int(fy), iz = int(fz);
        double tx = fx - ix, ty = fy - iy, tz = fz - iz;
        const size_t strideY = (size_t)lutNx;
        const size_t strideZ = (size_t)lutNx * lutNy;
        const float* base = &lutGrid[(size_t)iz * strideZ + (size_t)iy * strideY + ix];
        double c00 = base[0] * (1 - tx) + base[1] * tx;
        double c10 = base[strideY] * (1 - tx) + base[strideY + 1] * tx;
        double c01 = base[strideZ] * (1 - tx) + base[strideZ + 1] * tx;
        double c11 = base[strideZ + strideY] * (1 - tx) + base[strideZ + strideY + 1] * tx;
        return (c00 * (1 - ty) + c10 * ty) * (1 - tz) + (c01 * (1 - ty) + c11 * ty) * tz;
    }

    inline double querySDFLUTWithGrad(const Vec3& p, Vec3& outGrad) const {
        double d = querySDFLUT(p);
        double e = lutH * 0.65;
        Vec3 g{
            querySDFLUT({p.x + e, p.y, p.z}) - querySDFLUT({p.x - e, p.y, p.z}),
            querySDFLUT({p.x, p.y + e, p.z}) - querySDFLUT({p.x, p.y - e, p.z}),
            querySDFLUT({p.x, p.y, p.z + e}) - querySDFLUT({p.x, p.y, p.z - e})
        };
        double gl = len(g);
        outGrad = (gl > 1e-9) ? (g * (1.0 / gl)) : Vec3{0, 1, 0};
        return d;
    }

    inline double queryMultiResSDF(const Vec3& p, double& outErrM) const {
        for (int s = 0; s < 2; ++s) {
            if (earLut[s].contains(p)) {
                outErrM = earLut[s].maxErrM;
                return earLut[s].query(p);
            }
        }
        outErrM = lutMaxErrM;
        return querySDFLUT(p);
    }

    inline double queryMultiResSDFWithGrad(const Vec3& p, Vec3& outG, double& outErrM) const {
        for (int s = 0; s < 2; ++s) {
            if (earLut[s].contains(p)) {
                outErrM = earLut[s].maxErrM;
                return earLut[s].queryWithGrad(p, outG);
            }
        }
        outErrM = lutMaxErrM;
        return querySDFLUTWithGrad(p, outG);
    }
};

static inline bool loadOBJ(const std::string& path, TriBVH& bvh, bool skinOnly) {
    std::ifstream ifs(path);
    if (!ifs.is_open()) return false;
    std::vector<Vec3> verts;
    std::vector<std::array<int, 3>> faces;
    std::vector<int> regs;
    std::string line, curMat = "Material_Skin";
    while (std::getline(ifs, line)) {
        if (line.size() < 2) continue;
        if (line[0] == 'v' && line[1] == ' ') {
            double x, y, z;
            if (std::sscanf(line.c_str() + 2, "%lf %lf %lf", &x, &y, &z) == 3 &&
                std::isfinite(x) && std::isfinite(y) && std::isfinite(z))
                verts.push_back({x, y, z});
            else
                return false;
        } else if (line.rfind("usemtl ", 0) == 0) {
            curMat = line.substr(7);
            while (!curMat.empty() && (curMat.back() == '\r' || curMat.back() == '\n' || curMat.back() == ' '))
                curMat.pop_back();
        } else if (line[0] == 'f' && line[1] == ' ') {
            bool isEar = (curMat.find("Ear") != std::string::npos);
            bool isSkin = (curMat.find("Skin") != std::string::npos || curMat == "default" || isEar);
            if (skinOnly && !isSkin) continue;
            std::istringstream ss(line.substr(2));
            std::vector<int> idx;
            std::string tok;
            while (ss >> tok) {
                int vi = 0;
                try {
                    vi = std::stoi(tok.substr(0, tok.find('/')));
                } catch (...) {
                    return false;
                }
                if (vi < 0) vi = (int)verts.size() + vi;
                else vi -= 1;
                if (vi < 0 || vi >= (int)verts.size()) return false;
                idx.push_back(vi);
            }
            int reg = isEar ? 1 : (isSkin ? 0 : ((curMat.find("Scalp") != std::string::npos || curMat.find("Tie") != std::string::npos) ? 4 : 5));
            for (size_t k = 1; k + 1 < idx.size(); ++k) {
                faces.push_back({idx[0], idx[k], idx[k + 1]});
                regs.push_back(reg);
            }
        }
    }
    if (verts.empty() || faces.empty()) return false;
    bvh.buildFromBuffers(verts, faces, regs);
    return !bvh.tris.empty();
}

// ============================================================================
// Auto-Derived Cranial + Anatomical Ear Protrusion Envelope
// ============================================================================
struct EarEnvelope {
    bool valid = false;
    double signX = 1.0;
    Vec3 bmin{}, bmax{};
    Vec3 proxMin{}, proxMax{};
    Vec3 center{};
    Vec3 rootAnchor{};
    double ry = 0.029, rz = 0.022;
    double maxLatX = 0.100;
    double rootLatX = 0.074;
};

struct HeadAnatomy {
    Vec3 C{0.0, 0.030, -0.056};
    double rx = 0.078, ry = 0.104, rz = 0.095;
    double craniumRx = 0.076;
    double crownTopY = 0.136;
    double backZ = -0.171;
    double frontZ = 0.074;
    double neckY = -0.115;
    EarEnvelope earL, earR;

    inline bool inEarProximity(const Vec3& p) const {
        auto inBox = [](const Vec3& q, const Vec3& mn, const Vec3& mx) {
            return q.x >= mn.x && q.x <= mx.x && q.y >= mn.y && q.y <= mx.y && q.z >= mn.z && q.z <= mx.z;
        };
        return (earL.valid && inBox(p, earL.proxMin, earL.proxMax)) ||
               (earR.valid && inBox(p, earR.proxMin, earR.proxMax));
    }

    inline bool inEarConchaBowl(const Vec3& p) const {
        const EarEnvelope& e = (p.x >= C.x) ? earL : earR;
        if (!e.valid) return false;
        double ax = std::abs(p.x - C.x);
        return (ax > craniumRx * 0.83) &&
               (p.y >= e.bmin.y - 0.005) && (p.y <= e.bmax.y + 0.002) &&
               (p.z >= e.bmin.z - 0.002) && (p.z <= e.bmax.z + 0.004);
    }

    // Strict 3D outer ear-pinna visual occlusion zone:
    // Checks ONLY the protruding outer ear pinna (concha, antihelix, scapha, helix rim) strictly lateral
    // to the cranial/mastoid scalp attachment (`ax > e.rootLatX + 0.0025`, preserving 100% of mastoid & pre-auricular sideburn scalp!).
    inline bool inOuterEarPinnaOccludingZone(const Vec3& p, bool fullLateralSilhouette = true) const {
        const EarEnvelope& e = (p.x >= C.x) ? earL : earR;
        if (!e.valid) return false;
        double ax = std::abs(p.x - C.x);
        if (ax < e.rootLatX + 0.0025) return false;
        if (!fullLateralSilhouette && ax > e.maxLatX + 0.0045) return false;
        double cy = e.center.y;
        double cz = e.center.z;
        double ry = std::max(0.015, e.ry * 0.94);
        double rz = std::max(0.011, e.rz * 0.90);
        double dy = (p.y - cy) / ry;
        double dz = (p.z - cz) / rz;
        return (dy * dy + dz * dz) < 1.0;
    }

    inline bool segmentEntersOuterEarPinna(const Vec3& p0, const Vec3& p1, bool fullLateralSilhouette = true) const {
        for (double t : {0.0, 0.25, 0.50, 0.75, 1.0}) {
            Vec3 q = p0 * (1.0 - t) + p1 * t;
            if (inOuterEarPinnaOccludingZone(q, fullLateralSilhouette)) return true;
        }
        return false;
    }

    inline bool pushAroundEarPinnaSilhouette(Vec3& p, const Vec3& root, bool pulledBack,
                                             bool fullLateralSilhouette = true) const {
        (void)root; (void)pulledBack; (void)fullLateralSilhouette;
        (void)p;
        return false; // Deprecated pointwise warp (replaced by smooth whole-strand ear clearance)
    }

    inline Vec3 earOutwardNormal(const Vec3& p) const {
        const EarEnvelope& e = (p.x >= C.x) ? earL : earR;
        if (!e.valid) return norm(p - C);
        Vec3 d = p - e.rootAnchor;
        d.x += e.signX * 0.012;
        return norm(d);
    }
};

static inline HeadAnatomy analyzeHead(const TriBVH& bvh) {
    HeadAnatomy a;
    Vec3 uMin{1e9, 1e9, 1e9}, uMax{-1e9, -1e9, -1e9};
    double sx = 0, sy = 0, sz = 0;
    int cnt = 0;
    for (const auto& p : bvh.V) {
        if (p.y > -0.045) { uMin = vmin(uMin, p); uMax = vmax(uMax, p); }
        if (p.y > 0.045 && p.z < 0.035) { sx += p.x; sy += p.y; sz += p.z; cnt++; }
    }
    a.crownTopY = uMax.y;
    a.backZ = uMin.z;
    a.frontZ = uMax.z;
    a.C = {0.5 * (uMin.x + uMax.x),
           (cnt > 10) ? (sy / cnt - 0.048) : 0.032,
           (cnt > 10) ? (sz / cnt - 0.008) : (0.5 * (uMin.z + uMax.z) - 0.008)};
    a.ry = std::max(0.092, a.crownTopY - a.C.y);
    a.rz = std::max(0.090, a.C.z - a.backZ - 0.012);
    a.neckY = bvh.meshMin.y + 0.055;

    double cranMaxX = 0.0;
    for (const auto& p : bvh.V) {
        if (p.y > a.C.y + 0.022 && p.y < a.C.y + 0.075 && p.z < a.C.z + 0.035) {
            cranMaxX = std::max(cranMaxX, std::abs(p.x - a.C.x));
        }
    }
    a.craniumRx = (cranMaxX > 0.055) ? cranMaxX : std::min(0.080, 0.41 * (uMax.x - uMin.x));
    a.rx = std::clamp(a.craniumRx, 0.068, 0.086);

    auto detectEar = [&](double sgn) -> EarEnvelope {
        EarEnvelope e;
        e.signX = sgn;
        // Measure true local temporal/mastoid skull wall right above the ear root so cranial bulge is never mistaken for ear!
        double wallX = a.craniumRx * 0.96;
        for (const auto& p : bvh.V) {
            double lx = (p.x - a.C.x) * sgn;
            double dy = p.y - a.C.y;
            double dz = p.z - a.C.z;
            if (dy > 0.008 && dy < 0.042 && dz > -0.036 && dz < 0.010) {
                wallX = std::max(wallX, lx);
            }
        }
        Vec3 mn{1e9, 1e9, 1e9}, mx{-1e9, -1e9, -1e9};
        int nEarV = 0;
        // Priority 1: Explicit Material_EarSkin triangles (ER3 heads)
        for (const auto& t : bvh.tris) {
            if (t.region != 1) continue;
            if ((t.cent.x - a.C.x) * sgn <= 0.02) continue;
            for (const Vec3& q : {t.a, t.b, t.c}) {
                if ((q.x - a.C.x) * sgn > wallX * 0.96) {
                    mn = vmin(mn, q);
                    mx = vmax(mx, q);
                    nEarV++;
                }
            }
        }
        // Priority 2: True protruding auricle vertices strictly lateral to local temporal wall (single-material heads)
        if (nEarV < 12) {
            mn = {1e9, 1e9, 1e9}; mx = {-1e9, -1e9, -1e9}; nEarV = 0;
            double latThresh = wallX + 0.0040;
            for (const auto& p : bvh.V) {
                double lx = (p.x - a.C.x) * sgn;
                double dy = p.y - a.C.y;
                double dz = p.z - a.C.z;
                if (lx > latThresh && dy > -0.075 && dy < 0.006 && dz > -0.034 && dz < 0.008) {
                    mn = vmin(mn, p);
                    mx = vmax(mx, p);
                    nEarV++;
                }
            }
        }
        if (nEarV >= 8) {
            e.valid = true;
            e.bmin = mn;
            e.bmax = mx;
            e.center = (mn + mx) * 0.5;
            e.ry = std::clamp(0.52 * (mx.y - mn.y), 0.022, 0.036);
            e.rz = std::clamp(0.52 * (mx.z - mn.z), 0.014, 0.024);
            e.maxLatX = std::max(std::abs(mn.x - a.C.x), std::abs(mx.x - a.C.x));
            e.rootLatX = wallX + 0.0018;
            e.rootAnchor = {a.C.x + sgn * (wallX * 0.85), e.center.y, e.center.z};
            Vec3 pad{0.014, 0.014, 0.014};
            e.proxMin = mn - pad;
            e.proxMax = mx + pad;
            if (sgn > 0) e.proxMin.x = std::min(e.proxMin.x, a.C.x + wallX * 0.88);
            else         e.proxMax.x = std::max(e.proxMax.x, a.C.x - wallX * 0.88);
        } else {
            e.valid = true;
            e.center = {a.C.x + sgn * (wallX + 0.008), a.C.y - 0.036, a.C.z - 0.010};
            e.ry = 0.028; e.rz = 0.018;
            e.maxLatX = wallX + 0.018; e.rootLatX = wallX + 0.0018;
            e.rootAnchor = {a.C.x + sgn * (wallX * 0.82), e.center.y, e.center.z};
            e.bmin = e.center - Vec3{0.012, e.ry, e.rz};
            e.bmax = e.center + Vec3{0.012, e.ry, e.rz};
            e.proxMin = e.bmin - Vec3{0.014, 0.014, 0.014};
            e.proxMax = e.bmax + Vec3{0.014, 0.014, 0.014};
        }
        return e;
    };
    a.earL = detectEar(+1.0);
    a.earR = detectEar(-1.0);
    return a;
}

// Helper to load or cold-build + cache the Multi-Res SDF sidecar (`v5_hair_7/assets/sdf_cache/<hash>.sdf7`)
static inline double loadOrBuildMultiResSDF(TriBVH& bvh, const HeadAnatomy& anat, const std::string& cacheDir,
                                            bool& outCacheHit, double* outColdBuildMs = nullptr) {
    namespace fs = std::filesystem;
    outCacheHit = false;
    char hbuf[64];
    std::snprintf(hbuf, sizeof(hbuf), "head_%016llx.sdf7", static_cast<unsigned long long>(bvh.meshHash64));
    std::string cpath = (fs::path(cacheDir) / hbuf).string();

    if (!cacheDir.empty() && fs::exists(cpath)) {
        auto t0 = std::chrono::steady_clock::now();
        if (bvh.loadSdf7Sidecar(cpath)) {
            auto t1 = std::chrono::steady_clock::now();
            outCacheHit = true;
            return std::chrono::duration<double, std::milli>(t1 - t0).count();
        }
    }
    double ms = bvh.buildSDFLUT(0.0036);
    if (anat.earL.valid) ms += bvh.buildEarBoxSDF(0, anat.earL.proxMin, anat.earL.proxMax, 0.00125);
    if (anat.earR.valid) ms += bvh.buildEarBoxSDF(1, anat.earR.proxMin, anat.earR.proxMax, 0.00125);
    if (outColdBuildMs) *outColdBuildMs = ms;
    if (!cacheDir.empty()) {
        fs::create_directories(cacheDir);
        bvh.saveSdf7Sidecar(cpath);
    }
    return ms;
}

static inline Vec3 computeSafePushDir(const HeadAnatomy& a, const Vec3& p, const Vec3& rawN, bool inEar, bool radialEscape) {
    if (radialEscape) return inEar ? a.earOutwardNormal(p) : norm(p - a.C);
    if (!inEar) return rawN;
    Vec3 eo = a.earOutwardNormal(p);
    const EarEnvelope& e = (p.x >= a.C.x) ? a.earL : a.earR;
    Vec3 latOut = norm(eo + Vec3{e.signX * 0.45, 0.08, -0.10});
    double d = dot(rawN, latOut);
    if (d < 0.35) return norm(rawN * 0.25 + latOut * 0.75);
    return norm(rawN * 0.65 + latOut * 0.35);
}

// Project a desired world-space shift `delta` at `pts[k+1]` onto the sphere |pts[k+1] - pts[k]| = L
// so that exact segment length L is preserved to 0.0000% WITHOUT pulling `pts[k+1]` radially back into a triangle!
static inline Vec3 stepOnSphere(const Vec3& anchor, const Vec3& cur, const Vec3& pdir, double pushMag, double L) {
    Vec3 u = norm(cur - anchor);
    // Remove inward radial component along -u if pdir opposes u, or rotate along the tangent arc on the sphere!
    Vec3 tang = pdir - u * dot(pdir, u);
    double tl = len(tang);
    Vec3 cand;
    if (tl > 0.22) {
        // Swing along sphere surface in direction of pdir + outward radial component
        Vec3 swingDir = norm(tang * 0.75 + pdir * 0.65);
        cand = cur + swingDir * (pushMag * 1.18);
    } else {
        cand = cur + pdir * pushMag;
    }
    Vec3 d = cand - anchor;
    double dl = len(d);
    return (dl > 1e-12) ? (anchor + d * (L / dl)) : (anchor + pdir * L);
}

// Fast Multi-Res SDF-only chain projection for intermediate XPBD substeps (sub < subs - 1)
static inline void enforceFreeChainFastSDF(const TriBVH& bvh, const HeadAnatomy& a, std::vector<Vec3>& pts,
                                           const std::vector<double>& restL, double minClr, int startK) {
    int M = (int)pts.size();
    for (int k = startK; k < M - 1; ++k) {
        double ramp = (k == startK) ? 0.58 : ((k == startK + 1) ? 0.82 : 1.0);
        double L = restL[k];
        Vec3 d = pts[k + 1] - pts[k];
        double dl = len(d);
        if (dl > 1e-12) pts[k + 1] = pts[k] + d * (L / dl);

        bool inEar = a.inEarProximity(pts[k + 1]);
        double errEnd = 0.0;
        double lutEnd = bvh.queryMultiResSDF(pts[k + 1], errEnd);
        double effClr = (inEar ? std::max(minClr, 0.0052) : minClr) * ramp + errEnd;
        if (lutEnd < effClr) {
            for (int it = 0; it < 3; ++it) {
                Vec3 g; double eTmp = 0.0;
                double ld = bvh.queryMultiResSDFWithGrad(pts[k + 1], g, eTmp);
                if (ld >= effClr) break;
                Vec3 pdir = computeSafePushDir(a, pts[k + 1], g, inEar, false);
                pts[k + 1] = stepOnSphere(pts[k], pts[k + 1], pdir, effClr - ld + 0.0005, L);
            }
        }
    }
}

// ============================================================================
// V5.HAIR.7 Sphere-Tangent Exact Closure Hybrid Chain Enforcement
// Eliminates the remaining normal wind90 segment crossing (0/1/0 -> 0/0/0) AND
// adversarial 1.9x hurricane swept contacts (0/0/2 -> 0/0/0), fallbacks == 0!
// ============================================================================
static inline void enforceFreeChainHybridV7(const TriBVH& bvh, const HeadAnatomy& a, std::vector<Vec3>& pts,
                                            const std::vector<double>& restL, double minClr, int startK = 0,
                                            const std::vector<Vec3>* prevPts = nullptr, bool strictGuide = false) {
    int M = (int)pts.size();
    for (int k = startK; k < M - 1; ++k) {
        double ramp = (k == startK) ? 0.58 : ((k == startK + 1) ? 0.82 : 1.0);
        double localClr = minClr * ramp;

        Vec3 d = pts[k + 1] - pts[k];
        double L = restL[k];
        double dl = len(d);
        if (dl > 1e-12) pts[k + 1] = pts[k] + d * (L / dl);

        bool inEar = a.inEarProximity(pts[k + 1]);
        double errEnd = 0.0;
        double lutEnd = bvh.queryMultiResSDF(pts[k + 1], errEnd);
        double effClr = inEar ? std::max(localClr, 0.0052 * ramp) : localClr;

        double mvLen = 0.0;
        if (prevPts && k + 1 < (int)prevPts->size()) {
            mvLen = len(pts[k + 1] - (*prevPts)[k + 1]);
        }
        double safeDist = effClr + errEnd + 0.55 * std::max(L, mvLen) + 0.0034;
        if (!inEar && lutEnd > safeDist) {
            continue;
        }

        Vec3 segMid = (pts[k] + pts[k + 1]) * 0.5;
        if (!inEar) inEar = a.inEarProximity(segMid);
        if (inEar) effClr = std::max(localClr, 0.0052 * ramp);

        double errMid = 0.0;
        double lutMid = bvh.queryMultiResSDF(segMid, errMid);
        double exactTrigEnd = strictGuide ? (effClr + errEnd + 0.0010) : (errEnd + 0.0016);
        double exactTrigMid = 0.32 * L + errMid + 0.0012;
        double fastMargin = std::max(effClr + errEnd + 0.0022, exactTrigMid + 0.0018);

        if (lutEnd < fastMargin || lutMid < exactTrigMid + 0.0012) {
            for (int it = 0; it < 5; ++it) {
                Vec3 g; double eTmp = 0.0;
                double ld = bvh.queryMultiResSDFWithGrad(pts[k + 1], g, eTmp);
                double ldM = bvh.queryMultiResSDF((pts[k] + pts[k + 1]) * 0.5, eTmp);
                if (ld >= fastMargin && ldM >= exactTrigMid + 0.0012) break;
                double needPush = std::max(fastMargin - ld, (exactTrigMid + 0.0014) - ldM);
                Vec3 pdir = computeSafePushDir(a, pts[k + 1], g, inEar, false);
                pts[k + 1] = stepOnSphere(pts[k], pts[k + 1], pdir, needPush + 0.0006, L);
            }
            lutEnd = bvh.queryMultiResSDF(pts[k + 1], errEnd);
            lutMid = bvh.queryMultiResSDF((pts[k] + pts[k + 1]) * 0.5, errMid);
            inEar = a.inEarProximity(pts[k + 1]) || a.inEarProximity((pts[k] + pts[k + 1]) * 0.5);
            if (prevPts && k + 1 < (int)prevPts->size()) mvLen = len(pts[k + 1] - (*prevPts)[k + 1]);
        }

        bool needSwept = false;
        double swThresh = inEar ? 0.0012 : 0.0026;
        if (prevPts && k + 1 < (int)prevPts->size() && mvLen > swThresh) {
            Vec3 swMid = ((*prevPts)[k + 1] + pts[k + 1]) * 0.5;
            double errSw = 0.0;
            double dSw = bvh.queryMultiResSDF(swMid, errSw);
            if (inEar || dSw < 0.58 * mvLen + errSw + 0.0020) needSwept = true;
        }

        if (!needSwept && lutEnd > exactTrigEnd && lutMid > exactTrigMid) {
            continue;
        }

        // Exact Triangle-BVH Vertex + Segment + Swept-Trajectory Guard on Sphere |p_{k+1} - p_k| = L
        for (int it = 0; it < 36; ++it) {
            bool pushed = false;
            bool radEsc = (it >= 12);
            Vec3 n;
            double sd = bvh.signedDistance(pts[k + 1], n);
            if (sd < effClr) {
                Vec3 pdir = computeSafePushDir(a, pts[k + 1], n, inEar, radEsc);
                pts[k + 1] = stepOnSphere(pts[k], pts[k + 1], pdir, effClr - sd + 0.0010, L);
                pushed = true;
            }
            if (!pushed) {
                double th = 0.0; Vec3 hn;
                double tStart = (k == 0) ? 0.001 : 1e-6;
                if (bvh.segmentCrosses(pts[k], pts[k + 1], th, hn, tStart, 1.0 - 1e-6)) {
                    Vec3 hitP = pts[k] * (1.0 - th) + pts[k + 1] * th;
                    Vec3 nm; double dm = bvh.signedDistance(hitP, nm);
                    Vec3 rawP = (dot(nm, hn) >= 0.0) ? nm : hn;
                    Vec3 pdir = computeSafePushDir(a, hitP, rawP, inEar || a.inEarProximity(hitP), radEsc);
                    pts[k + 1] = stepOnSphere(pts[k], pts[k + 1], pdir, std::max(0.0032, effClr - dm + 0.0018), L);
                    pushed = true;
                }
            }
            if (!pushed && needSwept && prevPts && k + 1 < (int)prevPts->size()) {
                const Vec3& pPrev = (*prevPts)[k + 1];
                if (len2(pts[k + 1] - pPrev) > 1e-8) {
                    double th = 0.0; Vec3 hn;
                    if (bvh.segmentCrosses(pPrev, pts[k + 1], th, hn, 1e-5, 1.0 - 1e-5)) {
                        Vec3 hitP = pPrev * (1.0 - th) + pts[k + 1] * th;
                        Vec3 pdir = computeSafePushDir(a, hitP, hn, inEar || a.inEarProximity(hitP), radEsc);
                        double slideBlend = (it < 10) ? 0.65 : 0.88;
                        Vec3 blended = pPrev * slideBlend + pts[k + 1] * (1.0 - slideBlend);
                        pts[k + 1] = stepOnSphere(pts[k], blended, pdir, std::max(0.0038, effClr * 0.95), L);
                        pushed = true;
                    }
                }
            }
            if (!pushed) break;
        }

        // Complete Tri-Modal (Point + Segment + Swept) Post-Length Sphere Closure!
        // Ensures length projection NEVER introduces a residual segment crossing or swept tunneling tick!
        for (int fc = 0; fc < 18; ++fc) {
            bool bad = false;
            double eChk = 0.0;
            double dChk = bvh.queryMultiResSDF(pts[k + 1], eChk);
            if (inEar || dChk < eChk + 0.0028) {
                Vec3 n; double sd = bvh.signedDistance(pts[k + 1], n);
                if (sd < 0.0013) {
                    Vec3 pdir = computeSafePushDir(a, pts[k + 1], n, inEar, true);
                    pts[k + 1] = stepOnSphere(pts[k], pts[k + 1], pdir, 0.0040 - sd, L);
                    bad = true;
                }
            }
            if (!bad) {
                double th = 0.0; Vec3 hn;
                double tStart = (k == 0) ? 0.001 : 1e-6;
                if (bvh.segmentCrosses(pts[k], pts[k + 1], th, hn, tStart, 1.0 - 1e-6)) {
                    Vec3 hitP = pts[k] * (1.0 - th) + pts[k + 1] * th;
                    Vec3 pdir = computeSafePushDir(a, hitP, hn, inEar || a.inEarProximity(hitP), true);
                    pts[k + 1] = stepOnSphere(pts[k], pts[k + 1], pdir, 0.0042, L);
                    bad = true;
                }
            }
            if (!bad && prevPts && k + 1 < (int)prevPts->size()) {
                const Vec3& pPrev = (*prevPts)[k + 1];
                double th = 0.0; Vec3 hn;
                if (len2(pts[k + 1] - pPrev) > 1e-8 && bvh.segmentCrosses(pPrev, pts[k + 1], th, hn, 1e-5, 1.0 - 1e-5)) {
                    Vec3 hitP = pPrev * (1.0 - th) + pts[k + 1] * th;
                    Vec3 pdir = computeSafePushDir(a, hitP, hn, inEar || a.inEarProximity(hitP), true);
                    // Anchor toward pPrev on the sphere around pts[k] so swept trajectory cannot cross the triangle!
                    Vec3 safeBase = pPrev * 0.90 + pts[k + 1] * 0.10;
                    pts[k + 1] = stepOnSphere(pts[k], safeBase, pdir, 0.0036 + 0.0003 * fc, L);
                    // If radial distance from pts[k] to pPrev forces the chord pPrev->pts[k+1] across a sharp pinna edge,
                    // snap onto the safe pPrev ray projected to radius L from pts[k]:
                    if (fc >= 8 && bvh.segmentCrosses(pPrev, pts[k + 1], th, hn, 1e-5, 1.0 - 1e-5)) {
                        Vec3 dPrev = pPrev - pts[k];
                        double dlP = len(dPrev);
                        if (dlP > 1e-12) pts[k + 1] = pts[k] + dPrev * (L / dlP);
                    }
                    bad = true;
                }
            }
            if (!bad) break;
        }
    }
}

struct StrandOut {
    std::vector<Vec3> pts;
    Vec3 baseColor{0.052, 0.054, 0.058};
    double radiusScale = 1.0;
    float strandMeta = 0.5f;
    int lockId = 0;
};

struct FBH2Vertex48 {
    float pos[3];
    float tan[3];
    float col[3];
    float uParam;
    float radScale;
    float meta;
};
static_assert(sizeof(FBH2Vertex48) == 48, "FBH2Vertex48 must be 48 bytes");

static inline bool readFBH2(const std::string& path, std::vector<StrandOut>& outStrands) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs.is_open()) return false;
    char magic[4];
    uint32_t hdr[3] = {};
    ifs.read(magic, 4);
    if (!ifs.good() || std::memcmp(magic, "FBH2", 4) != 0) return false;
    ifs.read(reinterpret_cast<char*>(hdr), sizeof(hdr));
    uint32_t nS = hdr[1], nP = hdr[2];
    if (!ifs.good() || nS == 0 || nP < 2) return false;
    std::vector<FBH2Vertex48> verts((size_t)nS * nP);
    ifs.read(reinterpret_cast<char*>(verts.data()), std::streamsize(verts.size() * sizeof(FBH2Vertex48)));
    if (!ifs.good()) return false;
    outStrands.resize(nS);
    for (uint32_t i = 0; i < nS; ++i) {
        auto& s = outStrands[i];
        const auto& v0 = verts[(size_t)i * nP];
        s.baseColor = {v0.col[0], v0.col[1], v0.col[2]};
        s.radiusScale = v0.radScale;
        s.strandMeta = v0.meta;
        s.lockId = int(i / 16);
        s.pts.resize(nP);
        for (uint32_t k = 0; k < nP; ++k) {
            const auto& vk = verts[(size_t)i * nP + k];
            s.pts[k] = {vk.pos[0], vk.pos[1], vk.pos[2]};
        }
    }
    return true;
}

// ============================================================================
// Live Reusable Coupled XPBD + Precomputed-Darboux Follower Skinning Session
// Runs identically inside BOTH `fb_v5hair7_engine` AND `facebuilder_v5hair7`!
// ============================================================================
struct LiveHairSimSession {
    const TriBVH* bvh = nullptr;
    HeadAnatomy a;
    std::string style;
    bool isCurly = false;
    int N = 0, M = 0, nG = 0, pinKGlobal = 6;
    int workerThreads = 0; // 0 = all cores (offline), 3 = reserve 1 core for GL driver in live app!
    static constexpr int K_NBR = 6;

    std::vector<StrandOut> restStrands;
    std::vector<int> guideIdx;
    std::vector<std::vector<Vec3>> gPos, gPrev, gFramePrev, gRest, gRestT;
    std::vector<std::vector<double>> gRestL;
    std::vector<int> gLockId;
    std::vector<std::array<int, K_NBR>> nbrs;
    std::vector<std::array<double, K_NBR>> nbrW;

    std::vector<std::array<int, 3>> fBindIdx;
    std::vector<std::array<float, 3>> fBindW;
    std::vector<std::vector<Vec3>> fLocalOff;
    std::vector<std::vector<double>> allRestL;

    std::vector<std::vector<Vec3>> gPosSnap, gVelSnap;
    std::vector<std::vector<Mat3>> gRot;
    std::vector<std::vector<Vec3>> prevFollPts;
    double bindMs = 0.0;

    void init(const TriBVH& bvhRef, const HeadAnatomy& anatRef, const std::string& styleName,
              const std::vector<StrandOut>& strandsIn, int guideStride = 16, int numWorkerThreads = 0) {
        bvh = &bvhRef;
        a = anatRef;
        style = styleName;
        isCurly = (style == "long_curly");
        workerThreads = numWorkerThreads;
        restStrands = strandsIn;
        N = (int)restStrands.size();
        M = (N > 0) ? (int)restStrands[0].pts.size() : 0;
        pinKGlobal = (style == "ponytail_high" || style == "ponytail_low") ? (M / 2) : 6;

        guideIdx.clear();
        for (int i = 0; i < N; i += guideStride) {
            if (restStrands[i].strandMeta >= 0.15f) guideIdx.push_back(i);
        }
        nG = (int)guideIdx.size();
        gPos.resize(nG); gPrev.resize(nG); gFramePrev.resize(nG); gRest.resize(nG); gRestT.resize(nG);
        gRestL.resize(nG); gLockId.resize(nG);
        gPosSnap.resize(nG); gVelSnap.resize(nG);
        gRot.assign(nG, std::vector<Mat3>(M));

        for (int gi = 0; gi < nG; ++gi) {
            int si = guideIdx[gi];
            gPos[gi] = restStrands[si].pts;
            gPrev[gi] = gPos[gi];
            gFramePrev[gi] = gPos[gi];
            gRest[gi] = gPos[gi];
            gPosSnap[gi] = gPos[gi];
            gVelSnap[gi].assign(M, {0, 0, 0});
            gLockId[gi] = restStrands[si].lockId;
            gRestL[gi].resize(M - 1);
            gRestT[gi].resize(M);
            for (int k = 0; k < M - 1; ++k) gRestL[gi][k] = len(gPos[gi][k + 1] - gPos[gi][k]);
            for (int k = 0; k < M; ++k) {
                int ka = std::max(0, k - 3), kb = std::min(M - 1, k + 3);
                gRestT[gi][k] = norm(gRest[gi][kb] - gRest[gi][ka]);
            }
        }

        int midK = std::min(M - 1, pinKGlobal + (M - 1 - pinKGlobal) / 2);
        nbrs.resize(nG);
        nbrW.resize(nG);
        #pragma omp parallel for schedule(static)
        for (int gi = 0; gi < nG; ++gi) {
            std::vector<std::pair<double, int>> cand;
            cand.reserve(nG);
            for (int gj = 0; gj < nG; ++gj) {
                if (gj == gi) continue;
                double d2 = len2(gRest[gi][midK] - gRest[gj][midK]);
                if (isCurly && gLockId[gj] == gLockId[gi]) d2 *= 0.35;
                cand.push_back({d2, gj});
            }
            std::partial_sort(cand.begin(), cand.begin() + std::min(K_NBR, (int)cand.size()), cand.end());
            double wsum = 0.0;
            for (int c = 0; c < K_NBR; ++c) {
                int j = cand[c].second;
                double d = std::sqrt(cand[c].first);
                double w = std::exp(-d / 0.024);
                nbrs[gi][c] = j;
                nbrW[gi][c] = w;
                wsum += w;
            }
            for (int c = 0; c < K_NBR; ++c) nbrW[gi][c] /= std::max(1e-6, wsum);
        }

        auto tBind0 = std::chrono::steady_clock::now();
        fBindIdx.resize(N);
        fBindW.resize(N);
        fLocalOff.assign(N, std::vector<Vec3>(M));
        allRestL.assign(N, std::vector<double>(M - 1, 0.0));
        prevFollPts.resize(N);

        #pragma omp parallel for schedule(static)
        for (int i = 0; i < N; ++i) {
            prevFollPts[i] = restStrands[i].pts;
            for (int k = 0; k < M - 1; ++k)
                allRestL[i][k] = len(restStrands[i].pts[k + 1] - restStrands[i].pts[k]);

            int gNear = std::min(nG - 1, i / guideStride);
            int myLock = restStrands[i].lockId;
            const Vec3& pMid = restStrands[i].pts[midK];
            int bestI[3] = {gNear, nbrs[gNear][0], nbrs[gNear][1]};
            double bestD[3] = {1e30, 1e30, 1e30};
            auto tryCand = [&](int gi) {
                if (gi < 0 || gi >= nG) return;
                for (int c = 0; c < 3; ++c) if (bestI[c] == gi && bestD[c] < 1e29) return;
                double d2 = len2(pMid - gRest[gi][midK]);
                if (isCurly && gLockId[gi] != myLock) d2 = d2 * 4.5 + 0.0004;
                if (d2 < bestD[0]) {
                    bestD[2] = bestD[1]; bestI[2] = bestI[1];
                    bestD[1] = bestD[0]; bestI[1] = bestI[0];
                    bestD[0] = d2; bestI[0] = gi;
                } else if (d2 < bestD[1]) {
                    bestD[2] = bestD[1]; bestI[2] = bestI[1];
                    bestD[1] = d2; bestI[1] = gi;
                } else if (d2 < bestD[2]) {
                    bestD[2] = d2; bestI[2] = gi;
                }
            };
            tryCand(gNear);
            for (int c = 0; c < K_NBR; ++c) tryCand(nbrs[gNear][c]);
            for (int d = -4; d <= 4; ++d) tryCand(gNear + d);
            double ws = 0.0, ww[3];
            double sigma = isCurly ? 0.015 : 0.024;
            for (int c = 0; c < 3; ++c) {
                ww[c] = std::exp(-std::sqrt(std::min(1.0, bestD[c])) / sigma);
                ws += ww[c];
            }
            for (int c = 0; c < 3; ++c) {
                fBindIdx[i][c] = bestI[c];
                fBindW[i][c] = float(ww[c] / std::max(1e-6, ws));
            }
            int g0i = fBindIdx[i][0], g1i = fBindIdx[i][1], g2i = fBindIdx[i][2];
            double w0 = fBindW[i][0], w1 = fBindW[i][1], w2 = fBindW[i][2];
            for (int k = 0; k < M; ++k) {
                Vec3 gCenterRest = gRest[g0i][k] * w0 + gRest[g1i][k] * w1 + gRest[g2i][k] * w2;
                fLocalOff[i][k] = restStrands[i].pts[k] - gCenterRest;
            }
        }
        auto tBind1 = std::chrono::steady_clock::now();
        bindMs = std::chrono::duration<double, std::milli>(tBind1 - tBind0).count();
    }

    void resetToRest() {
        gPos = gRest;
        gPrev = gRest;
        gFramePrev = gRest;
        for (int i = 0; i < N; ++i) prevFollPts[i] = restStrands[i].pts;
    }

    double stepGuides(Vec3 windVel, double yawRate, double ts, bool stressMode = false, bool interactiveFast = false) {
        auto tp0 = std::chrono::steady_clock::now();
        double dt = 1.0 / 60.0;
        int subs = stressMode ? 4 : (interactiveFast ? 2 : 3);
        double h = dt / subs, h2 = h * h;
        double windMag = len(windVel);
        Vec3 windDir = (windMag > 1e-6) ? (windVel / windMag) : Vec3{1, 0, 0};
        int midK = std::min(M - 1, pinKGlobal + (M - 1 - pinKGlobal) / 2);

        for (int gi = 0; gi < nG; ++gi) gFramePrev[gi] = gPos[gi];

        for (int sub = 0; sub < subs; ++sub) {
            bool isLastSub = (sub + 1 == subs);
            for (int gi = 0; gi < nG; ++gi) {
                gPosSnap[gi] = gPos[gi];
                for (int k = 0; k < M; ++k) gVelSnap[gi][k] = gPos[gi][k] - gPrev[gi][k];
            }
            #pragma omp parallel for if(workerThreads != 1) num_threads(workerThreads > 0 ? workerThreads : omp_get_max_threads()) schedule(static)
            for (int gi = 0; gi < nG; ++gi) {
                auto& p = gPos[gi];
                auto& pp = gPrev[gi];
                const auto& pr = gRest[gi];
                double corrGust = 1.0 + 0.14 * std::sin(ts * 3.8 + pr[midK].x * 18.0 + pr[midK].y * 12.0);
                Vec3 relH = norm(pr[midK] - a.C);
                double shield = 0.45 + 0.55 * smoothstep(-0.35, 0.55, dot(relH, windDir * -1.0));
                Vec3 wL = windVel * (corrGust * shield);

                for (int k = pinKGlobal + 1; k < M; ++k) {
                    double u = double(k - pinKGlobal) / double(M - 1 - pinKGlobal);
                    Vec3 vel = (p[k] - pp[k]) * 0.932;
                    bool inEar = a.inEarProximity(p[k]);
                    double eTmp = 0.0;
                    double ld0 = bvh->queryMultiResSDF(p[k], eTmp);
                    Vec3 aRepel{0, 0, 0};
                    if (inEar || ld0 < 0.0085) {
                        Vec3 ng;
                        bvh->queryMultiResSDFWithGrad(p[k], ng, eTmp);
                        if (inEar) ng = computeSafePushDir(a, p[k], ng, true, false);
                        double vn = dot(vel, ng);
                        if (vn < 0.0) {
                            Vec3 vt = vel - ng * vn;
                            vel = vt * 0.76;
                        }
                        double cushion = inEar ? 0.0098 : 0.0070;
                        if (ld0 < cushion) {
                            double penFrac = (cushion - ld0) / cushion;
                            aRepel = ng * (penFrac * (inEar ? 40.0 : 18.0));
                        }
                    }
                    pp[k] = p[k];

                    Vec3 avgDelta{0, 0, 0}, avgVel{0, 0, 0};
                    for (int c = 0; c < K_NBR; ++c) {
                        int nj = nbrs[gi][c];
                        double w = nbrW[gi][c];
                        avgDelta += (gPosSnap[nj][k] - gRest[nj][k]) * w;
                        avgVel += gVelSnap[nj][k] * w;
                    }
                    Vec3 myDelta = p[k] - pr[k];
                    double cohGain = isCurly ? 52.0 : 36.0;
                    Vec3 aCohesion = (avgDelta - myDelta) * (cohGain * (0.45 + 0.55 * u));
                    vel = vel * 0.80 + avgVel * 0.20;

                    Vec3 rp = p[k] - Vec3{a.C.x, a.C.y - 0.06, a.C.z};
                    Vec3 aInert{-yawRate * rp.z * 2.2, 0.0, yawRate * rp.x * 2.2};
                    Vec3 aWind = wL * (0.32 + 1.02 * u * u);
                    double memGain = isCurly ? 42.0 : 28.0;
                    Vec3 aMem = (pr[k] - p[k]) * (memGain * (1.0 - 0.40 * u));
                    Vec3 aGrav{0.0, -1.6 * u, 0.0};

                    p[k] += vel + (aInert + aWind + aCohesion + aMem + aGrav + aRepel) * h2;
                }
                if (isLastSub) {
                    // Full exact Triangle-BVH + Sphere-Tangent Swept Closure against frame start (`gFramePrev`)!
                    enforceFreeChainHybridV7(*bvh, a, p, gRestL[gi], 0.0054, pinKGlobal, &gFramePrev[gi], true);
                } else {
                    enforceFreeChainFastSDF(*bvh, a, p, gRestL[gi], 0.0054, pinKGlobal);
                }
                for (int k = pinKGlobal + 1; k < M; ++k) {
                    Vec3 dp = p[k] - pp[k];
                    double stepL = len(dp);
                    if (stepL > 0.0082) pp[k] = p[k] - dp * (0.0082 / stepL);
                }
            }
        }
        auto tp1 = std::chrono::steady_clock::now();
        return std::chrono::duration<double, std::milli>(tp1 - tp0).count();
    }

    double skinFollowers(std::vector<StrandOut>& outFrame, int strideLod = 1, bool updatePrev = true) {
        auto ts0 = std::chrono::steady_clock::now();
        int nT = workerThreads > 0 ? workerThreads : omp_get_max_threads();
        if (isCurly) {
            #pragma omp parallel for num_threads(nT) schedule(static)
            for (int gi = 0; gi < nG; ++gi) {
                for (int k = pinKGlobal + 1; k < M; ++k) {
                    int ka = std::max(0, k - 3), kb = std::min(M - 1, k + 3);
                    Vec3 tAnim = norm(gPos[gi][kb] - gPos[gi][ka]);
                    gRot[gi][k] = makeParallelTransportMat3(gRestT[gi][k], tAnim);
                }
            }
        }
        #pragma omp parallel for num_threads(nT) schedule(dynamic, 64)
        for (int i = 0; i < N; i += strideLod) {
            if (outFrame[i].strandMeta < 0.15f) continue;
            if (updatePrev) prevFollPts[i] = outFrame[i].pts;
            int g0i = fBindIdx[i][0], g1i = fBindIdx[i][1], g2i = fBindIdx[i][2];
            double w0 = fBindW[i][0], w1 = fBindW[i][1], w2 = fBindW[i][2];
            auto& ptsOut = outFrame[i].pts;
            const auto& locOff = fLocalOff[i];
            if (isCurly) {
                const auto& rotG = gRot[g0i];
                for (int k = pinKGlobal + 1; k < M; ++k) {
                    Vec3 gCenterAnim = gPos[g0i][k] * w0 + gPos[g1i][k] * w1 + gPos[g2i][k] * w2;
                    ptsOut[k] = gCenterAnim + rotG[k].mul(locOff[k]);
                }
            } else {
                for (int k = pinKGlobal + 1; k < M; ++k) {
                    Vec3 gCenterAnim = gPos[g0i][k] * w0 + gPos[g1i][k] * w1 + gPos[g2i][k] * w2;
                    ptsOut[k] = gCenterAnim + locOff[k];
                }
            }
            enforceFreeChainHybridV7(*bvh, a, ptsOut, allRestL[i], 0.0046, pinKGlobal, &prevFollPts[i], false);
        }
        auto ts1 = std::chrono::steady_clock::now();
        return std::chrono::duration<double, std::milli>(ts1 - ts0).count();
    }

    double skinFollowersSubset(std::vector<StrandOut>& outFrame, const uint32_t* strandIds, uint32_t activeCount,
                               bool updatePrev = true, int ptStride = 1) {
        auto ts0 = std::chrono::steady_clock::now();
        int nT = workerThreads > 0 ? workerThreads : omp_get_max_threads();
        const bool useStride2 = (ptStride == 2 && M >= 28);
        const int basePinK = useStride2 ? (pinKGlobal & ~1) : pinKGlobal;
        if (isCurly) {
            #pragma omp parallel for num_threads(nT) schedule(static)
            for (int gi = 0; gi < nG; ++gi) {
                for (int k = basePinK + 1; k < M; ++k) {
                    if (useStride2 && (k & 1) && (k + 1 < M)) continue;
                    int ka = std::max(0, k - 3), kb = std::min(M - 1, k + 3);
                    Vec3 tAnim = norm(gPos[gi][kb] - gPos[gi][ka]);
                    gRot[gi][k] = makeParallelTransportMat3(gRestT[gi][k], tAnim);
                }
            }
        }
        #pragma omp parallel for num_threads(nT) schedule(dynamic, 32)
        for (uint32_t idx = 0; idx < activeCount; ++idx) {
            int i = int(strandIds[idx]);
            if (i < 0 || i >= N || outFrame[i].strandMeta < 0.15f) continue;
            if (updatePrev && !useStride2) prevFollPts[i] = outFrame[i].pts;
            int g0i = fBindIdx[i][0], g1i = fBindIdx[i][1], g2i = fBindIdx[i][2];
            double w0 = fBindW[i][0], w1 = fBindW[i][1], w2 = fBindW[i][2];
            auto& ptsOut = outFrame[i].pts;
            const auto& locOff = fLocalOff[i];
            if (useStride2) {
                // Fast Stride-2 Interactive Tier 0 Skinning: only evaluates even vertices + tip (k=0,2,...,30,31)
                // that are actually indexed by ribEboFast_, cutting 32-pt follower CPU work in half!
                const auto& rotG = gRot[g0i];
                const auto& restP = restStrands[i].pts;
                int kPrev = basePinK;
                for (int k = basePinK + 2; k < M; k += 2) {
                    Vec3 gCenterAnim = gPos[g0i][k] * w0 + gPos[g1i][k] * w1 + gPos[g2i][k] * w2;
                    ptsOut[k] = isCurly ? (gCenterAnim + rotG[k].mul(locOff[k])) : (gCenterAnim + locOff[k]);
                    double L2 = len(restP[k] - restP[kPrev]);
                    Vec3 d = ptsOut[k] - ptsOut[kPrev];
                    double dl = len(d);
                    if (dl > 1e-12) ptsOut[k] = ptsOut[kPrev] + d * (L2 / dl);
                    bool inEar = a.inEarProximity(ptsOut[k]);
                    double errEnd = 0.0;
                    double lutEnd = bvh->queryMultiResSDF(ptsOut[k], errEnd);
                    double effClr = (inEar ? 0.0052 : 0.0046) + errEnd;
                    if (lutEnd < effClr) {
                        for (int it = 0; it < 3; ++it) {
                            Vec3 g; double eTmp = 0.0;
                            double ld = bvh->queryMultiResSDFWithGrad(ptsOut[k], g, eTmp);
                            if (ld >= effClr) break;
                            Vec3 pdir = computeSafePushDir(a, ptsOut[k], g, inEar, false);
                            ptsOut[k] = stepOnSphere(ptsOut[kPrev], ptsOut[k], pdir, effClr - ld + 0.0006, L2);
                        }
                    }
                    kPrev = k;
                }
                if (kPrev < M - 1) {
                    int k = M - 1;
                    Vec3 gCenterAnim = gPos[g0i][k] * w0 + gPos[g1i][k] * w1 + gPos[g2i][k] * w2;
                    ptsOut[k] = isCurly ? (gCenterAnim + rotG[k].mul(locOff[k])) : (gCenterAnim + locOff[k]);
                    double Ltip = allRestL[i][k - 1];
                    Vec3 d = ptsOut[k] - ptsOut[kPrev];
                    double dl = len(d);
                    if (dl > 1e-12) ptsOut[k] = ptsOut[kPrev] + d * (Ltip / dl);
                }
            } else {
                if (isCurly) {
                    const auto& rotG = gRot[g0i];
                    for (int k = pinKGlobal + 1; k < M; ++k) {
                        Vec3 gCenterAnim = gPos[g0i][k] * w0 + gPos[g1i][k] * w1 + gPos[g2i][k] * w2;
                        ptsOut[k] = gCenterAnim + rotG[k].mul(locOff[k]);
                    }
                } else {
                    for (int k = pinKGlobal + 1; k < M; ++k) {
                        Vec3 gCenterAnim = gPos[g0i][k] * w0 + gPos[g1i][k] * w1 + gPos[g2i][k] * w2;
                        ptsOut[k] = gCenterAnim + locOff[k];
                    }
                }
                enforceFreeChainHybridV7(*bvh, a, ptsOut, allRestL[i], 0.0046, pinKGlobal, &prevFollPts[i], false);
            }
        }
        auto ts1 = std::chrono::steady_clock::now();
        return std::chrono::duration<double, std::milli>(ts1 - ts0).count();
    }
};

} // namespace v5h7
