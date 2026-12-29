// in-app clo3d garment engine (see GarmentEngine.hpp).
#include "GarmentEngine.hpp"
#include "BodySystem.hpp"
#include "PatternSvg.hpp"

#include "avatar/ProceduralClips.h"
#include "avatar/SmplAsset.h"
#include "fitting/BodyColliderSetup.h"
#include "fitting/DocumentLifecycle.h"
#include "fitting/GarmentDetails.h"
#include "fitting/OutfitBuilder.h"
#include "fitting/PatternCommands.h"
#include "GarmentSewing.hpp"
#include "fitting/SareeOutfit.h"
#include "fitting/SchoolUniformGarments.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <map>
#include <unordered_map>
#ifdef _OPENMP
#include <omp.h>
#endif

namespace fb {

using nlohmann::json;
namespace doc = clo3d::doc;

namespace {

using Clock = std::chrono::steady_clock;
double msSince(Clock::time_point t) { return std::chrono::duration<double, std::milli>(Clock::now() - t).count(); }

// The creator's relaxed display pose (Phase 16 exporter): arms 77 deg down, elbows 12 deg, hips 3 deg.
clo3d::SkeletonPose relaxedPose() {
    using namespace clo3d;
    auto rad = [](float d) { return d * 3.14159265f / 180.0f; };
    SkeletonPose to;
    to.local[kLeftShoulder] = glm::angleAxis(rad(-77.0f), Vec3(0, 0, 1));
    to.local[kRightShoulder] = glm::angleAxis(rad(77.0f), Vec3(0, 0, 1));
    to.local[kLeftElbow] = glm::angleAxis(rad(-12.0f), Vec3(0, 1, 0));
    to.local[kRightElbow] = glm::angleAxis(rad(12.0f), Vec3(0, 1, 0));
    to.local[kLeftHip] = glm::angleAxis(rad(3.0f), Vec3(0, 0, 1));
    to.local[kRightHip] = glm::angleAxis(rad(-3.0f), Vec3(0, 0, 1));
    return to;
}

// The part of a tucked top that a waistband covers: pressed to 3 mm from the body. covered (optional) marks the vertices
// far enough under the band that no edge of the band can show them.
void tuckUnder(std::vector<clo3d::Vec3>& P, const clo3d::outfit::InstancePart& top, const clo3d::outfit::InstancePart& band,
               const clo3d::GarmentMesh& body, std::vector<uint8_t>* covered = nullptr) {
    using V = clo3d::Vec3;
    clo3d::GarmentMesh b = body;
    b.computeNormals();
    // upper edge of the band by direction round the body's axis
    V c(0.0f);
    float bandTop = -1e9f;
    for (size_t v = band.vertexBegin; v < band.vertexEnd; ++v) bandTop = std::max(bandTop, P[v].y);
    int n = 0;
    for (size_t v = band.vertexBegin; v < band.vertexEnd; ++v) if (P[v].y > bandTop - 0.06f) { c += P[v]; ++n; }
    c /= float(std::max(n, 1));
    constexpr int N = 36;
    float edge[N];
    std::fill(edge, edge + N, -1e9f);
    const auto sector = [&](const V& q) { return std::clamp(int((std::atan2(q.z - c.z, q.x - c.x) / 6.2831853f + 0.5f) * N), 0, N - 1); };
    for (size_t v = band.vertexBegin; v < band.vertexEnd; ++v) if (P[v].y > bandTop - 0.06f) edge[sector(P[v])] = std::max(edge[sector(P[v])], P[v].y);
    for (float& e : edge) if (e < -1e8f) e = bandTop - 0.01f;
    for (size_t v = top.vertexBegin; v < top.vertexEnd; ++v) {
        if (std::abs(P[v].x - c.x) > 0.28f) continue;                       // a sleeve beside the hip
        const float under = edge[sector(P[v])] - P[v].y;
        if (under < -0.035f) continue;                                      // from a little above the edge: no fold crosses it
        size_t best = 0;
        float d2 = 1e9f;
        for (size_t k = 0; k < b.vertices.size(); ++k) {
            const V d = P[v] - b.vertices[k];
            const float q = d.x * d.x + d.y * d.y + d.z * d.z;
            if (q < d2) { d2 = q; best = k; }
        }
        const V& bn = b.normals[best];
        const V d = P[v] - b.vertices[best];
        const float off = d.x * bn.x + d.y * bn.y + d.z * bn.z;
        const float w = std::clamp((under + 0.035f) / 0.028f, 0.0f, 1.0f);
        if (off > 0.003f && d2 < 0.0036f) P[v] -= bn * ((off - 0.003f) * w);
        if (covered && under > 0.012f) (*covered)[v] = 1;
    }
}

bool isLoose(const std::string& kind) { return kind != "briefs" && kind != "boxer_briefs"; }

void populatePartDetailsAndStrain(EngineGarmentPart& gp, const clo3d::SewnGarment& ps,
                                  const clo3d::GarmentDetails* details, size_t psV0, size_t psV1,
                                  size_t simV0, const std::vector<clo3d::Vec3>& P) {
    const size_t nvPart = psV1 - psV0;
    std::unordered_map<uint32_t, uint32_t> vertSeam;
    for (const auto& sp : ps.sewing) {
        if (sp.a >= psV0 && sp.a < psV1) vertSeam[sp.a - uint32_t(psV0)] = sp.seam;
        if (sp.b >= psV0 && sp.b < psV1) vertSeam[sp.b - uint32_t(psV0)] = sp.seam;
    }
    for (const auto& [ekey, evs] : ps.edgeVertices) {
        if (evs.size() < 2) continue;
        uint32_t seamId = UINT32_MAX;
        for (uint32_t v : evs) {
            if (v < psV0 || v >= psV1) continue;
            auto it = vertSeam.find(v - uint32_t(psV0));
            if (it != vertSeam.end()) { seamId = it->second; break; }
        }
        if (seamId == UINT32_MAX) continue;
        for (size_t k = 0; k + 1 < evs.size(); ++k) {
            if (evs[k] >= psV0 && evs[k] < psV1 && evs[k + 1] >= psV0 && evs[k + 1] < psV1)
                gp.seamEdges.push_back({evs[k] - uint32_t(psV0), evs[k + 1] - uint32_t(psV0), seamId});
        }
    }
    if (details && !details->empty()) {
        std::vector<clo3d::Vec3> pVert(P.begin() + ptrdiff_t(simV0), P.begin() + ptrdiff_t(simV0 + nvPart));
        std::vector<clo3d::Vec3> pNrm(nvPart, clo3d::Vec3(0.0f));
        for (size_t t = 0; t + 2 < gp.idx.size(); t += 3) {
            const clo3d::Vec3& a = pVert[gp.idx[t]], & b1 = pVert[gp.idx[t + 1]], & c = pVert[gp.idx[t + 2]];
            const clo3d::Vec3 fn = glm::cross(b1 - a, c - a);
            pNrm[gp.idx[t]] += fn; pNrm[gp.idx[t + 1]] += fn; pNrm[gp.idx[t + 2]] += fn;
        }
        for (auto& nn : pNrm) { const float l = glm::length(nn); nn = l > 1e-8f ? nn / l : clo3d::Vec3(0, 1, 0); }
        clo3d::GarmentDetails::Meshes dm;
        details->build(pVert, pNrm, dm, 0.0012f);
        const bool isDenim = (gp.kind == "jeans" || gp.kind == "shorts");
        const clo3d::Vec3 matCol[4] = {
            isDenim ? clo3d::Vec3(0.86f, 0.67f, 0.34f)
                    : clo3d::Vec3(std::clamp(gp.color[0] * 0.62f + 0.14f, 0.0f, 1.0f),
                                  std::clamp(gp.color[1] * 0.62f + 0.14f, 0.0f, 1.0f),
                                  std::clamp(gp.color[2] * 0.62f + 0.14f, 0.0f, 1.0f)),
            clo3d::Vec3(0.16f, 0.17f, 0.21f),
            details->hardwareColor,
            clo3d::Vec3(gp.color[0], gp.color[1], gp.color[2])
        };
        for (int mat = 0; mat < 4; ++mat) {
            const auto& gm = dm.byMaterial[mat];
            if (gm.vertices.empty() || gm.indices.empty()) continue;
            const uint32_t vbase = uint32_t(gp.details.pos.size() / 3);
            for (size_t vi = 0; vi < gm.vertices.size(); ++vi) {
                const clo3d::Vec3& dv = gm.vertices[vi];
                const clo3d::Vec3& dn = vi < gm.normals.size() ? gm.normals[vi] : clo3d::Vec3(0, 1, 0);
                gp.details.pos.insert(gp.details.pos.end(), {dv.x, dv.y, dv.z});
                gp.details.nrm.insert(gp.details.nrm.end(), {dn.x, dn.y, dn.z});
                gp.details.col.insert(gp.details.col.end(), {matCol[mat].x, matCol[mat].y, matCol[mat].z});
                uint32_t bestV = 0;
                float bestD2 = 1e30f;
                for (size_t pv = 0; pv < nvPart; ++pv) {
                    const clo3d::Vec3 diff = dv - pVert[pv];
                    const float d2 = glm::dot(diff, diff);
                    if (d2 < bestD2) { bestD2 = d2; bestV = uint32_t(pv); }
                }
                gp.details.anchorVert.push_back(bestV);
                const clo3d::Vec3 off = dv - pVert[bestV];
                gp.details.anchorOff.insert(gp.details.anchorOff.end(), {off.x, off.y, off.z});
            }
            for (uint32_t idxV : gm.indices) gp.details.idx.push_back(vbase + idxV);
        }
    }
    gp.strain.assign(nvPart, 0.0f);
    for (size_t t = 0; t + 2 < gp.idx.size(); t += 3)
        for (int k = 0; k < 3; ++k) {
            const uint32_t a = gp.idx[t + size_t(k)], b = gp.idx[t + size_t((k + 1) % 3)];
            const float rest = std::hypot(gp.uv[a * 2] - gp.uv[b * 2], gp.uv[a * 2 + 1] - gp.uv[b * 2 + 1]);
            if (rest < 1e-5f) continue;
            const float len = std::sqrt((gp.pos[a * 3] - gp.pos[b * 3]) * (gp.pos[a * 3] - gp.pos[b * 3]) +
                                        (gp.pos[a * 3 + 1] - gp.pos[b * 3 + 1]) * (gp.pos[a * 3 + 1] - gp.pos[b * 3 + 1]) +
                                        (gp.pos[a * 3 + 2] - gp.pos[b * 3 + 2]) * (gp.pos[a * 3 + 2] - gp.pos[b * 3 + 2]));
            const float st = std::max(0.0f, len / rest - 1.0f);
            gp.strain[a] = std::max(gp.strain[a], st);
            gp.strain[b] = std::max(gp.strain[b], st);
        }
    std::vector<float> sorted = gp.strain;
    std::sort(sorted.begin(), sorted.end());
    if (!sorted.empty()) gp.metrics["display_vertex_stretch_p95"] = sorted[size_t(0.95 * double(sorted.size() - 1))];
}

const clo3d::FabricPreset& presetById(const std::string& id) {
    clo3d::FabricPresetId pid = clo3d::FabricPresetId::CottonJersey;
    doc::parseFabricPresetId(id, pid);
    return clo3d::FabricPresets::get(pid);
}

// Visual of one instance: its library fabric, else (patterns) the first piece's fabric or the library's first entry,
// else the generator's registered ESTIMATED preset.
void instanceVisual(const doc::GarmentDocument& outfit, const doc::GarmentInstance& inst, EngineGarmentPart& p) {
    const doc::FabricEntry* f = inst.fabricId.empty() ? nullptr : doc::findFabric(outfit, inst.fabricId);
    if (!f && inst.garment.garmentKind == "pattern") {
        for (const auto& pc : inst.garment.pattern.pieces)
            if (!pc.fabricId.empty()) { f = doc::findFabric(outfit, pc.fabricId); break; }
        if (!f && !outfit.fabrics.empty()) f = &outfit.fabrics.front();
    }
    const doc::GarmentDocument comp = doc::componentDocument(outfit, inst);
    const clo3d::FabricPreset& fp = presetById(f ? f->physical.presetId : comp.material.presetId);
    const clo3d::Vec3 c = f ? f->visual.color : fp.baseColor;
    p.color[0] = c.x; p.color[1] = c.y; p.color[2] = c.z;
    p.roughness = f ? f->visual.roughness : fp.roughness;
    p.sheen = f ? f->visual.sheen : fp.sheen;
    p.weave = static_cast<int>(fp.weave);
    p.weaveScaleMm = fp.weaveScaleMm;
    p.weaveStrength = fp.weaveStrength;
    p.density = fp.density;
    p.stretchStiffness = fp.stretchStiffness;
    p.bendingStiffness = fp.bendingStiffness;
    p.friction = fp.friction;
    p.fabricId = f ? f->id : "";
}

// ---- fit cache (binary, little-endian; a stale or foreign file simply misses) ----
uint64_t fnv64(const std::string& s, uint64_t h = 1469598103934665603ull) {
    for (unsigned char c : s) { h ^= c; h *= 1099511628211ull; }
    return h;
}
struct BinW {
    std::FILE* f;
    template <class T> void pod(const T& v) { std::fwrite(&v, sizeof(T), 1, f); }
    void str(const std::string& s) { pod(uint32_t(s.size())); std::fwrite(s.data(), 1, s.size(), f); }
    template <class T> void vec(const std::vector<T>& v) { pod(uint64_t(v.size())); if (!v.empty()) std::fwrite(v.data(), sizeof(T), v.size(), f); }
};
struct BinR {
    std::FILE* f;
    bool ok = true;
    template <class T> void pod(T& v) { ok = ok && std::fread(&v, sizeof(T), 1, f) == 1; }
    void str(std::string& s) { uint32_t n = 0; pod(n); if (!ok || n > (1u << 24)) { ok = false; return; } s.resize(n); ok = ok && std::fread(s.data(), 1, n, f) == n; }
    template <class T> void vec(std::vector<T>& v) {
        uint64_t n = 0; pod(n);
        if (!ok || n > (1ull << 28)) { ok = false; return; }
        v.resize(size_t(n));
        ok = ok && (n == 0 || std::fread(v.data(), sizeof(T), size_t(n), f) == n);
    }
};
constexpr uint32_t kFitCacheMagic = 0x43464746;   // 'FGFC'
constexpr uint32_t kFitCacheVersion = 9;      // raise it when a garment is cut or fitted differently: the key holds only its parameters
                                              // (9: clo3d e251ab8 meshes, sews and fits differently from 8dc35d5)

std::string cacheKey(const std::string& buildKey, const float* betas, const float* regionMm, const std::string& quality) {
    std::string k = buildKey + "|" + quality + "|";
    char b[32];
    for (int i = 0; i < 10; ++i) { std::snprintf(b, sizeof b, "%.6f,", betas[i]); k += b; }
    k += "|";
    for (int i = 0; i < 11; ++i) { std::snprintf(b, sizeof b, "%.3f,", regionMm ? regionMm[i] : 0.0f); k += b; }
    return k;
}

bool writeFitCache(const std::string& path, const std::string& key, const EngineFitResult& r) {
    std::FILE* f = std::fopen((path + ".tmp").c_str(), "wb");
    if (!f) return false;
    BinW w{f};
    w.pod(kFitCacheMagic); w.pod(kFitCacheVersion);
    w.str(key);
    w.vec(r.body); w.vec(r.fitBody);
    w.str(r.report.dump());
    w.pod(uint32_t(r.parts.size()));
    for (const EngineGarmentPart& p : r.parts) {
        w.str(p.instanceId); w.str(p.name); w.str(p.kind); w.str(p.fabricId);
        w.pod(p.layer); w.pod(uint8_t(p.dynamic ? 1 : 0));
        w.pod(p.color); w.pod(p.roughness); w.pod(p.sheen); w.pod(p.weaveStrength); w.pod(p.weaveScaleMm); w.pod(p.weave);
        w.pod(p.density); w.pod(p.stretchStiffness); w.pod(p.bendingStiffness); w.pod(p.friction);
        w.vec(p.pos); w.vec(p.fitPos); w.vec(p.uv); w.vec(p.idx); w.vec(p.panel); w.vec(p.strain);
        w.vec(p.seamEdges);
        w.vec(p.details.pos); w.vec(p.details.nrm); w.vec(p.details.col); w.vec(p.details.idx);
        w.vec(p.details.anchorVert); w.vec(p.details.anchorOff);
        w.pod(uint32_t(p.panelNames.size()));
        for (const auto& n : p.panelNames) w.str(n);
        w.str(p.metrics.dump());
    }
    const bool ok = std::fclose(f) == 0;
    std::error_code ec;
    if (ok) std::filesystem::rename(path + ".tmp", path, ec);
    return ok && !ec;
}

bool readFitCache(const std::string& path, const std::string& key, EngineFitResult& r) {
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    BinR rd{f};
    uint32_t magic = 0, ver = 0;
    rd.pod(magic); rd.pod(ver);
    std::string k;
    rd.str(k);
    if (!rd.ok || magic != kFitCacheMagic || ver != kFitCacheVersion || k != key) { std::fclose(f); return false; }
    rd.vec(r.body); rd.vec(r.fitBody);
    std::string rep;
    rd.str(rep);
    r.report = json::parse(rep, nullptr, false);
    uint32_t np = 0;
    rd.pod(np);
    for (uint32_t i = 0; rd.ok && i < np && i < 64; ++i) {
        EngineGarmentPart p;
        uint8_t dyn = 0;
        rd.str(p.instanceId); rd.str(p.name); rd.str(p.kind); rd.str(p.fabricId);
        rd.pod(p.layer); rd.pod(dyn);
        rd.pod(p.color); rd.pod(p.roughness); rd.pod(p.sheen); rd.pod(p.weaveStrength); rd.pod(p.weaveScaleMm); rd.pod(p.weave);
        rd.pod(p.density); rd.pod(p.stretchStiffness); rd.pod(p.bendingStiffness); rd.pod(p.friction);
        rd.vec(p.pos); rd.vec(p.fitPos); rd.vec(p.uv); rd.vec(p.idx); rd.vec(p.panel); rd.vec(p.strain);
        rd.vec(p.seamEdges);
        rd.vec(p.details.pos); rd.vec(p.details.nrm); rd.vec(p.details.col); rd.vec(p.details.idx);
        rd.vec(p.details.anchorVert); rd.vec(p.details.anchorOff);
        uint32_t nn = 0;
        rd.pod(nn);
        for (uint32_t k2 = 0; rd.ok && k2 < nn && k2 < 256; ++k2) { std::string n; rd.str(n); p.panelNames.push_back(n); }
        std::string m;
        rd.str(m);
        p.metrics = json::parse(m, nullptr, false);
        p.dynamic = dyn != 0;
        r.parts.push_back(std::move(p));
    }
    std::fclose(f);
    return rd.ok && !r.report.is_discarded();
}

struct BodyCache {
    float betas[10] = {0};
    float regionMm[11] = {0};
    bool valid = false;
    clo3d::CharacterAsset body;
    std::array<clo3d::Vec3, clo3d::kSmplJointCount> aPoseJoints{};
};

}  // namespace

struct GarmentEngine::Impl {
    std::string assetDir;
    doc::GarmentDocument doc;
    std::deque<doc::GarmentDocument> undo, redo;
    float betas[10] = {0};
    float regionMm[11] = {0};
    std::vector<float> shapedRestVerts;
    uint64_t betasVersion = 1, fittedBetasVersion = 0;
    std::string fittedKey;               // buildKey of the displayed fit
    std::string phase = "idle", error;
    json report = json::object();
    EngineFitResult result;              // finished, waiting for poll()
    std::shared_ptr<BodyCache> body;     // shared with the worker (read-only once built)
    std::mutex bodyMu;
    double pendingSince = -1.0;          // auto fit debounce (seconds, tick clock)
    double now = 0.0;
    std::string pendingReason;
    uint64_t keyVersion = 0;             // buildKey cache (the key serialises the whole document)
    std::string key;
    const std::string& currentKey(uint64_t version) {
        if (keyVersion != version) { key = doc::lifecycle::buildKey(doc); keyVersion = version; }
        return key;
    }

    struct DraftPatternCache {
        std::string key;
        clo3d::pat::PatternData pattern;
        bool valid = false;
    };
    mutable std::unordered_map<std::string, DraftPatternCache> draftPatternCache;

    std::shared_ptr<BodyCache> bodyFor(const float* b, const float* reg, const std::vector<float>& sv, std::string& err) {
        std::lock_guard<std::mutex> lk(bodyMu);
        auto sameReg = [&](const float* r0, const float* r1) {
            if (!r1) { for (int i = 0; i < 11; ++i) if (std::abs(r0[i]) > 1e-4f) return false; return true; }
            return std::memcmp(r0, r1, sizeof(float) * 11) == 0;
        };
        if (body && body->valid && std::memcmp(body->betas, b, sizeof(body->betas)) == 0 && sameReg(body->regionMm, reg)) return body;
        auto c = std::make_shared<BodyCache>();
        std::memcpy(c->betas, b, sizeof(c->betas));
        if (reg) std::memcpy(c->regionMm, reg, sizeof(c->regionMm));
        c->body = clo3d::SmplAsset::load(assetDir + "/avatars/smpl", std::vector<float>(b, b + 10));
        if (!c->body.ok) { err = "SMPL avatar failed to load: " + c->body.error; return nullptr; }
        bool anyReg = false;
        for (int i = 0; i < 11; ++i) anyReg |= (std::abs(c->regionMm[i]) > 1e-4f);
        if (anyReg && sv.size() == c->body.renderMesh.vertices.size() * 3) {
            const size_t nv = c->body.renderMesh.vertices.size();
            float minY = sv[1];
            for (size_t v = 1; v < nv; ++v) minY = std::min(minY, sv[v * 3 + 1]);
            for (size_t v = 0; v < nv; ++v)
                c->body.renderMesh.vertices[v] = clo3d::Vec3(sv[v * 3], sv[v * 3 + 1] - minY, sv[v * 3 + 2]);
            c->body.renderMesh.computeNormals();
            c->body.landmarks = clo3d::BodyLandmarks::measure(c->body.renderMesh, c->body.rig);
        }
        clo3d::MotionController aPose;
        aPose.initialize(c->body.renderMesh, c->body.rig);
        aPose.holdClipPose(clo3d::MotionController::kAPoseClip);
        c->aPoseJoints = aPose.evaluation().jointPositions;
        c->valid = true;
        body = c;
        return c;
    }
};

GarmentEngine::GarmentEngine() : d_(std::make_unique<Impl>()) { resetDocument(); }
GarmentEngine::~GarmentEngine() {
    cancelFit();
    reapRetired(true);
}

bool GarmentEngine::init(const std::string& dir, std::string& err) {
    namespace fs = std::filesystem;
    if (!fs::is_regular_file(dir + "/avatars/smpl/v_template_f32.bin")) { err = "clo3d SMPL avatar not found in " + dir + "/avatars/smpl"; return false; }
    d_->assetDir = dir;
    ready_ = true;
    return true;
}

void GarmentEngine::resetDocument() {
    std::lock_guard<std::mutex> lk(mu_);
    doc::GarmentDocument d;
    doc::createOutfitDocument("Wardrobe", json(), d, nullptr, "user", "facebuilder");
    d_->doc = std::move(d);
    d_->undo.clear();
    d_->redo.clear();
    ++version_;
}

// The outfit-level cloth-physics switches clo3d lists for pattern and outfit documents (all off by default).
static const char* const kOutfitSimulationOptions[] = {"selfCollision", "surfaceContact", "pressedSeams", "contactFriction",
                                                       "joinedSeams", "movingFit", "crossingGuard", "threadStretch"};
static bool isOutfitSimulationOption(const std::string& p) {
    for (const char* o : kOutfitSimulationOptions) if (p == o) return true;
    return false;
}
static std::string outfitSimulationOptionList() {
    std::string s;
    for (const char* o : kOutfitSimulationOptions) { if (!s.empty()) s += ", "; s += o; }
    return s;
}

json GarmentEngine::simulationOptions() const {
    std::lock_guard<std::mutex> lk(mu_);
    json out = json::array();
    for (const auto& p : doc::listParameters(d_->doc))
        if (isOutfitSimulationOption(p.name)) out.push_back({{"name", p.name}, {"label", p.label}, {"value", p.currentValue}});
    return out;
}

uint64_t GarmentEngine::revision() const { std::lock_guard<std::mutex> lk(mu_); return d_->doc.revision; }
bool GarmentEngine::canUndo() const { std::lock_guard<std::mutex> lk(mu_); return !d_->undo.empty(); }
bool GarmentEngine::canRedo() const { std::lock_guard<std::mutex> lk(mu_); return !d_->redo.empty(); }

json GarmentEngine::command(const json& cmd, bool dryRun) {
    json list = json::array({cmd});
    if (dryRun) {
        std::lock_guard<std::mutex> lk(mu_);
        doc::GarmentDocument scratch = d_->doc;
        std::string e;
        const BodyCache* b = d_->body && d_->body->valid ? d_->body.get() : nullptr;
        doc::DesignContext ctx;
        if (b) ctx = {&b->body.landmarks, &b->aPoseJoints};
        const doc::CommandResult r = doc::applyDesignCommand(scratch, cmd, true, "user", "facebuilder", b ? &ctx : nullptr);
        return {{"ok", r.ok}, {"dry_run", true}, {"summary", r.summary}, {"error_code", r.errorCode}, {"error", r.errorMessage},
                {"issues", doc::issuesToJson(r.issues)}};
    }
    return commands(list);
}

json GarmentEngine::commands(const json& list) {
    if (!list.is_array() || list.empty()) return {{"ok", false}, {"error_code", "INVALID_ARGUMENTS"}, {"error", "commands must be a non-empty array"}};
    // CharacterCreator: sewing by name. "sewing_check" is read-only (one command alone); "sew_edges" names its two
    // edges by id or by name and becomes the clo3d add_seam on that garment.
    if (list.size() == 1 && list[0].is_object() && list[0].value("op", std::string()) == "sewing_check")
        return sewingCheck(list[0].value("instance", std::string()));
    bool rewrite = false;
    for (const auto& c : list) rewrite |= c.is_object() && c.value("op", std::string()) == "sew_edges";
    if (rewrite) {
        json out = json::array();
        for (size_t i = 0; i < list.size(); ++i) {
            const json& c = list[i];
            if (!c.is_object() || c.value("op", std::string()) != "sew_edges") { out.push_back(c); continue; }
            auto bad = [&](const std::string& code, const std::string& msg) {
                return json{{"ok", false}, {"failed_index", i}, {"error_code", code}, {"error", msg}, {"issues", json::array()}, {"applied", 0}};
            };
            const std::string inst = c.value("instance", std::string());
            const json v = garmentView(inst);
            if (!v.value("ok", false)) return bad("UNKNOWN_INSTANCE", "no garment '" + inst + "'");
            if (v.value("control", std::string()) != "editable_pattern" || !v.contains("pattern"))
                return bad("NOT_EDITABLE", "'" + inst + "' is not an editable pattern: convert it first (convert_garment_to_pattern)");
            uint64_t pa = 0, ea = 0, pb = 0, eb = 0;
            std::string err;
            if (!sewing::resolveEdge(v["pattern"], c.value("a", json()), pa, ea, err)) return bad("UNKNOWN_EDGE", "a: " + err);
            if (!sewing::resolveEdge(v["pattern"], c.value("b", json()), pb, eb, err)) return bad("UNKNOWN_EDGE", "b: " + err);
            if (pa == pb && ea == eb) return bad("INVALID_ARGUMENTS", "an edge cannot be sewn to itself");
            json add = {{"op", "add_seam"}, {"a", {{"piece", pa}, {"edge", ea}}}, {"b", {{"piece", pb}, {"edge", eb}}}};
            if (c.contains("gather")) add["gather"] = c.value("gather", false);
            out.push_back({{"op", "garment_command"}, {"instance", inst}, {"command", add}});
        }
        return commands(out);
    }
    // Commands that size geometry on the avatar need the body context (templates, conversion): build it on demand.
    bool needsBody = false;
    for (const auto& c : list)
        if (c.is_object()) {
            const std::string op = c.value("op", std::string());
            const bool inner = op == "garment_command" && c.contains("command") && c["command"].is_object();
            // templates, conversion and the garment composer (add_garment design, compose_garment) size from the body
            needsBody |= op == "convert_garment_to_pattern" || c.contains("template") || c.contains("design") ||
                         (inner && (c["command"].contains("template") || c["command"].value("op", std::string()) == "compose_garment"));
        }
    std::string berr;
    float b[10];
    float reg[11];
    std::vector<float> sv;
    std::shared_ptr<BodyCache> body;
    {
        std::lock_guard<std::mutex> lk(mu_);
        std::memcpy(b, d_->betas, sizeof(b));
        std::memcpy(reg, d_->regionMm, sizeof(reg));
        sv = d_->shapedRestVerts;
        std::lock_guard<std::mutex> lb(d_->bodyMu);
        if (d_->body && d_->body->valid && std::memcmp(d_->body->betas, b, sizeof(b)) == 0 &&
            std::memcmp(d_->body->regionMm, reg, sizeof(reg)) == 0) body = d_->body;
    }
    if (!body && needsBody) body = d_->bodyFor(b, reg, sv, berr);
    std::lock_guard<std::mutex> lk(mu_);
    doc::DesignContext ctx;
    if (body) ctx = {&body->body.landmarks, &body->aPoseJoints};
    doc::GarmentDocument next = d_->doc;
    const std::string keyBefore = doc::lifecycle::buildKey(d_->doc);
    json summaries = json::array(), created = json::array(), issues = json::array();
    for (size_t i = 0; i < list.size(); ++i) {
        json c = list[i];
        // FaceBuilder: a garment added without a layer goes where it is worn (clo3d appends it outermost): underwear 0,
        // bottoms 1, tops 2. An explicit layer always wins.
        if (c.is_object() && c.value("op", std::string()) == "add_garment" && !c.contains("layer")) {
            const std::string st = c.value("style", std::string());
            c["layer"] = (st == "briefs" || st == "boxer_briefs") ? 0
                       : (st == "blouse" || st == "setin_tee" || st == "fitted_tee" ||
                          st == "school_uniform" || st == "saree_blouse" || st == "saree_nivi" || st == "saree_kandyan") ? 2 : 1;
        }
        // CharacterCreator: the outfit's own cloth-physics switches (clo3d phases 13-21). In an outfit every garment is
        // simulated with the outfit's simulation settings (componentDocument), so they are set on the outfit, not on a
        // garment; clo3d applies them to pattern garments (designed or drafted), generator garments keep their settings.
        if (c.is_object() && c.value("op", std::string()) == "set_outfit_simulation") {
            const std::string p = c.value("parameter", std::string());
            if (!isOutfitSimulationOption(p))
                return {{"ok", false}, {"failed_index", i}, {"error_code", "UNKNOWN_PARAMETER"},
                        {"error", "'" + p + "' is not an outfit simulation option (" + outfitSimulationOptionList() + ")"}, {"issues", json::array()}, {"applied", 0}};
            if (!c.contains("value") || !c["value"].is_boolean())
                return {{"ok", false}, {"failed_index", i}, {"error_code", "INVALID_TYPE"}, {"error", "'value' must be true or false"},
                        {"issues", json::array()}, {"applied", 0}};
            const doc::ValidationResult v = doc::setParameter(next, p, c["value"], false, "user", "facebuilder");
            if (!v.valid)
                return {{"ok", false}, {"failed_index", i}, {"error_code", v.errorCode}, {"error", v.errorMessage}, {"issues", json::array()}, {"applied", 0}};
            summaries.push_back(std::string(c["value"].get<bool>() ? "Switched on " : "Switched off ") + p + " for the outfit");
            created.push_back(json::object());
            continue;
        }
        const doc::CommandResult r = doc::applyDesignCommand(next, c, false, "user", "facebuilder", body ? &ctx : nullptr);
        if (!r.ok)
            return {{"ok", false}, {"failed_index", i}, {"error_code", r.errorCode}, {"error", r.errorMessage},
                    {"issues", doc::issuesToJson(r.issues)}, {"applied", 0}};
        summaries.push_back(r.summary);
        created.push_back(r.created);
        issues = doc::issuesToJson(r.issues);
    }
    d_->undo.push_back(std::move(d_->doc));
    if (d_->undo.size() > 64) d_->undo.pop_front();
    d_->redo.clear();
    d_->doc = std::move(next);
    ++version_;
    const bool refit = doc::lifecycle::buildKey(d_->doc) != keyBefore;
    if (refit && autoFit) { d_->pendingSince = d_->now; d_->pendingReason = summaries.back().get<std::string>(); }
    return {{"ok", true}, {"summary", list.size() == 1 ? summaries[0] : json(summaries)}, {"created", list.size() == 1 ? created[0] : created},
            {"issues", issues}, {"revision", d_->doc.revision}, {"refit", refit}, {"applied", list.size()}};
}

bool GarmentEngine::undo() {
    std::lock_guard<std::mutex> lk(mu_);
    if (d_->undo.empty()) return false;
    d_->redo.push_back(std::move(d_->doc));
    d_->doc = std::move(d_->undo.back());
    d_->undo.pop_back();
    ++version_;
    if (autoFit) { d_->pendingSince = d_->now; d_->pendingReason = "undo"; }
    return true;
}

bool GarmentEngine::redo() {
    std::lock_guard<std::mutex> lk(mu_);
    if (d_->redo.empty()) return false;
    d_->undo.push_back(std::move(d_->doc));
    d_->doc = std::move(d_->redo.back());
    d_->redo.pop_back();
    ++version_;
    if (autoFit) { d_->pendingSince = d_->now; d_->pendingReason = "redo"; }
    return true;
}

json GarmentEngine::documentJson() const { std::lock_guard<std::mutex> lk(mu_); return doc::toJson(d_->doc); }

bool GarmentEngine::loadDocumentJson(const json& j, std::string& err) {
    doc::GarmentDocument d;
    const doc::ValidationResult v = doc::fromJson(j, d);
    if (!v.valid) { err = v.errorCode + ": " + v.errorMessage; return false; }
    if (d.garmentKind != "outfit") {
        doc::GarmentDocument w;
        const doc::ValidationResult wv = doc::wrapSingleGarmentAsOutfit(d, w);
        if (!wv.valid) { err = wv.errorCode + ": " + wv.errorMessage; return false; }
        d = std::move(w);
    }
    std::lock_guard<std::mutex> lk(mu_);
    d_->undo.push_back(std::move(d_->doc));
    d_->redo.clear();
    d_->doc = std::move(d);
    ++version_;
    if (autoFit) { d_->pendingSince = d_->now; d_->pendingReason = "document loaded"; }
    return true;
}

json GarmentEngine::library() const {
    json lib = doc::garmentLibrary();
    json presets = json::array();
    for (const auto& p : clo3d::FabricPresets::all())
        presets.push_back({{"id", doc::fabricPresetIdToString(p.id)}, {"name", p.name}, {"density_kg_m2", p.density},
                           {"stretch_n_m", p.stretchStiffness}, {"bending_nm", p.bendingStiffness}, {"friction", p.friction},
                           {"color", {p.baseColor.x, p.baseColor.y, p.baseColor.z}}, {"provenance", p.provenance}});
    lib["fabric_presets"] = presets;
    lib["design_commands"] = doc::designCommandOps();
    // Garment composer (clo3d phases 17-19): add_garment {style: "pattern", design: {...}} drafts an editable, sewn
    // pattern from a short design, sized from the character's body. Every key is optional except `type`; a key the
    // design leaves out gets the composer's own choice (e.g. ease cut for sitting and squatting), so callers send only
    // what was asked for. Unknown keys, choices and out-of-range numbers are refused with the reason.
    json composer = {{"choices", json::object()}, {"ranges", json::object()}};
    for (const auto& [k, v] : clo3d::compose::choices()) composer["choices"][k] = v;
    for (const auto& [k, r] : clo3d::compose::numericRanges()) composer["ranges"][k] = {r.lo, r.hi};
    composer["colors"] = {"color", "bottom_color"};
    composer["fabrics"] = {"fabric", "bottom_fabric"};
    lib["composer"] = composer;
    return lib;
}

json GarmentEngine::outfitView() const { std::lock_guard<std::mutex> lk(mu_); return doc::outfitView(d_->doc); }

json GarmentEngine::sewingCheck(const std::string& instanceId) const {
    const json v = garmentView(instanceId);
    if (!v.value("ok", false)) return {{"ok", false}, {"error_code", "UNKNOWN_INSTANCE"}, {"error", "no garment '" + instanceId + "'"}};
    if (!v.contains("pattern") || !v["pattern"].is_object())
        return {{"ok", false}, {"error_code", "NO_PATTERN"}, {"error", "'" + instanceId + "' has no 2D pattern"}};
    json r = sewing::sewingReport(v["pattern"]);
    r["instance"] = instanceId;
    r["name"] = v.value("name", std::string());
    r["editable"] = v.value("control", std::string()) == "editable_pattern";
    if (!r["editable"].get<bool>()) r["note"] = "drafted from a generator garment: convert it to an editable pattern to change its seams";
    return r;
}

json GarmentEngine::garmentView(const std::string& id) const {
    auto appendPatternViewFields = [](json& out, const doc::GarmentDocument& outfitDoc, const doc::GarmentInstance& inst,
                                      const clo3d::pat::PatternData& patData) {
        doc::GarmentDocument comp = doc::componentDocument(outfitDoc, inst);
        if (comp.garmentKind != "pattern") {
            comp.garmentKind = "pattern";
            comp.pattern = patData;
        }
        out["pattern"] = doc::patternView(comp);
        // drafted by the garment composer: its design (with "edited": true once pieces were changed by hand)
        if (patData.design.is_object()) out["design"] = patData.design;
        json geo = json::object();
        for (const auto& pc : patData.pieces) {
            json edges = json::object();
            for (size_t k = 0; k < pc.edges.size() && k < pc.vertices.size(); ++k) {
                json pts = json::array();
                const int n = pc.edges[k].curved ? 16 : 1;
                for (int t = 0; t <= n; ++t) {
                    const clo3d::Vec2 q = clo3d::pat::edgePoint(pc, k, float(t) / float(n));
                    pts.push_back({q.x, q.y});
                }
                edges[std::to_string(pc.edges[k].id)] = pts;
            }
            geo[std::to_string(pc.id)] = edges;
        }
        out["edge_geometry"] = geo;
        json lines = json::object();
        for (const auto& pc : patData.pieces) {
            json ls = json::array();
            for (const auto& l : pc.lines) {
                json pts = json::array();
                for (const auto& q : l.points) pts.push_back({q.x, q.y});
                ls.push_back({{"id", l.id}, {"type", l.type}, {"points", pts}});
            }
            lines[std::to_string(pc.id)] = ls;
        }
        out["internal_lines"] = lines;
    };

    bool needPreviewBody = false;
    float b[10] = {0}, reg[11] = {0};
    std::vector<float> sv;
    std::shared_ptr<BodyCache> cachedBody;
    {
        std::lock_guard<std::mutex> lk(mu_);
        const doc::GarmentInstance* i = doc::findInstance(d_->doc, id);
        if (!i) return {{"ok", false}, {"error_code", "UNKNOWN_INSTANCE"}, {"error", "no garment '" + id + "'"}};
        if (i->garment.garmentKind != "pattern") {
            needPreviewBody = true;
            std::memcpy(b, d_->betas, sizeof(b));
            std::memcpy(reg, d_->regionMm, sizeof(reg));
            sv = d_->shapedRestVerts;
            std::lock_guard<std::mutex> lb(d_->bodyMu);
            if (d_->body && d_->body->valid && std::memcmp(d_->body->betas, b, sizeof(b)) == 0 &&
                std::memcmp(d_->body->regionMm, reg, sizeof(reg)) == 0) cachedBody = d_->body;
        }
    }
    if (needPreviewBody && !cachedBody) {
        std::string berr;
        cachedBody = d_->bodyFor(b, reg, sv, berr);
    }

    std::lock_guard<std::mutex> lk(mu_);
    const doc::GarmentInstance* i = doc::findInstance(d_->doc, id);
    if (!i) return {{"ok", false}, {"error_code", "UNKNOWN_INSTANCE"}, {"error", "no garment '" + id + "'"}};
    json params = json::array();
    for (const auto& p : doc::listParameters(i->garment)) {
        if (p.name == "meshSpacingM" || p.name == "collisionOffsetM") continue;
        if (isOutfitSimulationOption(p.name)) continue;   // outfit-level (simulationOptions / set_outfit_simulation)
        params.push_back({{"name", p.name}, {"label", p.label}, {"kind", p.kind}, {"unit", p.unit}, {"min", p.minVal}, {"max", p.maxVal},
                          {"value", p.currentValue}, {"read_only", p.readOnly}});
    }
    json out = doc::instanceToJson(*i);
    out.erase("garment");
    out["ok"] = true;
    out["name"] = i->garment.name;
    out["garmentKind"] = i->garment.garmentKind;
    out["control"] = i->garment.garmentKind == "pattern" ? "editable_pattern" : "parametric_generator";
    out["parameters"] = params;
    if (i->garment.garmentKind == "pattern") {
        appendPatternViewFields(out, d_->doc, *i, i->garment.pattern);
    } else {
        const auto cap = clo3d::conv::capability(i->garment.garmentKind);
        out["conversion"] = {{"convertible", cap.convertible}, {"draftable", clo3d::doc::isRegisteredStyle(i->garment.garmentKind)},
                             {"code", cap.code}, {"reason", cap.reason}};
        if (cachedBody) {
            const doc::GarmentDocument comp = doc::componentDocument(d_->doc, *i);
            const std::string pkey = doc::toJson(comp).dump() + "|" + std::to_string(d_->betasVersion);
            auto& entry = d_->draftPatternCache[id];
            if (entry.key != pkey) {
                entry.key = pkey;
                const auto cr = clo3d::conv::convertRegistered(comp, cachedBody->body.landmarks, cachedBody->aPoseJoints, true);
                entry.valid = cr.ok;
                if (cr.ok) entry.pattern = cr.pattern;
                else entry.pattern = clo3d::pat::PatternData{};
            }
            if (entry.valid && !entry.pattern.pieces.empty()) {
                appendPatternViewFields(out, d_->doc, *i, entry.pattern);
                out["pattern_preview"] = true;
            }
        }
    }
    return out;
}

json GarmentEngine::exportPattern(const std::string& instanceId, const std::string& svgPath, const json& optionsIn) {
    const json options = optionsIn.is_object() ? optionsIn : json::object();   // {} from C++ is null
    auto failWith = [](const std::string& code, const std::string& msg) { return json{{"ok", false}, {"error_code", code}, {"error", msg}}; };
    if (svgPath.empty()) return failWith("INVALID_PARAMS", "an output path is needed");
    std::vector<std::string> ids, generators;
    {
        std::lock_guard<std::mutex> lk(mu_);
        for (const auto& i : d_->doc.instances)
            if (instanceId.empty() ? i.visible : i.instanceId == instanceId) {
                ids.push_back(i.instanceId);
                if (i.garment.garmentKind != "pattern") generators.push_back(i.instanceId);
            }
    }
    if (ids.empty()) return failWith(instanceId.empty() ? "EMPTY_OUTFIT" : "UNKNOWN_INSTANCE",
                                     instanceId.empty() ? "the outfit has no visible garment" : "no garment '" + instanceId + "'");
    // generator garments: garmentView drafts (and caches) their pattern on the current body (it takes the lock itself)
    for (const auto& id : generators) (void)garmentView(id);
    std::vector<PatternSvgPiece> pieces;
    bool approximate = false;
    std::vector<std::string> skipped;
    {
        std::lock_guard<std::mutex> lk(mu_);
        for (const auto& id : ids) {
            const doc::GarmentInstance* i = doc::findInstance(d_->doc, id);
            if (!i) continue;
            const clo3d::pat::PatternData* pd = nullptr;
            if (i->garment.garmentKind == "pattern") pd = &i->garment.pattern;
            else {
                auto it = d_->draftPatternCache.find(id);
                if (it != d_->draftPatternCache.end() && it->second.valid && !it->second.pattern.pieces.empty()) { pd = &it->second.pattern; approximate = true; }
            }
            if (!pd || pd->pieces.empty()) { skipped.push_back(i->garment.name); continue; }
            // light tint of the garment's fabric (or a paper colour)
            std::string fill = "#f4efe6";
            for (const auto& f : d_->doc.fabrics)
                if (f.id == i->fabricId) {
                    char b[16];
                    auto tint = [](float c) { return int(std::lround(255.0f * (0.8f + 0.2f * std::clamp(c, 0.0f, 1.0f)))); };
                    std::snprintf(b, sizeof b, "#%02x%02x%02x", tint(f.visual.color.x), tint(f.visual.color.y), tint(f.visual.color.z));
                    fill = b;
                }
            std::map<std::pair<uint64_t, uint64_t>, int> sewnBy;
            for (const auto& s : pd->seams) { sewnBy[{s.a.piece, s.a.edge}] = int(s.id); sewnBy[{s.b.piece, s.b.edge}] = int(s.id); }
            for (const auto& pc : pd->pieces) {
                PatternSvgPiece out;
                out.name = pc.name;
                out.garment = i->garment.name;
                out.fill = fill;
                out.hasGrain = true;
                out.grain[0] = pc.grainStart.x; out.grain[1] = pc.grainStart.y; out.grain[2] = pc.grainEnd.x; out.grain[3] = pc.grainEnd.y;
                for (size_t k = 0; k < pc.edges.size() && k < pc.vertices.size(); ++k) {
                    PatternSvgEdge e;
                    const auto& pe = pc.edges[k];
                    e.name = pe.name;
                    e.allowanceMm = pe.seamAllowanceMm;
                    e.notches = pe.notches;
                    const auto it = sewnBy.find({pc.id, pe.id});
                    e.seam = it == sewnBy.end() ? 0 : it->second;
                    const int n = pe.curved ? 24 : 1;
                    for (int t = 0; t <= n; ++t) {
                        const clo3d::Vec2 q = clo3d::pat::edgePoint(pc, k, float(t) / float(n));
                        e.pts.push_back(q.x); e.pts.push_back(q.y);
                    }
                    out.edges.push_back(std::move(e));
                }
                pieces.push_back(std::move(out));
            }
        }
    }
    if (pieces.empty()) return failWith("NO_PATTERN", "no pattern pieces could be drafted for the garment(s)");
    PatternSvgOptions opt;
    opt.sheetWidthMm = std::clamp(options.value("sheet_width_mm", 1500.0f), 300.0f, 5000.0f);
    opt.tiles = options.value("tiles", false);
    opt.title = options.value("title", std::string());
    const PatternSvgResult res = buildPatternSvg(pieces, opt);
    if (!res.ok) return failWith("EXPORT_FAILED", res.error);
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path p(svgPath);
    if (p.has_parent_path()) fs::create_directories(p.parent_path(), ec);
    auto writeFile = [](const fs::path& f, const std::string& s) {
        const fs::path tmp = f.string() + ".tmp";
        { std::ofstream o(tmp, std::ios::binary); if (!o) return false; o << s; if (!o) return false; }
        std::error_code e2;
        fs::remove(f, e2);   // MinGW: rename over an existing file fails
        fs::rename(tmp, f, e2);
        return !e2;
    };
    if (!writeFile(p, res.svg)) return failWith("WRITE_FAILED", "could not write " + svgPath);
    json out = {{"ok", true}, {"path", svgPath}, {"width_mm", res.widthMm}, {"height_mm", res.heightMm}, {"approximate", approximate},
                {"pieces", json::array()}, {"tiles", json::array()}, {"skipped", skipped}};
    for (const auto& pi : res.pieces)
        out["pieces"].push_back({{"name", pi.name}, {"width_mm", pi.w}, {"height_mm", pi.h}, {"stitch_area_m2", pi.stitchAreaM2},
                                 {"cut_area_m2", pi.cutAreaM2}, {"stitch_perimeter_m", pi.stitchPerimeterM}});
    if (opt.tiles) {
        const fs::path dir = p.parent_path() / (p.stem().string() + "_tiles");
        fs::remove_all(dir, ec);
        fs::create_directories(dir, ec);
        for (int r = 0; r < res.tileRows; ++r)
            for (int c = 0; c < res.tileCols; ++c) {
                char nm[48];
                std::snprintf(nm, sizeof nm, "tile_r%02d_c%02d.svg", r + 1, c + 1);
                if (!writeFile(dir / nm, res.tiles[size_t(r * res.tileCols + c)])) return failWith("WRITE_FAILED", "could not write tile " + std::string(nm));
                out["tiles"].push_back((dir / nm).string());
            }
        out["tile_rows"] = res.tileRows;
        out["tile_cols"] = res.tileCols;
    }
    return out;
}

json GarmentEngine::fabrics() const { std::lock_guard<std::mutex> lk(mu_); return doc::toJson(d_->doc)["fabrics"]; }
json GarmentEngine::lastReport() const { std::lock_guard<std::mutex> lk(mu_); return d_->report; }

std::vector<std::string> GarmentEngine::instanceIds() const {
    std::lock_guard<std::mutex> lk(mu_);
    std::vector<std::string> ids;
    for (const auto& i : d_->doc.instances) ids.push_back(i.instanceId);
    return ids;
}

void GarmentEngine::setBetas(const float* b10) {
    static const float kZeroReg[11] = {0};
    setBodyShape(b10, kZeroReg, {});
}

void GarmentEngine::setBodyShape(const float* b10, const float* regionMm11, const std::vector<float>& shapedRestVerts) {
    std::lock_guard<std::mutex> lk(mu_);
    bool diff = (std::memcmp(d_->betas, b10, sizeof(d_->betas)) != 0);
    if (regionMm11 && std::memcmp(d_->regionMm, regionMm11, sizeof(d_->regionMm)) != 0) diff = true;
    if (!diff) {
        if (!shapedRestVerts.empty() && d_->shapedRestVerts.empty()) d_->shapedRestVerts = shapedRestVerts;
        return;
    }
    std::memcpy(d_->betas, b10, sizeof(d_->betas));
    if (regionMm11) std::memcpy(d_->regionMm, regionMm11, sizeof(d_->regionMm));
    else std::memset(d_->regionMm, 0, sizeof(d_->regionMm));
    if (!shapedRestVerts.empty()) d_->shapedRestVerts = shapedRestVerts;
    ++d_->betasVersion;
    // the garments were fitted to the previous shape (the binding carries them meanwhile): refit once the shape settles
    bool anyVisible = false;
    for (const auto& i : d_->doc.instances) anyVisible |= i.visible;
    if (autoFit && anyVisible && d_->fittedBetasVersion != 0) { d_->pendingSince = d_->now; d_->pendingReason = "body shape changed"; }
}

bool GarmentEngine::fitStale() const {
    std::lock_guard<std::mutex> lk(mu_);
    return d_->fittedKey != d_->currentKey(version_.load()) || d_->fittedBetasVersion != d_->betasVersion;
}

std::string GarmentEngine::phase() const { std::lock_guard<std::mutex> lk(mu_); return d_->phase; }
std::string GarmentEngine::lastError() const { std::lock_guard<std::mutex> lk(mu_); return d_->error; }

json GarmentEngine::status() const {
    const int st = state_.load();
    std::lock_guard<std::mutex> lk(mu_);
    int visible = 0;
    for (const auto& i : d_->doc.instances) visible += i.visible ? 1 : 0;
    json sim = json::object();   // outfit cloth-physics switches (set_outfit_simulation)
    for (const auto& p : doc::listParameters(d_->doc))
        if (isOutfitSimulationOption(p.name)) sim[p.name] = p.currentValue;
    return {{"simulation", sim}, {"state", st == 1 ? "fitting" : st == 2 ? "ready" : "idle"}, {"phase", d_->phase}, {"progress", progress_.load()},
            {"error", d_->error}, {"revision", d_->doc.revision}, {"garments", d_->doc.instances.size()}, {"visible", visible},
            {"stale", d_->fittedKey != d_->currentKey(version_.load()) || d_->fittedBetasVersion != d_->betasVersion},
            {"auto_fit", autoFit}, {"pending_auto_fit", d_->pendingSince >= 0.0}, {"can_undo", !d_->undo.empty()}, {"can_redo", !d_->redo.empty()},
            {"version", version_.load()}};
}

void GarmentEngine::reapRetired(bool wait) {
    std::vector<std::shared_ptr<Job>> done;
    {
        std::lock_guard<std::mutex> lk(mu_);
        for (auto it = retired_.begin(); it != retired_.end();) {
            if (wait || (*it)->done.load()) { done.push_back(*it); it = retired_.erase(it); }
            else ++it;
        }
    }
    for (auto& j : done) if (j->th.joinable()) j->th.join();   // finished (or shutting down): returns at once
}

void GarmentEngine::cancelFit() {
    {
        std::lock_guard<std::mutex> lk(mu_);
        if (job_) {
            job_->cancel = true;
            retired_.push_back(job_);
            job_.reset();
            if (state_.load() == 1) { state_ = 0; d_->phase = "cancelled"; }
        }
    }
    reapRetired();
}

void GarmentEngine::tick(double nowSeconds) {
    bool start = false;
    std::string reason;
    {
        std::lock_guard<std::mutex> lk(mu_);
        d_->now = nowSeconds;
        if (d_->pendingSince >= 0.0 && nowSeconds - d_->pendingSince >= autoFitDelay) {
            start = true;
            reason = d_->pendingReason;
            d_->pendingSince = -1.0;
        }
    }
    if (start) requestFit(reason, autoFitQuality);
}

bool GarmentEngine::requestFit(const std::string& reason, const std::string& quality) {
    cancelFit();   // a newer request supersedes a running fit (live refit while editing); never waits for it
    doc::GarmentDocument docCopy;
    float b[10];
    float reg[11];
    std::vector<float> svCopy;
    uint64_t betasVersion;
    std::string key;   // of the document as edited (the preview tier's settings are not part of the user's document)
    {
        std::lock_guard<std::mutex> lk(mu_);
        docCopy = d_->doc;
        key = d_->currentKey(version_.load());
        if (quality == "preview") {   // clo3d's own interactive quality + a coarser (in-range) cloth mesh
            docCopy.simulation.quality = "interactive";
            docCopy.simulation.substeps = 4;
            docCopy.simulation.meshSpacingM = std::max(docCopy.simulation.meshSpacingM, 0.035f);
        }
        std::memcpy(b, d_->betas, sizeof(b));
        std::memcpy(reg, d_->regionMm, sizeof(reg));
        svCopy = d_->shapedRestVerts;
        betasVersion = d_->betasVersion;
        d_->pendingSince = -1.0;
        d_->error.clear();
        d_->phase = "starting";
    }
    progress_ = 0.0f;
    auto job = std::make_shared<Job>();
    {
        std::lock_guard<std::mutex> lk(mu_);
        job_ = job;
        state_ = 1;
    }
    job->th = std::thread([this, job, docCopy = std::move(docCopy), b0 = std::array<float, 10>{b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7], b[8], b[9]},
                           r0 = std::array<float, 11>{reg[0], reg[1], reg[2], reg[3], reg[4], reg[5], reg[6], reg[7], reg[8], reg[9], reg[10]},
                           sv0 = std::move(svCopy), betasVersion, reason, quality, key]() mutable {
        const auto t0 = Clock::now();
#ifdef _OPENMP
        // leave one core to the render thread: the editor keeps drawing while the cloth is fitted
        omp_set_num_threads(std::max(1, omp_get_num_procs() - 1));
#endif
        EngineFitResult res;
        res.revision = docCopy.revision;
        res.quality = quality;
        res.buildKey = key;
        std::memcpy(res.betas, b0.data(), sizeof(res.betas));
        std::memcpy(res.regionMm, r0.data(), sizeof(res.regionMm));
        struct DoneFlag { Job* j; ~DoneFlag() { j->done = true; } } doneFlag{job.get()};
        auto setPhase = [&](const std::string& p, float f) {
            if (job->cancel.load()) return false;
            std::lock_guard<std::mutex> lk(mu_);
            if (job->cancel.load()) return false;
            d_->phase = p;
            progress_ = f;
            return true;
        };
        auto finish = [&](bool ok, const std::string& code, const std::string& msg) {
            res.ok = ok;
            res.errorCode = code;
            res.error = msg;
            std::lock_guard<std::mutex> lk(mu_);
            if (job->cancel.load()) return;   // superseded: the newer job owns the state
            if (!ok) d_->error = code + ": " + msg;
            d_->phase = ok ? "done" : "failed";
            if (ok) {
                d_->fittedKey = res.buildKey;
                d_->fittedBetasVersion = betasVersion;
            }
            d_->report = res.report;
            d_->result = std::move(res);
            state_ = 2;
        };
        // never two simulations at once (memory, cores): a superseded job stops at its next cancellation point; wait for
        // it here, on this worker, so the UI thread never waits
        for (;;) {
            bool busy = false;
            {
                std::lock_guard<std::mutex> lk(mu_);
                for (const auto& j : retired_) busy |= !j->done.load();
            }
            if (!busy || job->cancel.load()) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        if (job->cancel.load()) return;
        try {
            bool anyVisible = false;
            for (const auto& i : docCopy.instances) anyVisible |= i.visible;
            if (!anyVisible) {   // nothing to fit: the result clears the displayed garments
                res.report = {{"garments", json::array()}, {"note", "no visible garments"}};
                finish(true, "", "");
                return;
            }
            bool hasComplex = false;
            bool hasSchoolUniform = false;
            int visCount = 0;
            const doc::GarmentInstance* sareeInst = nullptr;
            for (const auto& i : docCopy.instances) {
                if (!i.visible) continue;
                ++visCount;
                const std::string& k = i.garment.garmentKind;
                if (k == "school_uniform" || k == "saree_blouse" || k == "saree_nivi" || k == "saree_kandyan") hasComplex = true;
                if (k == "school_uniform") hasSchoolUniform = true;
                if (k == "saree_nivi" || k == "saree_kandyan") sareeInst = &i;
            }
            if (hasSchoolUniform) docCopy.simulation.iterations = std::max(docCopy.simulation.iterations, 12);
            if (visCount >= 2) docCopy.simulation.iterations = std::max(docCopy.simulation.iterations, 10);
            if (visCount != 1) sareeInst = nullptr;
            const std::string ck = cacheKey(res.buildKey, b0.data(), r0.data(), quality);
            const std::string cpath = (cacheDir_.empty() || hasComplex) ? std::string()
                                    : cacheDir_ + "/" + [&] { char h[24]; std::snprintf(h, sizeof h, "%016llx", (unsigned long long)fnv64(ck)); return std::string(h); }() + ".fgfc";
            if (!cpath.empty()) {
                EngineFitResult cached;
                if (readFitCache(cpath, ck, cached)) {
                    // the fitted geometry is reused; the fabric visuals may have changed since (render-only edits)
                    for (EngineGarmentPart& p : cached.parts)
                        if (const doc::GarmentInstance* inst = doc::findInstance(docCopy, p.instanceId)) instanceVisual(docCopy, *inst, p);
                    res.body = std::move(cached.body);
                    res.fitBody = std::move(cached.fitBody);
                    res.parts = std::move(cached.parts);
                    res.report = std::move(cached.report);
                    res.report["cache"] = "hit";
                    res.report["reason"] = reason;
                    if (bindHook) {
                        setPhase("bind", 0.96f);
                        const auto tBind = Clock::now();
                        bindHook(res);
                        res.report["ms"]["bind"] = msSince(tBind);
                    }
                    res.report["ms"]["total_cached"] = msSince(t0);
                    finish(true, "", "");
                    return;
                }
            }
            setPhase("body", 0.01f);
            std::string err;
            std::shared_ptr<BodyCache> bc = d_->bodyFor(b0.data(), r0.data(), sv0, err);
            if (!bc) { finish(false, "ASSETS_UNAVAILABLE", err); return; }
            const clo3d::CharacterAsset& body = bc->body;
            auto collider = std::make_shared<clo3d::DeformableBodyCollider>();
            if (!clo3d::buildBodyCollider(*collider, body, true)) { finish(false, "COLLIDER_FAILED", "body collider construction failed"); return; }
            auto sim = std::make_shared<clo3d::GarmentSimulation>();

            if (sareeInst) {
                setPhase("plan", 0.03f);
                const auto tPlan = Clock::now();
                const clo3d::outfit::FitPose aPose = clo3d::outfit::registeredFitPose(clo3d::MotionController::kAPoseClip);
                clo3d::outfit::poseColliderForOutfit(body, *collider, aPose);
                clo3d::MotionController fitCtl;
                fitCtl.initialize(body.renderMesh, body.rig);
                clo3d::outfit::holdOutfitPose(fitCtl, aPose, body);
                clo3d::GarmentMesh fitBody;
                fitCtl.deformMesh(body.renderMesh, fitBody);
                const double planMs = msSince(tPlan);

                clo3d::OutfitDefinition def;
                def.blouse = sareeInst->garment.sareeBlouseStyle;
                def.drape = (sareeInst->garment.garmentKind == "saree_kandyan")
                          ? clo3d::SareeDrapeConfiguration::kandyan()
                          : clo3d::SareeDrapeConfiguration::nivi();
                if (quality == "preview") def.drape.fabric.spacing = std::max(def.drape.fabric.spacing, 0.042f);
                def.petticoat.clearance = std::min(def.petticoat.clearance, 0.006f);
                def.petticoat.ease = std::min(def.petticoat.ease, -0.02f);
                def.design = clo3d::SareeDesign::preset(
                    static_cast<clo3d::SareePatternFamily>(std::clamp(sareeInst->garment.sareePatternFamily, 0, 4)));
                def.engine = clo3d::OutfitEngine::Layered;
                def.includePetticoat = true;
                def.includeSaree = true;

                const auto tAsm = Clock::now();
                clo3d::OutfitBuild ob = clo3d::SareeOutfit::build(
                    body.landmarks, bc->aPoseJoints, *collider, def,
                    [&](const char* ph, float f) { return setPhase(ph, 0.05f + 0.35f * f); });
                if (!ob.ok()) { finish(false, "SAREE_BUILD_FAILED", ob.error); return; }
                const double asmMs = msSince(tAsm);

                def.design.length = def.drape.fabric.length;
                def.design.width = def.drape.fabric.width;
                def.design.palluStart = std::max(0.0f, def.drape.fabric.length - def.drape.fabric.palluLength);
                def.design.tuckedTopUntil = ob.drape.tuckedTopUntil;

                if (quality == "preview") {
                    ob.garment.sim.substeps = 4;
                    ob.garment.fit.maxSteps = 260;
                }
                if (!sim->setupSewn(ob.garment.sewn, *collider, ob.garment.sim)) {
                    finish(false, "SETUP_FAILED", "saree simulation setup failed");
                    return;
                }
                const auto tFit = Clock::now();
                sim->beginFit(ob.garment.fit);
                while (sim->advanceFit(10))
                    if (!setPhase("drape + fit", 0.40f + 0.40f * sim->fitProgress())) { finish(false, "CANCELLED", "cancelled"); return; }
                const clo3d::FitReport fit = sim->finishFit();
                const double fitMs = msSince(tFit);
                if (!fit.finite) { finish(false, "FIT_NOT_FINITE", "saree fit produced a non-finite state"); return; }
                const std::vector<clo3d::Vec3> fitPos = sim->solver().positions;

                const auto tSettle = Clock::now();
                const clo3d::SkeletonPose from = aPose.pose, to = relaxedPose();
                const float T = 1.6f;
                clo3d::NamedClip clip{"settle", clo3d::ProceduralClipLibrary::bake(body.rig.restJoints, T, 30.0f, [&](float t) {
                    float u = std::clamp(t / T, 0.0f, 1.0f);
                    u = u * u * (3.0f - 2.0f * u);
                    return clo3d::blendPoses(from, to, u);
                }, false), false};
                clo3d::MotionController settleCtl;
                settleCtl.initialize(body.renderMesh, body.rig);
                settleCtl.holdClipPose(settleCtl.addClip(clip));
                clo3d::GarmentMesh posed;
                const float dt = 1.0f / 60.0f;
                const int frames = (quality == "preview") ? 130 : 180;
                bool finite = true;
                for (int f = 0; f < frames; ++f) {
                    settleCtl.seek(std::min(float(f + 1) * dt, T));
                    settleCtl.deformMesh(body.renderMesh, posed);
                    collider->update(posed.vertices);
                    finite = sim->step(dt, false).finite && finite;
                    if (!setPhase("settle", 0.80f + 0.15f * float(f + 1) / float(frames))) { finish(false, "CANCELLED", "cancelled"); return; }
                }
                if (!finite) { finish(false, "SETTLE_NOT_FINITE", "saree settling produced a non-finite state"); return; }
                const clo3d::PenetrationStats pen = collider->measure(sim->solver().positions, 0.0f, &sim->solver().invMass);
                const double settleMs = msSince(tSettle);

                const auto& P = sim->solver().positions;
                const clo3d::SewnGarment& sewn = ob.garment.sewn;
                res.body.resize(posed.vertices.size() * 3);
                for (size_t v = 0; v < posed.vertices.size(); ++v) {
                    res.body[v * 3] = posed.vertices[v].x; res.body[v * 3 + 1] = posed.vertices[v].y; res.body[v * 3 + 2] = posed.vertices[v].z;
                }
                res.fitBody.resize(fitBody.vertices.size() * 3);
                for (size_t v = 0; v < fitBody.vertices.size(); ++v) {
                    res.fitBody[v * 3] = fitBody.vertices[v].x; res.fitBody[v * 3 + 1] = fitBody.vertices[v].y; res.fitBody[v * 3 + 2] = fitBody.vertices[v].z;
                }
                auto emitSareeSubPart = [&](const std::string& pName, size_t v0, size_t v1, int layerVal,
                                            clo3d::FabricPresetId fid, const clo3d::Vec3& col, bool isDrape,
                                            const clo3d::GarmentDetails* det) {
                    EngineGarmentPart gp;
                    gp.instanceId = sareeInst->instanceId;
                    gp.name = pName;
                    gp.kind = sareeInst->garment.garmentKind;
                    gp.layer = layerVal;
                    gp.dynamic = true;
                    gp.simVertexBegin = v0;
                    gp.simVertexEnd = v1;
                    const clo3d::FabricPreset& fp = clo3d::FabricPresets::get(fid);
                    gp.color[0] = col.x; gp.color[1] = col.y; gp.color[2] = col.z;
                    gp.roughness = isDrape ? 0.48f : fp.roughness;
                    gp.sheen = isDrape ? 0.65f : fp.sheen;
                    gp.weave = isDrape ? 3 : static_cast<int>(fp.weave);
                    gp.weaveScaleMm = fp.weaveScaleMm;
                    gp.weaveStrength = isDrape ? 0.28f : fp.weaveStrength;
                    gp.density = fp.density;
                    gp.stretchStiffness = fp.stretchStiffness;
                    gp.bendingStiffness = fp.bendingStiffness;
                    gp.friction = fp.friction;
                    gp.foldShading = isDrape ? 0.85f : 0.60f;
                    if (isDrape) {
                        gp.saree.enabled = true;
                        gp.saree.family = static_cast<int>(def.design.family);
                        gp.saree.bodyColor[0] = def.design.bodyColor.x; gp.saree.bodyColor[1] = def.design.bodyColor.y; gp.saree.bodyColor[2] = def.design.bodyColor.z;
                        gp.saree.secondaryColor[0] = def.design.secondaryColor.x; gp.saree.secondaryColor[1] = def.design.secondaryColor.y; gp.saree.secondaryColor[2] = def.design.secondaryColor.z;
                        gp.saree.borderColor[0] = def.design.borderColor.x; gp.saree.borderColor[1] = def.design.borderColor.y; gp.saree.borderColor[2] = def.design.borderColor.z;
                        gp.saree.palluColor[0] = def.design.palluColor.x; gp.saree.palluColor[1] = def.design.palluColor.y; gp.saree.palluColor[2] = def.design.palluColor.z;
                        gp.saree.zariColor[0] = def.design.zariColor.x; gp.saree.zariColor[1] = def.design.zariColor.y; gp.saree.zariColor[2] = def.design.zariColor.z;
                        gp.saree.layout[0] = def.design.length; gp.saree.layout[1] = def.design.width; gp.saree.layout[2] = def.design.palluStart; gp.saree.layout[3] = def.design.tuckedTopUntil;
                        gp.saree.widths[0] = def.design.borderWidth; gp.saree.widths[1] = def.design.innerBorderWidth; gp.saree.widths[2] = def.design.innerBorderGap; gp.saree.widths[3] = def.design.palluEndBorder;
                        gp.saree.motif[0] = def.design.motifScale; gp.saree.motif[1] = def.design.motifSpacing; gp.saree.motif[2] = def.design.zari; gp.saree.motif[3] = float(def.design.seed);
                        gp.saree.options[0] = float(int(def.design.pallu)); gp.saree.options[1] = float(int(def.design.symmetry));
                        gp.saree.options[2] = def.design.showBorders ? 1.0f : 0.0f; gp.saree.options[3] = def.design.showMotifs ? 1.0f : 0.0f;
                    }
                    gp.pos.reserve((v1 - v0) * 3);
                    for (size_t v = v0; v < v1; ++v) {
                        gp.pos.insert(gp.pos.end(), {P[v].x, P[v].y, P[v].z});
                        gp.fitPos.insert(gp.fitPos.end(), {fitPos[v].x, fitPos[v].y, fitPos[v].z});
                        gp.uv.insert(gp.uv.end(), {sewn.flatMesh.vertices[v].x, sewn.flatMesh.vertices[v].y});
                        gp.panel.push_back(v < sewn.vertexPanel.size() ? int(sewn.vertexPanel[v]) : 0);
                    }
                    for (size_t t = 0; t + 2 < sewn.flatMesh.indices.size(); t += 3) {
                        const uint32_t ia = sewn.flatMesh.indices[t], ib = sewn.flatMesh.indices[t + 1], ic = sewn.flatMesh.indices[t + 2];
                        if (ia >= v0 && ia < v1 && ib >= v0 && ib < v1 && ic >= v0 && ic < v1) {
                            gp.idx.push_back(ia - uint32_t(v0));
                            gp.idx.push_back(ib - uint32_t(v0));
                            gp.idx.push_back(ic - uint32_t(v0));
                        }
                    }
                    for (const auto& pn : ob.garment.pattern.panels) gp.panelNames.push_back(pn.name);
                    populatePartDetailsAndStrain(gp, sewn, det, v0, v1, v0, P);
                    gp.metrics["particles"] = v1 - v0;
                    gp.metrics["triangles"] = gp.idx.size() / 3;
                    return gp;
                };
                json garmentsJ = json::array();
                if (ob.blouseVertices > 0) {
                    auto gp = emitSareeSubPart("Saree Blouse", 0, ob.blouseVertices, 0,
                                               def.blouseFabric, def.design.borderColor * 0.9f, false, &ob.garment.details);
                    garmentsJ.push_back({{"instance", gp.instanceId}, {"name", gp.name}, {"kind", gp.kind}, {"layer", gp.layer}, {"metrics", gp.metrics}});
                    res.parts.push_back(std::move(gp));
                }
                if (ob.petticoatVertices > 0) {
                    auto gp = emitSareeSubPart("Petticoat", ob.blouseVertices, ob.sareeBase(), 1,
                                               def.petticoat.fabric, def.design.bodyColor * 0.80f, false, nullptr);
                    garmentsJ.push_back({{"instance", gp.instanceId}, {"name", gp.name}, {"kind", gp.kind}, {"layer", gp.layer}, {"metrics", gp.metrics}});
                    res.parts.push_back(std::move(gp));
                }
                if (ob.sareeVertices > 0) {
                    auto gp = emitSareeSubPart(sareeInst->garment.name, ob.sareeBase(), ob.sareeBase() + ob.sareeVertices, 2,
                                               def.fabric, def.design.bodyColor, true, nullptr);
                    garmentsJ.push_back({{"instance", gp.instanceId}, {"name", gp.name}, {"kind", gp.kind}, {"layer", gp.layer}, {"metrics", gp.metrics}});
                    res.parts.push_back(std::move(gp));
                }
                res.liveCollider = collider;
                res.liveSim = sim;
                res.report = {{"garments", garmentsJ},
                              {"fit", {{"converged", fit.converged}, {"steps", fit.steps}, {"max_speed", fit.maxSpeed},
                                       {"seam_gap_max_mm", fit.maxSeamGap * 1000.0f}, {"seam_gap_mean_mm", fit.meanSeamGap * 1000.0f},
                                       {"stretch_p95", fit.strain.p95}, {"stretch_max", fit.strain.max},
                                       {"penetrating", fit.penetration.penetrating}, {"particles", fit.penetration.particles}}},
                              {"settled", {{"frames", frames}, {"penetrating", pen.penetrating}, {"seam_gap_max_mm", sim->maxSeamGap() * 1000.0f}}},
                              {"fit_pose", aPose.name}, {"ms", {{"plan", planMs}, {"inner_stages", asmMs}, {"fit", fitMs}, {"settle", settleMs}}},
                              {"reason", reason}, {"revision", res.revision}, {"quality", quality},
                              {"solver", {{"substeps", ob.garment.sim.substeps}, {"iterations", ob.garment.sim.iterations},
                                          {"mesh_spacing_m", def.drape.fabric.spacing}}},
                              {"materials_note", "physical fabric presets are ESTIMATED (not laboratory calibrated)"},
                              {"cache", "miss"}};
                if (bindHook) {
                    setPhase("bind", 0.96f);
                    const auto tBind = Clock::now();
                    bindHook(res);
                    res.report["ms"]["bind"] = msSince(tBind);
                }
                res.report["ms"]["total"] = msSince(t0);
                finish(true, "", "");
                return;
            }

            setPhase("plan", 0.03f);
            const auto tPlan = Clock::now();
            clo3d::outfit::Plan plan = clo3d::outfit::plan(docCopy, body.landmarks, bc->aPoseJoints, &body);
            if (!plan.ok) { finish(false, plan.errorCode, plan.errorMessage); return; }
            const double planMs = msSince(tPlan);
            clo3d::outfit::poseColliderForOutfit(body, *collider, plan.pose);
            clo3d::MotionController fitCtl;
            fitCtl.initialize(body.renderMesh, body.rig);
            clo3d::outfit::holdOutfitPose(fitCtl, plan.pose, body);
            clo3d::GarmentMesh fitBody;
            fitCtl.deformMesh(body.renderMesh, fitBody);
            const size_t nParts = plan.parts.size();
            const auto tAsm = Clock::now();
            clo3d::outfit::Result built = clo3d::outfit::assemble(std::move(plan), *collider, [&](const char* ph, float f) {
                return setPhase(std::string("inner ") + ph, 0.05f + 0.35f * f / float(std::max<size_t>(nParts, 1)));
            });
            if (!built.ok) { finish(false, built.errorCode, built.errorMessage); return; }
            if (hasSchoolUniform) {
                built.garment.sim.thickness = std::max(built.garment.sim.thickness, 0.0055f);
                built.garment.sim.iterations = std::max(built.garment.sim.iterations, 12);
            }
            const double asmMs = msSince(tAsm);
            // final fit of the whole (outermost) stage
            if (!sim->setupSewn(built.garment.sewn, *collider, built.garment.sim)) { finish(false, "SETUP_FAILED", "simulation setup failed"); return; }
            const auto tFit = Clock::now();
            sim->beginFit(built.garment.fit);
            while (sim->advanceFit(10))
                if (!setPhase("sew + fit", 0.40f + 0.40f * sim->fitProgress())) { finish(false, "CANCELLED", "cancelled"); return; }
            const clo3d::FitReport fit = sim->finishFit();
            const double fitMs = msSince(tFit);
            if (!fit.finite) { finish(false, "FIT_NOT_FINITE", "the fit produced a non-finite state"); return; }
            const auto metrics = clo3d::outfit::measure(built, *sim, *collider);
            const std::vector<clo3d::Vec3> fitPos = sim->solver().positions;
            // settle into the creator's display pose: the collider is animated from the fit pose while the cloth steps
            const auto tSettle = Clock::now();
            const clo3d::SkeletonPose from = built.pose.pose, to = relaxedPose();
            const float T = 2.0f;
            clo3d::NamedClip clip{"settle", clo3d::ProceduralClipLibrary::bake(body.rig.restJoints, T, 30.0f, [&](float t) {
                float u = std::clamp(t / 1.6f, 0.0f, 1.0f);
                u = u * u * (3.0f - 2.0f * u);
                return clo3d::blendPoses(from, to, u);
            }, false), false};
            clo3d::MotionController settleCtl;
            settleCtl.initialize(body.renderMesh, body.rig);
            settleCtl.holdClipPose(settleCtl.addClip(clip));
            clo3d::GarmentMesh posed;
            const float dt = 1.0f / 60.0f;
            const int frames = int(3.0f / dt);
            bool finite = true;
            for (int f = 0; f < frames; ++f) {
                settleCtl.seek(std::min(float(f + 1) * dt, T));
                settleCtl.deformMesh(body.renderMesh, posed);
                collider->update(posed.vertices);
                finite = sim->step(dt, false).finite && finite;
                if (!setPhase("settle", 0.80f + 0.15f * float(f + 1) / float(frames))) { finish(false, "CANCELLED", "cancelled"); return; }
            }
            if (!finite) { finish(false, "SETTLE_NOT_FINITE", "settling produced a non-finite state"); return; }
            const clo3d::PenetrationStats pen = collider->measure(sim->solver().positions, 0.0f, &sim->solver().invMass);
            const double settleMs = msSince(tSettle);
            const auto& P = sim->solver().positions;
            const clo3d::SewnGarment& sewn = built.garment.sewn;
            res.body.resize(posed.vertices.size() * 3);
            for (size_t v = 0; v < posed.vertices.size(); ++v) { res.body[v * 3] = posed.vertices[v].x; res.body[v * 3 + 1] = posed.vertices[v].y; res.body[v * 3 + 2] = posed.vertices[v].z; }
            res.fitBody.resize(fitBody.vertices.size() * 3);
            for (size_t v = 0; v < fitBody.vertices.size(); ++v) { res.fitBody[v * 3] = fitBody.vertices[v].x; res.fitBody[v * 3 + 1] = fitBody.vertices[v].y; res.fitBody[v * 3 + 2] = fitBody.vertices[v].z; }
            // a tucked hem lies flat against the body wherever a waistband covers it
            std::vector<clo3d::Vec3> shown = P, shownFit = fitPos;
            std::vector<uint8_t> covered(P.size(), 0);
            for (const auto& tee : built.parts)
                for (const auto& band : built.parts)
                    if (tee.tucked && band.waistband) {
                        tuckUnder(shown, tee, band, posed, &covered);
                        tuckUnder(shownFit, tee, band, fitBody);
                    }
            json garmentsJ = json::array();
            for (const auto& part : built.parts) {
                const doc::GarmentInstance* inst = doc::findInstance(docCopy, part.instanceId);
                const size_t tieLocal = (part.kind == "school_uniform")
                    ? clo3d::SchoolUniformGarments::tieVertexBegin(part.garment.sewn)
                    : (part.vertexEnd - part.vertexBegin);
                const bool splitTie = (part.kind == "school_uniform" && tieLocal < (part.vertexEnd - part.vertexBegin));
                const int subCount = splitTie ? 2 : 1;
                for (int sub = 0; sub < subCount; ++sub) {
                    EngineGarmentPart gp;
                    gp.instanceId = part.instanceId;
                    gp.kind = part.kind;
                    gp.dynamic = isLoose(part.kind);
                    if (inst) instanceVisual(docCopy, *inst, gp);
                    size_t v0 = part.vertexBegin, v1 = part.vertexEnd;
                    size_t psV0 = 0, psV1 = part.vertexEnd - part.vertexBegin;
                    const clo3d::GarmentDetails* det = &part.garment.details;
                    if (part.kind == "school_uniform") {
                        const clo3d::SchoolUniformRenderStyle rs;
                        if (sub == 0) {
                            gp.name = splitTie ? (part.name + " (Frock)") : part.name;
                            gp.layer = part.layer;
                            v1 = part.vertexBegin + tieLocal;
                            psV1 = tieLocal;
                            if (!inst || inst->fabricId.empty()) {
                                gp.color[0] = rs.frockColor.x; gp.color[1] = rs.frockColor.y; gp.color[2] = rs.frockColor.z;
                                gp.roughness = rs.frockRoughness;
                                gp.weave = 3; gp.weaveScaleMm = rs.weaveScaleMm; gp.weaveStrength = rs.weaveStrength;
                            }
                            gp.foldShading = 1.0f;
                        } else {
                            gp.name = part.name + " (Tie)";
                            gp.layer = part.layer + 1;
                            v0 = part.vertexBegin + tieLocal;
                            psV0 = tieLocal;
                            det = nullptr;
                            gp.color[0] = rs.tieColor.x; gp.color[1] = rs.tieColor.y; gp.color[2] = rs.tieColor.z;
                            gp.clothPattern = rs.tiePattern;
                            gp.patternColor[0] = rs.tieStripeColor.x; gp.patternColor[1] = rs.tieStripeColor.y; gp.patternColor[2] = rs.tieStripeColor.z;
                            gp.patternScaleCm = rs.tieStripePeriod * 100.0f;
                            gp.patternAngleDeg = 45.0f;
                            gp.roughness = rs.tieRoughness;
                            gp.foldShading = 0.25f;
                        }
                    } else {
                        gp.name = part.name;
                        gp.layer = part.layer;
                        // worn inside the bottoms, whatever its place in the list: the display keeps higher layers outside lower ones
                        if (part.tucked) for (const auto& q : built.parts) if (q.waistband) gp.layer = std::min(gp.layer, q.layer - 1);
                    }
                    gp.simVertexBegin = v0;
                    gp.simVertexEnd = v1;
                    gp.pos.reserve((v1 - v0) * 3);
                    for (size_t v = v0; v < v1; ++v) {
                        gp.pos.insert(gp.pos.end(), {shown[v].x, shown[v].y, shown[v].z});
                        gp.fitPos.insert(gp.fitPos.end(), {shownFit[v].x, shownFit[v].y, shownFit[v].z});
                        gp.uv.insert(gp.uv.end(), {sewn.flatMesh.vertices[v].x, sewn.flatMesh.vertices[v].y});
                        gp.panel.push_back(v < sewn.vertexPanel.size() ? int(sewn.vertexPanel[v]) - int(part.panelBegin) : 0);
                    }
                    for (size_t t = part.triangleBegin; t < part.triangleEnd; ++t) {
                        const uint32_t ia = sewn.flatMesh.indices[t * 3], ib = sewn.flatMesh.indices[t * 3 + 1], ic = sewn.flatMesh.indices[t * 3 + 2];
                        if (covered[ia] && covered[ib] && covered[ic]) continue;   // never seen, and the moving cloth would show through the band
                        if (ia >= v0 && ia < v1 && ib >= v0 && ib < v1 && ic >= v0 && ic < v1) {
                            gp.idx.push_back(ia - uint32_t(v0));
                            gp.idx.push_back(ib - uint32_t(v0));
                            gp.idx.push_back(ic - uint32_t(v0));
                        }
                    }
                    gp.panelNames = part.panelNames;
                    populatePartDetailsAndStrain(gp, part.garment.sewn, det, psV0, psV1, v0, P);
                    if (sub == 0) {
                        for (const auto& m : metrics)
                            if (m.instanceId == part.instanceId) {
                                gp.metrics = {{"stretch_p95", m.stretchP95}, {"stretch_max", m.stretchMax}, {"seam_gap_max_mm", m.maxSeamGap * 1000.0f},
                                              {"body_penetrating", m.bodyPenetrating}, {"body_max_depth_mm", m.bodyMaxDepth * 1000.0f},
                                              {"behind_inner_layer", m.behindInnerLayer}};
                            }
                    }
                    gp.metrics["particles"] = v1 - v0;
                    gp.metrics["triangles"] = gp.idx.size() / 3;
                    gp.metrics["panels"] = part.panelNames;
                    garmentsJ.push_back({{"instance", gp.instanceId}, {"name", gp.name}, {"kind", gp.kind}, {"layer", gp.layer}, {"metrics", gp.metrics}});
                    res.parts.push_back(std::move(gp));
                }
            }
            res.liveCollider = collider;
            res.liveSim = sim;
            res.report = {{"garments", garmentsJ},
                          {"fit", {{"converged", fit.converged}, {"steps", fit.steps}, {"max_speed", fit.maxSpeed}, {"seam_gap_max_mm", fit.maxSeamGap * 1000.0f},
                                   {"seam_gap_mean_mm", fit.meanSeamGap * 1000.0f}, {"stretch_p95", fit.strain.p95}, {"stretch_max", fit.strain.max},
                                   {"penetrating", fit.penetration.penetrating}, {"particles", fit.penetration.particles}}},
                          {"settled", {{"frames", frames}, {"penetrating", pen.penetrating}, {"seam_gap_max_mm", sim->maxSeamGap() * 1000.0f}}},
                          {"fit_pose", built.pose.name}, {"notes", built.notes}, {"warnings", built.warnings},
                          {"body", {{"betas", std::vector<float>(b0.begin(), b0.end())}, {"source", "creator SMPL shape"}}},
                          {"ms", {{"plan", planMs}, {"inner_stages", asmMs}, {"fit", fitMs}, {"settle", settleMs}}},
                          {"reason", reason}, {"revision", res.revision}, {"quality", quality},
                          {"solver", {{"substeps", docCopy.simulation.substeps}, {"iterations", docCopy.simulation.iterations},
                                      {"mesh_spacing_m", docCopy.simulation.meshSpacingM}}},
                          {"materials_note", "physical fabric presets are ESTIMATED (not laboratory calibrated)"}};
            res.report["cache"] = "miss";
            if (!cpath.empty()) {
                std::error_code ec;
                std::filesystem::create_directories(cacheDir_, ec);
                writeFitCache(cpath, ck, res);
            }
            if (bindHook) {
                setPhase("bind", 0.96f);
                const auto tBind = Clock::now();
                bindHook(res);
                res.report["ms"]["bind"] = msSince(tBind);
            }
            res.report["ms"]["total"] = msSince(t0);
            finish(true, "", "");
        } catch (const std::exception& e) {
            finish(false, "ENGINE_EXCEPTION", e.what());
        }
    });
    return true;
}

bool GarmentEngine::poll(EngineFitResult& out) {
    reapRetired();
    if (state_.load() != 2) return false;
    std::lock_guard<std::mutex> lk(mu_);
    if (state_.load() != 2) return false;
    out = std::move(d_->result);
    d_->result = EngineFitResult{};
    state_ = 0;
    if (job_) { retired_.push_back(job_); job_.reset(); }   // its thread is returning; joined by a later reap
    return true;
}

void GarmentEngine::applyVisuals(std::vector<BodyGarment>& shown) const {
    std::lock_guard<std::mutex> lk(mu_);
    for (BodyGarment& g : shown) {
        if (g.engineInstance.empty() || g.saree.enabled || g.name.find("(Tie)") != std::string::npos) continue;
        const doc::GarmentInstance* inst = doc::findInstance(d_->doc, g.engineInstance);
        if (!inst) continue;
        if (g.engineKind == "school_uniform" && inst->fabricId.empty()) continue;
        EngineGarmentPart p;
        instanceVisual(d_->doc, *inst, p);
        g.color = g.presetColor = glm::vec3(p.color[0], p.color[1], p.color[2]);
        g.roughness = p.roughness;
        g.sheen = p.sheen;
        g.weave = p.weave;
        g.weaveScaleMm = p.weaveScaleMm;
        g.weaveStrength = p.weaveStrength;
        g.density = p.density;
        g.stretchStiffness = p.stretchStiffness;
        g.bendingStiffness = p.bendingStiffness;
        g.friction = p.friction;
        if (!g.saree.enabled && g.engineKind != "school_uniform") g.name = inst->garment.name;
        g.layer = inst->layer;
    }
}


bool GarmentEngine::avatarSilhouette(float cell, std::vector<uint8_t>& mask, int& w, int& h, float& x0, float& y0) {
    std::string err;
    float b[10], reg[11];
    std::vector<float> sv;
    {
        std::lock_guard<std::mutex> lk(mu_);
        std::memcpy(b, d_->betas, sizeof(b));
        std::memcpy(reg, d_->regionMm, sizeof(reg));
        sv = d_->shapedRestVerts;
    }
    const auto bc = d_->bodyFor(b, reg, sv, err);
    if (!bc || cell <= 0.0f) return false;
    const auto& m = bc->body.renderMesh;
    if (m.vertices.empty() || m.indices.size() < 3) return false;
    float minx = 1e9f, miny = 1e9f, maxx = -1e9f, maxy = -1e9f;
    for (const auto& v : m.vertices) { minx = std::min(minx, v.x); maxx = std::max(maxx, v.x); miny = std::min(miny, v.y); maxy = std::max(maxy, v.y); }
    x0 = minx - 2 * cell; y0 = miny - 2 * cell;
    w = int(std::ceil((maxx - minx) / cell)) + 4;
    h = int(std::ceil((maxy - miny) / cell)) + 4;
    mask.assign(size_t(w) * h, 0);
    auto tx = [&](float x) { return (x - x0) / cell; };
    auto ty = [&](float y) { return float(h) - (y - y0) / cell; };   // row 0 = top
    for (size_t i = 0; i + 2 < m.indices.size(); i += 3) {
        const auto& A = m.vertices[m.indices[i]];
        const auto& B = m.vertices[m.indices[i + 1]];
        const auto& C = m.vertices[m.indices[i + 2]];
        const float ax = tx(A.x), ay = ty(A.y), bx = tx(B.x), by = ty(B.y), cx = tx(C.x), cy = ty(C.y);
        const float area = (bx - ax) * (cy - ay) - (cx - ax) * (by - ay);
        if (std::abs(area) < 1e-9f) continue;
        const int xa = std::max(0, int(std::floor(std::min({ax, bx, cx})))), xb = std::min(w - 1, int(std::ceil(std::max({ax, bx, cx}))));
        const int ya = std::max(0, int(std::floor(std::min({ay, by, cy})))), yb = std::min(h - 1, int(std::ceil(std::max({ay, by, cy}))));
        for (int y = ya; y <= yb; ++y)
            for (int x = xa; x <= xb; ++x) {
                const float px = x + 0.5f, py = y + 0.5f;
                const float w0 = ((bx - px) * (cy - py) - (cx - px) * (by - py)) / area;
                const float w1 = ((cx - px) * (ay - py) - (ax - px) * (cy - py)) / area;
                if (w0 >= 0 && w1 >= 0 && w0 + w1 <= 1) mask[size_t(y) * w + x] = 255;
            }
    }
    return true;
}
}  // namespace fb
