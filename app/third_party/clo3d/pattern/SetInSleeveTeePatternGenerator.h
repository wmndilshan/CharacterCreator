#pragma once
// Short-sleeve T-shirt with SET-IN sleeves: front bodice, back bodice, left sleeve, right sleeve, 10 seams.
//
// Bodice (front/back, same outline except neck depth), CCW, x = wearer's left as seen from the front:
//   hem -> left side -> left armscye -> left shoulder -> neckline -> right shoulder -> right armscye -> right side
// Sleeve (left; the right sleeve is its mirror image), CCW, x around the arm, y along it (cap up):
//   hem -> underarm B -> cap front -> cap back -> underarm A
// Seams: shoulders (2), sides (2), front armscye <-> cap front (2), back armscye <-> cap back (2),
//        sleeve underarm A <-> underarm B (2, same panel).
// The cap height is solved so that each cap half is `capEase` longer than its armscye (sleeve-cap ease), so the seam
// lengths are compatible by construction (checked in tests). All values are metres. This is a simplified block
// derived from body measurements; it has no seam allowance, darts or grading and is not a production pattern.
#include "../garment/Garment.h"
#include "../geometry/Curve2D.h"
#include <memory>

namespace clo3d {

struct SetInSleeveTeeParameters {
    float neckBaseY = 1.46f;
    float neckHalfWidth = 0.075f;
    float frontNeckDepth = 0.07f;
    float backNeckDepth = 0.02f;
    float shoulderX = 0.21f;        // shoulder point (end of the shoulder seam, top of the armscye)
    float shoulderY = 1.44f;
    float armpitX = 0.20f;          // bottom of the armscye / top of the side seam
    float armpitY = 1.22f;
    float hemX = 0.27f;
    float hemY = 0.80f;
    float sleeveWidth = 0.40f;      // at the cap base (biceps line), = circumference of the sleeve
    float sleeveHemWidth = 0.37f;
    float sleeveLength = 0.14f;     // underarm seam length
    float capEase = 0.04f;          // cap half length = (1 + capEase) * armscye length

    // Bodice width from the chest GIRTH with `chestEase` (front + back panels = girth * (1 + ease)); sizing from the
    // torso half-width alone made the bodice ~13% smaller than the SMPL chest girth, and the tension dragged the
    // underarm seam junction up into the armpit crease (measured: junction 4.5 cm above its pattern position).
    static SetInSleeveTeeParameters fromBody(float neckBaseY, float shoulderJointX, float shoulderJointY, float upperArmRadius,
                                             float chestCircumference, float hipHalfWidth, float hipJointY, float chestEase = 0.12f) {
        SetInSleeveTeeParameters p;
        p.neckBaseY = neckBaseY + 0.015f;
        p.shoulderX = shoulderJointX + 0.035f;
        p.shoulderY = shoulderJointY + upperArmRadius + 0.012f;
        p.armpitX = 0.25f * chestCircumference * (1.0f + chestEase);
        p.armpitY = shoulderJointY - 0.18f;
        p.hemX = std::max(hipHalfWidth + 0.09f, p.armpitX + 0.02f);
        p.hemY = hipJointY - 0.03f;
        p.sleeveWidth = 2.0f * 3.14159265f * upperArmRadius * 1.25f;
        p.sleeveHemWidth = p.sleeveWidth * 0.92f;
        return p;
    }
};

class SetInSleeveTeePatternGenerator {
public:
    enum EdgeIds : uint64_t {
        kHem = 1, kSideL, kArmscyeL, kShoulderL, kNeck, kShoulderR, kArmscyeR, kSideR,   // bodice
        kSleeveHem = 21, kUnderarmB, kCapFront, kCapBack, kUnderarmA                     // sleeve
    };

    static std::shared_ptr<Curve2D> armscye(const SetInSleeveTeeParameters& p, float side) {
        // From the armpit up to the shoulder point, scooped in towards the body (x smaller than both ends).
        const Vec2 a(side * p.armpitX, p.armpitY), s(side * p.shoulderX, p.shoulderY);
        const float inward = std::min(p.armpitX, p.shoulderX) - 0.025f;
        return std::make_shared<BezierCubic2D>(a, Vec2(side * inward, p.armpitY + 0.03f), Vec2(side * inward, p.shoulderY - 0.09f), s);
    }

    // Cap half from the underarm corner (side * W/2, 0) to the cap top (0, H).
    static std::shared_ptr<BezierCubic2D> capHalf(float halfWidth, float height, float side) {
        return std::make_shared<BezierCubic2D>(Vec2(side * halfWidth, 0.0f), Vec2(side * halfWidth * 0.55f, height * 0.15f),
                                               Vec2(side * halfWidth * 0.30f, height), Vec2(0.0f, height));
    }

    // Cap height whose half-curve length equals targetLength (bisection; monotone in height).
    static float solveCapHeight(float halfWidth, float targetLength) {
        float lo = 0.005f, hi = 0.5f;
        for (int i = 0; i < 60; ++i) {
            const float mid = 0.5f * (lo + hi);
            (capHalf(halfWidth, mid, 1.0f)->length() < targetLength ? lo : hi) = mid;
        }
        return 0.5f * (lo + hi);
    }

    static Garment generate(const SetInSleeveTeeParameters& p) {
        Garment g;
        g.id = GarmentId{2201};
        g.name = "Set-In Sleeve T-Shirt";
        g.panels.push_back(makeBodice(p, PanelId{1}, "Front", p.frontNeckDepth));
        g.panels.push_back(makeBodice(p, PanelId{2}, "Back", p.backNeckDepth));
        const float armscyeLength = armscye(p, 1.0f)->length();
        const float capHeight = solveCapHeight(0.5f * p.sleeveWidth, armscyeLength * (1.0f + p.capEase));
        g.panels.push_back(makeSleeve(p, PanelId{3}, "Left Sleeve", capHeight, 1.0f));
        g.panels.push_back(makeSleeve(p, PanelId{4}, "Right Sleeve", capHeight, -1.0f));
        uint64_t id = 1;
        auto seam = [&](uint64_t pa, uint64_t ea, uint64_t pb, uint64_t eb) {
            g.seams.push_back(Seam{SeamId{id++}, PanelId{pa}, EdgeId{ea}, PanelId{pb}, EdgeId{eb}});
        };
        seam(1, kShoulderL, 2, kShoulderL); seam(1, kShoulderR, 2, kShoulderR);
        seam(1, kSideL, 2, kSideL);         seam(1, kSideR, 2, kSideR);
        seam(1, kArmscyeL, 3, kCapFront);   seam(2, kArmscyeL, 3, kCapBack);
        seam(1, kArmscyeR, 4, kCapFront);   seam(2, kArmscyeR, 4, kCapBack);
        seam(3, kUnderarmA, 3, kUnderarmB); seam(4, kUnderarmA, 4, kUnderarmB);
        return g;
    }

    // Building blocks, also used by BlousePatternGenerator (same sleeve and armscye construction).
    static Panel makeBodice(const SetInSleeveTeeParameters& p, PanelId id, const std::string& name, float neckDepth) {
        Panel panel;
        panel.id = id;
        panel.name = name;
        auto line = [](Vec2 a, Vec2 b) { return std::make_shared<LineSegment2D>(a, b); };
        auto add = [&](uint64_t eid, const char* n, EdgeType t, std::shared_ptr<Curve2D> c) {
            panel.semanticEdges.push_back(Edge{EdgeId{eid}, n, t, std::move(c)});
        };
        const Vec2 hemL(p.hemX, p.hemY), hemR(-p.hemX, p.hemY);
        const Vec2 pitL(p.armpitX, p.armpitY), pitR(-p.armpitX, p.armpitY);
        const Vec2 shL(p.shoulderX, p.shoulderY), shR(-p.shoulderX, p.shoulderY);
        const Vec2 nkL(p.neckHalfWidth, p.neckBaseY), nkR(-p.neckHalfWidth, p.neckBaseY);
        add(kHem, "Hem", EdgeType::HEM, line(hemR, hemL));
        add(kSideL, "Left Side", EdgeType::SIDE, line(hemL, pitL));
        add(kArmscyeL, "Left Armscye", EdgeType::ARMHOLE, armscye(p, 1.0f));
        add(kShoulderL, "Left Shoulder", EdgeType::SHOULDER, line(shL, nkL));
        add(kNeck, "Neckline", EdgeType::NECKLINE,
            std::make_shared<BezierCubic2D>(nkL, Vec2(nkL.x * 0.6f, p.neckBaseY - neckDepth), Vec2(nkR.x * 0.6f, p.neckBaseY - neckDepth), nkR));
        add(kShoulderR, "Right Shoulder", EdgeType::SHOULDER, line(nkR, shR));
        auto armR = armscye(p, -1.0f);   // armpit -> shoulder; reverse it so the outline stays CCW
        auto* bz = static_cast<BezierCubic2D*>(armR.get());
        add(kArmscyeR, "Right Armscye", EdgeType::ARMHOLE, std::make_shared<BezierCubic2D>(bz->p3, bz->p2, bz->p1, bz->p0));
        add(kSideR, "Right Side", EdgeType::SIDE, line(pitR, hemR));
        panel.updateBoundaryFromEdges();
        return panel;
    }

    // side = +1: left sleeve (cap front on +x). side = -1: mirror image (cap front on -x), still CCW.
    static Panel makeSleeve(const SetInSleeveTeeParameters& p, PanelId id, const std::string& name, float capHeight, float side) {
        Panel panel;
        panel.id = id;
        panel.name = name;
        const float w = 0.5f * p.sleeveWidth, wh = 0.5f * p.sleeveHemWidth, L = p.sleeveLength;
        auto line = [](Vec2 a, Vec2 b) { return std::make_shared<LineSegment2D>(a, b); };
        auto add = [&](uint64_t eid, const char* n, EdgeType t, std::shared_ptr<Curve2D> c) {
            panel.semanticEdges.push_back(Edge{EdgeId{eid}, n, t, std::move(c)});
        };
        auto reversed = [](const std::shared_ptr<BezierCubic2D>& b) { return std::make_shared<BezierCubic2D>(b->p3, b->p2, b->p1, b->p0); };
        if (side > 0.0f) {
            add(kSleeveHem, "Sleeve Hem", EdgeType::SLEEVE_HEM, line(Vec2(-wh, -L), Vec2(wh, -L)));
            add(kUnderarmB, "Underarm B", EdgeType::SIDE, line(Vec2(wh, -L), Vec2(w, 0.0f)));
            add(kCapFront, "Cap Front", EdgeType::SLEEVE_CAP, capHalf(w, capHeight, 1.0f));
            add(kCapBack, "Cap Back", EdgeType::SLEEVE_CAP, reversed(capHalf(w, capHeight, -1.0f)));
            add(kUnderarmA, "Underarm A", EdgeType::SIDE, line(Vec2(-w, 0.0f), Vec2(-wh, -L)));
        } else {
            add(kSleeveHem, "Sleeve Hem", EdgeType::SLEEVE_HEM, line(Vec2(-wh, -L), Vec2(wh, -L)));
            add(kUnderarmA, "Underarm A", EdgeType::SIDE, line(Vec2(wh, -L), Vec2(w, 0.0f)));
            add(kCapBack, "Cap Back", EdgeType::SLEEVE_CAP, capHalf(w, capHeight, 1.0f));
            add(kCapFront, "Cap Front", EdgeType::SLEEVE_CAP, reversed(capHalf(w, capHeight, -1.0f)));
            add(kUnderarmB, "Underarm B", EdgeType::SIDE, line(Vec2(-w, 0.0f), Vec2(-wh, -L)));
        }
        panel.updateBoundaryFromEdges();
        return panel;
    }
};

} // namespace clo3d
