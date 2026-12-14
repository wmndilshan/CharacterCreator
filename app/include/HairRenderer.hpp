#pragma once

#include <GL/glew.h>
#include <glm/glm.hpp>
#include <cstdint>
#include <string>
#include <vector>

namespace fb {

struct HairVertex {
    glm::vec3 pos;
    glm::vec3 tangent;
    glm::vec3 color;
    float uParam;
};

struct HairVertexV2 {
    glm::vec3 pos;
    glm::vec3 tangent;
    glm::vec3 color;
    float uParam;
    float radScale;
    float meta;
};

// Monolithic V5.2/V5.3/V5.4 vertex (52 bytes) kept for controlled apples-to-apples comparisons!
struct HairRibbonVertex {
    glm::vec3 pos;
    glm::vec3 tangent;
    glm::vec3 color;
    float uParam;
    float radScale;
    float meta;
    float side;
};

// V5.HAIR.5 Split-Stream Compact Dynamic Vertex (20 bytes/vert -> 2.6x less PCIe/RAM traffic!)
struct HairRibbonDynVertex {
    glm::vec3 pos;        // 12 bytes
    int16_t tangent[4];   // 8 bytes (GL_SHORT normalized -> 15-bit precision!)
};
static_assert(sizeof(HairRibbonDynVertex) == 20, "HairRibbonDynVertex must be 20 bytes");

// V5.HAIR.5 Static Stream Vertex (16 bytes/vert -> NEVER uploaded during animation!)
struct HairRibbonStaticVertex {
    float uParam;
    float radScale;
    float meta;
    float side;
};
static_assert(sizeof(HairRibbonStaticVertex) == 16, "HairRibbonStaticVertex must be 16 bytes");

struct HairProvenance {
    std::string subjectId;
    std::string scalpSha256;
    bool isGenericAsset = false;
    bool assetPresent = true;
};

enum class ProvenanceStatus {
    OK_SUBJECT_MATCH,
    OK_EXPLICIT_GENERIC,
    ERR_MISSING_ASSET,
    ERR_CROSS_SUBJECT_CONTAMINATION
};

inline ProvenanceStatus verifyHairProvenance(const HairProvenance& req,
                                             const HairProvenance& asset,
                                             bool allowGenericFallback) {
    if (!asset.assetPresent) {
        return allowGenericFallback ? ProvenanceStatus::OK_EXPLICIT_GENERIC
                                    : ProvenanceStatus::ERR_MISSING_ASSET;
    }
    if (asset.isGenericAsset) {
        return allowGenericFallback ? ProvenanceStatus::OK_EXPLICIT_GENERIC
                                    : ProvenanceStatus::ERR_CROSS_SUBJECT_CONTAMINATION;
    }
    if (req.subjectId.empty() || req.subjectId != asset.subjectId) {
        return ProvenanceStatus::ERR_CROSS_SUBJECT_CONTAMINATION;
    }
    if (!req.scalpSha256.empty() && req.scalpSha256 != asset.scalpSha256) {
        return ProvenanceStatus::ERR_CROSS_SUBJECT_CONTAMINATION;
    }
    return ProvenanceStatus::OK_SUBJECT_MATCH;
}

class HairRenderer {
public:
    HairRenderer() = default;
    ~HairRenderer();

    HairRenderer(const HairRenderer&) = delete;
    HairRenderer& operator=(const HairRenderer&) = delete;

    bool loadFromBinary(const std::string& binPath, std::string& outError);

    // V5.HAIR.4 monolithic single-VBO streaming (kept for controlled A/B comparison!)
    double streamUpdateFromBlend(const std::vector<HairVertexV2>& poseA,
                                 const std::vector<HairVertexV2>& poseB,
                                 float alpha,
                                 bool rebuildLightingVol,
                                 const glm::vec3& keyDir,
                                 const glm::vec3& rimDir,
                                 int activeLodLevel = 0);

    // V5.HAIR.5 Split-Stream Double-Buffered Ping-Pong VBO Streaming (20B/vert + buffer orphaning!)
    // Separates CPU staging (packSplitStreamPose) from GL upload (uploadSplitStreamPose) to enable
    // true CPU/GPU pipelined frame overlap!
    double packSplitStreamPose(const std::vector<HairVertexV2>& poseA,
                               const std::vector<HairVertexV2>& poseB,
                               float alpha,
                               int activeLodLevel,
                               std::vector<HairRibbonDynVertex>& dstDynBuf) const;

    // V5.HAIR.6/Production Direct Live-Physics Packing (packs live simulated positions directly into 20B/vert ping-pong buffer,
    // supporting stride-2 vertex skip when activeLodLevel==2 && ptsPerStrand_>=28!)
    double packSplitStreamFromLive(const std::vector<glm::vec3>& livePositions,
                                   int activeLodLevel,
                                   std::vector<HairRibbonDynVertex>& dstDynBuf,
                                   int ptStride = 1) const;

    const std::vector<uint32_t>& lodStrandOrder() const { return lodStrandOrder_; }
    uint32_t activeLodStrandCount(int activeLodLevel) const {
        if (activeLodLevel == 2) return fastStrandCount_;
        if (activeLodLevel == 1) return medStrandCount_;
        return strandCount_;
    }

    double uploadSplitStreamPose(const std::vector<HairRibbonDynVertex>& dynBuf,
                                 int activeLodLevel,
                                 bool rebuildLightingVol,
                                 const glm::vec3& keyDir,
                                 const glm::vec3& rimDir);

    // V5.HAIR.7 Thread-Safe Background Worker 3D Lighting Volume Builder + Zero-Stall GL Upload!
    double buildLightingVolumeCPU(const std::vector<HairRibbonDynVertex>& dynBuf,
                                  int activeLodLevel,
                                  const glm::vec3& keyDir,
                                  const glm::vec3& rimDir,
                                  std::vector<uint8_t>& outRgba) const;

    double uploadPrebuiltLightingVolume(const std::vector<uint8_t>& rgba);

    double streamUpdateSplitPingPong(const std::vector<HairVertexV2>& poseA,
                                     const std::vector<HairVertexV2>& poseB,
                                     float alpha,
                                     bool rebuildLightingVol,
                                     const glm::vec3& keyDir,
                                     const glm::vec3& rimDir,
                                     int activeLodLevel = 0);

    static bool readFBH2Vertices(const std::string& binPath,
                                 std::vector<HairVertexV2>& outVerts,
                                 uint32_t& outStrands,
                                 uint32_t& outPts);

    void updateLightingVolume(const glm::vec3& keyDir, const glm::vec3& rimDir);
    void updateChiangLut(float betaM);

    // Monolithic V5.2..V5.4 draws
    void drawRibbonsLod(int lodLevel) const;
    void drawRibbons(bool previewLod = false) const { drawRibbonsLod(previewLod ? 2 : 0); }
    void drawRibbonsSoft() const;

    // V5.HAIR.5 Split-Stream Ping-Pong draws (uses active ping-pong VAO!)
    void drawRibbonsSplitLod(int lodLevel) const;
    void drawRibbonsSplitSoft() const;

    void drawLines(bool previewLod = false) const;
    void draw(bool previewLod = false) const { drawLines(previewLod); }

    void bindLightingVolume(GLuint textureUnit = 6) const;
    void bindDensityVolume(GLuint textureUnit = 6) const;
    void bindChiangLut(GLuint textureUnit = 7) const;

    bool isLoaded() const { return loaded_; }
    bool isV2Format() const { return isV2_; }
    uint32_t strandCount() const { return strandCount_; }
    uint32_t previewStrandCount() const { return fastStrandCount_; }
    uint32_t pointsPerStrand() const { return ptsPerStrand_; }
    uint32_t vertexCount() const { return vertexCount_; }
    uint32_t segmentCount() const { return lineIndexCount_ / 2; }
    uint32_t previewSegmentCount() const { return linePreviewIndexCount_ / 2; }
    uint32_t ribbonTriangleCountLod(int lodLevel) const {
        if (lodLevel == 2) return ribFastIndexCount_ / 3;
        if (lodLevel == 1) return ribMedIndexCount_ / 3;
        return ribIndexCount_ / 3;
    }
    uint32_t ribbonTriangleCount(bool previewLod = false) const {
        return ribbonTriangleCountLod(previewLod ? 2 : 0);
    }
    GLuint lightVolTex3D() const { return lightVolTex3D_; }
    GLuint densityTex3D() const { return densityTex3D_; }
    glm::vec3 volumeMin() const { return volMin_; }
    glm::vec3 volumeMax() const { return volMax_; }
    double densityBuildMs() const { return densityBuildMs_; }
    double lightVolBuildMs() const { return lightVolBuildMs_; }
    double vboUploadMs() const { return vboUploadMs_; }
    double chiangLutBuildMs() const { return chiangLutBuildMs_; }

private:
    void cleanup();
    void buildRawDensityGrid(const std::vector<HairVertexV2>& verts);

    static constexpr int VOL_N = 32;
    static constexpr int LUT_N = 64;

    bool loaded_ = false;
    bool isV2_ = false;

    // Monolithic V5.2..V5.4 Ribbon buffers
    GLuint ribVao_ = 0;
    GLuint ribVbo_ = 0;
    GLuint ribEbo_ = 0;
    GLuint ribEboMed_ = 0;
    GLuint ribEboFast_ = 0;
    GLuint ribEboSoft_ = 0;

    // V5.HAIR.5 Split-Stream Ping-Pong Ribbon buffers (Static 16B + 2x Dynamic 20B!)
    GLuint splitVao_[2] = {0, 0};
    GLuint splitDynVbo_[2] = {0, 0};
    GLuint splitStaticVbo_ = 0;
    int activeSplitIdx_ = 0;

    uint32_t ribIndexCount_ = 0;
    uint32_t ribMedIndexCount_ = 0;
    uint32_t ribFastIndexCount_ = 0;
    uint32_t ribSoftIndexCount_ = 0;

    // Legacy GL_LINES buffers
    GLuint lineVao_ = 0;
    GLuint lineVbo_ = 0;
    GLuint lineEbo_ = 0;
    GLuint lineEboPreview_ = 0;
    uint32_t lineIndexCount_ = 0;
    uint32_t linePreviewIndexCount_ = 0;

    std::vector<float> smoothDensity_;
    std::vector<HairRibbonVertex> streamBuf_;
    std::vector<HairRibbonDynVertex> dynStreamBuf_;
    std::vector<uint32_t> lodStrandOrder_;
    uint32_t medStrandCount_ = 0;
    GLuint densityTex3D_ = 0;
    GLuint lightVolTex3D_ = 0;
    GLuint chiangLutTex_ = 0;
    float lastLutBeta_ = -1.0f;

    glm::vec3 volMin_{-0.15f, -0.25f, -0.25f};
    glm::vec3 volMax_{ 0.15f,  0.18f,  0.12f};
    glm::vec3 lastKeyDir_{0.0f};
    glm::vec3 lastRimDir_{0.0f};
    bool lightVolValid_ = false;

    double densityBuildMs_ = 0.0;
    double lightVolBuildMs_ = 0.0;
    double vboUploadMs_ = 0.0;
    double chiangLutBuildMs_ = 0.0;

    uint32_t strandCount_ = 0;
    uint32_t fastStrandCount_ = 0;
    uint32_t ptsPerStrand_ = 0;
    uint32_t vertexCount_ = 0;
};

} // namespace fb
