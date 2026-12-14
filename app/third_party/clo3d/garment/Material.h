#pragma once
#include <string>
#include "../core/Types.h"

namespace clo3d {

struct FabricMaterial {
    MaterialId id;
    std::string name;
    float density_kg_m2 = 0.2f;
    float stretch_warp = 1.0f;
    float stretch_weft = 1.0f;
    float bending_stiffness = 0.1f;
    float shear_stiffness = 0.1f;
    float friction = 0.5f;
    float thickness_mm = 1.0f;
};

} // namespace clo3d
