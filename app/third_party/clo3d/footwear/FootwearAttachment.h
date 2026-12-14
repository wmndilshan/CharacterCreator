#pragma once
// How rigid and hybrid footwear follows the avatar (FOOTWEAR_COLLISION_AND_ATTACHMENT.md). No dynamics: every vertex
// carries linear-blend-skinning influences on the avatar's joints and is evaluated from the current pose, so footwear
// is a pure function of the pose (deterministic, nothing accumulates between frames) and cannot drift.
//
// Binding modes, chosen per region and never mixed implicitly:
//   Segmented  - sole and shell: rigid heel seat on the Ankle joint, rigid toe segment on the Foot joint, with a flex zone between
//                them shaped by the avatar's own skin weights (FootMeasurements::foreWeight). A wholly rigid plate on the Ankle joint
//                would be crossed by the forefoot whenever the Foot joint bends (up to 60 degrees in the ZD_ECN clips). So the sole
//                is not one rigid plate: this skeleton forces a flexible sole, and that is the honest model for these clips.
//   SkinTransfer - straps, collars, tongues: the avatar's own weights at the closest body surface point, so they move
//                with the skin. These regions are the deformable part of a hybrid shoe.
//
// Pose correctives. SMPL's pose blend shapes move the foot's surface by up to about a centimetre when the ball joint bends (measured: the heel
// pad drops 10 mm at 48 degrees; the toes rise through a toe cap by 9 mm). Worn surfaces (footbed, upper, straps) carry the same displacement,
// interpolated from the closest body triangle, so they stay with the foot: the footbed behaves as a soft surface the foot presses into. The
// outsole and midsole do not, so the sole's bottom and outline stay rigid. Off without pose correctives on the avatar.
#include "../avatar/SkeletalPose.h"
#include "FootwearGeometry.h"
#include <map>

namespace clo3d {

// The foot posture a heeled product is built for, as a rotation composed onto whatever the clip plays: the Ankle plantarflexed and the Foot joint
// dorsiflexed back, so the forefoot stays near flat. Uses only joints the skeleton already has, and changes no clip or skeleton data. It is a
// geometric fit, not an anatomical or biomechanical claim (FOOTWEAR_FITTING_AND_AVATAR_LIMITATIONS.md).
struct FootwearPoseAdaptation {
    bool active = false;
    std::array<float, 2> angle{0.0f, 0.0f};   // radians, per foot (the template's feet differ slightly)
    std::array<glm::quat, kSmplJointCount> overlay() const {
        std::array<glm::quat, kSmplJointCount> q;
        q.fill(glm::quat(1.0f, 0.0f, 0.0f, 0.0f));
        if (!active) return q;
        const Vec3 x(1.0f, 0.0f, 0.0f);
        q[kLeftAnkle] = glm::angleAxis(angle[0], x);
        q[kRightAnkle] = glm::angleAxis(angle[1], x);
        q[kLeftFoot] = glm::angleAxis(-angle[0], x);
        q[kRightFoot] = glm::angleAxis(-angle[1], x);
        return q;
    }
    SkeletonPose compose(SkeletonPose pose) const {
        if (!active) return pose;
        const auto q = overlay();
        for (int j = 0; j < kSmplJointCount; ++j) pose.local[j] = pose.local[j] * q[j];
        return pose;
    }
};

struct FootwearPart {
    FootwearRegion region = FootwearRegion::Upper;
    GarmentMesh bind;                  // bind-pose world positions
    GarmentMesh posed;
    std::vector<SkinInfluences> skin;  // one per vertex
    struct CorrectiveSource { std::array<uint32_t, 3> v; Vec3 w; };
    std::vector<CorrectiveSource> corrective;   // empty: this region takes no pose corrective
    bool renderOnly() const { return footwearRegionRenderOnly(region); }
};

class FootwearAttachment {
public:
    static SkinInfluences segmented(const FootMeasurements& m, float zLocal) {
        const float fore = m.foreWeightAt(zLocal);
        SkinInfluences s;
        s.joint = {static_cast<uint8_t>(m.ankleJoint), static_cast<uint8_t>(m.footJoint), static_cast<uint8_t>(m.ankleJoint), static_cast<uint8_t>(m.ankleJoint)};
        s.weight = {1.0f - fore, fore, 0.0f, 0.0f};
        return s;
    }

    // Weights interpolated at the closest point of the leg surface.
    static SkinInfluences skinTransfer(const CharacterRig& rig, const FootSurfaceQuery& q, const Vec3& world) {
        SkinInfluences s;
        const BodyContact c = q.closest(world);
        if (!c.found) return s;
        std::map<int, float> w;
        const DeformableBodyCollider& col = q.collider();
        for (int k = 0; k < 3; ++k) {
            const SkinInfluences& src = rig.skin[col.triangleRenderVertex(c.triangle, k)];
            for (int a = 0; a < 4; ++a) if (src.weight[a] > 0.0f) w[src.joint[a]] += c.barycentric[k] * src.weight[a];
        }
        rig_detail::keepTopFour(w, s);
        return s;
    }

    static SkinInfluences mix(const SkinInfluences& a, const SkinInfluences& b, float t) {
        std::map<int, float> w;
        for (int k = 0; k < 4; ++k) {
            if (a.weight[k] > 0.0f) w[a.joint[k]] += a.weight[k] * (1.0f - t);
            if (b.weight[k] > 0.0f) w[b.joint[k]] += b.weight[k] * t;
        }
        SkinInfluences s;
        rig_detail::keepTopFour(w, s);
        return s;
    }

    // The body vertices' corrective displacement for the current pose (bind space), evaluated once per pose for the vertices footwear uses.
    struct CorrectiveField {
        std::vector<uint32_t> used;
        std::vector<Vec3> delta;       // indexed by body vertex
        bool valid = false;
        void bind(const std::vector<std::vector<FootwearPart::CorrectiveSource>*>& sources, size_t vertexCount) {
            std::vector<char> seen(vertexCount, 0);
            used.clear();
            for (const auto* s : sources)
                for (const FootwearPart::CorrectiveSource& c : *s)
                    for (uint32_t v : c.v) if (!seen[v]) { seen[v] = 1; used.push_back(v); }
            delta.assign(vertexCount, Vec3(0.0f));
        }
        void evaluate(const float* dirs, size_t vertexCount, const float* features) {
            for (uint32_t v : used) delta[v] = Vec3(0.0f);
            for (int k = 0; k < kSmplPoseFeatureCount; ++k) {
                const float f = features[k];
                if (f == 0.0f) continue;
                const float* basis = dirs + static_cast<size_t>(k) * vertexCount * 3;
                for (uint32_t v : used) {
                    const float* p = basis + static_cast<size_t>(v) * 3;
                    delta[v].x += f * p[0]; delta[v].y += f * p[1]; delta[v].z += f * p[2];
                }
            }
            valid = true;
        }
    };

    static void pose(const PoseEvaluation& eval, FootwearPart& part, const CorrectiveField* field = nullptr) {
        const size_t n = part.bind.vertices.size();
        part.posed.vertices.resize(n);
        const bool corrected = field && field->valid && part.corrective.size() == n;
        for (size_t i = 0; i < n; ++i) {
            Vec3 p = part.bind.vertices[i];
            if (corrected) {
                const FootwearPart::CorrectiveSource& s = part.corrective[i];
                p += field->delta[s.v[0]] * s.w.x + field->delta[s.v[1]] * s.w.y + field->delta[s.v[2]] * s.w.z;
            }
            part.posed.vertices[i] = skinPoint(eval, part.skin[i], p);
        }
        if (part.posed.indices.size() != part.bind.indices.size()) { part.posed.indices = part.bind.indices; part.posed.uvs = part.bind.uvs; }
        part.posed.computeNormals();
    }
};

} // namespace clo3d
