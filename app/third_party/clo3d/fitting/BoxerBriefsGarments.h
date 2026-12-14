#pragma once
// Boxer briefs on BoxerBriefsPatternGenerator: a trouser-style construction (TrouserGarments block and placement) with a crotch
// gusset, sized from SMPL body measurements. BOXER_BRIEFS_IMPLEMENTATION_AND_VALIDATION.md.
//
// Sizing: TrouserGarments::block with a close-fit boxer-brief TrouserStyle (short inseam, small positive ease: see the briefs
// for why the ease is not negative). Placement: the leg panels use TrouserGarments::arrangements unchanged (a leg mapping is
// defined over its whole pattern frame, so the cut corner simply is not used); the gusset is placed from its four corners,
// which are the leg panels' own placed cut points, bowed down under the crotch; each hem band continues its leg panels below
// the hem. The elastic waistband is bound on the body (as the briefs).
//
// A simplified close-fit block from body measurements, not a graded or professionally validated pattern. Fabric: the
// estimated cotton-jersey preset, not a measured textile.
#include "TrouserGarments.h"
#include "../pattern/BoxerBriefsPatternGenerator.h"

namespace clo3d {

struct BoxerBriefsStyle {
    TrouserStyle trouser = trouserDefaults();
    float frontCut = 0.05f, backCut = 0.06f, inseamCut = 0.05f;   // gusset cuts (BoxerBriefsBlock)
    float gussetLengthScale = 1.15f;  // measured: 1.0 -> gusset fitted stretch p95 22.7%, 1.15 -> 10.1% (with 5 cm crotch room)
    float gussetTipWidth = 0.0f;      // 0 = diamond gusset; > 0 = blunt-tipped hexagon (2026-11-12 controlled experiment)
    // Diamond gusset width (2026-11-12 experiment): 0 (default) = the width follows the cuts, so it narrows as thigh ease
    // widens the leg at the crotch; > 0 = the inseam cut depth is solved for this width (inseamCut is then ignored), which
    // decouples the gusset width from the thigh ease. Boxer briefs only; the trouser block and placement are unchanged.
    float gussetWidth = 0.0f;
    // Centre waist extension (2026-11-12 waist/hip investigation; BoxerBriefsBlock): extra rise of the panels' waist line at the
    // centre front / centre back; 0 = the trouser waist line (the construction before 2026-11-12, fingerprint c47af73500963583).
    // Measured: the trouser block's centre path (centre seams + crotch curves + gusset) was 5.5% shorter than the body's
    // mid-sagittal crotch length at the cloth offset while the side seams sat at length, so the centre lines carried 8-14%
    // and the fitted p95 was 11.5%. 1.5 / 2.5 cm: fitted p95 9.29-9.40% in six runs (both processing orders, mirrored meshes,
    // a doubled fit); 1.0 / 1.5 cm: 9.21-9.92% with the crotch seams up to 28% in one order (not chosen).
    float centreFrontExtension = 0.015f, centreBackExtension = 0.025f;
    // Crotch-curve depths of the front and back panels (TrouserBlock fields; these defaults are the TrouserBlock defaults, so
    // the default build is unchanged). Set on this garment's block only; the shared placement reads them through innerWidth.
    float crotchCurveHeightFront = 0.08f, crotchCurveHeightBack = 0.10f;
    float hemBandHeight = 0.02f;
    float gussetDrop = 0.012f;        // gusset centre placed this far below the crotch point
    bool bandOnBody = true;           // elastic waistband bound at the cloth offset from the body (as the briefs)
    // Directional knit material and panel grain parameters
    bool useOrthotropicKnit = false;
    bool useAlternativeElasticWaistband = false; // true = Material B2 (woven elastic webbing), false = Material B1 (baseline self-fabric loop)
    FabricTensileCurve courseCurve;
    FabricTensileCurve waleCurve;
    float courseStretchStiffness = 1500.0f;
    float waleStretchStiffness = 1500.0f;
    float shearStiffness = 250.0f;
    float courseBending = 4e-6f;
    float waleBending = 4e-6f;
    static TrouserStyle trouserDefaults() {
        TrouserStyle s;
        s.name = "Boxer briefs";
        s.waistDrop = 0.05f;
        s.inseam = 0.13f;             // hem 13 cm below the crotch point
        s.riseBelowCrotch = 0.05f;    // crotch room: measured 0.02 -> fitted p95 16.5%, 0.035 -> 14.0%, 0.05 -> 13.1%
        s.waistEase = 0.04f;          // measured with 5 cm crotch room and gusset 1.15: 0 -> 11.9%, 0.04 -> 11.5% (band 15.1% -> 13.2%)
        s.hipEase = 0.08f;
        s.thighEase = 0.04f;
        s.openingEase = 0.04f;        // hem = leg girth there x 1.04 + allowance
        s.centreBackRaise = 0.03f;
        s.waistbandHeight = 0.03f;
        s.fabric = FabricPresetId::CottonJersey;
        s.jeansDetails = false;
        return s;
    }
    static BoxerBriefsStyle boxerBriefs() { return BoxerBriefsStyle{}; }
};

class BoxerBriefsGarments {
public:
    static BoxerBriefsBlock block(const BodyLandmarks& L, const BoxerBriefsStyle& st) {
        BoxerBriefsBlock bb;
        bb.name = st.trouser.name;
        bb.trouser = TrouserGarments::block(L, st.trouser);
        bb.trouser.crotchCurveHeightFront = st.crotchCurveHeightFront;
        bb.trouser.crotchCurveHeightBack = st.crotchCurveHeightBack;
        bb.frontCut = st.frontCut;
        bb.backCut = st.backCut;
        bb.inseamCut = st.inseamCut;
        bb.gussetLengthScale = st.gussetLengthScale;
        bb.gussetTipWidth = st.gussetTipWidth;
        bb.hemBandHeight = st.hemBandHeight;
        bb.centreFrontExtension = st.centreFrontExtension;
        bb.centreBackExtension = st.centreBackExtension;
        // NaN when the width cannot be reached: validate() then reports the block as invalid.
        if (st.gussetWidth > 0.0f) bb.inseamCut = BoxerBriefsPatternGenerator::inseamCutForGussetWidth(bb, st.gussetWidth);
        return bb;
    }

    static AvatarGarment build(const BodyLandmarks& L, const BoxerBriefsStyle& st, float spacing = 0.025f) {
        using P = BoxerBriefsPatternGenerator;
        AvatarGarment g;
        const BoxerBriefsBlock bb = block(L, st);
        const TrouserBlock& b = bb.trouser;
        g.pattern = P::generate(bb);
        const std::array<PanelArrangement, 5> arr = TrouserGarments::arrangements(L, st.trouser, b);   // FL, FR, BL, BR, waistband
        const float crotchY = L.crotchY;

        // Gusset: corners from the leg panels' placed cut points (left and right panels agree by symmetry; averaged).
        PanelArrangement gus;
        {
            const Vec2 pcF = P::crotchCutPoint(bb, true), pcB = P::crotchCutPoint(bb, false);
            const Vec2 piF = P::inseamCutPoint(bb, true), piB = P::inseamCutPoint(bb, false);
            const Vec3 F3 = 0.5f * (arr[0].mapping(pcF) + arr[1].mapping(pcF));
            const Vec3 B3 = 0.5f * (arr[2].mapping(pcB) + arr[3].mapping(pcB));
            const Vec3 L3 = 0.5f * (arr[0].mapping(piF) + arr[2].mapping(piB));
            const Vec3 R3 = 0.5f * (arr[1].mapping(piF) + arr[3].mapping(piB));
            const P::GussetShape s = P::gussetShape(bb);
            const Vec2 F(0.0f, 0.0f), B(0.0f, -s.length), Lc(s.halfWidth, -s.cornerDepth), Rc(-s.halfWidth, -s.cornerDepth);
            const float target = crotchY - st.gussetDrop;
            const float drop = std::max(0.0f, 0.5f * (F3.y + B3.y) - target);
            if (s.tipHalf > 0.0f) {
                // Hexagon (blunt tips): each half (q.x >= 0 left, < 0 right) is the pentagon F, tip corner, side corner, back
                // tip corner, B, split into three triangles; barycentric in the containing triangle. The tip corners are the
                // leg panels' placed split points Pt. Bowed down as the diamond, zero on the two ends and at the side corners.
                const Vec2 ptF = P::tipCutPoint(bb, true), ptB = P::tipCutPoint(bb, false);
                const Vec3 FL3 = arr[0].mapping(ptF), FR3 = arr[1].mapping(ptF), BL3 = arr[2].mapping(ptB), BR3 = arr[3].mapping(ptB);
                const float t = s.tipHalf, len = s.length, w = s.halfWidth, c = s.cornerDepth;
                gus.mapping = [=](const Vec2& q) {
                    const bool left = q.x >= 0.0f;
                    const float sx = left ? 1.0f : -1.0f;
                    const Vec2 P2[5] = {F, Vec2(sx * t, 0.0f), Vec2(sx * w, -c), Vec2(sx * t, -len), B};
                    const Vec3 P3[5] = {F3, left ? FL3 : FR3, left ? L3 : R3, left ? BL3 : BR3, B3};
                    const int tri[3][3] = {{0, 1, 2}, {0, 2, 4}, {4, 2, 3}};
                    int best = 0;
                    float bestMin = -1e9f, bw[3] = {1.0f, 0.0f, 0.0f};
                    for (int k = 0; k < 3; ++k) {
                        const Vec2 a = P2[tri[k][0]], v0 = P2[tri[k][1]] - a, v1 = P2[tri[k][2]] - a, v2 = q - a;
                        const float d00 = glm::dot(v0, v0), d01 = glm::dot(v0, v1), d11 = glm::dot(v1, v1), d20 = glm::dot(v2, v0), d21 = glm::dot(v2, v1);
                        const float den = std::max(1e-12f, d00 * d11 - d01 * d01);
                        const float w1 = (d11 * d20 - d01 * d21) / den, w2 = (d00 * d21 - d01 * d20) / den, w0 = 1.0f - w1 - w2;
                        const float mn = std::min({w0, w1, w2});
                        if (mn > bestMin) { bestMin = mn; best = k; bw[0] = w0; bw[1] = w1; bw[2] = w2; }
                    }
                    Vec3 p = P3[tri[best][0]] * bw[0] + P3[tri[best][1]] * bw[1] + P3[tri[best][2]] * bw[2];
                    const float sAlong = std::clamp(-q.y / len, 0.0f, 1.0f), lat = std::clamp(std::abs(q.x) / w, 0.0f, 1.0f);
                    p.y -= drop * 4.0f * sAlong * (1.0f - sAlong) * (1.0f - lat);
                    return p;
                };
            } else
            gus.mapping = [=](const Vec2& q) {
                const Vec2 side = q.x >= 0.0f ? Lc : Rc;
                const Vec3 side3 = q.x >= 0.0f ? L3 : R3;
                // Barycentric coordinates in the triangle F, side corner, B.
                const Vec2 v0 = side - F, v1 = B - F, v2 = q - F;
                const float d00 = glm::dot(v0, v0), d01 = glm::dot(v0, v1), d11 = glm::dot(v1, v1), d20 = glm::dot(v2, v0), d21 = glm::dot(v2, v1);
                const float den = std::max(1e-12f, d00 * d11 - d01 * d01);
                const float wSide = (d11 * d20 - d01 * d21) / den, wB = (d00 * d21 - d01 * d20) / den, wF = 1.0f - wSide - wB;
                Vec3 p = F3 * wF + side3 * wSide + B3 * wB;
                const float sAlong = std::clamp(wB + 0.5f * wSide, 0.0f, 1.0f);   // 0 at the front tip, 1 at the back tip
                p.y -= drop * 4.0f * sAlong * (1.0f - sAlong) * (1.0f - std::clamp(wSide, 0.0f, 1.0f));
                return p;
            };
            gus.outwardHint = [](const Vec3&) { return Vec3(0.0f, -1.0f, 0.0f); };
        }
        // Hem bands: lower edge = front hem from the outseam, then back hem to the outseam; y = band height below the hem.
        PanelArrangement hemL, hemR;
        {
            const float wf = b.legWidth(true, b.length), wb = b.legWidth(false, b.length), len = b.length;
            const auto fl = arr[0].mapping, fr = arr[1].mapping, bl = arr[2].mapping, br = arr[3].mapping;
            // Front-left (not mirrored) and back-right (not mirrored) have the inseam at -x; front-right and back-left at +x.
            hemL.mapping = [=](const Vec2& q) {
                if (q.x <= wf) return fl(Vec2(-q.x, -len - q.y));
                return bl(Vec2(wb - (q.x - wf), -len - q.y));
            };
            hemR.mapping = [=](const Vec2& q) {
                if (q.x <= wf) return fr(Vec2(q.x, -len - q.y));
                return br(Vec2(-(wb - (q.x - wf)), -len - q.y));
            };
            hemL.outwardHint = arr[0].outwardHint;
            hemR.outwardHint = arr[1].outwardHint;
        }
        // Panel order matches BoxerBriefsPatternGenerator::generate: FL, FR, BL, BR, gusset, waistband, hem band L, R.
        g.sewn = SewnGarmentBuilder::build(g.pattern, {arr[0], arr[1], arr[2], arr[3], gus, arr[4], hemL, hemR}, spacing);
        // Initial-penetration direction under the crotch: down (as the trousers), for leg panels and the gusset.
        for (size_t i = 0; i < g.sewn.placedMesh.vertices.size() && i < g.sewn.placedMesh.normals.size(); ++i) {
            const Vec3& p = g.sewn.placedMesh.vertices[i];
            const uint32_t pn = g.sewn.vertexPanel[i];
            if ((pn < 4 && std::abs(p.x) < 0.02f && p.y < crotchY) || pn == 4) g.sewn.placedMesh.normals[i] = Vec3(0.0f, -1.0f, 0.0f);
        }
        addDetails(g);
        FabricPresets::apply(FabricPresets::get(st.trouser.fabric), g.sim);
        if (st.useOrthotropicKnit) {
            g.sim.orthotropic = true;
            g.sim.stretchWale = st.waleStretchStiffness;
            g.sim.stretchCourse = st.courseStretchStiffness;
            g.sim.shearStiffness = st.shearStiffness;
            g.sim.bendingWale = st.waleBending;
            g.sim.bendingCourse = st.courseBending;
            g.sim.waleCurve = st.waleCurve;
            g.sim.courseCurve = st.courseCurve;

            // Panel grain direction vectors (BoxerBriefsBlock: 8 panels)
            g.sim.panelGrainDirUV = {
                Vec2(0.0f, 1.0f), // 0: FL (wale runs vertically along leg)
                Vec2(0.0f, 1.0f), // 1: FR (wale runs vertically along leg)
                Vec2(0.0f, 1.0f), // 2: BL (wale runs vertically along leg)
                Vec2(0.0f, 1.0f), // 3: BR (wale runs vertically along leg)
                Vec2(0.0f, 1.0f), // 4: Gusset (wale runs longitudinally)
                Vec2(0.0f, 1.0f), // 5: Waistband (wale runs across height, course along circumference)
                Vec2(0.0f, 1.0f), // 6: Hem band L (wale runs across height, course along hem)
                Vec2(0.0f, 1.0f)  // 7: Hem band R
            };

            if (st.useAlternativeElasticWaistband) {
                // Material 0: Body jersey (Material A: single jersey)
                ClothSimSettings::PhysicalMaterial bodyMat;
                bodyMat.density = 0.16f;
                bodyMat.stretchWale = st.waleStretchStiffness;
                bodyMat.stretchCourse = st.courseStretchStiffness;
                bodyMat.shearStiffness = st.shearStiffness;
                bodyMat.bendingWale = st.waleBending;
                bodyMat.bendingCourse = st.courseBending;
                bodyMat.orthotropic = true;
                bodyMat.waleCurve = st.waleCurve;
                bodyMat.courseCurve = st.courseCurve;

                // Material 1: Waistband elastic webbing (Material B2)
                ClothSimSettings::PhysicalMaterial bandMat;
                bandMat.density = 0.25f;
                bandMat.stretchStiffness = 3500.0f;
                bandMat.stretchWale = 3500.0f;
                bandMat.stretchCourse = 3500.0f;
                bandMat.shearStiffness = 500.0f;
                bandMat.bendingStiffness = 2e-5f;
                bandMat.bendingWale = 2e-5f;
                bandMat.bendingCourse = 2e-5f;
                bandMat.orthotropic = false;

                g.sim.materials = {bodyMat, bandMat};

                const size_t nt = g.sewn.flatMesh.indices.size() / 3;
                g.sewn.triangleMaterial.assign(nt, 0);
                for (size_t t = 0; t < nt; ++t) {
                    uint32_t v0 = g.sewn.flatMesh.indices[3 * t];
                    if (v0 < g.sewn.vertexPanel.size() && g.sewn.vertexPanel[v0] == 5) {
                        g.sewn.triangleMaterial[t] = 1;
                    }
                }
            }
        }
        g.sim.postCollisionSeamPasses = 1;            // as the trousers
        // Corrected body friction reference (2026-11-21, BOXER_BRIEFS_IMPLEMENTATION_AND_VALIDATION.md section 14): the legacy one drags the
        // contact cloth against the body motion every frame. Accurate: Spin penetrating 3.6% -> 1.5% and seam gap 15.9 -> 3.3 mm, stretch p95
        // lower in 7/11 clips; Interactive: Spin penetrating 4.1% -> 1.7%, p95 lower in 9/11. No row newly out of limits
        // (GARMENT_BODY_FRICTION_ROLLOUT.md rule). Static fits are unaffected (still body). Stretch still exceeds 20% in all clips.
        g.sim.bodyFrictionSubstepReference = true;
        g.fit.bandEdges = {"Waistband Top"};
        g.fit.bindBandAtStart = true;
        g.fit.bandMaxOffset = st.bandOnBody ? g.sim.thickness : 0.03f;
        g.fitPoseClip = MotionController::kTrouserFitClip;
        return g;
    }

    static AvatarGarment boxerBriefs(const BodyLandmarks& L, float spacing = 0.025f) { return build(L, BoxerBriefsStyle::boxerBriefs(), spacing); }

    // Render-only details: seam lines, waistband casing rows, a twin-needle row on each hem band. Not simulated.
    static void addDetails(AvatarGarment& g) {
        GarmentDetails& D = g.details;
        const SewnGarment& s = g.sewn;
        D.addSeamLines(s, g.pattern);
        auto all = [](size_t) { return true; };
        for (const char* e : {"Waistband Top", "Band Front Left", "Band Back Left", "Band Back Right", "Band Front Right"}) D.addEdgeOffset(s, e, 0.005f, all, 0.004f);
        for (const char* e : {"Hem Band Left Edge", "Hem Band Right Edge"}) D.addEdgeOffset(s, e, 0.005f, all, 0.004f);
    }
};

} // namespace clo3d
