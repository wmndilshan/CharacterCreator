#pragma once
#include "../core/Types.h"
#include <unordered_map>
#include <string>

namespace clo3d {

struct GarmentParameters {
    UnitValue bodyWidth = UnitValue::fromMeters(0.52f);
    UnitValue bodyLength = UnitValue::fromMeters(0.70f);
    UnitValue shoulderWidth = UnitValue::fromMeters(0.44f);
    UnitValue neckWidth = UnitValue::fromMeters(0.18f);
    UnitValue neckDepth = UnitValue::fromMeters(0.08f);
    UnitValue armholeDepth = UnitValue::fromMeters(0.22f);
    UnitValue sleeveLength = UnitValue::fromMeters(0.25f);
    UnitValue sleeveWidth = UnitValue::fromMeters(0.20f);
    UnitValue hemWidth = UnitValue::fromMeters(0.52f);

    void setParameter(const std::string& name, float meters) {
        if (name == "body_width") bodyWidth = UnitValue::fromMeters(meters);
        else if (name == "body_length") bodyLength = UnitValue::fromMeters(meters);
        else if (name == "shoulder_width") shoulderWidth = UnitValue::fromMeters(meters);
        else if (name == "neck_width") neckWidth = UnitValue::fromMeters(meters);
        else if (name == "neck_depth") neckDepth = UnitValue::fromMeters(meters);
        else if (name == "sleeve_length") sleeveLength = UnitValue::fromMeters(meters);
        else if (name == "sleeve_width") sleeveWidth = UnitValue::fromMeters(meters);
    }
};

} // namespace clo3d
