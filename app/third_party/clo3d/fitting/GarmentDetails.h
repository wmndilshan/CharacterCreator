#pragma once
// Render-only garment details (GARMENT_RENDERING_IMPLEMENTATION.md): topstitching, seam lines, pocket and fly
// outlines, belt loops, buttons and rivets.
//
// RENDER-ONLY. None of this geometry is part of the simulated cloth: it has no mass, no constraints and no
// collision. Each detail point is defined in a panel's pattern space and embedded in that panel's flat rest mesh by
// barycentric coordinates (triangle + weights), so every frame it follows the simulated cloth surface exactly; the
// generated mesh is lifted 1 mm off the cloth along the cloth normal so it does not z-fight.
#include "../garment/SewnGarmentBuilder.h"
#include <string>
#include <array>
#include <cmath>
#include <vector>

namespace clo3d {

struct DetailAnchor {
    std::array<uint32_t, 3> v{0, 0, 0};
    Vec3 w{1.0f, 0.0f, 0.0f};
    bool valid = false;
    Vec3 eval(const std::vector<Vec3>& x) const { return x[v[0]] * w.x + x[v[1]] * w.y + x[v[2]] * w.z; }
};

// A stitched line: dashes of `dash` length separated by `gap`, a ribbon `width` wide (gap = 0: continuous line).
struct DetailStroke {
    std::vector<DetailAnchor> points;
    float width = 0.0012f, dash = 0.003f, gap = 0.0015f;
    int material = 0;   // 0 thread, 1 seam line
};

// A disc (button, rivet) or a strip (belt loop) standing on the surface.
struct DetailDisc { DetailAnchor at; float radius = 0.007f, height = 0.002f; int material = 2; };
struct DetailStrip { DetailAnchor a, b; float width = 0.012f, height = 0.003f; int material = 3; };   // 3: fabric-coloured

class GarmentDetails {
public:
    std::vector<DetailStroke> strokes;
    std::vector<DetailDisc> discs;
    std::vector<DetailStrip> strips;
    size_t anchorsRequested = 0, anchorsMissed = 0;   // points that fell outside their panel (diagnostic)
    // Appearance of the hardware (material 2): brass rivets/buttons for denim, pearl buttons for the blouse.
    Vec3 hardwareColor{0.72f, 0.55f, 0.30f};
    float hardwareRoughness = 0.35f;
    bool keepInOutfit = false;   // carried into an outfit's combined mesh (details drawn from a designed pattern)

    // Adds another garment's details, whose vertices start at `base` in the combined mesh.
    void append(const GarmentDetails& o, uint32_t base) {
        auto moved = [base](DetailAnchor a) { for (uint32_t& v : a.v) v += base; return a; };
        for (DetailStroke s : o.strokes) { for (DetailAnchor& a : s.points) a = moved(a); strokes.push_back(std::move(s)); }
        for (DetailDisc x : o.discs) { x.at = moved(x.at); discs.push_back(x); }
        for (DetailStrip x : o.strips) { x.a = moved(x.a); x.b = moved(x.b); strips.push_back(x); }
        hardwareColor = o.hardwareColor;
        hardwareRoughness = o.hardwareRoughness;
    }

    bool empty() const { return strokes.empty() && discs.empty() && strips.empty(); }

    // Locate pattern point q of panel `panelIndex` in the flat mesh. Points on or slightly outside the panel
    // boundary snap to the triangle whose smallest barycentric weight is largest (clamped weights).
    static DetailAnchor anchor(const SewnGarment& s, size_t panelIndex, const Vec2& q) {
        DetailAnchor best;
        float bestScore = -1e9f;
        const auto& V = s.flatMesh.vertices;
        const auto& I = s.flatMesh.indices;
        for (size_t t = 0; t + 2 < I.size(); t += 3) {
            if (s.vertexPanel[I[t]] != panelIndex) continue;
            const Vec2 a(V[I[t]].x, V[I[t]].y), b(V[I[t + 1]].x, V[I[t + 1]].y), c(V[I[t + 2]].x, V[I[t + 2]].y);
            const float den = (b.y - c.y) * (a.x - c.x) + (c.x - b.x) * (a.y - c.y);
            if (std::abs(den) < 1e-12f) continue;
            const float l0 = ((b.y - c.y) * (q.x - c.x) + (c.x - b.x) * (q.y - c.y)) / den;
            const float l1 = ((c.y - a.y) * (q.x - c.x) + (a.x - c.x) * (q.y - c.y)) / den;
            const float l2 = 1.0f - l0 - l1;
            const float score = std::min({l0, l1, l2});
            if (score > bestScore) {
                bestScore = score;
                best.v = {I[t], I[t + 1], I[t + 2]};
                Vec3 w(std::max(0.0f, l0), std::max(0.0f, l1), std::max(0.0f, l2));
                best.w = w / std::max(1e-9f, w.x + w.y + w.z);
                best.valid = true;
            }
            if (score >= 0.0f) break;   // inside: exact
        }
        if (bestScore < -0.05f) best.valid = false;   // more than a few mm outside: reject rather than smear
        return best;
    }

    // Stroke through pattern points of one panel (missed points are dropped and counted).
    void addStroke(const SewnGarment& s, size_t panel, const std::vector<Vec2>& pts, int material = 0,
                   float width = 0.0012f, float dash = 0.003f, float gap = 0.0015f) {
        DetailStroke st;
        st.material = material; st.width = width; st.dash = dash; st.gap = gap;
        for (const Vec2& q : pts) {
            ++anchorsRequested;
            const DetailAnchor a = anchor(s, panel, q);
            if (a.valid) st.points.push_back(a); else ++anchorsMissed;
        }
        if (st.points.size() >= 2) strokes.push_back(std::move(st));
    }
    // Polyline offset into the panel from an edge given as pattern points, resampled every `step` metres.
    static std::vector<Vec2> resample(const std::vector<Vec2>& pts, float step) {
        std::vector<Vec2> out;
        if (pts.size() < 2) return pts;
        out.push_back(pts[0]);
        float carry = 0.0f;
        for (size_t i = 1; i < pts.size(); ++i) {
            const Vec2 a = pts[i - 1], b = pts[i];
            const float len = glm::length(b - a);
            float t = step - carry;
            while (t < len) { out.push_back(a + (b - a) * (t / len)); t += step; }
            carry = len - (t - step);
        }
        if (glm::length(out.back() - pts.back()) > 1e-5f) out.push_back(pts.back());
        return out;
    }
    void addDisc(const SewnGarment& s, size_t panel, const Vec2& q, float radius, float height, int material = 2) {
        ++anchorsRequested;
        const DetailAnchor a = anchor(s, panel, q);
        if (!a.valid) { ++anchorsMissed; return; }
        discs.push_back({a, radius, height, material});
    }
    // Disc on a mesh vertex (attachment markers): follows that vertex exactly.
    void addVertexDisc(uint32_t v, float radius, float height, int material = 2) {
        DetailAnchor a; a.v = {v, v, v}; a.w = Vec3(1.0f, 0.0f, 0.0f); a.valid = true;
        discs.push_back({a, radius, height, material});
    }
    void addStrip(const SewnGarment& s, size_t panel, const Vec2& qa, const Vec2& qb, float width, float height, int material = 3) {
        anchorsRequested += 2;
        const DetailAnchor a = anchor(s, panel, qa), b = anchor(s, panel, qb);
        if (!a.valid || !b.valid) { anchorsMissed += (!a.valid) + (!b.valid); return; }
        strips.push_back({a, b, width, height, material});
    }

    // Topstitch parallel to every edge called `name` (optionally only on panels accepted by `panelFilter`), `offset`
    // metres inside the panel (panels are counter-clockwise, so the interior is to the left of the edge direction),
    // trimmed by `trim` at both ends.
    template <class Filter>
    void addEdgeOffset(const SewnGarment& s, const std::string& name, float offset, Filter panelFilter, float trim = 0.005f,
                       int material = 0, float width = 0.0012f) {
        for (const auto& [key, nm] : s.edgeNames) {
            if (nm != name || !panelFilter(key.first)) continue;
            const auto it = s.edgeVertices.find(key);
            if (it == s.edgeVertices.end() || it->second.size() < 2) continue;
            std::vector<Vec2> e;
            for (uint32_t v : it->second) e.push_back(Vec2(s.flatMesh.vertices[v].x, s.flatMesh.vertices[v].y));
            std::vector<Vec2> o(e.size());
            for (size_t k = 0; k < e.size(); ++k) {
                const Vec2 t = glm::normalize(e[std::min(k + 1, e.size() - 1)] - e[k > 0 ? k - 1 : 0]);
                o[k] = e[k] + Vec2(-t.y, t.x) * offset;
            }
            float total = 0.0f;
            for (size_t k = 1; k < o.size(); ++k) total += glm::length(o[k] - o[k - 1]);
            if (total <= 2.0f * trim + 0.004f) continue;
            std::vector<Vec2> r = resample(o, 0.004f), kept;
            float acc = 0.0f;
            for (size_t k = 0; k < r.size(); ++k) {
                if (k > 0) acc += glm::length(r[k] - r[k - 1]);
                if (acc >= trim && acc <= total - trim) kept.push_back(r[k]);
            }
            addStroke(s, key.first, kept, material, width);
        }
    }
    void addEdgeOffset(const SewnGarment& s, const std::string& name, float offset) {
        addEdgeOffset(s, name, offset, [](size_t) { return true; });
    }

    // Thin continuous line on every seam (side A edge vertices): makes the construction readable on screen.
    void addSeamLines(const SewnGarment& s, const Garment& pattern, float width = 0.0009f) {
        for (const Seam& seam : pattern.seams) {
            size_t pa = 0;
            for (size_t i = 0; i < pattern.panels.size(); ++i) if (pattern.panels[i].id == seam.panelA) pa = i;
            const auto it = s.edgeVertices.find({pa, seam.edgeA.value});
            if (it == s.edgeVertices.end() || it->second.size() < 2) continue;
            DetailStroke st;
            st.material = 1; st.width = width; st.gap = 0.0f;
            for (uint32_t v : it->second) { DetailAnchor a; a.v = {v, v, v}; a.w = Vec3(1, 0, 0); a.valid = true; st.points.push_back(a); }
            strokes.push_back(std::move(st));
        }
    }

    // Generated triangle meshes, one per material (0 thread, 1 seam line, 2 hardware, 3 fabric-coloured).
    struct Meshes { std::array<GarmentMesh, 4> byMaterial; };

    // Builds the detail meshes on the current cloth state (positions and per-vertex normals of the simulated mesh).
    void build(const std::vector<Vec3>& x, const std::vector<Vec3>& n, Meshes& out, float lift = 0.001f) const {
        for (auto& m : out.byMaterial) { m.vertices.clear(); m.normals.clear(); m.indices.clear(); m.uvs.clear(); }
        if (x.empty() || n.size() != x.size()) return;
        auto normalAt = [&](const DetailAnchor& a) {
            const Vec3 v = n[a.v[0]] * a.w.x + n[a.v[1]] * a.w.y + n[a.v[2]] * a.w.z;
            const float l = glm::length(v);
            return l > 1e-8f ? v / l : Vec3(0, 0, 1);
        };
        auto quad = [](GarmentMesh& m, const Vec3& a, const Vec3& b, const Vec3& c, const Vec3& d, const Vec3& nn) {
            const uint32_t base = static_cast<uint32_t>(m.vertices.size());
            for (const Vec3& p : {a, b, c, d}) { m.vertices.push_back(p); m.normals.push_back(nn); m.uvs.push_back(Vec2(0.0f)); }
            m.indices.insert(m.indices.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
        };
        for (const DetailStroke& st : strokes) {
            GarmentMesh& m = out.byMaterial[st.material];
            // Walk the 3D polyline, emitting dash segments.
            float along = 0.0f;
            const float period = st.dash + st.gap;
            for (size_t i = 1; i < st.points.size(); ++i) {
                const Vec3 n0 = normalAt(st.points[i - 1]), n1 = normalAt(st.points[i]);
                const Vec3 p0 = st.points[i - 1].eval(x) + n0 * lift, p1 = st.points[i].eval(x) + n1 * lift;
                const float len = glm::length(p1 - p0);
                if (len < 1e-6f) continue;
                const Vec3 dir = (p1 - p0) / len;
                float s = 0.0f;
                while (s < len) {
                    const float phase = st.gap > 0.0f ? std::fmod(along + s, period) : 0.0f;
                    float segEnd;
                    if (st.gap > 0.0f && phase >= st.dash) { s += std::max(period - phase, 1e-6f); continue; }   // in a gap; always onward: the rest of a period can be less than a float step
                    segEnd = st.gap > 0.0f ? std::min(len, s + (st.dash - phase)) : len;
                    const float t0 = s / len, t1 = segEnd / len;
                    const Vec3 a = p0 + dir * s, b = p0 + dir * segEnd;
                    const Vec3 nn = glm::normalize(n0 * (1.0f - 0.5f * (t0 + t1)) + n1 * (0.5f * (t0 + t1)));
                    const Vec3 side = glm::normalize(glm::cross(nn, dir)) * (0.5f * st.width);
                    quad(m, a - side, b - side, b + side, a + side, nn);
                    s = segEnd + 1e-6f;
                }
                along += len;
            }
        }
        for (const DetailDisc& d : discs) {
            GarmentMesh& m = out.byMaterial[d.material];
            const Vec3 nn = normalAt(d.at);
            const Vec3 c = d.at.eval(x) + nn * lift;
            const Vec3 t = glm::normalize(std::abs(nn.y) < 0.9f ? glm::cross(nn, Vec3(0, 1, 0)) : glm::cross(nn, Vec3(1, 0, 0)));
            const Vec3 bt = glm::cross(nn, t);
            constexpr int seg = 14;
            const Vec3 top = c + nn * d.height;
            const uint32_t centre = static_cast<uint32_t>(m.vertices.size());
            m.vertices.push_back(top); m.normals.push_back(nn); m.uvs.push_back(Vec2(0.0f));
            for (int k = 0; k <= seg; ++k) {
                const float a = 6.2831853f * static_cast<float>(k) / seg;
                const Vec3 r = t * std::cos(a) + bt * std::sin(a);
                m.vertices.push_back(top + r * d.radius); m.normals.push_back(glm::normalize(nn + r * 0.35f)); m.uvs.push_back(Vec2(0.0f));
            }
            for (int k = 0; k < seg; ++k) m.indices.insert(m.indices.end(), {centre, centre + 1 + k, centre + 2 + k});
            for (int k = 0; k < seg; ++k) {   // rim
                const float a0 = 6.2831853f * static_cast<float>(k) / seg, a1 = 6.2831853f * static_cast<float>(k + 1) / seg;
                const Vec3 r0 = t * std::cos(a0) + bt * std::sin(a0), r1 = t * std::cos(a1) + bt * std::sin(a1);
                quad(m, c + r0 * d.radius, c + r1 * d.radius, top + r1 * d.radius, top + r0 * d.radius, glm::normalize(r0 + r1));
            }
        }
        for (const DetailStrip& st : strips) {
            GarmentMesh& m = out.byMaterial[st.material];
            const Vec3 na = normalAt(st.a), nb = normalAt(st.b);
            const Vec3 a = st.a.eval(x) + na * (lift + st.height), b = st.b.eval(x) + nb * (lift + st.height);
            const Vec3 nn = glm::normalize(na + nb);
            const Vec3 dir = glm::normalize(b - a);
            const Vec3 side = glm::normalize(glm::cross(nn, dir)) * (0.5f * st.width);
            quad(m, a - side, b - side, b + side, a + side, nn);
            quad(m, a - side - nn * st.height, b - side - nn * st.height, b - side, a - side, -side / glm::length(side));
            quad(m, a + side, b + side, b + side - nn * st.height, a + side - nn * st.height, side / glm::length(side));
        }
    }
};

} // namespace clo3d
