#pragma once
// Shared building blocks for bodice garments fitted in the A-pose (blouse, saree blouse): the curved-plane bodice
// arrangement and the arm-cylinder sleeve arrangement of the set-in tee, and the closure filter that keeps only the
// sewing pairs at fastener positions (buttons, hooks) on an opening seam.
#include "../avatar/BodyLandmarks.h"
#include "../avatar/MotionController.h"
#include "../garment/SewnGarmentBuilder.h"
#include <algorithm>
#include <array>

namespace clo3d {

class BodiceArrangement {
public:
    // Curved planes in front of / behind the torso (as the set-in tee): z offset 5 cm, curving back toward the arms.
    static PanelArrangement front(const BodyLandmarks& L, float armpitX) {
        PanelArrangement a;
        const float armFront = L.armCenterZ + L.upperArmRadius + 0.05f;
        a.zCenter = L.torsoFrontZ + 0.05f;
        a.curveLimitX = armpitX;
        a.curvature = std::max(0.0f, (a.zCenter - armFront) / (armpitX * armpitX));
        return a;
    }
    static PanelArrangement back(const BodyLandmarks& L, float armpitX) {
        PanelArrangement a;
        const float armBack = L.armCenterZ - L.upperArmRadius - 0.05f;
        a.back = true;
        a.zCenter = L.torsoBackZ - 0.05f;
        a.curveLimitX = armpitX;
        a.curvature = std::max(0.0f, (armBack - a.zCenter) / (armpitX * armpitX));
        return a;
    }
    // Sleeve panel wrapped on a cylinder around the upper arm of the fitting pose (cap top at the shoulder joint).
    static PanelArrangement sleeve(const BodyLandmarks& L, const std::array<Vec3, kSmplJointCount>& poseJoints, int shoulder,
                                   int elbow, float side, float sleeveWidth, float capHeight) {
        PanelArrangement s;
        const Vec3 S = poseJoints[shoulder];
        const Vec3 axis = glm::normalize(poseJoints[elbow] - S);
        const Vec3 up = glm::normalize(Vec3(0, 1, 0) - axis * axis.y);
        const Vec3 frontDir = glm::normalize(Vec3(0, 0, 1) - axis * axis.z - up * up.z);
        const float radius = std::max(L.upperArmRadius + 0.025f, sleeveWidth / (2.0f * 3.14159265f));
        s.mapping = [=](const Vec2& q) {
            const float theta = side * q.x / radius;
            return S + axis * (capHeight - q.y) + radius * (std::cos(theta) * up + std::sin(theta) * frontDir);
        };
        s.outwardHint = [=](const Vec3& x) { const Vec3 d = x - S; return d - axis * glm::dot(d, axis); };
        return s;
    }

    // Keeps, on seam `seamIndex`, only the sewing pair nearest each fastener height (pattern y, flat mesh); every
    // other seam is untouched. Returns the pattern heights of the kept pairs (for fastener details).
    static std::vector<float> keepFastenerPairs(SewnGarment& sewn, uint32_t seamIndex, const std::vector<float>& heights) {
        std::vector<int> best(heights.size(), -1);
        std::vector<float> bestD(heights.size(), 1e9f);
        for (size_t k = 0; k < sewn.sewing.size(); ++k) {
            const SewingPair& sp = sewn.sewing[k];
            if (sp.seam != seamIndex) continue;
            const float y = sewn.flatMesh.vertices[sp.a].y;
            for (size_t i = 0; i < heights.size(); ++i)
                if (std::abs(y - heights[i]) < bestD[i]) { bestD[i] = std::abs(y - heights[i]); best[i] = static_cast<int>(k); }
        }
        std::vector<SewingPair> kept;
        for (size_t k = 0; k < sewn.sewing.size(); ++k) {
            const SewingPair& sp = sewn.sewing[k];
            if (sp.seam != seamIndex || std::find(best.begin(), best.end(), static_cast<int>(k)) != best.end()) kept.push_back(sp);
        }
        std::vector<float> y;
        for (int i : best) if (i >= 0) y.push_back(sewn.flatMesh.vertices[sewn.sewing[i].a].y);
        sewn.sewing = std::move(kept);
        return y;
    }
    static std::vector<float> evenHeights(float top, float bottom, int n) {
        std::vector<float> h;
        for (int i = 0; i < n; ++i) h.push_back(n > 1 ? top + (bottom - top) * static_cast<float>(i) / static_cast<float>(n - 1) : top);
        return h;
    }
};

} // namespace clo3d
