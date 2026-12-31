#include "skin_assets.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>
#include <random>

namespace zdskin {

constexpr float kPi = 3.14159265358979f;

float SkinProfile::radial(float d, int ch) {
    float s = 0.0f;
    for (int i = 0; i < N; ++i) s += w[i][ch] * std::exp(-d * d / (2.0f * var[i])) / (2.0f * kPi * var[i]);
    return s;
}

std::vector<float> buildPreintegratedLUT(int res_ndl, int res_curv) {
    std::vector<float> lut(size_t(res_ndl) * res_curv * 3);
    const int steps = 720;
    for (int y = 0; y < res_curv; ++y) {
        float c = (y + 0.5f) / res_curv * kLutMaxCurvaturePerMm;    // 1/mm
        float r = 1.0f / std::max(c, 1e-6f);                         // sphere radius (mm)
        for (int x = 0; x < res_ndl; ++x) {
            float ndl = 2.0f * (x + 0.5f) / res_ndl - 1.0f;
            float theta = std::acos(std::clamp(ndl, -1.0f, 1.0f));
            for (int ch = 0; ch < 3; ++ch) {
                double num = 0, den = 0;
                for (int k = 0; k < steps; ++k) {
                    float a = -kPi + (k + 0.5f) * 2.0f * kPi / steps;
                    float d = 2.0f * r * std::fabs(std::sin(0.5f * a));   // chord distance on the sphere
                    float R = SkinProfile::radial(d, ch);
                    num += std::max(std::cos(theta + a), 0.0f) * R;
                    den += R;
                }
                lut[(size_t(y) * res_ndl + x) * 3 + ch] = float(num / std::max(den, 1e-30));
            }
        }
    }
    return lut;
}

std::vector<float> buildPreintegratedLUTSphere(int res_ndl, int res_curv) {
    std::vector<float> lut(size_t(res_ndl) * res_curv * 3);
    const int NG = 3000;
    #pragma omp parallel for schedule(dynamic, 1)
    for (int y = 0; y < res_curv; ++y) {
        double c = (y + 0.5) / res_curv * kLutMaxCurvaturePerMm, r = 1.0 / std::max(c, 1e-9);
        // geodesic samples: dense near the shading point where the profile lives (sampling cut at d = 60 mm or the antipode)
        double gmax = std::min(M_PI, 2.0 * std::asin(std::min(1.0, 30.0 / r)));
        std::vector<double> cg(NG), sg(NG), w[3];
        for (int ch = 0; ch < 3; ++ch) w[ch].resize(NG);
        for (int i = 0; i < NG; ++i) {
            double u = (i + 0.5) / NG, g = gmax * u * u, dg = gmax * 2.0 * u / NG;    // quadratic spacing
            cg[i] = std::cos(g); sg[i] = std::sin(g);
            double d = 2.0 * r * std::sin(0.5 * g), area = sg[i] * dg;
            for (int ch = 0; ch < 3; ++ch) w[ch][i] = SkinProfile::radial(float(d), ch) * area;
        }
        for (int x = 0; x < res_ndl; ++x) {
            double ndl = 2.0 * (x + 0.5) / res_ndl - 1.0, ct = std::clamp(ndl, -1.0, 1.0), st = std::sqrt(std::max(0.0, 1.0 - ct * ct));
            for (int ch = 0; ch < 3; ++ch) {
                double num = 0, den = 0;
                for (int i = 0; i < NG; ++i) {
                    double a = ct * cg[i], b = st * sg[i], F;                     // F = int_0^2pi max(a - b cos p, 0) dp
                    if (b < 1e-12) F = 2.0 * M_PI * std::max(a, 0.0);
                    else if (a >= b) F = 2.0 * M_PI * a;
                    else if (a <= -b) F = 0.0;
                    else F = 2.0 * (a * std::acos(-a / b) + std::sqrt(b * b - a * a));
                    num += w[ch][i] * F; den += w[ch][i] * 2.0 * M_PI;
                }
                lut[(size_t(y) * res_ndl + x) * 3 + ch] = float(num / std::max(den, 1e-300));
            }
        }
    }
    return lut;
}

// ---------------------------------------------------------------- tileable procedural noise
static inline uint32_t hash3(int x, int y, uint32_t s) {
    uint32_t h = uint32_t(x) * 0x8da6b343u ^ uint32_t(y) * 0xd8163841u ^ s * 0xcb1ab31fu;
    h ^= h >> 13; h *= 0x5bd1e995u; h ^= h >> 15;
    return h;
}
static inline float hashf(int x, int y, uint32_t s) { return (hash3(x, y, s) & 0xffffff) / float(0x1000000); }
static inline int wrapi(int a, int p) { return ((a % p) + p) % p; }

static float valueNoise(float x, float y, int period, uint32_t s) {   // periodic value noise, smooth
    int x0 = int(std::floor(x)), y0 = int(std::floor(y));
    float fx = x - x0, fy = y - y0;
    auto sm = [](float t) { return t * t * t * (t * (t * 6 - 15) + 10); };
    float a = hashf(wrapi(x0, period), wrapi(y0, period), s), b = hashf(wrapi(x0 + 1, period), wrapi(y0, period), s);
    float c = hashf(wrapi(x0, period), wrapi(y0 + 1, period), s), d = hashf(wrapi(x0 + 1, period), wrapi(y0 + 1, period), s);
    float u = sm(fx), v = sm(fy);
    return (a * (1 - u) + b * u) * (1 - v) + (c * (1 - u) + d * u) * v;
}
static float fbm(float x, float y, int period, int oct, uint32_t s) {
    float sum = 0, amp = 0.5f, norm = 0;
    for (int o = 0; o < oct; ++o) { sum += amp * valueNoise(x, y, period, s + o * 131); norm += amp; x *= 2; y *= 2; period *= 2; amp *= 0.5f; }
    return sum / norm;
}

std::array<float, 32> scatterKernel(float width) {
    std::array<float, 32> k{};
    auto at = [](float i) { return 7.0f * std::pow(i / 7.0f, 1.7f); };         // mm: dense near the middle
    float total[3] = {0, 0, 0};
    for (int i = 0; i < 8; ++i) {
        const float lo = i == 0 ? 0.0f : 0.5f * (at(float(i - 1)) + at(float(i))), hi = i == 7 ? 20.0f : 0.5f * (at(float(i)) + at(float(i + 1)));
        for (int c = 0; c < 3; ++c) {
            float w = 0.0f;
            for (int g = 0; g < SkinProfile::N; ++g) {
                const float s = std::sqrt(2.0f * SkinProfile::var[g]);
                w += SkinProfile::w[g][c] * 0.5f * (std::erf(hi / s) - std::erf(lo / s));
            }
            if (i == 0) w *= 2.0f;                                              // both halves of the middle
            k[size_t(i * 4 + c)] = w;
            total[c] += i == 0 ? w : 2.0f * w;
        }
        k[size_t(i * 4 + 3)] = at(float(i)) * 1e-3f * width;
    }
    for (int i = 0; i < 32; ++i) if (i % 4 != 3) k[size_t(i)] /= total[i % 4];
    return k;
}

std::vector<uint8_t> buildMicroReliefNormalMap(int res, float tile_mm, uint32_t seed) {
    // Procedural skin micro-relief (artistic model at physical scale, not measured data):
    //  * furrow network: edges of a periodic Voronoi diagram (cell ~0.55 mm, stretched 1.5x along one axis like Langer lines),
    //    furrow depth 30-60 um, width ~60 um  -> polygonal plateaus as seen on dermatoscopic skin images;
    //  * pores: pits at ~30 % of the Voronoi sites (furrow junction neighbourhoods), radius 50-80 um, depth ~40 um;
    //  * mesostructure: fBm undulation, amplitude ~40 um at ~3 mm.
    std::vector<float> h(size_t(res) * res, 0.0f), cav(size_t(res) * res, 0.0f);
    const float texel_mm = tile_mm / res;
    const float stretch = 1.5f;
    const int cx_n = std::max(4, int(std::round(tile_mm / 0.55f))), cy_n = std::max(4, int(std::round(tile_mm / (0.55f * stretch))));
    const float cw = tile_mm / cx_n, ch = tile_mm / cy_n;
    auto site = [&](int gx, int gy, float& sx, float& sy, uint32_t& hh) {
        hh = hash3(wrapi(gx, cx_n), wrapi(gy, cy_n), seed);
        sx = (gx + 0.1f + 0.8f * ((hh & 0xff) / 255.0f)) * cw;
        sy = (gy + 0.1f + 0.8f * (((hh >> 8) & 0xff) / 255.0f)) * ch;
    };
    for (int y = 0; y < res; ++y)
        for (int x = 0; x < res; ++x) {
            float px = x * texel_mm, py = y * texel_mm;
            int gx = int(px / cw), gy = int(py / ch);
            float f1 = 1e9f, f2 = 1e9f; uint32_t h1 = 0; float pit = 0, pcav = 0;
            for (int dy = -2; dy <= 2; ++dy)
                for (int dx = -2; dx <= 2; ++dx) {
                    float sx, sy; uint32_t hh;
                    site(gx + dx, gy + dy, sx, sy, hh);
                    float ex = px - sx, ey = (py - sy) / stretch;            // anisotropic metric -> elongated cells
                    float d = std::sqrt(ex * ex + ey * ey);
                    if (d < f1) { f2 = f1; f1 = d; h1 = hh; } else if (d < f2) f2 = d;
                    if (((hh >> 16) & 0xff) < 77) {                            // ~30 % of sites carry a pore
                        float rad = 0.05f + 0.03f * (((hh >> 24) & 0xff) / 255.0f);
                        float dd = std::hypot(px - sx, py - sy) / rad;
                        if (dd < 2.0f) { float t = std::exp(-dd * dd * 1.8f); pit = std::min(pit, -40.0f * t); pcav = std::max(pcav, t); }
                    }
                }
            float edge = f2 - f1;                                           // 0 on the furrow
            float depth = 30.0f + 30.0f * (((h1 >> 4) & 0xff) / 255.0f);
            float furrow = -depth * std::exp(-(edge / 0.06f) * (edge / 0.06f));
            float plateau = 6.0f * std::min(edge / 0.25f, 1.0f);               // gentle doming of each plateau
            float meso = 40.0f * (fbm(px / tile_mm * 8, py / tile_mm * 8, 8, 4, seed + 99) - 0.5f) * 2.0f;
            h[size_t(y) * res + x] = furrow + plateau + pit + meso;
            cav[size_t(y) * res + x] = std::max(pcav, 0.6f * std::exp(-(edge / 0.05f) * (edge / 0.05f)));
        }
    std::vector<uint8_t> out(size_t(res) * res * 4);
    const float texel_um = texel_mm * 1000.0f;
    for (int y = 0; y < res; ++y)
        for (int x = 0; x < res; ++x) {
            auto H = [&](int xx, int yy) { return h[size_t(wrapi(yy, res)) * res + wrapi(xx, res)]; };
            float dx = (H(x + 1, y) - H(x - 1, y)) / (2 * texel_um);
            float dy = (H(x, y + 1) - H(x, y - 1)) / (2 * texel_um);
            float nx = -dx, ny = -dy, nz = 1.0f, l = std::sqrt(nx * nx + ny * ny + nz * nz);
            size_t o = (size_t(y) * res + x) * 4;
            out[o] = uint8_t(std::clamp((nx / l * 0.5f + 0.5f) * 255.0f + 0.5f, 0.0f, 255.0f));
            out[o + 1] = uint8_t(std::clamp((ny / l * 0.5f + 0.5f) * 255.0f + 0.5f, 0.0f, 255.0f));
            out[o + 2] = uint8_t(std::clamp((nz / l * 0.5f + 0.5f) * 255.0f + 0.5f, 0.0f, 255.0f));
            out[o + 3] = uint8_t(std::clamp(cav[size_t(y) * res + x] * 255.0f + 0.5f, 0.0f, 255.0f));
        }
    return out;
}

std::vector<uint8_t> buildPigmentMap(int res, uint32_t seed) {
    std::vector<uint8_t> out(size_t(res) * res * 4);
    for (int y = 0; y < res; ++y)
        for (int x = 0; x < res; ++x) {
            float u = float(x) / res, v = float(y) / res;
            float hb = fbm(u * 5, v * 5, 5, 5, seed + 3);                          // capillary/redness mottling
            float mel = fbm(u * 3, v * 3, 3, 4, seed + 7);                         // melanin blotchiness
            // sparse freckles / naevi (few per tile)
            float fr = 0;
            int cells = 9;
            int cx = int(u * cells), cy = int(v * cells);
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx) {
                    uint32_t hh = hash3(wrapi(cx + dx, cells), wrapi(cy + dy, cells), seed + 1234);
                    if ((hh & 0xff) > 60) continue;                                 // ~ 24 % of cells carry a spot
                    float jx = (cx + dx + ((hh >> 8) & 0xff) / 255.0f) / cells, jy = (cy + dy + ((hh >> 16) & 0xff) / 255.0f) / cells;
                    float r = (0.004f + 0.006f * ((hh >> 24) & 0xff) / 255.0f);
                    float d = std::hypot(u - jx, v - jy) / r;
                    fr = std::max(fr, std::exp(-d * d * 1.5f));
                }
            // Phase 14 (body_skin.frag): b = subdermal vein network (ridged noise, 0 between veins), a = melanocytic nevi (0.2 base)
            float rv = 1.0f - std::fabs(2.0f * fbm(u * 6, v * 6, 6, 4, seed + 21) - 1.0f);
            float vein = std::pow(std::clamp(rv, 0.0f, 1.0f), 10.0f) * (0.55f + 0.45f * fbm(u * 2, v * 2, 2, 2, seed + 29));
            float mole = 0.0f;
            const int mc = 14;
            int mx = int(u * mc), my = int(v * mc);
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx) {
                    uint32_t hh = hash3(wrapi(mx + dx, mc), wrapi(my + dy, mc), seed + 4321);
                    if ((hh & 0xff) > 22) continue;                                 // ~ 9 % of cells carry a naevus
                    float jx = (mx + dx + ((hh >> 8) & 0xff) / 255.0f) / mc, jy = (my + dy + ((hh >> 16) & 0xff) / 255.0f) / mc;
                    float r = 0.006f + 0.008f * ((hh >> 24) & 0xff) / 255.0f;        // 0.7 - 1.5 mm at the 0.11 m tile
                    float d = std::hypot(u - jx, v - jy) / r;
                    mole = std::max(mole, std::clamp(1.4f - d, 0.0f, 1.0f));
                }
            size_t o = (size_t(y) * res + x) * 4;
            out[o] = uint8_t(std::clamp(hb * 255.0f, 0.0f, 255.0f));
            out[o + 1] = uint8_t(std::clamp((0.6f * mel + 0.4f * fr) * 255.0f, 0.0f, 255.0f));
            out[o + 2] = uint8_t(std::clamp(vein * 255.0f, 0.0f, 255.0f));
            out[o + 3] = uint8_t(std::clamp((0.2f + 0.8f * mole) * 255.0f, 0.0f, 255.0f));
        }
    return out;
}

void lab_to_linear_srgb(float L, float a, float b, float rgb[3]) {
    const float Xn = 0.95047f, Yn = 1.0f, Zn = 1.08883f;              // D65
    float fy = (L + 16) / 116, fx = fy + a / 500, fz = fy - b / 200;
    auto finv = [](float t) { return t > 6.0f / 29 ? t * t * t : 3 * (6.0f / 29) * (6.0f / 29) * (t - 4.0f / 29); };
    float X = Xn * finv(fx), Y = Yn * finv(fy), Z = Zn * finv(fz);
    rgb[0] = 3.2404542f * X - 1.5371385f * Y - 0.4985314f * Z;
    rgb[1] = -0.9692660f * X + 1.8760108f * Y + 0.0415560f * Z;
    rgb[2] = 0.0556434f * X - 0.2040259f * Y + 1.0572252f * Z;
}

std::vector<float> vertexMeanCurvature(const std::vector<float>& p, const std::vector<float>& n, const std::vector<uint16_t>& f) {
    size_t V = p.size() / 3;
    std::vector<double> sum(V, 0.0), cnt(V, 0.0);
    auto edge = [&](int i, int j) {
        float dp[3], dn[3], l2 = 0, dot = 0;
        for (int k = 0; k < 3; ++k) { dp[k] = p[i * 3 + k] - p[j * 3 + k]; dn[k] = n[i * 3 + k] - n[j * 3 + k]; l2 += dp[k] * dp[k]; dot += dp[k] * dn[k]; }
        if (l2 <= 0) return;
        float kij = dot / l2;                                  // normal curvature along the edge (1/m), + convex
        sum[i] += kij; cnt[i] += 1; sum[j] += kij; cnt[j] += 1;
    };
    for (size_t t = 0; t < f.size(); t += 3) { edge(f[t], f[t + 1]); edge(f[t + 1], f[t + 2]); edge(f[t + 2], f[t]); }
    std::vector<float> c(V);
    for (size_t v = 0; v < V; ++v) c[v] = cnt[v] > 0 ? float(sum[v] / cnt[v]) : 0.0f;
    // one smoothing pass over the 1-ring (curvature from discrete normals is noisy)
    std::vector<double> s2(V, 0.0), c2(V, 0.0);
    for (size_t t = 0; t < f.size(); t += 3)
        for (int a = 0; a < 3; ++a) for (int b = 0; b < 3; ++b) { s2[f[t + a]] += c[f[t + b]]; c2[f[t + a]] += 1; }
    for (size_t v = 0; v < V; ++v) c[v] = float(s2[v] / std::max(c2[v], 1.0));
    return c;
}

// ---------------------------------------------------------------- BVH ray casting for AO
namespace {
struct Tri { float a[3], b[3], c[3], ctr[3], lo[3], hi[3]; };
struct Node { float lo[3], hi[3]; int left = -1, right = -1, first = 0, count = 0; };
struct Bvh {
    std::vector<Tri> tris; std::vector<int> idx; std::vector<Node> nodes;
    int build(int first, int count) {
        Node nd; for (int k = 0; k < 3; ++k) { nd.lo[k] = 1e30f; nd.hi[k] = -1e30f; }
        for (int i = first; i < first + count; ++i) for (int k = 0; k < 3; ++k) { nd.lo[k] = std::min(nd.lo[k], tris[idx[i]].lo[k]); nd.hi[k] = std::max(nd.hi[k], tris[idx[i]].hi[k]); }
        int id = int(nodes.size()); nodes.push_back(nd);
        if (count <= 4) { nodes[id].first = first; nodes[id].count = count; return id; }
        int ax = 0; float ext = -1; for (int k = 0; k < 3; ++k) if (nd.hi[k] - nd.lo[k] > ext) { ext = nd.hi[k] - nd.lo[k]; ax = k; }
        int mid = first + count / 2;
        std::nth_element(idx.begin() + first, idx.begin() + mid, idx.begin() + first + count, [&](int x, int y) { return tris[x].ctr[ax] < tris[y].ctr[ax]; });
        int l = build(first, mid - first), r = build(mid, first + count - mid);
        nodes[id].left = l; nodes[id].right = r;
        return id;
    }
    static bool slab(const Node& n, const float o[3], const float inv[3], float tmax) {
        float t0 = 0, t1 = tmax;
        for (int k = 0; k < 3; ++k) {
            float a = (n.lo[k] - o[k]) * inv[k], b = (n.hi[k] - o[k]) * inv[k];
            if (a > b) std::swap(a, b);
            t0 = std::max(t0, a); t1 = std::min(t1, b);
            if (t0 > t1) return false;
        }
        return true;
    }
    static bool hitTri(const Tri& t, const float o[3], const float d[3], float tmax) {      // Moeller-Trumbore
        float e1[3], e2[3], pv[3], tv[3], qv[3];
        for (int k = 0; k < 3; ++k) { e1[k] = t.b[k] - t.a[k]; e2[k] = t.c[k] - t.a[k]; }
        pv[0] = d[1] * e2[2] - d[2] * e2[1]; pv[1] = d[2] * e2[0] - d[0] * e2[2]; pv[2] = d[0] * e2[1] - d[1] * e2[0];
        float det = e1[0] * pv[0] + e1[1] * pv[1] + e1[2] * pv[2];
        if (std::fabs(det) < 1e-12f) return false;
        float inv = 1.0f / det;
        for (int k = 0; k < 3; ++k) tv[k] = o[k] - t.a[k];
        float u = (tv[0] * pv[0] + tv[1] * pv[1] + tv[2] * pv[2]) * inv;
        if (u < 0 || u > 1) return false;
        qv[0] = tv[1] * e1[2] - tv[2] * e1[1]; qv[1] = tv[2] * e1[0] - tv[0] * e1[2]; qv[2] = tv[0] * e1[1] - tv[1] * e1[0];
        float v = (d[0] * qv[0] + d[1] * qv[1] + d[2] * qv[2]) * inv;
        if (v < 0 || u + v > 1) return false;
        float tt = (e2[0] * qv[0] + e2[1] * qv[1] + e2[2] * qv[2]) * inv;
        return tt > 1e-5f && tt < tmax;
    }
    bool occluded(const float o[3], const float d[3], float tmax) const {
        float inv[3]; for (int k = 0; k < 3; ++k) inv[k] = 1.0f / (std::fabs(d[k]) > 1e-12f ? d[k] : (d[k] >= 0 ? 1e-12f : -1e-12f));
        int stack[64], sp = 0; stack[sp++] = 0;
        while (sp) {
            const Node& n = nodes[stack[--sp]];
            if (!slab(n, o, inv, tmax)) continue;
            if (n.left < 0) { for (int i = n.first; i < n.first + n.count; ++i) if (hitTri(tris[idx[i]], o, d, tmax)) return true; }
            else { stack[sp++] = n.left; stack[sp++] = n.right; }
        }
        return false;
    }
};
}  // namespace

std::vector<float> vertexAmbientOcclusion(const std::vector<float>& p, const std::vector<float>& n, const std::vector<uint16_t>& f,
                                          int rays, float max_dist, uint32_t seed) {
    Bvh bvh;
    bvh.tris.resize(f.size() / 3);
    for (size_t t = 0; t < bvh.tris.size(); ++t) {
        Tri& tr = bvh.tris[t];
        for (int k = 0; k < 3; ++k) {
            tr.a[k] = p[f[t * 3] * 3 + k]; tr.b[k] = p[f[t * 3 + 1] * 3 + k]; tr.c[k] = p[f[t * 3 + 2] * 3 + k];
            tr.ctr[k] = (tr.a[k] + tr.b[k] + tr.c[k]) / 3; tr.lo[k] = std::min({tr.a[k], tr.b[k], tr.c[k]}); tr.hi[k] = std::max({tr.a[k], tr.b[k], tr.c[k]});
        }
    }
    bvh.idx.resize(bvh.tris.size()); std::iota(bvh.idx.begin(), bvh.idx.end(), 0);
    bvh.build(0, int(bvh.tris.size()));
    size_t V = p.size() / 3;
    std::vector<float> ao(V, 1.0f);
    #pragma omp parallel for schedule(dynamic, 64)
    for (long v = 0; v < long(V); ++v) {
        std::mt19937 rng(seed + uint32_t(v));
        std::uniform_real_distribution<float> U(0, 1);
        const float* nn = &n[v * 3];
        float t1[3], t2[3];
        float ax[3] = {std::fabs(nn[0]) < 0.9f ? 1.0f : 0.0f, std::fabs(nn[0]) < 0.9f ? 0.0f : 1.0f, 0.0f};
        t1[0] = nn[1] * ax[2] - nn[2] * ax[1]; t1[1] = nn[2] * ax[0] - nn[0] * ax[2]; t1[2] = nn[0] * ax[1] - nn[1] * ax[0];
        float l = std::sqrt(t1[0] * t1[0] + t1[1] * t1[1] + t1[2] * t1[2]); for (float& c : t1) c /= l;
        t2[0] = nn[1] * t1[2] - nn[2] * t1[1]; t2[1] = nn[2] * t1[0] - nn[0] * t1[2]; t2[2] = nn[0] * t1[1] - nn[1] * t1[0];
        float o[3]; for (int k = 0; k < 3; ++k) o[k] = p[v * 3 + k] + nn[k] * 1.5e-3f;
        int hits = 0;
        for (int r = 0; r < rays; ++r) {                               // cosine-weighted hemisphere
            float u1 = U(rng), u2 = U(rng), rr = std::sqrt(u1), phi = 2 * kPi * u2;
            float lx = rr * std::cos(phi), ly = rr * std::sin(phi), lz = std::sqrt(std::max(0.0f, 1 - u1));
            float d[3]; for (int k = 0; k < 3; ++k) d[k] = lx * t1[k] + ly * t2[k] + lz * nn[k];
            if (bvh.occluded(o, d, max_dist)) ++hits;
        }
        ao[v] = 1.0f - float(hits) / rays;
    }
    return ao;
}

std::vector<float> vertexArealStretch(const std::vector<float>& P, const std::vector<float>& Q, const std::vector<uint16_t>& f) {
    size_t V = P.size() / 3;
    std::vector<double> ap(V, 0.0), ar(V, 0.0);
    auto area = [](const std::vector<float>& X, int a, int b, int c) {
        double e1[3], e2[3];
        for (int k = 0; k < 3; ++k) { e1[k] = X[b * 3 + k] - X[a * 3 + k]; e2[k] = X[c * 3 + k] - X[a * 3 + k]; }
        double cx = e1[1] * e2[2] - e1[2] * e2[1], cy = e1[2] * e2[0] - e1[0] * e2[2], cz = e1[0] * e2[1] - e1[1] * e2[0];
        return 0.5 * std::sqrt(cx * cx + cy * cy + cz * cz);
    };
    for (size_t t = 0; t < f.size(); t += 3) {
        double a1 = area(P, f[t], f[t + 1], f[t + 2]), a0 = area(Q, f[t], f[t + 1], f[t + 2]);
        for (int k = 0; k < 3; ++k) { ap[f[t + k]] += a1; ar[f[t + k]] += a0; }
    }
    std::vector<float> s(V, 1.0f);
    for (size_t v = 0; v < V; ++v) if (ar[v] > 0) s[v] = float(std::sqrt(ap[v] / ar[v]));
    return s;
}

std::vector<float> vertexRegionWeights(const SmplModel& m) {
    // per vertex: x = ln(blood-fraction ratio vs. inner arm), y = ln(melanin ratio vs. inner arm). Sources: fits of the spectral model to
    // Xiao et al. 2017 (face blood x11, back-of-hand blood x3, here x1.9: x3 against the neck colour gave salmon hands, sun-exposed melanin x1.5); knees/elbows x2 blood is an ASSUMPTION.
    // SMPL joints: 4,5 knees; 7,8 ankles; 10,11 feet; 12 neck; 15 head; 18,19 elbows; 20,21 wrists; 22,23 hands
    std::vector<float> out(size_t(kVerts) * 2, 0.0f);
    const float lnFace = std::log(11.0f), lnHand = std::log(1.9f), lnJoint = std::log(2.0f), lnSun = std::log(1.5f);
    for (int v = 0; v < kVerts; ++v) {
        const float* w = &m.weights[size_t(v) * kJoints];
        float face = std::min(1.0f, w[15] * 1.2f);
        float hand = std::min(1.0f, w[22] + w[23] + 0.7f * (w[20] + w[21]) + w[10] + w[11] + 0.5f * (w[7] + w[8]));
        float knee = std::min(1.0f, 2.0f * std::min(w[4] + w[1], w[4] + w[7]) + 2.0f * std::min(w[5] + w[2], w[5] + w[8]));
        float elbow = std::min(1.0f, 2.0f * std::min(w[18] + w[16], w[18] + w[20]) + 2.0f * std::min(w[19] + w[17], w[19] + w[21]));
        float sun = std::min(1.0f, w[22] + w[23] + 0.9f * (w[20] + w[21]) + 0.5f * (w[18] + w[19]) + w[15] + 0.7f * w[12]);
        out[v * 2] = lnFace * face + lnHand * hand + lnJoint * std::max(knee, elbow);
        out[v * 2 + 1] = lnSun * sun;
    }
    return out;
}

std::vector<uint8_t> buildBodyHairPatchAtlas(int res, uint32_t seed) {
    // Tileable RGBA8 body hair & micro-variance atlas (inspired by ZD-ECN zd_ecn_body_skin/microdetails/atlas_generator.py):
    //   R = tapered follicle strand alpha + fine vellus fuzz
    //   G = organic dermatological hair-patch density modulation
    //   B = LEADR sub-pixel slope variance (stabilizes skin highlights on HD 2000)
    //   A = follicle tangent tilt offset [0..1] -> [-0.35, +0.35] rad
    std::vector<float> strand(size_t(res) * res, 0.0f);
    std::mt19937 rng(seed);
    std::uniform_real_distribution<float> U(0.0f, 1.0f);

    const int nStrands = 1100;
    for (int s = 0; s < nStrands; ++s) {
        const float u0 = U(rng);
        const float v0 = U(rng);
        const float len = 0.022f + 0.030f * U(rng);
        const float ang = -1.5707963f + (U(rng) - 0.5f) * 0.52f;   // roughly distal (-Y in UV) with organic splay
        const float bend = (U(rng) - 0.5f) * 0.014f;
        const float wBase = (0.75f + 0.55f * U(rng)) / float(res);
        const float amp = 0.45f + 0.55f * U(rng);
        const int steps = 10;
        for (int k = 0; k < steps; ++k) {
            const float t = float(k) / float(steps - 1);
            const float taper = (1.0f - 0.85f * t) * std::sin(kPi * std::min(1.0f, t * 4.5f + 0.12f));
            const float uc = u0 + std::cos(ang) * len * t - std::sin(ang) * bend * t * t;
            const float vc = v0 + std::sin(ang) * len * t + std::cos(ang) * bend * t * t;
            const int px0 = int(std::floor(uc * res));
            const int py0 = int(std::floor(vc * res));
            const float radPx = std::max(0.85f, wBase * float(res) * (1.1f - 0.65f * t));
            for (int dy = -1; dy <= 1; ++dy) {
                for (int dx = -1; dx <= 1; ++dx) {
                    const int x = wrapi(px0 + dx, res);
                    const int y = wrapi(py0 + dy, res);
                    const float d = std::hypot(float(dx), float(dy)) / radPx;
                    const float w = amp * taper * std::exp(-d * d * 2.2f);
                    float& dst = strand[size_t(y) * res + size_t(x)];
                    dst = std::max(dst, w);
                }
            }
        }
    }

    std::vector<uint8_t> out(size_t(res) * res * 4, 0);
    for (int y = 0; y < res; ++y) {
        for (int x = 0; x < res; ++x) {
            const float u = float(x) / float(res);
            const float v = float(y) / float(res);
            const float patch = std::clamp(fbm(u * 4.0f, v * 4.0f, 4, 4, seed + 53u) * 1.25f - 0.12f, 0.0f, 1.0f);
            const float vellus = 0.04f + 0.06f * fbm(u * 12.0f, v * 12.0f, 12, 3, seed + 97u);
            const float leadr = std::clamp(0.18f + 0.55f * fbm(u * 8.0f, v * 8.0f, 8, 3, seed + 149u) + 0.35f * strand[size_t(y) * res + size_t(x)], 0.0f, 1.0f);
            const float tilt = std::clamp(0.5f + 0.45f * (fbm(u * 6.0f, v * 6.0f, 6, 3, seed + 211u) - 0.5f), 0.0f, 1.0f);
            const size_t o = (size_t(y) * res + size_t(x)) * 4;
            out[o + 0] = uint8_t(std::clamp((strand[size_t(y) * res + size_t(x)] * 0.92f + vellus) * 255.0f, 0.0f, 255.0f));
            out[o + 1] = uint8_t(std::clamp(patch * 255.0f, 0.0f, 255.0f));
            out[o + 2] = uint8_t(std::clamp(leadr * 255.0f, 0.0f, 255.0f));
            out[o + 3] = uint8_t(std::clamp(tilt * 255.0f, 0.0f, 255.0f));
        }
    }
    return out;
}

}  // namespace zdskin
