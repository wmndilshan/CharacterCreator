#pragma once
// Women's blouse sized from SMPL body measurements (BLOUSE_PATTERN_AND_FITTING.md): five panels, set-in elbow-length
// sleeves, front opening held at six buttons, waist shaping through the side seams. Arranged and fitted in the A-pose
// like the set-in tee, with the estimated woven-blouse fabric preset.
//
// Girths: pattern girth = body girth x (1 + ease) + collision allowance (2 pi x 8 mm cloth offset), split equally
// between front (two half-panels) and back: chest from BodyLandmarks::chestCircumference, natural waist from the
// trunk profile minimum (naturalWaistGirth / naturalWaistY), hip from the trunk profile at the hem height.
// A simplified block from body measurements, not a professionally graded or validated pattern.
#include <functional>
#include "AvatarGarments.h"
#include "BodiceArrangement.h"
#include "FabricPresets.h"
#include "../pattern/BlousePatternGenerator.h"

namespace clo3d {

struct BlouseStyle {
    float chestEase = 0.10f, waistEase = 0.10f, hipEase = 0.08f;
    float collisionOffset = 0.008f;
    float hemBelowHip = 0.05f;          // hem this far below the hip joint
    float sleeveEase = 0.35f;           // sleeve width = upper-arm circumference x (1 + ease)
    float elbowOvershoot = 0.02f;       // sleeve ends this far past the elbow joint along the arm
    float neckHalfWidth = 0.080f, frontNeckDepth = 0.10f;
    // 6 buttons: all 11 ZD_ECN clips within limits at Accurate; front gap max 27 mm / mean 11 mm after the fit.
    // 9 buttons reduce the gap (18 / 8 mm) but raised Accurate Jump stretch p95 from 16.4% to 20.2% (over the limit).
    int buttons = 6;
    // FaceBuilder Phase 19: closed placket. A real buttoned front has a ~2 cm button stand: the right front laps over the
    // left, so tension between buttons cannot open a gap wider than the overlap. The simulation has no overlap (the
    // front edges abut at centre front; the stand is render-only), so with only the button pairs sewn the edges parted by
    // up to 27 mm and skin showed between the buttons (FaceBuilder Phase 18 screenshots). closedPlacket fastens the front
    // edges continuously from the top button to the bottom button, the mechanical equivalent of the overlapping stand;
    // the buttons and placket stitching stay render details. Default off: clo3d's own blouse behaviour is unchanged.
    bool closedPlacket = false;
    // CharacterCreator: a shirt worn as a light jacket. openFront fastens nothing, so the two fronts hang free over what is
    // worn below; collarHeight adds a collar band on the neckline (three panels, 0 = none); sleeveTaper narrows the cuff.
    bool openFront = false;
    float collarHeight = 0.0f;
    float sleeveTaper = 0.05f;
    float capEase = 0.04f;          // sleeve head longer than its armhole: gathered (puffed) above ~0.05, flat at 0
    float shoulderExtend = 0.0f;    // the shoulder seam ends this much farther out (dropped) or in
    float shoulderSlope = 0.0f;     // the outer end of the shoulder seam this much lower: sloping shoulders leave no corner
};

class BlouseGarments {
public:
    static BlouseParameters parameters(const BodyLandmarks& L, const BlouseStyle& st) {
        const float allowance = 2.0f * 3.14159265f * st.collisionOffset;
        BlouseParameters p;
        p.base = SetInSleeveTeeParameters::fromBody(L.neckBaseY, L.leftShoulder.x, L.leftShoulder.y, L.upperArmRadius,
                                                    L.chestCircumference, L.hipHalfWidth, L.leftHip.y, st.chestEase);
        SetInSleeveTeeParameters& b = p.base;
        b.armpitX = 0.25f * (L.chestCircumference * (1.0f + st.chestEase) + allowance);
        b.hemY = L.leftHip.y - st.hemBelowHip;
        b.hemX = 0.25f * (L.trunk.girthAt(b.hemY) * (1.0f + st.hipEase) + allowance);
        b.neckHalfWidth = st.neckHalfWidth;
        b.capEase = st.capEase;
        b.shoulderX += st.shoulderExtend;
        b.shoulderY -= st.shoulderSlope;
        b.sleeveWidth = 2.0f * 3.14159265f * L.upperArmRadius * (1.0f + st.sleeveEase);
        b.sleeveHemWidth = b.sleeveWidth * (1.0f - std::clamp(st.sleeveTaper, 0.0f, 0.6f));
        p.frontNeckDepth = st.frontNeckDepth;
        p.waistY = L.naturalWaistY;
        p.waistX = 0.25f * (L.naturalWaistGirth * (1.0f + st.waistEase) + allowance);
        // Elbow length: cap height + underarm length = shoulder-to-elbow distance + overshoot.
        const float armscyeLength = SetInSleeveTeePatternGenerator::armscye(b, 1.0f)->length();
        const float capHeight = SetInSleeveTeePatternGenerator::solveCapHeight(0.5f * b.sleeveWidth, armscyeLength * (1.0f + b.capEase));
        b.sleeveLength = std::max(0.10f, glm::length(L.leftElbow - L.leftShoulder) + st.elbowOvershoot - capHeight);
        return p;
    }

    static float capHeight(const Garment& g) {
        for (const auto& e : g.panels[3].semanticEdges)
            if (e.id.value == SetInSleeveTeePatternGenerator::kCapFront) return static_cast<const BezierCubic2D*>(e.curve.get())->p3.y;
        return 0.0f;
    }

    // `poseJoints`: joints of the A-pose fitting pose (MotionController::kAPoseClip).
    static AvatarGarment blouse(const BodyLandmarks& L, const std::array<Vec3, kSmplJointCount>& poseJoints,
                                const BlouseStyle& st = BlouseStyle{}, float spacing = 0.025f) {
        AvatarGarment g;
        const BlouseParameters p = parameters(L, st);
        const SetInSleeveTeeParameters& b = p.base;
        g.pattern = BlousePatternGenerator::generate(p);
        const float cap = capHeight(g.pattern);
        const bool hasCollar = st.collarHeight > 0.004f;
        if (hasCollar) BlousePatternGenerator::addCollar(g.pattern, p, st.collarHeight);

        // Arrangement as the set-in tee: curved planes in front of / behind the torso, sleeves on cylinders.
        const PanelArrangement front = BodiceArrangement::front(L, b.armpitX), back = BodiceArrangement::back(L, b.armpitX);
        // Panel order: front left, front right, back, left sleeve, right sleeve.
        std::vector<PanelArrangement> arr = {front, front, back,
                                                       BodiceArrangement::sleeve(L, poseJoints, kLeftShoulder, kLeftElbow, 1.0f, b.sleeveWidth, cap),
                                                       BodiceArrangement::sleeve(L, poseJoints, kRightShoulder, kRightElbow, -1.0f, b.sleeveWidth, cap)};
        if (hasCollar) {
            // the band stands on the neckline curves, as in the school frock
            auto band = [](std::shared_ptr<Curve2D> curve, const PanelArrangement& base, std::function<float(float)> param) {
                PanelArrangement a;
                a.mapping = [=](const Vec2& q) { return base.place(curve->evaluate(std::clamp(param(q.x), 0.0f, 1.0f))) + Vec3(0.0f, q.y, 0.0f); };
                a.outwardHint = [](const Vec3& x) { return Vec3(x.x, 0.0f, x.z); };
                return a;
            };
            using BP = BlousePatternGenerator;
            const auto nl = BP::edgeCurve(g.pattern, 0, BP::kFrontNeck), nr = BP::edgeCurve(g.pattern, 1, BP::kFrontNeck), nb = BP::edgeCurve(g.pattern, 2, BP::kNeck);
            const float lf = nl->length(), lb = nb->length();
            arr.push_back(band(nb, back, [lb](float x) { return 0.5f - x / lb; }));
            arr.push_back(band(nl, front, [lf](float x) { return 1.0f - x / lf; }));
            arr.push_back(band(nr, front, [lf](float x) { return -x / lf; }));
        }
        g.sewn = SewnGarmentBuilder::build(g.pattern, arr, spacing);

        // Front opening: keep one sewing pair per button (the pair nearest each button height); the rest of the
        // centre-front edges stay free.
        const float top = BlousePatternGenerator::centreFrontNeckY(p) - 0.025f, bottom = b.hemY + 0.07f;
        std::vector<float> buttonY;
        if (st.openFront) {
            std::vector<SewingPair> kept;
            for (const SewingPair& sp : g.sewn.sewing)
                (sp.seam != BlousePatternGenerator::kFrontOpeningSeam ? kept : g.sewn.basting).push_back(sp);
            g.sewn.sewing = std::move(kept);
            buttonY = BodiceArrangement::evenHeights(top, bottom, st.buttons);
            // tacked while the sleeves are sewn (a free front half folded back over the shoulder and stayed there), then cut
            g.sewn.bastingGap = 0.05f;
            g.sewn.hangers = g.sewn.edgeVertices[{2, BlousePatternGenerator::kNeck}];
            for (size_t side : {0, 1})      // and the sides of the neck, so the collar cannot tip inwards
                for (uint32_t v : g.sewn.edgeVertices[{side, BlousePatternGenerator::kFrontNeck}])
                    if (g.sewn.flatMesh.vertices[v].y > b.neckBaseY - 0.4f * p.frontNeckDepth) g.sewn.hangers.push_back(v);
        } else if (st.closedPlacket) {
            // keep every front-opening pair between the top and bottom button heights; above (neckline) and below (shirt
            // tails) the front stays open
            std::vector<SewingPair> kept;
            for (const SewingPair& sp : g.sewn.sewing) {
                if (sp.seam != BlousePatternGenerator::kFrontOpeningSeam) { kept.push_back(sp); continue; }
                const float y = g.sewn.flatMesh.vertices[sp.a].y;
                if (y <= top + 1e-4f && y >= bottom - 1e-4f) kept.push_back(sp);
            }
            g.sewn.sewing = std::move(kept);
            buttonY = BodiceArrangement::evenHeights(top, bottom, st.buttons);
        } else {
            buttonY = BodiceArrangement::keepFastenerPairs(g.sewn, BlousePatternGenerator::kFrontOpeningSeam,
                                                           BodiceArrangement::evenHeights(top, bottom, st.buttons));
        }

        addDetails(g, p, buttonY);
        g.sim.postCollisionSeamPasses = 1;   // as both tees (armpit pinch)
        FabricPresets::apply(FabricPresets::get(FabricPresetId::WovenBlouse), g.sim);
        g.sim.bodyFrictionSubstepReference = false;  // stays off: Interactive Spin and Pop hits went out of limits (GARMENT_BODY_FRICTION_ROLLOUT.md)
        g.fitPoseClip = MotionController::kAPoseClip;
        return g;
    }

    // Render-only: seam lines, hem / sleeve-hem / neckline (facing) topstitching, placket band stitching on both
    // front edges (the right front laps over the left: women's closure), buttons on the right front.
    static void addDetails(AvatarGarment& g, const BlouseParameters& p, const std::vector<float>& buttonY) {
        GarmentDetails& D = g.details;
        const SewnGarment& s = g.sewn;
        D.hardwareColor = Vec3(0.93f, 0.91f, 0.87f);   // pearl
        D.hardwareRoughness = 0.25f;
        D.addSeamLines(s, g.pattern);
        D.addEdgeOffset(s, "Hem", 0.008f);
        D.addEdgeOffset(s, "Sleeve Hem", 0.010f);
        D.addEdgeOffset(s, "Neckline", 0.006f);
        if (g.pattern.panels.size() > 5) D.addEdgeOffset(s, "Collar Edge", 0.004f);
        for (float off : {0.003f, 0.022f}) D.addEdgeOffset(s, "Front Edge", off);
        for (float y : buttonY) D.addDisc(s, 1, Vec2(-0.011f, y), 0.0055f, 0.002f);   // right front (x < 0 inside)
        (void)p;
    }
};

} // namespace clo3d
