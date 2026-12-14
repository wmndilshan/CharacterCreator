#pragma once
#include <string>
#include <vector>
#include "../core/Types.h"
#include "Panel.h"
#include "Seam.h"
#include "Material.h"

namespace clo3d {

struct Garment {
    GarmentId id;
    std::string name;
    int schemaVersion = 1;
    std::vector<Panel> panels;
    std::vector<Seam> seams;
    std::vector<FabricMaterial> materials;
};

} // namespace clo3d
