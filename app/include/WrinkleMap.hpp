#pragma once
// Skin wrinkles of the 13 regions of FaceRig.hpp. The lines are laid between the head's own 68 landmarks and rasterised once
// per head into a tangent-space slope map in the skin UVs; every vertex carries how much of the wrinkles under it shows, so a
// change of expression costs no texture work. Procedural creases: where lines usually run on a face, not measured from a photo.
#include "FaceRig.hpp"

#include <GL/glew.h>
#include <array>
#include <vector>

namespace fb {

class WrinkleMap {
public:
    void build(const FaceMeshData& mesh, const std::array<glm::vec3, 68>& lm);   // GL thread
    bool ready() const { return tex_ != 0; }
    GLuint texture() const { return tex_; }
    // per-vertex amounts for this expression into mesh.vertexResearch (the GPU attribute the skin shader reads)
    void apply(FaceMeshData& mesh, const ExpressionParams& ex) const;

private:
    GLuint tex_ = 0;
    size_t nV_ = 0;
    std::array<std::vector<std::pair<int, float>>, kWrinkleRegions> weight_;
};

}  // namespace fb
