// Printable sewing patterns (PatternSvg): cut lines against analytic offsets, notches, labels, layout and tiling.
#include "PatternSvg.hpp"

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

static const double kPi = 3.14159265358979323846;
static int fails = 0;
static void check(const char* name, bool ok, double a = 0, double b = 0) {
    std::printf("%s %s", ok ? "ok  " : "FAIL", name);
    if (a != 0 || b != 0) std::printf("  (%.9g vs %.9g)", a, b);
    std::printf("\n");
    if (!ok) ++fails;
}

static double area(const std::vector<float>& p) {
    double a = 0;
    const size_t n = p.size() / 2;
    for (size_t i = 0; i < n; ++i) { const size_t j = (i + 1) % n; a += double(p[2 * i]) * p[2 * j + 1] - double(p[2 * j]) * p[2 * i + 1]; }
    return std::fabs(0.5 * a);
}

// A closed polygon as straight edges, one allowance for all.
static std::vector<fb::PatternSvgEdge> poly(const std::vector<float>& xy, float allowanceMm, bool reverse = false) {
    std::vector<float> q = xy;
    if (reverse) {
        q.clear();
        for (size_t i = xy.size() / 2; i-- > 0;) { q.push_back(xy[2 * i]); q.push_back(xy[2 * i + 1]); }
    }
    std::vector<fb::PatternSvgEdge> e;
    const size_t n = q.size() / 2;
    for (size_t i = 0; i < n; ++i) {
        const size_t j = (i + 1) % n;
        fb::PatternSvgEdge s;
        s.pts = {q[2 * i], q[2 * i + 1], q[2 * j], q[2 * j + 1]};
        s.allowanceMm = allowanceMm;
        e.push_back(s);
    }
    return e;
}

static size_t count(const std::string& s, const std::string& what) {
    size_t n = 0;
    for (size_t p = s.find(what); p != std::string::npos; p = s.find(what, p + 1)) ++n;
    return n;
}

int main() {
    const float d = 0.010f;   // 10 mm
    // rectangle 200 x 100 mm: mitred offset is the rectangle grown by d on every side
    {
        const std::vector<float> r = {0, 0, 0.2f, 0, 0.2f, 0.1f, 0, 0.1f};
        const double want = (0.2 + 2 * d) * (0.1 + 2 * d);
        const double ccw = area(fb::patternCutLine(poly(r, 10.0f))), cw = area(fb::patternCutLine(poly(r, 10.0f, true)));
        check("rectangle: cut area = (w + 2d)(h + 2d)", std::fabs(ccw - want) < 1e-7, ccw, want);
        check("rectangle: either winding gives the same cut line", std::fabs(cw - want) < 1e-7, cw, want);
        check("rectangle: 4 cut corners", fb::patternCutLine(poly(r, 10.0f)).size() == 8);
    }
    // L shape (one concave corner): A + P d + (convex - concave) d^2 = A + P d + 4 d^2
    {
        const std::vector<float> L = {0, 0, 0.2f, 0, 0.2f, 0.1f, 0.1f, 0.1f, 0.1f, 0.2f, 0, 0.2f};
        const double A = 0.03, P = 0.8;
        const double want = A + P * d + 4 * d * d, got = area(fb::patternCutLine(poly(L, 10.0f)));
        check("L shape: concave corner mitred inward (A + Pd + 4d^2)", std::fabs(got - want) < 1e-7, got, want);
    }
    // a hem without allowance: only the other three sides grow
    {
        auto e = poly({0, 0, 0.2f, 0, 0.2f, 0.1f, 0, 0.1f}, 10.0f);
        e[0].allowanceMm = 0.0f;   // bottom edge (y = 0)
        const auto c = fb::patternCutLine(e);
        double minY = 1e9;
        for (size_t i = 1; i < c.size(); i += 2) minY = std::min(minY, double(c[i]));
        const double want = (0.2 + 2 * d) * (0.1 + d), got = area(c);
        check("per-edge allowance: zero on the hem keeps the hem on the stitch line", std::fabs(minY) < 1e-7 && std::fabs(got - want) < 1e-7, got, want);
    }
    // a sharp spike is bevelled, never sent far out
    {
        const auto c = fb::patternCutLine(poly({0, 0, 0.3f, 0.0f, 0.0f, 0.01f}, 10.0f));
        double far = 0;   // how far the cut line reaches beyond the tip at x = 0.3
        for (size_t i = 0; i + 1 < c.size(); i += 2) far = std::max(far, double(c[i]) - 0.3);
        check("sharp corner: bevelled within 4 allowances of the vertex", far > 0 && far <= 4 * d + 1e-6, far, 4 * d);
    }
    // a curved edge (half circle of radius 50 mm on a 100 mm base): the cut outline is a half disc of radius r + d plus the base strip
    {
        fb::PatternSvgEdge base, arc;
        const float R = 0.05f;
        base.pts = {-R, 0, R, 0};
        for (int k = 0; k <= 64; ++k) { const double t = kPi * k / 64.0; arc.pts.push_back(float(R * std::cos(t))); arc.pts.push_back(float(R * std::sin(t))); }
        base.allowanceMm = arc.allowanceMm = 10.0f;
        const double got = area(fb::patternCutLine({base, arc}));
        const double want = 0.5 * kPi * (R + d) * (R + d) + 2 * (R + d) * d;
        check("curved edge: offset of a sampled arc within 0.5 %", std::fabs(got - want) / want < 5e-3, got, want);
    }
    // full sheet: two pieces, notches, seams, grain, calibration, tiles
    {
        fb::PatternSvgPiece front, back;
        front.name = "Front"; front.garment = "Test dress";
        front.edges = poly({0, 0, 0.30f, 0, 0.30f, 0.60f, 0, 0.60f}, 10.0f);
        front.edges[1].notches = {0.25f, 0.5f};
        front.edges[1].seam = 3;
        front.hasGrain = true;
        front.grain[0] = 5.0f; front.grain[1] = 5.0f; front.grain[2] = 5.0f; front.grain[3] = 5.3f;   // far from the piece, vertical
        back = front; back.name = "Back <&>";
        fb::PatternSvgOptions o;
        o.sheetWidthMm = 500.0f;   // forces two shelves
        o.tiles = true;
        o.title = "pattern_svg_test";
        const fb::PatternSvgResult r = fb::buildPatternSvg({front, back}, o);
        check("sheet builds", r.ok);
        check("sheet is in millimetres (width attribute in mm, viewBox in mm)", r.svg.find("mm\" height=") != std::string::npos && r.svg.find("viewBox=\"0 0 ") != std::string::npos);
        check("calibration square present", r.svg.find("id=\"calibration\"") != std::string::npos && r.svg.find("width=\"100\" height=\"100\"") != std::string::npos);
        check("4 notches drawn", count(r.svg, "class=\"notch\"") == 4);
        check("seam marks drawn (S3 on each piece)", count(r.svg, ">S3<") == 2);
        check("grainlines drawn", count(r.svg, "class=\"grain\"") == 2);
        {   // the default grainline lies far from the piece: it is drawn through the piece, vertically, inside its box
            const size_t g = r.svg.find("class=\"grain\"");
            float x1 = 0, y1 = 0, x2 = 0, y2 = 0;
            const bool parsed = g != std::string::npos && std::sscanf(r.svg.c_str() + g, "class=\"grain\" x1=\"%f\" y1=\"%f\" x2=\"%f\" y2=\"%f\"", &x1, &y1, &x2, &y2) == 4;
            const auto& pa = r.pieces[0];
            const bool inside = parsed && std::fabs(x1 - x2) < 0.01f && x1 > pa.x && x1 < pa.x + pa.w && std::min(y1, y2) > pa.y && std::max(y1, y2) < pa.y + pa.h &&
                                std::fabs(std::fabs(y2 - y1) - 0.6f * 600.0f) < 0.1f;
            check("grainline through the piece (direction kept, 60 % of its length)", inside, std::fabs(y2 - y1), 360);
        }
        check("names escaped", r.svg.find("Back &lt;&amp;&gt;") != std::string::npos && r.svg.find("Back <&>") == std::string::npos);
        check("piece sizes include the allowance (320 x 620 mm)", r.pieces.size() == 2 && std::fabs(r.pieces[0].w - 320.0f) < 0.01f && std::fabs(r.pieces[0].h - 620.0f) < 0.01f,
              r.pieces.empty() ? 0 : r.pieces[0].w, 320);
        const auto& a = r.pieces[0], &b = r.pieces[1];
        const bool apart = a.x + a.w <= b.x || b.x + b.w <= a.x || a.y + a.h <= b.y || b.y + b.h <= a.y;
        check("pieces do not overlap on the sheet", apart);
        check("stitch area 0.18 m2, cut area 0.1984 m2", std::fabs(a.stitchAreaM2 - 0.18f) < 1e-5f && std::fabs(a.cutAreaM2 - 0.32f * 0.62f) < 1e-5f, a.cutAreaM2, 0.32 * 0.62);
        const int cols = int(std::ceil((r.widthMm - 10.0) / 180.0)), rows = int(std::ceil((r.heightMm - 10.0) / 267.0));
        check("A4 tiles cover the sheet (190 x 277 mm printable, 10 mm overlap)", r.tileCols == cols && r.tileRows == rows && int(r.tiles.size()) == rows * cols,
              r.tiles.size(), rows * cols);
        check("each tile is A4 and labelled", !r.tiles.empty() && r.tiles[0].find("width=\"210.00mm\" height=\"297.00mm\"") != std::string::npos &&
                                                   r.tiles.back().find("row " + std::to_string(rows) + " / " + std::to_string(rows)) != std::string::npos);
    }
    {
        const fb::PatternSvgResult r = fb::buildPatternSvg({});
        check("an empty pattern is refused", !r.ok && !r.error.empty());
    }
    std::printf("%s %d failures\n", fails ? "FAIL" : "PASS", fails);
    return fails ? 1 : 0;
}
