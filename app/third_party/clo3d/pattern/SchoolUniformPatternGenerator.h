#pragma once
// Sri Lankan-style school uniform frock (docs/engineering/SCHOOL_UNIFORM_PATTERN_DESIGN.md): a one-piece frock built on
// the women's blouse bodice (BlousePatternGenerator) plus a stand collar, a gathered skirt and an optional tie panel.
//
// Panels (order = arrangement order):
//   0 Front Left, 1 Front Right, 2 Back, 3 Left Sleeve, 4 Right Sleeve   - the blouse bodice, hem at the waist seam
//   5 Skirt Front Left, 6 Skirt Front Right, 7 Skirt Back                 - gathered rectangles (dirndl construction)
//   8 Collar Back, 9 Collar Front Left, 10 Collar Front Right             - stand collar band, open at centre front
//   11 Tie (optional)                                                     - free textile panel, no seams
// Seams 0-10 are the blouse's (10 = front opening, sewn only at the buttons). Added:
//   11-13 waist seam: bodice hem (front left / front right / back) <-> skirt waist (gathered, see below)
//   14-15 skirt side seams, 16 skirt centre-front seam (the skirt is closed below the placket)
//   17-19 collar <-> neckline (back, front left, front right), 20-21 collar back <-> collar fronts at the shoulders
// Gathering: each skirt waist edge is `gather` times as long as the bodice hem edge it is sewn to. SewnGarmentBuilder
// samples both edges of a seam with the same number of points (the larger of the two edges' counts), so the sewing
// pairs map the long edge onto the short one uniformly by curve parameter: an even gathering distribution. The skirt's
// distance constraints keep their flat (pattern) rest lengths, so the sewn waist edge is compressed by `gather` and the
// cloth buckles into gathers during the fit. No seam is rescaled.
// A simplified block from body measurements, not a professionally graded or validated pattern; not an official
// uniform specification.
#include "BlousePatternGenerator.h"

namespace clo3d {

struct SchoolUniformParameters {
    BlouseParameters bodice;          // hem (hemY / hemX) at the waist seam
    float skirtLength = 0.55f;        // waist seam to hem
    float gather = 2.0f;              // skirt waist length / bodice waist length (fullness), >= 1
    float collarHeight = 0.032f;
    bool tie = true;
    float tieLength = 0.32f, tieWidth = 0.075f, tieKnotWidth = 0.038f, tieKnotLength = 0.045f;
};

class SchoolUniformPatternGenerator {
public:
    enum EdgeIds : uint64_t {
        kSkirtWaist = 601, kSkirtSide = 602, kSkirtHem = 603, kSkirtCentre = 604, kSkirtSideL = 605, kSkirtSideR = 606,
        kCollarNeck = 611, kCollarTop = 612, kCollarEndA = 613, kCollarEndB = 614,
        kTieOutline = 621
    };
    enum PanelIds : uint64_t { kSkirtFrontLeft = 6, kSkirtFrontRight = 7, kSkirtBack = 8, kCollarBack = 9, kCollarFrontLeft = 10, kCollarFrontRight = 11, kTie = 12 };
    static constexpr size_t kTiePanelIndex = 11;

    // Lengths of the neckline edges the collar is sewn to.
    static float frontNeckLength(const SchoolUniformParameters& p) { return BlousePatternGenerator::neckHalf(p.bodice, 1.0f).length(); }
    static float backNeckLength(const Garment& g) {
        for (const auto& e : g.panels[2].semanticEdges) if (e.id.value == BlousePatternGenerator::kNeck) return e.curve->length();
        return 0.0f;
    }

    static Garment generate(const SchoolUniformParameters& p) {
        Garment g = BlousePatternGenerator::generate(p.bodice);
        g.id = GarmentId{2601};
        g.name = "Sri Lankan-style school uniform frock";
        const SetInSleeveTeeParameters& b = p.bodice.base;
        const float gather = std::max(1.0f, p.gather);
        const float top = b.hemY, bottom = b.hemY - p.skirtLength;
        auto line = [](Vec2 a, Vec2 c) { return std::make_shared<LineSegment2D>(a, c); };
        // Skirt front left: x in [0, wf] (x >= 0 = wearer's left), CCW: hem (CF -> side) -> side (up) -> waist (side ->
        // CF) -> centre (down). Front right: mirror with reversed traversal. Back: x in [-wb, wb].
        const float wf = gather * b.hemX, wb = gather * b.hemX;
        {
            Panel s; s.id = PanelId{kSkirtFrontLeft}; s.name = "Skirt Front Left";
            s.semanticEdges = {Edge{EdgeId{kSkirtHem}, "Skirt Hem", EdgeType::HEM, line(Vec2(0.0f, bottom), Vec2(wf, bottom))},
                               Edge{EdgeId{kSkirtSide}, "Skirt Side", EdgeType::SIDE, line(Vec2(wf, bottom), Vec2(wf, top))},
                               Edge{EdgeId{kSkirtWaist}, "Skirt Waist", EdgeType::GENERIC, line(Vec2(wf, top), Vec2(0.0f, top))},
                               Edge{EdgeId{kSkirtCentre}, "Skirt Centre Front", EdgeType::GENERIC, line(Vec2(0.0f, top), Vec2(0.0f, bottom))}};
            s.updateBoundaryFromEdges();
            g.panels.push_back(s);
        }
        {
            Panel s; s.id = PanelId{kSkirtFrontRight}; s.name = "Skirt Front Right";
            s.semanticEdges = {Edge{EdgeId{kSkirtCentre}, "Skirt Centre Front", EdgeType::GENERIC, line(Vec2(0.0f, bottom), Vec2(0.0f, top))},
                               Edge{EdgeId{kSkirtWaist}, "Skirt Waist", EdgeType::GENERIC, line(Vec2(0.0f, top), Vec2(-wf, top))},
                               Edge{EdgeId{kSkirtSide}, "Skirt Side", EdgeType::SIDE, line(Vec2(-wf, top), Vec2(-wf, bottom))},
                               Edge{EdgeId{kSkirtHem}, "Skirt Hem", EdgeType::HEM, line(Vec2(-wf, bottom), Vec2(0.0f, bottom))}};
            s.updateBoundaryFromEdges();
            g.panels.push_back(s);
        }
        {
            Panel s; s.id = PanelId{kSkirtBack}; s.name = "Skirt Back";
            s.semanticEdges = {Edge{EdgeId{kSkirtHem}, "Skirt Hem", EdgeType::HEM, line(Vec2(-wb, bottom), Vec2(wb, bottom))},
                               Edge{EdgeId{kSkirtSideL}, "Skirt Left Side", EdgeType::SIDE, line(Vec2(wb, bottom), Vec2(wb, top))},
                               Edge{EdgeId{kSkirtWaist}, "Skirt Waist", EdgeType::GENERIC, line(Vec2(wb, top), Vec2(-wb, top))},
                               Edge{EdgeId{kSkirtSideR}, "Skirt Right Side", EdgeType::SIDE, line(Vec2(-wb, top), Vec2(-wb, bottom))}};
            s.updateBoundaryFromEdges();
            g.panels.push_back(s);
        }
        // Stand collar bands, pattern x along the neckline (0 at the neck point / back centre), y up from the seam.
        const float lb = backNeckLength(g), lf = frontNeckLength(p), h = p.collarHeight;
        auto band = [&](uint64_t id, const char* name, float x0, float x1) {
            Panel c; c.id = PanelId{id}; c.name = name;
            c.semanticEdges = {Edge{EdgeId{kCollarNeck}, "Collar Neck", EdgeType::NECKLINE, line(Vec2(x0, 0.0f), Vec2(x1, 0.0f))},
                               Edge{EdgeId{kCollarEndB}, "Collar End", EdgeType::GENERIC, line(Vec2(x1, 0.0f), Vec2(x1, h))},
                               Edge{EdgeId{kCollarTop}, "Collar Edge", EdgeType::HEM, line(Vec2(x1, h), Vec2(x0, h))},
                               Edge{EdgeId{kCollarEndA}, "Collar End", EdgeType::GENERIC, line(Vec2(x0, h), Vec2(x0, 0.0f))}};
            c.updateBoundaryFromEdges();
            return c;
        };
        g.panels.push_back(band(kCollarBack, "Collar Back", -0.5f * lb, 0.5f * lb));     // A end: wearer's right, B end: left
        g.panels.push_back(band(kCollarFrontLeft, "Collar Front Left", 0.0f, lf));      // A: centre front, B: neck point
        g.panels.push_back(band(kCollarFrontRight, "Collar Front Right", -lf, 0.0f));   // A: neck point, B: centre front
        if (p.tie) {
            // Tie: knot (narrow), widening to the blade, pointed tip. One closed outline; pattern y = 0 at the knot top.
            const float wk = 0.5f * p.tieKnotWidth, wbl = 0.5f * p.tieWidth, L = p.tieLength, kn = p.tieKnotLength;
            const float flare = std::min(0.12f, 0.35f * L);
            std::vector<Vec2> o = {Vec2(-wk, 0.0f), Vec2(-wk, -kn), Vec2(-wbl, -kn - flare), Vec2(-wbl, -(L - wbl)), Vec2(0.0f, -L),
                                   Vec2(wbl, -(L - wbl)), Vec2(wbl, -kn - flare), Vec2(wk, -kn), Vec2(wk, 0.0f), Vec2(-wk, 0.0f)};
            Panel t; t.id = PanelId{kTie}; t.name = "Tie";
            t.semanticEdges = {Edge{EdgeId{kTieOutline}, "Tie Outline", EdgeType::GENERIC, std::make_shared<PolylineCurve2D>(o)}};
            t.updateBoundaryFromEdges();
            g.panels.push_back(t);
        }
        uint64_t id = g.seams.size() + 1;
        auto seam = [&](uint64_t pa, uint64_t ea, uint64_t pb, uint64_t eb) { g.seams.push_back(Seam{SeamId{id++}, PanelId{pa}, EdgeId{ea}, PanelId{pb}, EdgeId{eb}}); };
        using B = BlousePatternGenerator;
        seam(B::kFrontLeft, B::kFrontHem, kSkirtFrontLeft, kSkirtWaist);     // 11 waist (gathered)
        seam(B::kFrontRight, B::kFrontHem, kSkirtFrontRight, kSkirtWaist);   // 12
        seam(B::kBack, B::kHem, kSkirtBack, kSkirtWaist);                    // 13
        seam(kSkirtFrontLeft, kSkirtSide, kSkirtBack, kSkirtSideL);          // 14 side seams
        seam(kSkirtFrontRight, kSkirtSide, kSkirtBack, kSkirtSideR);         // 15
        seam(kSkirtFrontLeft, kSkirtCentre, kSkirtFrontRight, kSkirtCentre); // 16 centre front
        seam(B::kBack, B::kNeck, kCollarBack, kCollarNeck);                  // 17 collar
        seam(B::kFrontLeft, B::kFrontNeck, kCollarFrontLeft, kCollarNeck);   // 18
        seam(B::kFrontRight, B::kFrontNeck, kCollarFrontRight, kCollarNeck); // 19
        seam(kCollarBack, kCollarEndB, kCollarFrontLeft, kCollarEndB);       // 20 collar at the left shoulder
        seam(kCollarBack, kCollarEndA, kCollarFrontRight, kCollarEndA);      // 21 right shoulder
        return g;
    }
    static constexpr size_t kWaistSeams[3] = {11, 12, 13};
};

} // namespace clo3d
