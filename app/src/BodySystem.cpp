#include "BodySystem.hpp"
#include "GarmentEngine.hpp"
#include "Timeline.hpp"
#include "WearablesEngine.hpp"

#include "Mesh.hpp"
#include "Shader.hpp"
#include "body/asset_cache.hpp"
#include "cc/assets/AssetResolver.hpp"
#include "body/skin_assets.hpp"
#include "body/skin_spectral.hpp"
#include "cc/perf/CpuProfiler.hpp"
#include "cc/rendering/RenderFeatures.hpp"
#include "fitting/BodyColliderSetup.h"
#include "fitting/GarmentSimulation.h"
#include "footwear/FootwearSerializer.h"

#include <nlohmann/json.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <unordered_map>

namespace fb {

namespace {
using Clock = std::chrono::high_resolution_clock;
double msSince(Clock::time_point t0) { return std::chrono::duration<double, std::milli>(Clock::now() - t0).count(); }

constexpr int kV = zdskin::kVerts;
constexpr int kJ = zdskin::kJoints;

const char* kMeasNames[kMeasCount] = {"Height", "Weight", "Shoulder width", "Chest", "Waist", "Hips", "Arm length", "Leg length"};
// solver scales (one "unit" of residual), roughly one population standard deviation
const float kMeasScale[kMeasCount] = {7.0f, 12.0f, 2.5f, 8.0f, 10.0f, 8.0f, 3.0f, 4.0f};

uint16_t toHalf(float f) {
    uint32_t x; std::memcpy(&x, &f, 4);
    uint32_t s = (x >> 16) & 0x8000, e = ((x >> 23) & 0xff), m = x & 0x7fffff;
    int ee = int(e) - 127 + 15;
    if (ee <= 0) return uint16_t(s);
    if (ee >= 31) return uint16_t(s | 0x7c00);
    return uint16_t(s | (uint32_t(ee) << 10) | (m >> 13));
}

GLuint makeTexRGBA8(int res, const std::vector<uint8_t>& px) {
    GLuint t = 0;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, res, res, 0, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    glGenerateMipmap(GL_TEXTURE_2D);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    return t;
}

GLuint makeTexRGBA16F(int w, int h, const std::vector<float>& rgb) {
    std::vector<uint16_t> px(size_t(w) * h * 4);
    for (int i = 0; i < w * h; ++i) {
        for (int c = 0; c < 3; ++c) px[size_t(i) * 4 + c] = toHalf(rgb[size_t(i) * 3 + c]);
        px[size_t(i) * 4 + 3] = toHalf(1.0f);
    }
    GLuint t = 0;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, w, h, 0, GL_RGBA, GL_HALF_FLOAT, px.data());
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    return t;
}

void shapeFromBetas(const zdskin::SmplModel& m, const float* b, std::vector<float>& v, std::vector<float>& J) {
    v = m.v_template;
    if (!m.shapedirs.empty())
        for (int k = 0; k < 10; ++k) {
            if (b[k] == 0.0f) continue;
            const float* sd = &m.shapedirs[size_t(k) * kV * 3];
            for (int i = 0; i < kV * 3; ++i) v[size_t(i)] += b[k] * sd[i];
        }
    J.assign(kJ * 3, 0.0f);
    for (int j = 0; j < kJ; ++j)
        for (int i = 0; i < kV; ++i) {
            float w = m.joint_reg[size_t(j) * kV + i];
            if (w == 0.0f) continue;
            for (int c = 0; c < 3; ++c) J[size_t(j) * 3 + c] += w * v[size_t(i) * 3 + c];
        }
}

// tape-measure girth: perimeter of the convex hull of the mesh/plane (y = h) intersection, optionally |x| < xMax
float sliceGirth(const std::vector<float>& v, const std::vector<uint16_t>& f, float h, float xMax) {
    std::vector<glm::vec2> pts;
    for (size_t t = 0; t < f.size(); t += 3) {
        glm::vec3 p[3];
        for (int k = 0; k < 3; ++k) p[k] = glm::vec3(v[f[t + k] * 3], v[f[t + k] * 3 + 1], v[f[t + k] * 3 + 2]);
        for (int k = 0; k < 3; ++k) {
            const glm::vec3& a = p[k];
            const glm::vec3& b = p[(k + 1) % 3];
            if ((a.y - h) * (b.y - h) < 0.0f) {
                float s = (h - a.y) / (b.y - a.y);
                glm::vec3 q = a + s * (b - a);
                if (std::abs(q.x) < xMax) pts.emplace_back(q.x, q.z);
            }
        }
    }
    if (pts.size() < 3) return 0.0f;
    std::sort(pts.begin(), pts.end(), [](const glm::vec2& a, const glm::vec2& b) { return a.x < b.x || (a.x == b.x && a.y < b.y); });
    auto cross = [](const glm::vec2& o, const glm::vec2& a, const glm::vec2& b) { return (a.x - o.x) * (b.y - o.y) - (a.y - o.y) * (b.x - o.x); };
    std::vector<glm::vec2> hull(2 * pts.size());
    size_t k = 0;
    for (size_t i = 0; i < pts.size(); ++i) {
        while (k >= 2 && cross(hull[k - 2], hull[k - 1], pts[i]) <= 0) --k;
        hull[k++] = pts[i];
    }
    for (size_t i = pts.size() - 1, t = k + 1; i > 0; --i) {
        while (k >= t && cross(hull[k - 2], hull[k - 1], pts[i - 1]) <= 0) --k;
        hull[k++] = pts[i - 1];
    }
    hull.resize(k - 1);
    float per = 0.0f;
    for (size_t i = 0; i < hull.size(); ++i) per += glm::length(hull[(i + 1) % hull.size()] - hull[i]);
    return per;
}

// closest point on triangle (Ericson, Real-Time Collision Detection 5.1.5); returns barycentrics
glm::vec3 closestBary(const glm::vec3& p, const glm::vec3& a, const glm::vec3& b, const glm::vec3& c) {
    glm::vec3 ab = b - a, ac = c - a, ap = p - a;
    float d1 = glm::dot(ab, ap), d2 = glm::dot(ac, ap);
    if (d1 <= 0 && d2 <= 0) return {1, 0, 0};
    glm::vec3 bp = p - b;
    float d3 = glm::dot(ab, bp), d4 = glm::dot(ac, bp);
    if (d3 >= 0 && d4 <= d3) return {0, 1, 0};
    float vc = d1 * d4 - d3 * d2;
    if (vc <= 0 && d1 >= 0 && d3 <= 0) { float v = d1 / (d1 - d3); return {1 - v, v, 0}; }
    glm::vec3 cp = p - c;
    float d5 = glm::dot(ab, cp), d6 = glm::dot(ac, cp);
    if (d6 >= 0 && d5 <= d6) return {0, 0, 1};
    float vb = d5 * d2 - d1 * d6;
    if (vb <= 0 && d2 >= 0 && d6 <= 0) { float w = d2 / (d2 - d6); return {1 - w, 0, w}; }
    float va = d3 * d6 - d5 * d4;
    if (va <= 0 && (d4 - d3) >= 0 && (d5 - d6) >= 0) { float w = (d4 - d3) / ((d4 - d3) + (d5 - d6)); return {0, 1 - w, w}; }
    float denom = 1.0f / (va + vb + vc);
    float v = vb * denom, w = vc * denom;
    return {1 - v - w, v, w};
}

bool solveLinear(std::vector<double>& A, std::vector<double>& b, int n) {   // Gaussian elimination, partial pivoting
    for (int c = 0; c < n; ++c) {
        int piv = c;
        for (int r = c + 1; r < n; ++r) if (std::abs(A[size_t(r) * n + c]) > std::abs(A[size_t(piv) * n + c])) piv = r;
        if (std::abs(A[size_t(piv) * n + c]) < 1e-12) return false;
        if (piv != c) { for (int k = 0; k < n; ++k) std::swap(A[size_t(c) * n + k], A[size_t(piv) * n + k]); std::swap(b[size_t(c)], b[size_t(piv)]); }
        for (int r = c + 1; r < n; ++r) {
            double f = A[size_t(r) * n + c] / A[size_t(c) * n + c];
            for (int k = c; k < n; ++k) A[size_t(r) * n + k] -= f * A[size_t(c) * n + k];
            b[size_t(r)] -= f * b[size_t(c)];
        }
    }
    for (int r = n - 1; r >= 0; --r) {
        double s = b[size_t(r)];
        for (int k = r + 1; k < n; ++k) s -= A[size_t(r) * n + k] * b[size_t(k)];
        b[size_t(r)] = s / A[size_t(r) * n + r];
    }
    return true;
}

inline float smooth01(float e0, float e1, float x) {
    float t = std::clamp((x - e0) / (e1 - e0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}
}  // namespace

const char* bodyMeasureName(int m) { return (m >= 0 && m < kMeasCount) ? kMeasNames[m] : "?"; }

BodySystem::BodySystem() : wearables_(std::make_unique<WearablesEngine>()) {}
BodySystem::~BodySystem() { destroy(); }

WearablesEngine& BodySystem::wearables() {
    if (!wearables_) wearables_ = std::make_unique<WearablesEngine>();
    return *wearables_;
}

const WearablesEngine& BodySystem::wearables() const {
    return *wearables_;
}

void BodySystem::destroy() {
    if (vao_) glDeleteVertexArrays(1, &vao_);
    if (vboStatic_) glDeleteBuffers(1, &vboStatic_);
    if (vboDyn_) glDeleteBuffers(1, &vboDyn_);
    if (ibo_) glDeleteBuffers(1, &ibo_);
    if (floorVao_) glDeleteVertexArrays(1, &floorVao_);
    if (floorVbo_) glDeleteBuffers(1, &floorVbo_);
    GLuint tex[6] = {texLut_, texDetail_, texPigment_, texChrom_, texPhoto_, texHairPatch_};
    for (GLuint t : tex) if (t) glDeleteTextures(1, &t);
    texPhoto_ = texHairPatch_ = 0;
    vao_ = vboStatic_ = vboDyn_ = ibo_ = floorVao_ = floorVbo_ = 0;
    for (BodyGarment& g : garments_) deleteGarmentGL(g);
    garments_.clear();
    liveSim_.reset();
    wearables_.reset();
    liveCollider_.reset();
    bodyCollider_.reset();
    prevLiveBodyVerts_.clear();
    if (wireProg_) glDeleteProgram(wireProg_);
    if (seamProg_) glDeleteProgram(seamProg_);
    if (detailProg_) glDeleteProgram(detailProg_);
    wireProg_ = seamProg_ = detailProg_ = 0;
    garmentShader_.reset();
    garmentSpecial_.reset();
    texLut_ = texDetail_ = texPigment_ = texChrom_ = 0;
    if (nailVao_) glDeleteVertexArrays(1, &nailVao_);
    if (nailVbo_) glDeleteBuffers(1, &nailVbo_);
    if (nailIbo_) glDeleteBuffers(1, &nailIbo_);
    nailVao_ = nailVbo_ = nailIbo_ = 0;
    nailShader_.reset();
    shader_.reset();
    shaderFast_.reset();
    floorShader_.reset();
    ready_ = false;
}

static HandFootState restingLimbs();

bool BodySystem::init(const std::string& assetDir, const std::string& shaderDir, const std::string& cacheDir, std::string& err) {
    namespace fs = std::filesystem;
    auto t0 = Clock::now();
    assetDir_ = assetDir;
    if (!smpl_.load(assetDir + "/smpl", &err)) return false;
    if (smpl_.shapedirs.empty()) { err = "SMPL shapedirs_10_f32.bin missing (needed for body shape)"; return false; }
    std::string nerr;
    hasNet_ = net_.load(assetDir + "/weights_sameframe_fp16.bin", &nerr);
    if (!hasNet_) { status = "ZD-ECN weights unavailable (" + nerr + "): LBS + pose blendshapes only"; deformMode = 1; }
    std::string merr;
    if (!motion.loadMocap(assetDir + "/cmu_walk_f32.bin", "Walk (CMU mocap)", 30.0f, merr)) status += " | " + merr;
    std::string merrDance;
    if (!motion.loadMocapWithRoot(assetDir + "/motion_dance_mp_f32.bin", assetDir + "/motion_dance_mp_root_f32.bin", "Dance (MediaPipe)", 30.0f, merrDance))
        status += " | " + merrDance;
    motionGraph.bindLibrary(&motion);
    motionGraph.loadPreset("Locomotion & Dance");

    shader_ = std::make_unique<Shader>();
    if (!shader_->loadFromFiles(shaderDir + "/body_skin.vert", shaderDir + "/body_skin.frag", err, cc::rendering::skinScatterDefines())) { err = "body_skin: " + err; return false; }
    shaderFast_ = std::make_unique<Shader>();
    if (!shaderFast_->loadFromFiles(shaderDir + "/body_skin.vert", shaderDir + "/body_skin.frag", err, std::string("#define BODY_FAST\n") + cc::rendering::skinScatterDefines())) {
        err = "body_skin (BODY_FAST): " + err;
        return false;
    }
    garmentShader_ = std::make_unique<Shader>();
    if (!garmentShader_->loadFromFiles(shaderDir + "/garment.vert", shaderDir + "/garment.frag", err)) { err = "garment: " + err; return false; }
    garmentSpecial_ = std::make_unique<Shader>();
    if (!garmentSpecial_->loadFromFiles(shaderDir + "/garment.vert", shaderDir + "/garment.frag", err, "#define FABRIC_SPECIAL\n")) { err = "garment (FABRIC_SPECIAL): " + err; return false; }
    floorShader_ = std::make_unique<Shader>();
    if (!floorShader_->loadFromFiles(shaderDir + "/studio_floor.vert", shaderDir + "/studio_floor.frag", err)) { err = "studio_floor: " + err; return false; }
    nailShader_ = std::make_unique<Shader>();
    if (!nailShader_->loadFromFiles(shaderDir + "/nail.vert", shaderDir + "/nail.frag", err)) { err = "nail: " + err; return false; }
    limbRig_.init(smpl_.v_template, smpl_.faces, smpl_.joints);

    // skin textures (disk-cached: the sphere LUT and relief map take seconds to integrate)
    std::string cdir = cacheDir.empty() ? std::string() : cacheDir + "/body";
    if (!cdir.empty()) fs::create_directories(cdir);
    const int lw = 256, lh = 128;
    const uint64_t lutKey = zdskin::preintegratedLutKey(lw, lh);
    texLut_ = makeTexRGBA16F(lw, lh, zdskin::cachedBlob<float>(cdir, "preintegrated_lut", lutKey, [&] { return zdskin::buildPreintegratedLUTSphere(lw, lh); }));
    texDetail_ = makeTexRGBA8(1024, zdskin::cachedBlob<uint8_t>(cdir, "micro_relief", zdskin::fnv1a("micro-relief v2|1024|24mm|seed7"),
                                                                [] { return zdskin::buildMicroReliefNormalMap(1024, 24.0f, 7u); }));
    texPigment_ = makeTexRGBA8(512, zdskin::cachedBlob<uint8_t>(cdir, "pigment_p14", zdskin::fnv1a("pigment p14 veins+naevi|512|seed11"),
                                                                [] { return zdskin::buildPigmentMap(512, 11u); }));
    texHairPatch_ = makeTexRGBA8(256, zdskin::cachedBlob<uint8_t>(cdir, "body_hair_patch", zdskin::fnv1a("body_hair_patch v1|256|seed42"),
                                                                  [] { return zdskin::buildBodyHairPatchAtlas(256, 42u); }));

    subdiv_.build(kV, smpl_.faces);
    buildRegionMasks();   // Phase 20
    if (!proportions_.load(cc::assets::resolve("body/proportions.bin").string(), kV, kJ, smpl_.joint_reg)) status += " | body proportions unavailable (tools/body_proportions.py)";

    // measurement Jacobian at beta = 0 (central differences; measurements are smooth in beta)
    {
        std::vector<float> v, J;
        float b[10] = {0};
        shapeFromBetas(smpl_, b, v, J);
        measAtZero_ = measureShape(v, J);
        for (int k = 0; k < 10; ++k) {
            float bp[10] = {0}, bm[10] = {0};
            bp[k] = 1.0f; bm[k] = -1.0f;
            shapeFromBetas(smpl_, bp, v, J);
            auto mp = measureShape(v, J);
            shapeFromBetas(smpl_, bm, v, J);
            auto mm = measureShape(v, J);
            for (int m = 0; m < kMeasCount; ++m) measJac_[size_t(m)][size_t(k)] = 0.5f * (mp[size_t(m)] - mm[size_t(m)]);
        }
        float zero[10] = {0};
        smpl_.setBetas(zero);
        headAlignTemplate_ = glm::vec3(0.0f, 0.424f, 0.064f);   // FLAME (studio head) -> SMPL template: crown, chin and neck columns
        headAlignTemplate_ -= glm::vec3(smpl_.joints[15 * 3], smpl_.joints[15 * 3 + 1], smpl_.joints[15 * 3 + 2]);   // stored rel. J15
    }
    shape = BodyShapeParams{};
    for (int m = 0; m < kMeasCount; ++m) { shape.target[size_t(m)] = measAtZero_[size_t(m)]; shape.lock[size_t(m)] = true; }
    pose = posePreset(2);   // relaxed stand
    limbs = restingLimbs();

    glGenVertexArrays(1, &vao_);
    glGenBuffers(1, &vboStatic_);
    glGenBuffers(1, &vboDyn_);
    glGenBuffers(1, &ibo_);
    glGenVertexArrays(1, &floorVao_);
    glGenBuffers(1, &floorVbo_);

    // Default studio outfit: real 3D draped tee + jeans + shoes (no painted-on skin-tight apparel).
    {
        const std::string gdir = (std::filesystem::path(assetDir) / ".." / "garments").lexically_normal().string();
        loadGarments(gdir);
        for (auto& g : garments_) {
            if (!g.procedural) g.visible = (g.name == "tee" || g.name == "jeans" || g.name == "shoes");
            if (g.visible && !g.procedural && g.name != "briefs") g.dynamic = true;
        }
        clothDynamics = true;
        clothPlaying = true;
    }
    buildProceduralAccessories();
    for (auto& g : garments_) {
        if (g.name == "shoes") g.visible = true;
    }
    shapeDirty_ = poseDirty_ = true;
    ready_ = true;
    rebuildShapeDependent();
    poseNow();
    for (int st = 0; st < 16; ++st) stepCloth(1.0 / 60.0);
    lastShapeMs = msSince(t0);
    if (status.empty()) status = "Full body ready";
    return true;
}

std::array<float, kMeasCount> BodySystem::measureShape(const std::vector<float>& v, const std::vector<float>& J) const {
    std::array<float, kMeasCount> m{};
    float ymin = 1e9f, ymax = -1e9f;
    for (int i = 0; i < kV; ++i) { ymin = std::min(ymin, v[size_t(i) * 3 + 1]); ymax = std::max(ymax, v[size_t(i) * 3 + 1]); }
    auto jp = [&](int j) { return glm::vec3(J[size_t(j) * 3], J[size_t(j) * 3 + 1], J[size_t(j) * 3 + 2]); };
    double vol = 0.0;
    const auto& f = smpl_.faces;
    for (size_t t = 0; t < f.size(); t += 3) {
        glm::dvec3 a(v[f[t] * 3], v[f[t] * 3 + 1], v[f[t] * 3 + 2]);
        glm::dvec3 b(v[f[t + 1] * 3], v[f[t + 1] * 3 + 1], v[f[t + 1] * 3 + 2]);
        glm::dvec3 c(v[f[t + 2] * 3], v[f[t + 2] * 3 + 1], v[f[t + 2] * 3 + 2]);
        vol += glm::dot(a, glm::cross(b, c)) / 6.0;
    }
    m[kMeasHeight] = (ymax - ymin) * 100.0f;
    m[kMeasWeight] = float(std::abs(vol) * 985.0);
    m[kMeasShoulder] = glm::length(jp(16) - jp(17)) * 100.0f;
    const float yChest = jp(9).y + 0.25f * (jp(12).y - jp(9).y);
    m[kMeasChest] = sliceGirth(v, f, yChest, 0.30f) * 100.0f;
    m[kMeasWaist] = sliceGirth(v, f, jp(6).y - 0.03f, 0.30f) * 100.0f;
    m[kMeasHips] = sliceGirth(v, f, jp(0).y - 0.07f, 0.35f) * 100.0f;
    m[kMeasArm] = (glm::length(jp(16) - jp(18)) + glm::length(jp(18) - jp(20))) * 100.0f;
    m[kMeasLeg] = (glm::length(jp(1) - jp(4)) + glm::length(jp(4) - jp(7))) * 100.0f;
    return m;
}

void BodySystem::setBetas(const float* b10) {
    std::memcpy(shape.betas, b10, sizeof(shape.betas));
    shapeDirty_ = true;
}

void BodySystem::resetShapeTargetsToMeasured() {
    for (int m = 0; m < kMeasCount; ++m) shape.target[size_t(m)] = measured_[size_t(m)];
}

void BodySystem::solveShapeFromTargets(bool accurate) {
    if (!ready_) return;
    auto t0 = Clock::now();
    float b[10];
    std::memcpy(b, shape.betas, sizeof(b));
    const double lambda = 0.02;
    std::vector<float> v, J;
    auto jac = measJac_;
    for (int it = 0; it < (accurate ? 6 : 3); ++it) {
        shapeFromBetas(smpl_, b, v, J);
        proportions_.apply(shape.proportion, v, J);
        auto cur = measureShape(v, J);
        if (accurate) {   // re-linearise around the current shape (girths are only locally linear in beta)
            for (int k = 0; k < 10; ++k) {
                float bp[10], bm[10];
                std::memcpy(bp, b, sizeof(bp));
                std::memcpy(bm, b, sizeof(bm));
                bp[k] += 0.25f; bm[k] -= 0.25f;
                std::vector<float> v2, J2;
                shapeFromBetas(smpl_, bp, v2, J2);
                proportions_.apply(shape.proportion, v2, J2);
                auto mp = measureShape(v2, J2);
                shapeFromBetas(smpl_, bm, v2, J2);
                proportions_.apply(shape.proportion, v2, J2);
                auto mm = measureShape(v2, J2);
                for (int m = 0; m < kMeasCount; ++m) jac[size_t(m)][size_t(k)] = (mp[size_t(m)] - mm[size_t(m)]) / 0.5f;
            }
        }
        std::vector<double> A(100, 0.0), rhs(10, 0.0);
        for (int m = 0; m < kMeasCount; ++m) {
            if (!shape.lock[size_t(m)]) continue;
            const double s = 1.0 / (double(kMeasScale[m]) * kMeasScale[m]);
            const double r = double(shape.target[size_t(m)] - cur[size_t(m)]);
            for (int i = 0; i < 10; ++i) {
                rhs[size_t(i)] += s * jac[size_t(m)][size_t(i)] * r;
                for (int k = 0; k < 10; ++k) A[size_t(i) * 10 + k] += s * jac[size_t(m)][size_t(i)] * jac[size_t(m)][size_t(k)];
            }
        }
        for (int i = 0; i < 10; ++i) { A[size_t(i) * 10 + i] += lambda; rhs[size_t(i)] -= lambda * b[i]; }
        if (!solveLinear(A, rhs, 10)) break;
        double step = 0.0;
        for (int i = 0; i < 10; ++i) { b[i] = std::clamp(b[i] + float(rhs[size_t(i)]), -4.0f, 4.0f); step += rhs[size_t(i)] * rhs[size_t(i)]; }
        if (step < 1e-6) break;
    }
    std::memcpy(shape.betas, b, sizeof(b));
    shapeDirty_ = true;
    lastShapeMs = msSince(t0);
}

const std::vector<std::string>& BodySystem::bodyPresetNames() {
    static const std::vector<std::string> n = {"Neutral", "Average Female", "Average Male", "Slim", "Athletic",
                                               "Muscular",     "Curvy",          "Heavy",        "Petite", "Tall"};
    return n;
}

void BodySystem::applyBodyPreset(int idx) {
    if (!ready_) return;
    for (float& p : shape.proportion) p = 0.0f;
    if (idx <= 0) {
        float z[10] = {0};
        setBetas(z);
        for (int m = 0; m < kMeasCount; ++m) { shape.target[size_t(m)] = measAtZero_[size_t(m)]; shape.lock[size_t(m)] = true; }
        return;
    }
    //                     height weight chest waist hips  shoulder-mult
    static const float P[][6] = {{163, 62, 90, 74, 99, 0.94f},  {176, 80, 100, 88, 99, 1.06f}, {172, 58, 84, 68, 88, 1.00f},
                                 {178, 76, 102, 78, 96, 1.07f}, {180, 90, 112, 84, 100, 1.10f}, {165, 72, 100, 76, 110, 0.95f},
                                 {172, 105, 118, 112, 118, 1.02f}, {152, 47, 80, 64, 86, 0.93f}, {192, 88, 104, 88, 102, 1.04f}};
    const int n = int(sizeof(P) / sizeof(P[0]));
    const float* p = P[std::min(idx - 1, n - 1)];
    const float hr = p[0] / measAtZero_[kMeasHeight];
    shape.target[kMeasHeight] = p[0];
    shape.target[kMeasWeight] = p[1];
    shape.target[kMeasChest] = p[2];
    shape.target[kMeasWaist] = p[3];
    shape.target[kMeasHips] = p[4];
    shape.target[kMeasShoulder] = measAtZero_[kMeasShoulder] * hr * p[5];
    shape.target[kMeasArm] = measAtZero_[kMeasArm] * hr;
    shape.target[kMeasLeg] = measAtZero_[kMeasLeg] * hr;
    for (auto& l : shape.lock) l = true;
    float z[10] = {0};
    std::memcpy(shape.betas, z, sizeof(z));
    solveShapeFromTargets(true);
}

void BodySystem::shapedRestVertices(std::vector<float>& out) const {
    out = smpl_.v_shaped;
}

bool BodySystem::reloadMotionGraphPreset(const std::string& presetName, std::string& err) {
    err.clear();
    std::string lp = presetName;
    for (char& c : lp) c = char(std::tolower(static_cast<unsigned char>(c)));
    if (lp.find("mediapipe") != std::string::npos || lp.find("cluster") != std::string::npos) {
        if (!assetDir_.empty()) {
            return motionGraph.loadGraph(assetDir_ + "/motion_dance_mp_graph.json", err);
        }
        err = "asset directory unset";
        return false;
    }
    motionGraph.loadPreset(presetName);
    poseDirty_ = true;
    return motionGraph.loaded();
}

int BodySystem::bakeMotionGraphToTimeline(Timeline& tl, double seconds, int stepFrames, int* outKeysWritten) {
    if (!motionGraph.loaded()) return -1;
    MotionGraphPlayer sim = motionGraph;
    sim.playing = true;
    const float fps = sim.fps() > 1.0f ? sim.fps() : 30.0f;
    stepFrames = std::max(1, stepFrames);
    const double dur = std::max(0.2, seconds);
    const double dt = double(stepFrames) / double(fps);
    tl.duration = std::max(tl.duration, float(dur));
    static const char* kAx[3] = {"x", "y", "z"};
    glm::mat3 R[kJ];
    glm::vec3 rootOff(0.0f);
    int keysWritten = 0;
    const int nSteps = std::max(2, int(std::ceil(dur / dt)) + 1);
    for (int s = 0; s < nSteps; ++s) {
        const float t = std::min(float(dur), float(s * dt));
        sim.sample(R, rootOff);
        for (int j = 0; j < 22; ++j) {
            const glm::vec3 deg = matToEulerDeg(R[j]);
            for (int a = 0; a < 3; ++a) {
                char id[32];
                std::snprintf(id, sizeof(id), "body.j%d.%s", j, kAx[a]);
                tl.getOrAdd(id).setKey(t, deg[a], KeyInterp::Linear, 0.005f);
                ++keysWritten;
            }
        }
        tl.getOrAdd("body.root.y").setKey(t, rootOff.y, KeyInterp::Linear, 0.005f);
        ++keysWritten;
        if (t >= float(dur) - 1e-4f) break;
        sim.update(dt);
    }
    if (outKeysWritten) *outKeysWritten = keysWritten;
    const std::string cname = "MotionGraph_" + std::to_string(tl.clips.size() + 1);
    int ci = tl.pushDownAction(cname);
    useMotionGraph = false;
    poseDirty_ = true;
    return ci;
}

// nobody holds the fingers straight out while standing
static HandFootState restingLimbs() {
    HandFootState s;
    for (const LimbPosePreset& p : handPoses()) if (std::string(p.id) == "relaxed") s.fingers = {p.pose, p.pose};
    for (auto& h : s.hand) {
        h.tipTaper = 0.22f;
        h.knuckleMm = 1.1f;
        h.jointMm = 0.55f;
        h.knuckleCrease = 0.78f;
        h.knuckleTone = 0.46f;
        h.knuckleSheen = 0.45f;
        h.tendons = 0.62f;
        h.veins = 0.45f;
    }
    for (auto& f : s.foot) {
        f.toeTaper = 0.28f;
        f.archMm = 2.4f;
        f.instepMm = 1.4f;
        f.ankleMm = 1.8f;
        f.knuckleCrease = 0.72f;
        f.knuckleTone = 0.44f;
        f.tendons = 0.65f;
        f.veins = 0.42f;
    }
    const LimbPose tp{{DigitPose{0.04f, -1.5f}, DigitPose{0.09f, 0.0f}, DigitPose{0.11f, -2.5f}, DigitPose{0.13f, -3.5f}, DigitPose{0.15f, -4.5f}}};
    s.toes = {tp, tp};
    return s;
}

void BodySystem::rebuildShapeDependent() {
    auto t0 = Clock::now();
    smpl_.setBetas(shape.betas);
    proportions_.apply(shape.proportion, smpl_.v_shaped, smpl_.joints);   // these do move the skeleton
    applyRegionMorphs(smpl_.v_shaped);   // after the joints, so the skeleton is not moved by regional morphs
    limbRig_.applyShape(smpl_.v_shaped, smpl_.joints, limbs);
    limbRig_.locate(smpl_.v_shaped, smpl_.joints);
    const auto& vs = smpl_.v_shaped;
    measured_ = measureShape(vs, smpl_.joints);
    const glm::vec3 J15(smpl_.joints[15 * 3], smpl_.joints[15 * 3 + 1], smpl_.joints[15 * 3 + 2]);
    headAlign_ = J15 + headAlignTemplate_;
    restMinY_ = 1e9f;
    for (int i = 0; i < kV; ++i) restMinY_ = std::min(restMinY_, vs[size_t(i) * 3 + 1]);

    zdskin::computeVertexNormals(vs, smpl_.faces, restNrmBase_);
    curvBase_ = zdskin::vertexMeanCurvature(vs, restNrmBase_, smpl_.faces);
    if (interactiveShapeDrag && aoBase_.size() == size_t(kV)) {
        aoStale_ = true;   // keep the previous bake while a slider is dragged (48-ray BVH bake ~40 ms)
    } else {
        aoBase_ = zdskin::vertexAmbientOcclusion(vs, restNrmBase_, smpl_.faces, 48, 0.25f, 3u);
        aoStale_ = false;
    }
    chromBase_ = zdskin::vertexRegionWeights(smpl_);
    // region mask for hair/apparel/muscle shading: x arm, y leg, z chest+abdomen (front), w back+shoulders
    regionBase_.assign(size_t(kV) * 4, 0.0f);
    const float spineY = smpl_.joints[3 * 3 + 1];
    for (int i = 0; i < kV; ++i) {
        const float* w = &smpl_.weights[size_t(i) * kJ];
        float arm = std::min(1.0f, 0.5f * (w[16] + w[17]) + (w[18] + w[19]) + 0.8f * (w[20] + w[21]) + 0.3f * (w[22] + w[23]));
        float leg = std::min(1.0f, 0.6f * (w[1] + w[2]) + (w[4] + w[5]) + (w[7] + w[8]) + 0.3f * (w[10] + w[11]));
        float torso = std::min(1.0f, w[3] + w[6] + w[9] + 0.5f * (w[13] + w[14]) + 0.3f * w[0]);
        float nz = restNrmBase_[size_t(i) * 3 + 2];
        float front = smooth01(-0.2f, 0.3f, nz) * (vs[size_t(i) * 3 + 1] > spineY ? 1.0f : 0.5f);
        float back = smooth01(0.2f, -0.3f, nz);
        regionBase_[size_t(i) * 4 + 0] = arm;
        regionBase_[size_t(i) * 4 + 1] = leg;
        regionBase_[size_t(i) * 4 + 2] = torso * front;
        regionBase_[size_t(i) * 4 + 3] = std::min(1.0f, torso * back + 0.6f * (w[13] + w[14]) * back);
    }

    // static per-vertex stream (subdivided or base): rest pos, rest nrm, attr (AO, curvature 1/mm, ln blood, ln melanin), region
    std::vector<float> attr(size_t(kV) * 4);
    for (int i = 0; i < kV; ++i) {
        attr[size_t(i) * 4 + 0] = aoBase_[size_t(i)];
        attr[size_t(i) * 4 + 1] = std::max(curvBase_[size_t(i)], 0.0f) / 1000.0f;
        attr[size_t(i) * 4 + 2] = chromBase_[size_t(i) * 2];
        attr[size_t(i) * 4 + 3] = chromBase_[size_t(i) * 2 + 1];
    }
    std::vector<float> rest = vs, rnrm = restNrmBase_, reg = regionBase_;
    dispFaces_.clear();
    if (subdivide) {
        rest = subdiv_.apply(vs, 3, true);
        attr = subdiv_.apply(attr, 4, false);
        reg = subdiv_.apply(regionBase_, 4, false);
        for (uint16_t i : subdiv_.faces_out) dispFaces_.push_back(i);
        std::vector<uint16_t> f16(subdiv_.faces_out);
        zdskin::computeVertexNormals(rest, f16, rnrm);
    } else {
        for (uint16_t i : smpl_.faces) dispFaces_.push_back(i);
    }
    restSub_ = rest;
    rebuildNails(rest);
    restNrmSub_ = rnrm;
    displayVerts_ = rest.size() / 3;
    std::vector<float> sb(displayVerts_ * 14);
    for (size_t i = 0; i < displayVerts_; ++i) {
        float* o = &sb[i * 14];
        for (int k = 0; k < 3; ++k) { o[k] = rest[i * 3 + size_t(k)]; o[3 + k] = rnrm[i * 3 + size_t(k)]; }
        for (int k = 0; k < 4; ++k) { o[6 + k] = attr[i * 4 + size_t(k)]; o[10 + k] = reg[i * 4 + size_t(k)]; }
    }
    glBindVertexArray(vao_);
    glBindBuffer(GL_ARRAY_BUFFER, vboStatic_);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(sb.size() * sizeof(float)), sb.data(), GL_STATIC_DRAW);
    const GLsizei ss = 14 * sizeof(float);
    glEnableVertexAttribArray(2); glVertexAttribPointer(2, 3, GL_FLOAT, GL_FALSE, ss, reinterpret_cast<void*>(0));
    glEnableVertexAttribArray(3); glVertexAttribPointer(3, 3, GL_FLOAT, GL_FALSE, ss, reinterpret_cast<void*>(3 * sizeof(float)));
    glEnableVertexAttribArray(7); glVertexAttribPointer(7, 4, GL_FLOAT, GL_FALSE, ss, reinterpret_cast<void*>(6 * sizeof(float)));
    glEnableVertexAttribArray(9); glVertexAttribPointer(9, 4, GL_FLOAT, GL_FALSE, ss, reinterpret_cast<void*>(10 * sizeof(float)));
    glBindBuffer(GL_ARRAY_BUFFER, vboDyn_);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(displayVerts_ * 16 * sizeof(float)), nullptr, GL_DYNAMIC_DRAW);
    const GLsizei ds = 16 * sizeof(float);
    glEnableVertexAttribArray(0); glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, ds, reinterpret_cast<void*>(0));
    glEnableVertexAttribArray(1); glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, ds, reinterpret_cast<void*>(3 * sizeof(float)));
    glEnableVertexAttribArray(4); glVertexAttribPointer(4, 3, GL_FLOAT, GL_FALSE, ds, reinterpret_cast<void*>(6 * sizeof(float)));
    glEnableVertexAttribArray(5); glVertexAttribPointer(5, 3, GL_FLOAT, GL_FALSE, ds, reinterpret_cast<void*>(9 * sizeof(float)));
    glEnableVertexAttribArray(6); glVertexAttribPointer(6, 3, GL_FLOAT, GL_FALSE, ds, reinterpret_cast<void*>(12 * sizeof(float)));
    glEnableVertexAttribArray(8); glVertexAttribPointer(8, 1, GL_FLOAT, GL_FALSE, ds, reinterpret_cast<void*>(15 * sizeof(float)));
    glBindVertexArray(0);

    shapeDirty_ = false;
    weldDirty_ = true;      // attachments refer to the display mesh and the alignment
    weld_.key = 0;
    poseDirty_ = true;
    rebuildIndexBuffer();
    rebuildCapsuleRadii();
    rebuildBodyCollider();
    wearables().syncBody(smpl_.v_shaped, smpl_.faces, smpl_.joints, smpl_.weights, smpl_.posedirs);
    if (weightVizJoint_ >= 0) uploadWeightViz();
    lastShapeMs = msSince(t0);
}

// Per body vertex, 0..1: how far inside the outline of close-fitting cloth it lies. Skin near a hem, under loose cloth and
// on the neck (joined to the head) stays 0. Empty when nothing is worn.
static std::vector<float> skinUnderCloth(const std::vector<BodyGarment>& garments, const std::vector<uint16_t>& faces, const std::vector<float>& weights) {
    std::vector<float> m;
    for (const BodyGarment& g : garments) {
        if (!g.visible || g.procedural) continue;
        if (m.empty()) m.assign(size_t(kV), 0.0f);
        for (size_t i = 0; i < g.anchorTri.size(); ++i)
            for (int a = 0; a < BodyGarment::kAnchors; ++a)
                if (g.anchorLocal[i][size_t(a)].z < 0.03f)
                    for (int k = 0; k < 3; ++k) m[faces[size_t(g.anchorTri[i][size_t(a)]) * 3 + size_t(k)]] = 1.0f;
    }
    if (m.empty()) return m;
    std::vector<float> n;
    for (int pass = 0; pass < 4; ++pass) {   // close gaps between cloth vertices, then step back from the hem
        n = m;
        for (size_t t = 0; t + 2 < faces.size(); t += 3) {
            const uint32_t a = faces[t], b = faces[t + 1], c = faces[t + 2];
            const float e = pass == 0 ? std::max({m[a], m[b], m[c]}) : std::min({m[a], m[b], m[c]});
            for (uint32_t v : {a, b, c}) n[v] = pass == 0 ? std::max(n[v], e) : std::min(n[v], e);
        }
        m.swap(n);
    }
    std::vector<float> cnt(size_t(kV), 0.0f);
    n.assign(size_t(kV), 0.0f);
    for (size_t t = 0; t + 2 < faces.size(); t += 3) {   // a soft edge, inside the stepped-back area only
        const float e = (m[faces[t]] + m[faces[t + 1]] + m[faces[t + 2]]) / 3.0f;
        for (int k = 0; k < 3; ++k) { n[faces[t + size_t(k)]] += e; cnt[faces[t + size_t(k)]] += 1.0f; }
    }
    for (int v = 0; v < kV; ++v) {
        const bool neck = weights[size_t(v) * kJ + 12] + weights[size_t(v) * kJ + 15] > 0.02f;
        m[size_t(v)] = neck ? 0.0f : m[size_t(v)] * n[size_t(v)] / std::max(1.0f, cnt[size_t(v)]);
    }
    return m;
}

void BodySystem::torsoSurface(std::vector<glm::vec3>& skin, std::vector<glm::vec3>& cloth) const {
    skin.clear();
    cloth.clear();
    if (!ready_ || posed_.pos.size() != size_t(kV) * 3) return;
    auto at = [&](uint32_t v) { return glm::vec3(posed_.pos[size_t(v) * 3], posed_.pos[size_t(v) * 3 + 1], posed_.pos[size_t(v) * 3 + 2]) - headAlign_; };
    auto trunk = [&](uint32_t v) {   // spine, collar bones, neck: the arms (from joint 16) and the head stay out
        const float* w = &smpl_.weights[size_t(v) * kJ];
        return w[3] + w[6] + w[9] + w[12] + w[13] + w[14] > 0.6f;
    };
    for (size_t t = 0; t + 2 < smpl_.faces.size(); t += 3) {
        const uint32_t a = smpl_.faces[t], b = smpl_.faces[t + 1], c = smpl_.faces[t + 2];
        if (!trunk(a) || !trunk(b) || !trunk(c)) continue;
        const glm::vec3 A = at(a), B = at(b), C = at(c);
        for (const glm::vec3& p : {A, B, C, 0.5f * (A + B), 0.5f * (B + C), 0.5f * (C + A), (A + B + C) / 3.0f}) skin.push_back(p);
    }
    for (const BodyGarment& g : garments_) {
        if (!g.visible || g.procedural) continue;
        cloth.insert(cloth.end(), g.pos.begin(), g.pos.end());
        for (size_t t = 0; t + 2 < g.idx.size(); t += 3)
            if (g.idx[t] < g.pos.size() && g.idx[t + 1] < g.pos.size() && g.idx[t + 2] < g.pos.size())
                cloth.push_back((g.pos[g.idx[t]] + g.pos[g.idx[t + 1]] + g.pos[g.idx[t + 2]]) / 3.0f);
    }
}

void BodySystem::rebuildBodyCollider() {
    clo3d::GarmentMesh mesh;
    mesh.vertices.resize(size_t(kV));
    const auto& vs = smpl_.v_shaped;
    for (int i = 0; i < kV; ++i) {
        mesh.vertices[size_t(i)] = clo3d::Vec3(vs[size_t(i) * 3] - headAlign_.x,
                                               vs[size_t(i) * 3 + 1] - headAlign_.y,
                                               vs[size_t(i) * 3 + 2] - headAlign_.z);
    }
    mesh.indices.assign(smpl_.faces.begin(), smpl_.faces.end());
    auto bc = std::make_shared<clo3d::DeformableBodyCollider>();
    if (!bc->build(mesh)) return;
    const auto& src = bc->sourceVertices();
    std::vector<int8_t> part(src.size(), 0);
    std::vector<char> junction(src.size(), 0);
    std::vector<int8_t> region(src.size(), 0);
    for (size_t i = 0; i < src.size(); ++i) {
        const uint32_t v = src[i];
        int bestJ = 0;
        float bestW = -1.0f;
        for (int j = 0; j < kJ; ++j) {
            const float w = smpl_.weights[size_t(v) * kJ + size_t(j)];
            if (w > bestW) { bestW = w; bestJ = j; }
        }
        region[i] = static_cast<int8_t>(bestJ);
        part[i] = clo3d::bodyPartOfJoint(bestJ);
        float foreign = 0.0f;
        for (int j = 0; j < kJ; ++j) {
            const float w = smpl_.weights[size_t(v) * kJ + size_t(j)];
            if (w <= 0.005f) continue;
            const int8_t p = clo3d::bodyPartOfJoint(j);
            if (part[i] != 0 && p != 0 && p != part[i]) foreign += w;
        }
        junction[i] = foreign > 0.02f ? 1 : 0;
    }
    bc->configureOverlapParts(part, junction);
    bc->setVertexRegions(region);
    bc->setExteriorHull(true);
    bc->setSubstepFrictionReference(true);
    bc->enableArmSideQueries(0.0f);
    bc->setQueryMargin(0.025f);
    bodyCollider_ = std::move(bc);
    bodyColliderFresh_ = true;
}

void BodySystem::rebuildIndexBuffer() {
    // Hide the SMPL head/upper neck under the FLAME head: a display face is hidden when its rest centroid lies above the FLAME neck
    // boundary (per angle around the neck axis) + 4 mm, inside the neck column, and is driven mostly by the neck/head joints.
    const size_t nf = dispFaces_.size() / 3;
    hideFace_.assign(nf, 0);
    const bool haveLoop = !weld_.idx.empty();
    std::vector<float> wHead;
    {
        std::vector<float> w(static_cast<size_t>(kV), 0.0f);
        for (int i = 0; i < kV; ++i) w[size_t(i)] = smpl_.weights[size_t(i) * kJ + 12] + smpl_.weights[size_t(i) * kJ + 15];
        wHead = subdivide ? subdiv_.apply(w, 1, false) : w;
    }
    // boundary height table h(theta) from the captured FLAME loop (SMPL rest frame)
    std::array<float, 36> hb{};
    std::array<int, 36> hc{};
    glm::vec2 axis(0.0f, headAlign_.z - 0.0806f);   // FLAME neck loop centroid z (-0.081) mapped to SMPL
    if (haveLoop && !neckLoopSmpl_.empty()) {
        glm::vec2 c(0.0f);
        for (const auto& p : neckLoopSmpl_) c += glm::vec2(p.x, p.z);
        axis = c / float(neckLoopSmpl_.size());
        for (const auto& p : neckLoopSmpl_) {
            float th = std::atan2(p.x - axis.x, p.z - axis.y);
            int bin = std::clamp(int((th + 3.14159265f) / (2.0f * 3.14159265f) * 36.0f), 0, 35);
            hb[size_t(bin)] += p.y; hc[size_t(bin)]++;
        }
        for (int b = 0; b < 36; ++b) if (hc[size_t(b)]) hb[size_t(b)] /= float(hc[size_t(b)]);
        for (int b = 0; b < 36; ++b) {
            if (hc[size_t(b)]) continue;
            int l = b, r = b, dl = 0, dr = 0;
            while (!hc[size_t(l)] && dl < 36) { l = (l + 35) % 36; ++dl; }
            while (!hc[size_t(r)] && dr < 36) { r = (r + 1) % 36; ++dr; }
            hb[size_t(b)] = (hb[size_t(l)] * float(dr) + hb[size_t(r)] * float(dl)) / float(std::max(1, dl + dr));
        }
    }
    std::vector<uint16_t> idx;
    idx.reserve(dispFaces_.size());
    for (size_t t = 0; t < nf; ++t) {
        uint32_t a = dispFaces_[t * 3], b = dispFaces_[t * 3 + 1], c = dispFaces_[t * 3 + 2];
        glm::vec3 ctr(0.0f);
        for (uint32_t v : {a, b, c}) ctr += glm::vec3(restSub_[v * 3], restSub_[v * 3 + 1], restSub_[v * 3 + 2]);
        ctr /= 3.0f;
        float wh = (wHead[a] + wHead[b] + wHead[c]) / 3.0f;
        bool hide = false;
        if (haveLoop && wh > 0.25f) {
            float th = std::atan2(ctr.x - axis.x, ctr.z - axis.y);
            float fb = (th + 3.14159265f) / (2.0f * 3.14159265f) * 36.0f - 0.5f;
            int b0 = (int(std::floor(fb)) + 36) % 36, b1 = (b0 + 1) % 36;
            float fr = fb - std::floor(fb);
            float h = hb[size_t(b0)] * (1.0f - fr) + hb[size_t(b1)] * fr;
            // the 14 cm neck column only guards the shoulders near the boundary. The SMPL face (nose, philtrum, lips)
            // lies at the column's edge and poked through the FLAME upper lip in face close-ups (inherited since P14b), so
            // anything clearly above the boundary is hidden whatever its radius.
            const bool inColumn = std::hypot(ctr.x - axis.x, ctr.z - axis.y) < 0.14f;
            hide = (inColumn && ctr.y > h + 0.004f) || ctr.y > h + 0.03f;
        }
        hideFace_[t] = hide ? 1 : 0;
        if (!hide) { idx.push_back(uint16_t(a)); idx.push_back(uint16_t(b)); idx.push_back(uint16_t(c)); }
    }
    indexCount_ = idx.size();
    idxCpu_ = idx;
    glBindVertexArray(vao_);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ibo_);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, GLsizeiptr(idx.size() * sizeof(uint16_t)), idx.data(), GL_STATIC_DRAW);
    glBindVertexArray(0);
}

void BodySystem::computeLocalRotations(glm::mat3 R[kJ], glm::vec3& rootOffset) const {
    rootOffset = pose.rootOffset;
    const bool anyMotion = (useMotionGraph && motionGraph.loaded()) || motion.active();
    if (useMotionGraph && motionGraph.loaded()) {
        glm::vec3 mo;
        motionGraph.sample(R, mo);
        rootOffset += mo;
        if (layerPoseOnMotion)
            for (int j = 0; j < kJ; ++j) R[j] = R[j] * eulerDegToMat(pose.e[j]);
    } else if (motion.active()) {
        glm::vec3 mo;
        motion.sample(R, mo);
        rootOffset += mo;
        if (layerPoseOnMotion)
            for (int j = 0; j < kJ; ++j) R[j] = R[j] * eulerDegToMat(pose.e[j]);
    } else {
        for (int j = 0; j < kJ; ++j) R[j] = eulerDegToMat(pose.e[j]);
    }
    const MotionAdjustments& adj = motionGraph.adjustments();
    if (anyMotion) {
        if (adj.mirror) mirrorRotations(R);
        if (std::abs(adj.intensityScale - 1.0f) > 1e-4f) {
            const float isc = std::clamp(adj.intensityScale, 0.0f, 2.0f);
            for (int j = 1; j < kJ; ++j) R[j] = slerpMat(glm::mat3(1.0f), R[j], isc);
        }
        if (std::abs(adj.armEnergy - 1.0f) > 1e-4f) {
            const float ae = std::clamp(adj.armEnergy, 0.0f, 2.0f);
            for (int j : {13, 14, 16, 17, 18, 19, 20, 21, 22, 23}) R[j] = slerpMat(glm::mat3(1.0f), R[j], ae);
        }
        if (std::abs(adj.spineLeanDeg) > 1e-4f) {
            R[3] = R[3] * rotX(0.35f * adj.spineLeanDeg);
            R[6] = R[6] * rotX(0.35f * adj.spineLeanDeg);
            R[9] = R[9] * rotX(0.30f * adj.spineLeanDeg);
        }
        if (adj.headStabilize > 1e-3f) {
            // Vestibulocollic head stabilization: gently damp pitch & roll tilt relative to horizon during active motion
            const glm::mat3 G_head = R[0] * R[3] * R[6] * R[9] * R[12] * R[15];
            glm::vec3 fwd = G_head * glm::vec3(0.0f, 0.0f, 1.0f);
            glm::vec3 fwdXZ(fwd.x, 0.0f, fwd.z);
            if (glm::length(fwdXZ) > 1e-3f) {
                fwdXZ = glm::normalize(fwdXZ);
                const glm::vec3 up(0.0f, 1.0f, 0.0f);
                const glm::vec3 left = glm::normalize(glm::cross(up, fwdXZ));
                const glm::mat3 G_level(left, up, fwdXZ);
                const glm::vec3 dEul = glm::clamp(matToEulerDeg(glm::transpose(G_head) * G_level),
                                                  glm::vec3(-28.0f, -24.0f, -22.0f), glm::vec3(28.0f, 24.0f, 22.0f));
                const float hs = std::clamp(adj.headStabilize, 0.0f, 1.0f);
                R[12] = R[12] * eulerDegToMat(dEul * (0.4f * hs));
                R[15] = R[15] * eulerDegToMat(dEul * (0.6f * hs));
            }
        }
    }
    for (int j = 0; j < kJ; ++j) {
        if (std::abs(adj.jointOffsetDeg[j].x) > 1e-4f || std::abs(adj.jointOffsetDeg[j].y) > 1e-4f ||
            std::abs(adj.jointOffsetDeg[j].z) > 1e-4f) {
            R[j] = R[j] * eulerDegToMat(adj.jointOffsetDeg[j]);
        }
    }
    if (headYawDeg != 0.0f || headPitchDeg != 0.0f || headRollDeg != 0.0f) {   // HD face control drives the cervical spine (40 % neck, 60 % head)
        R[12] = R[12] * rotX(0.4f * headPitchDeg) * rotY(0.4f * headYawDeg) * eulerDegToMat(glm::vec3(0.0f, 0.0f, 0.5f * headRollDeg));
        R[15] = R[15] * rotX(0.6f * headPitchDeg) * rotY(0.6f * headYawDeg) * eulerDegToMat(glm::vec3(0.0f, 0.0f, 0.5f * headRollDeg));
    }
    if (wearables_ && wearables_->hasFootwear()) {
        const auto ov = wearables_->footwearPoseOverlay();
        for (int j : {7, 8, 10, 11}) {
            const float qw = std::abs(ov[size_t(j)].w);
            if (qw < 0.99999f) R[j] = R[j] * glm::mat3_cast(ov[size_t(j)]);
        }
    }
}

void BodySystem::poseNow() {
    CC_PERF_SCOPE("body.pose");
    static const int kPsSkin = cc::perf::stageId("body.pose.skinning");
    static const int kPsDisplay = cc::perf::stageId("body.pose.display_normals");
    static const int kPsUpload = cc::perf::stageId("body.pose.gpu_upload");
    static const int kPsCollider = cc::perf::stageId("body.pose.collider");
    static const int kPsWearables = cc::perf::stageId("body.pose.wearables");
    static const int kPsGarments = cc::perf::stageId("body.pose.garment_binding");
    cc::perf::Lap perfLap;
    auto t0 = Clock::now();
    glm::mat3 R[kJ];
    glm::vec3 motionRoot;
    computeLocalRotations(R, motionRoot);
    const auto& J = smpl_.joints;
    auto jp = [&](int j) { return glm::vec3(J[size_t(j) * 3], J[size_t(j) * 3 + 1], J[size_t(j) * 3 + 2]); };
    for (int j = 0; j < kJ; ++j) {
        int p = smpl_.parents[size_t(j)];
        if (j == 0 || p < 0) { posed_.G[j] = R[j]; posed_.T[j] = jp(0); continue; }
        posed_.G[j] = posed_.G[p] * R[j];
        posed_.T[j] = posed_.T[p] + posed_.G[p] * (jp(j) - jp(p));
    }
    if (skeletonOnly_) { for (int j = 0; j < kJ; ++j) posed_.T[j] += motionRoot; return; }
    // A_j x = G_j (x - J_j) + T_j  ->  M_j = G_j, t_j = T_j - G_j J_j
    glm::vec3 tj[kJ];
    for (int j = 0; j < kJ; ++j) tj[j] = posed_.T[j] - posed_.G[j] * jp(j);

    const std::vector<float>& vs = smpl_.v_shaped;
    std::vector<float> shaped;
    const std::vector<float>* src = &vs;
    if (deformMode == 1) {
        float feat[207];
        for (int j = 1; j < kJ; ++j)
            for (int r = 0; r < 3; ++r)
                for (int c = 0; c < 3; ++c) feat[(j - 1) * 9 + r * 3 + c] = R[j][c][r] - (r == c ? 1.0f : 0.0f);   // row-major (R - I)
        shaped = vs;
        #pragma omp parallel for schedule(static)
        for (int v = 0; v < kV * 3; ++v) {
            float s = 0.0f;
            for (int i = 0; i < 207; ++i) if (feat[i] != 0.0f) s += feat[i] * smpl_.posedirs[size_t(i) * kV * 3 + size_t(v)];
            shaped[size_t(v)] += s;
        }
        src = &shaped;
    }
    HandFootState limbs = this->limbs;
    if (shod()) limbs.toes = {};   // no curled toes through the leather
    const bool bent = limbRig_.posed(limbs);   // fingers and toes bend in the rest frame, the body pose carries them on
    limbRot_.clear();
    if (bent) {
        limbRest_ = *src;
        limbRig_.applyPose(limbRest_, limbs, limbRot_);
        src = &limbRest_;
    }
    posed_.pos.resize(size_t(kV) * 3);
    posed_.rot.resize(size_t(kV) * 9);
    #pragma omp parallel for schedule(static)
    for (int v = 0; v < kV; ++v) {
        glm::mat3 M(0.0f);
        glm::vec3 t(0.0f);
        const float* w = &smpl_.weights[size_t(v) * kJ];
        for (int j = 0; j < kJ; ++j) {
            if (w[j] == 0.0f) continue;
            M += w[j] * posed_.G[j];
            t += w[j] * tj[j];
        }
        const glm::vec3 x((*src)[size_t(v) * 3], (*src)[size_t(v) * 3 + 1], (*src)[size_t(v) * 3 + 2]);
        const glm::vec3 p = M * x + t;
        for (int k = 0; k < 3; ++k) posed_.pos[size_t(v) * 3 + size_t(k)] = p[k];
        for (int r = 0; r < 3; ++r)
            for (int c = 0; c < 3; ++c) posed_.rot[size_t(v) * 9 + size_t(r) * 3 + size_t(c)] = M[c][r];   // row-major rows R0..R2
    }
    if (bent)
        for (size_t k = 0; k < limbRot_.size(); ++k) {
            float* r = &posed_.rot[size_t(limbRig_.touched()[k]) * 9];
            glm::mat3 M;
            for (int a = 0; a < 3; ++a) for (int c = 0; c < 3; ++c) M[c][a] = r[a * 3 + c];
            M = M * limbRot_[k];
            for (int a = 0; a < 3; ++a) for (int c = 0; c < 3; ++c) r[a * 3 + c] = M[c][a];
        }
    zdecnMeanCorrectionMm = 0.0f;
    if (deformMode == 2 && hasNet_) {
        float x[144];
        for (int j = 0; j < kJ; ++j)
            for (int c = 0; c < 2; ++c)
                for (int r = 0; r < 3; ++r) x[j * 6 + c * 3 + r] = R[j][c][r];   // rot6d = first two matrix columns
        // forward pass, output layer parallelised (it holds 97 % of the weights)
        float h0[64], h1[64];
        auto gelu = [](float z) { return 0.5f * z * (1.0f + std::tanh(0.7978845608f * (z + 0.044715f * z * z * z))); };
        for (int i = 0; i < 64; ++i) { float s = net_.b0[size_t(i)]; for (int k = 0; k < 144; ++k) s += net_.W0[size_t(i) * 144 + size_t(k)] * x[k]; h0[i] = gelu(s); }
        for (int i = 0; i < 64; ++i) { float s = net_.b1[size_t(i)]; for (int k = 0; k < 64; ++k) s += net_.W1[size_t(i) * 64 + size_t(k)] * h0[k]; h1[i] = gelu(s); }
        double sum = 0.0;
        #pragma omp parallel for schedule(static) reduction(+ : sum)
        for (int v = 0; v < kV; ++v) {
            float d[3];
            for (int c = 0; c < 3; ++c) {
                const int o = v * 3 + c;
                float s = net_.b2[size_t(o)];
                const float* wr = &net_.W2[size_t(o) * 64];
                for (int k = 0; k < 64; ++k) s += wr[k] * h1[k];
                d[c] = s;
                posed_.pos[size_t(o)] += 1e-3f * s;   // network output is in millimetres
            }
            sum += std::sqrt(double(d[0]) * d[0] + double(d[1]) * d[1] + double(d[2]) * d[2]);
        }
        zdecnMeanCorrectionMm = float(sum / kV);
    }
    // ground lock: the lowest posed point rests on the rest-pose sole plane; motion root offsets (jumps) ride on top
    rootOffset_ = motionRoot;
    if (groundLock) {
        float minY = 1e9f;
        for (int v = 0; v < kV; ++v) minY = std::min(minY, posed_.pos[size_t(v) * 3 + 1]);
        rootOffset_.y += restMinY_ - minY;
        if (wearables_ && (wearables_->hasFootwear() || wearables_->hasSocks())) {
            rootOffset_.y += wearables_->footwearSoleLiftM();
        } else {
            for (const BodyGarment& g : garments_) if (g.visible && g.name == "shoes") rootOffset_.y += 0.012f;   // stand on the soles
        }
    }
    if (rootOffset_ != glm::vec3(0.0f)) {
        for (int v = 0; v < kV; ++v) for (int k = 0; k < 3; ++k) posed_.pos[size_t(v) * 3 + size_t(k)] += rootOffset_[k];
        for (int j = 0; j < kJ; ++j) posed_.T[j] += rootOffset_;
    }
    floorY_ = restMinY_ - headAlign_.y;
    lastPoseMs = msSince(t0);
    perfLap.lap(kPsSkin);

    // display mesh
    auto t1 = Clock::now();
    std::vector<float> stretch = zdskin::vertexArealStretch(posed_.pos, smpl_.v_shaped, smpl_.faces);
    std::vector<float> rot;
    if (subdivide) {
        dispPos_ = subdiv_.apply(posed_.pos, 3, true);
        rot = subdiv_.apply(posed_.rot, 9, false);
        stretch = subdiv_.apply(stretch, 1, false);
        zdskin::computeVertexNormals(dispPos_, subdiv_.faces_out, dispNrm_);
    } else {
        dispPos_ = posed_.pos;
        rot = posed_.rot;
        zdskin::computeVertexNormals(dispPos_, smpl_.faces, dispNrm_);
    }
    // skin that lies well under close-fitting cloth is drawn a little deeper, so it cannot show through a fold
    std::vector<float> sink = skinUnderCloth(garments_, smpl_.faces, smpl_.weights);
    if (subdivide && !sink.empty()) sink = subdiv_.apply(sink, 1, false);
    lastSubdivMs = msSince(t1);
    perfLap.lap(kPsDisplay);

    auto t2 = Clock::now();
    const size_t n = dispPos_.size() / 3;
    std::vector<float> db(n * 16);
    #pragma omp parallel for schedule(static)
    for (long i = 0; i < long(n); ++i) {
        float* o = &db[size_t(i) * 16];
        for (int k = 0; k < 3; ++k) { o[k] = dispPos_[size_t(i) * 3 + size_t(k)]; o[3 + k] = dispNrm_[size_t(i) * 3 + size_t(k)]; }
        if (!sink.empty()) for (int k = 0; k < 3; ++k) o[k] -= 0.010f * sink[size_t(i)] * o[3 + k];
        std::memcpy(o + 6, &rot[size_t(i) * 9], 9 * sizeof(float));
        o[15] = stretch[size_t(i)];
    }
    glBindBuffer(GL_ARRAY_BUFFER, vboDyn_);
    glBufferSubData(GL_ARRAY_BUFFER, 0, GLsizeiptr(db.size() * sizeof(float)), db.data());
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    uploadNails();
    lastUploadMs = msSince(t2);
    cc::perf::addStageBytes(kPsUpload, db.size() * sizeof(float));
    perfLap.lap(kPsUpload);

    // head: FLAME local -> world = T(-a) * A15 * T(a)
    glm::mat4 A15(posed_.G[15]);
    A15[3] = glm::vec4(tj[15] + rootOffset_, 1.0f);
    headWorld_ = glm::translate(glm::mat4(1.0f), -headAlign_) * A15 * glm::translate(glm::mat4(1.0f), headAlign_);
    glm::mat4 A9(posed_.G[9]);   // upper chest
    A9[3] = glm::vec4(tj[9] + rootOffset_, 1.0f);
    torsoWorld_ = glm::translate(glm::mat4(1.0f), -headAlign_) * A9 * glm::translate(glm::mat4(1.0f), headAlign_);
    // only garments read the collider: with none showing it is not updated (5.7 ms a frame), and the next garment
    // starts from a fresh snap instead of sweeping from a stale pose
    const bool anyGarment = std::any_of(garments_.begin(), garments_.end(), [](const BodyGarment& g) { return g.visible; });
    if (!anyGarment) bodyColliderFresh_ = true;
    if (anyGarment && bodyCollider_ && bodyCollider_->valid()) {
        std::vector<clo3d::Vec3> wv(size_t(kV), clo3d::Vec3(0.0f));
        for (int v = 0; v < kV; ++v) {
            wv[size_t(v)] = clo3d::Vec3(posed_.pos[size_t(v) * 3] - headAlign_.x,
                                        posed_.pos[size_t(v) * 3 + 1] - headAlign_.y,
                                        posed_.pos[size_t(v) * 3 + 2] - headAlign_.z);
        }
        bodyCollider_->update(wv);
        // A freshly built collider starts from the rest (T) pose. Its first update must not read as body motion,
        // or contact friction drags the cloth along a sweep that never happened (arms T -> A in one step).
        if (bodyColliderFresh_) { bodyCollider_->snapToCurrent(); bodyColliderFresh_ = false; }
    }
    perfLap.lap(kPsCollider);
    if (wearables_) {
        wearables_->updatePose(R, rootOffset_, posed_.pos, headAlign_, 1.0f / 60.0f, true);
    }
    perfLap.lap(kPsWearables);
    poseDirty_ = false;
    updateGarments();
    perfLap.lap(kPsGarments);
}

bool BodySystem::update(double dt) {
    if (!ready_) return false;
    bool changed = false;
    if (aoStale_ && !interactiveShapeDrag) shapeDirty_ = true;
    if (garmentsDirty_) { garmentsDirty_ = false; poseDirty_ = true; ++clothWakeEpoch_; updateGarments(); }   // the skin under the clothes changes too
    if (shapeDirty_) { rebuildShapeDependent(); changed = true; }
    bool liveActive = (liveSim_ != nullptr) && clothDynamics && clothPlaying;
    if (liveActive) {
        bool anyLiveVis = false;
        for (const BodyGarment& g : garments_)
            anyLiveVis |= (g.visible && !g.procedural && g.dynamic && !g.engineInstance.empty() && g.simVertexEnd > g.simVertexBegin);
        liveActive = anyLiveVis;
    }
    const double animDt = liveActive ? std::min(dt, 1.0 / 30.0) : dt;
    {
        CC_PERF_SCOPE("body.motion");
        if (useMotionGraph) {
            if (motionGraph.update(animDt)) poseDirty_ = true;
        } else {
            if (motion.update(animDt * double(std::clamp(motionGraph.adjustments().speedScale, 0.05f, 4.0f)))) poseDirty_ = true;
        }
    }
    // cheap change detection for static poses, motion graphs & live adjustments
    uint64_t h = zdskin::fnv1a(&pose, sizeof(pose));
    h = zdskin::fnv1a(limbs.fingers.data(), sizeof(limbs.fingers), h);
    h = zdskin::fnv1a(limbs.toes.data(), sizeof(limbs.toes), h);
    const bool shoes = shod();
    h = zdskin::fnv1a(&shoes, sizeof(shoes), h);
    h = zdskin::fnv1a(&headYawDeg, sizeof(float), h);
    h = zdskin::fnv1a(&headPitchDeg, sizeof(float), h);
    h = zdskin::fnv1a(&headRollDeg, sizeof(float), h);
    const uint64_t mgRev = useMotionGraph ? motionGraph.revision() : 0;
    h = zdskin::fnv1a(&mgRev, sizeof(uint64_t), h);
    const MotionAdjustments& adj = motionGraph.adjustments();
    h = zdskin::fnv1a(&adj, sizeof(MotionAdjustments), h);
    const int flags = deformMode | (groundLock ? 8 : 0) | (layerPoseOnMotion ? 16 : 0) | (useMotionGraph ? 256 : 0) | (motion.clip + 1) * 32 |
                      ((wearables_ && wearables_->hasFootwear()) ? 512 : 0) |
                      ((wearables_ && wearables_->hasSocks()) ? 1024 : 0);
    h = zdskin::fnv1a(&flags, sizeof(flags), h);
    if (wearables_) {
        const float lift = wearables_->footwearSoleLiftM();
        const auto ov = wearables_->footwearPoseOverlay();
        h = zdskin::fnv1a(&lift, sizeof(float), h);
        h = zdskin::fnv1a(&ov[7], sizeof(glm::quat) * 2, h);
    }
    if (h != poseHash_) { poseHash_ = h; poseDirty_ = true; }
    if (poseDirty_) {
        poseNow();
        changed = true;
    } else if (wearables_ && wearables_->hasAccessoryKind(clo3d::AccessoryKind::Necklace)) {
        glm::mat3 R[kJ];
        glm::vec3 ro;
        computeLocalRotations(R, ro);
        wearables_->updatePose(R, rootOffset_, posed_.pos, headAlign_, float(dt), true);
    }
    if (enabled) {
        CC_PERF_SCOPE("body.cloth");
        stepCloth(dt);   // after posing: the cloth chases this frame's bound pose
    }
    return changed;
}

glm::vec3 BodySystem::jointWorld(int j) const {
    if (j < 0 || j >= kJ) return glm::vec3(0.0f);
    return posed_.T[j] - headAlign_;
}

glm::vec3 BodySystem::bodyCenterWorld() const {
    return glm::vec3(posed_.T[0].x - headAlign_.x, floorY_ + 0.5f * bodyHeightM(), posed_.T[0].z - headAlign_.z);
}

// ------------------------------------------------------------------------------------------------------------------------------
// neck weld
// ------------------------------------------------------------------------------------------------------------------------------
void BodySystem::captureNeckBase(const FaceMeshData& mesh) {
    if (!ready_) return;
    const auto& P = mesh.currentPositions.empty() ? mesh.restPositions : mesh.currentPositions;
    // re-prepare when the head mesh, the body shape or the display mesh changed
    uint64_t key = zdskin::fnv1a(shape.betas, sizeof(shape.betas));
    size_t nv = P.size();
    key = zdskin::fnv1a(&nv, sizeof(nv), key);
    int sd = subdivide ? 1 : 0;
    key = zdskin::fnv1a(&sd, sizeof(sd), key);
    for (size_t i = 0; i < nv; i += 997) key = zdskin::fnv1a(&mesh.restPositions[i], sizeof(glm::vec3), key);
    if (weldDirty_ || key != weld_.key || weld_.meshVerts != nv) {
        weld_.key = key;
        weld_.meshVerts = nv;
        weldMesh_ = &mesh;
        // attachments come from the unmorphed head, so they do not depend on the sculpt active at the rebuild
        prepareNeckWeld(mesh.restPositions.size() == nv ? mesh.restPositions : P);
        weldDirty_ = false;
    }
    for (size_t k = 0; k < weld_.idx.size(); ++k) weld_.base[k] = P[weld_.idx[k]];
}

void BodySystem::prepareNeckWeld(const std::vector<glm::vec3>& P) {
    auto t0 = Clock::now();
    const FaceMeshData& mesh = *weldMesh_;
    weld_.idx.clear(); weld_.base.clear(); weld_.joint.clear(); weld_.jw.clear();
    weld_.tri.clear(); weld_.bary.clear(); weld_.weldW.clear(); weld_.pushW.clear();
    weld_.gpuIdxMap.clear();
    neckLoopSmpl_.clear();
    // FLAME skin faces and their open boundary
    std::vector<std::array<int, 3>> skinF;
    for (const auto& sf : mesh.sourceFaces)
        if (sf.materialName == "Material_Skin") skinF.push_back({sf.corners[0].vIdx, sf.corners[1].vIdx, sf.corners[2].vIdx});
    if (skinF.empty() || P.empty()) { rebuildIndexBuffer(); return; }
    std::unordered_map<uint64_t, int> ec;
    auto ekey = [](int a, int b) { return a < b ? (uint64_t(uint32_t(a)) << 32 | uint32_t(b)) : (uint64_t(uint32_t(b)) << 32 | uint32_t(a)); };
    for (const auto& f : skinF) for (int k = 0; k < 3; ++k) ec[ekey(f[size_t(k)], f[size_t((k + 1) % 3)])]++;
    std::vector<char> isSkin(P.size(), 0), onLoop(P.size(), 0);
    for (const auto& f : skinF) for (int v : f) isSkin[size_t(v)] = 1;
    std::vector<glm::vec3> loop;
    for (const auto& kv : ec) {
        if (kv.second != 1) continue;
        int a = int(kv.first >> 32), b = int(kv.first & 0xffffffffu);
        for (int v : {a, b})
            if (!onLoop[size_t(v)] && P[size_t(v)].y < -0.12f) { onLoop[size_t(v)] = 1; loop.push_back(P[size_t(v)]); }
    }
    if (loop.size() < 6) { rebuildIndexBuffer(); return; }
    for (const auto& p : loop) neckLoopSmpl_.push_back(p + headAlign_);
    {   // body chromophores at the seam: the tone sync calibrates against these so the seam albedo equals the atlas
        glm::dvec2 acc(0.0);
        int n = 0;
        const auto& vs = smpl_.v_shaped;
        for (int i = 0; i < kV; ++i) {
            glm::vec3 q(vs[size_t(i) * 3], vs[size_t(i) * 3 + 1], vs[size_t(i) * 3 + 2]);
            float d = 1e9f;
            for (const auto& p : neckLoopSmpl_) d = std::min(d, glm::length(q - p));
            if (d < 0.03f) { acc += glm::dvec2(chromBase_[size_t(i) * 2], chromBase_[size_t(i) * 2 + 1]); ++n; }
        }
        if (n > 0) seamChromo_ = glm::vec2(acc / double(n));
    }

    // candidate SMPL display faces around the neck (rest)
    std::vector<int> cand;
    const size_t nf = dispFaces_.size() / 3;
    for (size_t t = 0; t < nf; ++t) {
        glm::vec3 c(0.0f);
        for (int k = 0; k < 3; ++k) { uint32_t v = dispFaces_[t * 3 + size_t(k)]; c += glm::vec3(restSub_[v * 3], restSub_[v * 3 + 1], restSub_[v * 3 + 2]); }
        c /= 3.0f;
        glm::vec3 l = c - headAlign_;   // FLAME-local frame
        if (l.y > -0.26f && l.y < 0.02f && std::abs(l.x) < 0.20f) cand.push_back(int(t));
    }
    // LBS weights on the display mesh
    static thread_local std::vector<float> wDisp;
    wDisp = subdivide ? subdiv_.apply(smpl_.weights, kJ, false) : smpl_.weights;

    for (size_t i = 0; i < P.size(); ++i) {
        if (!isSkin[i]) continue;
        const glm::vec3 l = P[i];
        if (l.y > -0.06f) continue;
        float dLoop = 1e9f;
        for (const auto& q : loop) dLoop = std::min(dLoop, glm::length(l - q));
        const float r = smooth01(-0.085f, -0.125f, l.y);           // 0 = rigid head, 1 = fully transferred skinning
        const float ww = 1.0f - smooth01(0.0f, 0.025f, dLoop);
        const float pw = 1.0f - smooth01(0.030f, 0.045f, dLoop);
        if (r <= 0.0f && ww <= 0.0f && pw <= 0.0f) continue;
        // closest display triangle
        const glm::vec3 s = l + headAlign_;
        float best = 1e9f; int bt = -1; glm::vec3 bb(1, 0, 0);
        for (int t : cand) {
            uint32_t a = dispFaces_[size_t(t) * 3], b = dispFaces_[size_t(t) * 3 + 1], c = dispFaces_[size_t(t) * 3 + 2];
            glm::vec3 A(restSub_[a * 3], restSub_[a * 3 + 1], restSub_[a * 3 + 2]);
            glm::vec3 B(restSub_[b * 3], restSub_[b * 3 + 1], restSub_[b * 3 + 2]);
            glm::vec3 C(restSub_[c * 3], restSub_[c * 3 + 1], restSub_[c * 3 + 2]);
            glm::vec3 bc = closestBary(s, A, B, C);
            float d = glm::length(s - (bc.x * A + bc.y * B + bc.z * C));
            if (d < best) { best = d; bt = t; bb = bc; }
        }
        if (bt < 0) continue;
        float w[kJ] = {0};
        for (int k = 0; k < 3; ++k) {
            uint32_t v = dispFaces_[size_t(bt) * 3 + size_t(k)];
            for (int j = 0; j < kJ; ++j) w[j] += bb[k] * wDisp[size_t(v) * kJ + size_t(j)];
        }
        for (int j = 0; j < kJ; ++j) w[j] *= r;
        w[15] += 1.0f - r;
        if (w[15] > 0.999f && ww <= 0.0f && pw <= 0.0f) continue;
        // top-4 joints, renormalised
        std::array<uint8_t, 4> js{15, 15, 15, 15};
        glm::vec4 jw(0.0f);
        for (int s4 = 0; s4 < 4; ++s4) {
            int bj = -1; float bw = 0.0f;
            for (int j = 0; j < kJ; ++j) {
                bool used = false;
                for (int q = 0; q < s4; ++q) used |= (js[size_t(q)] == j && jw[q] > 0.0f);
                if (!used && w[j] > bw) { bw = w[j]; bj = j; }
            }
            if (bj < 0) break;
            js[size_t(s4)] = uint8_t(bj);
            jw[s4] = bw;
        }
        float sum = jw.x + jw.y + jw.z + jw.w;
        if (sum <= 0.0f) continue;
        jw /= sum;
        weld_.idx.push_back(uint32_t(i));
        weld_.base.push_back(l);
        weld_.joint.push_back(js);
        weld_.jw.push_back(jw);
        weld_.tri.push_back(bt);
        weld_.bary.push_back(bb);
        weld_.weldW.push_back(ww);
        weld_.pushW.push_back(pw);
    }
    std::vector<int> slotOf(P.size(), -1);
    for (size_t k = 0; k < weld_.idx.size(); ++k) slotOf[weld_.idx[k]] = int(k);
    for (size_t gi = 0; gi < mesh.gpuVertices.size(); ++gi) {
        uint32_t sv = mesh.gpuToSourceVertex[gi];
        if (sv < slotOf.size() && slotOf[sv] >= 0) weld_.gpuIdxMap.emplace_back(uint32_t(gi), uint32_t(slotOf[sv]));
    }
    rebuildIndexBuffer();
    lastWeldMs = msSince(t0);
}

static constexpr float kCoverReach = 0.006f;   // a neck vertex this far below a garment can still surface through it
static constexpr float kTuck = 0.003f;          // the neck goes this far below a garment that covers it
static constexpr float kCoverFront = 0.025f;   // skin more than this in front of the cloth is left alone

bool BodySystem::applyNeckWeld(FaceMeshData& mesh) {
    if (!ready_ || !enabled || weld_.idx.empty() || mesh.currentPositions.size() != weld_.meshVerts) return false;
    auto t0 = Clock::now();
    const glm::mat4 inv = glm::inverse(headWorld_);
    const auto& J = smpl_.joints;
    const float kOut = 0.0006f;   // the FLAME seam sits 0.6 mm outside the body surface
    std::vector<glm::vec3> welded(weld_.idx.size());
    #pragma omp parallel for schedule(static)
    for (long k = 0; k < long(weld_.idx.size()); ++k) {
        const glm::vec3 s = weld_.base[size_t(k)] + headAlign_;
        glm::vec3 p(0.0f);
        for (int q = 0; q < 4; ++q) {
            float w = weld_.jw[size_t(k)][q];
            if (w <= 0.0f) continue;
            int j = weld_.joint[size_t(k)][size_t(q)];
            glm::vec3 Jj(J[size_t(j) * 3], J[size_t(j) * 3 + 1], J[size_t(j) * 3 + 2]);
            p += w * (posed_.G[j] * (s - Jj) + posed_.T[j]);
        }
        if (weldNeck) {
            const int t = weld_.tri[size_t(k)];
            const glm::vec3& b = weld_.bary[size_t(k)];
            glm::vec3 P(0.0f), N(0.0f);
            for (int c = 0; c < 3; ++c) {
                uint32_t v = dispFaces_[size_t(t) * 3 + size_t(c)];
                P += b[c] * glm::vec3(dispPos_[v * 3], dispPos_[v * 3 + 1], dispPos_[v * 3 + 2]);
                N += b[c] * glm::vec3(dispNrm_[v * 3], dispNrm_[v * 3 + 1], dispNrm_[v * 3 + 2]);
            }
            N = glm::normalize(N);
            p = glm::mix(p, P + N * kOut, weld_.weldW[size_t(k)]);
            float sd = glm::dot(p - P, N);
            if (sd < kOut) p += N * ((kOut - sd) * weld_.pushW[size_t(k)]);
        }
        welded[size_t(k)] = p;
    }
    if (weldNeck) {
        for (glm::vec3& p : welded) p -= headAlign_;      // garments live in world space
        tuckUnderCloth(welded);
        for (glm::vec3& p : welded) p += headAlign_;
    }
    weldOut_.resize(welded.size());
    for (size_t k = 0; k < welded.size(); ++k)
        mesh.currentPositions[weld_.idx[k]] = weldOut_[k] = glm::vec3(inv * glm::vec4(welded[k] - headAlign_, 1.0f));
    lastWeldMs = msSince(t0);
    return true;
}

void BodySystem::blendNeckWeldNormals(FaceMeshData& mesh) const {
    if (!ready_ || !enabled || !weldNeck || weld_.idx.empty() || mesh.currentNormals.size() != weld_.meshVerts ||
        dispNrm_.empty())
        return;
    const glm::mat3 invRot = glm::transpose(glm::mat3(headWorld_));
    #pragma omp parallel for schedule(static)
    for (long k = 0; k < long(weld_.idx.size()); ++k) {
        const float w = weld_.weldW[size_t(k)];
        if (w <= 1e-4f) continue;
        const int t = weld_.tri[size_t(k)];
        if (t < 0 || size_t(t) * 3 + 2 >= dispFaces_.size()) continue;
        const glm::vec3& b = weld_.bary[size_t(k)];
        glm::vec3 Nbody(0.0f);
        for (int c = 0; c < 3; ++c) {
            uint32_t v = dispFaces_[size_t(t) * 3 + size_t(c)];
            Nbody += b[c] * glm::vec3(dispNrm_[v * 3], dispNrm_[v * 3 + 1], dispNrm_[v * 3 + 2]);
        }
        float lenB = glm::length(Nbody);
        if (lenB < 1e-6f) continue;
        glm::vec3 Nloc = invRot * (Nbody / lenB);
        uint32_t vi = weld_.idx[size_t(k)];
        glm::vec3 blended = glm::mix(mesh.currentNormals[vi], Nloc, w);
        float lenM = glm::length(blended);
        if (lenM > 1e-6f) mesh.currentNormals[vi] = blended / lenM;
    }
    for (const auto& [gi, wi] : weld_.gpuIdxMap) {
        mesh.gpuVertices[gi].normal = mesh.currentNormals[weld_.idx[wi]];
    }
}

uint64_t BodySystem::garmentSetKey() const {
    uint64_t key = zdskin::fnv1a(&weld_.key, sizeof(weld_.key));
    for (size_t i = 0; i < garments_.size(); ++i) {
        const BodyGarment& g = garments_[i];
        if (!g.visible || g.procedural || g.fitPos.empty()) continue;      // fitPos: placed at least once
        const size_t q[3] = {i, g.pos.size(), g.idx.size()};
        key = zdskin::fnv1a(q, sizeof(q), key);
    }
    return key;
}

bool BodySystem::coverMoved(const std::vector<glm::vec3>& since, float limit) const {
    if (coverKey_ != garmentSetKey() || since.size() != coverVerts_.size()) return true;
    for (size_t k = 0; k < coverVerts_.size(); ++k) {   // the cloth settled or was dragged since
        const std::vector<glm::vec3>& f = garments_[coverVerts_[k][0]].fitPos;
        if (coverVerts_[k][1] >= f.size() || glm::distance(f[coverVerts_[k][1]] - posed_.T[12], since[k]) > limit) return true;
    }
    return false;
}

bool BodySystem::coverStale() const { return enabled && !weld_.idx.empty() && coverMoved(coverPos_, 0.00002f); }     // cloth at rest is exactly at rest

// Neck vertices over, or just under, the cloth go below it. Every triangle close to a vertex pulls with a weight that fades with
// its distance, so the result follows cloth and neck continuously and does not depend on earlier frames: an undone edit gives
// the same neck again. The candidate list only saves searching the whole garment.
void BodySystem::tuckUnderCloth(std::vector<glm::vec3>& p) {
    constexpr float kMoved = 0.008f, kFar = kCoverFront, kBeside = 0.004f;
    const glm::vec3 at = posed_.T[12];
    bool search = candP_.size() != p.size() || coverMoved(candPos_, kMoved);
    for (size_t k = 0; !search && k < p.size(); ++k) search = glm::distance(p[k] - at, candP_[k]) > kMoved;
    auto measure = [](const glm::vec3& q, const glm::vec3& A, const glm::vec3& B, const glm::vec3& C, const glm::vec3& n, float& h) {
        h = glm::dot(q - A, n);
        const glm::vec3 f = q - n * h, bc = closestBary(f, A, B, C);
        return glm::length(f - (bc.x * A + bc.y * B + bc.z * C));                  // distance beside the triangle
    };
    if (search) {
        cand_.clear(); coverVerts_.clear(); candPos_.clear(); candP_.clear();
        coverKey_ = garmentSetKey();
        glm::vec3 lo(1e9f), hi(-1e9f);
        for (const auto& q : p) { lo = glm::min(lo, q); hi = glm::max(hi, q); candP_.push_back(q - at); }
        const float reach = kFar + 2.0f * kMoved, beside = kBeside + 2.0f * kMoved;
        lo -= reach; hi += reach;
        for (size_t gi = 0; gi < garments_.size(); ++gi) {
            const BodyGarment& g = garments_[gi];
            if (!g.visible || g.procedural || g.fitPos.empty() || g.fitPos.size() != g.pos.size()) continue;
            std::vector<char> used(g.pos.size(), 0);
            for (size_t t = 0; t + 2 < g.idx.size(); t += 3) {
                const glm::vec3 &A = g.fitPos[g.idx[t]], &B = g.fitPos[g.idx[t + 1]], &C = g.fitPos[g.idx[t + 2]];
                const glm::vec3 tl = glm::min(A, glm::min(B, C)), th = glm::max(A, glm::max(B, C));
                if (glm::any(glm::lessThan(th, lo)) || glm::any(glm::greaterThan(tl, hi))) continue;
                glm::vec3 n = glm::cross(B - A, C - A);
                const float l = glm::length(n);
                if (l < 1e-10f) continue;
                n /= l;
                bool near = false;
                for (size_t k = 0; k < p.size(); ++k) {
                    if (glm::any(glm::lessThan(th + reach, p[k])) || glm::any(glm::greaterThan(tl - reach, p[k]))) continue;
                    float h;
                    if (measure(p[k], A, B, C, n, h) > beside || h < -kCoverReach - 2.0f * kMoved || h > reach) continue;
                    cand_.push_back({uint32_t(k), int(gi), uint32_t(t)});
                    near = true;
                }
                for (int k = 0; near && k < 3; ++k) {
                    const uint32_t v = g.idx[t + size_t(k)];
                    if (used[v]) continue;
                    used[v] = 1;
                    coverVerts_.push_back({uint32_t(gi), v});
                    candPos_.push_back(g.fitPos[v] - at);
                }
            }
        }
    }
    coverPos_.resize(coverVerts_.size());
    for (size_t k = 0; k < coverVerts_.size(); ++k) coverPos_[k] = garments_[coverVerts_[k][0]].fitPos[coverVerts_[k][1]] - at;
    std::vector<glm::vec4> pull(p.size(), glm::vec4(0.0f));
    std::vector<float> under(p.size(), 0.0f);          // 1 = inside the cloth's outline, 0 = kBeside or more past its hem
    for (const NeckCover& c : cand_) {
        const BodyGarment& g = garments_[size_t(c.garment)];
        const glm::vec3 &A = g.fitPos[g.idx[c.tri]], &B = g.fitPos[g.idx[c.tri + 1]], &C = g.fitPos[g.idx[c.tri + 2]];
        glm::vec3 n = glm::cross(B - A, C - A);        // fitPos, not pos: the neck itself pushes pos
        const float l = glm::length(n);
        if (l < 1e-10f) continue;
        n /= l;
        float h;
        const float off = measure(p[c.slot], A, B, C, n, h);
        if (off >= kBeside || h <= -kCoverReach || h >= kFar) continue;
        const float d = 0.001f + std::abs(h) + off;
        const float w = (1.0f - off / kBeside) * std::min(1.0f, (h + kCoverReach) / (kCoverReach - kTuck)) / (d * d * d * d);
        const float fade = glm::clamp((kFar - h) / (0.4f * kFar), 0.0f, 1.0f);      // skin well in front of the cloth stays
        under[c.slot] = std::max(under[c.slot], 1.0f - off / kBeside);
        pull[c.slot] += glm::vec4(n * (std::max(0.0f, h + kTuck) * fade * w), w);
    }
    for (size_t k = 0; k < p.size(); ++k)
        if (pull[k].w > 0.0f) p[k] -= glm::vec3(pull[k]) * (under[k] / pull[k].w);
}

void BodySystem::updateNeckClearance(const FaceMeshData& mesh) {
    if (!ready_ || !enabled || weld_.idx.empty() || mesh.currentPositions.size() != weld_.meshVerts ||
        mesh.currentNormals.size() != weld_.meshVerts) { neckP_.clear(); neckN_.clear(); return; }
    const glm::mat3 R(headWorld_);
    neckP_.resize(weld_.idx.size());
    neckN_.resize(weld_.idx.size());
    for (size_t k = 0; k < weld_.idx.size(); ++k) {
        const uint32_t v = weld_.idx[k];
        neckP_[k] = glm::vec3(headWorld_ * glm::vec4(mesh.currentPositions[v], 1.0f));      // world space, like garments
        neckN_[k] = R * mesh.currentNormals[v];
    }
}

bool BodySystem::refreshNeckClearance() {
    bool moved = neckUsed_.size() != neckP_.size();
    for (size_t k = 0; !moved && k < neckP_.size(); ++k) moved = glm::distance(neckP_[k], neckUsed_[k]) > 0.0003f;
    bool any = false, waiting = false;
    for (BodyGarment& g : garments_) {
        const bool fresh = g.uploaded;      // placed this frame (motion, simulation): one frame old at most, settled later
        g.uploaded = false;
        if (!moved || !g.visible || g.procedural || g.fitPos.empty() || (g.neckNearKey == weld_.key && g.neckNear.empty())) continue;
        if (fresh) { waiting = true; continue; }
        const std::vector<glm::vec3> P = g.fitPos;
        uploadGarment(g, P);
        g.uploaded = false;
        any = true;
    }
    if (moved && !waiting) neckUsed_ = neckP_;
    return any || waiting;
}

void BodySystem::clearNeck(BodyGarment& g, std::vector<glm::vec3>& P) const {
    if (neckP_.empty() || neckP_.size() != weld_.idx.size() || g.procedural) return;
    if (g.neckNearKey != weld_.key) {
        g.neckNearKey = weld_.key;
        g.neckNear.clear();
        glm::vec3 lo(1e9f), hi(-1e9f);
        for (const auto& p : neckP_) { lo = glm::min(lo, p); hi = glm::max(hi, p); }
        lo -= 0.03f; hi += 0.03f;
        for (size_t i = 0; i < P.size(); ++i) {
            const glm::vec3& p = P[i];
            if (glm::any(glm::lessThan(p, lo)) || glm::any(glm::greaterThan(p, hi))) continue;
            float d[3] = {1e9f, 1e9f, 1e9f};
            std::array<uint32_t, 4> e{uint32_t(i), 0, 0, 0};
            for (size_t k = 0; k < neckP_.size(); ++k) {
                const glm::vec3 q = p - neckP_[k];
                const float dd = glm::dot(q, q);
                for (int s = 0; s < 3; ++s)
                    if (dd < d[s]) {
                        for (int r = 2; r > s; --r) { d[r] = d[r - 1]; e[size_t(r) + 1] = e[size_t(r)]; }
                        d[s] = dd; e[size_t(s) + 1] = uint32_t(k);
                        break;
                    }
            }
            if (d[0] < 0.030f * 0.030f) g.neckNear.push_back(e);
        }
    }
    const float gap = 0.0025f + 0.001f * float(std::max(0, g.layer));
    for (const auto& e : g.neckNear) {
        if (e[0] >= P.size()) continue;
        glm::vec3& p = P[e[0]];
        const glm::vec3 p0 = p;
        for (int s = 1; s <= 3; ++s) {
            const glm::vec3 d = p - neckP_[e[size_t(s)]];
            const glm::vec3& n = neckN_[e[size_t(s)]];
            const float h = glm::dot(d, n);
            // only where the garment lies over this patch of skin: past the neck's lower edge there is nothing to clear
            if (h >= gap || h < -0.020f || glm::length(d - h * n) > 0.012f) continue;
            p += n * (gap - h);
        }
        const glm::vec3 move = p - p0;
        const float l = glm::length(move);
        if (l > 0.020f) p = p0 + move * (0.020f / l);
    }
}

bool BodySystem::neckOverwritten(const FaceMeshData& mesh) const {
    if (!ready_ || !enabled) return false;
    if (mesh.currentPositions.size() != weld_.meshVerts) return true;
    if (weldOut_.size() != weld_.idx.size()) return !weld_.idx.empty();
    for (size_t k = 0; k < weldOut_.size(); ++k)
        if (mesh.currentPositions[weld_.idx[k]] != weldOut_[k]) return true;
    return false;
}

void BodySystem::restoreNeckBase(FaceMeshData& mesh) const {
    if (mesh.currentPositions.size() != weld_.meshVerts) return;
    for (size_t k = 0; k < weld_.idx.size(); ++k) mesh.currentPositions[weld_.idx[k]] = weld_.base[k];
}

// ------------------------------------------------------------------------------------------------------------------------------
// draw
// ------------------------------------------------------------------------------------------------------------------------------
void BodySystem::draw(const glm::mat4& view, const glm::mat4& proj, const glm::vec3& camPos, const BodyLights& L) {
    if (!ready_ || !enabled || indexCount_ == 0) return;
    int nPresets = 0;
    const zdskin::SkinTonePreset* presets = zdskin::skinTonePresets(&nPresets);
    look.tonePreset = std::clamp(look.tonePreset, 0, std::max(0, nPresets - 1));
    const zdskin::SkinChromophores& tone = presets[look.tonePreset].c;
    if (chromPreset_ != look.tonePreset || !texChrom_) {
        if (texChrom_) glDeleteTextures(1, &texChrom_);
        texChrom_ = makeTexRGBA16F(32, 32, zdskin::buildChromophoreLUT(tone, 32));
        chromPreset_ = look.tonePreset;
    }
    const zdskin::SkinColour base = zdskin::skinColour(tone);

    // garments first. They cover most of the clothed body, so early-Z rejects the expensive skin shading underneath
    // (the profiled body pass was 20.6 ms with tee + jeans on HD 2000); depth order is unchanged (garment polygon offset).
    drawGarments(view, proj, camPos, L);
    const Shader& sh = fastShading ? *shaderFast_ : *shader_;
    sh.use();
    sh.setMat4("uModel", glm::translate(glm::mat4(1.0f), -headAlign_));
    sh.setMat3("uNormalMat", glm::mat3(1.0f));
    sh.setMat4("uView", view);
    sh.setMat4("uProj", proj);
    sh.setVec3("uCamPos", camPos);
    glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, texLut_);
    glActiveTexture(GL_TEXTURE1); glBindTexture(GL_TEXTURE_2D, texDetail_);
    glActiveTexture(GL_TEXTURE2); glBindTexture(GL_TEXTURE_2D, texPigment_);
    glActiveTexture(GL_TEXTURE3); glBindTexture(GL_TEXTURE_2D, texChrom_);
    glActiveTexture(GL_TEXTURE5); glBindTexture(GL_TEXTURE_2D, texHairPatch_);
    glActiveTexture(GL_TEXTURE0);
    sh.setInt("uSssLut", 0);
    sh.setInt("uDetailTex", 1);
    sh.setInt("uPigmentTex", 2);
    sh.setInt("uChromLUT", 3);
    sh.setInt("uHairPatchTex", 5);
    sh.setFloat("uBaseCh", tone.Ch);
    sh.setFloat("uChMin", zdskin::kLutChMin);
    sh.setFloat("uChLogSpan", std::log(zdskin::kLutChMax / zdskin::kLutChMin));
    sh.setFloat("uMelMin", zdskin::kLutMelMin);
    sh.setFloat("uMelLogSpan", std::log(zdskin::kLutMelMax / zdskin::kLutMelMin));
    sh.setFloat("uMaxCurv", zdskin::kLutMaxCurvaturePerMm);
    sh.setFloat("uDetailTileM", 0.024f);
    sh.setFloat("uExposure", look.exposure);
    const BodyLook& k = look;
    sh.setVec4("uSkinCtrlA", glm::vec4(k.melanin, k.hemoglobin, k.suntan, k.syncToFace));
    sh.setVec4("uSkinCtrlB", glm::vec4(k.microRelief, k.stretchWrinkle, k.roughness, k.oiliness));
    sh.setVec4("uSkinCtrlC", glm::vec4(k.freckles, k.mottling, k.moles, k.veins));
    sh.setVec4("uSkinCtrlD", glm::vec4(k.striae, k.muscleDef, k.sss, k.euPheo));
    sh.setVec3("uFaceSkinLinear", faceSkinLinear_);
    sh.setVec3("uBodyBaseLinear", glm::vec3(base.lin_rgb[0], base.lin_rgb[1], base.lin_rgb[2]));
    sh.setVec2("uSeamChromo", seamChromo_);
    sh.setInt("uHasSeamCol", hasSeamCol_ ? 1 : 0);
    sh.setVec2("uSeamAxis", seamAxis_ + glm::vec2(headAlign_.x, headAlign_.z));
    if (hasSeamCol_) glUniform3fv(glGetUniformLocation(sh.id(), "uSeamCol"), 12, &seamCol_[0].x);
    sh.setInt("uHasPhotoDetail", texPhoto_ ? 1 : 0);
    sh.setFloat("uPhotoTileM", photoTileM_);
    sh.setFloat("uPhotoDetailStrength", k.photoDetail);
    glActiveTexture(GL_TEXTURE4); glBindTexture(GL_TEXTURE_2D, texPhoto_); glActiveTexture(GL_TEXTURE0);
    sh.setInt("uPhotoDetail", 4);
    sh.setVec4("uBodyHairA", glm::vec4(k.hairDensity, k.armHair, k.legHair, k.chestHair));
    sh.setVec4("uBodyHairB", glm::vec4(k.backHair, k.vellusSheen, k.hairMelanin, k.hairCoarse));
    {
        auto jy = [&](int j) { return smpl_.joints[size_t(j) * 3 + 1]; };
        sh.setVec4("uGarmentJ0", glm::vec4(jy(12), jy(9), jy(0), 0.5f * (jy(4) + jy(5))));
        sh.setVec4("uGarmentJ1", glm::vec4(std::abs(smpl_.joints[16 * 3]), jy(16), 0.5f * (jy(1) + jy(2)), jy(3)));
        sh.setVec4("uLegAnat0", glm::vec4(std::abs(smpl_.joints[4 * 3]),
                                          0.5f * (smpl_.joints[4 * 3 + 1] + smpl_.joints[5 * 3 + 1]),
                                          0.5f * (smpl_.joints[4 * 3 + 2] + smpl_.joints[5 * 3 + 2]),
                                          0.5f * (smpl_.joints[7 * 3 + 1] + smpl_.joints[8 * 3 + 1])));
        sh.setVec4("uLegAnat1", glm::vec4(std::abs(smpl_.joints[7 * 3]),
                                          0.5f * (smpl_.joints[7 * 3 + 2] + smpl_.joints[8 * 3 + 2]),
                                          std::abs(smpl_.joints[1 * 3]),
                                          0.5f * (smpl_.joints[1 * 3 + 1] + smpl_.joints[2 * 3 + 1])));
    }
    sh.setInt("uApparelMode", k.apparel);
    sh.setInt("uWeightViz", weightVizJoint_ >= 0 ? 1 : 0);
    sh.setInt("uClay", clay ? 1 : 0);   // Phase 20
    sh.setVec3("uApparelColor", k.apparelColor);
    sh.setVec3("uKeyDir", L.keyDir);
    sh.setVec3("uKeyColor", L.keyColor);
    sh.setVec3("uFillDir", L.fillDir);
    sh.setVec3("uFillColor", L.fillColor);
    sh.setVec3("uRimDir", L.rimDir);
    sh.setVec3("uRimColor", L.rimColor);
    sh.setFloat("uAmbientStrength", L.ambient);
    cc::rendering::bindLightingUniforms(sh.id());
    setLimbUniforms(sh);

    glEnable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glEnable(GL_CULL_FACE);   // SMPL winds CCW outward (signed volume > 0): back faces are never shaded
    glCullFace(GL_BACK);
    glFrontFace(GL_CCW);
    glEnable(GL_POLYGON_OFFSET_FILL);
    glPolygonOffset(1.0f, 2.0f);   // the welded FLAME seam (0.6 mm out) always wins the depth test
    glBindVertexArray(vao_);
    glDrawElements(GL_TRIANGLES, GLsizei(indexCount_), GL_UNSIGNED_SHORT, nullptr);
    glBindVertexArray(0);
    glDisable(GL_POLYGON_OFFSET_FILL);
    glDisable(GL_CULL_FACE);
    drawNails(view, proj, camPos, L);
    drawGarments(view, proj, camPos, L, true);   // sheer cloth, over the skin it lets through
}

void BodySystem::setPhotoDetail(const std::vector<uint8_t>& rgb, int res, float tileM) {
    if (texPhoto_) { glDeleteTextures(1, &texPhoto_); texPhoto_ = 0; }
    if (res <= 0 || rgb.size() < size_t(res) * size_t(res) * 3) return;
    glGenTextures(1, &texPhoto_);
    glBindTexture(GL_TEXTURE_2D, texPhoto_);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB8, res, res, 0, GL_RGB, GL_UNSIGNED_BYTE, rgb.data());
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glGenerateMipmap(GL_TEXTURE_2D);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_MIRRORED_REPEAT);   // mirrored: the cut patch is not periodic
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_MIRRORED_REPEAT);
    glBindTexture(GL_TEXTURE_2D, 0);
    photoTileM_ = std::clamp(tileM, 0.035f, 0.20f);   // below ~3.5 cm the mirrored repeat reads as a pattern
}

// ------------------------------------------------------------------------------------------------------------------------------
// garments
// ------------------------------------------------------------------------------------------------------------------------------
namespace {
struct TriFrame { glm::vec3 c, e1, e2, n; };
inline TriFrame triFrame(const float* P, const uint16_t* f) {
    glm::vec3 a(P[f[0] * 3], P[f[0] * 3 + 1], P[f[0] * 3 + 2]);
    glm::vec3 b(P[f[1] * 3], P[f[1] * 3 + 1], P[f[1] * 3 + 2]);
    glm::vec3 c(P[f[2] * 3], P[f[2] * 3 + 1], P[f[2] * 3 + 2]);
    TriFrame t;
    t.c = (a + b + c) / 3.0f;
    t.e1 = glm::normalize(b - a);
    t.n = glm::normalize(glm::cross(b - a, c - a));
    t.e2 = glm::cross(t.n, t.e1);
    return t;
}
template <class T> bool rd(FILE* f, T& v) { return std::fread(&v, sizeof(T), 1, f) == 1; }
}  // namespace

int BodySystem::loadGarments(const std::string& dir) {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) return 0;
    std::vector<fs::path> files;
    for (const auto& e : fs::directory_iterator(dir, ec)) if (e.path().extension() == ".fbgarm") files.push_back(e.path());
    std::sort(files.begin(), files.end());
    for (const fs::path& p : files) {
        FILE* f = std::fopen(p.string().c_str(), "rb");
        if (!f) continue;
        uint32_t magic = 0, ver = 0, nv = 0, nt = 0, nb = 0;
        BodyGarment g;
        int32_t weave = 0;
        bool ok = rd(f, magic) && rd(f, ver) && rd(f, nv) && rd(f, nt) && rd(f, nb) && magic == 0x4D474246 && ver == 1 && nb == uint32_t(kV) &&
                  rd(f, g.presetColor.x) && rd(f, g.presetColor.y) && rd(f, g.presetColor.z) && rd(f, g.roughness) && rd(f, g.sheen) &&
                  rd(f, g.weaveStrength) && rd(f, g.weaveScaleMm) && rd(f, weave);
        std::vector<float> fit(size_t(nv) * 3), uv(size_t(nv) * 2), body(size_t(nb) * 3);
        g.idx.resize(size_t(nt) * 3);
        ok = ok && std::fread(fit.data(), 4, fit.size(), f) == fit.size() && std::fread(uv.data(), 4, uv.size(), f) == uv.size() &&
             std::fread(g.idx.data(), 4, g.idx.size(), f) == g.idx.size() && std::fread(body.data(), 4, body.size(), f) == body.size();
        uint32_t nl = 0;
        ok = ok && rd(f, nl) && nl < 256;
        if (ok) { g.name.resize(nl); ok = std::fread(g.name.data(), 1, nl, f) == nl; }
        // Phase 16 trailer: 'FIT2', settled flag, fit-pose particles, fit-pose body (segment-consistent binding)
        std::vector<float> fitPose, fitBody;
        uint32_t trailer = 0, settled = 0;
        if (ok && rd(f, trailer) && trailer == 0x32544946 && rd(f, settled)) {
            fitPose.resize(size_t(nv) * 3);
            fitBody.resize(size_t(nb) * 3);
            if (std::fread(fitPose.data(), 4, fitPose.size(), f) != fitPose.size() || std::fread(fitBody.data(), 4, fitBody.size(), f) != fitBody.size()) {
                fitPose.clear(); fitBody.clear();
            }
        }
        std::fclose(f);
        if (!ok) { status += " | bad garment " + p.filename().string(); continue; }
        g.weave = weave;
        g.dynamic = (g.name != "briefs");
        // Realistic CLO3D FabricPresets per garment style
        if (g.name == "jeans" || g.name == "denim_shorts") {
            g.density = 0.36f; g.stretchStiffness = 4200.0f; g.bendingStiffness = 2.0e-5f; g.friction = 0.45f;
            if (g.weave == 0) g.weave = 2;
            g.weaveStrength = std::max(g.weaveStrength, 0.22f); g.weaveScaleMm = 1.2f;
        } else if (g.name == "blouse" || g.name == "school_uniform") {
            g.density = 0.11f; g.stretchStiffness = 2600.0f; g.bendingStiffness = 2.2e-6f; g.friction = 0.25f;
            if (g.weave == 0) g.weave = 3;
            g.weaveStrength = std::max(g.weaveStrength, 0.14f); g.weaveScaleMm = 0.8f;
        } else if (g.name == "circle_skirt") {
            g.density = 0.15f; g.stretchStiffness = 1900.0f; g.bendingStiffness = 3.0e-6f; g.friction = 0.25f;
            if (g.weave == 0) g.weave = 3;
            g.weaveStrength = std::max(g.weaveStrength, 0.15f); g.weaveScaleMm = 0.9f;
        } else if (g.name == "tee") {
            g.density = 0.16f; g.stretchStiffness = 1400.0f; g.bendingStiffness = 3.8e-6f; g.friction = 0.32f;
            if (g.weave == 0) g.weave = 1;
            g.weaveStrength = std::max(g.weaveStrength, 0.16f); g.weaveScaleMm = 1.1f;
        } else {
            g.density = 0.14f; g.stretchStiffness = 1500.0f; g.bendingStiffness = 3.2e-6f; g.friction = 0.30f;
        }
        // creator defaults: natural garment colours (clo3d's preset colour stays available as presetColor)
        static const std::map<std::string, std::pair<int, glm::vec3>> kDefaults = {
            {"briefs", {0, {0.86f, 0.84f, 0.80f}}},        {"boxer_shorts", {0, {0.30f, 0.34f, 0.42f}}},
            {"jeans", {1, {0.14f, 0.21f, 0.34f}}},          {"denim_shorts", {1, {0.27f, 0.36f, 0.50f}}},
            {"circle_skirt", {1, {0.46f, 0.14f, 0.18f}}},  {"tee", {2, {0.28f, 0.36f, 0.45f}}},
            {"blouse", {2, {0.86f, 0.84f, 0.80f}}},         {"school_uniform", {2, {0.92f, 0.92f, 0.90f}}}};
        g.color = g.presetColor;
        if (auto it = kDefaults.find(g.name); it != kDefaults.end()) { g.layer = it->second.first; g.color = g.presetColor = it->second.second; }
        g.uv.resize(nv);
        for (uint32_t i = 0; i < nv; ++i) g.uv[i] = glm::vec2(uv[size_t(i) * 2], uv[size_t(i) * 2 + 1]);
        g.settled = settled != 0;
        if (fitPose.empty()) bindGarment(g, fit, body);
        else bindGarment(g, fit, body, &fitPose, &fitBody);
        finishGarmentGL(g);
        garments_.push_back(std::move(g));
    }
    garmentsDirty_ = true;
    return int(garments_.size());
}

void BodySystem::bindGarment(BodyGarment& g, const std::vector<float>& fit, const std::vector<float>& body,
                             const std::vector<float>* segFit, const std::vector<float>* segBody) const {
    const auto& F = smpl_.faces;
    const size_t nf = F.size() / 3;
    const uint32_t nv = uint32_t(fit.size() / 3);
    std::vector<std::vector<int>> vf(static_cast<size_t>(kV));
    for (size_t t = 0; t < nf; ++t) for (int k = 0; k < 3; ++k) vf[F[t * 3 + size_t(k)]].push_back(int(t));
    // Phase 16 segment-consistent binding: body vertex segment from its dominant skinning joint (1 L arm, 2 R arm, 0 rest).
    // When the garment also carries its fit-pose (arms apart) geometry, each cloth vertex takes the segment of its nearest
    // fit-pose body vertex and binds only to compatible body vertices in the bind pose: a sleeve settled against the torso
    // stays on its arm when the arm is raised, and torso cloth never follows an arm.
    std::vector<int8_t> segV(static_cast<size_t>(kV), 0);
    for (int v = 0; v < kV; ++v) {
        int best = 0;
        for (int j = 1; j < kJ; ++j) if (smpl_.weights[size_t(v) * kJ + size_t(j)] > smpl_.weights[size_t(v) * kJ + size_t(best)]) best = j;
        segV[size_t(v)] = (best == 16 || best == 18 || best == 20 || best == 22) ? 1 : (best == 17 || best == 19 || best == 21 || best == 23) ? 2 : 0;
    }
    std::vector<int8_t> segG(nv, -1);
    if (segFit && segBody && segFit->size() == fit.size() && segBody->size() == size_t(kV) * 3) {
        #pragma omp parallel for schedule(static)
        for (long i = 0; i < long(nv); ++i) {
            const glm::vec3 q((*segFit)[size_t(i) * 3], (*segFit)[size_t(i) * 3 + 1], (*segFit)[size_t(i) * 3 + 2]);
            float bd = 1e9f; int bv = 0;
            for (int v = 0; v < kV; ++v) {
                const float d = glm::length(q - glm::vec3((*segBody)[size_t(v) * 3], (*segBody)[size_t(v) * 3 + 1], (*segBody)[size_t(v) * 3 + 2]));
                if (d < bd) { bd = d; bv = v; }
            }
            segG[size_t(i)] = segV[size_t(bv)];
        }
    }
        // bind: the 6 closest body triangles (via the 4 nearest fit-pose body vertices), local offsets in each triangle frame,
        // Gaussian weights whose width grows with the distance from the body (loose cloth averages over a wider patch)
        std::vector<TriFrame> frames(nf);
        for (size_t t = 0; t < nf; ++t) frames[t] = triFrame(body.data(), &F[t * 3]);
        g.anchorTri.resize(nv); g.anchorLocal.resize(nv); g.anchorW.resize(nv);
        #pragma omp parallel for schedule(dynamic, 64)
        for (long i = 0; i < long(nv); ++i) {
            const glm::vec3 q(fit[size_t(i) * 3], fit[size_t(i) * 3 + 1], fit[size_t(i) * 3 + 2]);
            int nn[4] = {-1, -1, -1, -1};
            float nd[4] = {1e9f, 1e9f, 1e9f, 1e9f};
            const int8_t sg = segG[size_t(i)];
            for (int v = 0; v < kV; ++v) {
                if (sg >= 0 && segV[size_t(v)] != sg) continue;   // segment-consistent anchors (see above)
                float d = glm::length(q - glm::vec3(body[size_t(v) * 3], body[size_t(v) * 3 + 1], body[size_t(v) * 3 + 2]));
                if (d >= nd[3]) continue;
                int k = 3;
                while (k > 0 && nd[k - 1] > d) { nd[k] = nd[k - 1]; nn[k] = nn[k - 1]; --k; }
                nd[k] = d; nn[k] = v;
            }
            std::vector<std::pair<float, int>> cand;
            for (int k = 0; k < 4; ++k)
                if (nn[k] >= 0)
                    for (int t : vf[size_t(nn[k])]) {
                        bool dup = false;
                        for (auto& c : cand) dup |= (c.second == t);
                        if (!dup) cand.push_back({glm::length(q - frames[size_t(t)].c), t});
                    }
            std::sort(cand.begin(), cand.end());
            const float sigma = std::max(0.015f, 0.6f * nd[0]);
            float wsum = 0.0f;
            for (int a = 0; a < BodyGarment::kAnchors; ++a) {
                const int t = a < int(cand.size()) ? cand[size_t(a)].second : cand[0].second;
                const TriFrame& fr = frames[size_t(t)];
                const glm::vec3 d = q - fr.c;
                g.anchorTri[size_t(i)][size_t(a)] = t;
                g.anchorLocal[size_t(i)][size_t(a)] = glm::vec3(glm::dot(d, fr.e1), glm::dot(d, fr.e2), glm::dot(d, fr.n));
                const float dc = a < int(cand.size()) ? cand[size_t(a)].first : 1e3f;
                const float w = std::exp(-(dc * dc) / (sigma * sigma));
                g.anchorW[size_t(i)][size_t(a)] = w;
                wsum += w;
            }
            for (int a = 0; a < BodyGarment::kAnchors; ++a) g.anchorW[size_t(i)][size_t(a)] /= std::max(wsum, 1e-12f);
        }
}

void BodySystem::finishGarmentGL(BodyGarment& g) {
    const size_t nv = g.uv.size();
    g.pos.assign(nv, glm::vec3(0.0f));
    g.nrm.assign(nv, glm::vec3(0.0f, 1.0f, 0.0f));
    g.bodyClearance.assign(nv, 0.015f);
    g.foldAO.assign(nv, 1.0f);
    g.userPinned.assign(nv, 0);
    glGenVertexArrays(1, &g.vao);
    glGenBuffers(1, &g.vboDyn); glGenBuffers(1, &g.vboUv); glGenBuffers(1, &g.ibo); glGenBuffers(1, &g.vboClearance);
    glBindVertexArray(g.vao);
    glBindBuffer(GL_ARRAY_BUFFER, g.vboDyn);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(nv * 6 * sizeof(float)), nullptr, GL_DYNAMIC_DRAW);
    glEnableVertexAttribArray(0); glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 6 * sizeof(float), reinterpret_cast<void*>(0));
    glEnableVertexAttribArray(1); glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 6 * sizeof(float), reinterpret_cast<void*>(3 * sizeof(float)));
    glBindBuffer(GL_ARRAY_BUFFER, g.vboUv);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(nv * sizeof(glm::vec2)), g.uv.data(), GL_STATIC_DRAW);
    glEnableVertexAttribArray(2); glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, sizeof(glm::vec2), nullptr);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g.ibo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, GLsizeiptr(g.idx.size() * sizeof(uint32_t)), g.idx.data(), GL_STATIC_DRAW);
    if (g.strain.size() == nv) {   // fit map attribute (engine garments)
        glGenBuffers(1, &g.vboStrain);
        glBindBuffer(GL_ARRAY_BUFFER, g.vboStrain);
        glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(nv * sizeof(float)), g.strain.data(), GL_STATIC_DRAW);
        glEnableVertexAttribArray(3); glVertexAttribPointer(3, 1, GL_FLOAT, GL_FALSE, sizeof(float), nullptr);
    }
    glBindBuffer(GL_ARRAY_BUFFER, g.vboClearance);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(nv * 2 * sizeof(float)), nullptr, GL_DYNAMIC_DRAW);
    glEnableVertexAttribArray(4); glVertexAttribPointer(4, 2, GL_FLOAT, GL_FALSE, 2 * sizeof(float), nullptr);
    glBindVertexArray(0);

    // 3D colour-coded seam buffers
    if (!g.seamEdges.empty()) {
        glGenVertexArrays(1, &g.vaoSeam);
        glGenBuffers(1, &g.vboSeam);
        glBindVertexArray(g.vaoSeam);
        glBindBuffer(GL_ARRAY_BUFFER, g.vboSeam);
        glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(g.seamEdges.size() * 2 * 6 * sizeof(float)), nullptr, GL_DYNAMIC_DRAW);
        glEnableVertexAttribArray(0); glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 6 * sizeof(float), reinterpret_cast<void*>(0));
        glEnableVertexAttribArray(1); glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 6 * sizeof(float), reinterpret_cast<void*>(3 * sizeof(float)));
        glBindVertexArray(0);
    }
    // clo3d GarmentDetails buffers (buttons, rivets, topstitching, belt loops)
    if (!g.detailIdx.empty() && !g.detailAnchorVert.empty()) {
        const size_t dv = g.detailAnchorVert.size();
        glGenVertexArrays(1, &g.vaoDet);
        glGenBuffers(1, &g.vboDetDyn); glGenBuffers(1, &g.vboDetCol); glGenBuffers(1, &g.iboDet);
        glBindVertexArray(g.vaoDet);
        glBindBuffer(GL_ARRAY_BUFFER, g.vboDetDyn);
        glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(dv * 6 * sizeof(float)), nullptr, GL_DYNAMIC_DRAW);
        glEnableVertexAttribArray(0); glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 6 * sizeof(float), reinterpret_cast<void*>(0));
        glEnableVertexAttribArray(1); glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 6 * sizeof(float), reinterpret_cast<void*>(3 * sizeof(float)));
        std::vector<float> cb(dv * 3, 0.5f);
        for (size_t i = 0; i < dv && i < g.detailCol.size(); ++i) { cb[i * 3] = g.detailCol[i].x; cb[i * 3 + 1] = g.detailCol[i].y; cb[i * 3 + 2] = g.detailCol[i].z; }
        glBindBuffer(GL_ARRAY_BUFFER, g.vboDetCol);
        glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(cb.size() * sizeof(float)), cb.data(), GL_STATIC_DRAW);
        glEnableVertexAttribArray(2); glVertexAttribPointer(2, 3, GL_FLOAT, GL_FALSE, 3 * sizeof(float), nullptr);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g.iboDet);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, GLsizeiptr(g.detailIdx.size() * sizeof(uint32_t)), g.detailIdx.data(), GL_STATIC_DRAW);
        glBindVertexArray(0);
    }

    // Build topology adjacency: unique edges with opposite vertices for XPBD stretch/shear + analytic dihedral bending
    struct EdgeRec { uint32_t a, b; int opp0 = -1, opp1 = -1; float area = 0.0f; };
    std::vector<EdgeRec> erec;
    erec.reserve(g.idx.size());
    auto triUvArea = [&](uint32_t i0, uint32_t i1, uint32_t i2) -> float {
        const glm::vec2 d1 = g.uv[i1] - g.uv[i0], d2 = g.uv[i2] - g.uv[i0];
        return 0.5f * std::abs(d1.x * d2.y - d1.y * d2.x);
    };
    for (size_t t = 0; t + 2 < g.idx.size(); t += 3) {
        const uint32_t i0 = g.idx[t], i1 = g.idx[t + 1], i2 = g.idx[t + 2];
        const float ta = std::max(1e-6f, triUvArea(i0, i1, i2));
        const uint32_t vs[3] = {i0, i1, i2};
        for (int k = 0; k < 3; ++k) {
            const uint32_t u = vs[k], v = vs[(k + 1) % 3], opp = vs[(k + 2) % 3];
            EdgeRec r{std::min(u, v), std::max(u, v), int(opp), -1, ta};
            erec.push_back(r);
        }
    }
    std::sort(erec.begin(), erec.end(), [](const EdgeRec& x, const EdgeRec& y) {
        return x.a != y.a ? x.a < y.a : x.b < y.b;
    });

    g.edges.clear();
    g.clothEdges.clear();
    g.clothBends.clear();
    for (size_t i = 0; i < erec.size();) {
        const uint32_t a = erec[i].a, b = erec[i].b;
        int opp0 = erec[i].opp0, opp1 = -1;
        float tribArea = erec[i].area;
        size_t j = i + 1;
        while (j < erec.size() && erec[j].a == a && erec[j].b == b) {
            if (opp1 < 0 && erec[j].opp0 != opp0) opp1 = erec[j].opp0;
            tribArea += erec[j].area;
            ++j;
        }
        g.edges.push_back({a, b});
        const glm::vec2 duv = g.uv[b] - g.uv[a];
        const float uvLen = glm::length(duv);
        const float restL = (uvLen > 1e-4f && uvLen < 0.35f) ? uvLen : 0.0f;   // 0 -> fill from first target pose
        float kMat = std::max(120.0f, g.stretchStiffness);
        if (uvLen > 1e-4f) {
            // orthotropic bias softening (~0.35x at 45 deg diagonal) for natural fabric drape folds
            const float c = std::abs(duv.x) / uvLen, s = std::abs(duv.y) / uvLen;
            const float shearBlend = 2.0f * c * s;
            kMat *= (1.0f - 0.62f * shearBlend);
        }
        const float lRef = std::max(0.012f, restL > 0.0f ? restL : 0.025f);
        const float comp = (lRef * lRef) / std::max(1e-3f, kMat * std::max(1e-5f, tribArea));
        g.clothEdges.push_back({a, b, restL, comp});
        if (opp0 >= 0 && opp1 >= 0 && !g.procedural) {
            const float hAvg = std::max(0.008f, tribArea / std::max(0.004f, lRef));
            const float bendComp = hAvg / std::max(1e-7f, g.bendingStiffness * lRef);
            g.clothBends.push_back({a, b, uint32_t(opp0), uint32_t(opp1), 0.0f, 0.0f, bendComp});
        }
        i = j;
    }
    g.vertArea.assign(nv, 0.0f);
    for (size_t t = 0; t + 2 < g.idx.size(); t += 3) {
        const uint32_t i0 = g.idx[t], i1 = g.idx[t + 1], i2 = g.idx[t + 2];
        const float third = std::max(1e-6f, triUvArea(i0, i1, i2)) / 3.0f;
        g.vertArea[i0] += third; g.vertArea[i1] += third; g.vertArea[i2] += third;
    }
    g.freedom.assign(nv, 1.0f);
    g.pinWeight.clear();
    g.clothTethers.clear();
}

void BodySystem::rebuildCapsuleRadii() {
    // 22 inscribed capsules: twin torso columns + collar/arm/leg + ankle/instep caps for natural drape without shoulder puff.
    static const struct { int ja, jb; float xOff, minR, maxR; } kCaps[22] = {
        {0, 3, -0.055f, 0.060f, 0.090f}, {0, 3, +0.055f, 0.060f, 0.090f},   // lower torso L/R
        {3, 6, -0.055f, 0.058f, 0.088f}, {3, 6, +0.055f, 0.058f, 0.088f},   // mid torso L/R
        {6, 9, -0.058f, 0.060f, 0.094f}, {6, 9, +0.058f, 0.060f, 0.094f},   // upper chest L/R
        {9, 12, 0.0f, 0.042f, 0.064f},   {12, 15, 0.0f, 0.072f, 0.098f},     // neck & head
        {9, 13, 0.0f, 0.044f, 0.062f},   {9, 14, 0.0f, 0.044f, 0.062f},      // left/right collars
        {16, 18, 0.0f, 0.036f, 0.056f},  {18, 20, 0.0f, 0.028f, 0.046f},  {20, 22, 0.0f, 0.022f, 0.036f}, // L arm
        {17, 19, 0.0f, 0.036f, 0.056f},  {19, 21, 0.0f, 0.028f, 0.046f},  {21, 23, 0.0f, 0.022f, 0.036f}, // R arm
        {1, 4, 0.0f, 0.064f, 0.098f},    {4, 7, 0.0f, 0.044f, 0.064f},       // L leg (thigh, calf)
        {2, 5, 0.0f, 0.064f, 0.098f},    {5, 8, 0.0f, 0.044f, 0.064f},       // R leg (thigh, calf)
        {7, 10, 0.0f, 0.032f, 0.044f},   {8, 11, 0.0f, 0.032f, 0.044f}       // L/R ankle & instep foot caps
    };
    const auto& vs = smpl_.v_shaped;
    const auto& J = smpl_.joints;
    if (vs.size() < size_t(kV) * 3 || J.size() < size_t(kJ) * 3) return;
    auto jp = [&](int j) { return glm::vec3(J[size_t(j) * 3], J[size_t(j) * 3 + 1], J[size_t(j) * 3 + 2]); };
    std::vector<float> ds;
    ds.reserve(600);
    for (int s = 0; s < 22; ++s) {
        const int ja = kCaps[s].ja, jb = kCaps[s].jb;
        const glm::vec3 off(kCaps[s].xOff, 0.0f, 0.0f);
        capDefs_[size_t(s)] = {ja, jb, 0.5f * (kCaps[s].minR + kCaps[s].maxR), off};
        const glm::vec3 a = jp(ja) + off, b = jp(jb) + off, ab = b - a;
        const float ab2 = std::max(1e-8f, glm::dot(ab, ab));
        ds.clear();
        for (int v = 0; v < kV; ++v) {
            const float w = smpl_.weights[size_t(v) * kJ + size_t(ja)] + smpl_.weights[size_t(v) * kJ + size_t(jb)];
            if (w < 0.45f) continue;
            const glm::vec3 p(vs[size_t(v) * 3], vs[size_t(v) * 3 + 1], vs[size_t(v) * 3 + 2]);
            if (kCaps[s].xOff < -0.01f && p.x > 0.02f) continue;
            if (kCaps[s].xOff > +0.01f && p.x < -0.02f) continue;
            const float u = glm::dot(p - a, ab) / ab2;
            if (u < -0.05f || u > 1.05f) continue;
            const glm::vec3 cp = a + std::clamp(u, 0.0f, 1.0f) * ab;
            ds.push_back(glm::length(p - cp));
        }
        if (!ds.empty()) {
            std::sort(ds.begin(), ds.end());
            // 44th pct lower torso/hip, 35th pct collar, 45th pct upper arm, 62nd pct thigh/calf, 55th pct ankle/instep
            size_t pctNum = 38;
            if (s >= 20) pctNum = 55;
            else if (s >= 16) pctNum = 62;
            else if (s == 10 || s == 13) pctNum = 45;
            else if (s == 8 || s == 9) pctNum = 35;
            else if (s <= 1) pctNum = 44;
            const size_t pct = (ds.size() * pctNum) / 100;
            capDefs_[size_t(s)].radius = std::clamp(ds[std::min(pct, ds.size() - 1)], kCaps[s].minR, kCaps[s].maxR);
        }
    }
}

void BodySystem::updateGarments() {
    bool any = false;
    for (const BodyGarment& g : garments_) any |= g.visible;
    if (!any || posed_.pos.empty()) return;
    auto t0 = Clock::now();
    const auto& F = smpl_.faces;
    const size_t nf = F.size() / 3;
    std::vector<TriFrame> frames(nf);
    #pragma omp parallel for schedule(static)
    for (long t = 0; t < long(nf); ++t) frames[size_t(t)] = triFrame(posed_.pos.data(), &F[size_t(t) * 3]);
    if (faceAdj_.empty()) {   // triangle 1-ring (shared vertex) for dilating the cover map
        std::vector<std::vector<int>> vf(static_cast<size_t>(kV));
        for (size_t t = 0; t < nf; ++t) for (int k = 0; k < 3; ++k) vf[F[t * 3 + size_t(k)]].push_back(int(t));
        faceAdj_.resize(nf);
        for (size_t t = 0; t < nf; ++t)
            for (int k = 0; k < 3; ++k)
                for (int u : vf[F[t * 3 + size_t(k)]])
                    if (u != int(t) && std::find(faceAdj_[t].begin(), faceAdj_[t].end(), u) == faceAdj_[t].end()) faceAdj_[t].push_back(u);
    }
    const float kOut = 0.0055f;   // keep the cloth >= 5.5 mm outside its anchor surface
    std::vector<float> cover(nf, 1e9f), cover2(nf);
    std::vector<int> order;
    for (size_t gi = 0; gi < garments_.size(); ++gi) {
        if (garments_[gi].visible) order.push_back(int(gi));
        else garments_[gi].simInit = false;   // re-seed dynamics cleanly when worn again
    }
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return garments_[size_t(a)].layer > garments_[size_t(b)].layer; });
    int coverLayer = -1;
    int dilatedFor = 1 << 30;
    for (int gi : order) {
        BodyGarment& g = garments_[size_t(gi)];
        const bool tuck = coverLayer > g.layer;
        if (tuck && dilatedFor != g.layer) {
            dilatedFor = g.layer;
            for (size_t t = 0; t < nf; ++t) {
                float m = cover[t];
                for (int u : faceAdj_[t]) m = std::min(m, cover[size_t(u)]);
                cover2[t] = m;
            }
            cover.swap(cover2);
        }
        const size_t nv = g.pos.size();
        const bool hadTarget = (g.target.size() == nv && g.simInit);
        if (g.target.size() != nv) { g.target.assign(nv, glm::vec3(0.0f)); g.bodyN.assign(nv, glm::vec3(0, 1, 0)); g.bodyD.assign(nv, 0.0f); }
        if (g.coverD.size() != nv) g.coverD.assign(nv, 1e9f);
        std::vector<float> sdOut(nv), jump2(nv, 0.0f);
        #pragma omp parallel for schedule(static)
        for (long i = 0; i < long(nv); ++i) {
            glm::vec3 p(0.0f);
            for (int a = 0; a < BodyGarment::kAnchors; ++a) {
                const TriFrame& fr = frames[size_t(g.anchorTri[size_t(i)][size_t(a)])];
                const glm::vec3& l = g.anchorLocal[size_t(i)][size_t(a)];
                p += g.anchorW[size_t(i)][size_t(a)] * (fr.c + l.x * fr.e1 + l.y * fr.e2 + l.z * fr.n);
            }
            const int t0i = g.anchorTri[size_t(i)][0];
            const TriFrame& f0 = frames[size_t(t0i)];
            float sd = glm::dot(p - f0.c, f0.n);
            if (sd < kOut && g.anchorLocal[size_t(i)][0].z > -0.01f) { p += f0.n * (kOut - sd); sd = kOut; }
            g.coverD[size_t(i)] = 1e9f;
            if (tuck && cover[size_t(t0i)] < 1e8f) {
                const float lim = std::max(kOut, cover[size_t(t0i)] - 0.006f);
                if (sd > lim) { p -= f0.n * (sd - lim); sd = lim; }
                g.coverD[size_t(i)] = glm::dot(f0.n, f0.c - headAlign_) + lim;
            }
            sdOut[size_t(i)] = sd;
            const glm::vec3 newTgt = p - headAlign_;
            if (hadTarget) {
                const glm::vec3 jd = newTgt - g.target[size_t(i)];
                jump2[size_t(i)] = glm::dot(jd, jd);
            }
            g.target[size_t(i)] = newTgt;
            g.bodyN[size_t(i)] = f0.n;
            g.bodyD[size_t(i)] = glm::dot(f0.n, f0.c - headAlign_) + kOut;   // strict minimum skin-clearance plane
        }
        float maxJump2 = 0.0f;
        for (float j2 : jump2) maxJump2 = std::max(maxJump2, j2);
        const float snapAt = clothCarry > 0.0f ? 0.8f : 0.14f;   // carried cloth follows a fast limb; only a cut re-seeds it
        const bool poseSnap = hadTarget && (maxJump2 > snapAt * snapAt);
        // Initialise anatomical structural pins (collar/shoulders OR waistband ONLY — rest is completely free draped cloth!)
        if (g.pinWeight.size() != nv) {
            g.pinWeight.assign(nv, 0.0f);
            g.freedom.assign(nv, 1.0f);
            if (nv > 0) {
                float minY = g.target[0].y, maxY = g.target[0].y;
                for (size_t i = 1; i < nv; ++i) { minY = std::min(minY, g.target[i].y); maxY = std::max(maxY, g.target[i].y); }
                const float spanY = std::max(0.05f, maxY - minY);
                const std::string nm = g.engineKind.empty() ? g.name : g.engineKind;
                const bool isTop = (g.layer >= 2 || nm == "tee" || nm == "blouse" || nm == "setin_tee" || nm == "fitted_tee" || nm == "school_uniform");
                const bool isUnder = (g.layer == 0 || nm == "briefs" || nm == "boxer_briefs");
                const glm::vec3 pelv = jointWorld(0);
                std::vector<uint32_t> pinIdx;
                for (size_t i = 0; i < nv; ++i) {
                    const float hNorm = (g.target[i].y - minY) / spanY;   // 0 hem .. 1 top edge
                    const float latX = std::abs(g.target[i].x - pelv.x);
                    float pw = 0.0f;
                    if (isUnder) {
                        pw = (hNorm > 0.72f) ? 0.85f : 0.18f;
                    } else if (isTop) {
                        // Collar + inner clavicle shoulder yoke pinned; outer deltoids & sleeves pivot freely in motion
                        if (hNorm > 0.88f && latX < 0.165f) pw = 0.92f;
                        else if (hNorm > 0.82f && latX < 0.175f) pw = ((hNorm - 0.82f) / 0.06f) * 0.45f;
                    } else {
                        // Skirt / jeans / shorts: full 360° top waistband ring seated on waist; hips/thighs/hem 100% free
                        if (hNorm > 0.93f) pw = 0.94f;
                        else if (hNorm > 0.87f) pw = ((hNorm - 0.87f) / 0.06f) * 0.55f;
                        else if (nm == "jeans" && hNorm > 0.80f) pw = 0.20f;
                    }
                    g.pinWeight[i] = pw;
                    g.freedom[i] = std::clamp(1.0f - pw, 0.05f, 1.0f);
                    if (pw >= 0.45f) pinIdx.push_back(uint32_t(i));
                }
                // Automatic cross-panel seam stitching: SewnGarmentBuilder exports disconnected triangle islands per
                // pattern piece, so stitch adjacent boundary vertices within 18 mm across different panel islands.
                g.clothSeams.clear();
                if (!g.procedural) {
                    std::vector<uint32_t> parent(nv);
                    for (size_t i = 0; i < nv; ++i) parent[i] = uint32_t(i);
                    auto findP = [&](uint32_t x) {
                        while (parent[x] != x) { parent[x] = parent[parent[x]]; x = parent[x]; }
                        return x;
                    };
                    std::vector<uint64_t> edgeKeys;
                    edgeKeys.reserve(g.idx.size());
                    for (size_t t = 0; t + 2 < g.idx.size(); t += 3) {
                        const uint32_t vs[3] = {g.idx[t], g.idx[t + 1], g.idx[t + 2]};
                        for (int k = 0; k < 3; ++k) {
                            const uint32_t a = vs[k], b = vs[(k + 1) % 3];
                            if (a >= nv || b >= nv) continue;
                            const uint32_t ra = findP(a), rb = findP(b);
                            if (ra != rb) parent[rb] = ra;
                            const uint32_t lo = std::min(a, b), hi = std::max(a, b);
                            edgeKeys.push_back((uint64_t(lo) << 32) | uint64_t(hi));
                        }
                    }
                    std::sort(edgeKeys.begin(), edgeKeys.end());
                    std::vector<uint8_t> isBnd(nv, 0);
                    for (size_t k = 0; k < edgeKeys.size();) {
                        size_t k2 = k + 1;
                        while (k2 < edgeKeys.size() && edgeKeys[k2] == edgeKeys[k]) ++k2;
                        if (k2 - k == 1) {
                            isBnd[size_t(edgeKeys[k] >> 32)] = 1;
                            isBnd[size_t(edgeKeys[k] & 0xffffffffu)] = 1;
                        }
                        k = k2;
                    }
                    std::vector<uint32_t> comp(nv);
                    std::vector<uint32_t> bndVerts;
                    bndVerts.reserve(nv / 3);
                    for (size_t i = 0; i < nv; ++i) {
                        comp[i] = findP(uint32_t(i));
                        if (isBnd[i]) bndVerts.push_back(uint32_t(i));
                    }
                    // Seams sewn within one piece (darts) join two boundary runs of the same island, so the
                    // cross-island search below never sees them and a dart opened as a slit once the cloth moved.
                    // The engine's seam edges mark the sewn boundary (their seam ids differ between a dart's two
                    // legs, so they cannot pair them); a same-island pair counts when both ends are on that
                    // boundary, are not mesh neighbours and coincide in the fitted shape (the fit sews them shut).
                    std::vector<uint8_t> onSeam(nv, 0);
                    for (const auto& se : g.seamEdges) {
                        if (se.a < nv) onSeam[se.a] = 1;
                        if (se.b < nv) onSeam[se.b] = 1;
                    }
                    auto meshEdge = [&](uint32_t a, uint32_t b) {
                        const uint64_t key = (uint64_t(std::min(a, b)) << 32) | uint64_t(std::max(a, b));
                        return std::binary_search(edgeKeys.begin(), edgeKeys.end(), key);
                    };
                    constexpr float kDartD2 = 0.0015f * 0.0015f;
                    std::vector<uint64_t> seamPairs;
                    for (uint32_t u : bndVerts) {
                        const glm::vec3 pu = g.target[u];
                        if (onSeam[u]) {
                            float dBest = kDartD2;
                            int dV = -1;
                            for (uint32_t v : bndVerts) {
                                if (v == u || comp[v] != comp[u]) continue;
                                const glm::vec3 d = g.target[v] - pu;
                                const float d2 = glm::dot(d, d);
                                if (d2 < dBest && onSeam[v] && !meshEdge(u, v)) { dBest = d2; dV = int(v); }
                            }
                            if (dV >= 0) {
                                const uint32_t lo = std::min(u, uint32_t(dV)), hi = std::max(u, uint32_t(dV));
                                seamPairs.push_back((uint64_t(lo) << 32) | uint64_t(hi));
                            }
                        }
                        float bestD2 = 0.018f * 0.018f;
                        uint32_t bestC = comp[u];
                        int bestV = -1;
                        for (uint32_t v : bndVerts) {
                            if (comp[v] == comp[u]) continue;
                            const glm::vec3 d = g.target[v] - pu;
                            const float d2 = glm::dot(d, d);
                            if (d2 < bestD2) { bestD2 = d2; bestV = int(v); bestC = comp[v]; }
                        }
                        if (bestV >= 0) {
                            // Only add a second stitch if it is genuinely coincident (< 8 mm), avoiding diagonal stretch fights
                            const float rMax = std::min(0.008f, std::sqrt(bestD2) * 1.35f + 0.002f);
                            const float rMax2 = rMax * rMax;
                            int secondV = -1;
                            float secondD2 = rMax2;
                            for (uint32_t v : bndVerts) {
                                if (comp[v] != bestC || int(v) == bestV) continue;
                                const glm::vec3 d = g.target[v] - pu;
                                const float d2 = glm::dot(d, d);
                                if (d2 < secondD2) { secondD2 = d2; secondV = int(v); }
                            }
                            auto addPair = [&](uint32_t a, uint32_t b) {
                                const uint32_t lo = std::min(a, b), hi = std::max(a, b);
                                seamPairs.push_back((uint64_t(lo) << 32) | uint64_t(hi));
                            };
                            addPair(u, uint32_t(bestV));
                            if (secondV >= 0) addPair(u, uint32_t(secondV));
                        }
                    }
                    std::sort(seamPairs.begin(), seamPairs.end());
                    seamPairs.erase(std::unique(seamPairs.begin(), seamPairs.end()), seamPairs.end());
                    {   // which seam vertices are drawn as one point: nearest pairs first, at most four per point
                        std::vector<std::pair<float, uint64_t>> byDist;
                        for (uint64_t pk : seamPairs)
                            byDist.push_back({glm::length(g.target[uint32_t(pk >> 32)] - g.target[uint32_t(pk & 0xffffffffu)]), pk});
                        std::sort(byDist.begin(), byDist.end());
                        std::vector<uint32_t> up(nv), count(nv, 1);
                        for (size_t i = 0; i < nv; ++i) up[i] = uint32_t(i);
                        auto top = [&](uint32_t x) { while (up[x] != x) x = up[x]; return x; };
                        g.seamWeld.clear();
                        for (const auto& [dist, pk] : byDist) {
                            const uint32_t ra = top(uint32_t(pk >> 32)), rb = top(uint32_t(pk & 0xffffffffu));
                            if (ra == rb || count[ra] + count[rb] > 4) continue;
                            up[rb] = ra; count[ra] += count[rb];
                        }
                        for (size_t i = 0; i < nv; ++i) if (top(uint32_t(i)) != i) g.seamWeld.push_back({top(uint32_t(i)), uint32_t(i)});
                        std::sort(g.seamWeld.begin(), g.seamWeld.end());
                    }
                    std::vector<uint64_t> placketPairs;
                    if (isTop && (nm == "blouse" || nm == "school_uniform")) {
                        // Button-placket closure across front blouse halves below the collar notch (eliminates chest diamond holes)
                        for (uint32_t u : bndVerts) {
                            const glm::vec3 pu = g.target[u];
                            const float hU = (pu.y - minY) / spanY;
                            if (hU < 0.04f || hU > 0.87f || std::abs(pu.x - pelv.x) > 0.035f || pu.z <= pelv.z + 0.02f) continue;
                            float bestD2 = 0.028f * 0.028f;
                            int bestV = -1;
                            for (uint32_t v : bndVerts) {
                                if (comp[v] == comp[u]) continue;
                                const glm::vec3 pv = g.target[v];
                                if (std::abs(pv.x - pelv.x) > 0.035f || pv.z <= pelv.z + 0.02f || std::abs(pv.y - pu.y) > 0.010f) continue;
                                const glm::vec3 d = pv - pu;
                                const float d2 = glm::dot(d, d);
                                if (d2 < bestD2) { bestD2 = d2; bestV = int(v); }
                            }
                            if (bestV >= 0) {
                                const uint32_t lo = std::min(u, uint32_t(bestV)), hi = std::max(u, uint32_t(bestV));
                                placketPairs.push_back((uint64_t(lo) << 32) | uint64_t(hi));
                            }
                        }
                        std::sort(placketPairs.begin(), placketPairs.end());
                        placketPairs.erase(std::unique(placketPairs.begin(), placketPairs.end()), placketPairs.end());
                    }
                    g.clothSeams.reserve(seamPairs.size() + placketPairs.size());
                    for (uint64_t pk : seamPairs) {
                        const uint32_t a = uint32_t(pk >> 32), b = uint32_t(pk & 0xffffffffu);
                        const float d = glm::length(g.target[b] - g.target[a]);
                        g.clothSeams.push_back({a, b, (d <= 0.003f ? 0.0f : d)});
                    }
                    // Snap matched placket pairs 1-to-1 shut before computing rest lengths so clothEdges have zero opening strain
                    std::vector<uint8_t> placketSnapped(nv, 0);
                    for (uint64_t pk : placketPairs) {
                        const uint32_t a = uint32_t(pk >> 32), b = uint32_t(pk & 0xffffffffu);
                        if (!placketSnapped[a] && !placketSnapped[b]) {
                            const glm::vec3 mid = 0.5f * (g.target[a] + g.target[b]);
                            g.target[a] = g.target[b] = mid;
                            if (a < g.simPos.size() && b < g.simPos.size()) g.simPos[a] = g.simPos[b] = mid;
                            if (a < g.simPrev.size() && b < g.simPrev.size()) g.simPrev[a] = g.simPrev[b] = mid;
                            placketSnapped[a] = placketSnapped[b] = 1;
                        }
                        bool updated = false;
                        for (auto& cs : g.clothSeams) {
                            if ((cs.a == a && cs.b == b) || (cs.a == b && cs.b == a)) { cs.restLen = 0.0f; updated = true; break; }
                        }
                        if (!updated) g.clothSeams.push_back({a, b, 0.0f});
                    }
                }
                // Cross-seam rest length guard & bend compliance initialised after placket closure
                for (auto& ce : g.clothEdges) {
                    const float tLen = glm::length(g.target[ce.b] - g.target[ce.a]);
                    if (ce.restLen <= 1e-5f || ce.restLen < 0.80f * tLen || ce.restLen > 1.25f * tLen ||
                        (isTop && (nm == "blouse" || nm == "school_uniform")))
                        ce.restLen = std::max(1e-4f, tLen);
                }
                for (auto& cb : g.clothBends) {
                    const float bd = std::max(1e-4f, glm::length(g.target[cb.p4] - g.target[cb.p3]));
                    cb.restDist = bd;
                    cb.compliance = (bd * bd) / std::max(1e-4f, g.bendingStiffness * 3.2e5f * std::max(0.01f, bd));
                }
                g.calmRefPos.clear();
                g.clothTethers.clear();
                if (!pinIdx.empty()) {
                    for (size_t i = 0; i < nv; ++i) {
                        if (g.pinWeight[i] >= 0.45f) continue;
                        uint32_t bestA = pinIdx[0];
                        float bestD = 1e9f;
                        for (uint32_t pIdx : pinIdx) {
                            const float d = glm::length(g.target[i] - g.target[pIdx]);
                            if (d < bestD) { bestD = d; bestA = pIdx; }
                        }
                        if (bestD > 0.02f && bestD < 1.8f) g.clothTethers.push_back({uint32_t(i), bestA, bestD * 1.12f + 0.025f});
                    }
                }
                // Build true open hem edges (boundary edges not closed by clothSeams or seamEdges) + rolled hem VAO
                if (!g.procedural && g.hemEdges.empty() && g.name != "shoes") {
                    std::vector<uint8_t> seamed(nv, 0);
                    for (const auto& cs : g.clothSeams) {
                        if (cs.a < nv) seamed[cs.a] = 1;
                        if (cs.b < nv) seamed[cs.b] = 1;
                    }
                    std::vector<uint64_t> allE;
                    allE.reserve(g.idx.size());
                    for (size_t t = 0; t + 2 < g.idx.size(); t += 3) {
                        const uint32_t vs[3] = {g.idx[t], g.idx[t + 1], g.idx[t + 2]};
                        for (int k = 0; k < 3; ++k) {
                            uint32_t a = vs[k], b = vs[(k + 1) % 3];
                            if (a >= nv || b >= nv) continue;
                            allE.push_back((uint64_t(std::min(a, b)) << 32) | uint64_t(std::max(a, b)));
                        }
                    }
                    std::sort(allE.begin(), allE.end());
                    for (size_t k = 0; k < allE.size();) {
                        size_t k2 = k + 1;
                        while (k2 < allE.size() && allE[k2] == allE[k]) ++k2;
                        if (k2 - k == 1) {
                            const uint32_t a = uint32_t(allE[k] >> 32), b = uint32_t(allE[k] & 0xffffffffu);
                            if (!g.saree.enabled && g.name.find("(Tie)") == std::string::npos && !seamed[a] && !seamed[b]) g.hemEdges.push_back({a, b});
                        }
                        k = k2;
                    }
                    if (!g.hemEdges.empty()) {
                        const size_t nq = g.hemEdges.size();
                        std::vector<uint32_t> hi(nq * 6);
                        for (size_t i = 0; i < nq; ++i) {
                            const uint32_t b = uint32_t(i * 4);
                            hi[i * 6 + 0] = b; hi[i * 6 + 1] = b + 1; hi[i * 6 + 2] = b + 2;
                            hi[i * 6 + 3] = b + 1; hi[i * 6 + 4] = b + 3; hi[i * 6 + 5] = b + 2;
                        }
                        glGenVertexArrays(1, &g.vaoHem);
                        glGenBuffers(1, &g.vboHem);
                        glGenBuffers(1, &g.iboHem);
                        glBindVertexArray(g.vaoHem);
                        glBindBuffer(GL_ARRAY_BUFFER, g.vboHem);
                        glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(nq * 4 * 10 * sizeof(float)), nullptr, GL_DYNAMIC_DRAW);
                        glEnableVertexAttribArray(0); glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 10 * sizeof(float), reinterpret_cast<void*>(0));
                        glEnableVertexAttribArray(1); glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 10 * sizeof(float), reinterpret_cast<void*>(3 * sizeof(float)));
                        glEnableVertexAttribArray(2); glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, 10 * sizeof(float), reinterpret_cast<void*>(6 * sizeof(float)));
                        glDisableVertexAttribArray(3);
                        glEnableVertexAttribArray(4); glVertexAttribPointer(4, 2, GL_FLOAT, GL_FALSE, 10 * sizeof(float), reinterpret_cast<void*>(8 * sizeof(float)));
                        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g.iboHem);
                        glBufferData(GL_ELEMENT_ARRAY_BUFFER, GLsizeiptr(hi.size() * sizeof(uint32_t)), hi.data(), GL_STATIC_DRAW);
                        glBindVertexArray(0);
                    }
                }
            }
        }
        for (size_t i = 0; i < nv; ++i) {
            const size_t t = size_t(g.anchorTri[i][0]);
            cover[t] = std::min(cover[t], sdOut[i]);
        }
        coverLayer = std::max(coverLayer, g.layer);
        glm::vec3 pinCtr(0.0f);
        size_t pinCnt = 0;
        for (size_t i = 0; i < nv; ++i) {
            if (g.pinWeight.size() == nv && g.pinWeight[i] >= 0.45f) { pinCtr += g.target[i]; ++pinCnt; }
        }
        if (pinCnt == 0 && nv > 0) { for (const auto& tp : g.target) pinCtr += tp; pinCnt = nv; }
        if (pinCnt > 0) pinCtr /= float(pinCnt);

        const bool liveOwned = (liveSim_ && !g.engineInstance.empty() && g.simVertexEnd > g.simVertexBegin && g.simInit);
        if (show3DArrangement) {
            uploadGarment(g, g.target);
            g.prevPinCenter = pinCtr;
            g.hasPrevPinCenter = (pinCnt > 0);
        } else if (liveOwned) {
            if (!clothDynamics) uploadGarment(g, g.simPos);
            g.prevPinCenter = pinCtr;
            g.hasPrevPinCenter = (pinCnt > 0);
        } else if (!clothDynamics || !g.simInit || !g.dynamic || poseSnap) {
            g.simPos = g.target;
            g.simPrev = g.target;
            g.carryPos.clear();
            g.simInit = clothDynamics && g.dynamic;
            g.prevPinCenter = pinCtr;
            g.hasPrevPinCenter = (pinCnt > 0);
            if (!clothDynamics) relaxBound(g, g.simPos);
            uploadGarment(g, g.simPos);
        } else if (g.hasPrevPinCenter && pinCnt > 0 && clothCarry <= 0.0f) {
            const glm::vec3 jump = pinCtr - g.prevPinCenter;
            const float jLen = glm::length(jump);
            if (jLen > 0.14f) {
                g.simPos = g.target;
                g.simPrev = g.target;
            } else if (jLen > 0.03f) {
                for (size_t i = 0; i < g.simPos.size(); ++i) {
                    g.simPos[i] += jump;
                    g.simPrev[i] += jump;
                }
            }
            g.prevPinCenter = pinCtr;
        } else {
            g.prevPinCenter = pinCtr;
            g.hasPrevPinCenter = (pinCnt > 0);
        }
    }
    lastGarmentMs = msSince(t0);
}

void BodySystem::uploadGarment(BodyGarment& g, const std::vector<glm::vec3>& fit) {
    const size_t nv = fit.size();
    if (nv == 0 || g.vboDyn == 0) return;
    g.fitPos = fit;
    g.uploaded = true;
    g.pos = fit;
    for (size_t k = 0; k < g.seamWeld.size();) {   // pairs are grouped by their first vertex
        const uint32_t a = g.seamWeld[k][0];
        size_t e = k;
        glm::vec3 sum = fit[a];
        while (e < g.seamWeld.size() && g.seamWeld[e][0] == a) sum += fit[g.seamWeld[e++][1]];
        sum /= float(e - k + 1);
        g.pos[a] = sum;
        for (; k < e; ++k) g.pos[g.seamWeld[k][1]] = sum;
    }
    clearNeck(g, g.pos);
    const std::vector<glm::vec3>& P = g.pos;
    if (g.nrm.size() != nv) g.nrm.assign(nv, glm::vec3(0.0f));
    else std::fill(g.nrm.begin(), g.nrm.end(), glm::vec3(0.0f));
    for (size_t t = 0; t + 2 < g.idx.size(); t += 3) {
        const uint32_t ia = g.idx[t], ib = g.idx[t + 1], ic = g.idx[t + 2];
        if (ia >= nv || ib >= nv || ic >= nv) continue;
        const glm::vec3 &a = P[ia], &b = P[ib], &c = P[ic];
        const glm::vec3 n = glm::cross(b - a, c - a);
        g.nrm[ia] += n; g.nrm[ib] += n; g.nrm[ic] += n;
    }
    std::vector<float> buf(nv * 6);
    for (size_t i = 0; i < nv; ++i) {
        const float l = glm::length(g.nrm[i]);
        g.nrm[i] = l > 1e-12f ? g.nrm[i] / l : glm::vec3(0, 1, 0);
    }
    if (!g.procedural && !g.clothEdges.empty()) {
        std::vector<glm::vec3> nSm = g.nrm;
        for (const auto& ce : g.clothEdges) {
            if (ce.a < nv && ce.b < nv) {
                nSm[ce.a] += 0.25f * g.nrm[ce.b];
                nSm[ce.b] += 0.25f * g.nrm[ce.a];
            }
        }
        for (size_t i = 0; i < nv; ++i) {
            const float l = glm::length(nSm[i]);
            if (l > 1e-8f) g.nrm[i] = nSm[i] / l;
        }
    }
    for (const auto& cs : g.clothSeams) {
        if (cs.restLen <= 0.018f && cs.a < nv && cs.b < nv) {
            const glm::vec3 avg = g.nrm[cs.a] + g.nrm[cs.b];
            const float al = glm::length(avg);
            if (al > 1e-8f) g.nrm[cs.a] = g.nrm[cs.b] = avg / al;
        }
    }
    for (size_t i = 0; i < nv; ++i) {
        const glm::vec3& n = g.nrm[i];
        for (int k = 0; k < 3; ++k) { buf[i * 6 + size_t(k)] = P[i][k]; buf[i * 6 + 3 + size_t(k)] = n[k]; }
    }
    glBindBuffer(GL_ARRAY_BUFFER, g.vboDyn);
    glBufferSubData(GL_ARRAY_BUFFER, 0, GLsizeiptr(buf.size() * sizeof(float)), buf.data());

    // Smooth vertex fold concavity AO across 1-ring cloth edges (no faceted wireframe striping)
    g.foldAO.assign(nv, 1.0f);
    if (!g.procedural && !g.clothEdges.empty()) {
        std::vector<float> cavAcc(nv, 0.0f), cavSm(nv, 0.0f);
        std::vector<int> deg(nv, 0);
        for (const auto& ce : g.clothEdges) {
            if (ce.a >= nv || ce.b >= nv) continue;
            const glm::vec3 d = P[ce.b] - P[ce.a];
            const float L = glm::length(d);
            if (L < 1e-5f) continue;
            const glm::vec3 dHat = d / L;
            const float cVal = std::max(0.0f, glm::dot(g.nrm[ce.a] - g.nrm[ce.b], dHat));
            cavAcc[ce.a] += cVal; cavAcc[ce.b] += cVal;
            deg[ce.a]++; deg[ce.b]++;
        }
        for (size_t i = 0; i < nv; ++i) if (deg[i] > 0) cavAcc[i] /= float(deg[i]);
        cavSm = cavAcc;
        for (const auto& ce : g.clothEdges) {
            if (ce.a >= nv || ce.b >= nv) continue;
            cavSm[ce.a] += 0.35f * cavAcc[ce.b];
            cavSm[ce.b] += 0.35f * cavAcc[ce.a];
        }
        for (size_t i = 0; i < nv; ++i) {
            const float v = cavSm[i] / (1.0f + 0.35f * float(std::max(1, deg[i])));
            g.foldAO[i] = std::clamp(1.0f - v * 0.55f, 0.72f, 1.0f);
        }
    }
    if (g.vboClearance) {
        std::vector<float> meta(nv * 2);
        for (size_t i = 0; i < nv; ++i) {
            meta[i * 2 + 0] = (i < g.bodyClearance.size()) ? g.bodyClearance[i] : 0.015f;
            meta[i * 2 + 1] = g.foldAO[i];
        }
        glBindBuffer(GL_ARRAY_BUFFER, g.vboClearance);
        glBufferSubData(GL_ARRAY_BUFFER, 0, GLsizeiptr(meta.size() * sizeof(float)), meta.data());
    }
    if (g.vboHem && !g.hemEdges.empty()) {
        std::vector<float> hb(g.hemEdges.size() * 4 * 10);
        const float hemDepth = 0.0024f;
        for (size_t i = 0; i < g.hemEdges.size(); ++i) {
            const uint32_t a = g.hemEdges[i][0], b = g.hemEdges[i][1];
            if (a >= nv || b >= nv) continue;
            const glm::vec3 pa = P[a], pb = P[b];
            const glm::vec3 na = g.nrm[a], nb = g.nrm[b];
            const glm::vec3 pia = pa - na * hemDepth, pib = pb - nb * hemDepth;
            glm::vec3 edge = pb - pa;
            float el = glm::length(edge);
            glm::vec3 nAvg = glm::normalize(na + nb + glm::vec3(0.0f, 1e-5f, 0.0f));
            glm::vec3 bn = (el > 1e-5f) ? glm::normalize(glm::cross(nAvg, edge / el) + 0.25f * nAvg) : nAvg;
            const float ca = (a < g.bodyClearance.size()) ? g.bodyClearance[a] : 0.012f;
            const float cb = (b < g.bodyClearance.size()) ? g.bodyClearance[b] : 0.012f;
            const glm::vec2 uva = (a < g.uv.size()) ? g.uv[a] : glm::vec2(0.0f);
            const glm::vec2 uvb = (b < g.uv.size()) ? g.uv[b] : glm::vec2(0.0f);
            auto writeV = [&](size_t slot, const glm::vec3& pos, const glm::vec3& nrm, const glm::vec2& uv, float clr, float fao) {
                float* o = &hb[(i * 4 + slot) * 10];
                o[0] = pos.x; o[1] = pos.y; o[2] = pos.z;
                o[3] = nrm.x; o[4] = nrm.y; o[5] = nrm.z;
                o[6] = uv.x;  o[7] = uv.y;
                o[8] = clr;   o[9] = fao;
            };
            writeV(0, pa,  bn, uva, ca, g.foldAO[a]);
            writeV(1, pb,  bn, uvb, cb, g.foldAO[b]);
            writeV(2, pia, bn, uva, ca, 0.70f);
            writeV(3, pib, bn, uvb, cb, 0.70f);
        }
        glBindBuffer(GL_ARRAY_BUFFER, g.vboHem);
        glBufferSubData(GL_ARRAY_BUFFER, 0, GLsizeiptr(hb.size() * sizeof(float)), hb.data());
    }
    if (g.vboSeam && !g.seamEdges.empty()) {
        static const glm::vec3 kPal[12] = {
            {0.90f, 0.31f, 0.27f}, {0.16f, 0.63f, 0.90f}, {0.24f, 0.75f, 0.35f}, {0.94f, 0.63f, 0.16f},
            {0.67f, 0.35f, 0.86f}, {0.08f, 0.75f, 0.75f}, {0.90f, 0.35f, 0.67f}, {0.51f, 0.63f, 0.12f},
            {0.35f, 0.43f, 0.94f}, {0.78f, 0.47f, 0.24f}, {0.00f, 0.59f, 0.47f}, {0.86f, 0.24f, 0.43f}};
        std::vector<float> sb(g.seamEdges.size() * 2 * 6);
        for (size_t i = 0; i < g.seamEdges.size(); ++i) {
            const auto& se = g.seamEdges[i];
            if (se.a >= nv || se.b >= nv) continue;
            const glm::vec3 pa = P[se.a] + g.nrm[se.a] * 0.0014f;
            const glm::vec3 pb = P[se.b] + g.nrm[se.b] * 0.0014f;
            const glm::vec3 col = kPal[se.seam % 12];
            float* o0 = &sb[i * 12];
            o0[0] = pa.x; o0[1] = pa.y; o0[2] = pa.z; o0[3] = col.x; o0[4] = col.y; o0[5] = col.z;
            o0[6] = pb.x; o0[7] = pb.y; o0[8] = pb.z; o0[9] = col.x; o0[10] = col.y; o0[11] = col.z;
        }
        glBindBuffer(GL_ARRAY_BUFFER, g.vboSeam);
        glBufferSubData(GL_ARRAY_BUFFER, 0, GLsizeiptr(sb.size() * sizeof(float)), sb.data());
    }
    if (g.vboDetDyn && !g.detailAnchorVert.empty()) {
        const size_t dv = g.detailAnchorVert.size();
        std::vector<float> db(dv * 6);
        for (size_t i = 0; i < dv; ++i) {
            const uint32_t av = std::min<uint32_t>(g.detailAnchorVert[i], uint32_t(nv - 1));
            const glm::vec3 dp = P[av] + (i < g.detailAnchorOff.size() ? g.detailAnchorOff[i] : glm::vec3(0.0f));
            const glm::vec3 dn = (i < g.detailNrm.size()) ? g.detailNrm[i] : g.nrm[av];
            db[i * 6 + 0] = dp.x; db[i * 6 + 1] = dp.y; db[i * 6 + 2] = dp.z;
            db[i * 6 + 3] = dn.x; db[i * 6 + 4] = dn.y; db[i * 6 + 5] = dn.z;
        }
        glBindBuffer(GL_ARRAY_BUFFER, g.vboDetDyn);
        glBufferSubData(GL_ARRAY_BUFFER, 0, GLsizeiptr(db.size() * sizeof(float)), db.data());
    }
    glBindBuffer(GL_ARRAY_BUFFER, 0);
}

// Cloth that only follows the body: at a sharp bend the skin under it folds and spreads, and copying that tears the sleeve
// open. A few passes bring the fabric back to its own size, outside the skin and under the garment on top of it.
void BodySystem::relaxBound(const BodyGarment& g, std::vector<glm::vec3>& P) const {
    const size_t nv = P.size();
    if (g.procedural || g.clothEdges.empty() || g.saree.enabled || g.bodyN.size() != nv || g.bodyD.size() != nv) return;
    bool bent = false;      // the pose it was cut for needs nothing
    for (const auto& ce : g.clothEdges) {
        const float l = glm::length(P[ce.b] - P[ce.a]);
        if (l > 1.18f * ce.restLen + 0.001f || l < 0.55f * ce.restLen - 0.001f) { bent = true; break; }
    }
    if (!bent) return;
    for (int it = 0; it < 14; ++it) {
        for (const auto& ce : g.clothEdges) {
            const glm::vec3 d = P[ce.b] - P[ce.a];
            const float l = glm::length(d);
            if (l < 1e-6f) continue;
            const float want = std::clamp(l, 0.70f * ce.restLen, 1.06f * ce.restLen);
            if (want == l) continue;
            const glm::vec3 m = d * (0.45f * (l - want) / l);
            P[ce.a] += m; P[ce.b] -= m;
        }
        for (const auto& cs : g.clothSeams) {
            const glm::vec3 m = 0.5f * (P[cs.b] - P[cs.a]);
            const float l = 2.0f * glm::length(m);
            if (l <= cs.restLen || l < 1e-6f) continue;
            const float k = (l - cs.restLen) / l;
            P[cs.a] += m * k; P[cs.b] -= m * k;
        }
        for (size_t i = 0; i < nv; ++i) {
            P[i] += 0.06f * (g.target[i] - P[i]);
            const float out = glm::dot(P[i], g.bodyN[i]);
            if (out < g.bodyD[i] && out > g.bodyD[i] - 0.05f) P[i] += g.bodyN[i] * (g.bodyD[i] - out);
            else if (g.coverD.size() == nv && out > g.coverD[i] && g.coverD[i] < 1e8f) P[i] -= g.bodyN[i] * (out - g.coverD[i]);
        }
    }
}

static bool isTopKind(const std::string& k) {
    return k == "blouse" || k == "setin_tee" || k == "fitted_tee" || k == "tee" || k == "school_uniform";
}

void BodySystem::carryWithBody(BodyGarment& g, std::vector<glm::vec3>& move, std::vector<glm::vec3>& lag) {
    const size_t nv = g.target.size();
    if (g.reach.size() != nv) {   // loose cloth may stray further than close-fitting cloth; what hangs below the hips is free
        const std::string nm = g.engineKind.empty() ? g.name : g.engineKind;
        bool hangs = g.saree.enabled;
        for (const char* k : {"skirt", "dress", "uniform", "petticoat", "saree", "shawl", "dupatta", "pattern"}) hangs |= nm.find(k) != std::string::npos;
        const float hipY = jointWorld(0).y;
        g.reach.resize(nv);
        for (size_t i = 0; i < nv; ++i) {
            const float gap = std::max(0.0f, g.anchorLocal[i][0].z);
            g.reach[i] = g.saree.enabled || (hangs && g.target[i].y < hipY + 0.05f) ? 0.45f : std::clamp(0.03f + gap, 0.03f, 0.12f);
        }
    }
    if (g.carryPos.size() != nv) { g.carryPos = g.target; g.carryVel.assign(nv, glm::vec3(0.0f)); }
    move.resize(nv); lag.resize(nv);
    const float c = std::min(1.0f, clothCarry), swing = std::clamp(clothSwing, 0.0f, 1.0f);
    for (size_t i = 0; i < nv; ++i) {
        const glm::vec3 mv = (g.target[i] - g.carryPos[i]) * c;
        g.carryPos[i] = g.target[i];
        glm::vec3 l = (mv - g.carryVel[i]) * swing;
        const float ll = glm::length(l), most = 0.25f * std::min(g.reach[i], 0.06f);
        if (ll > most) l *= most / ll;
        g.carryVel[i] = glm::mix(g.carryVel[i], mv, 0.5f);
        move[i] = mv; lag[i] = l;
    }
}

// free up to half the reach, then held ever more firmly
glm::vec3 BodySystem::withinReach(const glm::vec3& p, const glm::vec3& place, float reach) {
    const glm::vec3 d = p - place;
    const float half = 0.5f * reach, l = glm::length(d);
    return l <= half ? p : place + d * ((half + half * (1.0f - std::exp(-(l - half) / half))) / l);
}

// Fast MKS XPBD cloth solver (stretch/shear, across-hinge XPBD bending, tethers, anatomical pins, wind,
// shape-calibrated 20 inscribed body capsules + Coulomb tangential friction + layer separation).
void BodySystem::stepCloth(double dt) {
    if (show3DArrangement) return;
    static const bool variableDtEnv = std::getenv("FB_CLOTH_VARIABLE_DT") != nullptr;
    if (clothFixedStep && !variableDtEnv && !clothInFixedTick_) {
        clothAccum_ += std::clamp(dt, 0.0, 0.25);
        // a second (catch-up) tick only when ticks are cheap: an expensive cloth (tens of ms per tick on a laptop GPU
        // machine) would otherwise spiral into two ticks every frame and halve the frame rate; it runs slower than
        // real time instead
        const int maxTicks = clothLastTickMs_ < 4.0 ? 2 : 1;
        int ticks = 0;
        double ms = 0.0;
        while (clothAccum_ >= kClothStep * 0.999 && ticks < maxTicks) {
            clothAccum_ -= kClothStep;
            clothInFixedTick_ = true;
            lastClothMs = 0.0;
            stepCloth(kClothStep);
            clothInFixedTick_ = false;
            ms += lastClothMs;
            clothLastTickMs_ = lastClothMs;
            ++ticks;
            ++clothTicks_;
        }
        if (clothAccum_ >= kClothStep) {   // still behind after this frame's ticks: drop the backlog, never catch up in one jump
            clothDroppedTicks_ += uint64_t(clothAccum_ / kClothStep);
            clothAccum_ = std::fmod(clothAccum_, kClothStep);
        }
        clothAccum_ = std::max(0.0, clothAccum_);
        lastClothMs = ms;
        return;
    }
    bool any = false;
    for (const BodyGarment& g : garments_)
        any |= (g.visible && g.dynamic && (g.simInit || (liveSim_ && !g.engineInstance.empty() && g.simVertexEnd > g.simVertexBegin)));
    if (!any || !clothDynamics || !clothPlaying) return;
    auto t0 = Clock::now();
    dt = std::clamp(dt, 1.0 / 240.0, 1.0 / 20.0);
    simTime_ += dt;
    const float az = glm::radians(windAzimuthDeg);
    const glm::vec3 windDir(std::sin(az), 0.0f, -std::cos(az));
    const bool hasWind = windStrength > 1e-4f;

    bool handledByLiveSim = false;
    bool hasNonLiveDynamic = false;
    bool hasSareePart = false;
    for (const BodyGarment& g : garments_) {
        if (!g.visible || g.procedural || !g.dynamic) continue;
        if (liveSim_ && !g.engineInstance.empty() && g.simVertexEnd > g.simVertexBegin) {
            handledByLiveSim = true;
            hasSareePart |= g.saree.enabled;
        } else {
            hasNonLiveDynamic = true;
        }
    }
    if (handledByLiveSim && liveSim_ && liveCollider_) {
        const float liveDt = std::min(float(dt), 1.0f / 60.0f);
        const glm::vec3 clo3dToWorld(-headAlign_.x, restMinY_ - headAlign_.y, -headAlign_.z);
        std::vector<clo3d::Vec3> curBody(size_t(kV), clo3d::Vec3(0.0f));
        for (int v = 0; v < kV; ++v) {
            curBody[size_t(v)] = clo3d::Vec3(posed_.pos[size_t(v) * 3],
                                             posed_.pos[size_t(v) * 3 + 1] - restMinY_,
                                             posed_.pos[size_t(v) * 3 + 2]);
        }
        auto& sol = liveSim_->solver();
        sol.gravity = clo3d::Vec3(0.0f, -9.81f * clothGravityScale, 0.0f);
        sol.substeps = std::max(sol.substeps, 4);
        sol.iterationsPerSubstep = std::max(sol.iterationsPerSubstep, clothCarry > 0.0f && !hasSareePart ? 6 : 12);   // carried cloth starts each step nearly solved

        float maxDisp2 = 0.0f;
        if (prevLiveBodyVerts_.size() == size_t(kV) * 3) {
            for (int v = 0; v < kV; ++v) {
                const float dx = curBody[size_t(v)].x - prevLiveBodyVerts_[size_t(v) * 3];
                const float dy = curBody[size_t(v)].y - prevLiveBodyVerts_[size_t(v) * 3 + 1];
                const float dz = curBody[size_t(v)].z - prevLiveBodyVerts_[size_t(v) * 3 + 2];
                maxDisp2 = std::max(maxDisp2, dx * dx + dy * dy + dz * dz);
            }
        }
        bool needLiveStep = true;
        auto isLive = [&](const BodyGarment& g) {
            return !g.procedural && !g.engineInstance.empty() && g.simVertexEnd > g.simVertexBegin && g.simVertexEnd <= sol.positions.size() &&
                   g.target.size() == g.simVertexEnd - g.simVertexBegin;
        };
        // a saree's folds lie over each other and belong to different parts of the body: riding along pulls them apart
        const bool carry = clothCarry > 0.0f && !hasSareePart && prevLiveBodyVerts_.size() == size_t(kV) * 3;
        if (carry && maxDisp2 >= 1e-8f) {   // the cloth rides along, so to the solver the body has not moved: one step is enough
            for (BodyGarment& g : garments_) {
                if (!isLive(g)) continue;
                carryWithBody(g, carryMove_, carryLag_);
                for (size_t i = 0; i < g.target.size(); ++i) {
                    const size_t k = g.simVertexBegin + i;
                    sol.positions[k] += clo3d::Vec3(carryMove_[i].x, carryMove_[i].y, carryMove_[i].z);
                    if (sol.invMass[k] > 0.0f) sol.velocities[k] -= clo3d::Vec3(carryLag_[i].x, carryLag_[i].y, carryLag_[i].z) / liveDt;
                }
            }
        }
        if (prevLiveBodyVerts_.size() == size_t(kV) * 3 && maxDisp2 < 1e-8f) {
            liveCollider_->snapToCurrent();
            if (!hasWind && !clothGrabActive) {
                if (liveIdleFrames_ >= 24) needLiveStep = false;
                else ++liveIdleFrames_;
            } else {
                liveIdleFrames_ = 0;
            }
        } else {
            liveIdleFrames_ = 0;
            if (carry) {
                CC_PERF_SCOPE("body.cloth.live_collider");
                liveCollider_->update(curBody);
                liveCollider_->snapToCurrent();
            } else if (prevLiveBodyVerts_.size() == size_t(kV) * 3 && maxDisp2 > 0.025f * 0.025f) {
                const float maxDisp = std::sqrt(maxDisp2);
                const int bridgeSteps = std::clamp(int(std::ceil(maxDisp / 0.028f)), 2, 8);
                std::vector<clo3d::Vec3> interp(size_t(kV), clo3d::Vec3(0.0f));
                for (int b = 1; b <= bridgeSteps; ++b) {
                    const float a = float(b) / float(bridgeSteps);
                    for (int v = 0; v < kV; ++v) {
                        const clo3d::Vec3 p0(prevLiveBodyVerts_[size_t(v) * 3],
                                             prevLiveBodyVerts_[size_t(v) * 3 + 1],
                                             prevLiveBodyVerts_[size_t(v) * 3 + 2]);
                        interp[size_t(v)] = glm::mix(p0, curBody[size_t(v)], a);
                    }
                    {
                        CC_PERF_SCOPE("body.cloth.live_collider");
                        liveCollider_->update(interp);
                    }
                    if (b < bridgeSteps) {
                        CC_PERF_SCOPE("body.cloth.live_step");
                        liveSim_->step(liveDt, false);
                    }
                }
            } else {
                CC_PERF_SCOPE("body.cloth.live_collider");
                liveCollider_->update(curBody);
            }
        }
        if (hasWind) {
            liveIdleFrames_ = 0;
            const float tt = float(simTime_);
            for (size_t i = 0; i < sol.positions.size(); ++i) {
                if (i >= sol.invMass.size() || sol.invMass[i] <= 0.0f) continue;
                const clo3d::Vec3& q = sol.positions[i];
                const float gust = 0.70f + windTurbulence * (0.45f * std::sin(2.7f * tt + 8.5f * q.x + 6.0f * q.y)
                                 + 0.25f * std::cos(4.1f * tt - 9.0f * q.z));
                const glm::vec3 w = windDir * (windStrength * std::max(0.0f, gust) * liveDt * 1.4f);
                sol.velocities[i] += clo3d::Vec3(w.x, w.y, w.z);
            }
        }
        if (clothGrabActive && clothGrabGarment >= 0 && clothGrabGarment < int(garments_.size())) {
            liveIdleFrames_ = 0;
            const BodyGarment& gg = garments_[size_t(clothGrabGarment)];
            if (!gg.engineInstance.empty() && gg.simVertexEnd <= sol.positions.size() &&
                clothGrabVert >= 0 && clothGrabVert < int(gg.simVertexEnd - gg.simVertexBegin)) {
                const clo3d::Vec3 tgtClo(clothGrabTarget.x - clo3dToWorld.x,
                                         clothGrabTarget.y - clo3dToWorld.y,
                                         clothGrabTarget.z - clo3dToWorld.z);
                const clo3d::Vec3 gPos = sol.positions[gg.simVertexBegin + size_t(clothGrabVert)];
                const clo3d::Vec3 pull = tgtClo - gPos;
                const float rInv2 = 1.0f / std::max(1e-4f, clothGrabRadius * clothGrabRadius);
                const float rMax2 = clothGrabRadius * clothGrabRadius * 2.25f;
                for (size_t vi = gg.simVertexBegin; vi < gg.simVertexEnd; ++vi) {
                    if (sol.invMass[vi] <= 0.0f) continue;
                    const clo3d::Vec3 d = sol.positions[vi] - gPos;
                    const float d2 = glm::dot(d, d);
                    if (d2 < rMax2) sol.positions[vi] += pull * (std::exp(-d2 * rInv2) * 0.55f);
                }
            }
        }
        if (needLiveStep) {
            CC_PERF_SCOPE("body.cloth.live_step");
            liveSim_->step(liveDt, false);
            if (carry)
                for (const BodyGarment& g : garments_) {
                    if (!isLive(g) || g.reach.size() != g.target.size()) continue;
                    for (size_t i = 0; i < g.target.size(); ++i) {
                        const size_t k = g.simVertexBegin + i;
                        const clo3d::Vec3 q = sol.positions[k];
                        const glm::vec3 w = glm::vec3(q.x, q.y, q.z) + clo3dToWorld, held = withinReach(w, g.target[i], g.reach[i]);
                        if (held == w) continue;
                        sol.positions[k] += clo3d::Vec3(held.x - w.x, held.y - w.y, held.z - w.z);
                        sol.velocities[k] *= 0.5f;
                    }
                }
        }
        prevLiveBodyVerts_.resize(size_t(kV) * 3);
        for (int v = 0; v < kV; ++v) {
            prevLiveBodyVerts_[size_t(v) * 3] = curBody[size_t(v)].x;
            prevLiveBodyVerts_[size_t(v) * 3 + 1] = curBody[size_t(v)].y;
            prevLiveBodyVerts_[size_t(v) * 3 + 2] = curBody[size_t(v)].z;
        }
        if (needLiveStep) {
            for (BodyGarment& g : garments_) {
                if (!g.visible || g.procedural || g.engineInstance.empty() || g.simVertexEnd <= g.simVertexBegin ||
                    g.simVertexEnd > sol.positions.size()) continue;
                const size_t nv = g.simVertexEnd - g.simVertexBegin;
                if (g.simPos.size() != nv) g.simPos.resize(nv);
                if (g.simPrev.size() != nv) g.simPrev.resize(nv);
                if (g.bodyClearance.size() != nv) g.bodyClearance.assign(nv, 0.015f);
                for (size_t i = 0; i < nv; ++i) {
                    const clo3d::Vec3& p = sol.positions[g.simVertexBegin + i];
                    g.simPos[i] = glm::vec3(p.x, p.y, p.z) + clo3dToWorld;
                    g.simPrev[i] = g.simPos[i];
                    g.bodyClearance[i] = 0.015f;
                }
                g.simInit = true;
                uploadGarment(g, g.simPos);
            }
        }
        if (!hasNonLiveDynamic) {
            lastClothMs = msSince(t0);
            return;
        }
    }

    // ---- rest detection (non-live cloth). Once the body is still, nothing drives the cloth and it has stopped moving,
    // another step only re-solves the same converged state: on a GTX 950M laptop that was ~12 ms of every frame, with
    // collision-projection stalls of 80-150 ms. It then sleeps (the GPU mesh keeps the last solved shape). The
    // signature covers everything the step reads besides the cloth's own state, so any change wakes it on the frame it
    // happens; a moving cloth is never skipped, so collision is never skipped while it can matter.
    {
        static const bool noSleepEnv = std::getenv("FB_NO_CLOTH_SLEEP") != nullptr;
        uint64_t sig = zdskin::fnv1a(posed_.pos.data(), posed_.pos.size() * sizeof(float));
        const float knobs[16] = {clothCarry, clothSwing, float(clothSubsteps), float(clothIterations), clothGravityScale, windStrength, windAzimuthDeg,
                                 windTurbulence, clothStiffnessScale, clothBendingScale, clothFriction, clothDamping,
                                 float(clothToolMode), float(clothPlaying ? 1 : 0), float(clothDynamics ? 1 : 0),
                                 float(clothWakeEpoch_ & 0xFFFFFF)};
        sig = zdskin::fnv1a(knobs, sizeof(knobs), sig);
        sig = zdskin::fnv1a(&clothWakeEpoch_, sizeof(clothWakeEpoch_), sig);
        for (size_t gi = 0; gi < garments_.size(); ++gi) {
            const BodyGarment& g = garments_[gi];
            if (!g.visible || !g.dynamic) continue;
            const uint64_t meta[5] = {gi, uint64_t(g.layer), g.target.size(), uint64_t(g.simInit), g.userPinned.size()};
            sig = zdskin::fnv1a(meta, sizeof(meta), sig);
            const float mat[4] = {g.density, g.stretchStiffness, g.bendingStiffness, g.friction};
            sig = zdskin::fnv1a(mat, sizeof(mat), sig);
            if (!g.target.empty()) sig = zdskin::fnv1a(g.target.data(), g.target.size() * sizeof(glm::vec3), sig);
            if (!g.userPinned.empty()) sig = zdskin::fnv1a(g.userPinned.data(), g.userPinned.size(), sig);
        }
        const bool unchanged = !hasWind && !clothGrabActive && sig == nonLiveSig_;
        nonLiveSig_ = sig;
        if (!unchanged) { nonLiveIdleFrames_ = 0; nonLiveCalmWindows_ = 0; nonLiveWinReset_ = true; }
        else ++nonLiveIdleFrames_;
        nonLiveAsleep_ = clothRestSleep && !noSleepEnv && nonLiveCalmWindows_ >= std::max(1, clothRestCalmWindows);
        if (nonLiveAsleep_) {
            ++nonLiveSkipped_;
            lastClothMs = msSince(t0);
            return;
        }
    }

    const int sub = std::clamp(clothSubsteps, 1, 6);
    const int iters = std::clamp(clothIterations, 2, 16);
    const float h = float(dt) / float(sub);
    const float h2 = h * h;
    const glm::vec3 grav(0.0f, -9.81f * clothGravityScale, 0.0f);

    struct LiveCap { glm::vec3 a, ab; float invAb2, r; };
    std::array<LiveCap, 22> caps{};
    for (int s = 0; s < 22; ++s) {
        const auto& cd = capDefs_[size_t(s)];
        const glm::vec3 oa = posed_.G[size_t(cd.ja)] * cd.offset;
        const glm::vec3 ob = posed_.G[size_t(cd.jb)] * cd.offset;
        const glm::vec3 a = jointWorld(cd.ja) + oa;
        const glm::vec3 b = jointWorld(cd.jb) + ob;
        const glm::vec3 ab = b - a;
        caps[size_t(s)] = {a, ab, 1.0f / std::max(glm::dot(ab, ab), 1e-9f), cd.radius};
    }

    // Process inner layers first so outer layer >= 2 floats cleanly outside lower layer == 1 (zero skirt-through-blouse poke-through)
    std::vector<size_t> stepOrder;
    for (size_t gi = 0; gi < garments_.size(); ++gi) {
        const auto& gg = garments_[gi];
        if (!gg.visible || !gg.simInit || !gg.dynamic || gg.target.empty()) continue;
        if (liveSim_ && !gg.engineInstance.empty() && gg.simVertexEnd > gg.simVertexBegin) continue;
        stepOrder.push_back(gi);
    }
    std::stable_sort(stepOrder.begin(), stepOrder.end(), [&](size_t a, size_t b) { return garments_[a].layer < garments_[b].layer; });

    const glm::vec3 pelvisC = jointWorld(0);
    const bool useBvh = (bodyCollider_ && bodyCollider_->valid());
    size_t totPen = 0, totPenVerts = 0;
    float maxPenMm = 0.0f;
    std::array<float, 32 * 32> innerEnv{};
    std::array<float, 32 * 32> innerEnvDil{};
    float envMinY = 1e9f, envMaxY = -1e9f;
    bool innerBuilt = false;

    for (size_t gi : stepOrder) {
        BodyGarment& g = garments_[gi];
        if (!g.visible || !g.simInit || !g.dynamic || g.target.empty()) continue;
        // a top over trousers or a skirt: kept outside it. Library garments use layers 1 and 2, clo3d outfits number from 0
        const bool fromEngine = !g.engineInstance.empty();
        const bool outer = g.layer >= 2 || (fromEngine && g.layer >= 1 && isTopKind(g.engineKind));
        auto isInner = [&](const BodyGarment& ig) {
            return ig.visible && !ig.procedural && (fromEngine ? !ig.engineInstance.empty() && ig.layer < g.layer : ig.layer == 1);
        };
        if (outer && !innerBuilt) {
            innerBuilt = true;
            innerEnv.fill(0.0f);
            for (const BodyGarment& ig : garments_) {
                if (!isInner(ig)) continue;
                const auto& ip = ig.simPos.size() == ig.target.size() ? ig.simPos : ig.target;
                for (const glm::vec3& q : ip) { envMinY = std::min(envMinY, q.y); envMaxY = std::max(envMaxY, q.y); }
            }
            if (envMaxY > envMinY + 0.02f) {
                const float invSpanY = 31.0f / (envMaxY - envMinY);
                for (const BodyGarment& ig : garments_) {
                    if (!isInner(ig)) continue;
                    const auto& ip = ig.simPos.size() == ig.target.size() ? ig.simPos : ig.target;
                    for (const glm::vec3& q : ip) {
                        const int iy = std::clamp(int((q.y - envMinY) * invSpanY), 0, 31);
                        const float dx = q.x - pelvisC.x, dz = q.z - pelvisC.z;
                        const float ang = std::atan2(dx, dz) + 3.14159265f;
                        const int it = std::clamp(int(ang / 6.2831853f * 32.0f), 0, 31);
                        const float r = std::hypot(dx, dz);
                        float& dst = innerEnv[size_t(iy * 32 + it)];
                        if (r > dst) dst = r;
                    }
                }
                for (int iy = 0; iy < 32; ++iy) {
                    for (int it = 0; it < 32; ++it) {
                        float mx = 0.0f;
                        for (int dy = -1; dy <= 1; ++dy) {
                            const int yy = std::clamp(iy + dy, 0, 31);
                            for (int dt = -1; dt <= 1; ++dt) mx = std::max(mx, innerEnv[size_t(yy * 32 + ((it + dt + 32) & 31))]);
                        }
                        innerEnvDil[size_t(iy * 32 + it)] = mx;
                    }
                }
                // Two conservative smooth passes preserve waistband peaks so inner layers never poke through tops
                for (int pass = 0; pass < 2; ++pass) {
                    std::array<float, 32 * 32> sm = innerEnvDil;
                    for (int iy = 0; iy < 32; ++iy) {
                        const int y0 = std::max(0, iy - 1), y2 = std::min(31, iy + 1);
                        for (int it = 0; it < 32; ++it) {
                            const int t0s = (it + 31) & 31, t2s = (it + 1) & 31;
                            float sum = innerEnvDil[size_t(iy * 32 + it)] * 4.0f
                                      + innerEnvDil[size_t(y0 * 32 + it)] + innerEnvDil[size_t(y2 * 32 + it)]
                                      + innerEnvDil[size_t(iy * 32 + t0s)] + innerEnvDil[size_t(iy * 32 + t2s)];
                            sm[size_t(iy * 32 + it)] = std::max(innerEnvDil[size_t(iy * 32 + it)], sum * 0.125f);
                        }
                    }
                    innerEnvDil = sm;
                }
            } else {
                envMinY = 1e9f; envMaxY = -1e9f;
            }
        }
        const size_t nv = g.target.size();
        if (g.simPos.size() != nv) { g.simPos = g.target; g.simPrev = g.target; }
        if (g.bodyClearance.size() != nv) g.bodyClearance.assign(nv, 0.015f);
        if (g.userPinned.size() != nv) g.userPinned.assign(nv, 0);
        if (g.pinWeight.size() != nv) g.pinWeight.assign(nv, 0.0f);
        if (g.vertArea.size() != nv) {
            g.vertArea.assign(nv, 0.0f);
            for (size_t t = 0; t + 2 < g.idx.size(); t += 3) {
                const uint32_t i0 = g.idx[t], i1 = g.idx[t + 1], i2 = g.idx[t + 2];
                const float third = 0.5f * glm::length(glm::cross(g.target[i1] - g.target[i0], g.target[i2] - g.target[i0])) / 3.0f;
                g.vertArea[i0] += third; g.vertArea[i1] += third; g.vertArea[i2] += third;
            }
        }

        if (clothCarry > 0.0f) {   // ride along with the body, then feel part of its acceleration
            carryWithBody(g, carryMove_, carryLag_);
            for (size_t i = 0; i < nv; ++i) {
                g.simPos[i] += carryMove_[i];
                g.simPrev[i] += carryMove_[i] + carryLag_[i] / float(sub);
            }
        }

        clothInvM_.assign(nv, 1000.0f);
        const float dens = std::max(0.04f, g.density);
        for (size_t i = 0; i < nv; ++i) {
            const float pw = g.userPinned[i] ? 1.0f : g.pinWeight[i];
            if (pw >= 0.98f) { clothInvM_[i] = 0.0f; continue; }
            const float m = std::max(1.5e-5f, dens * std::max(1.5e-4f, g.vertArea[i]));
            clothInvM_[i] = (1.0f - pw * 0.85f) / m;
        }

        const float minSkinClear = 0.0045f + float(std::max(0, g.layer)) * 0.0022f;
        const float fric = std::clamp(g.friction * (clothFriction / 0.35f), 0.0f, 0.92f);
        const float stiffScale = std::max(0.05f, clothStiffnessScale);
        const float bendScale = std::max(0.0f, clothBendingScale);
        clothEdgeLambda_.resize(g.clothEdges.size());
        clothBendLambda_.resize(g.clothBends.size());

        for (int s = 0; s < sub; ++s) {
            const float tt = float(simTime_) + float(s) * h;
            if (hasWind) {
                clothFn_.assign(nv, glm::vec3(0.0f));
                for (size_t t = 0; t + 2 < g.idx.size(); t += 3) {
                    const glm::vec3 &pa = g.simPos[g.idx[t]], &pb = g.simPos[g.idx[t + 1]], &pc = g.simPos[g.idx[t + 2]];
                    const glm::vec3 n = glm::cross(pb - pa, pc - pa);
                    clothFn_[g.idx[t]] += n; clothFn_[g.idx[t + 1]] += n; clothFn_[g.idx[t + 2]] += n;
                }
            }

            // 1. Prediction: Verlet + gravity + optional aerodynamic wind + interactive grab pull
            const float damp = std::clamp(1.0f - clothDamping, 0.70f, 0.998f);
            for (size_t i = 0; i < nv; ++i) {
                glm::vec3& p = g.simPos[i];
                glm::vec3& q = g.simPrev[i];
                const float wi = clothInvM_[i];
                if (wi <= 0.0f) { q = p = g.target[i]; continue; }
                const glm::vec3 v = (p - q) * damp;
                q = p;
                glm::vec3 aero(0.0f);
                if (hasWind) {
                    const float gust = 0.70f + windTurbulence * (0.45f * std::sin(2.7f * tt + 8.5f * p.x + 6.0f * p.y)
                                     + 0.25f * std::cos(4.1f * tt - 9.0f * p.z));
                    const glm::vec3 wVel = windDir * (windStrength * std::max(0.0f, gust));
                    const glm::vec3 rel = wVel - v / h;
                    const float nl = glm::length(clothFn_[i]);
                    const glm::vec3 nHat = nl > 1e-8f ? clothFn_[i] / nl : glm::vec3(0, 0, 1);
                    const float projN = glm::dot(rel, nHat);
                    const glm::vec3 fWind = (0.30f * rel + 0.70f * nHat * projN) * (std::max(1.5e-4f, g.vertArea[i]) * 0.068f);
                    aero = fWind * wi;
                }
                p += v + (grav + aero) * h2;
            }

            if (clothGrabActive && clothGrabGarment == int(gi) && clothGrabVert >= 0 && clothGrabVert < int(nv)) {
                const glm::vec3 gPos = g.simPos[size_t(clothGrabVert)];
                const glm::vec3 pull = clothGrabTarget - gPos;
                const float rInv2 = 1.0f / std::max(1e-4f, clothGrabRadius * clothGrabRadius);
                const float rMax2 = clothGrabRadius * clothGrabRadius * 2.25f;
                for (size_t i = 0; i < nv; ++i) {
                    if (clothInvM_[i] <= 0.0f) continue;
                    const float d2 = glm::dot(g.simPos[i] - gPos, g.simPos[i] - gPos);
                    if (d2 < rMax2) g.simPos[i] += pull * (std::exp(-d2 * rInv2) * 0.55f);
                }
            }

            std::fill(clothEdgeLambda_.begin(), clothEdgeLambda_.end(), 0.0f);
            std::fill(clothBendLambda_.begin(), clothBendLambda_.end(), 0.0f);

            // 2. XPBD Constraint Solver (Stretch/Shear edges, pins)
            static const int kPsSolve = cc::perf::stageId("body.cloth.xpbd_solve");
            cc::perf::Lap solveLap;
            for (int it = 0; it < iters; ++it) {
                for (size_t ei = 0; ei < g.clothEdges.size(); ++ei) {
                    const auto& ce = g.clothEdges[ei];
                    const float wa = clothInvM_[ce.a], wb = clothInvM_[ce.b];
                    if (wa + wb <= 0.0f) continue;
                    glm::vec3& pa = g.simPos[ce.a];
                    glm::vec3& pb = g.simPos[ce.b];
                    const glm::vec3 d = pb - pa;
                    const float L = glm::length(d);
                    if (L < 1e-8f) continue;
                    const float C = L - ce.restLen;
                    const float aT = (ce.compliance / stiffScale) / h2;
                    const float dl = (-C - aT * clothEdgeLambda_[ei]) / (wa + wb + aT);
                    clothEdgeLambda_[ei] += dl;
                    const glm::vec3 corr = (d / L) * dl;
                    pa -= corr * wa;
                    pb += corr * wb;
                }
                for (const auto& cs : g.clothSeams) {
                    const float wa = clothInvM_[cs.a], wb = clothInvM_[cs.b];
                    const float wsum = wa + wb;
                    if (wsum <= 0.0f) continue;
                    glm::vec3& pa = g.simPos[cs.a];
                    glm::vec3& pb = g.simPos[cs.b];
                    const glm::vec3 d = pb - pa;
                    const float L = glm::length(d);
                    if (L > cs.restLen && L > 1e-7f) {
                        const glm::vec3 c = (d / L) * (L - cs.restLen) / wsum;
                        pa += c * wa;
                        pb -= c * wb;
                    }
                }
                for (size_t i = 0; i < nv; ++i) {
                    if (g.userPinned[i]) { g.simPos[i] = g.target[i]; continue; }
                    const float pw = g.pinWeight[i];
                    if (pw > 1e-4f) g.simPos[i] += (g.target[i] - g.simPos[i]) * std::min(1.0f, pw / float(iters) * 2.2f);
                }
            }

            // 2b. Across-hinge XPBD bending + unilateral long-range tethers (once per substep)
            if (bendScale > 0.0f && g.bendingStiffness > 0.0f) {
                for (size_t bi = 0; bi < g.clothBends.size(); ++bi) {
                    const auto& cb = g.clothBends[bi];
                    const float w3 = clothInvM_[cb.p3], w4 = clothInvM_[cb.p4];
                    if (w3 + w4 <= 0.0f || cb.restDist <= 1e-5f) continue;
                    glm::vec3& p3 = g.simPos[cb.p3];
                    glm::vec3& p4 = g.simPos[cb.p4];
                    const glm::vec3 d = p4 - p3;
                    const float L = glm::length(d);
                    if (L < 1e-7f) continue;
                    const float C = L - cb.restDist;
                    const float aT = (cb.compliance / bendScale) / h2;
                    const float dl = (-C - aT * clothBendLambda_[bi]) / (w3 + w4 + aT);
                    clothBendLambda_[bi] += dl;
                    const glm::vec3 corr = (d / L) * dl;
                    p3 -= corr * w3;
                    p4 += corr * w4;
                }
            }
            for (const auto& th : g.clothTethers) {
                const glm::vec3 d = g.simPos[th.v] - g.simPos[th.anchor];
                const float d2 = glm::dot(d, d);
                if (d2 > th.maxLen * th.maxLen) {
                    const float L = std::sqrt(d2);
                    g.simPos[th.v] -= d * ((L - th.maxLen) / L * 0.65f);
                }
            }

            solveLap.lap(kPsSolve);
            // 3. Exact SMPL Triangle-Mesh BVH Body Collision (+ ArmSideRule mode 4) & Fallback Capsules
            CC_PERF_SCOPE("body.cloth.body_collision");
            const float clearTarget = std::max(0.008f, minSkinClear);
            clo3d::DeformableBodyCollider::ArmSideRule armSide;
            if (useBvh && (outer || g.name == "blouse" || g.name == "tee" || g.name == "school_uniform" || g.name == "fitted_tee")) {
                armSide.mode = 4;
                armSide.minFacing = 0.0f;
                armSide.trunk.assign(nv, 0);
                const float sx = std::max(0.14f, 0.45f * std::abs(jointWorld(16).x - jointWorld(17).x));
                const float shY = 0.5f * (jointWorld(16).y + jointWorld(17).y) - 0.03f;
                #pragma omp parallel for schedule(static) if (nv > 512)
                for (size_t i = 0; i < nv; ++i)
                    if (std::abs(g.target[i].x - pelvisC.x) < sx && g.target[i].y < shY) armSide.trunk[i] = 1;
            }
            if (useBvh) {
                // per-vertex copy-in / post-projection loops: each iteration touches only vertex i (deterministic)
                static const int kPsProject = cc::perf::stageId("body.cloth.body_collision.project");
                static const int kPsPost = cc::perf::stageId("body.cloth.body_collision.post");
                cc::perf::Lap colLap;
                std::vector<clo3d::Vec3> pVec(nv), prevVec(nv);
                #pragma omp parallel for schedule(static) if (nv > 512)
                for (size_t i = 0; i < nv; ++i) {
                    pVec[i] = clo3d::Vec3(g.simPos[i].x, g.simPos[i].y, g.simPos[i].z);
                    prevVec[i] = clo3d::Vec3(g.simPrev[i].x, g.simPrev[i].y, g.simPrev[i].z);
                }
                bodyCollider_->project(pVec, clothInvM_, clearTarget, &prevVec, fric, nullptr,
                                       armSide.mode ? &armSide : nullptr);
                colLap.lap(kPsProject);
                #pragma omp parallel for schedule(static) if (nv > 512)
                for (size_t i = 0; i < nv; ++i) {
                    if (clothInvM_[i] <= 0.0f) { g.bodyClearance[i] = 0.008f; continue; }
                    glm::vec3& p = g.simPos[i];
                    const glm::vec3& tgt = g.target[i];
                    p = glm::vec3(pVec[i].x, pVec[i].y, pVec[i].z);
                    const float sc = glm::dot(g.bodyN[i], p) - g.coverD[i];
                    if (sc > 0.0f) p -= g.bodyN[i] * sc;
                    if (outer && envMaxY > envMinY + 0.02f && p.y >= envMinY - 0.01f && p.y <= envMaxY + 0.01f) {
                        const float fy = std::clamp((p.y - envMinY) / (envMaxY - envMinY) * 31.0f, 0.0f, 30.999f);
                        const int y0 = int(fy), y1 = std::min(31, y0 + 1);
                        const float wy = fy - float(y0);
                        const float dx = p.x - pelvisC.x, dz = p.z - pelvisC.z;
                        const float r = std::hypot(dx, dz);
                        const float ft = std::clamp((std::atan2(dx, dz) + 3.14159265f) / 6.2831853f * 32.0f, 0.0f, 31.999f);
                        const int t0s = int(ft) & 31, t1s = (t0s + 1) & 31;
                        const float wt = ft - std::floor(ft);
                        const float r00 = innerEnvDil[size_t(y0 * 32 + t0s)], r10 = innerEnvDil[size_t(y0 * 32 + t1s)];
                        const float r01 = innerEnvDil[size_t(y1 * 32 + t0s)], r11 = innerEnvDil[size_t(y1 * 32 + t1s)];
                        const float rEnv = (r00 * (1.0f - wt) + r10 * wt) * (1.0f - wy) + (r01 * (1.0f - wt) + r11 * wt) * wy;
                        if (rEnv > 0.05f && r > 0.04f && r < rEnv + 0.0105f && std::abs(dx) < rEnv + 0.045f) {
                            const float pushR = rEnv + 0.0105f;
                            const float blendR = r + (pushR - r) * 0.90f;
                            p.x = pelvisC.x + (dx / r) * blendR;
                            p.z = pelvisC.z + (dz / r) * blendR;
                        }
                    }
                    if (p.y < floorY_ + 0.005f) p.y = floorY_ + 0.005f;
                    const glm::vec3 dv = p - tgt;
                    const float dl2 = glm::dot(dv, dv);
                    if (clothCarry <= 0.0f) {
                        if (dl2 > 0.45f * 0.45f) p = tgt + dv * (0.45f / std::sqrt(dl2));
                    } else p = withinReach(p, tgt, g.reach[i]);
                    if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) p = tgt;
                }
                colLap.lap(kPsPost);
            } else {
                for (size_t i = 0; i < nv; ++i) {
                    if (clothInvM_[i] <= 0.0f) { g.bodyClearance[i] = 0.005f; continue; }
                    glm::vec3& p = g.simPos[i];
                    const glm::vec3& tgt = g.target[i];
                    glm::vec3& q = g.simPrev[i];
                    bool hit = false;
                    glm::vec3 hitN(0, 1, 0);
                    float minSurfDist = 0.25f;

                    for (const LiveCap& c : caps) {
                        const float r = c.r + minSkinClear;
                        const float cullR = r + 0.06f;
                        const float u = std::clamp(glm::dot(p - c.a, c.ab) * c.invAb2, 0.0f, 1.0f);
                        const glm::vec3 cp = c.a + u * c.ab;
                        const glm::vec3 dd = p - cp;
                        const float d2 = glm::dot(dd, dd);
                        if (d2 >= cullR * cullR) continue;
                        const float dlen = std::sqrt(std::max(d2, 1e-12f));
                        minSurfDist = std::min(minSurfDist, dlen - c.r);
                        if (dlen < r) {
                            hitN = dd / dlen;
                            p = cp + hitN * r;
                            hit = true;
                            minSurfDist = std::min(minSurfDist, minSkinClear);
                        }
                    }
                    const glm::vec3 dtgt = p - tgt;
                    if (glm::dot(dtgt, dtgt) < 0.26f * 0.26f) {
                        const float sd = glm::dot(g.bodyN[i], p) - g.bodyD[i];
                        minSurfDist = std::min(minSurfDist, std::max(0.0f, sd + 0.004f));
                        if (sd < 0.0f && sd > -0.14f) {
                            p -= g.bodyN[i] * sd;
                            hitN = g.bodyN[i];
                            hit = true;
                        }
                    }
                    const float sc = glm::dot(g.bodyN[i], p) - g.coverD[i];
                    if (sc > 0.0f) p -= g.bodyN[i] * sc;
                    if (outer && envMaxY > envMinY + 0.02f && p.y >= envMinY - 0.01f && p.y <= envMaxY + 0.01f) {
                        const float fy = std::clamp((p.y - envMinY) / (envMaxY - envMinY) * 31.0f, 0.0f, 30.999f);
                        const int y0 = int(fy), y1 = std::min(31, y0 + 1);
                        const float wy = fy - float(y0);
                        const float dx = p.x - pelvisC.x, dz = p.z - pelvisC.z;
                        const float r = std::hypot(dx, dz);
                        const float ft = std::clamp((std::atan2(dx, dz) + 3.14159265f) / 6.2831853f * 32.0f, 0.0f, 31.999f);
                        const int t0s = int(ft) & 31, t1s = (t0s + 1) & 31;
                        const float wt = ft - std::floor(ft);
                        const float r00 = innerEnvDil[size_t(y0 * 32 + t0s)], r10 = innerEnvDil[size_t(y0 * 32 + t1s)];
                        const float r01 = innerEnvDil[size_t(y1 * 32 + t0s)], r11 = innerEnvDil[size_t(y1 * 32 + t1s)];
                        const float rEnv = (r00 * (1.0f - wt) + r10 * wt) * (1.0f - wy) + (r01 * (1.0f - wt) + r11 * wt) * wy;
                        if (rEnv > 0.05f && r > 0.04f && r < rEnv + 0.0105f && std::abs(dx) < rEnv + 0.045f) {
                            const float pushR = rEnv + 0.0105f;
                            const float blendR = r + (pushR - r) * 0.90f;
                            p.x = pelvisC.x + (dx / r) * blendR;
                            p.z = pelvisC.z + (dz / r) * blendR;
                            hit = true;
                            hitN = glm::vec3(dx / r, 0.0f, dz / r);
                            minSurfDist = std::min(minSurfDist, 0.0105f);
                        }
                    }

                    if (p.y < floorY_ + 0.005f) { p.y = floorY_ + 0.005f; hit = true; hitN = glm::vec3(0, 1, 0); }

                    if (hit && fric > 1e-4f) {
                        const glm::vec3 disp = p - q;
                        const glm::vec3 tang = disp - hitN * glm::dot(disp, hitN);
                        p -= tang * fric;
                    }

                    const glm::vec3 dv = p - tgt;
                    const float dl2 = glm::dot(dv, dv);
                    if (clothCarry <= 0.0f) {
                        if (dl2 > 0.45f * 0.45f) p = tgt + dv * (0.45f / std::sqrt(dl2));
                    } else p = withinReach(p, tgt, g.reach[i]);
                    if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) p = tgt;
                    g.bodyClearance[i] = std::clamp(minSurfDist, 0.0f, 0.12f);
                }
            }
            static const int kPsSeams = cc::perf::stageId("body.cloth.seams");
            static const int kPsPostSeam = cc::perf::stageId("body.cloth.post_seam_collision");
            cc::perf::Lap seamLap;
            for (int sp = 0; sp < 8; ++sp) {
                for (const auto& cs : g.clothSeams) {
                    const float wa = clothInvM_[cs.a], wb = clothInvM_[cs.b];
                    const float wsum = wa + wb;
                    if (wsum <= 0.0f) continue;
                    glm::vec3& pa = g.simPos[cs.a];
                    glm::vec3& pb = g.simPos[cs.b];
                    const glm::vec3 d = pb - pa;
                    const float L = glm::length(d);
                    if (L > cs.restLen && L > 1e-7f) {
                        const glm::vec3 c = (d / L) * (L - cs.restLen) / wsum;
                        pa += c * wa;
                        pb -= c * wb;
                    }
                }
            }
            seamLap.lap(kPsSeams);
            // Post-seam collision pass: keep stitched armhole/shoulder/waist seams outside skin and outer layer outside inner layer
            if (useBvh) {
                if (s == sub - 1) {
                    std::vector<clo3d::Vec3> pVec(nv);
                    #pragma omp parallel for schedule(static) if (nv > 512)
                    for (size_t i = 0; i < nv; ++i) pVec[i] = clo3d::Vec3(g.simPos[i].x, g.simPos[i].y, g.simPos[i].z);
                    bodyCollider_->project(pVec, clothInvM_, clearTarget, nullptr, 0.0f, nullptr,
                                           armSide.mode ? &armSide : nullptr);
                    #pragma omp parallel for schedule(static) if (nv > 512)
                    for (size_t i = 0; i < nv; ++i) {
                        if (clothInvM_[i] <= 0.0f) { g.bodyClearance[i] = 0.008f; continue; }
                        glm::vec3& p = g.simPos[i];
                        const glm::vec3 np(pVec[i].x, pVec[i].y, pVec[i].z);
                        const float pushed = glm::length(np - p);
                        p = np;
                        if (outer && envMaxY > envMinY + 0.02f && p.y >= envMinY - 0.01f && p.y <= envMaxY + 0.01f) {
                            const float fy = std::clamp((p.y - envMinY) / (envMaxY - envMinY) * 31.0f, 0.0f, 30.999f);
                            const int y0 = int(fy), y1 = std::min(31, y0 + 1);
                            const float wy = fy - float(y0);
                            const float dx = p.x - pelvisC.x, dz = p.z - pelvisC.z;
                            const float r = std::hypot(dx, dz);
                            const float ft = std::clamp((std::atan2(dx, dz) + 3.14159265f) / 6.2831853f * 32.0f, 0.0f, 31.999f);
                            const int t0s = int(ft) & 31, t1s = (t0s + 1) & 31;
                            const float wt = ft - std::floor(ft);
                            const float r00 = innerEnvDil[size_t(y0 * 32 + t0s)], r10 = innerEnvDil[size_t(y0 * 32 + t1s)];
                            const float r01 = innerEnvDil[size_t(y1 * 32 + t0s)], r11 = innerEnvDil[size_t(y1 * 32 + t1s)];
                            const float rEnv = (r00 * (1.0f - wt) + r10 * wt) * (1.0f - wy) + (r01 * (1.0f - wt) + r11 * wt) * wy;
                            if (rEnv > 0.05f && r > 0.04f && r < rEnv + 0.0105f && std::abs(dx) < rEnv + 0.045f) {
                                const float pushR = rEnv + 0.0105f;
                                p.x = pelvisC.x + (dx / r) * pushR;
                                p.z = pelvisC.z + (dz / r) * pushR;
                            }
                        }
                        g.bodyClearance[i] = pushed > 1e-4f ? 0.008f : 0.015f;
                    }
                    seamLap.lap(kPsPostSeam);
                }
            } else {
                for (size_t i = 0; i < nv; ++i) {
                    if (clothInvM_[i] <= 0.0f) continue;
                    glm::vec3& p = g.simPos[i];
                    for (const LiveCap& c : caps) {
                        const float r = c.r + minSkinClear;
                        const float cullR = r + 0.04f;
                        const float u = std::clamp(glm::dot(p - c.a, c.ab) * c.invAb2, 0.0f, 1.0f);
                        const glm::vec3 cp = c.a + u * c.ab;
                        const glm::vec3 dd = p - cp;
                        const float d2 = glm::dot(dd, dd);
                        if (d2 >= cullR * cullR) continue;
                        const float dlen = std::sqrt(std::max(d2, 1e-12f));
                        if (dlen < r) p = cp + (dd / dlen) * r;
                    }
                    const glm::vec3 dtgt = p - g.target[i];
                    if (glm::dot(dtgt, dtgt) < 0.26f * 0.26f) {
                        const float sd = glm::dot(g.bodyN[i], p) - g.bodyD[i];
                        if (sd < 0.0f && sd > -0.14f) p -= g.bodyN[i] * sd;
                    }
                    if (outer && envMaxY > envMinY + 0.02f && p.y >= envMinY - 0.01f && p.y <= envMaxY + 0.01f) {
                        const float fy = std::clamp((p.y - envMinY) / (envMaxY - envMinY) * 31.0f, 0.0f, 30.999f);
                        const int y0 = int(fy), y1 = std::min(31, y0 + 1);
                        const float wy = fy - float(y0);
                        const float dx = p.x - pelvisC.x, dz = p.z - pelvisC.z;
                        const float r = std::hypot(dx, dz);
                        const float ft = std::clamp((std::atan2(dx, dz) + 3.14159265f) / 6.2831853f * 32.0f, 0.0f, 31.999f);
                        const int t0s = int(ft) & 31, t1s = (t0s + 1) & 31;
                        const float wt = ft - std::floor(ft);
                        const float r00 = innerEnvDil[size_t(y0 * 32 + t0s)], r10 = innerEnvDil[size_t(y0 * 32 + t1s)];
                        const float r01 = innerEnvDil[size_t(y1 * 32 + t0s)], r11 = innerEnvDil[size_t(y1 * 32 + t1s)];
                        const float rEnv = (r00 * (1.0f - wt) + r10 * wt) * (1.0f - wy) + (r01 * (1.0f - wt) + r11 * wt) * wy;
                        if (rEnv > 0.05f && r > 0.04f && r < rEnv + 0.0105f && std::abs(dx) < rEnv + 0.045f) {
                            const float pushR = rEnv + 0.0105f;
                            p.x = pelvisC.x + (dx / r) * pushR;
                            p.z = pelvisC.z + (dz / r) * pushR;
                        }
                    }
                }
            }
        }
        uploadGarment(g, g.simPos);
    }
    {   // rest detection: how far the solved (displayed) cloth moved since the previous step
        if (nonLiveFrameSnap_.size() != garments_.size()) nonLiveFrameSnap_.assign(garments_.size(), {});
        nonLiveMoveScratch_.clear();
        bool fresh = false;
        for (size_t gi : stepOrder) {
            const BodyGarment& g = garments_[gi];
            std::vector<glm::vec3>& snap = nonLiveFrameSnap_[gi];
            if (snap.size() != g.simPos.size()) fresh = true;
            else
                for (size_t i = 0; i < g.simPos.size(); ++i) nonLiveMoveScratch_.push_back(glm::length(g.simPos[i] - snap[i]));
            snap = g.simPos;
        }
        if (fresh || nonLiveMoveScratch_.empty()) {
            lastNonLiveMotionMm_ = lastNonLiveMotionMaxMm_ = lastNonLiveMotionMeanMm_ = 1e9f;
        } else {
            double sum = 0.0;
            float mx = 0.0f;
            for (float d : nonLiveMoveScratch_) { sum += d; mx = std::max(mx, d); }
            const size_t k = std::min(nonLiveMoveScratch_.size() - 1, size_t(double(nonLiveMoveScratch_.size()) * 0.99));
            std::nth_element(nonLiveMoveScratch_.begin(), nonLiveMoveScratch_.begin() + std::ptrdiff_t(k), nonLiveMoveScratch_.end());
            lastNonLiveMotionMm_ = nonLiveMoveScratch_[k] * 1000.0f;
            lastNonLiveMotionMaxMm_ = mx * 1000.0f;
            lastNonLiveMotionMeanMm_ = float(sum / double(nonLiveMoveScratch_.size())) * 1000.0f;
        }
        // windowed mean shape: drift of each window mean from the anchor of the current calm streak
        if (nonLiveWinSum_.size() != garments_.size()) { nonLiveWinSum_.assign(garments_.size(), {}); nonLiveWinReset_ = true; }
        if (nonLiveWinPrevMean_.size() != garments_.size()) nonLiveWinPrevMean_.assign(garments_.size(), {});
        if (nonLiveWinReset_) {
            for (auto& v : nonLiveWinSum_) v.clear();
            for (auto& v : nonLiveWinPrevMean_) v.clear();
            nonLiveWinCount_ = 0;
            nonLiveCalmWindows_ = 0;
            nonLiveWinReset_ = false;
        }
        for (size_t gi : stepOrder) {
            const BodyGarment& g = garments_[gi];
            std::vector<glm::vec3>& sum = nonLiveWinSum_[gi];
            if (sum.size() != g.simPos.size()) { sum.assign(g.simPos.size(), glm::vec3(0.0f)); nonLiveWinPrevMean_[gi].clear(); }
            for (size_t i = 0; i < g.simPos.size(); ++i) sum[i] += g.simPos[i];
        }
        if (++nonLiveWinCount_ >= std::max(2, clothRestWindow)) {
            // window mean vs the anchor (the mean shape where the current calm streak began)
            const float inv = 1.0f / float(nonLiveWinCount_);
            nonLiveMoveScratch_.clear();
            bool comparable = true;
            for (size_t gi : stepOrder) {
                std::vector<glm::vec3>& sum = nonLiveWinSum_[gi];
                if (nonLiveWinPrevMean_[gi].size() != sum.size()) comparable = false;
                for (glm::vec3& v : sum) v *= inv;   // sum now holds this window's mean
            }
            if (comparable)
                for (size_t gi : stepOrder) {
                    const std::vector<glm::vec3>& m = nonLiveWinSum_[gi];
                    const std::vector<glm::vec3>& anchor = nonLiveWinPrevMean_[gi];
                    for (size_t i = 0; i < m.size(); ++i) nonLiveMoveScratch_.push_back(glm::length(m[i] - anchor[i]));
                }
            bool calmWin = false;
            if (comparable && !nonLiveMoveScratch_.empty()) {
                float mx = 0.0f;
                for (float d : nonLiveMoveScratch_) mx = std::max(mx, d);
                const size_t k = std::min(nonLiveMoveScratch_.size() - 1, size_t(double(nonLiveMoveScratch_.size()) * 0.99));
                std::nth_element(nonLiveMoveScratch_.begin(), nonLiveMoveScratch_.begin() + std::ptrdiff_t(k), nonLiveMoveScratch_.end());
                lastNonLiveDriftP99Mm_ = nonLiveMoveScratch_[k] * 1000.0f;
                lastNonLiveDriftMaxMm_ = mx * 1000.0f;
                calmWin = lastNonLiveDriftP99Mm_ < clothRestP99Mm && lastNonLiveDriftMaxMm_ < clothRestMaxMm;
            } else {
                lastNonLiveDriftP99Mm_ = lastNonLiveDriftMaxMm_ = 1e9f;
            }
            if (calmWin) ++nonLiveCalmWindows_;
            else {   // the streak (re)starts here: this window's mean becomes the anchor
                nonLiveCalmWindows_ = 0;
                for (size_t gi : stepOrder) nonLiveWinPrevMean_[gi] = nonLiveWinSum_[gi];
            }
            for (size_t gi : stepOrder) std::fill(nonLiveWinSum_[gi].begin(), nonLiveWinSum_[gi].end(), glm::vec3(0.0f));
            nonLiveWinCount_ = 0;
        }
    }
    if (useBvh && !handledByLiveSim) {
        lastBodyPenFrac_ = totPenVerts ? float(totPen) / float(totPenVerts) : 0.0f;
        lastBodyMaxDepthMm_ = maxPenMm;
        // This step has consumed the body motion since the last pose update. Until the next update the body is
        // static, so friction must not see that motion again (the live clo3d path does the same with liveCollider_).
        bodyCollider_->snapToCurrent();
    }
    lastClothMs = msSince(t0);
}

void BodySystem::drawGarments(const glm::mat4& view, const glm::mat4& proj, const glm::vec3& camPos, const BodyLights& L, bool translucent) {
    bool any = false;
    if (translucent) {
        for (const BodyGarment& g : garments_) any |= g.visible && !g.procedural && fabric.count(fabricKey(g)) != 0;
        if (!any) return;
    }
    for (const BodyGarment& g : garments_) any |= g.visible;
    const bool anyWear = wearables_ && (wearables_->hasFootwear() || wearables_->hasSocks() || wearables_->accessoryCount() > 0);
    if (!any && !anyWear) return;
    if (any && garmentShader_) {
    const Shader* current = nullptr;
    bool ready[2] = {false, false};
    auto useFor = [&](const BodyGarment& g) -> const Shader& {
    const bool special = specialFabric(g);
    const Shader& sh = special ? *garmentSpecial_ : *garmentShader_;
    if (current != &sh) { sh.use(); current = &sh; }
    if (ready[special]) return sh;
    ready[special] = true;
    sh.setMat4("uView", view);
    sh.setMat4("uProj", proj);
    sh.setMat4("uModel", glm::mat4(1.0f));
    sh.setVec3("uCamPos", camPos);
    sh.setVec3("uKeyDir", L.keyDir); sh.setVec3("uKeyColor", L.keyColor);
    sh.setVec3("uFillDir", L.fillDir); sh.setVec3("uFillColor", L.fillColor);
    sh.setVec3("uRimDir", L.rimDir); sh.setVec3("uRimColor", L.rimColor);
    sh.setFloat("uAmbientStrength", L.ambient);
    cc::rendering::bindLightingUniforms(sh.id());
    return sh;
    };
    glEnable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);   // single-layer cloth: both sides visible (sleeve and hem interiors)
    glEnable(GL_POLYGON_OFFSET_FILL);
    for (BodyGarment& g : garments_) {
        if (!g.visible) continue;
        if (g.procedural && translucent) continue;
        if (g.procedural && g.name == "shoes" && wearables_ && wearables_->hasFootwear()) continue;
        if (g.procedural && g.name == "necklace" && wearables_ && wearables_->hasAccessoryKind(clo3d::AccessoryKind::Necklace)) continue;
        const Shader& sh = useFor(g);
        glPolygonOffset(-1.0f - 0.8f * float(g.layer), -2.0f - 2.0f * float(g.layer));
        sh.setInt("uStrainView", showStrainMap && g.vboStrain ? 1 : 0);
        sh.setFloat("uFoldShading", g.procedural ? 0.0f : g.foldShading);
        sh.setInt("uSareeMode", (!g.procedural && g.saree.enabled) ? 1 : 0);
        if (!g.procedural && g.saree.enabled) {
            sh.setInt("uSareeFamily", g.saree.family);
            sh.setVec3("uSareeBody", g.saree.bodyColor);
            sh.setVec3("uSareeSecondary", g.saree.secondaryColor);
            sh.setVec3("uSareeBorder", g.saree.borderColor);
            sh.setVec3("uSareePallu", g.saree.palluColor);
            sh.setVec3("uSareeZari", g.saree.zariColor);
            sh.setVec4("uSareeLayout", g.saree.layout);
            sh.setVec4("uSareeWidths", g.saree.widths);
            sh.setVec4("uSareeMotif", g.saree.motif);
            sh.setVec4("uSareeOptions", g.saree.options);
        }
        drawGarmentFabric(sh, g, translucent);
        if (g.vaoHem && !g.hemEdges.empty() && (fabricOf(g, "").opacity < 0.995f) == translucent) {
            glPolygonOffset(0.0f, 0.0f);   // a waistband's folded edge must not come through the shirt over it
            glBindVertexArray(g.vaoHem);
            glVertexAttrib1f(3, 0.0f);
            glDrawElements(GL_TRIANGLES, GLsizei(g.hemEdges.size() * 6), GL_UNSIGNED_INT, nullptr);
        }
    }
    glBindVertexArray(0);
    glDisable(GL_POLYGON_OFFSET_FILL);
    if (translucent) return;

    // 3D colour-coded seams matching the 2D Pattern Window
    bool hasSeams = false;
    if (show3DSeams) for (const auto& g : garments_) if (g.visible && g.vaoSeam && !g.seamEdges.empty()) { hasSeams = true; break; }
    if (hasSeams) {
        if (!seamProg_) {
            static const char* svs = "#version 330 core\nlayout(location=0) in vec3 aP; layout(location=1) in vec3 aC; uniform mat4 uVP; out vec3 vC; void main(){ vC=aC; gl_Position=uVP*vec4(aP,1.0); }";
            static const char* sfs = "#version 330 core\nin vec3 vC; out vec4 o; void main(){ o=vec4(vC, 1.0); }";
            auto cp = [](GLenum t, const char* s) { GLuint x = glCreateShader(t); glShaderSource(x, 1, &s, nullptr); glCompileShader(x); return x; };
            GLuint v = cp(GL_VERTEX_SHADER, svs), f = cp(GL_FRAGMENT_SHADER, sfs);
            seamProg_ = glCreateProgram(); glAttachShader(seamProg_, v); glAttachShader(seamProg_, f); glLinkProgram(seamProg_);
            glDeleteShader(v); glDeleteShader(f);
        }
        const glm::mat4 vp = proj * view;
        glUseProgram(seamProg_);
        glUniformMatrix4fv(glGetUniformLocation(seamProg_, "uVP"), 1, GL_FALSE, &vp[0][0]);
        glLineWidth(2.2f);
        glDepthFunc(GL_LEQUAL);
        for (const auto& g : garments_) {
            if (!g.visible || !g.vaoSeam || g.seamEdges.empty()) continue;
            glBindVertexArray(g.vaoSeam);
            glDrawArrays(GL_LINES, 0, GLsizei(g.seamEdges.size() * 2));
        }
        glLineWidth(1.0f);
        glDepthFunc(GL_LESS);
        glBindVertexArray(0);
    }

    // Lit clo3d GarmentDetails (topstitching, brass/pearl buttons, rivets, belt loops)
    bool hasDet = false;
    if (showGarmentDetails) for (const auto& g : garments_) if (g.visible && g.vaoDet && !g.detailIdx.empty()) { hasDet = true; break; }
    if (hasDet) {
        if (!detailProg_) {
            static const char* dvs = "#version 330 core\nlayout(location=0) in vec3 aP; layout(location=1) in vec3 aN; layout(location=2) in vec3 aC; uniform mat4 uVP; out vec3 vN,vC,vW; void main(){ vW=aP; vN=aN; vC=aC; gl_Position=uVP*vec4(aP,1.0); }";
            static const char* dfs = "#version 330 core\nin vec3 vN,vC,vW; uniform vec3 uKeyDir,uKeyColor,uCamPos; uniform float uAmb; out vec4 o; void main(){ vec3 N=normalize(vN); vec3 L=normalize(uKeyDir); vec3 V=normalize(uCamPos-vW); float ndl=max(dot(N,L),0.0)*0.85+0.15; vec3 H=normalize(L+V); float sp=pow(max(dot(N,H),0.0),32.0)*0.35; o=vec4(vC*(uAmb*0.45+uKeyColor*ndl)+vec3(sp),1.0); }";
            auto cp = [](GLenum t, const char* s) { GLuint x = glCreateShader(t); glShaderSource(x, 1, &s, nullptr); glCompileShader(x); return x; };
            GLuint v = cp(GL_VERTEX_SHADER, dvs), f = cp(GL_FRAGMENT_SHADER, dfs);
            detailProg_ = glCreateProgram(); glAttachShader(detailProg_, v); glAttachShader(detailProg_, f); glLinkProgram(detailProg_);
            glDeleteShader(v); glDeleteShader(f);
        }
        const glm::mat4 vp = proj * view;
        glUseProgram(detailProg_);
        glUniformMatrix4fv(glGetUniformLocation(detailProg_, "uVP"), 1, GL_FALSE, &vp[0][0]);
        glUniform3fv(glGetUniformLocation(detailProg_, "uKeyDir"), 1, &L.keyDir.x);
        glUniform3fv(glGetUniformLocation(detailProg_, "uKeyColor"), 1, &L.keyColor.x);
        glUniform3fv(glGetUniformLocation(detailProg_, "uCamPos"), 1, &camPos.x);
        glUniform1f(glGetUniformLocation(detailProg_, "uAmb"), L.ambient);
        glDepthFunc(GL_LEQUAL);
        for (const auto& g : garments_) {
            if (!g.visible || !g.vaoDet || g.detailIdx.empty()) continue;
            glBindVertexArray(g.vaoDet);
            glDrawElements(GL_TRIANGLES, GLsizei(g.detailIdx.size()), GL_UNSIGNED_INT, nullptr);
        }
        glDepthFunc(GL_LESS);
        glBindVertexArray(0);
    }
    }
    if (wearables_) {
        wearables_->draw(view, proj, camPos, L);
    }
}

void BodySystem::resetClothDrape() {
    liveIdleFrames_ = 0;
    clothGrabActive = false;
    clothGrabGarment = clothGrabVert = -1;
    for (BodyGarment& g : garments_) {
        if (!g.visible || g.target.empty()) continue;
        g.simPos = g.target;
        g.simPrev = g.target;
        g.carryPos.clear();
        g.simInit = clothDynamics && g.dynamic;
        uploadGarment(g, g.target);
    }
}

void BodySystem::clearClothPins() {
    for (BodyGarment& g : garments_) std::fill(g.userPinned.begin(), g.userPinned.end(), uint8_t(0));
}

void BodySystem::setAllGarmentsDynamic(bool dyn) {
    clothDynamics = dyn || clothDynamics;
    for (BodyGarment& g : garments_) {
        if (g.procedural || g.name == "briefs" || g.engineKind == "briefs") continue;
        g.dynamic = dyn;
        if (g.visible && dyn && !g.simInit && !g.target.empty()) {
            g.simPos = g.target; g.simPrev = g.target; g.carryPos.clear(); g.simInit = true;
        }
    }
    markGarmentsDirty();
}

int BodySystem::ensureReadyGarmentsLoaded(bool showDefault) {
    bool hasReady = false;
    for (const auto& g : garments_) if (g.engineInstance.empty() && !g.procedural) { hasReady = true; break; }
    if (!hasReady && !assetDir_.empty()) {
        loadGarments((std::filesystem::path(assetDir_) / ".." / "garments").lexically_normal().string());
        if (!showDefault) for (auto& g : garments_) if (g.engineInstance.empty() && !g.procedural) g.visible = false;
    }
    return int(garments_.size());
}

void BodySystem::applyOutfitPreset(int presetId) {
    liveSim_.reset();
    liveCollider_.reset();
    prevLiveBodyVerts_.clear();
    ensureReadyGarmentsLoaded(false);
    const std::string want = (presetId == 1) ? ",blouse,circle_skirt,shoes,"
                           : (presetId == 2) ? ",tee,jeans,belt,shoes,"
                           : (presetId == 3) ? ",school_uniform,shoes,"
                           : (presetId == 4) ? ",tee,denim_shorts,shoes,"
                           : "";
    clothDynamics = true;
    clothPlaying = true;
    for (BodyGarment& g : garments_) {
        if (!g.engineInstance.empty()) { g.visible = false; continue; }
        if (presetId == 0) { g.visible = false; continue; }
        g.visible = (want.find("," + g.name + ",") != std::string::npos);
        if (g.visible && !g.procedural && g.name != "briefs") g.dynamic = true;
    }
    if (presetId > 0) {
        enabled = true;
        look.apparel = 2;   // pure skin underneath real 3D draped clothes (never painted shorts)
    }
    markGarmentsDirty();
    updateGarments();
    resetClothDrape();
}

bool BodySystem::pickClothVertex(const glm::vec3& rayOrig, const glm::vec3& rayDir, int& outGarment, int& outVert, glm::vec3& outHit) const {
    const glm::vec3 dir = glm::normalize(rayDir);
    float bestT = 1e9f;
    outGarment = outVert = -1;
    for (size_t gi = 0; gi < garments_.size(); ++gi) {
        const BodyGarment& g = garments_[gi];
        if (!g.visible || g.procedural || g.pos.empty() || g.idx.size() < 3) continue;
        for (size_t t = 0; t + 2 < g.idx.size(); t += 3) {
            const uint32_t i0 = g.idx[t], i1 = g.idx[t + 1], i2 = g.idx[t + 2];
            const glm::vec3 &a = g.pos[i0], &b = g.pos[i1], &c = g.pos[i2];
            const glm::vec3 e1 = b - a, e2 = c - a, pvec = glm::cross(dir, e2);
            const float det = glm::dot(e1, pvec);
            if (std::abs(det) < 1e-7f) continue;
            const float invDet = 1.0f / det;
            const glm::vec3 tvec = rayOrig - a;
            const float u = glm::dot(tvec, pvec) * invDet;
            if (u < 0.0f || u > 1.0f) continue;
            const glm::vec3 qvec = glm::cross(tvec, e1);
            const float v = glm::dot(dir, qvec) * invDet;
            if (v < 0.0f || u + v > 1.0f) continue;
            const float dist = glm::dot(e2, qvec) * invDet;
            if (dist > 0.02f && dist < bestT) {
                bestT = dist;
                outGarment = int(gi);
                const float w = 1.0f - u - v;
                outVert = int((w >= u && w >= v) ? i0 : (u >= v ? i1 : i2));
                outHit = g.pos[size_t(outVert)];
            }
        }
    }
    return outGarment >= 0;
}

void BodySystem::toggleClothPin(int garmentIdx, int vertIdx) {
    if (garmentIdx < 0 || garmentIdx >= int(garments_.size())) return;
    BodyGarment& g = garments_[size_t(garmentIdx)];
    if (vertIdx < 0 || vertIdx >= int(g.pos.size())) return;
    if (g.userPinned.size() != g.pos.size()) g.userPinned.assign(g.pos.size(), 0);
    g.userPinned[size_t(vertIdx)] = g.userPinned[size_t(vertIdx)] ? 0 : 1;
}

void BodySystem::snapshotClothCalmRef() {
    for (BodyGarment& g : garments_) {
        if (g.visible && g.dynamic && g.simPos.size() == g.target.size()) g.calmRefPos = g.simPos;
    }
}

BodySystem::ClothStats BodySystem::clothStats() const {
    ClothStats st{};
    double sumDev = 0.0, sumCalm = 0.0;
    size_t cnt = 0, calmCnt = 0;
    for (const BodyGarment& g : garments_) {
        if (!g.visible || g.procedural) continue;
        ++st.visible;
        if (g.dynamic && clothDynamics) ++st.dynamic;
        st.seamPairs += int(g.clothSeams.size());
        for (uint8_t p : g.userPinned) st.pins += (p != 0);
        if (g.simPos.size() == g.target.size()) {
            for (size_t i = 0; i < g.simPos.size(); ++i) {
                const float dMm = glm::length(g.simPos[i] - g.target[i]) * 1000.0f;
                sumDev += dMm;
                st.maxDevMm = std::max(st.maxDevMm, dMm);
                ++cnt;
            }
            for (const auto& cs : g.clothSeams) {
                const float gap = std::max(0.0f, glm::length(g.simPos[cs.b] - g.simPos[cs.a]) - cs.restLen) * 1000.0f;
                st.maxSeamGapMm = std::max(st.maxSeamGapMm, gap);
            }
            if (g.calmRefPos.size() == g.simPos.size()) {
                for (size_t i = 0; i < g.simPos.size(); ++i) {
                    const float cd = glm::length(g.simPos[i] - g.calmRefPos[i]) * 1000.0f;
                    sumCalm += cd;
                    st.calmDeltaMaxMm = std::max(st.calmDeltaMaxMm, cd);
                    ++calmCnt;
                }
            }
        }
    }
    st.meanDevMm = cnt ? float(sumDev / double(cnt)) : 0.0f;
    st.calmDeltaMeanMm = calmCnt ? float(sumCalm / double(calmCnt)) : 0.0f;
    st.stepMs = float(lastClothMs);
    st.liveClo3d = (liveSim_ != nullptr && engineGarmentCount() > 0);
    if (st.liveClo3d && liveCollider_) {
        const auto& sol = liveSim_->solver();
        const auto pen = liveCollider_->measure(sol.positions, 0.0f, &sol.invMass);
        st.bodyPenFrac = pen.particles ? float(pen.penetrating) / float(pen.particles) : 0.0f;
        st.bodyMaxDepthMm = pen.maxDepth * 1000.0f;
        st.maxSeamGapMm = liveSim_->maxSeamGap() * 1000.0f;
    } else if (bodyCollider_ && bodyCollider_->valid()) {
        size_t tp = 0, tv = 0;
        float md = 0.0f;
        for (const BodyGarment& g : garments_) {
            if (!g.visible || g.procedural || !g.dynamic || g.simPos.empty()) continue;
            std::vector<clo3d::Vec3> pVec(g.simPos.size());
            std::vector<float> im(g.simPos.size(), 1.0f);
            for (size_t i = 0; i < g.simPos.size(); ++i) {
                pVec[i] = clo3d::Vec3(g.simPos[i].x, g.simPos[i].y, g.simPos[i].z);
                if (i < g.pinWeight.size() && g.pinWeight[i] >= 0.98f) im[i] = 0.0f;
            }
            const auto pen = bodyCollider_->measure(pVec, 0.0f, &im);
            tp += pen.penetrating;
            tv += pen.particles;
            md = std::max(md, pen.maxDepth * 1000.0f);
        }
        st.bodyPenFrac = tv ? float(tp) / float(tv) : 0.0f;
        st.bodyMaxDepthMm = md;
    } else {
        st.bodyPenFrac = lastBodyPenFrac_;
        st.bodyMaxDepthMm = lastBodyMaxDepthMm_;
    }
    return st;
}


// ------------------------------------------------------------------------------------------------------------------------------
// accessories (procedural, original geometry)
// ------------------------------------------------------------------------------------------------------------------------------
namespace {
// tube of radius r along a polyline (closed or open), seg sides, smooth normals
void makeTube(const std::vector<glm::vec3>& path, bool closed, float r, int seg, std::vector<glm::vec3>& P, std::vector<glm::vec3>& N,
              std::vector<uint32_t>& I) {
    const size_t n = path.size();
    if (n < 2) return;
    const uint32_t base = uint32_t(P.size());
    glm::vec3 prevNormal(0.0f);
    for (size_t i = 0; i < n; ++i) {
        glm::vec3 a = path[closed ? (i + n - 1) % n : (i == 0 ? 0 : i - 1)];
        glm::vec3 b = path[closed ? (i + 1) % n : std::min(i + 1, n - 1)];
        glm::vec3 t = glm::normalize(b - a);
        glm::vec3 ref = (i == 0) ? (std::abs(t.y) < 0.9f ? glm::vec3(0, 1, 0) : glm::vec3(1, 0, 0)) : prevNormal;
        glm::vec3 u = glm::normalize(ref - t * glm::dot(ref, t));   // parallel transport of the frame
        prevNormal = u;
        glm::vec3 w = glm::cross(t, u);
        for (int k = 0; k < seg; ++k) {
            float ang = 6.2831853f * float(k) / float(seg);
            glm::vec3 d = std::cos(ang) * u + std::sin(ang) * w;
            P.push_back(path[i] + d * r);
            N.push_back(d);
        }
    }
    const size_t rings = closed ? n : n - 1;
    for (size_t i = 0; i < rings; ++i)
        for (int k = 0; k < seg; ++k) {
            uint32_t a = base + uint32_t(i * size_t(seg) + size_t(k)), b = base + uint32_t(i * size_t(seg) + size_t((k + 1) % seg));
            uint32_t c = base + uint32_t(((i + 1) % n) * size_t(seg) + size_t(k)), d = base + uint32_t(((i + 1) % n) * size_t(seg) + size_t((k + 1) % seg));
            I.insert(I.end(), {a, c, b, b, c, d});
        }
}
void makeBox(const glm::vec3& c, const glm::vec3& ex, const glm::vec3& ey, const glm::vec3& ez, std::vector<glm::vec3>& P,
             std::vector<glm::vec3>& N, std::vector<uint32_t>& I) {
    const glm::vec3 ax[3] = {ex, ey, ez};
    for (int f = 0; f < 6; ++f) {
        const int a = f / 2;
        const float s = (f % 2) ? 1.0f : -1.0f;
        const glm::vec3 n = glm::normalize(ax[a]) * s;
        const glm::vec3 u = ax[(a + 1) % 3], v = ax[(a + 2) % 3];
        const uint32_t b = uint32_t(P.size());
        const glm::vec3 fc = c + ax[a] * s;
        P.insert(P.end(), {fc - u - v, fc + u - v, fc + u + v, fc - u + v});
        N.insert(N.end(), {n, n, n, n});
        if (s > 0) I.insert(I.end(), {b, b + 1, b + 2, b, b + 2, b + 3});
        else I.insert(I.end(), {b, b + 2, b + 1, b, b + 3, b + 2});
    }
}
}  // namespace

namespace {
// closest point on triangle (a, b, c) to p (Ericson, Real-Time Collision Detection 5.1.5)
glm::vec3 closestOnTri(const glm::vec3& p, const glm::vec3& a, const glm::vec3& b, const glm::vec3& c) {
    const glm::vec3 ab = b - a, ac = c - a, ap = p - a;
    const float d1 = glm::dot(ab, ap), d2 = glm::dot(ac, ap);
    if (d1 <= 0.0f && d2 <= 0.0f) return a;
    const glm::vec3 bp = p - b;
    const float d3 = glm::dot(ab, bp), d4 = glm::dot(ac, bp);
    if (d3 >= 0.0f && d4 <= d3) return b;
    const float vc = d1 * d4 - d3 * d2;
    if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f) return a + ab * (d1 / (d1 - d3));
    const glm::vec3 cp = p - c;
    const float d5 = glm::dot(ab, cp), d6 = glm::dot(ac, cp);
    if (d6 >= 0.0f && d5 <= d6) return c;
    const float vb = d5 * d2 - d1 * d6;
    if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f) return a + ac * (d2 / (d2 - d6));
    const float va = d3 * d6 - d5 * d4;
    if (va <= 0.0f && (d4 - d3) >= 0.0f && (d5 - d6) >= 0.0f) return b + (c - b) * ((d4 - d3) / ((d4 - d3) + (d5 - d6)));
    const float den = 1.0f / (va + vb + vc);
    return a + ab * (vb * den) + ac * (vc * den);
}
}  // namespace

// binding for accessories that rest ON the skin (necklace chain). bindGarment picks anchor triangles through the 4
// nearest body vertices, which suits cloth; on the sparse nape junction of SMPL that bound chain vertices to triangles ~26 mm
// away with large local offsets that did not follow the skin under shape / pose (the chain sank 5 cm into the neck). Here
// every vertex binds to its 3 nearest triangles by true point-triangle distance (inverse-distance weights), so its local
// offset is the few-mm stand-off from the skin.
void BodySystem::bindToSkin(BodyGarment& g, const std::vector<float>& fit, const std::vector<float>& body) const {
    const auto& F = smpl_.faces;
    const size_t nf = F.size() / 3, nv = fit.size() / 3;
    std::vector<TriFrame> frames(nf);
    for (size_t t = 0; t < nf; ++t) frames[t] = triFrame(body.data(), &F[t * 3]);
    auto vtx = [&](uint16_t i) { return glm::vec3(body[size_t(i) * 3], body[size_t(i) * 3 + 1], body[size_t(i) * 3 + 2]); };
    g.anchorTri.resize(nv); g.anchorLocal.resize(nv); g.anchorW.resize(nv);
    #pragma omp parallel for schedule(dynamic, 16)
    for (long i = 0; i < long(nv); ++i) {
        const glm::vec3 q(fit[size_t(i) * 3], fit[size_t(i) * 3 + 1], fit[size_t(i) * 3 + 2]);
        int bt[3] = {0, 0, 0};
        float bd[3] = {1e9f, 1e9f, 1e9f};
        for (size_t t = 0; t < nf; ++t) {
            const glm::vec3 cp = closestOnTri(q, vtx(F[t * 3]), vtx(F[t * 3 + 1]), vtx(F[t * 3 + 2]));
            const float d = glm::length(q - cp);
            if (d >= bd[2]) continue;
            int k = 2;
            while (k > 0 && d < bd[k - 1]) { bd[k] = bd[k - 1]; bt[k] = bt[k - 1]; --k; }
            bd[k] = d; bt[k] = int(t);
        }
        float wsum = 0.0f;
        for (int a = 0; a < BodyGarment::kAnchors; ++a) {
            const int t = bt[std::min(a, 2)];
            const TriFrame& fr = frames[size_t(t)];
            const glm::vec3 d = q - fr.c;
            g.anchorTri[size_t(i)][size_t(a)] = t;
            g.anchorLocal[size_t(i)][size_t(a)] = glm::vec3(glm::dot(d, fr.e1), glm::dot(d, fr.e2), glm::dot(d, fr.n));
            const float w = a < 3 ? 1.0f / std::max(bd[a], 5e-4f) : 0.0f;
            g.anchorW[size_t(i)][size_t(a)] = w;
            wsum += w;
        }
        for (int a = 0; a < BodyGarment::kAnchors; ++a) g.anchorW[size_t(i)][size_t(a)] /= std::max(wsum, 1e-12f);
    }
}

void BodySystem::buildProceduralAccessories() {
    // body-bound accessories are generated on the SMPL template (beta = 0, rest pose) and bound exactly like garments
    const std::vector<float> body = smpl_.v_template;
    std::vector<float> J;
    {
        J.assign(kJ * 3, 0.0f);
        for (int j = 0; j < kJ; ++j)
            for (int i = 0; i < kV; ++i) {
                const float w = smpl_.joint_reg[size_t(j) * kV + size_t(i)];
                if (w != 0.0f) for (int c = 0; c < 3; ++c) J[size_t(j) * 3 + size_t(c)] += w * body[size_t(i) * 3 + size_t(c)];
            }
    }
    auto radiusAt = [&](float y, float ang, glm::vec2 ctr, float band, float xLimit) {
        float best = 0.0f;
        for (int i = 0; i < kV; ++i) {
            const float vy = body[size_t(i) * 3 + 1];
            if (std::abs(vy - y) > band) continue;
            const float vx = body[size_t(i) * 3] - ctr.x, vz = body[size_t(i) * 3 + 2] - ctr.y;
            if (std::abs(body[size_t(i) * 3]) > xLimit) continue;
            float a = std::atan2(vx, vz), d = std::abs(std::remainder(a - ang, 6.2831853f));
            if (d < 0.22f) best = std::max(best, std::hypot(vx, vz));
        }
        return best;
    };
    auto addProc = [&](const std::string& name, int layer, const glm::vec3& col, float rough, float sheen, std::vector<glm::vec3>& P,
                       std::vector<uint32_t>& I, bool onSkin = false) {
        BodyGarment g;
        g.name = name;
        g.procedural = true;
        g.dynamic = false;
        g.category = "accessory";
        g.layer = layer;
        g.color = g.presetColor = col;
        g.roughness = rough;
        g.sheen = sheen;
        g.idx = I;
        g.uv.assign(P.size(), glm::vec2(0.0f));
        std::vector<float> fit(P.size() * 3);
        for (size_t i = 0; i < P.size(); ++i) for (int k = 0; k < 3; ++k) fit[i * 3 + size_t(k)] = P[i][k];
        if (onSkin) bindToSkin(g, fit, body); else bindGarment(g, fit, body);
        finishGarmentGL(g);
        garments_.push_back(std::move(g));
    };
    // necklace: fine chain at the base of the neck (lower in front), small pendant
    {
        // the chain is draped, not a horizontal ring. Back half: around the neck at the nape height (neck column
        // only, |x| <= 7 cm). Front half: a U from the neck sides down to the sternum notch, each point placed on the front
        // body surface. (The Phase 15-19 ring took the radius of everything within 16 cm of the midline at clavicle height,
        // i.e. the shoulders: a shoulder-wide loop floating in front of the chest.)
        // back arc at the base of the neck (on the trapezius): higher up it lay inside the welded FLAME neck, which covers the
        // SMPL neck down to ~5 cm below the neck joint (found in the nape section was 57 mm inside the visible skin)
        const float yBack = J[12 * 3 + 1] - 0.044f, yFront = J[12 * 3 + 1] - 0.072f;
        const glm::vec2 ctr(0.0f, J[12 * 3 + 2] - 0.005f);
        auto frontZ = [&](float x, float y) {   // front body surface z at (x, y)
            float best = -1e9f;
            for (float rad : {0.006f, 0.012f, 0.02f}) {
                for (int i = 0; i < kV; ++i) {
                    const float vx = body[size_t(i) * 3], vy = body[size_t(i) * 3 + 1], vz = body[size_t(i) * 3 + 2];
                    if (vz > ctr.y && std::abs(vx - x) < rad && std::abs(vy - y) < rad) best = std::max(best, vz);
                }
                if (best > -1e8f) break;
            }
            return best;
        };
        std::vector<glm::vec3> path;
        // back: from the left side (+90 deg) round the nape (180) to the right side (-90)
        float sideR = 0.5f * (radiusAt(yBack, 1.5707963f, ctr, 0.012f, 0.066f) + radiusAt(yBack, -1.5707963f, ctr, 0.012f, 0.066f));
        if (sideR <= 0.0f) sideR = 0.058f;
        sideR = std::min(sideR, 0.064f);
        for (int k = 0; k <= 28; ++k) {
            const float ang = 1.5707963f + 3.14159265f * float(k) / 28.0f;
            float r = radiusAt(yBack, ang, ctr, 0.012f, 0.068f);
            if (r <= 0.0f) r = sideR;
            r = std::min(r, 0.064f) + 0.0030f;
            path.push_back(glm::vec3(std::clamp(ctr.x + r * std::sin(ang), -0.066f, 0.066f), yBack, ctr.y + r * std::cos(ang)));
        }
        // front: U from the right side back up to the left side, lowest at the sternum notch
        const float W = std::min(sideR + 0.0030f, 0.066f);
        for (int k = 1; k < 36; ++k) {
            const float sgn = -1.0f + 2.0f * float(k) / 36.0f;   // -1 right side .. +1 left side
            const float x = std::clamp(W * sgn * (0.75f + 0.25f * std::abs(sgn)), -0.066f, 0.066f);
            const float y = yFront + (yBack - yFront) * std::pow(std::abs(sgn), 1.6f);
            float z = frontZ(x, y);
            if (z < -1e8f) z = ctr.y + W * std::sqrt(std::max(0.0f, 1.0f - sgn * sgn));
            path.push_back(glm::vec3(x, y, z + 0.0030f));
        }
        // rest the chain ON the skin: project every point onto the template surface (closest point on the SMPL triangles) with a
        // 3.5 mm stand-off along the triangle normal, then relax along the chain and re-project (the neck-base sides had no
        // vertices in their angular sector and floated 4-6 cm above the shoulder slope)
        {
            const auto& F = smpl_.faces;
            const size_t nf = F.size() / 3;
            auto vtx = [&](uint16_t i) { return glm::vec3(body[size_t(i) * 3], body[size_t(i) * 3 + 1], body[size_t(i) * 3 + 2]); };
            auto project = [&](glm::vec3 q) {
                float bd = 1e9f;
                glm::vec3 best = q, bn(0.0f, 0.0f, 1.0f);
                for (size_t t = 0; t < nf; ++t) {
                    const glm::vec3 a = vtx(F[t * 3]), b = vtx(F[t * 3 + 1]), c = vtx(F[t * 3 + 2]);
                    const glm::vec3 cp = closestOnTri(q, a, b, c);
                    const float d = glm::dot(q - cp, q - cp);
                    if (d < bd) { bd = d; best = cp; bn = glm::normalize(glm::cross(b - a, c - a)); }
                }
                return best + bn * 0.0035f;
            };
            for (int it = 0; it < 3; ++it) {
                for (auto& q : path) { q.x = std::clamp(q.x, -0.065f, 0.065f); q = project(q); q.x = std::clamp(q.x, -0.066f, 0.066f); }
                std::vector<glm::vec3> sm = path;
                for (size_t k = 0; k < path.size(); ++k)
                    sm[k] = 0.5f * path[k] + 0.25f * (path[(k + path.size() - 1) % path.size()] + path[(k + 1) % path.size()]);
                path = sm;
            }
            for (auto& q : path) { q.x = std::clamp(q.x, -0.065f, 0.065f); q = project(q); q.x = std::clamp(q.x, -0.066f, 0.066f); }
        }
        std::vector<glm::vec3> P, N;
        std::vector<uint32_t> I;
        makeTube(path, true, 0.0014f, 6, P, N, I);
        const glm::vec3 fr = path[29 + 17];   // lowest point of the front U (sternum notch)
        std::vector<glm::vec3> drop;
        for (int k = 0; k <= 8; ++k) {
            float a = 6.2831853f * float(k) / 8.0f;
            drop.push_back(fr + glm::vec3(0.006f * std::sin(a), -0.010f - 0.008f * (1.0f - std::cos(a)) * 0.5f, 0.004f));
        }
        makeTube(drop, true, 0.0022f, 6, P, N, I);
        addProc("necklace", 3, {0.83f, 0.68f, 0.36f}, 0.30f, 0.1f, P, I, true);
    }
    // belt: 3.5 cm leather band just above the pelvis joint, over trousers, with a buckle
    {
        const float yc = J[0 * 3 + 1] + 0.062f, hh = 0.0175f;
        const glm::vec2 ctr(0.0f, J[0 * 3 + 2]);
        std::vector<glm::vec3> P, N;
        std::vector<uint32_t> I;
        const int segs = 72;
        for (int k = 0; k < segs; ++k) {
            const float ang = 6.2831853f * float(k) / float(segs) - 3.14159265f;
            const float r = radiusAt(yc, ang, ctr, 0.02f, 0.25f) + 0.005f;
            const glm::vec3 d(std::sin(ang), 0.0f, std::cos(ang));
            const glm::vec3 c(ctr.x + r * d.x, yc, ctr.y + r * d.z);
            P.push_back(c + glm::vec3(0, hh, 0)); N.push_back(d);
            P.push_back(c - glm::vec3(0, hh, 0)); N.push_back(d);
        }
        for (int k = 0; k < segs; ++k) {
            uint32_t a = uint32_t(2 * k), b = uint32_t(2 * ((k + 1) % segs));
            I.insert(I.end(), {a, a + 1, b, b, a + 1, b + 1});
        }
        const float rf = radiusAt(yc, 0.0f, ctr, 0.02f, 0.25f) + 0.0085f;
        makeBox(glm::vec3(ctr.x, yc, ctr.y + rf), glm::vec3(0.026f, 0, 0), glm::vec3(0, 0.021f, 0), glm::vec3(0, 0, 0.003f), P, N, I);
        addProc("belt", 3, {0.20f, 0.12f, 0.08f}, 0.55f, 0.15f, P, I, true);
    }
    // shoes: offset shell of the feet (toes, ankles), thicker sole
    {
        std::vector<int> map(static_cast<size_t>(kV), -1);
        std::vector<glm::vec3> P, N;
        std::vector<float> nrm;
        zdskin::computeVertexNormals(body, smpl_.faces, nrm);
        const float ankleY = 0.5f * (J[7 * 3 + 1] + J[8 * 3 + 1]) + 0.01f;
        for (int i = 0; i < kV; ++i) {
            const float* w = &smpl_.weights[size_t(i) * kJ];
            if (w[7] + w[8] + w[10] + w[11] < 0.6f || body[size_t(i) * 3 + 1] > ankleY) continue;
            const glm::vec3 p(body[size_t(i) * 3], body[size_t(i) * 3 + 1], body[size_t(i) * 3 + 2]);
            const glm::vec3 n(nrm[size_t(i) * 3], nrm[size_t(i) * 3 + 1], nrm[size_t(i) * 3 + 2]);
            map[size_t(i)] = int(P.size());
            P.push_back(p + n * (0.005f + 0.010f * std::max(0.0f, -n.y)));
            N.push_back(n);
        }
        std::vector<uint32_t> I;
        for (size_t t = 0; t + 2 < smpl_.faces.size(); t += 3) {
            int a = map[smpl_.faces[t]], b = map[smpl_.faces[t + 1]], c = map[smpl_.faces[t + 2]];
            if (a >= 0 && b >= 0 && c >= 0) I.insert(I.end(), {uint32_t(a), uint32_t(b), uint32_t(c)});
        }
        addProc("shoes", 3, {0.12f, 0.10f, 0.09f}, 0.45f, 0.10f, P, I);
    }
}

void BodySystem::setHeadAnchors(const glm::vec3& eyeL, const glm::vec3& eyeR, const glm::vec3& lobeL, const glm::vec3& lobeR, float templeHalfW,
                                const glm::vec3& studL, const glm::vec3& studR) {
    std::vector<bool> vis;
    std::vector<glm::vec3> cols;
    std::vector<glm::vec2> mats;
    for (const auto& a : headAcc_) { vis.push_back(a.visible); cols.push_back(a.color); mats.push_back({a.roughness, a.metallic}); }
    for (auto& a : headAcc_) {
        if (a.vao) glDeleteVertexArrays(1, &a.vao);
        GLuint b[2] = {a.vbo, a.ibo};
        glDeleteBuffers(2, b);
    }
    headAcc_.clear();
    // glasses: rounded-rectangle rims in front of the corneas, bridge, temples to behind the ears
    {
        HeadAccessory g;
        g.name = "glasses";
        g.color = g.presetColor = {0.05f, 0.05f, 0.06f};
        g.roughness = 0.30f;
        const float zLens = std::max(eyeL.z, eyeR.z) + 0.021f;
        std::vector<glm::vec3> innerPts;
        for (const glm::vec3* e : {&eyeL, &eyeR}) {
            std::vector<glm::vec3> rim;
            const float hw = 0.025f, hh = 0.018f, rr = 0.008f;
            for (int k = 0; k < 40; ++k) {
                const float a = 6.2831853f * float(k) / 40.0f;
                const float cx = std::cos(a), cy = std::sin(a);
                const float px = std::copysign(std::pow(std::abs(cx), 0.55f), cx) * hw, py = std::copysign(std::pow(std::abs(cy), 0.55f), cy) * hh;
                rim.push_back(glm::vec3(e->x + px, e->y - 0.002f + py, zLens - 0.004f * (px * px) / (hw * hw) - 0.002f));
                (void)rr;
            }
            makeTube(rim, true, 0.0016f, 6, g.p, g.n, g.idx);
            const float s = e->x > 0.0f ? 1.0f : -1.0f;
            innerPts.push_back(glm::vec3(e->x - s * 0.025f, e->y + 0.004f, zLens - 0.002f));
            // temple: outer rim -> just in front of the ear at skull width -> hook down behind the ear
            const glm::vec3 hinge(e->x + s * 0.026f, e->y + 0.006f, zLens - 0.006f);
            const glm::vec3 lobe = s > 0 ? lobeL : lobeR;
            const float xt = s * (templeHalfW + 0.006f);
            std::vector<glm::vec3> temple = {hinge, glm::vec3(xt, e->y + 0.008f, zLens - 0.03f), glm::vec3(xt, e->y + 0.010f, lobe.z - 0.005f),
                                             glm::vec3(xt + s * 0.001f, e->y - 0.010f, lobe.z - 0.022f),
                                             glm::vec3(xt, e->y - 0.028f, lobe.z - 0.026f)};
            makeTube(temple, false, 0.0015f, 6, g.p, g.n, g.idx);
        }
        std::vector<glm::vec3> bridge;
        for (int k = 0; k <= 10; ++k) {
            const float u = float(k) / 10.0f;
            glm::vec3 q = glm::mix(innerPts[0], innerPts[1], u);
            q.y += 0.006f * std::sin(3.14159265f * u);
            q.z += 0.003f * std::sin(3.14159265f * u);
            bridge.push_back(q);
        }
        makeTube(bridge, false, 0.0014f, 6, g.p, g.n, g.idx);
        headAcc_.push_back(std::move(g));
    }
    // hoop earrings hanging from the lobes
    {
        HeadAccessory g;
        g.name = "earrings";
        g.color = g.presetColor = {0.86f, 0.70f, 0.38f};
        g.roughness = 0.25f;
        g.metallic = 1.0f;
        for (const glm::vec3* l : {&lobeL, &lobeR}) {
            std::vector<glm::vec3> hoop;
            const float s = l->x > 0.0f ? 1.0f : -1.0f;
            for (int k = 0; k < 28; ++k) {
                const float a = 6.2831853f * float(k) / 28.0f;
                hoop.push_back(*l + glm::vec3(s * 0.002f, -0.010f + 0.010f * std::cos(a), 0.010f * std::sin(a)));
            }
            makeTube(hoop, true, 0.0011f, 6, g.p, g.n, g.idx);
        }
        headAcc_.push_back(std::move(g));
    }
    // small round studs on the front of the lobes
    {
        HeadAccessory g;
        g.name = "studs";
        g.color = g.presetColor = {0.90f, 0.89f, 0.86f};
        g.roughness = 0.12f;
        g.metallic = 1.0f;
        const int rings = 8, segs = 14;
        const float r = 0.0021f;
        for (const glm::vec3* a : {&studL, &studR}) {
            const glm::vec3 c = *a + glm::vec3(a->x > 0.0f ? 0.0008f : -0.0008f, 0.0f, 0.0004f);
            const uint32_t base = uint32_t(g.p.size());
            for (int i = 0; i <= rings; ++i)
                for (int k = 0; k < segs; ++k) {
                    const float th = 3.14159265f * float(i) / float(rings), ph = 6.2831853f * float(k) / float(segs);
                    const glm::vec3 n(std::sin(th) * std::cos(ph), std::cos(th), std::sin(th) * std::sin(ph));
                    g.p.push_back(c + r * n);
                    g.n.push_back(n);
                }
            for (int i = 0; i < rings; ++i)
                for (int k = 0; k < segs; ++k) {
                    const uint32_t p0 = base + uint32_t(i * segs + k), p1 = base + uint32_t(i * segs + (k + 1) % segs);
                    g.idx.insert(g.idx.end(), {p0, p1, p0 + uint32_t(segs), p1, p1 + uint32_t(segs), p0 + uint32_t(segs)});
                }
        }
        headAcc_.push_back(std::move(g));
    }
    for (size_t i = 0; i < headAcc_.size(); ++i) {
        if (i < vis.size()) { headAcc_[i].visible = vis[i]; headAcc_[i].color = cols[i]; headAcc_[i].roughness = mats[i].x; headAcc_[i].metallic = mats[i].y; }
        uploadHeadAccessory(headAcc_[i]);
    }
}

void BodySystem::uploadHeadAccessory(HeadAccessory& a) {
    std::vector<float> buf(a.p.size() * 8, 0.0f);
    for (size_t i = 0; i < a.p.size(); ++i)
        for (int k = 0; k < 3; ++k) { buf[i * 8 + size_t(k)] = a.p[i][k]; buf[i * 8 + 3 + size_t(k)] = a.n[i][k]; }
    glGenVertexArrays(1, &a.vao);
    glGenBuffers(1, &a.vbo);
    glGenBuffers(1, &a.ibo);
    glBindVertexArray(a.vao);
    glBindBuffer(GL_ARRAY_BUFFER, a.vbo);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(buf.size() * sizeof(float)), buf.data(), GL_STATIC_DRAW);
    glEnableVertexAttribArray(0); glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 8 * sizeof(float), reinterpret_cast<void*>(0));
    glEnableVertexAttribArray(1); glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 8 * sizeof(float), reinterpret_cast<void*>(3 * sizeof(float)));
    glEnableVertexAttribArray(2); glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, 8 * sizeof(float), reinterpret_cast<void*>(6 * sizeof(float)));
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, a.ibo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, GLsizeiptr(a.idx.size() * sizeof(uint32_t)), a.idx.data(), GL_STATIC_DRAW);
    glBindVertexArray(0);
}

void BodySystem::drawShadowCasters(const std::function<void(const glm::mat4&)>& setModel, const glm::mat4& headModel,
                                   bool withHeadAcc) const {
    if (!ready_ || !enabled) return;
    if (indexCount_ > 0 && vao_) {
        setModel(glm::translate(glm::mat4(1.0f), -headAlign_));   // same model matrix as draw()
        glBindVertexArray(vao_);
        glDrawElements(GL_TRIANGLES, GLsizei(indexCount_), GL_UNSIGNED_SHORT, nullptr);
    }
    setModel(glm::mat4(1.0f));
    for (const BodyGarment& g : garments_) {
        if (!g.visible || !g.vao || g.idx.empty()) continue;
        glBindVertexArray(g.vao);
        glDrawElements(GL_TRIANGLES, GLsizei(g.idx.size()), GL_UNSIGNED_INT, nullptr);
    }
    if (withHeadAcc) {
        setModel(headModel);
        for (const auto& a : headAcc_) {
            if (!a.visible || !a.vao || a.idx.empty()) continue;
            glBindVertexArray(a.vao);
            glDrawElements(GL_TRIANGLES, GLsizei(a.idx.size()), GL_UNSIGNED_INT, nullptr);
        }
    }
    glBindVertexArray(0);
}

void BodySystem::drawHeadAccessories(const glm::mat4& view, const glm::mat4& proj, const glm::vec3& camPos, const BodyLights& L,
                                     const glm::mat4& headModel) {
    bool any = false;
    for (const auto& a : headAcc_) any |= a.visible;
    if (!any || !garmentShader_) return;
    const Shader& sh = *garmentShader_;
    sh.use();
    sh.setMat4("uView", view);
    sh.setMat4("uProj", proj);
    sh.setMat4("uModel", headModel);
    sh.setVec3("uCamPos", camPos);
    sh.setVec3("uKeyDir", L.keyDir); sh.setVec3("uKeyColor", L.keyColor);
    sh.setVec3("uFillDir", L.fillDir); sh.setVec3("uFillColor", L.fillColor);
    sh.setVec3("uRimDir", L.rimDir); sh.setVec3("uRimColor", L.rimColor);
    sh.setFloat("uAmbientStrength", L.ambient);
    cc::rendering::bindLightingUniforms(sh.id());
    glEnable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    for (const auto& a : headAcc_) {
        if (!a.visible) continue;
        if (a.name == "glasses" && wearables_ && wearables_->hasAccessoryKind(clo3d::AccessoryKind::Spectacles)) continue;
        sh.setVec3("uColor", a.color);
        sh.setVec4("uFabric", glm::vec4(a.roughness, 0.0f, 0.0f, 1.0f));
        sh.setFloat("uMetallic", a.metallic);
        sh.setInt("uWeave", 0);
        sh.setFloat("uOpacity", 1.0f);
        sh.setFloat("uMetalFabric", 0.0f);
        glBindVertexArray(a.vao);
        glDrawElements(GL_TRIANGLES, GLsizei(a.idx.size()), GL_UNSIGNED_INT, nullptr);
    }
    glBindVertexArray(0);
}

void BodySystem::exportDisplayMesh(std::vector<glm::vec3>& P, std::vector<glm::vec3>& N, std::vector<uint32_t>& idx) const {
    const size_t n = dispPos_.size() / 3;
    P.resize(n); N.resize(n);
    for (size_t i = 0; i < n; ++i) {
        P[i] = glm::vec3(dispPos_[i * 3], dispPos_[i * 3 + 1], dispPos_[i * 3 + 2]) - headAlign_;
        N[i] = glm::vec3(dispNrm_[i * 3], dispNrm_[i * 3 + 1], dispNrm_[i * 3 + 2]);
    }
    idx.assign(idxCpu_.begin(), idxCpu_.end());
}

bool BodySystem::exportRig(GltfSkinnedMesh& out, float fps, float seconds) {
    if (!ready_) return false;
    out.name = "smpl_body_rigged";
    out.jointNames.clear();
    for (int j = 0; j < kJ; ++j) out.jointNames.push_back(smplJointName(j));
    out.parents.assign(smpl_.parents.begin(), smpl_.parents.end());
    out.parents[0] = -1;
    out.restJoints.resize(kJ);
    for (int j = 0; j < kJ; ++j) out.restJoints[size_t(j)] = glm::vec3(smpl_.joints[size_t(j) * 3], smpl_.joints[size_t(j) * 3 + 1], smpl_.joints[size_t(j) * 3 + 2]);
    GltfPrimitive& p = out.prim;
    p.pos.resize(kV); p.uv.clear();
    std::vector<float> restV = smpl_.v_shaped;   // with the fingers and toes as posed: the file has no joints for them
    HandFootState lw = limbs;
    if (shod()) lw.toes = {};
    if (limbRig_.posed(lw)) { std::vector<glm::mat3> unused; limbRig_.applyPose(restV, lw, unused); }
    for (int i = 0; i < kV; ++i) p.pos[size_t(i)] = glm::vec3(restV[size_t(i) * 3], restV[size_t(i) * 3 + 1], restV[size_t(i) * 3 + 2]);
    std::vector<float> nrm;
    zdskin::computeVertexNormals(restV, smpl_.faces, nrm);
    p.nrm.resize(kV);
    for (int i = 0; i < kV; ++i) p.nrm[size_t(i)] = glm::vec3(nrm[size_t(i) * 3], nrm[size_t(i) * 3 + 1], nrm[size_t(i) * 3 + 2]);
    p.idx.assign(smpl_.faces.begin(), smpl_.faces.end());
    out.joints.resize(kV); out.weights.resize(kV);
    for (int i = 0; i < kV; ++i) {   // top-4 influences, renormalised
        std::array<std::pair<float, int>, kJ> w;
        for (int j = 0; j < kJ; ++j) w[size_t(j)] = {smpl_.weights[size_t(i) * kJ + size_t(j)], j};
        std::partial_sort(w.begin(), w.begin() + 4, w.end(), [](auto& a, auto& b) { return a.first > b.first; });
        float s = w[0].first + w[1].first + w[2].first + w[3].first;
        for (int k = 0; k < 4; ++k) { out.joints[size_t(i)][size_t(k)] = uint16_t(w[size_t(k)].second); out.weights[size_t(i)][k] = s > 0 ? w[size_t(k)].first / s : (k == 0 ? 1.0f : 0.0f); }
    }
    // animation frames: the active motion clip, or the static pose as a single-key clip
    out.fps = fps;
    out.rotations.clear();
    out.rootTranslation.clear();
    MotionPlayer mp = motion;
    const bool anim = mp.active();
    const int frames = anim ? std::max(2, int(std::round(std::min(seconds, mp.duration()) * fps)) + 1) : 2;
    for (int f = 0; f < frames; ++f) {
        mp.t = double(f) / fps;
        glm::mat3 R[kJ];
        glm::vec3 root = pose.rootOffset;
        if (anim) {
            glm::vec3 mo;
            mp.sample(R, mo);
            root += mo;
            if (layerPoseOnMotion) for (int j = 0; j < kJ; ++j) R[j] = R[j] * eulerDegToMat(pose.e[j]);
        } else {
            for (int j = 0; j < kJ; ++j) R[j] = eulerDegToMat(pose.e[j]);
        }
        std::vector<glm::quat> q(kJ);
        for (int j = 0; j < kJ; ++j) q[size_t(j)] = glm::normalize(glm::quat_cast(R[j]));
        out.rotations.push_back(q);
        out.rootTranslation.push_back(root);
    }
    // the viewport lifts every frame so the lowest point rests on the rest-pose sole plane (groundLock, + 12 mm on
    // shoes); the clip carries the same lift in its root translation, so an importer sees the character where the editor shows it
    // (the reconstruction test found the GLB 20-31 mm lower than the viewport before this).
    out.groundLift.assign(out.rotations.size(), 0.0f);
    if (groundLock) {
        std::vector<glm::vec3> P;
        for (size_t f = 0; f < out.rotations.size(); ++f) {
            float dy = 0.0f;
            lbsReference(out, f, false, P, dy);
            out.rootTranslation[f].y += dy;
            out.groundLift[f] = dy;
        }
    }
    out.animationName = anim ? mp.clips()[size_t(mp.clip)].name : std::string("static_pose");
    out.licence = "SMPL Model License: non-commercial scientific research only (MPI)";
    out.source = "SMPL neutral (ZD_ECN export), FaceBuilder Phase 15 shape";
    return true;
}

void BodySystem::lbsReference(const GltfSkinnedMesh& rig, size_t frame, bool top4, std::vector<glm::vec3>& out, float& groundLockDy) const {
    out.clear();
    groundLockDy = 0.0f;
    if (!ready_ || frame >= rig.rotations.size()) return;
    const auto& J = smpl_.joints;
    auto jp = [&](int j) { return glm::vec3(J[size_t(j) * 3], J[size_t(j) * 3 + 1], J[size_t(j) * 3 + 2]); };
    glm::mat3 G[kJ];
    glm::vec3 T[kJ], tj[kJ];
    for (int j = 0; j < kJ; ++j) {
        const glm::mat3 R = glm::mat3_cast(rig.rotations[frame][size_t(j)]);
        const int p = smpl_.parents[size_t(j)];
        if (j == 0 || p < 0) { G[j] = R; T[j] = jp(0); }
        else { G[j] = G[p] * R; T[j] = T[p] + G[p] * (jp(j) - jp(p)); }
    }
    const glm::vec3 root = frame < rig.rootTranslation.size() ? rig.rootTranslation[frame] : glm::vec3(0.0f);
    for (int j = 0; j < kJ; ++j) tj[j] = T[j] - G[j] * jp(j) + root;
    out.resize(kV);
    float minY = 1e9f;
    for (int v = 0; v < kV; ++v) {
        glm::mat3 M(0.0f);
        glm::vec3 t(0.0f);
        if (top4) {
            for (int k = 0; k < 4; ++k) { const int j = rig.joints[size_t(v)][size_t(k)]; const float w = rig.weights[size_t(v)][k]; M += w * G[j]; t += w * tj[j]; }
        } else {
            const float* w = &smpl_.weights[size_t(v) * kJ];
            for (int j = 0; j < kJ; ++j) { if (w[j] == 0.0f) continue; M += w[j] * G[j]; t += w[j] * tj[j]; }
        }
        out[size_t(v)] = M * glm::vec3(smpl_.v_shaped[size_t(v) * 3], smpl_.v_shaped[size_t(v) * 3 + 1], smpl_.v_shaped[size_t(v) * 3 + 2]) + t;
        minY = std::min(minY, out[size_t(v)].y - root.y);
    }
    if (groundLock) {
        float lift = restMinY_ - minY;
        for (const BodyGarment& g : garments_) if (g.visible && g.name == "shoes") lift += 0.012f;
        groundLockDy = lift - (frame < rig.groundLift.size() ? rig.groundLift[frame] : 0.0f);   // what the clip still lacks
    }
}


// ------------------------------------------------------------------------------------------------------------------------------
// rigging (Phase 16)
// ------------------------------------------------------------------------------------------------------------------------------
int BodySystem::ikChainForJoint(int j) {
    switch (j) {
        case 20: case 18: return 0;
        case 21: case 19: return 1;
        case 7: case 4: return 2;
        case 8: case 5: return 3;
        default: return -1;
    }
}

// closest point to p on a solid of the body: a capsule, or two capsules side by side with the space between them filled
struct BodySolid { glm::vec3 a0, a1, b0, b1; float r; };
static glm::vec3 closestInside(const BodySolid& s, const glm::vec3& p) {
    auto onSeg = [&](const glm::vec3& u, const glm::vec3& v) {
        const glm::vec3 d = v - u;
        return u + d * std::clamp(glm::dot(p - u, d) / std::max(glm::dot(d, d), 1e-9f), 0.0f, 1.0f);
    };
    return onSeg(onSeg(s.a0, s.a1), onSeg(s.b0, s.b1));
}

// the parts of the body a limb must stay out of, in the current pose
int BodySystem::limbSolids(int chain, BodySolid* out) const {
    int n = 0;
    auto add = [&](int s0, int s1, float extra) {
        auto end = [&](int s, bool second) { const auto& cd = capDefs_[size_t(s)]; return posed_.T[second ? cd.jb : cd.ja] + posed_.G[second ? cd.jb : cd.ja] * cd.offset; };
        out[n++] = {end(s0, false), end(s0, true), end(s1, false), end(s1, true), 0.5f * (capDefs_[size_t(s0)].radius + capDefs_[size_t(s1)].radius) + extra};
    };
    if (chain < 2) {      // the capsules lie inside the body: some room for the skin, and for the clothes
        add(0, 1, 0.030f); add(2, 3, 0.028f); add(4, 5, 0.028f); add(7, 7, 0.012f); add(16, 16, 0.015f); add(18, 18, 0.015f);
    } else {
        const int o = chain == 2 ? 18 : 16;
        add(o, o, 0.010f); add(o + 1, o + 1, 0.010f); add(chain == 2 ? 21 : 20, chain == 2 ? 21 : 20, 0.012f);
    }
    return n;
}

// Deepest overlap of a limb with them; way: the shortest move of the limb's end that lifts the limb over the obstacle.
float BodySystem::limbOverlap(int chain, glm::vec3* way) const {
    static const int kUp[4] = {16, 17, 1, 2}, kMid[4] = {18, 19, 4, 5}, kEnd[4] = {20, 21, 7, 8};
    std::array<BodySolid, 12> solids;
    const int n = limbSolids(chain, solids.data());
    const bool arm = chain < 2;
    const glm::vec3 A = posed_.T[kUp[chain]], E = posed_.T[kMid[chain]], W = posed_.T[kEnd[chain]];
    const glm::vec3 front = posed_.G[arm ? 9 : 0] * glm::vec3(0, 0, 1);
    const float rUp = capDefs_[size_t(arm ? (chain == 0 ? 10 : 13) : (chain == 2 ? 16 : 18))].radius, rLow = capDefs_[size_t(arm ? (chain == 0 ? 11 : 14) : (chain == 2 ? 17 : 19))].radius;
    float worst = 0.0f;
    if (way) *way = glm::vec3(0.0f);
    for (int k = 0; k < 15; ++k) {
        const bool up = k < 4;
        const glm::vec3 p = up ? glm::mix(A, E, 0.55f + 0.15f * float(k)) : glm::mix(E, W, float(k - 4) / 10.0f);
        for (int s = 0; s < n; ++s) {
            const BodySolid& b = solids[size_t(s)];
            const glm::vec3 d = p - closestInside(b, p);
            const float pen = b.r + 0.8f * (up ? rUp : rLow) - glm::length(d);
            if (pen <= worst) continue;
            worst = pen;
            if (!way) continue;
            glm::vec3 c = glm::cross(W - A, 0.5f * ((b.a1 - b.a0) + (b.b1 - b.b0)));      // over the obstacle, not along it
            if (glm::length(c) < 1e-5f) c = front;
            c = glm::normalize(c);
            const float over = glm::dot(d, c);
            if (std::abs(over) > 0.012f ? over < 0.0f : glm::dot(c, front) < 0.0f) c = -c;
            const float reach = glm::clamp(glm::dot(p - A, W - A) / std::max(1e-6f, glm::dot(W - A, W - A)), 0.35f, 1.0f);
            *way = c * (std::max(pen, b.r + 0.8f * (up ? rUp : rLow) - std::abs(over)) / reach);
        }
    }
    return worst;
}

// The knee and the elbow are hinges, so the end effector fixes everything but one number: how far the elbow / knee swings
// around the line from the shoulder / hip to the hand / foot. That angle is chosen the way a person holds the limb: elbows
// down and a little out, knees forward, no twist past the joint, and the limb outside the trunk and the other leg.
float BodySystem::solveIK(int chain, const glm::vec3& targetWorld, int iterations) {
    static const int kChains[4][3] = {{16, 18, 20}, {17, 19, 21}, {1, 4, 7}, {2, 5, 8}};
    if (!ready_ || chain < 0 || chain > 3) return -1.0f;
    const int a = kChains[chain][0], b = kChains[chain][1], c = kChains[chain][2];
    const bool arm = chain < 2;
    const float side = chain % 2 == 0 ? 1.0f : -1.0f;      // + = the character's left
    if (motion.active() && !layerPoseOnMotion) { motion.setClip(-1); motion.playing = false; }
    const glm::vec3 t = targetWorld + headAlign_;   // SMPL space
    auto rotBetween = [](glm::vec3 u, glm::vec3 v) {
        u = glm::normalize(u); v = glm::normalize(v);
        const float d = std::clamp(glm::dot(u, v), -1.0f, 1.0f);
        glm::vec3 ax = glm::cross(u, v);
        if (glm::length(ax) < 1e-6f) {
            if (d > 0.0f) return glm::mat3(1.0f);
            ax = glm::cross(u, std::abs(u.y) < 0.9f ? glm::vec3(0, 1, 0) : glm::vec3(1, 0, 0));
        }
        return glm::mat3_cast(glm::angleAxis(std::acos(d), glm::normalize(ax)));
    };
    const auto& J = smpl_.joints;
    auto jp = [&](int j) { return glm::vec3(J[size_t(j) * 3], J[size_t(j) * 3 + 1], J[size_t(j) * 3 + 2]); };
    const glm::vec3 u0 = jp(b) - jp(a), f0 = jp(c) - jp(b), u0n = glm::normalize(u0);
    // reach over the hinge angle: |u0 + R(h) f0|^2 = |u0|^2 + |f0|^2 + 2 (A cos h + B sin h + C)
    const float hA = arm ? u0.x * f0.x + u0.z * f0.z : u0.y * f0.y + u0.z * f0.z;
    const float hB = arm ? u0.x * f0.z - u0.z * f0.x : u0.z * f0.y - u0.y * f0.z;
    const float hC = arm ? u0.y * f0.y : u0.x * f0.x;
    const float hyp = std::max(1e-6f, std::hypot(hA, hB)), straight = std::atan2(hB, hA);
    const int ax = arm ? 1 : 0;
    const float lo = jointLimitMinDeg(b)[ax], hi = jointLimitMaxDeg(b)[ax];
    const float bendSign = hi > -lo ? 1.0f : -1.0f;
    const float ownR[2] = {capDefs_[size_t(arm ? (chain == 0 ? 10 : 13) : (chain == 2 ? 16 : 18))].radius,
                           capDefs_[size_t(arm ? (chain == 0 ? 11 : 14) : (chain == 2 ? 17 : 19))].radius};
    float err = 0.0f;
    glm::vec3 goal = t, detour(0.0f);
    for (int it = 0; it < std::max(1, iterations); ++it) {
        poseNow();
        if (it > 0) {
            // an almost straight limb cannot swing out of the way: its end goes round the obstacle instead
            glm::vec3 way(0.0f);
            const float over = ikAvoidBody && it + 1 < iterations ? limbOverlap(chain, &way) : 0.0f;
            if (over > 0.002f) {
                detour += 0.7f * way;
                if (glm::length(detour) > 0.16f) detour *= 0.16f / glm::length(detour);
            } else if (glm::length(posed_.T[c] - goal) < 3e-4f) break;
        }
        const glm::vec3 A = posed_.T[a];
        const glm::mat3 frame = posed_.G[arm ? 9 : 0];     // chest / pelvis: x = the character's left, y up, z front
        std::array<BodySolid, 12> solids;
        int nSolid = 0;
        if (ikAvoidBody) nSolid = limbSolids(chain, solids.data());
        // the hand (foot) itself cannot be inside the body: the goal moves to the surface
        goal = t + detour;
        const float endR = arm ? 0.034f : 0.036f;
        for (int k = 0; k < 6; ++k) {
            float worst = 1e-4f;
            glm::vec3 push(0.0f);
            for (int s = 0; s < nSolid; ++s) {
                const glm::vec3 q = closestInside(solids[size_t(s)], goal), d = goal - q;
                const float l = glm::length(d), pen = solids[size_t(s)].r + endR - l;
                if (pen > worst) { worst = pen; push = (l > 0.01f ? d / l : frame * glm::vec3(0, 0, 1)) * pen; }
            }
            if (worst <= 1e-4f) break;
            goal += push;
        }
        const float d = std::max(1e-3f, glm::length(goal - A));
        const float cosH = std::clamp((0.5f * (d * d - glm::dot(u0, u0) - glm::dot(f0, f0)) - hC) / hyp, -1.0f, 1.0f);
        float bend = glm::degrees(straight + bendSign * std::acos(cosH));
        if (bend > 180.0f) bend -= 360.0f; else if (bend < -180.0f) bend += 360.0f;
        bend = std::clamp(bend, lo, hi);
        const glm::mat3 Rb = arm ? rotY(bend) : rotX(bend);
        const glm::vec3 w = u0 + Rb * f0, dir = glm::normalize(goal - A);
        const glm::mat3 R0 = rotBetween(w, dir);
        const int pa = smpl_.parents[size_t(a)];
        const glm::mat3 Gp = pa >= 0 ? posed_.G[pa] : glm::mat3(1.0f), GpT = glm::transpose(Gp);
        const glm::vec3 pole = glm::normalize(frame * (arm ? glm::vec3(0.55f * side, -0.75f, -0.35f) : glm::vec3(0.12f * side, 0.05f, 1.0f)));
        const glm::vec3 now = posed_.T[b] - A;
        auto cost = [&](float deg) {
            const glm::mat3 Ga = glm::mat3_cast(glm::angleAxis(glm::radians(deg), dir)) * R0;
            const glm::vec3 e = Ga * u0, E = A + e, W = E + Ga * Rb * f0;
            const glm::vec3 ep = e - dir * glm::dot(e, dir);
            const float amp = glm::length(ep) / glm::length(u0);
            float q = 0.0f;
            if (amp > 1e-3f) {
                const glm::vec3 en = glm::normalize(ep), pp = pole - dir * glm::dot(pole, dir), np = now - dir * glm::dot(now, dir);
                const float lp = glm::length(pp), ln = glm::length(np);
                if (lp > 1e-3f) q += amp * lp * (1.0f - glm::dot(en, pp / lp));
                if (ln > 0.01f) q += 0.12f * amp * (1.0f - glm::dot(en, np / ln));      // no jump while the handle is dragged
            }
            const glm::quat lq = glm::quat_cast(GpT * Ga);
            float tw = glm::degrees(2.0f * std::atan2(glm::dot(glm::vec3(lq.x, lq.y, lq.z), u0n), lq.w));
            if (tw > 180.0f) tw -= 360.0f; else if (tw < -180.0f) tw += 360.0f;
            const float over = std::max(0.0f, std::abs(tw) - (arm ? 85.0f : 40.0f)) / 25.0f;
            q += 0.02f * std::abs(tw) / 90.0f + 0.35f * over * over;
            for (int k = 0; k < 9; ++k) {        // outer half of the upper part, then the lower part
                const bool up = k < 3;
                const glm::vec3 p = up ? glm::mix(A, E, 0.55f + 0.2f * float(k)) : glm::mix(E, W, float(k - 3) / 6.0f);
                for (int s = 0; s < nSolid; ++s) {
                    const float pen = solids[size_t(s)].r + 0.8f * ownR[up ? 0 : 1] - glm::length(p - closestInside(solids[size_t(s)], p));
                    if (pen > 0.0f) q += 0.25f * (pen / 0.01f) * std::min(1.0f, pen / 0.01f);
                }
            }
            return q;
        };
        float best = 0.0f, bestQ = 1e9f;
        for (int k = 0; k < 60; ++k) { const float q = cost(6.0f * float(k)); if (q < bestQ) { bestQ = q; best = 6.0f * float(k); } }
        for (float step = 3.0f; step > 0.1f; step *= 0.5f)
            for (float s : {-step, step}) { const float q = cost(best + s); if (q < bestQ) { bestQ = q; best += s; } }
        const glm::mat3 Ga = glm::mat3_cast(glm::angleAxis(glm::radians(best), dir)) * R0;
        // the ball joint keeps its exact aimed rotation: clamping an Euler decomposition per component changes the rotation
        // itself (the Phase 14 preset trap)
        pose.e[a] = matToEulerDeg(GpT * Ga);
        pose.e[b] = arm ? glm::vec3(0.0f, bend, 0.0f) : glm::vec3(bend, 0.0f, 0.0f);
    }
    poseNow();
    err = glm::length(posed_.T[c] - t);
    poseDirty_ = true;
    return err;
}

float BodySystem::untangleLimbs() {
    if (!ready_) return 0.0f;
    const bool keep = ikAvoidBody;
    ikAvoidBody = true;
    float moved = 0.0f;
    for (int pass = 0; pass < 2; ++pass)
        for (int c : {2, 3, 0, 1}) {
            static const int kEnd[4] = {20, 21, 7, 8};
            poseNow();
            if (limbOverlap(c) < 0.016f) continue;      // free: the solids carry about that much room for skin and clothes
            const glm::vec3 k0 = posed_.T[kEnd[c] - 2 - (c >= 2 ? 1 : 0)], e0 = posed_.T[kEnd[c]];
            solveIK(c, e0 - headAlign_, 10);
            moved = std::max({moved, glm::length(posed_.T[kEnd[c]] - e0), glm::length(posed_.T[kEnd[c] - 2 - (c >= 2 ? 1 : 0)] - k0)});
        }
    ikAvoidBody = keep;
    return moved;
}

const char* BodySystem::handleName(int h) {
    static const char* const n[kHandleCount] = {"left_hand", "right_hand", "left_foot", "right_foot", "hips", "chest", "head"};
    return h >= 0 && h < kHandleCount ? n[h] : "";
}
int BodySystem::handleJoint(int h) {
    static const int j[kHandleCount] = {20, 21, 7, 8, 0, 9, 15};
    return h >= 0 && h < kHandleCount ? j[h] : -1;
}

glm::vec3 BodySystem::moveHandle(int h, const glm::vec3& d, unsigned pinned) {
    if (!ready_ || h < 0 || h >= kHandleCount) return glm::vec3(0.0f);
    if (useMotionGraph && !layerPoseOnMotion) useMotionGraph = false;
    if (motion.active() && !layerPoseOnMotion) { motion.setClip(-1); motion.playing = false; }
    const glm::vec3 before = [&] { poseNow(); return posed_.T[handleJoint(h)]; }();
    skeletonOnly_ = true;                       // joints only from here: no skinning, no floor contact
    poseNow();
    glm::vec3 limb[4];
    for (int c = 0; c < 4; ++c) limb[c] = posed_.T[handleJoint(c)];
    const glm::mat3 sole[2] = {posed_.G[7], posed_.G[8]};
    bool solve[4];
    for (int c = 0; c < 4; ++c) solve[c] = (pinned >> c) & 1u;
    auto turn = [&](int j, const glm::vec3& deg) { pose.e[j] = glm::clamp(pose.e[j] + deg, jointLimitMinDeg(j), jointLimitMaxDeg(j)); };
    if (h <= kFootR) {
        for (bool& s : solve) s = false;        // a limb moves alone; the others hang on the body, which stands still
        limb[h] += d; solve[h] = true;
    } else if (h == kHips) {
        pose.rootOffset.x = std::clamp(pose.rootOffset.x + d.x, -3.0f, 3.0f);
        pose.rootOffset.z = std::clamp(pose.rootOffset.z + d.z, -3.0f, 3.0f);
        // on the ground the lowest point always touches the floor: going down means pulling the feet up under the hips
        const bool planted = groundLock && (solve[2] || solve[3]);
        if (planted) for (int c = 0; c < 4; ++c) limb[c].y -= d.y;
        else pose.rootOffset.y = std::clamp(pose.rootOffset.y + d.y, -0.5f, 0.5f);
    } else if (h == kChest) {                   // three spine joints share the bend
        const float lever = std::max(0.1f, glm::length(posed_.T[9] - posed_.T[3]) + glm::length(posed_.T[9] - posed_.T[6]));   // joint 9 turns the chest, it does not carry it
        for (int j : {3, 6, 9}) turn(j, glm::degrees(glm::vec3(d.z, 0.0f, -d.x) / lever));
    } else {
        for (int j : {12, 15}) turn(j, glm::vec3(-d.y * 250.0f, d.x * 250.0f, 0.0f) * 0.5f);   // like taking the nose and pointing it
    }
    for (int c = 0; c < 4; ++c) if (solve[c]) solveIK(c, limb[c] - headAlign_, 6);
    // a foot keeps its angle to the floor while the knee bends; else its toes dig in and lift the body
    for (int c = 0; c < 2; ++c) if (solve[2 + c]) pose.e[7 + c] = matToEulerDeg(glm::transpose(posed_.G[4 + c]) * sole[c]);
    skeletonOnly_ = false;
    poseNow();
    poseDirty_ = true;
    return posed_.T[handleJoint(h)] - before;
}

void BodySystem::setWeightViz(int joint) {
    weightVizJoint_ = (joint >= 0 && joint < kJ) ? joint : -1;
    uploadWeightViz();
}

void BodySystem::uploadWeightViz() {
    if (!ready_) return;
    std::vector<float> w(static_cast<size_t>(kV), 0.0f);
    if (weightVizJoint_ >= 0) for (int i = 0; i < kV; ++i) w[size_t(i)] = smpl_.weights[size_t(i) * kJ + size_t(weightVizJoint_)];
    std::vector<float> wd = subdivide ? subdiv_.apply(w, 1, false) : w;
    if (!vboWeight_) glGenBuffers(1, &vboWeight_);
    glBindVertexArray(vao_);
    glBindBuffer(GL_ARRAY_BUFFER, vboWeight_);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(wd.size() * sizeof(float)), wd.data(), GL_STATIC_DRAW);
    glEnableVertexAttribArray(10);
    glVertexAttribPointer(10, 1, GL_FLOAT, GL_FALSE, sizeof(float), nullptr);
    glBindVertexArray(0);
}

bool BodySystem::savePose(const std::string& path) const {
    nlohmann::json j;
    j["schema"] = "facebuilder-pose-1";
    std::vector<float> pe;
    for (const auto& e : pose.e) { pe.push_back(e.x); pe.push_back(e.y); pe.push_back(e.z); }
    j["pose_euler_deg"] = pe;
    j["root_offset"] = {pose.rootOffset.x, pose.rootOffset.y, pose.rootOffset.z};
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(path).parent_path(), ec);
    std::ofstream f(path);
    f << j.dump(1);
    return bool(f);
}

bool BodySystem::loadPose(const std::string& path) {
    std::ifstream f(path);
    if (!f) return false;
    nlohmann::json j = nlohmann::json::parse(f, nullptr, false);
    if (j.is_discarded() || !j.contains("pose_euler_deg") || j["pose_euler_deg"].size() != kJ * 3) return false;
    for (int i = 0; i < kJ; ++i)
        pose.e[i] = glm::vec3(j["pose_euler_deg"][size_t(i) * 3], j["pose_euler_deg"][size_t(i) * 3 + 1], j["pose_euler_deg"][size_t(i) * 3 + 2]);
    if (j.contains("root_offset") && j["root_offset"].size() == 3) pose.rootOffset = glm::vec3(j["root_offset"][0], j["root_offset"][1], j["root_offset"][2]);
    motion.setClip(-1);
    motion.playing = false;
    poseDirty_ = true;
    return true;
}

void BodySystem::drawFloor(const glm::mat4& view, const glm::mat4& proj) {
    if (!ready_ || !enabled || !showFloor) return;
    const glm::vec3 c = jointWorld(0);
    const float y = floorY_ - 0.001f, s = 3.0f;
    const float quad[18] = {c.x - s, y, c.z - s, c.x + s, y, c.z - s, c.x + s, y, c.z + s,
                            c.x - s, y, c.z - s, c.x + s, y, c.z + s, c.x - s, y, c.z + s};
    glBindVertexArray(floorVao_);
    glBindBuffer(GL_ARRAY_BUFFER, floorVbo_);
    glBufferData(GL_ARRAY_BUFFER, sizeof(quad), quad, GL_DYNAMIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 3 * sizeof(float), nullptr);
    floorShader_->use();
    floorShader_->setMat4("uView", view);
    floorShader_->setMat4("uProj", proj);
    floorShader_->setVec3("uFloorCenter", glm::vec3(c.x, floorY_, c.z));
    floorShader_->setVec3("uFootL", jointWorld(10));
    floorShader_->setVec3("uFootR", jointWorld(11));
    floorShader_->setVec3("uPelvisPos", jointWorld(0));
    glEnable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glDepthMask(GL_FALSE);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    glBindVertexArray(0);
}

// ------------------------------------------------------------------------------------------------------------------------------
// persistence
// ------------------------------------------------------------------------------------------------------------------------------
void BodySystem::toJson(std::string& out) const {
    nlohmann::json j;
    j["schema"] = "facebuilder-body-1";
    j["enabled"] = enabled;
    j["deform_mode"] = deformMode;
    j["subdivide"] = subdivide;
    j["ground_lock"] = groundLock;
    j["show_floor"] = showFloor;
    j["betas"] = std::vector<float>(shape.betas, shape.betas + 10);
    {   // Phase 20 regional morphs (by id: robust to reordering)
        nlohmann::json rm = nlohmann::json::object();
        for (int r = 0; r < kRegionMorphs; ++r) if (shape.regionMm[r] != 0.0f) rm[regionMorphDefs()[size_t(r)].id] = shape.regionMm[r];
        j["region_morphs_mm"] = rm;
        nlohmann::json pr = nlohmann::json::object();
        for (int i = 0; i < kProportions; ++i) if (shape.proportion[i] != 0.0f) pr[proportionDefs()[size_t(i)].id] = shape.proportion[i];
        j["proportions"] = pr;
    }
    {   // hands, feet, nails: only what differs from the default
        nlohmann::json lj = nlohmann::json::object();
        const HandFootState d;
        static const char* sideId[2] = {"left", "right"};
        auto shapeOf = [](const auto& fields, const auto& v, const auto& def) {
            nlohmann::json o = nlohmann::json::object();
            for (const auto& f : fields) if (v.*f.ptr != def.*f.ptr) o[f.id] = v.*f.ptr;
            return o;
        };
        auto poseOf = [](const LimbPose& p) {
            nlohmann::json a = nlohmann::json::array();
            for (const DigitPose& q : p) a.push_back({q.curl, q.spread, q.bend[0], q.bend[1], q.bend[2]});
            return a;
        };
        auto nailOf = [](const NailStyle& n) {
            nlohmann::json o = {{"enabled", n.enabled}, {"shape", nailShapeId(n.shape)}, {"color", {n.color.r, n.color.g, n.color.b}}};
            for (const NailField& f : kNailFields) o[f.id] = n.*f.ptr;
            return o;
        };
        for (int s = 0; s < 2; ++s) {
            lj["hand"][sideId[s]] = shapeOf(handFields(), limbs.hand[size_t(s)], d.hand[0]);
            lj["foot"][sideId[s]] = shapeOf(footFields(), limbs.foot[size_t(s)], d.foot[0]);
            lj["fingers"][sideId[s]] = poseOf(limbs.fingers[size_t(s)]);
            lj["toes"][sideId[s]] = poseOf(limbs.toes[size_t(s)]);
        }
        lj["fingernails"] = nailOf(limbs.fingernails);
        lj["toenails"] = nailOf(limbs.toenails);
        j["limbs"] = lj;
        if (!fabric.empty()) j["fabric"] = fabric;
    }
    j["targets"] = std::vector<float>(shape.target.begin(), shape.target.end());
    j["locks"] = std::vector<bool>(shape.lock.begin(), shape.lock.end());
    std::vector<float> pe;
    for (const auto& e : pose.e) { pe.push_back(e.x); pe.push_back(e.y); pe.push_back(e.z); }
    j["pose_euler_deg"] = pe;
    j["root_offset"] = {pose.rootOffset.x, pose.rootOffset.y, pose.rootOffset.z};
    const BodyLook& k = look;
    j["look"] = {{"tone", k.tonePreset}, {"melanin", k.melanin}, {"hemoglobin", k.hemoglobin}, {"suntan", k.suntan},
                 {"sync", k.syncToFace}, {"relief", k.microRelief}, {"stretch", k.stretchWrinkle}, {"rough", k.roughness},
                 {"oil", k.oiliness}, {"freckles", k.freckles}, {"mottling", k.mottling}, {"moles", k.moles},
                 {"veins", k.veins}, {"striae", k.striae}, {"muscle", k.muscleDef}, {"sss", k.sss}, {"eupheo", k.euPheo},
                 {"hair_density", k.hairDensity}, {"arm_hair", k.armHair}, {"leg_hair", k.legHair}, {"chest_hair", k.chestHair},
                 {"back_hair", k.backHair}, {"vellus", k.vellusSheen}, {"hair_mel", k.hairMelanin}, {"hair_coarse", k.hairCoarse},
                 {"apparel", k.apparel}, {"apparel_color", {k.apparelColor.r, k.apparelColor.g, k.apparelColor.b}},
                 {"exposure", k.exposure}, {"photo_detail", k.photoDetail}};
    if (wearables_ && wearables_->footwearDef().kind != clo3d::FootwearKind::None) j["footwear"] = clo3d::FootwearSerializer::toJson(wearables_->footwearDef());
    {
        nlohmann::json gj = nlohmann::json::array();
        for (const BodyGarment& g : garments_)
            gj.push_back({{"name", g.name}, {"visible", g.visible}, {"color", {g.color.r, g.color.g, g.color.b}}});
        j["garments"] = gj;
        nlohmann::json hj = nlohmann::json::array();
        for (const HeadAccessory& a : headAcc_) hj.push_back({{"name", a.name}, {"visible", a.visible}, {"color", {a.color.r, a.color.g, a.color.b}}, {"metal", a.metallic > 0.5f}});
        j["head_accessories"] = hj;
        j["cloth"] = {{"dynamics", clothDynamics}, {"wind", windStrength}, {"damping", clothDamping}, {"iterations", clothIterations}};
    }
    j["motion"] = {{"clip", motion.active() ? motion.clips()[size_t(motion.clip)].name : std::string()},
                   {"playing", motion.playing}, {"speed", motion.speed}, {"intensity", motion.intensity},
                   {"layer_pose", layerPoseOnMotion}, {"use_motion_graph", useMotionGraph},
                   {"mg_preset", motionGraph.presetName()}, {"mg_playing", motionGraph.playing},
                   {"face_coupling", faceMotionCoupling}};
    out = j.dump();
}

bool BodySystem::fromJson(const std::string& text) {
    nlohmann::json j = nlohmann::json::parse(text, nullptr, false);
    if (j.is_discarded() || !j.is_object()) return false;
    enabled = j.value("enabled", enabled);
    deformMode = j.value("deform_mode", deformMode);
    subdivide = j.value("subdivide", subdivide);
    groundLock = j.value("ground_lock", groundLock);
    showFloor = j.value("show_floor", showFloor);
    if (j.contains("betas") && j["betas"].size() == 10) for (int i = 0; i < 10; ++i) shape.betas[i] = j["betas"][size_t(i)];
    for (int r = 0; r < kRegionMorphs; ++r) shape.regionMm[r] = 0.0f;
    for (int i = 0; i < kProportions; ++i)
        shape.proportion[i] = j.contains("proportions") && j["proportions"].is_object() ? std::clamp(j["proportions"].value(proportionDefs()[size_t(i)].id, 0.0f), -kProportionRange, kProportionRange) : 0.0f;
    if (j.contains("region_morphs_mm"))
        for (int r = 0; r < kRegionMorphs; ++r) shape.regionMm[r] = j["region_morphs_mm"].value(regionMorphDefs()[size_t(r)].id, 0.0f);
    if (j.contains("footwear")) {
        clo3d::FootwearDefinition d;
        std::string why;
        if (clo3d::FootwearSerializer::fromJson(j["footwear"], d, why)) wearables().applyFootwearDefinition(d);
    } else if (wearables_) wearables_->clearFootwear();
    limbs = restingLimbs();
    if (j.contains("limbs") && j["limbs"].is_object()) {
        const auto& lj = j["limbs"];
        static const char* sideId[2] = {"left", "right"};
        auto num = [](const nlohmann::json& o, const char* k, float def) { return o.contains(k) && o[k].is_number() ? o[k].get<float>() : def; };
        auto sub = [&](const char* k, int s) { return lj.contains(k) && lj[k].is_object() ? lj[k].value(sideId[s], nlohmann::json()) : nlohmann::json(); };
        auto readPose = [](const nlohmann::json& a, LimbPose& p) {
            for (size_t d = 0; a.is_array() && d < size_t(kDigits) && d < a.size(); ++d)
                if (a[d].is_array() && a[d].size() == 5) { p[d].curl = a[d][0]; p[d].spread = a[d][1]; for (size_t k = 0; k < 3; ++k) p[d].bend[k] = a[d][k + 2]; }
        };
        auto readNail = [&](const char* k, NailStyle& n) {
            if (!lj.contains(k) || !lj[k].is_object()) return;
            const auto& o = lj[k];
            n.enabled = o.value("enabled", true);
            for (int i = 0; i < int(NailShape::Count); ++i) if (o.value("shape", std::string()) == nailShapeId(i)) n.shape = i;
            if (o.contains("color") && o["color"].size() == 3) n.color = glm::vec3(o["color"][0], o["color"][1], o["color"][2]);
            for (const NailField& f : kNailFields) n.*f.ptr = std::clamp(num(o, f.id, n.*f.ptr), f.lo, f.hi);
        };
        for (int s = 0; s < 2; ++s) {
            const auto h = sub("hand", s), f = sub("foot", s);
            if (h.is_object()) for (const auto& x : handFields()) limbs.hand[size_t(s)].*x.ptr = std::clamp(num(h, x.id, limbs.hand[size_t(s)].*x.ptr), x.lo, x.hi);
            if (f.is_object()) for (const auto& x : footFields()) limbs.foot[size_t(s)].*x.ptr = std::clamp(num(f, x.id, limbs.foot[size_t(s)].*x.ptr), x.lo, x.hi);
            readPose(sub("fingers", s), limbs.fingers[size_t(s)]);
            readPose(sub("toes", s), limbs.toes[size_t(s)]);
        }
        readNail("fingernails", limbs.fingernails);
        readNail("toenails", limbs.toenails);
    }
    fabric.clear();
    if (j.contains("fabric") && j["fabric"].is_object())
        for (const auto& [g, regs] : j["fabric"].items())
            if (regs.is_object()) for (const auto& [r, set] : regs.items())
                if (set.is_object()) for (const auto& [k, x] : set.items()) if (x.is_number()) fabric[g][r][k] = x.get<float>();
    if (j.contains("targets") && j["targets"].size() == kMeasCount) for (int i = 0; i < kMeasCount; ++i) shape.target[size_t(i)] = j["targets"][size_t(i)];
    if (j.contains("locks") && j["locks"].size() == kMeasCount) for (int i = 0; i < kMeasCount; ++i) shape.lock[size_t(i)] = j["locks"][size_t(i)];
    if (j.contains("pose_euler_deg") && j["pose_euler_deg"].size() == kJ * 3)
        for (int i = 0; i < kJ; ++i) pose.e[i] = glm::vec3(j["pose_euler_deg"][size_t(i) * 3], j["pose_euler_deg"][size_t(i) * 3 + 1], j["pose_euler_deg"][size_t(i) * 3 + 2]);
    if (j.contains("root_offset") && j["root_offset"].size() == 3) pose.rootOffset = glm::vec3(j["root_offset"][0], j["root_offset"][1], j["root_offset"][2]);
    if (j.contains("look")) {
        const auto& l = j["look"];
        BodyLook& k = look;
        k.tonePreset = l.value("tone", k.tonePreset); k.melanin = l.value("melanin", k.melanin); k.hemoglobin = l.value("hemoglobin", k.hemoglobin);
        k.suntan = l.value("suntan", k.suntan); k.syncToFace = l.value("sync", k.syncToFace); k.microRelief = l.value("relief", k.microRelief);
        k.stretchWrinkle = l.value("stretch", k.stretchWrinkle); k.roughness = l.value("rough", k.roughness); k.oiliness = l.value("oil", k.oiliness);
        k.freckles = l.value("freckles", k.freckles); k.mottling = l.value("mottling", k.mottling); k.moles = l.value("moles", k.moles);
        k.veins = l.value("veins", k.veins); k.striae = l.value("striae", k.striae); k.muscleDef = l.value("muscle", k.muscleDef);
        k.sss = l.value("sss", k.sss); k.euPheo = l.value("eupheo", k.euPheo); k.hairDensity = l.value("hair_density", k.hairDensity);
        k.armHair = l.value("arm_hair", k.armHair); k.legHair = l.value("leg_hair", k.legHair); k.chestHair = l.value("chest_hair", k.chestHair);
        k.backHair = l.value("back_hair", k.backHair); k.vellusSheen = l.value("vellus", k.vellusSheen); k.hairMelanin = l.value("hair_mel", k.hairMelanin);
        k.hairCoarse = l.value("hair_coarse", k.hairCoarse); k.apparel = l.value("apparel", k.apparel); k.exposure = l.value("exposure", k.exposure);
        k.photoDetail = l.value("photo_detail", k.photoDetail);
        if (l.contains("apparel_color") && l["apparel_color"].size() == 3) k.apparelColor = glm::vec3(l["apparel_color"][0], l["apparel_color"][1], l["apparel_color"][2]);
    }
    if (j.contains("garments") && j["garments"].is_array())
        for (const auto& gj : j["garments"])
            for (BodyGarment& g : garments_)
                if (g.name == gj.value("name", std::string())) {
                    g.visible = gj.value("visible", false);
                    if (gj.contains("color") && gj["color"].size() == 3) g.color = glm::vec3(gj["color"][0], gj["color"][1], gj["color"][2]);
                }
    if (j.contains("head_accessories") && j["head_accessories"].is_array())
        for (const auto& hj : j["head_accessories"])
            for (HeadAccessory& a : headAcc_)
                if (a.name == hj.value("name", std::string())) {
                    a.visible = hj.value("visible", false);
                    if (hj.contains("color") && hj["color"].size() == 3) a.color = glm::vec3(hj["color"][0], hj["color"][1], hj["color"][2]);
                    if (a.canBePearl()) {   // files from before had metal ones only
                        const bool metal = hj.value("metal", true);
                        if (metal != (a.metallic > 0.5f)) a.setMetal(metal);
                    }
                }
    if (j.contains("cloth")) {
        const auto& c = j["cloth"];
        clothDynamics = c.value("dynamics", clothDynamics);
        windStrength = c.value("wind", windStrength);
        clothDamping = c.value("damping", clothDamping);
        clothIterations = c.value("iterations", clothIterations);
    }
    garmentsDirty_ = true;
    if (j.contains("motion")) {
        const auto& m = j["motion"];
        std::string name = m.value("clip", std::string());
        int ci = -1;
        for (size_t i = 0; i < motion.clips().size(); ++i) if (motion.clips()[i].name == name) ci = int(i);
        motion.setClip(ci);
        motion.playing = m.value("playing", false);
        motion.speed = m.value("speed", 1.0f);
        motion.intensity = m.value("intensity", 1.0f);
        layerPoseOnMotion = m.value("layer_pose", layerPoseOnMotion);
        useMotionGraph = m.value("use_motion_graph", useMotionGraph);
        faceMotionCoupling = m.value("face_coupling", faceMotionCoupling);
        if (m.contains("mg_preset")) {
            std::string perr;
            reloadMotionGraphPreset(m.value("mg_preset", std::string("Locomotion & Dance")), perr);
        }
        motionGraph.playing = m.value("mg_playing", motionGraph.playing);
    }
    shapeDirty_ = poseDirty_ = true;
    return true;
}

// ---- garment engine hand-over ----
void BodySystem::deleteGarmentGL(BodyGarment& g) {
    if (g.iboPanels) glDeleteBuffers(1, &g.iboPanels);
    g.iboPanels = 0;
    g.panelRanges.clear();
    if (g.vao) glDeleteVertexArrays(1, &g.vao);
    if (g.vaoSeam) glDeleteVertexArrays(1, &g.vaoSeam);
    if (g.vaoDet) glDeleteVertexArrays(1, &g.vaoDet);
    if (g.vaoHem) glDeleteVertexArrays(1, &g.vaoHem);
    GLuint b[11] = {g.vboDyn, g.vboUv, g.ibo, g.vboStrain, g.vboClearance, g.vboSeam, g.vboDetDyn, g.vboDetCol, g.iboDet, g.vboHem, g.iboHem};
    glDeleteBuffers(11, b);
    g.vao = g.vboDyn = g.vboUv = g.ibo = g.vboStrain = g.vboClearance = 0;
    g.vaoSeam = g.vboSeam = g.vaoDet = g.vboDetDyn = g.vboDetCol = g.iboDet = 0;
    g.vaoHem = g.vboHem = g.iboHem = 0;
}

void BodySystem::bindEngineResult(EngineFitResult& r) const {
    r.bound.clear();
    if (r.body.size() != size_t(kV) * 3) return;
    const bool seg = r.fitBody.size() == size_t(kV) * 3;
    for (const EngineGarmentPart& p : r.parts) {
        auto g = std::make_shared<BodyGarment>();
        g->name = p.name;
        g->engineInstance = p.instanceId;
        g->engineKind = p.kind;
        g->visible = true;
        g->settled = true;
        g->dynamic = p.dynamic;
        g->layer = p.layer;
        g->color = g->presetColor = glm::vec3(p.color[0], p.color[1], p.color[2]);
        g->roughness = p.roughness;
        g->sheen = p.sheen;
        g->weave = p.weave;
        g->weaveScaleMm = p.weaveScaleMm;
        g->weaveStrength = p.weaveStrength;
        g->density = p.density;
        g->stretchStiffness = p.stretchStiffness;
        g->bendingStiffness = p.bendingStiffness;
        g->friction = p.friction;
        g->clothPattern = p.clothPattern;
        g->patternColor = glm::vec3(p.patternColor[0], p.patternColor[1], p.patternColor[2]);
        g->patternScaleCm = p.patternScaleCm;
        g->patternAngleDeg = p.patternAngleDeg;
        g->foldShading = p.foldShading;
        g->simVertexBegin = p.simVertexBegin;
        g->simVertexEnd = p.simVertexEnd;
        g->saree.enabled = p.saree.enabled;
        g->saree.family = p.saree.family;
        g->saree.bodyColor = glm::vec3(p.saree.bodyColor[0], p.saree.bodyColor[1], p.saree.bodyColor[2]);
        g->saree.secondaryColor = glm::vec3(p.saree.secondaryColor[0], p.saree.secondaryColor[1], p.saree.secondaryColor[2]);
        g->saree.borderColor = glm::vec3(p.saree.borderColor[0], p.saree.borderColor[1], p.saree.borderColor[2]);
        g->saree.palluColor = glm::vec3(p.saree.palluColor[0], p.saree.palluColor[1], p.saree.palluColor[2]);
        g->saree.zariColor = glm::vec3(p.saree.zariColor[0], p.saree.zariColor[1], p.saree.zariColor[2]);
        g->saree.layout = glm::vec4(p.saree.layout[0], p.saree.layout[1], p.saree.layout[2], p.saree.layout[3]);
        g->saree.widths = glm::vec4(p.saree.widths[0], p.saree.widths[1], p.saree.widths[2], p.saree.widths[3]);
        g->saree.motif = glm::vec4(p.saree.motif[0], p.saree.motif[1], p.saree.motif[2], p.saree.motif[3]);
        g->saree.options = glm::vec4(p.saree.options[0], p.saree.options[1], p.saree.options[2], p.saree.options[3]);
        g->idx = p.idx;
        g->panel = p.panel;
        g->panelNames = p.panelNames;
        g->strain = p.strain;
        for (const auto& se : p.seamEdges) g->seamEdges.push_back({se.a, se.b, se.seam});
        g->detailAnchorVert = p.details.anchorVert;
        g->detailIdx = p.details.idx;
        for (size_t k = 0; k + 2 < p.details.anchorOff.size(); k += 3)
            g->detailAnchorOff.emplace_back(p.details.anchorOff[k], p.details.anchorOff[k + 1], p.details.anchorOff[k + 2]);
        for (size_t k = 0; k + 2 < p.details.nrm.size(); k += 3)
            g->detailNrm.emplace_back(p.details.nrm[k], p.details.nrm[k + 1], p.details.nrm[k + 2]);
        for (size_t k = 0; k + 2 < p.details.col.size(); k += 3)
            g->detailCol.emplace_back(p.details.col[k], p.details.col[k + 1], p.details.col[k + 2]);
        const size_t nv = p.pos.size() / 3;
        g->uv.resize(nv);
        for (size_t i = 0; i < nv; ++i) g->uv[i] = glm::vec2(p.uv[i * 2], p.uv[i * 2 + 1]);
        if (seg && p.fitPos.size() == p.pos.size()) bindGarment(*g, p.pos, r.body, &p.fitPos, &r.fitBody);
        else bindGarment(*g, p.pos, r.body);
        r.bound.push_back(std::move(g));
    }
}

void BodySystem::adoptEngineGarments(std::vector<std::shared_ptr<BodyGarment>>& bound,
                                      std::shared_ptr<clo3d::GarmentSimulation> liveSim,
                                      std::shared_ptr<clo3d::DeformableBodyCollider> liveCollider,
                                      const std::vector<float>* initBodyClo3d) {
    // replace every engine garment (accessories and legacy exports stay); engine garments come first in draw order
    const bool hasBound = !bound.empty();
    liveSim_.reset();
    liveCollider_.reset();
    prevLiveBodyVerts_.clear();
    liveIdleFrames_ = 0;
    lastBodyPenFrac_ = 0.0f;
    lastBodyMaxDepthMm_ = 0.0f;
    std::vector<BodyGarment> keep;
    for (BodyGarment& g : garments_) {
        if (g.engineInstance.empty()) keep.push_back(std::move(g));
        else deleteGarmentGL(g);
    }
    garments_.clear();
    for (auto& gp : bound) {
        if (!gp) continue;
        BodyGarment g = std::move(*gp);
        finishGarmentGL(g);
        garments_.push_back(std::move(g));
    }
    for (BodyGarment& g : keep) {
        if (hasBound && !g.procedural) g.visible = false;
        garments_.push_back(std::move(g));
    }
    // clo3d has cut, sewn and fitted the clothes; stepCloth moves them, exactly as it moves a fit loaded from the cache. Its
    // own solver would cost 54 ms a step against 7 ms for jeans and tee, and the shirt hem broke up in a fast dance. A saree is
    // only held by its folds and pins, so it stays with clo3d. FB_CLOTH_LIVE_CLO3D=1 keeps clo3d for everything.
    static const bool allLive = std::getenv("FB_CLOTH_LIVE_CLO3D") != nullptr;
    bool saree = false;
    for (const BodyGarment& g : garments_) saree |= g.saree.enabled && !g.engineInstance.empty();
    if (!saree && !allLive) { liveCollider.reset(); liveSim.reset(); }
    liveCollider_ = std::move(liveCollider);
    liveSim_ = std::move(liveSim);
    if (liveSim_ && liveCollider_) {
        liveCollider_->snapToCurrent();
        if (initBodyClo3d && initBodyClo3d->size() == size_t(kV) * 3) prevLiveBodyVerts_ = *initBodyClo3d;
        const glm::vec3 clo3dToWorld(-headAlign_.x, restMinY_ - headAlign_.y, -headAlign_.z);
        const auto& P = liveSim_->solver().positions;
        for (BodyGarment& g : garments_) {
            if (g.engineInstance.empty() || g.simVertexEnd <= g.simVertexBegin || g.simVertexEnd > P.size()) continue;
            const size_t nv = g.simVertexEnd - g.simVertexBegin;
            g.simPos.resize(nv);
            g.simPrev.resize(nv);
            for (size_t i = 0; i < nv; ++i) {
                const clo3d::Vec3& p = P[g.simVertexBegin + i];
                g.simPos[i] = glm::vec3(p.x, p.y, p.z) + clo3dToWorld;
                g.simPrev[i] = g.simPos[i];
            }
            g.calmRefPos = g.simPos;
            g.simInit = true;
            uploadGarment(g, g.simPos);
        }
    }
    if (hasBound) look.apparel = 2;
    bound.clear();
    garmentsDirty_ = true;
    poseDirty_ = true;
}

int BodySystem::engineGarmentCount() const {
    int n = 0;
    for (const BodyGarment& g : garments_) n += g.engineInstance.empty() ? 0 : 1;
    return n;
}


std::vector<BodySystem::AccessoryFit> BodySystem::accessoryFit(const std::vector<glm::vec3>& extraSurface) const {
    std::vector<AccessoryFit> out;
    const size_t nb = dispPos_.size() / 3;
    if (nb == 0) return out;
    for (const BodyGarment& g : garments_) {
        if (!g.procedural || !g.visible || g.pos.empty()) continue;
        AccessoryFit f;
        f.name = g.name;
        f.verts = int(g.pos.size());
        std::vector<float> d;
        d.reserve(g.pos.size());
        float cx = 0.0f;
        for (const auto& p : g.pos) cx += p.x;
        cx /= float(g.pos.size());
        float worst = -1.0f;
        for (size_t vi = 0; vi < g.pos.size(); ++vi) {
            const glm::vec3& p = g.pos[vi];
            float best = 1e9f;
            int bi = -1;
            for (size_t i = 0; i < nb; ++i) {
                // garments are stored in world space (target = p - headAlign_); the display body is in SMPL space
                const float dx = dispPos_[i * 3] - headAlign_.x - p.x, dy = dispPos_[i * 3 + 1] - headAlign_.y - p.y, dz = dispPos_[i * 3 + 2] - headAlign_.z - p.z;
                const float dd = dx * dx + dy * dy + dz * dz;
                if (dd < best) { best = dd; bi = int(i); }
            }
            const float bodyBest = best;
            for (const auto& q : extraSurface) { const glm::vec3 e = q - p; best = std::min(best, glm::dot(e, e)); }
            d.push_back(std::sqrt(best) * 1000.0f);
            if (d.back() > worst) {
                worst = d.back();
                f.farthest = p * 1000.0f;
                f.farthestBodyIdx = bi;
                f.farthestBody = (glm::vec3(dispPos_[size_t(bi) * 3], dispPos_[size_t(bi) * 3 + 1], dispPos_[size_t(bi) * 3 + 2]) - headAlign_) * 1000.0f;
                f.farthestAnchorTri = g.anchorTri.empty() ? -1 : g.anchorTri[vi][0];
                if (f.farthestAnchorTri >= 0) {
                    glm::vec3 c(0.0f);
                    for (int k = 0; k < 3; ++k) c += posed_.pos[smpl_.faces[size_t(f.farthestAnchorTri) * 3 + size_t(k)]];
                    f.anchorTriPosed = (c / 3.0f - headAlign_) * 1000.0f;
                    f.anchorLocal = g.anchorLocal[vi][0] * 1000.0f;
                }
                (void)bodyBest;
            }
            if (d.back() > 25.0f) f.farCentroid += (p - glm::vec3(cx, 0.0f, 0.0f)) * 1000.0f;
            f.halfWidthMm = std::max(f.halfWidthMm, std::abs(p.x - cx) * 1000.0f);
        }
        std::sort(d.begin(), d.end());
        double sum = 0.0;
        for (float x : d) sum += x;
        f.meanMm = float(sum / double(d.size()));
        f.p95Mm = d[std::min(d.size() - 1, size_t(0.95 * double(d.size())))];
        f.maxMm = d.back();
        const int far = int(std::count_if(d.begin(), d.end(), [](float x) { return x > 25.0f; }));
        f.floatingFrac = float(far) / float(d.size());
        if (far) f.farCentroid /= float(far);
        out.push_back(f);
    }
    return out;
}

// ------------------------------------------------------------------ Phase 20 regional morphs, clay / wire display
const std::array<RegionMorphDef, kRegionMorphs>& regionMorphDefs() {
    static const std::array<RegionMorphDef, kRegionMorphs> d{{
        {"chest", "Chest / pectorals", -12, 20}, {"abs", "Abdomen", -15, 25}, {"upper_back", "Upper back", -10, 18},
        {"glutes", "Glutes", -12, 22}, {"shoulders", "Shoulders (deltoids)", -8, 15}, {"upper_arms", "Upper arms", -8, 15},
        {"forearms", "Forearms", -6, 10}, {"thighs", "Thighs", -12, 20}, {"calves", "Calves", -8, 14}, {"neck", "Neck", -6, 10},
        {"waist", "Waist (sides)", -15, 25}}};
    return d;
}

void BodySystem::buildRegionMasks() {
    const auto& V = smpl_.v_template;
    const auto& W = smpl_.weights;
    std::vector<float> J(size_t(kJ) * 3, 0.0f);
    for (int j = 0; j < kJ; ++j)
        for (int i = 0; i < kV; ++i) {
            const float w = smpl_.joint_reg[size_t(j) * kV + size_t(i)];
            if (w != 0.0f) for (int c = 0; c < 3; ++c) J[size_t(j) * 3 + size_t(c)] += w * V[size_t(i) * 3 + size_t(c)];
        }
    auto jp = [&](int j) { return glm::vec3(J[size_t(j) * 3], J[size_t(j) * 3 + 1], J[size_t(j) * 3 + 2]); };
    auto ss = [](float e0, float e1, float x) { const float t = std::clamp((x - e0) / (e1 - e0), 0.0f, 1.0f); return t * t * (3.0f - 2.0f * t); };
    for (auto& m : regionMask_) m.assign(size_t(kV), 0.0f);
    for (int v = 0; v < kV; ++v) {
        const glm::vec3 p(V[size_t(v) * 3], V[size_t(v) * 3 + 1], V[size_t(v) * 3 + 2]);
        const float* w = &W[size_t(v) * kJ];
        const float ax = std::abs(p.x);
        const float front9 = ss(jp(9).z - 0.01f, jp(9).z + 0.03f, p.z), back9 = 1.0f - ss(jp(9).z - 0.03f, jp(9).z + 0.01f, p.z);
        // chest: spine3 + collars, front, between the lower ribs and the clavicles
        regionMask_[0][size_t(v)] = std::clamp(w[9] + 0.6f * (w[13] + w[14]), 0.0f, 1.0f) * front9 * ss(jp(6).y, jp(9).y - 0.02f, p.y) *
                                   (1.0f - ss(jp(12).y - 0.06f, jp(12).y - 0.01f, p.y)) * (1.0f - ss(0.15f, 0.19f, ax));
        // abdomen: spine1 / spine2 front, midline band
        regionMask_[1][size_t(v)] = std::clamp(w[3] + w[6], 0.0f, 1.0f) * ss(jp(6).z - 0.02f, jp(6).z + 0.03f, p.z) * (1.0f - ss(0.10f, 0.15f, ax)) *
                                   ss(jp(0).y + 0.0f, jp(0).y + 0.05f, p.y);
        // upper back: spine2 / spine3 / collars, back
        regionMask_[2][size_t(v)] = std::clamp(w[6] + w[9] + 0.6f * (w[13] + w[14]), 0.0f, 1.0f) * back9 * (1.0f - ss(0.17f, 0.21f, ax));
        // glutes: pelvis / hips, back, below the pelvis joint
        regionMask_[3][size_t(v)] = std::clamp(w[0] + w[1] + w[2], 0.0f, 1.0f) * (1.0f - ss(jp(0).z - 0.04f, jp(0).z, p.z)) *
                                   (1.0f - ss(jp(0).y, jp(0).y + 0.05f, p.y)) * ss(jp(1).y - 0.14f, jp(1).y - 0.06f, p.y);
        // shoulders: shoulder joints near the joint
        {
            const float d = std::min(glm::length(p - jp(16)), glm::length(p - jp(17)));
            regionMask_[4][size_t(v)] = std::clamp(w[16] + w[17] + 0.4f * (w[13] + w[14]), 0.0f, 1.0f) * (1.0f - ss(0.06f, 0.11f, d));
        }
        // upper arms: shoulder joint weights away from the shoulder cap
        {
            const float d = std::min(glm::length(p - jp(16)), glm::length(p - jp(17)));
            regionMask_[5][size_t(v)] = std::clamp(w[16] + w[17], 0.0f, 1.0f) * ss(0.05f, 0.10f, d);
        }
        regionMask_[6][size_t(v)] = std::clamp(w[18] + w[19], 0.0f, 1.0f);                                   // forearms
        regionMask_[7][size_t(v)] = std::clamp(w[1] + w[2], 0.0f, 1.0f) * ss(jp(4).y + 0.02f, jp(4).y + 0.08f, p.y);   // thighs
        regionMask_[8][size_t(v)] = std::clamp(w[4] + w[5], 0.0f, 1.0f) * (1.0f - ss(jp(4).z - 0.01f, jp(4).z + 0.02f, p.z)) *
                                   (1.0f - ss(jp(4).y - 0.03f, jp(4).y + 0.01f, p.y));                   // calves (back of the lower leg)
        regionMask_[9][size_t(v)] = std::clamp(w[12], 0.0f, 1.0f) * (1.0f - ss(jp(15).y - 0.04f, jp(15).y, p.y)); // neck (below the head)
        regionMask_[10][size_t(v)] = std::clamp(w[3] + w[0] + 0.5f * w[6], 0.0f, 1.0f) * ss(0.07f, 0.12f, ax) *
                                    (1.0f - ss(jp(6).y, jp(6).y + 0.04f, p.y)) * ss(jp(0).y - 0.02f, jp(0).y + 0.04f, p.y);   // waist sides
    }
}

void BodySystem::applyRegionMorphs(std::vector<float>& vs) const {
    bool any = false;
    for (int r = 0; r < kRegionMorphs; ++r) any |= std::abs(shape.regionMm[r]) > 1e-4f;
    if (!any || regionMask_[0].size() != size_t(kV)) return;
    std::vector<float> nrm;
    zdskin::computeVertexNormals(vs, smpl_.faces, nrm);
    for (int v = 0; v < kV; ++v) {
        float d = 0.0f;
        for (int r = 0; r < kRegionMorphs; ++r) d += shape.regionMm[r] * regionMask_[r][size_t(v)];
        if (d == 0.0f) continue;
        for (int c = 0; c < 3; ++c) vs[size_t(v) * 3 + size_t(c)] += nrm[size_t(v) * 3 + size_t(c)] * d * 0.001f;
    }
}

glm::vec3 BodySystem::regionCentroidWorld(int region) const {
    if (region < 0 || region >= kRegionMorphs || posed_.pos.size() != size_t(kV) * 3 || regionMask_[region].empty()) return glm::vec3(0.0f);
    glm::vec3 c(0.0f);
    float ws = 0.0f;
    for (int v = 0; v < kV; ++v) {
        const float w = regionMask_[region][size_t(v)];
        if (w < 0.3f) continue;
        // one side only for paired regions (the subject's left, +X), so the framing centres on one limb
        if (posed_.pos[size_t(v) * 3] - headAlign_.x < 0.0f && region >= 4 && region != 9 && region != 10) continue;
        c += w * glm::vec3(posed_.pos[size_t(v) * 3], posed_.pos[size_t(v) * 3 + 1], posed_.pos[size_t(v) * 3 + 2]);
        ws += w;
    }
    return ws > 0.0f ? c / ws - headAlign_ : glm::vec3(0.0f);
}

void BodySystem::drawWire(const glm::mat4& view, const glm::mat4& proj, float alpha) {
    if (dispPos_.empty() || dispFaces_.empty()) return;
    if (!wireProg_) {
        static const char* vs = "#version 330 core\nlayout(location=0) in vec3 aPos; uniform mat4 uMVP; void main(){ gl_Position = uMVP * vec4(aPos,1.0); }";
        static const char* fs = "#version 330 core\nuniform vec4 uColor; out vec4 o; void main(){ o = uColor; }";
        auto sh = [](GLenum t, const char* src) { GLuint s = glCreateShader(t); glShaderSource(s, 1, &src, nullptr); glCompileShader(s); return s; };
        const GLuint v = sh(GL_VERTEX_SHADER, vs), f = sh(GL_FRAGMENT_SHADER, fs);
        wireProg_ = glCreateProgram();
        glAttachShader(wireProg_, v); glAttachShader(wireProg_, f); glLinkProgram(wireProg_);
        glDeleteShader(v); glDeleteShader(f);
        glGenVertexArrays(1, &wireVao_); glGenBuffers(1, &wireVbo_); glGenBuffers(1, &wireEbo_);
    }
    glBindVertexArray(wireVao_);
    if (wireFacesSig_ != dispFaces_.size()) {   // unique edges of the displayed mesh (Level 0 or Level 1)
        std::vector<uint64_t> ek;
        ek.reserve(dispFaces_.size());
        for (size_t t = 0; t + 2 < dispFaces_.size(); t += 3)
            for (int k = 0; k < 3; ++k) {
                const uint32_t a = dispFaces_[t + size_t(k)], b = dispFaces_[t + size_t((k + 1) % 3)];
                ek.push_back(a < b ? (uint64_t(a) << 32) | b : (uint64_t(b) << 32) | a);
            }
        std::sort(ek.begin(), ek.end());
        ek.erase(std::unique(ek.begin(), ek.end()), ek.end());
        std::vector<uint32_t> idx;
        idx.reserve(ek.size() * 2);
        for (uint64_t e : ek) { idx.push_back(uint32_t(e >> 32)); idx.push_back(uint32_t(e & 0xffffffffu)); }
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, wireEbo_);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, GLsizeiptr(idx.size() * 4), idx.data(), GL_STATIC_DRAW);
        wireCount_ = idx.size();
        wireFacesSig_ = dispFaces_.size();
    }
    glBindBuffer(GL_ARRAY_BUFFER, wireVbo_);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(dispPos_.size() * 4), dispPos_.data(), GL_STREAM_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 12, nullptr);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, wireEbo_);
    glUseProgram(wireProg_);
    const glm::mat4 mvp = proj * view * glm::translate(glm::mat4(1.0f), -headAlign_);
    glUniformMatrix4fv(glGetUniformLocation(wireProg_, "uMVP"), 1, GL_FALSE, &mvp[0][0]);
    glUniform4f(glGetUniformLocation(wireProg_, "uColor"), 0.08f, 0.09f, 0.10f, alpha);
    const GLboolean blend = glIsEnabled(GL_BLEND);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glDepthFunc(GL_LEQUAL);
    glDepthMask(GL_FALSE);
    glDepthRange(0.0, 0.99985);
    glDrawElements(GL_LINES, GLsizei(wireCount_), GL_UNSIGNED_INT, nullptr);
    glDepthRange(0.0, 1.0);
    glDepthMask(GL_TRUE);
    glDepthFunc(GL_LESS);
    if (!blend) glDisable(GL_BLEND);
    glBindVertexArray(0);
    glUseProgram(0);
}
// ---- hands, feet and nails ----
glm::vec3 BodySystem::limbFocusWorld(int limb) const {
    if (limb < 0 || limb > 3 || posed_.pos.size() != size_t(kV) * 3 || !limbRig_.ready()) return glm::vec3(0.0f);
    const int j = limb < 2 ? 20 + limb : 5 + limb;   // wrist or ankle
    const glm::vec3 mid = 0.5f * (limbRig_.root(limb) + limbRig_.joint(limb, 2, 1));
    return posed_.T[j] + posed_.G[j] * (mid - limbRig_.root(limb)) - headAlign_;
}

glm::vec3 BodySystem::limbNormalWorld(int limb) const {
    if (limb < 0 || limb > 3) return glm::vec3(0, 1, 0);
    return posed_.G[limb < 2 ? 20 + limb : 5 + limb] * glm::vec3(0.0f, 1.0f, 0.0f);
}

void BodySystem::rebuildNails(const std::vector<float>& surf) {
    nails_ = limbRig_.buildNails(surf, dispFaces_, smpl_.v_shaped, limbs);
    if (nails_.idx.empty()) return;
    if (!nailVao_) { glGenVertexArrays(1, &nailVao_); glGenBuffers(1, &nailVbo_); glGenBuffers(1, &nailIbo_); }
    glBindVertexArray(nailVao_);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, nailIbo_);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, GLsizeiptr(nails_.idx.size() * sizeof(uint16_t)), nails_.idx.data(), GL_STATIC_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, nailVbo_);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(nails_.rest.size() * 9 * sizeof(float)), nullptr, GL_DYNAMIC_DRAW);
    const GLsizei st = 9 * sizeof(float);
    glEnableVertexAttribArray(0); glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, st, reinterpret_cast<void*>(0));
    glEnableVertexAttribArray(1); glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, st, reinterpret_cast<void*>(3 * sizeof(float)));
    glEnableVertexAttribArray(2); glVertexAttribPointer(2, 3, GL_FLOAT, GL_FALSE, st, reinterpret_cast<void*>(6 * sizeof(float)));
    glBindVertexArray(0);
}

void BodySystem::uploadNails() {   // each plate is stiff: it moves with one vertex on the back of its finger end
    if (nails_.idx.empty() || !nailVbo_) return;
    std::vector<float> b(nails_.rest.size() * 9);
    for (size_t i = 0; i < nails_.rest.size(); ++i) {
        const NailVertex& v = nails_.rest[i];
        const size_t a = nails_.anchor[i];
        const float* r = &posed_.rot[a * 9];
        glm::mat3 M;
        for (int y = 0; y < 3; ++y) for (int x = 0; x < 3; ++x) M[x][y] = r[y * 3 + x];
        const glm::vec3 at(smpl_.v_shaped[a * 3], smpl_.v_shaped[a * 3 + 1], smpl_.v_shaped[a * 3 + 2]);
        const glm::vec3 p = glm::vec3(posed_.pos[a * 3], posed_.pos[a * 3 + 1], posed_.pos[a * 3 + 2]) + M * (v.p - at), n = glm::normalize(M * v.n);
        const float o[9] = {p.x, p.y, p.z, n.x, n.y, n.z, v.uv.x, v.uv.y, float(nails_.toe[i])};
        std::memcpy(&b[i * 9], o, sizeof(o));
    }
    glBindBuffer(GL_ARRAY_BUFFER, nailVbo_);
    glBufferSubData(GL_ARRAY_BUFFER, 0, GLsizeiptr(b.size() * sizeof(float)), b.data());
    glBindBuffer(GL_ARRAY_BUFFER, 0);
}

void BodySystem::drawNails(const glm::mat4& view, const glm::mat4& proj, const glm::vec3& camPos, const BodyLights& L) {
    if (nails_.idx.empty() || !nailShader_ || clay || weightVizJoint_ >= 0) return;
    const bool hidden = shod() || (wearables_ && wearables_->hasSocks());
    const Shader& sh = *nailShader_;
    sh.use();
    sh.setMat4("uModel", glm::translate(glm::mat4(1.0f), -headAlign_));
    sh.setMat4("uView", view);
    sh.setMat4("uProj", proj);
    sh.setVec3("uCamPos", camPos);
    sh.setInt("uHideToes", hidden ? 1 : 0);
    sh.setVec3("uSkin", faceSkinLinear_.x + faceSkinLinear_.y > 0.05f ? faceSkinLinear_ : glm::vec3(0.45f, 0.28f, 0.21f));
    for (int k = 0; k < 2; ++k) {
        const NailStyle& n = k ? limbs.toenails : limbs.fingernails;
        const std::string i = "[" + std::to_string(k) + "]";
        sh.setVec4(("uNailColor" + i).c_str(), glm::vec4(glm::pow(glm::clamp(n.color, 0.0f, 1.0f), glm::vec3(2.2f)), n.polish));
        sh.setVec4(("uNailLook" + i).c_str(), glm::vec4(n.gloss, n.tipWhite, n.lengthMm, 0.0f));
    }
    sh.setVec3("uKeyDir", L.keyDir); sh.setVec3("uKeyColor", L.keyColor);
    sh.setVec3("uFillDir", L.fillDir); sh.setVec3("uFillColor", L.fillColor);
    sh.setVec3("uRimDir", L.rimDir); sh.setVec3("uRimColor", L.rimColor);
    sh.setFloat("uAmbientStrength", L.ambient);
    cc::rendering::bindLightingUniforms(sh.id());
    glEnable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    glBindVertexArray(nailVao_);
    glDrawElements(GL_TRIANGLES, GLsizei(nails_.idx.size()), GL_UNSIGNED_SHORT, nullptr);
    glBindVertexArray(0);
}

bool BodySystem::shod() const {
    if (wearables_ && wearables_->hasFootwear()) return true;
    for (const BodyGarment& g : garments_) if (g.visible && g.name == "shoes") return true;
    return false;
}

void BodySystem::setLimbUniforms(const Shader& sh) const {
    glm::vec4 q[80], look[4], sheen(0.0f);
    float handX = 1e9f, footY = -1e9f;
    for (int l = 0; l < 4; ++l) {
        const LimbPose& P = l < 2 ? limbs.fingers[size_t(l)] : limbs.toes[size_t(l - 2)];
        float amount, response = 0.0f;
        if (l < 2) {
            const HandShape& h = limbs.hand[size_t(l)];
            look[l] = glm::vec4(h.knuckleCrease, h.knuckleTone, h.tendons, h.veins);
            sheen[l] = h.knuckleSheen;
            amount = h.tendons;
            response = h.tendonResponse;
        } else {
            const FootShape& f = limbs.foot[size_t(l - 2)];
            look[l] = glm::vec4(f.knuckleCrease, f.knuckleTone, f.tendons, f.veins);
            amount = f.tendons;
            response = 0.6f;
        }
        for (int d = 0; d < kDigits; ++d) {
            // a stretched or strongly bent finger pulls its cord tight
            const DigitPose& p = P[size_t(d)];
            const float pull = std::clamp(p.curl < 0.0f ? -4.0f * p.curl : 0.8f * p.curl, 0.0f, 1.0f) + 0.3f * std::clamp(std::abs(p.spread) / 20.0f, 0.0f, 1.0f);
            for (int j = 0; j < 4; ++j) q[(l * kDigits + d) * 4 + j] = glm::vec4(limbRig_.joint(l, d, j), amount * (1.0f + 1.6f * response * pull));
        }
        if (l < 2) handX = std::min(handX, std::abs(limbRig_.root(l).x) + 0.004f);
        else footY = std::max(footY, limbRig_.root(l).y + 0.02f);
    }
    glUniform4fv(glGetUniformLocation(sh.id(), "uDigit"), 80, &q[0].x);
    glUniform4fv(glGetUniformLocation(sh.id(), "uLimbLook"), 4, &look[0].x);
    sh.setVec4("uLimbSheen", sheen);
    glm::vec4 nail[40];
    for (size_t k = 0; k < 20; ++k) {
        const NailPlace n = k < nails_.place.size() ? nails_.place[k] : NailPlace{};
        nail[k * 2] = glm::vec4(n.cuticle, n.halfWidth);
        nail[k * 2 + 1] = glm::vec4(n.along, n.bed);
    }
    glUniform4fv(glGetUniformLocation(sh.id(), "uNail"), 40, &nail[0].x);
    sh.setVec2("uLimbGate", glm::vec2(limbRig_.ready() ? handX : 1e9f, limbRig_.ready() ? footY : -1e9f));
}

// ---- fabric ----
FabricValues BodySystem::fabricBase(const BodyGarment& g) const {
    FabricValues v;
    v.color = g.color; v.patternColor = g.patternColor;
    v.roughness = g.roughness; v.sheen = g.sheen;
    v.metalness = g.name == "necklace" ? 1.0f : 0.0f;
    v.weave = float(g.weave); v.weaveScaleMm = g.weaveScaleMm; v.weaveStrength = g.weaveStrength;
    v.pattern = g.procedural ? 0.0f : float(g.clothPattern); v.patternScaleCm = g.patternScaleCm; v.patternAngleDeg = g.patternAngleDeg;
    return v;
}

FabricValues BodySystem::fabricOf(const BodyGarment& g, const std::string& panel) const {
    FabricValues v = fabricBase(g);
    const auto it = fabric.find(fabricKey(g));
    if (it == fabric.end()) return v;
    if (const auto w = it->second.find(""); w != it->second.end()) fabricApply(v, w->second);
    if (panel.empty()) return v;
    for (const char* half : {"front", "back"})          // the half first, then the exact piece
        if (const auto r = it->second.find(half); r != it->second.end() && panel != half && fabricRegionHas(half, panel)) fabricApply(v, r->second);
    if (const auto r = it->second.find(panel); r != it->second.end()) fabricApply(v, r->second);
    return v;
}

std::vector<std::string> BodySystem::fabricRegionNames(const BodyGarment& g) {
    std::vector<std::string> n = {""};
    for (const char* half : {"front", "back"})
        for (const std::string& p : g.panelNames) if (fabricRegionHas(half, p)) { n.push_back(half); break; }
    for (const std::string& p : g.panelNames) if (std::find(n.begin(), n.end(), p) == n.end()) n.push_back(p);
    return n;
}

bool BodySystem::specialFabric(const BodyGarment& g) const {
    auto special = [](const FabricValues& f) { return f.weave > 3.5f || f.pattern > 3.5f; };
    if (special(fabricOf(g, ""))) return true;
    const auto it = fabric.find(fabricKey(g));
    if (it != fabric.end()) for (const auto& [r, s] : it->second) if (!r.empty() && special(fabricOf(g, r))) return true;
    return false;
}

void BodySystem::drawGarmentFabric(const Shader& sh, BodyGarment& g, bool translucent) {
    auto set = [&](const FabricValues& f) {
        sh.setVec3("uColor", f.color);
        sh.setVec4("uFabric", glm::vec4(f.roughness, f.sheen, f.weaveStrength, std::max(0.2f, f.weaveScaleMm)));
        sh.setInt("uWeave", int(f.weave + 0.5f));
        sh.setFloat("uMetallic", g.name == "necklace" ? 1.0f : 0.0f);
        sh.setFloat("uMetalFabric", g.name == "necklace" ? 0.0f : f.metalness);
        sh.setFloat("uOpacity", f.opacity);
        sh.setFloat("uRelief", f.relief);
        sh.setFloat("uGrainRad", glm::radians(f.grainDeg));
        sh.setInt("uClothPattern", int(f.pattern + 0.5f));
        sh.setVec3("uPatternColor", f.patternColor);
        sh.setFloat("uPatternScaleM", std::max(0.004f, f.patternScaleCm * 0.01f));
        sh.setFloat("uPatternAngleRad", glm::radians(f.patternAngleDeg));
    };
    auto begin = [&] {
        if (!translucent) return;
        glEnable(GL_BLEND);
        glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
    };
    const auto it = fabric.find(fabricKey(g));
    bool pieces = false;
    if (it != fabric.end() && g.panel.size() == g.pos.size() && !g.panelNames.empty())
        for (const auto& [r, s] : it->second) pieces |= !r.empty() && !s.empty();
    glBindVertexArray(g.vao);
    if (!pieces) {
        const FabricValues f = fabricOf(g, "");
        if ((f.opacity < 0.995f) != translucent) return;
        set(f);
        begin();
        glDrawElements(GL_TRIANGLES, GLsizei(g.idx.size()), GL_UNSIGNED_INT, nullptr);
        glDisable(GL_BLEND);
        return;
    }
    if (!g.iboPanels) {
        std::vector<std::vector<uint32_t>> byPanel(g.panelNames.size());
        for (size_t t = 0; t + 2 < g.idx.size(); t += 3) {
            const int p = std::clamp(g.panel[g.idx[t]], 0, int(byPanel.size()) - 1);
            byPanel[size_t(p)].insert(byPanel[size_t(p)].end(), {g.idx[t], g.idx[t + 1], g.idx[t + 2]});
        }
        std::vector<uint32_t> all;
        g.panelRanges.clear();
        for (size_t p = 0; p < byPanel.size(); ++p) {
            if (byPanel[p].empty()) continue;
            g.panelRanges.push_back({g.panelNames[p], uint32_t(all.size()), uint32_t(byPanel[p].size())});
            all.insert(all.end(), byPanel[p].begin(), byPanel[p].end());
        }
        glGenBuffers(1, &g.iboPanels);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g.iboPanels);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, GLsizeiptr(all.size() * sizeof(uint32_t)), all.data(), GL_STATIC_DRAW);
    }
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g.iboPanels);
    begin();
    for (const auto& r : g.panelRanges) {
        const FabricValues f = fabricOf(g, r.name);
        if ((f.opacity < 0.995f) != translucent) continue;
        set(f);
        glDrawElements(GL_TRIANGLES, GLsizei(r.count), GL_UNSIGNED_INT, reinterpret_cast<void*>(size_t(r.first) * sizeof(uint32_t)));
    }
    glDisable(GL_BLEND);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g.ibo);   // the vertex array keeps its own order
}

}  // namespace fb
