#pragma once
#include "../garment/Garment.h"
#include "../garment/GarmentParameters.h"
#include "../geometry/Curve2D.h"
#include "BasicTShirtPatternGenerator.h"
#include <memory>

namespace clo3d {

struct SkirtParameters {
    UnitValue waistWidth = UnitValue::fromMeters(0.38f);
    UnitValue hemWidth = UnitValue::fromMeters(0.56f);
    UnitValue length = UnitValue::fromMeters(0.50f);
};

class BasicSkirtPatternGenerator {
public:
    Garment generate(const SkirtParameters& params = SkirtParameters{}) {
        Garment g;
        g.id = GarmentId{2002};
        g.name = "Parametric A-Line Skirt";

        float halfW = params.waistWidth.asMeters() * 0.5f;
        float halfH = params.hemWidth.asMeters() * 0.5f;
        float L = params.length.asMeters();

        // 1. FRONT PANEL
        Panel front;
        front.id = PanelId{1};
        front.name = "Skirt Front Panel";
        front.offset3D = Vec3(0.0f, 0.95f, 0.12f);

        // Counter-clockwise perimeter starting from bottom-left
        Edge s_hem{EdgeId{201}, "Hem", EdgeType::HEM,
                   std::make_shared<LineSegment2D>(Vec2(-halfH, -L), Vec2(halfH, -L))};
        Edge s_rside{EdgeId{202}, "Right Side", EdgeType::SIDE,
                     std::make_shared<LineSegment2D>(Vec2(halfH, -L), Vec2(halfW, 0.0f))};
        Edge s_waist{EdgeId{203}, "Waist", EdgeType::GENERIC,
                     std::make_shared<LineSegment2D>(Vec2(halfW, 0.0f), Vec2(-halfW, 0.0f))};
        Edge s_lside{EdgeId{204}, "Left Side", EdgeType::SIDE,
                     std::make_shared<LineSegment2D>(Vec2(-halfW, 0.0f), Vec2(-halfH, -L))};

        front.semanticEdges = {s_hem, s_rside, s_waist, s_lside};
        front.updateBoundaryFromEdges();
        g.panels.push_back(front);

        // 2. BACK PANEL
        Panel back = front;
        back.id = PanelId{2};
        back.name = "Skirt Back Panel";
        back.offset3D = Vec3(0.0f, 0.95f, -0.12f);
        back.rotation3D = Vec3(0.0f, 3.14159f, 0.0f);
        g.panels.push_back(back);

        // 3. SEAMS
        // Right side seam
        g.seams.push_back(Seam{SeamId{1}, PanelId{1}, EdgeId{202}, PanelId{2}, EdgeId{202}});
        // Left side seam
        g.seams.push_back(Seam{SeamId{2}, PanelId{1}, EdgeId{204}, PanelId{2}, EdgeId{204}});

        return g;
    }
};

} // namespace clo3d
