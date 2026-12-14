#pragma once
// Ring: construction and fit (ACCESSORIES_ARCHITECTURE.md, "Ring"; sources in ACCESSORIES_RESEARCH.md).
//
// Size follows ISO 8653: the ring size is the inner circumference in millimetres. The band is round; a rigid round band must contain the
// whole finger section it sits on, so the fitted inner radius is the largest distance from the band axis to the finger surface over the
// band's width, plus `clearance`. The ISO size of that inner circumference is reported, and the band is never smaller than it.
//
// Avatar facts this depends on (measured, ACCESSORIES_ARCHITECTURE.md anchor table): the SMPL hand mesh has four geometrically
// separate fingers from about 25 mm past the L_Hand / R_Hand joint, but NO finger joints: finger vertices are 98.5% weighted to the
// hand joint, and the hand joints rotate 0.0 deg in all 11 ZD_ECN clips. So the finger is rigid relative to the hand, and a ring bound
// to the finger's skin weights follows the finger surface exactly. That is not a validation of finger articulation: there is none to
// validate. Rings on curled or spread fingers need a hand rig this avatar does not have.
//
// The ring finger is identified as the third of the four finger loops counted from the thumb side (+Z in the T-pose, both hands); if the
// section at the ring position does not show exactly four separated loops, the fit fails rather than guessing.
//
// Styles: plain band (comfort-fit section), signet (flat table on the band), stone set (bezel cup and an ellipsoid stone; the stone's
// colour is shown, refraction is not).
#include "AccessoryAnchors.h"
#include "AccessoryInstance.h"

namespace clo3d {

enum class RingStyle : uint8_t { Plain = 0, Signet, StoneSet };
inline const char* ringStyleKey(RingStyle s) { return s == RingStyle::Signet ? "signet" : s == RingStyle::StoneSet ? "stone_set" : "plain"; }
inline RingStyle ringStyleFromKey(const std::string& k) { return k == "signet" ? RingStyle::Signet : k == "stone_set" ? RingStyle::StoneSet : RingStyle::Plain; }

struct RingParams {
    RingStyle style = RingStyle::Plain;
    float bandWidth = 0.004f;
    float bandThickness = 0.0018f;
    float clearance = 0.0004f;
    float positionAlongFinger = 0.034f;   // from the hand joint, along the hand axis
    float sizeOverride = 0.0f;            // inner circumference (m); 0 = fitted. Smaller than the fitted size is rejected at build.
    float settingSize = 0.006f;           // signet table / stone diameter
    bool operator==(const RingParams&) const = default;

    std::string validate() const {
        auto in = [](float v, float lo, float hi) { return std::isfinite(v) && v >= lo && v <= hi; };
        if (!in(bandWidth, 0.0015f, 0.012f)) return "band width outside 1.5-12 mm";
        if (!in(bandThickness, 0.0008f, 0.004f)) return "band thickness outside 0.8-4 mm";
        if (!in(clearance, 0.0f, 0.002f)) return "clearance outside 0-2 mm";
        if (!in(positionAlongFinger, 0.026f, 0.060f)) return "position outside 26-60 mm past the hand joint";
        if (!(sizeOverride == 0.0f || in(sizeOverride, 0.038f, 0.076f))) return "size outside ISO 38-76";
        if (!in(settingSize, 0.003f, 0.014f)) return "setting size outside 3-14 mm";
        return {};
    }
};

struct FingerSection {
    bool valid = false;
    std::string error;
    Vec3 centre{0.0f}, axis{1.0f, 0.0f, 0.0f};
    float maxRadius = 0.0f, hullPerimeter = 0.0f;
    int loops = 0;
};

class RingFactory {
public:
    static FingerSection measureRingFinger(const GarmentMesh& bind, const CharacterRig& rig, AccessorySide side, float along, float halfWidth) {
        FingerSection F;
        const bool left = side == AccessorySide::Left;
        const int wristJ = left ? kLeftWrist : kRightWrist, handJ = left ? kLeftHand : kRightHand;
        const Vec3 handAxis = glm::normalize(rig.restJoints[handJ] - rig.restJoints[wristJ]);
        const std::vector<char> mask = segmentTriangleMask(bind, rig, {handJ, wristJ});
        const Vec3 o0 = rig.restJoints[handJ] + handAxis * along;
        Vec3 cA(0.0f);
        {
            const PlaneSection s = sectionSurface(bind.vertices, bind.indices, o0, handAxis, 0.12f, mask);
            std::vector<const SectionLoop*> ls;
            for (const SectionLoop& L : s.loops) if (L.points.size() >= 4 && L.closed) ls.push_back(&L);
            F.loops = static_cast<int>(ls.size());
            if (ls.size() != 4) { F.error = "ring: " + std::to_string(ls.size()) + " finger loops at the ring position (need 4 separated fingers)"; return F; }
            std::sort(ls.begin(), ls.end(), [](auto a, auto b) { return a->centroid.z > b->centroid.z; });   // thumb side (+Z) first
            cA = ls[2]->centroid;
        }
        // Finger axis from the ring finger's centroids 8 mm either side.
        const PlaneSection a = sectionSurface(bind.vertices, bind.indices, o0 - handAxis * 0.008f, handAxis, 0.12f, mask);
        const PlaneSection b = sectionSurface(bind.vertices, bind.indices, o0 + handAxis * 0.008f, handAxis, 0.12f, mask);
        const SectionLoop* La = nearestLoop(a, cA);
        const SectionLoop* Lb = nearestLoop(b, cA);
        if (!La || !Lb) { F.error = "ring: finger axis not measurable"; return F; }
        F.axis = glm::normalize(Lb->centroid - La->centroid);
        // Re-section perpendicular to the finger axis at the ring centre and both band edges. The band axis passes through the centre of
        // the smallest circle containing all three sections (projected on the band plane); its radius is the containment radius.
        Vec3 u, v;
        planeBasis(F.axis, u, v);
        std::vector<Vec2> all;
        for (float e : {-1.0f, 0.0f, 1.0f}) {
            const Vec3 o = cA + F.axis * (e * halfWidth);
            const PlaneSection s = sectionSurface(bind.vertices, bind.indices, o, F.axis, 0.03f, mask);
            const SectionLoop* L = nearestLoop(s, o);
            if (!L || !L->closed) { F.error = "ring: finger section not closed at the band edge"; return F; }
            if (e == 0.0f) F.hullPerimeter = L->hullPerimeter;
            for (const Vec3& p : L->points) { const Vec3 d = p - cA; all.push_back(Vec2(glm::dot(d, u), glm::dot(d, v))); }
        }
        const Circle2 mec = minEnclosingCircle(all);
        F.centre = cA + u * mec.c.x + v * mec.c.y;
        F.maxRadius = mec.r;
        F.valid = true;
        return F;
    }

    static AccessoryAssembly build(const RingParams& p, AccessorySide side, const GarmentMesh& bind, const CharacterRig& rig, const AccessoryMaterialSlot& metal,
                                   const AccessoryMaterialSlot& stone) {
        namespace g = accessory_geometry;
        AccessoryAssembly A;
        A.kind = AccessoryKind::Ring;
        if (const std::string e = p.validate(); !e.empty()) { A.error = "ring: " + e; return A; }
        const FingerSection F = measureRingFinger(bind, rig, side, p.positionAlongFinger, 0.5f * p.bandWidth);
        if (!F.valid) { A.error = F.error; return A; }
        const bool left = side == AccessorySide::Left;
        const int handJ = left ? kLeftHand : kRightHand, wristJ = left ? kLeftWrist : kRightWrist;
        BodyRegion hand;
        A.contactJoints = {handJ, wristJ};
        if (!hand.build(bind, rig, A.contactJoints)) { A.error = "ring: no hand surface"; return A; }
        const float fittedInner = F.maxRadius + p.clearance;
        float inner = fittedInner;
        if (p.sizeOverride > 0.0f) {
            if (p.sizeOverride / (2.0f * accessory_geometry::kPi) < fittedInner) { A.error = "ring: requested size is smaller than the finger section (would penetrate)"; return A; }
            inner = p.sizeOverride / (2.0f * accessory_geometry::kPi);
        }
        // Band in ring-local space: axis +Z, top of the finger (+Y in the bind pose, palms down) is local +Y.
        AccessoryPart band{"band"}, setting{"setting"}, gem{"stone"};
        const float rc = inner + 0.5f * p.bandThickness;
        std::vector<Vec3> circle;
        for (const Vec2& q : g::circleProfile(rc, 72)) circle.push_back(Vec3(q, 0.0f));
        // bandProfile is (radial, axial); sweep with fixedUp = +Z puts profile x on the axis and y on the in-plane binormal, so swap.
        std::vector<Vec2> prof;
        for (const Vec2& q : g::bandProfile(p.bandThickness, p.bandWidth, 0.6f, 0.4f, 8)) prof.push_back(Vec2(q.y, q.x));
        std::vector<Vec2> ccw = prof;
        { float area = 0; for (size_t i = 0; i < ccw.size(); ++i) { const Vec2& a = ccw[i]; const Vec2& b = ccw[(i + 1) % ccw.size()]; area += a.x * b.y - b.x * a.y; } if (area < 0) std::reverse(ccw.begin(), ccw.end()); }
        GarmentMesh bandMesh = g::sweep(circle, ccw, true, Vec3(0, 0, 1), true);
        // The binormal of a CCW circle with normal +Z points inward or outward depending on direction; check and mirror the profile if needed.
        {
            float rmin = 1e9f, rmax = 0.0f;
            for (const Vec3& v : bandMesh.vertices) { const float r = glm::length(Vec2(v.x, v.y)); rmin = std::min(rmin, r); rmax = std::max(rmax, r); }
            if (std::abs(rmin - inner) > 0.25f * p.bandThickness) {
                for (Vec2& q : ccw) q.y = -q.y;
                std::reverse(ccw.begin(), ccw.end());
                bandMesh = g::sweep(circle, ccw, true, Vec3(0, 0, 1), true);
            }
        }
        g::appendOriented(band.bind, std::move(bandMesh));
        const float outer = inner + p.bandThickness;
        if (p.style == RingStyle::Signet) {
            GarmentMesh table = g::extrude(g::roundedRectProfile(p.settingSize * 1.3f, p.settingSize, 0.0015f, 4), 0.0f, 0.0022f);
            // Table lies on top (+Y): extrude axis z -> local +Y; its base sinks 0.8 mm into the band's crown.
            g::transform(table, glm::translate(Mat4(1.0f), Vec3(0.0f, outer - 0.0008f, 0.0f)) * glm::rotate(Mat4(1.0f), -0.5f * g::kPi, Vec3(1, 0, 0)));
            g::appendOriented(setting.bind, std::move(table));
        } else if (p.style == RingStyle::StoneSet) {
            const float rs = 0.5f * p.settingSize;
            GarmentMesh cup = g::extrude(g::circleProfile(rs + 0.0006f, 24), 0.0f, 0.0026f);
            g::transform(cup, glm::translate(Mat4(1.0f), Vec3(0.0f, outer - 0.0008f, 0.0f)) * glm::rotate(Mat4(1.0f), -0.5f * g::kPi, Vec3(1, 0, 0)));
            g::appendOriented(setting.bind, std::move(cup));
            GarmentMesh st = g::ellipsoid(Vec3(rs, 0.6f * rs, rs), 16, 10);
            g::transform(st, glm::translate(Mat4(1.0f), Vec3(0.0f, outer - 0.0008f + 0.0026f, 0.0f)));
            g::appendOriented(gem.bind, std::move(st));
        }
        // Ring-local -> bind: Z to the finger axis, Y to "up" made perpendicular to it.
        const Vec3 z = F.axis;
        Vec3 y = Vec3(0, 1, 0) - z * glm::dot(Vec3(0, 1, 0), z);
        y = glm::normalize(y);
        const Vec3 x = glm::cross(y, z);
        Mat4 B(1.0f);
        B[0] = Vec4(x, 0.0f); B[1] = Vec4(y, 0.0f); B[2] = Vec4(z, 0.0f); B[3] = Vec4(F.centre, 1.0f);
        band.material = metal;
        setting.material = metal;
        gem.material = stone;
        gem.renderable = !AccessoryMaterials::get(stone.material).transparent;   // a gemstone needs transparency the renderer lacks
        for (AccessoryPart* q : {&band, &setting, &gem}) {
            if (q->bind.vertices.empty()) continue;
            g::transform(q->bind, B);
            A.parts.push_back(std::move(*q));
        }
        // Binding: the finger's skin weights at the band's lowest contact point (palm side of the finger surface).
        const BodyContact under = hand.closest(F.centre - y * inner);
        A.frame.originBind = under.found ? under.point : F.centre;
        A.frame.weights = hand.transferWeights(rig, A.frame.originBind);
        A.frame.anchorToSurface(hand, bind);
        // Supports: the finger surface under the band, in four directions around it, at both band edges.
        for (float e : {-0.5f, 0.5f})
            for (const Vec3& d : {x, -x, y, -y}) A.frame.addSupport(hand, bind, F.centre + z * (e * p.bandWidth) + d * inner);
        // Weight on the hand and wrist joints together: L_Hand never rotates relative to L_Wrist in the clips (measured: 0.0 deg), so any
        // blend of the two moves rigidly with the finger mesh.
        float wHand = 0.0f;
        for (int k = 0; k < 4; ++k) if (A.frame.weights.joint[k] == handJ || A.frame.weights.joint[k] == wristJ) wHand += A.frame.weights.weight[k];
        const float isoSize = 2.0f * accessory_geometry::kPi * inner * 1000.0f;
        A.fit = {{"finger_loops", static_cast<float>(F.loops), ""}, {"finger_hull_girth", F.hullPerimeter, "m"}, {"finger_max_radius", F.maxRadius, "m"},
                 {"inner_radius", inner, "m"}, {"iso8653_size_mm", std::round(isoSize), "mm"}, {"inner_circumference_exact", isoSize, "mm"},
                 {"frame_weight_hand_wrist", wHand, ""}};
        A.bindPoints = {{"ring_centre", F.centre}, {"ring_axis", F.axis}};
        A.trackers.push_back(SurfaceTracker::make(hand, bind, F.centre + y * outer, "ring_top"));
        A.trackers.push_back(SurfaceTracker::make(hand, bind, F.centre - y * inner, "ring_under"));
        A.ok = true;
        return A;
    }
};

} // namespace clo3d
