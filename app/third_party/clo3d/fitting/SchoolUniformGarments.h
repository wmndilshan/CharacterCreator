#pragma once
// Sri Lankan-style school uniform (docs/engineering/SCHOOL_UNIFORM_PATTERN_DESIGN.md, SCHOOL_UNIFORM_FITTING.md,
// SCHOOL_UNIFORM_TIE_IMPLEMENTATION.md): white frock (blouse bodice + stand collar + gathered skirt) and an optional
// school tie, sized from the SMPL body measurements, arranged and fitted in the A-pose like the blouse.
//
// One SewnGarment, two collision layers: layer 0 the frock, layer 1 the tie (triangle layer collision frock -> tie,
// ClothTriangleCollision). The tie's knot rows are kinematic cloth attachments to the frock's collar / front panels at
// centre front (they follow the collar as the frock is sewn and fitted); the blade is free cloth. Physical materials
// per triangle (frock cotton, tie woven, both estimated presets); render materials separate (SchoolUniformGarments::
// RenderStyle). A configurable Sri Lankan-style design, not an official uniform specification of any school.
#include "AvatarGarments.h"
#include "BlouseGarments.h"
#include "BodiceArrangement.h"
#include "DrapePrimitives.h"
#include "FabricPresets.h"
#include "SareeOutfit.h"
#include "../pattern/SchoolUniformPatternGenerator.h"

namespace clo3d {

struct SchoolUniformConfig {
    // Frock fit (ease = garment girth / body girth - 1, plus the collision allowance).
    float chestEase = 0.10f, waistEase = 0.08f;
    float shoulderWidthDelta = 0.0f;   // added to the shoulder point x
    float sleeveLength = 0.09f;        // underarm seam length (short sleeve)
    float sleeveEase = 0.35f;
    float waistOffset = -0.01f;        // waist seam height relative to the natural waist
    float skirtLength = 0.0f;          // 0: to 5 cm below the knee joint
    float gather = 2.0f;               // skirt fullness (skirt waist / bodice waist)
    float foldWave = 0.16f;            // pattern width carried by one placed skirt fold (resolution: >= 4 mesh spacings)
    float collarHeight = 0.032f;
    float neckHalfWidth = 0.075f, frontNeckDepth = 0.075f;
    int buttons = 5;
    // Body collision (SCHOOL_UNIFORM_UNIFIED_COLLISION_DESIGN.md). Legacy: the overlap-mask hull, as every other garment.
    // ArmSideRule: the 2026-11-08 workaround (mode 2, 30 mm push limit; leaves cloth up to ~45 mm inside the arm), kept
    // for comparison. Exterior (default): winding-number exterior hull, side-keeping trunk projection (mode 4), two
    // post-collision seam passes and the substep friction reference.
    enum class Collision { Legacy = 0, ArmSideRule = 1, Exterior = 2 };
    Collision collision = Collision::Exterior;
    // Collision::Exterior only: triangle-level contacts of the hands/forearms with the skirt and lower bodice, and of the
    // head/neck with the tie (SCHOOL_UNIFORM_TRIANGLE_CONTACT_IMPLEMENTATION.md).
    bool handContacts = false;      // off: measured to open seams up to 38 mm and to cost 3-4x the step time
    bool tieHeadContacts = true;    // removes the blade-through-face intersections in Jump (4 -> 0) at ~4% step time
    bool closedPlacket = true;         // true: the front seam is sewn along its length and the buttons are visual; false: sewn only at the buttons, as the blouse
    // Tie.
    bool tie = true;
    float tieLength = 0.32f, tieWidth = 0.075f, tieKnotWidth = 0.038f, tieKnotLength = 0.045f;
    float tieAngleDeg = 0.0f;          // blade placed at this angle from vertical, about the knot base (+: wearer's left); gravity and the fit then act on it
    // Optional tie clip (a design element, off in the standard uniform; SCHOOL_UNIFORM_RELIABILITY_FINAL.md): one row of
    // blade particles, tieClipDepth below the top of the tie, follows the bodice front with its fitted offset, as a clip
    // or tie bar holding the tie to the frock. The blade above and below it stays free cloth.
    bool tieClip = false;
    float tieClipDepth = 0.15f;
    FabricPresetId frockFabric = FabricPresetId::SchoolCotton, tieFabric = FabricPresetId::TieWoven;
};

// Render-only appearance (does not feed the solver).
struct SchoolUniformRenderStyle {
    Vec3 frockColor{0.93f, 0.93f, 0.91f};    // sRGB, slightly below pure white (see WHITE_FABRIC_RENDERING.md)
    float frockRoughness = 0.86f;
    float weaveScaleMm = 0.6f;
    float weaveStrength = 0.35f;              // plain-weave contrast (the tone curve compresses it near white)
    Vec3 tieColor{0.04f, 0.07f, 0.22f};       // navy (configurable: school colours vary)
    Vec3 tieStripeColor{0.55f, 0.42f, 0.10f};
    int tiePattern = 1;                       // 0 plain, 1 diagonal stripes, 2 small check
    float tieStripeWidth = 0.008f, tieStripePeriod = 0.032f, tieRoughness = 0.55f;
};

class SchoolUniformGarments {
public:
    static constexpr int kIterations = 12;          // constraint iterations per substep (see build())
    static constexpr float kCollision = 0.008f;   // cloth-body offset (as the blouse)
    // Trunk particles (measured sweep in SCHOOL_UNIFORM_ROLLUP_ROOT_CAUSE.md): the skirt and the bodice more than this
    // below the armpit. Nearer the armpit they keep the ordinary collision, as the sleeves do: partners of a sleeve-cap
    // seam must follow the same rule.
    static constexpr float kArmSideBelowArmpit = 0.04f;
    // Collision::ArmSideRule (legacy workaround, mode 2).
    static constexpr float kArmSideMinFacing = -0.6f;   // arm surfaces facing the torso, or sideways, may push; the far side may not
    static constexpr float kArmSideMaxPush = 0.03f;     // a particle deeper in the arm than this did not just reach that surface
    // Collision::Exterior (mode 4): arm faces with facing <= 0 (turned away from the rest of the body, or sideways) are
    // not a way out for trunk cloth inside the arm (sweep in SCHOOL_UNIFORM_UNIFIED_COLLISION_DESIGN.md: -0.6 rolled
    // up, 219.5 mm; 0.0 and above did not).
    static constexpr float kExteriorOuterFacing = 0.0f;
    // Triangle contacts: largest displacement of a particle per application (sweep in
    // SCHOOL_UNIFORM_TRIANGLE_CONTACT_IMPLEMENTATION.md).
    static constexpr float kHandContactMaxStep = 0.002f;

    static SchoolUniformParameters parameters(const BodyLandmarks& L, const std::array<Vec3, kSmplJointCount>& J, const SchoolUniformConfig& c) {
        BlouseStyle st;
        st.chestEase = c.chestEase;
        st.waistEase = c.waistEase;
        st.collisionOffset = kCollision;
        st.sleeveEase = c.sleeveEase;
        st.neckHalfWidth = c.neckHalfWidth;
        st.frontNeckDepth = c.frontNeckDepth;
        SchoolUniformParameters p;
        p.bodice = BlouseGarments::parameters(L, st);
        SetInSleeveTeeParameters& b = p.bodice.base;
        b.shoulderX += c.shoulderWidthDelta;
        b.sleeveLength = std::max(0.04f, c.sleeveLength);
        b.sleeveHemWidth = b.sleeveWidth * 0.97f;
        // Bodice hem = waist seam, just below the natural waist; hem width = waist width (the side seam's lower
        // segment is 1 cm long, non-degenerate).
        p.bodice.waistY = L.naturalWaistY;
        b.hemY = L.naturalWaistY + c.waistOffset;
        b.hemX = p.bodice.waistX;
        p.gather = std::max(1.0f, c.gather);
        p.skirtLength = c.skirtLength > 0.0f ? c.skirtLength : std::max(0.25f, b.hemY - (J[kLeftKnee].y - 0.05f));
        p.collarHeight = c.collarHeight;
        p.tie = c.tie;
        p.tieLength = c.tieLength; p.tieWidth = c.tieWidth; p.tieKnotWidth = c.tieKnotWidth; p.tieKnotLength = c.tieKnotLength;
        return p;
    }

    // Peak-to-peak radial depth D of the fold profile D * (1 - cos(2 pi s / lambda)) / 2 whose arc length per
    // wavelength is c * lambda (c = pattern width / placed width >= 1): (1/2pi) int sqrt(1 + k^2 sin^2 t) dt = c with
    // k = pi D / lambda, solved by bisection (midpoint rule, 64 samples).
    static float foldDepth(float c, float lambda) {
        if (c <= 1.0f) return 0.0f;
        auto ratio = [](float k) {
            double s = 0.0;
            for (int i = 0; i < 64; ++i) { const double t = 6.283185307 * (i + 0.5) / 64.0; s += std::sqrt(1.0 + double(k) * k * std::sin(t) * std::sin(t)); }
            return static_cast<float>(s / 64.0);
        };
        float lo = 0.0f, hi = 2.0f * c;
        for (int it = 0; it < 40; ++it) { const float m = 0.5f * (lo + hi); (ratio(m) < c ? lo : hi) = m; }
        return 0.5f * (lo + hi) * lambda / 3.14159265f;
    }

    static size_t tieVertexBegin(const SewnGarment& s) {
        size_t first = s.vertexPanel.size();
        for (size_t i = 0; i < s.vertexPanel.size(); ++i) if (s.vertexPanel[i] == SchoolUniformPatternGenerator::kTiePanelIndex) { first = i; break; }
        return first;
    }

    // `poseJoints`: A-pose joints (MotionController::kAPoseClip).
    static AvatarGarment build(const BodyLandmarks& L, const std::array<Vec3, kSmplJointCount>& J, const SchoolUniformConfig& c = SchoolUniformConfig{},
                               float spacing = 0.025f) {
        AvatarGarment g;
        const SchoolUniformParameters p = parameters(L, J, c);
        const SetInSleeveTeeParameters& b = p.bodice.base;
        g.pattern = SchoolUniformPatternGenerator::generate(p);
        const float cap = BlouseGarments::capHeight(g.pattern);
        const PanelArrangement front = BodiceArrangement::front(L, b.armpitX), back = BodiceArrangement::back(L, b.armpitX);
        // ---- skirt: pre-gathered placement ----
        // At the waist the skirt point is the bodice hem point at x / gather (the seam partner); below it the skirt
        // blends over 6 cm onto the lower-body hanging column (drape::BodyColumn, running maximum of the trunk + 3 cm)
        // with radial folds whose amplitude makes each wave's arc length match the pattern width it carries.
        const float waistY = b.hemY, hemY = b.hemY - p.skirtLength;
        auto column = std::make_shared<drape::BodyColumn>(L, waistY, hemY, 0.03f);
        const float wave = std::max(4.0f * spacing, c.foldWave);   // pattern length of one fold (>= 4 mesh spacings)
        auto skirt = [&](bool isBack, float halfWidth) {
            PanelArrangement a;
            const PanelArrangement bodice = isBack ? back : front;
            const float gth = p.gather;
            const Vec2 centre = column->section(waistY).centre;
            a.mapping = [=](const Vec2& q) {
                const float d = std::max(0.0f, waistY - q.y);
                const Vec3 atWaist = bodice.place(Vec2(q.x / gth, waistY));
                const drape::BodyColumn::Section sec = column->section(std::min(q.y, waistY));
                const float frac = std::clamp(q.x / (2.0f * halfWidth), -0.5f, 0.5f);
                const float s = isBack ? 0.5f * sec.perimeter + frac * 0.5f * sec.perimeter : -frac * 0.5f * sec.perimeter;
                Vec3 n;
                Vec3 x = sec.point(s, n);
                const float c2 = std::max(1.0f, halfWidth / (0.25f * sec.perimeter));          // compression of the pattern
                const float amp = foldDepth(c2, wave / c2);
                x += n * (amp * (0.5f - 0.5f * std::cos(6.2831853f * q.x / wave)));
                x.y = q.y;
                const float wgt = drape::smoothstep01(d / 0.06f);
                // Near the waist the skirt is compressed by `gather` relative to the bodice hem it hangs from: radial
                // gathers whose wave arc length matches the pattern width, ramped in over 6 cm below the seam (the seam
                // row itself stays on the hem line; a 25 mm mesh cannot hold deep folds right at the seam).
                const float ampTop = foldDepth(gth, wave / gth);
                Vec3 radial(atWaist.x - centre.x, 0.0f, atWaist.z - centre.y);
                radial = glm::length(radial) > 1e-6f ? glm::normalize(radial) : (isBack ? Vec3(0, 0, -1) : Vec3(0, 0, 1));
                const Vec3 top = atWaist + radial * (drape::smoothstep01(d / 0.06f) * ampTop * (0.5f - 0.5f * std::cos(6.2831853f * q.x / wave)));
                return top * (1.0f - wgt) + x * wgt;
            };
            a.outwardHint = [cz = column->section(waistY).centre.y](const Vec3& x) { return Vec3(x.x, 0.0f, x.z - cz); };
            return a;
        };
        // ---- collar: band standing on the neckline curves ----
        const Curve2D* neckFL = edgeCurve(g.pattern, 0, BlousePatternGenerator::kFrontNeck);
        const Curve2D* neckFR = edgeCurve(g.pattern, 1, BlousePatternGenerator::kFrontNeck);
        const Curve2D* neckB = edgeCurve(g.pattern, 2, BlousePatternGenerator::kNeck);
        const float lf = SchoolUniformPatternGenerator::frontNeckLength(p), lb = SchoolUniformPatternGenerator::backNeckLength(g.pattern);
        auto collar = [&](const Curve2D* curve, const PanelArrangement& base, std::function<float(float)> param) {
            PanelArrangement a;
            a.mapping = [=](const Vec2& q) {
                const Vec2 nk = curve->evaluate(std::clamp(param(q.x), 0.0f, 1.0f));
                return base.place(nk) + Vec3(0.0f, q.y, 0.0f);
            };
            a.outwardHint = [](const Vec3& x) { return Vec3(x.x, 0.0f, x.z); };
            return a;
        };
        // ---- tie: hangs in front of the bodice from the collar at centre front ----
        const float tieTop = BlousePatternGenerator::centreFrontNeckY(p.bodice) - 0.004f;
        PanelArrangement tie;
        // Below the waist seam the blade starts in front of the skirt's placed folds, never inside them.
        const PanelArrangement skirtFront = skirt(false, p.gather * b.hemX);
        const float skirtGather = p.gather;
        const float tieAngle = glm::radians(c.tieAngleDeg), tieKnotLength = c.tieKnotLength;
        tie.mapping = [=](const Vec2& flat) {
            Vec2 q = flat;
            if (tieAngle != 0.0f && flat.y < -tieKnotLength) {   // the knot stays; the blade's centre line rotates about the knot base
                const float along = -tieKnotLength - flat.y;
                q = Vec2(flat.x + along * std::sin(tieAngle), -tieKnotLength - along * std::cos(tieAngle));
            }
            const float y = tieTop + q.y;
            Vec3 x = front.place(Vec2(q.x, y)) + Vec3(0.0f, 0.0f, 0.012f);
            if (y < waistY) {
                const float centre = skirtGather * q.x, reach = skirtGather * 0.04f;
                for (float sx = centre - reach; sx <= centre + reach; sx += 0.01f) x.z = std::max(x.z, skirtFront.place(Vec2(sx, y)).z + 0.012f);
            }
            return x;
        };
        tie.outwardHint = [](const Vec3&) { return Vec3(0, 0, 1); };
        std::vector<PanelArrangement> arr = {front, front, back,
                                             BodiceArrangement::sleeve(L, J, kLeftShoulder, kLeftElbow, 1.0f, b.sleeveWidth, cap),
                                             BodiceArrangement::sleeve(L, J, kRightShoulder, kRightElbow, -1.0f, b.sleeveWidth, cap),
                                             skirt(false, p.gather * b.hemX), skirt(false, p.gather * b.hemX), skirt(true, p.gather * b.hemX),
                                             collar(neckB, back, [lb](float x) { return 0.5f - x / lb; }),
                                             collar(neckFL, front, [lf](float x) { return 1.0f - x / lf; }),
                                             // The front-right panel is the left one mirrored with reversed traversal: its neckline
                                             // runs from centre front (t = 0) to the neck point (t = 1).
                                             collar(neckFR, front, [lf](float x) { return -x / lf; })};
        if (p.tie) arr.push_back(tie);
        g.sewn = SewnGarmentBuilder::build(g.pattern, arr, spacing);
        g.sewn.name = "School uniform";
        // Front opening at the buttons (blouse seam 10), from the collar to just above the waist seam.
        const float top = BlousePatternGenerator::centreFrontNeckY(p.bodice) - 0.02f, bottom = b.hemY + 0.05f;
        const std::vector<SewingPair> allSewing = g.sewn.sewing;
        const std::vector<float> buttonY = BodiceArrangement::keepFastenerPairs(g.sewn, BlousePatternGenerator::kFrontOpeningSeam,
                                                                              BodiceArrangement::evenHeights(top, bottom, std::max(2, c.buttons)));
        if (c.closedPlacket && !buttonY.empty()) {
            // Closed from the top button down. Above it the fronts stay open: the collar's V.
            g.sewn.sewing.clear();
            for (const SewingPair& sp : allSewing)
                if (sp.seam != BlousePatternGenerator::kFrontOpeningSeam || g.sewn.flatMesh.vertices[sp.a].y <= buttonY.front()) g.sewn.sewing.push_back(sp);
        }
        // Layers, materials, tie attachments.
        const size_t nt = g.sewn.flatMesh.indices.size() / 3, tie0 = tieVertexBegin(g.sewn), nv = g.sewn.flatMesh.vertices.size();
        g.sewn.vertexLayer.assign(nv, 0);
        for (size_t i = tie0; i < nv; ++i) g.sewn.vertexLayer[i] = 1;
        g.sewn.triangleMaterial.assign(nt, 0);
        for (size_t t = 0; t < nt; ++t) if (g.sewn.flatMesh.indices[3 * t] >= tie0) g.sewn.triangleMaterial[t] = 1;
        FabricPresets::apply(FabricPresets::get(c.frockFabric), g.sim);
        g.sim.postCollisionSeamPasses = 1;   // as the blouse (armpit pinch)
        // Iteration-limited stretch, as the saree outfit (SareeOutfit::kSareeIterations); the global default stays 6.
        g.sim.iterations = kIterations;
        if (p.tie && tie0 < nv) {
            g.sim.materials = {FabricPresets::physical(FabricPresets::get(c.frockFabric)), FabricPresets::physical(FabricPresets::get(c.tieFabric))};
            // Knot: the tie vertices in the top `tieKnotLength` follow the nearest frock triangle at centre front (collar /
            // front panels), kinematic with their exact local offset; the rest is free.
            for (size_t i = tie0; i < nv; ++i) {
                if (g.sewn.flatMesh.vertices[i].y < -p.tieKnotLength) continue;
                SewnGarment::ClothPointAttachment a;
                if (SareeOutfit::attachToCloth(g.sewn, 0, tie0, static_cast<uint32_t>(i), 0.0f, a, 0.06f)) g.sewn.clothAttachments.push_back(a);
            }
            if (c.tieClip) {
                // The row of tie vertices nearest to tieClipDepth below the top (flat y = -depth): the clip's grip line.
                float bestRow = 1e9f;
                for (size_t i = tie0; i < nv; ++i) bestRow = std::min(bestRow, std::abs(g.sewn.flatMesh.vertices[i].y + c.tieClipDepth));
                for (size_t i = tie0; i < nv; ++i) {
                    if (std::abs(std::abs(g.sewn.flatMesh.vertices[i].y + c.tieClipDepth) - bestRow) > 1e-4f) continue;
                    SewnGarment::ClothPointAttachment a;
                    if (SareeOutfit::attachToCloth(g.sewn, 0, tie0, static_cast<uint32_t>(i), 0.0f, a, 0.06f)) g.sewn.clothAttachments.push_back(a);
                }
            }
            g.sim.collision.layerPairs = {{0, 1, 0.004f}};
            g.sim.collision.queryRadius = 0.012f;
        }
        if (c.collision != SchoolUniformConfig::Collision::Legacy) {
            float armpitFlat = -1e9f;
            const auto side = g.sewn.edgeVertices.find({size_t(0), BlousePatternGenerator::kFrontSide});
            if (side != g.sewn.edgeVertices.end()) for (uint32_t v : side->second) armpitFlat = std::max(armpitFlat, g.sewn.flatMesh.vertices[v].y);
            if (c.collision == SchoolUniformConfig::Collision::ArmSideRule) {
                g.sim.armSideMode = 2;
                g.sim.armSideMinFacing = kArmSideMinFacing;
                g.sim.armSideMaxPush = kArmSideMaxPush;
            } else {
                g.sim.armSideMode = 4;
                g.sim.armSideMinFacing = kExteriorOuterFacing;
                g.sim.bodyExteriorHull = true;
                // Armpit pinch on the exterior hull: sewn partners at the underarm point land on the two faces of the
                // crease; a second sewing re-solve + re-projection pass closes it (measured: Walk 17.5 -> 1.6 mm).
                g.sim.postCollisionSeamPasses = 2;
                // Friction against the body's motion over every substep (the legacy reference drags contact cloth
                // backwards once per frame, which winds the bodice in Spin: SCHOOL_UNIFORM_SPIN_ROOT_CAUSE.md).
                g.sim.bodyFrictionSubstepReference = true;
                // Tie (SCHOOL_UNIFORM_TIE_REMAINING_FAILURES.md): the kinematic knot takes part in body contact (it is re-placed from
                // the frock every substep and then pushed off the neck; measured: knot x neck 8-26 triangle pairs -> 0 in all 11
                // clips, knot drift <= 9 mm), and tie/frock layer contacts are solved in the constraint iterations (an existing
                // option of ClothTriangleCollision; measured: Spin's real tie crossings 5 -> 3 with the knot contacts).
                g.sim.kinematicFollowersInContacts = true;
                if (p.tie && tie0 < nv) g.sim.collision.layerInIterations = true;
                // Tie/frock contacts recorded up to 2x the layer thickness (default 1.5x): the blade approaches the frock at
                // up to 0.3 m/s at Jump's take-off and slipped 1.3 mm through it in one frame with the default. Measured on all
                // 11 Accurate clips: confirmed crossings 0, general limits unchanged (SCHOOL_UNIFORM_RELIABILITY_FINAL.md).
                if (p.tie && tie0 < nv) g.sim.collision.detectMargin = 1.0f;
            }
            g.sim.armSideTrunk.assign(nv, 0);
            for (size_t i = 0; i < tie0; ++i) {
                const uint32_t panel = g.sewn.vertexPanel[i];
                const bool bodice = panel <= 2 && g.sewn.flatMesh.vertices[i].y < armpitFlat - kArmSideBelowArmpit;
                const bool skirtPanel = panel >= 5 && panel <= 7;
                g.sim.armSideTrunk[i] = (bodice || skirtPanel) ? 1 : 0;
            }
            if (c.collision == SchoolUniformConfig::Collision::Exterior) {
                // Triangle-level contact groups (SCHOOL_UNIFORM_TRIANGLE_CONTACT_IMPLEMENTATION.md), switched by
                // c.handContacts / c.tieHeadContacts. 0: forearms and hands against the trunk cloth (skirt and lower
                // bodice); sleeves around the upper arm keep particle projection (the whole arm against all cloth was
                // measured to open seams by up to 78 mm at 5x the step time). 1: head and neck against the tie.
                ClothSimSettings::BodyTriangleContactGroup hands, head;
                hands.enabled = c.handContacts;
                hands.regions = {static_cast<int8_t>(kLeftElbow), static_cast<int8_t>(kRightElbow), static_cast<int8_t>(kLeftWrist),
                                 static_cast<int8_t>(kRightWrist), static_cast<int8_t>(kLeftHand), static_cast<int8_t>(kRightHand)};
                hands.cloth = g.sim.armSideTrunk;
                hands.maxStep = kHandContactMaxStep;
                head.enabled = c.tieHeadContacts && tie0 < nv;
                head.regions = {static_cast<int8_t>(kNeck), static_cast<int8_t>(kHead)};
                head.cloth.assign(nv, 0);
                for (size_t i = tie0; i < nv; ++i) head.cloth[i] = 1;
                head.maxStep = kHandContactMaxStep;
                head.followerMaxStep = 0.0f;   // the kinematic knot: uncapped, it is re-placed from the frock every substep
                g.sim.bodyTriangleGroups = {hands, head};
            }
        }
        addDetails(g, p, buttonY);
        g.fitPoseClip = MotionController::kAPoseClip;
        return g;
    }

    static const Curve2D* edgeCurve(const Garment& g, size_t panel, uint64_t id) {
        for (const auto& e : g.panels[panel].semanticEdges) if (e.id.value == id) return e.curve.get();
        return nullptr;
    }

    // Render materials (render-only, the physical materials are in build()): the white frock with its plain weave and
    // the optional fold-cavity term, and the tie with its stripe / check pattern (WHITE_FABRIC_RENDERING.md).
    static FabricRenderMaterial frockRenderMaterial(const SchoolUniformConfig& c, const SchoolUniformRenderStyle& s, bool foldShading) {
        FabricRenderMaterial m = FabricPresets::renderMaterial(FabricPresets::get(c.frockFabric), s.frockColor, s.frockRoughness);
        m.weaveScale = s.weaveScaleMm;
        m.weaveStrength = s.weaveStrength;
        m.foldShading = foldShading ? 1.0f : 0.0f;
        return m;
    }
    static FabricRenderMaterial tieRenderMaterial(const SchoolUniformConfig& c, const SchoolUniformRenderStyle& s) {
        FabricRenderMaterial m = FabricPresets::renderMaterial(FabricPresets::get(c.tieFabric), s.tieColor, s.tieRoughness);
        m.clothPattern = s.tiePattern;
        m.clothPatternColor = s.tieStripeColor;
        m.clothPatternParams = Vec3(s.tieStripeWidth, s.tieStripePeriod, 0.785f);
        return m;
    }

    // Render-only: seam lines, collar edge, sleeve hems, skirt hem, waist seam, placket band, buttons.
    static void addDetails(AvatarGarment& g, const SchoolUniformParameters& p, const std::vector<float>& buttonY) {
        GarmentDetails& D = g.details;
        const SewnGarment& s = g.sewn;
        D.hardwareColor = Vec3(0.95f, 0.95f, 0.93f);   // white buttons
        D.hardwareRoughness = 0.3f;
        D.addSeamLines(s, g.pattern);
        D.addEdgeOffset(s, "Skirt Hem", 0.012f);
        D.addEdgeOffset(s, "Sleeve Hem", 0.010f);
        D.addEdgeOffset(s, "Collar Edge", 0.004f);
        D.addEdgeOffset(s, "Skirt Waist", 0.004f);
        for (float off : {0.003f, 0.020f}) D.addEdgeOffset(s, "Front Edge", off);
        for (float y : buttonY) D.addDisc(s, 1, Vec2(-0.010f, y), 0.0055f, 0.002f);
        (void)p;
    }
};

} // namespace clo3d
