#pragma once
// FaceBuilder hair recovery — parametric hairstyle specification.
//
// A hairstyle is a point in a continuous parameter space, not a named code path.
// Presets are just parameter sets; every field can be edited and any combination is
// accepted by the groomer. validate() reports combinations the groomer cannot honour
// instead of silently producing a different style.

#include "nlohmann/json.hpp"

#include <algorithm>
#include <string>
#include <vector>

namespace fbh {

enum class PartType { None = 0, Center = 1, Side = 2 };
enum class FlowMode { Fall = 0, SweptBack = 1, Radial = 2 };
enum class TieKind { Ponytail = 0, Bun = 1, Braid = 2, ScalpBraid = 3 };
enum class TieRegion { All = 0, Top = 1, Left = 2, Right = 3 };

struct TieSpec {
    TieKind kind = TieKind::Ponytail;
    TieRegion region = TieRegion::All;
    // Anchor on the head in head-spherical coordinates: azimuth 0 = face direction,
    // +-180 = back of head, +90 = +x side; elevation relative to the head centre.
    float azimuthDeg = 180.0f;
    float elevationDeg = 20.0f;
    float liftMm = 6.0f;          // anchor height above the scalp
    float tailLengthCm = 28.0f;   // hanging tail length past the tie (ponytail / braid)
    float tailSpread = 0.35f;     // fan-out of the tail (0 tight .. 1 loose)
    float tieRadiusMm = 7.0f;     // elastic radius
    float bunRadiusCm = 3.2f;     // bun only
    bool bunFan = false;          // bun only: hair fans out from the middle and folds under the rim; off = coiled
    float braidWidthCm = 2.6f;    // braid only
    float braidPeriodCm = 3.0f;   // length of one full braid cycle
    // ScalpBraid only: path start (azimuth/elevation) — the anchor above is the end point at the nape.
    float startAzimuthDeg = 0.0f;
    float startElevationDeg = 55.0f;
    bool raised = false;          // Dutch (raised) vs French (flat) scalp braid
};

struct StyleSpec {
    std::string name = "custom";

    // Coverage
    float density = 1.0f;          // relative strand density
    float hairlineOffsetMm = 0.0f; // +raises the front hairline
    float napeOffsetMm = 0.0f;     // +raises the nape line (shorter undercut)

    // Length field (cm, root-to-tip fibre length before curl shrinkage)
    float lengthTopCm = 30.0f;
    float lengthSideCm = 30.0f;
    float lengthBackCm = 32.0f;
    float lengthJitter = 0.10f;    // relative tip randomisation (soft edges)
    // Blunt cut surface: strands end when they fall below this height (cm relative to
    // the chin plane; 0 = chin level, negative = below chin). Disabled when cutEnabled=false.
    bool cutEnabled = false;
    float cutHeightCm = 0.0f;
    float cutFrontDropCm = 0.0f;   // A-line: front lower (+) or higher (-) than back
    float layering = 0.0f;         // 0 = one length, 1 = strongly layered (shorter top layers)

    // Fringe
    float bangsLengthCm = 0.0f;    // 0 = no bangs
    float bangsWidth = 0.6f;       // fraction of the forehead covered (0..1)
    float bangsWispy = 0.4f;       // see-through fringe (0 heavy .. 1 wispy)
    float faceStrands = 0.0f;      // hair that slipped out of a tie: 0 none .. 1 many thin locks at the temples and the nape
    float faceStrandsCm = 16.0f;   // and how long the ones beside the face are
    float faceStrandsThick = 0.5f; // hairs in each of them: 0 a few .. 1 a full lock
    float bangsSweep = 0.0f;       // side-swept fringe: +1 sweeps to the character's left (+x), -1 to the right, 0 follows the part

    // Direction
    PartType part = PartType::Center;
    float partOffset = 0.0f;       // side part position in units of head half-width (-1..1)
    FlowMode flow = FlowMode::Fall;
    float rootLift = 0.35f;        // root volume (0 flat .. 1 lifted)
    float bulk = 0.35f;            // outward volume of the hanging mass
    float stiffnessCm = 5.0f;      // bending length: how far a strand keeps its root direction

    // Regions (defaults reproduce the previous uniform groom exactly)
    float taper = 0.0f;            // 0 none .. 1 sides and back shorten to clipper length toward the taper line
    float taperHeightDeg = 10.0f;  // head elevation (deg, head centre) where the taper reaches full length
    float sideVolume = 1.0f;       // outward volume of the sides / back relative to bulk + root lift (0 flat .. 2)
    float crownVolume = 1.0f;      // outward volume of the top / crown relative to bulk + root lift (0 flat .. 2)
    float shortCurlDamping = 0.0f; // 0 .. 1: curls shorter than ~1.5 periods lie flat instead of standing off the scalp
    bool tuckBehindEars = false;

    // Texture
    float curlPattern = 1.0f;      // 1 straight, 2 wavy, 3 curly, 4 coily (continuous)
    float curlRadiusScale = 1.0f;
    float curlIrregularity = 0.45f;
    float curlOnset = 0.0f;        // P7: fraction of the strand (from the root) before curls form (long curls: smooth crown)
    float clumping = 0.55f;
    float clumpSizeMm = 9.0f;
    float frizz = 0.15f;
    float flyaways = 0.25f;

    // Pigment (d'Eon / Chiang melanin model) — per-subject values come from SubjectProfile
    float eumelanin = 8.0f;
    float pheomelanin = 0.3f;
    float pigmentVariation = 0.12f;
    float highlightFraction = 0.0f; // fraction of strands with highlight pigment
    float highlightEumelanin = 2.0f;
    float highlightPheomelanin = 3.0f;
    float tipLighten = 0.10f;
    float gray = 0.0f;

    // Hair measured on the person's photographs (PhotoHair.hpp); empty = none
    std::string photoHair;
    float photoHairStrength = 1.0f; // 0 = the parametric style alone .. 1 = as photographed

    std::vector<TieSpec> ties;
};

struct ValidationIssue {
    bool fatal = false;
    std::string message;
};

inline std::vector<ValidationIssue> validate(const StyleSpec& s) {
    std::vector<ValidationIssue> out;
    auto warn = [&](bool fatal, const std::string& m) { out.push_back({fatal, m}); };
    int fullTies = 0, sides[4] = {0, 0, 0, 0};
    for (const auto& t : s.ties) {
        sides[int(t.region)]++;
        if (t.region == TieRegion::All) fullTies++;
        if (t.kind == TieKind::ScalpBraid && t.region == TieRegion::Top)
            warn(true, "Scalp braids must gather a full side or the whole head; 'top' region is not supported for ScalpBraid.");
    }
    if (fullTies > 1) warn(true, "More than one tie claims the whole scalp; use Left/Right regions for multiple ties.");
    if (sides[int(TieRegion::All)] && (sides[int(TieRegion::Left)] || sides[int(TieRegion::Right)]))
        warn(true, "A whole-head tie cannot be combined with Left/Right ties.");
    if (sides[int(TieRegion::Left)] > 1 || sides[int(TieRegion::Right)] > 1 || sides[int(TieRegion::Top)] > 1)
        warn(true, "Only one tie per region is supported.");
    if ((sides[int(TieRegion::Left)] || sides[int(TieRegion::Right)]) && s.part != PartType::Center && s.part != PartType::Side)
        warn(false, "Left/Right ties without a part: the head is split at the midline.");
    if (s.curlPattern >= 3.6f && s.lengthBackCm > 35.0f)
        warn(false, "Very long coily hair exceeds the interactive vertex budget; strand count is reduced to stay real-time.");
    if (s.bangsLengthCm > 0.0f && s.flow == FlowMode::SweptBack)
        warn(false, "Bangs with swept-back flow: the fringe region keeps forward flow, the rest is swept back.");
    if (!s.ties.empty() && s.cutEnabled)
        warn(false, "Blunt cut applies only to loose hair; tied tails use their own tail length.");
    for (const auto& t : s.ties) {
        if (t.kind == TieKind::Bun && t.tailLengthCm > 0.0f && t.bunRadiusCm < 1.5f)
            warn(false, "Bun radius < 1.5 cm cannot hold the gathered length; tips are tucked early.");
    }
    return out;
}

// ---------------------------------------------------------------------------
// JSON
// ---------------------------------------------------------------------------
NLOHMANN_JSON_SERIALIZE_ENUM(PartType, {{PartType::None, "none"}, {PartType::Center, "center"}, {PartType::Side, "side"}})
NLOHMANN_JSON_SERIALIZE_ENUM(FlowMode, {{FlowMode::Fall, "fall"}, {FlowMode::SweptBack, "swept_back"}, {FlowMode::Radial, "radial"}})
NLOHMANN_JSON_SERIALIZE_ENUM(TieKind, {{TieKind::Ponytail, "ponytail"}, {TieKind::Bun, "bun"}, {TieKind::Braid, "braid"}, {TieKind::ScalpBraid, "scalp_braid"}})
NLOHMANN_JSON_SERIALIZE_ENUM(TieRegion, {{TieRegion::All, "all"}, {TieRegion::Top, "top"}, {TieRegion::Left, "left"}, {TieRegion::Right, "right"}})

#define FBH_TIE_FIELDS(X) X(kind) X(region) X(azimuthDeg) X(elevationDeg) X(liftMm) X(tailLengthCm) X(tailSpread) \
    X(tieRadiusMm) X(bunRadiusCm) X(bunFan) X(braidWidthCm) X(braidPeriodCm) X(startAzimuthDeg) X(startElevationDeg) X(raised)

#define FBH_STYLE_FIELDS(X) X(name) X(density) X(hairlineOffsetMm) X(napeOffsetMm) X(lengthTopCm) X(lengthSideCm) \
    X(lengthBackCm) X(lengthJitter) X(cutEnabled) X(cutHeightCm) X(cutFrontDropCm) X(layering) X(bangsLengthCm) \
    X(bangsWidth) X(bangsWispy) X(bangsSweep) X(faceStrands) X(faceStrandsCm) X(faceStrandsThick) X(part) X(partOffset) X(flow) X(rootLift) X(bulk) X(stiffnessCm) X(tuckBehindEars) \
    X(taper) X(taperHeightDeg) X(sideVolume) X(crownVolume) X(shortCurlDamping) \
    X(curlPattern) X(curlRadiusScale) X(curlIrregularity) X(curlOnset) X(clumping) X(clumpSizeMm) X(frizz) X(flyaways) \
    X(eumelanin) X(pheomelanin) X(pigmentVariation) X(highlightFraction) X(highlightEumelanin) \
    X(highlightPheomelanin) X(tipLighten) X(gray) X(photoHair) X(photoHairStrength)

#define FBH_TO_J(f) j[#f] = v.f;
#define FBH_FROM_J(f) if (j.contains(#f)) j.at(#f).get_to(v.f);

inline void to_json(nlohmann::json& j, const TieSpec& v) { FBH_TIE_FIELDS(FBH_TO_J) }
inline void from_json(const nlohmann::json& j, TieSpec& v) { FBH_TIE_FIELDS(FBH_FROM_J) }
inline void to_json(nlohmann::json& j, const StyleSpec& v) {
    FBH_STYLE_FIELDS(FBH_TO_J)
    j["ties"] = v.ties;
}
inline void from_json(const nlohmann::json& j, StyleSpec& v) {
    FBH_STYLE_FIELDS(FBH_FROM_J)
    if (j.contains("ties")) j.at("ties").get_to(v.ties);
}

#undef FBH_TO_J
#undef FBH_FROM_J

// ---------------------------------------------------------------------------
// Presets: starting points for the editor. They use only public parameters.
// ---------------------------------------------------------------------------
inline std::vector<StyleSpec> builtinPresets() {
    std::vector<StyleSpec> p;
    {   // Chin bob with full feathered fringe, tucked behind ears & soft jaw bevel (matches test/face5/style-1.jpg)
        StyleSpec s; s.name = "bob_bangs";
        s.lengthTopCm = 24.5f; s.lengthSideCm = 22.8f; s.lengthBackCm = 22.5f;
        s.layering = 0.22f; s.lengthJitter = 0.10f;
        s.cutEnabled = true; s.cutHeightCm = 0.65f; s.cutFrontDropCm = 0.85f;
        // P8 (X61) + P13 refinement: fuller rounded occipital silhouette tucked behind ears with soft bangs filling temples
        s.bangsLengthCm = 9.0f; s.bangsWidth = 0.86f; s.bangsWispy = 0.28f;
        s.part = PartType::None; s.rootLift = 0.28f; s.bulk = 0.66f; s.stiffnessCm = 4.0f;
        s.tuckBehindEars = true;
        s.curlPattern = 1.10f; s.curlRadiusScale = 0.32f; s.curlIrregularity = 0.35f;
        s.clumping = 0.48f; s.clumpSizeMm = 8.0f; s.frizz = 0.05f; s.flyaways = 0.10f;
        p.push_back(s);
    }
    {   // Long loose curls, centre part (lush rear & side coverage matching test/face5/style-2.jpg)
        StyleSpec s; s.name = "long_curly";
        s.lengthTopCm = 45; s.lengthSideCm = 44; s.lengthBackCm = 47; s.lengthJitter = 0.15f;
        // test/face5/style-2.jpg: ~1.5 cm locks forming 2-3 cm ringlets, smooth crown, moderate volume (next6; the
        // 8 mm locks / 7 mm coils / strong lift before read as a frizzy halo)
        // P7 (X57): curls form from ~ear level (curlOnset 0.30), lower temples (-5 mm) and less bulk: the photo's crown
        // lies flat around the parting; curls from the root made a wide round wig silhouette
        // P8 (X63): tucked behind the ears as in the photo (ears visible from the front, curls fall behind them)
        s.part = PartType::Center; s.rootLift = 0.12f; s.bulk = 0.18f; s.stiffnessCm = 5.2f; s.hairlineOffsetMm = -5.0f;
        s.tuckBehindEars = true;
        s.curlPattern = 3.0f; s.curlRadiusScale = 1.25f; s.curlIrregularity = 0.60f; s.clumping = 0.94f; s.clumpSizeMm = 13.0f;
        s.curlOnset = 0.30f;
        s.frizz = 0.04f; s.flyaways = 0.06f;
        p.push_back(s);
    }
    {   // Twin pigtails
        StyleSpec s; s.name = "twin_pigtails";
        s.lengthTopCm = 34; s.lengthSideCm = 34; s.lengthBackCm = 34;
        s.part = PartType::Center; s.rootLift = 0.05f; s.clumping = 0.52f; s.curlPattern = 1.6f;
        TieSpec l; l.region = TieRegion::Left; l.azimuthDeg = 118; l.elevationDeg = -4; l.tailLengthCm = 24; l.tailSpread = 0.40f;
        TieSpec r = l; r.region = TieRegion::Right; r.azimuthDeg = -118;
        s.ties = {l, r};
        p.push_back(s);
    }
    {   // Short afro (type 3C/4A full spherical volume around temples, sides & nape matching test/face5/style-4.jpg)
        StyleSpec s; s.name = "short_afro";
        s.density = 1.25f;
        s.lengthTopCm = 15.5f; s.lengthSideCm = 14.5f; s.lengthBackCm = 14.5f; s.lengthJitter = 0.16f;
        s.part = PartType::None; s.flow = FlowMode::Radial; s.rootLift = 0.95f; s.bulk = 0.85f; s.stiffnessCm = 22.0f;
        s.curlPattern = 4.15f; s.curlIrregularity = 0.62f; s.clumping = 0.70f; s.clumpSizeMm = 5.5f;
        s.frizz = 0.30f; s.flyaways = 0.12f;
        p.push_back(s);
    }
    {   // Loose straight, side part, layered
        StyleSpec s; s.name = "long_straight_layered";
        s.lengthTopCm = 40; s.lengthSideCm = 42; s.lengthBackCm = 46;
        s.part = PartType::Side; s.partOffset = 0.45f; s.layering = 0.45f;
        s.rootLift = 0.22f; s.bulk = 0.22f; s.stiffnessCm = 4.2f; s.clumping = 0.45f; s.frizz = 0.09f;
        s.tuckBehindEars = true;
        p.push_back(s);
    }
    {   // Textured pixie (test/face5/style-6.jpg): side-swept piecey fringe, lifted tousled top, tapered sides & nape
        StyleSpec s; s.name = "pixie_short";
        s.lengthTopCm = 7.5f; s.lengthSideCm = 2.8f; s.lengthBackCm = 3.0f; s.lengthJitter = 0.35f;
        s.part = PartType::Side; s.partOffset = 0.5f; s.flow = FlowMode::Fall;
        s.bangsLengthCm = 6.5f; s.bangsWidth = 0.50f; s.bangsWispy = 0.75f;
        s.rootLift = 0.75f; s.bulk = 0.15f; s.stiffnessCm = 7.0f; s.clumping = 0.78f; s.clumpSizeMm = 8.0f;
        s.napeOffsetMm = 0.0f; s.frizz = 0.20f; s.flyaways = 0.10f; s.layering = 0.35f;
        p.push_back(s);
    }
    {   // High ponytail
        StyleSpec s; s.name = "ponytail_high";
        s.lengthTopCm = 40; s.lengthSideCm = 40; s.lengthBackCm = 40; s.lengthJitter = 0.14f;
        s.part = PartType::None; s.flow = FlowMode::SweptBack; s.rootLift = 0.05f;
        s.curlPattern = 1.45f; s.curlIrregularity = 0.45f; s.clumping = 0.55f; s.flyaways = 0.14f;
        TieSpec t; t.region = TieRegion::All; t.azimuthDeg = 180; t.elevationDeg = 32; t.tailLengthCm = 30; t.tailSpread = 0.42f;
        s.ties = {t};
        p.push_back(s);
    }
    {   // Loose messy bun at the mid-upper occiput (test/face5/style-8.jpg)
        StyleSpec s; s.name = "chignon_bun";
        // P10 X85: longer hair (P9 40 cm) gathers into the larger messy bun of the photograph
        s.lengthTopCm = 46; s.lengthSideCm = 46; s.lengthBackCm = 46;
        s.part = PartType::None; s.flow = FlowMode::SweptBack; s.rootLift = 0.12f; s.flyaways = 0.55f; s.frizz = 0.16f;
        TieSpec t; t.kind = TieKind::Bun; t.region = TieRegion::All; t.azimuthDeg = 180; t.elevationDeg = 12;
        t.bunRadiusCm = 6.0f; t.tailLengthCm = 34;   // P10 X85: 6 cm (P9 5)
        s.ties = {t};
        p.push_back(s);
    }
    {   // Two Dutch braids (test/face5/style-9.jpg)
        StyleSpec s; s.name = "double_dutch_braids";
        s.lengthTopCm = 42; s.lengthSideCm = 42; s.lengthBackCm = 42;
        s.part = PartType::Center; s.rootLift = 0.02f; s.flyaways = 0.18f;
        TieSpec l; l.kind = TieKind::ScalpBraid; l.region = TieRegion::Left; l.raised = true;
        l.startAzimuthDeg = 20; l.startElevationDeg = 52; l.azimuthDeg = 150; l.elevationDeg = -30;
        l.tailLengthCm = 22; l.braidWidthCm = 3.4f; l.braidPeriodCm = 5.2f;
        TieSpec r = l; r.region = TieRegion::Right; r.startAzimuthDeg = -20; r.azimuthDeg = -150;
        s.ties = {l, r};
        p.push_back(s);
    }
    {   // Single French braid (test/face5/style-10.jpg)
        StyleSpec s; s.name = "french_braid";
        s.lengthTopCm = 42; s.lengthSideCm = 42; s.lengthBackCm = 42;
        s.part = PartType::None; s.flow = FlowMode::SweptBack; s.rootLift = 0.04f; s.flyaways = 0.18f;
        TieSpec t; t.kind = TieKind::ScalpBraid; t.region = TieRegion::All; t.raised = false;
        t.startAzimuthDeg = 0; t.startElevationDeg = 56; t.azimuthDeg = 180; t.elevationDeg = -36;
        t.tailLengthCm = 22; t.braidWidthCm = 5.0f; t.braidPeriodCm = 7.8f;   // P10 X84: 7.8 (P9 6.5), with width-scaled stitches
        s.ties = {t};
        p.push_back(s);
    }
    {   // Tied-back waves (test/face5/style-5.jpg): the whole head slicked back into a mid-crown elastic with a
        // wavy, loosely spiralling tail. (Preset id kept as "half_up_waves" for saved-bundle compatibility; the
        // reference photo shows all hair gathered, not a half-up.)
        StyleSpec s; s.name = "half_up_waves";
        s.lengthTopCm = 44; s.lengthSideCm = 44; s.lengthBackCm = 46;
        s.part = PartType::None; s.flow = FlowMode::SweptBack; s.rootLift = 0.08f; s.bulk = 0.30f;
        s.curlPattern = 2.7f; s.curlIrregularity = 0.40f; s.clumping = 0.75f; s.clumpSizeMm = 11.0f; s.frizz = 0.10f; s.flyaways = 0.12f;
        TieSpec t; t.region = TieRegion::All; t.azimuthDeg = 180; t.elevationDeg = 8; t.tailLengthCm = 26; t.tailSpread = 0.65f;
        s.ties = {t};
        p.push_back(s);
    }
    {   // Low ponytail
        StyleSpec s; s.name = "ponytail_low";
        s.lengthTopCm = 40; s.lengthSideCm = 40; s.lengthBackCm = 40; s.lengthJitter = 0.14f;
        s.part = PartType::Center; s.flow = FlowMode::SweptBack;
        s.rootLift = 0.11f; s.bulk = 0.22f; s.curlPattern = 1.45f; s.curlIrregularity = 0.45f;
        s.clumping = 0.42f; s.frizz = 0.06f; s.flyaways = 0.14f;
        TieSpec t; t.region = TieRegion::All; t.azimuthDeg = 180; t.elevationDeg = -22; t.tailLengthCm = 30; t.tailSpread = 0.58f;
        s.ties = {t};
        p.push_back(s);
    }
    {   // Wavy shoulder length
        StyleSpec s; s.name = "wavy_shoulder";
        s.lengthTopCm = 32; s.lengthSideCm = 30; s.lengthBackCm = 32;
        s.part = PartType::Side; s.partOffset = -0.4f; s.rootLift = 0.4f; s.bulk = 0.45f;
        s.curlPattern = 2.4f; s.clumping = 0.6f; s.frizz = 0.18f;
        s.tuckBehindEars = true;
        p.push_back(s);
    }
    // ---- short and mid-length cuts (men's and unisex barbering). Tuned on the neutral studio head in the editor
    // (tests/hair_style_sheet.py); lengths below 3 cm rely on the short-cut baby-hair scaling in Groom.hpp.
    {   // Buzz cut: one even clipper length, lying flat
        StyleSpec s; s.name = "buzz_cut";
        s.lengthTopCm = 0.9f; s.lengthSideCm = 0.7f; s.lengthBackCm = 0.7f; s.lengthJitter = 0.05f;
        s.part = PartType::None; s.flow = FlowMode::Fall; s.rootLift = 0.0f; s.bulk = 0.05f; s.stiffnessCm = 1.2f;
        s.curlIrregularity = 0.05f; s.clumping = 0.05f; s.frizz = 0.0f; s.flyaways = 0.0f;
        p.push_back(s);
    }
    {   // Crew cut: short top brushed back, clipped sides
        StyleSpec s; s.name = "crew_cut";
        s.lengthTopCm = 3.5f; s.lengthSideCm = 1.2f; s.lengthBackCm = 1.2f; s.lengthJitter = 0.08f; s.layering = 0.3f;
        s.part = PartType::None; s.flow = FlowMode::SweptBack; s.rootLift = 0.6f; s.bulk = 0.1f; s.stiffnessCm = 3.0f;
        s.curlIrregularity = 0.08f; s.clumping = 0.3f; s.frizz = 0.02f; s.flyaways = 0.0f;
        p.push_back(s);
    }
    {   // Classic side part: combed top, tapered sides
        StyleSpec s; s.name = "side_part";
        s.lengthTopCm = 8.0f; s.lengthSideCm = 2.5f; s.lengthBackCm = 2.5f; s.layering = 0.4f;
        s.part = PartType::Side; s.partOffset = 0.5f; s.flow = FlowMode::Fall; s.rootLift = 0.45f; s.bulk = 0.1f; s.stiffnessCm = 5.0f;
        s.clumping = 0.5f; s.frizz = 0.05f; s.flyaways = 0.03f;
        p.push_back(s);
    }
    {   // Slick back: longer top combed straight back, short sides and nape
        StyleSpec s; s.name = "slick_back";
        s.lengthTopCm = 13.0f; s.lengthSideCm = 4.0f; s.lengthBackCm = 4.0f; s.napeOffsetMm = 6.0f;
        s.part = PartType::None; s.flow = FlowMode::SweptBack; s.rootLift = 0.3f; s.bulk = 0.1f; s.stiffnessCm = 6.0f;
        s.curlIrregularity = 0.1f; s.clumping = 0.6f; s.frizz = 0.03f; s.flyaways = 0.0f;
        p.push_back(s);
    }
    {   // Textured crop: short piecey top with a short side-swept fringe, clipped sides
        StyleSpec s; s.name = "textured_crop";
        s.lengthTopCm = 5.0f; s.lengthSideCm = 1.5f; s.lengthBackCm = 1.6f; s.layering = 0.3f;
        s.bangsLengthCm = 3.0f; s.bangsWidth = 0.6f; s.bangsWispy = 0.85f;
        s.part = PartType::Side; s.partOffset = 0.35f; s.flow = FlowMode::Fall; s.rootLift = 0.4f; s.bulk = 0.1f; s.stiffnessCm = 3.5f;
        s.curlIrregularity = 0.2f; s.clumping = 0.85f; s.frizz = 0.12f; s.flyaways = 0.03f;
        p.push_back(s);
    }
    {   // Undercut: long top swept back over clipper-short sides and nape
        StyleSpec s; s.name = "undercut";
        s.lengthTopCm = 15.0f; s.lengthSideCm = 0.6f; s.lengthBackCm = 0.8f;
        s.part = PartType::Side; s.partOffset = 0.5f; s.flow = FlowMode::SweptBack; s.rootLift = 0.4f; s.bulk = 0.1f; s.stiffnessCm = 6.0f;
        s.clumping = 0.6f;
        p.push_back(s);
    }
    {   // Curly top: curls on top, short sides
        StyleSpec s; s.name = "curly_top";
        s.lengthTopCm = 9.0f; s.lengthSideCm = 2.0f; s.lengthBackCm = 2.2f;
        s.part = PartType::None; s.flow = FlowMode::Fall; s.rootLift = 0.7f; s.bulk = 0.3f;
        s.curlPattern = 3.2f; s.clumping = 0.8f; s.clumpSizeMm = 6.0f;
        p.push_back(s);
    }
    {   // Curly fade: defined ringlets on top, faded sides and nape
        StyleSpec s; s.name = "curly_fade";
        s.density = 1.2f;
        s.lengthTopCm = 9.0f; s.lengthSideCm = 1.6f; s.lengthBackCm = 1.8f; s.lengthJitter = 0.14f;
        s.taper = 0.6f; s.taperHeightDeg = 14.0f; s.shortCurlDamping = 0.8f;
        s.part = PartType::None; s.flow = FlowMode::Fall; s.rootLift = 0.7f; s.bulk = 0.3f;
        s.curlPattern = 3.6f; s.curlRadiusScale = 0.95f; s.curlIrregularity = 0.35f;
        s.clumping = 0.92f; s.clumpSizeMm = 7.0f; s.frizz = 0.06f; s.flyaways = 0.04f;
        p.push_back(s);
    }
    {   // Afro taper: rounded coily top over tapered sides and nape
        StyleSpec s; s.name = "afro_taper";
        s.density = 1.35f;
        s.lengthTopCm = 7.0f; s.lengthSideCm = 3.2f; s.lengthBackCm = 3.2f; s.lengthJitter = 0.12f;
        s.taper = 0.8f; s.taperHeightDeg = 8.0f;
        s.part = PartType::None; s.flow = FlowMode::Radial; s.rootLift = 0.95f; s.bulk = 0.8f; s.stiffnessCm = 22.0f;
        s.curlPattern = 4.3f; s.curlIrregularity = 0.5f; s.clumping = 0.7f; s.clumpSizeMm = 4.5f;
        s.frizz = 0.22f; s.flyaways = 0.06f;
        p.push_back(s);
    }
    {   // Mid-length flow: ear-to-collar length swept back, slight wave
        StyleSpec s; s.name = "medium_flow";
        s.lengthTopCm = 18.0f; s.lengthSideCm = 16.0f; s.lengthBackCm = 17.0f;
        s.part = PartType::None; s.flow = FlowMode::SweptBack; s.rootLift = 0.3f; s.bulk = 0.3f;
        s.tuckBehindEars = true;   // combed back behind the ears, not shelved on top of them
        s.curlPattern = 1.8f; s.clumping = 0.6f;
        p.push_back(s);
    }
    {   // Man bun: shoulder-length hair gathered into a small high bun
        StyleSpec s; s.name = "man_bun";
        s.lengthTopCm = 30.0f; s.lengthSideCm = 28.0f; s.lengthBackCm = 30.0f;
        s.part = PartType::None; s.flow = FlowMode::SweptBack; s.rootLift = 0.1f;
        TieSpec t; t.kind = TieKind::Bun; t.region = TieRegion::All; t.azimuthDeg = 180; t.elevationDeg = 50;
        t.bunRadiusCm = 3.4f; t.tailLengthCm = 24.0f;
        s.ties = {t};
        p.push_back(s);
    }
    return p;
}

} // namespace fbh
