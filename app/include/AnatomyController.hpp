#pragma once

#include "Mesh.hpp"
#include <array>
#include <glm/glm.hpp>
#include <string>
#include <vector>

namespace fb {

struct NoseParams {
    float bridgeHeightMm = 0.0f;
    float bridgeWidthMm = 0.0f;
    float dorsumCurvatureMm = 0.0f;
    float tipProjectionMm = 0.0f;
    float tipRotationDeg = 0.0f;
    float tipWidthMm = 0.0f;
    float alarWidthMm = 0.0f;
    float alarFlareMm = 0.0f;
    float nostrilWidthMm = 0.0f;
    float nostrilOrientationDeg = 0.0f;
    float columellaProjectionMm = 0.0f;
    float nostrilDepthOffsetMm = 0.0f; // delta relative to refined rest vestibule depth
};

struct HeadSculptParams {
    // Head & Jaw (10 DoFs)
    float headWidthMm = 0.0f;           // [-8, +8]
    float craniumHeightMm = 0.0f;       // [-8, +8]
    float templeWidthMm = 0.0f;         // [-6, +6]
    float cheekboneProminenceMm = 0.0f; // [-5, +6]
    float cheekFullnessMm = 0.0f;       // [-5, +6]
    float jawWidthMm = 0.0f;            // [-8, +8]
    float jawlineDefinition = 0.0f;     // [-1, +1]
    float chinProjectionMm = 0.0f;      // [-6, +6]
    float chinHeightMm = 0.0f;          // [-5, +5]
    float chinWidthMm = 0.0f;           // [-6, +6]

    // Anatomical Ears (7 DoFs)
    float earProtrusionDeg = 0.0f;      // [-18, +20] pin-back (-) / flare (+)
    float earSizePct = 0.0f;            // [-25, +25]
    float earVerticalMm = 0.0f;         // [-8, +8]
    float earTiltDeg = 0.0f;            // [-15, +15]
    float earLobeSizePct = 0.0f;        // [-30, +40]
    float earHelixFlareMm = 0.0f;       // [-4, +5]
    float earCartilageRelief = 0.0f;    // [0, 1.5] helical curl + antihelix + concha bowl

    // Eyes & Orbital (6 DoFs)
    float eyeSizePct = 0.0f;            // [-15, +15]
    float eyeDepthMm = 0.0f;            // [-3, +3]
    float canthalTiltDeg = 0.0f;        // [-8, +8]
    float interpupillaryMm = 0.0f;      // [-3.5, +3.5]
    float upperLidFoldMm = 0.0f;        // [-2, +3]
    float tearTroughSmooth = 0.0f;      // [0, 1]

    // Mouth & Lips (6 DoFs)
    float mouthWidthMm = 0.0f;          // [-6, +6]
    float upperLipVolume = 0.0f;        // [-1, +1.5]
    float lowerLipVolume = 0.0f;        // [-1, +1.5]
    float cupidsBow = 0.0f;             // [-1, +1]
    float lipCornerLiftMm = 0.0f;       // [-4, +4]
    float philtrumDepthMm = 0.0f;       // [-2, +2]

    // Generalized Studio Parametric Identity (FLAME 2020 26805-v basis)
    bool useParametricBase = false;     // true: construct identity live from FLAME neutral + gender/age/weight + 24 PCs
    float genderBlend = 0.0f;           // [-1 = Male, 0 = Neutral, +1 = Female]
    float ageFactor = 0.0f;             // [-0.5 = Youthful, 0 = Adult ~28, +1 = Mature]
    float weightFactor = 0.0f;          // [-1 = Lean, 0 = Average, +1 = Full]
    float shapePC[24] = {0.0f};         // FLAME identity PCA components [-3.0, +3.0]

    // Phase 20 teeth geometry (applied to the dental mesh before the jaw rotation; gums follow arch width / protrusion)
    float teethSizePct = 0.0f;          // [-20, +20] uniform tooth size about each arch centre
    float teethLengthPct = 0.0f;        // [-25, +30] incisal length from the gum line
    float teethArchWidthMm = 0.0f;      // [-4, +4]   total arch width change
    float teethUpperProtrusionMm = 0.0f;// [-3, +4]   upper arch forward (overjet)
    float teethLowerProtrusionMm = 0.0f;// [-3, +4]   lower arch forward (underbite)
    float teethWorn = 0.0f;        // [0, 1] biting edges ground flat
    float teethLowerShiftMm = 0.0f; // [-3, 3] lower arch to the side, + = the character's left
    float teethGapMm = 0.0f;       // [0, 3] between the upper front teeth
    float teethCrowding = 0.0f;    // [0, 1] turned and crossed teeth
    float teethCanineMm = 0.0f;    // [-1, 2]
    float teethGumLineMm = 0.0f;   // [-1.5, 2] + = the gum covers more of the tooth
    float teethSpacingMm = 0.0f;   // [0, 1.5] between all teeth
    float teethFrontPairMm = 0.0f;   // [-0.8, 1.6] the two upper front teeth longer and further forward
    float teethRoundness = 0.0f;   // [-1, 1] corners of the biting edges
    float teethOverbiteMm = 0.0f;   // [-2, 3] how far the upper front teeth reach over the lower ones
    float teethUpperShiftMm = 0.0f;   // [-3, 3] upper arch to the side, + = the character's left
    float teethUpperDropMm = 0.0f;   // [-3, 5] upper teeth and their gum lower (+): how much of them a smile shows

    // Phase 20 direct mesh sculpt layer (MeshEditor): sparse per-vertex offsets in metres (rest frame, OBJ vertex index,
    // sorted by index). Applied after the parametric sculpt and before expressions, so expressions animate the sculpted
    // face. Part of the undo snapshot and the character bundle ("mesh_sculpt").
    std::vector<uint32_t> meshIdx;
    std::vector<glm::vec3> meshDelta;
    // weights of the named feature morph presets (StudioPresets kFeatureMorphPresets), 0..1.5. The preset deltas
    // are already folded into the fields above; the weights record how much of each preset is applied.
    float featurePresetW[16] = {0.0f};
};

enum class ExpressionPreset {
    Neutral = 0,
    ClosedSmile,
    OpenSmile,
    MouthOpen,
    LipPurse,
    SpeechPose,
    PhotoSmileMatch,   // N1.3 hand-set preset (0.58 / 0.03 / 0.5 deg)
    PhotoMatchN14,     // N1.4 rig expression fitted to the front photograph (from rig JSON)
    PhotoMatchN15,     // N1.5 AU smile fitted to the front photograph (symmetric, MediaPipe priors)
    PhotoMatchN19,     // N1.9 reference-driven smile match (AU + closed/open smile + jaw + blink)
    Custom,
    Surprise,
    BrowFurrow,
    Squint,
    Sad,
    Angry,
    Disgust,
    Fear,
    Skeptical,
    Wink,
    Kiss,
    Thinking,
    PhotoMatchFLAME     // exact fitted FLAME expression delta transferred into studio-head space
};

// Extra rig channels (FaceRig.hpp gives each a control). Ranges: signed channels [-1, 1], the others [0, 1].
enum RigX : int {
    kRxMouthX = 0, kRxMouthY, kRxRollUp, kRxRollLow, kRxThickUp, kRxThickLow, kRxBite, kRxToward, kRxTogether,
    kRxFlareL, kRxFlareR, kRxFoldL, kRxFoldR, kRxDimpleL, kRxDimpleR, kRxSuckL, kRxSuckR, kRxLowLidL, kRxLowLidR,
    kRxNeck, kRxSwallow, kRxEarUpL, kRxEarUpR, kRxTongueOut, kRxTongueUp, kRxTongueSide,
    kRxEyeTurnL, kRxEyeTurnR, kRxEyeLiftL, kRxEyeLiftR,      // one eye against the other: 1 = 20 deg
    kRxCount
};
enum RigField : int { kRfUpperUp = kRxCount, kRfLowerDown, kRfCount };   // fields behind the FACS lip channels, not channels themselves
constexpr int kWrinkleRegions = 13;

struct ExpressionParams {
    ExpressionPreset preset = ExpressionPreset::Neutral;
    float smileWeight = 0.0f;      // [0, 1] closed smile blend
    float openSmileWeight = 0.0f;  // [0, 1] open smile blend
    float lipPurseWeight = 0.0f;   // [0, 1] lip purse blend
    float speechWeight = 0.0f;     // [0, 1] speech vowel /a/ blend
    float jawAngleDeg = 0.0f;      // [0, 24] continuous mandibular condyle rotation
    float eyeYawDeg = 0.0f;        // [-26, 26] horizontal ocular gaze yaw (+ = subject left)
    float eyePitchDeg = 0.0f;      // [-16, 16] vertical ocular gaze pitch (+ = look up)
    float eyelidBlink = 0.0f;      // [0, 1] upper eyelid blink & lash follow
    float eyelidBlinkL = 0.0f;     // [0, 1] independent left blink (merged via max with eyelidBlink)
    float eyelidBlinkR = 0.0f;     // [0, 1] independent right blink
    float jawShiftX = 0.0f;        // [-1, +1] lateral jaw shift
    float jawForward = 0.0f;       // [-1, +1] jaw protrusion / retrusion
    float expressiveness = 1.0f;   // [0, 1.5] global multiplier for FACS deltas
    float facs[20] = {0.0f};       // FLAME FACS channels [0..19]:
    // 0:JawDrop 1:MouthWide 2:SmileL 3:SmileR 4:Frown 5:Pucker 6:Funnel
    // 7:LipUpperUp 8:LipLowerDn 9:LipStretch 10:BrowUpIn 11:BrowUpOut
    // 12:BrowDown 13:EyeWide 14:Squint 15:NoseWrinkle 16:CheekPuff
    // 17:MouthPress 18:ChinRaise 19:Sneer
    float facsL[20] = {0.0f};      // one side against the other: the left / right half of the face gets facs + facsL / facsR
    float facsR[20] = {0.0f};
    float rigx[kRxCount] = {0.0f}; // extra rig channels (RigX)
    float headYawDeg = 0.0f, headPitchDeg = 0.0f, headRollDeg = 0.0f;   // head turn / nod / tilt (neck + head joints)
    float wrinkle[kWrinkleRegions] = {0.0f};  // [0, 1] wrinkles held by hand per region (FaceRig.hpp kWrinkleRegion)
    float wrinkleAuto = 0.4f;      // [0, 2] strength of the wrinkles the expression itself makes
    float browRaise = 0.0f;        // [-1, +1] brow depress/furrow (<0) to frontalis raise (>0)
    float browAsym = 0.0f;         // [-1, +1] left vs right brow asymmetry
    float squintWeight = 0.0f;     // [0, 1] orbicularis oculi squint / AU7
    float identityBlend = 1.0f;    // N1.4: 0 = inherited N1.3 identity, 1 = refined N1.4 identity
    float photoFlameWeight = 0.0f; // exact transferred photo expression; zero in every neutral/general animation pose
    // ---- N1.5 action-unit smile rig (FLAME expression space, see docs/phase_n15_natural_smile_model.md) ----
    // index order: AU12_L, AU12_R, AU6_L, AU6_R, AU10, AU25
    float au[6] = {0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f};
    bool useSmileMacro = false;    // true: au[] is derived from the macro controls below every evaluation
    float smileIntensity = 0.0f;   // S
    float cornerPull = 1.0f;       // multiplies the macro AU12 per-unit weight
    float cheekRaise = 1.0f;       // multiplies the macro AU6 per-unit weight
    float upperLipRaise = 0.0f;    // AU10 per unit S
    float lipsPart = 0.0f;         // AU25 per unit S
    float jawParticipation = 0.0f; // jaw degrees per unit S (added to jawAngleDeg)
    float asymmetry = 0.0f;        // [-1, 1]: left *= (1 + a), right *= (1 - a)
    // ---- N1.6 Certified Safety Envelope ----
    bool useSafetyEnvelope = true;
    // ---- N1.7 Rigid Lash Blink (prevents 74% base-edge compression under blink) ----
    bool n17RigidLashBlink = true;
    // ---- N1.8, N1.9 & N1.10 Variant Selection ----
    int earVariant = 0;         // 0=E0 (A2R baseline) .. 6=E6
    int noseVariant = 0;        // 0=N0 (N1.7 baseline) .. 7=N7, 8=N8 (N1.10 sill unfold)
    int eyeVariant = 0;         // 0=Eye0 (baseline), 1=Eye19, 2=Eye110 (N1.10 lid shelf fix)
    int faceVariant = 0;        // 0=Face0 (baseline), 1=Face19
    int hairVariant = 1;        // 0=Hair0 (baseline ScalpCap), 1=Hair110 (anterior tuck)
    int dentalVariant = 5;      // 0=D0 .. 5=D5 (N1.10 anatomical crowns + scalloped gingiva + corridor)
    bool useN18RigWeights = true; // true=A3 (N1.8/N1.9/N1.10), false=A0 (N1.7)
    HeadSculptParams sculpt;
};

struct EnvelopeStatus {
    bool active = false;
    float rawL2 = 0.0f;
    float effectiveL2 = 0.0f;
    float jointBudgetL2 = 3.05f;
    float effectiveAU[6] = {0, 0, 0, 0, 0, 0};
};

struct RigDeltaField {
    std::string name;
    std::vector<glm::vec3> deltaPositions; // size == restPositions.size()
};

class AnatomyController {
    struct SparseField { std::vector<int> idx; std::vector<glm::vec3> d; };
    std::array<SparseField, kRfCount> rigField_;
    std::vector<float> rigFieldW_;      // lips-together: change of the jaw weight per vertex
    std::array<std::vector<glm::vec3>, 20> facsOther_;   // the expression basis carried over to a head with another vertex count
    void bindBasisToHead(const FaceMeshData& mesh);
    std::vector<float> rigSide_;        // 1 = left half, 0 = right half, smooth across the middle
public:
    bool loadRigData(const std::string& jsonPath, const FaceMeshData& meshData, std::string& outError);
    bool loadParametricBasis(const std::string& binPath, std::string& outError);
    bool hasParametricBasis() const { return hasParametricBasis_; }
    void applyPreset(ExpressionPreset preset, ExpressionParams& params) const;
    void applyViseme(int visemeIdx, float strength, ExpressionParams& params) const;
    void evaluate(FaceMeshData& meshData, const NoseParams& nose, const ExpressionParams& expr) const;

    // deformation fields of the RigX channels, bound to this head from its 68 landmarks (rest pose)
    void buildRigFields(const FaceMeshData& mesh, const std::array<glm::vec3, 68>& lm);
    bool hasRigFields() const { return !rigFieldW_.empty(); }

    bool hasRigData() const { return loaded_; }
    bool hasEyeRig() const { return hasEyeRig_; }
    glm::vec3 leftEyeCenter() const { return leftEyeCenterEff_; }
    glm::vec3 rightEyeCenter() const { return rightEyeCenterEff_; }

    // ---- N1.4 research data (all optional; absent in N1.3 rig files) ----
    bool hasIdentityDelta() const { return hasIdentityDelta_; }
    float identityMaxDeltaMm() const { return identityMaxDeltaMm_; }
    bool hasPhotoExpression() const { return hasPhotoExpr_; }
    bool hasPhotoFlameExpression() const { return hasPhotoFlame_; }
    const ExpressionParams& lastEvaluatedExpr() const { return lastEvaluatedExpr_; }
    bool hasConfidence() const { return !identityConfidence_.empty(); }
    // mode 0: clear, 1: |identity delta| in mm, 2: evidence confidence [0,1]
    void fillResearchScalar(FaceMeshData& meshData, int mode) const;
    struct LandmarkOverlay {
        std::vector<glm::ivec3> tri;       // vertex ids
        std::vector<glm::vec3> bary;
        std::vector<glm::vec2> observedPx; // front photograph pixels (origin top-left)
        std::vector<float> weight;         // 0 = not a strict landmark
        glm::vec2 imageSize{1536.0f, 2752.0f};
    };
    const LandmarkOverlay& landmarkOverlay() const { return lmOverlay_; }

    // ---- N1.5 ----
    bool hasAUComponents() const { return hasAU_; }
    void applySmileMacro(ExpressionParams& p) const;      // fills p.au[] from the macro controls
    float macroPerUnit(int which) const { return macroPerUnit_[which]; } // 0 AU12, 1 AU6, 2 AU10, 3 AU25, 4 jaw
    float validatedSmileMax() const { return validatedSmileMax_; }
    float validatedAUMax() const { return validatedAUMax_; }
    bool outsideValidatedEnvelope(const ExpressionParams& p) const;
    // ---- N1.6 ----
    bool hasN16SafetyEnvelope() const { return hasEnvelope_; }
    bool hasN16OrbitalRig() const { return hasN16OrbitalRig_; }
    EnvelopeStatus computeEnvelopeStatus(const ExpressionParams& p) const;
    const std::string& calibrationState() const { return calibState_; }
    const std::string& calibrationMessage() const { return calibMessage_; }
    float lastMaxNonNasalDriftMm() const { return lastMaxNonNasalDriftMm_; }
    // ---- N1.8 & N1.9 ----
    bool loadVariantsJSON(const std::string& jsonPath, const FaceMeshData& meshData, std::string& outError);
    bool loadN17FallbackRig(const std::string& n17RigPath, const FaceMeshData& meshData);
    bool hasVariants() const { return hasVariants_; }
    bool hasN17Fallback() const { return !n17JawWeights_.empty(); }
    void fillResearchScalar(FaceMeshData& meshData, int mode, int earVar, int noseVar, int eyeVar = 0, int faceVar = 0) const;
    // ---- N1.10 Runtime Dental Candidate Swapping (D0..D5) ----
    bool loadDentalCandidatesJSON(const std::string& jsonPath, const FaceMeshData& meshData, std::string& outError);
    bool applyDentalCandidate(int dentalIdx, FaceMeshData& meshData, GPUMesh* gpuMesh = nullptr);
    bool hasDentalCandidates() const { return !dentalCandidates_.empty(); }
    int activeDentalCandidate() const { return activeDentalIdx_; }
    int activeDentalShaderMode() const {
        if (activeDentalIdx_ >= 0 && static_cast<size_t>(activeDentalIdx_) < dentalCandidates_.size()) {
            return dentalCandidates_[static_cast<size_t>(activeDentalIdx_)].shaderDentalMode;
        }
        return 1;
    }

private:
    bool loaded_ = false;
    bool hasEyeRig_ = false;
    glm::vec3 leftEyeCenter_{0.031729f, 0.021439f, 0.025978f};
    glm::vec3 rightEyeCenter_{-0.031618f, 0.021563f, 0.025027f};
    int eyeLeftRange_[2]{0, 0};
    int eyeRightRange_[2]{0, 0};
    int lashLeftRange_[2]{0, 0};
    int lashRightRange_[2]{0, 0};
    float blinkDropYM_ = -0.0085f;
    float blinkForwardZM_ = 0.0032f;
    float blinkArcDeg_ = 40.0f;
    float leftEyeRadiusM_ = 0.01175f;
    float rightEyeRadiusM_ = 0.01175f;
    float cornealBulgeM_ = 0.00038f;
    std::vector<float> upperLidBlinkWeights_;
    glm::vec3 nasionRef_{0.0005f, 0.0267f, 0.0510f};
    glm::vec3 dorsumRef_{0.0004f, 0.0052f, 0.0684f};
    glm::vec3 pronasaleRef_{0.0005f, -0.0050f, 0.0756f};
    glm::vec3 subnasaleRef_{0.0000f, -0.0225f, 0.0604f};
    glm::vec3 alarLeftRef_{0.0121f, -0.0190f, 0.0548f};
    glm::vec3 alarRightRef_{-0.0123f, -0.0188f, 0.0544f};
    glm::vec3 leftNostrilCenter_{0.0055f, -0.0170f, 0.0630f};
    glm::vec3 rightNostrilCenter_{-0.0055f, -0.0170f, 0.0630f};
    glm::vec3 condyleCenter_{0.0f, -0.015f, -0.045f};

    std::vector<float> jawRotationWeights_;    // [0, 1] per vertex
    std::vector<float> vestibuleDepthWeights_; // [0, 1] per vertex for nostril depth adjustment
    std::vector<float> nasalProtectionMask_;   // 0 outside nasal pyramid, (0..1] inside

    RigDeltaField closedSmileDelta_;
    RigDeltaField openSmileDelta_;
    RigDeltaField lipPurseDelta_;
    RigDeltaField speechDelta_;

    mutable float lastMaxNonNasalDriftMm_ = 0.0f;
    mutable ExpressionParams lastEvaluatedExpr_{};

    // N1.4
    bool hasIdentityDelta_ = false;
    std::vector<glm::vec3> identityDelta_;       // refined - inherited rest position, per vertex
    std::vector<float> identityConfidence_;
    float identityMaxDeltaMm_ = 0.0f;
    glm::vec3 leftEyeDelta_{0.0f}, rightEyeDelta_{0.0f}, condyleDelta_{0.0f};
    mutable glm::vec3 leftEyeCenterEff_{0.031729f, 0.021439f, 0.025978f};
    mutable glm::vec3 rightEyeCenterEff_{-0.031618f, 0.021563f, 0.025027f};
    bool hasPhotoExpr_ = false;
    float photoSmile_ = 0.0f, photoOpenSmile_ = 0.0f, photoJawDeg_ = 0.0f, photoBlink_ = 0.0f;
    LandmarkOverlay lmOverlay_;

    // N1.5
    bool hasAU_ = false;
    std::vector<glm::vec3> auDelta_[6];
    std::vector<float> lidZone_;
    float macroPerUnit_[5] = {1.33f, 0.25f, 0.0f, 0.0f, 0.0f};
    float validatedSmileMax_ = 1.0f;
    float validatedAUMax_ = 1.5f;
    bool hasPhotoExprN15_ = false;
    float photoAU_[6] = {0, 0, 0, 0, 0, 0};
    float photoJawN15_ = 0.0f, photoBlinkN15_ = 0.0f;
    std::string calibState_ = "UNKNOWN";
    std::string calibMessage_;

    // N1.6 Certified Safety Envelope + Orbital / Lash Coupled Blink Rig
    struct LashAnchor {
        int base = 0;
        int anchorV = 0;
        int side = 0; // 0=left, 1=right
        float restDr = 0.0f;
    };
    bool hasEnvelope_ = false;
    float envWLin_[6] = {1.35f, 1.35f, 1.20f, 1.20f, 1.00f, 1.35f};
    float envWMax_[6] = {1.68f, 1.68f, 1.55f, 1.55f, 1.35f, 1.70f};
    float jointBudgetL2_ = 3.05f;

    bool hasN16OrbitalRig_ = false;
    bool n17RigidLashBlink_ = true;
    std::vector<int> lowerRimVerts_[2];
    std::vector<int> upperPeakVerts_[2];
    std::vector<int> orbitalGuardVerts_[2];
    std::vector<float> orbitalGuardExtra_[2];
    std::vector<float> allGuardExtra_;
    std::vector<LashAnchor> lashAnchors_;

    // N1.8 Sparse Track B Candidates & N1.7 A0 Fallback Comparison Weights
    struct SparseDelta {
        std::vector<uint32_t> indices;
        std::vector<glm::vec3> deltas;
    };
    bool hasVariants_ = false;
    std::vector<SparseDelta> earVariants_;
    std::vector<SparseDelta> noseVariants_;
    std::vector<SparseDelta> eyeVariants_;
    std::vector<SparseDelta> faceVariants_;
    std::vector<SparseDelta> hairVariants_;
    struct DentalCandidate {
        std::string name;
        int shaderDentalMode = 0;
        std::vector<glm::vec3> teethPos;
        std::vector<glm::vec2> teethUv;
        std::vector<glm::ivec3> teethFaces;
        std::vector<float> teethJw;
        std::vector<glm::vec3> gingivaPos;
        std::vector<glm::vec2> gingivaUv;
        std::vector<glm::ivec3> gingivaFaces;
        std::vector<float> gingivaJw;
        SparseDelta innerCheeksDelta;
    };
    std::vector<DentalCandidate> dentalCandidates_;
    int activeDentalIdx_ = 5;
    size_t baseNonDentalVertCount_ = 0;
    size_t baseNonDentalFaceCount_ = 0;
    size_t baseNonDentalTexCoordCount_ = 0;
    std::vector<uint32_t> baseIcVerts_;
    std::vector<glm::vec3> baseIcZeroPos_;
    std::vector<float> earSubunitIds_;
    std::vector<float> noseSubunitIds_;
    std::vector<float> n17JawWeights_;
    std::vector<float> n17UpperLidWeights_;
    RigDeltaField n17SpeechDelta_;
    std::vector<glm::vec3> n17AuDelta_[6];
    bool hasPhotoExprN19_ = false;
    float photoAUN19_[6] = {0, 0, 0, 0, 0, 0};
    float photoClosedSmileN19_ = 0.0f, photoOpenSmileN19_ = 0.0f, photoJawN19_ = 0.0f, photoBlinkN19_ = 0.0f;
    bool hasPhotoFlame_ = false;
    RigDeltaField photoFlameDelta_;
    struct LipOffset { size_t vertex; glm::vec3 delta; };
    std::vector<LipOffset> photoLipOffsets_;
    float photoFlameBlink_ = 0.0f, photoFlameBlinkL_ = 0.0f, photoFlameBlinkR_ = 0.0f;
    float photoFlameYawDeg_ = 0.0f, photoFlamePitchDeg_ = 0.0f;

    bool hasAutoEarBounds_ = false;
    float earRootX_ = 0.072f;
    float earCenterY_ = -0.005f;
    float earCenterZ_ = -0.010f;
    float earTopY_ = 0.024f;
    float earBotY_ = -0.026f;
    float earFrontZ_ = 0.002f;
    float earBackZ_ = -0.026f;

    // FLAME Studio Parametric Basis (FBSB v1: 26,805 vertices)
    bool hasParametricBasis_ = false;
    uint32_t basisNumVerts_ = 0;
    uint32_t basisNumShape_ = 0;
    uint32_t basisNumFacs_ = 0;
    std::vector<glm::vec3> basisNeutral_;
    std::vector<glm::vec3> basisMaleDelta_;
    std::vector<glm::vec3> basisFemaleDelta_;
    std::vector<std::vector<glm::vec3>> basisShape_;
    std::vector<std::vector<glm::vec3>> basisFacs_;
};

} // namespace fb

