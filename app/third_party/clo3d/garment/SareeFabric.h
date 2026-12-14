#pragma once
// Continuous saree fabric panel (SAREE_DRAPING_ARCHITECTURE.md).
//
// A saree is ONE rectangular textile: length L (warp direction, u) x width W (weft direction, v), in metres. It is
// meshed here as a single structured grid. Columns (u) are uniform at `spacing` plus extra columns at fold lines
// across the width (pleat folds), rows (v) uniform plus extra rows at fold lines along the length (pallu folds), so
// that the drape initialiser can lay sharp folds without changing the topology. The mesh keeps:
//   * continuity: one connected grid, no seams, no duplicated vertices;
//   * UVs = (u, v) in metres (pattern space, as every other garment), so decoration is attached to the cloth;
//   * grain: u is the warp (length), v the weft (width);
//   * boundaries: v = 0 lower hem edge, v = W upper (waist) edge, u = 0 inner end, u = L pallu end;
//   * regions: the pallu is the last `palluLength` of u (decorative region; draping regions are set by the drape).
#include "../geometry/Mesh.h"
#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace clo3d {

struct SareeDefinition {
    float length = 5.0f;        // example preset; editable
    float width = 0.95f;        // example preset (hem clears the floor on the SMPL avatar); editable
    float palluLength = 0.9f;   // decorative pallu region at the end of the length
    float spacing = 0.05f;      // grid spacing (simulation resolution)
};

class SareeFabricPanel {
public:
    std::vector<float> us, vs;   // column and row coordinates (sorted)
    GarmentMesh flat;            // vertices (u, v, 0), uvs (u, v), triangles
    float length = 0.0f, width = 0.0f;

    size_t columns() const { return us.size(); }
    size_t rows() const { return vs.size(); }
    uint32_t index(size_t col, size_t row) const { return static_cast<uint32_t>(col * vs.size() + row); }

    // foldU / foldV: fold lines that need extra resolution; each adds lines at +-foldHalfWidth around it.
    static SareeFabricPanel build(const SareeDefinition& d, const std::vector<float>& foldU, const std::vector<float>& foldV,
                                  float foldHalfWidth = 0.008f) {
        SareeFabricPanel p;
        p.length = d.length;
        p.width = d.width;
        p.us = lines(d.length, d.spacing, foldU, foldHalfWidth);
        p.vs = lines(d.width, d.spacing, foldV, foldHalfWidth);
        for (float u : p.us)
            for (float v : p.vs) {
                p.flat.vertices.push_back(Vec3(u, v, 0.0f));
                p.flat.uvs.push_back(Vec2(u, v));
            }
        for (size_t i = 0; i + 1 < p.us.size(); ++i)
            for (size_t j = 0; j + 1 < p.vs.size(); ++j) {
                const uint32_t a = p.index(i, j), b = p.index(i + 1, j), c = p.index(i + 1, j + 1), e = p.index(i, j + 1);
                // Alternate the diagonal so the grid has no preferred shear direction.
                if ((i + j) % 2 == 0) p.flat.indices.insert(p.flat.indices.end(), {a, b, c, a, c, e});
                else p.flat.indices.insert(p.flat.indices.end(), {a, b, e, b, c, e});
            }
        return p;
    }

    // Uniform lines over [0, extent] plus +-h around each fold, deduplicated (min gap h / 2).
    static std::vector<float> lines(float extent, float spacing, const std::vector<float>& folds, float h) {
        std::vector<float> v;
        const int n = std::max(1, static_cast<int>(std::round(extent / spacing)));
        for (int k = 0; k <= n; ++k) v.push_back(extent * static_cast<float>(k) / n);
        for (float f : folds) for (float x : {f - h, f, f + h}) if (x > 0.0f && x < extent) v.push_back(x);
        std::sort(v.begin(), v.end());
        std::vector<float> out;
        for (float x : v) {
            if (!out.empty() && x - out.back() < 0.5f * h) {
                // Keep fold lines exact: replace a near-duplicate uniform line by the fold-related one.
                bool isFold = false;
                for (float f : folds) for (float y : {f - h, f, f + h}) if (std::abs(x - y) < 1e-6f) isFold = true;
                if (isFold && out.back() != 0.0f) out.back() = x;
                continue;
            }
            out.push_back(x);
        }
        out.front() = 0.0f;
        out.back() = extent;
        return out;
    }
};

} // namespace clo3d
