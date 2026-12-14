#pragma once
// SMPL-24 pose, ZD-ECN procedural actions, mocap, and generalized State Machine / Motion Graph.
// Conventions (SMPL model space): +X = character's left, +Y up, +Z anterior. A joint's local rotation is expressed in its rest
// (T-pose, world-aligned) frame. Editor Euler angles are degrees with R = Rx(x) * Ry(y) * Rz(z) (Z applied first), which makes
// "z" raise/lower a limb in the frontal plane and "x" swing it forward/back afterwards (x < 0 = limb forward for arms and legs).
// Joint limits follow ZD-ECN zd_ecn_motion/generator/joint_limits.py (same pitch/roll/yaw ranges, applied to x/z/y).
#include <glm/glm.hpp>

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

namespace fb {

constexpr int kBodyJoints = 24;

struct BodyPoseEuler {
    glm::vec3 e[kBodyJoints];      // degrees, per joint (x, y, z)
    glm::vec3 rootOffset{0.0f};    // metres, added to the pelvis
    BodyPoseEuler() { for (auto& v : e) v = glm::vec3(0.0f); }
};

enum class BoneMask : int { FullBody = 0, UpperBody = 1, LowerBody = 2, HeadNeck = 3, RightArm = 4, LeftArm = 5 };
const char* boneMaskName(BoneMask m);
float boneMaskWeight(BoneMask mask, int joint);

const char* smplJointName(int j);
glm::vec3 jointLimitMinDeg(int j);
glm::vec3 jointLimitMaxDeg(int j);
int mirrorJoint(int j);

glm::mat3 eulerDegToMat(const glm::vec3& eDeg);           // Rx * Ry * Rz
glm::vec3 matToEulerDeg(const glm::mat3& R);               // inverse of eulerDegToMat
glm::mat3 axisAngleToMat(const glm::vec3& aa);
glm::mat3 rotX(float deg);
glm::mat3 rotY(float deg);
glm::mat3 rotZ(float deg);
glm::mat3 slerpMat(const glm::mat3& a, const glm::mat3& b, float t);
void mirrorRotations(glm::mat3 R[kBodyJoints]);

const std::vector<std::string>& posePresetNames();
BodyPoseEuler posePreset(int idx);
void mirrorPose(BodyPoseEuler& p, bool leftToRight);
void clampPoseToLimits(BodyPoseEuler& p);

// ---------------------------------------------------------------------------------------------------------------------------
struct MotionClip {
    std::string name;
    int procId = -1;                 // >= 0 procedural generator, -1 mocap
    std::vector<glm::mat3> frames;   // mocap: frames * 24 local rotations
    std::vector<glm::vec3> rootOffs; // optional per-frame root offsets
    int frameCount = 0;
    float fps = 30.0f;
    float duration = 4.0f;           // seconds per loop
};

class MotionPlayer {
public:
    MotionPlayer();
    // [frames, 72] float32 SMPL axis-angle (root first). Heading is re-centred so the clip faces +Z.
    bool loadMocap(const std::string& path, const std::string& name, float fps, std::string& err);
    bool loadMocapWithRoot(const std::string& binPath, const std::string& rootBinPath, const std::string& name, float fps, std::string& err);
    int addOrReplaceMocapClip(const std::string& name, std::vector<glm::mat3> frames, std::vector<glm::vec3> rootOffs, float fps);
    const std::vector<MotionClip>& clips() const { return clips_; }
    int clipCount() const { return int(clips_.size()); }
    int findClipIndex(const std::string& name) const;

    int clip = -1;                 // -1 = no motion (static pose)
    bool playing = false;
    bool loop = true;
    float speed = 1.0f;
    float intensity = 1.0f;        // procedural amplitude scale
    float blendSec = 0.35f;        // cross-fade when switching clips
    double t = 0.0;

    void setClip(int c);
    bool active() const { return clip >= 0 && clip < int(clips_.size()); }
    float duration() const { return active() ? clips_[size_t(clip)].duration : 0.0f; }
    // returns true when the sampled pose may have changed
    bool update(double dt);
    void sample(glm::mat3 R[kBodyJoints], glm::vec3& rootOffset) const;
    bool sampleClipAt(int clipIdx, double timeSec, glm::mat3 R[kBodyJoints], glm::vec3& rootOffset, float intensityScale = 1.0f,
                      int rangeStartFrame = -1, int rangeEndFrame = -1) const;
    bool sampleClipByName(const std::string& name, double timeSec, glm::mat3 R[kBodyJoints], glm::vec3& rootOffset,
                          float intensityScale = 1.0f, int rangeStartFrame = -1, int rangeEndFrame = -1) const;
    float clipDurationByName(const std::string& name, int rangeStartFrame = -1, int rangeEndFrame = -1) const;

private:
    void sampleClip(int c, double time, glm::mat3 R[kBodyJoints], glm::vec3& rootOffset) const;
    std::vector<MotionClip> clips_;
    int prevClip_ = -1;
    double prevT_ = 0.0;
    float blend_ = 1.0f;           // 0 -> previous clip, 1 -> current
};

// ---------------------------------------------------------------------------------------------------------------------------
// Generalized Blender/Unreal-style State Machine & Motion Graph Engine
// ---------------------------------------------------------------------------------------------------------------------------
enum class StateNodeKind : int { Clip = 0, Pose = 1, BlendSpace2D = 2 };
enum class BlendCurve : int { Smoothstep = 0, Linear = 1, EaseInOut = 2, Inertial = 3 };
enum class CondOp : int { None = 0, GT = 1, LT = 2, GE = 3, LE = 4, EQ = 5, Trigger = 6 };

const char* stateNodeKindName(StateNodeKind k);
const char* blendCurveName(BlendCurve c);
const char* condOpName(CondOp op);

struct BlendChild {
    std::string clipName;
    float x = 0.0f, y = 0.0f;
    float speed = 1.0f;
};

struct MotionGraphNode {
    int id = 0;
    std::string name;
    // Cluster/segment metadata (used when importing frame-range clusters such as MediaPipe video)
    int startFrame = 0, endFrame = 0, repFrame = 0, count = 0;
    float mapX = 0.5f, mapY = 0.5f;
    std::vector<int> frames;

    // Generalized state-machine attributes
    StateNodeKind kind = StateNodeKind::Clip;
    std::string clipName;          // empty -> uses primary mocap clip ("Dance (MediaPipe)") if startFrame..endFrame set
    int poseIndex = 2;             // for StateNodeKind::Pose
    float speed = 1.0f;
    float intensity = 1.0f;
    bool loop = true;
    bool mirror = false;
    BoneMask boneMask = BoneMask::FullBody;
    float canvasX = 120.0f, canvasY = 120.0f;   // 2D node-graph canvas coordinates (logical px)
    std::string paramX = "speed", paramY = "energy";
    std::vector<BlendChild> blendChildren;
};

struct MotionGraphEdge {
    int id = 0;
    int fromNode = 0, toNode = 0;
    int fromFrame = 0, toFrame = 0;
    float cost = 1.0f;
    int blendFrames = 8;
    std::string kind = "blend";

    // Generalized transition properties
    float blendSec = 0.30f;
    BlendCurve curve = BlendCurve::Smoothstep;
    bool hasExitTime = false;
    float exitTime = 0.90f;        // normalized 0..1 of source clip duration
    bool autoMatchEntry = true;    // searches target clip for closest quaternion pose at transition start
    std::string condParam;
    CondOp condOp = CondOp::None;
    float condValue = 0.5f;
    int priority = 0;
};

struct MotionParam {
    std::string name;
    float value = 0.0f;
    float minVal = 0.0f;
    float maxVal = 1.0f;
    bool isTrigger = false;
    bool fired = false;
};

struct MotionLayerState {
    bool enabled = false;
    std::string clipName = "Wave";
    BoneMask mask = BoneMask::UpperBody;
    float weight = 0.85f;
    float speed = 1.0f;
    double time = 0.0;
};

struct MotionAdjustments {
    float speedScale = 1.0f;
    float intensityScale = 1.0f;
    float armEnergy = 1.0f;
    float spineLeanDeg = 0.0f;
    float headStabilize = 0.35f;
    bool mirror = false;
    glm::vec3 jointOffsetDeg[kBodyJoints]{};

    void reset() {
        speedScale = 1.0f;
        intensityScale = 1.0f;
        armEnergy = 1.0f;
        spineLeanDeg = 0.0f;
        headStabilize = 0.35f;
        mirror = false;
        for (auto& v : jointOffsetDeg) v = glm::vec3(0.0f);
    }
    bool hasAnyOffset() const {
        if (std::abs(spineLeanDeg) > 1e-4f) return true;
        for (const auto& v : jointOffsetDeg)
            if (std::abs(v.x) > 1e-4f || std::abs(v.y) > 1e-4f || std::abs(v.z) > 1e-4f) return true;
        return false;
    }
};

class MotionGraphPlayer {
public:
    MotionGraphPlayer();
    void bindLibrary(MotionPlayer* lib) { library_ = lib; }
    bool loadGraph(const std::string& graphJsonPath, std::string& err);
    bool saveGraph(const std::string& graphJsonPath, std::string& err) const;
    void loadPreset(const std::string& presetName);
    const std::string& presetName() const { return presetName_; }

    bool loaded() const { return !nodes_.empty() && (!frames_.empty() || library_ != nullptr); }
    const std::string& name() const { return name_; }
    const std::vector<MotionGraphNode>& nodes() const { return nodes_; }
    const std::vector<MotionGraphEdge>& edges() const { return edges_; }
    std::vector<MotionGraphNode>& nodesMut() { return nodes_; }
    std::vector<MotionGraphEdge>& edgesMut() { return edges_; }

    int addNode(MotionGraphNode n);
    bool updateNode(int id, const MotionGraphNode& n);
    bool removeNode(int id);
    int addEdge(MotionGraphEdge e);
    bool updateEdge(int id, const MotionGraphEdge& e);
    bool removeEdge(int id);
    int nodeIndexById(int id) const;
    int edgeIndexById(int id) const;
    int findNodeByName(const std::string& name) const;
    int autoConnectByPoseMatch(float maxCost = 2.5f);

    void setParam(const std::string& name, float value, float minVal = 0.0f, float maxVal = 1.0f);
    void fireTrigger(const std::string& name);
    float getParam(const std::string& name, float def = 0.0f) const;
    std::vector<MotionParam>& paramsMut() { return params_; }
    const std::vector<MotionParam>& params() const { return params_; }

    MotionLayerState& upperLayer() { return upperLayer_; }
    const MotionLayerState& upperLayer() const { return upperLayer_; }
    MotionAdjustments& adjustments() { return adjustments_; }
    const MotionAdjustments& adjustments() const { return adjustments_; }

    int frameCount() const { return frameCount_; }
    float fps() const { return fps_; }
    int currentFrame() const { return curFrame_; }
    float currentNormalizedTime() const;
    double currentStateTime() const { return stateTime_; }
    int currentNode() const { return curNode_; }
    int targetNode() const { return targetNode_; }
    const std::vector<int>& plannedPath() const { return pathQueue_; }
    uint64_t revision() const { return revision_; }
    int frameNodeAt(int f) const {
        if (frameNode_.empty()) return nodes_.empty() ? 0 : nodes_.front().id;
        return frameNode_[size_t(std::clamp(f, 0, int(frameNode_.size()) - 1))];
    }

    // Request smooth shortest-cost Dijkstra transition to dstId, or immediate cross-fade jump
    void requestNode(int dstId);
    void jumpToNode(int dstId);
    bool update(double dt);
    void sample(glm::mat3 R[kBodyJoints], glm::vec3& rootOffset) const;

    bool playing = true;
    bool autoExplore = true;
    float speed = 1.0f;
    float intensity = 1.0f;
    int blendFrames = 10;

private:
    void computePath(int dstId);
    void startEdgeTransition(const MotionGraphEdge& e);
    void sampleNodeAtTime(int nodeIdx, double timeSec, glm::mat3 R[kBodyJoints], glm::vec3& rootOffset) const;
    float nodeDurationSec(int nodeIdx) const;
    double findBestEntryTime(int dstNodeIdx, const glm::mat3 curR[kBodyJoints], float& outCost) const;
    bool evalCondition(const MotionGraphEdge& e) const;

    MotionPlayer* library_ = nullptr;
    std::string presetName_ = "Locomotion & Dance";
    std::string name_ = "Generalized Motion Graph";
    std::string primaryClipName_ = "Dance (MediaPipe)";
    int frameCount_ = 0;
    float fps_ = 30.0f;
    std::vector<glm::mat3> frames_;     // optional primary mocap clip frames
    std::vector<glm::vec3> rootOffs_;
    std::vector<int> frameNode_;
    std::vector<MotionGraphNode> nodes_;
    std::vector<MotionGraphEdge> edges_;
    int nextNodeId_ = 1;
    int nextEdgeId_ = 1;

    std::vector<MotionParam> params_;
    MotionLayerState upperLayer_;
    MotionAdjustments adjustments_;

    int curFrame_ = 0;
    int curNode_ = 0;       // holds node ID
    int targetNode_ = -1;   // holds node ID
    double stateTime_ = 0.0;
    double dwellTime_ = 0.0;
    std::vector<int> pathQueue_;
    double frameAccum_ = 0.0;
    uint64_t revision_ = 1;

    // Cross-fade transition state (generalized)
    bool inBlend_ = false;
    glm::mat3 blendFromR_[kBodyJoints];
    glm::vec3 blendFromRoot_{0.0f};
    float blendDurSec_ = 0.30f;
    float blendElapsedSec_ = 0.0f;
    BlendCurve blendCurve_ = BlendCurve::Smoothstep;
};

}  // namespace fb
