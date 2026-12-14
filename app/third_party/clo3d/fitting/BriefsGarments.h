#pragma once
// Briefs sized from SMPL body measurements on the dedicated BriefsPatternGenerator block (front, back, crotch gusset,
// waistband, two leg bindings). BRIEFS_IMPLEMENTATION_AND_VALIDATION.md.
//
// Sizing:
//   * side seam: half width W(d) = G'(d) / 4 -/+ backOffset / 2 (front / back), with G'(d) = trunk girth at the depth
//     x (1 + ease) + collision allowance; the ease ramps from waistEase at the waist to hipEase at the end of the side
//     seam and the width is held below the fullest girth (as the trouser block);
//   * rise: the centre path runs down the front midline (BodyLandmarks::midFrontZ), under the crotch and up the back
//     (the trunk section's back, which bridges the seat), offset by the collision allowance. Its arc length is split
//     into the front panel (waist to gussetFrontReach in front of the crotch point), the gusset (gussetLength) and the
//     back panel (the rest); riseEase scales the front and back lengths.
// Placement (fitting pose MotionController::kTrouserFitClip, legs slightly apart, as the trousers):
//   * along the centre path by arc length, at `clearance` outside the body;
//   * across: on the front / back of the trunk section (a superellipse through the section's extremes, as the trouser
//     block), recessed at the centre to the measured midline; under the crotch straight across;
//   * points away from the midline below the hip joint are rotated with the thigh into the fitting pose;
//   * waistband and leg bindings are placed by continuing their panel's placement beyond the sewn edge.
// The waistband top is an elastic band bound to the body (FitSettings::bandEdges), as the trousers.
//
// A simplified close-fit block from body measurements, not a graded or professionally validated pattern. The fabric is
// the estimated cotton-jersey preset, not a measured textile.
#include "AvatarGarments.h"
#include "../pattern/BriefsPatternGenerator.h"
#include "FabricPresets.h"
#include <array>
#include <functional>

namespace clo3d {

struct BriefsStyle {
    std::string name = "Briefs";
    float waistDrop = 0.06f;          // pattern waist this far below BodyLandmarks::waistBandY
    // Wearing ease (on top of the collision allowance). Measured on all 11 ZD_ECN clips, Accurate, general limits
    // (BRIEFS_IMPLEMENTATION_AND_VALIDATION.md): waist / hip -4% / 0% -> 4 of 11 within (stretch p95 up to 23.8%);
    // 0% / 5% -> 8 of 11; 0% / 8% (chosen) -> 10 of 11 (Spin penetration fraction 2.19%); 2% / 8% -> 11 of 11 but the
    // bound waistband is gathered 4.2% and a leg binding stands off the body (fit p90 26.2 mm). Waist -2% / hip 8% -> Jump
    // and Dance turn over 20%. The solver's cloth is close to inextensible per projection (an estimated preset, not a
    // measured knit), so a negative-ease garment has no stretch reserve for the motion: these briefs are a fitted garment
    // with small positive hip ease, NOT a negative-ease elastane knit.
    float waistEase = 0.0f, hipEase = 0.08f;
    float sideSeam = 0.05f;           // measured: 0.07 -> fitted stretch p95 15.0%, 0.05 -> 14.0% (shorter side, longer leg loop)
    float backOffset = 0.03f;         // back half width minus front half width
    float riseEase = 0.05f;           // front and back centre lengths x (1 + riseEase)
    // Back length x (1 + backRiseEase) on top: the centre path follows the midline under the seat, but away from the
    // midline the back panel wraps around the buttocks, which reach lower (measured in BRIEFS_IMPLEMENTATION_AND_VALIDATION.md).
    float backRiseEase = 0.20f;
    float gussetLength = 0.13f;
    float gussetFrontWidth = 0.076f, gussetMidWidth = 0.066f, gussetBackWidth = 0.096f;
    float gussetFrontReach = 0.05f;   // gusset front seam this far (centre-path arc length) in front of the crotch point
    float frontScoop = 0.35f;         // front leg curve: handle at the side seam, fraction of the curve width
    float backFullness = 0.25f;       // back leg curve: handle at the gusset, fraction of the curve width (seat coverage)
    float waistbandHeight = 0.03f, bindingHeight = 0.016f;
    float clearance = 0.015f;         // initial placement outside the body
    float collisionOffset = 0.008f;   // cloth rests ClothSimSettings::thickness off the skin: allowance 2 pi x this
    FabricPresetId fabric = FabricPresetId::CottonJersey;
    // Bind the waistband where it is placed (true, the trousers) or draw it onto the body while the seams close and bind
    // it then (false, the skirt): a close-fit band smaller than the body cannot slide down.
    bool bindBandAtStart = true;
    bool bindLegOpenings = false;
    bool bandOnBody = true;           // bind the band at the cloth offset from the body (false: up to 3 cm, the trousers)     // also bind the leg-binding tops to the body (elastic leg openings), diagnostic
    static BriefsStyle briefs() { return BriefsStyle{}; }
};

class BriefsGarments {
public:
    // Sagittal centre path (y, z): front waist, down the front, under the crotch, up the back to the back waist.
    struct CentrePath {
        std::vector<Vec2> p;     // (y, z)
        std::vector<float> s;    // cumulative arc length
        float frontEnd = 0.0f, crotch = 0.0f, backStart = 0.0f, total = 0.0f;
        float waistY = 0.0f;
        Vec2 at(float sigma) const {
            if (p.empty()) return Vec2(0.0f);
            if (sigma <= 0.0f) return p.front() + Vec2(-sigma, 0.0f);
            if (sigma >= total) return p.back() + Vec2(sigma - total, 0.0f);
            const size_t i = std::clamp<size_t>(static_cast<size_t>(std::lower_bound(s.begin(), s.end(), sigma) - s.begin()), 1, s.size() - 1);
            const float t = (sigma - s[i - 1]) / std::max(1e-9f, s[i] - s[i - 1]);
            return p[i - 1] + (p[i] - p[i - 1]) * t;
        }
    };

    static CentrePath centrePath(const BodyLandmarks& L, float waistY, float offset) {
        CentrePath c;
        c.waistY = waistY;
        const GirthProfile& T = L.trunk;
        const float yc = L.crotchY;
        auto backZ = [&](float y) { const float yy = std::clamp(y, yc + 0.01f, T.topY); return T.sample(T.cz, yy) - T.sample(T.halfZ, yy) - offset; };
        size_t frontEndIdx = 0, crotchIdx = 0, backStartIdx = 0;
        for (float y = waistY; y > yc + 0.0051f; y -= 0.005f) c.p.push_back(Vec2(y, L.midlineFrontZ(y) + offset));
        c.p.push_back(Vec2(yc + 0.005f, L.midlineFrontZ(yc + 0.005f) + offset));
        frontEndIdx = c.p.size() - 1;
        const Vec2 bottom(yc - offset, L.midlineFrontZ(yc));
        c.p.push_back(bottom);
        crotchIdx = c.p.size() - 1;
        // Under the seat: rounded corner from the crotch point to the back of the section 3 cm above the crotch.
        const float yb = yc + 0.03f;
        const Vec2 b2(yb, backZ(yb)), ctl(yc - offset, backZ(yb));
        for (int k = 1; k <= 12; ++k) {
            const float t = static_cast<float>(k) / 12.0f;
            c.p.push_back(bottom * ((1 - t) * (1 - t)) + ctl * (2.0f * t * (1 - t)) + b2 * (t * t));
        }
        backStartIdx = c.p.size() - 1;
        for (float y = yb + 0.005f; y < waistY - 1e-4f; y += 0.005f) c.p.push_back(Vec2(y, backZ(y)));
        c.p.push_back(Vec2(waistY, backZ(waistY)));
        c.s.assign(c.p.size(), 0.0f);
        for (size_t i = 1; i < c.p.size(); ++i) c.s[i] = c.s[i - 1] + glm::length(c.p[i] - c.p[i - 1]);
        c.total = c.s.back();
        c.frontEnd = c.s[frontEndIdx];
        c.crotch = c.s[crotchIdx];
        c.backStart = c.s[backStartIdx];
        return c;
    }

    // The measured block. Exposed for tests and documentation.
    static BriefsBlock block(const BodyLandmarks& L, const BriefsStyle& st, float spacing = 0.025f) {
        BriefsBlock b;
        b.meshSpacing = spacing;
        b.name = st.name;
        b.sideSeam = st.sideSeam;
        b.backOffset = st.backOffset;
        b.waistbandHeight = st.waistbandHeight;
        b.bindingHeight = st.bindingHeight;
        const float waistY = L.waistBandY - st.waistDrop;
        const float allowance = 2.0f * 3.14159265f * st.collisionOffset;
        float held = 0.0f;
        for (float d = 0.0f; d <= st.sideSeam + 0.5f * b.sampleStep; d += b.sampleStep) {
            const float ease = st.waistEase + (st.hipEase - st.waistEase) * std::clamp(d / std::max(1e-3f, st.sideSeam), 0.0f, 1.0f);
            const float gp = L.trunk.girthAt(waistY - d) * (1.0f + ease) + allowance;
            held = d < 1e-4f ? gp : std::max(held, gp);
            b.sideFront.push_back(0.25f * held - 0.5f * st.backOffset);
        }
        const CentrePath path = centrePath(L, waistY, st.collisionOffset);
        const float front3 = path.crotch - st.gussetFrontReach;
        b.frontLength = front3 * (1.0f + st.riseEase);
        b.gussetLength = st.gussetLength;
        b.backLength = (path.total - front3 - st.gussetLength) * (1.0f + st.riseEase) * (1.0f + st.backRiseEase);
        b.gussetFrontHalf = 0.5f * st.gussetFrontWidth;
        b.gussetMidHalf = 0.5f * st.gussetMidWidth;
        b.gussetBackHalf = 0.5f * st.gussetBackWidth;
        b.frontH2x = st.frontScoop;
        b.backH1x = st.backFullness;
        return b;
    }

    // Placement of the briefs body (front, back, gusset) and of points along its leg openings, shared with the boxer briefs
    // (BoxerBriefsGarments.h). Bind-pose positions; toFitPose turns points below the hip into the trouser fitting pose.
    struct Placement {
        float Sp = 0.0f, crotchY = 0.0f;
        std::function<Vec3(const Vec2&)> front, back, gusset;       // pattern point of that panel -> bind-pose point
        std::function<Vec3(const Vec3&)> toFitPose, trunkOutward, legOutward;
        // As toFitPose, but for a point of the leg on the wearer's side `side`, whose turn with the thigh is at least `minLateral`
        // (toFitPose fades it out near the midline, right for the gusset but not for a leg panel's inner side). Not used by the briefs.
        std::function<Vec3(const Vec3&, float side, float minLateral)> toFitPoseLeg;
        // Leg opening of the wearer's side (+1 left, -1 right) at arc position x from the side seam (front leg curve, gusset side,
        // back leg curve; x in [0, loopLength]), offset `offset` outward from the opening in its panel's pattern plane. Bind pose.
        std::function<Vec3(float side, float x, float offset)> legOpening;
        float loopFront = 0.0f, loopGusset = 0.0f, loopBack = 0.0f;
        float loopLength() const { return loopFront + loopGusset + loopBack; }
    };

    static Placement placement(const BodyLandmarks& L, const BriefsStyle& st, const BriefsBlock& b) {
        Placement out;
        const float waistY = L.waistBandY - st.waistDrop;
        const GirthProfile& T = L.trunk;
        const GirthProfile& G = L.leftLeg;
        const float pi = 3.14159265f, clr = st.clearance, crotchY = L.crotchY;
        const CentrePath path = centrePath(L, waistY, clr);
        const float Sp = b.frontLength + b.gussetLength + b.backLength;
        const float scale = path.total / Sp;
        out.Sp = Sp;
        out.crotchY = crotchY;

        constexpr float kSuper = 2.5f;   // trunk sections as superellipses (TrouserGarments)
        auto superQuarter = [=](float a, float c, float f) {
            constexpr int n = 48;
            std::array<Vec2, n + 1> q;
            std::array<float, n + 1> len{};
            for (int k = 0; k <= n; ++k) {
                const float psi = 0.5f * pi * static_cast<float>(k) / n;
                q[k] = Vec2(a * std::pow(std::max(0.0f, std::cos(psi)), 2.0f / kSuper), c * std::pow(std::max(0.0f, std::sin(psi)), 2.0f / kSuper));
                if (k > 0) len[k] = len[k - 1] + glm::length(q[k] - q[k - 1]);
            }
            const float target = std::clamp(f, 0.0f, 1.0f) * len[n];
            int k = 1;
            while (k < n && len[k] < target) ++k;
            const float t = (target - len[k - 1]) / std::max(1e-9f, len[k] - len[k - 1]);
            return q[k - 1] + (q[k] - q[k - 1]) * t;
        };
        auto smooth = [](float t) { t = std::clamp(t, 0.0f, 1.0f); return t * t * (3.0f - 2.0f * t); };
        // Bind-pose point at pattern centre-path position sigmaP (0 = front waist, Sp = back waist) and lateral offset lat
        // (> 0: the wearer's left).
        auto wrap = [=, &T](float sigmaP, float lat) {
            const float sigma = sigmaP * scale;
            const Vec2 C = path.at(sigma);
            const float y = C.x, zc = C.y;
            const bool frontHalf = sigma < path.crotch;
            const float yy = std::clamp(y, crotchY + 0.01f, T.topY);
            const float a = T.sample(T.halfX, yy) + clr, c = T.sample(T.halfZ, yy) + clr, cz = T.sample(T.cz, yy);
            const float depth = frontHalf ? sigmaP : Sp - sigmaP;
            const float wFull = std::max(0.02f, b.sideWidth(frontHalf, std::clamp(depth, 0.0f, b.sideSeam)));
            const float f = std::clamp(1.0f - std::abs(lat) / wFull, 0.0f, 1.0f);
            const Vec2 e = superQuarter(a, c, f);
            const float sx = lat < 0.0f ? -1.0f : 1.0f;
            Vec3 trunkP;
            if (frontHalf) trunkP = Vec3(sx * e.x, y, cz + e.y - std::max(0.0f, cz + c - zc) * f * f);
            else trunkP = Vec3(sx * e.x, y, cz - e.y + std::max(0.0f, zc - (cz - c)) * f * f);
            const Vec3 bottomP(lat, y, zc);
            const float w = frontHalf ? smooth((sigma - (path.frontEnd - 0.04f)) / 0.04f) : smooth(((path.backStart + 0.04f) - sigma) / 0.04f);
            return trunkP * (1.0f - w) + bottomP * w;
        };
        // Fitting pose: away from the midline, below the hip joint, points turn with the thigh (TrouserGarments).
        const float abduction = ProceduralClipLibrary::kTrouserFitAbduction;
        const Vec3 hip = L.leftHip;
        const float wTop = hip.y, wBottom = crotchY - 0.04f;
        out.toFitPose = [=](const Vec3& p) {
            const float side = p.x < 0.0f ? -1.0f : 1.0f;
            const float wy = smooth((wTop - p.y) / (wTop - wBottom));
            const float wx = smooth((std::abs(p.x) - 0.02f) / 0.05f);
            const float ang = side * abduction * wy * wx;
            const float dx = p.x - side * hip.x, dy = p.y - hip.y;
            return Vec3(side * hip.x + std::cos(ang) * dx - std::sin(ang) * dy, hip.y + std::sin(ang) * dx + std::cos(ang) * dy, p.z);
        };
        out.toFitPoseLeg = [=](const Vec3& p, float side, float minLateral) {
            const float wy = smooth((wTop - p.y) / (wTop - wBottom));
            const float wx = std::max(smooth((std::abs(p.x) - 0.02f) / 0.05f), std::clamp(minLateral, 0.0f, 1.0f));
            const float ang = side * abduction * wy * wx;
            const float dx = p.x - side * hip.x, dy = p.y - hip.y;
            return Vec3(side * hip.x + std::cos(ang) * dx - std::sin(ang) * dy, hip.y + std::sin(ang) * dx + std::cos(ang) * dy, p.z);
        };
        out.trunkOutward = [=, &T](const Vec3& x) {
            if (x.y < crotchY + 0.03f) return Vec3(0.0f, -1.0f, 0.0f);
            return Vec3(x.x, 0.0f, x.z - T.sample(T.cz, std::clamp(x.y, crotchY + 0.01f, T.topY)));
        };
        // Pattern-space placement of each body panel (front, back, gusset), before the fitting-pose rotation.
        out.front = [=](const Vec2& q) { return wrap(-q.y, q.x); };
        out.back = [=](const Vec2& q) { return wrap(Sp + q.y, -q.x); };
        out.gusset = [=](const Vec2& q) { return wrap(b.frontLength - q.y, q.x); };
        // Leg openings: from the side seam along the front leg curve, the gusset side and the back leg curve.
        {
            const std::vector<Vec2> legF = BriefsPatternGenerator::legCurvePoints(b, true);    // crotch -> side (+x)
            const std::vector<Vec2> legB = BriefsPatternGenerator::legCurvePoints(b, false);   // crotch -> side (+x)
            const std::vector<Vec2> gSide = BriefsPatternGenerator::gussetSidePoints(b);       // back -> front (+x)
            const auto seg = BriefsPatternGenerator::bindingSegments(b);
            const float lf = seg[0], lg = seg[1], lb = seg[2];
            out.loopFront = lf; out.loopGusset = lg; out.loopBack = lb;
            // Point and outward normal (outline is counter-clockwise: outward = right of the tangent) at arc fraction t.
            auto along = [](const std::vector<Vec2>& c, float t, Vec2& n) {
                const float total = BriefsPatternGenerator::polylineLength(c);
                float target = std::clamp(t, 0.0f, 1.0f) * total, acc = 0.0f;
                for (size_t i = 1; i < c.size(); ++i) {
                    const float l = glm::length(c[i] - c[i - 1]);
                    if (acc + l >= target || i + 1 == c.size()) {
                        const Vec2 d = (c[i] - c[i - 1]) / std::max(l, 1e-9f);
                        n = Vec2(d.y, -d.x);
                        return c[i - 1] + (c[i] - c[i - 1]) * std::clamp((target - acc) / std::max(l, 1e-9f), 0.0f, 1.0f);
                    }
                    acc += l;
                }
                n = Vec2(0.0f, -1.0f);
                return c.back();
            };
            // Near the side seam both ends of the opening are offset straight down (the side seam's direction in both panels),
            // so a panel sewn around it has its two short ends coincide in the placement and its closure seam pairs top to top.
            const float x3 = lf + lg + lb;
            auto endBlend = [=](const Vec2& n, float x) {
                const float w = std::clamp(std::min(x, x3 - x) / 0.04f, 0.0f, 1.0f);
                const Vec2 m = n * w + Vec2(0.0f, -1.0f) * (1.0f - w);
                return m / std::max(1e-6f, glm::length(m));
            };
            const auto frontPlace = out.front, backPlace = out.back, gussetPlace = out.gusset;
            out.legOpening = [=](float side, float x, float offset) {
                Vec2 n;
                if (x <= lf) {          // front leg curve, side seam -> crotch
                    Vec2 p = along(legF, 1.0f - x / lf, n);
                    p += endBlend(n, x) * offset;
                    return frontPlace(Vec2(side * p.x, p.y));       // front: +x is the wearer's left
                }
                if (x <= lf + lg) {     // gusset side, front -> back
                    Vec2 p = along(gSide, 1.0f - (x - lf) / lg, n);
                    p += n * offset;
                    return gussetPlace(Vec2(side * p.x, p.y));
                }
                Vec2 p = along(legB, (x - lf - lg) / lb, n);                 // back leg curve, crotch -> side
                p += endBlend(n, x) * offset;
                return backPlace(Vec2(-side * p.x, p.y));           // back: +x is the wearer's right
            };
            const float cxL = G.sample(G.cx, G.topY), czL = G.sample(G.cz, G.topY);
            out.legOutward = [=](const Vec3& x) { return Vec3(x.x - (x.x < 0.0f ? -cxL : cxL), 0.0f, x.z - czL); };
        }
        return out;
    }

    static AvatarGarment build(const BodyLandmarks& L, const BriefsStyle& st, float spacing = 0.025f) {
        AvatarGarment g;
        const BriefsBlock b = block(L, st, spacing);
        g.pattern = BriefsPatternGenerator::generate(b);
        const float crotchY = L.crotchY;
        const Placement pl = placement(L, st, b);
        const auto toFitPose = pl.toFitPose;
        const auto frontPlace = pl.front, backPlace = pl.back, gussetPlace = pl.gusset;

        PanelArrangement front, back, gus, band, bindL, bindR;
        front.mapping = [=](const Vec2& q) { return toFitPose(frontPlace(q)); };
        back.mapping = [=](const Vec2& q) { return toFitPose(backPlace(q)); };
        gus.mapping = [=](const Vec2& q) { return toFitPose(gussetPlace(q)); };
        front.outwardHint = back.outwardHint = gus.outwardHint = band.outwardHint = pl.trunkOutward;
        {
            const float x1 = b.waistEdgeLength(true), wf0 = b.sideWidth(true, 0.0f), wb0 = b.sideWidth(false, 0.0f);
            band.mapping = [=](const Vec2& q) {
                if (q.x <= x1) return toFitPose(frontPlace(Vec2(wf0 - q.x, q.y)));
                return toFitPose(backPlace(Vec2(wb0 - (q.x - x1), q.y)));
            };
        }
        // Leg bindings: lower edge = the leg opening from the side seam; the binding continues its panel beyond the opening.
        {
            const auto opening = pl.legOpening;
            bindL.mapping = [=](const Vec2& q) { return toFitPose(opening(1.0f, q.x, q.y)); };
            bindR.mapping = [=](const Vec2& q) { return toFitPose(opening(-1.0f, q.x, q.y)); };
            bindL.outwardHint = bindR.outwardHint = pl.legOutward;
        }
        // Panel order matches BriefsPatternGenerator::generate.
        g.sewn = SewnGarmentBuilder::build(g.pattern, {front, back, gus, band, bindL, bindR}, spacing);
        // Initial-penetration direction under the crotch (as the trousers): the setup march moves vertices along the
        // placed normals; under the crotch those point across the narrow gap between the thighs, so march them down.
        for (size_t i = 0; i < g.sewn.placedMesh.vertices.size() && i < g.sewn.placedMesh.normals.size(); ++i) {
            const Vec3& p = g.sewn.placedMesh.vertices[i];
            if (std::abs(p.x) < 0.03f && p.y < crotchY + 0.005f) g.sewn.placedMesh.normals[i] = Vec3(0.0f, -1.0f, 0.0f);
        }
        addDetails(g);
        FabricPresets::apply(FabricPresets::get(st.fabric), g.sim);
        g.sim.postCollisionSeamPasses = 1;            // as the trousers and tees
        g.sim.bodyFrictionSubstepReference = false;   // not evaluated for briefs
        g.fit.bandEdges = {"Waistband Top"};
        if (st.bindLegOpenings) { g.fit.bandEdges.push_back("Leg Binding Left Top"); g.fit.bandEdges.push_back("Leg Binding Right Top"); }
        g.fit.bindBandAtStart = st.bindBandAtStart;
        // Close-fit elastic band: bound ON the body (at the cloth offset), not where it was placed (FitSettings::bandMaxOffset
        // clamps the bound offset; the trousers keep up to 3 cm).
        g.fit.bandMaxOffset = st.bandOnBody ? g.sim.thickness : 0.03f;
        g.fitPoseClip = MotionController::kTrouserFitClip;
        return g;
    }

    static AvatarGarment briefs(const BodyLandmarks& L, float spacing = 0.025f) { return build(L, BriefsStyle::briefs(), spacing); }

    // Render-only details: seam lines, the waistband's elastic-casing stitch rows and a cover stitch along each leg
    // binding. None of it is simulated.
    static void addDetails(AvatarGarment& g) {
        GarmentDetails& D = g.details;
        const SewnGarment& s = g.sewn;
        D.addSeamLines(s, g.pattern);
        auto all = [](size_t) { return true; };
        for (const char* e : {"Waistband Top", "Band Front", "Band Back"}) D.addEdgeOffset(s, e, 0.005f, all, 0.004f);
        for (const char* e : {"Leg Binding Left Top", "Leg Binding Right Top"}) D.addEdgeOffset(s, e, 0.004f, all, 0.003f);
    }
};

} // namespace clo3d
