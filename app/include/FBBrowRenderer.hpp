#pragma once

#include "Mesh.hpp"
#include "Shader.hpp"

#include <GL/glew.h>
#include <glm/glm.hpp>
#include <cstdint>
#include <string>
#include <vector>

namespace fb {

struct FBBrowParams {
    bool enabled = true;
    int preset = 0;                 // 0=Natural Arch, 1=High Arch, 2=Straight, 3=Full Bushy, 4=Fine Tapered
    float density = 1.35f;          // [0.25, 2.0]
    float thickness = 0.96f;        // [0.4, 1.8] vertical band thickness
    float archHeight = 0.96f;       // [0.2, 2.0] arch peak lift
    float archPeakPos = 0.65f;      // [0.45, 0.82] u position of arch peak
    float innerSlant = 0.65f;       // [0.2, 1.0] medial upward fan
    float tailLength = 1.02f;       // [0.55, 1.35] lateral tail reach
    float hairLengthMm = 5.4f;      // [3.0, 11.0] individual hair length
    float widthScale = 0.80f;       // [0.4, 2.2] individual hair thickness
    float taper = 0.88f;            // [0.2, 1.0] root-to-tip taper
    float clumping = 0.42f;         // [0.0, 1.0] herringbone convergence onto central spine
    float messiness = 0.16f;        // [0.0, 1.0] angular/loft jitter
    float verticalOffsetMm = 0.0f;  // [-4.0, 4.0] brow height offset
    float eumelanin = 8.0f;         // [0.5, 12.0]
    float pheomelanin = 0.4f;       // [0.0, 6.0]
    glm::vec3 tintColor{0.08f, 0.05f, 0.04f};
    float tintMix = 0.0f;           // [0.0, 1.0]
    float photoShape = 1.0f;        // [0.0, 1.0] 1: hairs where the photo shows them, 0: the generic arch (no map: always generic)
    float curve = 0.5f;             // [0.0, 1.0] how much a hair bends into the flow of the brow
    float lift = 0.35f;             // [0.0, 1.0] how far the hairs stand off the skin
    float strays = 0.25f;           // [0.0, 1.0] short fine hairs around the outline
};

struct FBBrowLights {
    glm::vec3 keyDir{0.4f, 0.6f, 0.7f}, keyColor{1.0f};
    glm::vec3 fillDir{-0.5f, 0.2f, 0.7f}, fillColor{0.35f};
    glm::vec3 rimDir{0.0f, 0.5f, -0.8f}, rimColor{0.35f};
    float ambient = 0.3f;
    int toneMapLegacy = 0;   // 1: legacy per-channel ACES (render.colour tone_map legacy)
};

class FBBrowRenderer {
public:
    FBBrowRenderer() = default;
    ~FBBrowRenderer() { destroy(); }
    FBBrowRenderer(const FBBrowRenderer&) = delete;
    FBBrowRenderer& operator=(const FBBrowRenderer&) = delete;

    static void applyPreset(int presetIdx, FBBrowParams& p);

    bool init(const std::string& shaderDir, std::string& err);
    void destroy();

    // Rebuilds follicle topology + strands whenever topology/density/preset params change,
    // then updates deformed vertices + uploads GPU VBO/EBO.
    void rebuildAndUpload(const FaceMeshData& meshData, const glm::vec3& leftEyeC,
                          const glm::vec3& rightEyeC, const FBBrowParams& params);

    // Fast deform update (< 0.1 ms CPU): re-evaluates existing follicles on deformed mesh triangles.
    void updateDeformed(const FaceMeshData& meshData, const FBBrowParams& params);

    void draw(const glm::mat4& model, const glm::mat4& view, const glm::mat4& proj,
              const glm::vec3& camPos, const glm::vec2& viewport,
              const FBBrowLights& lights, const FBBrowParams& params, bool fastLod = false);

    // Brows measured on the subject's photo, in the head's UV space (pipeline/skin_generate.py brow_map.png; RGBA8, row 0 = v 1):
    // r coverage, g/b cos and sin of twice the hair direction, a confidence of the direction. Empty: no map.
    void setMap(std::vector<uint8_t> rgba, int w, int h);
    bool hasMap() const { return mapW_ > 0; }

    bool ready() const { return loaded_ && indexCount_ > 0; }
    int hairCount() const { return int(follicles_.size()); }

private:
    struct Follicle {
        uint32_t triIdx = 0;
        glm::vec3 bary{0.3333f};
        float sideSign = 1.0f; // +1 left (+X), -1 right (-X)
        float archU = 0.0f;    // [0..1] medial->lateral
        float archV = 0.0f;    // [-1..1] lower->upper
        float seed = 0.5f;
        float r0 = 0.5f, r1 = 0.5f, r2 = 0.5f;
        float len = 1.0f, wid = 1.0f;             // fringe and stray hairs are shorter and finer
        glm::vec3 dir{0.0f}; float dirW = 0.0f;   // direction read from the photo (rest pose, unit) and how far to trust it
        float slope = 0.0f;                       // rise of the brow's middle line here (dy per dx towards the temple)
    };

    struct Vertex {
        glm::vec3 pos;
        glm::vec3 tan;
        glm::vec4 data; // x: side (-1/+1), y: u (0..1), z: seed, w: widthM
    };

    struct BrowTri {
        uint32_t v0 = 0, v1 = 0, v2 = 0;
        glm::vec2 uv[3]{glm::vec2(-1.0f), glm::vec2(-1.0f), glm::vec2(-1.0f)};
    };
    glm::vec4 sampleMap(const glm::vec2& uv) const;
    bool placeFromMap(const FaceMeshData& m, const FBBrowParams& p, int perSide);

    std::vector<BrowTri> browTris_;
    std::vector<Follicle> follicles_;
    std::vector<Vertex> cpuVerts_;
    std::vector<uint32_t> cpuIndices_;

    Shader sh_;
    GLuint vao_ = 0, vbo_ = 0, ebo_ = 0;
    GLsizei indexCount_ = 0;
    bool loaded_ = false;
    uint32_t lastMeshVertCount_ = 0;
    float lastDensityBuilt_ = -1.0f;
    float lastThicknessBuilt_ = -1.0f;
    float lastArchBuilt_ = -1.0f;
    float lastPeakBuilt_ = -1.0f;
    float lastTailBuilt_ = -1.0f;
    float lastVertOffBuilt_ = 999.0f;
    float lastPhotoBuilt_ = -1.0f, lastStraysBuilt_ = -1.0f;
    std::vector<uint8_t> map_;
    int mapW_ = 0, mapH_ = 0;
};

} // namespace fb
