#pragma once
// Built-in motion clips (Idle, Walk, Squat, Arms Up), authored as deterministic phase functions and BAKED into
// keyframed AnimationClips. Playback therefore uses exactly the same quaternion keyframe path as imported (BVH)
// clips. Concepts studied in the ZD_ECN reference (zd_ecn_motion/generator/actions.py): phase-based gait cycles,
// minimum-jerk easing (10s^3 - 15s^4 + 6s^5), contralateral arm swing and ground-contact correction. The joint
// angles and timings here are independent choices for the engine's T-pose bind skeleton.
//
// Rotation conventions (local, world-aligned frames; +X = character left, +Y up, +Z forward):
//   rotation about +X by +a: a downward bone swings backward (knee flexion), an upward bone leans forward.
//   left arm (rest along +X): rotate about Z by -a to lower it, about Y by -a to bring it forward.
//   right arm (rest along -X): mirrored signs.
#include "SkeletalPose.h"
#include <functional>
#include <string>

namespace clo3d {

inline float minimumJerk(float s) {
    s = std::clamp(s, 0.0f, 1.0f);
    return s * s * s * (10.0f + s * (-15.0f + 6.0f * s));
}

inline glm::quat axisAngle(float radians, const Vec3& axis) { return glm::angleAxis(radians, axis); }
inline glm::quat rotX(float a) { return axisAngle(a, Vec3(1, 0, 0)); }
inline glm::quat rotY(float a) { return axisAngle(a, Vec3(0, 1, 0)); }
inline glm::quat rotZ(float a) { return axisAngle(a, Vec3(0, 0, 1)); }

struct NamedClip {
    std::string name;
    AnimationClip clip;
    bool looping = true;
};

class ProceduralClipLibrary {
public:
    using PoseFunction = std::function<SkeletonPose(float)>;

    // Samples poseAt(t) on [0, duration] at `fps` and stores keyframes. If plantFeet, the root is offset vertically
    // so the lower ankle stays at its bind height (simple ground-contact correction, no horizontal foot locking).
    static AnimationClip bake(const std::array<Vec3, kSmplJointCount>& restJoints, float duration, float fps,
                              const PoseFunction& poseAt, bool plantFeet) {
        AnimationClip clip(duration);
        const int frames = std::max(2, static_cast<int>(std::round(duration * fps)));
        PoseEvaluation eval;
        const float restAnkle = std::min(restJoints[kLeftAnkle].y, restJoints[kRightAnkle].y);
        for (int f = 0; f <= frames; ++f) {
            const float t = duration * static_cast<float>(f) / static_cast<float>(frames);
            SkeletonPose pose = poseAt(t);
            if (plantFeet) {
                pose.rootOffset.y = 0.0f;
                evaluatePose(restJoints, pose, eval);
                const float ankle = std::min(eval.jointPositions[kLeftAnkle].y, eval.jointPositions[kRightAnkle].y);
                pose.rootOffset.y = restAnkle - ankle;
            }
            for (int j = 0; j < kSmplJointCount; ++j) {
                AnimationTransform key;
                key.rotation = pose.local[j];
                if (j == kPelvis) key.translation = pose.rootOffset;
                clip.channel(static_cast<size_t>(j)).addKeyframe(t, key);
            }
        }
        return clip;
    }

    static SkeletonPose idlePose(float t) {
        SkeletonPose p;
        const float breath = std::sin(2.0f * 3.14159265f * 0.25f * t);
        const float sway = std::sin(2.0f * 3.14159265f * 0.125f * t);
        p.local[kSpine1] = rotX(0.010f * breath) * rotZ(0.006f * sway);
        p.local[kSpine2] = rotX(0.012f * breath);
        p.local[kSpine3] = rotX(0.015f * breath);
        p.local[kNeck] = rotX(-0.010f * breath);
        p.local[kHead] = rotY(0.04f * sway);
        // Relaxed arms: lowered ~50 degrees from the T-pose with a slight elbow bend.
        p.local[kLeftShoulder] = rotZ(-0.85f - 0.02f * breath);
        p.local[kRightShoulder] = rotZ(0.85f + 0.02f * breath);
        p.local[kLeftElbow] = rotY(-0.15f);
        p.local[kRightElbow] = rotY(0.15f);
        return p;
    }

    static SkeletonPose walkPose(float t, float period) {
        SkeletonPose p;
        const float phase = 2.0f * 3.14159265f * t / period;
        const float s = std::sin(phase), c = std::cos(phase);
        // Legs: hip flexion/extension, knee flexion during swing (phase-shifted), ankle follow-through.
        const float leftSwing = std::max(0.0f, std::sin(phase + 1.2f));
        const float rightSwing = std::max(0.0f, std::sin(phase + 1.2f + 3.14159265f));
        p.local[kLeftHip] = rotX(-0.42f * s);
        p.local[kRightHip] = rotX(0.42f * s);
        p.local[kLeftKnee] = rotX(0.10f + 0.85f * leftSwing);
        p.local[kRightKnee] = rotX(0.10f + 0.85f * rightSwing);
        p.local[kLeftAnkle] = rotX(-0.10f - 0.25f * leftSwing + 0.12f * s);
        p.local[kRightAnkle] = rotX(-0.10f - 0.25f * rightSwing - 0.12f * s);
        // Pelvis yaw/roll and counter-rotating spine.
        p.local[kPelvis] = rotY(0.07f * s) * rotZ(0.03f * c);
        p.local[kSpine2] = rotY(-0.05f * s);
        p.local[kSpine3] = rotY(-0.04f * s) * rotX(0.03f);
        p.local[kHead] = rotY(0.03f * s);
        // Arms lowered from the T-pose, swinging opposite to the legs, with a phase-lagged elbow.
        const float armLag = std::sin(phase - 0.25f);
        p.local[kLeftShoulder] = rotX(0.32f * s) * rotZ(-1.00f);
        p.local[kRightShoulder] = rotX(-0.32f * s) * rotZ(1.00f);
        p.local[kLeftElbow] = rotY(-(0.25f + 0.15f * std::max(0.0f, armLag)));
        p.local[kRightElbow] = rotY(0.25f + 0.15f * std::max(0.0f, -armLag));
        return p;
    }

    static SkeletonPose squatPose(float t, float duration) {
        // Down (40%), hold (20%), up (40%) with minimum-jerk easing.
        const float u = t / duration;
        const float q = u < 0.4f ? minimumJerk(u / 0.4f) : (u < 0.6f ? 1.0f : minimumJerk((1.0f - u) / 0.4f));
        SkeletonPose p;
        const float lean = 0.40f * q, thigh = -1.25f * q, knee = 2.0f * q;
        p.local[kPelvis] = rotX(lean);
        p.local[kLeftHip] = rotX(thigh - lean);
        p.local[kRightHip] = rotX(thigh - lean);
        p.local[kLeftKnee] = rotX(knee);
        p.local[kRightKnee] = rotX(knee);
        // Keep the feet flat: the foot's global pitch (pelvis + hip + knee + ankle) returns to zero.
        p.local[kLeftAnkle] = rotX(-(knee + thigh));
        p.local[kRightAnkle] = rotX(-(knee + thigh));
        p.local[kSpine2] = rotX(0.10f * q);
        p.local[kNeck] = rotX(-0.35f * q);
        // Arms reach forward for balance.
        p.local[kLeftShoulder] = rotY(-1.25f * q) * rotZ(-0.25f * q);
        p.local[kRightShoulder] = rotY(1.25f * q) * rotZ(0.25f * q);
        return p;
    }

    static SkeletonPose armsUpPose(float t, float duration) {
        const float u = t / duration;
        const float q = u < 0.4f ? minimumJerk(u / 0.4f) : (u < 0.6f ? 1.0f : minimumJerk((1.0f - u) / 0.4f));
        SkeletonPose p;
        p.local[kLeftCollar] = rotZ(0.20f * q);
        p.local[kRightCollar] = rotZ(-0.20f * q);
        p.local[kLeftShoulder] = rotZ(1.05f * q);
        p.local[kRightShoulder] = rotZ(-1.05f * q);
        p.local[kLeftElbow] = rotY(-0.10f * q);
        p.local[kRightElbow] = rotY(0.10f * q);
        p.local[kSpine3] = rotX(-0.05f * q);
        return p;
    }

    // Static A-pose (arms lowered 45 deg from the T-pose): the garment fitting pose for set-in sleeves. 45 deg is the
    // lowest arm angle measured without upper-arm/torso self-intersection on SMPL (see
    // docs/engineering/SHOULDER_ARMPIT_DEFORMATION_ANALYSIS.md).
    static SkeletonPose aPose() {
        SkeletonPose p;
        p.local[kLeftShoulder] = rotZ(-0.785398f);
        p.local[kRightShoulder] = rotZ(0.785398f);
        return p;
    }

    // Static trouser fitting pose: both hips abducted by kTrouserFitAbduction (radians) from the bind pose, arms as in
    // the bind pose. In the SMPL bind pose the inner thighs touch from the crotch down to about 12 cm below it, which
    // leaves no room for the inseam fabric; 0.25 rad (14 deg) opens >= 16 mm (two cloth thicknesses) below y 0.75 (measured in JEANS_PATTERN_AND_FITTING.md).
    static constexpr float kTrouserFitAbduction = 0.25f;
    static SkeletonPose trouserFitPose() {
        SkeletonPose p;
        p.local[kLeftHip] = rotZ(kTrouserFitAbduction);
        p.local[kRightHip] = rotZ(-kTrouserFitAbduction);
        return p;
    }

    // Both: arms lowered and legs apart, for one garment with set-in sleeves and legs (a jumpsuit).
    static SkeletonPose aPoseTrouserFit() {
        SkeletonPose p = trouserFitPose();
        const SkeletonPose arms = aPose();
        p.local[kLeftShoulder] = arms.local[kLeftShoulder];
        p.local[kRightShoulder] = arms.local[kRightShoulder];
        return p;
    }

    // Built-in clips in MotionController::Clip order (index 4 is the static A-pose fitting pose, index 5 the trouser
    // fitting pose, index 6 both).
    static std::vector<NamedClip> buildDefault(const std::array<Vec3, kSmplJointCount>& restJoints) {
        constexpr float fps = 30.0f;
        constexpr float walkPeriod = 1.1f, squatDuration = 3.0f, armsDuration = 3.0f, idleDuration = 8.0f;
        std::vector<NamedClip> clips;
        clips.push_back({"Idle", bake(restJoints, idleDuration, fps, [](float t) { return idlePose(t); }, true), true});
        clips.push_back({"Walk", bake(restJoints, walkPeriod, fps, [](float t) { return walkPose(t, walkPeriod); }, true), true});
        clips.push_back({"Squat", bake(restJoints, squatDuration, fps, [](float t) { return squatPose(t, squatDuration); }, true), true});
        clips.push_back({"Arms Up", bake(restJoints, armsDuration, fps, [](float t) { return armsUpPose(t, armsDuration); }, true), true});
        clips.push_back({"A-Pose (fit)", bake(restJoints, 1.0f, 2.0f, [](float) { return aPose(); }, false), true});
        clips.push_back({"Legs apart (trouser fit)", bake(restJoints, 1.0f, 2.0f, [](float) { return trouserFitPose(); }, false), true});
        clips.push_back({"Arms lowered, legs apart (fit)", bake(restJoints, 1.0f, 2.0f, [](float) { return aPoseTrouserFit(); }, false), true});
        return clips;
    }
};

} // namespace clo3d
