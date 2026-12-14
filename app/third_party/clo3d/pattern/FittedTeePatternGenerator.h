#pragma once
// Two-panel short-sleeve T-shirt with grown-on (kimono) sleeves, sized from body measurements.
//
// Front and back panels share one outline (the back has a shallower neckline). Each panel is a closed CCW loop of
// semantic edges; eight seams join front and back: left/right side, underarm, sleeve top and shoulder. Grown-on
// sleeves avoid a separate armhole/sleeve-cap seam, which keeps every seam a 1:1 edge pair of equal length.
// Panel coordinates are metres; x is the wearer's left (+x) as seen from the front, y is up.
#include "../garment/Garment.h"
#include "../geometry/Curve2D.h"
#include <memory>

namespace clo3d {

struct FittedTeeParameters {
    float neckBaseY = 1.50f;       // y of the neck joint
    float neckHalfWidth = 0.075f;
    float frontNeckDepth = 0.07f;
    float backNeckDepth = 0.02f;
    float shoulderX = 0.24f;       // shoulder point
    float shoulderY = 1.47f;
    float cuffX = 0.38f;           // sleeve opening
    float cuffCenterY = 1.45f;
    float cuffHalfHeight = 0.10f;
    float armpitX = 0.225f;
    float armpitY = 1.30f;
    float hemX = 0.275f;
    float hemY = 0.84f;

    // Ease values are added to body measurements: chest +9 cm per half panel width, hip +9 cm; the armpit sits 16 cm
    // below the shoulder joint so the underarm clears the T-pose arm.
    static FittedTeeParameters fromBody(float neckBaseY, float shoulderX, float shoulderY, float upperArmRadius,
                                        float elbowX, float elbowY, float chestHalfWidth, float hipHalfWidth,
                                        float hipJointY) {
        FittedTeeParameters p;
        p.neckBaseY = neckBaseY + 0.015f;
        p.shoulderX = shoulderX;
        p.shoulderY = shoulderY + upperArmRadius + 0.01f;
        p.cuffX = elbowX - 0.03f;
        p.cuffCenterY = elbowY;
        p.cuffHalfHeight = upperArmRadius * 2.3f;
        p.armpitX = chestHalfWidth + 0.11f;
        p.armpitY = shoulderY - 0.16f;
        p.hemX = std::max(hipHalfWidth + 0.09f, p.armpitX + 0.02f);
        p.hemY = hipJointY - 0.03f;
        return p;
    }
};

class FittedTeePatternGenerator {
public:
    enum EdgeIds : uint64_t {
        kHem = 1, kSideL, kUnderarmL, kCuffL, kSleeveTopL, kShoulderL, kNeck, kShoulderR, kSleeveTopR, kCuffR,
        kUnderarmR, kSideR
    };

    static Garment generate(const FittedTeeParameters& p) {
        Garment g;
        g.id = GarmentId{2101};
        g.name = "Fitted Kimono-Sleeve T-Shirt";
        g.panels.push_back(makePanel(p, PanelId{1}, "Front", p.frontNeckDepth));
        g.panels.push_back(makePanel(p, PanelId{2}, "Back", p.backNeckDepth));
        uint64_t seamId = 1;
        for (uint64_t e : {kSideL, kUnderarmL, kSleeveTopL, kShoulderL, kShoulderR, kSleeveTopR, kUnderarmR, kSideR}) {
            g.seams.push_back(Seam{SeamId{seamId++}, PanelId{1}, EdgeId{e}, PanelId{2}, EdgeId{e}});
        }
        return g;
    }

private:
    static Panel makePanel(const FittedTeeParameters& p, PanelId id, const std::string& name, float neckDepth) {
        Panel panel;
        panel.id = id;
        panel.name = name;
        const float cuffTop = p.cuffCenterY + p.cuffHalfHeight, cuffBottom = p.cuffCenterY - p.cuffHalfHeight;
        const float neckY = p.neckBaseY;
        auto line = [](Vec2 a, Vec2 b) { return std::make_shared<LineSegment2D>(a, b); };
        auto add = [&](uint64_t eid, const char* n, EdgeType t, std::shared_ptr<Curve2D> c) {
            panel.semanticEdges.push_back(Edge{EdgeId{eid}, n, t, std::move(c)});
        };
        const Vec2 hemL(p.hemX, p.hemY), hemR(-p.hemX, p.hemY);
        const Vec2 pitL(p.armpitX, p.armpitY), pitR(-p.armpitX, p.armpitY);
        const Vec2 cuffBL(p.cuffX, cuffBottom), cuffTL(p.cuffX, cuffTop);
        const Vec2 cuffBR(-p.cuffX, cuffBottom), cuffTR(-p.cuffX, cuffTop);
        const Vec2 shL(p.shoulderX, p.shoulderY), shR(-p.shoulderX, p.shoulderY);
        const Vec2 nkL(p.neckHalfWidth, neckY), nkR(-p.neckHalfWidth, neckY);
        const float pitRound = 0.35f * (cuffBottom - p.armpitY);

        add(kHem, "Hem", EdgeType::HEM, line(hemR, hemL));
        add(kSideL, "Left Side", EdgeType::SIDE, line(hemL, pitL));
        add(kUnderarmL, "Left Underarm", EdgeType::ARMHOLE,
            std::make_shared<BezierCubic2D>(pitL, pitL + Vec2(0.0f, pitRound), Vec2(0.5f * (pitL.x + cuffBL.x), cuffBottom), cuffBL));
        add(kCuffL, "Left Cuff", EdgeType::SLEEVE_HEM, line(cuffBL, cuffTL));
        add(kSleeveTopL, "Left Sleeve Top", EdgeType::SHOULDER, line(cuffTL, shL));
        add(kShoulderL, "Left Shoulder", EdgeType::SHOULDER, line(shL, nkL));
        add(kNeck, "Neckline", EdgeType::NECKLINE,
            std::make_shared<BezierCubic2D>(nkL, Vec2(nkL.x * 0.6f, neckY - neckDepth), Vec2(nkR.x * 0.6f, neckY - neckDepth), nkR));
        add(kShoulderR, "Right Shoulder", EdgeType::SHOULDER, line(nkR, shR));
        add(kSleeveTopR, "Right Sleeve Top", EdgeType::SHOULDER, line(shR, cuffTR));
        add(kCuffR, "Right Cuff", EdgeType::SLEEVE_HEM, line(cuffTR, cuffBR));
        add(kUnderarmR, "Right Underarm", EdgeType::ARMHOLE,
            std::make_shared<BezierCubic2D>(cuffBR, Vec2(0.5f * (pitR.x + cuffBR.x), cuffBottom), pitR + Vec2(0.0f, pitRound), pitR));
        add(kSideR, "Right Side", EdgeType::SIDE, line(pitR, hemR));
        panel.updateBoundaryFromEdges();
        return panel;
    }
};

} // namespace clo3d
