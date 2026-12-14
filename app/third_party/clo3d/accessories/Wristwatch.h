#pragma once
// Wristwatch: construction and fit (ACCESSORIES_ARCHITECTURE.md, "Wristwatch"; sources in ACCESSORIES_RESEARCH.md).
//
// Defaults are common catalogue values, ESTIMATED: 38 mm case, 10 mm thick, 20 mm lug width (strap about half the case diameter,
// a trade rule of thumb), 2.5 mm leather-like strap. Worn `wristOffset` (25 mm) proximal of the SMPL wrist joint, where the measured
// forearm section is near its smallest (ACCESSORIES_ARCHITECTURE.md, anchor table).
//
// Orientation: the strap wraps the forearm, so the 12-6 line is circumferential and the crown (3 o'clock) points along the forearm.
// Left wrist: crown toward the hand. Right wrist: crown toward the elbow (a standard watch worn on the right). The face sits on the
// dorsal side of the forearm as measured in the bind pose (SMPL's T-pose has the palms down); `rotationDeg` turns it about the forearm.
//
// Construction (watch-local: +X toward 3 o'clock, +Y toward 12, +Z out of the face, origin on the skin under the case centre):
//   case, bezel, dial, 12 hour markers, hour/minute hands (10:10), crystal (built, not drawn: no transparency), crown, 4 lugs.
// Fit: the case is lifted along its face normal until its closest point is `caseClearance` off the skin. The strap runs from the
// 12 lugs around the underside to the 6 lugs on the convex hull of the measured wrist section, offset by clearance plus half its
// thickness, then pushed out wherever the 3D forearm (which widens toward the elbow) is closer; a buckle frame sits on the underside.
// Binding: case parts are Rigid (skin weights at the case centre); strap and buckle are Skinned (each vertex carries the weights at its
// closest forearm point), so the strap follows the skin through wrist flexion and the case stays rigid. Where the two meet (the lugs)
// they can separate: that gap is measured every frame (lugGap), not hidden.
#include "AccessoryAnchors.h"
#include "AccessoryInstance.h"

namespace clo3d {

enum class WatchCaseShape : uint8_t { Round = 0, Square };
inline const char* watchCaseShapeKey(WatchCaseShape s) { return s == WatchCaseShape::Square ? "square" : "round"; }
inline WatchCaseShape watchCaseShapeFromKey(const std::string& k) { return k == "square" ? WatchCaseShape::Square : WatchCaseShape::Round; }

struct WristwatchParams {
    WatchCaseShape caseShape = WatchCaseShape::Round;
    float caseDiameter = 0.038f;    // round: diameter; square: side
    float caseThickness = 0.010f;
    float bezelWidth = 0.0025f;
    float strapWidth = 0.020f;      // = lug width
    float strapThickness = 0.0025f;
    float strapClearance = 0.0010f;
    float caseClearance = 0.0005f;
    float wristOffset = 0.025f;     // proximal of the wrist joint
    float rotationDeg = 0.0f;       // about the forearm
    float hourHandDeg = 305.0f;     // 10:10 display, degrees clockwise from 12
    float minuteHandDeg = 60.0f;
    float lugLeadOut = 0.006f;      // strap arc starts this far from each lug, after a 3 mm tangent lead-out (0.004 + no smoothing: original strap)
    bool strapSmoothing = true;
    bool operator==(const WristwatchParams&) const = default;

    std::string validate() const {
        auto in = [](float v, float lo, float hi) { return std::isfinite(v) && v >= lo && v <= hi; };
        if (!in(caseDiameter, 0.024f, 0.050f)) return "case diameter outside 24-50 mm";
        if (!in(caseThickness, 0.005f, 0.018f)) return "case thickness outside 5-18 mm";
        if (!in(bezelWidth, 0.0008f, 0.006f) || bezelWidth > 0.2f * caseDiameter) return "bezel width out of range";
        if (!in(strapWidth, 0.010f, 0.026f) || strapWidth > caseDiameter) return "strap width outside 10-26 mm or wider than the case";
        if (!in(strapThickness, 0.0012f, 0.005f)) return "strap thickness outside 1.2-5 mm";
        if (!in(strapClearance, 0.0f, 0.006f) || !in(caseClearance, 0.0f, 0.006f)) return "clearance out of range";
        if (!in(wristOffset, 0.0f, 0.06f)) return "wrist offset outside 0-60 mm";
        if (!in(rotationDeg, -60.0f, 60.0f)) return "rotation outside +-60 deg";
        if (!std::isfinite(hourHandDeg) || !std::isfinite(minuteHandDeg)) return "hand angle not finite";
        if (!in(lugLeadOut, 0.002f, 0.015f)) return "lug lead-out outside 2-15 mm";
        return {};
    }
};

class WristwatchFactory {
public:
    // Watch-local parts (case side), deterministic and independent of the avatar.
    static std::vector<AccessoryPart> buildCase(const WristwatchParams& p, Vec3& lug12, Vec3& lug6) {
        namespace g = accessory_geometry;
        const float R = 0.5f * p.caseDiameter, T = p.caseThickness, bw = p.bezelWidth;
        const bool round = p.caseShape == WatchCaseShape::Round;
        auto outline = [&](float r, int n) { return round ? g::circleProfile(r, n) : g::roundedRectProfile(2.0f * r, 2.0f * r, std::min(0.004f, 0.3f * r), 6); };
        AccessoryPart body{"case"}, bezel{"bezel"}, dial{"dial"}, markers{"markers"}, hands{"hands"}, crystal{"crystal"}, crown{"crown"}, lugs{"lugs"};
        g::appendOriented(body.bind, g::extrude(outline(R, 64), 0.0f, 0.75f * T));
        // Bezel ring on the case top.
        {
            std::vector<Vec3> path;
            for (const Vec2& q : outline(R - 0.5f * bw, 64)) path.push_back(Vec3(q, 0.86f * T));
            g::appendOriented(bezel.bind, g::sweep(path, g::roundedRectProfile(0.22f * T, bw, 0.3f * std::min(bw, 0.22f * T), 2), true, Vec3(0, 0, 1), true));
        }
        const float rd = R - bw;
        g::appendOriented(dial.bind, g::extrude(outline(rd, 64), 0.70f * T, 0.765f * T));
        for (int h = 0; h < 12; ++h) {
            const float ang = glm::radians(30.0f * h);
            GarmentMesh mk = g::box(Vec3(0.0004f, (h % 3 == 0 ? 0.0018f : 0.0012f), 0.0003f));
            const Vec3 at(0.80f * rd * std::sin(ang), 0.80f * rd * std::cos(ang), 0.7675f * T + 0.0003f);
            g::transform(mk, glm::translate(Mat4(1.0f), at) * glm::rotate(Mat4(1.0f), -ang, Vec3(0, 0, 1)));
            g::appendOriented(markers.bind, std::move(mk));
        }
        auto hand = [&](float deg, float length, float width, float z) {
            GarmentMesh m = g::box(Vec3(0.5f * width, 0.5f * length, 0.00025f));
            g::transform(m, glm::rotate(Mat4(1.0f), -glm::radians(deg), Vec3(0, 0, 1)) * glm::translate(Mat4(1.0f), Vec3(0.0f, 0.5f * length - 0.0015f, z)));
            g::appendOriented(hands.bind, std::move(m));
        };
        hand(p.hourHandDeg, 0.50f * rd, 0.0014f, 0.776f * T);
        hand(p.minuteHandDeg, 0.75f * rd, 0.0009f, 0.782f * T);
        g::appendOriented(hands.bind, g::extrude(g::circleProfile(0.0011f, 12), 0.765f * T, 0.79f * T));
        g::appendOriented(crystal.bind, g::extrude(outline(rd + 0.3f * bw, 64), 0.80f * T, 0.92f * T));
        crystal.renderable = false;
        {
            GarmentMesh c = g::extrude(g::circleProfile(0.0022f, 16), 0.0f, 0.0045f);
            g::transform(c, glm::translate(Mat4(1.0f), Vec3(R - 0.001f, 0.0f, 0.42f * T)) * glm::rotate(Mat4(1.0f), 0.5f * g::kPi, Vec3(0, 1, 0)));
            g::appendOriented(crown.bind, std::move(c));
        }
        const float lugLen = 0.007f, lugT = 0.0022f;
        for (int end = 0; end < 2; ++end)
            for (int sx = 0; sx < 2; ++sx) {
                GarmentMesh lug = g::box(Vec3(0.5f * lugT, 0.5f * lugLen + 0.0015f, 0.24f * T));
                const float sy = end == 0 ? 1.0f : -1.0f, xs = sx == 0 ? 1.0f : -1.0f;
                g::transform(lug, glm::translate(Mat4(1.0f), Vec3(xs * (0.5f * p.strapWidth + 0.5f * lugT), sy * (R + 0.5f * lugLen - 0.0015f), 0.38f * T)));
                g::appendOriented(lugs.bind, std::move(lug));
            }
        lug12 = Vec3(0.0f, R + lugLen - 0.0025f, 0.33f * T);
        lug6 = Vec3(0.0f, -(R + lugLen - 0.0025f), 0.33f * T);
        std::vector<AccessoryPart> parts;
        for (AccessoryPart* q : {&body, &bezel, &dial, &markers, &hands, &crystal, &crown, &lugs}) parts.push_back(std::move(*q));
        return parts;
    }

    static AccessoryAssembly build(const WristwatchParams& p, AccessorySide side, const GarmentMesh& bind, const CharacterRig& rig,
                                   const AccessoryMaterialSlot& caseMat, const AccessoryMaterialSlot& strapMat, const AccessoryMaterialSlot& dialMat) {
        namespace g = accessory_geometry;
        AccessoryAssembly A;
        A.kind = AccessoryKind::Wristwatch;
        if (const std::string e = p.validate(); !e.empty()) { A.error = "wristwatch: " + e; return A; }
        const bool left = side == AccessorySide::Left;
        const int elbow = left ? kLeftElbow : kRightElbow, wrist = left ? kLeftWrist : kRightWrist, handJ = left ? kLeftHand : kRightHand;
        BodyRegion arm;
        A.contactJoints = {elbow, wrist, handJ};
        if (!arm.build(bind, rig, A.contactJoints)) { A.error = "wristwatch: no forearm surface"; return A; }
        const Vec3 axis = glm::normalize(rig.restJoints[wrist] - rig.restJoints[elbow]);   // toward the hand
        const Vec3 c0 = rig.restJoints[wrist] - axis * p.wristOffset;
        const PlaneSection sec = sectionSurface(bind.vertices, bind.indices, c0, axis, 0.08f, segmentTriangleMask(bind, rig, {elbow, wrist}));
        const SectionLoop* loop = nearestLoop(sec, c0);
        if (!loop || !loop->closed) { A.error = "wristwatch: no closed forearm section at the watch position"; return A; }
        const std::vector<Vec2> hull = convexHull(loop->planar);
        Vec2 hc(0.0f);
        for (const Vec2& q : hull) hc += q;
        hc /= static_cast<float>(hull.size());
        // Plane basis: sec.u, sec.v (v is up for a near-horizontal forearm). The face direction: v turned by rotationDeg about the axis.
        const float rot = glm::radians(p.rotationDeg);
        const Vec2 dir2(std::sin(rot), std::cos(rot));
        // Hull point along dir2 from the hull centroid.
        Vec2 s2 = hc;
        for (size_t i = 0; i < hull.size(); ++i) {
            const Vec2 a = hull[i] - hc, b = hull[(i + 1) % hull.size()] - hc;
            const float den = dir2.x * (b.y - a.y) - dir2.y * (b.x - a.x);
            if (std::abs(den) < 1e-12f) continue;
            const float t = (a.x * (b.y - a.y) - a.y * (b.x - a.x)) / den;
            const float u = (dir2.x * a.y - dir2.y * a.x) / -den;
            if (t > 0.0f && u >= 0.0f && u <= 1.0f) { s2 = hc + dir2 * t; break; }
        }
        auto toWorld = [&](const Vec2& q) { return c0 + sec.u * q.x + sec.v * q.y; };
        const Vec3 S = toWorld(s2);
        const Vec3 n = glm::normalize(sec.u * dir2.x + sec.v * dir2.y);
        const Vec3 e3 = left ? axis : -axis;
        const Vec3 e12 = glm::normalize(glm::cross(n, e3));
        Mat4 B(1.0f);
        B[0] = Vec4(e3, 0.0f); B[1] = Vec4(e12, 0.0f); B[2] = Vec4(n, 0.0f); B[3] = Vec4(S, 1.0f);

        Vec3 lug12, lug6;
        std::vector<AccessoryPart> caseParts = buildCase(p, lug12, lug6);
        auto minCaseClearance = [&](float lift) {
            const Mat4 M = B * glm::translate(Mat4(1.0f), Vec3(0, 0, lift));
            float m = 1e9f;
            for (const AccessoryPart& q : caseParts)
                if (q.name == "case" || q.name == "lugs" || q.name == "crown")
                    for (const Vec3& v : q.bind.vertices) m = std::min(m, arm.closest(Vec3(M * Vec4(v, 1.0f))).signedDistance);
            return m;
        };
        float lo = -0.005f, hi = 0.025f;
        if (minCaseClearance(hi) < p.caseClearance) { A.error = "wristwatch: case cannot clear the wrist"; return A; }
        for (int it = 0; it < 32; ++it) { const float mid = 0.5f * (lo + hi); (minCaseClearance(mid) >= p.caseClearance ? hi : lo) = mid; }
        const float lift = hi;
        const Mat4 M = B * glm::translate(Mat4(1.0f), Vec3(0, 0, lift));
        for (AccessoryPart& q : caseParts) g::transform(q.bind, M);
        const Vec3 L12 = Vec3(M * Vec4(lug12, 1.0f)), L6 = Vec3(M * Vec4(lug6, 1.0f));

        // Strap path: offset hull, bottom arc between the lugs.
        const float off = p.strapClearance + 0.5f * p.strapThickness;
        auto planar = [&](const Vec3& w) { const Vec3 d = w - c0; return Vec2(glm::dot(d, sec.u), glm::dot(d, sec.v)); };
        std::vector<Vec2> ring = offsetResample(hull, off, 120);
        // Tensioned strap: its centre line is the convex hull of the offset wrist outline AND the lug points. Below the case the wrist is
        // narrower than the lug span, so following the outline made the strap dive inward under each lug and bulge out again (visual
        // review). A strap under tension spans straight from the lug to where it meets the wrist.
        if (p.strapSmoothing) {
            std::vector<Vec2> pts = ring;
            for (const Vec3& q : {L12, L6, L12 + e12 * 0.003f, L6 - e12 * 0.003f}) pts.push_back(planar(q));
            ring = offsetResample(convexHull(pts), 0.0f, 120);
        }
        auto nearestIdx = [&](const Vec2& q) { size_t b = 0; float bd = 1e9f; for (size_t i = 0; i < ring.size(); ++i) { const float d = glm::length(ring[i] - q); if (d < bd) { bd = d; b = i; } } return b; };
        const size_t i12 = nearestIdx(planar(L12)), i6 = nearestIdx(planar(L6));
        auto arc = [&](bool forward) {
            std::vector<size_t> idx;
            for (size_t i = i12;; i = forward ? (i + 1) % ring.size() : (i + ring.size() - 1) % ring.size()) { idx.push_back(i); if (i == i6) break; }
            return idx;
        };
        const std::vector<size_t> af = arc(true), ab = arc(false);
        auto meanUp = [&](const std::vector<size_t>& idx) { float m = 0; for (size_t i : idx) m += glm::dot(ring[i] - hc, dir2); return m / idx.size(); };
        const std::vector<size_t>& bottom = meanUp(af) < meanUp(ab) ? af : ab;
        std::vector<Vec3> path{L12};
        for (size_t i : bottom) {
            const Vec3 w = toWorld(ring[i]);
            if (glm::length(w - L12) > p.lugLeadOut && glm::length(w - L6) > p.lugLeadOut) path.push_back(w);
        }
        path.push_back(L6);
        // The strap leaves each lug along the case's 12-6 line (tangent lead-out) before turning down onto the wrist. Joining the lug
        // straight to the nearest hull point left a sharp V kink at both lugs (visual review, ACCESSORIES_VALIDATION.md section 8).
        if (p.lugLeadOut > 0.004f) {
            path.insert(path.begin() + 1, L12 + e12 * 0.003f);
            path.insert(path.end() - 1, L6 - e12 * 0.003f);
        }
        // Push the strap (centre and both edges) clear of the 3D forearm; with smoothing, Laplacian passes between push-outs (the lug
        // points and their lead-out points stay fixed).
        const float need = p.strapClearance + 0.5f * p.strapThickness;
        const size_t fixedEnds = p.lugLeadOut > 0.004f ? 2 : 1;
        for (int pass = 0; pass < (p.strapSmoothing ? 8 : 4); ++pass) {
            if (p.strapSmoothing && pass < 7) {
                const std::vector<Vec3> prev = path;
                for (size_t i = fixedEnds; i + fixedEnds < path.size(); ++i) path[i] = 0.5f * prev[i] + 0.25f * (prev[i - 1] + prev[i + 1]);
            }
            for (size_t i = fixedEnds; i + fixedEnds < path.size(); ++i) {
                float deficit = 0.0f; Vec3 dirOut(0.0f);
                for (float e : {-0.5f, 0.0f, 0.5f}) {
                    const BodyContact c = arm.closest(path[i] + axis * (e * p.strapWidth));
                    if (c.found && need - c.signedDistance > deficit) { deficit = need - c.signedDistance; dirOut = glm::normalize(c.normal); }
                }
                if (deficit > 0.0f) path[i] += dirOut * deficit;
            }
        }
        AccessoryPart strap{"strap"}, buckle{"buckle"};
        strap.binding = buckle.binding = AccessoryBinding::Skinned;
        g::appendOriented(strap.bind, g::sweep(path, g::roundedRectProfile(p.strapWidth, p.strapThickness, 0.45f * p.strapThickness, 2), false, axis, true));
        // Buckle frame at the strap's lowest point (opposite the face).
        size_t ib = 1;
        float lowest = 1e9f;
        for (size_t i = 1; i + 1 < path.size(); ++i) { const float h = glm::dot(path[i] - S, n); if (h < lowest) { lowest = h; ib = i; } }
        {
            // A tang buckle rides on the strap's OUTER face (the strap end passes through it); its frame wire, radius 0.7 mm, rests on
            // that face. A frame wrapped right round the strap would need a gap under the strap that a worn strap does not have.
            const Vec3 tangent = glm::normalize(path[ib + 1] - path[ib - 1]);
            Vec3 radial = glm::normalize(glm::cross(tangent, axis));
            if (glm::dot(radial, path[ib] - toWorld(hc)) < 0.0f) radial = -radial;
            const Vec3 P = path[ib] + radial * (0.5f * p.strapThickness + 0.0015f);
            std::vector<Vec3> frame;
            for (const Vec2& q : g::roundedRectProfile(p.strapWidth + 0.003f, 0.0016f, 0.0007f, 3)) frame.push_back(P + axis * q.x + radial * q.y);
            g::appendOriented(buckle.bind, g::sweep(frame, g::circleProfile(0.0007f, 8), true, tangent, true));
        }
        for (AccessoryPart* q : {&strap, &buckle}) q->bindToSurface(arm, bind, rig);
        strap.material = strapMat;
        buckle.material.material = AccessoryMaterialId::BrushedSteel;
        for (AccessoryPart& q : caseParts) {
            if (q.name == "dial") q.material = dialMat;
            else if (q.name == "crystal") q.material.material = AccessoryMaterialId::LensClear;
            else if (q.name == "hands" || q.name == "markers") q.material.material = AccessoryMaterialId::PolishedSteel;
            else q.material = caseMat;
        }
        A.parts = std::move(caseParts);
        A.parts.push_back(std::move(strap));
        A.parts.push_back(std::move(buckle));
        A.frame.originBind = S;
        A.frame.weights = arm.transferWeights(rig, S);
        A.frame.anchorToSurface(arm, bind);
        // Supports: the skin under the case centre and under its four edges (12, 3, 6, 9).
        {
            const float R = 0.5f * p.caseDiameter;
            A.frame.addSupport(arm, bind, S);
            for (const Vec3& d : {e12, -e12, e3, -e3}) A.frame.addSupport(arm, bind, S + d * R);
        }
        float wElbow = 0.0f, wWrist = 0.0f;
        for (int k = 0; k < 4; ++k) { if (A.frame.weights.joint[k] == elbow) wElbow += A.frame.weights.weight[k]; if (A.frame.weights.joint[k] == wrist) wWrist += A.frame.weights.weight[k]; }
        A.fit = {{"wrist_girth_hull", loop->hullPerimeter, "m"}, {"wrist_girth_path", loop->pathLength, "m"}, {"case_lift", lift, "m"},
                 {"strap_path_length", g::polylineLength(path, false), "m"}, {"case_weight_elbow", wElbow, ""}, {"case_weight_wrist", wWrist, ""}};
        A.trackers.push_back(SurfaceTracker::make(arm, bind, S + n * lift, "case_back"));
        A.bindPoints = {{"lug12", L12}, {"lug6", L6}};
        A.ok = true;
        return A;
    }

    // Strap-to-lug separation in the current pose: distance from each strap end (centre of its end cap) to the lug attachment point
    // carried by the rigid case. Both are 0 in the fitted state by construction.
    static std::array<float, 2> lugGap(const AccessoryAssembly& A) {
        const AccessoryPart* strap = A.part("strap");
        if (!strap || strap->posed.vertices.size() < 2) return {0.0f, 0.0f};
        const size_t n = strap->posed.vertices.size();
        // sweep() appends the two cap centres last: [n-2] = path start (12 lug), [n-1] = path end (6 lug).
        const Vec3 l12 = Vec3(A.posedFrame * Vec4(A.bindPoint("lug12"), 1.0f)), l6 = Vec3(A.posedFrame * Vec4(A.bindPoint("lug6"), 1.0f));
        return {glm::length(strap->posed.vertices[n - 2] - l12), glm::length(strap->posed.vertices[n - 1] - l6)};
    }
};

} // namespace clo3d
