#include "HairRenderer.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <fstream>
#ifdef _OPENMP
#include <omp.h>
#endif

namespace fb {

static inline int16_t packSnorm16(float x) {
    float c = std::clamp(x, -1.0f, 1.0f);
    return static_cast<int16_t>(std::lround(c * 32767.0f));
}

HairRenderer::~HairRenderer() {
    cleanup();
}

void HairRenderer::cleanup() {
    auto delTex = [](GLuint& t) { if (t != 0) { glDeleteTextures(1, &t); t = 0; } };
    auto delBuf = [](GLuint& b) { if (b != 0) { glDeleteBuffers(1, &b); b = 0; } };
    auto delVao = [](GLuint& v) { if (v != 0) { glDeleteVertexArrays(1, &v); v = 0; } };

    delTex(chiangLutTex_);
    delTex(lightVolTex3D_);
    delTex(densityTex3D_);
    delBuf(splitStaticVbo_);
    for (int i = 0; i < 2; ++i) {
        delBuf(splitDynVbo_[i]);
        delVao(splitVao_[i]);
    }
    activeSplitIdx_ = 0;
    delBuf(ribEboSoft_);
    delBuf(ribEboFast_);
    delBuf(ribEboMed_);
    delBuf(ribEbo_);
    delBuf(ribVbo_);
    delVao(ribVao_);
    delBuf(lineEboPreview_);
    delBuf(lineEbo_);
    delBuf(lineVbo_);
    delVao(lineVao_);

    smoothDensity_.clear();
    streamBuf_.clear();
    dynStreamBuf_.clear();
    loaded_ = false;
    isV2_ = false;
    lightVolValid_ = false;
    lastLutBeta_ = -1.0f;
    strandCount_ = 0;
    fastStrandCount_ = 0;
    medStrandCount_ = 0;
    ptsPerStrand_ = 0;
    vertexCount_ = 0;
    ribIndexCount_ = 0;
    ribMedIndexCount_ = 0;
    ribFastIndexCount_ = 0;
    ribSoftIndexCount_ = 0;
    lineIndexCount_ = 0;
    linePreviewIndexCount_ = 0;
    densityBuildMs_ = 0.0;
    lightVolBuildMs_ = 0.0;
    vboUploadMs_ = 0.0;
    chiangLutBuildMs_ = 0.0;
}

void HairRenderer::updateChiangLut(float betaM) {
    if (chiangLutTex_ != 0 && std::abs(betaM - lastLutBeta_) < 1e-4f) return;
    auto t0 = std::chrono::high_resolution_clock::now();
    constexpr float PI = 3.14159265359f;
    auto mNorm = [&](float x, float b) -> float {
        float s = std::max(0.05f, b);
        return 0.5f * std::exp(-(x * x) / (2.0f * s * s)) / (std::sqrt(2.0f * PI) * s);
    };

    std::vector<float> lut(static_cast<size_t>(LUT_N) * LUT_N * 4, 0.0f);
    float alpha = -2.8f * PI / 180.0f;
    for (int iy = 0; iy < LUT_N; ++iy) {
        float sinO = std::clamp((float(iy) + 0.5f) / float(LUT_N) * 2.0f - 1.0f, -0.995f, 0.995f);
        float thO = std::asin(sinO);
        for (int ix = 0; ix < LUT_N; ++ix) {
            float sinI = std::clamp((float(ix) + 0.5f) / float(LUT_N) * 2.0f - 1.0f, -0.995f, 0.995f);
            float thI = std::asin(sinI);
            float thH = 0.5f * (thI + thO);
            float cosD = std::cos(0.5f * (thO - thI));
            float M_R   = mNorm(thH - alpha,        betaM * 0.72f);
            float M_TT  = mNorm(thH + 0.5f * alpha, betaM * 1.00f);
            float M_TRT = mNorm(thH + 1.5f * alpha, betaM * 1.45f);
            float F     = std::min(0.32f, 0.0465f + 0.9535f * std::pow(std::clamp(1.0f - std::abs(cosD), 0.0f, 1.0f), 5.0f));
            size_t base = (static_cast<size_t>(iy) * LUT_N + ix) * 4;
            lut[base + 0] = M_R;
            lut[base + 1] = M_TT;
            lut[base + 2] = M_TRT;
            lut[base + 3] = F;
        }
    }

    if (chiangLutTex_ == 0) {
        glGenTextures(1, &chiangLutTex_);
        glBindTexture(GL_TEXTURE_2D, chiangLutTex_);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, LUT_N, LUT_N, 0, GL_RGBA, GL_FLOAT, lut.data());
    } else {
        glBindTexture(GL_TEXTURE_2D, chiangLutTex_);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, LUT_N, LUT_N, GL_RGBA, GL_FLOAT, lut.data());
    }
    glBindTexture(GL_TEXTURE_2D, 0);
    lastLutBeta_ = betaM;
    auto t1 = std::chrono::high_resolution_clock::now();
    chiangLutBuildMs_ = std::chrono::duration<double, std::milli>(t1 - t0).count();
}

void HairRenderer::bindChiangLut(GLuint textureUnit) const {
    if (chiangLutTex_ == 0) return;
    glActiveTexture(GL_TEXTURE0 + textureUnit);
    glBindTexture(GL_TEXTURE_2D, chiangLutTex_);
}

void HairRenderer::buildRawDensityGrid(const std::vector<HairVertexV2>& verts) {
    auto t0 = std::chrono::high_resolution_clock::now();
    constexpr int N = VOL_N;
    glm::vec3 bmin(1e9f), bmax(-1e9f);
    for (const auto& v : verts) {
        bmin = glm::min(bmin, v.pos);
        bmax = glm::max(bmax, v.pos);
    }
    glm::vec3 padMin(0.032f, 0.048f, 0.035f);
    glm::vec3 padMax(0.032f, 0.025f, 0.048f);
    volMin_ = bmin - padMin;
    volMax_ = bmax + padMax;
    glm::vec3 ext = glm::max(volMax_ - volMin_, glm::vec3(1e-4f));
    glm::vec3 invExt = glm::vec3(float(N - 1)) / ext;

    std::vector<float> grid(static_cast<size_t>(N) * N * N, 0.0f);
    for (const auto& v : verts) {
        glm::vec3 g = (v.pos - volMin_) * invExt;
        int ix = std::clamp(static_cast<int>(g.x), 0, N - 1);
        int iy = std::clamp(static_cast<int>(g.y), 0, N - 1);
        int iz = std::clamp(static_cast<int>(g.z), 0, N - 1);
        float w = std::clamp(v.radScale, 0.25f, 1.3f);
        grid[(static_cast<size_t>(iz) * N + iy) * N + ix] += w;
    }

    float voxelVol = (ext.x / N) * (ext.y / N) * (ext.z / N);
    float normScale = 1.0f / std::max(1.0f, float(verts.size()) * voxelVol * 80.0f);
    for (float& d : grid) {
        d = std::min(1.0f, std::log1p(d * normScale * 44.0f) * 0.46f);
    }

    std::vector<float> tmp(grid.size(), 0.0f);
    auto idx = [&](int x, int y, int z) -> size_t {
        return (static_cast<size_t>(z) * N + y) * N + x;
    };
    for (int pass = 0; pass < 2; ++pass) {
        #pragma omp parallel for schedule(static)
        for (int z = 0; z < N; ++z)
            for (int y = 0; y < N; ++y)
                for (int x = 0; x < N; ++x)
                    tmp[idx(x, y, z)] = grid[idx(x, y, z)] * 0.5f
                                      + grid[idx(std::max(0, x - 1), y, z)] * 0.25f
                                      + grid[idx(std::min(N - 1, x + 1), y, z)] * 0.25f;
        #pragma omp parallel for schedule(static)
        for (int z = 0; z < N; ++z)
            for (int y = 0; y < N; ++y)
                for (int x = 0; x < N; ++x)
                    grid[idx(x, y, z)] = tmp[idx(x, y, z)] * 0.5f
                                       + tmp[idx(x, std::max(0, y - 1), z)] * 0.25f
                                       + tmp[idx(x, std::min(N - 1, y + 1), z)] * 0.25f;
        #pragma omp parallel for schedule(static)
        for (int z = 0; z < N; ++z)
            for (int y = 0; y < N; ++y)
                for (int x = 0; x < N; ++x)
                    tmp[idx(x, y, z)] = grid[idx(x, y, z)] * 0.5f
                                      + grid[idx(x, y, std::max(0, z - 1))] * 0.25f
                                      + grid[idx(x, y, std::min(N - 1, z + 1))] * 0.25f;
        grid.swap(tmp);
    }

    smoothDensity_ = std::move(grid);

    glGenTextures(1, &densityTex3D_);
    glBindTexture(GL_TEXTURE_3D, densityTex3D_);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage3D(GL_TEXTURE_3D, 0, GL_R16F, N, N, N, 0, GL_RED, GL_FLOAT, smoothDensity_.data());
    glBindTexture(GL_TEXTURE_3D, 0);

    auto t1 = std::chrono::high_resolution_clock::now();
    densityBuildMs_ = std::chrono::duration<double, std::milli>(t1 - t0).count();
}

void HairRenderer::updateLightingVolume(const glm::vec3& keyDirIn, const glm::vec3& rimDirIn) {
    if (smoothDensity_.empty()) return;
    glm::vec3 keyDir = glm::normalize(keyDirIn);
    glm::vec3 rimDir = glm::normalize(rimDirIn);
    if (lightVolValid_ &&
        glm::dot(keyDir, lastKeyDir_) > 0.9995f &&
        glm::dot(rimDir, lastRimDir_) > 0.9995f) {
        return;
    }

    auto t0 = std::chrono::high_resolution_clock::now();
    constexpr int N = VOL_N;
    glm::vec3 ext = glm::max(volMax_ - volMin_, glm::vec3(1e-4f));
    glm::vec3 invExt = glm::vec3(float(N - 1)) / ext;

    auto sampleDens = [&](float fx, float fy, float fz) -> float {
        if (fx < 0.0f || fy < 0.0f || fz < 0.0f || fx >= float(N - 1) || fy >= float(N - 1) || fz >= float(N - 1))
            return 0.0f;
        int ix = int(fx), iy = int(fy), iz = int(fz);
        float tx = fx - ix, ty = fy - iy, tz = fz - iz;
        auto at = [&](int x, int y, int z) -> float {
            return smoothDensity_[(static_cast<size_t>(z) * N + y) * N + x];
        };
        float c00 = at(ix, iy, iz) * (1.0f - tx) + at(ix + 1, iy, iz) * tx;
        float c10 = at(ix, iy + 1, iz) * (1.0f - tx) + at(ix + 1, iy + 1, iz) * tx;
        float c01 = at(ix, iy, iz + 1) * (1.0f - tx) + at(ix + 1, iy, iz + 1) * tx;
        float c11 = at(ix, iy + 1, iz + 1) * (1.0f - tx) + at(ix + 1, iy + 1, iz + 1) * tx;
        return (c00 * (1.0f - ty) + c10 * ty) * (1.0f - tz) + (c01 * (1.0f - ty) + c11 * ty) * tz;
    };

    glm::vec3 stepKey = keyDir * 0.0085f * invExt;
    glm::vec3 stepRim = rimDir * 0.0085f * invExt;

    std::vector<uint8_t> rgba(static_cast<size_t>(N) * N * N * 4, 255);
    #pragma omp parallel for schedule(static)
    for (int z = 0; z < N; ++z) {
        for (int y = 0; y < N; ++y) {
            for (int x = 0; x < N; ++x) {
                float d0 = smoothDensity_[(static_cast<size_t>(z) * N + y) * N + x];
                float tauKey = 0.0f, tauRim = 0.0f;
                for (int s = 1; s <= 18; ++s) {
                    float fs = float(s);
                    tauKey += sampleDens(x + stepKey.x * fs, y + stepKey.y * fs, z + stepKey.z * fs) * 0.44f;
                    tauRim += sampleDens(x + stepRim.x * fs, y + stepRim.y * fs, z + stepRim.z * fs) * 0.44f;
                }
                float nSum = sampleDens(x + 2.0f, y, z) + sampleDens(x - 2.0f, y, z)
                           + sampleDens(x, y + 2.0f, z) + sampleDens(x, y - 2.0f, z)
                           + sampleDens(x, y, z + 2.0f) + sampleDens(x, y, z - 2.0f)
                           + sampleDens(x, y + 4.0f, z) * 0.7f;
                float visKey = std::clamp(std::exp(-tauKey), 0.14f, 1.0f);
                float visRim = std::clamp(std::exp(-tauRim), 0.14f, 1.0f);
                float volAO  = std::clamp(std::exp(-nSum * 0.34f), 0.22f, 1.0f);
                float locD   = std::clamp(d0 * 1.8f, 0.0f, 1.0f);

                size_t base = ((static_cast<size_t>(z) * N + y) * N + x) * 4;
                rgba[base + 0] = static_cast<uint8_t>(std::round(visKey * 255.0f));
                rgba[base + 1] = static_cast<uint8_t>(std::round(visRim * 255.0f));
                rgba[base + 2] = static_cast<uint8_t>(std::round(volAO  * 255.0f));
                rgba[base + 3] = static_cast<uint8_t>(std::round(locD   * 255.0f));
            }
        }
    }

    if (lightVolTex3D_ == 0) {
        glGenTextures(1, &lightVolTex3D_);
        glBindTexture(GL_TEXTURE_3D, lightVolTex3D_);
        glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glTexImage3D(GL_TEXTURE_3D, 0, GL_RGBA8, N, N, N, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
    } else {
        glBindTexture(GL_TEXTURE_3D, lightVolTex3D_);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glTexSubImage3D(GL_TEXTURE_3D, 0, 0, 0, 0, N, N, N, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
    }
    glBindTexture(GL_TEXTURE_3D, 0);

    lastKeyDir_ = keyDir;
    lastRimDir_ = rimDir;
    lightVolValid_ = true;
    auto t1 = std::chrono::high_resolution_clock::now();
    lightVolBuildMs_ = std::chrono::duration<double, std::milli>(t1 - t0).count();
}

void HairRenderer::bindLightingVolume(GLuint textureUnit) const {
    if (lightVolTex3D_ == 0) return;
    glActiveTexture(GL_TEXTURE0 + textureUnit);
    glBindTexture(GL_TEXTURE_3D, lightVolTex3D_);
}

void HairRenderer::bindDensityVolume(GLuint textureUnit) const {
    if (densityTex3D_ == 0) return;
    glActiveTexture(GL_TEXTURE0 + textureUnit);
    glBindTexture(GL_TEXTURE_3D, densityTex3D_);
}

bool HairRenderer::loadFromBinary(const std::string& binPath, std::string& outError) {
    cleanup();

    std::ifstream ifs(binPath, std::ios::binary);
    if (!ifs.is_open()) { outError = "Cannot open hair binary: " + binPath; return false; }

    char magic[4] = {};
    ifs.read(magic, 4);
    bool fmtV2 = (ifs && std::memcmp(magic, "FBH2", 4) == 0);
    bool fmtV1 = (ifs && std::memcmp(magic, "FBHR", 4) == 0);
    if (!fmtV1 && !fmtV2) { outError = "Invalid FBH2/FBHR hair binary header: " + binPath; return false; }

    uint32_t hdr[3] = {};
    ifs.read(reinterpret_cast<char*>(hdr), sizeof(hdr));
    if (!ifs || hdr[1] == 0 || hdr[2] < 2) { outError = "Unsupported strand geometry in: " + binPath; return false; }

    isV2_ = fmtV2;
    strandCount_ = hdr[1];
    ptsPerStrand_ = hdr[2];
    vertexCount_ = strandCount_ * ptsPerStrand_;

    std::vector<HairVertexV2> vertsV2(vertexCount_);
    std::vector<HairVertex> vertsV1(vertexCount_);
    if (fmtV2) {
        ifs.read(reinterpret_cast<char*>(vertsV2.data()), static_cast<std::streamsize>(vertexCount_ * sizeof(HairVertexV2)));
        if (!ifs) { cleanup(); outError = "Truncated FBH2 vertex payload: " + binPath; return false; }
        for (uint32_t i = 0; i < vertexCount_; ++i)
            vertsV1[i] = {vertsV2[i].pos, vertsV2[i].tangent, vertsV2[i].color, vertsV2[i].uParam};
    } else {
        ifs.read(reinterpret_cast<char*>(vertsV1.data()), static_cast<std::streamsize>(vertexCount_ * sizeof(HairVertex)));
        if (!ifs) { cleanup(); outError = "Truncated FBHR vertex payload: " + binPath; return false; }
        for (uint32_t s = 0; s < strandCount_; ++s) {
            float hash = float((s * 2654435761u) & 0xFFFFu) / 65535.0f;
            float meta = 0.22f + 0.58f * hash;
            for (uint32_t k = 0; k < ptsPerStrand_; ++k) {
                uint32_t idx = s * ptsPerStrand_ + k;
                vertsV2[idx] = {vertsV1[idx].pos, vertsV1[idx].tangent, vertsV1[idx].color, vertsV1[idx].uParam, 1.0f, meta};
            }
        }
    }

    auto tUp0 = std::chrono::high_resolution_clock::now();
    lodStrandOrder_.clear();
    lodStrandOrder_.reserve(strandCount_);
    for (uint32_t s = 0; s < strandCount_; ++s) if (s % 4 == 0) lodStrandOrder_.push_back(s);
    fastStrandCount_ = static_cast<uint32_t>(lodStrandOrder_.size());
    for (uint32_t s = 0; s < strandCount_; ++s) if (s % 4 == 2) lodStrandOrder_.push_back(s);
    medStrandCount_ = static_cast<uint32_t>(lodStrandOrder_.size());
    for (uint32_t s = 0; s < strandCount_; ++s) if (s % 2 == 1) lodStrandOrder_.push_back(s);

    size_t nRibV = static_cast<size_t>(vertexCount_) * 2;
    std::vector<HairRibbonVertex> ribVerts(nRibV);
    std::vector<HairRibbonDynVertex> dynVerts(nRibV);
    std::vector<HairRibbonStaticVertex> staticVerts(nRibV);

    #pragma omp parallel for schedule(static)
    for (uint32_t ls = 0; ls < strandCount_; ++ls) {
        uint32_t srcS = lodStrandOrder_[ls];
        for (uint32_t k = 0; k < ptsPerStrand_; ++k) {
            const auto& v = vertsV2[srcS * ptsPerStrand_ + k];
            size_t dstI = static_cast<size_t>(ls * ptsPerStrand_ + k) * 2;
            ribVerts[dstI + 0] = {v.pos, v.tangent, v.color, v.uParam, v.radScale, v.meta, -1.0f};
            ribVerts[dstI + 1] = {v.pos, v.tangent, v.color, v.uParam, v.radScale, v.meta, +1.0f};
            HairRibbonDynVertex dv{};
            dv.pos = v.pos;
            dv.tangent[0] = packSnorm16(v.tangent.x);
            dv.tangent[1] = packSnorm16(v.tangent.y);
            dv.tangent[2] = packSnorm16(v.tangent.z);
            dv.tangent[3] = 0;
            dynVerts[dstI + 0] = dv;
            dynVerts[dstI + 1] = dv;
            staticVerts[dstI + 0] = {v.uParam, v.radScale, v.meta, -1.0f};
            staticVerts[dstI + 1] = {v.uParam, v.radScale, v.meta, +1.0f};
        }
    }

    std::vector<uint32_t> ribIdx, ribMedIdx, ribFastIdx, ribSoftIdx, lineIdx, linePrevIdx;
    ribIdx.reserve(static_cast<size_t>(strandCount_) * (ptsPerStrand_ - 1) * 6);
    ribMedIdx.reserve(static_cast<size_t>(medStrandCount_) * (ptsPerStrand_ - 1) * 6);
    ribFastIdx.reserve(static_cast<size_t>(fastStrandCount_) * (ptsPerStrand_ - 1) * 6);
    ribSoftIdx.reserve(static_cast<size_t>(strandCount_) * 4 * 6);
    lineIdx.reserve(static_cast<size_t>(strandCount_) * (ptsPerStrand_ - 1) * 2);
    linePrevIdx.reserve(static_cast<size_t>(fastStrandCount_) * (ptsPerStrand_ - 1) * 2);

    for (uint32_t ls = 0; ls < strandCount_; ++ls) {
        uint32_t srcS = lodStrandOrder_[ls];
        uint32_t base = ls * ptsPerStrand_;
        uint32_t srcBase = srcS * ptsPerStrand_;
        bool inFast = (ls < fastStrandCount_);
        bool inMed  = (ls < medStrandCount_);
        bool isSoftStrand = (vertsV2[srcBase].meta < 0.15f || vertsV2[srcBase].radScale < 0.72f || vertsV2[srcBase].pos.z > -0.025f);
        const uint32_t fastStep = (ptsPerStrand_ >= 18u) ? 2u : 1u;
        for (uint32_t k = 0; k + 1 < ptsPerStrand_; ++k) {
            uint32_t i0 = base + k, i1 = base + k + 1;
            uint32_t li0 = srcBase + k, li1 = srcBase + k + 1;
            lineIdx.push_back(li0); lineIdx.push_back(li1);
            uint32_t r0L = i0 * 2, r0R = i0 * 2 + 1;
            uint32_t r1L = i1 * 2, r1R = i1 * 2 + 1;
            ribIdx.push_back(r0L); ribIdx.push_back(r0R); ribIdx.push_back(r1L);
            ribIdx.push_back(r0R); ribIdx.push_back(r1R); ribIdx.push_back(r1L);
            if (inMed) {
                ribMedIdx.push_back(r0L); ribMedIdx.push_back(r0R); ribMedIdx.push_back(r1L);
                ribMedIdx.push_back(r0R); ribMedIdx.push_back(r1R); ribMedIdx.push_back(r1L);
            }
            if (inFast) {
                linePrevIdx.push_back(li0); linePrevIdx.push_back(li1);
                if (fastStep == 1u) {
                    ribFastIdx.push_back(r0L); ribFastIdx.push_back(r0R); ribFastIdx.push_back(r1L);
                    ribFastIdx.push_back(r0R); ribFastIdx.push_back(r1R); ribFastIdx.push_back(r1L);
                } else if ((k % 2u) == 0u) {
                    uint32_t kNext = std::min(ptsPerStrand_ - 1u, k + 2u);
                    uint32_t iNext = base + kNext;
                    uint32_t rnL = iNext * 2, rnR = iNext * 2 + 1;
                    ribFastIdx.push_back(r0L); ribFastIdx.push_back(r0R); ribFastIdx.push_back(rnL);
                    ribFastIdx.push_back(r0R); ribFastIdx.push_back(rnR); ribFastIdx.push_back(rnL);
                }
            }
            if (isSoftStrand || k < 3 || k + 3 >= ptsPerStrand_) {
                ribSoftIdx.push_back(r0L); ribSoftIdx.push_back(r0R); ribSoftIdx.push_back(r1L);
                ribSoftIdx.push_back(r0R); ribSoftIdx.push_back(r1R); ribSoftIdx.push_back(r1L);
            }
        }
    }
    ribIndexCount_ = static_cast<uint32_t>(ribIdx.size());
    ribMedIndexCount_ = static_cast<uint32_t>(ribMedIdx.size());
    ribFastIndexCount_ = static_cast<uint32_t>(ribFastIdx.size());
    ribSoftIndexCount_ = static_cast<uint32_t>(ribSoftIdx.size());
    lineIndexCount_ = static_cast<uint32_t>(lineIdx.size());
    linePreviewIndexCount_ = static_cast<uint32_t>(linePrevIdx.size());

    // 1. Monolithic V5.2..V5.4 VAO/VBO + shared EBOs
    glGenVertexArrays(1, &ribVao_);
    glGenBuffers(1, &ribVbo_);
    glGenBuffers(1, &ribEbo_);
    glGenBuffers(1, &ribEboMed_);
    glGenBuffers(1, &ribEboFast_);
    glGenBuffers(1, &ribEboSoft_);
    glBindVertexArray(ribVao_);
    glBindBuffer(GL_ARRAY_BUFFER, ribVbo_);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(ribVerts.size() * sizeof(HairRibbonVertex)), ribVerts.data(), GL_DYNAMIC_DRAW);
    streamBuf_ = std::move(ribVerts);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ribEboFast_);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(ribFastIdx.size() * sizeof(uint32_t)), ribFastIdx.data(), GL_STATIC_DRAW);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ribEboMed_);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(ribMedIdx.size() * sizeof(uint32_t)), ribMedIdx.data(), GL_STATIC_DRAW);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ribEboSoft_);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(ribSoftIdx.size() * sizeof(uint32_t)), ribSoftIdx.data(), GL_STATIC_DRAW);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ribEbo_);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(ribIdx.size() * sizeof(uint32_t)), ribIdx.data(), GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(HairRibbonVertex), reinterpret_cast<void*>(offsetof(HairRibbonVertex, pos)));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(HairRibbonVertex), reinterpret_cast<void*>(offsetof(HairRibbonVertex, tangent)));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 3, GL_FLOAT, GL_FALSE, sizeof(HairRibbonVertex), reinterpret_cast<void*>(offsetof(HairRibbonVertex, color)));
    glEnableVertexAttribArray(3);
    glVertexAttribPointer(3, 1, GL_FLOAT, GL_FALSE, sizeof(HairRibbonVertex), reinterpret_cast<void*>(offsetof(HairRibbonVertex, uParam)));
    glEnableVertexAttribArray(4);
    glVertexAttribPointer(4, 1, GL_FLOAT, GL_FALSE, sizeof(HairRibbonVertex), reinterpret_cast<void*>(offsetof(HairRibbonVertex, radScale)));
    glEnableVertexAttribArray(5);
    glVertexAttribPointer(5, 1, GL_FLOAT, GL_FALSE, sizeof(HairRibbonVertex), reinterpret_cast<void*>(offsetof(HairRibbonVertex, meta)));
    glEnableVertexAttribArray(6);
    glVertexAttribPointer(6, 1, GL_FLOAT, GL_FALSE, sizeof(HairRibbonVertex), reinterpret_cast<void*>(offsetof(HairRibbonVertex, side)));
    glBindVertexArray(0);

    // 2. V5.HAIR.5 Split-Stream Ping-Pong VAOs (Static 16B VBO + 2x Dynamic 20B VBOs!)
    glGenBuffers(1, &splitStaticVbo_);
    glBindBuffer(GL_ARRAY_BUFFER, splitStaticVbo_);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(staticVerts.size() * sizeof(HairRibbonStaticVertex)), staticVerts.data(), GL_STATIC_DRAW);

    glGenVertexArrays(2, splitVao_);
    glGenBuffers(2, splitDynVbo_);
    for (int i = 0; i < 2; ++i) {
        glBindVertexArray(splitVao_[i]);
        glBindBuffer(GL_ARRAY_BUFFER, splitDynVbo_[i]);
        glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(dynVerts.size() * sizeof(HairRibbonDynVertex)), dynVerts.data(), GL_STREAM_DRAW);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(HairRibbonDynVertex), reinterpret_cast<void*>(offsetof(HairRibbonDynVertex, pos)));
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 3, GL_SHORT, GL_TRUE, sizeof(HairRibbonDynVertex), reinterpret_cast<void*>(offsetof(HairRibbonDynVertex, tangent)));

        glBindBuffer(GL_ARRAY_BUFFER, splitStaticVbo_);
        glEnableVertexAttribArray(2);
        glVertexAttribPointer(2, 1, GL_FLOAT, GL_FALSE, sizeof(HairRibbonStaticVertex), reinterpret_cast<void*>(offsetof(HairRibbonStaticVertex, uParam)));
        glEnableVertexAttribArray(3);
        glVertexAttribPointer(3, 1, GL_FLOAT, GL_FALSE, sizeof(HairRibbonStaticVertex), reinterpret_cast<void*>(offsetof(HairRibbonStaticVertex, radScale)));
        glEnableVertexAttribArray(4);
        glVertexAttribPointer(4, 1, GL_FLOAT, GL_FALSE, sizeof(HairRibbonStaticVertex), reinterpret_cast<void*>(offsetof(HairRibbonStaticVertex, meta)));
        glEnableVertexAttribArray(5);
        glVertexAttribPointer(5, 1, GL_FLOAT, GL_FALSE, sizeof(HairRibbonStaticVertex), reinterpret_cast<void*>(offsetof(HairRibbonStaticVertex, side)));

        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ribEbo_);
        glBindVertexArray(0);
    }
    dynStreamBuf_ = std::move(dynVerts);
    activeSplitIdx_ = 0;

    // 3. Legacy GL_LINES VAO/VBO
    glGenVertexArrays(1, &lineVao_);
    glGenBuffers(1, &lineVbo_);
    glGenBuffers(1, &lineEbo_);
    glGenBuffers(1, &lineEboPreview_);
    glBindVertexArray(lineVao_);
    glBindBuffer(GL_ARRAY_BUFFER, lineVbo_);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(vertsV1.size() * sizeof(HairVertex)), vertsV1.data(), GL_STATIC_DRAW);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, lineEboPreview_);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(linePrevIdx.size() * sizeof(uint32_t)), linePrevIdx.data(), GL_STATIC_DRAW);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, lineEbo_);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(lineIdx.size() * sizeof(uint32_t)), lineIdx.data(), GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(HairVertex), reinterpret_cast<void*>(offsetof(HairVertex, pos)));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(HairVertex), reinterpret_cast<void*>(offsetof(HairVertex, tangent)));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 3, GL_FLOAT, GL_FALSE, sizeof(HairVertex), reinterpret_cast<void*>(offsetof(HairVertex, color)));
    glEnableVertexAttribArray(3);
    glVertexAttribPointer(3, 1, GL_FLOAT, GL_FALSE, sizeof(HairVertex), reinterpret_cast<void*>(offsetof(HairVertex, uParam)));
    glBindVertexArray(0);

    auto tUp1 = std::chrono::high_resolution_clock::now();
    vboUploadMs_ = std::chrono::duration<double, std::milli>(tUp1 - tUp0).count();

    buildRawDensityGrid(vertsV2);
    updateLightingVolume(glm::vec3(0.45f, 0.58f, 0.68f), glm::vec3(-0.35f, 0.45f, -0.82f));
    updateChiangLut(0.25f);

    loaded_ = true;
    return true;
}

void HairRenderer::drawRibbonsLod(int lodLevel) const {
    if (!loaded_ || ribVao_ == 0 || ribIndexCount_ == 0) return;
    glBindVertexArray(ribVao_);
    if (lodLevel == 2 && ribEboFast_ != 0 && ribFastIndexCount_ > 0) {
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ribEboFast_);
        glDrawElements(GL_TRIANGLES, static_cast<GLsizei>(ribFastIndexCount_), GL_UNSIGNED_INT, nullptr);
    } else if (lodLevel == 1 && ribEboMed_ != 0 && ribMedIndexCount_ > 0) {
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ribEboMed_);
        glDrawElements(GL_TRIANGLES, static_cast<GLsizei>(ribMedIndexCount_), GL_UNSIGNED_INT, nullptr);
    } else {
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ribEbo_);
        glDrawElements(GL_TRIANGLES, static_cast<GLsizei>(ribIndexCount_), GL_UNSIGNED_INT, nullptr);
    }
    glBindVertexArray(0);
}

void HairRenderer::drawRibbonsSoft() const {
    if (!loaded_ || ribVao_ == 0 || ribEboSoft_ == 0 || ribSoftIndexCount_ == 0) return;
    glBindVertexArray(ribVao_);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ribEboSoft_);
    glDrawElements(GL_TRIANGLES, static_cast<GLsizei>(ribSoftIndexCount_), GL_UNSIGNED_INT, nullptr);
    glBindVertexArray(0);
}

void HairRenderer::drawRibbonsSplitLod(int lodLevel) const {
    if (!loaded_ || splitVao_[activeSplitIdx_] == 0 || ribIndexCount_ == 0) return;
    glBindVertexArray(splitVao_[activeSplitIdx_]);
    if (lodLevel == 2 && ribEboFast_ != 0 && ribFastIndexCount_ > 0) {
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ribEboFast_);
        glDrawElements(GL_TRIANGLES, static_cast<GLsizei>(ribFastIndexCount_), GL_UNSIGNED_INT, nullptr);
    } else if (lodLevel == 1 && ribEboMed_ != 0 && ribMedIndexCount_ > 0) {
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ribEboMed_);
        glDrawElements(GL_TRIANGLES, static_cast<GLsizei>(ribMedIndexCount_), GL_UNSIGNED_INT, nullptr);
    } else {
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ribEbo_);
        glDrawElements(GL_TRIANGLES, static_cast<GLsizei>(ribIndexCount_), GL_UNSIGNED_INT, nullptr);
    }
    glBindVertexArray(0);
}

void HairRenderer::drawRibbonsSplitSoft() const {
    if (!loaded_ || splitVao_[activeSplitIdx_] == 0 || ribEboSoft_ == 0 || ribSoftIndexCount_ == 0) return;
    glBindVertexArray(splitVao_[activeSplitIdx_]);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ribEboSoft_);
    glDrawElements(GL_TRIANGLES, static_cast<GLsizei>(ribSoftIndexCount_), GL_UNSIGNED_INT, nullptr);
    glBindVertexArray(0);
}

void HairRenderer::drawLines(bool previewLod) const {
    if (!loaded_ || lineVao_ == 0 || lineIndexCount_ == 0) return;
    glBindVertexArray(lineVao_);
    if (previewLod && lineEboPreview_ != 0 && linePreviewIndexCount_ > 0) {
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, lineEboPreview_);
        glDrawElements(GL_LINES, static_cast<GLsizei>(linePreviewIndexCount_), GL_UNSIGNED_INT, nullptr);
    } else {
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, lineEbo_);
        glDrawElements(GL_LINES, static_cast<GLsizei>(lineIndexCount_), GL_UNSIGNED_INT, nullptr);
    }
    glBindVertexArray(0);
}

bool HairRenderer::readFBH2Vertices(const std::string& binPath,
                                    std::vector<HairVertexV2>& outVerts,
                                    uint32_t& outStrands,
                                    uint32_t& outPts) {
    std::ifstream ifs(binPath, std::ios::binary);
    if (!ifs.is_open()) return false;
    char magic[4] = {};
    ifs.read(magic, 4);
    if (!ifs || std::memcmp(magic, "FBH2", 4) != 0) return false;
    uint32_t hdr[3] = {};
    ifs.read(reinterpret_cast<char*>(hdr), sizeof(hdr));
    if (!ifs || hdr[1] == 0 || hdr[2] < 2) return false;
    outStrands = hdr[1];
    outPts = hdr[2];
    size_t nV = static_cast<size_t>(outStrands) * outPts;
    outVerts.resize(nV);
    ifs.read(reinterpret_cast<char*>(outVerts.data()), static_cast<std::streamsize>(nV * sizeof(HairVertexV2)));
    return bool(ifs);
}

double HairRenderer::streamUpdateFromBlend(const std::vector<HairVertexV2>& poseA,
                                           const std::vector<HairVertexV2>& poseB,
                                           float alpha,
                                           bool rebuildLightingVol,
                                           const glm::vec3& keyDir,
                                           const glm::vec3& rimDir,
                                           int activeLodLevel) {
    if (!loaded_ || ribVbo_ == 0 || poseA.size() != vertexCount_ || poseB.size() != vertexCount_) return 0.0;
    auto t0 = std::chrono::high_resolution_clock::now();
    float a = std::clamp(alpha, 0.0f, 1.0f);
    float om = 1.0f - a;
    if (streamBuf_.size() != static_cast<size_t>(vertexCount_) * 2)
        streamBuf_.resize(static_cast<size_t>(vertexCount_) * 2);

    uint32_t activeStrands = (activeLodLevel == 2) ? fastStrandCount_
                           : ((activeLodLevel == 1) ? medStrandCount_ : strandCount_);
    uint32_t activeVerts = activeStrands * ptsPerStrand_;

    #pragma omp parallel for schedule(static)
    for (uint32_t ls = 0; ls < activeStrands; ++ls) {
        uint32_t srcS = lodStrandOrder_[ls];
        for (uint32_t k = 0; k < ptsPerStrand_; ++k) {
            uint32_t srcI = srcS * ptsPerStrand_ + k;
            glm::vec3 p = poseA[srcI].pos * om + poseB[srcI].pos * a;
            glm::vec3 t = glm::normalize(poseA[srcI].tangent * om + poseB[srcI].tangent * a);
            size_t dstB = static_cast<size_t>(ls * ptsPerStrand_ + k) * 2;
            streamBuf_[dstB + 0].pos = p;
            streamBuf_[dstB + 0].tangent = t;
            streamBuf_[dstB + 1].pos = p;
            streamBuf_[dstB + 1].tangent = t;
        }
    }

    glBindBuffer(GL_ARRAY_BUFFER, ribVbo_);
    GLsizeiptr bytes = static_cast<GLsizeiptr>(static_cast<size_t>(activeVerts) * 2 * sizeof(HairRibbonVertex));
    glBufferSubData(GL_ARRAY_BUFFER, 0, bytes, streamBuf_.data());
    glBindBuffer(GL_ARRAY_BUFFER, 0);

    if (rebuildLightingVol) {
        constexpr int N = VOL_N;
        glm::vec3 ext = glm::max(volMax_ - volMin_, glm::vec3(1e-4f));
        glm::vec3 invExt = glm::vec3(float(N - 1)) / ext;
        std::fill(smoothDensity_.begin(), smoothDensity_.end(), 0.0f);
        float wMul = float(strandCount_) / std::max(1.0f, float(activeStrands));
        for (uint32_t i = 0; i < activeVerts; i += 2) {
            const glm::vec3& p = streamBuf_[static_cast<size_t>(i) * 2].pos;
            glm::vec3 g = (p - volMin_) * invExt;
            int ix = std::clamp(static_cast<int>(g.x), 0, N - 1);
            int iy = std::clamp(static_cast<int>(g.y), 0, N - 1);
            int iz = std::clamp(static_cast<int>(g.z), 0, N - 1);
            smoothDensity_[(static_cast<size_t>(iz) * N + iy) * N + ix] += 2.0f * wMul;
        }
        float voxelVol = (ext.x / N) * (ext.y / N) * (ext.z / N);
        float normScale = 1.0f / std::max(1.0f, float(vertexCount_) * voxelVol * 80.0f);
        for (float& d : smoothDensity_) d = std::min(1.0f, std::log1p(d * normScale * 44.0f) * 0.46f);
        lightVolValid_ = false;
        updateLightingVolume(keyDir, rimDir);
    }
    auto t1 = std::chrono::high_resolution_clock::now();
    return std::chrono::duration<double, std::milli>(t1 - t0).count();
}

double HairRenderer::packSplitStreamPose(const std::vector<HairVertexV2>& poseA,
                                         const std::vector<HairVertexV2>& poseB,
                                         float alpha,
                                         int activeLodLevel,
                                         std::vector<HairRibbonDynVertex>& dstDynBuf) const {
    if (!loaded_ || poseA.size() != vertexCount_ || poseB.size() != vertexCount_) return 0.0;
    auto t0 = std::chrono::high_resolution_clock::now();
    float a = std::clamp(alpha, 0.0f, 1.0f);
    float om = 1.0f - a;
    uint32_t activeStrands = (activeLodLevel == 2) ? fastStrandCount_
                           : ((activeLodLevel == 1) ? medStrandCount_ : strandCount_);
    uint32_t activeVerts = activeStrands * ptsPerStrand_;
    if (dstDynBuf.size() < static_cast<size_t>(activeVerts) * 2)
        dstDynBuf.resize(static_cast<size_t>(vertexCount_) * 2);

    #pragma omp parallel for schedule(static)
    for (uint32_t ls = 0; ls < activeStrands; ++ls) {
        uint32_t srcS = lodStrandOrder_[ls];
        for (uint32_t k = 0; k < ptsPerStrand_; ++k) {
            uint32_t srcI = srcS * ptsPerStrand_ + k;
            glm::vec3 p = poseA[srcI].pos * om + poseB[srcI].pos * a;
            glm::vec3 t = glm::normalize(poseA[srcI].tangent * om + poseB[srcI].tangent * a);
            HairRibbonDynVertex dv{};
            dv.pos = p;
            dv.tangent[0] = packSnorm16(t.x);
            dv.tangent[1] = packSnorm16(t.y);
            dv.tangent[2] = packSnorm16(t.z);
            dv.tangent[3] = 0;
            size_t dstB = static_cast<size_t>(ls * ptsPerStrand_ + k) * 2;
            dstDynBuf[dstB + 0] = dv;
            dstDynBuf[dstB + 1] = dv;
        }
    }
    auto t1 = std::chrono::high_resolution_clock::now();
    return std::chrono::duration<double, std::milli>(t1 - t0).count();
}

double HairRenderer::packSplitStreamFromLive(const std::vector<glm::vec3>& livePositions,
                                             int activeLodLevel,
                                             std::vector<HairRibbonDynVertex>& dstDynBuf,
                                             int ptStride) const {
    if (!loaded_ || livePositions.size() < vertexCount_) return 0.0;
    auto t0 = std::chrono::high_resolution_clock::now();
    uint32_t activeStrands = activeLodStrandCount(activeLodLevel);
    uint32_t activeVerts = activeStrands * ptsPerStrand_;
    if (dstDynBuf.size() < static_cast<size_t>(activeVerts) * 2)
        dstDynBuf.resize(static_cast<size_t>(vertexCount_) * 2);

    const bool useStride2 = (ptStride == 2 && activeLodLevel == 2 && ptsPerStrand_ >= 18u);
    #pragma omp parallel for schedule(static) num_threads(3)
    for (uint32_t ls = 0; ls < activeStrands; ++ls) {
        uint32_t srcS = lodStrandOrder_[ls];
        uint32_t baseI = srcS * ptsPerStrand_;
        if (useStride2) {
            for (uint32_t k = 0; k < ptsPerStrand_; k += 2) {
                const glm::vec3& p = livePositions[baseI + k];
                uint32_t kNext = std::min(ptsPerStrand_ - 1u, k + 2u);
                uint32_t kPrev = (k >= 2u) ? (k - 2u) : 0u;
                glm::vec3 d = (k == 0) ? (livePositions[baseI + kNext] - p)
                                       : (livePositions[baseI + kNext] - livePositions[baseI + kPrev]);
                float dl = glm::length(d);
                glm::vec3 t = (dl > 1e-7f) ? (d / dl) : glm::vec3(0.0f, -1.0f, 0.0f);
                HairRibbonDynVertex dv{};
                dv.pos = p;
                dv.tangent[0] = packSnorm16(t.x);
                dv.tangent[1] = packSnorm16(t.y);
                dv.tangent[2] = packSnorm16(t.z);
                dv.tangent[3] = 0;
                size_t dstB = static_cast<size_t>(ls * ptsPerStrand_ + k) * 2;
                dstDynBuf[dstB + 0] = dv;
                dstDynBuf[dstB + 1] = dv;
            }
            if ((ptsPerStrand_ - 1u) % 2u == 1u) {
                uint32_t k = ptsPerStrand_ - 1u;
                const glm::vec3& p = livePositions[baseI + k];
                glm::vec3 d = p - livePositions[baseI + k - 1u];
                float dl = glm::length(d);
                glm::vec3 t = (dl > 1e-7f) ? (d / dl) : glm::vec3(0.0f, -1.0f, 0.0f);
                HairRibbonDynVertex dv{};
                dv.pos = p;
                dv.tangent[0] = packSnorm16(t.x);
                dv.tangent[1] = packSnorm16(t.y);
                dv.tangent[2] = packSnorm16(t.z);
                dv.tangent[3] = 0;
                size_t dstB = static_cast<size_t>(ls * ptsPerStrand_ + k) * 2;
                dstDynBuf[dstB + 0] = dv;
                dstDynBuf[dstB + 1] = dv;
            }
        } else {
            for (uint32_t k = 0; k < ptsPerStrand_; ++k) {
                const glm::vec3& p = livePositions[baseI + k];
                glm::vec3 d = (k == 0) ? (livePositions[baseI + 1] - p)
                            : ((k + 1 == ptsPerStrand_) ? (p - livePositions[baseI + k - 1])
                                                        : (livePositions[baseI + k + 1] - livePositions[baseI + k - 1]));
                float dl = glm::length(d);
                glm::vec3 t = (dl > 1e-7f) ? (d / dl) : glm::vec3(0.0f, -1.0f, 0.0f);
                HairRibbonDynVertex dv{};
                dv.pos = p;
                dv.tangent[0] = packSnorm16(t.x);
                dv.tangent[1] = packSnorm16(t.y);
                dv.tangent[2] = packSnorm16(t.z);
                dv.tangent[3] = 0;
                size_t dstB = static_cast<size_t>(ls * ptsPerStrand_ + k) * 2;
                dstDynBuf[dstB + 0] = dv;
                dstDynBuf[dstB + 1] = dv;
            }
        }
    }
    auto t1 = std::chrono::high_resolution_clock::now();
    return std::chrono::duration<double, std::milli>(t1 - t0).count();
}

double HairRenderer::uploadSplitStreamPose(const std::vector<HairRibbonDynVertex>& dynBuf,
                                           int activeLodLevel,
                                           bool rebuildLightingVol,
                                           const glm::vec3& keyDir,
                                           const glm::vec3& rimDir) {
    if (!loaded_ || splitDynVbo_[0] == 0) return 0.0;
    auto t0 = std::chrono::high_resolution_clock::now();
    uint32_t activeStrands = (activeLodLevel == 2) ? fastStrandCount_
                           : ((activeLodLevel == 1) ? medStrandCount_ : strandCount_);
    uint32_t activeVerts = activeStrands * ptsPerStrand_;
    GLsizeiptr bytes = static_cast<GLsizeiptr>(static_cast<size_t>(activeVerts) * 2 * sizeof(HairRibbonDynVertex));

    // Swap ping-pong buffer index so CPU writes to buffer (1-i) while GPU finishes drawing buffer (i)!
    int nextIdx = 1 - activeSplitIdx_;
    glBindBuffer(GL_ARRAY_BUFFER, splitDynVbo_[nextIdx]);
    // OpenGL 3.3 Core buffer orphaning / unsynchronized map: zero implicit GPU-CPU stall!
    void* ptr = glMapBufferRange(GL_ARRAY_BUFFER, 0, bytes,
                                 GL_MAP_WRITE_BIT | GL_MAP_INVALIDATE_RANGE_BIT | GL_MAP_UNSYNCHRONIZED_BIT);
    if (ptr) {
        std::memcpy(ptr, dynBuf.data(), static_cast<size_t>(bytes));
        glUnmapBuffer(GL_ARRAY_BUFFER);
    } else {
        glBufferSubData(GL_ARRAY_BUFFER, 0, bytes, dynBuf.data());
    }
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    activeSplitIdx_ = nextIdx;

    if (rebuildLightingVol) {
        constexpr int N = VOL_N;
        glm::vec3 ext = glm::max(volMax_ - volMin_, glm::vec3(1e-4f));
        glm::vec3 invExt = glm::vec3(float(N - 1)) / ext;
        std::fill(smoothDensity_.begin(), smoothDensity_.end(), 0.0f);
        float wMul = float(strandCount_) / std::max(1.0f, float(activeStrands));
        for (uint32_t i = 0; i < activeVerts; i += 2) {
            const glm::vec3& p = dynBuf[static_cast<size_t>(i) * 2].pos;
            glm::vec3 g = (p - volMin_) * invExt;
            int ix = std::clamp(static_cast<int>(g.x), 0, N - 1);
            int iy = std::clamp(static_cast<int>(g.y), 0, N - 1);
            int iz = std::clamp(static_cast<int>(g.z), 0, N - 1);
            smoothDensity_[(static_cast<size_t>(iz) * N + iy) * N + ix] += 2.0f * wMul;
        }
        float voxelVol = (ext.x / N) * (ext.y / N) * (ext.z / N);
        float normScale = 1.0f / std::max(1.0f, float(vertexCount_) * voxelVol * 80.0f);
        for (float& d : smoothDensity_) d = std::min(1.0f, std::log1p(d * normScale * 44.0f) * 0.46f);
        lightVolValid_ = false;
        updateLightingVolume(keyDir, rimDir);
    }
    auto t1 = std::chrono::high_resolution_clock::now();
    return std::chrono::duration<double, std::milli>(t1 - t0).count();
}

double HairRenderer::streamUpdateSplitPingPong(const std::vector<HairVertexV2>& poseA,
                                               const std::vector<HairVertexV2>& poseB,
                                               float alpha,
                                               bool rebuildLightingVol,
                                               const glm::vec3& keyDir,
                                               const glm::vec3& rimDir,
                                               int activeLodLevel) {
    double tPack = packSplitStreamPose(poseA, poseB, alpha, activeLodLevel, dynStreamBuf_);
    double tUp   = uploadSplitStreamPose(dynStreamBuf_, activeLodLevel, rebuildLightingVol, keyDir, rimDir);
    return tPack + tUp;
}

double HairRenderer::buildLightingVolumeCPU(const std::vector<HairRibbonDynVertex>& dynBuf,
                                            int activeLodLevel,
                                            const glm::vec3& keyDirIn,
                                            const glm::vec3& rimDirIn,
                                            std::vector<uint8_t>& outRgba) const {
    if (!loaded_) return 0.0;
    auto t0 = std::chrono::high_resolution_clock::now();
    constexpr int N = VOL_N;
    uint32_t activeStrands = activeLodStrandCount(activeLodLevel);
    uint32_t activeVerts = activeStrands * ptsPerStrand_;
    glm::vec3 ext = glm::max(volMax_ - volMin_, glm::vec3(1e-4f));
    glm::vec3 invExt = glm::vec3(float(N - 1)) / ext;

    std::vector<float> locDensity(static_cast<size_t>(N) * N * N, 0.0f);
    float wMul = float(strandCount_) / std::max(1.0f, float(activeStrands));
    for (uint32_t i = 0; i < activeVerts; i += 2) {
        const glm::vec3& p = dynBuf[static_cast<size_t>(i) * 2].pos;
        glm::vec3 g = (p - volMin_) * invExt;
        int ix = std::clamp(static_cast<int>(g.x), 0, N - 1);
        int iy = std::clamp(static_cast<int>(g.y), 0, N - 1);
        int iz = std::clamp(static_cast<int>(g.z), 0, N - 1);
        locDensity[(static_cast<size_t>(iz) * N + iy) * N + ix] += 2.0f * wMul;
    }
    float voxelVol = (ext.x / N) * (ext.y / N) * (ext.z / N);
    float normScale = 1.0f / std::max(1.0f, float(vertexCount_) * voxelVol * 80.0f);
    for (float& d : locDensity) d = std::min(1.0f, std::log1p(d * normScale * 44.0f) * 0.46f);

    glm::vec3 keyDir = glm::normalize(keyDirIn);
    glm::vec3 rimDir = glm::normalize(rimDirIn);
    auto sampleDens = [&](float fx, float fy, float fz) -> float {
        if (fx < 0.0f || fy < 0.0f || fz < 0.0f || fx >= float(N - 1) || fy >= float(N - 1) || fz >= float(N - 1))
            return 0.0f;
        int ix = int(fx), iy = int(fy), iz = int(fz);
        float tx = fx - ix, ty = fy - iy, tz = fz - iz;
        auto at = [&](int x, int y, int z) -> float {
            return locDensity[(static_cast<size_t>(z) * N + y) * N + x];
        };
        float c00 = at(ix, iy, iz) * (1.0f - tx) + at(ix + 1, iy, iz) * tx;
        float c10 = at(ix, iy + 1, iz) * (1.0f - tx) + at(ix + 1, iy + 1, iz) * tx;
        float c01 = at(ix, iy, iz + 1) * (1.0f - tx) + at(ix + 1, iy, iz + 1) * tx;
        float c11 = at(ix, iy + 1, iz + 1) * (1.0f - tx) + at(ix + 1, iy + 1, iz + 1) * tx;
        return (c00 * (1.0f - ty) + c10 * ty) * (1.0f - tz) + (c01 * (1.0f - ty) + c11 * ty) * tz;
    };

    glm::vec3 stepKey = keyDir * 0.0085f * invExt;
    glm::vec3 stepRim = rimDir * 0.0085f * invExt;
    outRgba.assign(static_cast<size_t>(N) * N * N * 4, 255);
    #pragma omp parallel for schedule(static) num_threads(3)
    for (int z = 0; z < N; ++z) {
        for (int y = 0; y < N; ++y) {
            for (int x = 0; x < N; ++x) {
                float d0 = locDensity[(static_cast<size_t>(z) * N + y) * N + x];
                float tauKey = 0.0f, tauRim = 0.0f;
                for (int s = 1; s <= 18; ++s) {
                    float fs = float(s);
                    tauKey += sampleDens(x + stepKey.x * fs, y + stepKey.y * fs, z + stepKey.z * fs) * 0.44f;
                    tauRim += sampleDens(x + stepRim.x * fs, y + stepRim.y * fs, z + stepRim.z * fs) * 0.44f;
                }
                float nSum = sampleDens(x + 2.0f, y, z) + sampleDens(x - 2.0f, y, z)
                           + sampleDens(x, y + 2.0f, z) + sampleDens(x, y - 2.0f, z)
                           + sampleDens(x, y, z + 2.0f) + sampleDens(x, y, z - 2.0f)
                           + sampleDens(x, y + 4.0f, z) * 0.7f;
                float visKey = std::clamp(std::exp(-tauKey), 0.14f, 1.0f);
                float visRim = std::clamp(std::exp(-tauRim), 0.14f, 1.0f);
                float volAO  = std::clamp(std::exp(-nSum * 0.34f), 0.22f, 1.0f);
                float locD   = std::clamp(d0 * 1.8f, 0.0f, 1.0f);
                size_t base = ((static_cast<size_t>(z) * N + y) * N + x) * 4;
                outRgba[base + 0] = static_cast<uint8_t>(std::round(visKey * 255.0f));
                outRgba[base + 1] = static_cast<uint8_t>(std::round(visRim * 255.0f));
                outRgba[base + 2] = static_cast<uint8_t>(std::round(volAO  * 255.0f));
                outRgba[base + 3] = static_cast<uint8_t>(std::round(locD   * 255.0f));
            }
        }
    }
    auto t1 = std::chrono::high_resolution_clock::now();
    return std::chrono::duration<double, std::milli>(t1 - t0).count();
}

double HairRenderer::uploadPrebuiltLightingVolume(const std::vector<uint8_t>& rgba) {
    if (!loaded_ || lightVolTex3D_ == 0 || rgba.size() != static_cast<size_t>(VOL_N) * VOL_N * VOL_N * 4) return 0.0;
    auto t0 = std::chrono::high_resolution_clock::now();
    glBindTexture(GL_TEXTURE_3D, lightVolTex3D_);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexSubImage3D(GL_TEXTURE_3D, 0, 0, 0, 0, VOL_N, VOL_N, VOL_N, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
    glBindTexture(GL_TEXTURE_3D, 0);
    lightVolValid_ = true;
    auto t1 = std::chrono::high_resolution_clock::now();
    return std::chrono::duration<double, std::milli>(t1 - t0).count();
}

} // namespace fb
