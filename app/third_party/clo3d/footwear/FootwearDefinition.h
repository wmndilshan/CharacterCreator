#pragma once
// Serializable description of what is worn (FOOTWEAR_ARCHITECTURE.md). Typed configuration only: a definition never
// holds geometry or solver state; FootwearFactory and SockGarments build those from it and the measured feet.
#include "FootwearMaterial.h"
#include <array>
#include <optional>
#include <string>

namespace clo3d {

// Per-foot fit. All lengths in metres; clearances are distances from the measured foot surface.
struct FootwearFit {
    int sizeDelta = 0;              // Paris points relative to the automatic fit (1 point = 2/3 cm of length)
    float lengthAdjust = 0.0f;      // added to the last length
    float widthAdjust = 0.0f;       // added to the sole / upper width (split evenly medial and lateral)
    float heelClearance = 0.004f;
    float toeClearance = 0.012f;
    float instepClearance = 0.004f;
    float ankleClearance = 0.008f;
    float soleEdgeMargin = 0.006f;  // sole outline beyond the foot section
    float soleThickness = 0.018f;   // at the thinnest point under the foot
    float footbedClearance = 0.0015f;
    float footbedWindow = 0.02f;    // running minimum of the foot's underside, either way along it
    Vec3 positionOffset{0.0f};      // foot-local; applied to the built geometry
    bool operator==(const FootwearFit&) const = default;
};

// Sock fit and construction. Negative ease: a knit smaller than the body it covers (it stretches on).
struct SockFit {
    // ESTIMATED, from the experiments in FOOTWEAR_MOTION_RELIABILITY.md: the avatar's own skin strain nearly reaches the stretch limit in deep poses, so a
    // knit smaller than the skin exceeds it. The main body carries little elastic tension; the cuff grips and retention holds the rest.
    float ease = 0.0f;              // main body, fraction of the measured girth
    float cuffEase = -0.03f;        // elastic cuff
    float frictionScale = 1.0f;     // on the knit's friction: a long tube must slide over the skin at a deep knee bend
    float clearance = 0.0015f;      // collision offset from the body surface (about a sock's thickness)
    float cuffHeightOffset = 0.0f;  // moves the cuff line up or down
    float cuffDepth = 0.03f;        // ribbed band below the opening
    float spacing = 0.012f;         // pattern mesh spacing
    bool operator==(const SockFit&) const = default;
    static SockFit forStyle(SockStyle style) {
        SockFit f;
        if (style == SockStyle::KneeHigh) { f.ease = 0.02f; f.cuffEase = -0.01f; f.frictionScale = 0.0f; }
        return f;
    }
};

struct SockDesign {
    FootwearMaterialId material = FootwearMaterialId::CottonElastaneKnit;
    Vec3 color{0.88f, 0.87f, 0.84f};
    Vec3 heelToeColor{0.74f, 0.73f, 0.70f};
    Vec3 stripeColor{0.13f, 0.20f, 0.40f};
    int stripeCount = 0;            // rings below the cuff (a rendered region; 0 = none)
    float roughnessOffset = 0.0f;
    float textureScale = 1.0f;
    bool operator==(const SockDesign&) const = default;
};

struct FootwearDesign {
    int laceRows = 5;
    float strapWidth = 0.018f;
    float strapThickness = 0.003f;
    bool buckle = true;
    bool stitching = true;
    bool treadGrooves = true;
    bool heelStrap = true;          // sandals
    bool toeCap = true;             // shoes
    float heelBevelDeg = 10.0f;     // sole bottom behind the heel's contact point
    float toeSpring = 0.006f;       // sole bottom rise at the toe end
    bool operator==(const FootwearDesign&) const = default;
};

// A raised heel. Heights are measured from the ground: heelHeight to the top of the seat, platformHeight of the forefoot block under the footbed.
struct HeelDesign {
    float heelHeight = 0.060f;      // ground to the heel seat's top (the actual heel height, distinct from the platform)
    float platformHeight = 0.0f;    // block under the forefoot
    float forefootThickness = 0.006f;
    float shankThickness = 0.004f;  // the sole between heel and forefoot
    float topWidth = 0.034f;        // heel column where it meets the seat
    float tipWidth = 0.009f;        // heel column at the ground (its base)
    float tipHeight = 0.006f;       // separate tip at the bottom of the column
    float boxiness = 0.0f;          // 0: round section (stiletto) .. 1: rectangular (block)
    float vampFront = 0.66f;        // fraction of the foot where the opening ends over the toes
    float wedgeUndercut = 0.0f;     // wedge: 0 solid to the ground .. 1 the underside rises under the arch (the heel-to-forefoot slope comes from the heights)
    bool operator==(const HeelDesign&) const = default;
};

// A strap system over the foot and leg (Roman and gladiator sandals, ankle-strap heels).
struct StrapDesign {
    int forefootStraps = 1;         // across the foot, spaced from 0.72 of its length back
    float forefootSpacing = 0.020f;
    int crossPairs = 0;             // crossed pairs over the instep
    float crossSpacing = 0.038f;    // between pairs along the foot; each X spans this less the strap width and a margin
    int ankleWraps = 0;             // rings around the leg above the ankle joint
    int calfWraps = 0;              // rings up the calf
    float wrapSpacing = 0.042f;
    bool heelStrap = true;          // behind the heel, from the sole
    bool backStay = false;          // from the heel strap up the back of the leg to the top ring
    bool frontLacing = false;       // crossing straps between the rings up the shin
    bool toeLoop = false;
    bool buckle = true;
    float width = 0.012f;
    float thickness = 0.0028f;
    bool operator==(const StrapDesign&) const = default;
};

struct FootwearDefinition {
    std::string name = "Footwear";
    FootwearKind kind = FootwearKind::None;
    SockStyle sock = SockStyle::None;
    bool showLeft = true, showRight = true;
    FootwearFit fit;                         // left foot, and the right foot unless rightFit is set
    std::optional<FootwearFit> rightFit;     // independently adjusted right foot
    SockFit sockFit;
    SockDesign sockDesign;
    FootwearDesign design;
    HeelDesign heel;
    StrapDesign straps;
    bool poseFoot = true;                    // heeled products: pose the foot for the heel (false: the flat foot, for the mismatch measure)
    std::array<FootwearMaterialSlot, kFootwearRegionCount> materials{};

    const FootwearFit& fitFor(FootSide s) const { return s == FootSide::Right && rightFit ? *rightFit : fit; }
    FootwearMaterialSlot& slot(FootwearRegion r) { return materials[static_cast<size_t>(r)]; }
    const FootwearMaterialSlot& slot(FootwearRegion r) const { return materials[static_cast<size_t>(r)]; }
    bool hasRigid() const { return kind != FootwearKind::None; }
    bool hasSock() const { return sock != SockStyle::None && footwearAllowsSocks(kind); }

    // Default construction of a product: its fit, details and region materials. Colours come from the presets unless
    // the product overrides them.
    static FootwearDefinition make(FootwearKind kind, SockStyle sock = SockStyle::None) {
        FootwearDefinition d;
        d.kind = kind;
        d.sock = sock;
        d.sockFit = SockFit::forStyle(sock);
        d.name = std::string(footwearKindName(kind)) + (sock != SockStyle::None ? std::string(" + ") + sockStyleName(sock) : std::string());
        using R = FootwearRegion; using M = FootwearMaterialId;
        auto assign = [&](R r, M m) { d.slot(r).material = m; };
        auto tint = [&](R r, const Vec3& c) { d.slot(r).overrideColor = true; d.slot(r).color = c; };
        assign(R::Outsole, M::RubberSole); assign(R::Midsole, M::EvaFoam); assign(R::Footbed, M::EvaFoam);
        assign(R::Strap, M::TextileStrap); assign(R::ToePost, M::RubberSole);
        assign(R::Upper, M::LeatherLike); assign(R::ToeCap, M::LeatherLike); assign(R::HeelCounter, M::LeatherLike);
        assign(R::Collar, M::TextileLining); assign(R::Tongue, M::LeatherLike);
        assign(R::Lace, M::LaceCord); assign(R::Buckle, M::MetalHardware); assign(R::Stitch, M::StitchThread);
        switch (kind) {
            case FootwearKind::FlipFlop:
                d.fit.soleThickness = 0.014f; d.fit.toeClearance = 0.010f; d.fit.heelClearance = 0.010f;
                d.design.stitching = false; d.design.buckle = false;
                assign(R::Outsole, M::EvaFoam); assign(R::Midsole, M::EvaFoam); assign(R::Strap, M::RubberSole);
                tint(R::Outsole, Vec3(0.10f, 0.22f, 0.40f)); tint(R::Midsole, Vec3(0.10f, 0.22f, 0.40f));
                tint(R::Footbed, Vec3(0.60f, 0.62f, 0.66f));
                break;
            case FootwearKind::HouseSlipper:
                d.fit.soleThickness = 0.012f; d.fit.toeClearance = 0.010f; d.fit.heelClearance = 0.012f; d.fit.instepClearance = 0.006f;
                d.design.buckle = false; d.design.treadGrooves = false;
                assign(R::Midsole, M::TextileLining); assign(R::Footbed, M::TextileLining);
                assign(R::Upper, M::Canvas); assign(R::Collar, M::TextileLining);
                tint(R::Upper, Vec3(0.34f, 0.12f, 0.14f)); tint(R::Footbed, Vec3(0.74f, 0.68f, 0.60f));
                break;
            case FootwearKind::Sandal:
                d.fit.soleThickness = 0.016f; d.fit.toeClearance = 0.010f; d.fit.heelClearance = 0.008f;
                assign(R::Midsole, M::SyntheticLeather); assign(R::Footbed, M::SyntheticLeather); assign(R::Strap, M::SyntheticLeather);
                break;
            case FootwearKind::SchoolShoe:
                d.fit.soleThickness = 0.020f;
                assign(R::Midsole, M::RubberSole); assign(R::Footbed, M::TextileLining);
                break;
            case FootwearKind::CasualShoe:
                d.fit.soleThickness = 0.022f;
                assign(R::Upper, M::SyntheticLeather); assign(R::ToeCap, M::SyntheticLeather); assign(R::HeelCounter, M::SyntheticLeather);
                assign(R::Tongue, M::SyntheticLeather); assign(R::Footbed, M::TextileLining);
                tint(R::Lace, Vec3(0.62f, 0.52f, 0.38f));
                break;
            case FootwearKind::Sneaker:
                d.fit.soleThickness = 0.026f;
                assign(R::Upper, M::Canvas); assign(R::ToeCap, M::RubberSole); assign(R::HeelCounter, M::Canvas);
                assign(R::Tongue, M::Canvas); assign(R::Footbed, M::TextileLining);
                tint(R::Outsole, Vec3(0.78f, 0.76f, 0.70f)); tint(R::ToeCap, Vec3(0.84f, 0.82f, 0.76f)); tint(R::Lace, Vec3(0.86f, 0.86f, 0.84f));
                break;
            case FootwearKind::Loafer:
                d.fit.soleThickness = 0.018f;
                d.design.laceRows = 0;
                assign(R::Upper, M::SyntheticLeather); assign(R::ToeCap, M::SyntheticLeather); assign(R::HeelCounter, M::SyntheticLeather);
                assign(R::Midsole, M::RubberSole); assign(R::Footbed, M::TextileLining);
                break;
            case FootwearKind::MaryJane:
                d.fit.soleThickness = 0.016f;
                d.design.laceRows = 0;
                d.straps.forefootStraps = 0; d.straps.heelStrap = false;
                assign(R::Upper, M::PatentLeather); assign(R::ToeCap, M::PatentLeather); assign(R::HeelCounter, M::PatentLeather);
                assign(R::Strap, M::PatentLeather); assign(R::Midsole, M::RubberSole); assign(R::Footbed, M::TextileLining);
                assign(R::Buckle, M::BrushedMetal);
                break;
            case FootwearKind::RomanSandal:
            case FootwearKind::GladiatorSandal:
            case FootwearKind::RomanAnkleSandal:
            case FootwearKind::GladiatorCalfSandal: {
                d.fit.soleThickness = 0.012f; d.fit.toeClearance = 0.008f; d.fit.heelClearance = 0.006f;
                assign(R::Midsole, M::SyntheticLeather); assign(R::Footbed, M::SyntheticLeather); assign(R::Strap, M::Suede); assign(R::Buckle, M::BrushedMetal);
                tint(R::Strap, Vec3(0.40f, 0.25f, 0.13f));
                StrapDesign& s = d.straps;
                s.forefootStraps = kind == FootwearKind::RomanSandal ? 1 : 2;
                s.crossPairs = 1;
                s.ankleWraps = kind == FootwearKind::RomanSandal ? 0 : (kind == FootwearKind::GladiatorSandal ? 1 : 2);
                s.calfWraps = kind == FootwearKind::GladiatorCalfSandal ? 4 : 0;
                s.heelStrap = kind == FootwearKind::RomanSandal;   // above that, the ring and its stays hold the heel: a heel strap would cross the stays at the rim
                s.backStay = kind == FootwearKind::GladiatorCalfSandal || kind == FootwearKind::RomanAnkleSandal;
                s.frontLacing = kind == FootwearKind::GladiatorCalfSandal;
                s.toeLoop = kind != FootwearKind::RomanSandal;
                s.width = kind == FootwearKind::RomanSandal ? 0.014f : 0.011f;
                break;
            }
            case FootwearKind::StilettoPump:
            case FootwearKind::BlockHeelPump:
            case FootwearKind::WedgeHeel:
            case FootwearKind::PlatformHeel:
            case FootwearKind::AnkleStrapHeel:
                d.design.laceRows = 0; d.design.toeCap = false; d.design.stitching = false;
                d.fit.toeClearance = 0.010f; d.fit.heelClearance = 0.003f; d.fit.footbedClearance = 0.001f; d.fit.instepClearance = 0.003f;
                d.fit.footbedWindow = 0.006f;
                assign(R::Upper, M::PatentLeather); assign(R::HeelCounter, M::PatentLeather); assign(R::Collar, M::PatentLeather);
                assign(R::Outsole, M::SyntheticLeather); assign(R::Midsole, M::SyntheticLeather); assign(R::Footbed, M::TextileLining);
                assign(R::Heel, M::HeelResin); assign(R::HeelTip, M::RubberSole); assign(R::Platform, M::HeelResin); assign(R::Strap, M::PatentLeather); assign(R::Buckle, M::BrushedMetal);
                if (kind == FootwearKind::BlockHeelPump) { d.heel.boxiness = 1.0f; d.heel.tipWidth = 0.034f; d.heel.topWidth = 0.044f; assign(R::Upper, M::Suede); assign(R::HeelCounter, M::Suede); assign(R::Heel, M::Suede); assign(R::Collar, M::Suede); }
                if (kind == FootwearKind::WedgeHeel) { assign(R::Upper, M::SyntheticLeather); assign(R::HeelCounter, M::SyntheticLeather); assign(R::Collar, M::SyntheticLeather); assign(R::Platform, M::EvaFoam); assign(R::Outsole, M::RubberSole); }
                if (kind == FootwearKind::PlatformHeel) { d.heel.heelHeight = 0.085f; d.heel.platformHeight = 0.025f; d.heel.topWidth = 0.040f; d.heel.tipWidth = 0.016f; d.heel.boxiness = 0.4f; }
                if (kind == FootwearKind::AnkleStrapHeel) {
                    assign(R::Strap, M::SyntheticLeather); assign(R::Outsole, M::SyntheticLeather);
                    d.straps.forefootStraps = 2; d.straps.forefootSpacing = 0.020f; d.straps.ankleWraps = 1; d.straps.heelStrap = false; d.straps.backStay = true; d.straps.width = 0.010f;
                    d.heel.topWidth = 0.030f;
                }
                break;
            case FootwearKind::None: break;
        }
        // Worn over a sock: the sock's own offset is added to the interior clearances, so the shell clears the cloth.
        if (d.hasSock() && d.hasRigid()) {
            const float s = d.sockFit.clearance + 0.0015f;
            d.fit.footbedClearance += s; d.fit.instepClearance += s; d.fit.ankleClearance += s; d.fit.heelClearance += s; d.fit.toeClearance += s;
        }
        return d;
    }
};

} // namespace clo3d
