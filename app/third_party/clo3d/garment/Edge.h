#pragma once
#include "../core/Types.h"
#include "../geometry/Math.h"
#include "../geometry/Curve2D.h"
#include <string>
#include <memory>
#include <vector>

namespace clo3d {

enum class EdgeType { SHOULDER, ARMHOLE, SIDE, HEM, NECKLINE, SLEEVE_CAP, SLEEVE_HEM, GENERIC };

struct Edge {
    EdgeId id;
    std::string name;
    EdgeType type = EdgeType::GENERIC;
    std::shared_ptr<Curve2D> curve;
    float seamAllowanceMM = 10.0f;
    std::vector<float> notchPositions; // Positions along curve [0, 1]

    float getLength() const {
        return curve ? curve->length() : 0.0f;
    }
};

} // namespace clo3d
