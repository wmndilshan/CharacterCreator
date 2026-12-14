#pragma once

#include "Mesh.hpp"
#include <string>

namespace fb {

class MeshLoader {
public:
    static bool loadOBJ(const std::string& objPath, FaceMeshData& outData, std::string& outError);
    static bool loadMTL(const std::string& mtlPath, std::unordered_map<std::string, MaterialProps>& materials, std::string& outError);
    static bool loadRigMetadataJSON(const std::string& jsonPath, FaceMeshData& data, std::string& outError);
};

} // namespace fb

