#pragma once
// Saree petticoat (under-skirt) pattern (docs/engineering/PETTICOAT_AND_SAREE_TUCK.md).
//
// Four panels: front and back skirt panels and front and back waistband panels.
//   skirt panel: waist seam at y = 0 (width w0), sides following the measured panel width w(d) at depth d below the
//                seam (a half-girth profile, so the skirt follows the hanging-fabric column of the wearer instead of
//                flaring through the saree), hem at y = -length;
//   band panel:  rectangle w0 x bandHeight above the waist seam; its top edge ("Waistband Top") is the drawstring
//                edge bound to the body; the saree tuck is attached to the band and the top of the skirt.
// Seams: skirt side seams (2), band side seams (2), band to skirt along each waist seam (2).
#include "../garment/Garment.h"
#include "../geometry/Curve2D.h"
#include <memory>
#include <vector>

namespace clo3d {

struct PetticoatParameters {
    std::vector<Vec2> profile = {{0.0f, 0.50f}, {0.80f, 0.55f}};   // (depth below the waist seam, panel width), top to bottom
    float bandHeight = 0.04f;
};

class PetticoatPatternGenerator {
public:
    enum EdgeIds : uint64_t { kHem = 401, kSideR = 402, kWaistSeam = 403, kSideL = 404,
                              kBandBottom = 411, kBandSideR = 412, kBandTop = 413, kBandSideL = 414 };

    static float panelWidthAt(const PetticoatParameters& p, float depth) {
        const auto& f = p.profile;
        if (depth <= f.front().x) return f.front().y;
        for (size_t k = 1; k < f.size(); ++k)
            if (depth <= f[k].x) return f[k - 1].y + (f[k].y - f[k - 1].y) * (depth - f[k - 1].x) / std::max(1e-6f, f[k].x - f[k - 1].x);
        return f.back().y;
    }
    static float length(const PetticoatParameters& p) { return p.profile.back().x; }

    static Garment generate(const PetticoatParameters& p) {
        Garment g;
        g.id = GarmentId{2401};
        g.name = "Saree petticoat";
        g.panels.push_back(skirtPanel(p, PanelId{1}, "Petticoat Front"));
        g.panels.push_back(skirtPanel(p, PanelId{2}, "Petticoat Back"));
        g.panels.push_back(bandPanel(p, PanelId{3}, "Waistband Front"));
        g.panels.push_back(bandPanel(p, PanelId{4}, "Waistband Back"));
        g.seams.push_back(Seam{SeamId{1}, PanelId{1}, EdgeId{kSideR}, PanelId{2}, EdgeId{kSideR}});
        g.seams.push_back(Seam{SeamId{2}, PanelId{1}, EdgeId{kSideL}, PanelId{2}, EdgeId{kSideL}});
        g.seams.push_back(Seam{SeamId{3}, PanelId{3}, EdgeId{kBandSideR}, PanelId{4}, EdgeId{kBandSideR}});
        g.seams.push_back(Seam{SeamId{4}, PanelId{3}, EdgeId{kBandSideL}, PanelId{4}, EdgeId{kBandSideL}});
        g.seams.push_back(Seam{SeamId{5}, PanelId{3}, EdgeId{kBandBottom}, PanelId{1}, EdgeId{kWaistSeam}});
        g.seams.push_back(Seam{SeamId{6}, PanelId{4}, EdgeId{kBandBottom}, PanelId{2}, EdgeId{kWaistSeam}});
        return g;
    }

private:
    static Panel skirtPanel(const PetticoatParameters& p, PanelId id, const std::string& name) {
        Panel panel;
        panel.id = id;
        panel.name = name;
        const float L = length(p);
        std::vector<Vec2> right, left;
        for (const Vec2& q : p.profile) { right.push_back(Vec2(0.5f * q.y, -q.x)); left.push_back(Vec2(-0.5f * q.y, -q.x)); }
        std::vector<Vec2> rightUp(right.rbegin(), right.rend());   // hem -> seam
        const float wh = 0.5f * p.profile.back().y, w0 = 0.5f * p.profile.front().y;
        auto add = [&](uint64_t eid, const char* n, EdgeType t, std::shared_ptr<Curve2D> c) { panel.semanticEdges.push_back(Edge{EdgeId{eid}, n, t, std::move(c)}); };
        add(kHem, "Hem", EdgeType::HEM, std::make_shared<LineSegment2D>(Vec2(-wh, -L), Vec2(wh, -L)));
        add(kSideR, "Right Side", EdgeType::SIDE, std::make_shared<PolylineCurve2D>(rightUp));
        add(kWaistSeam, "Waist Seam", EdgeType::GENERIC, std::make_shared<LineSegment2D>(Vec2(w0, 0.0f), Vec2(-w0, 0.0f)));
        add(kSideL, "Left Side", EdgeType::SIDE, std::make_shared<PolylineCurve2D>(left));
        panel.updateBoundaryFromEdges();
        return panel;
    }
    static Panel bandPanel(const PetticoatParameters& p, PanelId id, const std::string& name) {
        Panel panel;
        panel.id = id;
        panel.name = name;
        const float w0 = 0.5f * p.profile.front().y, hb = p.bandHeight;
        auto add = [&](uint64_t eid, const char* n, EdgeType t, std::shared_ptr<Curve2D> c) { panel.semanticEdges.push_back(Edge{EdgeId{eid}, n, t, std::move(c)}); };
        add(kBandBottom, "Band Bottom", EdgeType::GENERIC, std::make_shared<LineSegment2D>(Vec2(-w0, 0.0f), Vec2(w0, 0.0f)));
        add(kBandSideR, "Band Right", EdgeType::SIDE, std::make_shared<LineSegment2D>(Vec2(w0, 0.0f), Vec2(w0, hb)));
        add(kBandTop, "Waistband Top", EdgeType::GENERIC, std::make_shared<LineSegment2D>(Vec2(w0, hb), Vec2(-w0, hb)));
        add(kBandSideL, "Band Left", EdgeType::SIDE, std::make_shared<LineSegment2D>(Vec2(-w0, hb), Vec2(-w0, 0.0f)));
        panel.updateBoundaryFromEdges();
        return panel;
    }
};

} // namespace clo3d
