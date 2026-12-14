#pragma once
// Boxer briefs block (2026-11-11, BOXER_BRIEFS_IMPLEMENTATION_AND_VALIDATION.md): trouser-style construction with a crotch
// gusset. Eight panels, 23 seams.
//
//   0-3 Front left, front right, back left, back right: the trouser block's leg panels (TrouserPatternGenerator: waist,
//       centre front / back, crotch curve, inseam, hem, outseam; right panels mirrored), with the crotch corner cut off by a
//       straight gusset edge from a point on the crotch curve (frontCut / backCut of its arc length before the crotch point)
//       to a point on the inseam (inseamCut below the crotch point). The front and back panels therefore continue from the
//       waist and seat down into the legs: there is no seam between a "body" and a "leg".
//   4   Gusset: a diamond between the legs. Front tip F, back tip B, side corners L / R. Its centre F-B is the length of the
//       crotch seam it replaces (frontCut + backCut) x gussetLengthScale; its four sides are exactly the four panels' gusset
//       edges (front sides = the front cut edge, back sides = the back cut edge), so the side corners L / R sit where the
//       front and back inseams meet. The inseams start there.
//       Blunt-tip experiment (2026-11-12, gussetTipWidth > 0, default 0 = the diamond): the gusset becomes a hexagon that
//       keeps the diamond's side corners and has a straight end of width gussetTipWidth at the front and the back. Each panel's
//       straight cut is split (outline unchanged) half the tip width from Pc: Pc -> Pt is sewn to half a gusset end, Pt -> Pi
//       to a gusset side, so the crotch seams end at the middles of the gusset ends. 27 seams. Measured worse than the diamond
//       (fitted p95 11.7-13.4% against 11.5%; tip-junction stretch up from 14% to 35-39%): not the default.
//   5   Waistband: the trouser waistband (four lower segments, closure at centre front).
//   6, 7 Hem bands (left, right): lower edge = the front and back hem widths of that leg; closure at the outseam.
//
// Seam-length compatibility by construction: front and back inseams have identical shapes (trouser block) and lose the same
// inseamCut; the crotch curves are mirror pairs truncated by the same cut; gusset sides = the panels' straight cut edges;
// waistband and hem band segments = the edges they are sewn to.
//
// A simplified close-fit block from body measurements, not a graded or professionally validated pattern. No fly, no pouch.
#include "TrouserPatternGenerator.h"
#include <array>
#include <limits>

namespace clo3d {

struct BoxerBriefsBlock {
    std::string name = "Boxer briefs";
    TrouserBlock trouser;            // widths, rise, length, waistband (from TrouserGarments::block)
    float frontCut = 0.05f;          // crotch-curve arc length removed before the crotch point, front panels
    float backCut = 0.06f;           // ... back panels
    float inseamCut = 0.05f;         // inseam removed below the crotch point (front and back)
    float gussetLengthScale = 1.0f;  // gusset centre length / (frontCut + backCut)
    float gussetTipWidth = 0.0f;     // width of the gusset's blunt front and back ends; 0 = the diamond (2026-11-12 experiment)
    float hemBandHeight = 0.02f;
    // Centre waist extension (2026-11-12 waist/hip experiment; 0 = the trouser waist line, the default): the panels' waist line
    // rises this much more toward the centre front / centre back than the trouser block's (front: none, back: centreBackRaise).
    // The waistband is placed as before, so the extra length is taken up by the centre path (centre seam + crotch) and not by
    // the side. Waistband segments follow the panel waist edges, so every seam stays matched.
    float centreFrontExtension = 0.0f;
    float centreBackExtension = 0.0f;
    float waistRaise(bool front) const { return front ? centreFrontExtension : trouser.centreBackRaise + centreBackExtension; }
    float waistEdgeLength(bool front) const { const float w = trouser.upperWidth(front, 0.0f), r = waistRaise(front); return std::sqrt(w * w + r * r); }
};

class BoxerBriefsPatternGenerator {
public:
    using TP = TrouserPatternGenerator;
    enum EdgeIds : uint64_t {
        kGussetEdge = 431,                                                // leg panels: the cut edge (from Pt when tipWidth > 0)
        kGussetEnd = 432,                                                 // leg panels, tipWidth > 0: short cut piece Pc -> Pt, sewn to half a gusset end
        kGusFrontRight = 441, kGusBackRight, kGusBackLeft, kGusFrontLeft,  // gusset sides (F->R, R->B, B->L, L->F)
        kGusFrontEndRight = 451, kGusBackEndRight, kGusBackEndLeft, kGusFrontEndLeft,   // gusset end halves, tipWidth > 0
        kHemBandFront = 461, kHemBandBack, kHemBandEndB, kHemBandEdge, kHemBandEndA
    };
    enum PanelIds : uint64_t { kGusset = 6, kHemBandLeft = 7, kHemBandRight = 8 };   // leg panels and waistband: TrouserPatternGenerator ids

    // Crotch curve of the LEFT panel (from the centre seam towards the crotch point), truncated `cut` before its end.
    static std::vector<Vec2> crotchPoints(const TrouserBlock& b, bool front, float cut) {
        const BezierCubic2D bz = TP::crotchCurve(b, front);
        constexpr int n = 128;
        std::vector<Vec2> dense;
        std::vector<float> cum(1, 0.0f);
        for (int k = 0; k <= n; ++k) {
            dense.push_back(bz.evaluate(static_cast<float>(k) / n));
            if (k > 0) cum.push_back(cum.back() + glm::length(dense[k] - dense[k - 1]));
        }
        const float keep = std::max(0.002f, cum.back() - cut);
        std::vector<Vec2> out{dense[0]};
        for (int k = 1; k <= n; ++k) {
            if (cum[k] < keep - 1e-6f) { if (k % 8 == 0) out.push_back(dense[k]); continue; }
            const float t = (keep - cum[k - 1]) / std::max(1e-9f, cum[k] - cum[k - 1]);
            out.push_back(dense[k - 1] + (dense[k] - dense[k - 1]) * t);
            break;
        }
        if (out.size() >= 3 && glm::length(out[out.size() - 1] - out[out.size() - 2]) < 0.004f) out.erase(out.end() - 2);   // no sliver chord
        return out;
    }
    static float crotchLength(const TrouserBlock& b, bool front) {
        const BezierCubic2D bz = TP::crotchCurve(b, front);
        float s = 0.0f;
        Vec2 prev = bz.evaluate(0.0f);
        for (int k = 1; k <= 128; ++k) { const Vec2 q = bz.evaluate(static_cast<float>(k) / 128); s += glm::length(q - prev); prev = q; }
        return s;
    }
    // Gusset-edge end points of the LEFT panel: on the crotch curve (Pc) and on the inseam (Pi).
    static Vec2 crotchCutPoint(const BoxerBriefsBlock& bb, bool front) { return crotchPoints(bb.trouser, front, front ? bb.frontCut : bb.backCut).back(); }
    static Vec2 inseamCutPoint(const BoxerBriefsBlock& bb, bool front) {
        const float d = bb.trouser.riseDepth + bb.inseamCut;
        return Vec2(-bb.trouser.legWidth(front, d), -d);
    }
    static float gussetEdgeLength(const BoxerBriefsBlock& bb, bool front) { return glm::length(crotchCutPoint(bb, front) - inseamCutPoint(bb, front)); }
    static bool bluntTips(const BoxerBriefsBlock& bb) { return bb.gussetTipWidth > 0.0f; }
    // Blunt tips: the point on the LEFT panel's straight cut, half the tip width from Pc. The panel outline is unchanged; the
    // cut is only split there (Pc -> Pt sewn to half a gusset end, Pt -> Pi sewn to a gusset side).
    static Vec2 tipCutPoint(const BoxerBriefsBlock& bb, bool front) {
        const Vec2 pc = crotchCutPoint(bb, front), pi = inseamCutPoint(bb, front);
        return pc + (pi - pc) * (0.5f * bb.gussetTipWidth / std::max(1e-6f, glm::length(pi - pc)));
    }
    // Gusset geometry: centre length, side-corner depth below the front tip, half width, half tip width.
    //   Diamond (tip 0): centre length (frontCut + backCut) x gussetLengthScale; sides eF, eB from the tips.
    //   Hexagon (tip t = width / 2 > 0): the diamond's side corners are kept (same half width W, so the inseams start at the
    //   same places), and its tips are made blunt: ends from (-t, 0) to (t, 0) and (-t, -length) to (t, -length), sides
    //   eF - t and eB - t to the corners (seam lengths stay matched to the split panel cuts). The end depths follow:
    //   cF^2 = (eF - t)^2 - (W - t)^2 (likewise cB), length = cF + cB, slightly shorter than the diamond's.
    //   (Keeping the centre length instead was rejected on geometry: it narrows the gusset, 8.9 -> 6.6 cm at a 2 cm tip.)
    struct GussetShape { float length = 0.0f, cornerDepth = 0.0f, halfWidth = 0.0f, tipHalf = 0.0f; bool valid = false; };
    static GussetShape gussetShape(const BoxerBriefsBlock& bb) {
        GussetShape g;
        const float eF = gussetEdgeLength(bb, true), eB = gussetEdgeLength(bb, false);
        g.length = (bb.frontCut + bb.backCut) * bb.gussetLengthScale;
        g.cornerDepth = (eF * eF - eB * eB + g.length * g.length) / (2.0f * std::max(g.length, 1e-6f));
        const float w2 = eF * eF - g.cornerDepth * g.cornerDepth;
        g.halfWidth = std::sqrt(std::max(0.0f, w2));
        g.valid = w2 > 1e-6f && g.cornerDepth > 0.0f && g.cornerDepth < g.length;
        if (!(bb.gussetTipWidth > 0.0f) || !g.valid) return g;
        const float t = 0.5f * bb.gussetTipWidth, W = g.halfWidth;
        const float cF2 = (eF - t) * (eF - t) - (W - t) * (W - t), cB2 = (eB - t) * (eB - t) - (W - t) * (W - t);
        g.tipHalf = t;
        g.cornerDepth = std::sqrt(std::max(0.0f, cF2));
        g.length = g.cornerDepth + std::sqrt(std::max(0.0f, cB2));
        g.valid = t < W && cF2 > 1e-6f && cB2 > 1e-6f;
        return g;
    }
    static constexpr float kMaxTipFraction = 0.5f;   // tip width bound: at most this fraction of the gusset width (2 W)

    // Gusset-width control (2026-11-12 experiment, BOXER_BRIEFS_IMPLEMENTATION_AND_VALIDATION.md section 9): the inseam cut
    // depth that gives the diamond gusset `width` (2 W). The crotch cut points Pc, and so the centre length, are unchanged; only
    // the inseam cut point Pi moves along the (unchanged) inseam, which moves both the panel cut edges and the gusset sides,
    // so every seam stays matched by construction. Returns NaN when no cut depth in the valid range gives the width.
    static float inseamCutForGussetWidth(BoxerBriefsBlock bb, float width) {
        bb.gussetTipWidth = 0.0f;
        const float lo0 = 0.01f, hi0 = bb.trouser.length - bb.trouser.riseDepth - 0.035f;
        auto w = [&](float cut) { bb.inseamCut = cut; const GussetShape s = gussetShape(bb); return s.valid ? 2.0f * s.halfWidth : -1.0f; };
        float lo = lo0, hi = hi0;
        if (!(hi > lo) || !(w(lo) <= width) || !(w(hi) >= width)) return std::numeric_limits<float>::quiet_NaN();
        for (int k = 0; k < 60; ++k) {
            const float mid = 0.5f * (lo + hi);
            if (w(mid) < width) lo = mid; else hi = mid;
        }
        return 0.5f * (lo + hi);
    }

    static std::vector<std::string> validate(const BoxerBriefsBlock& bb) {
        std::vector<std::string> out;
        const TrouserBlock& b = bb.trouser;
        if (b.upperFront.empty() || b.legFront.empty()) out.push_back("empty width profile");
        if (!(bb.frontCut > 0.005f) || !(bb.backCut > 0.005f) || !(bb.inseamCut > 0.005f)) out.push_back("non-positive gusset cut");
        for (bool front : {true, false})
            if ((front ? bb.frontCut : bb.backCut) >= 0.9f * crotchLength(b, front)) out.push_back(std::string(front ? "front" : "back") + " cut longer than the crotch curve");
        if (b.riseDepth + bb.inseamCut >= b.length - 0.03f) out.push_back("inseam cut reaches the hem");
        if (!(bb.gussetTipWidth >= 0.0f) || !std::isfinite(bb.gussetTipWidth)) out.push_back("negative or non-finite gusset tip width");
        else {
            BoxerBriefsBlock diamond = bb;
            diamond.gussetTipWidth = 0.0f;
            if (bb.gussetTipWidth > kMaxTipFraction * 2.0f * gussetShape(diamond).halfWidth) out.push_back("gusset tip width above half the gusset width");
            else if (bluntTips(bb) && bb.gussetTipWidth < 0.01f) out.push_back("gusset tip width below 1 cm (degenerate end seams)");
        }
        if (!gussetShape(bb).valid) out.push_back("gusset cannot be formed from the cut edges");
        if (!(bb.hemBandHeight > 0.0f)) out.push_back("non-positive hem band height");
        for (float e : {bb.centreFrontExtension, bb.centreBackExtension})
            if (!std::isfinite(e) || e < 0.0f || e > 0.06f) out.push_back("centre waist extension outside 0-6 cm");
        return out;
    }

    static Garment generate(const BoxerBriefsBlock& bb) {
        Garment g;
        g.id = GarmentId{2702};
        g.name = bb.name;
        g.panels.push_back(legPanel(bb, PanelId{TP::kFrontLeft}, "Front Left", true, false));
        g.panels.push_back(legPanel(bb, PanelId{TP::kFrontRight}, "Front Right", true, true));
        g.panels.push_back(legPanel(bb, PanelId{TP::kBackLeft}, "Back Left", false, true));
        g.panels.push_back(legPanel(bb, PanelId{TP::kBackRight}, "Back Right", false, false));
        g.panels.push_back(gusset(bb));
        g.panels.push_back(waistband(bb));
        g.panels.push_back(hemBand(bb, true));
        g.panels.push_back(hemBand(bb, false));
        uint64_t id = 1;
        auto seam = [&](uint64_t pa, uint64_t ea, uint64_t pb, uint64_t eb) {
            g.seams.push_back(Seam{SeamId{id++}, PanelId{pa}, EdgeId{ea}, PanelId{pb}, EdgeId{eb}});
        };
        seam(TP::kFrontLeft, TP::kCentre, TP::kFrontRight, TP::kCentre);   // centre front
        seam(TP::kFrontLeft, TP::kCrotch, TP::kFrontRight, TP::kCrotch);   // front crotch, down to the gusset tip
        seam(TP::kBackLeft, TP::kCentre, TP::kBackRight, TP::kCentre);     // centre back
        seam(TP::kBackLeft, TP::kCrotch, TP::kBackRight, TP::kCrotch);     // back crotch, down to the gusset tip
        seam(TP::kFrontLeft, TP::kInseam, TP::kBackLeft, TP::kInseam);     // inseams from the gusset corners
        seam(TP::kFrontRight, TP::kInseam, TP::kBackRight, TP::kInseam);
        seam(TP::kFrontLeft, TP::kOutseam, TP::kBackLeft, TP::kOutseam);
        seam(TP::kFrontRight, TP::kOutseam, TP::kBackRight, TP::kOutseam);
        seam(kGusset, kGusFrontLeft, TP::kFrontLeft, kGussetEdge);
        seam(kGusset, kGusBackLeft, TP::kBackLeft, kGussetEdge);
        seam(kGusset, kGusBackRight, TP::kBackRight, kGussetEdge);
        seam(kGusset, kGusFrontRight, TP::kFrontRight, kGussetEdge);
        if (bluntTips(bb)) {   // the blunt ends: each half sewn to one panel's short cut piece; the crotch seams end at their middles
            seam(kGusset, kGusFrontEndLeft, TP::kFrontLeft, kGussetEnd);
            seam(kGusset, kGusBackEndLeft, TP::kBackLeft, kGussetEnd);
            seam(kGusset, kGusBackEndRight, TP::kBackRight, kGussetEnd);
            seam(kGusset, kGusFrontEndRight, TP::kFrontRight, kGussetEnd);
        }
        seam(TP::kFrontLeft, TP::kWaist, TP::kWaistband, TP::kBandFrontLeft);
        seam(TP::kBackLeft, TP::kWaist, TP::kWaistband, TP::kBandBackLeft);
        seam(TP::kBackRight, TP::kWaist, TP::kWaistband, TP::kBandBackRight);
        seam(TP::kFrontRight, TP::kWaist, TP::kWaistband, TP::kBandFrontRight);
        seam(TP::kWaistband, TP::kBandEndA, TP::kWaistband, TP::kBandEndB);   // closure at centre front
        for (bool left : {true, false}) {
            const uint64_t band = left ? kHemBandLeft : kHemBandRight;
            seam(band, kHemBandFront, left ? TP::kFrontLeft : TP::kFrontRight, TP::kHem);
            seam(band, kHemBandBack, left ? TP::kBackLeft : TP::kBackRight, TP::kHem);
            seam(band, kHemBandEndA, band, kHemBandEndB);   // closure at the outseam
        }
        return g;
    }

    static std::shared_ptr<Curve2D> makeCurve(const std::vector<Vec2>& c) {
        if (c.size() == 2) return std::make_shared<LineSegment2D>(c[0], c[1]);
        return std::make_shared<PolylineCurve2D>(c);
    }

    // As TrouserPatternGenerator's leg panel (same frame, same counter-clockwise order, right panels mirrored), with the
    // crotch corner replaced by the gusset edge.
    static Panel legPanel(const BoxerBriefsBlock& bb, PanelId id, const std::string& name, bool front, bool mirror) {
        const TrouserBlock& b = bb.trouser;
        const float h = front ? b.crotchCurveHeightFront : b.crotchCurveHeightBack;
        const float dA = b.riseDepth - h;
        std::vector<std::pair<uint64_t, std::vector<Vec2>>> edges;
        const float raise = bb.waistRaise(front);
        edges.push_back({TP::kWaist, {Vec2(0.0f, 0.0f), Vec2(-b.upperWidth(front, 0.0f), raise)}});
        {
            std::vector<Vec2> c;
            if (raise > 0.0f) c.push_back(Vec2(-b.upperWidth(front, 0.0f), raise));
            for (float d = 0.0f; d < dA - 1e-5f; d += b.sampleStep) c.push_back(Vec2(-b.upperWidth(front, d), -d));
            c.push_back(Vec2(-b.upperWidth(front, dA), -dA));
            edges.push_back({TP::kCentre, c});
        }
        const Vec2 pc = crotchCutPoint(bb, front), pi = inseamCutPoint(bb, front);
        edges.push_back({TP::kCrotch, crotchPoints(b, front, front ? bb.frontCut : bb.backCut)});
        if (bluntTips(bb)) {
            const Vec2 pt = tipCutPoint(bb, front);
            edges.push_back({kGussetEnd, {pc, pt}});
            edges.push_back({kGussetEdge, {pt, pi}});
        } else {
            edges.push_back({kGussetEdge, {pc, pi}});
        }
        {
            std::vector<Vec2> c{pi};
            const float d0 = b.riseDepth + bb.inseamCut;
            const int n = std::max(1, static_cast<int>(std::ceil((b.length - d0) / b.sampleStep - 1e-4f)));
            for (int k = 1; k <= n; ++k) {
                const float d = d0 + (b.length - d0) * static_cast<float>(k) / n;
                c.push_back(Vec2(-b.legWidth(front, d), -d));
            }
            edges.push_back({TP::kInseam, c});
        }
        edges.push_back({TP::kHem, {Vec2(-b.legWidth(front, b.length), -b.length), Vec2(0.0f, -b.length)}});
        edges.push_back({TP::kOutseam, {Vec2(0.0f, -b.length), Vec2(0.0f, 0.0f)}});

        Panel panel;
        panel.id = id;
        panel.name = name;
        auto label = [&](uint64_t e) -> std::string {
            switch (e) {
                case TP::kWaist: return "Waist"; case TP::kCentre: return front ? "Centre Front" : "Centre Back";
                case TP::kCrotch: return front ? "Front Crotch" : "Back Crotch"; case kGussetEdge: return front ? "Front Gusset Seam" : "Back Gusset Seam";
                case kGussetEnd: return front ? "Front Gusset End Seam" : "Back Gusset End Seam";
                case TP::kInseam: return "Inseam"; case TP::kHem: return "Hem"; default: return "Outseam";
            }
        };
        auto type = [&](uint64_t e) {
            switch (e) { case TP::kHem: return EdgeType::HEM; case TP::kInseam: case TP::kOutseam: return EdgeType::SIDE; default: return EdgeType::GENERIC; }
        };
        if (mirror) {
            for (auto it = edges.rbegin(); it != edges.rend(); ++it) {
                std::vector<Vec2> c(it->second.rbegin(), it->second.rend());
                for (auto& q : c) q.x = -q.x;
                panel.semanticEdges.push_back(Edge{EdgeId{it->first}, label(it->first), type(it->first), makeCurve(c)});
            }
        } else {
            for (auto& [e, c] : edges) panel.semanticEdges.push_back(Edge{EdgeId{e}, label(e), type(e), makeCurve(c)});
        }
        panel.updateBoundaryFromEdges();
        return panel;
    }

    // Gusset diamond, pattern +x = the wearer's left: F = (0, 0), L = (w, -c), B = (0, -length), R = (-w, -c). Counter-clockwise.
    static Panel gusset(const BoxerBriefsBlock& bb) {
        const GussetShape s = gussetShape(bb);
        const Vec2 F(0.0f, 0.0f), R(-s.halfWidth, -s.cornerDepth), B(0.0f, -s.length), L(s.halfWidth, -s.cornerDepth);
        Panel panel;
        panel.id = PanelId{kGusset};
        panel.name = "Gusset";
        auto add = [&](uint64_t e, const char* n, Vec2 a, Vec2 c) {
            panel.semanticEdges.push_back(Edge{EdgeId{e}, n, EdgeType::GENERIC, std::make_shared<LineSegment2D>(a, c)});
        };
        if (s.tipHalf > 0.0f) {   // hexagon with blunt ends; each end split at its middle, where the crotch seam meets it
            const float t = s.tipHalf;
            const Vec2 FRt(-t, 0.0f), BRt(-t, -s.length), BLt(t, -s.length), FLt(t, 0.0f);
            add(kGusFrontEndRight, "Gusset Front End Right", F, FRt);
            add(kGusFrontRight, "Gusset Front Right", FRt, R);
            add(kGusBackRight, "Gusset Back Right", R, BRt);
            add(kGusBackEndRight, "Gusset Back End Right", BRt, B);
            add(kGusBackEndLeft, "Gusset Back End Left", B, BLt);
            add(kGusBackLeft, "Gusset Back Left", BLt, L);
            add(kGusFrontLeft, "Gusset Front Left", L, FLt);
            add(kGusFrontEndLeft, "Gusset Front End Left", FLt, F);
            panel.updateBoundaryFromEdges();
            return panel;
        }
        add(kGusFrontRight, "Gusset Front Right", F, R);
        add(kGusBackRight, "Gusset Back Right", R, B);
        add(kGusBackLeft, "Gusset Back Left", B, L);
        add(kGusFrontLeft, "Gusset Front Left", L, F);
        panel.updateBoundaryFromEdges();
        return panel;
    }

    // The trouser block's waistband (TrouserPatternGenerator): four lower segments, ends sewn together at centre front.
    static Panel waistband(const BoxerBriefsBlock& bb) {
        const TrouserBlock& b = bb.trouser;
        const float fl = bb.waistEdgeLength(true), bl = bb.waistEdgeLength(false);
        const float x1 = fl, x2 = fl + bl, x3 = fl + 2.0f * bl, x4 = 2.0f * (fl + bl), hb = b.waistbandHeight;
        Panel panel;
        panel.id = PanelId{TP::kWaistband};
        panel.name = "Waistband";
        auto add = [&](uint64_t e, const char* n, Vec2 a, Vec2 c) {
            panel.semanticEdges.push_back(Edge{EdgeId{e}, n, EdgeType::GENERIC, std::make_shared<LineSegment2D>(a, c)});
        };
        add(TP::kBandFrontLeft, "Band Front Left", Vec2(0, 0), Vec2(x1, 0));
        add(TP::kBandBackLeft, "Band Back Left", Vec2(x1, 0), Vec2(x2, 0));
        add(TP::kBandBackRight, "Band Back Right", Vec2(x2, 0), Vec2(x3, 0));
        add(TP::kBandFrontRight, "Band Front Right", Vec2(x3, 0), Vec2(x4, 0));
        add(TP::kBandEndB, "Band End B", Vec2(x4, 0), Vec2(x4, hb));
        add(TP::kBandTop, "Waistband Top", Vec2(x4, hb), Vec2(0, hb));
        add(TP::kBandEndA, "Band End A", Vec2(0, hb), Vec2(0, 0));
        panel.updateBoundaryFromEdges();
        return panel;
    }

    // Hem band: lower edge = front hem (outseam -> inseam) then back hem (inseam -> outseam); the upper edge is the free leg
    // opening; the ends meet at the outseam.
    static Panel hemBand(const BoxerBriefsBlock& bb, bool left) {
        const float wf = bb.trouser.legWidth(true, bb.trouser.length), wb = bb.trouser.legWidth(false, bb.trouser.length), h = bb.hemBandHeight;
        const std::string side = left ? "Left" : "Right";
        Panel panel;
        panel.id = PanelId{left ? kHemBandLeft : kHemBandRight};
        panel.name = "Hem Band " + side;
        auto add = [&](uint64_t e, const std::string& n, Vec2 a, Vec2 c) {
            panel.semanticEdges.push_back(Edge{EdgeId{e}, n, EdgeType::GENERIC, std::make_shared<LineSegment2D>(a, c)});
        };
        add(kHemBandFront, "Hem Band " + side + " Front", Vec2(0, 0), Vec2(wf, 0));
        add(kHemBandBack, "Hem Band " + side + " Back", Vec2(wf, 0), Vec2(wf + wb, 0));
        add(kHemBandEndB, "Hem Band " + side + " End B", Vec2(wf + wb, 0), Vec2(wf + wb, h));
        add(kHemBandEdge, "Hem Band " + side + " Edge", Vec2(wf + wb, h), Vec2(0, h));
        add(kHemBandEndA, "Hem Band " + side + " End A", Vec2(0, h), Vec2(0, 0));
        panel.updateBoundaryFromEdges();
        return panel;
    }
};

} // namespace clo3d
