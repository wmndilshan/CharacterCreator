#pragma once
// Garments sized and arranged for a measured avatar. Each factory returns a SewnGarment ready for
// GarmentSimulation::setupSewn plus the fitting settings it needs (e.g. the skirt's elastic waistband).
#include <functional>
#include "../avatar/BodyLandmarks.h"
#include "../avatar/MotionController.h"
#include "GarmentDetails.h"
#include "../garment/SewnGarmentBuilder.h"
#include "../pattern/BasicSkirtPatternGenerator.h"
#include "../pattern/CircleSkirtPatternGenerator.h"
#include "../pattern/FittedTeePatternGenerator.h"
#include "../pattern/SetInSleeveTeePatternGenerator.h"
#include "GarmentSimulation.h"

namespace clo3d {

enum class GarmentKind { FittedTee, Skirt, LegacyShell, SetInSleeveTee, RevisedSkirt, Jeans, DenimShorts, Blouse, SareeBlouse, SareeOutfit, SchoolUniform, BoxerShorts, Briefs, BoxerBriefs,
                         CustomPattern /* editable pattern document (PatternModel.h); built from GarmentDocument, never by kind */ };

inline const char* garmentKindName(GarmentKind k) {
    switch (k) {
        case GarmentKind::SetInSleeveTee: return "Set-in sleeve T-shirt (4 panels, 10 seams, A-pose fit)";
        case GarmentKind::FittedTee: return "Grown-on sleeve T-shirt (2 panels, 8 seams, T-pose fit)";
        case GarmentKind::RevisedSkirt: return "Half-circle skirt (SMPL-measured, 2 panels, elastic waist)";
        case GarmentKind::Skirt: return "A-line skirt (regression reference, 2 panels)";
        case GarmentKind::LegacyShell: return "Legacy T-shirt shell (pinned, pre-sewn mesh)";
        case GarmentKind::Jeans: return "Jeans, regular fit (5 panels, 13 seams, legs-apart fit)";
        case GarmentKind::DenimShorts: return "Denim shorts (5 panels, 13 seams, legs-apart fit)";
        case GarmentKind::Blouse: return "Blouse (5 panels, set-in sleeves, buttoned front, A-pose fit)";
        case GarmentKind::SareeBlouse: return "Saree blouse (configurable style, A-pose fit)";
        case GarmentKind::SareeOutfit: return "Saree outfit (saree blouse + draped saree)";
        case GarmentKind::SchoolUniform: return "Sri Lankan-style school uniform (white frock + tie)";
        case GarmentKind::BoxerShorts: return "Boxer shorts (5 panels, elastic waistband, woven cotton)";
        case GarmentKind::Briefs: return "Briefs (6 panels, crotch gusset, leg bindings, cotton jersey)";
        case GarmentKind::BoxerBriefs: return "Boxer briefs (8 panels, crotch gusset, leg panels, hem bands, cotton jersey)";
        case GarmentKind::CustomPattern: return "Custom pattern (editable pieces and seams; not a registered garment)";
    }
    return "?";
}

struct AvatarGarment {
    Garment pattern;
    SewnGarment sewn;
    FitSettings fit;
    // Per-garment cloth settings used by the desktop app. Both tees enable one post-collision seam pass: measured to
    // remove seam opening where hanging arms pinch the cloth (set-in tee Moonwalk 41 -> 0.1 mm; grown-on tee Jump
    // 16.9 -> 0.0 mm). Regression tests that construct ClothSimSettings{} directly keep the pass off.
    ClothSimSettings sim;
    // Built-in clip whose first frame is the pose the garment is arranged and fitted in (-1: bind pose). The caller
    // poses the collider (and the avatar) accordingly before setupSewn / fit.
    int fitPoseClip = -1;
    // Render-only details (stitching, pockets, hardware); not simulated. Empty for garments without a spec.
    GarmentDetails details;
};

class AvatarGarments {
public:
    static AvatarGarment fittedTee(const BodyLandmarks& L, float spacing = 0.025f) {
        AvatarGarment g;
        PanelArrangement front, back;
        g.pattern = fittedTeeLayout(L, front, back);
        g.sewn = SewnGarmentBuilder::build(g.pattern, {front, back}, spacing);
        g.sim.postCollisionSeamPasses = 1;
        g.sim.bodyFrictionSubstepReference = true;   // enabled: 11/11 Accurate within, none worse (GARMENT_BODY_FRICTION_ROLLOUT.md)
        return g;
    }

    // The grown-on tee's pattern and curved-plane arrangements (exactly the values fittedTee builds with; also read
    // by the pattern conversion, GarmentConversion.h).
    static Garment fittedTeeLayout(const BodyLandmarks& L, PanelArrangement& front, PanelArrangement& back) {
        const FittedTeeParameters p = FittedTeeParameters::fromBody(
            L.neckBaseY, L.leftShoulder.x, L.leftShoulder.y, L.upperArmRadius, L.leftElbow.x, L.leftElbow.y,
            L.chestHalfWidth, L.hipHalfWidth, L.leftHip.y);
        Garment pattern = FittedTeePatternGenerator::generate(p);
        const float armFront = L.armCenterZ + L.upperArmRadius + 0.05f;
        const float armBack = L.armCenterZ - L.upperArmRadius - 0.05f;
        front = PanelArrangement{};
        back = PanelArrangement{};
        front.zCenter = L.torsoFrontZ + 0.05f;
        front.curveLimitX = p.armpitX;
        front.curvature = std::max(0.0f, (front.zCenter - armFront) / (p.armpitX * p.armpitX));
        back.back = true;
        back.zCenter = L.torsoBackZ - 0.05f;
        back.curveLimitX = p.armpitX;
        back.curvature = std::max(0.0f, (armBack - back.zCenter) / (p.armpitX * p.armpitX));
        return pattern;
    }

    // Set-in sleeve tee arranged around the body in the A-pose fitting pose. `poseJoints` are the joint positions of
    // that pose (MotionController::kAPoseClip). Bodice panels use the curved-plane arrangement in front of / behind the
    // torso; each sleeve panel is wrapped on a cylinder around its upper arm (cap top over the shoulder, underarm seam
    // under the arm), radius max(armRadius + 2.5 cm, sleeve width / 2 pi).
    static AvatarGarment setInSleeveTee(const BodyLandmarks& L, const std::array<Vec3, kSmplJointCount>& poseJoints,
                                        float spacing = 0.025f, float chestEase = 0.12f,
                                        const std::function<void(SetInSleeveTeeParameters&)>& style = {}) {
        AvatarGarment g;
        SetInSleeveTeeParameters p = SetInSleeveTeeParameters::fromBody(
            L.neckBaseY, L.leftShoulder.x, L.leftShoulder.y, L.upperArmRadius, L.chestCircumference, L.hipHalfWidth, L.leftHip.y, chestEase);
        if (style) style(p);
        g.pattern = SetInSleeveTeePatternGenerator::generate(p);
        float capHeight = 0.0f;
        for (const auto& e : g.pattern.panels[2].semanticEdges)
            if (e.id.value == SetInSleeveTeePatternGenerator::kCapFront) capHeight = static_cast<const BezierCubic2D*>(e.curve.get())->p3.y;

        PanelArrangement front, back;
        const float armFront = L.armCenterZ + L.upperArmRadius + 0.05f, armBack = L.armCenterZ - L.upperArmRadius - 0.05f;
        front.zCenter = L.torsoFrontZ + 0.05f;
        front.curveLimitX = p.armpitX;
        front.curvature = std::max(0.0f, (front.zCenter - armFront) / (p.armpitX * p.armpitX));
        back.back = true;
        back.zCenter = L.torsoBackZ - 0.05f;
        back.curveLimitX = p.armpitX;
        back.curvature = std::max(0.0f, (armBack - back.zCenter) / (p.armpitX * p.armpitX));

        auto sleeve = [&](int shoulder, int elbow, float side) {
            PanelArrangement s;
            const Vec3 S = poseJoints[shoulder];
            const Vec3 axis = glm::normalize(poseJoints[elbow] - S);
            const Vec3 up = glm::normalize(Vec3(0, 1, 0) - axis * axis.y);
            Vec3 frontDir = Vec3(0, 0, 1) - axis * axis.z - up * up.z;
            frontDir = glm::normalize(frontDir);
            const float radius = std::max(L.upperArmRadius + 0.025f, p.sleeveWidth / (2.0f * 3.14159265f));
            const float sTop = 0.0f;   // cap top level with the shoulder joint along the arm axis
            s.mapping = [=](const Vec2& q) {
                const float theta = side * q.x / radius;
                const float along = sTop + (capHeight - q.y);
                return S + axis * along + radius * (std::cos(theta) * up + std::sin(theta) * frontDir);
            };
            s.outwardHint = [=](const Vec3& x) {
                const Vec3 d = x - S;
                return d - axis * glm::dot(d, axis);
            };
            return s;
        };
        g.sewn = SewnGarmentBuilder::build(g.pattern, {front, back, sleeve(kLeftShoulder, kLeftElbow, 1.0f),
                                                       sleeve(kRightShoulder, kRightElbow, -1.0f)}, spacing);
        g.sim.postCollisionSeamPasses = 1;
        g.sim.bodyFrictionSubstepReference = false;  // stays off: Interactive Spin and Pop hits went out of limits (GARMENT_BODY_FRICTION_ROLLOUT.md)
        g.fitPoseClip = MotionController::kAPoseClip;
        return g;
    }

    // Revised skirt sized from SMPL body measurements (SKIRT_SMPL_FITTING_ANALYSIS.md): circle-cut panels whose waist
    // is the measured waistband girth plus `waistEase`, and whose flare (`sweep`) is chosen so the skirt girth at
    // each depth covers the convex hull of the spread legs measured over the ZD_ECN motions. Placement: each pattern
    // point at slant distance s below the waist and pattern angle phi goes to the cone
    //   theta = phi / sweep (front: -pi/2..pi/2 around +z, back: pi - phi / sweep)
    //   x = (ax + sweep s) sin(theta), z = cz + (az + sweep s) cos(theta), y = waistBandY - s sqrt(1 - sweep^2)
    // with ax, az the waist ellipse half-axes plus 1.5 cm clearance; for an exact circle (ax = az) this placement is
    // isometric to the pattern around the girth.
    static AvatarGarment circleSkirt(const BodyLandmarks& L, float sweep = 1.0f, float length = 0.55f,
                                     float waistEase = 0.05f, float spacing = 0.025f) {
        AvatarGarment g;
        CircleSkirtParameters p;
        p.waistGirth = L.waistGirth * (1.0f + waistEase);
        p.length = length;
        p.sweep = sweep;
        g.pattern = CircleSkirtPatternGenerator::generate(p);
        const float r = CircleSkirtPatternGenerator::waistRadius(p);
        const float ax = L.waistHalfWidth + 0.015f, az = 0.5f * (L.waistFrontZ - L.waistBackZ) + 0.015f;
        const float cz = 0.5f * (L.waistFrontZ + L.waistBackZ);
        const float drop = std::sqrt(std::max(0.0f, 1.0f - sweep * sweep));
        auto panel = [&](bool back) {
            PanelArrangement a;
            a.mapping = [=](const Vec2& q) {
                const Vec2 d = q - Vec2(0.0f, r);
                const float rho = glm::length(d), phi = std::atan2(d.x, -d.y);
                const float s = std::max(0.0f, rho - r);
                const float theta = back ? 3.14159265f - phi / sweep : phi / sweep;
                return Vec3((ax + sweep * s) * std::sin(theta), L.waistBandY - s * drop, cz + (az + sweep * s) * std::cos(theta));
            };
            a.outwardHint = [=](const Vec3& x) { return Vec3(x.x, 0.0f, x.z - cz); };
            return a;
        };
        g.sewn = SewnGarmentBuilder::build(g.pattern, {panel(false), panel(true)}, spacing);
        g.fit.bandEdges = {"Waist"};
        g.sim.bodyFrictionSubstepReference = false;  // stays off: Interactive Dance step went out of limits (GARMENT_BODY_FRICTION_ROLLOUT.md)
        return g;
    }

    static AvatarGarment skirt(const BodyLandmarks& L, float spacing = 0.025f) {
        AvatarGarment g;
        PanelArrangement front, back;
        g.pattern = skirtLayout(L, front, back);
        g.sewn = SewnGarmentBuilder::build(g.pattern, {front, back}, spacing);
        g.fit.bandEdges = {"Waist"};
        g.sim.bodyFrictionSubstepReference = false;  // stays off: Dance turn seam gap 3.4 -> 16.7 mm, p95 worse on 3 clips (GARMENT_BODY_FRICTION_ROLLOUT.md)
        return g;
    }

    // The A-line skirt's pattern and curved-plane arrangements (exactly the values skirt builds with; also read by
    // the pattern conversion, GarmentConversion.h).
    static Garment skirtLayout(const BodyLandmarks& L, PanelArrangement& front, PanelArrangement& back) {
        SkirtParameters sp;
        sp.waistWidth = UnitValue::fromMeters(2.0f * (L.hipHalfWidth + 0.03f));
        sp.hemWidth = UnitValue::fromMeters(2.0f * (L.hipHalfWidth + 0.14f));
        sp.length = UnitValue::fromMeters(0.55f);
        BasicSkirtPatternGenerator gen;
        Garment pattern = gen.generate(sp);
        const float waistY = L.spine1.y - 0.03f;
        const float halfW = L.hipHalfWidth + 0.03f;
        front = PanelArrangement{};
        back = PanelArrangement{};
        front.zCenter = L.torsoFrontZ + 0.04f;
        front.curveLimitX = halfW;
        front.curvature = std::max(0.0f, (front.zCenter - 0.02f) / (halfW * halfW));
        front.yOffset = waistY;
        back.back = true;
        back.zCenter = L.torsoBackZ - 0.06f;
        back.curveLimitX = halfW;
        back.curvature = std::max(0.0f, (-0.06f - back.zCenter) / (halfW * halfW));
        back.yOffset = waistY;
        return pattern;
    }
};

} // namespace clo3d
