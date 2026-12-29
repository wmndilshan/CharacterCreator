#pragma once
// Body landmarks and simple girth measurements derived from a rigged bind-pose mesh. Used to size garment patterns
// and to arrange panels around the avatar before simulation (the "arrangement" step of garment CAD tools).
#include "CharacterRig.h"

namespace clo3d {

// Perimeter of the 2D convex hull (Andrew's monotone chain): what a tape measure around the points would read.
inline float convexHullPerimeter(std::vector<Vec2> pts) {
    if (pts.size() < 3) return 0.0f;
    std::sort(pts.begin(), pts.end(), [](const Vec2& a, const Vec2& b) { return a.x < b.x || (a.x == b.x && a.y < b.y); });
    auto cross = [](const Vec2& o, const Vec2& a, const Vec2& b) { return (a.x - o.x) * (b.y - o.y) - (a.y - o.y) * (b.x - o.x); };
    std::vector<Vec2> hull(2 * pts.size());
    size_t k = 0;
    for (size_t i = 0; i < pts.size(); ++i) { while (k >= 2 && cross(hull[k - 2], hull[k - 1], pts[i]) <= 0.0f) --k; hull[k++] = pts[i]; }
    for (size_t i = pts.size() - 1, t = k + 1; i-- > 0;) { while (k >= t && cross(hull[k - 2], hull[k - 1], pts[i]) <= 0.0f) --k; hull[k++] = pts[i]; }
    hull.resize(k - 1);
    float perimeter = 0.0f;
    for (size_t i = 0; i < hull.size(); ++i) perimeter += glm::length(hull[(i + 1) % hull.size()] - hull[i]);
    return perimeter;
}

// Horizontal body cross-sections sampled every `step` metres downward from `topY`: convex-hull girth (what a tape
// measure reads), section centre and half-extents. Linear interpolation between samples.
struct GirthProfile {
    float topY = 0.0f, step = 0.01f;
    std::vector<float> girth, cx, cz, halfX, halfZ;
    bool empty() const { return girth.empty(); }
    float bottomY() const { return topY - step * static_cast<float>(girth.empty() ? 0 : girth.size() - 1); }
    float sample(const std::vector<float>& v, float y) const {
        if (v.empty()) return 0.0f;
        const float f = std::clamp((topY - y) / step, 0.0f, static_cast<float>(v.size() - 1));
        const size_t i = std::min(static_cast<size_t>(f), v.size() - 1), j = std::min(i + 1, v.size() - 1);
        return v[i] + (v[j] - v[i]) * (f - static_cast<float>(i));
    }
    float girthAt(float y) const { return sample(girth, y); }
    // Max girth over [y1, y0] (y0 > y1): the tape measure at the fullest point of a band.
    float maxGirth(float y0, float y1) const {
        float m = 0.0f;
        for (float y = y0; y >= y1 - 1e-6f; y -= step * 0.5f) m = std::max(m, girthAt(y));
        return m;
    }
};

struct BodyLandmarks {
    bool valid = false;
    float neckBaseY = 0.0f;
    Vec3 leftShoulder{0.0f}, leftElbow{0.0f}, leftWrist{0.0f}, pelvis{0.0f}, leftHip{0.0f}, spine1{0.0f};
    float chestHalfWidth = 0.0f;    // max |x| of chest/abdomen vertices
    float hipHalfWidth = 0.0f;      // max |x| of pelvis/upper-thigh vertices
    float torsoFrontZ = 0.0f;       // max z of torso vertices
    float torsoBackZ = 0.0f;        // min z of torso and upper-thigh vertices
    float upperArmRadius = 0.0f;    // mean distance of upper-arm vertices to the shoulder-elbow axis
    float armCenterZ = 0.0f;
    float torsoHalfWidthAtArmpit = 0.0f;  // max |x| of chest/abdomen vertices 12-22 cm below the shoulder joint
    float chestCircumference = 0.0f;      // convex-hull perimeter (xz) of those vertices: a tape-measure girth
    float waistBandY = 0.0f;              // skirt waistband line: 3 cm below Spine1
    float waistGirth = 0.0f;              // hull perimeter of the pelvis/waist/thigh section at waistBandY
    float waistHalfWidth = 0.0f, waistFrontZ = 0.0f, waistBackZ = 0.0f;
    float hipGirth = 0.0f;                // max section girth 0-25 cm below the waistband
    // Lower body (trousers): crotch height = lowest pelvis vertex within 2.5 cm of the mid-plane; trunk sections
    // (pelvis, spine, collars, thighs) from 30 cm above the waistband down to the crotch; left-leg sections (x > 0,
    // thigh/shin/foot segments) from the crotch to 3 cm above the floor. The body is left/right symmetric (SMPL
    // template), so the left leg is used for both legs.
    float crotchY = 0.0f;
    GirthProfile trunk, leftLeg;
    float naturalWaistY = 0.0f, naturalWaistGirth = 0.0f;   // minimum trunk girth between waistband and chest
    // Sagittal midline (2026-11-10, briefs; BRIEFS_IMPLEMENTATION_AND_VALIDATION.md): the exact section of the trunk
    // surface (pelvis, spine, hip segments) by the plane x = 0, sampled every midStep metres downward from midTopY to the
    // crotch. midFrontZ / midBackZ: largest / smallest z of the section at that height (the front and back midline). Added
    // fields only; nothing else reads them.
    float midTopY = 0.0f, midStep = 0.005f;
    std::vector<float> midFrontZ, midBackZ;
    // Fullest point of the chest on the wearer's left (x > 0), the point bust darts turn round (phase 19). Added field only.
    Vec3 bustPoint{0.0f};
    float midlineFrontZ(float y) const { return sampleMid(midFrontZ, y); }
    float midlineBackZ(float y) const { return sampleMid(midBackZ, y); }
    float sampleMid(const std::vector<float>& v, float y) const {
        if (v.empty()) return 0.0f;
        const float f = std::clamp((midTopY - y) / midStep, 0.0f, static_cast<float>(v.size() - 1));
        const size_t i = std::min(static_cast<size_t>(f), v.size() - 1), j = std::min(i + 1, v.size() - 1);
        return v[i] + (v[j] - v[i]) * (f - static_cast<float>(i));
    }

    static BodyLandmarks measure(const GarmentMesh& bind, const CharacterRig& rig) {
        BodyLandmarks L;
        if (!rig.valid() || rig.vertexSegment.size() != bind.vertices.size()) return L;
        const auto& J = rig.restJoints;
        L.neckBaseY = J[kNeck].y;
        L.leftShoulder = J[kLeftShoulder]; L.leftElbow = J[kLeftElbow]; L.leftWrist = J[kLeftWrist];
        L.pelvis = J[kPelvis]; L.leftHip = J[kLeftHip]; L.spine1 = J[kSpine1];
        L.torsoFrontZ = -1e9f; L.torsoBackZ = 1e9f;
        float armSum = 0.0f; int armCount = 0;
        const Vec3 axis = glm::normalize(J[kLeftElbow] - J[kLeftShoulder]);
        for (size_t i = 0; i < bind.vertices.size(); ++i) {
            const Vec3& p = bind.vertices[i];
            const int s = rig.vertexSegment[i];
            const bool torso = s == kPelvis || s == kSpine1 || s == kSpine2 || s == kSpine3;
            if (s == kSpine2 || s == kSpine3) L.chestHalfWidth = std::max(L.chestHalfWidth, std::abs(p.x));
            if ((s == kSpine2 || s == kSpine3) && p.y < J[kLeftShoulder].y - 0.12f && p.y > J[kLeftShoulder].y - 0.22f)
                L.torsoHalfWidthAtArmpit = std::max(L.torsoHalfWidthAtArmpit, std::abs(p.x));
            if (s == kPelvis || ((s == kLeftHip || s == kRightHip) && p.y > J[kLeftHip].y - 0.08f))
                L.hipHalfWidth = std::max(L.hipHalfWidth, std::abs(p.x));
            if (torso) L.torsoFrontZ = std::max(L.torsoFrontZ, p.z);
            if (torso || ((s == kLeftHip || s == kRightHip) && p.y > J[kLeftHip].y - 0.12f)) L.torsoBackZ = std::min(L.torsoBackZ, p.z);
            if (s == kLeftShoulder) {
                const Vec3 d = p - J[kLeftShoulder];
                armSum += glm::length(d - axis * glm::dot(d, axis));
                armCount++;
            }
        }
        L.upperArmRadius = armCount ? armSum / armCount : 0.05f;
        {
            std::vector<Vec2> band;
            for (size_t i = 0; i < bind.vertices.size(); ++i) {
                const int s = rig.vertexSegment[i];
                const Vec3& p = bind.vertices[i];
                if ((s == kSpine2 || s == kSpine3) && p.y < J[kLeftShoulder].y - 0.12f && p.y > J[kLeftShoulder].y - 0.22f) band.push_back(Vec2(p.x, p.z));
            }
            L.chestCircumference = convexHullPerimeter(band);
        }
        // Waistband cross-section (skirt fitting line, 3 cm below Spine1) and max hip girth below it.
        L.waistBandY = J[kSpine1].y - 0.03f;
        auto section = [&](float y, Vec2& lo, Vec2& hi) {
            std::vector<Vec2> pts;
            lo = Vec2(1e9f); hi = Vec2(-1e9f);
            for (size_t i = 0; i < bind.vertices.size(); ++i) {
                const int s = rig.vertexSegment[i];
                const Vec3& p = bind.vertices[i];
                if (s != kPelvis && s != kSpine1 && s != kLeftHip && s != kRightHip) continue;
                if (std::abs(p.y - y) >= 0.01f) continue;
                pts.push_back(Vec2(p.x, p.z));
                lo = glm::min(lo, Vec2(p.x, p.z)); hi = glm::max(hi, Vec2(p.x, p.z));
            }
            return convexHullPerimeter(pts);
        };
        {
            Vec2 lo, hi;
            L.waistGirth = section(L.waistBandY, lo, hi);
            L.waistHalfWidth = 0.5f * (hi.x - lo.x);
            L.waistFrontZ = hi.y; L.waistBackZ = lo.y;
            for (float d = 0.0f; d <= 0.25f; d += 0.01f) L.hipGirth = std::max(L.hipGirth, section(L.waistBandY - d, lo, hi));
        }
        // Crotch and girth profiles.
        L.crotchY = 1e9f;
        for (size_t i = 0; i < bind.vertices.size(); ++i)
            if (rig.vertexSegment[i] == kPelvis && std::abs(bind.vertices[i].x) < 0.025f) L.crotchY = std::min(L.crotchY, bind.vertices[i].y);
        auto profile = [&](float topY, float bottomY, auto include) {
            GirthProfile g;
            g.topY = topY;
            // Exact plane sections: every triangle edge crossing the plane contributes its intersection point
            // (a triangle counts if all three vertices pass `include`).
            for (float y = topY; y >= bottomY - 1e-6f; y -= g.step) {
                std::vector<Vec2> pts;
                Vec2 lo(1e9f), hi(-1e9f);
                for (size_t t = 0; t + 2 < bind.indices.size(); t += 3) {
                    const uint32_t id[3] = {bind.indices[t], bind.indices[t + 1], bind.indices[t + 2]};
                    bool ok = true;
                    for (uint32_t v : id) ok = ok && include(rig.vertexSegment[v], bind.vertices[v]);
                    if (!ok) continue;
                    for (int k = 0; k < 3; ++k) {
                        const Vec3& a = bind.vertices[id[k]];
                        const Vec3& b = bind.vertices[id[(k + 1) % 3]];
                        if ((a.y - y) * (b.y - y) > 0.0f || a.y == b.y) continue;
                        const Vec3 q = a + (b - a) * ((y - a.y) / (b.y - a.y));
                        pts.push_back(Vec2(q.x, q.z));
                        lo = glm::min(lo, Vec2(q.x, q.z)); hi = glm::max(hi, Vec2(q.x, q.z));
                    }
                }
                if (pts.empty()) { lo = hi = Vec2(0.0f); }
                g.girth.push_back(convexHullPerimeter(pts));
                g.cx.push_back(0.5f * (lo.x + hi.x)); g.cz.push_back(0.5f * (lo.y + hi.y));
                g.halfX.push_back(0.5f * (hi.x - lo.x)); g.halfZ.push_back(0.5f * (hi.y - lo.y));
            }
            return g;
        };
        L.trunk = profile(L.waistBandY + 0.30f, L.crotchY, [](int s, const Vec3&) {
            return s == kPelvis || s == kSpine1 || s == kSpine2 || s == kSpine3 || s == kLeftCollar || s == kRightCollar ||
                   s == kLeftHip || s == kRightHip;
        });
        L.leftLeg = profile(L.crotchY - 0.01f, 0.03f, [](int s, const Vec3& p) {
            return p.x > -0.005f && (s == kLeftHip || s == kLeftKnee || s == kLeftAnkle || s == kLeftFoot || s == kPelvis);
        });
        {
            // Sagittal midline: segments where trunk triangles cross x = 0, then front / back z at each height.
            std::vector<std::pair<Vec2, Vec2>> segs;   // (y, z) end points
            for (size_t t = 0; t + 2 < bind.indices.size(); t += 3) {
                const uint32_t id[3] = {bind.indices[t], bind.indices[t + 1], bind.indices[t + 2]};
                bool ok = true;
                for (uint32_t v : id) {
                    const int s = rig.vertexSegment[v];
                    ok = ok && (s == kPelvis || s == kSpine1 || s == kSpine2 || s == kLeftHip || s == kRightHip);
                }
                if (!ok) continue;
                std::vector<Vec2> q;
                for (int k = 0; k < 3; ++k) {
                    const Vec3& a = bind.vertices[id[k]];
                    const Vec3& b = bind.vertices[id[(k + 1) % 3]];
                    if ((a.x > 0.0f) == (b.x > 0.0f)) continue;
                    const Vec3 p = a + (b - a) * (a.x / (a.x - b.x));
                    q.push_back(Vec2(p.y, p.z));
                }
                if (q.size() == 2) segs.push_back({q[0], q[1]});
            }
            L.midTopY = L.waistBandY + 0.10f;
            for (float y = L.midTopY; y >= L.crotchY - 1e-6f; y -= L.midStep) {
                float front = -1e9f, back = 1e9f;
                for (const auto& [a, b] : segs) {
                    if ((a.x - y) * (b.x - y) > 0.0f || a.x == b.x) continue;
                    const float z = a.y + (b.y - a.y) * ((y - a.x) / (b.x - a.x));
                    front = std::max(front, z);
                    back = std::min(back, z);
                }
                if (front < -1e8f) { front = L.midFrontZ.empty() ? 0.0f : L.midFrontZ.back(); back = L.midBackZ.empty() ? 0.0f : L.midBackZ.back(); }
                L.midFrontZ.push_back(front);
                L.midBackZ.push_back(back);
            }
        }
        L.naturalWaistGirth = 1e9f;
        for (float y = L.waistBandY; y <= L.waistBandY + 0.25f; y += 0.01f) {
            const float g = L.trunk.girthAt(y);
            if (g > 0.0f && g < L.naturalWaistGirth) { L.naturalWaistGirth = g; L.naturalWaistY = y; }
        }
        {   // between a third and four fifths of the way from the waist to the shoulder: a belly can stand out further than the chest
            const float up = J[kLeftShoulder].y - L.naturalWaistY;
            L.bustPoint = Vec3(0.0f, L.naturalWaistY + 0.5f * up, -1e9f);
            for (size_t i = 0; i < bind.vertices.size(); ++i) {
                const int s = rig.vertexSegment[i];
                const Vec3& p = bind.vertices[i];
                if ((s == kSpine2 || s == kSpine3) && p.x > 0.04f && p.y > L.naturalWaistY + up / 3.0f && p.y < L.naturalWaistY + 0.8f * up && p.z > L.bustPoint.z) L.bustPoint = p;
            }
        }
        L.armCenterZ = 0.5f * (J[kLeftShoulder].z + J[kLeftElbow].z);
        L.valid = L.chestHalfWidth > 0.0f && L.hipHalfWidth > 0.0f && L.torsoFrontZ > L.torsoBackZ;
        return L;
    }
};

} // namespace clo3d
