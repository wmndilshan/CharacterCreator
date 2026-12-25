#include "WrinkleMap.hpp"

#include <algorithm>
#include <cmath>
#include <random>

namespace fb {
namespace {
struct Crease { int region; float depth, width; std::vector<glm::vec2> p; float lo[2], hi[2]; };   // metres; p in the frontal plane

float smooth(float a, float b, float x) { const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f); return t * t * (3.0f - 2.0f * t); }

// distance to the polyline and the position along it (0..1)
float distTo(const Crease& c, glm::vec2 q, float& along) {
    float best = 1e9f;
    for (size_t i = 0; i + 1 < c.p.size(); ++i) {
        const glm::vec2 e = c.p[i + 1] - c.p[i];
        const float t = std::clamp(glm::dot(q - c.p[i], e) / std::max(1e-12f, glm::dot(e, e)), 0.0f, 1.0f), d = glm::length(q - c.p[i] - e * t);
        if (d < best) { best = d; along = (float(i) + t) / float(c.p.size() - 1); }
    }
    return best;
}

std::vector<Crease> creases(const std::array<glm::vec3, 68>& L) {
    std::vector<Crease> out;
    std::mt19937 rng(7);
    std::uniform_real_distribution<float> U(-1.0f, 1.0f);
    glm::vec3 el(0), er(0);
    for (int l = 36; l < 42; ++l) { er += L[size_t(l)] / 6.0f; el += L[size_t(l + 6)] / 6.0f; }
    const float u = glm::length(el - er) / 0.062f;                   // 1 on an average head: every length below scales with it
    auto mm = [&](float x) { return 0.001f * x * u; };
    auto add = [&](int region, float depthMm, float widthMm, std::vector<glm::vec2> key, float wobbleMm) {
        // Catmull-Rom through the key points, with a slow wobble so that no line is a ruler line
        Crease c{region, mm(depthMm), mm(widthMm), {}, {1e9f, 1e9f}, {-1e9f, -1e9f}};
        const float ph = 3.0f * U(rng), f = 5.0f + 2.0f * U(rng);
        const int n = int(key.size());
        auto K = [&](int i) { return key[size_t(std::clamp(i, 0, n - 1))]; };
        for (int i = 0; i + 1 < n; ++i) for (int s = 0; s < 8; ++s) {
            const float t = float(s) / 8.0f, t2 = t * t, t3 = t2 * t;
            const glm::vec2 q = 0.5f * (2.0f * K(i) + (K(i + 1) - K(i - 1)) * t + (2.0f * K(i - 1) - 5.0f * K(i) + 4.0f * K(i + 1) - K(i + 2)) * t2 + (3.0f * K(i) - K(i - 1) - 3.0f * K(i + 1) + K(i + 2)) * t3);
            const glm::vec2 dir = glm::normalize(K(i + 1) - K(i) + glm::vec2(1e-9f, 0));
            c.p.push_back(q + glm::vec2(-dir.y, dir.x) * (mm(wobbleMm) * std::sin(ph + f * (float(i) + t))));
        }
        c.p.push_back(key.back());
        for (const auto& q : c.p) { c.lo[0] = std::min(c.lo[0], q.x); c.lo[1] = std::min(c.lo[1], q.y); c.hi[0] = std::max(c.hi[0], q.x); c.hi[1] = std::max(c.hi[1], q.y); }
        out.push_back(c);
    };
    const float cx = L[27].x;
    // 0 forehead: long lines over the brows, following their arch, broken now and then
    const float browTop = std::max(L[19].y, L[24].y);
    for (int i = 0; i < 5; ++i) {
        const float y = browTop + mm(12.0f + 8.0f * float(i) + 1.2f * U(rng)), half = mm(40.0f - 3.0f * float(std::abs(i - 1)) + 3.0f * U(rng)), arch = mm(3.6f - 0.6f * float(i)), off = mm(4.0f * U(rng));
        std::vector<glm::vec2> k;
        for (int s = -4; s <= 4; ++s) { const float t = float(s) / 4.0f; k.push_back({cx + off + t * half, y + arch * (std::sin(3.14159f * std::abs(t)) - 0.9f * t * t) + mm(0.7f * U(rng))}); }
        add(0, i == 4 ? 0.26f : 0.40f, 1.25f, k, 0.5f);
        if (i < 4) add(0, 0.16f, 0.8f, {{cx + off - 0.7f * half, y + mm(4.0f)}, {cx + off - 0.25f * half, y + mm(4.6f)}, {cx + off + 0.1f * half, y + mm(3.8f)}}, 0.4f);
    }
    // 1 frown: two upright folds between the brows, a short third, one across the root of the nose
    const float ny = L[27].y;
    add(1, 0.40f, 1.25f, {{cx + mm(5.4f), ny + mm(3)}, {cx + mm(6.4f), ny + mm(11)}, {cx + mm(5.6f), ny + mm(20)}}, 0.3f);
    add(1, 0.34f, 1.2f, {{cx - mm(5.8f), ny + mm(3)}, {cx - mm(6.6f), ny + mm(10)}, {cx - mm(6.2f), ny + mm(18)}}, 0.3f);
    add(1, 0.22f, 1.0f, {{cx + mm(1.2f), ny + mm(8)}, {cx + mm(0.8f), ny + mm(16)}}, 0.3f);
    add(1, 0.28f, 1.2f, {{cx - mm(7), ny + mm(0.5f)}, {cx, ny - mm(0.8f)}, {cx + mm(7), ny + mm(0.5f)}}, 0.2f);
    for (int s = 0; s < 2; ++s) {
        const float g = s ? -1.0f : 1.0f;                            // left: +x
        const glm::vec2 inner = L[s ? 39 : 42], outer = L[s ? 36 : 45], low = 0.5f * (glm::vec2(L[s ? 40 : 47]) + glm::vec2(L[s ? 41 : 46])), wing = L[s ? 31 : 35], corner = L[s ? 48 : 54];
        // 2 under the eye
        add(2, 0.34f, 1.6f, {inner + glm::vec2(g * mm(0.5f), -mm(3.5f)), glm::mix(inner, low, 0.6f) + glm::vec2(0, -mm(7)), low + glm::vec2(g * mm(4), -mm(8.5f)), outer + glm::vec2(g * mm(1), -mm(8))}, 0.3f);
        add(2, 0.18f, 0.9f, {inner + glm::vec2(g * mm(3), -mm(3.2f)), low + glm::vec2(0, -mm(4.4f)), outer + glm::vec2(-g * mm(1), -mm(4.0f))}, 0.3f);
        // 3 bunny lines on the side of the nose
        for (int i = 0; i < 3; ++i) add(3, 0.32f, 1.1f, {{cx + g * mm(4.2f + 0.8f * float(i)), ny - mm(6.0f + 4.2f * float(i))}, {cx + g * mm(8.2f + 0.9f * float(i)), ny - mm(3.6f + 4.4f * float(i))}, {cx + g * mm(11.5f + float(i)), ny - mm(2.8f + 4.8f * float(i))}}, 0.25f);
        // 4 / 5 crow's feet: a fan from the outer corner
        for (int i = 0; i < 5; ++i) {
            const float an = glm::radians(38.0f - 19.0f * float(i) + 4.0f * U(rng)), len = 15.0f + 4.0f * U(rng) - 1.5f * float(std::abs(i - 2));
            const glm::vec2 dir(g * std::cos(an), std::sin(an)), st = outer + dir * mm(5.5f) + glm::vec2(0, mm(1.0f));
            add(s ? 5 : 4, 0.34f, 1.05f, {st, st + dir * mm(0.5f * len) + glm::vec2(0, -mm(0.8f)), st + dir * mm(len) + glm::vec2(0, -mm(2.4f))}, 0.35f);
        }
        // 6 / 7 smile line
        add(s ? 7 : 6, 0.62f, 2.4f, {wing + glm::vec2(g * mm(4.5f), mm(4)), glm::mix(wing, corner, 0.40f) + glm::vec2(g * mm(8.0f), mm(1.5f)), corner + glm::vec2(g * mm(8.5f), mm(2)), corner + glm::vec2(g * mm(9.0f), -mm(6))}, 0.3f);
        // 8 cheek lines, outside the smile line
        add(8, 0.30f, 1.5f, {glm::mix(wing, corner, 0.45f) + glm::vec2(g * mm(16), mm(2)), corner + glm::vec2(g * mm(16.5f), mm(0)), corner + glm::vec2(g * mm(15), -mm(10))}, 0.4f);
        add(8, 0.20f, 1.3f, {corner + glm::vec2(g * mm(23), mm(7)), corner + glm::vec2(g * mm(23), -mm(3)), corner + glm::vec2(g * mm(20.5f), -mm(12))}, 0.4f);
        // 10 marionette: from the mouth corner down
        add(10, 0.46f, 1.7f, {corner + glm::vec2(g * mm(2.5f), -mm(1.5f)), corner + glm::vec2(g * mm(4.6f), -mm(8)), corner + glm::vec2(g * mm(4.2f), -mm(17))}, 0.3f);
    }
    // 9 lip lines: fine, across the lip border
    const float hw = 0.5f * std::abs(L[54].x - L[48].x), mx = 0.5f * (L[54].x + L[48].x);
    for (int i = -4; i <= 4; ++i) {
        const float t = float(i) / 5.0f, x = mx + t * hw * 1.05f + mm(0.6f * U(rng));
        const float top = L[51].y - std::abs(t) * mm(3.0f), bot = L[57].y + t * t * mm(4.0f);
        add(9, 0.20f, 0.85f, {{x, top + mm(0.6f)}, {x + t * mm(1.0f), top + mm(4.0f)}, {x + t * mm(2.2f), top + mm(7.5f + 1.5f * U(rng))}}, 0.15f);
        if (std::abs(i) < 4) add(9, 0.16f, 0.85f, {{x, bot - mm(0.6f)}, {x + t * mm(0.8f), bot - mm(4.5f + U(rng))}}, 0.15f);
    }
    // 11 chin: small pits
    const glm::vec2 chin(L[8].x, 0.42f * L[57].y + 0.58f * L[8].y);
    for (int i = 0; i < 26; ++i) {
        const float r = mm(12.5f) * std::sqrt(0.5f + 0.5f * U(rng)), a = 3.14159f * U(rng);
        const glm::vec2 q = chin + glm::vec2(r * std::cos(a), 0.78f * r * std::sin(a));
        add(11, 0.34f, 1.9f, {q, q + glm::vec2(mm(0.9f * U(rng)), mm(0.9f * U(rng)))}, 0.0f);
    }
    // 12 neck: long lines around it
    for (int i = 0; i < 3; ++i) {
        const float y = L[8].y - mm(24.0f + 13.0f * float(i)), half = mm(44.0f + 2.0f * U(rng));
        std::vector<glm::vec2> k;
        for (int s = -3; s <= 3; ++s) { const float t = float(s) / 3.0f; k.push_back({cx + t * half, y + mm(5.0f) * t * t + mm(1.0f * U(rng))}); }
        add(12, 0.42f, 1.7f, k, 0.5f);
    }
    return out;
}
}  // namespace

void WrinkleMap::build(const FaceMeshData& mesh, const std::array<glm::vec3, 68>& lm) {
    const std::vector<Crease> cr = creases(lm);
    const auto& R = mesh.restPositions;
    nV_ = R.size();
    const float zMin = lm[0].z - 0.030f;
    // how much a vertex belongs to a region: 1 on its lines, 0 a finger's width away
    for (auto& w : weight_) w.clear();
    std::vector<uint8_t> skin(nV_, 0);
    std::vector<std::array<uint32_t, 3>> tri;
    std::vector<uint32_t> gpuTri;
    for (const auto& g : mesh.drawGroups) {
        if (g.materialName != "Material_Skin") continue;
        for (uint32_t k = g.indexOffset; k + 2 < g.indexOffset + g.indexCount; k += 3) {
            const glm::vec3 a = R[mesh.gpuToSourceVertex[mesh.gpuIndices[k]]], b = R[mesh.gpuToSourceVertex[mesh.gpuIndices[k + 1]]], c = R[mesh.gpuToSourceVertex[mesh.gpuIndices[k + 2]]];
            const glm::vec3 n = glm::cross(b - a, c - a);
            if (n.z <= 0.0f || (a.z + b.z + c.z) / 3.0f < zMin) continue;
            gpuTri.push_back(k);
            for (int q = 0; q < 3; ++q) skin[mesh.gpuToSourceVertex[mesh.gpuIndices[k + uint32_t(q)]]] = 1;
        }
    }
    for (size_t i = 0; i < nV_; ++i) {
        if (!skin[i]) continue;
        std::array<float, kWrinkleRegions> d;
        d.fill(1e9f);
        float t;
        for (const auto& c : cr) d[size_t(c.region)] = std::min(d[size_t(c.region)], distTo(c, glm::vec2(R[i]), t));
        for (int r = 0; r < kWrinkleRegions; ++r) { const float w = 1.0f - smooth(0.0045f, 0.0095f, d[size_t(r)]); if (w > 0.0f) weight_[size_t(r)].push_back({int(i), w}); }
    }
    // rasterise height (metres) into the UVs, then turn it into slopes
    constexpr int N = 2048;
    std::vector<float> h(size_t(N) * N, 0.0f), scale(size_t(N) * N, 0.0f);
    const int nt = int(gpuTri.size());
    #pragma omp parallel for schedule(dynamic, 64)
    for (int ti = 0; ti < nt; ++ti) {
        const uint32_t k = gpuTri[size_t(ti)];
        glm::vec3 P[3]; glm::vec2 T[3];
        for (uint32_t q = 0; q < 3; ++q) { const uint32_t gi = mesh.gpuIndices[k + q]; P[q] = R[mesh.gpuToSourceVertex[gi]]; T[q] = mesh.gpuVertices[gi].texCoord * float(N); }
        const float den = (T[1].x - T[0].x) * (T[2].y - T[0].y) - (T[2].x - T[0].x) * (T[1].y - T[0].y);
        if (std::abs(den) < 1e-6f) continue;
        const glm::vec2 lo = glm::min(P[0], glm::min(P[1], P[2])), hi = glm::max(P[0], glm::max(P[1], P[2]));
        std::vector<const Crease*> near;
        for (const auto& c : cr) { const float m = 3.5f * c.width; if (c.hi[0] + m > lo.x && c.lo[0] - m < hi.x && c.hi[1] + m > lo.y && c.lo[1] - m < hi.y) near.push_back(&c); }
        const float mPerTexel = std::sqrt(glm::length(glm::cross(P[1] - P[0], P[2] - P[0])) / std::abs(den));
        const int x0 = std::max(0, int(std::floor(std::min({T[0].x, T[1].x, T[2].x})))), x1 = std::min(N - 1, int(std::ceil(std::max({T[0].x, T[1].x, T[2].x}))));
        const int y0 = std::max(0, int(std::floor(std::min({T[0].y, T[1].y, T[2].y})))), y1 = std::min(N - 1, int(std::ceil(std::max({T[0].y, T[1].y, T[2].y}))));
        for (int y = y0; y <= y1; ++y) for (int x = x0; x <= x1; ++x) {
            const glm::vec2 q(float(x) + 0.5f, float(y) + 0.5f);
            const float v = ((q.x - T[0].x) * (T[2].y - T[0].y) - (T[2].x - T[0].x) * (q.y - T[0].y)) / den, w = ((T[1].x - T[0].x) * (q.y - T[0].y) - (q.x - T[0].x) * (T[1].y - T[0].y)) / den, u = 1 - v - w;
            if (u < -0.02f || v < -0.02f || w < -0.02f) continue;
            const glm::vec2 p = glm::vec2(P[0]) * u + glm::vec2(P[1]) * v + glm::vec2(P[2]) * w;
            float z = 0.0f;
            for (const Crease* c : near) {
                float t = 0;
                const float d = distTo(*c, p, t) / c->width;
                if (d > 3.4f) continue;
                const float fade = c->region == 11 ? 1.0f : smooth(0.0f, 0.22f, t) * (1.0f - smooth(0.74f, 1.0f, t));
                z += c->depth * fade * (-std::exp(-d * d * 2.2f) + 0.42f * std::exp(-(d - 1.35f) * (d - 1.35f) * 2.0f));   // a groove between two soft ridges
            }
            h[size_t(y) * N + size_t(x)] = z;
            scale[size_t(y) * N + size_t(x)] = mPerTexel;
        }
    }
    std::vector<unsigned char> px(size_t(N) * N * 3);
    #pragma omp parallel for schedule(static)
    for (int y = 0; y < N; ++y) for (int x = 0; x < N; ++x) {
        const size_t i = size_t(y) * N + size_t(x);
        float sx = 0, sy = 0;
        if (scale[i] > 0 && x > 0 && y > 0 && x < N - 1 && y < N - 1 && scale[i - 1] > 0 && scale[i + 1] > 0 && scale[i - N] > 0 && scale[i + N] > 0) {
            sx = -(h[i + 1] - h[i - 1]) / (2.0f * scale[i]);
            sy = -(h[i + N] - h[i - N]) / (2.0f * scale[i]);
        }
        px[3 * i] = (unsigned char)std::lround(127.5f + 127.0f * std::clamp(sx, -1.0f, 1.0f));
        px[3 * i + 1] = (unsigned char)std::lround(127.5f + 127.0f * std::clamp(sy, -1.0f, 1.0f));
        px[3 * i + 2] = (unsigned char)std::lround(255.0f * std::clamp(-h[i] / 0.0006f, 0.0f, 1.0f));        // depth of the groove: it is darker
    }
    if (!tex_) glGenTextures(1, &tex_);
    glBindTexture(GL_TEXTURE_2D, tex_);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB8, N, N, 0, GL_RGB, GL_UNSIGNED_BYTE, px.data());
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glGenerateMipmap(GL_TEXTURE_2D);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glBindTexture(GL_TEXTURE_2D, 0);
}

void WrinkleMap::apply(FaceMeshData& mesh, const ExpressionParams& ex) const {
    if (nV_ != mesh.restPositions.size()) return;
    float a[kWrinkleRegions];
    wrinkleAmounts(ex, a);
    mesh.vertexResearch.assign(nV_, 0.0f);
    for (int r = 0; r < kWrinkleRegions; ++r)
        if (a[r] > 0.004f) for (const auto& [i, w] : weight_[size_t(r)]) { float& v = mesh.vertexResearch[size_t(i)]; v = std::max(v, w * a[r]); }
}

}  // namespace fb
