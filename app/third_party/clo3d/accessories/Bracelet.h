#pragma once
// Rigid bangle (ACCESSORIES_ARCHITECTURE.md, "Bracelet"). A closed rigid band: it must pass over the hand to be worn, so its inner opening
// is set by the hand, not the wrist, and it hangs loose on the wrist.
//
// Fit (bind pose, measured):
//   hand passage  - sections of the hand perpendicular to the forearm axis, from the wrist joint to the finger tips; per section the
//                   largest loop (the palm; where the thumb is a separate loop it is EXCLUDED: putting a bangle on tucks the thumb in) and its
//                   girth (hull perimeter). Passage radius = largest girth / 2 pi (hand compression to a round section; see below). Inner radius =
//                   max(passage radius, wrist containment radius) + clearance.
//   hang          - the band plane sits `wristOffset` proximal of the wrist joint, perpendicular to the forearm; the band drops along
//                   gravity (-Y in the bind pose) until its inner surface rests on the top of the wrist (sections at the band centre
//                   and both edges must stay inside the inner circle by `clearance`).
// Binding: rigid, support-matched to the forearm skin around the band. A real bangle slides and swings on the wrist; this one is carried
// rigidly with the forearm (no dynamics). Its contact with the skin is therefore measured, not simulated.
#include "AccessoryAnchors.h"
#include "AccessoryInstance.h"

namespace clo3d {

struct BangleParams {
    float bandWidth = 0.008f;
    float bandThickness = 0.0030f;
    float clearance = 0.0010f;
    float wristOffset = 0.004f;     // band plane, proximal of the wrist joint
    float crown = 0.8f;             // band profile: 0 flat outer face .. 1 half-round
    bool operator==(const BangleParams&) const = default;
    std::string validate() const {
        auto in = [](float v, float lo, float hi) { return std::isfinite(v) && v >= lo && v <= hi; };
        if (!in(bandWidth, 0.002f, 0.030f)) return "band width outside 2-30 mm";
        if (!in(bandThickness, 0.001f, 0.008f)) return "band thickness outside 1-8 mm";
        if (!in(clearance, 0.0f, 0.005f)) return "clearance outside 0-5 mm";
        if (!in(wristOffset, -0.01f, 0.05f)) return "wrist offset outside -10..50 mm";
        if (!in(crown, 0.0f, 1.0f)) return "crown outside 0-1";
        return {};
    }
};

class BangleFactory {
public:
    static AccessoryAssembly build(const BangleParams& p, AccessorySide side, const GarmentMesh& bind, const CharacterRig& rig, const AccessoryMaterialSlot& metal) {
        namespace g = accessory_geometry;
        AccessoryAssembly A;
        A.kind = AccessoryKind::Bangle;
        if (const std::string e = p.validate(); !e.empty()) { A.error = "bangle: " + e; return A; }
        const bool left = side == AccessorySide::Left;
        const int elbow = left ? kLeftElbow : kRightElbow, wrist = left ? kLeftWrist : kRightWrist, handJ = left ? kLeftHand : kRightHand;
        A.contactJoints = {elbow, wrist, handJ};
        BodyRegion arm;
        if (!arm.build(bind, rig, A.contactJoints)) { A.error = "bangle: no forearm surface"; return A; }
        const Vec3 axis = glm::normalize(rig.restJoints[wrist] - rig.restJoints[elbow]);
        Vec3 u, v;
        planeBasis(axis, u, v);
        const std::vector<char> handMask = segmentTriangleMask(bind, rig, {wrist, handJ});
        const std::vector<char> wristMask = segmentTriangleMask(bind, rig, {elbow, wrist, handJ});   // triangles at the wrist joint mix all three
        // Hand passage.
        float tip = 0.0f;
        for (size_t i = 0; i < bind.vertices.size(); ++i)
            if (rig.vertexSegment[i] == handJ) tip = std::max(tip, glm::dot(bind.vertices[i] - rig.restJoints[wrist], axis));
        // Passage model (bangle sizing practice: hand girth around the knuckles, fingers together, thumb tucked): the soft hand deforms into
        // a round section of the same girth while the bangle passes, so the passage radius is the largest palm-section hull perimeter / 2 pi.
        // The rigid no-compression radius (minimum enclosing circle of the flat T-pose palm) is reported too: it is far larger (measured).
        float passage = 0.0f, passageAt = 0.0f, rigidPassage = 0.0f;
        for (float d = 0.0f; d <= tip; d += 0.004f) {
            const Vec3 o = rig.restJoints[wrist] + axis * d;
            const PlaneSection s = sectionSurface(bind.vertices, bind.indices, o, axis, 0.15f, handMask);
            const SectionLoop* big = nullptr;
            for (const SectionLoop& L : s.loops) if (!big || L.hullPerimeter > big->hullPerimeter) big = &L;
            if (!big) continue;
            rigidPassage = std::max(rigidPassage, minEnclosingCircle(big->planar).r);
            const float r = big->hullPerimeter / (2.0f * accessory_geometry::kPi);
            if (r > passage) { passage = r; passageAt = d; }
        }
        // Wrist sections under the band (centre and both edges), in the band plane basis.
        const Vec3 c0 = rig.restJoints[wrist] - axis * p.wristOffset;
        std::vector<Vec2> wristPts;
        for (float e : {-0.5f, 0.0f, 0.5f}) {
            const Vec3 o = c0 + axis * (e * p.bandWidth);
            const PlaneSection s = sectionSurface(bind.vertices, bind.indices, o, axis, 0.08f, wristMask);
            const SectionLoop* L = nearestLoop(s, o);
            if (!L) { A.error = "bangle: no wrist section under the band"; return A; }
            for (const Vec3& q : L->points) { const Vec3 d = q - c0; wristPts.push_back(Vec2(glm::dot(d, u), glm::dot(d, v))); }
        }
        const Circle2 wmec = minEnclosingCircle(wristPts);
        const float inner = std::max(passage, wmec.r) + p.clearance;
        // Hang: move the centre along gravity (projected on the band plane) until the inner circle touches the wrist (minus clearance).
        Vec2 down(glm::dot(Vec3(0, -1, 0), u), glm::dot(Vec3(0, -1, 0), v));
        down = glm::length(down) > 1e-4f ? glm::normalize(down) : Vec2(0.0f, -1.0f);
        auto fits = [&](float t) {
            const Vec2 c = wmec.c + down * t;
            for (const Vec2& q : wristPts) if (glm::length(q - c) > inner - p.clearance) return false;
            return true;
        };
        float lo = 0.0f, hi = inner;
        for (int it = 0; it < 40; ++it) { const float mid = 0.5f * (lo + hi); (fits(mid) ? lo : hi) = mid; }
        const Vec2 c2 = wmec.c + down * lo;
        const Vec3 centre = c0 + u * c2.x + v * c2.y;
        // Band: ring construction in the band plane.
        AccessoryPart band{"band"};
        std::vector<Vec3> circle;
        const float rc = inner + 0.5f * p.bandThickness;
        for (const Vec2& q : g::circleProfile(rc, 96)) circle.push_back(centre + u * q.x + v * q.y);
        std::vector<Vec2> prof;
        for (const Vec2& q : g::bandProfile(p.bandThickness, p.bandWidth, p.crown, 0.3f, 8)) prof.push_back(Vec2(q.y, q.x));   // (axial, radial)
        {
            float area = 0; for (size_t i = 0; i < prof.size(); ++i) { const Vec2& a = prof[i]; const Vec2& b = prof[(i + 1) % prof.size()]; area += a.x * b.y - b.x * a.y; }
            if (area < 0) std::reverse(prof.begin(), prof.end());
        }
        GarmentMesh m = g::sweep(circle, prof, true, axis, true);
        float rmin = 1e9f;
        for (const Vec3& q : m.vertices) { const Vec3 d = q - centre; rmin = std::min(rmin, glm::length(d - axis * glm::dot(d, axis))); }
        if (std::abs(rmin - inner) > 0.25f * p.bandThickness) {   // profile radial sense flipped by the loop direction: mirror it
            for (Vec2& q : prof) q.y = -q.y;
            std::reverse(prof.begin(), prof.end());
            m = g::sweep(circle, prof, true, axis, true);
        }
        g::appendOriented(band.bind, std::move(m));
        band.material = metal;
        A.parts.push_back(std::move(band));
        // Binding: rigid, support-matched to the forearm skin around the band plane (8 directions).
        const Vec3 top = centre - (u * down.x + v * down.y) * inner;   // contact side: the inner surface against gravity, on the wrist top
        A.frame.originBind = top;
        A.frame.weights = arm.transferWeights(rig, top);
        A.frame.anchorToSurface(arm, bind);
        for (int k = 0; k < 8; ++k) {
            const float a = 2.0f * accessory_geometry::kPi * k / 8;
            A.frame.addSupport(arm, bind, c0 + (u * std::cos(a) + v * std::sin(a)) * 0.02f);
        }
        const float handGirth = 2.0f * accessory_geometry::kPi * passage;
        A.fit = {{"hand_passage_radius", passage, "m"}, {"rigid_hand_passage_radius", rigidPassage, "m"}, {"hand_passage_at", passageAt, "m"}, {"hand_passage_circumference", handGirth, "m"},
                 {"wrist_containment_radius", wmec.r, "m"}, {"inner_radius", inner, "m"}, {"inner_circumference", 2.0f * accessory_geometry::kPi * inner, "m"},
                 {"hang_drop", lo, "m"}};
        A.bindPoints = {{"centre", centre}, {"axis", axis}};
        A.trackers.push_back(SurfaceTracker::make(arm, bind, top, "bangle_contact"));
        A.ok = true;
        return A;
    }
};

} // namespace clo3d
