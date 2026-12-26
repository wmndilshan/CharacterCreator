#include "FBBrowRenderer.hpp"
#include "fbhair/Melanin.hpp"

#include <glm/gtc/type_ptr.hpp>
#include <algorithm>
#include <cmath>
#include <limits>

namespace fb {

namespace {

static constexpr uint32_t kRestartIdx = 0xFFFFFFFFu;
static constexpr int kPtsPerHair = 7;

float hashU32(uint32_t x) {
    x ^= x >> 16; x *= 0x7feb352du;
    x ^= x >> 15; x *= 0x846ca68bu;
    x ^= x >> 16;
    return float(x & 0xffffffu) / float(0x1000000u);
}

float browSpineDy(float u, const FBBrowParams& p) {
    // True anatomical supraorbital arch seated cleanly on brow ridge
    float peakU = std::clamp(p.archPeakPos, 0.40f, 0.85f);
    float archLift = 0.0046f * p.archHeight;
    float t = (u <= peakU) ? (u / peakU) : (1.0f - (u - peakU) / std::max(1.0f - peakU, 0.05f));
    float archCurve = std::sin(std::clamp(t, 0.0f, 1.0f) * 1.5707963f);
    float baseSlope = glm::mix(0.0182f, 0.0156f, u);
    return baseSlope + archLift * archCurve + p.verticalOffsetMm * 0.001f;
}

float browHalfThickM(float u, const FBBrowParams& p) {
    // Full organic body gently feathering out into natural lateral tail (no sharp dark eyeliner tail)
    float wMedial = glm::smoothstep(0.0f, 0.18f, u);
    float wTail = 1.0f - 0.58f * std::pow(std::clamp((u - 0.42f) / 0.58f, 0.0f, 1.0f), 1.30f);
    return 0.0044f * p.thickness * (0.50f + 0.50f * wMedial) * wTail;
}

} // namespace

void FBBrowRenderer::applyPreset(int presetIdx, FBBrowParams& p) {
    p.preset = presetIdx;
    switch (presetIdx) {
        case 1: // Defined High Arch
            p.archHeight = 1.42f; p.archPeakPos = 0.66f; p.thickness = 0.88f; p.innerSlant = 0.78f;
            p.tailLength = 1.06f; p.clumping = 0.48f; p.messiness = 0.14f; p.widthScale = 0.95f;
            break;
        case 2: // Straight
            p.archHeight = 0.42f; p.archPeakPos = 0.60f; p.thickness = 1.05f; p.innerSlant = 0.62f;
            p.tailLength = 0.96f; p.clumping = 0.36f; p.messiness = 0.20f; p.widthScale = 1.0f;
            break;
        case 3: // Full Bushy
            p.archHeight = 1.05f; p.archPeakPos = 0.62f; p.thickness = 1.40f; p.innerSlant = 0.85f;
            p.tailLength = 1.05f; p.clumping = 0.20f; p.messiness = 0.38f; p.widthScale = 1.12f;
            break;
        case 4: // Fine Tapered
            p.archHeight = 1.18f; p.archPeakPos = 0.66f; p.thickness = 0.70f; p.innerSlant = 0.70f;
            p.tailLength = 1.10f; p.clumping = 0.50f; p.messiness = 0.12f; p.widthScale = 0.80f;
            break;
        default: // 0: Natural Arch
            p.archHeight = 1.0f; p.archPeakPos = 0.64f; p.thickness = 1.0f; p.innerSlant = 0.72f;
            p.tailLength = 1.0f; p.clumping = 0.35f; p.messiness = 0.22f; p.widthScale = 1.0f;
            break;
    }
}

bool FBBrowRenderer::init(const std::string& shaderDir, std::string& err) {
    if (!sh_.loadFromFiles(shaderDir + "/fb_brow.vert", shaderDir + "/fb_brow.frag", err)) {
        return false;
    }
    if (!vao_) glGenVertexArrays(1, &vao_);
    if (!vbo_) glGenBuffers(1, &vbo_);
    if (!ebo_) glGenBuffers(1, &ebo_);
    glBindVertexArray(vao_);
    glBindBuffer(GL_ARRAY_BUFFER, vbo_);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ebo_);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), (void*)offsetof(Vertex, pos));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), (void*)offsetof(Vertex, tan));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, sizeof(Vertex), (void*)offsetof(Vertex, data));
    glBindVertexArray(0);
    loaded_ = true;
    return true;
}

void FBBrowRenderer::destroy() {
    if (ebo_) { glDeleteBuffers(1, &ebo_); ebo_ = 0; }
    if (vbo_) { glDeleteBuffers(1, &vbo_); vbo_ = 0; }
    if (vao_) { glDeleteVertexArrays(1, &vao_); vao_ = 0; }
    sh_.destroy();
    loaded_ = false;
    indexCount_ = 0;
}

void FBBrowRenderer::rebuildAndUpload(const FaceMeshData& meshData, const glm::vec3& leftEyeC,
                                      const glm::vec3& rightEyeC, const FBBrowParams& params) {
    if (!loaded_) return;
    browTris_.clear();
    follicles_.clear();

    const size_t nV = meshData.restPositions.size();
    if (nV == 0 || meshData.sourceFaces.empty()) return;

    // Collect supraorbital candidate triangles on Material_Skin in anterior upper mid-face
    const float yMid = 0.5f * (leftEyeC.y + rightEyeC.y);
    const float zMid = 0.5f * (leftEyeC.z + rightEyeC.z);
    for (const auto& sf : meshData.sourceFaces) {
        if (sf.materialName.find("Skin") == std::string::npos && sf.materialName != "default") continue;
        int32_t i0 = sf.corners[0].vIdx, i1 = sf.corners[1].vIdx, i2 = sf.corners[2].vIdx;
        if (i0 < 0 || i1 < 0 || i2 < 0 ||
            size_t(i0) >= nV || size_t(i1) >= nV || size_t(i2) >= nV) continue;
        glm::vec3 c = (meshData.restPositions[i0] + meshData.restPositions[i1] + meshData.restPositions[i2]) * (1.0f / 3.0f);
        if (c.z > zMid + 0.002f && c.y > yMid - 0.002f && c.y < yMid + 0.054f && std::abs(c.x) < 0.070f) {
            BrowTri bt{uint32_t(i0), uint32_t(i1), uint32_t(i2)};
            for (int k = 0; k < 3; ++k) {
                const int32_t t = sf.corners[k].vtIdx;
                if (t >= 0 && size_t(t) < meshData.texCoords.size()) bt.uv[k] = meshData.texCoords[size_t(t)];
            }
            browTris_.push_back(bt);
        }
    }
    if (browTris_.empty()) return;

    const int targetPerSide = std::clamp(int(std::lround(780.0f * std::clamp(params.density, 0.25f, 2.0f))), 120, 1700);
    follicles_.reserve(size_t(targetPerSide) * 2);

    uint32_t rng = 1337042u;
    auto rnd = [&]() { rng = rng * 1664525u + 1013904223u; return hashU32(rng); };

    const bool fromPhoto = mapW_ > 0 && params.photoShape > 0.5f && placeFromMap(meshData, params, targetPerSide * 3 / 2);
    for (int k = 0; k < targetPerSide && !fromPhoto; ++k) {
        for (int side = 0; side < 2; ++side) {
            const float sideSign = (side == 0) ? 1.0f : -1.0f; // +X subject left, -X subject right
            const glm::vec3& ec = (side == 0) ? leftEyeC : rightEyeC;
            const float xMedial = 0.0115f;
            const float xLateralMax = xMedial + 0.0385f * std::clamp(params.tailLength, 0.55f, 1.35f);

            // Golden-ratio low-discrepancy interleaving so any half-LOD prefix covers both brows uniformly
            float u = std::fmod(float(k) * 0.61803398875f + rnd() * (1.0f / float(targetPerSide)), 1.0f);
            float v = (rnd() * 2.0f - 1.0f);
            float envV = std::exp(-0.5f * (v * v) / 0.56f);
            if (rnd() > envV * 0.92f + 0.16f) v *= 0.55f;

            float x = sideSign * glm::mix(xMedial, xLateralMax, u);
            float y = ec.y + browSpineDy(u, params) + v * browHalfThickM(u, params);

            // Exact -Z ray / coronal (x, y) barycentric containment on front-facing triangles
            // Avoids Voronoi closest-point clamping onto convex mesh vertices!
            bool foundHit = false;
            float bestZ = -1e9f;
            uint32_t bestTri = 0;
            glm::vec3 bestBary(0.3333f);
            for (uint32_t ti = 0; ti < uint32_t(browTris_.size()); ++ti) {
                const auto& bt = browTris_[ti];
                const glm::vec3& a = meshData.restPositions[bt.v0];
                const glm::vec3& b = meshData.restPositions[bt.v1];
                const glm::vec3& c = meshData.restPositions[bt.v2];
                float det = (b.x - a.x) * (c.y - a.y) - (c.x - a.x) * (b.y - a.y);
                if (det <= 1e-9f) continue;
                float invDet = 1.0f / det;
                float b1 = ((x - a.x) * (c.y - a.y) - (c.x - a.x) * (y - a.y)) * invDet;
                float b2 = ((b.x - a.x) * (y - a.y) - (x - a.x) * (b.y - a.y)) * invDet;
                float b0 = 1.0f - b1 - b2;
                if (b0 >= -1e-4f && b1 >= -1e-4f && b2 >= -1e-4f) {
                    float zHit = b0 * a.z + b1 * b.z + b2 * c.z;
                    if (zHit > bestZ) {
                        bestZ = zHit;
                        bestTri = ti;
                        bestBary = glm::clamp(glm::vec3(b0, b1, b2), glm::vec3(0.0f), glm::vec3(1.0f));
                        float s = bestBary.x + bestBary.y + bestBary.z;
                        if (s > 1e-6f) bestBary /= s;
                        foundHit = true;
                    }
                }
            }

            if (foundHit && bestZ > ec.z + 0.005f) {
                Follicle fl{};
                fl.triIdx = bestTri;
                fl.bary = bestBary;
                fl.sideSign = sideSign;
                fl.archU = u;
                fl.archV = v;
                fl.seed = rnd();
                fl.r0 = rnd();
                fl.r1 = rnd();
                fl.r2 = rnd();
                const float peakU = std::clamp(params.archPeakPos, 0.40f, 0.85f);
                fl.slope = ((u < peakU) ? 0.14f : -0.28f) * params.archHeight - 0.08f * u;
                const float edge = glm::smoothstep(0.45f, 1.0f, std::abs(v));
                fl.len = 1.0f - 0.42f * edge * fl.r2;
                fl.wid = 1.0f - 0.35f * edge;
                follicles_.push_back(fl);
            }
        }
    }

    lastMeshVertCount_ = uint32_t(nV);
    lastDensityBuilt_ = params.density;
    lastThicknessBuilt_ = params.thickness;
    lastArchBuilt_ = params.archHeight;
    lastPeakBuilt_ = params.archPeakPos;
    lastTailBuilt_ = params.tailLength;
    lastVertOffBuilt_ = params.verticalOffsetMm;
    lastPhotoBuilt_ = params.photoShape;
    lastStraysBuilt_ = params.strays;

    updateDeformed(meshData, params);
}

void FBBrowRenderer::setMap(std::vector<uint8_t> rgba, int w, int h) {
    if (w <= 0 || h <= 0 || rgba.size() < size_t(w) * size_t(h) * 4) { map_.clear(); mapW_ = mapH_ = 0; }
    else { map_ = std::move(rgba); mapW_ = w; mapH_ = h; }
    lastPhotoBuilt_ = -1.0f;      // the next rebuild places the hairs again
}

glm::vec4 FBBrowRenderer::sampleMap(const glm::vec2& uv) const {
    if (mapW_ <= 0 || uv.x < 0.0f) return glm::vec4(0.0f);
    const float x = std::clamp(uv.x, 0.0f, 1.0f) * float(mapW_) - 0.5f;
    const float y = (1.0f - std::clamp(uv.y, 0.0f, 1.0f)) * float(mapH_) - 0.5f;      // row 0 = v 1
    const int x0 = std::clamp(int(std::floor(x)), 0, mapW_ - 2), y0 = std::clamp(int(std::floor(y)), 0, mapH_ - 2);
    const float fx = std::clamp(x - float(x0), 0.0f, 1.0f), fy = std::clamp(y - float(y0), 0.0f, 1.0f);
    auto px = [&](int i, int j) {
        const uint8_t* q = &map_[(size_t(j) * size_t(mapW_) + size_t(i)) * 4];
        return glm::vec4(q[0], q[1], q[2], q[3]) / 255.0f;
    };
    return glm::mix(glm::mix(px(x0, y0), px(x0 + 1, y0), fx), glm::mix(px(x0, y0 + 1), px(x0 + 1, y0 + 1), fx), fy);
}

// Follicles where the photo shows brow hair. The coverage gives the density, its middle line and height give every root its
// place along and across the brow; the shape sliders then move the roots relative to that (their defaults change nothing).
bool FBBrowRenderer::placeFromMap(const FaceMeshData& m, const FBBrowParams& p, int perSide) {
    struct Cand { uint32_t tri; glm::vec3 b; float x, y, c; };
    uint32_t rng = 90210u;
    auto rnd = [&]() { rng = rng * 1664525u + 1013904223u; return hashU32(rng); };
    const FBBrowParams def{};
    std::vector<Follicle> all[2];
    for (int side = 0; side < 2; ++side) {
        const float sgn = side == 0 ? 1.0f : -1.0f;
        std::vector<float> cdf;
        std::vector<uint32_t> tri;
        double sum = 0.0;
        for (uint32_t i = 0; i < uint32_t(browTris_.size()); ++i) {
            const BrowTri& t = browTris_[i];
            const glm::vec3 &a = m.restPositions[t.v0], &b = m.restPositions[t.v1], &c = m.restPositions[t.v2];
            if ((a.x + b.x + c.x) * sgn <= 0.0f || t.uv[0].x < 0.0f || t.uv[1].x < 0.0f || t.uv[2].x < 0.0f) continue;
            float w = sampleMap((t.uv[0] + t.uv[1] + t.uv[2]) / 3.0f).x;
            for (int k = 0; k < 3; ++k) w = std::max(w, std::max(sampleMap(t.uv[k]).x, sampleMap(0.5f * (t.uv[k] + t.uv[(k + 1) % 3])).x));
            if (w < 0.03f) continue;
            sum += double(glm::length(glm::cross(b - a, c - a)));
            cdf.push_back(float(sum)); tri.push_back(i);
        }
        if (tri.empty()) return false;
        std::vector<Cand> cs;
        cs.reserve(size_t(perSide));
        for (int tries = 0; tries < perSide * 40 && int(cs.size()) < perSide; ++tries) {
            const size_t k = size_t(std::lower_bound(cdf.begin(), cdf.end(), rnd() * float(sum)) - cdf.begin());
            const uint32_t ti = tri[std::min(k, tri.size() - 1)];
            float r1 = std::sqrt(rnd()), r2 = rnd();
            const glm::vec3 b(1.0f - r1, r1 * (1.0f - r2), r1 * r2);
            const BrowTri& t = browTris_[ti];
            const float c = sampleMap(t.uv[0] * b.x + t.uv[1] * b.y + t.uv[2] * b.z).x;
            // coverage to number of hairs: overlapping hairs hide each other (Beer-Lambert)
            if (rnd() * 1.7f > -std::log(1.0f - 0.82f * std::min(c, 0.99f))) continue;
            const glm::vec3 q = m.restPositions[t.v0] * b.x + m.restPositions[t.v1] * b.y + m.restPositions[t.v2] * b.z;
            cs.push_back({ti, b, q.x * sgn, q.y, c});
        }
        if (cs.size() < 60) return false;
        std::vector<float> xs;
        for (const auto& c : cs) xs.push_back(c.x);
        std::sort(xs.begin(), xs.end());
        const float x0 = xs[xs.size() / 100], x1 = xs[xs.size() - 1 - xs.size() / 100];
        constexpr int B = 14;
        float mid[B] = {}, half[B] = {}, n[B] = {};
        auto bin = [&](float x) { return std::clamp(int((x - x0) / std::max(x1 - x0, 1e-4f) * B), 0, B - 1); };
        for (const auto& c : cs) { mid[bin(c.x)] += c.y; n[bin(c.x)] += 1.0f; }
        for (int i = 0; i < B; ++i) mid[i] = n[i] > 2.0f ? mid[i] / n[i] : (i ? mid[i - 1] : cs[0].y);
        for (const auto& c : cs) half[bin(c.x)] += (c.y - mid[bin(c.x)]) * (c.y - mid[bin(c.x)]);
        for (int i = 0; i < B; ++i) half[i] = std::max(0.0009f, 1.9f * std::sqrt(half[i] / std::max(n[i], 1.0f)));
        for (int pass = 0; pass < 2; ++pass)
            for (float* f : {mid, half}) { float o[B]; std::copy(f, f + B, o); for (int i = 1; i + 1 < B; ++i) f[i] = 0.25f * o[i - 1] + 0.5f * o[i] + 0.25f * o[i + 1]; }
        auto line = [&](const float* f, float u) { const float g = std::clamp(u * B - 0.5f, 0.0f, B - 1.0f); const int i = std::min(int(g), B - 2); return glm::mix(f[i], f[i + 1], g - float(i)); };
        const bool moved = std::abs(p.thickness - def.thickness) + std::abs(p.archHeight - def.archHeight) + std::abs(p.archPeakPos - def.archPeakPos) +
                           std::abs(p.tailLength - def.tailLength) + std::abs(p.verticalOffsetMm) > 1e-3f;
        for (auto& c : cs) {
            Follicle fl{};
            const float u = std::clamp((c.x - x0) / std::max(x1 - x0, 1e-4f), 0.0f, 1.0f), h = line(half, u);
            const float v = std::clamp((c.y - line(mid, u)) / h, -1.4f, 1.4f);
            fl.slope = (line(mid, u + 0.05f) - line(mid, u - 0.05f)) / (0.10f * (x1 - x0));
            fl.sideSign = sgn; fl.archU = u; fl.archV = std::clamp(v, -1.0f, 1.0f);
            fl.seed = rnd(); fl.r0 = rnd(); fl.r1 = rnd(); fl.r2 = rnd();
            const float edge = 1.0f - glm::smoothstep(0.10f, 0.60f, c.c);
            fl.len = 1.0f - 0.45f * edge * (0.4f + 0.6f * fl.r2);
            fl.wid = 1.0f - 0.40f * edge;
            const BrowTri* t = &browTris_[c.tri];
            // direction: the map's angle lives in UV space; the triangle's own UV gradients carry it onto the head
            {
                const glm::vec4 s = sampleMap(t->uv[0] * c.b.x + t->uv[1] * c.b.y + t->uv[2] * c.b.z);
                const glm::vec2 e1 = t->uv[1] - t->uv[0], e2 = t->uv[2] - t->uv[0];
                const float det = e1.x * e2.y - e1.y * e2.x;
                if (std::abs(det) > 1e-12f && s.w > 0.05f) {
                    const glm::vec3 p1 = m.restPositions[t->v1] - m.restPositions[t->v0], p2 = m.restPositions[t->v2] - m.restPositions[t->v0];
                    const glm::vec3 du = (p1 * e2.y - p2 * e1.y) / det, dv = (p2 * e1.x - p1 * e2.x) / det;
                    const float a = 0.5f * std::atan2(s.z * 2.0f - 1.0f, s.y * 2.0f - 1.0f);
                    const glm::vec3 d = du * std::cos(a) + dv * std::sin(a);
                    const float l = glm::length(d);
                    if (l > 1e-9f) { fl.dir = d / l; fl.dirW = 0.75f * s.w; }
                }
            }
            fl.triIdx = c.tri; fl.bary = c.b;
            if (moved) {
                // the same head shape under the moved root: straight back along z, as the generic brow does
                const float dArch = browSpineDy(u, p) - browSpineDy(u, def);
                const float x = (x0 + (c.x - x0) * p.tailLength / def.tailLength) * sgn;
                const float y = line(mid, u) + (c.y - line(mid, u)) * p.thickness / def.thickness + dArch;
                float best = -1e9f;
                for (uint32_t ti = 0; ti < uint32_t(browTris_.size()); ++ti) {
                    const BrowTri& q = browTris_[ti];
                    const glm::vec3 &A = m.restPositions[q.v0], &Bp = m.restPositions[q.v1], &C = m.restPositions[q.v2];
                    const float det = (Bp.x - A.x) * (C.y - A.y) - (C.x - A.x) * (Bp.y - A.y);
                    if (det <= 1e-9f) continue;
                    const float b1 = ((x - A.x) * (C.y - A.y) - (C.x - A.x) * (y - A.y)) / det, b2 = ((Bp.x - A.x) * (y - A.y) - (x - A.x) * (Bp.y - A.y)) / det, b0 = 1.0f - b1 - b2;
                    if (b0 < -1e-4f || b1 < -1e-4f || b2 < -1e-4f) continue;
                    const float z = b0 * A.z + b1 * Bp.z + b2 * C.z;
                    if (z > best) { best = z; fl.triIdx = ti; fl.bary = glm::clamp(glm::vec3(b0, b1, b2), glm::vec3(0.0f), glm::vec3(1.0f)); }
                }
                if (best < -1e8f) continue;
            }
            all[side].push_back(fl);
        }
        // fine short hairs just outside the outline: without them the brow ends like a sticker
        const int nStray = int(float(perSide) * 0.16f * std::clamp(p.strays, 0.0f, 1.0f) / 0.5f);
        for (int i = 0; i < nStray && !all[side].empty(); ++i) {
            Follicle fl = all[side][size_t(rnd() * float(all[side].size() - 1))];
            if (std::abs(fl.archV) < 0.45f) continue;
            const BrowTri& t0 = browTris_[fl.triIdx];
            const glm::vec3 q0 = m.restPositions[t0.v0] * fl.bary.x + m.restPositions[t0.v1] * fl.bary.y + m.restPositions[t0.v2] * fl.bary.z;
            const float x = q0.x + (rnd() - 0.5f) * 0.0024f, y = q0.y + (fl.archV > 0.0f ? 1.0f : -1.0f) * (0.0004f + 0.0022f * rnd());
            for (uint32_t ti = 0; ti < uint32_t(browTris_.size()); ++ti) {
                const BrowTri& q = browTris_[ti];
                const glm::vec3 &A = m.restPositions[q.v0], &Bp = m.restPositions[q.v1], &C = m.restPositions[q.v2];
                const float det = (Bp.x - A.x) * (C.y - A.y) - (C.x - A.x) * (Bp.y - A.y);
                if (det <= 1e-9f) continue;
                const float b1 = ((x - A.x) * (C.y - A.y) - (C.x - A.x) * (y - A.y)) / det, b2 = ((Bp.x - A.x) * (y - A.y) - (x - A.x) * (Bp.y - A.y)) / det, b0 = 1.0f - b1 - b2;
                if (b0 < 0.0f || b1 < 0.0f || b2 < 0.0f) continue;
                fl.triIdx = ti; fl.bary = glm::vec3(b0, b1, b2);
                fl.len = 0.30f + 0.25f * rnd(); fl.wid = 0.5f; fl.r0 = rnd(); fl.seed = rnd(); fl.dirW *= 0.4f;
                all[side].push_back(fl);
                break;
            }
        }
    }
    // both sides in turn, so that a shortened draw (fast quality) thins them evenly
    for (size_t i = 0; i < std::max(all[0].size(), all[1].size()); ++i)
        for (const auto& s : all) if (i < s.size()) follicles_.push_back(s[i]);
    return true;
}

void FBBrowRenderer::updateDeformed(const FaceMeshData& meshData, const FBBrowParams& params) {
    if (!loaded_) return;
    if (follicles_.empty() ||
        lastMeshVertCount_ != uint32_t(meshData.restPositions.size()) ||
        std::abs(lastDensityBuilt_ - params.density) > 1e-3f ||
        std::abs(lastThicknessBuilt_ - params.thickness) > 1e-3f ||
        std::abs(lastArchBuilt_ - params.archHeight) > 1e-3f ||
        std::abs(lastPeakBuilt_ - params.archPeakPos) > 1e-3f ||
        std::abs(lastTailBuilt_ - params.tailLength) > 1e-3f ||
        std::abs(lastPhotoBuilt_ - params.photoShape) > 1e-3f ||
        std::abs(lastStraysBuilt_ - params.strays) > 1e-3f ||
        std::abs(lastVertOffBuilt_ - params.verticalOffsetMm) > 1e-3f) {
        return; // caller invokes rebuildAndUpload when shape/density changes
    }

    const auto& pos = meshData.currentPositions.empty() ? meshData.restPositions : meshData.currentPositions;
    const auto& nrm = meshData.currentNormals;
    const bool hasNrm = (nrm.size() == pos.size());

    const size_t nH = follicles_.size();
    cpuVerts_.resize(nH * kPtsPerHair * 2 * 2);
    cpuIndices_.clear();
    cpuIndices_.reserve(nH * (kPtsPerHair * 2 + 1) * 2);
    const uint32_t shadeBase = uint32_t(nH) * (kPtsPerHair * 2);

    const float lenBaseM = params.hairLengthMm * 0.001f;
    const float wRootM = 0.000165f * params.widthScale;

    for (size_t hi = 0; hi < nH; ++hi) {
        const auto& fl = follicles_[hi];
        const auto& bt = browTris_[fl.triIdx];

        const glm::vec3 root = pos[bt.v0] * fl.bary.x + pos[bt.v1] * fl.bary.y + pos[bt.v2] * fl.bary.z;
        glm::vec3 N = hasNrm
            ? glm::normalize(nrm[bt.v0] * fl.bary.x + nrm[bt.v1] * fl.bary.y + nrm[bt.v2] * fl.bary.z)
            : glm::normalize(glm::cross(pos[bt.v1] - pos[bt.v0], pos[bt.v2] - pos[bt.v0]));
        if (N.z < 0.0f) N = -N;

        // frame on the skin: along the brow towards the temple, and up across it
        const glm::vec3 latRaw = glm::normalize(glm::vec3(fl.sideSign, fl.slope, 0.0f));
        glm::vec3 T_lat = glm::normalize(latRaw - N * glm::dot(latRaw, N));
        glm::vec3 T_up = glm::normalize(glm::cross(N, T_lat) * fl.sideSign);
        if (T_up.y < 0.0f) T_up = -T_up;

        // How brows grow: straight up beside the nose, then leaning over more and more towards the temple; the upper rows comb
        // down and the lower rows up, so that they meet over the middle. Hairs grow in small families that share a lean, and
        // the families part from each other, which is what breaks the outline into locks.
        const float u = fl.archU, v = fl.archV;
        const float inner = 1.0f - glm::smoothstep(0.02f, 0.34f, u);
        const float outer = glm::smoothstep(0.58f, 1.0f, u);
        const float lock = std::sin(u * 41.0f + 2.3f * v + fl.sideSign) + 0.55f * std::sin(u * 87.0f - 1.7f * v);
        float heading = glm::mix(0.10f, 1.32f, inner * glm::mix(0.45f, 1.0f, params.innerSlant));
        heading += -v * (0.30f + 0.34f * params.clumping) * (1.0f - 0.65f * inner) * (1.0f - 0.45f * outer);
        heading += lock * 0.16f * params.clumping;
        if (fl.dirW > 0.0f) {
            // the photo gives an axis without a sign: take the end that agrees with how the hairs grow here
            const float dx = glm::dot(fl.dir, T_lat), dy = glm::dot(fl.dir, T_up);
            if (dx * dx + dy * dy > 0.04f) {
                float a = std::atan2(dy, dx) - heading;
                while (a > 1.5707963f) a -= 3.1415927f;
                while (a < -1.5707963f) a += 3.1415927f;
                heading += a * fl.dirW * (1.0f - glm::smoothstep(0.7f, 1.4f, std::abs(a)));   // across the flow: not a hair
            }
        }
        const float wild = 0.35f + 1.25f * params.messiness;
        heading += (fl.r0 - 0.5f) * 0.62f * wild;
        if (fl.r1 > 0.94f) heading += (fl.r2 - 0.5f) * 1.5f * wild;       // a few cross their neighbours

        const float lenEnv = (0.80f - 0.16f * inner + 0.22f * std::sin(u * 2.6f + 0.25f)) * (0.66f + 0.62f * fl.r1) * (1.0f - 0.24f * outer);
        const float lenM = lenBaseM * lenEnv * fl.len;
        // bend into the flow of the brow: the steep inner hairs lean over, the upper rows turn down, the lower ones up
        const float bend = (-0.95f * inner - 0.42f * v * (1.0f - inner) + (fl.r2 - 0.5f) * 0.9f * wild) * 2.0f * params.curve;
        const float rise = lenM * (0.05f + 0.55f * params.lift) * (0.55f + 0.9f * fl.r2);

        uint32_t vBase = uint32_t(hi) * (kPtsPerHair * 2);
        glm::vec3 pts[kPtsPerHair];
        glm::vec3 growDir = T_lat * std::cos(heading) + T_up * std::sin(heading);
        glm::vec3 at = root + N * 0.00012f;
        for (int k = 0; k < kPtsPerHair; ++k) {
            const float t = float(k) / float(kPtsPerHair - 1);
            // stands up at the root and lies down again towards the tip; the skin falls away to the temple, so follow it
            pts[k] = at + N * (0.00030f * t + rise * t * (1.35f - 0.85f * t));
            const float ang = heading + bend * (t + 0.5f / float(kPtsPerHair - 1));
            at += (T_lat * std::cos(ang) + T_up * std::sin(ang)) * (lenM / float(kPtsPerHair - 1));
        }
        for (int k = 0; k < kPtsPerHair; ++k) {
            float u = float(k) / float(kPtsPerHair - 1);
            glm::vec3 tan = (k + 1 < kPtsPerHair) ? (pts[k + 1] - pts[k]) : (pts[k] - pts[k - 1]);
            float tl = glm::length(tan);
            tan = tl > 1e-7f ? (tan / tl) : growDir;

            float tipTaper = 1.0f - params.taper * std::pow(u, 1.35f);
            float wCur = std::max(0.000016f, wRootM * tipTaper * (0.72f + 0.50f * fl.seed) * fl.wid);
            for (int sideV = 0; sideV < 2; ++sideV) {
                Vertex vx{};
                vx.pos = pts[k];
                vx.tan = tan;
                vx.data = glm::vec4(sideV == 0 ? -1.0f : 1.0f, u, fl.seed, wCur);
                cpuVerts_[vBase + k * 2 + sideV] = vx;
                cpuIndices_.push_back(vBase + k * 2 + sideV);
                vx.pos = root + (pts[k] - root) * 0.8f + N * 0.00010f;       // the shade of this hair: see below
                vx.data.z = fl.seed + 2.0f;
                vx.data.w = 0.00095f * fl.wid;
                cpuVerts_[shadeBase + vBase + k * 2 + sideV] = vx;
            }
        }
        cpuIndices_.push_back(kRestartIdx);
    }

    indexCount_ = GLsizei(cpuIndices_.size());
    // Under the hairs a soft faint stroke for every second one: hairs too fine or too deep to be drawn, and the shadow of the
    // drawn ones, darken the skin in between. Without it a dense brow reads as single wires on bare skin.
    for (size_t hi = 0; hi < nH; ++hi) {
        if ((hi / 2) % 2) continue;       // the two brows take turns in the list: pairs, so that both get their shade
        for (int k = 0; k < kPtsPerHair * 2; ++k) cpuIndices_.push_back(shadeBase + uint32_t(hi) * (kPtsPerHair * 2) + uint32_t(k));
        cpuIndices_.push_back(kRestartIdx);
    }
    glBindBuffer(GL_ARRAY_BUFFER, vbo_);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(cpuVerts_.size() * sizeof(Vertex)), cpuVerts_.data(), GL_DYNAMIC_DRAW);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ebo_);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, GLsizeiptr(cpuIndices_.size() * sizeof(uint32_t)), cpuIndices_.data(), GL_DYNAMIC_DRAW);
}

void FBBrowRenderer::draw(const glm::mat4& model, const glm::mat4& view, const glm::mat4& proj,
                          const glm::vec3& camPos, const glm::vec2& viewport,
                          const FBBrowLights& lights, const FBBrowParams& params, bool fastLod) {
    if (!loaded_ || !params.enabled || indexCount_ <= 0) return;

    sh_.use();
    glm::mat4 vp = proj * view;
    glm::mat3 normMat = glm::transpose(glm::inverse(glm::mat3(model)));
    float focalY = 0.5f * viewport.y * proj[1][1];

    sh_.setMat4("uModel", model);
    sh_.setMat4("uVP", vp);
    sh_.setMat3("uNormMat", normMat);
    sh_.setVec3("uCamPos", camPos);
    sh_.setVec2("uViewport", viewport);
    sh_.setFloat("uFocalY", focalY);
    sh_.setFloat("uWidthMul", fastLod ? 1.48f : 1.0f);

    sh_.setVec3("uKeyDir", glm::normalize(lights.keyDir));
    sh_.setVec3("uKeyColor", lights.keyColor);
    sh_.setVec3("uFillDir", glm::normalize(lights.fillDir));
    sh_.setVec3("uFillColor", lights.fillColor);
    sh_.setVec3("uRimDir", glm::normalize(lights.rimDir));
    sh_.setVec3("uRimColor", lights.rimColor);
    sh_.setFloat("uAmbient", lights.ambient);
    sh_.setInt("uToneMapLegacy", lights.toneMapLegacy);

    // Melanin absorption per unit diameter + optional manual tint blend
    glm::vec3 sigma = fbh::melaninSigma(params.eumelanin, params.pheomelanin);
    sh_.setVec3("uSigma", sigma);
    sh_.setVec3("uTintColor", params.tintColor);
    sh_.setFloat("uTintMix", params.tintMix);

    glEnable(GL_BLEND);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
    glDisable(GL_CULL_FACE);
    glDepthMask(GL_FALSE);
    glEnable(GL_PRIMITIVE_RESTART);
    glPrimitiveRestartIndex(kRestartIdx);

    const GLsizei drawCount = fastLod
        ? std::min(indexCount_, GLsizei((follicles_.size() * 8) / 12) * (kPtsPerHair * 2 + 1))
        : indexCount_;
    glBindVertexArray(vao_);
    glDrawElements(GL_TRIANGLE_STRIP, GLsizei(cpuIndices_.size()) - indexCount_, GL_UNSIGNED_INT, (void*)(size_t(indexCount_) * sizeof(uint32_t)));
    glDrawElements(GL_TRIANGLE_STRIP, drawCount, GL_UNSIGNED_INT, nullptr);
    glBindVertexArray(0);

    glDisable(GL_PRIMITIVE_RESTART);
    glDepthMask(GL_TRUE);
}

} // namespace fb
