#pragma once
#include <cstdint>
#include <string>
#include <variant>

namespace clo3d {

template<typename Tag>
struct Id {
    uint64_t value = 0;
    
    bool isValid() const { return value != 0; }
    bool operator==(const Id& other) const { return value == other.value; }
    bool operator!=(const Id& other) const { return value != other.value; }
    bool operator<(const Id& other) const { return value < other.value; }
};

struct GarmentTag {};
struct PanelTag {};
struct SeamTag {};
struct MaterialTag {};
struct EntityTag {};
struct EdgeTag {};

using GarmentId = Id<GarmentTag>;
using PanelId = Id<PanelTag>;
using SeamId = Id<SeamTag>;
using MaterialId = Id<MaterialTag>;
using EntityId = Id<EntityTag>;
using EdgeId = Id<EdgeTag>;

enum class Unit { MM, CM, M };

struct UnitValue {
    float value = 0.0f;
    Unit unit = Unit::M;

    float toMM() const {
        switch (unit) {
            case Unit::MM: return value;
            case Unit::CM: return value * 10.0f;
            case Unit::M:  return value * 1000.0f;
        }
        return value;
    }
    float asCM()     const { return toMM() / 10.0f; }
    float asMeters() const { return toMM() / 1000.0f; }

    static UnitValue fromMeters(float m) { return UnitValue{m, Unit::M}; }
    static UnitValue fromCM(float cm)    { return UnitValue{cm, Unit::CM}; }
    static UnitValue fromMM(float mm)    { return UnitValue{mm, Unit::MM}; }
};

template<typename T, typename E = std::string>
using Result = std::variant<T, E>;

} // namespace clo3d
