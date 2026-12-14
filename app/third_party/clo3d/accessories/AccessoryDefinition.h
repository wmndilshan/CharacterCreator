#pragma once
// Serialisable accessory configuration (ACCESSORIES_ARCHITECTURE.md, "Definition, instance, assembly"). A definition holds parameters
// only: no geometry and no simulation state. AccessoryFactory builds a WornAccessory from it and the avatar.
#include "Bracelet.h"
#include "Cap.h"
#include "Necklace.h"
#include "Ring.h"
#include "Spectacles.h"
#include "Wristwatch.h"

namespace clo3d {

// User adjustment of a rigid accessory after fitting, in its anchor's frame (bind space): rotation (degrees, XYZ) about the anchor
// origin, then translation. Applied only to Rigid kinds (spectacles, ring, cap); the watch and necklace have their own fit controls.
struct AccessoryPlacement {
    Vec3 offset{0.0f};
    Vec3 rotationDeg{0.0f};
    bool identity() const { return offset == Vec3(0.0f) && rotationDeg == Vec3(0.0f); }
    std::string validate() const {
        for (int k = 0; k < 3; ++k) {
            if (!std::isfinite(offset[k]) || std::abs(offset[k]) > 0.03f) return "placement offset beyond 30 mm";
            if (!std::isfinite(rotationDeg[k]) || std::abs(rotationDeg[k]) > 30.0f) return "placement rotation beyond 30 deg";
        }
        return {};
    }
    bool operator==(const AccessoryPlacement&) const = default;
};

struct AccessoryDefinition {
    std::string name = "Accessory";
    AccessoryKind kind = AccessoryKind::None;
    AccessorySide side = AccessorySide::Left;
    bool visible = true;
    AccessoryPlacement placement;
    SpectaclesParams spectacles;
    WristwatchParams watch;
    RingParams ring;
    NecklaceParams necklace;
    CapParams cap;
    BangleParams bangle;
    // Material slots: primary (frame, case, band, chain, cap fabric), secondary (lens, strap, stone, pendant, seam accent), tertiary (dial).
    AccessoryMaterialSlot primary, secondary, tertiary;
    bool operator==(const AccessoryDefinition&) const = default;

    static AccessoryDefinition make(AccessoryKind kind, AccessorySide side = AccessorySide::Left) {
        AccessoryDefinition d;
        d.kind = kind;
        d.side = side;
        d.name = accessoryKindName(kind);
        using M = AccessoryMaterialId;
        switch (kind) {
            case AccessoryKind::Spectacles: d.primary.material = M::MatteAcetate; d.secondary.material = M::LensClear; break;
            case AccessoryKind::Wristwatch: d.primary.material = M::PolishedSteel; d.secondary.material = M::Leather; d.tertiary.material = M::DialEnamel; break;
            case AccessoryKind::Ring: d.primary.material = M::YellowGold; d.secondary.material = M::Gemstone; break;
            case AccessoryKind::Necklace: d.primary.material = M::YellowGold; d.secondary.material = M::YellowGold; break;
            case AccessoryKind::Bangle: d.primary.material = M::Silver; break;
            case AccessoryKind::Cap:
                d.primary.material = M::CottonTwill;
                d.secondary.material = M::CottonTwill; d.secondary.overrideColor = true; d.secondary.color = Vec3(0.88f, 0.88f, 0.86f);
                break;
            default: break;
        }
        return d;
    }

    std::string validate() const {
        if (kind == AccessoryKind::None) return "no accessory kind";
        if (const std::string e = placement.validate(); !e.empty()) return e;
        switch (kind) {
            case AccessoryKind::Spectacles: return spectacles.validate();
            case AccessoryKind::Wristwatch: return watch.validate();
            case AccessoryKind::Ring: return ring.validate();
            case AccessoryKind::Necklace: return necklace.validate();
            case AccessoryKind::Cap: return cap.validate();
            case AccessoryKind::Bangle: return bangle.validate();
            default: return "unknown kind";
        }
    }
};

} // namespace clo3d
