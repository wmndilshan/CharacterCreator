#pragma once
// Two-panel circle-cut skirt (front + back), parameterised by the fraction `sweep` of a full circle (0.5 = half
// circle, 1.0 = full circle) that the two panels form together.
//
// Each panel is an annular sector of angle a = pi * sweep: waist arc radius r = waistGirth / (2 pi sweep), hem arc
// radius r + length. The waist arcs together measure exactly waistGirth; the girth at slant distance d below the
// waist is waistGirth + 2 pi sweep d. Edges (CCW): hem, right side, waist, left side; the side seams join the
// radial edges of the two panels. Pattern coordinates: arc centre at (0, r), waist arc through (0, 0), hem downwards.
// A simplified block (no waistband piece, darts, seam allowance or grading).
#include "../garment/Garment.h"
#include "../geometry/Curve2D.h"
#include <cmath>
#include <memory>

namespace clo3d {

// Exact circular arc. Angles are measured from straight down (0) towards +x.
class ArcCurve2D : public Curve2D {
public:
    ArcCurve2D(Vec2 centre, float radius, float startAngle, float endAngle)
        : c_(centre), r_(radius), a0_(startAngle), a1_(endAngle) {}
    CurveType getType() const override { return CurveType::ARC; }
    // Angle measured from the downward direction (0 = straight down from the centre), positive towards +x.
    Vec2 evaluate(float t) const override {
        const float a = a0_ + (a1_ - a0_) * t;
        return c_ + r_ * Vec2(std::sin(a), -std::cos(a));
    }
    float length() const override { return r_ * std::abs(a1_ - a0_); }

private:
    Vec2 c_;
    float r_, a0_, a1_;
};

struct CircleSkirtParameters {
    float waistGirth = 0.97f;   // finished waist girth (both panels)
    float length = 0.55f;       // waist to hem along the panel centre line
    float sweep = 1.0f;         // fraction of a full circle formed by the two panels together
};

class CircleSkirtPatternGenerator {
public:
    enum EdgeIds : uint64_t { kHem = 301, kSideR, kWaist, kSideL };

    static float waistRadius(const CircleSkirtParameters& p) { return p.waistGirth / (2.0f * 3.14159265f * p.sweep); }
    static float girthAtDepth(const CircleSkirtParameters& p, float d) { return p.waistGirth + 2.0f * 3.14159265f * p.sweep * d; }

    static Garment generate(const CircleSkirtParameters& p) {
        Garment g;
        g.id = GarmentId{2301};
        g.name = "Circle Skirt";
        g.panels.push_back(makePanel(p, PanelId{1}, "Skirt Front"));
        g.panels.push_back(makePanel(p, PanelId{2}, "Skirt Back"));
        g.seams.push_back(Seam{SeamId{1}, PanelId{1}, EdgeId{kSideR}, PanelId{2}, EdgeId{kSideR}});
        g.seams.push_back(Seam{SeamId{2}, PanelId{1}, EdgeId{kSideL}, PanelId{2}, EdgeId{kSideL}});
        return g;
    }

private:
    static Panel makePanel(const CircleSkirtParameters& p, PanelId id, const std::string& name) {
        Panel panel;
        panel.id = id;
        panel.name = name;
        const float r = waistRadius(p), R = r + p.length, half = 0.5f * 3.14159265f * p.sweep;
        const Vec2 c(0.0f, r);
        auto at = [&](float rho, float a) { return c + rho * Vec2(std::sin(a), -std::cos(a)); };
        auto add = [&](uint64_t eid, const char* n, EdgeType t, std::shared_ptr<Curve2D> curve) {
            panel.semanticEdges.push_back(Edge{EdgeId{eid}, n, t, std::move(curve)});
        };
        add(kHem, "Hem", EdgeType::HEM, std::make_shared<ArcCurve2D>(c, R, -half, half));
        add(kSideR, "Right Side", EdgeType::SIDE, std::make_shared<LineSegment2D>(at(R, half), at(r, half)));
        add(kWaist, "Waist", EdgeType::GENERIC, std::make_shared<ArcCurve2D>(c, r, half, -half));
        add(kSideL, "Left Side", EdgeType::SIDE, std::make_shared<LineSegment2D>(at(r, -half), at(R, -half)));
        panel.updateBoundaryFromEdges();
        return panel;
    }
};

} // namespace clo3d
