#pragma once

#include "../geometry/Mesh.h"
#include "ProceduralClips.h"
#include <limits>
#include <string>
#include <vector>

namespace clo3d {

// Desktop character motion layer: an SMPL-24 skeleton (CharacterRig), a library of keyframed clips (built-in
// procedural clips plus imported ones), playback with looping/speed, min-jerk crossfades between clips, and
// linear blend skinning of the render mesh. Pose evaluation always restarts from the bind pose, so results are a
// pure function of (clip, time, crossfade state) and are reproducible frame to frame.
class MotionController {
public:
    enum class Clip { Idle, Walk, Squat, ArmsUp };

    // Arbitrary mesh without body-part groups: proportional skeleton + nearest-joint weights.
    void initialize(const GarmentMesh& bindMesh) { initialize(bindMesh, CharacterRigBuilder::fromBoundingBox(bindMesh)); }

    void initialize(const GarmentMesh& bindMesh, CharacterRig rig) {
        rig_ = std::move(rig);
        if (!rig_.valid() || rig_.skin.size() != bindMesh.vertices.size()) rig_ = CharacterRigBuilder::fromBoundingBox(bindMesh);
        clips_ = ProceduralClipLibrary::buildDefault(rig_.restJoints);
        current_ = 0;
        player_.setClip(&clips_[current_].clip);
        player_.setLooping(clips_[current_].looping);
        player_.seek(0.0f);
        restPose_ = true;
        fade_ = {};
        initialized_ = true;
        markDirty();
    }

    // ---- clip library ---------------------------------------------------------------------------------------
    size_t clipCount() const { return clips_.size(); }
    const std::string& clipName(size_t i) const { return clips_.at(i).name; }
    const AnimationClip& clipData(size_t i) const { return clips_.at(i).clip; }
    int clipIndex() const { return current_; }

    // Adds (or replaces, by name) a clip and returns its index. Pointers held by the player stay valid because the
    // library is re-bound after insertion.
    int addClip(NamedClip clip) {
        for (size_t i = 0; i < clips_.size(); ++i) {
            if (clips_[i].name == clip.name) { clips_[i] = std::move(clip); rebindPlayers(); markDirty(); return static_cast<int>(i); }
        }
        clips_.push_back(std::move(clip));
        rebindPlayers();
        return static_cast<int>(clips_.size() - 1);
    }

    void setClip(Clip clip) { setClipIndex(static_cast<int>(clip)); }
    Clip clip() const { return current_ >= 0 && current_ < 4 ? static_cast<Clip>(current_) : Clip::Idle; }

    // Switches clip, restarting it at t = 0 and crossfading from the pose shown right now. Selecting the clip that
    // is already active is a no-op.
    void setClipIndex(int index) {
        if (!initialized_ || index < 0 || index >= static_cast<int>(clips_.size()) || index == current_) return;
        beginFade();
        current_ = index;
        player_.setClip(&clips_[current_].clip);
        player_.setLooping(clips_[current_].looping);
        player_.seek(0.0f);
        markDirty();
    }

    // ---- playback ------------------------------------------------------------------------------------------
    void setPlaying(bool playing) {
        if (playing && restPose_) { beginFade(); restPose_ = false; markDirty(); }
        player_.setPlaying(playing);
    }
    bool playing() const { return player_.playing(); }
    void setPlaybackSpeed(float speed) { player_.setSpeed(speed); }
    float playbackSpeed() const { return player_.speed(); }
    void setLooping(bool looping) { player_.setLooping(looping); }
    bool looping() const { return player_.looping(); }
    void seek(float timeSeconds) { player_.seek(timeSeconds); restPose_ = false; markDirty(); }
    float timeSeconds() const { return player_.timeSeconds(); }
    float clipDuration() const { return clips_.empty() ? 0.0f : clips_[current_].clip.durationSeconds(); }
    void setCrossfadeSeconds(float seconds) { crossfadeSeconds_ = std::max(0.0f, seconds); }
    float crossfadeSeconds() const { return crossfadeSeconds_; }
    bool inRestPose() const { return restPose_; }
    bool crossfading() const { return fade_.active; }

    // Pause and rewind the active clip (keeps showing its first frame).
    void stop() { player_.setPlaying(false); player_.seek(0.0f); fade_ = {}; restPose_ = false; markDirty(); }
    // Show a clip's first frame, paused, with no crossfade (used for fitting poses such as the A-pose).
    void holdClipPose(int index) {
        if (!initialized_ || index < 0 || index >= static_cast<int>(clips_.size())) return;
        current_ = index;
        player_.setClip(&clips_[current_].clip);
        player_.setLooping(clips_[current_].looping);
        player_.setPlaying(false);
        player_.seek(0.0f);
        fade_ = {};
        restPose_ = false;
        markDirty();
    }
    static constexpr int kAPoseClip = 4;
    static constexpr int kTrouserFitClip = 5;
    static constexpr int kAPoseTrouserFitClip = 6;

    // Return to the bind (T-)pose, the pose garments are fitted in.
    void resetToRestPose() { player_.setPlaying(false); player_.seek(0.0f); fade_ = {}; restPose_ = true; markDirty(); }

    void advance(float dt) {
        dt = std::clamp(dt, 0.0f, 0.1f);
        const float before = player_.timeSeconds();
        player_.advance(dt);
        if (fade_.active) {
            fade_.elapsed += dt;
            if (fade_.elapsed >= crossfadeSeconds_) fade_.active = false;
            markDirty();
        }
        if (player_.timeSeconds() != before) markDirty();
    }

    // ---- evaluation ----------------------------------------------------------------------------------------
    const CharacterRig& rig() const { return rig_; }
    uint64_t poseRevision() const { updatePose(); return revision_; }

    SkeletonPose currentPose() const {
        SkeletonPose target = clipPose();
        if (overlayActive_) for (int j = 0; j < kSmplJointCount; ++j) target.local[j] = target.local[j] * overlay_[j];
        return target;
    }

    // Optional local rotations composed onto every evaluated pose (off by default: poses are exactly the clip's). Clip data is not touched. Used by
    // footwear that needs the foot in a raised-heel posture.
    void setJointOverlay(const std::array<glm::quat, kSmplJointCount>& overlay) { overlay_ = overlay; overlayActive_ = true; markDirty(); }
    void clearJointOverlay() { if (overlayActive_) { overlayActive_ = false; markDirty(); } }
    bool jointOverlayActive() const { return overlayActive_; }
    const std::array<glm::quat, kSmplJointCount>& jointOverlay() const { return overlay_; }

    const PoseEvaluation& evaluation() const { updatePose(); return eval_; }

    // Skins the bind mesh into `output` (allocation-free once `output` has the right size) and recomputes smooth
    // area-weighted normals from the deformed surface.
    void deformMesh(const GarmentMesh& bindMesh, GarmentMesh& output) const {
        if (!initialized_) return;
        updatePose();
        if (output.indices.size() != bindMesh.indices.size()) output = bindMesh;
        output.vertices.resize(bindMesh.vertices.size());
        if (output.uvs.size() != bindMesh.uvs.size()) output.uvs = bindMesh.uvs;
        const bool weighted = rig_.skin.size() == bindMesh.vertices.size();
        // SMPL order: pose blend shapes are added in the bind pose, then the corrected bind mesh is skinned.
        const std::vector<Vec3>* source = &bindMesh.vertices;
        if (weighted && poseCorrectives_ && rig_.hasPoseCorrectives()) {
            std::array<float, kSmplPoseFeatureCount> features{};
            poseCorrectiveFeatures(currentPose(), features);
            applyPoseCorrectives(bindMesh.vertices, rig_.poseDirs, features, correctedBind_);
            source = &correctedBind_;
        }
        for (size_t i = 0; i < bindMesh.vertices.size(); ++i) {
            output.vertices[i] = weighted ? skinPoint(eval_, rig_.skin[i], (*source)[i]) : deformPoint(bindMesh.vertices[i]);
        }
        output.computeNormals();
    }

    // SMPL pose blend shapes (only when the rig carries them). On by default; off reproduces plain LBS.
    void setPoseCorrectives(bool enabled) { poseCorrectives_ = enabled; }
    bool poseCorrectives() const { return poseCorrectives_; }
    bool poseCorrectivesAvailable() const { return rig_.hasPoseCorrectives(); }

    // Skins an arbitrary bind-space point. With a vertex index the rig's weights are used; otherwise the point is
    // bound to its 4 nearest rest joints.
    Vec3 deformPoint(const Vec3& point, size_t vertexIndex = std::numeric_limits<size_t>::max()) const {
        if (!initialized_) return point;
        updatePose();
        if (vertexIndex < rig_.skin.size()) return skinPoint(eval_, rig_.skin[vertexIndex], point);
        SkinInfluences influences;
        CharacterRigBuilder::nearestJointWeights(point, rig_.restJoints, influences);
        return skinPoint(eval_, influences, point);
    }

private:
    struct Fade { bool active = false; float elapsed = 0.0f; SkeletonPose from; };

    // The clip (or rest) pose with any crossfade, without the overlay. A crossfade starts from this, so the overlay is composed exactly once.
    SkeletonPose clipPose() const {
        SkeletonPose target = restPose_ || clips_.empty() ? SkeletonPose{} : samplePose(clips_[current_].clip, player_.timeSeconds());
        if (fade_.active && crossfadeSeconds_ > 0.0f) {
            const float w = minimumJerk(fade_.elapsed / crossfadeSeconds_);
            return blendPoses(fade_.from, target, w);
        }
        return target;
    }

    void beginFade() {
        if (crossfadeSeconds_ <= 0.0f) { fade_ = {}; return; }
        fade_.from = clipPose();
        fade_.elapsed = 0.0f;
        fade_.active = true;
    }

    void rebindPlayers() {
        if (current_ >= static_cast<int>(clips_.size())) current_ = 0;
        const float t = player_.timeSeconds();
        player_.setClip(&clips_[current_].clip);
        player_.seek(t);
    }

    void markDirty() { poseDirty_ = true; }

    void updatePose() const {
        if (!poseDirty_) return;
        evaluatePose(rig_.restJoints, currentPose(), eval_);
        poseDirty_ = false;
        ++revision_;
    }

    CharacterRig rig_;
    std::vector<NamedClip> clips_;
    int current_ = 0;
    AnimationPlayer player_;
    Fade fade_;
    float crossfadeSeconds_ = 0.35f;
    bool restPose_ = true;
    bool initialized_ = false;
    mutable bool poseDirty_ = true;
    mutable uint64_t revision_ = 0;
    mutable PoseEvaluation eval_;
    mutable std::vector<Vec3> correctedBind_;
    bool poseCorrectives_ = true;
    std::array<glm::quat, kSmplJointCount> overlay_{};
    bool overlayActive_ = false;
};

} // namespace clo3d
