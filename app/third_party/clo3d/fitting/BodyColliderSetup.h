#pragma once
// Builds the cloth collision proxy for a character and labels it for overlap-aware collision
// (DeformableBodyCollider::configureOverlapParts): torso = pelvis, spine and collar segments; arms = shoulder (upper
// arm), elbow (forearm), wrist and hand segments. Vertices carrying more than 2% skin weight from the other part form
// the junction band and are never culled.
#include "../avatar/CharacterAsset.h"
#include "../scene/DeformableBodyCollider.h"

namespace clo3d {

inline int8_t bodyPartOfJoint(int joint) {
    switch (joint) {
        case kPelvis: case kSpine1: case kSpine2: case kSpine3: case kLeftCollar: case kRightCollar: return 1;
        case kLeftShoulder: case kLeftElbow: case kLeftWrist: case kLeftHand: return 2;
        case kRightShoulder: case kRightElbow: case kRightWrist: case kRightHand: return 3;
        default: return 0;
    }
}

// Region label of a body triangle for penetration reporting: 1 = shoulder/armpit (collar or upper-arm segment, or
// torso within 12 cm of a shoulder joint), 0 = elsewhere.
inline int shoulderArmpitRegion(const CharacterRig& rig, int segment, const Vec3& point, const Vec3& leftShoulder, const Vec3& rightShoulder) {
    (void)rig;
    if (segment == kLeftCollar || segment == kRightCollar || segment == kLeftShoulder || segment == kRightShoulder) return 1;
    if (bodyPartOfJoint(segment) == 1 && (glm::length(point - leftShoulder) < 0.12f || glm::length(point - rightShoulder) < 0.12f)) return 1;
    return 0;
}

inline bool buildBodyCollider(DeformableBodyCollider& collider, const CharacterAsset& body, bool overlapCulling,
                              float junctionWeight = 0.02f) {
    if (!collider.build(body.renderMesh, body.rig.collisionTriangle)) return false;
    if (!overlapCulling || body.rig.skin.size() != body.renderMesh.vertices.size()) return true;
    const auto& src = collider.sourceVertices();
    std::vector<int8_t> part(src.size(), 0);
    std::vector<char> junction(src.size(), 0);
    for (size_t i = 0; i < src.size(); ++i) {
        const SkinInfluences& s = body.rig.skin[src[i]];
        part[i] = bodyPartOfJoint(body.rig.vertexSegment[src[i]]);
        float foreign = 0.0f;
        for (int k = 0; k < 4; ++k) {
            const int8_t p = bodyPartOfJoint(s.joint[k]);
            if (part[i] != 0 && p != 0 && p != part[i]) foreign += s.weight[k];
        }
        junction[i] = foreign > junctionWeight ? 1 : 0;
    }
    collider.configureOverlapParts(part, junction);
    // Skinning segments as regions for the exterior hull's candidate test (no effect unless the hull is enabled).
    std::vector<int8_t> region(src.size(), 0);
    for (size_t i = 0; i < src.size(); ++i) region[i] = static_cast<int8_t>(std::max<int>(0, body.rig.vertexSegment[src[i]]));
    collider.setVertexRegions(region);
    return true;
}

} // namespace clo3d
