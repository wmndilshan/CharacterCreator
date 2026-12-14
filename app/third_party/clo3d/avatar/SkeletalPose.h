#pragma once
// Skeleton pose representation, forward kinematics, pose blending and linear blend skinning for CharacterRig.
//
// A pose stores, per joint, a LOCAL rotation relative to the bind pose (bind orientations are identity, see
// CharacterRig.h) and a root translation offset. Forward kinematics composes
//     G_j = G_parent(j) * T(rest_j - rest_parent(j)) * R_j          (root: T(rest_0 + rootOffset) * R_0)
// and the skinning matrix is S_j = G_j * inverse(B_j) with B_j = T(rest_j). Every evaluation starts from the bind
// pose, so nothing accumulates across frames: the result depends only on the pose passed in.
#include "CharacterRig.h"
#include "Animation.h"
#include <glm/gtc/quaternion.hpp>

namespace clo3d {

struct SkeletonPose {
    std::array<glm::quat, kSmplJointCount> local;
    Vec3 rootOffset{0.0f};

    SkeletonPose() { local.fill(glm::quat(1.0f, 0.0f, 0.0f, 0.0f)); }
};

// Per-joint shortest-path slerp of rotations and linear interpolation of the root offset.
inline SkeletonPose blendPoses(const SkeletonPose& a, const SkeletonPose& b, float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    SkeletonPose out;
    for (int j = 0; j < kSmplJointCount; ++j) {
        glm::quat qb = b.local[j];
        if (glm::dot(a.local[j], qb) < 0.0f) qb = -qb;
        out.local[j] = glm::normalize(glm::slerp(a.local[j], qb, t));
    }
    out.rootOffset = glm::mix(a.rootOffset, b.rootOffset, t);
    return out;
}

struct PoseEvaluation {
    std::array<Mat4, kSmplJointCount> global{};
    std::array<Mat4, kSmplJointCount> skinning{};
    std::array<Vec3, kSmplJointCount> jointPositions{};
};

inline void evaluatePose(const std::array<Vec3, kSmplJointCount>& restJoints, const SkeletonPose& pose,
                         PoseEvaluation& out) {
    for (int j = 0; j < kSmplJointCount; ++j) {
        const int parent = kSmplParents[j];
        const Mat4 rotation = glm::mat4_cast(glm::normalize(pose.local[j]));
        if (parent < 0) {
            out.global[j] = glm::translate(Mat4(1.0f), restJoints[j] + pose.rootOffset) * rotation;
        } else {
            out.global[j] = out.global[parent] * glm::translate(Mat4(1.0f), restJoints[j] - restJoints[parent]) * rotation;
        }
        out.skinning[j] = out.global[j] * glm::translate(Mat4(1.0f), -restJoints[j]);
        out.jointPositions[j] = Vec3(out.global[j][3]);
    }
}

inline Vec3 skinPoint(const PoseEvaluation& eval, const SkinInfluences& influences, const Vec3& p) {
    const Vec4 h(p, 1.0f);
    Vec3 out(0.0f);
    for (int k = 0; k < 4; ++k) {
        const float w = influences.weight[k];
        if (w <= 0.0f) continue;
        out += w * Vec3(eval.skinning[influences.joint[k]] * h);
    }
    return out;
}

// SMPL pose-blend-shape features: for joints j = 1..23, the row-major entries of (R_j - I), where R_j is the local
// joint rotation relative to the identity-oriented bind pose (feature index (j - 1) * 9 + 3 * row + col). This is the
// ordering used by ZD_ECN's smpl_pose_kinematics.comp and its numpy tools ((rot[:, 1:] - I).reshape(n, -1)).
// The root (joint 0) does not contribute.
constexpr int kSmplPoseFeatureCount = 207;

inline void poseCorrectiveFeatures(const SkeletonPose& pose, std::array<float, kSmplPoseFeatureCount>& out) {
    for (int j = 1; j < kSmplJointCount; ++j) {
        const glm::mat3 R = glm::mat3_cast(glm::normalize(pose.local[j]));   // glm is column-major: R[col][row]
        for (int row = 0; row < 3; ++row)
            for (int col = 0; col < 3; ++col)
                out[(j - 1) * 9 + row * 3 + col] = R[col][row] - (row == col ? 1.0f : 0.0f);
    }
}

// v_posed = v_bind + sum_k features[k] * poseDirs[k][v]  (poseDirs layout [207][vertex][xyz]).
inline void applyPoseCorrectives(const std::vector<Vec3>& bind, const std::vector<float>& poseDirs,
                                 const std::array<float, kSmplPoseFeatureCount>& features, std::vector<Vec3>& out) {
    out = bind;
    const size_t nv = bind.size();
    for (int k = 0; k < kSmplPoseFeatureCount; ++k) {
        const float f = features[k];
        if (f == 0.0f) continue;
        const float* dirs = poseDirs.data() + static_cast<size_t>(k) * nv * 3;
        for (size_t v = 0; v < nv; ++v) {
            out[v].x += f * dirs[3 * v];
            out[v].y += f * dirs[3 * v + 1];
            out[v].z += f * dirs[3 * v + 2];
        }
    }
}

// Converts a keyframed clip (channel j = joint j rotation; channel 0 translation = root offset) into a pose.
inline SkeletonPose samplePose(const AnimationClip& clip, float timeSeconds) {
    SkeletonPose pose;
    for (int j = 0; j < kSmplJointCount; ++j) {
        const AnimationChannel* channel = clip.channel(static_cast<size_t>(j));
        if (!channel || channel->keyframes().empty()) continue;
        const AnimationTransform t = channel->evaluate(timeSeconds);
        pose.local[j] = t.rotation;
        if (j == kPelvis) pose.rootOffset = t.translation;
    }
    return pose;
}

} // namespace clo3d
