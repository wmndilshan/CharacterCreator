#pragma once
// How accessories follow the avatar (ACCESSORIES_ARCHITECTURE.md, "Attachment"). No joint is added to the skeleton and no clip is
// changed; every binding is a pure function of the current pose (nothing accumulates between frames, so nothing drifts over time).
//
//   RigidBinding   - the whole part moves rigidly. Its frame origin is a body-surface anchor point carried by the avatar's own skin
//                    weights there (linear blend skinning of that one point), and its rotation is the same weights' blend of the joint
//                    rotations (normalised quaternion average). For a region driven by one joint (the head above the jaw, the hand) it
//                    is exactly that joint's motion. Where skin blends two joints (the distal forearm) the frame follows the anchor point
//                    exactly and turns by the weighted average rotation; the skin away from the anchor can move relative to it, and that
//                    relative motion is MEASURED (SurfaceTracker), not hidden.
//   Skinned        - each vertex carries the skin weights interpolated at its closest body point (as footwear straps do). Used for
//                    a strap that must wrap the wrist through wrist flexion. Deforms with the skin; no dynamics.
//   Simulated      - positions come from a dedicated constraint model (necklace chain), not from the pose.
//
// BodyRegion is a DeformableBodyCollider over a subset of body triangles (selected by dominant segment joint), used both to transfer
// weights and to measure clearance every frame against the skinned body with pose correctives.
#include "../avatar/SkeletalPose.h"
#include "../scene/DeformableBodyCollider.h"
#include <initializer_list>
#include <map>

namespace clo3d {

class BodyRegion {
public:
    bool build(const GarmentMesh& bind, const CharacterRig& rig, std::initializer_list<int> joints) { return build(bind, rig, std::vector<int>(joints)); }
    // Optional neighbourhood: only triangles with every vertex within `radius` of `centre` (bind space; radius <= 0: no limit). A smaller
    // collider is cheaper to refit each sub-step; the caller must show its accessory never reaches the boundary (necklace: measured).
    bool build(const GarmentMesh& bind, const CharacterRig& rig, const std::vector<int>& joints, const Vec3& centre = Vec3(0.0f), float radius = 0.0f) {
        std::vector<char> keep(bind.indices.size() / 3, 0);
        for (size_t t = 0; t < keep.size(); ++t) {
            bool in = true;
            for (int k = 0; k < 3 && in; ++k) {
                const int s = rig.vertexSegment[bind.indices[3 * t + k]];
                in = std::find(joints.begin(), joints.end(), s) != joints.end() && (radius <= 0.0f || glm::length(bind.vertices[bind.indices[3 * t + k]] - centre) <= radius);
            }
            keep[t] = in ? 1 : 0;
        }
        return collider_.build(bind, keep);
    }
    bool valid() const { return collider_.valid(); }
    void update(const std::vector<Vec3>& posedBodyVertices) { collider_.update(posedBodyVertices); }
    void setInterpolation(float alpha) { collider_.setInterpolation(alpha); }   // sub-steps: body at lerp(previous, current, alpha)
    BodyContact closest(const Vec3& p) const { return collider_.closest(p); }
    const DeformableBodyCollider& collider() const { return collider_; }

    // Skin weights interpolated at the closest point of this region.
    SkinInfluences transferWeights(const CharacterRig& rig, const Vec3& p) const {
        SkinInfluences s;
        const BodyContact c = collider_.closest(p);
        if (!c.found) return s;
        std::map<int, float> w;
        for (int k = 0; k < 3; ++k) {
            const SkinInfluences& src = rig.skin[collider_.triangleRenderVertex(c.triangle, k)];
            for (int a = 0; a < 4; ++a) if (src.weight[a] > 0.0f) w[src.joint[a]] += c.barycentric[k] * src.weight[a];
        }
        rig_detail::keepTopFour(w, s);
        return s;
    }

private:
    DeformableBodyCollider collider_;
};

inline glm::quat blendedRotation(const PoseEvaluation& eval, const SkinInfluences& w) {
    glm::quat ref = glm::quat_cast(glm::mat3(eval.global[w.joint[0]]));
    glm::quat sum(0.0f, 0.0f, 0.0f, 0.0f);
    for (int k = 0; k < 4; ++k) {
        if (w.weight[k] <= 0.0f) continue;
        glm::quat q = glm::quat_cast(glm::mat3(eval.global[w.joint[k]]));
        if (glm::dot(q, ref) < 0.0f) q = -q;
        sum = sum + q * w.weight[k];
    }
    return glm::length(sum) > 1e-8f ? glm::normalize(sum) : ref;
}

struct RigidBinding {
    Vec3 originBind{0.0f};
    SkinInfluences weights;
    // Surface anchoring (optional): the origin is the posed body's own surface point (render-vertex triangle + barycentric). The posed
    // body includes SMPL pose correctives, which move the face and wrist surface non-rigidly by up to a few millimetres even when the
    // driving joint barely turns (measured, ACCESSORIES_MOTION_MATRIX.md); LBS of the anchor point alone misses that. The rotation is
    // still the weights' blend of joint rotations. Without a posed body (or anchor) the origin is LBS of originBind.
    bool surfaceAnchored = false;
    std::array<uint32_t, 3> surfaceVertex{0, 0, 0};
    Vec3 surfaceWeight{1.0f, 0.0f, 0.0f};
    Vec3 surfaceOffset{0.0f};      // originBind - bind surface point

    void anchorToSurface(const BodyRegion& region, const GarmentMesh& bind) {
        const BodyContact c = region.closest(originBind);
        if (!c.found) return;
        for (int k = 0; k < 3; ++k) surfaceVertex[k] = region.collider().triangleRenderVertex(c.triangle, k);
        surfaceWeight = c.barycentric;
        surfaceOffset = originBind - (bind.vertices[surfaceVertex[0]] * surfaceWeight.x + bind.vertices[surfaceVertex[1]] * surfaceWeight.y +
                                      bind.vertices[surfaceVertex[2]] * surfaceWeight.z);
        surfaceAnchored = true;
    }

    // Support matching (optional, takes precedence): a rigid accessory resting on several skin points (spectacles: both nose pads and
    // both ear rests) is placed by the best-fit rigid transform of those points from the fitted to the posed body (least squares,
    // rotation extracted with the iterative method of Mueller et al. 2016, started from the joints' blended rotation). Its residual at
    // the supports is what no rigid frame can remove: the skin under them deforms non-rigidly (LBS blending, pose correctives).
    struct Support { std::array<uint32_t, 3> v{0, 0, 0}; Vec3 w{1.0f, 0.0f, 0.0f}; Vec3 bind{0.0f}; };
    std::vector<Support> supports;

    void addSupport(const BodyRegion& region, const GarmentMesh& bind, const Vec3& p) {
        const BodyContact c = region.closest(p);
        if (!c.found) return;
        Support s;
        for (int k = 0; k < 3; ++k) s.v[k] = region.collider().triangleRenderVertex(c.triangle, k);
        s.w = c.barycentric;
        s.bind = bind.vertices[s.v[0]] * s.w.x + bind.vertices[s.v[1]] * s.w.y + bind.vertices[s.v[2]] * s.w.z;
        supports.push_back(s);
    }

    static glm::quat extractRotation(const glm::mat3& A, glm::quat q, int iterations = 30) {
        for (int it = 0; it < iterations; ++it) {
            const glm::mat3 R = glm::mat3_cast(q);
            const Vec3 omega = (glm::cross(R[0], A[0]) + glm::cross(R[1], A[1]) + glm::cross(R[2], A[2])) /
                               (std::abs(glm::dot(R[0], A[0]) + glm::dot(R[1], A[1]) + glm::dot(R[2], A[2])) + 1e-9f);
            const float w = glm::length(omega);
            if (w < 1e-9f) break;
            q = glm::normalize(glm::angleAxis(w, omega / w) * q);
        }
        return q;
    }

    // Bind space -> posed world.
    Mat4 pose(const PoseEvaluation& eval, const std::vector<Vec3>* posedBody = nullptr) const {
        if (supports.size() >= 3 && posedBody) {
            const std::vector<Vec3>& b = *posedBody;
            Vec3 c0(0.0f), c(0.0f);
            std::vector<Vec3> posed(supports.size());
            for (size_t i = 0; i < supports.size(); ++i) {
                const Support& s = supports[i];
                posed[i] = b[s.v[0]] * s.w.x + b[s.v[1]] * s.w.y + b[s.v[2]] * s.w.z;
                c0 += s.bind; c += posed[i];
            }
            c0 /= static_cast<float>(supports.size()); c /= static_cast<float>(supports.size());
            glm::mat3 A(0.0f);   // sum (posed - c) (bind - c0)^T, column-major: A[col][row]
            for (size_t i = 0; i < supports.size(); ++i) {
                const Vec3 p = posed[i] - c, q = supports[i].bind - c0;
                for (int col = 0; col < 3; ++col) A[col] += p * q[col];
            }
            const glm::quat r = extractRotation(A, blendedRotation(eval, weights));
            return glm::translate(Mat4(1.0f), c) * glm::mat4_cast(r) * glm::translate(Mat4(1.0f), -c0);
        }
        const glm::quat q = blendedRotation(eval, weights);
        Vec3 o;
        if (surfaceAnchored && posedBody) {
            const std::vector<Vec3>& b = *posedBody;
            o = b[surfaceVertex[0]] * surfaceWeight.x + b[surfaceVertex[1]] * surfaceWeight.y + b[surfaceVertex[2]] * surfaceWeight.z + q * surfaceOffset;
        } else {
            o = skinPoint(eval, weights, originBind);
        }
        return glm::translate(Mat4(1.0f), o) * glm::mat4_cast(q) * glm::translate(Mat4(1.0f), -originBind);
    }
};

// A body-surface point (render-vertex triangle + barycentric) and the accessory point bound to it, both captured in the fitted state.
// error(): displacement of the accessory point relative to the body point, expressed in the accessory frame, against the fitted state.
// 0 means the accessory point keeps exactly its fitted relation to that patch of skin.
struct SurfaceTracker {
    std::array<uint32_t, 3> v{0, 0, 0};
    Vec3 w{1.0f, 0.0f, 0.0f};
    Vec3 accessoryBind{0.0f};
    Vec3 offsetBind{0.0f};        // accessory point - body point, fitted state
    std::string label;

    static SurfaceTracker make(const BodyRegion& region, const GarmentMesh& fittedBody, const Vec3& accessoryPoint, std::string label) {
        SurfaceTracker t;
        t.label = std::move(label);
        const BodyContact c = region.closest(accessoryPoint);
        for (int k = 0; k < 3; ++k) t.v[k] = region.collider().triangleRenderVertex(c.triangle, k);
        t.w = c.barycentric;
        t.accessoryBind = accessoryPoint;
        t.offsetBind = accessoryPoint - t.bodyPoint(fittedBody.vertices);
        return t;
    }
    Vec3 bodyPoint(const std::vector<Vec3>& body) const { return body[v[0]] * w.x + body[v[1]] * w.y + body[v[2]] * w.z; }
    // `frame`: the accessory's bind->posed transform for this pose (its rotation expresses the fitted offset in the posed frame).
    float error(const std::vector<Vec3>& posedBody, const Mat4& frame, const Mat4& fittedFrame) const {
        const Vec3 acc = Vec3(frame * Vec4(accessoryBind, 1.0f));
        const glm::mat3 R = glm::mat3(frame) * glm::transpose(glm::mat3(fittedFrame));
        const Vec3 expected = R * offsetBind;
        return glm::length((acc - bodyPoint(posedBody)) - expected);
    }
};

} // namespace clo3d
