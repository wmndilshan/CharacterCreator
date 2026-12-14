#pragma once
#include <string>
#include <optional>
#include <vector>
#include "../core/Types.h"
#include "../geometry/Polygon.h"
#include "../geometry/Mesh.h"
#include "Edge.h"
#include "InternalLine.h"

namespace clo3d {

struct Panel {
    PanelId id;
    std::string name;
    Polygon2D boundary;
    std::vector<Edge> semanticEdges;
    std::vector<InternalLine> internalLines;
    Grainline grainline;
    float seamAllowanceMM = 10.0f;
    Vec3 offset3D{0.0f};
    Vec3 rotation3D{0.0f};
    std::optional<GarmentMesh> mesh;

    void updateBoundaryFromEdges() {
        boundary.points.clear();
        for (const auto& edge : semanticEdges) {
            if (edge.curve) {
                auto pts = edge.curve->sample(10);
                // Exclude last point to prevent duplicates at vertices
                if (!pts.empty()) {
                    boundary.points.insert(boundary.points.end(), pts.begin(), pts.end() - 1);
                }
            }
        }
    }
};

} // namespace clo3d
