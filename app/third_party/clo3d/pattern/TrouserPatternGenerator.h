#pragma once
// Generic five-panel trouser construction shared by jeans and shorts: front-left, front-right, back-left,
// back-right leg panels and one waistband, joined by 13 seams.
//
// Each leg panel is described in its own pattern frame (metres): the outseam is the straight line x = 0 from the
// waist (y = 0) to the hem (y = -length); the inner boundary lies at x = -width(depth):
//   waist (0,0) -> (-upper(0),0); centre seam ("CF"/"CB") down the upper width profile to the crotch-curve start at
//   depth riseDepth - crotchCurveHeight; crotch curve (cubic Bezier, vertical at the top, horizontal at the crotch point)
//   to (-leg(riseDepth), -riseDepth); inseam down the leg width profile; hem; outseam back up (CCW).
// Back panels may rise at centre back: their waist edge slopes from the side seam (0,0) up to (-upper(0), raise) and
// the centre-back seam starts there (a vertical segment of the raise height, then the width profile).
// Right panels are mirror images (x -> -x, edge order reversed so they stay CCW).
//
// Seam-length compatibility by construction: outseams are straight lines of equal length; front and back inseams
// have the same length when back and front leg widths are C/2 +- k/2 with slowly varying C and k (checked in tests,
// < 1 mm); centre seams and crotch curves are mirror pairs; the waistband's four lower segments equal the four waist
// edges.
//
// Waistband: a rectangle whose lower edge is split into four segments (front-left, back-left, back-right, front-right
// in order around the body starting at centre front); its two short ends are sewn together at centre front (fly).
//
// A simplified block from body measurements: no yokes, darts, pocket bags, fly extension or seam allowance in the
// simulated topology (pockets, fly and topstitching are render-only details, see GarmentDetails.h).
#include "../garment/Garment.h"
#include "../geometry/Curve2D.h"
#include <memory>

namespace clo3d {

struct TrouserBlock {
    std::string name = "Trousers";
    float length = 1.0f;              // waist to hem along the outseam
    float riseDepth = 0.25f;          // waist to crotch point
    float crotchCurveHeightFront = 0.08f, crotchCurveHeightBack = 0.10f;
    float waistbandHeight = 0.04f;
    float centreBackRaise = 0.0f;     // back waist rises linearly from the side seam to this height at centre back
    float sampleStep = 0.02f;         // depth step of the width profiles
    // Width profiles sampled every sampleStep from depth 0 (upper: to riseDepth; leg: from riseDepth to length).
    std::vector<float> upperFront, upperBack, legFront, legBack;

    static float sample(const std::vector<float>& v, float step, float d0, float d) {
        if (v.empty()) return 0.0f;
        const float f = std::clamp((d - d0) / step, 0.0f, static_cast<float>(v.size() - 1));
        const size_t i = std::min(static_cast<size_t>(f), v.size() - 1), j = std::min(i + 1, v.size() - 1);
        return v[i] + (v[j] - v[i]) * (f - static_cast<float>(i));
    }
    float upperWidth(bool front, float d) const { return sample(front ? upperFront : upperBack, sampleStep, 0.0f, d); }
    float legWidth(bool front, float d) const { return sample(front ? legFront : legBack, sampleStep, riseDepth, d); }
    // Horizontal waist girth (side to side across front and back, ignoring the centre-back raise).
    float waistGirth() const { return 2.0f * (upperWidth(true, 0.0f) + upperWidth(false, 0.0f)); }
    // Length of one panel's waist edge (the back one slopes up to the centre-back raise).
    float waistEdgeLength(bool front) const {
        const float w = upperWidth(front, 0.0f);
        return front ? w : std::sqrt(w * w + centreBackRaise * centreBackRaise);
    }
};

class TrouserPatternGenerator {
public:
    enum EdgeIds : uint64_t {
        kWaist = 401, kCentre, kCrotch, kInseam, kHem, kOutseam,
        kBandFrontLeft = 451, kBandBackLeft, kBandBackRight, kBandFrontRight, kBandEndB, kBandTop, kBandEndA
    };
    enum PanelIds : uint64_t { kFrontLeft = 1, kFrontRight, kBackLeft, kBackRight, kWaistband };

    static Garment generate(const TrouserBlock& b) {
        Garment g;
        g.id = GarmentId{2401};
        g.name = b.name;
        g.panels.push_back(legPanel(b, PanelId{kFrontLeft}, "Front Left", true, false));
        g.panels.push_back(legPanel(b, PanelId{kFrontRight}, "Front Right", true, true));
        g.panels.push_back(legPanel(b, PanelId{kBackLeft}, "Back Left", false, true));
        g.panels.push_back(legPanel(b, PanelId{kBackRight}, "Back Right", false, false));
        g.panels.push_back(waistband(b));
        uint64_t id = 1;
        auto seam = [&](uint64_t pa, uint64_t ea, uint64_t pb, uint64_t eb) {
            g.seams.push_back(Seam{SeamId{id++}, PanelId{pa}, EdgeId{ea}, PanelId{pb}, EdgeId{eb}});
        };
        seam(kFrontLeft, kCentre, kFrontRight, kCentre);     // centre front
        seam(kFrontLeft, kCrotch, kFrontRight, kCrotch);     // front crotch
        seam(kBackLeft, kCentre, kBackRight, kCentre);       // centre back
        seam(kBackLeft, kCrotch, kBackRight, kCrotch);       // back crotch
        seam(kFrontLeft, kInseam, kBackLeft, kInseam);
        seam(kFrontRight, kInseam, kBackRight, kInseam);
        seam(kFrontLeft, kOutseam, kBackLeft, kOutseam);
        seam(kFrontRight, kOutseam, kBackRight, kOutseam);
        seam(kFrontLeft, kWaist, kWaistband, kBandFrontLeft);
        seam(kBackLeft, kWaist, kWaistband, kBandBackLeft);
        seam(kBackRight, kWaist, kWaistband, kBandBackRight);
        seam(kFrontRight, kWaist, kWaistband, kBandFrontRight);
        seam(kWaistband, kBandEndA, kWaistband, kBandEndB);  // centre-front closure (fly)
        return g;
    }

    // Pattern-space inner-boundary width at depth d (CF/CB above the crotch curve, crotch curve, inseam below).
    static float innerWidth(const TrouserBlock& b, bool front, float d) {
        const float h = front ? b.crotchCurveHeightFront : b.crotchCurveHeightBack;
        const float dA = b.riseDepth - h;
        if (d <= dA) return b.upperWidth(front, d);   // includes the centre-back raise (d < 0)
        if (d >= b.riseDepth) return b.legWidth(front, d);
        // Exact crotch curve: its y is monotonic in t, so bisect for the parameter at depth d.
        const BezierCubic2D bz = crotchCurve(b, front);
        float lo = 0.0f, hi = 1.0f;
        for (int k = 0; k < 40; ++k) {
            const float mid = 0.5f * (lo + hi);
            if (-bz.evaluate(mid).y < d) lo = mid; else hi = mid;
        }
        return -bz.evaluate(0.5f * (lo + hi)).x;
    }

    // Crotch curve of the LEFT panel: vertical tangent where it leaves the centre seam, horizontal at the crotch point.
    static BezierCubic2D crotchCurve(const TrouserBlock& b, bool front) {
        const float h = front ? b.crotchCurveHeightFront : b.crotchCurveHeightBack;
        const float dA = b.riseDepth - h;
        const Vec2 a(-b.upperWidth(front, dA), -dA), p(-b.legWidth(front, b.riseDepth), -b.riseDepth);
        return BezierCubic2D(a, Vec2(a.x, a.y - 0.55f * h), Vec2(p.x + 0.45f * (a.x - p.x), p.y), p);
    }

private:
    static Panel legPanel(const TrouserBlock& b, PanelId id, const std::string& name, bool front, bool mirror) {
        const float h = front ? b.crotchCurveHeightFront : b.crotchCurveHeightBack;
        const float dA = b.riseDepth - h;
        // Edge point lists for the LEFT panel, CCW.
        std::vector<std::pair<uint64_t, std::vector<Vec2>>> edges;
        const char* centreName = front ? "Centre Front" : "Centre Back";
        const float raise = front ? 0.0f : b.centreBackRaise;
        edges.push_back({kWaist, {Vec2(0.0f, 0.0f), Vec2(-b.upperWidth(front, 0.0f), raise)}});
        {
            std::vector<Vec2> c;
            if (raise > 0.0f) c.push_back(Vec2(-b.upperWidth(front, 0.0f), raise));
            for (float d = 0.0f; d < dA - 1e-5f; d += b.sampleStep) c.push_back(Vec2(-b.upperWidth(front, d), -d));
            c.push_back(Vec2(-b.upperWidth(front, dA), -dA));
            edges.push_back({kCentre, c});
        }
        {
            const BezierCubic2D bz = crotchCurve(b, front);
            std::vector<Vec2> c;
            for (int k = 0; k <= 16; ++k) c.push_back(bz.evaluate(static_cast<float>(k) / 16.0f));
            edges.push_back({kCrotch, c});
        }
        {
            std::vector<Vec2> c;
            for (float d = b.riseDepth; d < b.length - 1e-5f; d += b.sampleStep) c.push_back(Vec2(-b.legWidth(front, d), -d));
            c.push_back(Vec2(-b.legWidth(front, b.length), -b.length));
            edges.push_back({kInseam, c});
        }
        edges.push_back({kHem, {Vec2(-b.legWidth(front, b.length), -b.length), Vec2(0.0f, -b.length)}});
        edges.push_back({kOutseam, {Vec2(0.0f, -b.length), Vec2(0.0f, 0.0f)}});

        Panel panel;
        panel.id = id;
        panel.name = name;
        auto label = [&](uint64_t e) -> std::string {
            switch (e) {
                case kWaist: return "Waist"; case kCentre: return centreName; case kCrotch: return front ? "Front Crotch" : "Back Crotch";
                case kInseam: return "Inseam"; case kHem: return "Hem"; default: return "Outseam";
            }
        };
        auto type = [&](uint64_t e) {
            switch (e) { case kHem: return EdgeType::HEM; case kInseam: case kOutseam: return EdgeType::SIDE; default: return EdgeType::GENERIC; }
        };
        if (mirror) {
            // Mirror x and reverse traversal so the outline stays counter-clockwise.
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

    static std::shared_ptr<Curve2D> makeCurve(const std::vector<Vec2>& c) {
        if (c.size() == 2) return std::make_shared<LineSegment2D>(c[0], c[1]);
        return std::make_shared<PolylineCurve2D>(c);
    }

    static Panel waistband(const TrouserBlock& b) {
        const float fl = b.waistEdgeLength(true), bl = b.waistEdgeLength(false);
        const float x1 = fl, x2 = fl + bl, x3 = fl + 2.0f * bl, x4 = 2.0f * (fl + bl), hb = b.waistbandHeight;
        Panel panel;
        panel.id = PanelId{kWaistband};
        panel.name = "Waistband";
        auto add = [&](uint64_t e, const char* n, EdgeType t, Vec2 a, Vec2 c) {
            panel.semanticEdges.push_back(Edge{EdgeId{e}, n, t, std::make_shared<LineSegment2D>(a, c)});
        };
        add(kBandFrontLeft, "Band Front Left", EdgeType::GENERIC, Vec2(0, 0), Vec2(x1, 0));
        add(kBandBackLeft, "Band Back Left", EdgeType::GENERIC, Vec2(x1, 0), Vec2(x2, 0));
        add(kBandBackRight, "Band Back Right", EdgeType::GENERIC, Vec2(x2, 0), Vec2(x3, 0));
        add(kBandFrontRight, "Band Front Right", EdgeType::GENERIC, Vec2(x3, 0), Vec2(x4, 0));
        add(kBandEndB, "Band End B", EdgeType::GENERIC, Vec2(x4, 0), Vec2(x4, hb));
        add(kBandTop, "Waistband Top", EdgeType::GENERIC, Vec2(x4, hb), Vec2(0, hb));
        add(kBandEndA, "Band End A", EdgeType::GENERIC, Vec2(0, hb), Vec2(0, 0));
        panel.updateBoundaryFromEdges();
        return panel;
    }
};

} // namespace clo3d
