#pragma once
#include <functional>
// full-body character. Authentic SMPL neutral body (ZD-ECN workspace export) posed by LBS plus either the SMPL pose
// blendshapes or the production ZD-ECN correction network, displayed after one Loop subdivision level and shaded by
// body_skin.frag (spectral chromophore albedo, pre-integrated SSS, rest-space micro-relief, body hair, apparel).
// The FLAME head of the face pipeline is carried by SMPL joint 15; its neck is skinned with weights transferred from SMPL and its
// open boundary is welded onto the posed (subdivided) SMPL surface, while the SMPL head and upper neck are hidden.
//
// Frames: SMPL model space is Y up, +Z anterior, metres (as the FLAME head). World = SMPL space - headAlign, so that at rest the
// FLAME head sits at its own native coordinates and every existing face camera preset keeps working.
#include <GL/glew.h>
#include <glm/glm.hpp>

#include <array>
#include <memory>
#include <map>
#include <string>
#include <vector>

#include "FabricLook.hpp"
#include "HandFoot.hpp"
#include "BodyMotion.hpp"
#include "GltfExporter.hpp"
#include "body/smpl_body.hpp"
#include "BodyProportions.hpp"
#include "body/subdivision.hpp"

namespace clo3d {
class GarmentSimulation;
class DeformableBodyCollider;
}  // namespace clo3d

namespace fb {

class FaceMeshData;
class Timeline;
class Shader;
class WearablesEngine;

// Semantic measurements of the shaped rest (T-pose) body, used as slider targets.
enum BodyMeasure : int {
    kMeasHeight = 0,    // cm, crown to sole
    kMeasWeight,        // kg, mesh volume x 985 kg/m^3
    kMeasShoulder,      // cm, biacromial (shoulder joint distance)
    kMeasChest,         // cm, girth at the nipple line
    kMeasWaist,         // cm, natural waist girth
    kMeasHips,          // cm, girth at the buttocks
    kMeasArm,           // cm, shoulder joint -> wrist joint
    kMeasLeg,           // cm, hip joint -> ankle joint
    kMeasCount
};
const char* bodyMeasureName(int m);

// Phase 20 HD-style regional body morphs: soft masks from the SMPL skinning weights (with front / back / lateral gates),
// displacement in mm along the rest-shape normals, applied before skinning (they pose, save and undo with the shape).
constexpr int kRegionMorphs = 11;
struct RegionMorphDef { const char* id; const char* label; float lo, hi; };
const std::array<RegionMorphDef, kRegionMorphs>& regionMorphDefs();

struct BodyShapeParams {
    float betas[10] = {0};
    float regionMm[kRegionMorphs] = {0};   // Phase 20
    float proportion[kProportions] = {0};  // bone lengths and soft tissue, in standard deviations
    std::array<float, kMeasCount> target{};   // slider targets (filled from the measured body on reset)
    std::array<bool, kMeasCount> lock{};       // measurement participates in the solve
};

struct BodyLook {
    // uSkinCtrlA..D (see body_skin.frag)
    int tonePreset = 0;            // index into zdskin::skinTonePresets
    float melanin = 0.0f, hemoglobin = 0.0f, suntan = 0.04f, syncToFace = 1.0f;
    float photoDetail = 0.85f;      // high-pass photo skin from the head atlas neck, tiled on the body
    float microRelief = 0.78f, stretchWrinkle = 0.6f, roughness = 0.98f, oiliness = 0.16f;
    float freckles = 0.15f, mottling = 0.50f, moles = 0.35f, veins = 0.42f;
    float striae = 0.0f, muscleDef = 0.55f, sss = 1.0f, euPheo = 0.0f;
    // body hair
    float hairDensity = 0.35f, armHair = 0.6f, legHair = 0.7f, chestHair = 0.15f, backHair = 0.05f;
    float vellusSheen = 0.48f, hairMelanin = 0.55f, hairCoarse = 0.3f;
    // apparel: 0 activewear, 1 swimwear, 2 bare (pure skin under 3D clothes), 3 shorts/trunks only
    int apparel = 2;
    glm::vec3 apparelColor{0.10f, 0.12f, 0.16f};
    float exposure = 1.0f;
};

// garment exported from CLO3D Atelier (app/tools/garment_library_export.cpp): pattern-built, sewn and XPBD-fitted on the
// same SMPL neutral body, then bound to the body surface (6 triangle anchors per vertex) so it follows shape, pose and motion.
// This is surface binding of a fitted garment, not live cloth simulation.
struct BodyGarment {
    std::string name;
    bool visible = false;
    glm::vec3 color{0.5f};          // sRGB (fabric preset default, user editable)
    glm::vec3 presetColor{0.5f};
    float roughness = 0.85f, sheen = 0.35f, weaveStrength = 0.0f, weaveScaleMm = 1.0f;
    int weave = 0;
    int layer = 1;                  // 0 underwear, 1 bottoms, 2 tops / dresses (outer layers float over inner ones)
    std::vector<glm::vec2> uv;      // pattern-space metres
    std::vector<uint32_t> idx;
    static constexpr int kAnchors = 6;
    std::vector<std::array<int, kAnchors>> anchorTri;
    std::vector<std::array<glm::vec3, kAnchors>> anchorLocal;
    std::vector<std::array<float, kAnchors>> anchorW;
    std::vector<glm::vec3> pos, nrm;
    std::vector<glm::vec3> fitPos;                       // positions before the neck clearance (what the fit / simulation gave)
    std::vector<std::array<uint32_t, 4>> neckNear;       // garment vertex + its 3 nearest head-neck vertices (weld slots)
    uint64_t neckNearKey = 0;
    bool uploaded = false;                               // since the last refreshNeckClearance()
    // Phase 15 dynamics (PBD secondary motion over the binding): target = bound pose, sim = simulated particles
    std::vector<glm::vec3> target, simPos, simPrev, bodyN;
    std::vector<float> bodyD, freedom, coverD;   // coverD: outer-layer limit plane (tuck), +inf where uncovered
    std::vector<float> pinWeight, bodyClearance, foldAO; // structural pin [0..1], skin clearance (m), fold concavity AO
    std::vector<uint8_t> userPinned;
    bool settled = false;            // exported after settling into the relaxed pose
    bool dynamic = true;             // real-time XPBD cloth simulation (every outer/mid garment; tight briefs stay bound)
    struct ClothEdge { uint32_t a = 0, b = 0; float restLen = 0.0f; float compliance = 1e-4f; };
    struct ClothBend { uint32_t p1 = 0, p2 = 0, p3 = 0, p4 = 0; float restAngle = 0.0f; float restDist = 0.0f; float compliance = 50.0f; };
    struct ClothTether { uint32_t v = 0, anchor = 0; float maxLen = 0.0f; };
    struct ClothSeam { uint32_t a = 0, b = 0; float restLen = 0.0f; };
    std::vector<ClothEdge> clothEdges;
    std::vector<ClothBend> clothBends;
    std::vector<ClothTether> clothTethers;
    std::vector<ClothSeam> clothSeams;
    std::vector<glm::vec3> calmRefPos;
    glm::vec3 prevPinCenter{0.0f};
    bool hasPrevPinCenter = false;
    // cloth in motion: where the body carried each vertex at the last tick, its smoothed speed (m per tick), and how far the
    // simulated cloth may stray from there (metres; skirts are free)
    std::vector<glm::vec3> carryPos, carryVel;
    std::vector<float> reach;
    std::vector<std::array<uint32_t, 2>> seamWeld;   // boundary vertices drawn as one point, so a seam never shows a slit
    std::vector<float> vertArea;     // cached tributary area (m^2) per vertex for fast XPBD
    std::vector<std::array<uint32_t, 2>> edges;
    float density = 0.16f, stretchStiffness = 1500.0f, bendingStiffness = 4e-6f, friction = 0.30f;
    float foldShading = 0.55f;
    int clothPattern = 0;            // 0 solid, 1 stripes, 2 check, 3 heather
    glm::vec3 patternColor{0.92f, 0.92f, 0.94f};
    float patternScaleCm = 2.5f;
    float patternAngleDeg = 0.0f;
    bool simInit = false;
    bool procedural = false;         // generated in-app (accessory), not a CLO3D export
    std::string engineInstance;      // garment engine instance id ("" = legacy .fbgarm / accessory)
    std::string engineKind;
    size_t simVertexBegin = 0, simVertexEnd = 0; // range inside live clo3d::GarmentSimulation
    struct SareeShaderParams {
        bool enabled = false;
        int family = 0;
        glm::vec3 bodyColor{0.55f, 0.06f, 0.12f};
        glm::vec3 secondaryColor{0.85f, 0.45f, 0.10f};
        glm::vec3 borderColor{0.20f, 0.05f, 0.25f};
        glm::vec3 palluColor{0.45f, 0.05f, 0.10f};
        glm::vec3 zariColor{0.86f, 0.68f, 0.30f};
        glm::vec4 layout{5.0f, 0.95f, 4.1f, 0.0f};
        glm::vec4 widths{0.10f, 0.012f, 0.015f, 0.12f};
        glm::vec4 motif{0.045f, 0.12f, 0.8f, 1.0f};
        glm::vec4 options{0.0f, 2.0f, 1.0f, 1.0f};
    } saree;
    std::vector<int> panel;          // per vertex pattern panel (engine garments)
    std::vector<std::string> panelNames;
    std::vector<float> strain;       // per vertex fitted stretch (fit map)
    GLuint vboStrain = 0, vboClearance = 0;
    // Phase 20 upgrade: 3D colour-coded seams + clo3d GarmentDetails (topstitch, hardware, belt loops)
    struct SeamEdge { uint32_t a = 0, b = 0, seam = 0; };
    std::vector<SeamEdge> seamEdges;
    GLuint vaoSeam = 0, vboSeam = 0;
    bool seamDirty = true;
    std::vector<uint32_t> detailAnchorVert, detailIdx;
    std::vector<glm::vec3> detailAnchorOff, detailNrm, detailCol;
    GLuint vaoDet = 0, vboDetDyn = 0, vboDetCol = 0, iboDet = 0;
    bool detailDirty = true;
    std::vector<std::array<uint32_t, 2>> hemEdges;
    GLuint vaoHem = 0, vboHem = 0, iboHem = 0;
    std::string category = "clothing";
    GLuint vao = 0, vboDyn = 0, vboUv = 0, ibo = 0;
    // the triangles sorted by panel, for fabrics that differ from piece to piece (made when first needed)
    struct PanelRange { std::string name; uint32_t first = 0, count = 0; };
    std::vector<PanelRange> panelRanges;
    GLuint iboPanels = 0;
};

// head-attached accessory (FLAME-local geometry, drawn with the head transform)
struct HeadAccessory {
    std::string name;
    bool visible = false;
    glm::vec3 color{0.1f};
    glm::vec3 presetColor{0.1f};
    float roughness = 0.35f, metallic = 0.0f;
    void setMetal(bool on) { metallic = on ? 1.0f : 0.0f; roughness = on ? 0.12f : 0.24f; }   // metal, or a pearl / lacquered bead
    bool canBePearl() const { return name == "studs" || name == "earrings"; }
    std::vector<glm::vec3> p, n;
    std::vector<uint32_t> idx;
    GLuint vao = 0, vbo = 0, ibo = 0;
};

struct BodyLights {
    glm::vec3 keyDir{0, 0, 1}, keyColor{1}, fillDir{0, 0, 1}, fillColor{0}, rimDir{0, 0, -1}, rimColor{0};
    float ambient = 0.3f;
};

struct BodySolid;
class BodySystem {
public:
    BodySystem();
    ~BodySystem();
    BodySystem(const BodySystem&) = delete;
    BodySystem& operator=(const BodySystem&) = delete;

    // assetDir: dir with smpl/ + weights_sameframe_fp16.bin (+ cmu_walk_f32.bin). Needs a current GL context.
    bool init(const std::string& assetDir, const std::string& shaderDir, const std::string& cacheDir, std::string& err);
    bool ready() const { return ready_; }
    void destroy();

    // ---- state ----
    bool enabled = false;
    int deformMode = 2;            // 0 LBS, 1 LBS + SMPL pose blendshapes (reference), 2 LBS + ZD-ECN (production)
    bool subdivide = true;
    bool groundLock = true;
    bool showFloor = true;
    bool weldNeck = true;
    bool fastShading = true;       // BODY_FAST shader variant (interactive tier); stills use the full shader
    BodyShapeParams shape;
    BodyLook look;
    HandFootState limbs;           // finger and toe joints, hand and foot shape, nails
    std::map<std::string, FabricRegions> fabric;   // garment -> region -> what the user changed (FabricLook.hpp)
    BodyPoseEuler pose;            // user pose (degrees); additive layer over motion when layerPoseOnMotion
    MotionPlayer motion;
    MotionGraphPlayer motionGraph;
    bool useMotionGraph = false;
    bool layerPoseOnMotion = false;
    bool faceMotionCoupling = true;
    bool show3DSeams = false;
    bool showGarmentDetails = true;
    WearablesEngine& wearables();
    const WearablesEngine& wearables() const;
    const std::string& assetDir() const { return assetDir_; }
    bool reloadMotionGraphPreset(const std::string& presetName, std::string& err);
    void shapedRestVertices(std::vector<float>& out) const;
    int bakeMotionGraphToTimeline(Timeline& tl, double seconds = 4.0, int stepFrames = 2, int* outKeysWritten = nullptr);
    float headYawDeg = 0.0f, headPitchDeg = 0.0f, headRollDeg = 0.0f;   // HD face control routed onto neck/head joints
    bool interactiveShapeDrag = false;             // defer the AO bake while a shape slider is held

    // ---- shape ----
    void setBetas(const float* b10);
    // least-squares betas reproducing the locked targets; accurate = Gauss-Newton with the Jacobian re-linearised at every
    // step (~60 ms, presets and slider release), otherwise the beta = 0 Jacobian (interactive drag)
    void solveShapeFromTargets(bool accurate = false);
    void resetShapeTargetsToMeasured();
    void applyBodyPreset(int idx);              // see bodyPresetNames()
    static const std::vector<std::string>& bodyPresetNames();
    const std::array<float, kMeasCount>& measured() const { return measured_; }
    void markShapeDirty() { shapeDirty_ = true; }

    // ---- frame ----
    // Advances the motion and re-poses when anything changed. Returns true when the posed body (and head transform) changed.
    bool update(double dt);
    void markPoseDirty() { poseDirty_ = true; }
    glm::mat4 headWorld() const { return headWorld_; }   // FLAME local -> world (identity at rest)
    void torsoSurface(std::vector<glm::vec3>& skin, std::vector<glm::vec3>& cloth) const;   // points on the posed trunk (no arms, no head) and on the clothes, world space
    glm::mat4 torsoWorld() const { return torsoWorld_; } // the upper chest, rest world -> world: what long hair lies on
    glm::vec3 headAlign() const { return headAlign_; }
    float floorY() const { return floorY_; }
    bool shod() const;               // shoes hide the toes and hold them flat
    glm::vec3 jointWorld(int j) const;
    glm::mat3 jointWorldRot(int j) const { return posed_.G[j]; }   // world rotation of joint j (transform gizmos)
    glm::vec3 bodyCenterWorld() const;
    float bodyHeightM() const { return measured_[kMeasHeight] * 0.01f; }

    // ---- head/neck weld (operates on FaceMeshData::currentPositions in FLAME-local space) ----
    // captureNeckBase: call right after AnatomyController::evaluate (stores the un-welded neck and rebuilds attachments if needed).
    void captureNeckBase(const FaceMeshData& mesh);
    // applyNeckWeld: writes the welded neck into mesh.currentPositions. Returns false when nothing was modified.
    bool applyNeckWeld(FaceMeshData& mesh);
    // blendNeckWeldNormals: C1 normal continuity across the FLAME/SMPL neck seam after recomputeNormalsAndSyncGPUVertices.
    void blendNeckWeldNormals(FaceMeshData& mesh) const;
    // updateNeckClearance: records the welded neck (call after blendNeckWeldNormals); refreshNeckClearance: once per frame,
    // re-uploads garments that were last placed against an older neck. True when something was uploaded.
    void updateNeckClearance(const FaceMeshData& mesh);
    bool refreshNeckClearance();
    void restoreNeckBase(FaceMeshData& mesh) const;
    bool needsNeckRecapture() const { return weldDirty_ || coverStale(); }
    // neckOverwritten: something evaluated the head again without the weld (thumbnails, a preset, a new head): the neck in
    // currentPositions is the plain one and must be captured and welded again.
    bool neckOverwritten(const FaceMeshData& mesh) const;
    size_t neckWeldVertexCount() const { return weld_.idx.size(); }
    // face albedo near the neck (linear sRGB), used to sync the body tone to the head atlas
    void setFaceSkinLinear(const glm::vec3& c) { faceSkinLinear_ = c; }
    glm::vec3 faceSkinLinear() const { return faceSkinLinear_; }
    // rgb: res x res RGB8 high-pass ratio / 2 (0.5 = 1.0) cut from the head atlas; tileM: its physical size
    void setPhotoDetail(const std::vector<uint8_t>& rgb, int res, float tileM);
    void clearPhotoDetail() { setPhotoDetail({}, 0, 0.05f); }
    // per-angle atlas albedo (linear) of the FLAME neck's lowest ring, 12 bins of atan2(x - axis.x, z - axis.y) in the
    // FLAME-local frame: the body reproduces it exactly at the seam
    void setSeamColors(const std::array<glm::vec3, 12>& c, const glm::vec2& axisLocalXZ) { seamCol_ = c; seamAxis_ = axisLocalXZ; hasSeamCol_ = true; }

    // ---- garments (CLO3D Atelier exports & XPBD cloth) ----
    int loadGarments(const std::string& dir);    // *.fbgarm; returns the count
    int ensureReadyGarmentsLoaded(bool showDefault = false);
    // Phase 19 garment engine: CPU binding of a fitted engine result (any thread; reads only immutable SMPL data) and
    // the main-thread hand-over that replaces every engine garment with the new fit (GL upload).
    void bindEngineResult(struct EngineFitResult& r) const;
    void adoptEngineGarments(std::vector<std::shared_ptr<BodyGarment>>& bound,
                             std::shared_ptr<clo3d::GarmentSimulation> liveSim = {},
                             std::shared_ptr<clo3d::DeformableBodyCollider> liveCollider = {},
                             const std::vector<float>* initBodyClo3d = nullptr);
    int engineGarmentCount() const;
    bool showStrainMap = false;                  // fit map (stretch heat map) on engine garments
    bool show3DArrangement = false;              // Show pre-simulation arranged pattern panels in 3D viewport
    std::vector<BodyGarment>& garments() { return garments_; }
    const std::vector<BodyGarment>& garments() const { return garments_; }
    // real-time XPBD cloth simulation controls
    bool clothDynamics = true;
    bool clothPlaying = true;
    float windStrength = 0.0f;       // m/s aerodynamic wind speed
    float windAzimuthDeg = 25.0f;    // horizontal wind angle (degrees)
    float windTurbulence = 0.45f;    // spatiotemporal gusting [0..1]
    float clothGravityScale = 1.0f;  // 0 = zero-g, 1 = Earth 9.81 m/s^2
    float clothStiffnessScale = 1.0f;// stretch compliance inverse multiplier
    float clothBendingScale = 1.0f;  // bending compliance inverse multiplier
    float clothFriction = 0.35f;     // body-cloth tangential Coulomb friction
    float clothDamping = 0.02f;      // aerodynamic velocity damping
    // Cloth rides along with the body: without this a limb that moves further than its own thickness between two ticks
    // passes through the cloth, and collision then pushes the cloth out on the wrong side. 0 = off (cloth is only dragged).
    float clothCarry = 1.0f;
    float clothSwing = 0.35f;        // part of the body's acceleration the cloth still feels (secondary motion)
    int clothSubsteps = 2;
    int clothIterations = 3;
    // interactive 3D cloth tools (0 = off, 1 = grab/tug, 2 = pin/unpin vertex)
    int clothToolMode = 0;
    bool clothGrabActive = false;
    int clothGrabGarment = -1;
    int clothGrabVert = -1;
    glm::vec3 clothGrabTarget{0.0f};
    float clothGrabRadius = 0.11f;
    void resetClothDrape();
    void snapshotClothCalmRef();
    void clearClothPins();
    void setAllGarmentsDynamic(bool dyn);
    void applyOutfitPreset(int presetId); // 0 Undress, 1 Blouse+Skirt, 2 Tee+Jeans, 3 School Uniform, 4 Tee+Shorts
    bool pickClothVertex(const glm::vec3& rayOrig, const glm::vec3& rayDir, int& outGarment, int& outVert, glm::vec3& outHit) const;
    void toggleClothPin(int garmentIdx, int vertIdx);
    struct ClothStats {
        int visible = 0, dynamic = 0, pins = 0, seamPairs = 0;
        float meanDevMm = 0.0f, maxDevMm = 0.0f, maxSeamGapMm = 0.0f, calmDeltaMeanMm = 0.0f, calmDeltaMaxMm = 0.0f, stepMs = 0.0f;
        bool liveClo3d = false;
        float bodyPenFrac = 0.0f, bodyMaxDepthMm = 0.0f;
    };
    ClothStats clothStats() const;
    double lastClothMs = 0.0;
    // Fixed-timestep cloth: the solver always advances in identical kClothStep ticks (0-2 per frame, 1 when a tick is
    // expensive; a backlog is dropped). Its Verlet velocity (p - q) assumes a constant step; stepping with the measured frame time injected
    // energy on every frame-time change and a large jump after each slow frame (idle drape wandered 4-7 mm and popped
    // 35-50 mm every few seconds; fixed step: 0.7-0.9 mm, no pops).
    bool clothFixedStep = true;
    static constexpr double kClothStep = 1.0 / 60.0;
    // Rest detection of the per-garment (non-live) cloth: it sleeps while the body, the garments, the settings, wind
    // and grab are all unchanged and the cloth has stopped going anywhere; any change wakes it on that frame.
    // The solved cloth never stops moving entirely: an undriven drape keeps a small residual oscillation (fixed step:
    // ~0.06 mm mean per tick on the default outfit). Rest is judged on the cloth's mean shape over windows of
    // clothRestWindow ticks, which averages that out: the cloth sleeps once clothRestCalmWindows consecutive window
    // means all stay within clothRestP99Mm (99th percentile of vertices) and clothRestMaxMm (any vertex) of the mean
    // shape where the streak began. Oscillating in place stays inside that bound; settling, sagging or creep leaves
    // it and restarts the streak.
    bool clothRestSleep = true;
    float clothRestP99Mm = 1.5f, clothRestMaxMm = 6.0f;
    int clothRestWindow = 12, clothRestCalmWindows = 5;
    struct ClothRest {
        bool asleep = false; int idleFrames = 0, calmWindows = 0;
        float jitterP99Mm = 0.0f, jitterMaxMm = 0.0f, jitterMeanMm = 0.0f;   // frame-to-frame motion of the last step
        float driftP99Mm = 0.0f, driftMaxMm = 0.0f;                         // mean-shape drift between the last two windows
        uint64_t skippedFrames = 0;
        uint64_t ticks = 0, droppedTicks = 0;
    };
    ClothRest clothRest() const {
        return {nonLiveAsleep_, nonLiveIdleFrames_, nonLiveCalmWindows_, lastNonLiveMotionMm_, lastNonLiveMotionMaxMm_,
                lastNonLiveMotionMeanMm_, lastNonLiveDriftP99Mm_, lastNonLiveDriftMaxMm_, nonLiveSkipped_, clothTicks_, clothDroppedTicks_};
    }
    void markGarmentsDirty() { garmentsDirty_ = true; ++clothWakeEpoch_; }
    double lastGarmentMs = 0.0;

    // ---- rigging (Phase 16) ----
    // Analytic two-bone IK. chain: 0 L arm (16-18-20), 1 R arm (17-19-21), 2 L leg (1-4-7), 3 R leg (2-5-8).
    // The elbow / knee takes the direction a person would give it, inside its limits and outside the body (ikAvoidBody);
    // returns the distance (m) between the end effector and the target after solving.
    float solveIK(int chain, const glm::vec3& targetWorld, int iterations = 4);
    bool ikAvoidBody = true;
    float untangleLimbs();                      // hands and feet stay where they can, limbs leave the body; returns the largest move (m)
    // The handles of the body picker. Hands and feet reach (two-bone IK), the hips carry the body while pinned limbs keep
    // their place (feet planted = a crouch or a weight shift), the chest leans the spine, the head turns and nods.
    enum Handle { kHandL = 0, kHandR, kFootL, kFootR, kHips, kChest, kHead, kHandleCount };
    static const char* handleName(int h);       // "left_hand" ...
    static int handleJoint(int h);
    glm::vec3 moveHandle(int h, const glm::vec3& deltaWorld, unsigned pinned);   // pinned: bit per limb; returns how far the handle really moved
    static int ikChainForJoint(int j);          // end joint (20,21,7,8) or mid joint -> chain, else -1
    void setWeightViz(int joint);               // skin-weight heat map of a joint (-1 off)
    int weightViz() const { return weightVizJoint_; }
    bool savePose(const std::string& path) const;
    bool loadPose(const std::string& path);

    // ---- export (Phase 15) ----
    void exportDisplayMesh(std::vector<glm::vec3>& P, std::vector<glm::vec3>& N, std::vector<uint32_t>& idx) const;   // posed, world
    // SMPL rest mesh (current shape) + 24-joint skin + animation sampled from the active motion clip (or the static pose)
    bool exportRig(GltfSkinnedMesh& out, float fps, float seconds);
    // Phase 16 reconstruction reference: the engine's own LBS (all 24 SMPL weights, no pose correctives) of exportRig's frame f,
    // and the part of the viewport's ground-lock lift that the clip does not carry (0 once exportRig applied it). top4 = use the
    // exported 4-influence weights instead, which isolates glTF-semantics error from weight truncation.
    void lbsReference(const GltfSkinnedMesh& rig, size_t frame, bool top4, std::vector<glm::vec3>& out, float& groundLockDy) const;

    // ---- accessories ----
    // FLAME-local anchors measured on the loaded head (main.cpp): eye centres, ear lobes, skull half-width in front of the ears
    void setHeadAnchors(const glm::vec3& eyeL, const glm::vec3& eyeR, const glm::vec3& lobeL, const glm::vec3& lobeR, float templeHalfW,
                        const glm::vec3& studL, const glm::vec3& studR);
    std::vector<HeadAccessory>& headAccessories() { return headAcc_; }
    // fit of the worn body accessories against the posed body surface (nearest posed body vertex, mm)
    struct AccessoryFit { std::string name; int verts = 0; float meanMm = 0, p95Mm = 0, maxMm = 0, floatingFrac = 0, halfWidthMm = 0; glm::vec3 farCentroid{0.0f}; glm::vec3 farthest{0.0f}, farthestBody{0.0f}; int farthestBodyIdx = -1; int farthestAnchorTri = -1; glm::vec3 anchorTriPosed{0.0f}; glm::vec3 anchorLocal{0.0f}; };
    // extraSurface: more world-space surface points (the welded FLAME head + neck), so the nape counts as skin
    std::vector<AccessoryFit> accessoryFit(const std::vector<glm::vec3>& extraSurface = {}) const;
    void drawHeadAccessories(const glm::mat4& view, const glm::mat4& proj, const glm::vec3& camPos, const BodyLights& L,
                             const glm::mat4& headModel);

    // ---- draw ----
    void draw(const glm::mat4& view, const glm::mat4& proj, const glm::vec3& camPos, const BodyLights& L);
    // Phase 20 display: neutral clay shading, wireframe overlay of the displayed (Level 0 / 1) mesh; splitX >= 0 limits the
    // wire to window x >= splitX (CC-style half shaded / half wire)
    bool clay = false;
    int subdivisionLevel() const { return subdivide ? 1 : 0; }
    void setSubdivisionLevel(int level) {   // Level 0 = SMPL 6,890 v; Level 1 = Loop subdivision 27,554 v
        const bool s = level > 0;
        if (s != subdivide) { subdivide = s; shapeDirty_ = poseDirty_ = true; wireFacesSig_ = 0; }
    }
    void drawWire(const glm::mat4& view, const glm::mat4& proj, float alpha = 0.35f);
    bool hasProportions() const { return proportions_.ready(); }
    glm::vec3 regionCentroidWorld(int region) const;   // posed centroid of a region mask (preview framing)
    size_t displayVertexCount() const { return dispPos_.size() / 3; }
    void drawFloor(const glm::mat4& view, const glm::mat4& proj);
    // key-light shadow pass (cc::rendering::renderShadowPass): body, visible garments and, with withHeadAcc, the head
    // accessories (headModel). setModel switches to the depth program and sets each caster's model matrix.
    void drawShadowCasters(const std::function<void(const glm::mat4&)>& setModel, const glm::mat4& headModel, bool withHeadAcc) const;

    // ---- stats ----
    double lastPoseMs = 0.0, lastSubdivMs = 0.0, lastUploadMs = 0.0, lastWeldMs = 0.0, lastShapeMs = 0.0;
    float zdecnMeanCorrectionMm = 0.0f;
    size_t displayVerts() const { return displayVerts_; }
    size_t displayTris() const { return indexCount_ / 3; }
    std::string status;

    // ---- hands and feet ----
    const HandFootRig& limbRig() const { return limbRig_; }
    glm::vec3 limbFocusWorld(int limb) const;   // middle of a hand (0 left, 1 right) or foot (2, 3) as posed
    glm::vec3 limbNormalWorld(int limb) const;  // back of the hand / top of the foot as posed
    // ---- fabric ----
    static std::string fabricKey(const BodyGarment& g) { return g.name; }
    FabricValues fabricBase(const BodyGarment& g) const;                                 // as the garment was made
    FabricValues fabricOf(const BodyGarment& g, const std::string& panel) const;         // with the user's changes
    static std::vector<std::string> fabricRegionNames(const BodyGarment& g);             // "", front, back, then the panels

    // ---- persistence ----
    void toJson(std::string& out) const;        // compact JSON text
    bool fromJson(const std::string& text);

private:
    struct Posed {
        std::vector<float> pos, nrm, rot;       // base mesh (6890)
        glm::mat3 G[zdskin::kJoints];
        glm::vec3 T[zdskin::kJoints];           // posed joint positions (SMPL space)
    };
    void rebuildShapeDependent();               // AO, curvature, regions, rest normals, hide mask, alignment, static VBO
    void poseNow();
    void computeLocalRotations(glm::mat3 R[zdskin::kJoints], glm::vec3& rootOffset) const;
    void uploadDynamic();
    void rebuildIndexBuffer();
    std::array<float, kMeasCount> measureShape(const std::vector<float>& vshaped, const std::vector<float>& joints) const;
    void prepareNeckWeld(const std::vector<glm::vec3>& base);
    // The head's neck may be wider than the body the garments were fitted to: collars are kept outside it at display time.
    void clearNeck(BodyGarment& g, std::vector<glm::vec3>& P) const;
    std::vector<glm::vec3> neckP_, neckN_;   // welded neck surface of this frame (world space, as the garments), one entry per weld slot
    std::vector<glm::vec3> neckUsed_;        // the surface the garments were last placed against
    // Neck vertices lying under a garment are tucked below it (garment triangles are larger than the gap they leave).
    struct NeckCover { uint32_t slot; int garment; uint32_t tri; };
    std::vector<NeckCover> cand_;                        // garment triangles near each neck vertex
    std::vector<glm::vec3> candPos_, candP_;             // cloth and neck when cand_ was collected (relative to the neck joint)
    std::vector<std::array<uint32_t, 2>> coverVerts_;   // (garment, vertex) of those triangles, and where they were
    std::vector<glm::vec3> coverPos_;
    uint64_t coverKey_ = 0;
    std::vector<glm::vec3> weldOut_;                    // what applyNeckWeld last wrote (head frame)
    uint64_t garmentSetKey() const;
    bool coverStale() const;
    bool coverMoved(const std::vector<glm::vec3>& since, float limit) const;
    void tuckUnderCloth(std::vector<glm::vec3>& p);

    bool ready_ = false;
    zdskin::SmplModel smpl_;
    zdskin::ZdEcnNet net_;
    bool hasNet_ = false;
    zdskin::LoopSubdivider subdiv_;
    std::vector<float> regionMask_[kRegionMorphs];   // Phase 20, per SMPL vertex
    BodyProportions proportions_;
    void buildRegionMasks();
    void applyRegionMorphs(std::vector<float>& vs) const;
    HandFootRig limbRig_;
    std::vector<float> limbRest_;            // the rest surface with bent fingers and toes
    std::vector<glm::mat3> limbRot_;
    NailMesh nails_;
    unsigned nailVao_ = 0, nailVbo_ = 0, nailIbo_ = 0;
    std::unique_ptr<Shader> nailShader_;
    void rebuildNails(const std::vector<float>& surf);
    void uploadNails();
    void drawNails(const glm::mat4& view, const glm::mat4& proj, const glm::vec3& camPos, const BodyLights& L);
    void setLimbUniforms(const Shader& sh) const;
    bool specialFabric(const BodyGarment& g) const;
    void drawGarmentFabric(const Shader& sh, BodyGarment& g, bool translucent);
    unsigned wireProg_ = 0, wireVao_ = 0, wireVbo_ = 0, wireEbo_ = 0;
    unsigned seamProg_ = 0, detailProg_ = 0;
    size_t wireCount_ = 0, wireFacesSig_ = 0;
    std::unique_ptr<Shader> shader_, shaderFast_, floorShader_, garmentShader_, garmentSpecial_;   // special: satin, herringbone, rib, leather, net, dots
    std::vector<BodyGarment> garments_;
    std::vector<HeadAccessory> headAcc_;
    std::vector<uint16_t> idxCpu_;
    int weightVizJoint_ = -1;
    GLuint vboWeight_ = 0;
    void uploadWeightViz();
    void uploadHeadAccessory(HeadAccessory& a);
    bool garmentsDirty_ = true;
    std::vector<std::vector<int>> faceAdj_;   // base-mesh triangle 1-ring (garment cover map dilation)
    void updateGarments();
    void stepCloth(double dt);
    // cloth in motion (both solvers): how far the body carried each vertex since the last tick, and the part of its
    // acceleration the cloth lags by; then the limit on how far cloth strays from its place on the body
    void carryWithBody(BodyGarment& g, std::vector<glm::vec3>& move, std::vector<glm::vec3>& lag);
    static glm::vec3 withinReach(const glm::vec3& p, const glm::vec3& place, float reach);
    std::vector<glm::vec3> carryMove_, carryLag_;
    void uploadGarment(BodyGarment& g, const std::vector<glm::vec3>& P);
    void bindToSkin(BodyGarment& g, const std::vector<float>& fit, const std::vector<float>& body) const;   // Phase 20
    int limbSolids(int chain, BodySolid* out) const;
    float limbOverlap(int chain, glm::vec3* way = nullptr) const;
    void relaxBound(const BodyGarment& g, std::vector<glm::vec3>& P) const;
    void bindGarment(BodyGarment& g, const std::vector<float>& fit, const std::vector<float>& body,
                     const std::vector<float>* segFit = nullptr, const std::vector<float>* segBody = nullptr) const;
    static void deleteGarmentGL(BodyGarment& g);
    void finishGarmentGL(BodyGarment& g);
    void buildProceduralAccessories();
    double simTime_ = 0.0;
    double clothAccum_ = 0.0, clothLastTickMs_ = 0.0;
    bool clothInFixedTick_ = false;
    uint64_t clothTicks_ = 0, clothDroppedTicks_ = 0;
    void drawGarments(const glm::mat4& view, const glm::mat4& proj, const glm::vec3& camPos, const BodyLights& L, bool translucent = false);
    GLuint vao_ = 0, vboStatic_ = 0, vboDyn_ = 0, ibo_ = 0;
    GLuint floorVao_ = 0, floorVbo_ = 0;
    GLuint texLut_ = 0, texDetail_ = 0, texPigment_ = 0, texChrom_ = 0, texHairPatch_ = 0;
    int chromPreset_ = -1;
    std::string assetDir_;
    size_t displayVerts_ = 0, indexCount_ = 0;

    // shape-dependent caches
    std::vector<float> restNrmBase_, aoBase_, curvBase_, chromBase_, regionBase_;   // base mesh
    std::vector<float> restSub_, restNrmSub_;                                       // subdivided rest
    std::vector<char> hideFace_;                                                    // per base face
    std::array<float, kMeasCount> measured_{};
    std::array<std::array<float, 10>, kMeasCount> measJac_{};                      // d measure / d beta at beta = 0
    std::array<float, kMeasCount> measAtZero_{};
    glm::vec3 headAlign_{0.0f, 0.424f, 0.064f};
    glm::vec3 headAlignTemplate_{0.0f};
    float restMinY_ = -1.16f;

    // pose state
    Posed posed_;
    std::vector<float> dispPos_, dispNrm_;     // displayed (subdivided or base) posed positions, SMPL space
    glm::vec3 rootOffset_{0.0f};
    bool skeletonOnly_ = false;            // poseNow stops after the joints (IK iterations)
    glm::mat4 headWorld_{1.0f};
    glm::mat4 torsoWorld_{1.0f};
    float floorY_ = -1.6f;
    bool shapeDirty_ = true, poseDirty_ = true, aoStale_ = false;
    uint64_t poseHash_ = 0;

    // neck weld
    struct WeldData {
        std::vector<uint32_t> idx;              // FLAME vertex indices (into currentPositions)
        std::vector<glm::vec3> base;            // un-welded local positions captured after evaluate
        std::vector<std::array<uint8_t, 4>> joint;
        std::vector<glm::vec4> jw;              // up to 4 SMPL joint weights
        std::vector<int> tri;                   // attached display triangle (or -1)
        std::vector<glm::vec3> bary;
        std::vector<float> weldW;               // 1 at the open boundary -> 0 at 25 mm
        std::vector<float> pushW;               // keep-outside constraint weight (band up to 40 mm)
        std::vector<std::pair<uint32_t, uint32_t>> gpuIdxMap;   // (gpuVertexIdx, weldIdx) for fast O(seam) normal sync
        size_t meshVerts = 0;
        uint64_t key = 0;
    } weld_;
    std::vector<glm::vec3> neckLoopSmpl_;     // FLAME open neck boundary in the SMPL rest frame
    const FaceMeshData* weldMesh_ = nullptr;
    std::vector<uint32_t> dispFaces_;           // display faces used for weld attachments (all, before hiding)
    glm::vec3 faceSkinLinear_{0.0f};
    glm::vec2 seamChromo_{0.0f};
    std::array<glm::vec3, 12> seamCol_{};
    glm::vec2 seamAxis_{0.0f};
    bool hasSeamCol_ = false;
    GLuint texPhoto_ = 0;
    float photoTileM_ = 0.05f;
    // articulated 22-capsule inscribed body collider calibrated to shaped rest surface (includes deltoid caps)
    struct BodyCapDef { int ja, jb; float radius; glm::vec3 offset{0.0f}; };
    std::array<BodyCapDef, 22> capDefs_{};
    void rebuildCapsuleRadii();
    void rebuildBodyCollider();
    std::shared_ptr<clo3d::DeformableBodyCollider> bodyCollider_;
    bool bodyColliderFresh_ = false;   // built from the rest pose; snapped on its first posed update
    std::shared_ptr<clo3d::DeformableBodyCollider> liveCollider_;
    std::shared_ptr<clo3d::GarmentSimulation> liveSim_;
    std::unique_ptr<WearablesEngine> wearables_;
    std::vector<float> prevLiveBodyVerts_;
    std::vector<uint8_t> simLayerBuf_;
    float liveSimTime_ = 0.0f;
    int liveIdleFrames_ = 0;
    uint64_t nonLiveSig_ = 0;           // pose + garments + settings of the last stepped frame
    int nonLiveIdleFrames_ = 0;         // consecutive frames with that signature and the cloth under the rest motion
    float lastNonLiveMotionMm_ = 1e9f;  // p99 particle move between the last two solved frames (mm)
    float lastNonLiveMotionMaxMm_ = 1e9f, lastNonLiveMotionMeanMm_ = 1e9f;
    std::vector<std::vector<glm::vec3>> nonLiveFrameSnap_;   // per garment: the solved positions of the previous step
    std::vector<std::vector<glm::vec3>> nonLiveWinSum_, nonLiveWinPrevMean_;   // per garment: window sum, last window mean
    std::vector<float> nonLiveMoveScratch_;
    int nonLiveWinCount_ = 0, nonLiveCalmWindows_ = 0;
    bool nonLiveWinReset_ = true;
    float lastNonLiveDriftP99Mm_ = 1e9f, lastNonLiveDriftMaxMm_ = 1e9f;
    bool nonLiveAsleep_ = false;
    uint64_t nonLiveSkipped_ = 0;
    uint64_t clothWakeEpoch_ = 0;    // bumped by anything that edits garments: wakes sleeping cloth
    float lastBodyPenFrac_ = 0.0f, lastBodyMaxDepthMm_ = 0.0f;
    std::vector<float> clothInvM_, clothEdgeLambda_, clothBendLambda_;
    std::vector<glm::vec3> clothFn_;
    bool weldDirty_ = true;
};

}  // namespace fb
