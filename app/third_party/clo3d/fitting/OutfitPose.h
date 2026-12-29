#pragma once
// Outfit fitting pose (phase 13; docs/engineering/PHASE_13_IMPLEMENTATION_REPORT.md, OUTFIT_DOCUMENT_ARCHITECTURE.md).
//
// What a garment's fit pose controls (audited): the body pose in which the garment is ARRANGED (its generator places
// the pre-fit panels around the body in that pose, e.g. sleeve cylinders around A-pose arms, trouser legs around
// abducted thighs) and in which its body collider is posed while it is FITTED. It does not change the flat pattern,
// the sewing, the materials or the solver settings, and nothing is stored in the body. The registered fitting poses
// are pure joint rotations from the bind pose (ProceduralClipLibrary, baked without a root offset):
//   bind         no joint rotated
//   a_pose       L_Shoulder, R_Shoulder lowered 45 deg (set-in sleeves: room under the arm)
//   trouser_fit  L_Hip, R_Hip abducted 0.25 rad (inseams: the SMPL thighs touch in the bind pose)
// Each pose is therefore a set of JOINT REQUIREMENTS: the rotations the garment needs to be arranged and fitted
// without the body closing over it. One simulation has one body pose, so an outfit is fitted in the OUTFIT POSE: the
// joint-wise union of its garments' requirements (a_pose + trouser_fit = shoulders lowered and hips abducted). Two
// garments requiring different rotations of the same joint are a genuine conflict (FIT_POSE_CONFLICT; not reachable
// with the registered poses, whose joint sets are disjoint).
// A garment whose own pose differs from the outfit pose is not refitted from scratch in a reinterpreted pose: its
// arrangement is TRANSFERRED to the outfit pose by the body's own skinning (each arranged vertex follows its four
// nearest body vertices: anchor displacement plus the anchors' blended skinning rotation, inverse-distance weighted),
// then it is fitted in the outfit pose like every other garment. Vertices whose anchors are bit-identical in both
// poses are left bit-identical (in practice the bind pose and a clip pose differ at float level everywhere, so the
// report also counts vertices displaced by more than 0.1 mm and 1 mm). The transfer is reported per garment (joints,
// displaced vertices, largest displacement): the
// garment's PREFERRED pose and the ACTUAL simulation pose are kept apart, never silently merged.
#include "../avatar/CharacterAsset.h"
#include "../avatar/MotionController.h"
#include "../avatar/ProceduralClips.h"
#include "AvatarGarments.h"
#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace clo3d::outfit {

struct FitPose {
    std::string name = "bind";      // bind | a_pose | trouser_fit | a_pose+trouser_fit
    int clip = -1;                  // registered MotionController clip when the pose is exactly one; -1: bind or composite
    bool composite = false;         // a union of two or more registered poses (held through a baked clip, poseClip())
    SkeletonPose pose;              // joint rotations (no root offset: the fitting poses are baked without one)
    std::vector<int> joints;        // joints rotated by the pose (its requirements)
    std::vector<int> sources;       // registered clips it is made of (empty: bind)
};

inline std::string registeredPoseName(int clip) {
    return clip == MotionController::kAPoseClip ? "a_pose" : clip == MotionController::kTrouserFitClip ? "trouser_fit"
         : clip == MotionController::kAPoseTrouserFitClip ? "a_pose+trouser_fit" : "bind";
}

inline bool isIdentity(const glm::quat& q) { return q.w == 1.0f && q.x == 0.0f && q.y == 0.0f && q.z == 0.0f; }

// The registered fitting pose of a clip index (-1 = bind).
inline FitPose registeredFitPose(int clip) {
    FitPose p;
    p.name = registeredPoseName(clip);
    if (clip == MotionController::kAPoseClip) p.pose = ProceduralClipLibrary::aPose();
    else if (clip == MotionController::kTrouserFitClip) p.pose = ProceduralClipLibrary::trouserFitPose();
    else if (clip == MotionController::kAPoseTrouserFitClip) p.pose = ProceduralClipLibrary::aPoseTrouserFit();
    else return p;
    p.clip = clip;
    p.sources = {clip};
    for (int j = 0; j < kSmplJointCount; ++j) if (!isIdentity(p.pose.local[j])) p.joints.push_back(j);
    return p;
}

struct PoseComposition {
    bool ok = false;
    FitPose pose;
    std::string errorMessage;       // FIT_POSE_CONFLICT detail
};

// Joint-wise union of fitting poses (one per garment; `owners` names the garments for messages). Poses with the same
// name are the same pose. A joint rotated differently by two poses is a conflict.
inline PoseComposition composeFitPoses(const std::vector<FitPose>& poses, const std::vector<std::string>& owners) {
    PoseComposition c;
    std::vector<size_t> distinct;   // first garment of each distinct non-bind pose, ordered by name (deterministic)
    for (size_t i = 0; i < poses.size(); ++i) {
        if (poses[i].joints.empty()) continue;
        bool seen = false;
        for (size_t d : distinct) seen = seen || poses[d].name == poses[i].name;
        if (!seen) distinct.push_back(i);
    }
    // A garment that needs both registered poses itself already covers the garments that need one of them.
    const auto both = std::find_if(distinct.begin(), distinct.end(), [&](size_t i) { return poses[i].clip == MotionController::kAPoseTrouserFitClip; });
    if (both != distinct.end()) {
        const size_t keep = *both;
        distinct.erase(std::remove_if(distinct.begin(), distinct.end(), [&](size_t i) {
            return poses[i].clip == MotionController::kAPoseClip || poses[i].clip == MotionController::kTrouserFitClip; }), distinct.end());
        if (distinct.size() == 1) { c.pose = poses[keep]; c.ok = true; return c; }
    }
    std::sort(distinct.begin(), distinct.end(), [&](size_t a, size_t b) { return poses[a].name < poses[b].name; });
    if (distinct.empty()) { c.ok = true; return c; }
    if (distinct.size() == 1) { c.pose = poses[distinct.front()]; c.ok = true; return c; }
    FitPose out;
    out.composite = true;
    out.name.clear();
    std::array<int, kSmplJointCount> owner;
    owner.fill(-1);
    for (size_t i : distinct) {
        const FitPose& r = poses[i];
        for (int j : r.joints) {
            if (owner[j] >= 0) {
                if (out.pose.local[j] == r.pose.local[j]) continue;
                c.errorMessage = "garments " + owners[static_cast<size_t>(owner[j])] + " (" + poses[static_cast<size_t>(owner[j])].name + ") and " + owners[i] +
                                 " (" + r.name + ") need different rotations of joint " + kSmplJointNames[j] + "; one simulation has one body pose";
                return c;
            }
            out.pose.local[j] = r.pose.local[j];
            owner[j] = static_cast<int>(i);
            out.joints.push_back(j);
        }
        out.name += (out.name.empty() ? "" : "+") + r.name;
        out.sources.insert(out.sources.end(), r.sources.begin(), r.sources.end());
    }
    std::sort(out.joints.begin(), out.joints.end());
    c.pose = out;
    c.ok = true;
    return c;
}

// Registered fitting poses by clip (-1 = bind).
inline PoseComposition composePoses(const std::vector<int>& clips, const std::vector<std::string>& owners) {
    std::vector<FitPose> poses;
    for (int k : clips) poses.push_back(registeredFitPose(k));
    return composeFitPoses(poses, owners);
}

// The clip that holds a composite pose (the registered poses' convention: static, baked without a root offset).
inline NamedClip compositePoseClip(const FitPose& p, const std::array<Vec3, kSmplJointCount>& restJoints) {
    const SkeletonPose pose = p.pose;
    return {"Outfit fit pose (" + p.name + ")", ProceduralClipLibrary::bake(restJoints, 1.0f, 2.0f, [pose](float) { return pose; }, false), true};
}

// Holds `p` on a controller (registered clip, composite clip or the bind pose).
inline void holdPose(MotionController& m, const FitPose& p, const std::array<Vec3, kSmplJointCount>& restJoints) {
    if (p.composite) m.holdClipPose(m.addClip(compositePoseClip(p, restJoints)));
    else if (p.clip >= 0) m.holdClipPose(p.clip);
    else m.resetToRestPose();
}

struct PoseTransfer {
    bool applied = false;
    std::string from, to;
    std::vector<std::string> joints;   // joints rotated by the outfit pose and not by the garment's own pose
    size_t vertices = 0, moved = 0;     // moved: any change (float-level skinning differences included)
    size_t movedOver01mm = 0, movedOver1mm = 0;
    float maxDisplacementMm = 0.0f, meanDisplacementMm = 0.0f;
};

// Transfers a garment's arranged (pre-fit) placed mesh from its own fitting pose to the outfit pose by the body's
// skinning. Deterministic (fixed neighbour order, no threading).
inline PoseTransfer transferArrangement(AvatarGarment& g, const CharacterAsset& body, const FitPose& from, const FitPose& to) {
    PoseTransfer t;
    t.from = from.name;
    t.to = to.name;
    for (int j : to.joints)
        if (std::find(from.joints.begin(), from.joints.end(), j) == from.joints.end()) t.joints.push_back(kSmplJointNames[j]);
    for (int j : from.joints)
        if (std::find(to.joints.begin(), to.joints.end(), j) == to.joints.end()) t.joints.push_back(std::string(kSmplJointNames[j]) + " (released)");
    MotionController mf, mt;
    mf.initialize(body.renderMesh, body.rig);
    mt.initialize(body.renderMesh, body.rig);
    holdPose(mf, from, body.rig.restJoints);
    holdPose(mt, to, body.rig.restJoints);
    GarmentMesh bf, bt;
    mf.deformMesh(body.renderMesh, bf);
    mt.deformMesh(body.renderMesh, bt);
    const PoseEvaluation ef = mf.evaluation(), et = mt.evaluation();
    // Body vertices of the outer surface only (the collision triangles; eyes / mouth interior excluded).
    std::vector<char> use(bf.vertices.size(), body.rig.collisionTriangle.empty() ? 1 : 0);
    if (!body.rig.collisionTriangle.empty())
        for (size_t tr = 0; tr < body.renderMesh.indices.size() / 3 && tr < body.rig.collisionTriangle.size(); ++tr)
            if (body.rig.collisionTriangle[tr]) for (int k = 0; k < 3; ++k) use[body.renderMesh.indices[3 * tr + k]] = 1;
    std::vector<uint32_t> cand;
    for (uint32_t v = 0; v < use.size(); ++v) if (use[v]) cand.push_back(v);
    auto blended = [&](const PoseEvaluation& e, uint32_t v) {
        glm::mat3 m(0.0f);
        const SkinInfluences& s = body.rig.skin[v];
        for (int k = 0; k < 4; ++k) if (s.weight[k] > 0.0f) m += s.weight[k] * glm::mat3(e.skinning[s.joint[k]]);
        return m;
    };
    auto& V = g.sewn.placedMesh.vertices;
    auto& N = g.sewn.placedMesh.normals;
    t.vertices = V.size();
    double sum = 0.0;
    for (size_t i = 0; i < V.size(); ++i) {
        const Vec3 x = V[i];
        uint32_t nb[4] = {0, 0, 0, 0};
        float nd[4] = {INFINITY, INFINITY, INFINITY, INFINITY};
        for (uint32_t v : cand) {
            const Vec3 d = bf.vertices[v] - x;
            const float q = glm::dot(d, d);
            if (q >= nd[3]) continue;
            int k = 3;
            while (k > 0 && q < nd[k - 1]) { nd[k] = nd[k - 1]; nb[k] = nb[k - 1]; --k; }
            nd[k] = q; nb[k] = v;
        }
        bool still = true;
        for (uint32_t v : nb) still = still && bf.vertices[v] == bt.vertices[v] && blended(ef, v) == blended(et, v);
        if (still) continue;   // anchors unmoved: the vertex stays bit-identical
        Vec3 xo(0.0f), no(0.0f);
        float wsum = 0.0f;
        const Vec3 n = i < N.size() ? N[i] : Vec3(0.0f);
        for (int k = 0; k < 4; ++k) {
            const uint32_t v = nb[k];
            const glm::mat3 R = blended(et, v) * glm::inverse(blended(ef, v));
            const float w = 1.0f / (std::sqrt(nd[k]) + 1e-4f);
            xo += w * (bt.vertices[v] + R * (x - bf.vertices[v]));
            no += w * (R * n);
            wsum += w;
        }
        xo /= wsum;
        V[i] = xo;
        if (i < N.size() && glm::length(no) > 1e-12f) N[i] = glm::normalize(no);
        const float dmm = 1000.0f * glm::length(xo - x);
        ++t.moved;
        t.movedOver01mm += dmm > 0.1f;
        t.movedOver1mm += dmm > 1.0f;
        sum += dmm;
        t.maxDisplacementMm = std::max(t.maxDisplacementMm, dmm);
    }
    t.meanDisplacementMm = t.moved ? static_cast<float>(sum / static_cast<double>(t.moved)) : 0.0f;
    t.applied = true;
    return t;
}

}   // namespace clo3d::outfit
