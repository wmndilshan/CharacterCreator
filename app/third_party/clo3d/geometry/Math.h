#pragma once
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <vector>

namespace clo3d {

using Vec2 = glm::vec2;
using Vec3 = glm::vec3;
using Vec4 = glm::vec4;
using Mat4 = glm::mat4;

struct BoundingBox2D {
    Vec2 minBound{0.0f};
    Vec2 maxBound{0.0f};
};

struct BoundingBox3D {
    Vec3 minBound{0.0f};
    Vec3 maxBound{0.0f};
};

} // namespace clo3d
