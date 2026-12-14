#pragma once
#include <string>
#include "../core/Types.h"

namespace clo3d {

enum class SeamType { OVERLOCK, FLAT_FELLED, SINGLE_NEEDLE };

struct Seam {
    SeamId id;
    PanelId panelA;
    EdgeId edgeA;
    PanelId panelB;
    EdgeId edgeB;
    SeamType type = SeamType::OVERLOCK;
    float strength = 1.0f;
    float seamAllowanceMM = 10.0f;

    bool isEdgeMatch(float lenA, float lenB, float tolerance = 0.25f) const {
        if (lenA <= 0.0f || lenB <= 0.0f) return false;
        float diff = std::abs(lenA - lenB);
        return (diff / std::max(lenA, lenB)) <= tolerance;
    }
};

} // namespace clo3d
