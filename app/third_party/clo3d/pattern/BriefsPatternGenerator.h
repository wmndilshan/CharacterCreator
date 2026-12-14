#pragma once
// Briefs block (2026-11-10, BRIEFS_IMPLEMENTATION_AND_VALIDATION.md): six panels joined by 15 seams.
//
//   0 Front      one symmetric piece, centre front on x = 0, waist on y = 0, pattern +x = the wearer's left.
//   1 Back       one symmetric piece, centre back on x = 0, waist on y = 0, pattern +x = the wearer's RIGHT (seen from
//                behind, so the outline stays counter-clockwise with its normal pointing out of the body).
//   2 Gusset     the crotch piece between the front and the back: front edge on y = 0, back edge on y = -gussetLength,
//                pattern +x = the wearer's left (seen from below). Its two long sides are part of the leg openings.
//   3 Waistband  a rectangle whose lower edge is split into the front and the back waist lengths; its short ends are
//                sewn together at the wearer's left side seam.
//   4, 5 Leg bindings (left, right): rectangles whose lower edge is split into the three parts of one leg opening
//                (front leg curve, gusset side, back leg curve); the short ends are sewn together at the side seam.
//
// Front and back (left half shown; the right half is the mirror image):
//   waist (W(0), 0) -> (-W(0), 0); side seam down the width profile W(d) to (W(sideSeam), -sideSeam); leg curve (cubic
//   Bezier) to the crotch corner (g, -L); crotch edge across to the other side. W, g and L are per panel (front / back).
//
// Seam-length compatibility by construction:
//   * side seams: back width = front width + backOffset at every depth, so both side seams have the same shape;
//   * crotch edges: the gusset's front (back) edge has the front (back) panel's crotch width;
//   * waistband: its two lower segments are the front and back waist lengths;
//   * leg bindings: their three lower segments are the lengths of the panels' leg-opening edges as the builder resamples
//     them at BriefsBlock::meshSpacing (curved edges are stored as polylines; their chords are computed here exactly).
//
// A simplified close-fit block from body measurements: single-layer gusset, no elastic casing in the simulated
// topology (the casing stitches are render-only details), no grading. Not a professionally validated pattern.
#include "../garment/Garment.h"
#include "../geometry/Curve2D.h"
#include <array>
#include <memory>

namespace clo3d {

struct BriefsBlock {
    std::string name = "Briefs";
    float sampleStep = 0.01f;
    float sideSeam = 0.07f;                 // side seam length, waist to leg opening
    std::vector<float> sideFront;           // front half width at depth d = 0, step, ..., sideSeam (pattern x of the side seam)
    float backOffset = 0.03f;               // back half width minus front half width (constant: equal side seams)
    float frontLength = 0.20f;              // centre front, waist to the gusset seam
    float backLength = 0.30f;               // centre back, waist to the gusset seam
    float gussetLength = 0.13f;
    float gussetFrontHalf = 0.038f, gussetMidHalf = 0.033f, gussetBackHalf = 0.048f;
    // Leg-curve handles as fractions of the curve's width (W - g) and height (L - sideSeam): at the crotch corner
    // (h1x, h1y) and at the side seam (h2x, h2y). Front: vertical at the gusset, scooped below the hip. Back: leaves the
    // gusset sideways under the seat, then rises to the side seam, arriving there at an angle (not vertically).
    float frontH1x = 0.0f, frontH1y = 0.45f, frontH2x = 0.35f, frontH2y = 0.30f;
    float backH1x = 0.25f, backH1y = 0.25f, backH2x = 0.25f, backH2y = 0.30f;
    float waistbandHeight = 0.03f;
    float bindingHeight = 0.012f;
    // Mesh spacing the garment is built with (SewnGarmentBuilder). The straight leg bindings take the length of each curved
    // edge AS RESAMPLED at this spacing (the chord polyline the builder sews), so the sewn lengths match exactly.
    float meshSpacing = 0.025f;

    float sideWidth(bool front, float d) const {
        if (sideFront.empty()) return 0.0f;
        const float f = std::clamp(d / sampleStep, 0.0f, static_cast<float>(sideFront.size() - 1));
        const size_t i = std::min(static_cast<size_t>(f), sideFront.size() - 1), j = std::min(i + 1, sideFront.size() - 1);
        const float w = sideFront[i] + (sideFront[j] - sideFront[i]) * (f - static_cast<float>(i));
        return front ? w : w + backOffset;
    }
    float length(bool front) const { return front ? frontLength : backLength; }
    float crotchHalf(bool front) const { return front ? gussetFrontHalf : gussetBackHalf; }
    float waistEdgeLength(bool front) const { return 2.0f * sideWidth(front, 0.0f); }
    float waistGirth() const { return waistEdgeLength(true) + waistEdgeLength(false); }
};

class BriefsPatternGenerator {
public:
    enum EdgeIds : uint64_t {
        kWaist = 601, kSideRight, kLegRight, kCrotch, kLegLeft, kSideLeft,              // front and back panels
        kGussetFront = 621, kGussetSideRight, kGussetBack, kGussetSideLeft,
        kBandFront = 641, kBandBack, kBandEndB, kBandTop, kBandEndA,
        kBindFront = 661, kBindGusset, kBindBack, kBindEndB, kBindTop, kBindEndA
    };
    enum PanelIds : uint64_t { kFront = 1, kBack, kGusset, kWaistband, kBindingLeft, kBindingRight };

    // Problems that make the block unusable (empty when valid). generate() does not repair them: callers check.
    static std::vector<std::string> validate(const BriefsBlock& b) {
        std::vector<std::string> out;
        if (b.sideFront.empty()) out.push_back("empty side-seam width profile");
        if (b.sideSeam <= 0.0f || b.waistbandHeight <= 0.0f || b.bindingHeight <= 0.0f || b.gussetLength <= 0.0f) out.push_back("non-positive length");
        for (bool front : {true, false}) {
            if (b.length(front) <= b.sideSeam + 0.02f) out.push_back(std::string(front ? "front" : "back") + " centre length not below the side seam");
            if (b.sideWidth(front, b.sideSeam) <= b.crotchHalf(front) + 0.01f) out.push_back(std::string(front ? "front" : "back") + " crotch not narrower than the side seam");
        }
        if (b.gussetMidHalf <= 0.0f || b.gussetFrontHalf <= 0.0f || b.gussetBackHalf <= 0.0f) out.push_back("non-positive gusset width");
        return out;
    }

    static Garment generate(const BriefsBlock& b) {
        Garment g;
        g.id = GarmentId{2601};
        g.name = b.name;
        g.panels.push_back(bodyPanel(b, true));
        g.panels.push_back(bodyPanel(b, false));
        g.panels.push_back(gusset(b));
        g.panels.push_back(waistband(b));
        g.panels.push_back(binding(b, PanelId{kBindingLeft}, "Leg Binding Left", "Leg Binding Left Top"));
        g.panels.push_back(binding(b, PanelId{kBindingRight}, "Leg Binding Right", "Leg Binding Right Top"));
        uint64_t id = 1;
        auto seam = [&](uint64_t pa, uint64_t ea, uint64_t pb, uint64_t eb) {
            g.seams.push_back(Seam{SeamId{id++}, PanelId{pa}, EdgeId{ea}, PanelId{pb}, EdgeId{eb}});
        };
        seam(kFront, kSideLeft, kBack, kSideLeft);
        seam(kFront, kSideRight, kBack, kSideRight);
        seam(kFront, kCrotch, kGusset, kGussetFront);
        seam(kBack, kCrotch, kGusset, kGussetBack);
        seam(kFront, kWaist, kWaistband, kBandFront);
        seam(kBack, kWaist, kWaistband, kBandBack);
        seam(kWaistband, kBandEndA, kWaistband, kBandEndB);   // closure at the left side seam
        for (uint64_t p : {uint64_t(kBindingLeft), uint64_t(kBindingRight)}) {
            const bool left = p == kBindingLeft;
            seam(p, kBindFront, kFront, left ? kLegLeft : kLegRight);
            seam(p, kBindGusset, kGusset, left ? kGussetSideLeft : kGussetSideRight);
            seam(p, kBindBack, kBack, left ? kLegLeft : kLegRight);
            seam(p, kBindEndA, p, kBindEndB);               // closure at the side seam
        }
        return g;
    }

    // Point lists of the LEFT (pattern x > 0) half, in the order the outline traverses them (counter-clockwise).
    // Side seam: from the leg opening up to the waist.
    static std::vector<Vec2> sideSeamPoints(const BriefsBlock& b, bool front) {
        std::vector<Vec2> c;
        const int n = std::max(1, static_cast<int>(std::ceil(b.sideSeam / b.sampleStep - 1e-4f)));
        for (int k = 0; k <= n; ++k) {
            const float d = b.sideSeam * (1.0f - static_cast<float>(k) / n);
            c.push_back(Vec2(b.sideWidth(front, d), -d));
        }
        return c;
    }
    // Leg curve: from the crotch corner (g, -L) to the side-seam end (W(sideSeam), -sideSeam).
    static std::vector<Vec2> legCurvePoints(const BriefsBlock& b, bool front) {
        const float g = b.crotchHalf(front), L = b.length(front), W = b.sideWidth(front, b.sideSeam), hs = b.sideSeam;
        const Vec2 p0(g, -L), p3(W, -hs);
        const float dx = W - g, dy = L - hs;
        const float h1x = front ? b.frontH1x : b.backH1x, h1y = front ? b.frontH1y : b.backH1y;
        const float h2x = front ? b.frontH2x : b.backH2x, h2y = front ? b.frontH2y : b.backH2y;
        const BezierCubic2D bz(p0, p0 + Vec2(h1x * dx, h1y * dy), p3 + Vec2(-h2x * dx, -h2y * dy), p3);
        std::vector<Vec2> c;
        for (int k = 0; k <= 32; ++k) c.push_back(bz.evaluate(static_cast<float>(k) / 32.0f));
        return c;
    }
    // Gusset left side: from the back corner (gb, -Lg) to the front corner (gf, 0), through (gm, -Lg/2) (quadratic).
    static std::vector<Vec2> gussetSidePoints(const BriefsBlock& b) {
        const Vec2 a(b.gussetBackHalf, -b.gussetLength), c(b.gussetFrontHalf, 0.0f);
        const Vec2 m(b.gussetMidHalf, -0.5f * b.gussetLength);
        const Vec2 ctl = 2.0f * m - 0.5f * (a + c);   // the quadratic passes through m at t = 1/2
        std::vector<Vec2> out;
        for (int k = 0; k <= 16; ++k) {
            const float t = static_cast<float>(k) / 16.0f;
            out.push_back(a * ((1 - t) * (1 - t)) + ctl * (2.0f * t * (1 - t)) + c * (t * t));
        }
        return out;
    }
    static float polylineLength(const std::vector<Vec2>& c) {
        float s = 0.0f;
        for (size_t i = 1; i < c.size(); ++i) s += glm::length(c[i] - c[i - 1]);
        return s;
    }
    // Length of a polyline as SewnGarmentBuilder resamples it: ceil(length / (0.85 spacing)) chords of equal arc length.
    static float resampledLength(const std::vector<Vec2>& c, float spacing) {
        const PolylineCurve2D curve(c);
        const int n = std::max(1, static_cast<int>(std::ceil(curve.length() / (0.85f * spacing))));
        float s = 0.0f;
        Vec2 prev = curve.evaluate(0.0f);
        for (int k = 1; k <= n; ++k) { const Vec2 q = curve.evaluate(static_cast<float>(k) / n); s += glm::length(q - prev); prev = q; }
        return s;
    }
    // The three lower segments of a leg binding (front leg curve, gusset side, back leg curve).
    static std::array<float, 3> bindingSegments(const BriefsBlock& b) {
        return {resampledLength(legCurvePoints(b, true), b.meshSpacing), resampledLength(gussetSidePoints(b), b.meshSpacing),
                resampledLength(legCurvePoints(b, false), b.meshSpacing)};
    }
    static float legOpeningLength(const BriefsBlock& b) {
        const auto s = bindingSegments(b);
        return s[0] + s[1] + s[2];
    }

public:   // panel builders, also used by BoxerBriefsPatternGenerator
    static std::shared_ptr<Curve2D> curve(const std::vector<Vec2>& c) {
        if (c.size() == 2) return std::make_shared<LineSegment2D>(c[0], c[1]);
        return std::make_shared<PolylineCurve2D>(c);
    }
    static std::vector<Vec2> mirrored(std::vector<Vec2> c) {
        std::reverse(c.begin(), c.end());
        for (auto& q : c) q.x = -q.x;
        return c;
    }

    // Front (front = true) or back panel. Outline (counter-clockwise): waist from the +x end to the -x end, the -x side
    // seam down, the -x leg curve, the crotch edge, the +x leg curve, the +x side seam up. For the front, +x is the
    // wearer's left; for the back, +x is the wearer's right, so the edge names swap.
    static Panel bodyPanel(const BriefsBlock& b, bool front) {
        const std::vector<Vec2> side = sideSeamPoints(b, front), leg = legCurvePoints(b, front);
        const float w0 = b.sideWidth(front, 0.0f), g = b.crotchHalf(front), L = b.length(front);
        // -x half: side seam from the waist down = mirrored(+x side seam up); leg curve down = mirrored(+x leg curve up).
        const std::vector<Vec2> sideMinusDown = mirrored(side), legMinusDown = mirrored(leg);
        Panel panel;
        panel.id = PanelId{front ? kFront : kBack};
        panel.name = front ? "Front" : "Back";
        const char* minusSide = front ? "Right" : "Left";   // the wearer's side at pattern -x
        const char* plusSide = front ? "Left" : "Right";
        const uint64_t minusSideId = front ? kSideRight : kSideLeft, minusLegId = front ? kLegRight : kLegLeft;
        const uint64_t plusSideId = front ? kSideLeft : kSideRight, plusLegId = front ? kLegLeft : kLegRight;
        const std::string P = front ? "Front " : "Back ";
        panel.semanticEdges.push_back(Edge{EdgeId{kWaist}, P + "Waist", EdgeType::GENERIC, curve({Vec2(w0, 0.0f), Vec2(-w0, 0.0f)})});
        panel.semanticEdges.push_back(Edge{EdgeId{minusSideId}, P + "Side " + minusSide, EdgeType::SIDE, curve(sideMinusDown)});
        panel.semanticEdges.push_back(Edge{EdgeId{minusLegId}, P + "Leg " + minusSide, EdgeType::HEM, curve(legMinusDown)});
        panel.semanticEdges.push_back(Edge{EdgeId{kCrotch}, P + "Crotch", EdgeType::GENERIC, curve({Vec2(-g, -L), Vec2(g, -L)})});
        panel.semanticEdges.push_back(Edge{EdgeId{plusLegId}, P + "Leg " + plusSide, EdgeType::HEM, curve(leg)});
        panel.semanticEdges.push_back(Edge{EdgeId{plusSideId}, P + "Side " + plusSide, EdgeType::SIDE, curve(side)});
        panel.updateBoundaryFromEdges();
        return panel;
    }

    // Gusset (pattern +x = the wearer's left). Counter-clockwise: front edge (+x to -x), right side (front to back),
    // back edge (-x to +x), left side (back to front).
    static Panel gusset(const BriefsBlock& b) {
        const std::vector<Vec2> left = gussetSidePoints(b);   // back -> front at +x
        std::vector<Vec2> right = left;                         // front -> back at -x
        std::reverse(right.begin(), right.end());
        for (auto& q : right) q.x = -q.x;
        const float gf = b.gussetFrontHalf, gb = b.gussetBackHalf, Lg = b.gussetLength;
        Panel panel;
        panel.id = PanelId{kGusset};
        panel.name = "Gusset";
        panel.semanticEdges.push_back(Edge{EdgeId{kGussetFront}, "Gusset Front", EdgeType::GENERIC, curve({Vec2(gf, 0.0f), Vec2(-gf, 0.0f)})});
        panel.semanticEdges.push_back(Edge{EdgeId{kGussetSideRight}, "Gusset Side Right", EdgeType::HEM, curve(right)});
        panel.semanticEdges.push_back(Edge{EdgeId{kGussetBack}, "Gusset Back", EdgeType::GENERIC, curve({Vec2(-gb, -Lg), Vec2(gb, -Lg)})});
        panel.semanticEdges.push_back(Edge{EdgeId{kGussetSideLeft}, "Gusset Side Left", EdgeType::HEM, curve(left)});
        panel.updateBoundaryFromEdges();
        return panel;
    }

    // Waistband: lower edge x = 0 .. front waist (from the left side seam across the front), then the back waist (from
    // the right side seam across the back), closing at the left side seam.
    static Panel waistband(const BriefsBlock& b) {
        const float x1 = b.waistEdgeLength(true), x2 = x1 + b.waistEdgeLength(false), h = b.waistbandHeight;
        Panel panel;
        panel.id = PanelId{kWaistband};
        panel.name = "Waistband";
        auto add = [&](uint64_t e, const char* n, Vec2 a, Vec2 c) {
            panel.semanticEdges.push_back(Edge{EdgeId{e}, n, EdgeType::GENERIC, std::make_shared<LineSegment2D>(a, c)});
        };
        add(kBandFront, "Band Front", Vec2(0, 0), Vec2(x1, 0));
        add(kBandBack, "Band Back", Vec2(x1, 0), Vec2(x2, 0));
        add(kBandEndB, "Band End B", Vec2(x2, 0), Vec2(x2, h));
        add(kBandTop, "Waistband Top", Vec2(x2, h), Vec2(0, h));
        add(kBandEndA, "Band End A", Vec2(0, h), Vec2(0, 0));
        panel.updateBoundaryFromEdges();
        return panel;
    }

    // Leg binding: lower edge = front leg curve, gusset side, back leg curve (lengths of the panel polylines).
    static Panel binding(const BriefsBlock& b, PanelId id, const std::string& name, const std::string& topName) {
        const auto seg = bindingSegments(b);
        const float lf = seg[0], lg = seg[1], lb = seg[2], h = b.bindingHeight;
        const float x1 = lf, x2 = lf + lg, x3 = x2 + lb;
        Panel panel;
        panel.id = id;
        panel.name = name;
        const std::string side = id.value == kBindingLeft ? "Left" : "Right";
        auto add = [&](uint64_t e, const std::string& n, Vec2 a, Vec2 c) {
            panel.semanticEdges.push_back(Edge{EdgeId{e}, n, EdgeType::GENERIC, std::make_shared<LineSegment2D>(a, c)});
        };
        add(kBindFront, "Binding " + side + " Front", Vec2(0, 0), Vec2(x1, 0));
        add(kBindGusset, "Binding " + side + " Gusset", Vec2(x1, 0), Vec2(x2, 0));
        add(kBindBack, "Binding " + side + " Back", Vec2(x2, 0), Vec2(x3, 0));
        add(kBindEndB, "Binding " + side + " End B", Vec2(x3, 0), Vec2(x3, h));
        add(kBindTop, topName, Vec2(x3, h), Vec2(0, h));
        add(kBindEndA, "Binding " + side + " End A", Vec2(0, h), Vec2(0, 0));
        panel.updateBoundaryFromEdges();
        return panel;
    }
};

} // namespace clo3d
