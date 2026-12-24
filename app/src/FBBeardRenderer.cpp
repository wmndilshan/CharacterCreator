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
    bool on; float len, dens, mou, chin, chk, sb, neck, cheekLine, neckLine, jawBand, soft, width, mess, curl;
};
const Preset kPresets[] = {
    {"Clean shaven", "clean", "No facial hair", false, 1.5f, 1.0f, 1, 1, 1, 1, 1, 0, 0, 0, 0.5f, 1.0f, 0.35f, 0.15f},
    {"Light stubble", "light_stubble", "A day or two of growth", true, 0.7f, 1.1f, 1, 1, 1, 1, 1, 0, 0, 0, 0.75f, 0.9f, 0.45f, 0.0f},
    {"Heavy stubble", "heavy_stubble", "About a week of growth", true, 2.5f, 1.15f, 1, 1, 1, 1, 1, 2, 0, 0, 0.6f, 1.0f, 0.4f, 0.05f},
    {"Short beard", "short_beard", "Short, trimmed full beard", true, 7.0f, 1.0f, 1, 1, 1, 1, 0.9f, 0, 0, 0, 0.35f, 1.1f, 0.35f, 0.2f},
    {"Full beard", "full_beard", "Long, full beard", true, 25.0f, 1.0f, 1, 1, 1, 1, 1, 0, -4, 0, 0.4f, 1.25f, 0.45f, 0.35f},
    {"Goatee", "goatee", "Moustache joined to a chin beard", true, 9.0f, 1.1f, 1, 1, 0, 0, 0, 0, 0, 0, 0.3f, 1.1f, 0.3f, 0.15f},
    {"Moustache", "moustache", "Moustache only", true, 9.0f, 1.1f, 1, 0, 0, 0, 0, 0, 0, 0, 0.3f, 1.15f, 0.25f, 0.1f},
    {"Chin strap", "chin_strap", "Narrow band along the jaw", true, 5.0f, 1.1f, 0, 1, 1, 1, 0, 0, 0, 14, 0.25f, 1.05f, 0.3f, 0.1f},
    {"Circle beard", "circle_beard", "Moustache and a rounded chin beard", true, 6.0f, 1.1f, 1, 1, 0, 0, 0, 0, 0, 0, 0.3f, 1.05f, 0.3f, 0.1f},
    {"Mutton chops", "mutton_chops", "Sideburns down the cheeks, clean chin", true, 10.0f, 1.0f, 0, 0, 1, 1, 0, 0, 0, 0, 0.35f, 1.1f, 0.4f, 0.2f},
};

}  // namespace

int FBBeardRenderer::presetCount() { return int(std::size(kPresets)); }
const char* FBBeardRenderer::presetName(int i) { return (i >= 0 && i < presetCount()) ? kPresets[i].name : ""; }
const char* FBBeardRenderer::presetDesc(int i) { return (i >= 0 && i < presetCount()) ? kPresets[i].desc : ""; }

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
    if (sig != builtSig_) {
        rebuild(m, eyeL, eyeR, p);
        builtSig_ = sig;
        deformed = true;
    }
    if (!wasEnabled_) deformed = true;   // the mesh may have moved while the beard was off
    wasEnabled_ = true;
    if (hairs_.empty()) { indexCount_ = 0; return; }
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
    nDark_ = 0;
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
    const float yMouth = ySub - 0.34f * (ySub - yMen);
    lm_ = Landmarks{true, yTip, ySub, yMouth, yPog, yMen};
    const float cz = E.z - 0.082f * s;   // vertical axis of the head for the azimuth

    // ---- beard zones: weight in [0, 1] at a rest position; zone 0 moustache, 1 chin, 2 cheeks, 3 sideburns, 4 neck
    const float soft = (0.6f + 5.0f * std::clamp(p.edgeSoftness, 0.0f, 1.0f)) * 0.001f;
    const float mw = 0.026f * s, lipTop = yMouth + 0.0075f * s, lipBot = yMouth - 0.0085f * s;
    auto zoneWeightP = [&](const FBBeardParams& p, const glm::vec3& q, int& zone) -> float {
        zone = -1;
        const float ax = q.x - E.x;
        const float a = glm::degrees(std::atan2(std::abs(ax), q.z - cz));   // 0 front .. 180 back
        if (a > 88.0f) return 0.0f;
        const float y = q.y;
        static const float ta[] = {0.0f, 16.0f, 24.0f, 32.0f, 46.0f, 62.0f, 74.0f, 88.0f};
        const float tv[] = {ySub - 0.0015f * s, ySub - 0.004f * s, yMouth + 0.004f * s, yMouth + 0.014f * s,
                            ySub + 0.006f * s, E.y - 0.022f * s, E.y + 0.006f * s, E.y + 0.012f * s};
        const float yTopFree = lerpTable(ta, tv, 8, a) + p.cheekLineMm * 0.001f * smooth(20.0f, 32.0f, a);
        const float u = smooth(0.0f, 84.0f, a);
        const float yJaw = glm::mix(yMen, yMouth - 0.003f * s, std::pow(u, 1.25f));
        const float yNeck = glm::mix(yMen - 0.034f * s, yMouth - 0.006f * s, u) + p.neckLineMm * 0.001f;
        const float yTop = p.jawBandMm > 0.01f ? std::min(yTopFree, yJaw + p.jawBandMm * 0.001f) : yTopFree;
        if (a < 34.0f) {   // lips stay bare
            const float ex = ax / mw, ey = (y - 0.5f * (lipTop + lipBot)) / (0.5f * (lipTop - lipBot));
            if (ex * ex + ey * ey < 1.0f) return 0.0f;
        }
        float w[5];
        w[0] = p.moustache * band(y, lipTop - 0.001f, yTopFree, soft) * (1.0f - smooth(20.0f, 27.0f, a));
        const float chinTop = p.jawBandMm > 0.01f ? std::min(yMouth + 0.002f * s, yJaw + p.jawBandMm * 0.001f) : yMouth + 0.002f * s;
        w[1] = p.chin * band(y, yJaw, chinTop, soft) * (1.0f - smooth(24.0f, 31.0f, a));
        w[2] = p.cheeks * band(y, yJaw, yTop, soft) * smooth(20.0f, 27.0f, a) * (1.0f - smooth(70.0f, 78.0f, a));
        w[3] = p.sideburns * band(y, yJaw, yTopFree, soft) * smooth(62.0f, 70.0f, a) * (1.0f - smooth(84.0f, 88.0f, a));
        w[4] = p.neck * band(y, yNeck, yJaw, soft) * (1.0f - smooth(70.0f, 84.0f, a));
        float best = 0.0f;
        for (int k = 0; k < 5; ++k) if (w[k] > best) { best = w[k]; zone = k; }
        // natural growth thins out toward the cheek line
        if (zone == 2 || zone == 3) best *= glm::mix(0.55f, 1.0f, smooth(yTop, yTop - 0.012f * s, y));
        return best;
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
    auto weightAt = [&](const glm::vec3& q, const glm::vec2& uv, int& zone) -> float {
        const float wz = zoneWeightP(p, q, zone);
        if (pc <= 0.0f || uv.x < 0.0f) return wz;
        int zg = -1;
        const float wg = zoneWeightP(pAll, q, zg);
        if (zg < 0 || wg <= 0.001f) return (1.0f - pc) * wz;
        const float wm = mapWeight(sampleCoverage(uv)) * zoneGate[zg] * std::min(1.0f, wg * 2.0f);
        if (zone < 0) zone = zg;
        return glm::mix(wz, wm, pc);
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

    const float L = std::clamp(p.lengthMm, 0.3f, 60.0f) * 0.001f;   // metres
    const float Lmm = L * 1000.0f;
    pts_ = Lmm <= 3.0f ? 3 : (Lmm <= 8.0f ? 4 : (Lmm <= 20.0f ? 6 : 8));
    const float hpc = std::clamp(p.density, 0.2f, 2.0f) * glm::mix(120.0f, 60.0f, smooth(3.0f, 20.0f, Lmm));   // hairs per cm^2
    const double expected = sumW * 1e4 * double(hpc);
    const float rate = expected > kMaxHairs ? float(kMaxHairs / expected) : 1.0f;

    struct Tmp { Hair h; std::vector<glm::vec3> loc; std::vector<float> w; };
    std::vector<Tmp> tmp;
    tmp.reserve(size_t(std::min(expected, double(kMaxHairs))) + 16);
    Rng rnd{0x5eed1234u};
    const glm::vec3 down(0.0f, -1.0f, 0.0f);
    const float wRoot0 = 0.000095f * std::clamp(p.widthScale, 0.5f, 2.0f) * glm::mix(1.0f, 1.35f, smooth(5.0f, 25.0f, Lmm));
    const float taper = Lmm < 4.0f ? 0.2f : 0.75f;
    const float elevBase = glm::mix(0.75f, 0.18f, smooth(1.0f, 12.0f, Lmm));
    const float grav = smooth(5.0f, 30.0f, Lmm) * 0.35f;
    const float bulk = 0.10f * smooth(6.0f, 30.0f, Lmm);
    const float scatter = 0.12f + 0.55f * std::clamp(p.messiness, 0.0f, 1.0f);

    for (size_t k = 0; k < keep.size(); ++k) {
        const Tri& T = skin[keep[k]];
        const glm::vec3 &A = R[T.v0], &B = R[T.v1], &C = R[T.v2];
        const float nExp = keepArea[k] * 1e4f * hpc * rate;
        int n = int(nExp);
        if (rnd() < nExp - float(n)) ++n;
        for (int j = 0; j < n; ++j) {
            float r1 = rnd(), r2 = rnd();
            const float sr = std::sqrt(r1);
            const glm::vec3 bary(1.0f - sr, sr * (1.0f - r2), sr * r2);
            const glm::vec3 q = A * bary.x + B * bary.y + C * bary.z;
            int zone;
            float w = weightAt(q, triUv(keep[k], bary), zone);
            if (w <= 0.0f) continue;
            w *= 0.72f + 0.28f * vnoise(q * 120.0f);   // patchy natural growth (~8 mm cells)
            if (rnd() >= w) continue;

            glm::vec3 N = vn[T.v0] * bary.x + vn[T.v1] * bary.y + vn[T.v2] * bary.z;
            N = glm::length(N) > 1e-12f ? glm::normalize(N) * windSign_ : glm::normalize(glm::cross(B - A, C - A)) * windSign_;
            const float ax = q.x - E.x;
            glm::vec3 d = down;
            if (zone == 0) d = down * 0.85f + glm::vec3(ax >= 0.0f ? 1.0f : -1.0f, 0.0f, 0.0f) * 0.9f * smooth(0.002f, 0.012f, std::abs(ax));
            else if (zone == 1) d = down + glm::vec3(0.0f, 0.0f, 0.25f);
            else if (zone == 2) d = down + glm::vec3(0.0f, 0.0f, 0.35f);
            glm::vec3 Tg = d - N * glm::dot(d, N);
            if (glm::length(Tg) < 0.2f) {   // surface faces down (under the chin): grow toward the throat
                const glm::vec3 back(0.0f, 0.0f, -1.0f);
                Tg = back - N * glm::dot(back, N);
            }
            Tg = glm::normalize(Tg);
            const float phi = (rnd() - 0.5f) * 2.0f * scatter;
            Tg = glm::normalize(Tg * std::cos(phi) + glm::cross(N, Tg) * std::sin(phi));
            const float elev = elevBase + (rnd() - 0.5f) * 0.2f;
            const glm::vec3 dir0 = glm::normalize(Tg * std::cos(elev) + N * std::sin(elev));
            const float jit = Lmm < 3.0f ? 0.5f + 0.9f * rnd() : 0.78f + 0.4f * rnd();
            const float Lh = L * jit;
            const float step = Lh / float(pts_ - 1);
            const glm::vec3 Bn = glm::normalize(glm::cross(dir0, N));
            const float amp = std::clamp(p.curl, 0.0f, 1.0f) * std::min(0.0025f, 0.18f * Lh);
            const float ph = rnd() * 6.2831853f;

            Tmp t;
            t.h.tri = uint32_t(tris_.size());
            t.h.bary = bary;
            t.h.seed = rnd();
            t.h.grey = rnd() < p.gray;
            // rest frame of the root triangle
            glm::vec3 e1 = B - A;
            e1 = glm::normalize(e1 - N * glm::dot(e1, N));
            const glm::vec3 e2 = glm::cross(N, e1);
            glm::vec3 cur = q + N * 0.0002f, dir = dir0;
            const float wRoot = wRoot0 * (0.8f + 0.4f * t.h.seed);
            for (int i = 0; i < pts_; ++i) {
                const float sPos = float(i) / float(pts_ - 1);
                glm::vec3 pt = cur + N * (bulk * Lh * sPos);
                if (amp > 0.0f) pt += (Bn * std::sin(ph + 6.2831853f * sPos * Lh / 0.006f) + N * 0.5f * std::cos(ph + 6.2831853f * sPos * Lh / 0.006f)) * amp * sPos;
                const glm::vec3 dl = pt - q;
                t.loc.push_back(glm::vec3(glm::dot(dl, e1), glm::dot(dl, e2), glm::dot(dl, N)));
                t.w.push_back(std::max(0.000015f, wRoot * (1.0f - taper * std::pow(sPos, 1.3f))));
                dir = glm::normalize(dir + down * grav);
                cur += dir * step;
            }
            tmp.push_back(std::move(t));
            tris_.push_back(T);   // one entry per hair keeps the lookup trivial
            if (int(tmp.size()) >= kMaxHairs) break;
        }
        if (int(tmp.size()) >= kMaxHairs) break;
    }

    // random order (any prefix covers the whole beard: fast LOD), grey hairs drawn as a second range
    std::vector<uint32_t> order(tmp.size());
    std::iota(order.begin(), order.end(), 0u);
    for (size_t i = order.size(); i > 1; --i) std::swap(order[i - 1], order[size_t(rnd() * float(i)) % i]);
    std::stable_partition(order.begin(), order.end(), [&](uint32_t i) { return !tmp[i].h.grey; });
    std::vector<Tri> triSorted;
    triSorted.reserve(order.size());
    hairs_.reserve(order.size());
    local_.reserve(order.size() * size_t(pts_));
    width_.reserve(order.size() * size_t(pts_));
    for (uint32_t i : order) {
        Hair h = tmp[i].h;
        triSorted.push_back(tris_[h.tri]);
        h.tri = uint32_t(hairs_.size());
        hairs_.push_back(h);
        local_.insert(local_.end(), tmp[i].loc.begin(), tmp[i].loc.end());
        width_.insert(width_.end(), tmp[i].w.begin(), tmp[i].w.end());
        if (!h.grey) ++nDark_;
    }
    tris_.swap(triSorted);
}

void FBBeardRenderer::repose(const FaceMeshData& m) {
    const auto& pos = m.currentPositions.size() == m.restPositions.size() ? m.currentPositions : m.restPositions;
    const auto& nrm = m.currentNormals;
    const bool hasN = nrm.size() == pos.size();
    const size_t nH = hairs_.size();
    cpuVerts_.resize(nH * size_t(pts_) * 2);
    cpuIdx_.clear();
    cpuIdx_.reserve(nH * size_t(pts_ * 2 + 1));
    std::vector<glm::vec3> P(static_cast<size_t>(pts_));
    for (size_t h = 0; h < nH; ++h) {
        const Hair& hr = hairs_[h];
        const Tri& T = tris_[hr.tri];
        if (T.v0 >= pos.size() || T.v1 >= pos.size() || T.v2 >= pos.size()) continue;
        const glm::vec3 &A = pos[T.v0], &B = pos[T.v1], &C = pos[T.v2];
        const glm::vec3 root = A * hr.bary.x + B * hr.bary.y + C * hr.bary.z;
        const glm::vec3 fn = glm::cross(B - A, C - A) * windSign_;
        glm::vec3 N = hasN ? nrm[T.v0] * hr.bary.x + nrm[T.v1] * hr.bary.y + nrm[T.v2] * hr.bary.z : fn;
        if (glm::length(N) < 1e-12f) N = fn;
        N = glm::normalize(N);
        if (glm::dot(N, fn) < 0.0f) N = -N;
        glm::vec3 e1 = B - A;
        e1 = glm::normalize(e1 - N * glm::dot(e1, N));
        const glm::vec3 e2 = glm::cross(N, e1);
        const glm::vec3* L = &local_[h * size_t(pts_)];
        for (int i = 0; i < pts_; ++i) P[size_t(i)] = root + e1 * L[i].x + e2 * L[i].y + N * L[i].z;
        const uint32_t vb = uint32_t(h * size_t(pts_) * 2);
        for (int i = 0; i < pts_; ++i) {
            glm::vec3 tg = i + 1 < pts_ ? P[size_t(i + 1)] - P[size_t(i)] : P[size_t(i)] - P[size_t(i - 1)];
            const float tl = glm::length(tg);
            tg = tl > 1e-9f ? tg / tl : N;
            const float u = float(i) / float(pts_ - 1);
            const float w = width_[h * size_t(pts_) + size_t(i)];
            for (int sd = 0; sd < 2; ++sd) {
                Vertex& v = cpuVerts_[vb + uint32_t(i * 2 + sd)];
                v.pos = P[size_t(i)];
                v.tan = tg;
                v.data = glm::vec4(sd == 0 ? -1.0f : 1.0f, u, hr.seed, w);
                cpuIdx_.push_back(vb + uint32_t(i * 2 + sd));
            }
        }
        cpuIdx_.push_back(kRestart);
    }
    indexCount_ = GLsizei(cpuIdx_.size());
    glBindBuffer(GL_ARRAY_BUFFER, vbo_);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(cpuVerts_.size() * sizeof(Vertex)), cpuVerts_.data(), GL_DYNAMIC_DRAW);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ebo_);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, GLsizeiptr(cpuIdx_.size() * sizeof(uint32_t)), cpuIdx_.data(), GL_DYNAMIC_DRAW);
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
    const GLsizei per = GLsizei(pts_ * 2 + 1);
    const int nGrey = int(hairs_.size()) - nDark_;
    auto range = [&](int first, int count, const glm::vec3& sigma) {
        if (count <= 0) return;
        const int n = fastLod ? std::max(1, count * 2 / 5) : count;
        sh_.setVec3("uSigma", sigma);
        glDrawElements(GL_TRIANGLE_STRIP, n * per, GL_UNSIGNED_INT, (void*)(size_t(first) * size_t(per) * sizeof(uint32_t)));
    };
    const glm::vec3 sigma = fbh::melaninSigma(p.eumelanin, p.pheomelanin);
    const float L = p.lengthMm;
    // 1) under-hair darkening: hair below the pixel scale (stubble, and the inner layers of a beard) absorbs light the
    //    individual strokes cannot show. Drawn multiplicatively (dst *= mix(1, T, a)): overlapping strokes multiply, so
    //    the darkening follows Beer-Lambert in the local hair density, and T is the pigment's own transmittance over a
    //    ~0.6 fibre path (display encoded), so dark hair darkens toward brown-black, never toward a fixed grey.
    //    Long hair covers the skin with resolved strokes, so the pass keeps a floor there instead of fading out.
    const float shadowAmt = std::clamp(p.shadow, 0.0f, 1.0f) * glm::mix(1.0f, 0.55f, smooth(8.0f, 25.0f, L)) *
                            smooth(0.5f, 5.0f, p.eumelanin + p.pheomelanin);
    if (shadowAmt > 0.01f && nDark_ > 0) {
        const glm::vec3 T = glm::pow(glm::exp(-sigma * 0.6f), glm::vec3(1.0f / 2.2f));
        glBlendFuncSeparate(GL_DST_COLOR, GL_ZERO, GL_ZERO, GL_ONE);
        sh_.setInt("uMultiply", 1);
        sh_.setFloat("uWidthMul", 6.0f);
        sh_.setFloat("uAlphaMul", 0.45f * shadowAmt);
        sh_.setFloat("uAlphaMax", 0.4f * shadowAmt);
        sh_.setVec3("uTintColor", T);
        range(0, nDark_, sigma);
        sh_.setInt("uMultiply", 0);
        glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
    }
    // 2) the hairs: stubble is mostly thinner than a pixel, so its coverage is boosted
    sh_.setFloat("uWidthMul", fastLod ? 1.4f : 1.0f);
    sh_.setFloat("uAlphaMul", glm::mix(1.7f, 1.15f, smooth(2.0f, 12.0f, L)));
    sh_.setFloat("uAlphaMax", 0.85f);
    range(0, nDark_, sigma);
    range(nDark_, nGrey, glm::vec3(0.62f, 0.66f, 0.74f));   // grey hairs: silver, a little pigment left (pure white reads blond on skin)
    glBindVertexArray(0);
    glDisable(GL_PRIMITIVE_RESTART);
    glDepthMask(GL_TRUE);
}

}  // namespace fb
