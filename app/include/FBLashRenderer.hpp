#pragma once
// Eyelashes as single hairs. The upper roots come from the lash cards of the head (they already travel with the lid), the
// lower ones from the edge of the lower lid, found where the eyeball stops being the front-most surface. Every hair starts
// away from the centre of its eye, so lashes turn down by themselves when the lid closes.
#include "FBBrowRenderer.hpp"
#include <array>   // std::array (not pulled in transitively by MinGW libstdc++)

namespace fb {

struct FBLashParams {
    bool enabled = true;
    int style = 1;                 // index into lashStyles()
    float upperLengthMm = 7.0f;    // [2, 16]
    float lowerLengthMm = 3.4f;    // [0, 10] 0 = none
    float thickness = 0.78f;       // [0.4, 2.5]
    float curl = 0.46f;            // [0, 1]
    float sweep = 0.35f;           // [0, 1] outer hairs lean outwards
    float clumping = 0.35f;        // [0, 1]
    float density = 0.9f;          // [0.3, 2]
    float flare = 0.15f;           // [0, 1] the outer third is longer (cat eye)
    float melanin = 0.95f;         // [0, 1]
    float redness = 0.10f;         // [0, 1]
    float roughness = 0.45f;       // [0.1, 1]
    glm::vec3 dyeColor{0.02f, 0.02f, 0.025f};   // sRGB
    float dye = 0.0f;              // [0, 1] mascara / coloured lashes
};

struct LashField { const char* id; const char* label; float lo, hi; const char* unit; float FBLashParams::*ptr; const char* help; };
inline constexpr LashField kLashFields[] = {
    {"upper_length_mm", "Upper length", 2.0f, 16.0f, "mm", &FBLashParams::upperLengthMm, "Length of the longest upper lashes"},
    {"lower_length_mm", "Lower length", 0.0f, 10.0f, "mm", &FBLashParams::lowerLengthMm, "Length of the lower lashes, 0 removes them"},
    {"thickness", "Thickness", 0.4f, 2.5f, "", &FBLashParams::thickness, "Width of one hair"},
    {"curl", "Curl", 0.0f, 1.0f, "", &FBLashParams::curl, "How far the tips turn up"},
    {"sweep", "Outer sweep", 0.0f, 1.0f, "", &FBLashParams::sweep, "Outer hairs lean towards the temple"},
    {"flare", "Outer flare", 0.0f, 1.0f, "", &FBLashParams::flare, "The outer third is longer than the middle"},
    {"clumping", "Clumping", 0.0f, 1.0f, "", &FBLashParams::clumping, "Tips stick together in small groups"},
    {"density", "Density", 0.3f, 2.0f, "", &FBLashParams::density, "Number of hairs"},
    {"melanin", "Melanin", 0.0f, 1.0f, "", &FBLashParams::melanin, "Natural colour from white to black"},
    {"redness", "Redness", 0.0f, 1.0f, "", &FBLashParams::redness, "Red pigment"},
    {"roughness", "Roughness", 0.1f, 1.0f, "", &FBLashParams::roughness, "Low is glossy, high is matt"},
    {"dye", "Dye amount", 0.0f, 1.0f, "", &FBLashParams::dye, "Mascara or dye over the natural colour"}};

struct LashStyle { const char* id; const char* label; const char* help; };
const std::vector<LashStyle>& lashStyles();                 // "none" is 0
int lashStyleIndex(const std::string& id);                  // -1 = unknown
void applyLashStyle(int style, FBLashParams& p);            // shape only, the colour stays

class FBLashRenderer {
public:
    ~FBLashRenderer() { destroy(); }
    bool init(const std::string& shaderDir, std::string& err);
    void destroy();
    // finds the roots again when the head changed, then rebuilds the hairs on the current surface
    void sync(const FaceMeshData& mesh, const glm::vec3& leftEye, const glm::vec3& rightEye, const FBLashParams& p);
    void draw(const glm::mat4& model, const glm::mat4& view, const glm::mat4& proj, const glm::vec3& camPos, const glm::vec2& viewport,
              const FBBrowLights& lights, const FBLashParams& p);
    bool ready() const { return loaded_ && upper_[0].size() + upper_[1].size() > 8; }   // this head has lash roots
    int hairCount() const { return hairs_; }
    int lowerRootCount() const { return int(lower_[0].size() + lower_[1].size()); }

private:
    struct Root { std::array<uint32_t, 3> v{}; glm::vec3 bary{0.0f}; };
    struct Vertex { glm::vec3 pos, tan; glm::vec4 data; };   // data: side, u, seed, width (m)
    void findRoots(const FaceMeshData& mesh, const glm::vec3 eye[2]);
    void grow(const std::vector<glm::vec3>& line, const glm::vec3& eye, float side, bool top, const FBLashParams& p, uint32_t seed);

    std::vector<Root> upper_[2], lower_[2];   // nasal to temporal, [0] the character's left eye
    size_t rootVerts_ = 0, rootFaces_ = 0;
    const void* rootMesh_ = nullptr;
    glm::vec3 rootProbe_{1e9f};               // a rest vertex: another head with the same topology is another head
    std::vector<Vertex> verts_;
    std::vector<uint32_t> idx_;
    Shader sh_;
    GLuint vao_ = 0, vbo_ = 0, ebo_ = 0;
    int hairs_ = 0;
    bool loaded_ = false;
};

}  // namespace fb
