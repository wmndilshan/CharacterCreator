#pragma once
// CPU-generated skin assets. Every quantity is either measured/published data or a documented procedural model:
//  * Pre-integrated diffuse LUT (Penner & Borshukov 2011) from the d'Eon & Luebke (2007) six-Gaussian skin diffusion profile.
//  * Base albedo from a CIELAB skin colour (colorimetric measurements; default L*=63, a*=13, b*=16, ITA ~ 39 deg = "intermediate").
//  * Procedural, tileable micro-relief (pores + criss-cross skin lines) - an artistic model at physical scale, not measured data.
//  * Per-vertex mean curvature, ray-traced ambient occlusion and anatomical region weights from SMPL skinning weights.
#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "asset_cache.hpp"
#include "smpl_body.hpp"

namespace zdskin {

struct SkinProfile {                       // d'Eon & Luebke 2007 (GPU Gems 3, ch. 14) sum of Gaussians, variances in mm^2
    static constexpr int N = 6;
    static constexpr float var[N] = {0.0064f, 0.0484f, 0.187f, 0.567f, 1.99f, 7.41f};
    static constexpr float w[N][3] = {{0.233f, 0.455f, 0.649f}, {0.100f, 0.336f, 0.344f}, {0.118f, 0.198f, 0.000f},
                                      {0.113f, 0.007f, 0.007f}, {0.358f, 0.004f, 0.000f}, {0.078f, 0.000f, 0.000f}};
    static float radial(float d_mm, int ch);   // R(d) = sum_i w_i * exp(-d^2 / (2 v_i)) / (2 pi v_i)
};

constexpr float kLutMaxCurvaturePerMm = 0.2f;  // LUT v axis: curvature 0 .. 0.2 mm^-1 (radius >= 5 mm)

// RGB float LUT, size res_ndl x res_curv, u = 0.5*NdotL+0.5, v = curvature / kLutMaxCurvaturePerMm.
// Ring form (Penner & Borshukov 2011): the profile is integrated along one great circle only.
std::vector<float> buildPreintegratedLUT(int res_ndl, int res_curv);
// Sphere form (v2, default): full convolution of max(cos,0) with the radial profile over the whole sphere surface (chord distance),
// azimuth integrated in closed form. tools/sss_reference.cpp shows the ring form recovers only ~1/4 of the curvature-induced
// light wrap at r = 5-25 mm.
std::vector<float> buildPreintegratedLUTSphere(int res_ndl, int res_curv);
// disk-cache key of the sphere LUT: the body and the face (cc::rendering::RenderFeatures) share one cached integration
inline uint64_t preintegratedLutKey(int res_ndl, int res_curv) {
    uint64_t k = fnv1a("preintegrated-lut sphere v3 |" + std::to_string(res_ndl) + "x" + std::to_string(res_curv) + "|" +
                       std::to_string(kLutMaxCurvaturePerMm));
    k = fnv1a(SkinProfile::var, sizeof(SkinProfile::var), k);
    return fnv1a(SkinProfile::w, sizeof(SkinProfile::w), k);
}
// One direction of the separable screen-space blur (Jimenez et al. 2015) of the same profile: 8 x (r, g, b weight, distance in m);
// the first is the middle, the others count on both sides. width scales the distances.
std::array<float, 32> scatterKernel(float width);
// Tileable micro-relief: RGBA8 normal map (xyz in [0,1], a = cavity 0..1) of size res^2 covering tile_mm x tile_mm
std::vector<uint8_t> buildMicroReliefNormalMap(int res, float tile_mm, uint32_t seed);
// Tileable RGBA8 pigment map: r = hemoglobin mottling, g = melanin blotches/freckles, b,a = unused (0.5)
std::vector<uint8_t> buildPigmentMap(int res, uint32_t seed);
// Tileable RGBA8 anatomical body hair & micro-variance atlas (inspired by ZD-ECN):
// r = tapered follicle strand alpha, g = organic patch clumping density, b = LEADR slope variance, a = flow tilt
std::vector<uint8_t> buildBodyHairPatchAtlas(int res, uint32_t seed);

void lab_to_linear_srgb(float L, float a, float b, float rgb[3]);
std::vector<float> vertexMeanCurvature(const std::vector<float>& pos, const std::vector<float>& nrm, const std::vector<uint16_t>& faces); // 1/m
std::vector<float> vertexAmbientOcclusion(const std::vector<float>& pos, const std::vector<float>& nrm, const std::vector<uint16_t>& faces,
                                          int rays, float max_dist_m, uint32_t seed);
// per vertex: x = ln(blood-fraction ratio), y = ln(melanin ratio) relative to the inner arm (see skin_assets.cpp for sources)
std::vector<float> vertexRegionWeights(const SmplModel& m);
// Per-vertex areal stretch: sqrt(one-ring area posed / one-ring area rest). < 1 = compression (skin furrows deepen), > 1 = stretch (they flatten).
std::vector<float> vertexArealStretch(const std::vector<float>& posed, const std::vector<float>& rest, const std::vector<uint16_t>& faces);

}  // namespace zdskin
