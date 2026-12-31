#pragma once
// Hands and feet of the body: finger and toe joints, shape controls and nail plates. The body model has one joint per hand
// and per foot; here every digit gets its own chain of three joints, laid through the mesh from its tip, and is bent in the
// rest frame before the body pose. No OpenGL in here (tests/native/hand_foot_test.cpp).
#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace fb {

constexpr int kDigits = 5;   // thumb, index, middle, ring, little / big toe .. little toe

struct DigitPose {
    float curl = 0.0f;                       // [-0.25, 1] all joints together
    float spread = 0.0f;                     // [-15, 25] deg, + = away from the middle finger / second toe
    std::array<float, 3> bend{0, 0, 0};      // deg added per joint, knuckle first
};
using LimbPose = std::array<DigitPose, kDigits>;

struct HandShape {
    float sizePct = 0, palmWidthPct = 0, palmThicknessPct = 0;
    float fingerLengthPct = 0, thumbLengthPct = 0, fingerWidthPct = 0, tipTaper = 0;
    float knuckleMm = 0, jointMm = 0;
    // surface
    float knuckleCrease = 0.5f, knuckleTone = 0.35f, knuckleSheen = 0.2f, tendons = 0.3f, tendonResponse = 0.6f, veins = 0.25f;
};
struct FootShape {
    float sizePct = 0, widthPct = 0, toeLengthPct = 0, toeWidthPct = 0, bigToePct = 0, toeTaper = 0;
    float archMm = 0, instepMm = 0, heelMm = 0, ankleMm = 0;
    float knuckleCrease = 0.35f, knuckleTone = 0.25f, tendons = 0.2f, veins = 0.2f;
};
template <class S> struct LimbField { const char* id; const char* label; float lo, hi; const char* unit; const char* group; float S::*ptr; const char* help; };
const std::vector<LimbField<HandShape>>& handFields();
const std::vector<LimbField<FootShape>>& footFields();

enum class NailShape { Round = 0, Square, Oval, Almond, Stiletto, Coffin, Count };
const char* nailShapeId(int s);
struct NailStyle {
    bool enabled = true;
    int shape = 0;
    float lengthMm = 1.0f;       // [0, 25] free edge past the finger tip
    float widthPct = 0.0f;       // [-25, 25]
    float curve = 0.5f;          // [0, 1] how round the plate is from side to side
    float polish = 0.0f;         // [0, 1] natural to fully painted
    float gloss = 0.55f;         // [0, 1]
    glm::vec3 color{0.72f, 0.10f, 0.16f};   // sRGB
    float tipWhite = 0.35f;      // [0, 1] pale free edge (1 = French tip)
};
struct NailField { const char* id; const char* label; float lo, hi; const char* unit; float NailStyle::*ptr; };
inline constexpr NailField kNailFields[] = {
    {"length_mm", "Length", 0.0f, 25.0f, "mm", &NailStyle::lengthMm}, {"width_pct", "Width", -25.0f, 25.0f, "%", &NailStyle::widthPct},
    {"curve", "Side curve", 0.0f, 1.0f, "", &NailStyle::curve}, {"polish", "Polish", 0.0f, 1.0f, "", &NailStyle::polish},
    {"gloss", "Gloss", 0.0f, 1.0f, "", &NailStyle::gloss}, {"tip_white", "White tip", 0.0f, 1.0f, "", &NailStyle::tipWhite}};

struct LimbPosePreset { const char* id; const char* label; LimbPose pose; };
const std::vector<LimbPosePreset>& handPoses();
const std::vector<LimbPosePreset>& footPoses();
const char* digitName(bool foot, int d);   // "thumb" / "big"

struct HandFootState {     // [0] the character's left side (+x), [1] right
    std::array<HandShape, 2> hand;
    std::array<FootShape, 2> foot;
    std::array<LimbPose, 2> fingers{}, toes{};
    NailStyle fingernails, toenails;
    HandFootState() { toenails.lengthMm = 0.4f; }
};

struct NailVertex { glm::vec3 p, n; glm::vec2 uv; };   // u across [-1, 1], v along: 0 cuticle, 1 finger tip, above 1 free edge
struct NailPlace { glm::vec3 cuticle{0.0f}, along{1, 0, 0}; float halfWidth = 0.0f, bed = 0.0f; };   // rest pose, metres; halfWidth 0 = no nail
struct NailMesh {
    std::vector<NailVertex> rest;
    std::vector<NailPlace> place;    // limb x digit, for the skin around the plate
    std::vector<uint32_t> anchor;    // body vertex that carries the whole nail
    std::vector<uint16_t> idx;
    std::vector<uint8_t> toe;        // per vertex
};

class HandFootRig {
public:
    // v_template and faces of the body model (6890 vertices), joints of the template (24 * 3)
    void init(const std::vector<float>& rest, const std::vector<uint16_t>& faces, const std::vector<float>& joints);
    bool ready() const { return !limb_[0].digits.empty(); }

    void applyShape(std::vector<float>& v, const std::vector<float>& joints, const HandFootState& s) const;   // in place, rest frame, metres
    void locate(const std::vector<float>& shaped, const std::vector<float>& joints);  // joint positions on this shape
    bool posed(const HandFootState& s) const;
    // bends the digits: v in place (rest frame), rot gets one matrix for every vertex listed in touched()
    void applyPose(std::vector<float>& v, const HandFootState& s, std::vector<glm::mat3>& rot) const;
    const std::vector<uint32_t>& touched() const { return touched_; }
    NailMesh buildNails(const std::vector<float>& surf, const std::vector<uint32_t>& surfFaces, const std::vector<float>& base,
                        const HandFootState& s) const;

    // limb: 0 left hand, 1 right hand, 2 left foot, 3 right foot. joint 0..2, 3 = the tip
    glm::vec3 joint(int limb, int digit, int j) const { return limb_[limb].digits[size_t(digit)].q[j]; }
    glm::vec3 root(int limb) const { return limb_[limb].root; }

private:
    struct Digit {
        uint32_t tip = 0;
        std::vector<uint32_t> ring[3];      // vertices around the sections the joints are measured from
        float reach = 0.0f;                 // knuckle beyond the last section (m, template)
        glm::vec3 q[4];                     // knuckle, middle, end joint, tip
        std::vector<uint32_t> v;            // vertices that follow this digit
        std::vector<float> m;               // how much
        std::vector<uint8_t> shaft;         // 1 = belongs to this digit alone
    };
    struct Limb { std::vector<Digit> digits; glm::vec3 root{0.0f}; float side = 1.0f; bool foot = false; };
    void locateLimb(Limb& l, const std::vector<float>& v) const;
    static void setRoot(Limb& l, int limb, const std::vector<float>& joints);
    static glm::vec3 palm(const Limb& l, int digit, int joint, const glm::vec3& dir);
    std::array<Limb, 4> limb_;
    std::vector<uint32_t> touched_;
    std::vector<int32_t> slot_;             // body vertex -> index in touched_
};

}  // namespace fb
