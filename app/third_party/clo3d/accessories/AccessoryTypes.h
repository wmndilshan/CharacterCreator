#pragma once
// Accessory taxonomy (ACCESSORIES_ARCHITECTURE.md, "Taxonomy"). Accessories are not garments: they are not cut from patterns,
// sewn or run through the cloth solver. Each kind declares how it is constructed and how it follows the avatar.
#include <array>
#include <cstdint>
#include <string>

namespace clo3d {

enum class AccessoryKind : uint8_t { None = 0, Spectacles, Wristwatch, Ring, Necklace, Cap, Bangle, Count };
inline constexpr int kAccessoryKindCount = static_cast<int>(AccessoryKind::Count);

// Construction category. Rigid: every part moves with one rigid frame. Linked: rigid elements joined by constraints (chains).
// Skinned: a surface that deforms with the skin under it (a watch strap): the avatar's skin weights carry it, no dynamics.
enum class AccessoryCategory : uint8_t { Rigid, Linked, Skinned };

enum class AccessorySide : uint8_t { Left = 0, Right = 1 };
inline const char* accessorySideKey(AccessorySide s) { return s == AccessorySide::Left ? "left" : "right"; }
inline AccessorySide accessorySideFromKey(const std::string& k, AccessorySide fallback = AccessorySide::Left) {
    if (k == "left") return AccessorySide::Left;
    if (k == "right") return AccessorySide::Right;
    return fallback;
}

// Semantic anchors. Availability on the SMPL avatar is measured, not assumed (ACCESSORIES_ARCHITECTURE.md, "Anchor availability"):
// every anchor here is derived from the body surface plus the skin weights of the vertices there; none adds a joint.
enum class AccessoryAnchor : uint8_t { None = 0, NoseBridge, Crown, LeftWrist, RightWrist, LeftRingFinger, RightRingFinger, NeckBase, Count };

inline const char* accessoryKindKey(AccessoryKind k) {
    switch (k) {
        case AccessoryKind::Spectacles: return "spectacles";
        case AccessoryKind::Wristwatch: return "wristwatch";
        case AccessoryKind::Ring: return "ring";
        case AccessoryKind::Necklace: return "necklace";
        case AccessoryKind::Cap: return "cap";
        case AccessoryKind::Bangle: return "bangle";
        default: return "none";
    }
}
inline const char* accessoryKindName(AccessoryKind k) {
    switch (k) {
        case AccessoryKind::Spectacles: return "Spectacles";
        case AccessoryKind::Wristwatch: return "Wristwatch";
        case AccessoryKind::Ring: return "Ring";
        case AccessoryKind::Necklace: return "Necklace";
        case AccessoryKind::Cap: return "Baseball cap";
        case AccessoryKind::Bangle: return "Bangle";
        default: return "None";
    }
}
inline AccessoryKind accessoryKindFromKey(const std::string& k) {
    for (int i = 1; i < kAccessoryKindCount; ++i)
        if (k == accessoryKindKey(static_cast<AccessoryKind>(i))) return static_cast<AccessoryKind>(i);
    return AccessoryKind::None;
}
inline AccessoryCategory accessoryCategory(AccessoryKind k) {
    switch (k) {
        case AccessoryKind::Necklace: return AccessoryCategory::Linked;
        default: return AccessoryCategory::Rigid;   // a wristwatch is a rigid case with a Skinned strap part (per part, see AccessoryPart)
    }
}

} // namespace clo3d
