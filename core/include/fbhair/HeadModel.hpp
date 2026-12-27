#pragma once
#include <chrono>
#include <fstream>
// FaceBuilder Final Production — head geometry, anatomical hairline, and 64^3 union SDF volume
// for grooming, real-time physics, and 100% rendered-strand GPU/CPU collision safety.

#include "PhotoHair.hpp"
#include "HairProductionEngine.hpp" // v5h7::TriBVH, HeadAnatomy, hairlineSignedDist, SDF cache

#include <glm/glm.hpp>

#include <algorithm>
#include <cstdio>
#include <array>
#include <cmath>
#include <random>
#include <map>
#include <string>
#include <unordered_map>
#include <map>
#include <vector>

namespace fbh {

inline glm::vec3 toGlm(const v5h7::Vec3& v) { return {float(v.x), float(v.y), float(v.z)}; }
inline v5h7::Vec3 toV(const glm::vec3& v) { return {v.x, v.y, v.z}; }

struct Capsule {
    glm::vec3 a, b;
    float r;
    float dist(const glm::vec3& p, glm::vec3& n) const {
        glm::vec3 ab = b - a;
        float t = glm::clamp(glm::dot(p - a, ab) / glm::max(1e-9f, glm::dot(ab, ab)), 0.0f, 1.0f);
        glm::vec3 q = a + ab * t;
        glm::vec3 d = p - q;
        float l = glm::length(d);
        n = l > 1e-7f ? d / l : glm::vec3(0, 1, 0);
        return l - r;
    }
};

struct ScalpPoint {
    glm::vec3 p;
    glm::vec3 n;
    float scalpDist; // metres inside the hairline (>0 = scalp)
};

class HeadModel {
public:
    // 80^3 RGBA8 (2.0 MB, ~3.7 mm voxels) collision volume. 56^3 (5.2 mm) blurred the jaw/chin/neck creases
    // enough to leave 2-7 mm rendered-hair contacts; distances are stored over [-60, +60] mm (0.47 mm steps)
    // because the clamp only acts near the surface.
    static constexpr int kUnionVolN = 80;
    static constexpr float kSdfTexBias = 0.06f;   // RGBA8 encoding: a = clamp((d + 0.06) / 0.12, 0, 1)
    static constexpr float kSdfTexSpan = 0.12f;

    v5h7::TriBVH bvh;
    v5h7::HeadAnatomy anat;
    glm::vec3 C{0.0f};       // head centre
    float meshBottomY = -0.2f;
    float chinY = -0.08f;
    float faceFrontZ = 0.07f;
    std::vector<Capsule> body;
    std::string sourcePath;
    uint64_t meshHash = 0;
    bool isDeformed = false;

    // 64^3 union SDF grid (xyz = unit outward normal, w = signed distance in metres)
    // covering head + ears + neck + shoulders for O(1) CPU/GPU rendered-strand clamping.
    glm::vec3 unionMin{-0.2f}, unionMax{0.2f};
    std::vector<glm::vec4> unionVol;
    std::vector<uint8_t> unionVolRgba8; // kUnionVolN^3 RGBA8 GPU texture
    int unionFlipped = 0;               // voxels whose sign the topological flood corrected
    std::vector<uint8_t> refOutside_;   // neutral head's flood labelling (reused for rig-deformed rebuilds)
    glm::vec3 refMin_{0.0f}, refMax_{0.0f};
    bool reuseRefFlood_ = false;
    int unionCorrected = 0;
    struct EarMask {
        bool valid = false;
        float y0 = 0, z0 = 0, res = 0.0005f, minLat = 0, maxLat = 0;
        float cz = 0, topY = 0;          // silhouette centroid depth and top
        int ny = 0, nz = 0, cells = 0;
        std::vector<float> dist; // signed (y,z) distance to the auricle silhouette, metres (< 0 inside)
    };
    EarMask earMask_[2];                // [0] = +x ear, [1] = -x ear             // near-surface cells lowered by the trilinear error correction
    // P9 X72: ear-local exact collision volumes. The auricle is a 2-4 mm plate: the 80^3 union volume (3.7 mm cells)
    // cannot hold it (112^3 did not help, P7 X59), so rendered fibres passed through it under gust and turn. Each ear
    // box (padded 8 mm) is sampled at ~0.8 mm from the exact skin distance; signs near the surface come from ray
    // parity (the audit's own inside test), normals from central differences of the corrected field.
    static constexpr float kEarTexBias = 0.012f;  // RGBA8: a = clamp((d + 0.012) / 0.024, 0, 1)  (0.094 mm steps)
    static constexpr float kEarTexSpan = 0.024f;
    struct EarVol {
        bool valid = false;
        glm::vec3 mn{0.0f}, mx{0.0f};
        glm::ivec3 n{0};
        std::vector<uint8_t> rgba8;  // n.x * n.y * n.z * 4
        // trilinear sample identical to the GPU texture path: xyz normal (unit-ish), w signed distance (m)
        glm::vec4 sample(const glm::vec3& q) const {
            glm::vec3 uvw = (q - mn) / (mx - mn);
            glm::vec3 gf = glm::clamp(uvw, glm::vec3(0.0f), glm::vec3(1.0f)) * glm::vec3(n - 1);
            glm::ivec3 b = glm::clamp(glm::ivec3(gf), glm::ivec3(0), n - 2);
            glm::vec3 f = gf - glm::vec3(b);
            auto at = [&](int dx, int dy, int dz) {
                const uint8_t* p8 = &rgba8[((size_t(b.z + dz) * n.y + (b.y + dy)) * n.x + (b.x + dx)) * 4];
                return glm::vec4(float(p8[0]), float(p8[1]), float(p8[2]), float(p8[3])) * (1.0f / 255.0f);
            };
            glm::vec4 raw = glm::mix(glm::mix(glm::mix(at(0,0,0), at(1,0,0), f.x), glm::mix(at(0,1,0), at(1,1,0), f.x), f.y),
                                     glm::mix(glm::mix(at(0,0,1), at(1,0,1), f.x), glm::mix(at(0,1,1), at(1,1,1), f.x), f.y), f.z);
            return glm::vec4(glm::vec3(raw) * 2.0f - 1.0f, raw.w * kEarTexSpan - kEarTexBias);
        }
        bool contains(const glm::vec3& q) const {
            return valid && q.x > mn.x && q.y > mn.y && q.z > mn.z && q.x < mx.x && q.y < mx.y && q.z < mx.z;
        }
    };
    EarVol earVol_[2];                  // [0] = +x ear, [1] = -x ear
    double earVolMs = 0.0;
    static constexpr float kEarMargin = 0.0010f;
    bool nearEarVolume(const glm::vec3& q, float pad) const {
        for (const auto& V : earVol_)
            if (V.valid && q.x > V.mn.x - pad && q.y > V.mn.y - pad && q.z > V.mn.z - pad && q.x < V.mx.x + pad && q.y < V.mx.y + pad && q.z < V.mx.z + pad)
                return true;
        return false;
    }
    // Rendered-fibre auricle clamp (head space). Mirrored exactly by the strand vertex shaders (fbh_*.vert). One push
    // along the field normal to the margin; if that leaves the fibre inside (a deep point in the thin plate, where the
    // nearest surface can be the far side), bisect back along the segment to its guide point, which lies on the side
    // the hair came from. Returns true if the point moved.
    bool clampEar(glm::vec3& qh, const glm::vec3& gh) const {
        static const bool off = std::getenv("FBH_NO_EAR_CLAMP") != nullptr;   // ablation: GPU and CPU replica alike
        if (off) return false;
        const int side = qh.x >= C.x ? 0 : 1;
        const EarVol& V = earVol_[side];
        if (!V.contains(qh)) return false;
        glm::vec4 sv = V.sample(qh);
        if (sv.w >= kEarMargin) return false;
        const glm::vec3 q0 = qh;
        for (int it = 0; it < 2 && sv.w < 0.5f * kEarMargin; ++it) {   // gradient pushes (shallow contacts: one)
            qh += glm::vec3(sv) * (kEarMargin - sv.w);
            sv = V.sample(qh);
        }
        if (sv.w >= 0.5f * kEarMargin) return true;
        const glm::vec3 dg = gh - q0;
        if (glm::dot(dg, dg) < 0.030f * 0.030f && V.sample(gh).w >= kEarMargin) {
            // deep in the plate: back along the segment to the guide point (the side the hair came from)
            float lo = 0.0f, hi = 1.0f;
            for (int it = 0; it < 4; ++it) {
                float mid = 0.5f * (lo + hi);
                if (V.sample(glm::mix(gh, q0, mid)).w >= kEarMargin) lo = mid; else hi = mid;
            }
            qh = glm::mix(gh, q0, lo);
            return true;
        }
        // guide point inside too: leave the plate laterally (outward from the head on this side), 1.5 mm steps
        glm::vec3 out(side == 0 ? 1.0f : -1.0f, 0.0f, 0.0f);
        qh = q0;
        for (int it = 0; it < 4 && V.sample(qh).w < kEarMargin; ++it) qh += out * 0.0015f;
        return true;
    }

    bool load(const std::string& objPath, const std::string& sdfCacheDir, std::string& err) {
        v5h7::TriBVH tmp;
        if (!v5h7::loadOBJ(objPath, tmp, true) || tmp.V.empty() || tmp.tris.empty()) {
            err = "cannot load valid skin/head mesh from " + objPath;
            return false;
        }
        v5h7::Vec3 span = tmp.meshMax - tmp.meshMin;
        double maxSpan = std::max({span.x, span.y, span.z});
        double minSpan = std::min({span.x, span.y, span.z});
        if (maxSpan > 0.95 || minSpan < 0.06 || !std::isfinite(maxSpan)) {
            char buf[256];
            std::snprintf(buf, sizeof(buf),
                          "head mesh '%s' bounding-box span (%.3f x %.3f x %.3f) is outside valid metre human-head range [0.06, 0.95] m",
                          objPath.c_str(), span.x, span.y, span.z);
            err = buf;
            return false;
        }
        bvh = std::move(tmp);
        isDeformed = false;
        reuseRefFlood_ = false;
        refOutside_.clear();
        initFromBvh(sdfCacheDir);
        sourcePath = objPath;
        return true;
    }

    // Rebuild from live (possibly deformed) vertex data.
    void loadFromBuffers(const std::vector<glm::vec3>& verts, const std::vector<std::array<int, 3>>& faces,
                         const std::vector<int>& regions, const std::string& sdfCacheDir) {
        std::vector<v5h7::Vec3> v(verts.size());
        for (size_t i = 0; i < verts.size(); ++i) v[i] = toV(verts[i]);
        bvh.buildFromBuffers(v, faces, regions);
        isDeformed = true;
        // a rig-deformed head reuses the neutral head's inside/outside labelling (an open mouth would let the flood
        // into the head interior and label it outside)
        reuseRefFlood_ = !refOutside_.empty();
        initFromBvh(sdfCacheDir);
    }
    void loadFromBuffers(const std::vector<glm::vec3>& verts, const std::vector<std::array<int, 3>>& faces,
                         const std::string& sdfCacheDir) {
        std::vector<int> regs(faces.size(), 0);
        loadFromBuffers(verts, faces, regs, sdfCacheDir);
    }

    // Exact multi-res head SDF smoothly C0-unioned with analytic neck/shoulder/torso capsules across the open bust rim.
    float sdfExact(const glm::vec3& p, glm::vec3& grad) const {
        // P11 X96: below the chin (neck, trapezius, bust cut) the same skin-mesh-plus-capsules solid as the clamp volume
        static const bool p10 = std::getenv("FBH_P10_SOLID") != nullptr;
        if (!p10 && !body.empty() && p.y < meshBottomY + 0.10f) return sdfSkinSolid(p, grad);
        float bodyBest = 1e9f;
        glm::vec3 bodyGrad(0.0f, 1.0f, 0.0f);
        for (const auto& c : body) {
            glm::vec3 n;
            float d = c.dist(p, n);
            if (d < bodyBest) { bodyBest = d; bodyGrad = n; }
        }
        const float yLo = meshBottomY + 0.038f;
        if (p.y <= yLo) {
            if (bodyBest > 1e8f) { grad = glm::vec3(0, 1, 0); return 0.2f; }
            grad = bodyGrad;
            return bodyBest;
        }
        float bvhBest = 1e9f;
        glm::vec3 bvhGrad(0.0f, 1.0f, 0.0f);
        double coarse = bvh.querySDFLUT(toV(p));
        if (coarse > 0.014 && !anat.inEarProximity(toV(p))) {
            bvhBest = float(coarse);
            bvhGrad = glm::normalize(p - C + glm::vec3(0, 1e-7f, 0));
        } else {
            v5h7::Vec3 g; double err = 0;
            double d = bvh.queryMultiResSDFWithGrad(toV(p), g, err);
            bvhBest = float(d);
            bvhGrad = toGlm(g);
        }
        if (!unionVol.empty()) {
            // Thin pinched ear helices and deformed cheeks can flip the BVH pseudo-normal sign
            // (both false-negative in open air and false-positive inside the skull). Verify against
            // the topologically flooded union SDF and ray parity symmetrically before trusting the sign.
            const float dU = sdf(p);
            const bool bvhNeg = bvhBest < 0.0f;
            const bool uNeg = dU < 0.0f;
            const bool signDisagree = (bvhNeg != uNeg) && (std::abs(bvhBest) > 0.00025f || std::abs(dU) > 0.001f);
            const bool largeDisagree = (bvhNeg && dU > 0.0015f) || (!bvhNeg && dU < -0.001f);
            if (signDisagree || largeDisagree) {
                const bool in = parityInside(p);
                if (in != bvhNeg) {
                    v5h7::Vec3 nb, closest;
                    const double sd = bvh.signedDistance(toV(p), nb, &closest);
                    const double ad = std::abs(sd);
                    const v5h7::Vec3 diff = toV(p) - closest;
                    const double dl = std::sqrt(v5h7::dot(diff, diff));
                    bvhBest = float(in ? -ad : ad);
                    if (dl > 1e-7) {
                        const double s = in ? -1.0 : 1.0;
                        bvhGrad = glm::vec3(float(diff.x * s / dl), float(diff.y * s / dl), float(diff.z * s / dl));
                    } else {
                        bvhGrad = (sd < 0.0) != in ? -toGlm(nb) : toGlm(nb);
                    }
                }
            }
        }
        float unionBest = bvhBest;
        glm::vec3 unionGrad = bvhGrad;
        if (bodyBest < unionBest) { unionBest = bodyBest; unionGrad = bodyGrad; }
        const float yHi = meshBottomY + 0.078f;
        if (p.y < yHi && bodyBest < 1e8f) {
            float w = glm::smoothstep(yLo, yHi, p.y);
            float dBlend = glm::mix(bodyBest, unionBest, w);
            glm::vec3 gBlend = glm::mix(bodyGrad, unionGrad, w);
            float gl = glm::length(gBlend);
            grad = gl > 1e-6f ? (gBlend / gl) : bodyGrad;
            return dBlend;
        }
        if (unionBest > 1e8f) { grad = glm::vec3(0, 1, 0); return 0.2f; }
        grad = unionGrad;
        return unionBest;
    }

    // Exact skin-only distance (triangle BVH, no coarse LUT) unioned with the body capsules like sdfExact().
    // The coarse/multi-res SDF includes the open oral-interior shells, so it treats the mouth cavity as air;
    // hair must treat the head as solid there. Used to build the collision volume.
    // P11 X96: solid = (skin mesh ∩ the region above the bust-cut surface) ∪ body capsules, as a min/max of distance
    // fields, so it is 1-Lipschitz (the clearance gate of the hair clamp relies on that). P10 blended mesh -> capsules
    // over a fixed 38-78 mm height band above the mesh bottom; the rim is not flat (≈5 mm above the bottom at the
    // front, 15-30 mm at the back, up to 60 mm at the shoulder tips), so that band handed a 25 mm deep wedge of
    // visible trapezius to the neck capsule, which underfits it: hair sat inside the skin while the field (and the
    // audit built on it) reported -2 mm. The cut surface is a smooth height field through the open-boundary (rim)
    // vertices of the skin mesh; its vertical distance is divided by kCutL so the term stays 1-Lipschitz on the
    // sloping shoulders. Below the cut only the capsules count. Probe: tools/collision_probe.cpp.
    static constexpr float kCutL = 1.5f;
    static constexpr float kRimHi = 0.016f;   // audit: rim zone (parity undefined) within this of the cut
    std::vector<std::pair<glm::vec3, glm::vec3>> rimEdges;   // open-boundary edges of the bust cut
    std::vector<glm::vec3> rimVerts;
    void buildRim() {
        rimEdges.clear(); rimVerts.clear();
        std::map<std::pair<int, int>, int> use;
        for (const auto& t : bvh.tris) {
            const int v[3] = {t.i0, t.i1, t.i2};
            for (int k = 0; k < 3; ++k) use[{std::min(v[k], v[(k + 1) % 3]), std::max(v[k], v[(k + 1) % 3])}]++;
        }
        std::map<int, int> seen;
        for (const auto& [e, n] : use) {
            if (n != 1) continue;
            glm::vec3 a = toGlm(bvh.V[e.first]), b = toGlm(bvh.V[e.second]);
            if (a.y < meshBottomY + 0.08f && b.y < meshBottomY + 0.08f) {
                rimEdges.push_back({a, b});
                if (!seen[e.first]++) rimVerts.push_back(a);
                if (!seen[e.second]++) rimVerts.push_back(b);
            }
        }
    }
    float rimDist(const glm::vec3& q) const {
        float best = 1e9f;
        for (const auto& [a, b] : rimEdges) {
            glm::vec3 ab = b - a;
            float t = glm::clamp(glm::dot(q - a, ab) / glm::max(1e-12f, glm::dot(ab, ab)), 0.0f, 1.0f);
            best = std::min(best, glm::length(q - (a + ab * t)));
        }
        return best;
    }
    // height of the cut surface above (x, z): inverse-distance weighting of the rim vertices in the horizontal plane
    float cutHeight(float x, float z) const {
        if (rimVerts.empty()) return -1e9f;
        double ws = 0.0, hs = 0.0;
        for (const auto& v : rimVerts) {
            double d2 = double(v.x - x) * (v.x - x) + double(v.z - z) * (v.z - z) + 4e-4;
            double w = 1.0 / (d2 * d2);
            ws += w; hs += w * v.y;
        }
        return float(hs / ws);
    }
    bool nearCut(const glm::vec3& p) const { return !rimVerts.empty() && p.y < cutHeight(p.x, p.z) + kRimHi; }
    float bodyDist(const glm::vec3& p, glm::vec3& g) const {
        float best = 1e9f; g = glm::vec3(0.0f, 1.0f, 0.0f);
        for (const auto& c : body) { glm::vec3 n; float d = c.dist(p, n); if (d < best) { best = d; g = n; } }
        return best;
    }
    // value of the X96 solid; which = 0 capsules, 1 skin mesh, 2 cut face decide
    float skinSolidValue(const glm::vec3& p, int& which, glm::vec3& grad) const {
        glm::vec3 bodyGrad;
        const float bodyBest = bodyDist(p, bodyGrad);
        const float yc = cutHeight(p.x, p.z);
        const float dCut = rimVerts.empty() ? -1e9f : (yc - p.y) / kCutL;
        if (dCut >= bodyBest) { which = 0; grad = bodyGrad; return bodyBest; }   // the clipped mesh cannot be nearer
        v5h7::Vec3 n;
        const float dh = float(bvh.signedDistance(toV(p), n));
        const float dm = std::max(dh, dCut);
        if (bodyBest <= dm) { which = 0; grad = bodyGrad; return bodyBest; }
        if (dh >= dCut) { which = 1; grad = toGlm(n); return dh; }
        const float e = 0.002f;
        glm::vec3 gc((cutHeight(p.x + e, p.z) - cutHeight(p.x - e, p.z)) / (2.0f * e), -1.0f,
                     (cutHeight(p.x, p.z + e) - cutHeight(p.x, p.z - e)) / (2.0f * e));
        which = 2; grad = glm::normalize(gc);
        return dCut;
    }
    float sdfSkinSolid(const glm::vec3& p, glm::vec3& grad) const {
        static const bool p10 = std::getenv("FBH_P10_SOLID") != nullptr;
        if (p10) return sdfSkinSolidP10(p, grad);
        int which;
        return skinSolidValue(p, which, grad);
    }

    float sdfSkinSolidP10(const glm::vec3& p, glm::vec3& grad) const {
        float bodyBest = 1e9f;
        glm::vec3 bodyGrad(0.0f, 1.0f, 0.0f);
        for (const auto& c : body) {
            glm::vec3 n;
            float d = c.dist(p, n);
            if (d < bodyBest) { bodyBest = d; bodyGrad = n; }
        }
        const float yLo = meshBottomY + 0.038f, yHi = meshBottomY + 0.078f;
        if (p.y <= yLo) { grad = bodyGrad; return bodyBest; }
        v5h7::Vec3 n;
        float dh = float(bvh.signedDistance(toV(p), n));
        glm::vec3 gh = toGlm(n);
        float u = dh; glm::vec3 ug = gh;
        if (bodyBest < u) { u = bodyBest; ug = bodyGrad; }
        if (p.y < yHi) {
            float w = glm::smoothstep(yLo, yHi, p.y);
            // P10 X92: the gradient of the blend includes the blend weight's own derivative, (u - body) dw/dy. Without
            // it the stored normal in the bust-cut band (capsules ~10 mm out, open neck mesh ~2 mm in) did not point out
            // of the solid, the hair clamp's push went deeper and fell back to a partial step: the shoulder contacts
            static const bool p9grad = std::getenv("FBH_P9_BAND_GRAD") != nullptr;
            float tw = (p.y - yLo) / (yHi - yLo);
            float dw = 6.0f * tw * (1.0f - tw) / (yHi - yLo);
            glm::vec3 gb = glm::mix(bodyGrad, ug, w) + (p9grad ? glm::vec3(0.0f) : glm::vec3(0.0f, (u - bodyBest) * dw, 0.0f));
            float gl = glm::length(gb);
            grad = gl > 1e-6f ? gb / gl : bodyGrad;
            return glm::mix(bodyBest, u, w);
        }
        grad = ug;
        return u;
    }

    // Inside test by ray parity on the skin mesh (majority of 3 rays; all crossings counted). Used only where the
    // pseudo-normal sign and the topological field disagree near the surface.
    bool parityInside(const glm::vec3& p) const {
        static const bool p10 = std::getenv("FBH_P10_SOLID") != nullptr;
        if (p10 ? p.y < meshBottomY + 0.078f : p.y <= meshBottomY) { glm::vec3 g; return sdfSkinSolid(p, g) < 0.0f; }
        if (!p10 && nearCut(p)) { glm::vec3 g; return sdfSkinSolid(p, g) < 0.0f; }   // rays can leave through the cut
        const glm::vec3 dirs[3] = {glm::normalize(glm::vec3(1.0f, 0.013f, 0.021f)), glm::normalize(glm::vec3(-0.017f, 1.0f, 0.011f)),
                                   glm::normalize(glm::vec3(0.019f, -0.023f, 1.0f))};
        int votes = 0;
        for (const auto& d : dirs) {
            v5h7::Vec3 a = toV(p), b = toV(p + d * 0.6f), nrm;
            int hits = 0; double tLo = 1e-6, t = 0.0;
            while (hits < 64 && bvh.segmentCrosses(a, b, t, nrm, tLo)) { hits++; tLo = t + 1e-6; }
            votes += hits & 1;
        }
        return votes >= 2;
    }

    // Fast O(1) trilinear union SDF (built from exact multi-res head+ear SDF + body capsules, ~3.5ms for 1400 guides!)
    // posed (optional): the shoulders and torso where they are now, in head space. A nodding head leaves the torso where
    // it is; without this the hair lay on a torso that tilted with the head.
    float sdf(const glm::vec3& p, glm::vec3& grad, const std::vector<Capsule>* posed = nullptr, float posedTop = 1e9f) const {
        if (!unionVol.empty()) {
            glm::vec3 ext = unionMax - unionMin;
            glm::vec3 f = (p - unionMin) / ext * float(kUnionVolN - 1);
            if (f.x >= 0.0f && f.y >= 0.0f && f.z >= 0.0f &&
                f.x < float(kUnionVolN - 1) && f.y < float(kUnionVolN - 1) && f.z < float(kUnionVolN - 1)) {
                glm::ivec3 b(f);
                glm::vec3 t = f - glm::vec3(b);
                const int N = kUnionVolN;
                auto at = [&](int dx, int dy, int dz) -> const glm::vec4& {
                    return unionVol[(size_t(b.z + dz) * N + (b.y + dy)) * N + (b.x + dx)];
                };
                glm::vec4 c00 = glm::mix(at(0, 0, 0), at(1, 0, 0), t.x);
                glm::vec4 c10 = glm::mix(at(0, 1, 0), at(1, 1, 0), t.x);
                glm::vec4 c01 = glm::mix(at(0, 0, 1), at(1, 0, 1), t.x);
                glm::vec4 c11 = glm::mix(at(0, 1, 1), at(1, 1, 1), t.x);
                glm::vec4 v = glm::mix(glm::mix(c00, c10, t.y), glm::mix(c01, c11, t.y), t.z);
                float gl = glm::length(glm::vec3(v));
                grad = gl > 1e-6f ? glm::vec3(v) / gl : glm::vec3(0, 1, 0);
                // (nothing of the body reaches higher than posedTop: most hair is nowhere near it)
                if (posed && p.y - posedTop < v.w) for (const auto& c : *posed) { glm::vec3 n; float d = c.dist(p, n); if (d < v.w) { v.w = d; grad = n; } }
                return v.w;
            }
        }
        // Outside unionMin..unionMax, we are >= 45mm outside the head/neck mesh!
        // Evaluate ONLY the 5 analytic body capsules in O(1) (~20 flops) instead of expensive BVH queries!
        float best = 1e9f;
        glm::vec3 bestG(0.0f, 1.0f, 0.0f);
        for (const auto& c : posed ? *posed : body) {
            glm::vec3 n;
            float d = c.dist(p, n);
            if (d < best) { best = d; bestG = n; }
        }
        // Also bound distance to head sphere so far-field queries stay smooth
        glm::vec3 dc = p - C;
        float dl = glm::length(dc);
        float headFar = dl - 0.115f;
        if (headFar < best) {
            best = headFar;
            bestG = dl > 1e-6f ? (dc / dl) : glm::vec3(0, 1, 0);
        }
        grad = bestG;
        return best;
    }
    float sdf(const glm::vec3& p) const { glm::vec3 g; return sdf(p, g); }

    // Anterior facial keep-out shield (eyes, nose bridge/tip, mouth) for loose wind-blown strands
    // so gale-force wind wraps strands naturally over the forehead or below the chin instead of across the eyes.
    float faceShieldSdf(const glm::vec3& p, glm::vec3& grad) const {
        glm::vec3 fc = C + glm::vec3(0.0f, -0.026f, 0.044f);
        glm::vec3 rad(0.060f, 0.062f, 0.054f);
        glm::vec3 q = (p - fc) / rad;
        float r = glm::length(q);
        if (r < 1e-6f) { grad = glm::vec3(0, 0, 1); return -0.05f; }
        glm::vec3 g = q / (r * rad);
        float gl = glm::length(g);
        grad = gl > 1e-6f ? g / gl : glm::vec3(0, 0, 1);
        return (r - 1.0f) / glm::max(gl, 15.0f);
    }

    // True on the auricle itself (any surface or point lying on/in the ear, including the concha floor).
    // The fitted ear ellipse under-covers real ears (vertically and over the tragus), so: inside the forward-
    // extended ellipse anything lateral of 5 mm medial to the ear root; inside the exact ear bounding box only
    // points lateral of the root (the skull above/behind the ear keeps its hair).
    bool onAuricle(const glm::vec3& p, float lateralPad = 0.0f) const {
        const auto& e = (p.x >= C.x) ? anat.earL : anat.earR;
        if (!e.valid) return false;
        float ax = std::abs(p.x - C.x);
        float earOuter = std::max(std::abs(float(e.bmax.x) - C.x), std::abs(float(e.bmin.x) - C.x));
        const EarMask& m = earMask_[p.x >= C.x ? 0 : 1];
        if (m.valid) // silhouette mask of the whole auricle (concha floor, tragus and cranial side included)
            return ax > m.minLat && ax < m.maxLat + lateralPad && earMaskDist(p) <= lateralPad;
        if (ax > earOuter + lateralPad) return false;
        float dy = float((p.y - e.center.y) / e.ry);
        float zr = (p.z > e.center.z) ? float(e.rz) * 1.35f : float(e.rz);
        float dz = float(p.z - e.center.z) / zr;
        if (dy * dy + dz * dz < 1.0f && ax > float(e.rootLatX) - 0.005f) return true;
        bool inBox = p.y > float(e.bmin.y) && p.y < float(e.bmax.y) && p.z > float(e.bmin.z) && p.z < float(e.bmax.z);
        return inBox && ax > float(e.rootLatX) + 0.0005f;
    }

    // Geometric ambient occlusion per mesh vertex: 32 cosine-distributed rays of 12 mm from just above the surface
    // against the skin BVH (local occlusion only: folds of the ear, the alar crease, nostril rims, lid creases).
    // Cached by mesh hash in cacheDir; vertices off the skin keep 1.
    std::vector<float> computeVertexAO(const std::string& cacheDir) const {
        std::vector<float> ao(bvh.V.size(), 1.0f);
        char name[64];
        std::snprintf(name, sizeof(name), "/ao_%016llx_v2.bin", (unsigned long long)meshHash);
        std::string path = cacheDir + name;
        if (FILE* f = std::fopen(path.c_str(), "rb")) {
            size_t n = std::fread(ao.data(), sizeof(float), ao.size(), f);
            std::fclose(f);
            if (n == ao.size()) return ao;
            ao.assign(bvh.V.size(), 1.0f);
        }
        std::vector<uint8_t> onSkin(bvh.V.size(), 0);
        for (const auto& t : bvh.tris) onSkin[size_t(t.i0)] = onSkin[size_t(t.i1)] = onSkin[size_t(t.i2)] = 1;
        // cosine-weighted hemisphere about +z (Fibonacci spiral); the ear is a deep bowl with fine folds: more and longer rays there
        auto hemisphere = [](int R) {
            std::vector<glm::vec3> d(R);
            for (int k = 0; k < R; ++k) {
                float r = std::sqrt((float(k) + 0.5f) / float(R)), ph = float(k) * 2.39996323f;
                d[size_t(k)] = glm::vec3(r * std::cos(ph), r * std::sin(ph), std::sqrt(std::max(0.0f, 1.0f - r * r)));
            }
            return d;
        };
        const std::vector<glm::vec3> skinDirs = hemisphere(32), earDirs = hemisphere(96);
        #pragma omp parallel for schedule(dynamic, 256)
        for (int i = 0; i < int(bvh.V.size()); ++i) {
            if (!onSkin[size_t(i)]) continue;
            glm::vec3 n = toGlm(bvh.vnorm[size_t(i)]);
            if (glm::length(n) < 0.5f) continue;
            n = glm::normalize(n);
            glm::vec3 t = glm::normalize(std::abs(n.x) < 0.9f ? glm::cross(n, glm::vec3(1, 0, 0)) : glm::cross(n, glm::vec3(0, 1, 0)));
            glm::vec3 b = glm::cross(n, t);
            glm::vec3 o = toGlm(bvh.V[size_t(i)]) + n * 0.0003f;
            const bool ear = earMaskDist(o, true) < 0.004f;
            const auto& dirs = ear ? earDirs : skinDirs;
            const int R = int(dirs.size());
            const float reach = ear ? 0.024f : 0.012f;
            float rot = float(i) * 0.618034f * 6.2831853f; // per-vertex rotation decorrelates the pattern
            float cr = std::cos(rot), sr = std::sin(rot);
            int hit = 0;
            for (int k = 0; k < R; ++k) {
                glm::vec3 dl(dirs[k].x * cr - dirs[k].y * sr, dirs[k].x * sr + dirs[k].y * cr, dirs[k].z);
                glm::vec3 d = t * dl.x + b * dl.y + n * dl.z;
                v5h7::Vec3 nrm; double th = 0.0;
                if (bvh.segmentCrosses(toV(o), toV(o + d * reach), th, nrm, 1e-6)) hit++;
            }
            ao[size_t(i)] = 1.0f - float(hit) / float(R);
        }
        if (FILE* f = std::fopen(path.c_str(), "wb")) { std::fwrite(ao.data(), sizeof(float), ao.size(), f); std::fclose(f); }
        return ao;
    }

    // How thin the auricle is at each vertex: 1 where light passes (rim, lobe: up to ~3 mm), 0 where flesh and skull lie behind.
    // Smoothed over the surface, zero outside the ear.
    std::vector<float> computeEarThinness() const {
        std::vector<float> thin(bvh.V.size(), 0.0f);
        std::vector<uint8_t> ear(bvh.V.size(), 0);
        for (const auto& t : bvh.tris)
            for (size_t i : {size_t(t.i0), size_t(t.i1), size_t(t.i2)}) ear[i] = earMaskDist(toGlm(bvh.V[i])) < 0.002f;
        #pragma omp parallel for schedule(dynamic, 256)
        for (int i = 0; i < int(bvh.V.size()); ++i) {
            if (!ear[size_t(i)]) continue;
            const glm::vec3 n = toGlm(bvh.vnorm[size_t(i)]);
            if (glm::length(n) < 0.5f) continue;
            const glm::vec3 d = -glm::normalize(n), o = toGlm(bvh.V[size_t(i)]) + d * 0.0003f;
            v5h7::Vec3 nrm; double th = 1.0;
            const float mm = bvh.segmentCrosses(toV(o), toV(o + d * 0.012f), th, nrm, 1e-6) ? float(th) * 12.0f : 12.0f;
            thin[size_t(i)] = 1.0f - glm::smoothstep(2.5f, 8.0f, mm);
        }
        std::vector<float> sum(thin.size()), cnt(thin.size());
        for (int pass = 0; pass < 4; ++pass) {
            std::fill(sum.begin(), sum.end(), 0.0f); std::fill(cnt.begin(), cnt.end(), 0.0f);
            for (const auto& t : bvh.tris) {
                const size_t v[3] = {size_t(t.i0), size_t(t.i1), size_t(t.i2)};
                if (!(ear[v[0]] || ear[v[1]] || ear[v[2]])) continue;
                const float s = thin[v[0]] + thin[v[1]] + thin[v[2]];
                for (size_t i : v) { sum[i] += s; cnt[i] += 3.0f; }
            }
            for (size_t i = 0; i < thin.size(); ++i) if (cnt[i] > 0.0f) thin[i] = sum[i] / cnt[i];
        }
        return thin;
    }

    // Moves p in (y,z) out of the auricle silhouette along the distance gradient until it is pad outside.
    bool earMaskPushOut(glm::vec3& p, float pad) const {
        bool moved = false;
        for (int it = 0; it < 8; ++it) {
            float d = earMaskDist(p);
            if (d >= pad || d > 0.5f) break;
            const float h = 0.0006f;
            glm::vec3 gy = p, gz = p; gy.y += h; gz.z += h;
            glm::vec2 g((earMaskDist(gy) - d) / h, (earMaskDist(gz) - d) / h);
            if (glm::length(g) < 1e-3f) g = glm::vec2(1, 0);
            g = glm::normalize(g);
            p.y += g.x * (pad - d + 0.0005f);
            p.z += g.y * (pad - d + 0.0005f);
            moved = true;
        }
        return moved;
    }

    // Smoothly keeps a simulated driver guide node out of the concave auricle concha bowl
    // by projecting out of the shorter face of the convex-hull ear prism (either laterally
    // over the outer helix or along the 2D (y,z) silhouette rim).
    bool clampEarBowl(glm::vec3& q, float pad = 0.0025f) const {
        const int side = q.x >= C.x ? 0 : 1;
        const EarMask& m = earMask_[side];
        if (!m.valid) return false;
        const float lat = std::abs(q.x - C.x);
        if (lat < m.minLat || lat > m.maxLat + pad) return false;
        const float dMask = earMaskDist(q, false);
        if (dMask >= pad || dMask > 0.5f) return false;
        const float latNeed = (m.maxLat + pad) - lat;
        const float rimNeed = pad - dMask;
        if (latNeed <= rimNeed) {
            q.x = C.x + (side == 0 ? 1.0f : -1.0f) * (m.maxLat + pad);
            return true;
        }
        return earMaskPushOut(q, pad);
    }

    // Signed (y,z) distance in metres to the auricle silhouette on p's side (< 0 inside); 1 when no mask exists
    // or p is medial of the ear's depth range.
    float earMaskDist(const glm::vec3& p, bool anyDepth = false) const {
        const EarMask& m = earMask_[p.x >= C.x ? 0 : 1];
        if (!m.valid || std::abs(p.x - C.x) < (anyDepth ? 0.04f : m.minLat)) return 1.0f;
        float fy = (p.y - m.y0) / m.res, fz = (p.z - m.z0) / m.res;
        float cy = std::clamp(fy, 0.0f, float(m.ny - 1)), cz = std::clamp(fz, 0.0f, float(m.nz - 1));
        return m.dist[size_t(cy) * size_t(m.nz) + size_t(cz)] + std::hypot(fy - cy, fz - cz) * m.res;
    }

    // Anatomical hairline signed distance, adjustable by the style.
    // photo: the hairline seen in photographs, where they saw one; the style's offsets still move it.
    float scalpDist(const glm::vec3& p, const glm::vec3& n, float hairlineOffsetM, float napeOffsetM, const PhotoHair* photo = nullptr) const {
        float front = glm::smoothstep(C.z - 0.01f, C.z + 0.045f, p.z);
        float nape = (1.0f - glm::smoothstep(C.z - 0.03f, C.z + 0.0f, p.z)) * (1.0f - glm::smoothstep(C.y - 0.06f, C.y - 0.02f, p.y));
        glm::vec3 q = p - glm::vec3(0, hairlineOffsetM * front + napeOffsetM * nape, 0);
        // the ear itself never bears scalp hair: inside the ear outline (y,z) and lateral of 5 mm medial to the ear
        // root (covers the concha floor). Without this, heads whose ear is part of the skin material grew roots and
        // drew the dark scalp base inside the concha.
        if (onAuricle(p)) return -0.01f;
        float d = float(v5h7::hairlineSignedDist(toV(q), toV(n), anat, false));
        if (photo) {
            const PhotoHair::Sample s = photo->at(p);
            d = glm::mix(d, s.hairline - hairlineOffsetM * front - napeOffsetM * nape, s.hairlineW);
        }
        // bare skin margin (4 mm) around the auricle root, so no root sits on the ear's edge
        float em = earMaskDist(p, true); // side projection at any depth: the face narrows in front of the ear
        if (em > 0.5f) return d;
        // the sideburn tapers gradually around the ear root with a continuous supra-auricular curve
        const EarMask& m = earMask_[p.x >= C.x ? 0 : 1];
        float ant = glm::smoothstep(m.cz - 0.006f, m.cz + 0.012f, p.z) *
                    (1.0f - glm::smoothstep(m.topY - 0.022f, m.topY + 0.012f, p.y));
        return std::min(d, em - 0.0032f - 0.0045f * ant);
    }

    // Head-spherical direction: azimuth 0 = face (+z), 90 = +x, 180 = back; elevation up.
    glm::vec3 sphDir(float azDeg, float elDeg) const {
        float az = glm::radians(azDeg), el = glm::radians(elDeg);
        return glm::vec3(std::sin(az) * std::cos(el), std::sin(el), std::cos(az) * std::cos(el));
    }
    void toSph(const glm::vec3& p, float& azDeg, float& elDeg) const {
        glm::vec3 d = glm::normalize(p - C);
        azDeg = glm::degrees(std::atan2(d.x, d.z));
        elDeg = glm::degrees(std::asin(glm::clamp(d.y, -1.0f, 1.0f)));
    }

    // Point on the head surface (offset outward by liftM) along a head-spherical ray.
    glm::vec3 surfacePoint(float azDeg, float elDeg, float liftM, glm::vec3* outN = nullptr) const {
        glm::vec3 dir = sphDir(azDeg, elDeg);
        float lo = 0.0f, hi = 0.30f;
        for (int it = 0; it < 40; ++it) {
            float mid = 0.5f * (lo + hi);
            v5h7::Vec3 n;
            double d = bvh.signedDistance(toV(C + dir * mid), n);
            if (d > liftM) hi = mid; else lo = mid;
        }
        glm::vec3 p = C + dir * hi;
        if (outN) { glm::vec3 g; sdfExact(p, g); *outN = g; }
        return p;
    }

    // Area-weighted samples of the skin surface (region == 0, excluding Material_EarSkin region == 1) inside the hairline.
    std::vector<ScalpPoint> sampleScalp(int count, float hairlineOffsetM, float napeOffsetM, float minInsideM,
                                        std::mt19937& rng, float occipitalBoost = 1.0f, const PhotoHair* photo = nullptr) const {
        std::vector<int> tri;
        std::vector<double> cdf;
        double acc = 0;
        for (size_t i = 0; i < bvh.tris.size(); ++i) {
            const auto& t = bvh.tris[i];
            if (t.region != 0 || t.area < 1e-11) continue;
            glm::vec3 c = toGlm(t.cent);
            if (c.y < C.y - 0.155f) continue;
            if (scalpDist(c, toGlm(t.fnorm), hairlineOffsetM, napeOffsetM, photo) < -0.01f) continue;
            if (glm::dot(toGlm(t.fnorm), glm::normalize(c - C)) < 0.15f) continue;
            double w = t.area;
            // Boost posterior/nape & supra-auricular temple density for lush rear & side coverage
            if (c.z < C.z - 0.020f) w *= double(occipitalBoost);
            if (std::abs(c.x - C.x) > float(anat.rx * 0.65) && c.y < C.y + 0.020f) w *= 1.25;
            acc += w;
            tri.push_back(int(i));
            cdf.push_back(acc);
        }
        std::vector<ScalpPoint> out;
        if (tri.empty()) return out;
        std::uniform_real_distribution<double> u(0.0, 1.0);
        int guard = 0;
        out.reserve(count);
        while ((int)out.size() < count && guard++ < count * 30) {
            size_t k = std::lower_bound(cdf.begin(), cdf.end(), u(rng) * acc) - cdf.begin();
            const auto& t = bvh.tris[tri[std::min(k, tri.size() - 1)]];
            double r1 = std::sqrt(u(rng)), r2 = u(rng);
            double w0 = 1 - r1, w1 = r1 * (1 - r2), w2 = r1 * r2;
            glm::vec3 p = toGlm(t.a * w0 + t.b * w1 + t.c * w2);
            glm::vec3 n = glm::normalize(toGlm(bvh.vnorm[t.i0] * w0 + bvh.vnorm[t.i1] * w1 + bvh.vnorm[t.i2] * w2));
            float sd = scalpDist(p, n, hairlineOffsetM, napeOffsetM, photo);
            if (sd < minInsideM) continue;
            out.push_back({p, n, sd});
        }
        return out;
    }

private:
    void initFromBvh(const std::string& sdfCacheDir) {
        anat = v5h7::analyzeHead(bvh);
        bool hit = false;
        v5h7::loadOrBuildMultiResSDF(bvh, anat, sdfCacheDir, hit);
        meshHash = bvh.meshHash64;
        C = toGlm(anat.C);
        meshBottomY = float(bvh.meshMin.y);
        faceFrontZ = float(bvh.meshMax.z);
        chinY = C.y - 0.125f;
        float bestY = 1e9f;
        for (const auto& v : bvh.V) {
            if (v.z > C.z + 0.06 && std::abs(v.x - C.x) < 0.015 && v.y > C.y - 0.2 && v.y < C.y - 0.05)
                bestY = std::min(bestY, float(v.y));
        }
        if (bestY < 1e8f) chinY = bestY;
        buildEarMasks();
        buildBody();
        buildRim();
        buildUnionVolume();
        loadOrBuildEarVolumes(sdfCacheDir);
    }

    // Lateral (y,z) silhouette of each auricle. The ear envelope from analyzeHead is a box clipped to a fixed depth
    // window (it misses the tragus and concha on Face5) and a fixed-radius ellipse, so the concha floor and the
    // ear/head bridge triangles counted as scalp and carried the dark hair base layer. Here every skin triangle
    // protruding 3 mm beyond the temporal wall (plus Material_EarSkin) is rasterised at 0.5 mm, the largest
    // component is kept, closed by 3 mm and hole-filled (the concha is enclosed by the rim), and a signed chamfer
    // distance is stored. Points from 16 mm medial of the ear root outward that project inside are auricle.
    void buildEarMasks() {
        for (int side = 0; side < 2; ++side) {
            EarMask& m = earMask_[side];
            m = EarMask{};
            const auto& e = side == 0 ? anat.earL : anat.earR;
            const double sgn = side == 0 ? 1.0 : -1.0;
            if (!e.valid) continue;
            const double wallX = e.rootLatX - 0.0018;
            m.res = 0.0005f;
            m.y0 = float(C.y) - 0.115f; m.z0 = float(C.z) - 0.070f;
            m.ny = 240; m.nz = 220; // 120 x 110 mm window around the ear
            std::vector<uint8_t> occ(size_t(m.ny) * m.nz, 0);
            float maxLat = 0.0f;
            auto lat = [&](const v5h7::Vec3& q) { return (q.x - C.x) * sgn; };
            auto inWindow = [&](const v5h7::Vec3& c) {
                double dy = c.y - C.y, dz = c.z - C.z;
                return dy > -0.105 && dy < 0.02 && dz > -0.065 && dz < 0.045;
            };
            const float minLat = float(e.rootLatX) - 0.016f;
            std::vector<uint8_t> take(bvh.tris.size(), 0);
            std::vector<int> seeds;
            for (size_t ti = 0; ti < bvh.tris.size(); ++ti) {
                const auto& t = bvh.tris[ti];
                if (t.region == 1 && lat(t.cent) > 0.02) { take[ti] = 1; seeds.push_back(int(ti)); continue; }
                if (t.region != 0 || !inWindow(t.cent)) continue;
                if (lat(t.a) < wallX + 0.003 || lat(t.b) < wallX + 0.003 || lat(t.c) < wallX + 0.003) continue;
                take[ti] = 1; seeds.push_back(int(ti));
            }
            // Grow from the protruding rim across edge-adjacent fine triangles (longest edge < 6.5 mm): the auricle
            // is finely tessellated and continuous with its rim, so this follows the ear surface into the concha,
            // crus and tragus, which lie at or medial of the temporal wall; coarse head skin stops the growth.
            {
                std::unordered_map<uint64_t, std::vector<int>> edgeTris;
                auto ek = [](uint32_t a, uint32_t b) { if (a > b) std::swap(a, b); return (uint64_t(a) << 32) | b; };
                auto fine = [&](const v5h7::TriInfo& t) {
                    double l = std::max({v5h7::len(t.a - t.b), v5h7::len(t.b - t.c), v5h7::len(t.c - t.a)});
                    return l < 0.0065;
                };
                for (size_t ti = 0; ti < bvh.tris.size(); ++ti) {
                    const auto& t = bvh.tris[ti];
                    if (t.region > 1 || !inWindow(t.cent) || lat(t.cent) < minLat) continue;
                    edgeTris[ek(t.i0, t.i1)].push_back(int(ti));
                    edgeTris[ek(t.i1, t.i2)].push_back(int(ti));
                    edgeTris[ek(t.i2, t.i0)].push_back(int(ti));
                }
                std::vector<int> st = seeds;
                while (!st.empty()) {
                    int ti = st.back(); st.pop_back();
                    const auto& t = bvh.tris[size_t(ti)];
                    for (uint64_t k : {ek(t.i0, t.i1), ek(t.i1, t.i2), ek(t.i2, t.i0)}) {
                        auto it = edgeTris.find(k);
                        if (it == edgeTris.end()) continue;
                        for (int nb : it->second) {
                            if (take[size_t(nb)] || !fine(bvh.tris[size_t(nb)])) continue;
                            take[size_t(nb)] = 1; st.push_back(nb);
                        }
                    }
                }
            }
            for (size_t ti = 0; ti < bvh.tris.size(); ++ti) {
                if (!take[ti]) continue;
                const auto& t = bvh.tris[ti];
                maxLat = std::max({maxLat, float(lat(t.a)), float(lat(t.b)), float(lat(t.c))});
                float ay = (float(t.a.y) - m.y0) / m.res, az = (float(t.a.z) - m.z0) / m.res;
                float by = (float(t.b.y) - m.y0) / m.res, bz = (float(t.b.z) - m.z0) / m.res;
                float cy = (float(t.c.y) - m.y0) / m.res, cz = (float(t.c.z) - m.z0) / m.res;
                int y0 = std::max(0, int(std::floor(std::min({ay, by, cy})))), y1 = std::min(m.ny - 1, int(std::ceil(std::max({ay, by, cy}))));
                int z0 = std::max(0, int(std::floor(std::min({az, bz, cz})))), z1 = std::min(m.nz - 1, int(std::ceil(std::max({az, bz, cz}))));
                float den = (by - ay) * (cz - az) - (cy - ay) * (bz - az);
                for (int iy = y0; iy <= y1; ++iy)
                    for (int iz = z0; iz <= z1; ++iz) {
                        float py = iy + 0.5f, pz = iz + 0.5f;
                        bool hit;
                        if (std::abs(den) < 1e-6f) hit = std::hypot(py - ay, pz - az) < 0.75f;
                        else {
                            float u = ((py - ay) * (cz - az) - (cy - ay) * (pz - az)) / den;
                            float v = ((by - ay) * (pz - az) - (py - ay) * (bz - az)) / den;
                            hit = u >= -0.02f && v >= -0.02f && u + v <= 1.04f;
                        }
                        if (hit) occ[size_t(iy) * m.nz + iz] = 1;
                    }
            }
            // largest 4-connected component
            std::vector<int> comp(occ.size(), -1);
            int best = -1, bestN = 0, nc = 0;
            for (size_t i = 0; i < occ.size(); ++i) {
                if (!occ[i] || comp[i] >= 0) continue;
                std::vector<size_t> st{i}; comp[i] = nc; int n = 0;
                while (!st.empty()) {
                    size_t k = st.back(); st.pop_back(); ++n;
                    int iy = int(k / m.nz), iz = int(k % m.nz);
                    const int nb[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
                    for (auto& d : nb) {
                        int y = iy + d[0], z = iz + d[1];
                        if (y < 0 || z < 0 || y >= m.ny || z >= m.nz) continue;
                        size_t q = size_t(y) * m.nz + z;
                        if (occ[q] && comp[q] < 0) { comp[q] = nc; st.push_back(q); }
                    }
                }
                if (n > bestN) { bestN = n; best = nc; }
                ++nc;
            }
            if (bestN < 200) continue; // < 0.5 cm^2: no auricle found
            for (size_t i = 0; i < occ.size(); ++i) occ[i] = comp[i] == best;
            auto chamfer = [&](const std::vector<uint8_t>& src) { // distance (cells) to the nearest set cell
                std::vector<float> d(src.size());
                for (size_t i = 0; i < src.size(); ++i) d[i] = src[i] ? 0.0f : 1e9f;
                const float a = 1.0f, b = 1.41421f;
                for (int y = 0; y < m.ny; ++y) for (int z = 0; z < m.nz; ++z) {
                    float& v = d[size_t(y) * m.nz + z];
                    if (y > 0) v = std::min(v, d[size_t(y - 1) * m.nz + z] + a);
                    if (z > 0) v = std::min(v, d[size_t(y) * m.nz + z - 1] + a);
                    if (y > 0 && z > 0) v = std::min(v, d[size_t(y - 1) * m.nz + z - 1] + b);
                    if (y > 0 && z + 1 < m.nz) v = std::min(v, d[size_t(y - 1) * m.nz + z + 1] + b);
                }
                for (int y = m.ny - 1; y >= 0; --y) for (int z = m.nz - 1; z >= 0; --z) {
                    float& v = d[size_t(y) * m.nz + z];
                    if (y + 1 < m.ny) v = std::min(v, d[size_t(y + 1) * m.nz + z] + a);
                    if (z + 1 < m.nz) v = std::min(v, d[size_t(y) * m.nz + z + 1] + a);
                    if (y + 1 < m.ny && z + 1 < m.nz) v = std::min(v, d[size_t(y + 1) * m.nz + z + 1] + b);
                    if (y + 1 < m.ny && z > 0) v = std::min(v, d[size_t(y + 1) * m.nz + z - 1] + b);
                }
                return d;
            };
            const float rClose = 0.003f / m.res;
            auto dOut = chamfer(occ);
            std::vector<uint8_t> dil(occ.size()), inv(occ.size());
            for (size_t i = 0; i < occ.size(); ++i) dil[i] = dOut[i] <= rClose;
            for (size_t i = 0; i < occ.size(); ++i) inv[i] = !dil[i];
            auto dIn = chamfer(inv);
            for (size_t i = 0; i < occ.size(); ++i) occ[i] = dIn[i] > rClose;
            // fill holes: cells not reachable from the window border through empty cells
            std::vector<uint8_t> outside(occ.size(), 0);
            std::vector<size_t> st;
            for (int y = 0; y < m.ny; ++y) for (int z = 0; z < m.nz; ++z)
                if ((y == 0 || z == 0 || y == m.ny - 1 || z == m.nz - 1) && !occ[size_t(y) * m.nz + z]) { outside[size_t(y) * m.nz + z] = 1; st.push_back(size_t(y) * m.nz + z); }
            while (!st.empty()) {
                size_t k = st.back(); st.pop_back();
                int iy = int(k / m.nz), iz = int(k % m.nz);
                const int nb[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
                for (auto& d : nb) {
                    int y = iy + d[0], z = iz + d[1];
                    if (y < 0 || z < 0 || y >= m.ny || z >= m.nz) continue;
                    size_t q = size_t(y) * m.nz + z;
                    if (!occ[q] && !outside[q]) { outside[q] = 1; st.push_back(q); }
                }
            }
            for (size_t i = 0; i < occ.size(); ++i) occ[i] = !outside[i];
            // Convex hull: on FLAME-derived ears only the helix rim protrudes past the temporal wall; the concha and
            // tragus lie at wall depth, so the rim is an open "C" that hole filling cannot close. The lateral
            // silhouette of a real auricle is close to convex, so its hull covers concha, crus and tragus.
            std::vector<glm::vec2> pts;
            for (int y = 0; y < m.ny; ++y) for (int z = 0; z < m.nz; ++z) if (occ[size_t(y) * m.nz + z]) pts.push_back({float(z), float(y)});
            std::sort(pts.begin(), pts.end(), [](const glm::vec2& a, const glm::vec2& b) { return a.x < b.x || (a.x == b.x && a.y < b.y); });
            auto cross = [](const glm::vec2& o, const glm::vec2& a, const glm::vec2& b) { return (a.x - o.x) * (b.y - o.y) - (a.y - o.y) * (b.x - o.x); };
            std::vector<glm::vec2> hull(2 * pts.size());
            size_t k = 0;
            for (size_t i = 0; i < pts.size(); ++i) { while (k >= 2 && cross(hull[k - 2], hull[k - 1], pts[i]) <= 0) --k; hull[k++] = pts[i]; }
            for (size_t i = pts.size() - 1, t = k + 1; i > 0; --i) { while (k >= t && cross(hull[k - 2], hull[k - 1], pts[i - 1]) <= 0) --k; hull[k++] = pts[i - 1]; }
            hull.resize(k > 0 ? k - 1 : 0);
            if (hull.size() >= 3)
                for (int y = 0; y < m.ny; ++y) for (int z = 0; z < m.nz; ++z) {
                    const glm::vec2 cell{float(z), float(y)};
                    bool in = true;
                    for (size_t i = 0; i < hull.size() && in; ++i) in = cross(hull[i], hull[(i + 1) % hull.size()], cell) >= -0.5f;
                    if (in) occ[size_t(y) * m.nz + z] = 1;
                }
            m.cells = 0;
            double szc = 0; int topRow = 0;
            for (size_t i = 0; i < occ.size(); ++i) if (occ[i]) { m.cells++; szc += double(i % m.nz); topRow = std::max(topRow, int(i / m.nz)); }
            m.cz = m.z0 + float(szc / std::max(1, m.cells) + 0.5) * m.res;
            m.topY = m.y0 + (topRow + 1) * m.res;
            for (size_t i = 0; i < occ.size(); ++i) inv[i] = !occ[i];
            auto toIn = chamfer(occ), toOut = chamfer(inv);
            m.dist.resize(occ.size());
            for (size_t i = 0; i < occ.size(); ++i) m.dist[i] = (occ[i] ? -(toOut[i] - 0.5f) : (toIn[i] - 0.5f)) * m.res;
            m.minLat = minLat;
            m.maxLat = maxLat;
            m.valid = true;
        }
    }

    void buildBody() {
        body.clear();
        float shY = meshBottomY + 0.02f;
        float cz = C.z - 0.005f;
        body.push_back({{C.x, C.y - 0.16f, cz - 0.005f}, {C.x, shY - 0.04f, cz - 0.01f}, 0.052f});   // neck
        body.push_back({{C.x - 0.075f, shY - 0.035f, cz}, {C.x - 0.19f, shY - 0.075f, cz}, 0.055f}); // shoulders
        body.push_back({{C.x + 0.075f, shY - 0.035f, cz}, {C.x + 0.19f, shY - 0.075f, cz}, 0.055f});
        body.push_back({{C.x - 0.08f, shY - 0.06f, cz - 0.005f}, {C.x - 0.08f, shY - 0.45f, cz - 0.005f}, 0.095f}); // torso
        body.push_back({{C.x + 0.08f, shY - 0.06f, cz - 0.005f}, {C.x + 0.08f, shY - 0.45f, cz - 0.005f}, 0.095f});
    }

    // Ear volumes for the current mesh: from the disk cache (neutral heads), kept as they are for a rig-deformed head
    // whose auricle vertices did not move (the facial rig leaves the ears; an expression change must not cost the
    // ~2 s exact rebuild), or rebuilt.
    std::vector<std::pair<int, glm::vec3>> earVerts_;   // neutral vertices inside the ear boxes
    void loadOrBuildEarVolumes(const std::string& cacheDir) {
        auto t0 = std::chrono::steady_clock::now();
        if (isDeformed && earVol_[0].valid && earVol_[1].valid && !earVerts_.empty()) {
            float moved = 0.0f;
            for (const auto& iv : earVerts_)
                if (size_t(iv.first) < bvh.V.size()) moved = std::max(moved, glm::length(toGlm(bvh.V[size_t(iv.first)]) - iv.second));
            if (moved < 0.0003f) { earVolMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(); return; }
        }
        char name[96];
        std::snprintf(name, sizeof(name), "/earvol_v3_%016llx.bin", (unsigned long long)meshHash);
        const std::string path = cacheDir.empty() ? std::string() : cacheDir + name;
        bool hit = false;
        if (!path.empty() && !isDeformed) {
            std::ifstream f(path, std::ios::binary);
            if (f) {
                hit = true;
                for (auto& V : earVol_) {
                    int32_t hdr[4] = {0, 0, 0, 0};
                    f.read(reinterpret_cast<char*>(hdr), sizeof(hdr));
                    f.read(reinterpret_cast<char*>(&V.mn), sizeof(V.mn));
                    f.read(reinterpret_cast<char*>(&V.mx), sizeof(V.mx));
                    V.valid = hdr[0] != 0; V.n = glm::ivec3(hdr[1], hdr[2], hdr[3]);
                    if (!f || V.n.x < 2 || V.n.y < 2 || V.n.z < 2 || V.n.x * V.n.y * V.n.z > (1 << 22)) { hit = false; break; }
                    V.rgba8.resize(size_t(V.n.x) * V.n.y * V.n.z * 4);
                    f.read(reinterpret_cast<char*>(V.rgba8.data()), std::streamsize(V.rgba8.size()));
                    if (!f) { hit = false; break; }
                }
            }
        }
        if (!hit) {
            buildEarVolumes();
            if (!path.empty() && !isDeformed) {
                std::ofstream f(path, std::ios::binary);
                for (const auto& V : earVol_) {
                    int32_t hdr[4] = {int32_t(V.valid), V.n.x, V.n.y, V.n.z};
                    f.write(reinterpret_cast<const char*>(hdr), sizeof(hdr));
                    f.write(reinterpret_cast<const char*>(&V.mn), sizeof(V.mn));
                    f.write(reinterpret_cast<const char*>(&V.mx), sizeof(V.mx));
                    f.write(reinterpret_cast<const char*>(V.rgba8.data()), std::streamsize(V.rgba8.size()));
                }
            }
        }
        if (!isDeformed) {
            earVerts_.clear();
            for (size_t i = 0; i < bvh.V.size(); ++i) {
                glm::vec3 v = toGlm(bvh.V[i]);
                if (earVol_[0].contains(v) || earVol_[1].contains(v)) earVerts_.push_back({int(i), v});
            }
        }
        earVolMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    }

    void buildEarVolumes() {
        const float vox = 0.0008f, pad = 0.008f, padMedial = 0.014f;
        // P11: the anatomy box stops short of the anterior earlobe (Face5: z max 15.9 mm, lobe skin to 21 mm), so fibres
        // pressed onto the lobe in a gale were left to the 3.7 mm union volume. The box is extended to every skin
        // vertex the auricle mask calls ear on that side.
        glm::vec3 bMin[2], bMax[2];
        for (int side = 0; side < 2; ++side) {
            const auto& e = side == 0 ? anat.earL : anat.earR;
            bMin[side] = toGlm(e.bmin); bMax[side] = toGlm(e.bmax);
            if (!e.valid) continue;
            for (const auto& v : bvh.V) {
                glm::vec3 q = toGlm(v);
                if ((q.x >= C.x) != (side == 0) || !onAuricle(q)) continue;
                bMin[side] = glm::min(bMin[side], q); bMax[side] = glm::max(bMax[side], q);
            }
        }
        // both ears share one grid size (the GPU stacks them in one texture; the CPU sample must match it exactly)
        glm::ivec3 nCommon(4);
        for (int side = 0; side < 2; ++side) {
            const auto& e = side == 0 ? anat.earL : anat.earR;
            if (e.valid) nCommon = glm::max(nCommon, glm::ivec3(glm::ceil((bMax[side] - bMin[side] + glm::vec3(2.0f * pad + padMedial, 2.0f * pad, 2.0f * pad)) / vox)) + 1);
        }
        nCommon = glm::min(nCommon, glm::ivec3(112));
        for (int side = 0; side < 2; ++side) {
            const auto& e = side == 0 ? anat.earL : anat.earR;
            EarVol& V = earVol_[side];
            V = EarVol{};
            if (!e.valid) continue;
            V.mn = bMin[side] - glm::vec3(pad);
            V.mx = bMax[side] + glm::vec3(pad);
            // the ear-root crease (where helix and concha meet the temporal skin) lies medial of the auricle box
            if (side == 0) V.mn.x -= padMedial; else V.mx.x += padMedial;
            glm::vec3 ext = V.mx - V.mn;
            V.n = nCommon;
            const glm::ivec3 n = V.n;
            const glm::vec3 step = ext / glm::vec3(n - 1);
            std::vector<float> d(size_t(n.x) * n.y * n.z);
            auto vid = [&](int x, int y, int z) { return (size_t(z) * n.y + y) * n.x + x; };
            #pragma omp parallel for schedule(dynamic, 2)
            for (int z = 0; z < n.z; ++z)
                for (int y = 0; y < n.y; ++y)
                    for (int x = 0; x < n.x; ++x) {
                        glm::vec3 p = V.mn + glm::vec3(float(x), float(y), float(z)) * step;
                        glm::vec3 g;
                        float dv = sdfSkinSolid(p, g);
                        // the pseudo-normal sign is unreliable inside thin plates, folds and deformed ear helices:
                        // rays decide near the skin (within 6 mm) and anywhere the raw sign disagrees with unionVol.
                        if (p.y > meshBottomY + 0.03f) {
                            if (std::abs(dv) < 0.006f) {
                                dv = parityInside(p) ? -std::abs(dv) : std::abs(dv);
                            } else if (!unionVol.empty() && ((dv < 0.0f) != (sdf(p) < 0.0f))) {
                                dv = parityInside(p) ? -std::abs(dv) : std::abs(dv);
                            }
                        }
                        d[vid(x, y, z)] = dv;
                    }
            V.rgba8.resize(d.size() * 4);
            for (int z = 0; z < n.z; ++z)
                for (int y = 0; y < n.y; ++y)
                    for (int x = 0; x < n.x; ++x) {
                        auto D = [&](int X, int Y, int Z) { return d[vid(std::clamp(X, 0, n.x - 1), std::clamp(Y, 0, n.y - 1), std::clamp(Z, 0, n.z - 1))]; };
                        glm::vec3 gr((D(x + 1, y, z) - D(x - 1, y, z)) / step.x, (D(x, y + 1, z) - D(x, y - 1, z)) / step.y,
                                     (D(x, y, z + 1) - D(x, y, z - 1)) / step.z);
                        float gl = glm::length(gr);
                        gr = gl > 1e-6f ? gr / gl : glm::vec3(0.0f);
                        size_t k = vid(x, y, z) * 4;
                        V.rgba8[k + 0] = uint8_t(glm::clamp(gr.x * 0.5f + 0.5f, 0.0f, 1.0f) * 255.0f + 0.5f);
                        V.rgba8[k + 1] = uint8_t(glm::clamp(gr.y * 0.5f + 0.5f, 0.0f, 1.0f) * 255.0f + 0.5f);
                        V.rgba8[k + 2] = uint8_t(glm::clamp(gr.z * 0.5f + 0.5f, 0.0f, 1.0f) * 255.0f + 0.5f);
                        V.rgba8[k + 3] = uint8_t(glm::clamp((d[vid(x, y, z)] + kEarTexBias) / kEarTexSpan, 0.0f, 1.0f) * 255.0f + 0.5f);
                    }
            V.valid = true;
        }
        // timing is reported by loadOrBuildEarVolumes
    }

    void buildUnionVolume() {
        const int N = kUnionVolN;
        // Tight head+ears+neck box (see kUnionVolN).
        // Lower shoulders & torso capsules are evaluated analytically.
        unionMin = glm::vec3(float(bvh.meshMin.x) - 0.045f, meshBottomY - 0.035f, float(bvh.meshMin.z) - 0.045f);
        unionMax = glm::vec3(float(bvh.meshMax.x) + 0.045f, float(bvh.meshMax.y) + 0.045f, float(bvh.meshMax.z) + 0.050f);
        glm::vec3 step = (unionMax - unionMin) / float(N - 1);
        unionVol.resize(size_t(N) * N * N);
        unionVolRgba8.resize(size_t(N) * N * N * 4);
        auto vid = [N](int x, int y, int z) { return (size_t(z) * N + y) * N + x; };
        #pragma omp parallel for schedule(static)
        for (int iz = 0; iz < N; ++iz) {
            for (int iy = 0; iy < N; ++iy) {
                for (int ix = 0; ix < N; ++ix) {
                    glm::vec3 p = unionMin + glm::vec3(float(ix), float(iy), float(iz)) * step;
                    glm::vec3 g(0.0f, 1.0f, 0.0f);
                    float d = sdfSkinSolid(p, g);
                    if (glm::length(g) < 0.5f) g = glm::normalize(p - C + glm::vec3(0.0f, 1e-5f, 0.0f));
                    unionVol[vid(ix, iy, iz)] = glm::vec4(g, d);
                }
            }
        }
        // Topological sign: the skin is open at the mouth (oral shells attach there), nostrils and bust cut, so
        // pseudo-normal signs far from the surface are unreliable (voxels behind the lips came out "outside",
        // letting the hair clamp leave fibres inside the mouth). Flood "outside" from the top and side faces through
        // voxels >= 6 mm from any surface (openings narrower than ~12 mm cannot leak; the bust cut is walled off);
        // unreached deep voxels are inside. Near-surface voxels keep their local pseudo-normal sign.
        const float thr = 0.006f;
        const float yWall = meshBottomY + 0.03f;
        std::vector<uint8_t> out(size_t(N) * N * N, 0);
        const bool haveRef = reuseRefFlood_ && refOutside_.size() == out.size();
        const glm::vec3 rstep = haveRef ? (refMax_ - refMin_) / float(N - 1) : glm::vec3(1.0f);
        std::vector<int> q;
        auto passable = [&](int x, int y, int z) {
            const glm::vec3 pw = unionMin + glm::vec3(float(x), float(y), float(z)) * step;
            if (pw.y <= yWall || std::abs(unionVol[vid(x, y, z)].w) < thr) return false;
            // On rig-deformed heads an open mouth would let the flood leak into the oral interior;
            // reuse the neutral head's labelling only as a barrier inside the lower-anterior oral box.
            if (haveRef && pw.y < C.y - 0.015f && pw.y > chinY - 0.01f && pw.z > C.z - 0.01f && std::abs(pw.x - C.x) < 0.055f) {
                glm::ivec3 r = glm::clamp(glm::ivec3(glm::round((pw - refMin_) / rstep)), glm::ivec3(0), glm::ivec3(N - 1));
                if (refOutside_[vid(r.x, r.y, r.z)] == 0) return false;
            }
            return true;
        };
        for (int z = 0; z < N; ++z) for (int y = 0; y < N; ++y) for (int x = 0; x < N; ++x) {
            bool face = (x == 0 || x == N - 1 || z == 0 || z == N - 1 || y == N - 1);
            if (face && passable(x, y, z)) { out[vid(x, y, z)] = 1; q.push_back(int(vid(x, y, z))); }
        }
        for (size_t h = 0; h < q.size(); ++h) {
            int id = q[h], x = id % N, y = (id / N) % N, z = id / (N * N);
            const int nb[6][3] = {{1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1},{0,0,-1}};
            for (auto& o : nb) {
                int X = x + o[0], Y = y + o[1], Z = z + o[2];
                if (X < 0 || Y < 0 || Z < 0 || X >= N || Y >= N || Z >= N) continue;
                size_t k = vid(X, Y, Z);
                if (out[k] || !passable(X, Y, Z)) continue;
                out[k] = 1; q.push_back(int(k));
            }
        }
        if (!haveRef) { refOutside_ = out; refMin_ = unionMin; refMax_ = unionMax; }
        unionFlipped = 0;
        for (int z = 0; z < N; ++z) for (int y = 0; y < N; ++y) for (int x = 0; x < N; ++x) {
            size_t k = vid(x, y, z);
            glm::vec4& v = unionVol[k];
            float py = unionMin.y + float(y) * step.y;
            if (py > yWall && std::abs(v.w) >= thr) {
                float want = out[k] ? std::abs(v.w) : -std::abs(v.w);
                if ((want < 0.0f) != (v.w < 0.0f)) { v = glm::vec4(-glm::vec3(v), want); unionFlipped++; }
            }
        }
        // Near-surface voxels (< thr) in ear proximity can inherit flipped pseudo-normal signs
        // from pinched deformed helices; verify them with ray parity so the clamp volume never
        // drags safe open-air strands into the ear or hides thin penetrations.
        #pragma omp parallel for schedule(dynamic, 4) reduction(+:unionFlipped)
        for (int z = 0; z < N; ++z) {
            for (int y = 0; y < N; ++y) {
                const float py = unionMin.y + float(y) * step.y;
                if (py <= yWall) continue;
                for (int x = 0; x < N; ++x) {
                    size_t k = vid(x, y, z);
                    glm::vec4& v = unionVol[k];
                    if (std::abs(v.w) >= thr) continue;
                    const glm::vec3 pw = unionMin + glm::vec3(float(x), float(y), float(z)) * step;
                    if (!anat.inEarProximity(toV(pw))) continue;
                    const bool in = parityInside(pw);
                    if (in != (v.w < 0.0f)) {
                        const float want = in ? -std::abs(v.w) : std::abs(v.w);
                        v = glm::vec4(-glm::vec3(v), want);
                        unionFlipped++;
                    }
                }
            }
        }
        // Trilinear interpolation over-estimates the distance inside cells cut by thin protruding features (lips,
        // helix rim, chin), so the hair clamp saw fibres 2-4 mm inside them as outside. For cells near the surface,
        // compare trilinear with the exact distance at the cell centre and face centres and lower the 8 corners by
        // the largest deficit: conservative only where the field was wrong.
        std::vector<float> lower(size_t(N) * N * N, 0.0f);
        int corrected = 0;
        #pragma omp parallel for schedule(dynamic, 4) reduction(+:corrected)
        for (int z = 0; z < N - 1; ++z) {
            for (int y = 0; y < N - 1; ++y) for (int x = 0; x < N - 1; ++x) {
                float c[8]; bool near = false;
                for (int k = 0; k < 8; ++k) {
                    c[k] = unionVol[vid(x + (k & 1), y + ((k >> 1) & 1), z + ((k >> 2) & 1))].w;
                    near = near || std::abs(c[k]) < 0.006f;
                }
                if (!near) continue;
                const glm::vec3 sp[7] = {{0.5f, 0.5f, 0.5f}, {0.0f, 0.5f, 0.5f}, {1.0f, 0.5f, 0.5f}, {0.5f, 0.0f, 0.5f},
                                         {0.5f, 1.0f, 0.5f}, {0.5f, 0.5f, 0.0f}, {0.5f, 0.5f, 1.0f}};
                float deficit = 0.0f;
                for (const auto& t : sp) {
                    float tri = 0.0f;
                    for (int k = 0; k < 8; ++k)
                        tri += c[k] * ((k & 1) ? t.x : 1.0f - t.x) * (((k >> 1) & 1) ? t.y : 1.0f - t.y) * (((k >> 2) & 1) ? t.z : 1.0f - t.z);
                    glm::vec3 g;
                    // magnitude from the exact distance, sign from the (topologically corrected) field: the pseudo-normal sign
                    // flips near the open mouth-slit edges and must not drive the correction
                    glm::vec3 sp3 = unionMin + (glm::vec3(float(x), float(y), float(z)) + t) * step;
                    float exS = sdfSkinSolid(sp3, g);
                    float ex = std::abs(exS);
                    bool inside = tri < 0.0f;
                    if ((exS < 0.0f) != inside && ex < thr) inside = parityInside(sp3); // disagreement: rays decide
                    if (inside) ex = -ex;
                    if (ex < 0.012f) deficit = std::max(deficit, tri - ex); // only where it matters for the clamp
                }
                if (deficit > 0.0003f) {
                    corrected++;
                    for (int k = 0; k < 8; ++k) {
                        size_t id = vid(x + (k & 1), y + ((k >> 1) & 1), z + ((k >> 2) & 1));
                        #pragma omp critical(fbh_vol_lower)
                        lower[id] = std::max(lower[id], deficit);
                    }
                }
            }
        }
        for (size_t k = 0; k < lower.size(); ++k) unionVol[k].w -= lower[k];
        unionCorrected = corrected;
        for (size_t k = 0; k < unionVol.size(); ++k) {
            const glm::vec4& v = unionVol[k];
            const glm::vec3 g(v);
            unionVolRgba8[k * 4 + 0] = uint8_t(glm::clamp(g.x * 0.5f + 0.5f, 0.0f, 1.0f) * 255.0f + 0.5f);
            unionVolRgba8[k * 4 + 1] = uint8_t(glm::clamp(g.y * 0.5f + 0.5f, 0.0f, 1.0f) * 255.0f + 0.5f);
            unionVolRgba8[k * 4 + 2] = uint8_t(glm::clamp(g.z * 0.5f + 0.5f, 0.0f, 1.0f) * 255.0f + 0.5f);
            unionVolRgba8[k * 4 + 3] = uint8_t(glm::clamp((v.w + kSdfTexBias) / kSdfTexSpan, 0.0f, 1.0f) * 255.0f + 0.5f);
        }
    }
};

} // namespace fbh
