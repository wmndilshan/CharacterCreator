#pragma once
// Minimal, strict Wavefront OBJ triangle-mesh importer + mesh validation report.
//
// Phase 7 milestone M0 (audit/phase7_internal_blockers/mesh_body_collision_design.md, component C1). Geometry only;
// not referenced by any solver or by the desktop app. Design rules:
//   * Units and up-axis are REQUIRED inputs (no guessing): positions are multiplied by unitScale (file units -> metres)
//     and, for UpAxis::Z, rotated (x, y, z) -> (x, z, -y) into the engine's Y-up frame.
//   * Malformed input is rejected with a message naming the line; nothing is silently repaired.
//   * Polygons are fan-triangulated from their first vertex only if every fan triangle's normal agrees with the
//     polygon's Newell normal. For a simple polygon this holds exactly when the first vertex sees the whole polygon
//     (convex polygons, and non-convex polygons star-shaped from that vertex), i.e. when the fan is a valid
//     triangulation; otherwise the file is rejected. Self-intersecting polygons are NOT detected.
//   * Vertex welding is explicit and opt-in (weldTolerance > 0).
//   * The report states what the geometry IS (closed, manifold, consistently oriented, signed volume); downstream
//     code (TriangleMeshDistance) decides what it can support.
#include "Mesh.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <map>
#include <numeric>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace clo3d {

enum class UpAxis { Unspecified, Y, Z };

struct ObjImportOptions {
    double unitScale = 0.0;                 // REQUIRED, > 0 (e.g. 0.001 for a file in millimetres)
    UpAxis upAxis = UpAxis::Unspecified;    // REQUIRED
    double weldTolerance = 0.0;             // > 0: merge vertices closer than this (metres, after scaling)
    bool allowNonConvexTriangulation = false; // opt-in ear clipping for authored avatar polygons
};

struct MeshTopologyReport {
    size_t vertices = 0, triangles = 0;
    size_t degenerateTriangles = 0;         // area <= 1e-12 * (longest edge)^2, or repeated vertex index
    size_t boundaryEdges = 0;               // undirected edges used by exactly one triangle
    size_t nonManifoldEdges = 0;            // undirected edges used by more than two triangles
    size_t inconsistentEdges = 0;           // interior edges traversed in the SAME direction by both triangles
    size_t components = 0;                  // connected components (via shared vertices)
    size_t unusedVertices = 0;
    double signedVolume = 0.0;              // divergence theorem; > 0 for outward winding of a closed mesh
    Vec3 bboxMin{0.0f}, bboxMax{0.0f};
    bool closed() const { return triangles > 0 && boundaryEdges == 0 && nonManifoldEdges == 0; }
    bool consistentlyOriented() const { return inconsistentEdges == 0 && nonManifoldEdges == 0; }
};

struct ObjImportResult {
    bool ok = false;
    std::string error;
    GarmentMesh mesh;            // vertices + indices (+ computed normals); uvs left empty
    MeshTopologyReport report;
    // Authored face groups ('g' records). triangleGroup[t] indexes groupNames; group 0 is the implicit "default"
    // group used before the first 'g' line. Triangles produced by splitting a polygon inherit its group.
    // Not populated when welding removes triangles (weldTolerance > 0).
    std::vector<std::string> groupNames;
    std::vector<uint32_t> triangleGroup;
    // Per-vertex texture coordinate: the first 'vt' referenced by any face corner of that vertex. OBJ UVs are
    // per-corner, so a vertex on a UV seam keeps only one of its UVs. Empty when the file has no 'vt' records.
    std::vector<Vec2> vertexTexcoords;
    size_t polygonsTriangulated = 0, weldedVertices = 0, collapsedTrianglesRemoved = 0, ignoredLines = 0;
};

inline ObjImportResult importObjFromString(const std::string& text, const ObjImportOptions& opt);

inline ObjImportResult importObjFile(const std::string& path, const ObjImportOptions& opt) {
    std::FILE* file = std::fopen(path.c_str(), "rb");
    if (!file) {
        ObjImportResult result;
        result.error = "cannot open OBJ file: " + path;
        return result;
    }
    std::string contents;
    std::fseek(file, 0, SEEK_END);
    const long size = std::ftell(file);
    std::rewind(file);
    if (size < 0) {
        std::fclose(file);
        ObjImportResult result;
        result.error = "cannot determine OBJ file size: " + path;
        return result;
    }
    contents.resize(static_cast<size_t>(size));
    const size_t read = std::fread(contents.data(), 1, contents.size(), file);
    std::fclose(file);
    if (read != contents.size()) {
        ObjImportResult result;
        result.error = "cannot read OBJ file: " + path;
        return result;
    }
    return importObjFromString(contents, opt);
}

inline MeshTopologyReport analyzeTriangleMesh(const std::vector<Vec3>& V, const std::vector<uint32_t>& I) {
    MeshTopologyReport r; r.vertices = V.size(); r.triangles = I.size() / 3;
    if (!V.empty()) { r.bboxMin = r.bboxMax = V[0]; for (auto& v : V) { r.bboxMin = glm::min(r.bboxMin, v); r.bboxMax = glm::max(r.bboxMax, v); } }
    std::map<std::pair<uint32_t, uint32_t>, std::pair<int, int>> edges;   // undirected (lo,hi) -> (#lo->hi, #hi->lo)
    std::vector<uint32_t> parent(V.size()); std::iota(parent.begin(), parent.end(), 0u);
    auto find = [&](uint32_t x) { while (parent[x] != x) x = parent[x] = parent[parent[x]]; return x; };
    std::vector<char> used(V.size(), 0);
    double vol6 = 0.0;
    for (size_t t = 0; t + 2 < I.size(); t += 3) {
        uint32_t id[3] = {I[t], I[t + 1], I[t + 2]};
        glm::dvec3 a(V[id[0]]), b(V[id[1]]), c(V[id[2]]);
        double L = std::max({glm::length(b - a), glm::length(c - b), glm::length(a - c)});
        double area2 = glm::length(glm::cross(b - a, c - a));
        if (id[0] == id[1] || id[1] == id[2] || id[2] == id[0] || area2 <= 2e-12 * L * L) r.degenerateTriangles++;
        vol6 += glm::dot(a, glm::cross(b, c));
        for (int k = 0; k < 3; ++k) {
            used[id[k]] = 1;
            uint32_t u = id[k], w = id[(k + 1) % 3]; if (u == w) continue;
            auto& e = edges[{std::min(u, w), std::max(u, w)}]; (u < w ? e.first : e.second)++;
            uint32_t ru = find(u), rw = find(w); if (ru != rw) parent[ru] = rw;
        }
    }
    r.signedVolume = vol6 / 6.0;
    for (auto& [k, e] : edges) {
        int n = e.first + e.second;
        if (n == 1) r.boundaryEdges++;
        else if (n > 2) r.nonManifoldEdges++;
        else if (e.first != 1) r.inconsistentEdges++;   // n == 2 but both in the same direction
    }
    std::vector<char> root(V.size(), 0);
    for (size_t i = 0; i < V.size(); ++i) { if (!used[i]) { r.unusedVertices++; continue; } uint32_t f = find((uint32_t)i); if (!root[f]) { root[f] = 1; r.components++; } }
    return r;
}

namespace obj_detail {
// Texture-coordinate index of a face corner token ("v/vt", "v/vt/vn"); -1 when absent or invalid.
inline long parseTexcoordIndex(const std::string& tok, long nTex) {
    const size_t a = tok.find('/');
    if (a == std::string::npos) return -1;
    const size_t b = tok.find('/', a + 1);
    const std::string mid = tok.substr(a + 1, b == std::string::npos ? std::string::npos : b - a - 1);
    if (mid.empty()) return -1;
    char* end = nullptr; long k = std::strtol(mid.c_str(), &end, 10);
    if (*end != '\0' || k == 0) return -1;
    long idx = k > 0 ? k - 1 : nTex + k;
    return (idx >= 0 && idx < nTex) ? idx : -1;
}

inline bool parseIndex(const std::string& tok, long nVerts, long& out, std::string& err) {
    std::string head = tok.substr(0, tok.find('/'));   // v, v/vt, v//vn, v/vt/vn: only the position index is used
    if (head.empty()) { err = "empty vertex index"; return false; }
    char* end = nullptr; long k = std::strtol(head.c_str(), &end, 10);
    if (*end != '\0') { err = "non-integer vertex index '" + head + "'"; return false; }
    if (k == 0) { err = "vertex index 0 (OBJ indices are 1-based)"; return false; }
    long idx = k > 0 ? k - 1 : nVerts + k;   // negative = relative to the vertices read so far
    if (idx < 0 || idx >= nVerts) { err = "vertex index " + head + " out of range (" + std::to_string(nVerts) + " vertices defined so far)"; return false; }
    out = idx; return true;
}

inline double cross2(const glm::dvec2& a, const glm::dvec2& b, const glm::dvec2& c) {
    return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
}

inline bool pointInTriangle(const glm::dvec2& p, const glm::dvec2& a,
                            const glm::dvec2& b, const glm::dvec2& c) {
    const double d0 = cross2(a, b, p), d1 = cross2(b, c, p), d2 = cross2(c, a, p);
    const bool neg = d0 < -1e-10 || d1 < -1e-10 || d2 < -1e-10;
    const bool pos = d0 > 1e-10 || d1 > 1e-10 || d2 > 1e-10;
    return !(neg && pos);
}

inline bool triangulateNonConvex(const std::vector<long>& polygon,
                                 const std::vector<glm::dvec3>& points,
                                 std::vector<uint32_t>& output) {
    if (polygon.size() < 3) return false;
    glm::dvec3 normal(0.0);
    for (size_t i = 0; i < polygon.size(); ++i) {
        const auto& a = points[polygon[i]];
        const auto& b = points[polygon[(i + 1) % polygon.size()]];
        normal += glm::dvec3((a.y - b.y) * (a.z + b.z),
                             (a.z - b.z) * (a.x + b.x),
                             (a.x - b.x) * (a.y + b.y));
    }
    const glm::dvec3 an = glm::abs(normal);
    const int drop = an.x >= an.y && an.x >= an.z ? 0 : (an.y >= an.z ? 1 : 2);
    auto project = [&](const glm::dvec3& p) {
        return drop == 0 ? glm::dvec2(p.y, p.z) : (drop == 1 ? glm::dvec2(p.x, p.z) : glm::dvec2(p.x, p.y));
    };
    std::vector<glm::dvec2> projected;
    projected.reserve(polygon.size());
    for (long index : polygon) projected.push_back(project(points[index]));
    const bool ccw = [&] {
        double area = 0.0;
        for (size_t i = 0; i < projected.size(); ++i) {
            const auto& a = projected[i]; const auto& b = projected[(i + 1) % projected.size()];
            area += a.x * b.y - b.x * a.y;
        }
        return area >= 0.0;
    }();
    std::vector<size_t> remaining(projected.size());
    for (size_t i = 0; i < remaining.size(); ++i) remaining[i] = i;
    size_t guard = remaining.size() * remaining.size() + 8;
    while (remaining.size() > 3 && guard-- > 0) {
        bool clipped = false;
        for (size_t i = 0; i < remaining.size(); ++i) {
            const size_t m = remaining.size();
            const size_t ia = remaining[(i + m - 1) % m], ib = remaining[i], ic = remaining[(i + 1) % m];
            const double turn = cross2(projected[ia], projected[ib], projected[ic]);
            if (ccw ? turn <= 1e-12 : turn >= -1e-12) continue;
            bool contains = false;
            for (size_t k : remaining) {
                if (k == ia || k == ib || k == ic) continue;
                if (pointInTriangle(projected[k], projected[ia], projected[ib], projected[ic])) { contains = true; break; }
            }
            if (contains) continue;
            if (ccw) output.insert(output.end(), {(uint32_t)polygon[ia], (uint32_t)polygon[ib], (uint32_t)polygon[ic]});
            else output.insert(output.end(), {(uint32_t)polygon[ic], (uint32_t)polygon[ib], (uint32_t)polygon[ia]});
            remaining.erase(remaining.begin() + static_cast<std::ptrdiff_t>(i));
            clipped = true;
            break;
        }
        if (!clipped) return false;
    }
    if (remaining.size() != 3) return false;
    if (ccw) output.insert(output.end(), {(uint32_t)polygon[remaining[0]], (uint32_t)polygon[remaining[1]], (uint32_t)polygon[remaining[2]]});
    else output.insert(output.end(), {(uint32_t)polygon[remaining[2]], (uint32_t)polygon[remaining[1]], (uint32_t)polygon[remaining[0]]});
    return true;
}
} // namespace obj_detail

inline ObjImportResult importObjFromString(const std::string& text, const ObjImportOptions& opt) {
    ObjImportResult R;
    auto fail = [&](size_t line, const std::string& m) { R.ok = false; R.error = (line ? "line " + std::to_string(line) + ": " : std::string()) + m; R.mesh = GarmentMesh{}; return R; };
    if (!(opt.unitScale > 0.0) || !std::isfinite(opt.unitScale)) return fail(0, "unitScale must be specified and > 0 (file units -> metres)");
    if (opt.upAxis == UpAxis::Unspecified) return fail(0, "upAxis must be specified (Y or Z)");
    if (opt.weldTolerance < 0.0 || !std::isfinite(opt.weldTolerance)) return fail(0, "weldTolerance must be >= 0");

    std::vector<glm::dvec3> P; std::vector<uint32_t> I;
    std::vector<Vec2> T; std::vector<long> vertexTex;
    std::vector<std::string> groups{"default"}; std::vector<uint32_t> triGroup; uint32_t currentGroup = 0;
    auto tagTriangles = [&] { triGroup.resize(I.size() / 3, currentGroup); };
    std::istringstream in(text); std::string line; size_t ln = 0;
    while (std::getline(in, line)) {
        ++ln;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::istringstream ls(line); std::string kw; if (!(ls >> kw) || kw[0] == '#') continue;
        if (kw == "v") {
            double x, y, z; if (!(ls >> x >> y >> z)) return fail(ln, "vertex needs 3 coordinates");
            if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) return fail(ln, "non-finite vertex coordinate");
            P.push_back({x, y, z});
        } else if (kw == "f") {
            std::vector<long> f; std::string tok, err;
            while (ls >> tok) {
                long k; if (!obj_detail::parseIndex(tok, (long)P.size(), k, err)) return fail(ln, err); f.push_back(k);
                const long vt = obj_detail::parseTexcoordIndex(tok, (long)T.size());
                if (vt >= 0) { if (vertexTex.size() < P.size()) vertexTex.resize(P.size(), -1); if (vertexTex[k] < 0) vertexTex[k] = vt; }
            }
            if (f.size() < 3) return fail(ln, "face with fewer than 3 vertices");
            if (f.size() == 3) { for (long k : f) I.push_back((uint32_t)k); tagTriangles(); continue; }
            // Polygon: fan-triangulate only if every fan triangle agrees with the Newell normal (convex, consistently wound).
            glm::dvec3 nw(0.0);
            for (size_t q = 0; q < f.size(); ++q) { const auto& a = P[f[q]]; const auto& b = P[f[(q + 1) % f.size()]];
                nw += glm::dvec3((a.y - b.y) * (a.z + b.z), (a.z - b.z) * (a.x + b.x), (a.x - b.x) * (a.y + b.y)); }
            double nl = glm::length(nw); if (!(nl > 0.0)) return fail(ln, "degenerate polygon (zero Newell normal)");
            bool fanValid = true;
            for (size_t q = 1; q + 1 < f.size(); ++q) {
                glm::dvec3 t = glm::cross(P[f[q]] - P[f[0]], P[f[q + 1]] - P[f[0]]);
                if (glm::dot(t, nw) <= 0.0) { fanValid = false; break; }
            }
            if (fanValid) {
                for (size_t q = 1; q + 1 < f.size(); ++q)
                    I.insert(I.end(), {(uint32_t)f[0], (uint32_t)f[q], (uint32_t)f[q + 1]});
            } else if (opt.allowNonConvexTriangulation) {
                if (!obj_detail::triangulateNonConvex(f, P, I))
                    return fail(ln, "non-convex polygon triangulation failed");
            } else {
                return fail(ln, "polygon cannot be fan-triangulated from its first vertex (non-convex); triangulate it before import");
            }
            tagTriangles();
            R.polygonsTriangulated++;
        } else if (kw == "vt") {
            double u = 0.0, v = 0.0; ls >> u >> v; T.push_back(Vec2((float)u, (float)v)); R.ignoredLines++;
        } else if (kw == "g") {
            std::string name; std::getline(ls, name);
            const size_t b = name.find_first_not_of(" \t");
            name = b == std::string::npos ? std::string("default") : name.substr(b);
            auto it = std::find(groups.begin(), groups.end(), name);
            currentGroup = (uint32_t)(it - groups.begin());
            if (it == groups.end()) groups.push_back(name);
            R.ignoredLines++;
        } else if (kw == "vn" || kw == "o" || kw == "s" || kw == "usemtl" || kw == "mtllib" || kw == "l" || kw == "vp") {
            R.ignoredLines++;
        } else {
            return fail(ln, "unsupported OBJ keyword '" + kw + "'");
        }
    }
    if (P.empty() || I.empty()) return fail(0, "no vertices or no faces");

    // Units and axes.
    for (auto& p : P) { p *= opt.unitScale; if (opt.upAxis == UpAxis::Z) p = glm::dvec3(p.x, p.z, -p.y); }

    // Optional welding (O(n^2) is acceptable for the body meshes this targets; documented, not hidden).
    if (opt.weldTolerance > 0.0) {
        std::vector<uint32_t> remap(P.size()); std::vector<glm::dvec3> Q; const double t2 = opt.weldTolerance * opt.weldTolerance;
        for (size_t i = 0; i < P.size(); ++i) {
            uint32_t hit = UINT32_MAX;
            for (size_t j = 0; j < Q.size(); ++j) { glm::dvec3 d = P[i] - Q[j]; if (glm::dot(d, d) <= t2) { hit = (uint32_t)j; break; } }
            if (hit == UINT32_MAX) { hit = (uint32_t)Q.size(); Q.push_back(P[i]); } else R.weldedVertices++;
            remap[i] = hit;
        }
        std::vector<uint32_t> J;
        for (size_t t = 0; t + 2 < I.size(); t += 3) {
            uint32_t a = remap[I[t]], b = remap[I[t + 1]], c = remap[I[t + 2]];
            if (a == b || b == c || c == a) { R.collapsedTrianglesRemoved++; continue; }
            J.insert(J.end(), {a, b, c});
        }
        P.swap(Q); I.swap(J);
        if (I.empty()) return fail(0, "all triangles collapsed by welding");
    }

    R.mesh.vertices.reserve(P.size());
    for (auto& p : P) R.mesh.vertices.push_back(Vec3((float)p.x, (float)p.y, (float)p.z));
    R.mesh.indices = I;
    if (opt.weldTolerance <= 0.0) { R.groupNames = groups; R.triangleGroup = triGroup; }
    if (!vertexTex.empty() && opt.weldTolerance <= 0.0) {
        R.vertexTexcoords.assign(P.size(), Vec2(0.0f));
        for (size_t i = 0; i < vertexTex.size(); ++i) if (vertexTex[i] >= 0) R.vertexTexcoords[i] = T[vertexTex[i]];
    }
    R.mesh.computeNormals();
    R.report = analyzeTriangleMesh(R.mesh.vertices, R.mesh.indices);
    R.ok = true;
    return R;
}

} // namespace clo3d
