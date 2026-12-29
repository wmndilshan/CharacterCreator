// Printable, physically scaled sewing patterns (see PatternSvg.hpp).
#include "PatternSvg.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <sstream>

namespace fb {
namespace {

struct P2 { double x = 0, y = 0; };
P2 operator+(P2 a, P2 b) { return {a.x + b.x, a.y + b.y}; }
P2 operator-(P2 a, P2 b) { return {a.x - b.x, a.y - b.y}; }
P2 operator*(P2 a, double s) { return {a.x * s, a.y * s}; }
double cross(P2 a, P2 b) { return a.x * b.y - a.y * b.x; }
double len(P2 a) { return std::sqrt(a.x * a.x + a.y * a.y); }

// The closed stitch outline: every edge's points without its last (the next edge starts there); seg[i] = edge of segment i.
void outlineOf(const std::vector<PatternSvgEdge>& edges, std::vector<P2>& pts, std::vector<int>& seg) {
    pts.clear(); seg.clear();
    for (size_t e = 0; e < edges.size(); ++e) {
        const auto& q = edges[e].pts;
        const size_t n = q.size() / 2;
        for (size_t k = 0; k + 1 < n; ++k) {
            const P2 p{q[2 * k], q[2 * k + 1]};
            if (!pts.empty() && len(p - pts.back()) < 1e-7) continue;   // repeated point
            pts.push_back(p);
            seg.push_back(int(e));
        }
    }
    // a final point equal to the first closes the outline twice
    while (pts.size() > 2 && len(pts.back() - pts.front()) < 1e-7) { pts.pop_back(); seg.pop_back(); }
}

double signedArea(const std::vector<P2>& p) {
    double a = 0;
    for (size_t i = 0; i < p.size(); ++i) a += cross(p[i], p[(i + 1) % p.size()]);
    return 0.5 * a;
}

// Arclength point and unit tangent of a polyline (x y pairs) at fraction t of its length.
bool pointAt(const std::vector<float>& q, double t, P2& at, P2& tangent) {
    const size_t n = q.size() / 2;
    if (n < 2) return false;
    double total = 0;
    for (size_t k = 0; k + 1 < n; ++k) total += len(P2{q[2 * k + 2], q[2 * k + 3]} - P2{q[2 * k], q[2 * k + 1]});
    if (!(total > 0)) return false;
    double want = std::clamp(t, 0.0, 1.0) * total;
    for (size_t k = 0; k + 1 < n; ++k) {
        const P2 a{q[2 * k], q[2 * k + 1]}, b{q[2 * k + 2], q[2 * k + 3]};
        const double l = len(b - a);
        if (want <= l || k + 2 == n) {
            const double s = l > 0 ? std::clamp(want / l, 0.0, 1.0) : 0.0;
            at = a + (b - a) * s;
            tangent = l > 0 ? (b - a) * (1.0 / l) : P2{1, 0};
            return true;
        }
        want -= l;
    }
    return false;
}

std::string num(double v) {
    char b[32];
    std::snprintf(b, sizeof b, "%.2f", v);
    return b;
}

std::string esc(const std::string& s) {
    std::string o;
    for (char c : s) {
        if (c == '&') o += "&amp;"; else if (c == '<') o += "&lt;"; else if (c == '>') o += "&gt;"; else if (c == '"') o += "&quot;";
        else o += c;
    }
    return o;
}

}  // namespace

std::vector<float> patternCutLine(const std::vector<PatternSvgEdge>& edges) {
    std::vector<P2> p;
    std::vector<int> seg;
    outlineOf(edges, p, seg);
    std::vector<float> out;
    const size_t n = p.size();
    if (n < 3) return out;
    const double sgn = signedArea(p) >= 0 ? 1.0 : -1.0;   // counter-clockwise: the outward normal of d is (d.y, -d.x)
    std::vector<P2> nrm(n), dir(n);
    std::vector<double> off(n);
    for (size_t i = 0; i < n; ++i) {
        const P2 d = p[(i + 1) % n] - p[i];
        const double l = len(d);
        dir[i] = l > 0 ? d * (1.0 / l) : P2{1, 0};
        nrm[i] = P2{dir[i].y, -dir[i].x} * sgn;
        off[i] = std::max(0.0f, edges[size_t(seg[i])].allowanceMm) * 1e-3;
    }
    double maxOff = 0;
    for (double o : off) maxOff = std::max(maxOff, o);
    auto push = [&](P2 q) {
        if (!out.empty() && std::hypot(out[out.size() - 2] - q.x, out.back() - q.y) < 1e-7) return;
        out.push_back(float(q.x)); out.push_back(float(q.y));
    };
    for (size_t j = 0; j < n; ++j) {
        const size_t i = (j + n - 1) % n;                       // segment before vertex j
        const P2 a0 = p[i] + nrm[i] * off[i], a1 = p[j] + nrm[j] * off[j];
        const double den = cross(dir[i], dir[j]);
        const P2 bevelA = p[j] + nrm[i] * off[i], bevelB = a1;
        if (std::fabs(den) < 1e-9) {                            // collinear segments
            push(bevelA);
            if (std::fabs(off[i] - off[j]) > 1e-9) push(bevelB);
            continue;
        }
        const double t = cross(a1 - a0, dir[j]) / den;          // a0 + dir[i] * t lies on segment j's offset line
        const P2 m = a0 + dir[i] * t;
        if (len(m - p[j]) > 4.0 * std::max(maxOff, 1e-6) && maxOff > 0) { push(bevelA); push(bevelB); }
        else push(m);
    }
    return out;
}

PatternSvgResult buildPatternSvg(const std::vector<PatternSvgPiece>& pieces, const PatternSvgOptions& opt) {
    PatternSvgResult res;
    if (pieces.empty()) { res.error = "the pattern has no pieces"; return res; }
    struct Prep { std::vector<P2> stitch; std::vector<int> seg; std::vector<float> cut; double minX, minY, maxX, maxY; };
    std::vector<Prep> prep(pieces.size());
    for (size_t k = 0; k < pieces.size(); ++k) {
        Prep& pr = prep[k];
        outlineOf(pieces[k].edges, pr.stitch, pr.seg);
        if (pr.stitch.size() < 3) { res.error = "piece '" + pieces[k].name + "' has fewer than three outline points"; return res; }
        pr.cut = patternCutLine(pieces[k].edges);
        pr.minX = pr.minY = 1e30; pr.maxX = pr.maxY = -1e30;
        auto grow = [&](double x, double y) { pr.minX = std::min(pr.minX, x); pr.maxX = std::max(pr.maxX, x); pr.minY = std::min(pr.minY, y); pr.maxY = std::max(pr.maxY, y); };
        for (const P2& q : pr.stitch) grow(q.x, q.y);
        for (size_t i = 0; i + 1 < pr.cut.size(); i += 2) grow(pr.cut[i], pr.cut[i + 1]);
    }
    // shelf layout (mm), tallest first; the calibration block takes the first spot
    const double calW = 130.0, calH = 140.0;
    std::vector<size_t> order(pieces.size());
    for (size_t k = 0; k < order.size(); ++k) order[k] = k;
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return (prep[a].maxY - prep[a].minY) > (prep[b].maxY - prep[b].minY); });
    const double M = opt.marginMm, G = opt.gapMm;
    const double header = opt.title.empty() ? 0.0 : 12.0;
    double x = M + calW + G, y = M + header, shelfH = calH, width = x;
    res.pieces.resize(pieces.size());
    for (size_t k : order) {
        const double w = (prep[k].maxX - prep[k].minX) * 1000.0, h = (prep[k].maxY - prep[k].minY) * 1000.0;
        if (x > M && x + w > opt.sheetWidthMm - M) { x = M; y += shelfH + G; shelfH = 0; }
        auto& pi = res.pieces[k];
        pi.name = pieces[k].name; pi.x = float(x); pi.y = float(y); pi.w = float(w); pi.h = float(h);
        x += w + G;
        shelfH = std::max(shelfH, h);
        width = std::max(width, x - G);
    }
    const double W = std::max(width + M, double(opt.sheetWidthMm)), H = y + shelfH + M;
    res.widthMm = float(W); res.heightMm = float(H);

    std::ostringstream body;
    body << "<defs><marker id=\"arr\" viewBox=\"0 0 10 10\" refX=\"9\" refY=\"5\" markerWidth=\"6\" markerHeight=\"6\" orient=\"auto-start-reverse\">"
            "<path d=\"M0,0 L10,5 L0,10 z\" fill=\"#222\"/></marker></defs>\n";
    if (!opt.title.empty()) body << "<text x=\"" << num(M) << "\" y=\"" << num(M + 8) << "\" font-family=\"sans-serif\" font-size=\"7\">" << esc(opt.title) << "</text>\n";
    // calibration: 100 mm square and a ruler with 10 mm ticks
    {
        const double cx = M, cy = M + header;
        body << "<g id=\"calibration\"><rect x=\"" << num(cx) << "\" y=\"" << num(cy) << "\" width=\"100\" height=\"100\" fill=\"none\" stroke=\"#000\" stroke-width=\"0.4\"/>"
             << "<text x=\"" << num(cx + 50) << "\" y=\"" << num(cy + 52) << "\" text-anchor=\"middle\" font-family=\"sans-serif\" font-size=\"6\">100 mm</text>"
             << "<text x=\"" << num(cx + 50) << "\" y=\"" << num(cy + 60) << "\" text-anchor=\"middle\" font-family=\"sans-serif\" font-size=\"3.5\">print at 100 %, then measure</text>";
        body << "<line x1=\"" << num(cx) << "\" y1=\"" << num(cy + 115) << "\" x2=\"" << num(cx + 100) << "\" y2=\"" << num(cy + 115) << "\" stroke=\"#000\" stroke-width=\"0.3\"/>";
        for (int t = 0; t <= 100; t += 10)
            body << "<line x1=\"" << num(cx + t) << "\" y1=\"" << num(cy + 115) << "\" x2=\"" << num(cx + t) << "\" y2=\"" << num(cy + (t % 50 == 0 ? 109 : 112)) << "\" stroke=\"#000\" stroke-width=\"0.3\"/>";
        body << "<text x=\"" << num(cx + 100) << "\" y=\"" << num(cy + 122) << "\" text-anchor=\"end\" font-family=\"sans-serif\" font-size=\"3.5\">0 to 100 mm</text></g>\n";
    }
    for (size_t k = 0; k < pieces.size(); ++k) {
        const PatternSvgPiece& pc = pieces[k];
        const Prep& pr = prep[k];
        auto& info = res.pieces[k];
        const double ox = info.x, oy = info.y;
        auto X = [&](double px) { return ox + (px - pr.minX) * 1000.0; };
        auto Y = [&](double py) { return oy + (pr.maxY - py) * 1000.0; };   // pattern y up, SVG y down
        // areas and perimeter
        info.stitchAreaM2 = float(std::fabs(signedArea(pr.stitch)));
        std::vector<P2> cutPts;
        for (size_t i = 0; i + 1 < pr.cut.size(); i += 2) cutPts.push_back({pr.cut[i], pr.cut[i + 1]});
        info.cutAreaM2 = float(std::fabs(signedArea(cutPts)));
        double per = 0;
        for (size_t i = 0; i < pr.stitch.size(); ++i) per += len(pr.stitch[(i + 1) % pr.stitch.size()] - pr.stitch[i]);
        info.stitchPerimeterM = float(per);
        const double sgn = signedArea(pr.stitch) >= 0 ? 1.0 : -1.0;

        body << "<g id=\"piece-" << k << "\" data-name=\"" << esc(pc.name) << "\">\n";
        body << "<path class=\"cut\" d=\"";
        for (size_t i = 0; i < cutPts.size(); ++i) body << (i ? " L" : "M") << num(X(cutPts[i].x)) << "," << num(Y(cutPts[i].y));
        body << " Z\" fill=\"" << esc(pc.fill) << "\" stroke=\"#000\" stroke-width=\"0.5\"/>\n";
        body << "<path class=\"stitch\" d=\"";
        for (size_t i = 0; i < pr.stitch.size(); ++i) body << (i ? " L" : "M") << num(X(pr.stitch[i].x)) << "," << num(Y(pr.stitch[i].y));
        body << " Z\" fill=\"none\" stroke=\"#555\" stroke-width=\"0.3\" stroke-dasharray=\"3,2\"/>\n";
        // notches across the allowance; seam-match labels at the middle of sewn edges
        for (const PatternSvgEdge& e : pc.edges) {
            const double a = std::max(0.0f, e.allowanceMm) * 1e-3;
            for (float t : e.notches) {
                P2 at, tg;
                if (!pointAt(e.pts, t, at, tg)) continue;
                const P2 nOut = P2{tg.y, -tg.x} * sgn;
                const P2 q0 = at - nOut * 0.002, q1 = at + nOut * (a > 0 ? a : 0.004);
                body << "<line class=\"notch\" x1=\"" << num(X(q0.x)) << "\" y1=\"" << num(Y(q0.y)) << "\" x2=\"" << num(X(q1.x)) << "\" y2=\"" << num(Y(q1.y))
                     << "\" stroke=\"#000\" stroke-width=\"0.5\"/>\n";
            }
            if (e.seam > 0) {
                P2 at, tg;
                if (pointAt(e.pts, 0.5, at, tg)) {
                    const P2 nOut = P2{tg.y, -tg.x} * sgn;
                    const P2 q = at - nOut * 0.006;
                    body << "<text class=\"seam\" x=\"" << num(X(q.x)) << "\" y=\"" << num(Y(q.y)) << "\" text-anchor=\"middle\" dominant-baseline=\"middle\" "
                         << "font-family=\"sans-serif\" font-size=\"3.5\" fill=\"#a03\">S" << e.seam << "</text>\n";
                }
            }
        }
        if (pc.hasGrain) {
            // only the grain's direction matters: drafted patterns often keep a default grainline away from the piece, so the
            // arrow is drawn through the middle of the piece, 60 % of its extent along that direction
            P2 g{pc.grain[2] - pc.grain[0], pc.grain[3] - pc.grain[1]};
            const double gl = len(g);
            g = gl > 1e-9 ? g * (1.0 / gl) : P2{0, 1};
            double lo = 1e30, hi = -1e30, cx0 = 1e30, cx1 = -1e30, cy0 = 1e30, cy1 = -1e30;
            for (const P2& q : pr.stitch) {
                const double t = q.x * g.x + q.y * g.y;
                lo = std::min(lo, t); hi = std::max(hi, t);
                cx0 = std::min(cx0, q.x); cx1 = std::max(cx1, q.x); cy0 = std::min(cy0, q.y); cy1 = std::max(cy1, q.y);
            }
            const P2 c{0.5 * (cx0 + cx1), 0.5 * (cy0 + cy1)};
            const double half = 0.3 * (hi - lo);
            const P2 a = c - g * half, b = c + g * half;
            body << "<line class=\"grain\" x1=\"" << num(X(a.x)) << "\" y1=\"" << num(Y(a.y)) << "\" x2=\"" << num(X(b.x)) << "\" y2=\""
                 << num(Y(b.y)) << "\" stroke=\"#222\" stroke-width=\"0.4\" marker-start=\"url(#arr)\" marker-end=\"url(#arr)\"/>\n";
        }
        // label at the centre of the stitch outline's box
        double cx = 0, cy = 0, sx0 = 1e30, sx1 = -1e30, sy0 = 1e30, sy1 = -1e30;
        for (const P2& q : pr.stitch) { sx0 = std::min(sx0, q.x); sx1 = std::max(sx1, q.x); sy0 = std::min(sy0, q.y); sy1 = std::max(sy1, q.y); }
        cx = X(0.5 * (sx0 + sx1)); cy = Y(0.5 * (sy0 + sy1));
        const double fs = std::clamp(std::min(info.w, info.h) / 12.0, 3.0, 9.0);
        body << "<text class=\"label\" x=\"" << num(cx) << "\" y=\"" << num(cy) << "\" text-anchor=\"middle\" font-family=\"sans-serif\" font-size=\"" << num(fs) << "\">"
             << esc(pc.name) << "</text>\n";
        char sub[160];
        std::snprintf(sub, sizeof sub, "%s%sCut 1 · %.0f x %.0f mm", pc.garment.c_str(), pc.garment.empty() ? "" : " · ", info.w, info.h);
        body << "<text x=\"" << num(cx) << "\" y=\"" << num(cy + fs * 1.3) << "\" text-anchor=\"middle\" font-family=\"sans-serif\" font-size=\"" << num(fs * 0.6) << "\">"
             << esc(sub) << "</text>\n</g>\n";
    }
    const std::string content = body.str();
    std::ostringstream svg;
    svg << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"" << num(W) << "mm\" height=\"" << num(H)
        << "mm\" viewBox=\"0 0 " << num(W) << " " << num(H) << "\">\n" << content << "</svg>\n";
    res.svg = svg.str();

    if (opt.tiles) {
        const double pw = opt.tileWidthMm - 2 * opt.tileMarginMm, ph = opt.tileHeightMm - 2 * opt.tileMarginMm;
        const double sx = pw - opt.tileOverlapMm, sy = ph - opt.tileOverlapMm;
        if (!(sx > 10 && sy > 10)) { res.error = "tile too small for its margins and overlap"; return res; }
        res.tileCols = std::max(1, int(std::ceil((W - opt.tileOverlapMm) / sx)));
        res.tileRows = std::max(1, int(std::ceil((H - opt.tileOverlapMm) / sy)));
        const double m = opt.tileMarginMm;
        for (int r = 0; r < res.tileRows; ++r)
            for (int c = 0; c < res.tileCols; ++c) {
                std::ostringstream t;
                t << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"" << num(opt.tileWidthMm) << "mm\" height=\""
                  << num(opt.tileHeightMm) << "mm\" viewBox=\"0 0 " << num(opt.tileWidthMm) << " " << num(opt.tileHeightMm) << "\">\n"
                  << "<clipPath id=\"pa\"><rect x=\"" << num(m) << "\" y=\"" << num(m) << "\" width=\"" << num(pw) << "\" height=\"" << num(ph) << "\"/></clipPath>\n"
                  << "<g clip-path=\"url(#pa)\"><g transform=\"translate(" << num(m - c * sx) << "," << num(m - r * sy) << ")\">\n" << content << "</g></g>\n"
                  << "<rect x=\"" << num(m) << "\" y=\"" << num(m) << "\" width=\"" << num(pw) << "\" height=\"" << num(ph)
                  << "\" fill=\"none\" stroke=\"#999\" stroke-width=\"0.2\"/>\n";
                // the overlap band (glue here) and alignment crosses at its corners
                if (c > 0) t << "<rect x=\"" << num(m) << "\" y=\"" << num(m) << "\" width=\"" << num(opt.tileOverlapMm) << "\" height=\"" << num(ph) << "\" fill=\"#08f\" fill-opacity=\"0.06\"/>\n";
                if (r > 0) t << "<rect x=\"" << num(m) << "\" y=\"" << num(m) << "\" width=\"" << num(pw) << "\" height=\"" << num(opt.tileOverlapMm) << "\" fill=\"#08f\" fill-opacity=\"0.06\"/>\n";
                for (double ax : {m + opt.tileOverlapMm * 0.5, m + pw - opt.tileOverlapMm * 0.5})
                    for (double ay : {m + opt.tileOverlapMm * 0.5, m + ph - opt.tileOverlapMm * 0.5})
                        t << "<path d=\"M" << num(ax - 3) << "," << num(ay) << " h6 M" << num(ax) << "," << num(ay - 3) << " v6\" stroke=\"#08f\" stroke-width=\"0.3\"/>\n";
                t << "<text x=\"" << num(opt.tileWidthMm * 0.5) << "\" y=\"" << num(opt.tileHeightMm - m * 0.35) << "\" text-anchor=\"middle\" font-family=\"sans-serif\" font-size=\"3.5\">"
                  << "row " << (r + 1) << " / " << res.tileRows << ", column " << (c + 1) << " / " << res.tileCols << " (overlap " << num(opt.tileOverlapMm) << " mm)</text>\n</svg>\n";
                res.tiles.push_back(t.str());
            }
    }
    res.ok = true;
    return res;
}

}  // namespace fb
