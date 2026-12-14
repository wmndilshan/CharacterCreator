#pragma once
// Semantic anchors measured on the avatar (ACCESSORIES_ARCHITECTURE.md, "Anchor availability"). Every landmark here is derived
// from the bind-pose body surface by an explicit, reproducible measurement (ray casts and plane sections); none is a hand-placed
// coordinate and none adds a joint. A landmark the mesh cannot support is reported as missing (valid = false) with a reason.
//
// The SMPL template's face is coarse (head edges about 1 cm): the nose, brow and ears exist as surface shape but there are no
// eyeballs, eyelids or separate ear cartilage. "Sellion" below means the deepest point of the measured midline profile between
// the nose tip and the brow on this mesh, not an anthropometric measurement of a real face.
#include "AccessoryBodyMeasure.h"
#include <string>

namespace clo3d {

struct HeadLandmarks {
    bool valid = false;
    std::string error;
    float midX = 0.0f;                 // sagittal plane used (the template is mirror symmetric about x = 0 to ~2 mm mean)
    Vec3 noseTip{0.0f}, sellion{0.0f}, brow{0.0f};
    std::vector<Vec2> profile;         // (y, front z) at x = midX, 1 mm steps, top down
    // Per side (0 left, 1 right): the ear's highest point that stands clear of the skull, and the skull's lateral surface just above it.
    std::array<Vec3, 2> earTop{};
    std::array<float, 2> skullHalfWidthAboveEar{};
    float crownY = 0.0f;
    float circumference = 0.0f;        // hull perimeter of the horizontal head section at brow height (where a tape measure runs)
    float circumferenceY = 0.0f;

    // Front surface z at x = midX (ray from the front). -inf if the ray misses.
    static float frontZ(const GarmentMesh& m, const std::vector<char>& mask, float x, float y) {
        const RayHit h = rayCast(m.vertices, m.indices, mask, Vec3(x, y, 1.0f), Vec3(0.0f, 0.0f, -1.0f));
        return h.hit ? h.point.z : -1e9f;
    }
    // Lateral surface |x| at (y, z) on one side (sign +1 left, -1 right). 0 if the ray misses.
    static float lateralX(const GarmentMesh& m, const std::vector<char>& mask, float sign, float y, float z) {
        const RayHit h = rayCast(m.vertices, m.indices, mask, Vec3(sign * 0.5f, y, z), Vec3(-sign, 0.0f, 0.0f));
        return h.hit ? std::abs(h.point.x) : 0.0f;
    }

    static HeadLandmarks measure(const GarmentMesh& bind, const CharacterRig& rig) {
        HeadLandmarks L;
        if (!rig.valid() || rig.vertexSegment.size() != bind.vertices.size()) { L.error = "rig has no per-vertex segments"; return L; }
        const std::vector<char> mask = segmentTriangleMask(bind, rig, {kHead, kNeck});
        const Vec3 head = rig.restJoints[kHead];
        float top = -1e9f;
        for (size_t i = 0; i < bind.vertices.size(); ++i) if (rig.vertexSegment[i] == kHead) top = std::max(top, bind.vertices[i].y);
        L.crownY = top;
        // Midline profile.
        float bestTip = -1e9f;
        for (float y = top - 0.002f; y >= head.y; y -= 0.001f) {
            const float z = frontZ(bind, mask, L.midX, y);
            if (z < -1e8f) continue;
            L.profile.push_back(Vec2(y, z));
            if (y < head.y + 0.11f && z > bestTip) { bestTip = z; L.noseTip = Vec3(L.midX, y, z); }
        }
        if (bestTip < -1e8f) { L.error = "no front surface on the head midline"; return L; }
        // Sellion. Measured on this template (ACCESSORIES_ARCHITECTURE.md): the midline profile has no real nasal-root concavity; above
        // the nasal dorsum it flattens into a plateau and the brow stands only ~0.3 mm proud of it, so "deepest point" is ill-defined.
        // The sellion is therefore the first height above the nose tip (going up, >= 1 cm) where the dorsum's slope flattens to
        // |dz/dy| < 0.15, i.e. where the nose meets the forehead. Brow: most forward point 0-3 cm above the sellion.
        float deepest = 1e9f;
        for (size_t i = 1; i < L.profile.size(); ++i) {
            const Vec2& upper = L.profile[i - 1];   // profile runs top down
            const Vec2& lower = L.profile[i];
            if (lower.x < L.noseTip.y + 0.01f || lower.x > L.noseTip.y + 0.06f) continue;
            const float slope = (upper.y - lower.y) / std::max(upper.x - lower.x, 1e-6f);
            if (std::abs(slope) < 0.15f) { L.sellion = Vec3(L.midX, lower.x, lower.y); deepest = lower.y; }   // keeps the lowest such height
        }
        float browZ = -1e9f;
        for (const Vec2& p : L.profile)
            if (p.x > L.sellion.y && p.x < L.sellion.y + 0.03f && p.y > browZ) { browZ = p.y; L.brow = Vec3(L.midX, p.x, p.y); }
        if (deepest > 1e8f || browZ < -1e8f) { L.error = "no nose bridge found on the midline profile"; return L; }
        // Ears: lateral surface over the ear zone (z in [-0.05, 0.04]) per 1 mm of height. The skull reference is the widest point
        // 1.5-3 cm above the sellion over the same z range; the ear top is the highest height whose surface stands > 4 mm proud of it.
        for (int side = 0; side < 2; ++side) {
            const float sign = side == 0 ? 1.0f : -1.0f;
            auto maxLateral = [&](float y, float& atZ) {
                float best = 0.0f;
                for (float z = -0.05f; z <= 0.04f; z += 0.002f) { const float x = lateralX(bind, mask, sign, y, z); if (x > best) { best = x; atZ = z; } }
                return best;
            };
            float skull = 0.0f, zz = 0.0f;
            for (float y = L.sellion.y + 0.015f; y <= L.sellion.y + 0.03f; y += 0.002f) skull = std::max(skull, maxLateral(y, zz));
            bool found = false;
            for (float y = L.sellion.y + 0.015f; y >= L.sellion.y - 0.06f; y -= 0.001f) {
                float z = 0.0f;
                const float x = maxLateral(y, z);
                if (x > skull + 0.004f) { L.earTop[side] = Vec3(sign * x, y, z); found = true; break; }
            }
            if (!found) { L.error = std::string("no ear protrusion found on the ") + (side == 0 ? "left" : "right"); return L; }
            float z = 0.0f;
            L.skullHalfWidthAboveEar[side] = maxLateral(L.earTop[side].y + 0.006f, z);
        }
        // Circumference at brow height (horizontal plane; head and neck triangles).
        L.circumferenceY = L.brow.y;
        const PlaneSection s = sectionSurface(bind.vertices, bind.indices, Vec3(0.0f, L.brow.y, head.z), Vec3(0, 1, 0), 0.3f, segmentTriangleMask(bind, rig, {kHead}));
        for (const SectionLoop& loop : s.loops) L.circumference = std::max(L.circumference, loop.hullPerimeter);
        L.valid = true;
        return L;
    }
};

} // namespace clo3d
