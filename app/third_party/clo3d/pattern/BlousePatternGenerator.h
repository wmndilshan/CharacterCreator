#pragma once
// Women's blouse: front left, front right, back, left and right set-in sleeves; 11 seams.
//
// Bodice outline as the set-in tee (SetInSleeveTeePatternGenerator), except:
//   * the front is split at centre front into a left and a right panel; their "Front Edge" edges form the front
//     opening, sewn only at the button positions (BlouseGarments filters the sewing pairs), so the opening can gape
//     between buttons like a real buttoned front;
//   * waist shaping through real pattern geometry: each side seam runs hem -> natural waist -> armpit through a
//     smooth curve whose narrowest point is the measured natural-waist girth plus ease (no darts are used);
//   * elbow-length sleeves (same cap construction and cap ease as the tee, solved against the same armscye).
// Front-left panel (x = wearer's left, x >= 0), CCW: hem (CF -> side) -> side (hem -> armpit) -> armscye ->
// shoulder -> front neckline half (neck point -> CF) -> front edge (CF neck -> CF hem). Front right is its mirror.
// Seams: shoulders (2), sides (2), armscye <-> cap front/back (4), underarms (2, same panel), front opening (1).
// The button placket overlap, buttons and neckline facing are render-only details (GarmentDetails); the simulated
// front edges abut at centre front. A simplified block from body measurements, not a production pattern.
#include "SetInSleeveTeePatternGenerator.h"

namespace clo3d {

struct BlouseParameters {
    SetInSleeveTeeParameters base;   // neck, shoulder, armpit, hem, sleeve (sleeveLength = underarm seam length)
    float waistX = 0.24f;            // half-width of the front (and of the back) at the natural waist
    float waistY = 1.10f;
    float frontNeckDepth = 0.09f;
};

class BlousePatternGenerator {
public:
    enum EdgeIds : uint64_t {
        kHem = 1, kSideL, kArmscyeL, kShoulderL, kNeck, kShoulderR, kArmscyeR, kSideR,   // back (as the tee)
        kFrontHem = 11, kFrontSide, kFrontArmscye, kFrontShoulder, kFrontNeck, kFrontEdge   // each front panel
    };
    enum PanelIds : uint64_t { kFrontLeft = 1, kFrontRight, kBack, kLeftSleeve, kRightSleeve };

    // Side seam (hem -> waist -> armpit) on the side `side` (+1 left, -1 right): a monotone smooth curve through the
    // three points (piecewise cubic Hermite with vertical tangent at the waist), as a polyline.
    static std::vector<Vec2> sideSeam(const BlouseParameters& p, float side) {
        const SetInSleeveTeeParameters& b = p.base;
        std::vector<Vec2> pts;
        auto seg = [&](Vec2 a, Vec2 c, bool includeEnd) {
            const int n = 12;
            for (int k = 0; k <= n; ++k) {
                if (k == n && !includeEnd) break;
                const float t = static_cast<float>(k) / n;
                // x eases in/out (zero x-slope at the waist end and at the far end), y linear.
                const float s = t * t * (3.0f - 2.0f * t);
                pts.push_back(Vec2(side * (a.x + (c.x - a.x) * s), a.y + (c.y - a.y) * t));
            }
        };
        seg(Vec2(b.hemX, b.hemY), Vec2(p.waistX, p.waistY), false);
        seg(Vec2(p.waistX, p.waistY), Vec2(b.armpitX, b.armpitY), true);
        return pts;
    }

    static Garment generate(const BlouseParameters& p) {
        Garment g;
        g.id = GarmentId{2501};
        g.name = "Blouse";
        g.panels.push_back(front(p, PanelId{kFrontLeft}, "Front Left", 1.0f));
        g.panels.push_back(front(p, PanelId{kFrontRight}, "Front Right", -1.0f));
        g.panels.push_back(back(p));
        const SetInSleeveTeeParameters& b = p.base;
        const float armscyeLength = SetInSleeveTeePatternGenerator::armscye(b, 1.0f)->length();
        const float capHeight = SetInSleeveTeePatternGenerator::solveCapHeight(0.5f * b.sleeveWidth, armscyeLength * (1.0f + b.capEase));
        g.panels.push_back(SetInSleeveTeePatternGenerator::makeSleeve(b, PanelId{kLeftSleeve}, "Left Sleeve", capHeight, 1.0f));
        g.panels.push_back(SetInSleeveTeePatternGenerator::makeSleeve(b, PanelId{kRightSleeve}, "Right Sleeve", capHeight, -1.0f));
        using S = SetInSleeveTeePatternGenerator;
        uint64_t id = 1;
        auto seam = [&](uint64_t pa, uint64_t ea, uint64_t pb, uint64_t eb) {
            g.seams.push_back(Seam{SeamId{id++}, PanelId{pa}, EdgeId{ea}, PanelId{pb}, EdgeId{eb}});
        };
        seam(kFrontLeft, kFrontShoulder, kBack, kShoulderL);
        seam(kFrontRight, kFrontShoulder, kBack, kShoulderR);
        seam(kFrontLeft, kFrontSide, kBack, kSideL);
        seam(kFrontRight, kFrontSide, kBack, kSideR);
        seam(kFrontLeft, kFrontArmscye, kLeftSleeve, S::kCapFront);
        seam(kBack, kArmscyeL, kLeftSleeve, S::kCapBack);
        seam(kFrontRight, kFrontArmscye, kRightSleeve, S::kCapFront);
        seam(kBack, kArmscyeR, kRightSleeve, S::kCapBack);
        seam(kLeftSleeve, S::kUnderarmA, kLeftSleeve, S::kUnderarmB);
        seam(kRightSleeve, S::kUnderarmA, kRightSleeve, S::kUnderarmB);
        seam(kFrontLeft, kFrontEdge, kFrontRight, kFrontEdge);   // front opening: button positions only
        return g;
    }

    enum CollarIds : uint64_t { kCollarBack = 9, kCollarFrontLeft, kCollarFrontRight, kCollarNeck = 611, kCollarTop, kCollarEndA, kCollarEndB };
    static std::shared_ptr<Curve2D> edgeCurve(const Garment& g, size_t panel, uint64_t edge) {
        for (const auto& e : g.panels[panel].semanticEdges) if (e.id.value == edge) return e.curve;
        return nullptr;
    }
    // Collar band in three pieces on the neckline, open at centre front (CharacterCreator; the school frock's construction).
    // Pattern x runs along the neckline, y up from the seam; the front corners slope outwards into points.
    static void addCollar(Garment& g, const BlouseParameters& p, float h) {
        auto line = [](Vec2 a, Vec2 c) { return std::make_shared<LineSegment2D>(a, c); };
        const float lf = neckHalf(p, 1.0f).length(), lb = edgeCurve(g, 2, kNeck)->length(), tip = 0.35f * h;
        auto band = [&](uint64_t id, const char* name, float x0, float x1, float t0, float t1) {
            Panel c; c.id = PanelId{id}; c.name = name;
            c.semanticEdges = {Edge{EdgeId{kCollarNeck}, "Collar Neck", EdgeType::NECKLINE, line(Vec2(x0, 0.0f), Vec2(x1, 0.0f))},
                               Edge{EdgeId{kCollarEndB}, "Collar End", EdgeType::GENERIC, line(Vec2(x1, 0.0f), Vec2(t1, h))},
                               Edge{EdgeId{kCollarTop}, "Collar Edge", EdgeType::HEM, line(Vec2(t1, h), Vec2(t0, h))},
                               Edge{EdgeId{kCollarEndA}, "Collar End", EdgeType::GENERIC, line(Vec2(t0, h), Vec2(x0, 0.0f))}};
            c.updateBoundaryFromEdges();
            g.panels.push_back(c);
        };
        band(kCollarBack, "Collar Back", -0.5f * lb, 0.5f * lb, -0.5f * lb, 0.5f * lb);
        band(kCollarFrontLeft, "Collar Front Left", 0.0f, lf, -tip, lf);
        band(kCollarFrontRight, "Collar Front Right", -lf, 0.0f, -lf, tip);
        uint64_t id = g.seams.size() + 1;
        auto seam = [&](uint64_t pa, uint64_t ea, uint64_t pb, uint64_t eb) { g.seams.push_back(Seam{SeamId{id++}, PanelId{pa}, EdgeId{ea}, PanelId{pb}, EdgeId{eb}}); };
        seam(kBack, kNeck, kCollarBack, kCollarNeck);
        seam(kFrontLeft, kFrontNeck, kCollarFrontLeft, kCollarNeck);
        seam(kFrontRight, kFrontNeck, kCollarFrontRight, kCollarNeck);
        seam(kCollarBack, kCollarEndB, kCollarFrontLeft, kCollarEndB);
        seam(kCollarBack, kCollarEndA, kCollarFrontRight, kCollarEndA);
    }

    static constexpr size_t kFrontOpeningSeam = 10;   // index of the front-opening seam in Garment::seams

    // Front neckline half from the neck point (side * neckHalfWidth, neckBaseY) to centre front: the first half of the
    // tee's neckline Bezier at the blouse depth (de Casteljau split at t = 0.5, exact).
    static BezierCubic2D neckHalf(const BlouseParameters& p, float side) {
        const SetInSleeveTeeParameters& b = p.base;
        const Vec2 a(side * b.neckHalfWidth, b.neckBaseY), c1(side * b.neckHalfWidth * 0.6f, b.neckBaseY - p.frontNeckDepth);
        const Vec2 c2(-side * b.neckHalfWidth * 0.6f, b.neckBaseY - p.frontNeckDepth), d(-side * b.neckHalfWidth, b.neckBaseY);
        const Vec2 ab = (a + c1) * 0.5f, bc = (c1 + c2) * 0.5f, cd = (c2 + d) * 0.5f;
        const Vec2 abc = (ab + bc) * 0.5f, bcd = (bc + cd) * 0.5f, mid = (abc + bcd) * 0.5f;
        return BezierCubic2D(a, ab, abc, Vec2(0.0f, mid.y));
    }
    static float centreFrontNeckY(const BlouseParameters& p) { return neckHalf(p, 1.0f).p3.y; }

private:
    static std::shared_ptr<Curve2D> poly(const std::vector<Vec2>& v) { return std::make_shared<PolylineCurve2D>(v); }
    static std::shared_ptr<Curve2D> reversedCurve(const Curve2D& c, int n = 24) {
        std::vector<Vec2> v;
        for (int k = n; k >= 0; --k) v.push_back(c.evaluate(static_cast<float>(k) / n));
        return poly(v);
    }

    // side = +1: front left (x >= 0). side = -1: front right, the mirror image, built with reversed traversal.
    static Panel front(const BlouseParameters& p, PanelId id, const std::string& name, float side) {
        const SetInSleeveTeeParameters& b = p.base;
        struct E { uint64_t id; const char* name; EdgeType type; std::vector<Vec2> pts; };
        auto sample = [](const Curve2D& c, int n) { std::vector<Vec2> v; for (int k = 0; k <= n; ++k) v.push_back(c.evaluate(static_cast<float>(k) / n)); return v; };
        const float cfNeckY = centreFrontNeckY(p);
        // Left panel edges, CCW.
        std::vector<E> e;
        e.push_back({kFrontHem, "Hem", EdgeType::HEM, {Vec2(0.0f, b.hemY), Vec2(b.hemX, b.hemY)}});
        e.push_back({kFrontSide, "Side", EdgeType::SIDE, sideSeam(p, 1.0f)});
        e.push_back({kFrontArmscye, "Armscye", EdgeType::ARMHOLE, sample(*SetInSleeveTeePatternGenerator::armscye(b, 1.0f), 24)});
        e.push_back({kFrontShoulder, "Shoulder", EdgeType::SHOULDER, {Vec2(b.shoulderX, b.shoulderY), Vec2(b.neckHalfWidth, b.neckBaseY)}});
        e.push_back({kFrontNeck, "Neckline", EdgeType::NECKLINE, sample(neckHalf(p, 1.0f), 16)});
        e.push_back({kFrontEdge, "Front Edge", EdgeType::GENERIC, {Vec2(0.0f, cfNeckY), Vec2(0.0f, b.hemY)}});
        Panel panel;
        panel.id = id;
        panel.name = name;
        auto curve = [&](const std::vector<Vec2>& v) -> std::shared_ptr<Curve2D> {
            if (v.size() == 2) return std::make_shared<LineSegment2D>(v[0], v[1]);
            return poly(v);
        };
        if (side > 0.0f) {
            for (auto& x : e) panel.semanticEdges.push_back(Edge{EdgeId{x.id}, x.name, x.type, curve(x.pts)});
        } else {
            for (auto it = e.rbegin(); it != e.rend(); ++it) {
                std::vector<Vec2> v(it->pts.rbegin(), it->pts.rend());
                for (auto& q : v) q.x = -q.x;
                panel.semanticEdges.push_back(Edge{EdgeId{it->id}, it->name, it->type, curve(v)});
            }
        }
        panel.updateBoundaryFromEdges();
        return panel;
    }

    static Panel back(const BlouseParameters& p) {
        const SetInSleeveTeeParameters& b = p.base;
        Panel panel;
        panel.id = PanelId{kBack};
        panel.name = "Back";
        auto add = [&](uint64_t eid, const char* n, EdgeType t, std::shared_ptr<Curve2D> c) {
            panel.semanticEdges.push_back(Edge{EdgeId{eid}, n, t, std::move(c)});
        };
        auto line = [](Vec2 a, Vec2 c) { return std::make_shared<LineSegment2D>(a, c); };
        const Vec2 shL(b.shoulderX, b.shoulderY), shR(-b.shoulderX, b.shoulderY);
        const Vec2 nkL(b.neckHalfWidth, b.neckBaseY), nkR(-b.neckHalfWidth, b.neckBaseY);
        add(kHem, "Hem", EdgeType::HEM, line(Vec2(-b.hemX, b.hemY), Vec2(b.hemX, b.hemY)));
        add(kSideL, "Left Side", EdgeType::SIDE, poly(sideSeam(p, 1.0f)));
        add(kArmscyeL, "Left Armscye", EdgeType::ARMHOLE, SetInSleeveTeePatternGenerator::armscye(b, 1.0f));
        add(kShoulderL, "Left Shoulder", EdgeType::SHOULDER, line(shL, nkL));
        add(kNeck, "Neckline", EdgeType::NECKLINE,
            std::make_shared<BezierCubic2D>(nkL, Vec2(nkL.x * 0.6f, b.neckBaseY - b.backNeckDepth), Vec2(nkR.x * 0.6f, b.neckBaseY - b.backNeckDepth), nkR));
        add(kShoulderR, "Right Shoulder", EdgeType::SHOULDER, line(nkR, shR));
        add(kArmscyeR, "Right Armscye", EdgeType::ARMHOLE, reversedCurve(*SetInSleeveTeePatternGenerator::armscye(b, -1.0f)));
        std::vector<Vec2> sideR = sideSeam(p, -1.0f);
        std::reverse(sideR.begin(), sideR.end());
        add(kSideR, "Right Side", EdgeType::SIDE, poly(sideR));
        panel.updateBoundaryFromEdges();
        return panel;
    }
};

} // namespace clo3d
