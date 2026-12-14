#pragma once

#include "Mesh.hpp"
#include "AnatomyController.hpp"

#include <string>

namespace fb {

struct ExportReport {
    bool success = false;
    std::string objPath;
    std::string mtlPath;
    std::string texturePath;
    std::string metadataPath;
    size_t exportedVertices = 0;
    size_t exportedFaces = 0;
    size_t exportedUVs = 0;
    size_t exportedNormals = 0;
    double exportTimeMs = 0.0;
    bool reloadVerified = false;
    double reloadMaxVertexErrorMm = 0.0;
    std::string message;
};

class ExportManager {
public:
    static ExportReport exportCurrentAssembly(
        const FaceMeshData& mesh,
        const NoseParams& noseParams,
        const ExpressionParams& exprParams,
        const std::string& outputDir,
        const std::string& baseName = "phase_n11_exported_face",
        bool verifyReload = true);
};

} // namespace fb

