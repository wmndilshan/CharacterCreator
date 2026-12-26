// Phase 20 Face Mesh editor (see include/MeshEditor.hpp).
#include "MeshEditor.hpp"
#include "nlohmann/json.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <limits>
#include <numeric>
#include <queue>
#include <unordered_map>

namespace fb {

const char* sculptBrushName(SculptBrush b) {
    static const char* k[6] = {"Grab", "Draw", "Inflate", "Smooth", "Flatten", "Pinch"};
    const int i = int(b);
    return (i >= 0 && i < 6) ? k[i] : "?";
}

namespace {
inline uint64_t ekey(uint32_t a, uint32_t b) { return a < b ? (uint64_t(a) << 32) | b : (uint64_t(b) << 32) | a; }
inline float smoothFalloff(float x) {   // 1 at 0, 0 at 1, C1
    x = std::clamp(x, 0.0f, 1.0f);
    const float s = 1.0f - x * x;
    return s * s;
}
inline glm::vec3 triNormal(const glm::vec3& a, const glm::vec3& b, const glm::vec3& c) {
    glm::vec3 n = glm::cross(b - a, c - a);
    const float l = glm::length(n);
    return l > 1e-20f ? n / l : glm::vec3(0.0f);
}
}  // namespace

const std::string& MeshEditor::regionName(int r) const {
    static const std::string none = "-";
    return (r >= 0 && size_t(r) < regionNames_.size()) ? regionNames_[size_t(r)] : none;
}
bool MeshEditor::regionIsSkin(int r) const { return r >= 0 && size_t(r) < regionSkin_.size() && regionSkin_[size_t(r)]; }

bool MeshEditor::init(const FaceMeshData& mesh, const std::string& regionsPath, std::string& err) {
    ready_ = false;
    nV_ = mesh.restPositions.size();
    if (nV_ == 0) { err = "empty mesh"; return false; }
    tris_.clear();
    tris_.reserve(mesh.sourceFaces.size());
    for (const auto& f : mesh.sourceFaces) {
        const int a = f.corners[0].vIdx, b = f.corners[1].vIdx, c = f.corners[2].vIdx;
        if (a < 0 || b < 0 || c < 0 || size_t(a) >= nV_ || size_t(b) >= nV_ || size_t(c) >= nV_) continue;
        tris_.emplace_back(uint32_t(a), uint32_t(b), uint32_t(c));
    }
    // regions
    vRegion_.assign(nV_, 0);
    regionNames_ = {"Other"};
    regionSkin_ = {0};
    lmTri_.clear();
    lmBary_.clear();
    {
        std::ifstream in(regionsPath);
        if (in) {
            nlohmann::json j;
            try { in >> j; } catch (...) { j = nlohmann::json(); }
            if (j.is_object() && j.value("vertex_count", size_t(0)) == nV_) {
                regionNames_ = j["names"].get<std::vector<std::string>>();
                vRegion_ = j["vertex_region"].get<std::vector<int>>();
                regionSkin_.assign(regionNames_.size(), 0);
                for (int r : j["skin_regions"].get<std::vector<int>>())
                    if (r >= 0 && size_t(r) < regionSkin_.size()) regionSkin_[size_t(r)] = 1;
                if (j.contains("landmarks68")) {
                    const auto& lm = j["landmarks68"];
                    for (size_t i = 0; i < lm["tri"].size(); ++i) {
                        lmTri_.emplace_back(lm["tri"][i][0].get<uint32_t>(), lm["tri"][i][1].get<uint32_t>(), lm["tri"][i][2].get<uint32_t>());
                        lmBary_.emplace_back(lm["bary"][i][0].get<float>(), lm["bary"][i][1].get<float>(), lm["bary"][i][2].get<float>());
                    }
                }
            } else {
                err = "region map does not match the head (vertex count); regions disabled";
            }
        } else {
            err = "no region map " + regionsPath + " (pipeline/build_regions.py); regions disabled";
        }
    }
    if (regionNames_.size() <= 1) {   // fallback: everything is one editable "Head" region
        regionNames_ = {"Other", "Head"};
        regionSkin_ = {0, 1};
        std::fill(vRegion_.begin(), vRegion_.end(), 1);
    }
    regionLocked.assign(regionNames_.size(), 0);
    for (size_t r = 0; r < regionNames_.size(); ++r) regionLocked[r] = regionSkin_[r] ? 0 : 1;
    triSkin_.assign(tris_.size(), 0);
    triClass_.assign(tris_.size(), 1);
    auto seeThrough = [&](int r) {
        const std::string& n = regionName(r);
        return n == "Eyelashes" || n == "Hair cap" || n == "Hair tie";
    };
    for (size_t t = 0; t < tris_.size(); ++t) {
        const auto& f = tris_[t];
        triSkin_[t] = (regionIsSkin(vRegion_[f.x]) + regionIsSkin(vRegion_[f.y]) + regionIsSkin(vRegion_[f.z])) >= 2;
        if (triSkin_[t]) triClass_[t] = 0;
        else if (seeThrough(vRegion_[f.x]) || seeThrough(vRegion_[f.y]) || seeThrough(vRegion_[f.z])) triClass_[t] = 2;
    }
    // adjacency + unique edges
    adj_.assign(nV_, {});
    vTris_.assign(nV_, {});
    std::vector<uint64_t> ek;
    ek.reserve(tris_.size() * 3);
    for (size_t t = 0; t < tris_.size(); ++t) {
        const uint32_t v[3] = {tris_[t].x, tris_[t].y, tris_[t].z};
        for (int k = 0; k < 3; ++k) {
            vTris_[v[k]].push_back(uint32_t(t));
            ek.push_back(ekey(v[k], v[(k + 1) % 3]));
        }
    }
    std::sort(ek.begin(), ek.end());
    ek.erase(std::unique(ek.begin(), ek.end()), ek.end());
    edges_.clear();
    edges_.reserve(ek.size() * 2);
    for (uint64_t e : ek) {
        const uint32_t a = uint32_t(e >> 32), b = uint32_t(e & 0xffffffffu);
        edges_.push_back(a); edges_.push_back(b);
        adj_[a].push_back(b); adj_[b].push_back(a);
    }
    // mirror map on the rest mesh: nearest vertex to (-x, y, z) within 1.5 mm, same component (spatial hash, 2 mm cells)
    {
        const auto& P = mesh.restPositions;
        const float cell = 0.002f;
        auto key = [&](const glm::vec3& p) {
            const int64_t x = int64_t(std::floor(p.x / cell)), y = int64_t(std::floor(p.y / cell)), z = int64_t(std::floor(p.z / cell));
            return (x * 73856093LL) ^ (y * 19349663LL) ^ (z * 83492791LL);
        };
        std::unordered_map<int64_t, std::vector<uint32_t>> grid;
        grid.reserve(nV_);
        for (size_t i = 0; i < nV_; ++i) grid[key(P[i])].push_back(uint32_t(i));
        mirror_.assign(nV_, -1);
        size_t found = 0;
        for (size_t i = 0; i < nV_; ++i) {
            const glm::vec3 q(-P[i].x, P[i].y, P[i].z);
            float best = 0.0015f * 0.0015f;
            int bi = -1;
            for (int dx = -1; dx <= 1; ++dx)
                for (int dy = -1; dy <= 1; ++dy)
                    for (int dz = -1; dz <= 1; ++dz) {
                        auto it = grid.find(key(q + glm::vec3(dx, dy, dz) * cell));
                        if (it == grid.end()) continue;
                        for (uint32_t j : it->second) {
                            const glm::vec3 d = P[j] - q;
                            const float dd = glm::dot(d, d);
                            if (dd < best && regionIsSkin(vRegion_[j]) == regionIsSkin(vRegion_[i])) { best = dd; bi = int(j); }
                        }
                    }
            mirror_[i] = bi;
            if (bi >= 0) ++found;
        }
        mirrorCoverage_ = float(found) / float(nV_);
    }
    restN_.resize(tris_.size());
    for (size_t t = 0; t < tris_.size(); ++t)
        restN_[t] = triNormal(mesh.restPositions[tris_[t].x], mesh.restPositions[tris_[t].y], mesh.restPositions[tris_[t].z]);
    selV.assign(nV_, 0);
    selF.assign(tris_.size(), 0);
    selE.clear();
    layer.assign(nV_, glm::vec3(0.0f));
    buildBVH(mesh.currentPositions.size() == nV_ ? mesh.currentPositions : mesh.restPositions);
    ready_ = true;
    return true;
}

glm::vec3 MeshEditor::landmark(const std::vector<glm::vec3>& pos, int i) const {
    const auto& t = lmTri_[size_t(i)];
    const auto& b = lmBary_[size_t(i)];
    return pos[t.x] * b.x + pos[t.y] * b.y + pos[t.z] * b.z;
}

// ------------------------------------------------------------------ BVH
int MeshEditor::buildNode(const std::vector<glm::vec3>& cent, int start, int count, int depth) {
    const int idx = int(nodes_.size());
    nodes_.push_back(Node{});
    if (count <= 8 || depth > 40) {
        nodes_[size_t(idx)].start = start;
        nodes_[size_t(idx)].count = count;
        return idx;
    }
    glm::vec3 lo(1e9f), hi(-1e9f);
    for (int i = start; i < start + count; ++i) { lo = glm::min(lo, cent[triOrder_[size_t(i)]]); hi = glm::max(hi, cent[triOrder_[size_t(i)]]); }
    const glm::vec3 ext = hi - lo;
    const int axis = (ext.x > ext.y && ext.x > ext.z) ? 0 : (ext.y > ext.z ? 1 : 2);
    const int mid = start + count / 2;
    std::nth_element(triOrder_.begin() + start, triOrder_.begin() + mid, triOrder_.begin() + start + count,
                     [&](uint32_t a, uint32_t b) { return cent[a][axis] < cent[b][axis]; });
    const int l = buildNode(cent, start, mid - start, depth + 1);
    const int r = buildNode(cent, mid, start + count - mid, depth + 1);
    nodes_[size_t(idx)].left = l;
    nodes_[size_t(idx)].right = r;
    return idx;
}

void MeshEditor::buildBVH(const std::vector<glm::vec3>& pos) {
    std::vector<glm::vec3> cent(tris_.size());
    for (size_t t = 0; t < tris_.size(); ++t) cent[t] = (pos[tris_[t].x] + pos[tris_[t].y] + pos[tris_[t].z]) / 3.0f;
    triOrder_.resize(tris_.size());
    std::iota(triOrder_.begin(), triOrder_.end(), 0u);
    nodes_.clear();
    nodes_.reserve(tris_.size() / 2);
    if (!tris_.empty()) buildNode(cent, 0, int(tris_.size()), 0);
    refit(pos);
}

void MeshEditor::refit(const std::vector<glm::vec3>& pos) {
    if (pos.size() != nV_) return;
    // children are always created after their parent: a reverse sweep refits bottom-up
    for (size_t k = nodes_.size(); k-- > 0;) {
        Node& n = nodes_[k];
        if (n.left < 0) {
            n.lo = glm::vec3(1e9f); n.hi = glm::vec3(-1e9f);
            for (int i = n.start; i < n.start + n.count; ++i) {
                const auto& f = tris_[triOrder_[size_t(i)]];
                for (uint32_t v : {f.x, f.y, f.z}) { n.lo = glm::min(n.lo, pos[v]); n.hi = glm::max(n.hi, pos[v]); }
            }
        } else {
            n.lo = glm::min(nodes_[size_t(n.left)].lo, nodes_[size_t(n.right)].lo);
            n.hi = glm::max(nodes_[size_t(n.left)].hi, nodes_[size_t(n.right)].hi);
        }
    }
}

// Nearest ray / triangle intersection through the BVH. excludeV >= 0 skips the triangles incident to that vertex (the
// visibility test of a vertex); skinOnly skips see-through triangles (lashes, hair cap). Returns the triangle index or -1.
int MeshEditor::intersect(const std::vector<glm::vec3>& pos, const glm::vec3& ro, const glm::vec3& rd, bool skinOnly, float tMax,
                          int excludeV, float& tOut, glm::vec3& baryOut) const {
    float tBest = tMax;
    int triBest = -1;
    const glm::vec3 inv(1.0f / (std::abs(rd.x) > 1e-12f ? rd.x : 1e-12f), 1.0f / (std::abs(rd.y) > 1e-12f ? rd.y : 1e-12f),
                        1.0f / (std::abs(rd.z) > 1e-12f ? rd.z : 1e-12f));
    int stack[128];
    int sp = 0;
    stack[sp++] = 0;
    while (sp > 0) {
        const Node& n = nodes_[size_t(stack[--sp])];
        const glm::vec3 t0 = (n.lo - ro) * inv, t1 = (n.hi - ro) * inv;
        const glm::vec3 tmin = glm::min(t0, t1), tmax = glm::max(t0, t1);
        const float tn = std::max(std::max(tmin.x, tmin.y), std::max(tmin.z, 0.0f));
        const float tf = std::min(std::min(tmax.x, tmax.y), tmax.z);
        if (tn > tf || tn > tBest) continue;
        if (n.left >= 0) {
            if (sp + 2 <= 128) { stack[sp++] = n.left; stack[sp++] = n.right; }
            continue;
        }
        for (int i = n.start; i < n.start + n.count; ++i) {
            const uint32_t t = triOrder_[size_t(i)];
            if (skinOnly && triClass_[t] == 2) continue;   // lashes / hair cap: click through to the skin
            if (excludeV >= 0 && (int(tris_[t].x) == excludeV || int(tris_[t].y) == excludeV || int(tris_[t].z) == excludeV)) continue;
            // Moller-Trumbore in double precision: the ray starts ~0.6 m away and triangles are sub-millimetre, so float
            // barycentrics err by ~1e-4 and a ray through a shared vertex slipped between all its triangles (Phase 20 test)
            const glm::dvec3 a(pos[tris_[t].x]), bb(pos[tris_[t].y]), c(pos[tris_[t].z]), rdd(rd), rod(ro);
            const glm::dvec3 e1 = bb - a, e2 = c - a, p = glm::cross(rdd, e2);
            const double det = glm::dot(e1, p);
            if (std::abs(det) < 1e-20) continue;
            const double id = 1.0 / det;
            const glm::dvec3 s = rod - a;
            const double u = glm::dot(s, p) * id;
            constexpr double kEps = 1e-6;
            if (u < -kEps || u > 1.0 + kEps) continue;
            const glm::dvec3 q = glm::cross(s, e1);
            const double v = glm::dot(rdd, q) * id;
            if (v < -kEps || u + v > 1.0 + kEps) continue;
            const float tt = float(glm::dot(e2, q) * id);
            if (tt <= 1e-6f || tt >= tBest) continue;
            tBest = tt;
            triBest = int(t);
            baryOut = glm::vec3(float(1.0 - u - v), float(u), float(v));
        }
    }
    tOut = tBest;
    return triBest;
}

MeshPickHit MeshEditor::pick(const std::vector<glm::vec3>& pos, const glm::vec3& ro, const glm::vec3& rd, bool skinOnly,
                             float snapTolRad) const {
    MeshPickHit best;
    if (!ready_ || pos.size() != nV_ || nodes_.empty()) return best;
    float tHit = 0.0f;
    glm::vec3 bary(0.0f);
    int tri = intersect(pos, ro, rd, skinOnly, std::numeric_limits<float>::max(), -1, tHit, bary);
    // skin-only: an eyeball / mouth-interior surface in front blocks the ray (never select skin hidden behind it); only a
    // skin vertex in front of that surface (the lid margin over the eye) can still be snapped to below
    const bool blocked = tri >= 0 && skinOnly && triClass_[size_t(tri)] == 1;

    // Silhouette snap: a vertex on a silhouette fold or an open rim (eyelid margin, ear helix, nostril) is the edge of the
    // visible surface, and a ray aimed exactly at it can pass a hair outside its triangles: float viewport coordinates
    // place it ~1e-8 m off the vertex, more than the barycentric tolerance on a sub-millimetre triangle. The ray then
    // goes on to a surface far behind (Girl upper eyelid v815 hit the socket 7 mm deeper). A vertex within snapTolRad
    // (about half a pixel) of the ray that is NEARER than whatever the ray hit, or hit when the ray hit nothing, and that
    // nothing occludes from the camera, is the visible surface point there. Interior vertices never qualify: the ray hits
    // their own triangles at the vertex, not behind it.
    int snapV = -1;
    float snapT = 0.0f;
    if (snapTolRad > 0.0f) {
        const float tLimit = tri >= 0 ? tHit * (1.0f - 1e-4f) : std::numeric_limits<float>::max();
        float bestAng = snapTolRad;
        for (size_t v = 0; v < nV_; ++v) {
            const glm::vec3 d = pos[v] - ro;
            const float tv = glm::dot(d, rd);
            if (tv <= 1e-4f || tv >= tLimit) continue;
            const float ang = glm::length(d - rd * tv) / tv;
            if (ang >= bestAng) continue;
            bool usable = false;   // part of a pickable surface (skin-only: a skin triangle uses it)
            for (uint32_t t : vTris_[v]) usable |= !skinOnly || triClass_[t] == 0;
            if (!usable) continue;
            bestAng = ang;
            snapV = int(v);
            snapT = tv;
        }
        if (snapV >= 0) {   // visibility: nothing between the camera and the vertex except its own triangles
            const glm::vec3 to = pos[size_t(snapV)] - ro;
            const float dist = glm::length(to);
            float tOcc = 0.0f;
            glm::vec3 bOcc(0.0f);
            const int occ = intersect(pos, ro, to / dist, skinOnly, dist * (1.0f - 1e-4f), snapV, tOcc, bOcc);
            if (occ >= 0) snapV = -1;
        }
    }
    if (snapV >= 0) {
        // the incident triangle that faces the camera most is the one the click lands on
        int bt = -1;
        float bf = -1.0f;
        for (uint32_t t : vTris_[size_t(snapV)]) {
            if (skinOnly && triClass_[t] != 0) continue;
            const glm::vec3 n = triNormal(pos[tris_[t].x], pos[tris_[t].y], pos[tris_[t].z]);
            const float f = std::abs(glm::dot(n, rd));
            if (f > bf) { bf = f; bt = int(t); }
        }
        if (bt < 0) bt = int(vTris_[size_t(snapV)].front());
        tri = bt;
        tHit = snapT;
        const auto& f = tris_[size_t(tri)];
        bary = glm::vec3(int(f.x) == snapV ? 1.0f : 0.0f, int(f.y) == snapV ? 1.0f : 0.0f, int(f.z) == snapV ? 1.0f : 0.0f);
    }
    if (tri < 0 || (blocked && snapV < 0)) return best;
    best.hit = true;
    best.tri = tri;
    best.t = tHit;
    best.bary = bary;
    best.snapped = snapV >= 0;
    const auto& f = tris_[size_t(best.tri)];
    const glm::vec3 &a = pos[f.x], &b = pos[f.y], &c = pos[f.z];
    best.pos = snapV >= 0 ? pos[size_t(snapV)] : ro + rd * best.t;
    best.normal = triNormal(a, b, c);
    if (glm::dot(best.normal, rd) > 0.0f) best.normal = -best.normal;   // facing the viewer
    const uint32_t v[3] = {f.x, f.y, f.z};
    int k = 0;
    if (best.bary.y > best.bary[k]) k = 1;
    if (best.bary.z > best.bary[k]) k = 2;
    best.vertex = int(v[k]);
    // nearest edge: the edge opposite the smallest barycentric weight
    int m = 0;
    if (best.bary.y < best.bary[m]) m = 1;
    if (best.bary.z < best.bary[m]) m = 2;
    best.edgeA = int(v[(m + 1) % 3]);
    best.edgeB = int(v[(m + 2) % 3]);
    best.region = vRegion_[size_t(best.vertex)];
    return best;
}

void MeshEditor::viewRay(const glm::mat4& proj, const glm::mat4& view, const glm::mat4& model, double ndcX, double ndcY,
                         glm::vec3& ro, glm::vec3& rd) {
    // double precision: in float, inverse(P * V * M) and the far-plane point (tens of metres away) put sub-millimetre
    // errors on a ray that has to pass through sub-millimetre triangles
    const glm::dmat4 inv = glm::inverse(glm::dmat4(proj) * glm::dmat4(view) * glm::dmat4(model));
    glm::dvec4 a = inv * glm::dvec4(ndcX, ndcY, -1.0, 1.0), b = inv * glm::dvec4(ndcX, ndcY, 1.0, 1.0);
    a /= a.w;
    b /= b.w;
    ro = glm::vec3(glm::dvec3(a));
    rd = glm::vec3(glm::normalize(glm::dvec3(b) - glm::dvec3(a)));
}

glm::dvec3 MeshEditor::projectNdc(const glm::mat4& proj, const glm::mat4& view, const glm::mat4& model, const glm::vec3& p) {
    const glm::dvec4 c = glm::dmat4(proj) * glm::dmat4(view) * glm::dmat4(model) * glm::dvec4(glm::dvec3(p), 1.0);
    return glm::dvec3(c.x / c.w, c.y / c.w, c.w);
}

// ------------------------------------------------------------------ selection
void MeshEditor::clearSelection() {
    std::fill(selV.begin(), selV.end(), 0);
    std::fill(selF.begin(), selF.end(), 0);
    selE.clear();
}

void MeshEditor::select(const MeshPickHit& h, bool add, bool subtract) {
    if (!h.hit) { if (!add && !subtract) clearSelection(); return; }
    if (!add && !subtract) clearSelection();
    const uint8_t val = subtract ? 0 : 1;
    switch (mode) {
        case MeshSelMode::Vertex: selV[size_t(h.vertex)] = val; break;
        case MeshSelMode::Face: selF[size_t(h.tri)] = val; break;
        case MeshSelMode::Edge: {
            const uint64_t e = ekey(uint32_t(h.edgeA), uint32_t(h.edgeB));
            auto it = std::find(selE.begin(), selE.end(), e);
            if (subtract) { if (it != selE.end()) selE.erase(it); }
            else if (it == selE.end()) selE.push_back(e);
            break;
        }
        case MeshSelMode::Region: selectRegion(h.region, true, subtract); break;
    }
}

void MeshEditor::selectRegion(int r, bool add, bool subtract) {
    if (!add && !subtract) clearSelection();
    for (size_t i = 0; i < nV_; ++i)
        if (vRegion_[i] == r) selV[i] = subtract ? 0 : 1;
}

void MeshEditor::selectAll(bool skinOnly) {
    clearSelection();
    for (size_t i = 0; i < nV_; ++i) selV[i] = (!skinOnly || regionIsSkin(vRegion_[i])) ? 1 : 0;
}

void MeshEditor::growSelection() {
    std::vector<int> cur = selectionVertices();
    for (int v : cur) for (uint32_t n : adj_[size_t(v)]) selV[n] = 1;
    for (int v : cur) selV[size_t(v)] = 1;
}

void MeshEditor::shrinkSelection() {
    std::vector<int> cur = selectionVertices();
    std::vector<uint8_t> keep(nV_, 0);
    for (int v : cur) {
        bool interior = true;
        for (uint32_t n : adj_[size_t(v)]) {
            bool in = selV[n];
            if (!in) { interior = false; break; }
        }
        keep[size_t(v)] = interior;
    }
    clearSelection();
    selV = keep;
}

std::vector<int> MeshEditor::selectionVertices() const {
    std::vector<uint8_t> m(selV);
    for (size_t t = 0; t < selF.size(); ++t)
        if (selF[t]) { m[tris_[t].x] = m[tris_[t].y] = m[tris_[t].z] = 1; }
    for (uint64_t e : selE) { m[size_t(e >> 32)] = 1; m[size_t(e & 0xffffffffu)] = 1; }
    std::vector<int> out;
    for (size_t i = 0; i < m.size(); ++i) if (m[i]) out.push_back(int(i));
    return out;
}

int MeshEditor::selectedVertexCount() const { return int(selectionVertices().size()); }
int MeshEditor::selectedFaceCount() const { return int(std::count(selF.begin(), selF.end(), uint8_t(1))); }

glm::vec3 MeshEditor::selectionCentroid(const std::vector<glm::vec3>& pos) const {
    const auto vs = selectionVertices();
    glm::vec3 c(0.0f);
    for (int v : vs) c += pos[size_t(v)];
    return vs.empty() ? c : c / float(vs.size());
}

std::vector<float> MeshEditor::softWeights(const std::vector<glm::vec3>& pos, float radiusMm) const {
    std::vector<float> w(nV_, 0.0f);
    const auto vs = selectionVertices();
    for (int v : vs) w[size_t(v)] = 1.0f;
    const float R = radiusMm * 0.001f;
    if (R <= 0.0f || vs.empty()) return w;
    // multi-source Dijkstra over mesh edges (geodesic approximation), weight from geodesic distance
    std::vector<float> dist(nV_, std::numeric_limits<float>::max());
    using QE = std::pair<float, uint32_t>;
    std::priority_queue<QE, std::vector<QE>, std::greater<QE>> q;
    for (int v : vs) { dist[size_t(v)] = 0.0f; q.push({0.0f, uint32_t(v)}); }
    while (!q.empty()) {
        auto [d, v] = q.top();
        q.pop();
        if (d > dist[v] || d > R) continue;
        for (uint32_t n : adj_[v]) {
            const float nd = d + glm::length(pos[n] - pos[v]);
            if (nd < dist[n] && nd <= R) { dist[n] = nd; q.push({nd, n}); }
        }
    }
    for (size_t i = 0; i < nV_; ++i)
        if (dist[i] <= R) w[i] = std::max(w[i], smoothFalloff(dist[i] / R));
    return w;
}

// ------------------------------------------------------------------ sculpt layer
void MeshEditor::loadLayer(const HeadSculptParams& sc) {
    layer.assign(nV_, glm::vec3(0.0f));
    for (size_t k = 0; k < sc.meshIdx.size() && k < sc.meshDelta.size(); ++k)
        if (sc.meshIdx[k] < nV_) layer[sc.meshIdx[k]] = sc.meshDelta[k];
}

void MeshEditor::storeLayer(HeadSculptParams& sc) const {
    sc.meshIdx.clear();
    sc.meshDelta.clear();
    for (size_t i = 0; i < layer.size(); ++i)
        if (glm::dot(layer[i], layer[i]) > 1e-14f) { sc.meshIdx.push_back(uint32_t(i)); sc.meshDelta.push_back(layer[i]); }
}

bool MeshEditor::editable(uint32_t v) const {
    const int r = vRegion_[v];
    return r >= 0 && size_t(r) < regionLocked.size() && !regionLocked[size_t(r)];
}

void MeshEditor::addOffset(uint32_t v, const glm::vec3& d) {
    glm::vec3 o = layer[v] + d;
    const float lim = brush.maxOffsetMm * 0.001f;
    const float l = glm::length(o);
    if (l > lim) o *= lim / l;
    layer[v] = o;
}

void MeshEditor::beginStroke(const std::vector<glm::vec3>& pos, const MeshPickHit& h) {
    stroking_ = true;
    foldReverts_ = 0;
    strokeN0_.resize(tris_.size());
    for (size_t t = 0; t < tris_.size(); ++t) strokeN0_[t] = triNormal(pos[tris_[t].x], pos[tris_[t].y], pos[tris_[t].z]);
    grabIds_.clear(); grabW_.clear(); grabMirror_.clear();
    if (brush.type == SculptBrush::Grab && h.hit) {
        const float R = brush.radiusMm * 0.001f;
        for (size_t i = 0; i < nV_; ++i) {
            if (!editable(uint32_t(i))) continue;
            const float d = glm::length(pos[i] - h.pos);
            if (d >= R) continue;
            grabIds_.push_back(uint32_t(i));
            grabW_.push_back(smoothFalloff(d / R));
            grabMirror_.push_back(brush.symmetry ? mirror_[i] : -1);
        }
    }
}

void MeshEditor::foldGuard(const std::vector<glm::vec3>& pos, const std::vector<uint32_t>& moved, const std::vector<glm::vec3>& before) {
    // positions after this dab = pos + (layer - layer before the dab). A triangle is folded when it turned > ~85 deg from
    // the stroke start or from the unsculpted surface and the dab made it worse. Reverting only the folded triangles'
    // vertices can fold a neighbour (mixed reverted / moved corners), so iterate; if folds remain, revert the whole dab.
    std::unordered_map<uint32_t, glm::vec3> beforeOf;
    beforeOf.reserve(moved.size());
    for (size_t k = moved.size(); k-- > 0;) beforeOf[moved[k]] = before[k];   // earliest "before" wins (mirror double-touch)
    auto P = [&](uint32_t v) {
        auto it = beforeOf.find(v);
        return it == beforeOf.end() ? pos[v] : pos[v] + (layer[v] - it->second);
    };
    std::vector<uint32_t> cand;
    cand.reserve(moved.size() * 6);
    for (const auto& kv : beforeOf)
        for (uint32_t t : vTris_[kv.first]) cand.push_back(t);
    std::sort(cand.begin(), cand.end());
    cand.erase(std::unique(cand.begin(), cand.end()), cand.end());
    auto folded = [&](uint32_t t) {
        const glm::vec3 n = triNormal(P(tris_[t].x), P(tris_[t].y), P(tris_[t].z));
        const glm::vec3 n0 = triNormal(pos[tris_[t].x], pos[tris_[t].y], pos[tris_[t].z]);
        const float dRest = glm::dot(n, restN_[t]), dStart = glm::dot(n, strokeN0_[t]);
        const bool worse = dRest < glm::dot(n0, restN_[t]) - 1e-5f || dStart < glm::dot(n0, strokeN0_[t]) - 1e-5f;
        return (dRest < 0.08f || dStart < 0.08f || glm::length(n) < 0.5f) && worse;
    };
    bool any = false;
    for (int it = 0; it < 12; ++it) {
        std::vector<uint32_t> revert;
        for (uint32_t t : cand)
            if (folded(t)) { revert.push_back(tris_[t].x); revert.push_back(tris_[t].y); revert.push_back(tris_[t].z); }
        if (revert.empty()) { if (any) ++foldReverts_; return; }
        any = true;
        for (uint32_t v : revert) {
            auto f = beforeOf.find(v);
            if (f != beforeOf.end()) layer[v] = f->second;
        }
    }
    for (const auto& kv : beforeOf) layer[kv.first] = kv.second;   // still folded: drop the whole dab
    ++foldReverts_;
}

int MeshEditor::strokeDab(const std::vector<glm::vec3>& pos, const MeshPickHit& h, const glm::vec3& grabDelta) {
    if (!ready_ || pos.size() != nV_) return 0;
    std::vector<uint32_t> moved;
    std::vector<glm::vec3> before;
    auto touch = [&](uint32_t v) { moved.push_back(v); before.push_back(layer[v]); };
    const float sgn = brush.invert ? -1.0f : 1.0f;
    if (brush.type == SculptBrush::Grab) {
        for (size_t k = 0; k < grabIds_.size(); ++k) {
            touch(grabIds_[k]);
            addOffset(grabIds_[k], grabDelta * grabW_[k]);
            const int m = grabMirror_[k];
            if (m >= 0 && uint32_t(m) != grabIds_[k] && editable(uint32_t(m))) {
                touch(uint32_t(m));
                addOffset(uint32_t(m), glm::vec3(-grabDelta.x, grabDelta.y, grabDelta.z) * grabW_[k]);
            }
        }
        foldGuard(pos, moved, before);
        return int(moved.size());
    }
    if (!h.hit) return 0;
    const float R = brush.radiusMm * 0.001f;
    const float step = 0.00035f * brush.strength;   // 0.35 mm per dab at full strength
    auto dab = [&](const glm::vec3& c, const glm::vec3& n, bool mirrored) {
        for (size_t i = 0; i < nV_; ++i) {
            const glm::vec3 d = pos[i] - c;
            const float dist = glm::length(d);
            if (dist >= R || !editable(uint32_t(i))) continue;
            if (mirrored && mirror_[i] < 0) continue;
            const float w = smoothFalloff(dist / R);
            // vertex normal from incident triangles (current mesh)
            glm::vec3 vn(0.0f);
            for (uint32_t t : vTris_[i]) vn += glm::cross(pos[tris_[t].y] - pos[tris_[t].x], pos[tris_[t].z] - pos[tris_[t].x]);
            const float vl = glm::length(vn);
            vn = vl > 1e-20f ? vn / vl : n;
            if (glm::dot(vn, n) < 0.0f) vn = -vn;   // OBJ winding is not guaranteed consistent
            if (brush.frontOnly && glm::dot(vn, n) < 0.2f) continue;
            glm::vec3 off(0.0f);
            switch (brush.type) {
                case SculptBrush::Draw: off = n * (step * w * sgn); break;
                case SculptBrush::Inflate: off = vn * (step * w * sgn); break;
                case SculptBrush::Smooth: {
                    glm::vec3 avg(0.0f);
                    for (uint32_t a : adj_[i]) avg += pos[a];
                    if (!adj_[i].empty()) off = (avg / float(adj_[i].size()) - pos[i]) * (0.5f * brush.strength * w);
                    break;
                }
                case SculptBrush::Flatten: off = -n * (glm::dot(d, n) * 0.25f * brush.strength * w); break;
                case SculptBrush::Pinch: {
                    const glm::vec3 tan = -(d - n * glm::dot(d, n));
                    off = tan * (0.08f * brush.strength * w * sgn);
                    break;
                }
                default: break;
            }
            touch(uint32_t(i));
            addOffset(uint32_t(i), off);
        }
    };
    dab(h.pos, h.normal, false);
    if (brush.symmetry && std::abs(h.pos.x) > 0.0005f) {
        dab(glm::vec3(-h.pos.x, h.pos.y, h.pos.z), glm::vec3(-h.normal.x, h.normal.y, h.normal.z), true);
    }
    foldGuard(pos, moved, before);
    return int(moved.size());
}

void MeshEditor::endStroke() { stroking_ = false; grabIds_.clear(); grabW_.clear(); grabMirror_.clear(); }

int MeshEditor::transformSelection(const std::vector<glm::vec3>& pos, const glm::vec3& translate, float scale, float softRadiusMm) {
    const std::vector<float> w = softWeights(pos, softRadiusMm);
    const glm::vec3 c = selectionCentroid(pos);
    std::vector<glm::vec3> n0(tris_.size());
    for (size_t t = 0; t < tris_.size(); ++t) n0[t] = triNormal(pos[tris_[t].x], pos[tris_[t].y], pos[tris_[t].z]);
    strokeN0_ = n0;
    std::vector<uint32_t> moved;
    std::vector<glm::vec3> before;
    for (size_t i = 0; i < nV_; ++i) {
        if (w[i] <= 0.0f || !editable(uint32_t(i))) continue;
        moved.push_back(uint32_t(i));
        before.push_back(layer[i]);
        const glm::vec3 target = c + (pos[i] - c) * scale + translate;
        addOffset(uint32_t(i), (target - pos[i]) * w[i]);
    }
    foldGuard(pos, moved, before);
    return int(moved.size());
}

std::vector<float> MeshEditor::surfaceDistance(const std::vector<glm::vec3>& pos, int from, float R) const {
    std::vector<float> dist(nV_, std::numeric_limits<float>::max());
    using QE = std::pair<float, uint32_t>;
    std::priority_queue<QE, std::vector<QE>, std::greater<QE>> q;
    dist[size_t(from)] = 0.0f;
    q.push({0.0f, uint32_t(from)});
    while (!q.empty()) {
        auto [d, v] = q.top();
        q.pop();
        if (d > dist[v]) continue;
        for (uint32_t n : adj_[v]) {
            const float nd = d + glm::length(pos[n] - pos[v]);
            if (nd < dist[n] && nd <= R) { dist[n] = nd; q.push({nd, n}); }
        }
    }
    return dist;
}

int MeshEditor::markerIndex(const std::string& id) const {
    for (size_t i = 0; i < markers.size(); ++i) if (markers[i].id == id) return int(i);
    return -1;
}

int MeshEditor::addMarker(int vertex, const std::string& name) {
    if (vertex < 0 || size_t(vertex) >= nV_) return -1;
    for (size_t i = 0; i < markers.size(); ++i) if (markers[i].v == vertex) return int(i);
    Marker m;
    int n = 1;
    do { m.id = "point_" + std::to_string(n++); } while (markerIndex(m.id) >= 0);
    m.name = name.empty() ? "Point " + std::to_string(n - 1) : name;
    m.v = vertex;
    m.custom = true;
    markers.push_back(m);
    return int(markers.size()) - 1;
}

void MeshEditor::buildMarkers(const std::vector<glm::vec3>& P) {
    markers.clear();
    if (!hasLandmarks() || P.size() != nV_) return;
    auto lm = [&](int i) { return landmark(P, i); };
    auto nearest = [&](const glm::vec3& p) {
        int best = -1;
        float bd = 1e9f;
        for (size_t i = 0; i < nV_; ++i) {
            const int r = vRegion_[i];
            if (r < 0 || !regionIsSkin(r)) continue;
            const float d = glm::dot(P[i] - p, P[i] - p);
            if (d < bd) { bd = d; best = int(i); }
        }
        return best;
    };
    auto add = [&](const char* id, const char* name, const glm::vec3& p) {
        const int v = nearest(p);
        if (v < 0) return;
        for (const auto& m : markers) if (m.v == v) return;
        markers.push_back({id, name, v, false, false});
    };
    // both sides from one point: the right one is the mirror vertex where the mesh has it
    auto pair = [&](const char* id, const char* name, const glm::vec3& left, const glm::vec3& right) {
        const std::string li = std::string("left_") + id, ri = std::string("right_") + id;
        const std::string ln = std::string("Left ") + name, rn = std::string("Right ") + name;
        const int v = nearest(left);
        if (v < 0) return;
        const int m = mirrorOf(v);
        add(li.c_str(), ln.c_str(), left);
        add(ri.c_str(), rn.c_str(), m >= 0 ? P[size_t(m)] : right);
    };
    const glm::vec3 bridge = lm(27), chin = lm(8);
    const float face = std::max(0.05f, bridge.y - chin.y);
    add("forehead", "Forehead", bridge + glm::vec3(0.0f, 0.42f * face, 0.0f));
    add("brow_centre", "Between the brows", bridge + glm::vec3(0.0f, 0.11f * face, 0.0f));
    add("nose_root", "Nose root", bridge);
    add("nose_bridge", "Nose bridge", lm(28));
    add("nose_tip", "Nose tip", lm(30));
    add("nose_base", "Under the nose", lm(33));
    add("upper_lip", "Upper lip", lm(51));
    add("lower_lip", "Lower lip", lm(57));
    add("chin_crease", "Chin crease", 0.55f * lm(57) + 0.45f * chin);
    add("chin", "Chin", 0.25f * lm(57) + 0.75f * chin);
    add("chin_bottom", "Under the chin", chin);
    pair("nose_wing", "nose wing", lm(35), lm(31));
    pair("mouth_corner", "mouth corner", lm(54), lm(48));
    pair("brow_peak", "brow peak", lm(24), lm(19));
    pair("brow_tail", "brow tail", lm(26), lm(17));
    pair("eye_inner", "inner eye corner", lm(42), lm(39));
    pair("eye_outer", "outer eye corner", lm(45), lm(36));
    pair("under_eye", "under eye", 0.5f * (lm(46) + lm(47)) - glm::vec3(0, 0.11f * face, 0), 0.5f * (lm(40) + lm(41)) - glm::vec3(0, 0.11f * face, 0));
    pair("cheekbone", "cheekbone", 0.62f * lm(45) + 0.38f * lm(14) - glm::vec3(0, 0.12f * face, 0), 0.62f * lm(36) + 0.38f * lm(2) - glm::vec3(0, 0.12f * face, 0));
    pair("cheek", "cheek", 0.55f * lm(54) + 0.45f * lm(13) + glm::vec3(0, 0.08f * face, 0), 0.55f * lm(48) + 0.45f * lm(3) + glm::vec3(0, 0.08f * face, 0));
    pair("temple", "temple", lm(16) + glm::vec3(0, 0.25f * face, 0), lm(0) + glm::vec3(0, 0.25f * face, 0));
    pair("jaw_angle", "jaw angle", lm(12), lm(4));
    pair("jaw", "jaw line", lm(10), lm(6));
}

int MeshEditor::moveMarker(const std::vector<glm::vec3>& pos, int i, const glm::vec3& offsetMm, const MarkerMove& o) {
    if (i < 0 || size_t(i) >= markers.size() || pos.size() != nV_) return 0;
    const float lim = brush.maxOffsetMm;
    glm::vec3 want = offsetMm;
    if (glm::length(want) > lim) want *= lim / glm::length(want);
    struct Point { int v; glm::vec3 d; };
    std::vector<Point> pt;
    auto put = [&](int v, const glm::vec3& d) { for (auto& p : pt) if (p.v == v) return; pt.push_back({v, d}); };
    const int v0 = markers[size_t(i)].v;
    if (!editable(uint32_t(v0))) return 0;
    put(v0, want * 0.001f - layer[size_t(v0)]);
    if (o.symmetry) {
        // the marker of the same name on the other side; for the rest the mirror vertex, which uneven heads do not always have
        const std::string& id = markers[size_t(i)].id;
        const int other = id.rfind("left_", 0) == 0 ? markerIndex("right_" + id.substr(5)) : id.rfind("right_", 0) == 0 ? markerIndex("left_" + id.substr(6)) : -1;
        const int m = other >= 0 ? markers[size_t(other)].v : mirrorOf(v0);
        bool held = false;
        for (const auto& k : markers) held = held || (k.v == m && k.pinned);
        if (m >= 0 && m != v0 && !held && editable(uint32_t(m))) put(m, glm::vec3(-want.x, want.y, want.z) * 0.001f - layer[size_t(m)]);
        else if (m == v0) pt[0].d.x = want.x * 0.001f - layer[size_t(v0)].x;
    }
    if (glm::length(pt[0].d) < 1e-7f && (pt.size() < 2 || glm::length(pt[1].d) < 1e-7f)) return 0;
    const size_t moving = pt.size();
    const float R = std::max(3.0f, o.reachMm) * 0.001f;
    std::vector<std::vector<float>> dist;
    for (size_t k = 0; k < moving; ++k) dist.push_back(surfaceDistance(pos, pt[k].v, R));
    for (const auto& m : markers) {      // what has to stay
        if (!m.pinned && !o.stabilise) continue;
        bool near = false;
        for (size_t k = 0; k < moving; ++k) near = near || dist[k][size_t(m.v)] <= R;
        if (!near) continue;
        const size_t n = pt.size();
        put(m.v, glm::vec3(0.0f));
        if (pt.size() > n) dist.push_back(surfaceDistance(pos, m.v, R));
    }
    // smooth bumps around every point, scaled so that together they give each point exactly its own move
    const size_t n = pt.size();
    auto bump = [&](float d) { const float t = d / R; return t >= 1.0f ? 0.0 : double(std::pow(1.0f - t, 4.0f) * (4.0f * t + 1.0f)); };
    std::vector<double> A(n * (n + 3), 0.0);
    auto at = [&](size_t r, size_t c) -> double& { return A[r * (n + 3) + c]; };
    for (size_t r = 0; r < n; ++r) {
        for (size_t c = 0; c < n; ++c) at(r, c) = bump(0.5f * (dist[c][size_t(pt[r].v)] < 1e8f ? dist[c][size_t(pt[r].v)] : 1e8f) + 0.5f * (dist[r][size_t(pt[c].v)] < 1e8f ? dist[r][size_t(pt[c].v)] : 1e8f)) + (r == c ? 1e-4 : 0.0);
        for (int k = 0; k < 3; ++k) at(r, n + size_t(k)) = double(pt[r].d[k]);
    }
    for (size_t c = 0; c < n; ++c) {     // elimination with the largest pivot
        size_t p = c;
        for (size_t r = c + 1; r < n; ++r) if (std::abs(at(r, c)) > std::abs(at(p, c))) p = r;
        if (std::abs(at(p, c)) < 1e-9) return 0;
        for (size_t k = 0; k < n + 3; ++k) std::swap(at(c, k), at(p, k));
        for (size_t r = 0; r < n; ++r) {
            if (r == c) continue;
            const double f = at(r, c) / at(c, c);
            if (f != 0.0) for (size_t k = c; k < n + 3; ++k) at(r, k) -= f * at(c, k);
        }
    }
    std::vector<glm::vec3> field(nV_, glm::vec3(0.0f));
    std::vector<uint32_t> moved;
    for (size_t v = 0; v < nV_; ++v) {
        if (!editable(uint32_t(v))) continue;
        glm::dvec3 s(0.0);
        for (size_t k = 0; k < n; ++k) {
            const double b = bump(dist[k][v]);
            if (b > 0.0) for (int c = 0; c < 3; ++c) s[c] += b * at(k, n + size_t(c)) / at(k, k);
        }
        field[v] = glm::vec3(s);
        if (glm::dot(field[v], field[v]) > 1e-14f) moved.push_back(uint32_t(v));
    }
    // evened out over the neighbours; the points themselves keep their exact move
    const int rounds = int(std::lround(12.0f * std::clamp(o.smoothing, 0.0f, 1.0f)));
    std::vector<uint8_t> fixed(nV_, 0);
    for (const auto& p : pt) fixed[size_t(p.v)] = 1;
    std::vector<glm::vec3> next;
    for (int it = 0; it < rounds; ++it) {
        next = field;
        for (uint32_t v : moved) {
            if (fixed[v] || adj_[v].empty()) continue;
            glm::vec3 m(0.0f);
            for (uint32_t q : adj_[v]) m += field[q];
            next[v] = 0.5f * field[v] + 0.5f * m / float(adj_[v].size());
        }
        field.swap(next);
    }
    for (const auto& p : pt) field[size_t(p.v)] = editable(uint32_t(p.v)) ? p.d : glm::vec3(0.0f);
    strokeN0_.resize(tris_.size());
    for (size_t t = 0; t < tris_.size(); ++t) strokeN0_[t] = triNormal(pos[tris_[t].x], pos[tris_[t].y], pos[tris_[t].z]);
    std::vector<glm::vec3> before;
    for (uint32_t v : moved) { before.push_back(layer[v]); addOffset(v, field[v]); }
    foldGuard(pos, moved, before);
    return int(moved.size());
}

MeshValidation MeshEditor::validate(const std::vector<glm::vec3>& S, const std::vector<glm::vec3>& U) const {
    MeshValidation r;
    if (S.size() != nV_ || U.size() != nV_) return r;
    for (size_t i = 0; i < nV_; ++i) {
        const float l = glm::length(layer[i]) * 1000.0f;
        r.maxOffsetMm = std::max(r.maxOffsetMm, l);
        if (l > 1e-4f) ++r.sculptedVertices;
    }
    for (size_t t = 0; t < tris_.size(); ++t) {
        const auto& f = tris_[t];
        const glm::vec3 cs = glm::cross(S[f.y] - S[f.x], S[f.z] - S[f.x]);
        const glm::vec3 cu = glm::cross(U[f.y] - U[f.x], U[f.z] - U[f.x]);
        if (glm::length(cs) * 0.5f < 1e-10f && glm::length(cu) * 0.5f >= 1e-10f) ++r.degenerateTris;
        if (glm::dot(cs, cu) < 0.0f) { ++r.flippedTris; if (r.flippedTriIds.size() < 64) r.flippedTriIds.push_back(int(t)); }
    }
    for (size_t e = 0; e + 1 < edges_.size(); e += 2) {
        const uint32_t a = edges_[e], b = edges_[e + 1];
        if (glm::dot(layer[a], layer[a]) + glm::dot(layer[b], layer[b]) < 1e-14f) continue;
        const float lu = glm::length(U[a] - U[b]);
        if (lu < 1e-7f) continue;
        const float ratio = glm::length(S[a] - S[b]) / lu;
        r.maxEdgeStretch = std::max(r.maxEdgeStretch, ratio);
        r.minEdgeStretch = std::min(r.minEdgeStretch, ratio);
    }
    return r;
}

// ------------------------------------------------------------------ overlay
bool MeshEditor::ensureGL() {
    if (prog_) return true;
    static const char* vs = R"(#version 330 core
layout(location=0) in vec3 aPos;
layout(location=1) in vec4 aCol;
uniform mat4 uMVP;
uniform float uPointSize;
out vec4 vCol;
void main(){ gl_Position = uMVP * vec4(aPos,1.0); gl_PointSize = uPointSize; vCol = aCol; })";
    static const char* fs = R"(#version 330 core
in vec4 vCol;
uniform vec4 uColor;
uniform int uUseVC;
out vec4 oCol;
void main(){ oCol = (uUseVC == 1) ? vCol : uColor; })";
    auto sh = [](GLenum t, const char* src) {
        GLuint s = glCreateShader(t);
        glShaderSource(s, 1, &src, nullptr);
        glCompileShader(s);
        GLint ok = 0;
        glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
        if (!ok) { glDeleteShader(s); return GLuint(0); }
        return s;
    };
    GLuint v = sh(GL_VERTEX_SHADER, vs), f = sh(GL_FRAGMENT_SHADER, fs);
    if (!v || !f) return false;
    prog_ = glCreateProgram();
    glAttachShader(prog_, v);
    glAttachShader(prog_, f);
    glLinkProgram(prog_);
    glDeleteShader(v);
    glDeleteShader(f);
    locMvp_ = glGetUniformLocation(prog_, "uMVP");
    locCol_ = glGetUniformLocation(prog_, "uColor");
    locUseVC_ = glGetUniformLocation(prog_, "uUseVC");
    locPt_ = glGetUniformLocation(prog_, "uPointSize");
    glGenVertexArrays(1, &vao_);
    glGenBuffers(1, &vboPos_);
    glGenBuffers(1, &vboCol_);
    glGenBuffers(1, &eboWire_);
    glGenBuffers(1, &eboDyn_);
    glBindVertexArray(vao_);
    glBindBuffer(GL_ARRAY_BUFFER, vboPos_);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(nV_ * sizeof(glm::vec3)), nullptr, GL_DYNAMIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(glm::vec3), nullptr);
    glBindBuffer(GL_ARRAY_BUFFER, vboCol_);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(nV_ * sizeof(glm::vec4)), nullptr, GL_DYNAMIC_DRAW);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, sizeof(glm::vec4), nullptr);
    // wireframe: skin edges only (eyes / lashes / mouth interior would hide the face behind a dense web)
    std::vector<uint32_t> wire;
    for (size_t e = 0; e + 1 < edges_.size(); e += 2)
        if (regionIsSkin(vRegion_[edges_[e]]) && regionIsSkin(vRegion_[edges_[e + 1]])) { wire.push_back(edges_[e]); wire.push_back(edges_[e + 1]); }
    wireCount_ = wire.size();
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, eboWire_);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, GLsizeiptr(wire.size() * sizeof(uint32_t)), wire.data(), GL_STATIC_DRAW);
    glBindVertexArray(0);
    return true;
}

void MeshEditor::releaseGL() {
    if (prog_) glDeleteProgram(prog_);
    if (vao_) glDeleteVertexArrays(1, &vao_);
    GLuint b[4] = {vboPos_, vboCol_, eboWire_, eboDyn_};
    glDeleteBuffers(4, b);
    prog_ = vao_ = vboPos_ = vboCol_ = eboWire_ = eboDyn_ = 0;
}

void MeshEditor::drawOverlay(const glm::mat4& mvp, const std::vector<glm::vec3>& pos, const std::vector<glm::vec3>& normals) {
    if (!ready_ || pos.size() != nV_ || !ensureGL()) return;
    glUseProgram(prog_);
    glUniformMatrix4fv(locMvp_, 1, GL_FALSE, &mvp[0][0]);
    glBindVertexArray(vao_);
    glBindBuffer(GL_ARRAY_BUFFER, vboPos_);
    glBufferSubData(GL_ARRAY_BUFFER, 0, GLsizeiptr(nV_ * sizeof(glm::vec3)), pos.data());
    GLboolean depthOn = glIsEnabled(GL_DEPTH_TEST), blendOn = glIsEnabled(GL_BLEND), cullOn = glIsEnabled(GL_CULL_FACE);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glDepthMask(GL_FALSE);
    glDisable(GL_CULL_FACE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glEnable(GL_PROGRAM_POINT_SIZE);
    glDepthRange(0.0, 0.99985);   // pull lines/points slightly toward the camera so they win the depth test on their surface
    glUniform1i(locUseVC_, 0);
    glUniform1f(locPt_, 5.0f);
    if (overlay.wire && wireCount_) {
        glUniform4f(locCol_, overlay.wireColor.r, overlay.wireColor.g, overlay.wireColor.b, overlay.wireColor.a);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, eboWire_);
        glDrawElements(GL_LINES, GLsizei(wireCount_), GL_UNSIGNED_INT, nullptr);
    }
    std::vector<uint32_t> idx;
    // selected faces
    if (overlay.selection) {
        for (size_t t = 0; t < selF.size(); ++t)
            if (selF[t]) { idx.push_back(tris_[t].x); idx.push_back(tris_[t].y); idx.push_back(tris_[t].z); }
        if (overlay.hoverTri >= 0 && size_t(overlay.hoverTri) < tris_.size() && mode == MeshSelMode::Face) {
            const auto& f = tris_[size_t(overlay.hoverTri)];
            idx.push_back(f.x); idx.push_back(f.y); idx.push_back(f.z);
        }
        if (!idx.empty()) {
            glUniform4f(locCol_, 0.98f, 0.62f, 0.20f, 0.45f);
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, eboDyn_);
            glBufferData(GL_ELEMENT_ARRAY_BUFFER, GLsizeiptr(idx.size() * sizeof(uint32_t)), idx.data(), GL_STREAM_DRAW);
            glDrawElements(GL_TRIANGLES, GLsizei(idx.size()), GL_UNSIGNED_INT, nullptr);
        }
        // selected edges
        idx.clear();
        for (uint64_t e : selE) { idx.push_back(uint32_t(e >> 32)); idx.push_back(uint32_t(e & 0xffffffffu)); }
        if (!idx.empty()) {
            glUniform4f(locCol_, 1.0f, 0.70f, 0.25f, 1.0f);
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, eboDyn_);
            glBufferData(GL_ELEMENT_ARRAY_BUFFER, GLsizeiptr(idx.size() * sizeof(uint32_t)), idx.data(), GL_STREAM_DRAW);
            glDrawElements(GL_LINES, GLsizei(idx.size()), GL_UNSIGNED_INT, nullptr);
        }
    }
    // vertices: selection (orange) + soft-selection weights (blue -> orange) as coloured points
    if (overlay.selection || overlay.soft) {
        std::vector<float> w = (overlay.soft && overlay.softRadiusMm > 0.0f) ? softWeights(pos, overlay.softRadiusMm) : std::vector<float>();
        std::vector<glm::vec4> col(nV_, glm::vec4(0.0f));
        idx.clear();
        const auto vs = selectionVertices();
        std::vector<uint8_t> isSel(nV_, 0);
        for (int v : vs) isSel[size_t(v)] = 1;
        for (size_t i = 0; i < nV_; ++i) {
            if (isSel[i]) { col[i] = glm::vec4(1.0f, 0.62f, 0.15f, 1.0f); idx.push_back(uint32_t(i)); }
            else if (!w.empty() && w[i] > 0.01f) {
                col[i] = glm::mix(glm::vec4(0.25f, 0.55f, 1.0f, 0.75f), glm::vec4(1.0f, 0.62f, 0.15f, 1.0f), w[i]);
                idx.push_back(uint32_t(i));
            }
        }
        if (overlay.hoverVertex >= 0 && size_t(overlay.hoverVertex) < nV_ && mode == MeshSelMode::Vertex) {
            col[size_t(overlay.hoverVertex)] = glm::vec4(1.0f, 1.0f, 1.0f, 1.0f);
            idx.push_back(uint32_t(overlay.hoverVertex));
        }
        if (!idx.empty()) {
            glBindBuffer(GL_ARRAY_BUFFER, vboCol_);
            glBufferSubData(GL_ARRAY_BUFFER, 0, GLsizeiptr(nV_ * sizeof(glm::vec4)), col.data());
            glUniform1i(locUseVC_, 1);
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, eboDyn_);
            glBufferData(GL_ELEMENT_ARRAY_BUFFER, GLsizeiptr(idx.size() * sizeof(uint32_t)), idx.data(), GL_STREAM_DRAW);
            glDrawElements(GL_POINTS, GLsizei(idx.size()), GL_UNSIGNED_INT, nullptr);
            glUniform1i(locUseVC_, 0);
        }
    }
    // normals of the selection (3 mm)
    if (overlay.normals && normals.size() == nV_) {
        const auto vs = selectionVertices();
        if (!vs.empty()) {
            // temporary line buffer through the colour VBO slot would clash; draw with a small client array via a second VBO
            std::vector<glm::vec3> seg;
            seg.reserve(vs.size() * 2);
            for (int v : vs) { seg.push_back(pos[size_t(v)]); seg.push_back(pos[size_t(v)] + normals[size_t(v)] * 0.003f); }
            GLuint tmpVao = 0, tmpVbo = 0;
            glGenVertexArrays(1, &tmpVao);
            glGenBuffers(1, &tmpVbo);
            glBindVertexArray(tmpVao);
            glBindBuffer(GL_ARRAY_BUFFER, tmpVbo);
            glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(seg.size() * sizeof(glm::vec3)), seg.data(), GL_STREAM_DRAW);
            glEnableVertexAttribArray(0);
            glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(glm::vec3), nullptr);
            glVertexAttrib4f(1, 0, 0, 0, 0);
            glUniform4f(locCol_, 0.35f, 0.95f, 0.55f, 0.9f);
            glDrawArrays(GL_LINES, 0, GLsizei(seg.size()));
            glBindVertexArray(0);
            glDeleteBuffers(1, &tmpVbo);
            glDeleteVertexArrays(1, &tmpVao);
        }
    }
    glBindVertexArray(0);
    glDepthRange(0.0, 1.0);
    glDepthMask(GL_TRUE);
    glDepthFunc(GL_LESS);
    if (!depthOn) glDisable(GL_DEPTH_TEST);
    if (!blendOn) glDisable(GL_BLEND);
    if (cullOn) glEnable(GL_CULL_FACE);
    glUseProgram(0);
}

}  // namespace fb
