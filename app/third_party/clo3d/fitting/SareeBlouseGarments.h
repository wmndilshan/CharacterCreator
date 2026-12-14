#pragma once
// Saree blouse sized from SMPL body measurements and fitted in the A-pose (SAREE_BLOUSE_PATTERN_DESIGN.md).
//
// Girths: pattern girth = body girth x (1 + ease) + collision allowance (2 pi x 8 mm), split equally between front
// and back halves (as the blouse): chest from BodyLandmarks::chestCircumference, waist (the hem: saree blouses are
// waist length) from the trunk-profile natural waist. The difference between the chest and the waist is taken half
// by the side-seam taper and half by the darts (or princess seams), each suppression `s` at the hem.
// A simplified block from body measurements, not a professionally graded or validated pattern.
#include "AvatarGarments.h"
#include "BodiceArrangement.h"
#include "FabricPresets.h"
#include "../pattern/SareeBlousePatternGenerator.h"

namespace clo3d {

enum class BlouseFit { Fitted = 0, Regular = 1, Relaxed = 2 };

// User-facing blouse configuration (serialised in OutfitDefinition). Lengths in metres; 0 = automatic.
struct SareeBlouseConfig {
    SareeBlouseStyle style = SareeBlouseStyle::ClassicShortSleeve;
    BlouseClosure closure = BlouseClosure::Back;
    FrontNeckline frontNeck = FrontNeckline::U;
    BackNeckline backNeck = BackNeckline::U;
    BlouseFit fit = BlouseFit::Regular;
    float chestEase = -1.0f, waistEase = -1.0f;   // < 0: from the fit type
    float shoulderWidthDelta = 0.0f;              // added to each shoulder point (x)
    float lengthBelowWaist = -0.01f;              // hem relative to the natural waist (negative: above)
    float sleeveLength = 0.0f;                    // cap top to sleeve hem along the arm; 0: style default
    float sleeveEase = -1.0f;                     // sleeve width = upper-arm circumference x (1 + ease); < 0: style default
    float frontNeckDepth = 0.0f, backNeckDepth = 0.0f;   // 0: neckline-style default
    int hooks = 5;

    float effectiveChestEase() const { return chestEase >= 0.0f ? chestEase : fit == BlouseFit::Fitted ? 0.06f : fit == BlouseFit::Regular ? 0.10f : 0.15f; }
    float effectiveWaistEase() const { return waistEase >= 0.0f ? waistEase : effectiveChestEase(); }
};

class SareeBlouseGarments {
public:
    static constexpr float kCollisionOffset = 0.008f;
    static constexpr float kDrapeLengthAllowance = 0.05f;
    static float targetHemY(const BodyLandmarks& L, const SareeBlouseConfig& c) { return L.naturalWaistY + c.lengthBelowWaist; }

    static SareeBlouseParameters parameters(const BodyLandmarks& L, const SareeBlouseConfig& c) {
        const float allowance = 2.0f * 3.14159265f * kCollisionOffset;
        SareeBlouseParameters p;
        p.style = c.style;
        p.closure = c.closure;
        p.frontNeck = c.frontNeck;
        p.backNeck = c.backNeck;
        p.hooks = c.hooks;
        SetInSleeveTeeParameters& b = p.base;
        b = SetInSleeveTeeParameters::fromBody(L.neckBaseY, L.leftShoulder.x, L.leftShoulder.y, L.upperArmRadius, L.chestCircumference,
                                              L.hipHalfWidth, L.leftHip.y, c.effectiveChestEase());
        b.armpitX = 0.25f * (L.chestCircumference * (1.0f + c.effectiveChestEase()) + allowance);
        b.shoulderX += c.shoulderWidthDelta;
        b.neckHalfWidth = 0.085f;
        // The fabric drapes over the convex chest and back, which takes more length than the pattern's straight
        // height: the fitted hem rose 4.6-5.6 cm above the pattern hem in every style (measured, sleeveless included),
        // so the pattern is cut kDrapeLengthAllowance longer than the target hem; widths use the target height.
        const float targetHemY = L.naturalWaistY + c.lengthBelowWaist;
        b.hemY = targetHemY - kDrapeLengthAllowance;
        const bool sleeveless = c.style == SareeBlouseStyle::Sleeveless;
        if (sleeveless) {   // cut-in shoulder and a slightly raised armhole
            b.shoulderX -= 0.035f;
            b.armpitY += 0.02f;
        }
        const float waistGirth = L.trunk.girthAt(targetHemY);
        p.waistX = 0.25f * (waistGirth * (1.0f + c.effectiveWaistEase()) + allowance);
        // Half of the chest-to-waist difference goes to the darts / princess seams (each half), the rest to the side.
        p.suppression = std::clamp(0.5f * (b.armpitX - p.waistX), 0.0f, 0.03f);
        p.waistX = std::min(p.waistX, b.armpitX);
        p.frontNeckDepth = c.frontNeckDepth > 0.0f ? c.frontNeckDepth
                         : c.frontNeck == FrontNeckline::Round ? 0.09f : c.frontNeck == FrontNeckline::U ? 0.13f : 0.15f;
        p.backNeckDepth = c.backNeckDepth > 0.0f ? c.backNeckDepth
                        : c.backNeck == BackNeckline::Round ? 0.05f : c.backNeck == BackNeckline::U ? 0.14f : 0.21f;
        const float bodiceDepth = b.armpitY - b.hemY;
        p.frontDartLength = 0.65f * bodiceDepth;
        p.backDartLength = 0.60f * bodiceDepth;
        p.frontDartX = 0.33f * p.waistX;
        p.backDartX = 0.33f * p.waistX;
        p.princessHemX = 0.36f * p.waistX;
        // Sleeves.
        const bool elbow = c.style == SareeBlouseStyle::ElbowSleeve;
        const float ease = c.sleeveEase >= 0.0f ? c.sleeveEase : elbow ? 0.30f : 0.22f;
        b.sleeveWidth = 2.0f * 3.14159265f * L.upperArmRadius * (1.0f + ease);
        b.sleeveHemWidth = b.sleeveWidth * (elbow ? 0.88f : 0.96f);
        const float armscyeLength = SetInSleeveTeePatternGenerator::armscye(b, 1.0f)->length();
        const float cap = SetInSleeveTeePatternGenerator::solveCapHeight(0.5f * b.sleeveWidth, armscyeLength * (1.0f + b.capEase));
        const float reach = c.sleeveLength > 0.0f ? c.sleeveLength
                          : elbow ? glm::length(L.leftElbow - L.leftShoulder) + 0.01f : cap + 0.07f;
        b.sleeveLength = std::max(0.04f, reach - cap);
        return p;
    }

    // `poseJoints`: joints of the A-pose fitting pose (MotionController::kAPoseClip).
    static AvatarGarment build(const BodyLandmarks& L, const std::array<Vec3, kSmplJointCount>& poseJoints,
                               const SareeBlouseConfig& c = SareeBlouseConfig{}, float spacing = 0.025f) {
        AvatarGarment g;
        const SareeBlouseParameters p = parameters(L, c);
        const SareeBlousePatternGenerator::Result r = SareeBlousePatternGenerator::generate(p);
        g.pattern = r.garment;
        std::vector<PanelArrangement> arr(g.pattern.panels.size());
        for (size_t i : r.frontPanels) arr[i] = BodiceArrangement::front(L, p.base.armpitX);
        for (size_t i : r.backPanels) arr[i] = BodiceArrangement::back(L, p.base.armpitX);
        if (r.leftSleeve >= 0) arr[r.leftSleeve] = BodiceArrangement::sleeve(L, poseJoints, kLeftShoulder, kLeftElbow, 1.0f, p.base.sleeveWidth, r.capHeight);
        if (r.rightSleeve >= 0) arr[r.rightSleeve] = BodiceArrangement::sleeve(L, poseJoints, kRightShoulder, kRightElbow, -1.0f, p.base.sleeveWidth, r.capHeight);
        g.sewn = SewnGarmentBuilder::build(g.pattern, arr, spacing);
        // Closure: hooks only.
        const float neckCentre = p.base.neckBaseY - (p.closure == BlouseClosure::Back ? p.backNeckDepth : p.frontNeckDepth);
        const std::vector<float> hookY = BodiceArrangement::keepFastenerPairs(
            g.sewn, r.openingSeam, BodiceArrangement::evenHeights(neckCentre - 0.02f, p.base.hemY + 0.015f, std::max(1, c.hooks)));
        addDetails(g, p, r, hookY, c.style == SareeBlouseStyle::ElbowSleeve);
        g.sim.postCollisionSeamPasses = 1;
        FabricPresets::apply(FabricPresets::get(FabricPresetId::SilkLike), g.sim);
        g.fitPoseClip = MotionController::kAPoseClip;
        return g;
    }

    static void addDetails(AvatarGarment& g, const SareeBlouseParameters& p, const SareeBlousePatternGenerator::Result& r,
                           const std::vector<float>& hookY, bool reinforcedSleeveHem) {
        GarmentDetails& D = g.details;
        const SewnGarment& s = g.sewn;
        D.hardwareColor = Vec3(0.75f, 0.75f, 0.72f);   // metal hooks
        D.hardwareRoughness = 0.3f;
        D.addSeamLines(s, g.pattern);
        D.addEdgeOffset(s, "Hem", 0.008f);
        D.addEdgeOffset(s, "Neckline", 0.006f);
        if (!p.sleeves()) D.addEdgeOffset(s, "Armhole", 0.006f);
        D.addEdgeOffset(s, "Sleeve Hem", 0.010f);
        if (reinforcedSleeveHem) D.addEdgeOffset(s, "Sleeve Hem", 0.018f);   // reinforced (double-stitched) sleeve hem
        const char* opening = p.closure == BlouseClosure::Back ? "Back Edge" : "Front Edge";
        D.addEdgeOffset(s, opening, 0.004f);
        // Hooks on the left half of the opening, eyes on the right: small discs at the kept pair heights.
        const size_t leftPanel = p.closure == BlouseClosure::Back ? r.backPanels[0] : r.frontPanels[0];
        const size_t rightPanel = p.closure == BlouseClosure::Back ? r.backPanels[1] : r.frontPanels[1];
        for (float y : hookY) {
            D.addDisc(s, leftPanel, Vec2(0.006f, y), 0.0035f, 0.0015f);
            D.addDisc(s, rightPanel, Vec2(-0.006f, y), 0.0025f, 0.0012f);
        }
    }
};

} // namespace clo3d
