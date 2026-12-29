#pragma once
// Printable, physically scaled 2D sewing patterns (SVG, 1 user unit = 1 mm).
//
// Input is a neutral description of the pattern pieces (pattern frame: metres, x right, y up), so the exporter is
// independent of the garment engine and testable on its own. GarmentEngine::exportPattern fills it from clo3d's
// editable pattern (pat::PatternData: pieces, cubic edges, per-edge seam allowance, notches, grainline, seams).
//
// Per piece the sheet carries what a person cutting cloth needs:
//   - the stitch line (dashed) and the cut line, offset outward by each edge's own seam allowance (mitred corners,
//     bevelled where a mitre would run further than 4 allowances);
//   - notches: a mark across the allowance at each notch position, and seam-match marks (seam number) at the middle of
//     sewn edges so the two edges of a seam can be matched;
//   - the grainline (a double-headed arrow in the piece's grain direction, drawn through the middle of the piece), the
//     piece name, its garment and "cut 1";
//   - a 100 mm x 100 mm calibration square and a 100 mm ruler on every sheet (print at 100 %, then measure it).
// Pieces are laid out on shelves across a sheet of a given width (a cutting marker) without overlap. Optionally the
// marker is split into printable tiles (A4 by default) with overlap, row/column labels and alignment marks.
#include <string>
#include <vector>

namespace fb {

struct PatternSvgEdge {
    std::vector<float> pts;          // sampled sewing-line polyline x0 y0 x1 y1 ... (metres); its last point is the next edge's first
    float allowanceMm = 10.0f;       // seam allowance outside this edge
    std::vector<float> notches;      // positions along the edge in (0, 1)
    int seam = 0;                    // seam number this edge is sewn into (0: unsewn)
    std::string name;
};

struct PatternSvgPiece {
    std::string name, garment;
    std::vector<PatternSvgEdge> edges;   // in outline order (either winding)
    float grain[4] = {0, -0.1f, 0, 0.1f};   // grainline start x y, end x y (metres); only its direction is used
    bool hasGrain = false;
    std::string fill = "#f4efe6";
};

struct PatternSvgOptions {
    float sheetWidthMm = 1500.0f;    // marker width (a typical fabric width); pieces wider than this get their own shelf
    float gapMm = 20.0f;             // between pieces
    float marginMm = 15.0f;
    bool tiles = false;              // also produce printable tiles
    float tileWidthMm = 210.0f, tileHeightMm = 297.0f;   // A4 portrait
    float tileMarginMm = 10.0f;      // unprinted printer margin on each side of a tile
    float tileOverlapMm = 10.0f;     // printed twice on neighbouring tiles, for glueing
    std::string title;
};

struct PatternSvgResult {
    bool ok = false;
    std::string error;
    std::string svg;                       // the whole marker
    std::vector<std::string> tiles;        // tile SVGs, row-major (empty unless options.tiles)
    int tileRows = 0, tileCols = 0;
    float widthMm = 0, heightMm = 0;
    // per piece: placement and measured sizes (cut outline area includes the allowances)
    struct PieceInfo { std::string name; float x = 0, y = 0, w = 0, h = 0; float stitchAreaM2 = 0, cutAreaM2 = 0, stitchPerimeterM = 0; };
    std::vector<PieceInfo> pieces;
};

PatternSvgResult buildPatternSvg(const std::vector<PatternSvgPiece>& pieces, const PatternSvgOptions& opt = {});

// Cut line of one closed outline: each edge's polyline offset outward by its own allowance (metres), joined with
// mitres (bevelled beyond 4 x allowance). `edges` as in PatternSvgPiece. Exposed for tests.
std::vector<float> patternCutLine(const std::vector<PatternSvgEdge>& edges);

}  // namespace fb
