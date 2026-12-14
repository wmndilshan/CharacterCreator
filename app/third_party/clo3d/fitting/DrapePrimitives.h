#pragma once
// Reusable draping primitives (docs/engineering/TEXTILE_DRAPING_ARCHITECTURE.md).
//
// Geometry used to lay a flat textile (a structured grid with UVs in metres, SareeFabricPanel) around the body before
// simulation. Every primitive produces real cloth positions; nothing here is render-only.
//
//   BodyColumn     the hanging-fabric surface around the lower body: superellipse sections through the running maximum
//                  of the trunk extents (fabric hangs straight from the fullest girth) plus a clearance. Arc position s
//                  starts at the front centre and increases toward the wearer's right. Used by wraps, pleats, the
//                  saree and the petticoat pattern (girth per height).
//   DrapePath      a smooth path over the body (Catmull-Rom through key points, each sample snapped to a clearance
//                  surface above the body, normals smoothed, continuous across-direction): pallu rise and hang, a
//                  dupatta over the shoulders, a shawl around the back. band() places a fabric band along it, folded
//                  lengthwise into m layers and opening toward its free end.
//   foldAcross     lengthwise concertina fold of the width into m layers.
//   PleatLayout    pleat fold types along the fabric length: accordion (Z-fold, fully stacked), knife (each pleat =
//                  face + return + underlay, advancing by its visible width), box (pairs of knife pleats facing away
//                  from each other); fan / radial spread is applied by the caller as a lateral shift per layer.
#include "../avatar/BodyLandmarks.h"
#include "../scene/DeformableBodyCollider.h"
#include <algorithm>
#include <cmath>
#include <functional>
#include <vector>

namespace clo3d::drape {

inline float smoothstep01(float t) { t = std::clamp(t, 0.0f, 1.0f); return t * t * (3.0f - 2.0f * t); }

// Lengthwise concertina fold of the width W into m layers of width W / m, measured from the top edge (v = W):
// `down` in [0, W/m] is the distance below the band's top edge, `layer` the fold index (stacked outward).
inline void foldAcross(float v, float W, int m, float& down, int& layer) {
    const float bw = W / static_cast<float>(m), vt = W - v;
    layer = std::min(m - 1, static_cast<int>(vt / bw));
    const float w = vt - layer * bw;
    down = (layer % 2 == 0) ? w : bw - w;
}

struct BodyColumn {
    struct Section {
        std::vector<Vec2> pts;   // closed polyline (x, z)
        std::vector<float> len;  // cumulative arc length
        float perimeter = 0.0f, y = 0.0f;
        Vec2 centre{0.0f};
        Vec3 point(float s, Vec3& normal) const {
            s = std::fmod(s, perimeter);
            if (s < 0.0f) s += perimeter;
            size_t k = 1;
            while (k + 1 < len.size() && len[k] < s) ++k;
            const float t = (s - len[k - 1]) / std::max(1e-9f, len[k] - len[k - 1]);
            const Vec2 a = pts[k - 1], b = pts[k];
            const Vec2 q = a + (b - a) * t, tan = glm::normalize(b - a);
            Vec2 n2(tan.y, -tan.x);
            if (glm::dot(n2, q - centre) < 0.0f) n2 = -n2;
            normal = Vec3(n2.x, 0.0f, n2.y);
            return Vec3(q.x, y, q.y);
        }
    };
    const BodyLandmarks& L;
    float tuckY, hemY, clr, refPerimeter = 0.0f;
    BodyColumn(const BodyLandmarks& l, float t, float h, float c) : L(l), tuckY(t), hemY(h), clr(c) {
        for (float y = hemY; y <= tuckY + 1e-4f; y += 0.02f) refPerimeter = std::max(refPerimeter, section(y).perimeter);
    }
    Section section(float y) const {
        const GirthProfile& T = L.trunk;
        float a = 0.0f, c = 0.0f, cz = 0.0f;
        const float from = std::max(std::min(y, tuckY), L.crotchY);
        for (float yy = tuckY; yy >= from - 1e-4f; yy -= 0.01f) {
            const float ha = T.sample(T.halfX, yy), hc = T.sample(T.halfZ, yy);
            if (ha > a) a = ha;
            if (hc > c) { c = hc; cz = T.sample(T.cz, yy); }
        }
        a += clr; c += clr;
        Section s;
        s.y = y;
        s.centre = Vec2(0.0f, cz);
        constexpr int n = 160;
        constexpr float e = 2.0f / 2.5f;   // superellipse exponent 2.5
        for (int k = 0; k <= n; ++k) {
            const float phi = 6.2831853f * static_cast<float>(k) / n;
            const float sx = std::sin(phi), cx = std::cos(phi);
            s.pts.push_back(Vec2(-a * std::copysign(std::pow(std::abs(sx), e), sx), cz + c * std::copysign(std::pow(std::abs(cx), e), cx)));
        }
        s.len.assign(s.pts.size(), 0.0f);
        for (size_t k = 1; k < s.pts.size(); ++k) s.len[k] = s.len[k - 1] + glm::length(s.pts[k] - s.pts[k - 1]);
        s.perimeter = s.len.back();
        return s;
    }
    // p moved outward (horizontally) until it is at least `offset` outside the column section at its height (for paths
    // that hang over the wrapped layers, e.g. a pallu down the back).
    Vec3 pushOutside(const Vec3& p, float offset) const {
        const Section sec = section(std::min(p.y, tuckY));
        const Vec2 q2(p.x, p.z);
        size_t best = 0;
        for (size_t k = 0; k < sec.pts.size(); ++k) if (glm::length(sec.pts[k] - q2) < glm::length(sec.pts[best] - q2)) best = k;
        const Vec2 c = sec.pts[best];
        Vec2 n2 = c - sec.centre;
        const float l = glm::length(n2);
        if (l < 1e-6f) return p;
        n2 /= l;
        const float d = glm::dot(q2 - c, n2);
        if (d >= offset) return p;
        const Vec2 r = q2 + n2 * (offset - d);
        return Vec3(r.x, p.y, r.y);
    }
    // Point at height y, reference arc position s (fraction of refPerimeter), radial offset `offset`.
    Vec3 pointAt(float y, float s, float P, float offset) const {
        const Section sec = section(y);
        Vec3 n;
        const Vec3 p = sec.point(s * sec.perimeter / P, n);
        return p + n * offset;
    }
};

struct DrapePath {
    std::vector<Vec3> p, n;      // samples on the clearance surface and outward normals
    std::vector<float> len;
    std::vector<Vec3> across;    // band across-direction per sample, continuous along the path
    float riseLength = 0.0f;     // arc length from the start to the apex sample (e.g. the shoulder top)
    Vec3 at(float s, Vec3& normal, Vec3& tangent) const {
        if (s >= len.back()) {   // beyond the sampled path: continue straight down
            normal = n.back();
            tangent = Vec3(0, -1, 0);
            return p.back() + tangent * (s - len.back());
        }
        size_t k = 1;
        while (k + 1 < len.size() && len[k] < std::max(0.0f, s)) ++k;
        const float t = std::clamp((s - len[k - 1]) / std::max(1e-9f, len[k] - len[k - 1]), 0.0f, 1.0f);
        normal = glm::normalize(n[k - 1] * (1.0f - t) + n[k] * t);
        tangent = glm::normalize(p[k] - p[k - 1]);
        return p[k - 1] + (p[k] - p[k - 1]) * t;
    }
    Vec3 acrossAt(float s) const {
        if (s >= len.back()) return across.back();
        size_t k = 1;
        while (k + 1 < len.size() && len[k] < std::max(0.0f, s)) ++k;
        const float t = std::clamp((s - len[k - 1]) / std::max(1e-9f, len[k] - len[k - 1]), 0.0f, 1.0f);
        return glm::normalize(across[k - 1] * (1.0f - t) + across[k] * t);
    }
    // Saree pallu band. Along the rise the cloth starts as the open full-width sheet hanging from the path (width
    // pointing down, matching the wrap it leaves), folds into m stacked layers across the band by 45% of the rise,
    // crosses the apex folded, and opens again along the hang (centred on the path).
    Vec3 band(float s, float v, float W, int m, float spacing, float hangLength) const {
        Vec3 N, T;
        const Vec3 c = at(s, N, T);
        const Vec3 C = acrossAt(s);
        float down; int f;
        foldAcross(v, W, m, down, f);
        const float bw = W / static_cast<float>(m);
        const float layer = static_cast<float>(f) * spacing;
        if (s < riseLength) {
            const float o = 1.0f - smoothstep01(s / std::max(1e-3f, 0.8f * riseLength));
            const Vec3 dir = glm::normalize(C * (1.0f - o) + Vec3(0.0f, -1.0f, 0.0f) * o + Vec3(1e-6f));
            const float a = (down - 0.5f * bw) * (1.0f - o) + down * o;
            return c + dir * a + N * layer;
        }
        const float e = (s - riseLength) / std::max(1e-3f, hangLength);
        const float o = smoothstep01((e - 0.15f) / 0.55f);
        const float a = (down - 0.5f * bw) * (1.0f - o) + ((W - v) - 0.5f * W) * o;
        return c + C * a + N * (layer * (1.0f - o));
    }
    // Band folded into m layers over its whole length, centred on the path (dupatta / stole): across offset from the
    // path centre and the outward layer offset; `open` (0..1) opens the folds into the full width.
    Vec3 foldedBand(float s, float v, float W, int m, float spacing, float open) const {
        Vec3 N, T;
        const Vec3 c = at(s, N, T);
        const Vec3 C = acrossAt(s);
        float down; int f;
        foldAcross(v, W, m, down, f);
        const float bw = W / static_cast<float>(m);
        const float a = (down - 0.5f * bw) * (1.0f - open) + ((W - v) - 0.5f * W) * open;
        return c + C * a + N * (static_cast<float>(f) * spacing * (1.0f - open));
    }

    // Catmull-Rom through `keys` (perSeg samples per segment), each sample snapped to the body surface plus
    // `clearance` except the first `freeSamples`; `apexKey` marks riseLength; `startAcross` orients the across
    // direction at the start (then continuous).
    // `adjust` (optional) post-processes each snapped sample (e.g. BodyColumn::pushOutside below the waist).
    static DrapePath through(const std::vector<Vec3>& keys, const DeformableBodyCollider& collider, float clearance, size_t apexKey,
                             int freeSamples, Vec3 startAcross, int perSeg = 24, const std::function<Vec3(const Vec3&, bool)>& adjust = {}) {
        DrapePath sp;
        int apexSample = 0;
        for (size_t i = 0; i + 1 < keys.size(); ++i) {
            const Vec3 p0 = keys[i > 0 ? i - 1 : 0], p1 = keys[i], p2 = keys[i + 1], p3 = keys[std::min(i + 2, keys.size() - 1)];
            for (int k = 0; k < perSeg; ++k) {
                const float t = static_cast<float>(k) / perSeg, t2 = t * t, t3 = t2 * t;
                Vec3 q = 0.5f * ((2.0f * p1) + (-p0 + p2) * t + (2.0f * p0 - 5.0f * p1 + 4.0f * p2 - p3) * t2 + (-p0 + 3.0f * p1 - 3.0f * p2 + p3) * t3);
                const bool free = static_cast<int>(sp.p.size()) < freeSamples;
                const BodyContact c = collider.closest(q);
                Vec3 normal = c.found ? c.normal : Vec3(0, 0, 1);
                if (c.found && !free) q = c.point + c.normal * clearance;
                if (adjust) q = adjust(q, free);
                if (i == apexKey && k == 0) apexSample = static_cast<int>(sp.p.size());
                sp.p.push_back(q);
                sp.n.push_back(normal);
            }
        }
        {
            const BodyContact c = collider.closest(keys.back());
            sp.p.push_back(c.found ? c.point + c.normal * clearance : keys.back());
            if (adjust) sp.p.back() = adjust(sp.p.back(), false);
            sp.n.push_back(c.found ? c.normal : sp.n.back());
        }
        // Smooth the normals (snapped samples jitter between triangles) and build a continuous across direction.
        for (int pass = 0; pass < 4; ++pass) {
            std::vector<Vec3> nn = sp.n;
            for (size_t k = 1; k + 1 < nn.size(); ++k) nn[k] = glm::normalize(sp.n[k - 1] + 2.0f * sp.n[k] + sp.n[k + 1]);
            sp.n = nn;
        }
        sp.len.assign(sp.p.size(), 0.0f);
        for (size_t k = 1; k < sp.p.size(); ++k) sp.len[k] = sp.len[k - 1] + glm::length(sp.p[k] - sp.p[k - 1]);
        sp.riseLength = sp.len[apexSample];
        sp.across.resize(sp.p.size());
        for (size_t k = 0; k < sp.p.size(); ++k) {
            const Vec3 T = glm::normalize(sp.p[std::min(k + 1, sp.p.size() - 1)] - sp.p[k > 0 ? k - 1 : 0]);
            Vec3 C = glm::cross(sp.n[k], T);
            C = glm::length(C) > 1e-6f ? glm::normalize(C) : Vec3(1, 0, 0);
            const Vec3 ref = k == 0 ? startAcross : sp.across[k - 1];
            if (glm::dot(C, ref) < 0.0f) C = -C;
            sp.across[k] = C;
        }
        return sp;
    }
};

// Pleat fold types along the fabric length (u). For a position t (in pleat widths from the block start) layout()
// gives the lateral position `along` (in pleat widths, 0 = block edge) and the stack layer (continuous, >= 0).
enum class PleatType : int { Accordion = 0, Knife = 1, Box = 2 };
inline const char* pleatTypeName(PleatType t) {
    switch (t) { case PleatType::Knife: return "Knife"; case PleatType::Box: return "Box"; default: return "Accordion (Z-fold)"; }
}
struct PleatLayout {
    PleatType type = PleatType::Accordion;
    int count = 5;
    float depthRatio = 1.0f;   // knife / box: fold depth / visible width (accordion: 1, fully stacked)
    // Fabric length of the block in pleat widths.
    float lengthInWidths() const {
        switch (type) {
            case PleatType::Knife: return static_cast<float>(count) * (1.0f + 2.0f * depthRatio);
            case PleatType::Box: return static_cast<float>(count) * 2.0f * (1.0f + 2.0f * depthRatio);
            default: return 2.0f * static_cast<float>(count);
        }
    }
    // Fold lines (in pleat widths from the block start).
    std::vector<float> folds() const {
        std::vector<float> f;
        if (type == PleatType::Accordion) { for (int k = 1; k < 2 * count; ++k) f.push_back(static_cast<float>(k)); return f; }
        const float a = 1.0f, d = depthRatio;
        const int units = type == PleatType::Box ? 2 * count : count;
        for (int k = 0; k < units; ++k) {
            const float base = k * (a + 2.0f * d);
            f.push_back(base + a + d);          // fold back
            f.push_back(base + a + 2.0f * d);   // fold forward
        }
        if (!f.empty()) f.pop_back();
        return f;
    }
    void layout(float t, float& along, float& layer) const {
        if (type == PleatType::Accordion) {
            const int segments = 2 * std::max(1, count);
            const int k = std::min(segments - 1, static_cast<int>(std::max(0.0f, t)));
            const float local = t - static_cast<float>(k);
            along = (k % 2 == 0) ? local : 1.0f - local;
            layer = t;   // one layer per segment, continuous
            return;
        }
        // Knife unit k (visible width a = 1, depth d, fabric a + 2d, net advance a): face along [ka, ka + a), fold
        // back, return along [ka + a - d, ka + a) behind it, fold forward, underlay along [ka + a - d, ka + a) behind
        // the return; the next face continues from ka + a. Where the three overlap the face is the outer layer (2),
        // the return 1, the underlay 0; the face is a single layer (0) elsewhere, rising to 2 over its last d.
        // Box pleats: knife pleats in pairs facing away from each other (every second unit mirrored about its centre,
        // so its overlap lies at its start).
        const float a = 1.0f, d = std::clamp(depthRatio, 0.05f, 1.0f), unit = a + 2.0f * d;
        const int units = type == PleatType::Box ? 2 * count : count;
        const int k = std::min(units - 1, static_cast<int>(std::max(0.0f, t) / unit));
        const float x = std::clamp(t - k * unit, 0.0f, unit);
        const bool mirrored = type == PleatType::Box && (k % 2 == 1);
        const float xm = mirrored ? unit - x : x;   // mirrored unit traversed backwards
        float al, ly;
        if (xm < a) { al = xm; ly = 2.0f * smoothstep01((xm - (a - d)) / std::max(1e-3f, 0.3f * d)); }
        else if (xm < a + d) { al = a - (xm - a); ly = 1.0f; }
        else { al = (a - d) + (xm - a - d); ly = 0.0f; }
        if (mirrored) al = a - al;   // mirrored about the unit visible span
        along = static_cast<float>(k) * a + std::clamp(al, 0.0f, a);
        layer = ly;
    }
};

} // namespace clo3d::drape
