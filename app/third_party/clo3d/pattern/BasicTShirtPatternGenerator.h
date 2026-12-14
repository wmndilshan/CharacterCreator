#pragma once
#include "../garment/Garment.h"
#include "../garment/GarmentParameters.h"
#include "../geometry/Curve2D.h"
#include <memory>

namespace clo3d {

class PatternGenerator {
public:
    virtual ~PatternGenerator() = default;
    virtual Garment generate(const GarmentParameters& params) = 0;
};

class BasicTShirtPatternGenerator : public PatternGenerator {
public:
    Garment generate(const GarmentParameters& params) override {
        Garment g;
        g.id = GarmentId{2001};
        g.name = "Parametric T-Shirt";

        float halfBW = params.bodyWidth.asMeters() * 0.5f;
        float BL = params.bodyLength.asMeters();
        float halfSW = params.shoulderWidth.asMeters() * 0.5f;
        float halfNW = params.neckWidth.asMeters() * 0.5f;
        float ND = params.neckDepth.asMeters();
        float SL = params.sleeveLength.asMeters();
        float SW = params.sleeveWidth.asMeters();

        // 1. FRONT PANEL
        Panel front;
        front.id = PanelId{1};
        front.name = "Front Panel";
        front.offset3D = Vec3(0.0f, 1.0f, 0.15f);

        Edge f_hem{EdgeId{101}, "Hem", EdgeType::HEM, std::make_shared<LineSegment2D>(Vec2(-halfBW, 0.0f), Vec2(halfBW, 0.0f))};
        Edge f_rside{EdgeId{102}, "Right Side", EdgeType::SIDE, std::make_shared<LineSegment2D>(Vec2(halfBW, 0.0f), Vec2(halfBW, BL * 0.7f))};
        Edge f_rarm{EdgeId{103}, "Right Armhole", EdgeType::ARMHOLE, std::make_shared<BezierCubic2D>(Vec2(halfBW, BL * 0.7f), Vec2(halfSW, BL * 0.8f), Vec2(halfSW, BL * 0.9f), Vec2(halfSW, BL))};
        Edge f_rsh{EdgeId{104}, "Right Shoulder", EdgeType::SHOULDER, std::make_shared<LineSegment2D>(Vec2(halfSW, BL), Vec2(halfNW, BL))};
        Edge f_neck{EdgeId{105}, "Neckline", EdgeType::NECKLINE, std::make_shared<BezierCubic2D>(Vec2(halfNW, BL), Vec2(halfNW * 0.5f, BL - ND), Vec2(-halfNW * 0.5f, BL - ND), Vec2(-halfNW, BL))};
        Edge f_lsh{EdgeId{106}, "Left Shoulder", EdgeType::SHOULDER, std::make_shared<LineSegment2D>(Vec2(-halfNW, BL), Vec2(-halfSW, BL))};
        Edge f_larm{EdgeId{107}, "Left Armhole", EdgeType::ARMHOLE, std::make_shared<BezierCubic2D>(Vec2(-halfSW, BL), Vec2(-halfSW, BL * 0.9f), Vec2(-halfSW, BL * 0.8f), Vec2(-halfBW, BL * 0.7f))};
        Edge f_lside{EdgeId{108}, "Left Side", EdgeType::SIDE, std::make_shared<LineSegment2D>(Vec2(-halfBW, BL * 0.7f), Vec2(-halfBW, 0.0f))};

        front.semanticEdges = {f_hem, f_rside, f_rarm, f_rsh, f_neck, f_lsh, f_larm, f_lside};
        front.updateBoundaryFromEdges();
        g.panels.push_back(front);

        // 2. BACK PANEL
        Panel back = front;
        back.id = PanelId{2};
        back.name = "Back Panel";
        back.offset3D = Vec3(0.0f, 1.0f, -0.15f);
        back.rotation3D = Vec3(0.0f, 3.14159f, 0.0f);
        g.panels.push_back(back);

        // 3. LEFT SLEEVE
        Panel sleeveL;
        sleeveL.id = PanelId{3};
        sleeveL.name = "Left Sleeve";
        sleeveL.offset3D = Vec3(-halfBW - SL * 0.5f, 1.3f, 0.0f);
        Edge sl_cap{EdgeId{301}, "Sleeve Cap", EdgeType::SLEEVE_CAP, std::make_shared<BezierCubic2D>(Vec2(-SW*0.5f, 0.0f), Vec2(0.0f, SL*0.4f), Vec2(0.0f, SL*0.4f), Vec2(SW*0.5f, 0.0f))};
        Edge sl_hem{EdgeId{302}, "Sleeve Hem", EdgeType::SLEEVE_HEM, std::make_shared<LineSegment2D>(Vec2(SW*0.5f, -SL), Vec2(-SW*0.5f, -SL))};
        sleeveL.semanticEdges = {sl_cap, sl_hem};
        sleeveL.updateBoundaryFromEdges();
        g.panels.push_back(sleeveL);

        // 4. RIGHT SLEEVE
        Panel sleeveR = sleeveL;
        sleeveR.id = PanelId{4};
        sleeveR.name = "Right Sleeve";
        sleeveR.offset3D = Vec3(halfBW + SL * 0.5f, 1.3f, 0.0f);
        g.panels.push_back(sleeveR);

        // SEAMS
        // Shoulder seams
        g.seams.push_back(Seam{SeamId{1}, PanelId{1}, EdgeId{104}, PanelId{2}, EdgeId{104}});
        g.seams.push_back(Seam{SeamId{2}, PanelId{1}, EdgeId{106}, PanelId{2}, EdgeId{106}});
        // Side seams
        g.seams.push_back(Seam{SeamId{3}, PanelId{1}, EdgeId{102}, PanelId{2}, EdgeId{102}});
        g.seams.push_back(Seam{SeamId{4}, PanelId{1}, EdgeId{108}, PanelId{2}, EdgeId{108}});

        return g;
    }
};

} // namespace clo3d
