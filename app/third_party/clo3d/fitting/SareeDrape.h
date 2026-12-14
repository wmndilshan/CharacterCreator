#pragma once
// Saree draping (SAREE_DRAPING_ARCHITECTURE.md, SAREE_PLEAT_AND_PALLU_IMPLEMENTATION.md).
//
// The saree stays ONE continuous cloth (SareeFabricPanel). A drape style is a sequence of phases along the fabric
// length u; SareeDrapeInitializer lays every column of the grid on a path around the body for its phase:
//
//   Nivi        A inner wrap (from the front centre, around the right side, back, left side, to the pleats)
//               B front pleats: 2n segments of width w folded back and forth (Z-folds) and stacked outward
//               C outer wrap (left side, back, right side, to the front-right hip)
//               D pallu rise: diagonally across the front to the shoulder, folded lengthwise into m layers
//               E pallu hang: over the shoulder and down the back, the lengthwise folds opening toward the end
//   Kandyan-    A inner wrap (one full turn)
//   inspired    K gathered outer wrap with an outward-folded frill (the waist flounce) over the hips
//               D pallu rise across the back to the shoulder, E pallu hang down the front
//   Custom      the Nivi phases with every parameter exposed
//
// Physical meaning: the tuck is an attachment of the top rows of the tucked phases to the body at the waist (as a
// petticoat waistband would hold them); the optional pallu pin attaches the folded band at the shoulder. Everything
// else is free cloth (gravity, inertia, collision). Pleats and pallu folds are laid in the actual cloth geometry; the
// fold lines get extra grid lines (SareeFabricPanel) so the folds are resolved. Initial layer spacing is set by the
// self-collision particle radius (layers closer than 2 r would be pushed apart), which makes the pleat stack thicker
// than real pressed silk; see the docs.
//
// The Kandyan / Osariya-inspired configuration encodes the assumptions listed in the docs (single inner wrap, a
// gathered outer layer with a waist frill, pallu brought across the back over the shoulder and hanging in front); it
// is a geometric approximation, not a validated reconstruction of the traditional drape.
#include "../avatar/BodyLandmarks.h"
#include "DrapePrimitives.h"
#include "../garment/SareeFabric.h"
#include "../garment/SewnGarmentBuilder.h"
#include "../scene/DeformableBodyCollider.h"
#include <array>
#include <functional>

namespace clo3d {

enum class SareeDrapeStyle { Nivi = 0, Kandyan = 1, Custom = 2 };
inline const char* sareeDrapeStyleName(SareeDrapeStyle s) {
    switch (s) { case SareeDrapeStyle::Nivi: return "Nivi"; case SareeDrapeStyle::Kandyan: return "Kandyan / Osariya-inspired"; default: return "Custom"; }
}

struct SareePleatConfiguration {
    int count = 5;               // pleats (2 x count folded segments)
    float width = 0.11f;         // face width of one pleat
    float fanSpread = 0.016f;    // lateral shift per layer at the hem (fan distribution)
    int direction = 1;           // +1: pleat faces open toward the wearer's left, -1 right
    float offsetX = 0.0f;        // pleat block centre relative to the front centre (along the waist)
    drape::PleatType type = drape::PleatType::Accordion;   // Nivi: accordion (Z-fold) pleats, fully stacked
    float depthRatio = 1.0f;     // knife / box pleats: fold depth / visible width
};
struct SareeTuckConfiguration {
    float heightOffset = 0.0f;   // tuck height relative to BodyLandmarks::waistBandY
    int rows = 2;                // rows held at the tuck (tuck depth = rows x grid spacing)
    bool tuckOuterWrap = true;   // Nivi: the outer wrap is tucked at the waist as well
    // Kandyan: hold the whole frill fold (fold row and the fold-resolution rows either side) instead of the fold row
    // and the row below it; the tuck boundary then lies on regular grid rows (measured: the 8 mm fold-resolution
    // constraints at the old boundary carried the 100%+ tuck stretch). false = format version 1 behaviour.
    bool holdFoldRows = true;
    // Layered outfits: anchor the tuck to the petticoat (true) or to the body with framed attachments (false), the
    // petticoat staying as the underlayer either way. Measured (Accurate, GENERALIZED_DRAPING_VALIDATION.md): Nivi
    // Spin saree stretch p95 20.8% on the petticoat vs 27.2% on the body; Kandyan-inspired Walk 25.7% vs 16.5% (its
    // 521 frill-fold tuck vertices follow the soft petticoat skirt as the legs move it).
    bool anchorToPetticoat = true;
};
struct SareePalluConfiguration {
    int shoulder = 1;            // +1 left shoulder (Nivi standard), -1 right
    int folds = 4;               // lengthwise folds of the pallu band at the shoulder
    bool pin = true;             // shoulder pin (attachment of the band at the shoulder)
    bool hangFront = false;      // false: hangs down the back (Nivi); true: in front (Kandyan-inspired)
};
struct SareeDrapeConfiguration {
    SareeDrapeStyle style = SareeDrapeStyle::Nivi;
    SareeDefinition fabric;
    SareePleatConfiguration pleats;
    SareeTuckConfiguration tuck;
    SareePalluConfiguration pallu;
    float clearance = 0.022f;    // drape tightness: distance of the inner wrap from the body column (>= 2 x thickness)
    float layerSpacing = 0.009f; // stacked-layer spacing below the tuck (>= 2 x self-collision radius)
    float tuckLayerSpacing = 0.003f; // stacked-layer spacing at the tuck rows (bound, so below 2 r is allowed)
    float palluClearance = 0.035f;   // pallu band distance from the skin (over the blouse)
    float frillDepth = 0.20f;    // Kandyan: depth of the outward-folded waist frill
    float gather = 1.8f;         // Kandyan: fabric length / arc length of the gathered outer wrap
    float hemClearance = 0.06f;  // lowest hem height above the floor
    float palluOverWrap = 0.012f; // margin of the pallu hang over the wrapped layers below the waist (0: off, version 1)

    static SareeDrapeConfiguration nivi() { return SareeDrapeConfiguration{}; }
    static SareeDrapeConfiguration kandyan() {
        SareeDrapeConfiguration c;
        c.style = SareeDrapeStyle::Kandyan;
        c.fabric.length = 4.5f;   // assumption: shorter than the Nivi example (no pleat block)
        c.pallu.hangFront = true;
        c.pallu.folds = 3;
        c.tuck.tuckOuterWrap = true;
        c.tuck.anchorToPetticoat = false;
        return c;
    }
};

// Per-vertex drape region (for metrics, inspection and decoration masks).
enum class SareeRegion : uint8_t { InnerWrap = 0, Pleats = 1, OuterWrap = 2, PalluRise = 3, PalluHang = 4, Frill = 5 };

struct SareeDrapeResult {
    SareeFabricPanel panel;
    std::vector<Vec3> placed, marchDirection;
    std::vector<uint8_t> region;           // SareeRegion per vertex
    std::vector<uint32_t> tuck, pin;       // vertex sets for the attachments
    std::vector<float> phaseStartU;        // u where each phase starts (A, B/K, C, D, E)
    float tuckY = 0.0f, hemY = 0.0f, palluStartU = 0.0f, shoulderU = 0.0f;
    float tuckedTopUntil = 0.0f;           // the upper edge is tucked in (not visible) for u below this
    std::string error;                     // non-empty if the configuration cannot be draped (e.g. fabric too short)
    bool ok() const { return error.empty(); }
};

class SareeDrapeInitializer {
public:
    // `collider` must be posed in the fitting pose (the A-pose of the outfit).
    static SareeDrapeResult initialize(const SareeDrapeConfiguration& cfg, const BodyLandmarks& L, const DeformableBodyCollider& collider) {
        SareeDrapeResult r;
        const SareeDefinition& d = cfg.fabric;
        const float W = d.width;
        r.tuckY = L.waistBandY + cfg.tuck.heightOffset;
        r.hemY = r.tuckY - W;
        if (r.hemY < cfg.hemClearance) {
            r.error = "saree width exceeds the tuck height above the floor (width <= " + std::to_string(r.tuckY - cfg.hemClearance) + " m)";
            return r;
        }
        Column col(L, r.tuckY, r.hemY, cfg.clearance);
        const float P = col.refPerimeter;
        const bool kandyan = cfg.style == SareeDrapeStyle::Kandyan;
        const SareePleatConfiguration& pl = cfg.pleats;
        const drape::PleatLayout pleatLayout{pl.type, std::max(1, pl.count), pl.depthRatio};
        const float blockWidths = kandyan ? 0.0f : pleatLayout.lengthInWidths();   // pleat block fabric / pleat width
        float alongEnd = 0.0f, layerEnd = 0.0f;
        if (!kandyan) pleatLayout.layout(blockWidths, alongEnd, layerEnd);
        const float pw = pl.width;

        // ---- phase lengths along u ----
        float uA = 0.0f, uB = 0.0f, uC = 0.0f, uD = 0.0f, uE = 0.0f, uEnd = d.length;
        const float sPleatEdge = P - 0.5f * pw + pl.offsetX;        // inner wrap ends at the pleat block's left edge
        const float sFrontRight = 0.12f;                            // where the outer wrap reaches the front-right hip
        const float kArc = 0.9f * P;                                // Kandyan gathered wrap arc
        if (!kandyan) {
            uB = uA + sPleatEdge;
            uC = uB + blockWidths * pw;
            uD = uC + (sPleatEdge + alongEnd * pw - sFrontRight);
        } else {
            uB = uA + P;
            uD = uB + kArc * cfg.gather;
            uC = uD;   // no separate outer wrap
        }
        // Pallu spine (rise D then hang E).
        const Spine spine = palluSpine(cfg, L, collider, col, kandyan ? (P + kArc) : sFrontRight, kandyan);
        uE = uD + spine.riseLength;
        if (uEnd - uE < 0.25f) {
            r.error = "saree length too short for this drape (needs >= " + std::to_string(uE + 0.25f) + " m)";
            return r;
        }
        r.phaseStartU = {uA, uB, uC, uD, uE};
        r.palluStartU = std::max(0.0f, uEnd - d.palluLength);
        r.shoulderU = uE;
        r.tuckedTopUntil = kandyan ? uB : (cfg.tuck.tuckOuterWrap ? uD - 0.10f : uC);

        // ---- grid with fold lines ----
        std::vector<float> foldU, foldV;
        if (!kandyan) for (float f : pleatLayout.folds()) foldU.push_back(uB + f * pw);
        if (kandyan) {   // gather folds every half wavelength
            const float half = 0.5f * kGatherWave;
            for (float u = uB + half; u < uD - 1e-4f; u += half) foldU.push_back(u);
            foldV.push_back(W - cfg.frillDepth);
        }
        const int m = std::max(1, cfg.pallu.folds);
        for (int k = 1; k < m; ++k) foldV.push_back(W * k / m);
        r.panel = SareeFabricPanel::build(d, foldU, foldV);
        const SareeFabricPanel& pan = r.panel;
        const size_t nv = pan.flat.vertices.size();
        r.placed.resize(nv);
        r.region.resize(nv);
        r.marchDirection.resize(nv);

        // Row heights and per-row sections (hanging sheet: v = W at the tuck, v = 0 at the hem).
        std::vector<Column::Section> sections;
        for (float v : pan.vs) sections.push_back(col.section(r.tuckY - (W - v)));
        const float dH = cfg.layerSpacing, dT = cfg.tuckLayerSpacing;
        const float cl0 = 0.0f;   // column already includes the clearance
        // Layer spacing: dT on the bound tuck rows only; every free row is >= 2 r apart (self-collision would push
        // closer layers apart every substep: measured jitter).
        const float tuckDepth = static_cast<float>(std::max(1, cfg.tuck.rows)) * cfg.fabric.spacing;
        auto layerSpacing = [&](float depth) { return depth <= tuckDepth * 0.999f ? dT + (dH - dT) * (depth / tuckDepth) : dH; };

        // Hanging sheet at arc position s (from the front centre toward the right) and layer index `layer`.
        auto hanging = [&](size_t row, float s, float layer) {
            const float v = pan.vs[row];
            const float depth = W - v;
            const Column::Section& sec = sections[row];
            Vec3 n;
            Vec3 p = sec.point(s * sec.perimeter / P, n);
            return p + n * (layer * layerSpacing(depth));
        };

        for (size_t ci = 0; ci < pan.columns(); ++ci) {
            const float u = pan.us[ci];
            for (size_t rj = 0; rj < pan.rows(); ++rj) {
                const uint32_t vi = pan.index(ci, rj);
                const float v = pan.vs[rj];
                const float depth = W - v;
                Vec3 x;
                SareeRegion reg;
                if (u <= uB) {                                   // A: inner wrap (layer 0)
                    reg = SareeRegion::InnerWrap;
                    x = hanging(rj, u - uA, 0.0f);
                } else if (!kandyan && u <= uC) {                // B: pleats
                    reg = SareeRegion::Pleats;
                    // Accordion: layer index and fan shift grow continuously with u (one layer and one fan step per
                    // segment), so the Z-fold is a continuous zigzag in s with the stack building outward. Knife / box:
                    // drape::PleatLayout (face, return, underlay).
                    const float tc = (u - uB) / pw;
                    float along, lay;
                    pleatLayout.layout(tc, along, lay);
                    const float fan = static_cast<float>(pl.direction) * pl.fanSpread * tc * std::clamp(depth / std::max(1e-3f, W), 0.0f, 1.0f);
                    const float s = sPleatEdge + along * pw + fan;
                    const float layer = 1.0f + lay;
                    x = hanging(rj, s, layer);
                } else if (!kandyan && u <= uD) {                // C: outer wrap
                    reg = SareeRegion::OuterWrap;
                    // Leave the pleat stack over 0.3 m: from its outermost layer and its fan shift at the hem to the
                    // outer wrap's own layer.
                    const float leave = std::clamp((u - uC) / 0.30f, 0.0f, 1.0f);
                    const float fanEnd = static_cast<float>(pl.direction) * pl.fanSpread * blockWidths *
                                         std::clamp(depth / std::max(1e-3f, W), 0.0f, 1.0f);
                    const float s = sPleatEdge + alongEnd * pw - (u - uC) + fanEnd * (1.0f - leave);
                    const float layer = (1.0f + layerEnd) * (1.0f - leave) + 1.0f * leave;
                    // Over the last kFoldUp of the outer wrap the width is gathered into the pallu's lengthwise folds
                    // (the lower border rises around the right hip), so the rise starts as a folded band at the waist.
                    const float foldLen = std::min(kFoldUp, 0.8f * (uD - uC));
                    float q = std::clamp((u - (uD - foldLen)) / foldLen, 0.0f, 1.0f);
                    q = q * q * (3.0f - 2.0f * q);
                    if (q <= 0.0f) x = hanging(rj, s, layer);
                    else {
                        float down; int f;
                        foldAcross(v, W, m, down, f);
                        const float y = r.tuckY - ((W - v) * (1.0f - q) + down * q);
                        x = col.pointAt(y, s, P, cl0 + (layer + q * static_cast<float>(f)) * dH);
                    }
                } else if (kandyan && u <= uD) {                 // K: gathered outer wrap + frill
                    reg = SareeRegion::Frill;
                    const float s = (u - uB) / cfg.gather;                               // arc position of this column
                    const float phase = std::fmod((u - uB) / kGatherWave, 1.0f);
                    const float tri = 1.0f - std::abs(2.0f * phase - 1.0f);              // 0..1..0 triangle wave
                    const float amp = 0.5f * kGatherWave * std::sqrt(std::max(0.0f, 1.0f - 1.0f / (cfg.gather * cfg.gather)));
                    const float fold = W - cfg.frillDepth;
                    float yv, off;
                    if (v <= fold) { yv = r.tuckY - (fold - v); off = 1.0f * dH + tri * amp; }                    // inner layer
                    else { yv = r.tuckY - (v - fold); off = 2.0f * dH + tri * amp + 0.01f; }                     // frill over it
                    // Enter from the plain inner wrap over the first 0.4 m (the frill fold forms) and leave into the
                    // pallu's folded band over the last 0.5 m (as the Nivi outer wrap), so the cloth stays continuous.
                    auto smooth = [](float t) { t = std::clamp(t, 0.0f, 1.0f); return t * t * (3.0f - 2.0f * t); };
                    const float enter = smooth((u - uB) / 0.4f), leaveK = smooth((u - (uD - 0.5f)) / 0.5f);
                    const float yA = r.tuckY - (W - v);
                    float down; int f;
                    foldAcross(v, W, m, down, f);
                    const float yBand = r.tuckY - down, offBand = (1.0f + static_cast<float>(f)) * dH;
                    float y = yA * (1.0f - enter) + yv * enter;
                    float o = (1.0f * dH) * (1.0f - enter) + off * enter;
                    y = y * (1.0f - leaveK) + yBand * leaveK;
                    o = o * (1.0f - leaveK) + offBand * leaveK;
                    x = col.pointAt(y, s, P, o);
                } else {                                         // D / E: pallu band along the spine
                    const bool rise = u <= uE;
                    reg = rise ? SareeRegion::PalluRise : SareeRegion::PalluHang;
                    x = spine.band(u - uD, v, W, m, cfg.layerSpacing, uEnd - uE);
                }
                r.placed[vi] = x;
                r.region[vi] = static_cast<uint8_t>(reg);
                // Tuck: the top rows of the tucked phases (Kandyan: the fold row of the frill and the row below it).
                const bool tuckPhase = u <= uB + 1e-6f || (!kandyan && u <= uC) || (!kandyan && cfg.tuck.tuckOuterWrap && u <= uD - 0.10f) ||
                                       (kandyan && u <= uD);
                if (tuckPhase) {
                    const bool frillFold = kandyan && u > uB;
                    if (frillFold && cfg.tuck.holdFoldRows) {
                        if (std::abs(v - (W - cfg.frillDepth)) <= 0.0081f) r.tuck.push_back(vi);
                    } else {
                        const size_t topRow = frillFold ? rowNearest(pan, W - cfg.frillDepth) : pan.rows() - 1;
                        if (rj <= topRow && topRow - rj < static_cast<size_t>(std::max(1, cfg.tuck.rows))) r.tuck.push_back(vi);
                    }
                }
            }
        }
        // Mirror for a right-shoulder pallu (the whole drape is mirror symmetric).
        if (cfg.pallu.shoulder < 0) for (auto& x : r.placed) x.x = -x.x;
        // Pallu pin: the band columns at the shoulder.
        if (cfg.pallu.pin) {
            size_t c0 = 0;
            for (size_t ci = 0; ci < pan.columns(); ++ci) if (std::abs(pan.us[ci] - uE) < std::abs(pan.us[c0] - uE)) c0 = ci;
            for (size_t ci = c0 > 0 ? c0 - 1 : 0; ci <= std::min(c0 + 1, pan.columns() - 1); ++ci)
                for (size_t rj = 0; rj < pan.rows(); ++rj) r.pin.push_back(pan.index(ci, rj));
        }
        // March direction for the setup's initial-penetration pass: the outward body normal at each placed vertex.
        for (size_t i = 0; i < nv; ++i) {
            const BodyContact c = collider.closest(r.placed[i]);
            r.marchDirection[i] = c.found ? c.normal : Vec3(0, 0, 1);
        }
        return r;
    }

    static constexpr float kGatherWave = 0.10f;   // Kandyan gather: fabric length per gather wave
    static constexpr float kFoldUp = 0.6f;         // Nivi: outer-wrap length over which the width folds into the pallu band

    static void foldAcross(float v, float W, int m, float& down, int& layer) { drape::foldAcross(v, W, m, down, layer); }
    using Column = drape::BodyColumn;
    using Spine = drape::DrapePath;

    static Spine palluSpine(const SareeDrapeConfiguration& cfg, const BodyLandmarks& L, const DeformableBodyCollider& collider,
                            const Column& col, float startS, bool kandyan) {
        const float shoulderTop = L.leftShoulder.y + L.upperArmRadius + 0.02f;
        const float sx = 0.12f;                         // over the shoulder between the neck and the shoulder joint
        const Vec3 start = col.pointAt(col.tuckY + 0.02f, startS, col.refPerimeter, 2.0f * cfg.layerSpacing);
        std::vector<Vec3> keys;
        if (!kandyan) {   // across the front to the left shoulder, then down the back
            keys = {start, Vec3(-0.03f, col.tuckY + 0.16f, 0.22f), Vec3(0.07f, shoulderTop - 0.12f, 0.19f), Vec3(sx, shoulderTop, 0.0f),
                    Vec3(sx, shoulderTop - 0.10f, -0.17f), Vec3(sx, shoulderTop - 0.35f, -0.20f), Vec3(sx, shoulderTop - 0.70f, -0.22f)};
        } else {          // across the back to the left shoulder, then down the front
            keys = {start, Vec3(0.04f, col.tuckY + 0.18f, -0.20f), Vec3(0.09f, shoulderTop - 0.12f, -0.17f), Vec3(sx, shoulderTop, 0.0f),
                    Vec3(sx, shoulderTop - 0.10f, 0.16f), Vec3(sx, shoulderTop - 0.35f, 0.20f), Vec3(sx, shoulderTop - 0.70f, 0.22f)};
        }
        // Catmull-Rom samples snapped to the clearance surface above the body (over the blouse); the first half
        // segment stays on the wrap; the across direction starts pointing down.
        // Below the waist the pallu hangs over the wrapped layers (Nivi: down the back over the outer wrap;
        // Kandyan-inspired: down the front over the frill): samples there are kept outside the column by the wrapped
        // layers plus a margin (measured: the hang otherwise passed 1.3 mm from the outer wrap at the back).
        float outside = cfg.palluOverWrap;
        if (kandyan) outside += 0.5f * kGatherWave * std::sqrt(std::max(0.0f, 1.0f - 1.0f / (cfg.gather * cfg.gather))) + cfg.layerSpacing;
        auto adjust = [&](const Vec3& q, bool free) {
            if (free || q.y > col.tuckY + 0.03f || outside <= 0.0f) return q;
            return col.pushOutside(q, 2.0f * cfg.layerSpacing + outside);
        };
        Spine sp = drape::DrapePath::through(keys, collider, cfg.palluClearance, 3, 24 / 2, Vec3(0.0f, -1.0f, 0.0f), 24, adjust);
        return sp;
    }

    static size_t rowNearest(const SareeFabricPanel& p, float v) {
        size_t best = 0;
        for (size_t j = 0; j < p.rows(); ++j) if (std::abs(p.vs[j] - v) < std::abs(p.vs[best] - v)) best = j;
        return best;
    }
};

} // namespace clo3d
