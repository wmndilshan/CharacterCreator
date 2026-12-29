#pragma once
// FaceBuilder Carbon2 — Unified Zero-Discard Multi-Fiber Sheaf Strand Renderer (OpenGL 3.3 Core).
//
// Synthesizes the strongest innovations of Carbon + Opus Next8:
// - Zero-discard Multi-Fiber Sheaf shading across BOTH compact 1-vertex-per-point GL_LINES (portrait q0, 35-43 FPS)
//   AND camera-facing GL_TRIANGLE_STRIP + GL_PRIMITIVE_RESTART ribbons (automatic close-ups <42 cm + Full Hero q2)
// - Closed-loop 120-frame p99 adaptive index-budget controller (budgetMin=121k) guaranteeing >=30 FPS 1%-low
// - Exact-sized EBO streaming (eliminates 12-36 MB per-resort i915 GTT BO churn) + cached uniform locations
// - 2-texel-per-guide-node RGBA32F TBO skinning + 56^3 RGBA8 Head+Neck SDF + 5-capsule body clamp
// - Outward-offset 32^3 LightVol lookup + 7-bit 3D lock/weave micro-AO + 1-bit blunt-cut flag

#include "Shader.hpp"
#include "fbhair/Groom.hpp"

#include <GL/glew.h>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <array>
#include <chrono>
#include <deque>
#include <memory>
#include <string>
#include <vector>

namespace fb {

struct FBHairLights {
    glm::vec3 keyDir, keyColor, fillDir, fillColor, rimDir, rimColor;
    float ambient = 0.3f;
};

struct FBHairDrawStats {
    bool hairVolume = false;
    bool hairCards = false;
    bool hairLocks = false;
    bool hairLockCore = false;   // P9 X71: opaque interior core pass drawn
    bool hairShells = false;     // P10 X80: section shells drawn
    bool earClamp = false;       // P9 X72: ear-local collision volume bound
    double cpuSortMs = 0.0;
    double volumeMs = 0.0;
    uint32_t drawnStrands = 0;
    uint32_t drawnVertices = 0;
    bool sortReused = false;
};

class FBHairRenderer {
public:
    double lastUploadCpuMs = 0.0;   // CPU part of upload() before the first GL call
    // P11 X97: GPU/CPU clamp parity. requestLineCapture() makes the next line-path draw also run every groom point
    // through the line shader with transform feedback; lineCapture() returns the clip positions (index = groom point)
    // and the view-projection they were produced with. Empty if the draw did not take the line path.
    void requestLineCapture() { tfRequest_ = true; tfClip_.clear(); }
    const std::vector<glm::vec4>& lineCapture() const { return tfClip_; }
    const glm::mat4& lineCaptureVP() const { return tfVP_; }
    const std::vector<int>& shellGuides() const { return shellGuide_; }
    const std::vector<float>& shellGParams() const { return shellGParam_; }
    bool init(const std::string& shaderDir, std::string& err);
    // prepare() is the GL-free CPU part (worker thread); upload() consumes it (or builds it when absent)
    static std::shared_ptr<struct HairUploadPrep> prepare(const fbh::Groom& g, float lodPointFraction);
    void upload(const fbh::Groom& g, std::shared_ptr<struct HairUploadPrep> prep = nullptr);
    bool lastPrepOffThread = false;
    double uploadStageMs[3] = {0, 0, 0};   // Phase 19 profile: main VBOs, lock ribbons, section shells
    void uploadHeadSDF(const fbh::HeadModel& head);
    void setBody(const std::vector<fbh::Capsule>& body);   // shoulders and torso in head space, as they are posed now
    // the spine at the base of the neck (head space, w = 1 while the hair lies on the real posed body) and its direction
    void setSpine(const glm::vec4& top, const glm::vec3& up) { spineTop_ = top; spineUp_ = up; }
    void updateGuides(const std::vector<glm::vec3>& pos, const std::vector<glm::quat>& frames, const std::vector<glm::vec4>& contact);
    void updateLightVolume(const std::vector<glm::vec3>& guidePos, const glm::vec3& keyDir, const glm::vec3& rimDir);
    void computeLightVolume(const std::vector<glm::vec3>& guidePos, const glm::vec3& keyDir, const glm::vec3& rimDir);
    void uploadLightVolume();
    // P10 X86: depth-only prepass of the scalp base's fully opaque interior, drawn before the head so the head's
    // fragments under the hair base fail early-Z (output unchanged: the scalp base covers them completely)
    void drawScalpDepthPrepass(const glm::mat4& view, const glm::mat4& proj, const glm::mat4& headModel);
    bool scalpDepthPrepass = true;
    void draw(const glm::mat4& view, const glm::mat4& proj, const glm::vec3& camPos, const glm::vec2& viewport,
              const glm::mat4& headModel, const FBHairLights& lights);
    void bindLightVolume(GLuint unit) const;
    glm::vec3 volumeMin() const { return volMin_; }
    glm::vec3 volumeMax() const { return volMax_; }
    bool loaded() const { return loaded_; }
    void invalidateSortCache() { sortCacheValid_ = false; }
    void destroy();

    // quality & adaptive budget control
    float lodFraction = 1.0f;
    uint32_t indexBudget = 0;
    bool autoBudget = false;
    float resortCos_ = std::getenv("FBH_SORT_DEG") ? std::cos(glm::radians(float(std::atof(std::getenv("FBH_SORT_DEG"))))) : 0.9990f;
    bool wispLines = true;
    bool wispActive_ = true;
    float coverageExp_ = 0.5f;
    float wispWidthM = 0.0018f;
    void resetBudgetControl() { frameHistory_.clear(); framePeriods_.clear(); pendingBudget_ = 0; framesSinceBudgetApply_ = 0; lineShareApplied_ = 0; }
    // the level of detail as one value: a single frame can be drawn at full quality and the live tier (its budget control
    // included) put back exactly as it was
    struct Detail { float lodFraction; uint32_t indexBudget, pendingBudget, lineShare; bool autoBudget, useLines; int pointStride; };
    Detail detail() const { return {lodFraction, indexBudget, pendingBudget_, lineShareApplied_, autoBudget, useLines, pointStride}; }
    void setDetail(const Detail& d) {
        lodFraction = d.lodFraction; indexBudget = d.indexBudget; pendingBudget_ = d.pendingBudget; lineShareApplied_ = d.lineShare;
        autoBudget = d.autoBudget; useLines = d.useLines; pointStride = d.pointStride;
        lastDraw_ = {};   // the time of a full-quality frame is no sample for the live budget
    }
    static Detail fullDetail() { return {1.0f, 0u, 0u, 0u, false, false, 1}; }
    uint64_t contentSerial() const { return contentSerial_; }   // grows when the drawn hair moves, is replaced or is relit
    uint32_t pendingBudget_ = 0;
    int framesSinceBudgetApply_ = 0;
    float tailTargetMs = 28.2f;
    float targetFrameMs = 27.2f;
    // budgetMax was 165k (calibrated on an Intel HD 2000, where it is ~18 ms of hair): on a faster GPU it capped the
    // interactive tier at ~2k of 60k curly strands while the frame had 4x headroom. The ceiling now covers a full
    // groom and the p99 tail controller alone decides how far the budget grows.
    uint32_t budgetMin = 121500u, budgetMax = 12000000u;
    float effectiveLodFraction(bool activeUseLines) const;
    static uint32_t strandsDrawn(int gi, uint32_t count, float f);

    int pointStride = 1;          // 2 = curvature-adaptive DP reduced-vertex LOD, 1 = full curve
    float lodPointFraction = 0.52f;
    bool useLines = false;        // true in q0/q1 at portrait distance; auto-upgrades to GL_TRIANGLE_STRIP in close-ups (<42 cm)!
    float widthScale = 1.0f;
    float minPixelWidth = 0.82f;
    float specularScale = 1.0f;
    float shadowStrength = 1.0f;
    float specCoherence = 0.6f;     // P7: highlight tangent -> lock tangent blend (0 = per-strand, P6)
    float specCoherenceSleek = 0.75f;
    float envSpecular = 0.44f;      // warm melanin-tinted sky sheen without greying sleek dark crowns
    float lockCoreDepthPush = 0.003f; // P9 X71: depth-only lock core pass (m behind the surface; 0 = off, P8); 6 mm let under-sections through
    float lockCoreWidth = 0.3f;     // 0.7 / 0.45 showed the decimated ribbon chords as faceted lobe edges at 1536 px
    float lineSpecScaleSleek = 0.36f; // sleek styles (curlPattern < volMinCurl)
    float lineSpecScale = 0.36f;     // specular multiplier for the GL_LINES (q0) path (anti silver-wire)
    bool drawScalpBase = true;
    float scalpSheenWeight = 0.0f;     // P11 X104 (not adopted): base sky sheen relative to the strands' (0.45 softened the braid wires
                                       // but greyed sleek black crowns in camera-lit views); FBH_SCALP_SHEEN_W to experiment
    // P7 per-fragment hairline on the scalp base
    float hairlineInnerM = 0.016f;     // full coverage this far inside the hairline (X50: 8 mm read as a hard edge)
    float hairlineOuterM = -0.002f;    // last strokes this far outside
    glm::vec3 partLine{0.0f, 0.0f, 0.0f};   // parting on the scalp base: x, head centre z, 1 = shown (0 = none); head space, m
    float combGloss = 1.0f;           // extra shine of dark hair combed to a tie (Groomer::combGloss), on top of the sliders
    float hairlineJitterM = 0.002f;    // hairline irregularity amplitude
    float scalpColFreq = 4800.0f;      // stroke columns per metre across the flow (~0.21 mm)
    float scalpSegFreq = 60.0f;        // stroke segments per metre along the flow (~17 mm)
    float scalpStriate = 0.25f;        // fibre striation contrast inside the hairline
    // Phase 3 hair-mass volume (ray-marched simulated density under the strands)
    bool drawHairVolume = true;
    bool manualHairVolume = false;     // the hair-mass volume on manual (guide) grooms: off by default, their density
                                       // comes from the strands, the scalp layer and the baked self-shadow
    bool hairVolumeLinesOnly = false;  // false: also under hero/close-up ribbons
    float volDensityScale = 220.0f;    // optical depth per metre at normalised density 1
    float volDensityLo = 0.10f;
    float volLockFreq = 900.0f;        // lock breakup ~7 mm period
    float volOpacityMax = 0.92f;
    float volMinCurl = 2.3f;
    bool allTied = false;                // no loose hair: the volume's ~1 cm cells stood off the slicked head and the tail as a grey fringe
    // Phase 6 guide-driven hair cards (styles below volMinCurl, i.e. where the density volume is not used)
    bool drawCards = true;
    float cardOpacity = 0.85f;
    float cardFibreFreq = 9.0f;
    float cardSpecK = 0.03f;           // card specular gain (strand-matched; 0.18 read as a grey sheet)        // fibre streak cycles across one card
    int cardNeighbours = 0;            // neighbours per guide for styles without a measured entry (see buildCards)
    float cardRootMaxM = 0.015f;       // neighbour guides: roots within 15 mm
    float cardCurveMaxM = 0.022f;      // ... and rest curves never more than 22 mm apart           // P5: wavy_shoulder (2.4) qualifies; straight/tied styles do not
    int volResDivisor = 8;             // ray-march at 1/8 x 1/8 resolution, bilinear composite (P3: 1/4 and 1/8 visually identical, 1/8 ~1 ms cheaper)
    // P7 lock ribbons: a random subset of the real strands drawn as wide camera-facing fibre-striated ribbons under
    // the 1-px line strands, so locks/ringlets read as dense hair rather than single wires
    bool drawShells = true;            // P10 X80 section shells (braid bundles, bun sections)
    float shellStriation = 0.40f;      // fibre striation contrast on the shells
    float shellSheen = 0.40f;          // sky sheen weight on the shells (fibres: 0.8 woven)
    float shellSpec = 0.70f;           // key/rim highlight scale on the shells
    bool drawLocks = true;
    uint32_t lockVertexBudget = 6000;  // ribbon vertices per frame spent on locks (2 per kept point; 16k looked the same)
    uint32_t lockLineIdxShare = 0;     // P8: 0 - locks are additive; the q0 line floor (121.5k) is a density gate (P7 X54 broke it)
    uint32_t lockVertexBudgetCurl = 6000, lockLineIdxShareCurl = 0;  // volume (curl) styles
    float lockWidthScale = 36.0f;      // ribbon width = strand width x this (~2.4 mm, finer wisps)
    float lockOpacity = 0.66f;
    float sleekLockFadeM = 0.010f;     // P10 X93: tied styles: locks fade in above this guide clearance (0 = off)
    float lockFibreK = 13.0f;          // finer fibre cycles across a lock ribbon
    bool sortClumps = true;
    FBHairDrawStats lastStats;

    float cuticleTiltDeg = 3.0f;
    float roughness = 0.37f;

    bool manualGroomLoaded() const { return manualGroom_; }
    float effectiveLod() const { return lodCached_; }   // fraction of each guide's strands drawn last frame
private:
    bool manualGroom_ = false;
    struct StrandUniformLocs {
        GLint uView = -1, uProj = -1, uVP = -1, uCamPos = -1, uViewport = -1, uFocalY = -1;
        GLint uKeyDir = -1, uKeyColor = -1, uFillDir = -1, uFillColor = -1, uRimDir = -1, uRimColor = -1;
        GLint uAmbient = -1, uVolMin = -1, uVolMax = -1, uVolInvSpan = -1, uShadowStrength = -1, uSpecScale = -1;
        GLint uTilt = -1, uRough = -1, uHiSigma = -1, uTipLighten = -1, uLightVol = -1;
        GLint uHeadModel = -1, uHeadInvModel = -1, uHeadQ = -1, uHeadUnionMin = -1, uHeadUnionMax = -1, uHeadUnionInvExt = -1;
        GLint uHeadCtrW = -1, uVolOutward = -1, uVolScale = -1, uVolOff = -1, uSdfSpan = -1, uSdfBias = -1;
        GLint uSpineTop = -1, uSpineUp = -1, uBodyTopY = -1, uBodyCapCount = -1, uClampCounts = -1, uBodyCapA = -1, uBodyCapB = -1;
        GLint uWidthScale = -1, uRawWidthScale = -1, uMinPx = -1, uGuides = -1, uHeadSdfVol = -1;
        GLint uDebugMode = -1, uLines = -1, uLineWidthPx = -1, uSpecCoh = -1, uEnvSpec = -1;
        GLint uEarVol = -1, uEarMin = -1, uEarMax = -1, uEarInvExt = -1, uEarN = -1, uEarInvN = -1, uEarOn = -1, uHeadCx = -1, uSkyH = -1;
        GLint uFibreK = -1, uLockAlpha = -1;
    } sLoc_, sLineLoc_, sLineTfLoc_, sLockLoc_, sShellLoc_;

    struct ScalpUniformLocs {
        GLint uView = -1, uProj = -1, uVP = -1, uModel = -1, uCamPos = -1;
        GLint uKeyDir = -1, uKeyColor = -1, uFillDir = -1, uFillColor = -1, uRimDir = -1, uRimColor = -1;
        GLint uAmbient = -1, uVolMin = -1, uVolMax = -1, uShadowStrength = -1, uSpecScale = -1;
        GLint uTilt = -1, uRough = -1, uSigma = -1, uLightVol = -1;
        GLint uPart = -1, uHlInner = -1, uHlOuter = -1, uHlJitter = -1, uColFreq = -1, uSegFreq = -1, uStriate = -1;
        GLint uDepthOnly = -1;
    } scLoc_;

    void cacheUniformLocations();
    void buildCards(const fbh::Groom& g);

    bool loaded_ = false;
    std::unique_ptr<Shader> strandSh_, strandLineSh_, strandLineTfSh_, lockSh_, scalpSh_, volSh_, shellSh_;
    GLuint cubeVao_ = 0, cubeVbo_ = 0, cubeEbo_ = 0;
    std::unique_ptr<Shader> volCompSh_;
    std::unique_ptr<Shader> cardSh_;
    GLuint cardVao_ = 0, cardVbo_ = 0, cardEbo_ = 0;
    GLsizei cardIndexCount_ = 0;
    size_t cardPairs_ = 0;
    GLuint volFbo_ = 0, volColTex_ = 0, emptyVao_ = 0;
    GLuint volDepthTex_ = 0;   // window depth of the first dense sample (composite is depth-tested vs body)
    int volFboW_ = 0, volFboH_ = 0;
    float styleCurl_ = 1.0f;
    bool styleTied_ = false;           // P10 X93: style gathers hair into ties (sleek scalp route)
    bool styleWoven_ = false;          // P9 X77: style has a bun or braid tie (the interior core is drawn only for these)
    struct VolLocs { GLint uVP = -1, uCamPos = -1, uVolMin = -1, uVolMax = -1, uLightVol = -1, uHeadSdfVol = -1,
                     uHeadInvModel = -1, uHeadUnionMin = -1, uHeadUnionMax = -1, uVolScale = -1, uVolOff = -1,
                     uSdfSpan = -1, uSdfBias = -1, uKeyColor = -1, uFillColor = -1, uAmbient = -1, uSigma = -1,
                     uDensityScale = -1, uDensityLo = -1, uLockFreq = -1, uOpacityMax = -1; } volLoc_;
    GLuint vao_ = 0, vbo_ = 0, ebo_ = 0;               // 2-vertex GL_TRIANGLE_STRIP ribbon stream (Close-up & Hero)
    GLuint lineVao_ = 0, lineVbo_ = 0, lineEbo_ = 0;
    GLuint lineVao2_ = 0, lineVbo2_ = 0, lineEbo2_[2] = {0, 0};   // X109/P13: ping-pong EBO avoids Mesa upload stalls
    int lineEbo2Ping_ = 0;
    bool tfRequest_ = false; GLuint tfBuf_ = 0; uint32_t lineVertCount_ = 0;
    std::vector<glm::vec4> tfClip_; glm::mat4 tfVP_{1.0f};   // 1-vertex Multi-Fiber Sheaf GL_LINES stream (Portrait q0/q1)
    GLuint scalpVao_ = 0, scalpVbo_ = 0, scalpEbo_ = 0;
    GLuint scalpPreVao_ = 0, scalpPreEbo_ = 0;   // X86 prepass triangles (opaque interior)
    uint32_t scalpPreIndexCount_ = 0;
    GLuint lockVao_ = 0, lockEbo_ = 0;
    GLuint shellVao_ = 0, shellVbo_ = 0, shellEbo_ = 0;
    uint32_t shellIndexCount_ = 0, shellVerts_ = 0;
    uint32_t lockIndexCount_ = 0, lockStrands_ = 0;
    uint32_t lineShareApplied_ = 0;
    uint32_t lockShareStyle_ = 0;   // line-index budget currently handed to the lock ribbons
    GLuint guideTbo_ = 0, guideTex_ = 0;
    GLuint volTex_[2] = {0, 0};
    int volPing_ = 0;
    GLuint headSdfTex_ = 0;
    GLuint earSdfTex_ = 0;            // P9 X72: ear-local exact SDF (both ears stacked in z)
    glm::vec3 earMin_[2]{}, earMax_[2]{}, earInvExt_[2]{}, earN_{1.0f}, earInvN_{1.0f};
    float earOn_ = 0.0f, headCx_ = 0.0f;
    glm::vec3 headUnionMin_{-0.3f}, headUnionMax_{0.3f}, headUnionInvExt_{1.6666667f};
    std::array<glm::vec4, 5> bodyCapA_{}, bodyCapB_{};
    float bodyTopY_ = -0.05f, restBodyTopY_ = -0.05f;
    int bodyCapCount_ = 0;
    glm::vec4 spineTop_{0.0f};
    glm::vec3 spineUp_{0.0f, 1.0f, 0.0f};
    int M_ = 24;
    int nGuides_ = 0;
    uint32_t scalpIndexCount_ = 0;
    bool scalpPrepassDone_ = false;   // this frame's scalp interior depth is already in the buffer (X86)
    std::vector<uint32_t> strandIdxStart_, strandIdxStart2_;
    std::vector<uint32_t> lineIdxStart_, lineIdxStart2_;
    glm::vec3 volMinPending_{-0.2f}, volMaxPending_{0.2f};
    int volN_ = 0;
    int volAllocN_[2] = {0, 0};
    std::vector<uint32_t> guideStrandBegin_;
    std::vector<uint32_t> guideMidPoint_;
    std::vector<float> guideWeight_;
    std::vector<int> shellGuide_;
    std::vector<float> shellGParam_;
    std::vector<glm::vec3> curGuidePos_;
    std::vector<glm::vec3> serialGuidePos_;   // guide positions at the last contentSerial_ step
    uint64_t contentSerial_ = 0, serialVolHash_ = 0;
    std::vector<float> tboStage_;
    std::vector<uint32_t> cpuRibbonIdx_, cpuLineIdx_, cpuLineIdx2_, sortedIdx_;
    std::vector<int> order_;
    std::vector<float> depth_;
    glm::vec3 volMin_{-0.2f}, volMax_{0.2f};
    std::vector<float> density_, blurTmpA_, blurTmpB_, wide_;
    std::vector<unsigned char> volBytes_;
    glm::vec3 baseSigma_{8.0f};
    glm::vec3 hiSigma_{2.0f};
    float tipLighten_ = 0.0f;
    float meanStrandWidthM_ = 1.5e-4f;

    bool sortCacheValid_ = false;
    glm::ivec4 lodCacheKey_{-1};
    std::chrono::high_resolution_clock::time_point lastDraw_{};
    std::vector<float> framePeriods_;
    std::deque<float> frameHistory_;
    float lodCached_ = 1.0f;
    glm::vec3 cachedLocalViewDir_{0.0f, 0.0f, 1.0f};
    float cachedLodFraction_ = -1.0f;
    int cachedPointStride_ = -1;
    bool cachedUseLines_ = false;
    bool cachedSortClumps_ = true;
    uint32_t cachedDrawnStrands_ = 0;
    uint32_t cachedDrawnIdx_ = 0;
};

} // namespace fb
