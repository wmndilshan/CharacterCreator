#pragma once

#include <GL/glew.h>
#include <glm/glm.hpp>
#include <string>
#include <unordered_map>
#include <vector>

namespace fb {

struct MaterialProps {
    std::string name;
    glm::vec3 baseColor{0.82f, 0.64f, 0.54f};
    glm::vec3 specular{0.18f, 0.18f, 0.18f};
    float roughness = 0.48f;
    float metallic = 0.0f;
    float ao = 1.0f;
    float wrapSSS = 0.25f;
    float specularStrength = 0.8f;
    bool useTexture = false;
    std::string diffuseTexPath;
    std::string normalTexPath;   // tangent-space normal map (MTL map_Bump), e.g. a scanned base head's detail
    std::string roughTexPath;    // roughness map (MTL map_Pr), relative modulation of the skin roughness
    std::string specTexPath;     // specular map (MTL map_Ks), relative modulation of the skin specular
};

struct MaterialDrawGroup {
    std::string materialName;
    uint32_t indexOffset = 0; // offset in indices array
    uint32_t indexCount = 0;  // number of indices
};

struct RenderVertex {
    glm::vec3 pos;
    glm::vec3 normal;
    glm::vec2 texCoord;
    float subunitId;
    float research = 0.0f; // N1.4: per-vertex research scalar (identity displacement mm or evidence confidence)
    float ao = 1.0f;       // baked geometric ambient occlusion (HeadModel::computeVertexAO), 1 = open
    float strain = 1.0f;   // real-time local areal strain sqrt(curArea / restArea): <1 compressed, >1 stretched
};

struct FaceCorner {
    int32_t vIdx = 0;
    int32_t vtIdx = -1;
    int32_t vnIdx = -1;
};

struct SourceFace {
    FaceCorner corners[3];
    std::string materialName;
};

class FaceMeshData {
public:
    // Logical OBJ-level geometry (meters, anatomical Y-up, +Z anterior)
    std::vector<glm::vec3> restPositions;
    std::vector<glm::vec3> currentPositions;
    std::vector<glm::vec3> currentNormals;
    std::vector<glm::vec2> texCoords;
    std::vector<float> vertexSubunitIds;
    std::vector<float> vertexResearch; // N1.4: optional, size == restPositions.size()
    std::vector<float> vertexAO;       // baked ambient occlusion per OBJ vertex (empty = none)
    std::vector<float> vertexThin;     // how thin the auricle is at each OBJ vertex, 0 thick .. 1 thin (empty = not measured)
    std::vector<float> vertexStrain;   // real-time areal strain per OBJ vertex (1.0 = rest, <1 compressed, >1 stretched)
    std::vector<SourceFace> sourceFaces;

    // Materials
    std::unordered_map<std::string, MaterialProps> materials;
    std::vector<std::string> mtlFileNames;

    // GPU-expanded render buffers (handling distinct v/vt pairs cleanly)
    std::vector<RenderVertex> gpuVertices;
    std::vector<uint32_t> gpuIndices;
    std::vector<uint32_t> gpuToSourceVertex;
    std::vector<MaterialDrawGroup> drawGroups;

    // Anatomical metadata (optional vertex sets loaded from JSON metadata)
    std::unordered_map<std::string, std::vector<uint32_t>> vertexSets;
    uint32_t headVertexCount = 5023;

    void recomputeNormalsAndSyncGPUVertices();
};

class GPUMesh {
public:
    GPUMesh() = default;
    ~GPUMesh();

    GPUMesh(const GPUMesh&) = delete;
    GPUMesh& operator=(const GPUMesh&) = delete;

    bool upload(const FaceMeshData& data);
    void updateDynamicVertices(const FaceMeshData& data);
    void drawGroup(const MaterialDrawGroup& group) const;
    void drawBackOfHead() const;   // skin triangles behind the ears: seen from inside they close an open mouth
    void drawAll() const;

    bool isUploaded() const { return vao_ != 0; }

private:
    GLuint vao_ = 0;
    GLuint vbo_ = 0;
    GLuint ebo_ = 0;
    GLuint backEbo_ = 0;
    GLuint restVbo_ = 0;       // resting position + ear thinness, resting normal: skin detail is laid out in millimetres of the head at rest
    uint64_t restHash_ = 0;
    void uploadRest(const FaceMeshData& data);
    uint32_t backCount_ = 0;
    uint32_t indexCount_ = 0;
    uint32_t vertexCount_ = 0;
};

} // namespace fb

