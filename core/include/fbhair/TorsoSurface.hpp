#pragma once
// The outside of the upper body as it is right now, for hair to lie on: posed skin and whatever is worn over it.
// The five body capsules of HeadModel are a generic bust. A running or bending back, or a shirt that stands off the skin,
// leaves them by centimetres, and long hair then sank under the shirt. This is a radius around the spine per height and
// direction, refilled from surface points each time the body moves (a fraction of a millisecond) and cheap to ask.

#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <vector>

namespace fbh {

struct TorsoSurface {
    static constexpr int kA = 48, kY = 36;       // directions around the spine, heights
    static constexpr float kDepth = 0.50f;       // how far down from `top`
    static constexpr float kFar = 1.0f;
    bool on = false;
    glm::vec3 top{0.0f};                         // on the spine at the base of the neck, rest head space
    std::vector<float> R;                        // kY * kA, metres
    glm::mat4 toRest{1.0f};                      // head space now -> rest head space of the torso
    glm::mat3 fromRest{1.0f};

    static float direction(float x, float z) {   // 0..kA, a quick atan2 (error under 0.3 degrees)
        const float ax = std::abs(x), az = std::abs(z), m = std::max(ax, az);
        if (m < 1e-7f) return 0.0f;
        const float a = std::min(ax, az) / m, s = a * a;
        float r = ((-0.0464964749f * s + 0.15931422f) * s - 0.327622764f) * s * a + a;
        if (ax > az) r = 1.57079637f - r;
        if (z < 0.0f) r = 3.14159274f - r;
        if (x < 0.0f) r = 6.28318531f - r;
        const float f = r * (float(kA) / 6.28318531f);
        return f >= float(kA) ? f - float(kA) : f;
    }

    // skin and cloth: points in world space; worldToRest brings them to the rest head space the hair was combed in.
    // Cloth counts where it lies over the skin (within `loose` of it), so a sleeve on a raised arm is no wall.
    void build(const std::vector<glm::vec3>& skin, const std::vector<glm::vec3>& cloth, const glm::mat4& worldToRest,
               const glm::vec3& topRest, float over = 0.003f, float loose = 0.07f) {
        top = topRest;
        R.assign(size_t(kA) * kY, 0.0f);
        auto put = [&](const std::vector<glm::vec3>& pts, const std::vector<float>* under, float add) {
            for (const glm::vec3& w : pts) {
                const glm::vec3 p = glm::vec3(worldToRest * glm::vec4(w, 1.0f)) - top;
                const float fy = -p.y * (float(kY - 1) / kDepth);
                if (fy < -0.5f || fy > float(kY) - 0.5f) continue;
                const float r = std::sqrt(p.x * p.x + p.z * p.z);
                const int row = std::clamp(int(fy + 0.5f), 0, kY - 1);
                const size_t i = size_t(row) * kA + size_t(int(direction(p.x, p.z) + 0.5f) % kA);
                if (under && ((*under)[i] <= 0.0f || r > (*under)[i] + (row < kY / 5 ? 1.8f : 1.0f) * loose)) continue;   // a collar riding up over the slope of the shoulders
                R[i] = std::max(R[i], r + add);
            }
            fill();
        };
        put(skin, nullptr, 0.0f);
        if (!cloth.empty()) { const std::vector<float> body = R; put(cloth, &body, over); }
        on = std::any_of(R.begin(), R.end(), [](float r) { return r > 0.0f; });
    }
    void place(const glm::mat4& torsoInHead) { toRest = glm::inverse(torsoInHead); fromRest = glm::mat3(torsoInHead); }

    // distance to the surface (negative inside) and the way out, both in head space; kFar above the shoulders
    float dist(const glm::vec3& q, glm::vec3& n) const {
        const glm::vec3 p = glm::vec3(toRest * glm::vec4(q, 1.0f)) - top;
        if (p.y > 0.0f) return kFar;
        const float r = std::sqrt(p.x * p.x + p.z * p.z);
        if (r > 0.34f || r < 1e-4f) return kFar;
        const float fy = std::min(-p.y * (float(kY - 1) / kDepth), float(kY) - 1.001f), fa = direction(p.x, p.z);
        const int y = int(fy), a = int(fa) % kA, b = (a + 1) % kA;
        const float ty = fy - float(y), ta = fa - std::floor(fa);
        const float* r0 = &R[size_t(y) * kA];
        const float* r1 = r0 + kA;
        const float up = r0[a] + (r0[b] - r0[a]) * ta, dn = r1[a] + (r1[b] - r1[a]) * ta;
        const float here = up + (dn - up) * ty;
        if (here <= 0.0f) return kFar;
        const float dy = -(dn - up) * (float(kY - 1) / kDepth);
        const float da = ((r0[b] - r0[a]) * (1.0f - ty) + (r1[b] - r1[a]) * ty) * (float(kA) / 6.28318531f) / r;
        const glm::vec3 out(p.x / r, 0.0f, p.z / r), side(p.z / r, 0.0f, -p.x / r);
        const glm::vec3 g = out - side * da - glm::vec3(0.0f, dy, 0.0f);
        const float l = glm::length(g);
        n = fromRest * (g / l);
        return (r - here) / l;
    }

private:
    void fill() {   // gaps between points: from the sides, then from the row above
        std::vector<float> o = R;
        for (int y = 0; y < kY; ++y) {
            float* r = &R[size_t(y) * kA];
            for (int a = 0; a < kA; ++a) {
                if (r[a] > 0.0f) continue;
                int l = 1, h = 1;
                while (l < kA && r[(a - l + kA) % kA] <= 0.0f) ++l;
                if (l == kA) break;
                while (r[(a + h) % kA] <= 0.0f) ++h;
                o[size_t(y) * kA + size_t(a)] = (r[(a - l + kA) % kA] * float(h) + r[(a + h) % kA] * float(l)) / float(l + h);
            }
        }
        for (int y = 1; y < kY; ++y)
            for (int a = 0; a < kA; ++a) if (o[size_t(y) * kA + size_t(a)] <= 0.0f) o[size_t(y) * kA + size_t(a)] = o[size_t(y - 1) * kA + size_t(a)];
        for (int y = 0; y < kY; ++y)   // soften, never inwards
            for (int a = 0; a < kA; ++a) {
                auto at = [&](int yy, int aa) { return o[size_t(std::clamp(yy, 0, kY - 1)) * kA + size_t((aa + kA) % kA)]; };
                R[size_t(y) * kA + size_t(a)] = std::max(at(y, a), 0.4f * at(y, a) + 0.15f * (at(y - 1, a) + at(y + 1, a) + at(y, a - 1) + at(y, a + 1)));
            }
    }
};

} // namespace fbh
