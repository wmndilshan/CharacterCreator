#include "FBLashRenderer.hpp"
#include "fbhair/Melanin.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <map>

namespace fb {

namespace {
constexpr uint32_t kRestart = 0xFFFFFFFFu;
constexpr int kPts = 7;

struct Rng {
    uint32_t s;
    float operator()() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return float(s & 0xffffffu) / float(0x1000000u); }
};
float ss(float a, float b, float x) { const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f); return t * t * (3.0f - 2.0f * t); }
}  // namespace

const std::vector<LashStyle>& lashStyles() {
    static const std::vector<LashStyle> s = {
        {"none", "None", "No lashes"},
        {"natural", "Natural", "Medium length, soft curl"},
        {"short_fine", "Short fine", "Short and thin, hardly visible"},
        {"sparse", "Sparse", "Few single hairs"},
        {"long_natural", "Long natural", "Long, still loose"},
        {"long_thick_curl", "Long thick curl", "Long, thick and strongly curled"},
        {"cat_eye", "Cat eye", "Longer and swept out towards the temple"},
        {"doll", "Doll", "Round, wide open, grouped tips"},
        {"wispy", "Wispy", "Long and short hairs in separate groups"},
        {"straight", "Straight", "Medium length, hardly any curl"}};
    return s;
}

int lashStyleIndex(const std::string& id) {
    const auto& s = lashStyles();
    for (size_t i = 0; i < s.size(); ++i) if (id == s[i].id) return int(i);
    return -1;
}

void applyLashStyle(int style, FBLashParams& p) {
    p.style = std::clamp(style, 0, int(lashStyles().size()) - 1);
    p.enabled = p.style != 0;
    auto set = [&](float up, float low, float thick, float curl, float sweep, float flare, float clump, float dens) {
        p.upperLengthMm = up; p.lowerLengthMm = low; p.thickness = thick; p.curl = curl;
        p.sweep = sweep; p.flare = flare; p.clumping = clump; p.density = dens;
    };
    switch (p.style) {
        case 1: set(7.0f, 3.4f, 0.78f, 0.46f, 0.35f, 0.12f, 0.35f, 0.9f); break;
        case 2: set(5.8f, 3.2f, 0.7f, 0.38f, 0.30f, 0.05f, 0.12f, 0.85f); break;
        case 3: set(7.0f, 3.6f, 0.9f, 0.42f, 0.35f, 0.10f, 0.10f, 0.5f); break;
        case 4: set(10.0f, 5.6f, 1.0f, 0.55f, 0.40f, 0.20f, 0.25f, 1.1f); break;
        case 5: set(11.5f, 5.8f, 1.6f, 0.85f, 0.40f, 0.20f, 0.35f, 1.3f); break;
        case 6: set(9.6f, 4.4f, 1.25f, 0.62f, 0.85f, 0.85f, 0.35f, 1.1f); break;
        case 7: set(11.0f, 6.4f, 1.35f, 0.75f, 0.10f, 0.0f, 0.65f, 1.0f); break;
        case 8: set(10.5f, 5.0f, 1.0f, 0.65f, 0.45f, 0.30f, 0.80f, 0.8f); break;
        case 9: set(8.0f, 4.2f, 1.0f, 0.08f, 0.35f, 0.10f, 0.20f, 1.0f); break;
        default: break;
    }
}

bool FBLashRenderer::init(const std::string& dir, std::string& err) {
    if (!sh_.loadFromFiles(dir + "/fb_lash.vert", dir + "/fb_lash.frag", err)) return false;
    glGenVertexArrays(1, &vao_);
    glGenBuffers(1, &vbo_);
    glGenBuffers(1, &ebo_);
    glBindVertexArray(vao_);
    glBindBuffer(GL_ARRAY_BUFFER, vbo_);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ebo_);
    glEnableVertexAttribArray(0); glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), (void*)offsetof(Vertex, pos));
    glEnableVertexAttribArray(1); glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), (void*)offsetof(Vertex, tan));
    glEnableVertexAttribArray(2); glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, sizeof(Vertex), (void*)offsetof(Vertex, data));
    glBindVertexArray(0);
    loaded_ = true;
    return true;
}

void FBLashRenderer::destroy() {
    if (ebo_) glDeleteBuffers(1, &ebo_);
    if (vbo_) glDeleteBuffers(1, &vbo_);
    if (vao_) glDeleteVertexArrays(1, &vao_);
    ebo_ = vbo_ = vao_ = 0;
    sh_.destroy();
    loaded_ = false;
}

void FBLashRenderer::findRoots(const FaceMeshData& mesh, const glm::vec3 eye[2]) {
    for (int e = 0; e < 2; ++e) { upper_[e].clear(); lower_[e].clear(); }
    const auto& P = mesh.restPositions;
    const size_t nV = P.size();
    // ---- upper lid: one card = one connected piece; its two vertices nearest the eye are the root edge ----
    std::map<uint32_t, uint32_t> par;
    auto find = [&](uint32_t a) { while (par[a] != a) a = par[a] = par[par[a]]; return a; };
    std::vector<std::array<uint32_t, 3>> skin, ball[2];
    for (const auto& f : mesh.sourceFaces) {
        const int32_t a = f.corners[0].vIdx, b = f.corners[1].vIdx, c = f.corners[2].vIdx;
        if (a < 0 || b < 0 || c < 0 || size_t(std::max({a, b, c})) >= nV || a == b || b == c || a == c) continue;
        const std::array<uint32_t, 3> t{uint32_t(a), uint32_t(b), uint32_t(c)};
        if (f.materialName.find("Eyelash") != std::string::npos) {
            for (uint32_t v : t) par.emplace(v, v);
            par[find(t[1])] = find(t[0]);
            par[find(t[2])] = find(t[0]);
            continue;
        }
        const bool sk = f.materialName.find("Skin") != std::string::npos;
        const bool ey = f.materialName.find("Eye") != std::string::npos;
        if (!sk && !ey) continue;
        for (int e = 0; e < 2; ++e) {
            const glm::vec3 d = P[t[0]] - eye[e];
            if (std::abs(d.x) > 0.022f || std::abs(d.y) > 0.018f || d.z < -0.002f) continue;
            (sk ? skin : ball[e]).push_back(t);
            if (sk) break;
        }
    }
    std::map<uint32_t, std::vector<uint32_t>> cards;
    for (const auto& kv : par) cards[find(kv.first)].push_back(kv.first);
    for (const auto& kv : cards) {
        std::vector<uint32_t> v = kv.second;
        if (v.size() < 5) continue;
        const int e = glm::length(P[v[0]] - eye[0]) < glm::length(P[v[0]] - eye[1]) ? 0 : 1;
        std::sort(v.begin(), v.end());   // the first two vertices of a card are its root edge
        Root r;
        r.v = {v[0], v[1], v[1]};
        r.bary = {0.5f, 0.5f, 0.0f};
        if ((P[v[0]].y + P[v[1]].y) * 0.5f < eye[e].y - 0.001f && std::abs(P[v[0]].x - eye[e].x) < 0.008f) continue;   // a lower card
        upper_[e].push_back(r);
    }
    auto at = [&](const Root& r) { return P[r.v[0]] * r.bary.x + P[r.v[1]] * r.bary.y + P[r.v[2]] * r.bary.z; };
    for (int e = 0; e < 2; ++e)
        std::sort(upper_[e].begin(), upper_[e].end(), [&](const Root& a, const Root& b) { return std::abs(at(a).x) < std::abs(at(b).x); });
    // ---- lower lid: seen from the front, walk down from the pupil until skin covers the eyeball ----
    auto front = [&](const std::vector<std::array<uint32_t, 3>>& T, float x, float y, Root* hit) {
        float best = -1e9f;
        for (const auto& t : T) {
            const glm::vec3 &a = P[t[0]], &b = P[t[1]], &c = P[t[2]];
            if (x < std::min({a.x, b.x, c.x}) || x > std::max({a.x, b.x, c.x}) || y < std::min({a.y, b.y, c.y}) || y > std::max({a.y, b.y, c.y})) continue;
            const float det = (b.x - a.x) * (c.y - a.y) - (c.x - a.x) * (b.y - a.y);
            if (std::abs(det) < 1e-12f) continue;
            const float u = ((x - a.x) * (c.y - a.y) - (c.x - a.x) * (y - a.y)) / det, w = ((b.x - a.x) * (y - a.y) - (x - a.x) * (b.y - a.y)) / det;
            if (u < -1e-4f || w < -1e-4f || u + w > 1.0001f) continue;
            const float z = a.z + u * (b.z - a.z) + w * (c.z - a.z);
            if (z > best) { best = z; if (hit) { hit->v = t; hit->bary = {1.0f - u - w, u, w}; } }
        }
        return best;
    };
    for (int e = 0; e < 2; ++e) {
        if (upper_[e].size() < 4) continue;
        const float x0 = at(upper_[e].front()).x, x1 = at(upper_[e].back()).x;
        constexpr int N = 26;
        for (int i = 0; i < N; ++i) {
            const float x = x0 + (x1 - x0) * (float(i) + 0.5f) / N;
            // the lid above this place
            float top = eye[e].y;
            float bd = 1e9f;
            for (const Root& r : upper_[e]) { const glm::vec3 q = at(r); if (std::abs(q.x - x) < bd) { bd = std::abs(q.x - x); top = q.y; } }
            bool seenBall = false;
            for (float y = top - 0.0006f; y > top - 0.016f; y -= 0.0003f) {
                Root h;
                const float zs = front(skin, x, y, &h), zb = front(ball[e], x, y, nullptr);
                if (zb > zs && zb > -1.0f) { seenBall = true; continue; }
                if (seenBall && zs > zb) { lower_[e].push_back(h); break; }
            }
        }
    }
    rootVerts_ = nV;
    rootFaces_ = mesh.sourceFaces.size();
    rootMesh_ = &mesh;
    rootProbe_ = nV ? P[nV / 2] : glm::vec3(0.0f);
}

void FBLashRenderer::grow(const std::vector<glm::vec3>& raw, const glm::vec3& eye, float side, bool top, const FBLashParams& p, uint32_t seed) {
    if (raw.size() < 4) return;
    std::vector<glm::vec3> line = raw;   // the lid edge, without the steps of the mesh
    for (int it = 0; it < 3; ++it) {
        const std::vector<glm::vec3> o = line;
        for (size_t i = 1; i + 1 < o.size(); ++i) line[i] = 0.25f * (o[i - 1] + 2.0f * o[i] + o[i + 1]);
    }
    std::vector<float> arc(line.size(), 0.0f);
    for (size_t i = 1; i < line.size(); ++i) arc[i] = arc[i - 1] + glm::length(line[i] - line[i - 1]);
    const float total = arc.back();
    if (total < 0.006f) return;
    const float baseLen = (top ? p.upperLengthMm : p.lowerLengthMm) * 1e-3f;
    if (baseLen < 2e-4f) return;
    const int n = std::clamp(int(std::lround((top ? 105.0f : 52.0f) * p.density)), 12, 260);
    const int group = top ? 5 : 4;
    Rng rnd{seed};
    struct Hair { glm::vec3 root, out, lat, up; float s, len, yaw, lift, seed; };
    std::vector<Hair> hs;
    hs.reserve(size_t(n));
    for (int i = 0; i < n; ++i) {
        const float s = std::clamp((float(i) + 0.15f + 0.7f * rnd()) / float(n), 0.0f, 1.0f);
        const float a = (0.05f + 0.94f * s) * total;
        size_t k = size_t(std::upper_bound(arc.begin(), arc.end(), a) - arc.begin());
        k = std::clamp(k, size_t(1), line.size() - 1);
        const float t = (a - arc[k - 1]) / std::max(arc[k] - arc[k - 1], 1e-7f);
        Hair h;
        h.root = glm::mix(line[k - 1], line[k], t);
        h.out = glm::normalize(h.root - eye);
        const size_t k0 = k > 3 ? k - 3 : 0, k1 = std::min(k + 2, line.size() - 1);
        glm::vec3 lat = line[k1] - line[k0];
        lat -= h.out * glm::dot(lat, h.out);
        h.lat = glm::normalize(glm::length(lat) > 1e-6f ? lat : glm::vec3(side, 0, 0));
        h.up = glm::normalize(glm::cross(h.out, h.lat) * side);
        if (h.up.y < 0.0f && std::abs(h.out.y) < 0.9f) h.up = -h.up;
        h.s = s;
        h.seed = rnd();
        // short at the nose, longest in the outer middle; the flare moves the longest hairs outwards
        const float grow = ss(-0.12f, 0.30f, s), fall = 1.0f - (0.34f - 0.34f * p.flare) * ss(0.72f, 1.0f, s);
        const float flare = 1.0f + 0.42f * p.flare * ss(0.45f, 0.92f, s) - 0.20f * p.flare * (1.0f - ss(0.1f, 0.5f, s));
        h.len = baseLen * (0.45f + 0.55f * grow) * fall * flare * (0.76f + 0.30f * rnd());
        if (rnd() < 0.10f) h.len *= 0.62f;                       // young hairs between the grown ones
        h.yaw = glm::mix(-0.34f, 0.36f + 0.62f * p.sweep, s) + 0.20f * (rnd() - 0.5f);
        h.lift = 0.20f * (rnd() - 0.5f);
        hs.push_back(h);
    }
    const float width = 0.000105f * p.thickness * (top ? 1.0f : 0.78f);
    const float arcTop = 0.30f + 1.55f * p.curl, startTop = -0.10f - 0.10f * p.curl;
    std::vector<std::array<glm::vec3, kPts>> pts(hs.size());
    for (size_t i = 0; i < hs.size(); ++i) {
        const Hair& h = hs[i];
        glm::vec3 q = h.root - h.out * 0.00025f;                 // the follicle is inside the lid edge
        const float step = h.len / float(kPts - 1);
        pts[i][0] = q;
        for (int j = 1; j < kPts; ++j) {
            const float u = (float(j) - 0.5f) / float(kPts - 1);
            // upper: out of the lid, then up in an even bow. lower: down and out, the tips level off
            const float pitch = (top ? startTop + arcTop * std::pow(u, 0.9f) : -0.62f - 0.30f * std::sin(2.4f * u) + 0.55f * p.curl * u * u) + h.lift;
            const float yaw = h.yaw * (0.55f + 0.45f * u);
            const glm::vec3 d = std::cos(pitch) * (std::cos(yaw) * h.out + std::sin(yaw) * h.lat) + std::sin(pitch) * h.up;
            q += d * step;
            pts[i][size_t(j)] = q;
        }
    }
    if (p.clumping > 0.01f) {   // the tips of a small group lean together, the roots stay where they are
        for (size_t g = 0; g < pts.size();) {
            const size_t m = std::min(pts.size() - g, size_t(group - 1 + int(rnd() * 3.0f)));
            std::array<glm::vec3, kPts> c{};
            for (size_t i = g; i < g + m; ++i) for (int j = 0; j < kPts; ++j) c[size_t(j)] += pts[i][size_t(j)] / float(m);
            for (size_t i = g; i < g + m; ++i)
                for (int j = 1; j < kPts; ++j) {
                    const float u = float(j) / float(kPts - 1);
                    pts[i][size_t(j)] = glm::mix(pts[i][size_t(j)], c[size_t(j)], 0.88f * p.clumping * u * std::sqrt(u));
                }
            g += m;
        }
    }
    for (size_t i = 0; i < pts.size(); ++i) {
        const uint32_t base = uint32_t(verts_.size());
        for (int j = 0; j < kPts; ++j) {
            const float u = float(j) / float(kPts - 1);
            const glm::vec3 d = j + 1 < kPts ? pts[i][size_t(j) + 1] - pts[i][size_t(j)] : pts[i][size_t(j)] - pts[i][size_t(j) - 1];
            const float l = glm::length(d);
            const glm::vec3 t = l > 1e-8f ? d / l : hs[i].out;
            const float w = width * (0.85f + 0.3f * hs[i].seed) * (1.0f - 0.86f * std::pow(u, 1.6f));
            for (float sd : {-1.0f, 1.0f}) {
                verts_.push_back({pts[i][size_t(j)], t, glm::vec4(sd, u, hs[i].seed, w)});
                idx_.push_back(uint32_t(verts_.size()) - 1);
            }
        }
        (void)base;
        idx_.push_back(kRestart);
        ++hairs_;
    }
}

void FBLashRenderer::sync(const FaceMeshData& mesh, const glm::vec3& leftEye, const glm::vec3& rightEye, const FBLashParams& p) {
    if (!loaded_ || mesh.restPositions.empty()) return;
    const size_t nV = mesh.restPositions.size();
    if (rootVerts_ != nV || rootFaces_ != mesh.sourceFaces.size() || rootMesh_ != &mesh || rootProbe_ != mesh.restPositions[nV / 2]) {
        // eye centres of the neutral head: the middle of the two eyeballs' rest vertices
        glm::vec3 lo[2] = {glm::vec3(1e9f), glm::vec3(1e9f)}, hi[2] = {glm::vec3(-1e9f), glm::vec3(-1e9f)};
        for (const auto& f : mesh.sourceFaces) {
            const int e = f.materialName.find("EyeLeft") != std::string::npos ? 0 : f.materialName.find("EyeRight") != std::string::npos ? 1 : -1;
            if (e < 0) continue;
            for (const auto& c : f.corners) if (c.vIdx >= 0 && size_t(c.vIdx) < nV) {
                lo[e] = glm::min(lo[e], mesh.restPositions[size_t(c.vIdx)]);
                hi[e] = glm::max(hi[e], mesh.restPositions[size_t(c.vIdx)]);
            }
        }
        glm::vec3 eye[2] = {leftEye, rightEye};
        for (int e = 0; e < 2; ++e) if (lo[e].x < hi[e].x) eye[e] = 0.5f * (lo[e] + hi[e]);
        findRoots(mesh, eye);
    }
    verts_.clear();
    idx_.clear();
    hairs_ = 0;
    if (!p.enabled || !ready()) return;
    const auto& P = mesh.currentPositions.size() == nV ? mesh.currentPositions : mesh.restPositions;
    auto line = [&](const std::vector<Root>& R) {
        std::vector<glm::vec3> l;
        l.reserve(R.size());
        for (const Root& r : R) l.push_back(P[r.v[0]] * r.bary.x + P[r.v[1]] * r.bary.y + P[r.v[2]] * r.bary.z);
        return l;
    };
    const glm::vec3 eye[2] = {leftEye, rightEye};
    for (int e = 0; e < 2; ++e) {
        const float side = e == 0 ? 1.0f : -1.0f;
        grow(line(upper_[e]), eye[e], side, true, p, 77023u + uint32_t(e) * 911u);
        grow(line(lower_[e]), eye[e], side, false, p, 31337u + uint32_t(e) * 577u);
    }
    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, vbo_);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(verts_.size() * sizeof(Vertex)), verts_.data(), GL_DYNAMIC_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindVertexArray(vao_);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ebo_);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, GLsizeiptr(idx_.size() * sizeof(uint32_t)), idx_.data(), GL_DYNAMIC_DRAW);
    glBindVertexArray(0);
}

void FBLashRenderer::draw(const glm::mat4& model, const glm::mat4& view, const glm::mat4& proj, const glm::vec3& camPos,
                          const glm::vec2& viewport, const FBBrowLights& L, const FBLashParams& p) {
    if (!loaded_ || !p.enabled || idx_.empty()) return;
    sh_.use();
    sh_.setMat4("uModel", model);
    sh_.setMat4("uVP", proj * view);
    sh_.setMat3("uNormMat", glm::transpose(glm::inverse(glm::mat3(model))));
    sh_.setVec3("uCamPos", camPos);
    sh_.setVec2("uViewport", viewport);
    sh_.setFloat("uFocalY", 0.5f * viewport.y * proj[1][1]);
    sh_.setVec3("uKeyDir", glm::normalize(L.keyDir));
    sh_.setVec3("uKeyColor", L.keyColor);
    sh_.setVec3("uFillDir", glm::normalize(L.fillDir));
    sh_.setVec3("uFillColor", L.fillColor);
    sh_.setFloat("uAmbient", L.ambient);
    sh_.setFloat("uRoughness", p.roughness);
    sh_.setInt("uToneMapLegacy", L.toneMapLegacy);
    // melanin 0 = white, 1 = black, on an even-looking scale
    const float eu = 12.0f * std::pow(std::clamp(p.melanin, 0.0f, 1.0f), 2.2f), pheo = 5.0f * p.redness * (0.25f + 0.75f * p.melanin);
    sh_.setVec3("uSigma", fbh::melaninSigma(eu, pheo));
    sh_.setVec3("uDye", glm::pow(glm::clamp(p.dyeColor, 0.0f, 1.0f), glm::vec3(2.2f)));
    sh_.setFloat("uDyeMix", p.dye);
    glEnable(GL_BLEND);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
    glDisable(GL_CULL_FACE);
    glDepthMask(GL_FALSE);
    glEnable(GL_PRIMITIVE_RESTART);
    glPrimitiveRestartIndex(kRestart);
    glBindVertexArray(vao_);
    glDrawElements(GL_TRIANGLE_STRIP, GLsizei(idx_.size()), GL_UNSIGNED_INT, nullptr);
    glBindVertexArray(0);
    glDisable(GL_PRIMITIVE_RESTART);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
}

}  // namespace fb
