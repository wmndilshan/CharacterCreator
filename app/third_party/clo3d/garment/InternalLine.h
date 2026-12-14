#pragma once
#include "../core/Types.h"
#include "../geometry/Curve2D.h"
#include <string>
#include <memory>

namespace clo3d {

enum class InternalLineType { DART, FOLD_LINE, CUT_LINE, POCKET_PLACEMENT, PLEAT };

struct InternalLine {
    uint64_t id;
    std::string name;
    InternalLineType type = InternalLineType::DART;
    std::shared_ptr<Curve2D> curve;
};

struct Grainline {
    Vec2 start{0.0f, 0.0f};
    Vec2 end{0.0f, 1.0f};
    float angleDeg = 90.0f;
    std::string label = "DL";
};

} // namespace clo3d
