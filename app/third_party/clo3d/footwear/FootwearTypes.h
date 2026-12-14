#pragma once
// Footwear subsystem vocabulary (docs/engineering/FOOTWEAR_ARCHITECTURE.md).
//
// Three physical classes share these types and nothing else:
//   Soft   - textile on the existing cloth pipeline (pattern -> sewing -> fit -> XPBD -> body collision).
//   Rigid  - a sole and straps moved by the foot bones (never cloth particles).
//   Hybrid - a rigid sole with an upper whose collar region follows the skin (kinematic; no extra solver).
#include "../geometry/Math.h"
#include <array>
#include <cstdint>
#include <string>

namespace clo3d {

enum class FootSide : int { Left = 0, Right = 1 };
inline constexpr std::array<FootSide, 2> kFootSides{FootSide::Left, FootSide::Right};
inline const char* footSideName(FootSide s) { return s == FootSide::Left ? "left" : "right"; }

enum class FootwearClass { Soft, Rigid, Hybrid };

enum class FootwearKind : int {
    None = 0, FlipFlop, HouseSlipper, Sandal, SchoolShoe, CasualShoe, Sneaker,
    RomanSandal, GladiatorSandal, RomanAnkleSandal, GladiatorCalfSandal, Loafer, MaryJane,
    StilettoPump, BlockHeelPump, WedgeHeel, PlatformHeel, AnkleStrapHeel
};
inline constexpr int kFootwearKindCount = 18;

enum class SockStyle : int { None = 0, NoShow, Ankle, Crew, KneeHigh };
inline constexpr int kSockStyleCount = 5;

inline FootwearClass footwearClassOf(FootwearKind k) {
    switch (k) {
        case FootwearKind::Sneaker: case FootwearKind::CasualShoe: case FootwearKind::SchoolShoe: case FootwearKind::Loafer: case FootwearKind::MaryJane:
        case FootwearKind::StilettoPump: case FootwearKind::BlockHeelPump: case FootwearKind::WedgeHeel: case FootwearKind::PlatformHeel:
            return FootwearClass::Hybrid;
        default: return FootwearClass::Rigid;
    }
}
// Products built for a raised heel: the foot is posed for them (FootwearPoseAdaptation, FOOTWEAR_FITTING_AND_AVATAR_LIMITATIONS.md).
inline bool footwearIsHeeled(FootwearKind k) { return k >= FootwearKind::StilettoPump && k <= FootwearKind::AnkleStrapHeel; }
inline bool footwearIsRoman(FootwearKind k) { return k >= FootwearKind::RomanSandal && k <= FootwearKind::GladiatorCalfSandal; }
inline bool footwearIsClosed(FootwearKind k) {
    return k == FootwearKind::SchoolShoe || k == FootwearKind::CasualShoe || k == FootwearKind::Sneaker || k == FootwearKind::Loafer || k == FootwearKind::MaryJane ||
           k == FootwearKind::StilettoPump || k == FootwearKind::BlockHeelPump || k == FootwearKind::WedgeHeel || k == FootwearKind::PlatformHeel;
}
// A toe post sits between the toes; it cannot be worn over a sock. A sock fitted to the flat foot does not fit a posed heeled foot.
inline bool footwearAllowsSocks(FootwearKind k) { return k != FootwearKind::FlipFlop && !footwearIsHeeled(k); }

inline const char* footwearKindName(FootwearKind k) {
    switch (k) {
        case FootwearKind::None: return "None";
        case FootwearKind::FlipFlop: return "Flip-flops";
        case FootwearKind::HouseSlipper: return "House slippers";
        case FootwearKind::Sandal: return "Sandals";
        case FootwearKind::SchoolShoe: return "School shoes";
        case FootwearKind::CasualShoe: return "Casual shoes";
        case FootwearKind::Sneaker: return "Sneaker-style shoes";
        case FootwearKind::RomanSandal: return "Roman sandals (minimal)";
        case FootwearKind::GladiatorSandal: return "Gladiator sandals (multi-strap)";
        case FootwearKind::RomanAnkleSandal: return "Roman sandals (ankle-high)";
        case FootwearKind::GladiatorCalfSandal: return "Gladiator sandals (calf-height)";
        case FootwearKind::Loafer: return "Loafers";
        case FootwearKind::MaryJane: return "Mary Jane shoes";
        case FootwearKind::StilettoPump: return "Stiletto pumps";
        case FootwearKind::BlockHeelPump: return "Block-heel pumps";
        case FootwearKind::WedgeHeel: return "Wedge heels";
        case FootwearKind::PlatformHeel: return "Platform heels";
        case FootwearKind::AnkleStrapHeel: return "Ankle-strap heel sandals";
    }
    return "?";
}
inline const char* footwearKindKey(FootwearKind k) {
    switch (k) {
        case FootwearKind::None: return "none";
        case FootwearKind::FlipFlop: return "flipflop";
        case FootwearKind::HouseSlipper: return "slipper";
        case FootwearKind::Sandal: return "sandal";
        case FootwearKind::SchoolShoe: return "school_shoe";
        case FootwearKind::CasualShoe: return "casual_shoe";
        case FootwearKind::Sneaker: return "sneaker";
        case FootwearKind::RomanSandal: return "roman";
        case FootwearKind::GladiatorSandal: return "gladiator";
        case FootwearKind::RomanAnkleSandal: return "roman_ankle";
        case FootwearKind::GladiatorCalfSandal: return "gladiator_calf";
        case FootwearKind::Loafer: return "loafer";
        case FootwearKind::MaryJane: return "mary_jane";
        case FootwearKind::StilettoPump: return "stiletto";
        case FootwearKind::BlockHeelPump: return "block_heel";
        case FootwearKind::WedgeHeel: return "wedge";
        case FootwearKind::PlatformHeel: return "platform";
        case FootwearKind::AnkleStrapHeel: return "ankle_strap_heel";
    }
    return "none";
}
inline FootwearKind footwearKindFromKey(const std::string& s) {
    for (int i = 0; i < kFootwearKindCount; ++i)
        if (s == footwearKindKey(static_cast<FootwearKind>(i))) return static_cast<FootwearKind>(i);
    return FootwearKind::None;
}
inline const char* sockStyleName(SockStyle s) {
    switch (s) {
        case SockStyle::None: return "None";
        case SockStyle::NoShow: return "No-show socks";
        case SockStyle::Ankle: return "Ankle socks";
        case SockStyle::Crew: return "Crew socks";
        case SockStyle::KneeHigh: return "Knee-high socks";
    }
    return "?";
}
inline const char* sockStyleKey(SockStyle s) {
    switch (s) {
        case SockStyle::None: return "none";
        case SockStyle::NoShow: return "no_show";
        case SockStyle::Ankle: return "ankle";
        case SockStyle::Crew: return "crew";
        case SockStyle::KneeHigh: return "knee_high";
    }
    return "none";
}
inline SockStyle sockStyleFromKey(const std::string& s) {
    for (int i = 0; i < kSockStyleCount; ++i)
        if (s == sockStyleKey(static_cast<SockStyle>(i))) return static_cast<SockStyle>(i);
    return SockStyle::None;
}

// Independently assignable material regions of rigid and hybrid footwear. Render-only regions (no collision, no
// physics) are stitching, laces, buckles and eyelets.
enum class FootwearRegion : int { Outsole = 0, Midsole, Footbed, Strap, ToePost, Upper, ToeCap, HeelCounter, Collar, Tongue, Lace, Buckle, Stitch, Heel, HeelTip, Platform, Count };
inline constexpr int kFootwearRegionCount = static_cast<int>(FootwearRegion::Count);
inline const char* footwearRegionName(FootwearRegion r) {
    switch (r) {
        case FootwearRegion::Outsole: return "Outsole";
        case FootwearRegion::Midsole: return "Midsole";
        case FootwearRegion::Footbed: return "Footbed";
        case FootwearRegion::Strap: return "Strap";
        case FootwearRegion::ToePost: return "Toe post";
        case FootwearRegion::Upper: return "Upper";
        case FootwearRegion::ToeCap: return "Toe cap";
        case FootwearRegion::HeelCounter: return "Heel counter";
        case FootwearRegion::Collar: return "Collar";
        case FootwearRegion::Tongue: return "Tongue";
        case FootwearRegion::Lace: return "Laces";
        case FootwearRegion::Buckle: return "Buckle";
        case FootwearRegion::Stitch: return "Stitching";
        case FootwearRegion::Heel: return "Heel";
        case FootwearRegion::HeelTip: return "Heel tip";
        case FootwearRegion::Platform: return "Platform";
        case FootwearRegion::Count: break;
    }
    return "?";
}
inline const char* footwearRegionKey(FootwearRegion r) {
    switch (r) {
        case FootwearRegion::Outsole: return "outsole";
        case FootwearRegion::Midsole: return "midsole";
        case FootwearRegion::Footbed: return "footbed";
        case FootwearRegion::Strap: return "strap";
        case FootwearRegion::ToePost: return "toe_post";
        case FootwearRegion::Upper: return "upper";
        case FootwearRegion::ToeCap: return "toe_cap";
        case FootwearRegion::HeelCounter: return "heel_counter";
        case FootwearRegion::Collar: return "collar";
        case FootwearRegion::Tongue: return "tongue";
        case FootwearRegion::Lace: return "lace";
        case FootwearRegion::Buckle: return "buckle";
        case FootwearRegion::Stitch: return "stitch";
        case FootwearRegion::Heel: return "heel";
        case FootwearRegion::HeelTip: return "heel_tip";
        case FootwearRegion::Platform: return "platform";
        case FootwearRegion::Count: break;
    }
    return "";
}
inline bool footwearRegionRenderOnly(FootwearRegion r) {
    return r == FootwearRegion::Lace || r == FootwearRegion::Buckle || r == FootwearRegion::Stitch;
}
// Regions forming the solid sole (driven by the bones, never by the skin).
inline bool footwearRegionIsSole(FootwearRegion r) {
    return r == FootwearRegion::Outsole || r == FootwearRegion::Midsole || r == FootwearRegion::Footbed || r == FootwearRegion::Heel || r == FootwearRegion::HeelTip || r == FootwearRegion::Platform;
}

// Rendered regions of a sock (index lists over the cloth mesh).
enum class SockRegion : int { Main = 0, Cuff, Heel, Toe, Stripe, Count };
inline constexpr int kSockRegionCount = static_cast<int>(SockRegion::Count);

} // namespace clo3d
