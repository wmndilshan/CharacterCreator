#pragma once
// Cut-and-sew sock pattern (docs/engineering/SOCK_PATTERN_AND_SIMULATION.md).
//
// One sock is two panels, lateral and medial, each an L-shaped silhouette:
//
//        Cuff                  Edges (CCW): Back  cuff -> down the leg -> round the heel -> along the sole -> toe
//       +----+                              Toe   across the toe end
//       |    |                              Front toe -> over the instep -> up the shin -> cuff
//       |    |                              Cuff  the opening (the elastic edge, not sewn)
//   Back|    |Front
//       |     \_______         Seams: Front + Front (centre front), Back + Back (centre back and sole), Toe + Toe.
//        \            |Toe
//         \___________|        The bend at the heel comes from the panel outline itself (the back edge is longer than
//           Back               the front edge there), not from stretching a straight tube around the heel.
//
// The heel of a foot is doubly curved, so it has no exact development. develop() flattens a measured 3D grid (rows from the
// cuff to the toe, columns from the back edge to the front edge) by relaxing springs in the plane, starting from a straight
// strip, as garment CAD flattening does: the remaining strain is distributed instead of collecting in a fold. The generator
// knows nothing about bodies: it only sees the grid. The result is the cut outline, the mesh layout and the UVs; the residual
// strain of a doubly curved heel is why SockGarments gives the knit a shaped rest state instead of this flat one.
#include "../garment/Garment.h"
#include "../geometry/Curve2D.h"
#include <cmath>
#include <memory>
#include <string>
#include <vector>

namespace clo3d {

// Outline of one panel: `front` and `back` run from the cuff (index 0) to the toe, with the same station count.
struct SockPanelOutline {
    std::vector<Vec2> front, back;
    bool valid() const { return front.size() >= 2 && front.size() == back.size(); }
};

// A panel developed from a 3D grid: flat position of every grid point.
struct SockDevelopment {
    int rows = 0, cols = 0;            // cols: points per row
    std::vector<Vec2> flat;
    float strainRms = 0.0f, strainMax = 0.0f;   // of the flat edges against their targets
    size_t flippedTriangles = 0;
    Vec2 at(int r, int c) const { return flat[static_cast<size_t>(r) * cols + c]; }
    SockPanelOutline outline() const {
        SockPanelOutline o;
        for (int r = 0; r < rows; ++r) { o.back.push_back(at(r, 0)); o.front.push_back(at(r, cols - 1)); }
        return o;
    }
};

class SockPatternGenerator {
public:
    enum EdgeIds : uint64_t { kBack = 701, kToe = 702, kFront = 703, kCuff = 704 };

    // grid[r][c]: 3D points, rows from the cuff to the toe, columns from the back edge (0) to the front edge. crossScale[r]:
    // the panel's width at row r relative to the grid's (1 + ease), so a negative ease gives a pattern narrower than the
    // body. alongScale does the same for the lengthwise direction.
    static SockDevelopment develop(const std::vector<std::vector<Vec3>>& grid, const std::vector<float>& crossScale, float alongScale = 1.0f, int iterations = 1500) {
        SockDevelopment d;
        d.rows = static_cast<int>(grid.size());
        d.cols = d.rows > 0 ? static_cast<int>(grid[0].size()) : 0;
        if (d.rows < 2 || d.cols < 2) return d;
        const int R = d.rows, C = d.cols;
        auto id = [&](int r, int c) { return static_cast<uint32_t>(r * C + c); };
        struct Spring { uint32_t a, b; float rest; };
        std::vector<Spring> springs;
        auto add = [&](int r0, int c0, int r1, int c1, float scaleAcross) {
            const float L = glm::length(grid[r0][c0] - grid[r1][c1]);
            const float sc = 0.5f * (crossScale[r0] + crossScale[r1]);
            springs.push_back({id(r0, c0), id(r1, c1), L * (1.0f + (sc - 1.0f) * scaleAcross + (alongScale - 1.0f) * (1.0f - scaleAcross))});
        };
        for (int r = 0; r < R; ++r)
            for (int c = 0; c < C; ++c) {
                if (c + 1 < C) add(r, c, r, c + 1, 1.0f);
                if (r + 1 < R) add(r, c, r + 1, c, 0.0f);
                if (r + 1 < R && c + 1 < C) { add(r, c, r + 1, c + 1, 0.5f); add(r, c + 1, r + 1, c, 0.5f); }
                // Two-hop links resist folding. Their rest length is the path along the surface: a chord across a curved
                // section is shorter than what the flat panel must span.
                if (r + 2 < R) springs.push_back({id(r, c), id(r + 2, c), alongScale * (glm::length(grid[r][c] - grid[r + 1][c]) + glm::length(grid[r + 1][c] - grid[r + 2][c]))});
                if (c + 2 < C) {
                    const float sc = crossScale[r];
                    springs.push_back({id(r, c), id(r, c + 2), sc * (glm::length(grid[r][c] - grid[r][c + 1]) + glm::length(grid[r][c + 1] - grid[r][c + 2]))});
                }
            }
        // Start: a bent strip. The front edge advances by its own steps and each row turns by (back step - front step) /
        // width, so rows fan around the front edge at the heel. Starting straight traps the back edge in a fold when the
        // panel has to bend through 90 degrees.
        d.flat.assign(static_cast<size_t>(R) * C, Vec2(0.0f));
        Vec2 front(0.0f);
        float heading = 0.0f;
        for (int r = 0; r < R; ++r) {
            float width = 0.0f;
            for (int c = 1; c < C; ++c) width += glm::length(grid[r][c] - grid[r][c - 1]);
            width *= crossScale[r];
            if (r > 0) {
                const float fr = glm::length(grid[r][C - 1] - grid[r - 1][C - 1]), bk = glm::length(grid[r][0] - grid[r - 1][0]);
                const float turn = (bk - fr) / std::max(width, 1e-4f);
                front += Vec2(std::sin(heading + 0.5f * turn), -std::cos(heading + 0.5f * turn)) * (fr * alongScale);
                heading += turn;
            }
            const Vec2 across(std::cos(heading), std::sin(heading));
            for (int c = 0; c < C; ++c) d.flat[id(r, c)] = front - across * (width * (1.0f - static_cast<float>(c) / static_cast<float>(C - 1)));
        }
        for (int it = 0; it < iterations; ++it) {
            for (const Spring& e : springs) {
                const Vec2 v = d.flat[e.b] - d.flat[e.a];
                const float len = glm::length(v);
                if (len < 1e-9f) continue;
                const Vec2 corr = v * (0.5f * 0.7f * (len - e.rest) / len);
                d.flat[e.a] += corr;
                d.flat[e.b] -= corr;
            }
        }
        double sum = 0.0;
        for (const Spring& e : springs) {
            const float st = glm::length(d.flat[e.b] - d.flat[e.a]) / std::max(e.rest, 1e-6f) - 1.0f;
            sum += st * st;
            d.strainMax = std::max(d.strainMax, std::abs(st));
        }
        d.strainRms = static_cast<float>(std::sqrt(sum / static_cast<double>(springs.size())));
        auto area = [](const Vec2& a, const Vec2& b, const Vec2& c) { return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x); };
        for (int r = 0; r + 1 < R; ++r)
            for (int c = 0; c + 1 < C; ++c) {
                if (area(d.at(r, c), d.at(r + 1, c), d.at(r, c + 1)) < -1e-6f) ++d.flippedTriangles;
                if (area(d.at(r, c + 1), d.at(r + 1, c), d.at(r + 1, c + 1)) < -1e-6f) ++d.flippedTriangles;
            }
        return d;
    }

    // Appends one sock (lateral and medial panels, three seams) to `g`. Panel ids and seam ids continue from what g holds.
    static void appendSock(Garment& g, const SockPanelOutline& lateral, const SockPanelOutline& medial, const std::string& name) {
        const uint64_t base = static_cast<uint64_t>(g.panels.size());
        const PanelId a{base + 1}, b{base + 2};
        g.panels.push_back(panel(lateral, a, name + " Lateral"));
        g.panels.push_back(panel(medial, b, name + " Medial"));
        const uint64_t seam = static_cast<uint64_t>(g.seams.size());
        g.seams.push_back(Seam{SeamId{seam + 1}, a, EdgeId{kFront}, b, EdgeId{kFront}});
        g.seams.push_back(Seam{SeamId{seam + 2}, a, EdgeId{kBack}, b, EdgeId{kBack}});
        g.seams.push_back(Seam{SeamId{seam + 3}, a, EdgeId{kToe}, b, EdgeId{kToe}});
    }

private:
    static float polylineLength(const std::vector<Vec2>& p) {
        float l = 0.0f;
        for (size_t k = 1; k < p.size(); ++k) l += glm::length(p[k] - p[k - 1]);
        return l;
    }
    static Panel panel(const SockPanelOutline& o, PanelId id, const std::string& name) {
        Panel p;
        p.id = id;
        p.name = name;
        std::vector<Vec2> frontUp(o.front.rbegin(), o.front.rend());
        auto add = [&](uint64_t eid, const char* n, EdgeType t, std::shared_ptr<Curve2D> c) { p.semanticEdges.push_back(Edge{EdgeId{eid}, n, t, std::move(c)}); };
        add(kBack, "Back", EdgeType::SIDE, std::make_shared<PolylineCurve2D>(o.back));
        add(kToe, "Toe", EdgeType::GENERIC, std::make_shared<LineSegment2D>(o.back.back(), o.front.back()));
        add(kFront, "Front", EdgeType::SIDE, std::make_shared<PolylineCurve2D>(frontUp));
        add(kCuff, "Cuff", EdgeType::HEM, std::make_shared<LineSegment2D>(o.front.front(), o.back.front()));
        p.updateBoundaryFromEdges();
        return p;
    }
};

} // namespace clo3d
