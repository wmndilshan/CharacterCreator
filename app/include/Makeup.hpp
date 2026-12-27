#pragma once
// Makeup: foundation with concealer, eyes, blush and lipstick, as layers of paint over the skin picture.
// The masks are drawn in this character's own measures (distance from the lash line, round the eye, across the lip), so one
// style fits every head. The layers are mixed into a copy of the skin texture when something changes; while drawing they cost
// no extra texture. The alpha of that copy carries the finish: 1 = bare skin, lower = painted, lowest = painted and shiny.
// The set of controls, the style names and the order of the layers follow the makeup panel of Humanoit (MIT, see
// docs/third-party.md); the masks are our own because the texture layouts differ.
#include "Mesh.hpp"

#include <GL/glew.h>
#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

#include <cstdint>
#include <string>
#include <vector>

namespace fb {

class Texture2D;

struct MakeupParams {       // colours as on the screen (sRGB), 0..1
    int foundation = 0, eyes = 0, blush = 0, lips = 0;          // index into the style lists, 0 = none
    int foundationMatch = 1;                                    // 1: the person's own skin colour, foundationColor is not used
    glm::vec3 foundationColor{0.85f, 0.66f, 0.52f};
    float foundationIntensity = 0.5f, foundationRoughness = 0.65f, concealer = 0.57f;
    glm::vec3 eyePrimary{0.33f, 0.12f, 0.05f}, eyeSecondary{0.03f, 0.025f, 0.025f};
    float eyeRoughness = 0.75f, eyeOpacity = 0.85f, eyeEdge = 0.5f, eyeSecondaryStrength = 1.0f, eyeMetalness = 0.0f;
    glm::vec3 blushColor{0.84f, 0.36f, 0.38f};
    float blushIntensity = 0.4f, blushRoughness = 0.6f;
    glm::vec3 lipColor{0.66f, 0.13f, 0.16f};
    float lipRoughness = 0.30f, lipOpacity = 0.7f, lipMetalness = 0.0f;
    bool any() const { return foundation || eyes || blush || lips; }
};
bool operator==(const MakeupParams& a, const MakeupParams& b);

struct MakeupStyle { const char* id; const char* label; const char* help; };
enum class MakeupPart { Foundation, Eyes, Blush, Lips, Count };
const char* makeupPartId(MakeupPart p);
const std::vector<MakeupStyle>& makeupStyles(MakeupPart p);     // "none" is 0
int& makeupStyle(MakeupParams& p, MakeupPart part);
int makeupStyleIndex(MakeupPart p, const std::string& id);      // -1 = unknown

struct MakeupField { const char* id; const char* label; MakeupPart part; float lo, hi; float MakeupParams::*ptr; const char* help; };
const std::vector<MakeupField>& makeupFields();
struct MakeupColour { const char* id; const char* label; MakeupPart part; glm::vec3 MakeupParams::*ptr; };
const std::vector<MakeupColour>& makeupColours();
std::vector<glm::vec3> foundationPalette();                     // 5 undertones (cool to warm) x 7 depths (light to deep), row by row
MakeupParams defaultMakeup();                                   // a light everyday look

nlohmann::json makeupToJson(const MakeupParams& p);
MakeupParams makeupFromJson(const nlohmann::json& j);           // unknown or missing values keep their default

class MakeupLayer {
public:
    ~MakeupLayer() { release(); }
    // the skin with its makeup, or 0 when there is none or this head has no face layout; works only when something changed
    GLuint update(const Texture2D& skin, const FaceMeshData& mesh, const MakeupParams& p);
    void release();
    glm::vec3 skinTone() const { return tone_; }                // the person's own skin colour, linear
    bool eyesFound() const { return !eye_[0].empty() && !eye_[1].empty(); }

private:
    struct Texel { uint32_t at; float s, up, low, upper, beyond, y; };   // see eyeChart()
    void eyeChart(const FaceMeshData& mesh, int e);
    void paintFace(const MakeupParams& p);
    void paintEyes(const MakeupParams& p);
    void paintLips(const MakeupParams& p);
    glm::vec3 lowAt(float u, float v) const;

    int w_ = 0, h_ = 0;
    uint64_t skinSerial_ = 0;
    glm::vec3 probe_{1e9f};
    size_t probeN_ = 0;
    MakeupParams done_;
    bool valid_ = false;
    std::vector<uint8_t> base_, face_, out_;                    // the skin; with foundation and blush; with everything
    std::vector<glm::vec3> low_;                                // the skin without its detail, small, linear
    std::vector<Texel> eye_[2];
    glm::vec3 tone_{0.6f, 0.4f, 0.3f};
    GLuint tex_ = 0;
};

}  // namespace fb
