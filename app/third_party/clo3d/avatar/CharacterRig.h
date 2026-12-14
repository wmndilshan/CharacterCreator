#pragma once
// Character rig: SMPL-24 compatible skeleton + 4-influence linear-blend-skinning weights for a render mesh.
//
// Two construction paths:
//   * fromSegmentedMesh(): the mesh carries authored body-part face groups (the vendored CC0 Antonia OBJ uses the
//     Poser naming scheme: hip, lThigh, lShin, lShldr, lForeArm, ...). Joint centres are the centroids of the vertex
//     rings shared by adjacent body-part groups (e.g. the left knee is the centroid of the lThigh/lShin boundary),
//     and each vertex is rigidly bound to the joint that drives its own body part, then blended toward the joint
//     across each boundary ring with a smooth falloff whose radius scales with the ring (limb) radius.
//     This is data-driven from authored segmentation, not authored production skin weights.
//   * fromBoundingBox(): no segmentation available (arbitrary meshes, unit fixtures). A T-pose SMPL proportion
//     table is scaled to the mesh bounds and every vertex uses inverse-distance weights to its 4 nearest joints.
//
// Coordinate convention (engine frame): +Y up, +Z forward (the avatar faces +Z), +X is the character's LEFT.
// All rest joint orientations are identity (world aligned), i.e. the bind pose is the asset's T-pose; local joint
// rotations are therefore expressed in world-aligned parent frames, which is also the BVH convention.
//
// Joint order and parent table follow SMPL (and the ZD_ECN reference kinematics.py, studied as a reference only).
#include "../geometry/Mesh.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace clo3d {

constexpr int kSmplJointCount = 24;

enum SmplJoint : int {
    kPelvis = 0, kLeftHip, kRightHip, kSpine1, kLeftKnee, kRightKnee, kSpine2, kLeftAnkle, kRightAnkle,
    kSpine3, kLeftFoot, kRightFoot, kNeck, kLeftCollar, kRightCollar, kHead, kLeftShoulder, kRightShoulder,
    kLeftElbow, kRightElbow, kLeftWrist, kRightWrist, kLeftHand, kRightHand
};

inline constexpr std::array<int, kSmplJointCount> kSmplParents = {
    -1, 0, 0, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 9, 9, 12, 13, 14, 16, 17, 18, 19, 20, 21
};

inline constexpr std::array<const char*, kSmplJointCount> kSmplJointNames = {
    "Pelvis", "L_Hip", "R_Hip", "Spine1", "L_Knee", "R_Knee", "Spine2", "L_Ankle", "R_Ankle", "Spine3",
    "L_Foot", "R_Foot", "Neck", "L_Collar", "R_Collar", "Head", "L_Shoulder", "R_Shoulder",
    "L_Elbow", "R_Elbow", "L_Wrist", "R_Wrist", "L_Hand", "R_Hand"
};

struct SkinInfluences {
    std::array<uint8_t, 4> joint{0, 0, 0, 0};
    std::array<float, 4> weight{1.0f, 0.0f, 0.0f, 0.0f};
};

struct CharacterRig {
    // AuthoredSkin: skeleton and weights shipped with the model (SMPL joint regressor + LBS weights).
    enum class Source { None, AuthoredSkin, SegmentedAsset, BoundingBoxFallback };

    Source source = Source::None;
    std::array<Vec3, kSmplJointCount> restJoints{};     // bind-pose joint centres (world, metres)
    std::array<bool, kSmplJointCount> jointFromAsset{}; // true: derived from an authored group boundary
    std::vector<SkinInfluences> skin;                   // one entry per render-mesh vertex
    std::vector<int8_t> vertexSegment;                  // body-part joint of each vertex (-1: none)
    // Render-mesh triangles that belong to the outer body surface (false for eyes, tongue, mouth interior).
    // Used to derive a separate collision proxy; empty means "all triangles".
    std::vector<char> collisionTriangle;
    size_t verticesWithoutSegment = 0;
    // SMPL pose blend shapes ("posedirs"), layout [207][vertex][xyz], basis k = (joint - 1) * 9 + rowMajorIndex.
    // Empty when the asset provides none. Applied by MotionController before skinning:
    //   v_posed = v_bind + sum_k (R_j - I)[k] * poseDirs[k]   for joints j = 1..23 (local rotations).
    std::vector<float> poseDirs;
    bool hasPoseCorrectives() const { return poseDirs.size() == static_cast<size_t>(207) * skin.size() * 3; }

    bool valid() const { return source != Source::None && !skin.empty(); }
    float restHipHeight() const { return restJoints[kPelvis].y; }
};

namespace rig_detail {

// Poser/DAZ-style body-part names (as used by Antonia) -> SMPL joint whose rotation moves that part.
inline int segmentJointForGroup(const std::string& name, bool& collisionSurface) {
    collisionSurface = true;
    static const std::map<std::string, int> exact = {
        {"hip", kPelvis}, {"waist", kSpine1}, {"abdomen", kSpine2}, {"chest", kSpine3}, {"neck", kNeck},
        {"head", kHead}, {"lThigh", kLeftHip}, {"rThigh", kRightHip}, {"lShin", kLeftKnee}, {"rShin", kRightKnee},
        {"lFoot", kLeftAnkle}, {"rFoot", kRightAnkle}, {"lInstep", kLeftAnkle}, {"rInstep", kRightAnkle},
        {"lToe", kLeftFoot}, {"rToe", kRightFoot}, {"lBigToe1", kLeftFoot}, {"rBigToe1", kRightFoot},
        {"lBigToe2", kLeftFoot}, {"rBigToe2", kRightFoot}, {"lCollar", kLeftCollar}, {"rCollar", kRightCollar},
        {"lShldr", kLeftShoulder}, {"rShldr", kRightShoulder}, {"lForeArm", kLeftElbow}, {"rForeArm", kRightElbow},
        {"lHand", kLeftWrist}, {"rHand", kRightWrist},
    };
    if (auto it = exact.find(name); it != exact.end()) return it->second;
    // Interior / non-surface parts follow the head but are excluded from the collision proxy.
    if (name == "lEye" || name == "rEye" || name == "jawLower" || name == "jawUpper" ||
        name.rfind("tongue", 0) == 0) {
        collisionSurface = false;
        return kHead;
    }
    for (const char* finger : {"Thumb", "Index", "Mid", "Ring", "Pinky"}) {
        if (name.size() > 1 && name.find(finger) == 1) {
            if (name[0] == 'l') return kLeftHand;
            if (name[0] == 'r') return kRightHand;
        }
    }
    return -1;
}

inline Vec3 centroid(const std::vector<uint32_t>& ids, const std::vector<Vec3>& v) {
    Vec3 c(0.0f);
    for (uint32_t i : ids) c += v[i];
    return ids.empty() ? c : c / static_cast<float>(ids.size());
}

inline float smoothFalloff(float x) {          // 1 at x = 0, 0 at x >= 1, C1 continuous
    if (x >= 1.0f) return 0.0f;
    x = std::max(x, 0.0f);
    return 1.0f - x * x * (3.0f - 2.0f * x);
}

inline void keepTopFour(const std::map<int, float>& weights, SkinInfluences& out) {
    std::vector<std::pair<float, int>> ranked;
    for (auto& [j, w] : weights) if (w > 1e-6f) ranked.push_back({w, j});
    std::sort(ranked.begin(), ranked.end(), [](auto& a, auto& b) { return a.first > b.first || (a.first == b.first && a.second < b.second); });
    float total = 0.0f;
    for (size_t k = 0; k < 4; ++k) {
        if (k < ranked.size()) { out.joint[k] = static_cast<uint8_t>(ranked[k].second); out.weight[k] = ranked[k].first; total += ranked[k].first; }
        else { out.joint[k] = out.joint[0]; out.weight[k] = 0.0f; }
    }
    if (total <= 0.0f) { out.weight = {1.0f, 0.0f, 0.0f, 0.0f}; return; }
    for (float& w : out.weight) w /= total;
}

// T-pose proportions in units of standing height, pelvis-centred in X/Z. Matches the Antonia asset's measured
// joint layout to within a few centimetres and is used only when no segmentation is available.
inline std::array<Vec3, kSmplJointCount> tPoseProportions() {
    return {{
        {0.0f, 0.525f, -0.02f}, {0.064f, 0.497f, -0.02f}, {-0.064f, 0.497f, -0.02f}, {0.0f, 0.584f, -0.02f},
        {0.090f, 0.307f, -0.03f}, {-0.090f, 0.307f, -0.03f}, {0.0f, 0.637f, -0.02f}, {0.110f, 0.064f, -0.04f},
        {-0.110f, 0.064f, -0.04f}, {0.0f, 0.698f, -0.03f}, {0.122f, 0.012f, 0.05f}, {-0.122f, 0.012f, 0.05f},
        {0.0f, 0.856f, -0.03f}, {0.045f, 0.800f, -0.02f}, {-0.045f, 0.800f, -0.02f}, {0.0f, 0.880f, -0.02f},
        {0.137f, 0.804f, -0.03f}, {-0.137f, 0.804f, -0.03f}, {0.234f, 0.817f, -0.03f}, {-0.234f, 0.817f, -0.03f},
        {0.350f, 0.838f, -0.01f}, {-0.350f, 0.838f, -0.01f}, {0.400f, 0.868f, 0.04f}, {-0.400f, 0.868f, 0.04f},
    }};
}

} // namespace rig_detail

class CharacterRigBuilder {
public:
    // Builds a rig from authored body-part face groups. Returns a rig with source == None if the required groups
    // (hip, thighs, shins, feet, waist, abdomen, chest, neck, head, collars, upper arms, forearms, hands) are absent.
    static CharacterRig fromSegmentedMesh(const GarmentMesh& mesh, const std::vector<std::string>& groupNames,
                                          const std::vector<uint32_t>& triangleGroup) {
        CharacterRig rig;
        const size_t nv = mesh.vertices.size(), nt = mesh.indices.size() / 3;
        if (nv == 0 || triangleGroup.size() != nt) return rig;

        std::vector<int> groupJoint(groupNames.size(), -1);
        std::vector<char> groupSurface(groupNames.size(), 1);
        for (size_t g = 0; g < groupNames.size(); ++g) {
            bool surface = true;
            groupJoint[g] = rig_detail::segmentJointForGroup(groupNames[g], surface);
            groupSurface[g] = surface ? 1 : 0;
        }

        // Per-vertex body-part membership (count of incident triangles per segment joint).
        std::vector<std::map<int, int>> membership(nv);
        std::map<std::string, std::set<uint32_t>> groupVertices;
        rig.collisionTriangle.assign(nt, 1);
        for (size_t t = 0; t < nt; ++t) {
            const uint32_t g = triangleGroup[t];
            const int j = g < groupJoint.size() ? groupJoint[g] : -1;
            if (g < groupSurface.size() && !groupSurface[g]) rig.collisionTriangle[t] = 0;
            for (int k = 0; k < 3; ++k) {
                const uint32_t v = mesh.indices[3 * t + k];
                if (j >= 0) membership[v][j]++;
                if (g < groupNames.size()) groupVertices[groupNames[g]].insert(v);
            }
        }

        auto ring = [&](const std::string& a, const std::string& b) {
            std::vector<uint32_t> shared;
            auto ia = groupVertices.find(a), ib = groupVertices.find(b);
            if (ia == groupVertices.end() || ib == groupVertices.end()) return shared;
            std::set_intersection(ia->second.begin(), ia->second.end(), ib->second.begin(), ib->second.end(),
                                  std::back_inserter(shared));
            return shared;
        };

        // Boundary rings that define joint centres. Each joint is located where its own body part meets the parent's.
        struct RingDef { int joint; std::vector<std::pair<const char*, const char*>> pairs; };
        const std::vector<RingDef> ringDefs = {
            {kLeftHip, {{"hip", "lThigh"}}}, {kRightHip, {{"hip", "rThigh"}}},
            {kSpine1, {{"hip", "waist"}}}, {kSpine2, {{"waist", "abdomen"}}}, {kSpine3, {{"abdomen", "chest"}}},
            {kLeftKnee, {{"lThigh", "lShin"}}}, {kRightKnee, {{"rThigh", "rShin"}}},
            {kLeftAnkle, {{"lShin", "lFoot"}}}, {kRightAnkle, {{"rShin", "rFoot"}}},
            {kLeftFoot, {{"lInstep", "lToe"}}}, {kRightFoot, {{"rInstep", "rToe"}}},
            {kNeck, {{"chest", "neck"}}}, {kHead, {{"neck", "head"}}},
            {kLeftCollar, {{"chest", "lCollar"}}}, {kRightCollar, {{"chest", "rCollar"}}},
            {kLeftShoulder, {{"lCollar", "lShldr"}}}, {kRightShoulder, {{"rCollar", "rShldr"}}},
            {kLeftElbow, {{"lShldr", "lForeArm"}}}, {kRightElbow, {{"rShldr", "rForeArm"}}},
            {kLeftWrist, {{"lForeArm", "lHand"}}}, {kRightWrist, {{"rForeArm", "rHand"}}},
            {kLeftHand, {{"lHand", "lIndex1"}, {"lHand", "lMid1"}, {"lHand", "lRing1"}, {"lHand", "lPinky1"}}},
            {kRightHand, {{"rHand", "rIndex1"}, {"rHand", "rMid1"}, {"rHand", "rRing1"}, {"rHand", "rPinky1"}}},
        };

        // Blend rings: a boundary between two body parts with different driving joints. The blend radius scales
        // with the ring radius (limb thickness).
        struct BlendRing { int a, b; std::vector<uint32_t> vertices; float radius; };
        std::vector<BlendRing> blendRings;

        for (const auto& def : ringDefs) {
            std::vector<uint32_t> all;
            for (auto& [a, b] : def.pairs) { auto r = ring(a, b); all.insert(all.end(), r.begin(), r.end()); }
            if (all.empty()) return CharacterRig{};          // required authored boundary missing
            rig.restJoints[def.joint] = rig_detail::centroid(all, mesh.vertices);
            rig.jointFromAsset[def.joint] = true;
        }
        // The pelvis joint has no parent boundary: place it between the hip joints, a third of the way to Spine1
        // (SMPL places the pelvis root slightly above the hip joint line).
        const Vec3 hipMid = 0.5f * (rig.restJoints[kLeftHip] + rig.restJoints[kRightHip]);
        rig.restJoints[kPelvis] = hipMid + (rig.restJoints[kSpine1] - hipMid) / 3.0f;
        rig.jointFromAsset[kPelvis] = true;

        // Every pair of adjacent groups whose driving joints differ forms a blend ring.
        {
            std::map<std::pair<int, int>, std::set<uint32_t>> ringVerts;
            for (size_t v = 0; v < nv; ++v) {
                if (membership[v].size() < 2) continue;
                for (auto i = membership[v].begin(); i != membership[v].end(); ++i)
                    for (auto k = std::next(i); k != membership[v].end(); ++k)
                        ringVerts[{i->first, k->first}].insert(static_cast<uint32_t>(v));
            }
            for (auto& [key, verts] : ringVerts) {
                BlendRing br{key.first, key.second, std::vector<uint32_t>(verts.begin(), verts.end()), 0.0f};
                const Vec3 c = rig_detail::centroid(br.vertices, mesh.vertices);
                float meanR = 0.0f;
                for (uint32_t v : br.vertices) meanR += glm::length(mesh.vertices[v] - c);
                meanR /= static_cast<float>(br.vertices.size());
                br.radius = std::clamp(0.9f * meanR, 0.012f, 0.10f);
                blendRings.push_back(std::move(br));
            }
        }

        rig.skin.resize(nv);
        rig.vertexSegment.assign(nv, -1);
        for (size_t v = 0; v < nv; ++v) {
            if (membership[v].empty()) { rig.verticesWithoutSegment++; continue; }
            int primary = membership[v].begin()->first, best = -1;
            for (auto& [j, c] : membership[v]) if (c > best) { best = c; primary = j; }
            rig.vertexSegment[v] = static_cast<int8_t>(primary);
        }

        for (size_t v = 0; v < nv; ++v) {
            std::map<int, float> w;
            const int own = rig.vertexSegment[v];
            if (own < 0) {
                nearestJointWeights(mesh.vertices[v], rig.restJoints, rig.skin[v]);
                continue;
            }
            float transferred = 0.0f;
            for (const auto& br : blendRings) {
                if (br.a != own && br.b != own) continue;
                const int other = br.a == own ? br.b : br.a;
                float d2 = std::numeric_limits<float>::max();
                for (uint32_t r : br.vertices) {
                    const Vec3 d = mesh.vertices[v] - mesh.vertices[r];
                    d2 = std::min(d2, glm::dot(d, d));
                }
                const float share = 0.5f * rig_detail::smoothFalloff(std::sqrt(d2) / br.radius);
                if (share > 0.0f) { w[other] += share; transferred += share; }
            }
            if (transferred > 0.9f) {                 // short segments (fingers, neck) touched by several rings
                for (auto& [j, x] : w) x *= 0.9f / transferred;
                transferred = 0.9f;
            }
            w[own] += 1.0f - transferred;
            rig_detail::keepTopFour(w, rig.skin[v]);
        }
        rig.source = CharacterRig::Source::SegmentedAsset;
        return rig;
    }

    // Fallback for meshes without body-part groups: proportional T-pose skeleton fitted to the mesh bounds and
    // inverse-distance weights to the 4 nearest joints (the approach of the previous MotionController).
    static CharacterRig fromBoundingBox(const GarmentMesh& mesh) {
        CharacterRig rig;
        if (mesh.vertices.empty()) return rig;
        Vec3 lo(std::numeric_limits<float>::max()), hi(-std::numeric_limits<float>::max());
        for (const Vec3& p : mesh.vertices) { lo = glm::min(lo, p); hi = glm::max(hi, p); }
        const float height = std::max(hi.y - lo.y, 0.5f);
        const Vec3 base(0.5f * (lo.x + hi.x), lo.y, 0.5f * (lo.z + hi.z));
        const auto proportions = rig_detail::tPoseProportions();
        for (int j = 0; j < kSmplJointCount; ++j) rig.restJoints[j] = base + proportions[j] * height;
        rig.skin.resize(mesh.vertices.size());
        rig.vertexSegment.assign(mesh.vertices.size(), -1);
        for (size_t v = 0; v < mesh.vertices.size(); ++v) {
            nearestJointWeights(mesh.vertices[v], rig.restJoints, rig.skin[v]);
            rig.vertexSegment[v] = static_cast<int8_t>(rig.skin[v].joint[0]);
        }
        rig.source = CharacterRig::Source::BoundingBoxFallback;
        return rig;
    }

    static void nearestJointWeights(const Vec3& p, const std::array<Vec3, kSmplJointCount>& joints, SkinInfluences& out) {
        std::array<std::pair<float, int>, kSmplJointCount> ranked{};
        for (int j = 0; j < kSmplJointCount; ++j) { const Vec3 d = p - joints[j]; ranked[j] = {glm::dot(d, d), j}; }
        std::partial_sort(ranked.begin(), ranked.begin() + 4, ranked.end());
        float total = 0.0f;
        for (int k = 0; k < 4; ++k) {
            out.joint[k] = static_cast<uint8_t>(ranked[k].second);
            out.weight[k] = 1.0f / std::max(ranked[k].first, 0.0025f);
            total += out.weight[k];
        }
        for (float& w : out.weight) w /= total;
    }
};

} // namespace clo3d
