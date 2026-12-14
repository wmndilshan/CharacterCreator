#pragma once
// One level of Loop subdivision (Loop 1987) for a closed-or-bordered triangle mesh, applied to arbitrary per-vertex attributes.
// OpenMP-parallel apply(). SMPL: 6890 v / 13776 f -> 27554 v / 55104 f (still fits 16-bit indices). Used only for display smoothness (silhouettes);
// the ZD-ECN / SMPL evaluation always happens on the original 6890-vertex mesh first.
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace zdskin {

struct LoopSubdivider {
    int nv = 0;
    std::vector<uint16_t> faces_out;
    // new edge vertex e = (a,b, opposite c, opposite d): weights 3/8,3/8,1/8,1/8 (boundary: 1/2,1/2)
    struct EdgeV { int a, b, c, d; };
    std::vector<EdgeV> edges;
    std::vector<std::vector<int>> ring;      // 1-ring neighbours of each original vertex
    std::vector<char> boundary;

    void build(int num_verts, const std::vector<uint16_t>& f) {
        nv = num_verts;
        std::unordered_map<uint64_t, int> emap;
        ring.assign(nv, {}); boundary.assign(nv, 0);
        std::vector<int> ecount;
        auto key = [](int a, int b) { return a < b ? (uint64_t(a) << 32 | uint32_t(b)) : (uint64_t(b) << 32 | uint32_t(a)); };
        auto getEdge = [&](int a, int b, int opp) {
            auto it = emap.find(key(a, b));
            if (it != emap.end()) { edges[it->second].d = opp; ecount[it->second]++; return it->second; }
            int id = int(edges.size());
            edges.push_back({a, b, opp, -1}); ecount.push_back(1);
            emap.emplace(key(a, b), id);
            ring[a].push_back(b); ring[b].push_back(a);
            return id;
        };
        std::vector<int> fe(f.size());
        for (size_t t = 0; t < f.size(); t += 3) {
            int a = f[t], b = f[t + 1], c = f[t + 2];
            fe[t] = getEdge(a, b, c); fe[t + 1] = getEdge(b, c, a); fe[t + 2] = getEdge(c, a, b);
        }
        for (size_t e = 0; e < edges.size(); ++e) if (ecount[e] == 1) { boundary[edges[e].a] = 1; boundary[edges[e].b] = 1; }
        faces_out.clear(); faces_out.reserve(f.size() * 4);
        for (size_t t = 0; t < f.size(); t += 3) {
            int a = f[t], b = f[t + 1], c = f[t + 2];
            int ab = nv + fe[t], bc = nv + fe[t + 1], ca = nv + fe[t + 2];
            const int tri[12] = {a, ab, ca, ab, b, bc, ca, bc, c, ab, bc, ca};
            for (int k : tri) faces_out.push_back(uint16_t(k));
        }
    }
    int outVerts() const { return nv + int(edges.size()); }

    // attr: nv*dim floats -> outVerts()*dim. smooth=false uses plain midpoints (for skinning rotations, AO, regions).
    std::vector<float> apply(const std::vector<float>& attr, int dim, bool smooth) const {
        std::vector<float> out(size_t(outVerts()) * dim);
        #pragma omp parallel for schedule(static)
        for (int v = 0; v < nv; ++v) {
            const float* x = &attr[size_t(v) * dim];
            float* o = &out[size_t(v) * dim];
            int n = int(ring[v].size());
            if (!smooth || boundary[v] || n < 3) { for (int k = 0; k < dim; ++k) o[k] = x[k]; continue; }
            float beta = n == 3 ? 3.0f / 16.0f : 3.0f / (8.0f * n);
            for (int k = 0; k < dim; ++k) {
                float s = 0; for (int u : ring[v]) s += attr[size_t(u) * dim + k];
                o[k] = (1.0f - n * beta) * x[k] + beta * s;
            }
        }
        #pragma omp parallel for schedule(static)
        for (long e = 0; e < long(edges.size()); ++e) {
            const EdgeV& ev = edges[e];
            float* o = &out[(size_t(nv) + size_t(e)) * dim];
            bool interior = smooth && ev.d >= 0;
            for (int k = 0; k < dim; ++k) {
                float a = attr[size_t(ev.a) * dim + k], b = attr[size_t(ev.b) * dim + k];
                o[k] = interior ? 0.375f * (a + b) + 0.125f * (attr[size_t(ev.c) * dim + k] + attr[size_t(ev.d) * dim + k]) : 0.5f * (a + b);
            }
        }
        return out;
    }
};

}  // namespace zdskin
