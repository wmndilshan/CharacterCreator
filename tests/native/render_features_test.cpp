// Scene lighting features without a GL context: key-light shadow fitting (cc/rendering/ShadowMath.hpp) and the physical
// properties of the pre-integrated skin LUT the face and body share (body/skin_assets.hpp).
#include "cc/rendering/ShadowMath.hpp"
#include "body/skin_assets.hpp"

#include <glm/glm.hpp>

#include <cmath>
#include <cstdio>
#include <string>

static int gFails = 0;
#define CHECK(cond, ...)                                                   \
    do {                                                                   \
        if (!(cond)) {                                                     \
            std::printf("FAIL %s:%d  %s  ", __FILE__, __LINE__, #cond);    \
            std::printf(__VA_ARGS__);                                      \
            std::printf("\n");                                             \
            ++gFails;                                                      \
        }                                                                  \
    } while (0)

using namespace cc::rendering;

static glm::vec3 project(const ShadowFit& f, const glm::vec3& p) {
    glm::vec4 c = f.viewProj * glm::vec4(p, 1.0f);
    return glm::vec3(c) / c.w;
}

static void testShadowFit() {
    const glm::vec3 L = glm::normalize(glm::vec3(0.4f, 0.5f, 0.75f));
    const glm::vec3 C(0.01f, 1.62f, 0.05f);
    const float R = 0.3f;
    const int res = 2048;
    const ShadowFit f = fitDirectionalShadow(L, C, R, 1.2f, res);
    CHECK(std::fabs(f.texelWorld - 2.0f * R / res) < 1e-7f, "texel %g", f.texelWorld);
    CHECK(std::fabs(f.depthRange - 2.0f * (R + 1.2f)) < 1e-5f, "depth range %g", f.depthRange);

    // the centre lands within one texel of the map centre (snapping moves it by < 1 texel), at mid depth
    const glm::vec3 pc = project(f, C);
    const float ndcTexel = 2.0f / res;
    CHECK(std::fabs(pc.x) <= ndcTexel && std::fabs(pc.y) <= ndcTexel, "centre ndc %g %g", pc.x, pc.y);
    CHECK(std::fabs(pc.z) < 0.05f, "centre depth %g", pc.z);

    // every point of the sphere is inside the map
    const glm::vec3 axes[6] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    for (const auto& a : axes) {
        const glm::vec3 p = project(f, C + a * (R * 0.98f));
        CHECK(std::fabs(p.x) <= 1.0f && std::fabs(p.y) <= 1.0f && std::fabs(p.z) <= 1.0f, "sphere point outside %g %g %g", p.x, p.y, p.z);
    }
    // a caster 1 m towards the light (still inside the padded depth range) is nearer the light than the centre
    const glm::vec3 pn = project(f, C + L * 1.0f);
    CHECK(pn.z < pc.z && pn.z > -1.0f, "light-side caster depth %g vs %g", pn.z, pc.z);
    // a point straight along the light direction projects onto the same texel (orthographic, directional)
    const glm::vec3 pa = project(f, C + L * 0.2f);
    CHECK(std::fabs(pa.x - pc.x) < 1e-4f && std::fabs(pa.y - pc.y) < 1e-4f, "directional projection drift %g %g", pa.x - pc.x, pa.y - pc.y);

    // texel snapping: moving the fitted centre by a fraction of a texel moves a fixed world point by a whole number of texels
    const glm::vec3 P = C + glm::vec3(0.05f, -0.03f, 0.02f);
    const glm::vec3 p0 = project(f, P);
    for (float frac : {0.13f, 0.37f, 0.71f, 2.4f}) {
        const ShadowFit g = fitDirectionalShadow(L, C + glm::vec3(frac * f.texelWorld, 0.0f, 0.0f), R, 1.2f, res);
        const glm::vec3 p1 = project(g, P);
        const float dx = (p1.x - p0.x) / ndcTexel, dy = (p1.y - p0.y) / ndcTexel;
        CHECK(std::fabs(dx - std::round(dx)) < 0.02f && std::fabs(dy - std::round(dy)) < 0.02f, "shift %.2f texel: moved %.4f %.4f texels", frac, dx, dy);
    }
    // vertical light: the basis switches its up vector, no NaN
    const ShadowFit v = fitDirectionalShadow(glm::vec3(0, 1, 0), C, R, 1.2f, res);
    const glm::vec3 pv = project(v, C);
    CHECK(std::isfinite(pv.x) && std::isfinite(pv.y) && std::fabs(pv.x) <= ndcTexel, "vertical light %g %g", pv.x, pv.y);

    // framing: a face close-up gets sub-millimetre texels at 2048, a full body still fits, extremes clamp
    const float rFace = shadowRadiusForFraming(0.72f, 26.5f, 1.6f);
    const float rBody = shadowRadiusForFraming(4.0f, 30.0f, 1.6f);
    CHECK(rFace > 0.14f && rFace < 0.45f && 2.0f * rFace / 2048.0f * 1000.0f < 0.45f, "face radius %g", rFace);
    CHECK(rBody >= 1.0f && rBody <= 1.30f, "body radius %g", rBody);
    CHECK(shadowRadiusForFraming(0.05f, 20.0f, 1.0f) == 0.14f && shadowRadiusForFraming(50.0f, 60.0f, 2.0f) == 1.30f, "clamps");
    CHECK(shadowResolutionForTier(0) == 1024 && shadowResolutionForTier(1) == 2048 && shadowResolutionForTier(2) == 2048 &&
          shadowResolutionForTier(3) == 4096, "tier resolutions");
}

static void testSkinLut() {
    const int W = 64, H = 32;
    const std::vector<float> lut = zdskin::buildPreintegratedLUTSphere(W, H);
    CHECK(lut.size() == size_t(W) * H * 3, "size %zu", lut.size());
    auto at = [&](int x, int y, int c) { return lut[(size_t(y) * W + x) * 3 + c]; };
    // flat skin (bottom row, radius ~6 m) is Lambert: max(N.L, 0)
    float worst = 0.0f;
    for (int x = 0; x < W; ++x) {
        const float ndl = 2.0f * (x + 0.5f) / W - 1.0f;
        for (int c = 0; c < 3; ++c) worst = std::max(worst, std::fabs(at(x, 0, c) - std::max(ndl, 0.0f)));
    }
    CHECK(worst < 0.03f, "flat row deviates from Lambert by %g", worst);
    // energy: a convolution of max(cos, 0) with a normalised profile never exceeds 1 nor goes negative
    for (float v : lut) CHECK(v >= -1e-5f && v <= 1.0f + 1e-3f, "out of range %g", v);
    // monotone in N.L for every curvature and channel
    for (int y = 0; y < H; ++y)
        for (int c = 0; c < 3; ++c)
            for (int x = 1; x < W; ++x) CHECK(at(x, y, c) + 1e-4f >= at(x - 1, y, c), "not monotone y=%d c=%d x=%d", y, c, x);
    // curved skin (top row, radius 5 mm): light wraps past the terminator, red (longest mean free path) the most
    const int xt = W / 2;   // N.L ~ 0
    CHECK(at(xt, H - 1, 0) > at(xt, 0, 0) + 0.02f, "no wrap at terminator: %g vs %g", at(xt, H - 1, 0), at(xt, 0, 0));
    CHECK(at(xt, H - 1, 0) > at(xt, H - 1, 1) && at(xt, H - 1, 1) >= at(xt, H - 1, 2) - 1e-4f,
          "terminator colour order r %g g %g b %g", at(xt, H - 1, 0), at(xt, H - 1, 1), at(xt, H - 1, 2));
    // the cache key keeps its historical value (an existing cache/body/preintegrated_lut.zdcache stays valid)
    uint64_t old = zdskin::fnv1a("preintegrated-lut sphere v3 |" + std::to_string(256) + "x" + std::to_string(128) + "|" +
                                 std::to_string(zdskin::kLutMaxCurvaturePerMm));
    old = zdskin::fnv1a(zdskin::SkinProfile::var, sizeof(zdskin::SkinProfile::var), old);
    old = zdskin::fnv1a(zdskin::SkinProfile::w, sizeof(zdskin::SkinProfile::w), old);
    CHECK(old == zdskin::preintegratedLutKey(256, 128), "LUT cache key changed");
}

static void testScatterKernel() {
    const auto k = zdskin::scatterKernel(1.0f), wide = zdskin::scatterKernel(2.0f);
    double sum[3] = {0, 0, 0}, var[3] = {0, 0, 0};
    for (int i = 0; i < 8; ++i)
        for (int c = 0; c < 3; ++c) {
            const double w = k[i * 4 + c] * (i ? 2.0 : 1.0), mm = k[i * 4 + 3] * 1e3;
            sum[c] += w;
            var[c] += w * mm * mm;
        }
    for (int c = 0; c < 3; ++c) CHECK(std::fabs(sum[c] - 1.0) < 1e-4, "channel %d sums to %g", c, sum[c]);
    CHECK(var[0] > 5 * var[1] && var[1] > var[2], "spread r %g g %g b %g mm2", var[0], var[1], var[2]);
    CHECK(std::fabs(var[0] - 1.38) < 0.25, "red variance %g, the profile has 1.38 mm2", var[0]);
    CHECK(std::fabs(wide[31] - 2.0f * k[31]) < 1e-7f && wide[0] == k[0], "width scales distances only");
}

int main() {
    testShadowFit();
    testSkinLut();
    testScatterKernel();
    if (gFails) { std::printf("render_features_test: %d failure(s)\n", gFails); return 1; }
    std::printf("render_features_test: all checks passed\n");
    return 0;
}
