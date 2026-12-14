#pragma once
// Spectacles: construction and fit (ACCESSORIES_ARCHITECTURE.md, "Spectacles"; sources in ACCESSORIES_RESEARCH.md).
//
// Dimensions follow the boxed-lens convention of ISO 8624 (lens width A and height B of the rectangle around the lens shape, distance
// between lenses DBL, overall length of side). Defaults (50-18-140, 36 mm lens height) are common catalogue values: ESTIMATES, not
// a measured frame. Pantoscopic tilt (8 deg) and face-form wrap (4 deg) defaults are within ranges quoted by optical trade sources;
// they are geometric settings here, with no optical meaning (no prescription, no optical centres, no refraction).
//
// Construction, in the frame's local space (origin at the bridge centre on the lenses' horizontal centre line, +X avatar left, +Y up,
// +Z forward):
//   rims        superellipse lens outline (exponent `lensShape`: 2 oval .. 6 rectangular), swept with a rounded-rectangle section
//   lenses      the outline extruded 2 mm, seated in the rim groove (built and measured; NOT drawn by default: no transparency)
//   bridge      arched tube between the rims' inner edges, its ends inside the rim tubes
//   end pieces  boxes at the rims' outer edges, running back to the hinges; hinges are vertical barrels
// Fitting (bind pose, measured head):
//   1. the front is tilted by the pantoscopic angle and moved back toward the face until its closest point is `frontClearance` from
//      the head surface (binary search on the depth): the frame sits as close as the brow, cheeks and nose allow
//   2. nose pads are placed ON the measured nose flanks (closest surface point beside the bridge), `padClearance` off the skin, and
//      joined to the rims by pad arms (adjustable pad arms, as on metal frames). Pads are the frame's support points.
//   3. temples run from each hinge to a rest point on top of the measured ear root, then bend down behind the ear by `dropAngleDeg`
//      for the rest of `templeLength`; every temple point is pushed out of the head to `templeClearance`
// The whole frame is one rigid part set carried by the skin weights at the sellion (RigidBinding).
#include "AccessoryAnchors.h"
#include "AccessoryInstance.h"
#include <glm/gtc/matrix_transform.hpp>

namespace clo3d {

struct SpectaclesParams {
    float lensWidth = 0.050f;        // A
    float lensHeight = 0.036f;       // B
    float bridgeWidth = 0.018f;      // DBL
    float templeLength = 0.140f;     // overall length of side
    float lensShape = 3.0f;          // superellipse exponent
    float rimWidth = 0.0040f;        // rim band width in the lens plane
    float rimDepth = 0.0045f;        // rim thickness front to back
    float templeWidth = 0.0028f;
    float templeHeight = 0.0045f;
    float pantoscopicTiltDeg = 8.0f;
    float faceFormDeg = 4.0f;        // each side turned back about the bridge-side edge
    float lensCentreBelowSellion = 0.004f;
    float verticalOffset = 0.0f;     // user adjustment of the fitted height
    float depthOffset = 0.0f;        // user adjustment of the fitted depth (positive: away from the face)
    float frontClearance = 0.003f;
    float padClearance = 0.0005f;
    float templeClearance = 0.0015f;
    float dropAngleDeg = 35.0f;
    float bridgeArch = 0.003f;
    bool lenses = true;
    bool templeHug = true;           // drop behind the ear hugs the head (false: the original straight drop, kept for comparison)
    bool operator==(const SpectaclesParams&) const = default;

    // Empty when valid; otherwise the first violated range.
    std::string validate() const {
        auto in = [](float v, float lo, float hi) { return std::isfinite(v) && v >= lo && v <= hi; };
        if (!in(lensWidth, 0.035f, 0.065f)) return "lens width outside 35-65 mm";
        if (!in(lensHeight, 0.020f, 0.060f) || lensHeight > 1.2f * lensWidth) return "lens height outside 20-60 mm or above 1.2x the lens width";
        if (!in(bridgeWidth, 0.012f, 0.026f)) return "bridge width outside 12-26 mm";
        if (!in(templeLength, 0.115f, 0.165f)) return "temple length outside 115-165 mm";
        if (!in(lensShape, 2.0f, 8.0f)) return "lens shape exponent outside 2-8";
        if (!in(rimWidth, 0.0015f, 0.008f) || !in(rimDepth, 0.0015f, 0.008f)) return "rim section outside 1.5-8 mm";
        if (!in(templeWidth, 0.0015f, 0.006f) || !in(templeHeight, 0.0015f, 0.010f)) return "temple section out of range";
        if (!in(pantoscopicTiltDeg, 0.0f, 15.0f) || !in(faceFormDeg, 0.0f, 12.0f)) return "tilt or face form out of range";
        if (!in(frontClearance, 0.0005f, 0.015f) || !in(padClearance, 0.0f, 0.003f) || !in(templeClearance, 0.0f, 0.006f)) return "clearance out of range";
        if (!in(dropAngleDeg, 0.0f, 70.0f) || !in(bridgeArch, 0.0f, 0.010f)) return "drop angle or bridge arch out of range";
        if (!in(lensCentreBelowSellion, -0.02f, 0.02f) || !in(verticalOffset, -0.02f, 0.02f) || !in(depthOffset, -0.01f, 0.03f)) return "offset out of range";
        return {};
    }
};

// The frame front in frame-local space: rims, lenses, bridge, end pieces, hinges; and the hinge points the temples start from.
struct SpectaclesFront {
    std::vector<AccessoryPart> parts;
    std::array<Vec3, 2> hinge{};          // left, right (temple start, local)
    std::array<Vec3, 2> padArmRoot{};     // inner lower rim point per side (local)
    std::array<Vec3, 2> bridgeEnd{};
    std::array<std::vector<Vec3>, 2> rimCentreLine;
    float rimTubeRadius = 0.0f;
};

class SpectaclesFactory {
public:
    // Side transform: face form turns each side back about the vertical line through its bridge-side edge.
    static Mat4 sideTransform(const SpectaclesParams& p, int side) {
        const float s = side == 0 ? 1.0f : -1.0f;
        const Vec3 pivot(s * 0.5f * p.bridgeWidth, 0.0f, 0.0f);
        return glm::translate(Mat4(1.0f), pivot) * glm::rotate(Mat4(1.0f), glm::radians(s * p.faceFormDeg), Vec3(0, 1, 0)) * glm::translate(Mat4(1.0f), -pivot);
    }

    static SpectaclesFront buildFront(const SpectaclesParams& p) {
        namespace g = accessory_geometry;
        SpectaclesFront f;
        const float a = 0.5f * p.lensWidth, b = 0.5f * p.lensHeight, w = p.rimWidth, d = p.rimDepth;
        AccessoryPart rims{"rims"}, lenses{"lenses"}, bridge{"bridge"}, ends{"end_pieces"}, hinges{"hinges"};
        lenses.renderable = false;
        f.rimTubeRadius = 0.5f * std::min(w, d);
        const std::vector<Vec2> rimSection = g::roundedRectProfile(d, w, 0.45f * std::min(w, d), 3);
        for (int side = 0; side < 2; ++side) {
            const float s = side == 0 ? 1.0f : -1.0f;
            const Mat4 T = sideTransform(p, side);
            auto X = [&](const Vec3& q) { return Vec3(T * Vec4(q, 1.0f)); };
            const Vec3 c(s * (0.5f * p.bridgeWidth + a), 0.0f, 0.0f);
            // Rim: centre line half a rim width outside the lens outline.
            std::vector<Vec3> line;
            for (const Vec2& q : g::superellipse(a + 0.5f * w, b + 0.5f * w, p.lensShape, 72)) line.push_back(X(c + Vec3(q, 0.0f)));
            f.rimCentreLine[side] = line;
            const Vec3 planeNormal = glm::normalize(Vec3(T * Vec4(0, 0, 1, 0)));
            g::appendOriented(rims.bind, g::sweep(line, rimSection, true, planeNormal, true));
            // Lens: seated a quarter rim width into the rim.
            if (p.lenses) {
                GarmentMesh lens = g::extrude(g::superellipse(a + 0.25f * w, b + 0.25f * w, p.lensShape, 72), -0.001f, 0.001f);
                g::transform(lens, T * glm::translate(Mat4(1.0f), c));
                g::appendOriented(lenses.bind, std::move(lens));
            }
            // End piece and hinge at the outer edge, at 35% of the lens half height.
            const float yh = 0.35f * b, ra = a + 0.5f * w, rb = b + 0.5f * w;
            const float xe = ra * std::pow(std::max(0.0f, 1.0f - std::pow(std::abs(yh / rb), p.lensShape)), 1.0f / p.lensShape);
            const float endDepth = 0.008f;
            const Vec3 E = c + Vec3(s * xe, yh, 0.0f);
            GarmentMesh endBox = g::box(Vec3(0.6f * w, 0.7f * p.templeHeight, 0.5f * endDepth + 0.25f * d));
            g::transform(endBox, T * glm::translate(Mat4(1.0f), E + Vec3(s * 0.3f * w, 0.0f, -0.5f * endDepth)));
            g::appendOriented(ends.bind, std::move(endBox));
            const Vec3 H = E + Vec3(s * 0.3f * w, 0.0f, -endDepth);
            GarmentMesh barrel = g::extrude(g::circleProfile(0.0018f, 12), -0.8f * p.templeHeight, 0.8f * p.templeHeight);
            g::transform(barrel, T * glm::translate(Mat4(1.0f), H) * glm::rotate(Mat4(1.0f), -0.5f * g::kPi, Vec3(1, 0, 0)));
            g::appendOriented(hinges.bind, std::move(barrel));
            f.hinge[side] = X(H);
            // Pad arm root: on the rim centre line, inner side, 30% below the centre line.
            const float yp = -0.30f * b;
            const float xp = ra * std::pow(std::max(0.0f, 1.0f - std::pow(std::abs(yp / rb), p.lensShape)), 1.0f / p.lensShape);
            f.padArmRoot[side] = X(c + Vec3(-s * xp, yp, -0.25f * d));
            // Bridge end: on the inner rim centre line at the bridge height.
            const float yb = 0.30f * b;
            const float xb = ra * std::pow(std::max(0.0f, 1.0f - std::pow(std::abs(yb / rb), p.lensShape)), 1.0f / p.lensShape);
            f.bridgeEnd[side] = X(c + Vec3(-s * xb, yb, 0.0f));
        }
        // Bridge: arch between the two inner rim points, ends inside the rim tubes.
        std::vector<Vec3> arch;
        const int n = 14;
        for (int i = 0; i <= n; ++i) {
            const float t = static_cast<float>(i) / n;
            Vec3 q = glm::mix(f.bridgeEnd[1], f.bridgeEnd[0], t);
            q.y += p.bridgeArch * std::sin(g::kPi * t);
            arch.push_back(q);
        }
        g::appendOriented(bridge.bind, g::sweep(arch, g::circleProfile(0.85f * f.rimTubeRadius, 10), false, Vec3(0, 0, 1)));
        for (AccessoryPart* part : {&rims, &lenses, &bridge, &ends, &hinges}) {
            part->material.material = part == &lenses ? AccessoryMaterialId::LensClear : AccessoryMaterialId::MatteAcetate;
            if (!part->bind.vertices.empty()) f.parts.push_back(std::move(*part));
        }
        return f;
    }

    static AccessoryAssembly build(const SpectaclesParams& p, const GarmentMesh& bind, const CharacterRig& rig, const AccessoryMaterialSlot& frameMaterial,
                                   const AccessoryMaterialSlot& lensMaterial) {
        AccessoryAssembly A;
        A.kind = AccessoryKind::Spectacles;
        if (const std::string e = p.validate(); !e.empty()) { A.error = "spectacles: " + e; return A; }
        const HeadLandmarks L = HeadLandmarks::measure(bind, rig);
        if (!L.valid) { A.error = "spectacles: " + L.error; return A; }
        BodyRegion head;
        if (!head.build(bind, rig, {kHead, kNeck})) { A.error = "spectacles: no head surface"; return A; }
        namespace g = accessory_geometry;

        SpectaclesFront front = buildFront(p);
        const float y0 = L.sellion.y - p.lensCentreBelowSellion + p.verticalOffset;
        auto placement = [&](float z0) {
            return glm::translate(Mat4(1.0f), Vec3(L.midX, y0, z0)) * glm::rotate(Mat4(1.0f), glm::radians(p.pantoscopicTiltDeg), Vec3(1, 0, 0));
        };
        // Closest approach of the whole front (every vertex) to the head at depth z0.
        auto minClearance = [&](float z0) {
            const Mat4 F = placement(z0);
            float m = 1e9f;
            for (const AccessoryPart& part : front.parts)
                for (const Vec3& v : part.bind.vertices) m = std::min(m, head.closest(Vec3(F * Vec4(v, 1.0f))).signedDistance);
            return m;
        };
        float lo = L.sellion.z - 0.02f, hi = L.sellion.z + 0.06f;
        if (minClearance(hi) < p.frontClearance) { A.error = "spectacles: the frame front cannot clear the face"; return A; }
        for (int it = 0; it < 32; ++it) { const float mid = 0.5f * (lo + hi); (minClearance(mid) >= p.frontClearance ? hi : lo) = mid; }
        const float z0 = hi + p.depthOffset;
        const float fittedClearance = minClearance(z0);
        const Mat4 F = placement(z0);
        auto toBind = [&](const Vec3& q) { return Vec3(F * Vec4(q, 1.0f)); };
        for (AccessoryPart& part : front.parts) g::transform(part.bind, F);

        // Nose pads on the nose flanks.
        AccessoryPart pads{"nose_pads"}, padArms{"pad_arms"}, temples{"temples"};
        const float padW = 0.0070f, padL = 0.0120f, padT = 0.0020f;
        std::array<Vec3, 2> padContact{}, restPoint{};
        for (int side = 0; side < 2; ++side) {
            const float s = side == 0 ? 1.0f : -1.0f;
            const Vec3 root = toBind(front.padArmRoot[side]);
            const Vec3 probe(L.midX + s * 0.3f * p.bridgeWidth, root.y, L.sellion.z + 0.002f);
            const BodyContact c = head.closest(probe);
            if (!c.found) { A.error = "spectacles: no nose surface for the pads"; return A; }
            const Vec3 nrm = glm::normalize(c.normal);
            const Vec3 centre = c.point + nrm * (0.5f * padT + p.padClearance);
            padContact[side] = c.point + nrm * p.padClearance;
            Vec3 up = Vec3(0, 1, 0) - nrm * glm::dot(Vec3(0, 1, 0), nrm);
            up = glm::length(up) > 1e-4f ? glm::normalize(up) : Vec3(0, 0, 1);
            const Vec3 across = glm::cross(up, nrm);
            Mat4 B(1.0f);
            B[0] = Vec4(across, 0.0f); B[1] = Vec4(up, 0.0f); B[2] = Vec4(nrm, 0.0f); B[3] = Vec4(centre, 1.0f);
            GarmentMesh pad = g::ellipsoid(Vec3(0.5f * padW, 0.5f * padL, 0.5f * padT), 12, 8);
            g::transform(pad, B);
            g::appendOriented(pads.bind, std::move(pad));
            const float armLength = glm::length(centre - root);
            if (armLength > 0.030f) { A.error = "spectacles: nose pads would need arms longer than 30 mm (frame too far from the nose)"; return A; }
            g::appendOriented(padArms.bind, g::sweep({root, glm::mix(root, centre, 0.5f) + Vec3(0, 0, -0.001f), centre}, g::circleProfile(0.0008f, 8), false, Vec3(0, 1, 0)));
            A.fit.push_back({side == 0 ? "pad_arm_left" : "pad_arm_right", armLength, "m"});
        }

        // Temples.
        const float halfSection = 0.5f * std::sqrt(p.templeWidth * p.templeWidth + p.templeHeight * p.templeHeight);
        for (int side = 0; side < 2; ++side) {
            const float s = side == 0 ? 1.0f : -1.0f;
            const Vec3 H = toBind(front.hinge[side]);
            const Vec3 E = L.earTop[side];
            const Vec3 R(s * (L.skullHalfWidthAboveEar[side] + halfSection + p.templeClearance), E.y + halfSection + p.templeClearance, E.z);
            restPoint[side] = R;
            const float toBend = glm::length(R - H);
            const float drop = p.templeLength - toBend;
            if (drop < 0.015f) { A.error = "spectacles: temples too short to reach behind the ear (" + std::to_string(toBend * 1000.0f) + " mm to the ear)"; return A; }
            std::vector<Vec3> path;
            const int straight = 12, bend = 10;
            for (int i = 0; i <= straight; ++i) path.push_back(glm::mix(H, R, static_cast<float>(i) / straight));
            Vec3 dir = R - H; dir.y = 0.0f; dir = glm::normalize(dir);
            Vec3 q = R;
            for (int i = 1; i <= bend; ++i) {
                const float ang = glm::radians(p.dropAngleDeg) * static_cast<float>(i) / bend;
                q += (dir * std::cos(ang) + Vec3(0, -std::sin(ang), 0)) * (drop / bend);
                path.push_back(q);
            }
            // Keep every point (except at the hinge) clear of the head; smooth between passes.
            for (int pass = 0; pass < 4; ++pass) {
                for (size_t i = 2; i < path.size(); ++i) {
                    const BodyContact c = head.closest(path[i]);
                    const float need = halfSection + p.templeClearance;
                    if (c.found && c.signedDistance < need) path[i] += glm::normalize(c.normal) * (need - c.signedDistance);
                    // Behind the ear (the drop) the temple hugs the head at the same clearance, pulled in by at most 20 mm. A straight drop
                    // splayed 2-3 cm off the narrowing back of the head (visual review, ACCESSORIES_VALIDATION.md section 8).
                    else if (c.found && i > static_cast<size_t>(straight) && p.templeHug)
                        path[i] -= glm::normalize(c.normal) * std::min(c.signedDistance - need, 0.020f);
                }
                if (pass < 3) for (size_t i = 2; i + 1 < path.size(); ++i) path[i] = 0.5f * path[i] + 0.25f * (path[i - 1] + path[i + 1]);
            }
            // Keep the overall length of side: cut or extend the drop along its last direction (hugging changes its arc length).
            {
                float run = 0.0f;
                std::vector<Vec3> cut{path[0]};
                for (size_t i = 1; i < path.size(); ++i) {
                    const float seg = glm::length(path[i] - path[i - 1]);
                    if (run + seg >= p.templeLength) { cut.push_back(path[i - 1] + (path[i] - path[i - 1]) * ((p.templeLength - run) / seg)); run = p.templeLength; break; }
                    run += seg;
                    cut.push_back(path[i]);
                }
                if (run < p.templeLength) cut.back() += glm::normalize(cut.back() - cut[cut.size() - 2]) * (p.templeLength - run);
                path = std::move(cut);
            }
            g::appendOriented(temples.bind, g::sweep(path, g::roundedRectProfile(p.templeHeight, p.templeWidth, 0.45f * std::min(p.templeWidth, p.templeHeight), 2), false, Vec3(0, 1, 0)));
            A.fit.push_back({side == 0 ? "temple_to_bend_left" : "temple_to_bend_right", toBend, "m"});
            A.fit.push_back({side == 0 ? "temple_length_built_left" : "temple_length_built_right", g::polylineLength(path, false), "m"});
        }
        pads.material.material = AccessoryMaterialId::LensClear;
        padArms.material.material = AccessoryMaterialId::PolishedSteel;
        temples.material = frameMaterial;
        for (AccessoryPart& part : front.parts) part.material = part.name == "lenses" ? lensMaterial : frameMaterial;
        A.parts = std::move(front.parts);
        for (AccessoryPart* part : {&pads, &padArms, &temples}) A.parts.push_back(std::move(*part));

        // Binding: rigid, placed by the best fit of its supports (both nose pads, both ear rests, the sellion) on the posed skin; the
        // skin weights at the sellion give the starting rotation and the fallback without a posed body.
        A.contactJoints = {kHead, kNeck};
        A.frame.originBind = L.sellion;
        A.frame.weights = head.transferWeights(rig, L.sellion);
        A.frame.anchorToSurface(head, bind);
        A.frame.addSupport(head, bind, L.sellion);
        for (int side = 0; side < 2; ++side) { A.frame.addSupport(head, bind, padContact[side]); A.frame.addSupport(head, bind, restPoint[side]); }
        // Fit report.
        A.fit.push_back({"sellion_y", L.sellion.y, "m"});
        A.fit.push_back({"sellion_z", L.sellion.z, "m"});
        A.fit.push_back({"front_depth_from_sellion", z0 - L.sellion.z, "m"});
        A.fit.push_back({"front_min_clearance", fittedClearance, "m"});
        A.fit.push_back({"ear_top_left_y", L.earTop[0].y, "m"});
        A.fit.push_back({"ear_top_right_y", L.earTop[1].y, "m"});
        A.fit.push_back({"head_circumference", L.circumference, "m"});
        A.fit.push_back({"frame_total_width", 2.0f * std::abs(toBind(front.hinge[0]).x - L.midX), "m"});
        A.fit.push_back({"sellion_head_weight", [&] { float w = 0; for (int k = 0; k < 4; ++k) if (A.frame.weights.joint[k] == kHead) w += A.frame.weights.weight[k]; return w; }(), ""});
        // Attachment trackers: pad contacts and temple rest points against the skin under them (fitted state = bind pose).
        for (int side = 0; side < 2; ++side) {
            A.trackers.push_back(SurfaceTracker::make(head, bind, padContact[side], side == 0 ? "pad_left" : "pad_right"));
            A.trackers.push_back(SurfaceTracker::make(head, bind, restPoint[side], side == 0 ? "temple_rest_left" : "temple_rest_right"));
        }
        A.ok = true;
        return A;
    }
};

} // namespace clo3d
