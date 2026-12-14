#pragma once
#include "../geometry/Math.h"
#include "../geometry/Mesh.h"
#define GLM_ENABLE_EXPERIMENTAL
#include <glm/gtx/norm.hpp>
#include <cmath>

namespace clo3d {

class BodySurfaceQuery {
public:
    explicit BodySurfaceQuery(const GarmentMesh& bodyMesh) : m_mesh(bodyMesh) {}

    // Find closest surface point and outward normal
    Vec3 closestPoint(const Vec3& p, Vec3& outNormal) const {
        if (m_mesh.vertices.empty()) {
            outNormal = Vec3(0, 1, 0);
            return p;
        }

        Vec3 closest = m_mesh.vertices[0];
        float minDistSq = glm::distance2(p, closest);
        size_t closestIdx = 0;

        for (size_t i = 1; i < m_mesh.vertices.size(); ++i) {
            float dSq = glm::distance2(p, m_mesh.vertices[i]);
            if (dSq < minDistSq) {
                minDistSq = dSq;
                closest = m_mesh.vertices[i];
                closestIdx = i;
            }
        }

        if (closestIdx < m_mesh.normals.size()) {
            outNormal = m_mesh.normals[closestIdx];
        } else {
            outNormal = glm::normalize(p - Vec3(0, 1.0f, 0));
        }

        return closest;
    }

    bool isInside(const Vec3& p, float threshold = 0.02f) const {
        Vec3 normal;
        Vec3 cp = closestPoint(p, normal);
        return glm::dot(p - cp, normal) < threshold;
    }

private:
    const GarmentMesh& m_mesh;
};

} // namespace clo3d
