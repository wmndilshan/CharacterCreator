#pragma once
#include "Math.h"
#include <vector>

namespace clo3d {

struct GarmentMesh {
    std::vector<Vec3> vertices;
    std::vector<Vec3> normals;
    std::vector<Vec2> uvs;
    std::vector<uint32_t> indices;

    void computeNormals() {
        normals.assign(vertices.size(), Vec3(0.0f));
        for (size_t i = 0; i < indices.size(); i += 3) {
            uint32_t i0 = indices[i];
            uint32_t i1 = indices[i+1];
            uint32_t i2 = indices[i+2];

            Vec3 v0 = vertices[i0];
            Vec3 v1 = vertices[i1];
            Vec3 v2 = vertices[i2];

            Vec3 n = glm::cross(v1 - v0, v2 - v0);
            normals[i0] += n;
            normals[i1] += n;
            normals[i2] += n;
        }
        for (auto& n : normals) {
            if (glm::length(n) > 0.0f) {
                n = glm::normalize(n);
            }
        }
    }
};

} // namespace clo3d
