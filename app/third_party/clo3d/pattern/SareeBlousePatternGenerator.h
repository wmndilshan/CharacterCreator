#pragma once
// Saree blouse: a fitted, waist-length bodice in four construction styles (SAREE_BLOUSE_PATTERN_DESIGN.md).
//
//   Classic short sleeve  front + back (each half) waist darts, short set-in sleeves
//   Elbow sleeve          as classic, elbow-length sleeves with more upper-arm ease
//   Sleeveless            no sleeves: narrower shoulder, raised armhole, armhole edges are finished free edges
//   Princess seam         front split into a centre-front panel and two side fronts by curved armhole-to-hem
//                         princess seams (the shaping that darts give the other styles); back darts; the sleeve
//                         cap front is split where the front armscye is split
//
// Every style has a closure: back (centre back split into back left / back right, "Back Edge" seam kept only at
// the hook positions) or front (centre front split, "Front Edge" seam at the hooks). Front neckline round, U or V;
// back neckline round, U or deep U.
//
// Pattern frame as the set-in tee: metres, x = wearer's left, y = height. Every panel is built from its LEFT HALF
// outline (CF/CB at x = 0); the right half is its mirror image with reversed traversal, and a full (unsplit) panel
// joins both halves, so all panels are counter-clockwise. Seam-length compatibility by construction: dart legs and
// princess seams are mirror pairs about their centre lines; front and back halves share the side seam, shoulder
// and armscye curves; sleeve caps are solved with cap ease against the armscye (tested).
//
// A simplified block derived from body measurements; not a professionally graded or validated pattern.
#include "SetInSleeveTeePatternGenerator.h"

namespace clo3d {

enum class SareeBlouseStyle { ClassicShortSleeve = 0, ElbowSleeve = 1, Sleeveless = 2, PrincessSeam = 3 };
enum class BlouseClosure { Back = 0, Front = 1 };
enum class FrontNeckline { Round = 0, U = 1, V = 2 };
enum class BackNeckline { Round = 0, U = 1, DeepU = 2 };

inline const char* sareeBlouseStyleName(SareeBlouseStyle s) {
    switch (s) {
        case SareeBlouseStyle::ClassicShortSleeve: return "Classic short sleeve";
        case SareeBlouseStyle::ElbowSleeve: return "Elbow sleeve";
        case SareeBlouseStyle::Sleeveless: return "Sleeveless";
        case SareeBlouseStyle::PrincessSeam: return "Princess seam";
    }
    return "?";
}

struct SareeBlouseParameters {
    SareeBlouseStyle style = SareeBlouseStyle::ClassicShortSleeve;
    BlouseClosure closure = BlouseClosure::Back;
    FrontNeckline frontNeck = FrontNeckline::U;
    BackNeckline backNeck = BackNeckline::U;
    SetInSleeveTeeParameters base;   // neck, shoulder, armpit, sleeve; base.hemY = blouse hem, base.hemX unused
    float waistX = 0.24f;            // half-width at the hem (waist) after suppression
    float frontNeckDepth = 0.12f, backNeckDepth = 0.12f;
    float suppression = 0.02f;       // dart width / princess suppression at the hem (each half, front and back)
    float frontDartX = 0.09f, backDartX = 0.085f;
    float frontDartLength = 0.13f, backDartLength = 0.12f;
    float princessHemX = 0.10f;      // princess seam centre at the hem
    float princessArmscyeT = 0.45f;  // princess seam meets the armscye at this curve parameter (from the armpit)
    int hooks = 5;

    bool sleeves() const { return style != SareeBlouseStyle::Sleeveless; }
    bool princess() const { return style == SareeBlouseStyle::PrincessSeam; }
    bool frontDarts() const { return !princess(); }
};

class SareeBlousePatternGenerator {
public:
    // Edge ids of a LEFT half; the right half uses id + kRight.
    enum EdgeIds : uint64_t {
        kHemInner = 1, kDartA, kDartB, kHemOuter, kSide, kArmscye, kArmscyeLower, kArmscyeUpper, kShoulder, kNeck,
        kOpening, kPrincess, kHemCF, kHemSide,
        kRight = 100,
        kSleeveHem = 201, kUnderarmB, kCapFront, kCapFrontLower, kCapFrontUpper, kCapBack, kUnderarmA
    };

    struct Result {
        Garment garment;
        float capHeight = 0.0f;
        uint32_t openingSeam = 0;        // index in garment.seams of the closure seam
        std::vector<size_t> frontPanels, backPanels, sleevePanels;   // indices into garment.panels
        int leftSleeve = -1, rightSleeve = -1;
    };

    static Result generate(const SareeBlouseParameters& p) {
        Result r;
        Garment& g = r.garment;
        g.id = GarmentId{2601};
        g.name = std::string("Saree Blouse (") + sareeBlouseStyleName(p.style) + ")";
        const bool backOpen = p.closure == BlouseClosure::Back;
        uint64_t nextPanel = 1;
        auto addPanel = [&](Panel panel, std::vector<size_t>& group) {
            panel.id = PanelId{nextPanel++};
            panel.updateBoundaryFromEdges();
            group.push_back(g.panels.size());
            g.panels.push_back(std::move(panel));
            return g.panels.size() - 1;
        };

        // ---- fronts ----
        size_t frontL = 0, frontR = 0, cf = 0, sideL = 0, sideR = 0;
        if (p.princess()) {
            const auto cfHalf = frontCFHalf(p), sideHalf = frontSideHalf(p);
            if (backOpen) cf = addPanel(full(cfHalf, "Centre Front"), r.frontPanels);
            else { frontL = addPanel(half(cfHalf, "Centre Front Left", true, false, false), r.frontPanels);
                   frontR = addPanel(half(cfHalf, "Centre Front Right", true, true, false), r.frontPanels); }
            sideL = addPanel(half(sideHalf, "Side Front Left", false, false, false), r.frontPanels);
            sideR = addPanel(half(sideHalf, "Side Front Right", false, true, false), r.frontPanels);
        } else {
            const auto fh = bodiceHalf(p, true);
            if (backOpen) frontL = frontR = addPanel(full(fh, "Front"), r.frontPanels);
            else { frontL = addPanel(half(fh, "Front Left", true, false, false), r.frontPanels);
                   frontR = addPanel(half(fh, "Front Right", true, true, false), r.frontPanels); }
        }
        // ---- backs ----
        size_t backL = 0, backR = 0;
        const auto bh = bodiceHalf(p, false);
        if (backOpen) { backL = addPanel(half(bh, "Back Left", true, false, true), r.backPanels);
                        backR = addPanel(half(bh, "Back Right", true, true, true), r.backPanels); }
        else backL = backR = addPanel(full(bh, "Back"), r.backPanels);
        // ---- sleeves ----
        if (p.sleeves()) {
            const float armscyeLength = SetInSleeveTeePatternGenerator::armscye(p.base, 1.0f)->length();
            r.capHeight = SetInSleeveTeePatternGenerator::solveCapHeight(0.5f * p.base.sleeveWidth, armscyeLength * (1.0f + p.base.capEase));
            const float splitFraction = p.princess() ? armscyeLowerFraction(p) : -1.0f;
            r.leftSleeve = static_cast<int>(addPanel(sleeve(p, r.capHeight, 1.0f, splitFraction, "Left Sleeve"), r.sleevePanels));
            r.rightSleeve = static_cast<int>(addPanel(sleeve(p, r.capHeight, -1.0f, splitFraction, "Right Sleeve"), r.sleevePanels));
        }

        // ---- seams ----
        uint64_t id = 1;
        auto pid = [&](size_t i) { return g.panels[i].id.value; };
        auto seam = [&](size_t pa, uint64_t ea, size_t pb, uint64_t eb) {
            g.seams.push_back(Seam{SeamId{id++}, PanelId{pid(pa)}, EdgeId{ea}, PanelId{pid(pb)}, EdgeId{eb}});
        };
        // Edge ids on full panels: left half ids, right half ids + kRight. On split halves both halves use left ids.
        const bool frontFull = backOpen, backFull = !backOpen;
        auto fid = [&](uint64_t e, bool right, bool fullPanel) { return right && fullPanel ? e + kRight : e; };
        // Upper front pieces (shoulder, neckline, armscye top) and side pieces.
        const size_t upL = p.princess() ? (backOpen ? cf : frontL) : frontL, upR = p.princess() ? (backOpen ? cf : frontR) : frontR;
        const size_t lowL = p.princess() ? sideL : frontL, lowR = p.princess() ? sideR : frontR;
        const bool upFull = frontFull, lowFull = p.princess() ? false : frontFull;
        // shoulders
        seam(upL, fid(kShoulder, false, upFull), backL, fid(kShoulder, false, backFull));
        seam(upR, fid(kShoulder, true, upFull), backR, fid(kShoulder, true, backFull));
        // sides
        seam(lowL, fid(kSide, false, lowFull), backL, fid(kSide, false, backFull));
        seam(lowR, fid(kSide, true, lowFull), backR, fid(kSide, true, backFull));
        // princess seams
        if (p.princess()) {
            seam(upL, fid(kPrincess, false, upFull), sideL, kPrincess);
            seam(upR, fid(kPrincess, true, upFull), sideR, kPrincess);
        }
        // armscyes / caps
        if (p.sleeves()) {
            const size_t sl = static_cast<size_t>(r.leftSleeve), sr = static_cast<size_t>(r.rightSleeve);
            if (p.princess()) {
                seam(sideL, kArmscyeLower, sl, kCapFrontLower); seam(upL, fid(kArmscyeUpper, false, upFull), sl, kCapFrontUpper);
                seam(sideR, kArmscyeLower, sr, kCapFrontLower); seam(upR, fid(kArmscyeUpper, true, upFull), sr, kCapFrontUpper);
            } else {
                seam(lowL, fid(kArmscye, false, lowFull), sl, kCapFront);
                seam(lowR, fid(kArmscye, true, lowFull), sr, kCapFront);
            }
            seam(backL, fid(kArmscye, false, backFull), sl, kCapBack);
            seam(backR, fid(kArmscye, true, backFull), sr, kCapBack);
            seam(sl, kUnderarmA, sl, kUnderarmB);
            seam(sr, kUnderarmA, sr, kUnderarmB);
        }
        // darts
        if (p.frontDarts()) {
            seam(frontL, fid(kDartA, false, frontFull), frontL, fid(kDartB, false, frontFull));
            seam(frontR, fid(kDartA, true, frontFull), frontR, fid(kDartB, true, frontFull));
        }
        seam(backL, fid(kDartA, false, backFull), backL, fid(kDartB, false, backFull));
        seam(backR, fid(kDartA, true, backFull), backR, fid(kDartB, true, backFull));
        // closure (hooks only; filtered after meshing)
        r.openingSeam = static_cast<uint32_t>(g.seams.size());
        if (backOpen) seam(backL, kOpening, backR, kOpening);
        else if (p.princess()) seam(frontL, kOpening, frontR, kOpening);
        else seam(frontL, kOpening, frontR, kOpening);
        return r;
    }

    // ---- geometry helpers (public for tests) ----
    struct EdgeSpec { uint64_t id; std::string name; EdgeType type; std::vector<Vec2> pts; };
    using Half = std::vector<EdgeSpec>;   // left half, CCW from (0, hem) to (0, neck) (closing edge excluded)

    static std::vector<Vec2> sample(const Curve2D& c, int n) {
        std::vector<Vec2> v;
        for (int k = 0; k <= n; ++k) v.push_back(c.evaluate(static_cast<float>(k) / n));
        return v;
    }
    static BezierCubic2D armscyeCurve(const SetInSleeveTeeParameters& b) {
        const auto c = SetInSleeveTeePatternGenerator::armscye(b, 1.0f);
        return *static_cast<const BezierCubic2D*>(c.get());
    }
    // de Casteljau split of a cubic at t.
    static std::pair<BezierCubic2D, BezierCubic2D> split(const BezierCubic2D& c, float t) {
        const Vec2 a = c.p0 + (c.p1 - c.p0) * t, b = c.p1 + (c.p2 - c.p1) * t, d = c.p2 + (c.p3 - c.p2) * t;
        const Vec2 ab = a + (b - a) * t, bd = b + (d - b) * t, m = ab + (bd - ab) * t;
        return {BezierCubic2D(c.p0, a, ab, m), BezierCubic2D(m, bd, d, c.p3)};
    }
    static float armscyeLowerFraction(const SareeBlouseParameters& p) {
        const BezierCubic2D a = armscyeCurve(p.base);
        return split(a, p.princessArmscyeT).first.length() / a.length();
    }

    // Neckline half from the neck point (neckHalfWidth, neckBaseY) to centre (0, neckBaseY - depth).
    static std::vector<Vec2> necklineHalf(const SareeBlouseParameters& p, bool front) {
        const SetInSleeveTeeParameters& b = p.base;
        const float d = front ? p.frontNeckDepth : p.backNeckDepth;
        const Vec2 a(b.neckHalfWidth, b.neckBaseY), z(0.0f, b.neckBaseY - d);
        if (front && p.frontNeck == FrontNeckline::V) return {a, z};
        const bool deep = front ? p.frontNeck == FrontNeckline::U : p.backNeck != BackNeckline::Round;
        // Round: shallow curve leaving the neck point sideways; U: drops steeply first, flat at the centre.
        const BezierCubic2D c = deep ? BezierCubic2D(a, Vec2(a.x, a.y - 0.75f * d), Vec2(0.45f * a.x, z.y), z)
                                     : BezierCubic2D(a, Vec2(0.75f * a.x, a.y - 0.35f * d), Vec2(0.40f * a.x, z.y), z);
        return sample(c, 14);
    }

    // Bodice left half (front or back): hem with a waist dart, side, armscye, shoulder, neckline.
    static Half bodiceHalf(const SareeBlouseParameters& p, bool front) {
        const SetInSleeveTeeParameters& b = p.base;
        const float hem = b.hemY, s = p.suppression;
        const bool dart = front ? p.frontDarts() : true;
        const float dx = front ? p.frontDartX : p.backDartX, dl = front ? p.frontDartLength : p.backDartLength;
        const float wh = p.waistX + (dart ? s : 0.0f);   // hem half-width before the dart is closed
        Half h;
        if (dart) {
            h.push_back({kHemInner, "Hem", EdgeType::HEM, {Vec2(0.0f, hem), Vec2(dx - 0.5f * s, hem)}});
            h.push_back({kDartA, "Dart", EdgeType::GENERIC, {Vec2(dx - 0.5f * s, hem), Vec2(dx, hem + dl)}});
            h.push_back({kDartB, "Dart", EdgeType::GENERIC, {Vec2(dx, hem + dl), Vec2(dx + 0.5f * s, hem)}});
            h.push_back({kHemOuter, "Hem", EdgeType::HEM, {Vec2(dx + 0.5f * s, hem), Vec2(wh, hem)}});
        } else {
            h.push_back({kHemInner, "Hem", EdgeType::HEM, {Vec2(0.0f, hem), Vec2(wh, hem)}});
        }
        h.push_back({kSide, "Side", EdgeType::SIDE, {Vec2(wh, hem), Vec2(b.armpitX, b.armpitY)}});
        h.push_back({kArmscye, p.sleeves() ? "Armscye" : "Armhole", EdgeType::ARMHOLE, sample(armscyeCurve(b), 20)});
        h.push_back({kShoulder, "Shoulder", EdgeType::SHOULDER, {Vec2(b.shoulderX, b.shoulderY), Vec2(b.neckHalfWidth, b.neckBaseY)}});
        h.push_back({kNeck, "Neckline", EdgeType::NECKLINE, necklineHalf(p, front)});
        return h;
    }

    // Princess seam (side-front copy): from the armscye point down to the hem at princessHemX + s/2. The centre-front
    // copy is its reflection about the line through the armscye point and (princessHemX, hem): equal length.
    static std::vector<Vec2> princessSide(const SareeBlouseParameters& p) {
        const Vec2 a = armscyeCurve(p.base).evaluate(p.princessArmscyeT);
        const Vec2 e(p.princessHemX + 0.5f * p.suppression, p.base.hemY);
        const float h = a.y - e.y;
        return sample(BezierCubic2D(a, Vec2(a.x - 0.03f, a.y - 0.35f * h), Vec2(e.x, e.y + 0.45f * h), e), 16);
    }
    static std::vector<Vec2> reflectAbout(const std::vector<Vec2>& pts, Vec2 o, Vec2 dir) {
        dir = glm::normalize(dir);
        std::vector<Vec2> out;
        for (const Vec2& q : pts) { const Vec2 d = q - o; const Vec2 along = dir * glm::dot(d, dir); out.push_back(o + along * 2.0f - d); }
        return out;
    }
    static Half frontCFHalf(const SareeBlouseParameters& p) {
        const SetInSleeveTeeParameters& b = p.base;
        const BezierCubic2D arm = armscyeCurve(b);
        const Vec2 a = arm.evaluate(p.princessArmscyeT), c(p.princessHemX, b.hemY);
        std::vector<Vec2> ps = princessSide(p);                       // a -> hem
        std::vector<Vec2> pc = reflectAbout(ps, c, a - c);            // a -> (phx - s/2, hem)
        std::reverse(pc.begin(), pc.end());                           // hem -> a
        Half h;
        h.push_back({kHemCF, "Hem", EdgeType::HEM, {Vec2(0.0f, b.hemY), pc.front()}});
        h.push_back({kPrincess, "Princess", EdgeType::GENERIC, pc});
        h.push_back({kArmscyeUpper, "Armscye", EdgeType::ARMHOLE, sample(split(arm, p.princessArmscyeT).second, 12)});
        h.push_back({kShoulder, "Shoulder", EdgeType::SHOULDER, {Vec2(b.shoulderX, b.shoulderY), Vec2(b.neckHalfWidth, b.neckBaseY)}});
        h.push_back({kNeck, "Neckline", EdgeType::NECKLINE, necklineHalf(p, true)});
        return h;
    }
    // Side front (a closed piece, not a half): hem, side, lower armscye, princess back down.
    static Half frontSideHalf(const SareeBlouseParameters& p) {
        const SetInSleeveTeeParameters& b = p.base;
        const BezierCubic2D arm = armscyeCurve(b);
        const float wh = p.waistX + p.suppression;
        const std::vector<Vec2> ps = princessSide(p);
        Half h;
        h.push_back({kHemSide, "Hem", EdgeType::HEM, {ps.back(), Vec2(wh, b.hemY)}});
        h.push_back({kSide, "Side", EdgeType::SIDE, {Vec2(wh, b.hemY), Vec2(b.armpitX, b.armpitY)}});
        h.push_back({kArmscyeLower, "Armscye", EdgeType::ARMHOLE, sample(split(arm, p.princessArmscyeT).first, 12)});
        h.push_back({kPrincess, "Princess", EdgeType::GENERIC, ps});
        return h;
    }

private:
    static std::shared_ptr<Curve2D> curve(const std::vector<Vec2>& v) {
        if (v.size() == 2) return std::make_shared<LineSegment2D>(v[0], v[1]);
        return std::make_shared<PolylineCurve2D>(v);
    }
    static void addEdges(Panel& panel, const Half& h, bool mirror, uint64_t idOffset) {
        if (!mirror) {
            for (const auto& e : h) panel.semanticEdges.push_back(Edge{EdgeId{e.id + idOffset}, e.name, e.type, curve(e.pts)});
            return;
        }
        for (auto it = h.rbegin(); it != h.rend(); ++it) {
            std::vector<Vec2> v(it->pts.rbegin(), it->pts.rend());
            for (auto& q : v) q.x = -q.x;
            panel.semanticEdges.push_back(Edge{EdgeId{it->id + idOffset}, it->name, it->type, curve(v)});
        }
    }
    // One half as a panel. withOpening: add the centre closing edge (from the neck centre down to the hem centre).
    static Panel half(const Half& h, const std::string& name, bool withOpening, bool mirror, bool back) {
        Panel panel;
        panel.name = name;
        Half hh = h;
        if (withOpening) {
            const Vec2 top = h.back().pts.back(), bottom = h.front().pts.front();
            hh.push_back({kOpening, back ? "Back Edge" : "Front Edge", EdgeType::GENERIC, {top, bottom}});
        }
        addEdges(panel, hh, mirror, 0);
        return panel;
    }
    // Full panel: left half (CF hem -> CF neck) then the mirrored right half (CF neck -> CF hem).
    static Panel full(const Half& h, const std::string& name) {
        Panel panel;
        panel.name = name;
        addEdges(panel, h, false, 0);
        addEdges(panel, h, true, kRight);
        return panel;
    }
    // Sleeve as the tee's, optionally with the cap front split at length fraction f (princess style).
    static Panel sleeve(const SareeBlouseParameters& p, float capHeight, float side, float f, const std::string& name) {
        Panel panel = SetInSleeveTeePatternGenerator::makeSleeve(p.base, PanelId{0}, name, capHeight, side);
        for (auto& e : panel.semanticEdges) {
            using T = SetInSleeveTeePatternGenerator;
            switch (e.id.value) {
                case T::kSleeveHem: e.id = EdgeId{kSleeveHem}; break;
                case T::kUnderarmA: e.id = EdgeId{kUnderarmA}; break;
                case T::kUnderarmB: e.id = EdgeId{kUnderarmB}; break;
                case T::kCapFront: e.id = EdgeId{kCapFront}; break;
                default: e.id = EdgeId{kCapBack}; break;
            }
        }
        if (f <= 0.0f) return panel;
        std::vector<Edge> out;
        for (auto& e : panel.semanticEdges) {
            if (e.id.value != kCapFront) { out.push_back(e); continue; }
            const BezierCubic2D c = *static_cast<const BezierCubic2D*>(e.curve.get());
            // The cap front runs from the underarm corner (lower) to the cap top in the left sleeve, and the other way
            // in the mirrored right sleeve; split by arc length so that the lower piece is fraction f of the cap.
            const bool startsLow = std::abs(c.p0.y) < std::abs(c.p3.y);
            const float target = startsLow ? f : 1.0f - f;
            float lo = 0.0f, hi = 1.0f;
            for (int k = 0; k < 40; ++k) { const float m = 0.5f * (lo + hi); (split(c, m).first.length() < target * c.length() ? lo : hi) = m; }
            auto [c0, c1] = split(c, 0.5f * (lo + hi));
            const uint64_t first = startsLow ? kCapFrontLower : kCapFrontUpper, second = startsLow ? kCapFrontUpper : kCapFrontLower;
            out.push_back(Edge{EdgeId{first}, "Cap Front", EdgeType::SLEEVE_CAP, std::make_shared<BezierCubic2D>(c0)});
            out.push_back(Edge{EdgeId{second}, "Cap Front", EdgeType::SLEEVE_CAP, std::make_shared<BezierCubic2D>(c1)});
        }
        panel.semanticEdges = std::move(out);
        return panel;
    }
};

} // namespace clo3d
