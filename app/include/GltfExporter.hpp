#pragma once
// binary glTF 2.0 (.glb) writer for character export. Static primitives (posed meshes with normals, UVs and PBR
// materials, optional embedded PNG/JPEG base-colour texture) and one optional skinned mesh with a joint hierarchy and a
// sampled rotation animation. Every node carries extras { licence, source } so downstream tools keep provenance.
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace fb {

struct GltfMaterial {
    std::string name;
    glm::vec4 baseColor{1.0f};      // linear
    float roughness = 0.6f, metallic = 0.0f;
    std::string textureFile;         // optional PNG/JPEG embedded as baseColorTexture
    bool doubleSided = false;
};

struct GltfPrimitive {
    std::vector<glm::vec3> pos, nrm;
    std::vector<glm::vec2> uv;       // glTF convention (v down); empty = none
    std::vector<uint32_t> idx;
    int material = -1;
};

struct GltfMeshNode {
    std::string name, licence, source;
    std::vector<GltfPrimitive> prims;
};

struct GltfSkinnedMesh {           // single primitive, bind pose = rest
    std::string name, licence, source;
    GltfPrimitive prim;
    std::vector<std::array<uint16_t, 4>> joints;
    std::vector<glm::vec4> weights;
    std::vector<std::string> jointNames;
    std::vector<int> parents;        // -1 root
    std::vector<glm::vec3> restJoints;   // world rest positions
    // animation: frames x joints local rotations, root translation per frame
    float fps = 30.0f;
    std::vector<std::vector<glm::quat>> rotations;
    std::vector<glm::vec3> rootTranslation;
    std::vector<float> groundLift;   // per-frame ground-lock lift already included in rootTranslation (diagnostic only)
    std::string animationName = "clip";
};

struct GltfExportStats {
    size_t nodes = 0, meshes = 0, primitives = 0, vertices = 0, triangles = 0, images = 0, joints = 0, animFrames = 0;
    size_t bytes = 0;
};

bool writeGlb(const std::string& path, const std::vector<GltfMaterial>& materials, const std::vector<GltfMeshNode>& nodes,
              const GltfSkinnedMesh* skinned, const std::string& generator, const std::string& assetExtrasJson,
              GltfExportStats& stats, std::string& err);

}  // namespace fb
