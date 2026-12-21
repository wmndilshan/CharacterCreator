#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace fb {

enum class FaceDetailMode : int {
    Disabled = 0,
    IdentityOnly = 1,
    ExpressionOnly = 2,
    Combined = 3
};

struct FaceDetailExprInput {
    bool isPhotoFlame = false;
    bool hasPhotoFlame = false;
    float photoFlameWeight = 0.0f;
    float smile = 0.0f;
    float openSmile = 0.0f;
    float purse = 0.0f;
    float speech = 0.0f;
    float jawDeg = 0.0f;
    float browRaise = 0.0f;
    float squint = 0.0f;
    float facsMax = 0.0f;
    float facsSmile = 0.0f;
    float facsBrowUp = 0.0f;
    float facsBrowDown = 0.0f;
    float facsJaw = 0.0f;
};

class FaceDetailBundle {
public:
    static constexpr const char* kSchema = "cc_layered_face_detail_v1";
    static constexpr float kDisplacementRangeMm = 8.0f;

    int width = 0;
    int height = 0;
    std::array<float, 2> texelMm{0.0f, 0.0f};
    std::filesystem::path root;
    std::string expressionDriver = "photo_flame";
    bool metricDisplacementRecovered = false;
    std::string provenanceKind;
    float identityMaxAbsMm = 0.0f;
    float expressionMaxAbsMm = 0.0f;
    std::vector<float> identityMm;
    std::vector<float> expressionMm;
    std::vector<float> confidence;
    std::vector<float> coverage;
    std::vector<float> identityNormal;
    std::vector<float> expressionNormal;

    bool load(const std::filesystem::path& directory, std::string& error);
    void clear();
    bool valid() const;

    bool composeDisplacement(float expressionWeight, std::vector<float>& out, std::string& error) const;
    bool tangentNormal(float expressionWeight, std::vector<float>& out, std::string& error) const;
    bool interpolatedNormal(float expressionWeight, std::vector<float>& out, std::string& error) const;
    bool composeSlopeNormals(float idWeight, float exprWeight, std::vector<float>& out, std::string& error) const;
    float sampleDisplacementMm(float u, float v, float expressionWeight) const;
    float evaluateExpressionWeight(const FaceDetailExprInput& in) const;

    static void composeSlopeNormal(const float* nId, const float* nExpr, float idWeight, float exprWeight, float* out);
    static void packNormalBottomUpRGBA8(const std::vector<float>& normals, int width, int height,
                                        std::vector<unsigned char>& outRGBA);
    static float decodeDisplacementMm(std::uint16_t encoded);
    static float sampleField(const std::vector<float>& field, int width, int height, float u, float v);
};

std::filesystem::path findFaceDetailBundleDir(const std::filesystem::path& headObjPath,
                                              const std::string& explicitDir = "");
std::string faceDetailSha256(const std::filesystem::path& path, std::string& error);

} // namespace fb
