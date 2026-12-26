#include "FBBeardRenderer.hpp"
#include "fbhair/Melanin.hpp"

#include <glm/gtc/constants.hpp>
#include <algorithm>
#include <array>
#include <chrono>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <numeric>
#include <unordered_map>

namespace fb {

namespace {

constexpr uint32_t kRestart = 0xFFFFFFFFu;
constexpr int kMaxHairs = 40000;

float hashU(uint32_t x) {
    x ^= x >> 16; x *= 0x7feb352du;
    x ^= x >> 15; x *= 0x846ca68bu;
    x ^= x >> 16;
    return float(x & 0xffffffu) / float(0x1000000u);
}

struct Rng {
    uint32_t s;
    float operator()() { s = s * 1664525u + 1013904223u; return hashU(s); }
};

float smooth(float e0, float e1, float x) {
    const float t = std::clamp((x - e0) / (e1 - e0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

// soft membership of v in [lo, hi]; w is the width of each soft edge
float band(float v, float lo, float hi, float w) {
    if (hi <= lo) return 0.0f;
    return smooth(lo - 0.5f * w, lo + 0.5f * w, v) * (1.0f - smooth(hi - 0.5f * w, hi + 0.5f * w, v));
}

float lerpTable(const float* xs, const float* ys, int n, float x) {
    if (x <= xs[0]) return ys[0];
    for (int i = 1; i < n; ++i)
        if (x <= xs[i]) return ys[i - 1] + (ys[i] - ys[i - 1]) * (x - xs[i - 1]) / (xs[i] - xs[i - 1]);
    return ys[n - 1];
}

float vnoise(const glm::vec3& p) {
    const glm::vec3 i = glm::floor(p), f = p - i;
    const glm::vec3 u = f * f * (3.0f - 2.0f * f);
    auto h = [&](int dx, int dy, int dz) {
        return hashU(uint32_t(int(i.x) + dx) * 73856093u ^ uint32_t(int(i.y) + dy) * 19349663u ^ uint32_t(int(i.z) + dz) * 83492791u);
    };
    const float x00 = h(0, 0, 0) + (h(1, 0, 0) - h(0, 0, 0)) * u.x, x10 = h(0, 1, 0) + (h(1, 1, 0) - h(0, 1, 0)) * u.x;
    const float x01 = h(0, 0, 1) + (h(1, 0, 1) - h(0, 0, 1)) * u.x, x11 = h(0, 1, 1) + (h(1, 1, 1) - h(0, 1, 1)) * u.x;
    const float y0 = x00 + (x10 - x00) * u.y, y1 = x01 + (x11 - x01) * u.y;
    return y0 + (y1 - y0) * u.z;
}

uint64_t mix64(uint64_t h, uint64_t v) { return h ^ (v + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2)); }
uint64_t fbits(float f) { uint32_t u; std::memcpy(&u, &f, 4); return u; }

struct Preset {
    const char* name; const char* id; const char* desc;
    bool on; float len, dens, mou, chin, chk, sb, neck, cheekLine, neckLine, jawBand, soft, width, mess, curl, clump, sideL, chinL, mouL;
};
//                                                      len   dens   mou chin chk  sb neck  cheekL neckL band soft  width  mess  curl   clump side  chin  mou
const Preset kPresets[] = {
    {"Clean shaven", "clean", "No facial hair", false, 1.5f, 1.0f, 1, 1, 1, 1, 1, 0, 0, 0, 0.5f, 1.0f, 0.35f, 0.15f, 0.5f, 1, 1, 1},
    {"Light stubble", "light_stubble", "A day or two of growth", true, 0.7f, 0.95f, 1, 1, 1, 1, 1, 0, 0, 0, 0.8f, 0.8f, 0.45f, 0.0f, 0.0f, 1, 1, 1.4f},
    {"Heavy stubble", "heavy_stubble", "About a week of growth", true, 2.5f, 1.05f, 1, 1, 1, 1, 1, 1, 0, 0, 0.6f, 0.9f, 0.4f, 0.05f, 0.2f, 1, 1, 1.5f},
    {"Short beard", "short_beard", "Short, trimmed full beard", true, 7.0f, 1.1f, 1, 1, 1, 1, 0.9f, 0, 0, 0, 0.35f, 1.0f, 0.3f, 0.2f, 0.45f, 0.9f, 1, 1.2f},
    {"Full beard", "full_beard", "Long, full beard", true, 24.0f, 1.2f, 1, 1, 1, 1, 1, 1, 0, 0, 0.4f, 1.1f, 0.35f, 0.4f, 0.55f, 0.75f, 1, 1},
    {"Goatee", "goatee", "Moustache joined to a chin beard", true, 9.0f, 1.2f, 1, 1, 0, 0, 0, 0, 0, 0, 0.25f, 1.05f, 0.3f, 0.2f, 0.5f, 1, 1.1f, 1},
    {"Moustache", "moustache", "Moustache only", true, 9.0f, 1.3f, 1, 0, 0, 0, 0, 0, 0, 0, 0.25f, 1.1f, 0.2f, 0.1f, 0.5f, 1, 1, 1.2f},
    {"Chin strap", "chin_strap", "Narrow band along the jaw", true, 4.0f, 1.25f, 0, 1, 1, 1, 0.8f, 0, 6, 12, 0.15f, 0.95f, 0.25f, 0.1f, 0.3f, 1, 1, 1},
    {"Circle beard", "circle_beard", "Moustache and a rounded chin beard", true, 5.0f, 1.25f, 1, 1, 0, 0, 0, 0, 0, 0, 0.15f, 1.0f, 0.25f, 0.1f, 0.35f, 1, 1, 1.3f},
    {"Mutton chops", "mutton_chops", "Sideburns down the cheeks, clean chin", true, 11.0f, 1.2f, 0, 0, 1, 1, 0, 0, 0, 0, 0.3f, 1.05f, 0.35f, 0.25f, 0.5f, 1.3f, 1, 1},
    {"Boxed beard", "boxed_beard", "Short beard with sharp barbered edges", true, 5.0f, 1.35f, 1, 1, 1, 1, 0.8f, -3, 5, 0, 0.05f, 0.95f, 0.2f, 0.1f, 0.35f, 0.7f, 1.1f, 1.3f},
    {"Faded beard", "faded_beard", "Skin-short sideburns growing into a fuller chin", true, 12.0f, 1.2f, 1, 1, 1, 1, 0.9f, 0, 0, 0, 0.3f, 1.0f, 0.3f, 0.2f, 0.45f, 0.35f, 1.15f, 0.9f},
    {"Ducktail", "ducktail", "Trimmed sides, a long tapered chin", true, 18.0f, 1.2f, 1, 1, 1, 1, 0.9f, 0, 0, 0, 0.3f, 1.05f, 0.25f, 0.2f, 0.7f, 0.55f, 2.0f, 0.9f},
    {"Long beard", "long_beard", "Several months of growth", true, 45.0f, 1.3f, 1, 1, 1, 1, 1, 2, 0, 0, 0.45f, 1.15f, 0.4f, 0.45f, 0.6f, 0.75f, 1.15f, 0.8f},
};

}  // namespace

namespace {
uint64_t paintKey(const glm::ivec3& c) {
    return (uint64_t(uint32_t(c.x + 4096)) << 42) | (uint64_t(uint32_t(c.y + 4096)) << 21) | uint64_t(uint32_t(c.z + 4096));
}
}  // namespace

void BeardPaint::touch() { static uint64_t next = 1; version_ = next++; }

glm::vec2 BeardPaint::sample(const glm::vec3& q) const {
    const glm::vec3 g = q / kCell, i0 = glm::floor(g), f = g - i0;
    glm::vec2 acc(0.0f);
    for (int k = 0; k < 8; ++k) {
        const glm::ivec3 d(k & 1, (k >> 1) & 1, k >> 2);
        const auto it = cells_.find(paintKey(glm::ivec3(i0) + d));
        if (it == cells_.end()) continue;
        acc += it->second * (d.x ? f.x : 1.0f - f.x) * (d.y ? f.y : 1.0f - f.y) * (d.z ? f.z : 1.0f - f.z);
    }
    return acc;
}

void BeardPaint::dab(const glm::vec3& q, float radius, float strength, Mode mode) {
    const glm::ivec3 lo(glm::floor((q - radius) / kCell)), hi(glm::ceil((q + radius) / kCell));
    for (int z = lo.z; z <= hi.z; ++z) for (int y = lo.y; y <= hi.y; ++y) for (int x = lo.x; x <= hi.x; ++x) {
        const float d = glm::length(glm::vec3(x, y, z) * kCell - q) / std::max(1e-4f, radius);
        const float k = strength * (1.0f - smooth(0.45f, 1.0f, d));
        if (k <= 0.0f) continue;
        const uint64_t key = paintKey(glm::ivec3(x, y, z));
        glm::vec2& c = cells_[key];
        switch (mode) {
            case Grow: c.x = std::min(1.0f, c.x + k); break;
            case Shave: c.x = std::max(-1.0f, c.x - k); break;
            case Longer: c.y = std::min(1.0f, c.y + 0.5f * k); break;
            case Shorter: c.y = std::max(-1.0f, c.y - 0.5f * k); break;
            case Restore: c *= 1.0f - std::min(1.0f, k); break;
        }
        if (std::abs(c.x) + std::abs(c.y) < 0.004f) cells_.erase(key);
    }
}

std::vector<float> BeardPaint::toArray() const {
    std::vector<float> a;
    a.reserve(cells_.size() * 5);
    for (const auto& [k, v] : cells_) {
        a.push_back(float(int(k >> 42) - 4096)); a.push_back(float(int((k >> 21) & 0x1fffff) - 4096)); a.push_back(float(int(k & 0x1fffff) - 4096));
        a.push_back(std::round(v.x * 100.0f) / 100.0f); a.push_back(std::round(v.y * 100.0f) / 100.0f);
    }
    return a;
}

std::shared_ptr<BeardPaint> BeardPaint::fromArray(const std::vector<float>& a) {
    if (a.size() < 5) return nullptr;
    auto p = std::make_shared<BeardPaint>();
    for (size_t i = 0; i + 4 < a.size(); i += 5) {
        if (std::abs(a[i]) > 4000.0f || std::abs(a[i + 1]) > 4000.0f || std::abs(a[i + 2]) > 4000.0f) continue;
        p->cells_[paintKey(glm::ivec3(int(a[i]), int(a[i + 1]), int(a[i + 2])))] = glm::clamp(glm::vec2(a[i + 3], a[i + 4]), -1.0f, 1.0f);
    }
    p->touch();
    return p;
}

bool beardSurfaceHit(const FaceMeshData& m, const glm::vec3& ro, const glm::vec3& rd, glm::vec3& p, glm::vec3& n, glm::vec3& rest) {
    const auto& R = m.restPositions;
    const auto& C = m.currentPositions.size() == R.size() ? m.currentPositions : R;
    float best = 1e9f;
    for (const auto& sf : m.sourceFaces) {
        if (sf.materialName.find("Skin") == std::string::npos && sf.materialName != "default") continue;
        const int32_t a = sf.corners[0].vIdx, b = sf.corners[1].vIdx, c = sf.corners[2].vIdx;
        if (a < 0 || b < 0 || c < 0 || size_t(a) >= C.size() || size_t(b) >= C.size() || size_t(c) >= C.size()) continue;
        const glm::vec3 e1 = C[a == b ? c : b] - C[a], e2 = C[c] - C[a], h = glm::cross(rd, e2);
        const float det = glm::dot(e1, h);
        if (std::abs(det) < 1e-14f) continue;
        const glm::vec3 s = ro - C[a];
        const float u = glm::dot(s, h) / det;
        if (u < 0.0f || u > 1.0f) continue;
        const glm::vec3 q = glm::cross(s, e1);
        const float v = glm::dot(rd, q) / det;
        if (v < 0.0f || u + v > 1.0f) continue;
        const float t = glm::dot(e2, q) / det;
        if (t <= 1e-5f || t >= best) continue;
        best = t;
        p = ro + rd * t;
        n = glm::normalize(glm::cross(e1, e2));
        rest = R[a] * (1.0f - u - v) + R[b] * u + R[c] * v;
    }
    if (best >= 1e9f) return false;
    if (glm::dot(n, rd) > 0.0f) n = -n;
    return true;
}

int FBBeardRenderer::presetCount() { return int(std::size(kPresets)); }
const char* FBBeardRenderer::presetName(int i) { return (i >= 0 && i < presetCount()) ? kPresets[i].name : ""; }
const char* FBBeardRenderer::presetDesc(int i) { return (i >= 0 && i < presetCount()) ? kPresets[i].desc : ""; }

const char* FBBeardRenderer::presetId(int i) { return (i >= 0 && i < presetCount()) ? kPresets[i].id : ""; }

int FBBeardRenderer::presetIndex(const std::string& s) {
    std::string k;
    for (char c : s) k += (c == ' ' || c == '-') ? '_' : char(std::tolower((unsigned char)c));
    for (int i = 0; i < presetCount(); ++i) {
        std::string n;
        for (const char* c = kPresets[i].name; *c; ++c) n += (*c == ' ') ? '_' : char(std::tolower((unsigned char)*c));
        if (k == kPresets[i].id || k == n) return i;
    }
    return -1;
}

void FBBeardRenderer::applyPreset(int i, FBBeardParams& p) {
    if (i < 0 || i >= presetCount()) return;
    const Preset& q = kPresets[i];
    p.preset = i;
    p.enabled = q.on;
    p.lengthMm = q.len; p.density = q.dens;
    p.moustache = q.mou; p.chin = q.chin; p.cheeks = q.chk; p.sideburns = q.sb; p.neck = q.neck;
    p.cheekLineMm = q.cheekLine; p.neckLineMm = q.neckLine; p.jawBandMm = q.jawBand;
    p.edgeSoftness = q.soft; p.widthScale = q.width; p.messiness = q.mess; p.curl = q.curl;
    p.clump = q.clump; p.sideLength = q.sideL; p.chinLength = q.chinL; p.moustacheLength = q.mouL;
    p.paint.reset();
    p.photoCoverage = 0.0f; p.photoSkin = 0.0f;   // a chosen style replaces the photographed beard, in the strands and in the skin
}

bool FBBeardRenderer::init(const std::string& shaderDir, std::string& err) {
    if (!sh_.loadFromFiles(shaderDir + "/fb_beard.vert", shaderDir + "/fb_beard.frag", err)) return false;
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
    glEnableVertexAttribArray(3);
    glVertexAttribPointer(3, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), (void*)offsetof(Vertex, nrm));
    glBindVertexArray(0);
    loaded_ = true;
    return true;
}

void FBBeardRenderer::destroy() {
    if (ebo_) { glDeleteBuffers(1, &ebo_); ebo_ = 0; }
    if (vbo_) { glDeleteBuffers(1, &vbo_); vbo_ = 0; }
    if (vao_) { glDeleteVertexArrays(1, &vao_); vao_ = 0; }
    sh_.destroy();
    loaded_ = false;
    indexCount_ = 0;
}

void FBBeardRenderer::setCoverageMap(std::vector<uint8_t> px, int w, int h) {
    if (w <= 0 || h <= 0 || px.size() < size_t(w) * size_t(h)) { cov_.clear(); covW_ = covH_ = 0; covMean_ = 0.0f; ++covVersion_; return; }
    cov_ = std::move(px);
    covW_ = w; covH_ = h;
    double acc = 0.0; size_t n = 0;
    for (uint8_t c : cov_) if (c > 0) { acc += c; ++n; }
    covMean_ = n ? float(acc / double(n) / 255.0) : 0.0f;
    ++covVersion_;
}

float FBBeardRenderer::sampleCoverage(const glm::vec2& uv) const {
    if (covW_ <= 0) return 0.0f;
    const float x = std::clamp(uv.x, 0.0f, 1.0f) * float(covW_ - 1);
    const float y = (1.0f - std::clamp(uv.y, 0.0f, 1.0f)) * float(covH_ - 1);   // image row 0 = v 1
    const int x0 = int(x), y0 = int(y), x1 = std::min(x0 + 1, covW_ - 1), y1 = std::min(y0 + 1, covH_ - 1);
    const float fx = x - float(x0), fy = y - float(y0);
    auto at = [&](int xx, int yy) { return float(cov_[size_t(yy) * size_t(covW_) + size_t(xx)]) / 255.0f; };
    return glm::mix(glm::mix(at(x0, y0), at(x1, y0), fx), glm::mix(at(x0, y1), at(x1, y1), fx), fy);
}

void FBBeardRenderer::sync(const FaceMeshData& m, const glm::vec3& eyeL, const glm::vec3& eyeR, const FBBeardParams& p, bool deformed) {
    if (!loaded_) return;
    if (!p.enabled) { wasEnabled_ = false; return; }
    const auto& R = m.restPositions;
    uint64_t sig = 1469598103934665603ull;
    sig = mix64(sig, R.size());
    sig = mix64(sig, m.sourceFaces.size());
    for (size_t i = 0; i < R.size(); i += 97) sig = mix64(mix64(mix64(sig, fbits(R[i].x)), fbits(R[i].y)), fbits(R[i].z));
    for (const auto& f : beardFields()) {
        if (f.ptr == &FBBeardParams::eumelanin || f.ptr == &FBBeardParams::pheomelanin || f.ptr == &FBBeardParams::shadow) continue;   // draw only: no rebuild
        sig = mix64(sig, fbits(p.*(f.ptr)));
    }
    sig = mix64(sig, covVersion_);
    sig = mix64(sig, p.paint ? p.paint->version() : 0);
    if (sig != builtSig_) {
        rebuild(m, eyeL, eyeR, p);
        builtSig_ = sig;
        deformed = true;
    }
    if (!wasEnabled_) deformed = true;   // the mesh may have moved while the beard was off
    wasEnabled_ = true;
    if (hairs_.empty()) { indexCount_ = 0; topoHairs_ = 0; return; }
    if (deformed) repose(m);
}

void FBBeardRenderer::rebuild(const FaceMeshData& m, const glm::vec3& eyeL, const glm::vec3& eyeR, const FBBeardParams& p) {
    const auto tStart = std::chrono::steady_clock::now();
    struct Report {   // one line per rebuild: hair count and CPU time (docs/windows/APPEARANCE_GPU_PERFORMANCE.md)
        const std::vector<Hair>& h; std::chrono::steady_clock::time_point t0; float pc;
        ~Report() {
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            std::fprintf(stderr, "[beard] rebuild: %zu hairs in %.1f ms (photo coverage %.2f)\n", h.size(), ms, pc);
        }
    } report{hairs_, tStart, covW_ > 0 ? p.photoCoverage : 0.0f};
    tris_.clear(); hairs_.clear(); local_.clear(); width_.clear();
    undercoat_.clear();
    lm_ = Landmarks{};
    const auto& R = m.restPositions;
    const size_t nV = R.size();
    if (nV == 0 || m.sourceFaces.empty()) return;

    const glm::vec3 E = 0.5f * (eyeL + eyeR);
    const float s = std::clamp(glm::length(eyeL - eyeR) / 0.063f, 0.7f, 1.4f);   // head scale from the eye distance

    // ---- skin triangles and smooth rest normals
    std::vector<Tri> skin;
    std::vector<std::array<glm::vec2, 3>> skinUv;   // per skin triangle: corner UVs (photo coverage map)
    std::vector<glm::vec3> vn(nV, glm::vec3(0.0f));
    std::vector<uint8_t> skinV(nV, 0);
    for (const auto& sf : m.sourceFaces) {
        if (sf.materialName.find("Skin") == std::string::npos && sf.materialName != "default") continue;
        const int32_t a = sf.corners[0].vIdx, b = sf.corners[1].vIdx, c = sf.corners[2].vIdx;
        if (a < 0 || b < 0 || c < 0 || size_t(a) >= nV || size_t(b) >= nV || size_t(c) >= nV) continue;
        skin.push_back({uint32_t(a), uint32_t(b), uint32_t(c)});
        auto uvOf = [&](const FaceCorner& fc) {
            return (fc.vtIdx >= 0 && size_t(fc.vtIdx) < m.texCoords.size()) ? m.texCoords[size_t(fc.vtIdx)] : glm::vec2(-1.0f);
        };
        skinUv.push_back({uvOf(sf.corners[0]), uvOf(sf.corners[1]), uvOf(sf.corners[2])});
        const glm::vec3 fnrm = glm::cross(R[b] - R[a], R[c] - R[a]);
        vn[a] += fnrm; vn[b] += fnrm; vn[c] += fnrm;
        skinV[a] = skinV[b] = skinV[c] = 1;
    }
    if (skin.empty()) return;

    // ---- midline profile (front-most z per 1 mm of height) -> nose tip, subnasale, chin
    const int NB = 200;
    const float y0 = E.y - 0.18f * s, dy = 0.001f;
    std::vector<float> prof(NB, -1e9f);
    for (size_t i = 0; i < nV; ++i) {
        if (!skinV[i]) continue;
        const glm::vec3& q = R[i];
        if (std::abs(q.x - E.x) > 0.0045f * s || q.z < E.z - 0.03f) continue;
        const int b = int(std::floor((q.y - y0) / dy));
        if (b >= 0 && b < NB) prof[b] = std::max(prof[b], q.z);
    }
    int valid = 0;
    for (float z : prof) valid += z > -1e8f;
    for (int b = 0; b < NB; ++b) {   // fill gaps from the nearest measured bin
        if (prof[b] > -1e8f) continue;
        for (int d = 1; d < NB; ++d) {
            if (b - d >= 0 && prof[b - d] > -1e8f) { prof[b] = prof[b - d]; break; }
            if (b + d < NB && prof[b + d] > -1e8f) { prof[b] = prof[b + d]; break; }
        }
    }
    {
        std::vector<float> sm = prof;
        for (int b = 1; b + 1 < NB; ++b) sm[b] = (prof[b - 1] + prof[b] + prof[b + 1]) / 3.0f;
        prof.swap(sm);
    }
    auto yOf = [&](int b) { return y0 + (float(b) + 0.5f) * dy; };
    auto bOf = [&](float y) { return std::clamp(int(std::floor((y - y0) / dy)), 0, NB - 1); };
    auto argExt = [&](float ya, float yb, bool wantMax) {
        int b0 = bOf(std::min(ya, yb)), b1 = bOf(std::max(ya, yb)), best = b0;
        for (int b = b0; b <= b1; ++b)
            if (wantMax ? prof[b] > prof[best] : prof[b] < prof[best]) best = b;
        return yOf(best);
    };
    float yTip = argExt(E.y - 0.065f * s, E.y - 0.02f * s, true);
    float ySub = argExt(yTip - 0.03f * s, yTip - 0.006f * s, false);
    float yPog = argExt(ySub - 0.075f * s, ySub - 0.04f * s, true);
    float yMen = yPog - 0.012f * s;
    {
        const float zPog = prof[size_t(bOf(yPog))];
        for (int b = bOf(yPog); b >= 0; --b)
            if (prof[b] < zPog - 0.014f * s) { yMen = yOf(b); break; }
    }
    const bool ok = valid > 60 && yTip - ySub > 0.004f && ySub - yPog > 0.03f * s && yPog - yMen > 0.002f &&
                    E.y - yMen > 0.09f * s && E.y - yMen < 0.16f * s;
    if (!ok) {   // proportional fallback
        yTip = E.y - 0.045f * s; ySub = E.y - 0.058f * s; yPog = E.y - 0.105f * s; yMen = E.y - 0.118f * s;
    }
    float yMouth = ySub - 0.30f * (ySub - yMen);
    {   // the lip line: the notch of the profile between the upper and the lower lip
        const int bLo = bOf(ySub - 0.036f * s), bHi = bOf(ySub - 0.010f * s);
        float bestDepth = 0.0004f;
        for (int b = bLo; b <= bHi; ++b) {
            float up = -1e9f, dn = -1e9f;
            for (int d = 2; d <= 9; ++d) { up = std::max(up, prof[size_t(std::min(NB - 1, b + d))]); dn = std::max(dn, prof[size_t(std::max(0, b - d))]); }
            const float depth = std::min(up, dn) - prof[size_t(b)];
            if (depth > bestDepth) { bestDepth = depth; yMouth = yOf(b); }
        }
    }
    lm_ = Landmarks{true, yTip, ySub, yMouth, yPog, yMen};
    const float cz = E.z - 0.082f * s;   // vertical axis of the head for the azimuth

    // ---- beard zones: weight in [0, 1] at a rest position; zone 0 moustache, 1 chin, 2 cheeks, 3 sideburns, 4 neck.
    //      The outline follows barbering landmarks rather than fixed angles: tt runs from the mouth corner (0) to the
    //      front of the ear (1); the cheek line drops from the sideburn in a concave curve to the moustache, the neck
    //      line runs from under the chin to the angle of the jaw, and the auricle is always bare.
    float soft = (0.6f + 5.0f * std::clamp(p.edgeSoftness, 0.0f, 1.0f)) * 0.001f;
    const float mw = 0.026f * s, lipTop = std::min(yMouth + 0.0105f * s, ySub - 0.0045f * s), lipBot = yMouth - 0.0085f * s;
    const float aMC = 19.0f;                       // azimuth of the mouth corner
    float aEar = 84.0f, yEarBot = ySub - 0.004f * s, zEar = -1e9f;
    if (earDist_) {                                // measured: the front and the lobe of the auricle on this head
        std::vector<float> az, ys, zs;
        for (size_t i = 0; i < nV; ++i) {
            if (!skinV[i] || std::abs(R[i].x - E.x) < 0.045f * s || earDist_(R[i]) > 0.0f) continue;
            az.push_back(glm::degrees(std::atan2(std::abs(R[i].x - E.x), R[i].z - cz)));
            ys.push_back(R[i].y); zs.push_back(R[i].z);
        }
        if (az.size() > 30) {
            std::sort(az.begin(), az.end()); std::sort(ys.begin(), ys.end()); std::sort(zs.begin(), zs.end());
            aEar = std::clamp(az[az.size() / 25], 70.0f, 105.0f);
            yEarBot = ys[ys.size() / 50];
            zEar = zs[zs.size() / 2];
        }
    }
    struct Area { float y, a, ax, tt, yTop, yJaw, yNeck; };
    auto areaAt = [&](const FBBeardParams& p, const glm::vec3& q) {
        Area r;
        r.y = q.y; r.ax = q.x - E.x;
        r.a = glm::degrees(std::atan2(std::abs(r.ax), q.z - cz));
        r.tt = (r.a - aMC) / (aEar - aMC);
        static const float tx[] = {-0.29f, -0.14f, -0.06f, 0.03f, 0.22f, 0.45f, 0.64f, 0.76f, 0.84f, 0.92f, 1.0f};
        const float ty[] = {ySub - 0.0010f * s, ySub - 0.0022f * s, glm::mix(ySub, yMouth, 0.42f), yMouth + 0.0085f * s, yMouth + 0.007f * s, yMouth + 0.012f * s,
                            yMouth + 0.021f * s, yMouth + 0.036f * s, E.y - 0.012f * s, E.y + 0.020f * s, E.y + 0.034f * s};
        r.yTop = lerpTable(tx, ty, 11, r.tt) + p.cheekLineMm * 0.001f * smooth(0.0f, 0.2f, r.tt);
        const float jt = std::clamp(r.tt, 0.0f, 1.0f);
        r.yJaw = glm::mix(yMen + 0.002f * s, yEarBot - 0.010f * s, std::pow(jt, 1.5f));
        r.yNeck = r.yJaw - glm::mix(0.017f, 0.007f, jt) * s + p.neckLineMm * 0.001f;
        return r;
    };
    auto zoneWeights = [&](const FBBeardParams& p, const glm::vec3& q, float w[5], Area& ar) -> bool {
        for (int k = 0; k < 5; ++k) w[k] = 0.0f;
        ar = areaAt(p, q);
        if (ar.tt > 1.6f || q.z < zEar) return false;
        const float y = ar.y, a = ar.a, ax = std::abs(ar.ax), tt = ar.tt;
        float underLip = 1.0f;          // below the lower lip the hair starts thin, not on a line
        if (a < 34.0f) {   // lips stay bare
            const float ex = ax / mw, ey = (y - 0.5f * (lipTop + lipBot)) / (0.5f * (lipTop - lipBot));
            if (ex * ex + ey * ey < 1.0f) return false;
            if (ey < 0.0f) underLip = smooth(1.0f, 1.55f, std::sqrt(ex * ex + ey * ey));
        }
        float bare = 1.0f;
        if (earDist_) bare = smooth(0.0010f, 0.0035f, earDist_(q)) * (1.0f - smooth(1.0f, 1.12f, tt) * smooth(yEarBot + 0.004f, yEarBot - 0.004f, y));   // not behind the angle of the jaw
        else bare = 1.0f - smooth(84.0f, 88.0f, a);
        if (bare <= 0.0f) return false;
        const float yTopFree = ar.yTop;
        const float yTop = p.jawBandMm > 0.01f ? std::min(yTopFree, ar.yJaw + p.jawBandMm * 0.001f * glm::mix(1.0f, 0.75f, std::clamp(tt, 0.0f, 1.0f))) : yTopFree;
        // the moustache reaches around the mouth corners and joins the chin beard there
        const float corner = smooth(0.016f * s, 0.027f * s, ax);
        w[0] = p.moustache * band(y, glm::mix(lipTop - 0.0005f, yMouth - glm::mix(0.001f, 0.006f, std::clamp(p.chin, 0.0f, 1.0f)) * s, corner), yTopFree, std::min(soft, glm::mix(0.0022f, 0.0045f, corner))) * (1.0f - smooth(0.030f * s, 0.035f * s, ax));
        const float chinTop = p.jawBandMm > 0.01f ? std::min(yMouth + 0.002f * s, ar.yJaw + p.jawBandMm * 0.001f) : yMouth + 0.002f * s;
        // outside the mouth corners, narrowing toward the chin: a goatee is a rounded shield, not a box
        const float side1 = glm::mix(0.022f, 0.031f, smooth(yMen, yMouth - 0.004f * s, y)) * s;
        w[1] = p.chin * band(y, ar.yJaw, chinTop, soft) * (1.0f - smooth(side1, side1 + 0.0035f * s + soft, ax)) * (1.0f - smooth(0.14f, 0.30f, tt));
        // soul patch: full in the middle below the lip, nearly bare on both sides of it
        const float bx = (ax - 0.0145f * s) / (0.0085f * s), by = (y - (lipBot - 0.0045f * s)) / (0.0075f * s);
        w[1] *= 1.0f - 0.24f * (1.0f - smooth(0.1f, 1.0f, std::sqrt(bx * bx + by * by)));
        w[1] *= underLip;
        w[2] = p.cheeks * band(y, ar.yJaw, yTop, soft) * glm::mix(smooth(0.0f, 0.12f, tt), smooth(side1 - soft, side1 + 0.0035f * s, ax), std::clamp(p.chin, 0.0f, 1.0f)) *
               (1.0f - smooth(0.74f, 0.86f, tt));   // takes over where the chin ends
        w[3] = p.sideburns * band(y, ar.yJaw, yTopFree, soft) * smooth(0.72f, 0.84f, tt);
        w[4] = p.neck * band(y, ar.yNeck, ar.yJaw, std::max(soft, 0.002f)) * (1.0f - smooth(0.80f, 1.0f, tt));
        // natural growth thins out toward the cheek line
        const float thin = glm::mix(0.45f + 0.4f * (1.0f - std::clamp(p.edgeSoftness, 0.0f, 1.0f)), 1.0f, smooth(yTop, yTop - 0.010f * s, y));
        w[2] *= thin;
        w[3] *= glm::mix(thin, 1.0f, smooth(0.80f, 0.92f, tt));
        for (int k = 0; k < 5; ++k) w[k] *= bare;
        return true;
    };
    auto zoneWeightP = [&](const FBBeardParams& p, const glm::vec3& q, int& zone) -> float {
        zone = -1;
        float w[5]; Area ar;
        if (!zoneWeights(p, q, w, ar)) return 0.0f;
        float best = 0.0f, sum = 0.0f;   // neighbouring zones fade into each other: their sum has no seams
        for (int k = 0; k < 5; ++k) { sum += w[k]; if (w[k] > best) { best = w[k]; zone = k; } }
        return std::min(1.0f, sum);
    };

    // ---- photo coverage: apparent coverage c in the photo -> follicle weight through Beer-Lambert, n ~ -ln(1 - c),
    //      normalised so that c = 0.6 is weight 1: the photo detector's coverage saturates near 0.7 on a full beard
    //      (strand gaps and its 0.035 IOD blur), measured on S7; light stubble (c ~ 0.14) stays at ~0.16. The zone geometry with every zone enabled is
    //      the anatomical envelope (it keeps the lips bare and decides the growth direction); the region sliders
    //      still gate each zone, so the user can trim what the photo produced.
    const float pc = covW_ > 0 ? std::clamp(p.photoCoverage, 0.0f, 1.0f) : 0.0f;
    const float zoneGate[5] = {p.moustache, p.chin, p.cheeks, p.sideburns, p.neck};
    FBBeardParams pAll = p;
    pAll.moustache = pAll.chin = pAll.cheeks = pAll.sideburns = pAll.neck = 1.0f;
    pAll.cheekLineMm = std::max(p.cheekLineMm, 12.0f);   // the photo decides the upper edge
    auto mapWeight = [](float c) {
        c = std::clamp(c, 0.0f, 0.95f);
        return std::clamp(-std::log(1.0f - c) / 0.9163f, 0.0f, 1.0f);
    };
    auto styleWeight = [&](const glm::vec3& q, const glm::vec2& uv, int& zone) -> float {
        const float wz = zoneWeightP(p, q, zone);
        if (pc <= 0.0f || uv.x < 0.0f) return wz;
        int zg = -1;
        const float wg = zoneWeightP(pAll, q, zg);
        if (zg < 0 || wg <= 0.001f) return (1.0f - pc) * wz;
        const float wm = mapWeight(sampleCoverage(uv)) * zoneGate[zg] * std::min(1.0f, wg * 2.0f);
        if (zone < 0) zone = zg;
        return glm::mix(wz, wm, pc);
    };
    const BeardPaint* paint = p.paint && !p.paint->empty() ? p.paint.get() : nullptr;
    auto weightAt = [&](const glm::vec3& q, const glm::vec2& uv, int& zone) -> float {
        float w = styleWeight(q, uv, zone);
        if (!paint) return w;
        const float c = paint->sample(q).x;
        if (c > 0.0f && !(earDist_ && earDist_(q) < 0.002f)) {
            w += (1.0f - w) * c;
            if (zone < 0) zone = 2;
        } else if (c < 0.0f) w *= std::max(0.0f, 1.0f + c);
        return w;
    };
    auto triUv = [&](size_t t, const glm::vec3& b) {
        const auto& u = skinUv[t];
        if (u[0].x < 0.0f || u[1].x < 0.0f || u[2].x < 0.0f) return glm::vec2(-1.0f);
        return u[0] * b.x + u[1] * b.y + u[2] * b.z;
    };
    const glm::vec3 kCen(1.0f / 3.0f), kA(1, 0, 0), kB(0, 1, 0), kC(0, 0, 1);
    if (pc > 0.0f) {   // diagnostics: how much of the skin the photo map reaches
        size_t nUv = 0, nCov = 0;
        glm::vec2 uvMin(1e9f), uvMax(-1e9f);
        for (size_t t = 0; t < skin.size(); ++t) {
            const glm::vec2 u = triUv(t, kCen);
            if (u.x < 0.0f) continue;
            ++nUv; uvMin = glm::min(uvMin, u); uvMax = glm::max(uvMax, u);
            if (sampleCoverage(u) > 0.1f) ++nCov;
        }
        std::fprintf(stderr, "[beard] photo coverage map %dx%d mean %.3f: %zu skin tris, %zu with UVs (u %.2f..%.2f v %.2f..%.2f), %zu covered\n",
                     covW_, covH_, covMean_, skin.size(), nUv, uvMin.x, uvMax.x, uvMin.y, uvMax.y, nCov);
    }

    // ---- candidate triangles
    std::vector<uint32_t> keep;
    std::vector<float> keepArea;
    double sumW = 0.0;
    glm::vec3 headC(E.x, yMouth, cz);
    double windAcc = 0.0;
    for (size_t t = 0; t < skin.size(); ++t) {
        const glm::vec3 &A = R[skin[t].v0], &B = R[skin[t].v1], &C = R[skin[t].v2];
        const glm::vec3 cen = (A + B + C) / 3.0f;
        int z;
        const float wc = std::max({weightAt(cen, triUv(t, kCen), z), weightAt(A, triUv(t, kA), z),
                                   weightAt(B, triUv(t, kB), z), weightAt(C, triUv(t, kC), z)});
        if (wc <= 0.001f) continue;
        const glm::vec3 cr = glm::cross(B - A, C - A);
        const float area = 0.5f * glm::length(cr);
        if (area < 1e-10f) continue;
        windAcc += double(glm::dot(cr, cen - headC));
        keep.push_back(uint32_t(t));
        keepArea.push_back(area);
        sumW += double(area) * double(weightAt(cen, triUv(t, kCen), z));
    }
    if (keep.empty()) return;
    windSign_ = windAcc >= 0.0 ? 1.0f : -1.0f;

    // ==== guide-driven groom (the XGen way): roots from the density mask -> sparse guides grown over the skin with
    //      collision -> every hair interpolated from its nearest guides -> clump / noise / curl / stray / cut modifiers ====
    const float L = std::clamp(p.lengthMm, 0.3f, 60.0f) * 0.001f;   // metres
    const float Lmm = L * 1000.0f;
    pts_ = Lmm <= 1.5f ? 3 : (Lmm <= 5.0f ? 4 : (Lmm <= 12.0f ? 6 : 8));
    if (p.curl > 0.3f && Lmm > 5.0f) pts_ = std::min(10, pts_ + 3);
    const float hpc = std::clamp(p.density, 0.2f, 2.0f) * glm::mix(130.0f, 115.0f, smooth(3.0f, 20.0f, Lmm));   // hairs per cm^2
    const int maxHairs = std::min(kMaxHairs, 240000 / pts_);
    const double expected = sumW * 1e4 * double(hpc);
    const float rate = expected > maxHairs ? float(maxHairs / expected) : 1.0f;
    const float widen = std::min(1.35f, std::sqrt(1.0f / std::max(0.2f, rate)));   // fewer hairs than asked for: slightly thicker ones
    const glm::vec3 down(0.0f, -1.0f, 0.0f);
    const float wRoot0 = 0.000105f * std::clamp(p.widthScale, 0.5f, 2.0f) * glm::mix(1.0f, 1.25f, smooth(5.0f, 25.0f, Lmm)) * widen;
    const float taper = Lmm < 4.0f ? 0.2f : 0.70f;
    const float mess = std::clamp(p.messiness, 0.0f, 1.0f);
    const float clumpAmt = std::clamp(p.clump, 0.0f, 1.0f) * smooth(1.5f, 6.0f, Lmm);
    Rng rnd{0x5eed1234u};

    // ---- skin proximity: height above the smooth surface through the planes of the nearby vertices
    const float cell = 0.008f;
    auto cellKey = [&](const glm::ivec3& c) {
        return (uint64_t(uint32_t(c.x + 4096)) << 42) | (uint64_t(uint32_t(c.y + 4096)) << 21) | uint64_t(uint32_t(c.z + 4096));
    };
    auto cellOf = [&](const glm::vec3& q, float cs) { return glm::ivec3(glm::floor(q / cs)); };
    std::unordered_map<uint64_t, std::vector<uint32_t>> vgrid;
    for (size_t i = 0; i < nV; ++i) {
        if (!skinV[i] || glm::length(vn[i]) < 1e-14f || R[i].y > E.y + 0.06f || R[i].y < yMen - 0.12f) continue;
        vgrid[cellKey(cellOf(R[i], cell))].push_back(uint32_t(i));
    }
    auto heightAt = [&](const glm::vec3& q, glm::vec3& nOut) -> float {
        const glm::ivec3 c = cellOf(q, cell);
        float ws = 0.0f, h = 0.0f;
        glm::vec3 na(0.0f);
        for (int dz = -1; dz <= 1; ++dz) for (int dy = -1; dy <= 1; ++dy) for (int dx = -1; dx <= 1; ++dx) {
            const auto it = vgrid.find(cellKey(c + glm::ivec3(dx, dy, dz)));
            if (it == vgrid.end()) continue;
            for (uint32_t i : it->second) {
                const glm::vec3 d = q - R[i];
                const float d2 = glm::dot(d, d);
                if (d2 > 1.7e-4f) continue;
                const glm::vec3 n = glm::normalize(vn[i]) * windSign_;
                const float w = 1.0f / (d2 * d2 + 1e-12f);
                ws += w; h += w * glm::dot(d, n); na += w * n;
            }
        }
        if (ws <= 0.0f) return 1.0f;
        nOut = glm::normalize(na);
        return h / ws;
    };

    // ---- length field (fraction of the length setting): short sideburns and cheek line, full at the chin, a
    //      moustache trimmed to the lip, a neck that fades out
    auto lengthAt = [&](const glm::vec3& q, const float w[5], const Area& ar) {
        const float below = std::clamp((ar.yTop - ar.y) / (0.045f * s), 0.0f, 1.0f);
        const float side = std::clamp(p.sideLength, 0.1f, 2.0f), chinL = std::clamp(p.chinLength, 0.3f, 3.0f), mouL = std::clamp(p.moustacheLength, 0.3f, 3.0f);
        const float f[5] = {0.55f * mouL,
                            glm::mix(0.72f, 1.10f, smooth(yMouth - 0.012f * s, yMen, ar.y)) * chinL,
                            glm::mix(glm::mix(0.45f, 0.95f, below) * side, glm::mix(0.7f, 1.0f, below) * std::max(side, chinL) , 0.45f * (1.0f - smooth(0.05f, 0.45f, ar.tt))),
                            glm::mix(0.32f, 0.62f, below) * side,
                            glm::mix(0.25f, 0.70f, smooth(ar.yNeck, ar.yJaw, ar.y)) * glm::mix(chinL, side, std::clamp(ar.tt, 0.0f, 1.0f))};
        float ws = 1e-6f, acc = 0.0f;
        for (int k = 0; k < 5; ++k) { ws += w[k]; acc += w[k] * f[k]; }
        (void)q;
        if (ws < 1e-4f) return 0.6f * L;   // painted outside the style's zones
        return std::max(0.0003f, L * acc / ws);
    };
    auto combAt = [&](const glm::vec3& q, const float w[5]) {   // combing direction, blended over the zones
        const float ax = q.x - E.x, sg = ax >= 0.0f ? 1.0f : -1.0f, aax = std::abs(ax);
        const glm::vec3 out(sg, 0.0f, 0.0f);
        const float fromMid = smooth(0.0005f, 0.008f, aax), atCorner = smooth(0.016f * s, 0.028f * s, aax);
        const glm::vec3 d[5] = {glm::normalize(down * glm::mix(0.62f, 1.0f, atCorner) + out * fromMid * glm::mix(1.0f, 0.15f, atCorner)),
                                glm::normalize(down - out * 0.10f * smooth(0.004f, 0.02f, aax) + glm::vec3(0, 0, 0.2f)),
                                glm::normalize(down + glm::vec3(0.0f, 0.0f, 0.42f)),
                                glm::normalize(down + glm::vec3(0.0f, 0.0f, 0.16f)),
                                glm::normalize(down + glm::vec3(0.0f, 0.0f, 0.10f))};
        glm::vec3 acc(0.0f);
        for (int k = 0; k < 5; ++k) acc += d[k] * w[k];
        return glm::length(acc) > 1e-4f ? glm::normalize(acc) : down;
    };

    // ---- roots
    struct Root { uint32_t tri; glm::vec3 bary, q, N, comb; float len, r0, r1; };
    std::vector<Root> roots;
    roots.reserve(size_t(std::min(expected, double(maxHairs))) + 16);
    FBBeardParams pLen = p;   // the length field does not depend on which zones are switched on
    pLen.moustache = pLen.chin = pLen.cheeks = pLen.sideburns = pLen.neck = 1.0f;
    if (pc > 0.5f) pLen.cheekLineMm = pAll.cheekLineMm;
    for (size_t k = 0; k < keep.size(); ++k) {
        const Tri& T = skin[keep[k]];
        const glm::vec3 &A = R[T.v0], &B = R[T.v1], &C = R[T.v2];
        const float nExp = keepArea[k] * 1e4f * hpc * rate;
        int n = int(nExp);
        if (rnd() < nExp - float(n)) ++n;
        for (int j = 0; j < n; ++j) {
            const float r1 = rnd(), r2 = rnd(), sr = std::sqrt(r1);
            const glm::vec3 bary(1.0f - sr, sr * (1.0f - r2), sr * r2);
            const glm::vec3 q = A * bary.x + B * bary.y + C * bary.z;
            int zone;
            float w = weightAt(q, triUv(keep[k], bary), zone);
            if (w <= 0.0f) continue;
            w *= 0.86f + 0.14f * vnoise(q * 120.0f);   // patchy natural growth (~8 mm cells)
            if (rnd() >= w) continue;
            Root r;
            r.tri = keep[k]; r.bary = bary; r.q = q;
            glm::vec3 N = vn[T.v0] * bary.x + vn[T.v1] * bary.y + vn[T.v2] * bary.z;
            r.N = glm::length(N) > 1e-12f ? glm::normalize(N) * windSign_ : glm::normalize(glm::cross(B - A, C - A)) * windSign_;
            float wz[5]; Area ar;
            zoneWeights(pLen, q, wz, ar);
            r.len = lengthAt(q, wz, ar);
            r.comb = combAt(q, wz);
            if (zone == 0) {   // trimmed to the lip: the hair ends about where the lip starts
                const float room = std::max(0.0f, q.y - lipTop) * 1.5f + (pc > 0.0f ? 0.0042f : 0.0015f) * s;   // a real one hangs over the edge of the lip
                r.len = glm::mix(std::min(r.len, room), r.len, smooth(1.0f, 2.0f, p.moustacheLength));
            }
            if (paint) r.len = std::clamp(r.len * std::pow(4.0f, paint->sample(q).y), 0.0003f, 0.08f);
            r.r0 = rnd(); r.r1 = rnd();
            roots.push_back(r);
        }
    }
    if (roots.empty()) return;
    if (int(roots.size()) > maxHairs) {
        for (size_t i = roots.size(); i > 1; --i) std::swap(roots[i - 1], roots[size_t(rnd() * float(i)) % i]);
        roots.resize(size_t(maxHairs));
    }

    // ---- Poisson subset of the roots with radius rad; nearest members of the subset for each root
    struct Picked { std::vector<uint32_t> ids; std::unordered_map<uint64_t, std::vector<uint32_t>> grid; float rad; };
    auto pick = [&](float rad) {
        Picked s0; s0.rad = rad;
        for (uint32_t i = 0; i < roots.size(); ++i) {
            const glm::ivec3 c = cellOf(roots[i].q, rad);
            bool ok2 = true;
            for (int dz = -1; dz <= 1 && ok2; ++dz) for (int dy = -1; dy <= 1 && ok2; ++dy) for (int dx = -1; dx <= 1 && ok2; ++dx) {
                const auto it = s0.grid.find(cellKey(c + glm::ivec3(dx, dy, dz)));
                if (it == s0.grid.end()) continue;
                for (uint32_t j : it->second) if (glm::length(roots[s0.ids[j]].q - roots[i].q) < rad) { ok2 = false; break; }
            }
            if (ok2) { s0.grid[cellKey(c)].push_back(uint32_t(s0.ids.size())); s0.ids.push_back(i); }
        }
        return s0;
    };
    auto nearest = [&](const Picked& s0, const glm::vec3& q, int out[3], float d[3]) {
        for (int k = 0; k < 3; ++k) { out[k] = -1; d[k] = 1e9f; }
        const glm::ivec3 c = cellOf(q, s0.rad);
        for (int dz = -1; dz <= 1; ++dz) for (int dy = -1; dy <= 1; ++dy) for (int dx = -1; dx <= 1; ++dx) {
            const auto it = s0.grid.find(cellKey(c + glm::ivec3(dx, dy, dz)));
            if (it == s0.grid.end()) continue;
            for (uint32_t j : it->second) {
                const float dd = glm::length(roots[s0.ids[j]].q - q);
                if (dd < d[2]) {
                    int k = 2;
                    while (k > 0 && dd < d[k - 1]) { d[k] = d[k - 1]; out[k] = out[k - 1]; --k; }
                    d[k] = dd; out[k] = int(j);
                }
            }
        }
    };

    // ---- guides
    const Picked gs = pick(0.0045f);
    const int P = pts_;
    const float elevBase = glm::mix(0.80f, 0.42f, smooth(1.0f, 12.0f, Lmm));
    std::vector<glm::vec3> gdisp(gs.ids.size() * size_t(P));   // displacement from the root, per unit of the guide's length
    for (size_t g = 0; g < gs.ids.size(); ++g) {
        const Root& r = roots[gs.ids[g]];
        glm::vec3 Tg = r.comb - r.N * glm::dot(r.comb, r.N);
        if (glm::length(Tg) < 0.25f) Tg = glm::vec3(0.0f, 0.0f, 1.0f) - r.N * r.N.z;   // under the chin: combed forward
        Tg = glm::normalize(Tg);
        const float phi = (vnoise(r.q * 160.0f) - 0.5f) * (0.25f + 1.1f * mess);
        Tg = glm::normalize(Tg * std::cos(phi) + glm::cross(r.N, Tg) * std::sin(phi));
        glm::vec3 dir = glm::normalize(Tg * std::cos(elevBase) + r.N * std::sin(elevBase)), cur = r.q;
        const int sub = 3;
        const float ds = r.len / float((P - 1) * sub);
        for (int i = 0; i < P; ++i) {
            gdisp[g * size_t(P) + size_t(i)] = (cur - r.q) / r.len;
            if (i == P - 1) break;
            for (int k = 0; k < sub; ++k) {
                // bends toward the combed direction and gravity with a ~12 mm bending length
                const float pull = std::min(1.0f, ds / 0.012f);
                dir = glm::normalize(glm::mix(dir, glm::normalize(r.comb * 0.7f + down * 0.6f), pull));
                cur += dir * ds;
                glm::vec3 n;
                const float h = heightAt(cur, n);
                const float hMin = std::min(0.0012f, 0.12f * r.len);
                if (h < hMin) {
                    cur += n * (hMin - h);
                    const float into = glm::dot(dir, n);
                    if (into < 0.0f) dir = glm::normalize(dir - n * into);
                }
            }
        }
    }

    // ---- hairs: interpolated from the guides, layered above the skin
    const size_t nR = roots.size();
    std::vector<glm::vec3> pos(nR * size_t(P));   // rest space
    std::vector<float> lay(nR), hairLen(nR);
    std::vector<uint8_t> strayF(nR);
    const float bulk = 0.05f + 0.17f * smooth(3.0f, 25.0f, Lmm);
    #pragma omp parallel for schedule(static) num_threads(2)
    for (int h = 0; h < int(nR); ++h) {
        const Root& r = roots[size_t(h)];
        Rng rr{uint32_t(h) * 2654435761u + 77u};
        strayF[size_t(h)] = rr() < 0.03f + 0.12f * mess;
        lay[size_t(h)] = rr();
        const float jit = Lmm < 3.0f ? 0.5f + 0.9f * rr() : (strayF[size_t(h)] ? 0.85f + 0.4f * rr() : 0.72f + 0.32f * rr());
        const float Lh = r.len * jit;
        hairLen[size_t(h)] = Lh;
        int gi[3]; float gd[3];
        nearest(gs, r.q, gi, gd);
        const float phi = (rr() - 0.5f) * (0.18f + 0.75f * mess) * (strayF[size_t(h)] ? 2.2f : 1.0f);
        const float cp = std::cos(phi), sp = std::sin(phi);
        for (int i = 0; i < P; ++i) {
            const float sPos = float(i) / float(P - 1);
            glm::vec3 dv(0.0f);
            float ws = 0.0f;
            for (int k = 0; k < 3; ++k) {
                if (gi[k] < 0) continue;
                const float w = 1.0f / (gd[k] * gd[k] + 1e-7f);
                dv += gdisp[size_t(gi[k]) * size_t(P) + size_t(i)] * w; ws += w;
            }
            if (ws > 0.0f) dv /= ws;
            // scatter: rotate about the root normal
            const glm::vec3 dn = r.N * glm::dot(dv, r.N), dt = dv - dn;
            dv = dn + dt * cp + glm::cross(r.N, dt) * sp;
            pos[size_t(h) * size_t(P) + size_t(i)] = r.q + dv * Lh + r.N * (lay[size_t(h)] * bulk * Lh * std::pow(sPos, 0.7f));
        }
    }

    // ---- clumping in two scales: hairs gather toward their clump's centre hair from root to tip
    if (clumpAmt > 0.01f) {
        const std::vector<glm::vec3> base = pos;
        const float c1 = glm::mix(0.0016f, 0.0034f, smooth(4.0f, 25.0f, Lmm));
        for (int level = 0; level < 2; ++level) {
            const Picked cs = pick(level == 0 ? c1 : c1 * 2.6f);
            const float amt = clumpAmt * (level == 0 ? 0.85f : 0.40f * smooth(6.0f, 18.0f, Lmm));
            if (amt < 0.01f) continue;
            #pragma omp parallel for schedule(static) num_threads(2)
            for (int h = 0; h < int(nR); ++h) {
                int ci[3]; float cd[3];
                nearest(cs, roots[size_t(h)].q, ci, cd);
                if (ci[0] < 0) continue;
                const uint32_t c = cs.ids[size_t(ci[0])];
                const float own = amt * (0.55f + 0.45f * hashU(c * 9176u + 3u + uint32_t(level))) * (strayF[size_t(h)] ? 0.2f : 1.0f);
                // no attraction across a sudden length change
                const float cut = std::min(1.0f, hairLen[size_t(h)] / std::max(1e-5f, hairLen[c]));
                for (int i = 1; i < P; ++i) {
                    const float sPos = float(i) / float(P - 1);
                    const float f = sPos * cut * float(P - 1);
                    const int i0 = std::min(int(f), P - 2);
                    const glm::vec3 cp = glm::mix(base[size_t(c) * size_t(P) + size_t(i0)], base[size_t(c) * size_t(P) + size_t(i0 + 1)], f - float(i0));
                    glm::vec3& q = pos[size_t(h) * size_t(P) + size_t(i)];
                    const glm::vec3 cpl = cp + roots[size_t(h)].N * ((lay[size_t(h)] - lay[c]) * bulk * hairLen[size_t(h)] * 0.6f * sPos);
                    q = glm::mix(q, cpl, own * smooth(0.05f, 0.95f, sPos));
                }
            }
        }
    }

    // ---- curl (in phase within a clump), noise, skin clearance
    {
        const Picked cs = pick(0.0028f);
        const float amp0 = std::clamp(p.curl, 0.0f, 1.0f);
        #pragma omp parallel for schedule(static) num_threads(2)
        for (int h = 0; h < int(nR); ++h) {
            const Root& r = roots[size_t(h)];
            const float Lh = hairLen[size_t(h)];
            int ci[3]; float cd[3];
            nearest(cs, r.q, ci, cd);
            const uint32_t c = ci[0] >= 0 ? cs.ids[size_t(ci[0])] : uint32_t(h);
            const float ph = 6.2831853f * hashU(c * 7919u + 11u) + (r.r0 - 0.5f) * 1.1f, hand = hashU(c * 31u + 5u) < 0.5f ? 1.0f : -1.0f;
            const float period = glm::mix(0.013f, 0.0055f, amp0) * (0.8f + 0.4f * hashU(c * 131u + 7u));
            const float amp = amp0 * std::min(0.0016f, 0.13f * Lh) * (0.7f + 0.6f * r.r1);
            const float nz = (0.00035f + 0.0012f * mess) * smooth(2.0f, 12.0f, Lh * 1000.0f);
            glm::vec3* q = &pos[size_t(h) * size_t(P)];
            const glm::vec3 ax0 = glm::normalize(q[P - 1] - q[0] + glm::vec3(1e-7f));
            glm::vec3 b1 = glm::cross(ax0, r.N);
            b1 = glm::length(b1) > 1e-3f ? glm::normalize(b1) : glm::normalize(glm::cross(ax0, glm::vec3(1, 0, 0)));
            const glm::vec3 b2 = glm::cross(b1, ax0);
            for (int i = 1; i < P; ++i) {
                const float sPos = float(i) / float(P - 1);
                const float a = ph + hand * 6.2831853f * sPos * Lh / period;
                q[i] += (b1 * std::sin(a) + b2 * std::cos(a) * 0.8f) * amp * smooth(0.0f, 0.35f, sPos);
                q[i] += (b1 * (vnoise(q[i] * 260.0f + glm::vec3(float(h % 97))) - 0.5f) + b2 * (vnoise(q[i] * 260.0f + glm::vec3(float(h % 89) + 40.0f)) - 0.5f)) * 2.0f * nz * sPos;
                glm::vec3 n;
                const float hh = heightAt(q[i], n), hMin = std::min(0.0005f, 0.10f * Lh) + 0.02f * lay[size_t(h)] * Lh * sPos;
                if (hh < hMin) q[i] += n * (hMin - hh);
            }
        }
    }

    // ---- draw order. The hairs are blended without depth writes, so they are stored from the lowest and innermost to
    //      the highest and outermost (hair from above lies over the roots below, like roof shingles), in three groups by
    //      side: draw() starts with the side away from the camera.
    std::vector<uint32_t> order(nR);
    std::iota(order.begin(), order.end(), 0u);
    auto sideOf = [&](uint32_t i) { const float x = roots[i].q.x - E.x; return x < -0.012f * s ? 0 : (x > 0.012f * s ? 2 : 1); };
    auto keyOf = [&](uint32_t i) { return (roots[i].q.y - yMen) / 0.10f + 0.55f * lay[i] + 0.12f * roots[i].r1; };
    std::vector<float> okey(nR);
    for (uint32_t i = 0; i < nR; ++i) okey[i] = float(sideOf(i)) * 100.0f + keyOf(i);
    std::sort(order.begin(), order.end(), [&](uint32_t x, uint32_t y) { return okey[x] < okey[y]; });
    sideCount_[0] = sideCount_[1] = sideCount_[2] = 0;
    tris_.reserve(nR); hairs_.reserve(nR); local_.reserve(nR * size_t(P)); width_.reserve(nR * size_t(P));
    for (uint32_t i : order) {
        const Root& r = roots[i];
        const Tri& T = skin[r.tri];
        Hair h;
        h.tri = uint32_t(tris_.size()); h.bary = r.bary; h.seed = std::min(0.999f, r.r1); h.layer = lay[i];
        h.grey = hashU(i * 40503u + 9u) < p.gray;
        glm::vec3 e1 = R[T.v1] - R[T.v0];
        e1 = glm::normalize(e1 - r.N * glm::dot(e1, r.N));
        const glm::vec3 e2 = glm::cross(r.N, e1);
        const float wRoot = wRoot0 * (0.75f + 0.5f * h.seed);
        for (int k = 0; k < P; ++k) {
            const float sPos = float(k) / float(P - 1);
            const glm::vec3 dl = pos[size_t(i) * size_t(P) + size_t(k)] - r.q;
            local_.push_back(glm::vec3(glm::dot(dl, e1), glm::dot(dl, e2), glm::dot(dl, r.N)));
            width_.push_back(std::max(0.000015f, wRoot * (1.0f - taper * std::pow(sPos, 1.6f))));
        }
        tris_.push_back(T);
        hairs_.push_back(h);
        ++sideCount_[sideOf(i)];
    }

    // ---- undercoat: the skin triangles of the beard, subdivided, with the hair density at every point (optical depth
    //      of the hair below the pixel scale). It lies exactly on the skin, so it is even and keeps the barbered edge.
    soft = std::max(soft, 0.0026f);   // the hairs draw the crisp edge; the layer under them is sampled every ~1 mm
    undercoat_.clear();
    undercoat_.reserve(keep.size() * kUnderVerts);
    for (size_t k = 0; k < keep.size(); ++k) {
        const Tri& T = skin[keep[k]];
        for (int i = 0; i <= kUnderDiv; ++i) for (int j = 0; j <= kUnderDiv - i; ++j) {
            const glm::vec3 bary(float(kUnderDiv - i - j) / kUnderDiv, float(i) / kUnderDiv, float(j) / kUnderDiv);
            const glm::vec3 q = R[T.v0] * bary.x + R[T.v1] * bary.y + R[T.v2] * bary.z;
            int zone;
            Under u{T, bary, weightAt(q, triUv(keep[k], bary), zone), 0.0f};
            if (u.cover > 0.0f) {
                float wz[5]; Area ar;
                zoneWeights(pLen, q, wz, ar);
                u.len = lengthAt(q, wz, ar);
                if (paint) u.len = std::clamp(u.len * std::pow(4.0f, paint->sample(q).y), 0.0003f, 0.08f);
                u.cover *= 0.88f + 0.12f * vnoise(q * 300.0f);
            }
            undercoat_.push_back(u);
        }
    }
}

void FBBeardRenderer::repose(const FaceMeshData& m) {
    const auto& pos = m.currentPositions.size() == m.restPositions.size() ? m.currentPositions : m.restPositions;
    const auto& nrm = m.currentNormals;
    const bool hasN = nrm.size() == pos.size();
    const size_t nH = hairs_.size();
    auto frame = [&](const Tri& T, const glm::vec3& bary, glm::vec3& root, glm::vec3& e1, glm::vec3& e2, glm::vec3& N) {
        const glm::vec3 &A = pos[T.v0], &B = pos[T.v1], &C = pos[T.v2];
        root = A * bary.x + B * bary.y + C * bary.z;
        const glm::vec3 fn = glm::cross(B - A, C - A) * windSign_;
        N = hasN ? nrm[T.v0] * bary.x + nrm[T.v1] * bary.y + nrm[T.v2] * bary.z : fn;
        if (glm::length(N) < 1e-12f) N = fn;
        N = glm::normalize(N);
        if (glm::dot(N, fn) < 0.0f) N = -N;
        e1 = B - A;
        e1 = glm::normalize(e1 - N * glm::dot(e1, N));
        e2 = glm::cross(N, e1);
    };
    const size_t strandV = nH * size_t(pts_) * 2;
    cpuVerts_.assign(strandV + undercoat_.size(), Vertex{});
    #pragma omp parallel for schedule(static) num_threads(2)
    for (int hh = 0; hh < int(nH); ++hh) {
        const size_t h = size_t(hh);
        const Hair& hr = hairs_[h];
        const Tri& T = tris_[hr.tri];
        if (T.v0 >= pos.size() || T.v1 >= pos.size() || T.v2 >= pos.size()) continue;
        glm::vec3 root, e1, e2, N;
        frame(T, hr.bary, root, e1, e2, N);
        const glm::vec3* L = &local_[h * size_t(pts_)];
        glm::vec3 P[16];
        for (int i = 0; i < pts_; ++i) P[i] = root + e1 * L[i].x + e2 * L[i].y + N * L[i].z;
        const size_t vb = h * size_t(pts_) * 2;
        const float packed = std::floor(std::clamp(hr.layer, 0.0f, 1.0f) * 15.0f) + hr.seed;   // integer part: layer, fraction: seed
        for (int i = 0; i < pts_; ++i) {
            glm::vec3 tg = P[std::min(i + 1, pts_ - 1)] - P[std::max(i - 1, 0)];
            const float tl = glm::length(tg);
            tg = tl > 1e-9f ? tg / tl : N;
            const float u = float(i) / float(pts_ - 1), w = width_[h * size_t(pts_) + size_t(i)];
            for (int sd = 0; sd < 2; ++sd) {
                Vertex& v = cpuVerts_[vb + size_t(i * 2 + sd)];
                v.pos = P[i]; v.tan = tg; v.nrm = N;
                v.data = glm::vec4((sd == 0 ? -1.0f : 1.0f) * (hr.grey ? 2.0f : 1.0f), u, packed, w);
            }
        }
    }
    for (size_t d = 0; d < undercoat_.size(); ++d) {
        const Under& uc = undercoat_[d];
        if (uc.v.v0 >= pos.size() || uc.v.v1 >= pos.size() || uc.v.v2 >= pos.size()) continue;
        glm::vec3 root, e1, e2, N;
        frame(uc.v, uc.bary, root, e1, e2, N);
        Vertex& v = cpuVerts_[strandV + d];
        v.pos = root + N * 0.0001f;
        v.tan = e1; v.nrm = N;
        v.data = glm::vec4(0.0f, 0.0f, uc.cover, uc.len);
    }
    const bool topo = topoHairs_ != nH || topoPts_ != pts_ || topoUnder_ != undercoat_.size();
    glBindBuffer(GL_ARRAY_BUFFER, vbo_);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(cpuVerts_.size() * sizeof(Vertex)), cpuVerts_.data(), GL_DYNAMIC_DRAW);
    if (topo) {   // the indices depend only on the counts
        std::vector<uint32_t> idx;
        idx.reserve((nH + (nH + 1) / 2) * size_t(pts_ * 2 + 1) + undercoat_.size() / kUnderVerts * size_t(kUnderDiv * kUnderDiv * 3));
        for (size_t h = 0; h < nH; ++h) {
            for (int i = 0; i < pts_ * 2; ++i) idx.push_back(uint32_t(h * size_t(pts_) * 2) + uint32_t(i));
            idx.push_back(kRestart);
        }
        for (size_t h = 0; h < nH; h += 2) {   // every second hair, in the same order: the interactive level of detail
            for (int i = 0; i < pts_ * 2; ++i) idx.push_back(uint32_t(h * size_t(pts_) * 2) + uint32_t(i));
            idx.push_back(kRestart);
        }
        for (size_t d = 0; d + kUnderVerts <= undercoat_.size(); d += kUnderVerts) {   // triangles
            uint32_t row = uint32_t(strandV + d);
            for (int i = 0; i < kUnderDiv; ++i) {
                const uint32_t n = uint32_t(kUnderDiv - i + 1), next = row + n;
                for (uint32_t j = 0; j + 1 < n; ++j) {
                    idx.insert(idx.end(), {row + j, next + j, row + j + 1});
                    if (j + 2 < n) idx.insert(idx.end(), {row + j + 1, next + j, next + j + 1});
                }
                row = next;
            }
        }
        glBindVertexArray(vao_);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ebo_);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, GLsizeiptr(idx.size() * sizeof(uint32_t)), idx.data(), GL_STATIC_DRAW);
        glBindVertexArray(0);
        indexCount_ = GLsizei(idx.size());
        topoHairs_ = nH; topoPts_ = pts_; topoUnder_ = undercoat_.size();
    }
}

void FBBeardRenderer::draw(const glm::mat4& model, const glm::mat4& view, const glm::mat4& proj, const glm::vec3& camPos,
                           const glm::vec2& viewport, const FBBrowLights& lights, const FBBeardParams& p, bool fastLod) {
    if (!loaded_ || !p.enabled || indexCount_ <= 0 || hairs_.empty()) return;
    sh_.use();
    sh_.setMat4("uModel", model);
    sh_.setMat4("uVP", proj * view);
    sh_.setMat3("uNormMat", glm::transpose(glm::inverse(glm::mat3(model))));
    sh_.setVec3("uCamPos", camPos);
    sh_.setVec2("uViewport", viewport);
    sh_.setFloat("uFocalY", 0.5f * viewport.y * proj[1][1]);
    sh_.setFloat("uWidthMul", fastLod ? 1.4f : 1.0f);
    sh_.setVec3("uKeyDir", glm::normalize(lights.keyDir));
    sh_.setVec3("uKeyColor", lights.keyColor);
    sh_.setVec3("uFillDir", glm::normalize(lights.fillDir));
    sh_.setVec3("uFillColor", lights.fillColor);
    sh_.setVec3("uRimDir", glm::normalize(lights.rimDir));
    sh_.setVec3("uRimColor", lights.rimColor);
    sh_.setFloat("uAmbient", lights.ambient);
    sh_.setVec3("uTintColor", glm::vec3(0.0f));
    sh_.setFloat("uTintMix", 0.0f);
    sh_.setInt("uToneMapLegacy", lights.toneMapLegacy);
    sh_.setInt("uMultiply", 0);

    glEnable(GL_BLEND);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
    glDisable(GL_CULL_FACE);
    glDepthMask(GL_FALSE);
    glEnable(GL_PRIMITIVE_RESTART);
    glPrimitiveRestartIndex(kRestart);
    glBindVertexArray(vao_);
    const size_t per = size_t(pts_ * 2 + 1), nH = hairs_.size(), nFast = (nH + 1) / 2;
    const glm::vec3 sigma = fbh::melaninSigma(p.eumelanin, p.pheomelanin);
    const float L = p.lengthMm;
    sh_.setFloat("uLengthM", L * 0.001f);
    sh_.setVec3("uSigma", sigma);
    sh_.setVec3("uSigmaGrey", glm::vec3(0.62f, 0.66f, 0.74f));   // grey hairs: silver, a little pigment left (pure white reads blond on skin)
    // 1) undercoat: the hair below the pixel scale (stubble, and the inner layers of a beard) absorbs light the
    //    individual strokes cannot show. Drawn on the skin multiplicatively (dst *= mix(1, T, a)):
    //    the darkening follows Beer-Lambert in the local hair density, and T is the
    //    pigment's own transmittance (display encoded), so dark hair darkens toward brown-black, never a fixed grey.
    const float pigment = smooth(0.3f, 5.0f, p.eumelanin + p.pheomelanin) * (1.0f - 0.75f * std::clamp(p.gray, 0.0f, 1.0f));
    const float photo = covW_ > 0 ? std::clamp(p.photoCoverage, 0.0f, 1.0f) : 0.0f;   // that beard's shade is in the photographed skin already
    const float under = 2.0f * (1.0f - (cleanSkin ? 0.22f : 0.75f) * photo) * std::clamp(p.shadow, 0.0f, 1.0f) * pigment * std::clamp(p.density, 0.2f, 1.6f) *
                        glm::mix(0.26f, 1.7f, smooth(0.5f, 11.0f, L * std::sqrt(p.widthScale)));   // optical depth over a fully covered patch
    if (under > 0.01f && !undercoat_.empty()) {
        glBlendFuncSeparate(GL_DST_COLOR, GL_ZERO, GL_ZERO, GL_ONE);
        sh_.setInt("uMultiply", 1);
        sh_.setFloat("uAlphaMul", under);
        sh_.setVec3("uTintColor", glm::pow(glm::exp(-sigma * glm::mix(1.2f, 2.4f, smooth(1.0f, 7.0f, L))), glm::vec3(1.0f / 2.2f)));
        glEnable(GL_POLYGON_OFFSET_FILL);
        glPolygonOffset(-1.0f, -2.0f);
        glDrawElements(GL_TRIANGLES, GLsizei(undercoat_.size() / kUnderVerts * size_t(kUnderDiv * kUnderDiv * 3)), GL_UNSIGNED_INT,
                       (void*)((nH + nFast) * per * sizeof(uint32_t)));
        glPolygonOffset(0.0f, 0.0f);
        glDisable(GL_POLYGON_OFFSET_FILL);
        sh_.setInt("uMultiply", 0);
        glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
    }
    // 2) the hairs, the side away from the camera first
    sh_.setFloat("uWidthMul", fastLod ? 1.45f : 1.0f);
    sh_.setFloat("uAlphaMul", glm::mix(1.0f, 1.1f, smooth(2.0f, 12.0f, L)));
    sh_.setFloat("uAlphaMax", 0.95f);
    const glm::vec3 camHead = glm::vec3(glm::inverse(model) * glm::vec4(camPos, 1.0f));
    const size_t first[3] = {0, size_t(sideCount_[0]), size_t(sideCount_[0] + sideCount_[1])};
    for (int k = 0; k < 3; ++k) {
        const int sd = camHead.x >= 0.0f ? k : 2 - k;
        size_t f = first[sd], n = size_t(sideCount_[sd]);
        if (fastLod) { const size_t e = (f + n + 1) / 2; f = (f + 1) / 2; n = e - f; f += nH; }
        if (n > 0) glDrawElements(GL_TRIANGLE_STRIP, GLsizei(n * per), GL_UNSIGNED_INT, (void*)(f * per * sizeof(uint32_t)));
    }
    glBindVertexArray(0);
    glDisable(GL_PRIMITIVE_RESTART);
    glDepthMask(GL_TRUE);
}

}  // namespace fb
