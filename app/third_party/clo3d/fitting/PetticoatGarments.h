#pragma once
// Saree petticoat garment (docs/engineering/PETTICOAT_AND_SAREE_TUCK.md): pattern sized from the body, placement,
// waistband binding, cotton preset. It is an ordinary sewn garment (pattern -> mesh -> sewing -> fit); in a saree
// outfit it is the underlayer that carries the saree tuck.
//
// Sizing (measurement driven, BodyLandmarks): the skirt follows the hanging-fabric column of the lower body
// (drape::BodyColumn, running maximum of the trunk extents) at `clearance`, so it hangs straight from the hips like
// the saree over it and stays inside the saree's inner wrap (saree clearance 2.2 cm > petticoat 0.8 cm). Panel width
// at each depth = half the column girth there (+ ease); the band is the column girth at the tuck height. The band top
// (drawstring edge) is bound to the body exactly where it is placed (framed attachment, no binding move).
#include "AvatarGarments.h"
#include "DrapePrimitives.h"
#include "FabricPresets.h"
#include "../pattern/PetticoatPatternGenerator.h"

namespace clo3d {

struct PetticoatConfig {
    float clearance = 0.008f;     // skirt surface distance from the body column
    float ease = 0.0f;            // extra girth fraction
    float bandHeight = 0.04f;
    float bandAboveTuck = 0.02f;  // band top above the saree tuck line
    float hemAboveSareeHem = 0.04f;
    FabricPresetId fabric = FabricPresetId::CottonPetticoat;
};

class PetticoatGarments {
public:
    // tuckY: saree tuck line; sareeHemY: lowest saree hem height (the petticoat ends above it).
    static AvatarGarment build(const BodyLandmarks& L, float tuckY, float sareeHemY, const PetticoatConfig& c = PetticoatConfig{},
                               float spacing = 0.025f) {
        AvatarGarment g;
        const float bandTop = tuckY + c.bandAboveTuck, seamY = bandTop - c.bandHeight;
        const float hemY = sareeHemY + c.hemAboveSareeHem;
        const float length = std::max(0.2f, seamY - hemY);
        const auto column = std::make_shared<drape::BodyColumn>(L, tuckY, hemY, c.clearance);
        const drape::BodyColumn& col = *column;
        PetticoatParameters p;
        p.bandHeight = c.bandHeight;
        p.profile.clear();
        for (float d = 0.0f;; d += 0.05f) {
            const float dd = std::min(d, length);
            p.profile.push_back(Vec2(dd, 0.5f * col.section(seamY - dd).perimeter * (1.0f + c.ease)));
            if (dd >= length) break;
        }
        g.pattern = PetticoatPatternGenerator::generate(p);
        const float cz = col.section(seamY).centre.y;
        auto arrangement = [&](bool back, bool band) {
            PanelArrangement a;
            a.mapping = [=](const Vec2& q) {
                const float y = seamY + q.y;   // pattern y: 0 at the waist seam, negative down the skirt, up the band
                const float depth = std::max(0.0f, -q.y);
                const float w = band ? p.profile.front().y : PetticoatPatternGenerator::panelWidthAt(p, depth);
                const drape::BodyColumn::Section sec = column->section(std::min(y, tuckY));
                const float frac = std::clamp(q.x / std::max(1e-4f, w), -0.5f, 0.5f);
                const float s = back ? 0.5f * sec.perimeter + frac * 0.5f * sec.perimeter : -frac * 0.5f * sec.perimeter;
                Vec3 n;
                Vec3 x = sec.point(s, n);
                x.y = y;
                return x;
            };
            a.outwardHint = [cz](const Vec3& x) { return Vec3(x.x, 0.0f, x.z - cz); };
            return a;
        };
        g.sewn = SewnGarmentBuilder::build(g.pattern, {arrangement(false, false), arrangement(true, false), arrangement(false, true), arrangement(true, true)},
                                           spacing);
        g.sewn.name = "Saree petticoat";
        FabricPresets::apply(FabricPresets::get(c.fabric), g.sim);
        g.fit.bandEdges = {"Waistband Top"};
        g.fit.bindBandAtStart = true;
        g.fit.framedBandAttachment = true;
        g.fit.seamClosingSteps = 30;
        g.fit.gravityRampSteps = 60;
        g.fit.maxSteps = 240;
        g.fitPoseClip = MotionController::kAPoseClip;
        return g;
    }
};

} // namespace clo3d
