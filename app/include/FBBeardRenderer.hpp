#pragma once

// Facial hair: stubble to full beards as real strands rooted in the skin.
// Follicles are bound to skin triangles (barycentric), so the hair follows expressions and jaw motion. The beard area
// is measured on each head (eye centres + the midline profile: nose tip, subnasale, mouth, chin) and split into zones
// (moustache, chin, cheeks, sideburns, neck) that styles weight independently. Drawn with the eyebrow strand shader.

#include "FBBrowRenderer.hpp"   // FBBrowLights, shared strand shader
#include "Mesh.hpp"
#include "Shader.hpp"

#include <GL/glew.h>
#include <glm/glm.hpp>
#include <cstdint>
#include <functional>
#include <memory>
#include <unordered_map>
#include <string>
#include <vector>

namespace fb {

// Hand-painted beard: what the brush added to or took from the style, stored in 2.5 mm cells of the neutral head's space
// (independent of the mesh and its UVs). x: hair cover [-1 shaved .. +1 grown], y: length [-1 .. +1] = a quarter .. 4 times
class BeardPaint {
public:
    enum Mode { Grow = 0, Shave = 1, Longer = 2, Shorter = 3, Restore = 4 };
    static constexpr float kCell = 0.0025f;
    glm::vec2 sample(const glm::vec3& q) const;
    void dab(const glm::vec3& q, float radius, float strength, Mode mode);
    bool empty() const { return cells_.empty(); }
    uint64_t version() const { return version_; }
    void touch();                                    // makes the renderer rebuild
    std::vector<float> toArray() const;              // ix, iy, iz, cover, length per cell
    static std::shared_ptr<BeardPaint> fromArray(const std::vector<float>& a);
private:
    std::unordered_map<uint64_t, glm::vec2> cells_;
    uint64_t version_ = 0;
};

struct FBBeardParams {
    bool enabled = false;
    int preset = 0;
    float lengthMm = 1.5f;       // [0.3, 60] hair length
    float density = 1.0f;        // [0.2, 2.0]
    float moustache = 1.0f;      // zone coverage [0, 1]
    float chin = 1.0f;
    float cheeks = 1.0f;
    float sideburns = 1.0f;
    float neck = 1.0f;
    float cheekLineMm = 0.0f;    // [-15, 15] + raises the upper edge on the cheeks
    float neckLineMm = 0.0f;     // [-20, 20] + raises the lower edge on the neck
    float jawBandMm = 0.0f;      // [0, 40] > 0 keeps cheeks and chin to a band above the jaw (chin strap)
    float edgeSoftness = 0.5f;   // [0, 1] faded (natural) vs. crisp (trimmed) edges
    float widthScale = 1.0f;     // [0.5, 2.0] hair thickness
    float messiness = 0.35f;     // [0, 1] direction scatter
    float curl = 0.15f;          // [0, 1]
    float clump = 0.5f;          // [0, 1] hairs gathering into tufts toward the tips
    float sideLength = 1.0f;     // [0.1, 2] cheek / sideburn length relative to lengthMm (low: faded sides)
    float chinLength = 1.0f;     // [0.3, 3] chin length relative to lengthMm
    float moustacheLength = 1.0f;// [0.3, 3] moustache length; up to 1 it is trimmed to the lip, 2 hangs over it
    float eumelanin = 7.5f;      // [0.5, 12]
    float pheomelanin = 0.5f;    // [0, 6]
    float gray = 0.0f;           // [0, 1] share of white hairs
    float shadow = 0.5f;         // [0, 1] skin shadow under short hair (hair below the skin shows through)
    float photoCoverage = 0.0f;  // [0, 1] 0 = zone model only, 1 = follicle density from the photo's coverage map
    float photoSkin = 1.0f;      // [0, 1] >= 0.5 keeps the beard painted into a photo head's skin, below it the shaved skin is used
    std::shared_ptr<const BeardPaint> paint;   // brush edits on top of the style; null without any
};

struct BeardField {
    const char* name;
    float lo, hi;
    const char* label;
    const char* unit;
    float FBBeardParams::*ptr;
};

inline const std::vector<BeardField>& beardFields() {
    static const std::vector<BeardField> f = {
        {"lengthMm", 0.3f, 60.0f, "Length", "mm", &FBBeardParams::lengthMm},
        {"sideLength", 0.1f, 2.0f, "Side length", "", &FBBeardParams::sideLength},
        {"chinLength", 0.3f, 3.0f, "Chin length", "", &FBBeardParams::chinLength},
        {"moustacheLength", 0.3f, 3.0f, "Moustache length", "", &FBBeardParams::moustacheLength},
        {"density", 0.2f, 2.0f, "Density", "", &FBBeardParams::density},
        {"widthScale", 0.5f, 2.0f, "Hair thickness", "", &FBBeardParams::widthScale},
        {"clump", 0.0f, 1.0f, "Clumping", "", &FBBeardParams::clump},
        {"curl", 0.0f, 1.0f, "Curl", "", &FBBeardParams::curl},
        {"messiness", 0.0f, 1.0f, "Messiness", "", &FBBeardParams::messiness},
        {"moustache", 0.0f, 1.0f, "Moustache area", "", &FBBeardParams::moustache},
        {"chin", 0.0f, 1.0f, "Chin area", "", &FBBeardParams::chin},
        {"cheeks", 0.0f, 1.0f, "Cheek area", "", &FBBeardParams::cheeks},
        {"sideburns", 0.0f, 1.0f, "Sideburn area", "", &FBBeardParams::sideburns},
        {"neck", 0.0f, 1.0f, "Neck area", "", &FBBeardParams::neck},
        {"cheekLineMm", -15.0f, 15.0f, "Cheek line", "mm", &FBBeardParams::cheekLineMm},
        {"neckLineMm", -20.0f, 20.0f, "Neck line", "mm", &FBBeardParams::neckLineMm},
        {"jawBandMm", 0.0f, 40.0f, "Jaw band", "mm", &FBBeardParams::jawBandMm},
        {"edgeSoftness", 0.0f, 1.0f, "Edge softness", "", &FBBeardParams::edgeSoftness},
        {"eumelanin", 0.5f, 12.0f, "Darkness (eumelanin)", "", &FBBeardParams::eumelanin},
        {"pheomelanin", 0.0f, 6.0f, "Warmth (pheomelanin)", "", &FBBeardParams::pheomelanin},
        {"gray", 0.0f, 1.0f, "Grey", "", &FBBeardParams::gray},
        {"shadow", 0.0f, 1.0f, "Skin shadow", "", &FBBeardParams::shadow},
        {"photoCoverage", 0.0f, 1.0f, "Photo coverage", "", &FBBeardParams::photoCoverage},
        {"photoSkin", 0.0f, 1.0f, "Photographed skin", "", &FBBeardParams::photoSkin}};
    return f;
}

// first skin hit of a ray on the current (posed) mesh; rest = the same point on the neutral head, where the beard is painted
bool beardSurfaceHit(const FaceMeshData& m, const glm::vec3& ro, const glm::vec3& rd, glm::vec3& p, glm::vec3& n, glm::vec3& rest);

class FBBeardRenderer {
public:
    FBBeardRenderer() = default;
    ~FBBeardRenderer() { destroy(); }
    FBBeardRenderer(const FBBeardRenderer&) = delete;
    FBBeardRenderer& operator=(const FBBeardRenderer&) = delete;

    static int presetCount();
    static const char* presetName(int i);      // "Clean shaven", "Light stubble", ...
    static const char* presetDesc(int i);
    static void applyPreset(int i, FBBeardParams& p);   // keeps the colour
    static int presetIndex(const std::string& nameOrId); // -1 if unknown
    static const char* presetId(int i);        // "full_beard": icon and file name

    bool init(const std::string& shaderDir, std::string& err);
    void destroy();

    // Cheap when nothing changed. Rebuilds when the head or the beard settings changed; re-poses the hairs on the
    // current (deformed) mesh after a rebuild or when deformed = true.
    void sync(const FaceMeshData& m, const glm::vec3& eyeL, const glm::vec3& eyeR, const FBBeardParams& p, bool deformed);

    void draw(const glm::mat4& model, const glm::mat4& view, const glm::mat4& proj, const glm::vec3& camPos,
              const glm::vec2& viewport, const FBBrowLights& lights, const FBBeardParams& p, bool fastLod = false);

    // Signed distance (m) to the auricle at a head-space point, < 0 on the ear: no follicle grows there. Set before sync.
    void setEarDistance(std::function<float(const glm::vec3&)> f, uint64_t version) {
        if (version != earVersion_) { earDist_ = std::move(f); earVersion_ = version; ++covVersion_; }
    }

    bool loaded() const { return loaded_; }
    int hairCount() const { return int(hairs_.size()); }

    // Facial-hair coverage measured on the subject's photo, in the head's UV space (8-bit, row 0 = v 1, as the
    // photo pipeline writes beard_coverage.png). Apparent coverage c becomes follicle density through Beer-Lambert
    // (n ~ -ln(1 - c)). Empty pixels clear the map. Takes effect at the next sync (the map is part of the signature).
    void setCoverageMap(std::vector<uint8_t> px, int w, int h);
    bool cleanSkin = false;   // the skin under the beard has no beard painted in: the undercoat draws more of the shade
    bool hasCoverageMap() const { return covW_ > 0; }
    float coverageMean() const { return covMean_; }

    // measured beard landmarks (head space, metres) of the last build, for diagnostics
    struct Landmarks {
        bool measured = false;
        float yNoseTip = 0, ySubnasale = 0, yMouth = 0, yPogonion = 0, yMenton = 0;
    };
    const Landmarks& landmarks() const { return lm_; }

private:
    struct Tri { uint32_t v0, v1, v2; };
    struct Hair {
        uint32_t tri;
        glm::vec3 bary;
        float seed;
        float layer;   // 0 next to the skin .. 1 outermost
        bool grey;
    };
    struct Vertex {
        glm::vec3 pos;
        glm::vec3 tan;
        glm::vec4 data;   // x: side (-1/+1, doubled for grey hairs), y: u (0..1), z: layer (integer part, 0..15) + seed, w: width (m)
        glm::vec3 nrm;    // skin normal at the root: shades the beard as a volume
    };
    static constexpr int kUnderDiv = 7, kUnderVerts = (kUnderDiv + 1) * (kUnderDiv + 2) / 2;
    struct Under { Tri v; glm::vec3 bary; float cover, len; };   // undercoat vertex

    void rebuild(const FaceMeshData& m, const glm::vec3& eyeL, const glm::vec3& eyeR, const FBBeardParams& p);
    void repose(const FaceMeshData& m);

    std::vector<Tri> tris_;
    std::vector<Hair> hairs_;
    std::vector<glm::vec3> local_;   // hairs_.size() * pts_: strand points in the root triangle's rest frame
    std::vector<float> width_;       // per point root..tip width (m), same layout as local_
    int pts_ = 4;
    int sideCount_[3] = {0, 0, 0};   // hairs on the -x side, in the middle, on the +x side (stored in this order)
    std::vector<Under> undercoat_;
    size_t topoHairs_ = 0, topoUnder_ = 0;
    int topoPts_ = 0;
    std::function<float(const glm::vec3&)> earDist_;
    float windSign_ = 1.0f;          // +1 when the mesh winding gives outward face normals
    Landmarks lm_;

    std::vector<Vertex> cpuVerts_;
    Shader sh_;
    GLuint vao_ = 0, vbo_ = 0, ebo_ = 0;
    GLsizei indexCount_ = 0;
    bool loaded_ = false;
    uint64_t builtSig_ = 0;
    std::vector<uint8_t> cov_;
    int covW_ = 0, covH_ = 0;
    uint64_t covVersion_ = 0;
    uint64_t earVersion_ = 0;
    float covMean_ = 0.0f;
    float sampleCoverage(const glm::vec2& uv) const;
    bool wasEnabled_ = false;
};

}  // namespace fb
