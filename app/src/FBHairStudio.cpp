#include "FBHairStudio.hpp"
#include "HairPhysics.hpp"
#include <cstring>
#include "cc/perf/CpuProfiler.hpp"

#include "imgui.h"

#include <glm/gtc/matrix_transform.hpp>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>

namespace fs = std::filesystem;

namespace fb {

bool FBHairStudio::init(const std::string& registryPath, const std::string& headObjPath, const std::string& shaderDir,
                        const std::string& cacheDir, std::string& err, bool allowResearchAssets) {
    cacheDir_ = cacheDir;
    startWorker();
    if (!renderer_.init(shaderDir, err)) return false;
    registry_.clear();
    blocked_.clear();
    try {
        std::ifstream f(registryPath);
        if (!f) { err = "subject registry missing: " + registryPath; return false; }
        auto j = nlohmann::json::parse(f);
        for (const auto& s : j.at("subjects")) {
            FBSubject sub;
            sub.id = s.at("id").get<std::string>();
            sub.identity = s.value("identity", sub.id);
            sub.variant = s.value("variant", "default");
            sub.label = s.value("label", sub.id);
            sub.headPath = s.value("head", "");
            sub.rigPath = s.value("rig", "");
            sub.headHash = std::stoull(s.value("head_hash", std::string("0")), nullptr, 16);
            sub.photos = s.value("photos", "");
            sub.defaultStyle = s.value("default_style", "long_curly");
            sub.skinOverride = s.value("skin_override", "");
            sub.skinRestored = s.value("skin_restored", false);
            if (s.contains("ear_tone_scale") && s["ear_tone_scale"].is_array() && s["ear_tone_scale"].size() == 3) {
                sub.earToneScale = glm::vec3(s["ear_tone_scale"][0].get<float>(),
                                             s["ear_tone_scale"][1].get<float>(),
                                             s["ear_tone_scale"][2].get<float>());
            }
            sub.licence = s.value("licence", "");
            sub.licenseTier = s.value("license_tier", "UNKNOWN");
            sub.commercialCleared = s.value("commercial_cleared", false);
            sub.pigment = s.value("pigment", nlohmann::json::object());
            registry_.push_back(sub);
        }
        if (j.contains("blocked_meshes")) {
            for (const auto& b : j["blocked_meshes"]) {
                FBBlockedMesh bm;
                bm.headHash = std::stoull(b.value("head_hash", std::string("0")), nullptr, 16);
                bm.knownPath = b.value("known_path", "");
                bm.licenseTier = b.value("license_tier", "BLOCKED");
                bm.reason = b.value("reason", "Mesh is blocklisted by provenance/licensing policy.");
                blocked_.push_back(bm);
            }
        }
    } catch (const std::exception& e) {
        err = std::string("subject registry parse error: ") + e.what();
        return false;
    }
    return loadSubjectHead(headObjPath, err, allowResearchAssets);
}

bool FBHairStudio::loadSubjectHead(const std::string& headObjPath, std::string& err, bool allowResearchAssets) {
    if (pending_.valid()) pending_.wait();
    joinSim();

    fbh::HeadModel tmpHead;
    if (!tmpHead.load(headObjPath, cacheDir_ + "/sdf", err)) return false;

    for (const auto& bm : blocked_) {
        if (bm.headHash == tmpHead.meshHash && !allowResearchAssets) {
            char hb[32];
            std::snprintf(hb, sizeof(hb), "%016llx", (unsigned long long)tmpHead.meshHash);
            err = "BLOCKED MESH (hash=" + std::string(hb) + ", tier=" + bm.licenseTier + "): " + bm.reason;
            return false;
        }
    }

    FBSubject matched;
    for (const auto& s : registry_) {
        if (s.headHash == tmpHead.meshHash) { matched = s; break; }
    }
    if (matched.id.empty()) {
        char hb[32];
        std::snprintf(hb, sizeof(hb), "%016llx", (unsigned long long)tmpHead.meshHash);
        matched.id = std::string("unregistered-") + hb;
        matched.identity = "unregistered";
        matched.variant = "custom_mesh";
        {   // a readable name in the status bar (was "Custom / Unregistered Head (<hash>)")
            const std::filesystem::path hp(headObjPath);
            const std::string dir = hp.parent_path().filename().string();
            const bool photo = std::filesystem::exists(hp.parent_path() / "character_meta.json");
            matched.label = std::string(photo ? "Photo Character" : "Custom Head") + (dir.empty() ? "" : " \xc2\xb7 " + dir);
        }
        matched.headPath = headObjPath;
        matched.headHash = tmpHead.meshHash;
        matched.defaultStyle = "long_straight_layered";
        matched.skinOverride = "";
        matched.earToneScale = glm::vec3(1.0f);
        matched.licence = "unknown (external/custom mesh; neutral pigment, zero subject overrides)";
        matched.licenseTier = "UNREGISTERED_CUSTOM_HEAD";
        matched.commercialCleared = false;
        status = "Head is not in the subject registry: neutral pigment, zero subject skin/hair overrides.";
        std::cerr << "[fbhair] " << status << " hash=" << hb << "\n";
    }

    head_ = std::move(tmpHead);
    subject_ = matched;
    surfaceDirty_ = true;
    renderer_.uploadHeadSDF(head_);
    headSdfUploaded_ = true;
    applyPreset(subject_.defaultStyle);
    return true;
}

void FBHairStudio::updateDeformedHead(const std::vector<glm::vec3>& verts, const std::vector<std::array<int, 3>>& faces,
                                      const std::vector<int>& regions) {
    if (verts.empty() || faces.empty()) return;
    if (pending_.valid()) pending_.wait();
    joinSim();
    pollVolumeJob(true);
    uint64_t canonicalHash = head_.meshHash;
    std::string canonicalSource = head_.sourcePath;
    head_.loadFromBuffers(verts, faces, regions, "");
    head_.meshHash = canonicalHash;
    head_.sourcePath = canonicalSource;
    surfaceDirty_ = true;
    renderer_.uploadHeadSDF(head_);
    headSdfUploaded_ = true;
    if (renderer_.loaded()) {
        // an expression or a slider changes the head on every frame of an animation: hair in motion keeps moving
        if (physicsOn && sim_.positions().size() == groom_.guideRest.size()) {
            sim_.setHead(&head_);
            sim_.headDeformed = true;
            wakeHair();
            return;
        }
        sim_.init(groom_, &head_);
        torsoReach_ = sim_.reachesTorso();
        previewing_ = false;
        sim_.headDeformed = true;
        sim_.reset(headM_);
        renderer_.updateGuides(sim_.positions(), sim_.outFrames(), sim_.outContact());
        volumeDirty_ = true;
    }
}

void FBHairStudio::destroy() {
    if (pending_.valid()) pending_.wait();
    joinSim();
    pollVolumeJob(true);
    stopWorker();
    renderer_.destroy();
}

void FBHairStudio::applySubjectPigment(fbh::StyleSpec& s) const {
    const auto& p = subject_.pigment;
    auto get = [&](const char* k, float& v) { if (p.contains(k)) v = p.at(k).get<float>(); };
    get("eumelanin", s.eumelanin);
    get("pheomelanin", s.pheomelanin);
    get("pigmentVariation", s.pigmentVariation);
    get("highlightFraction", s.highlightFraction);
    get("highlightEumelanin", s.highlightEumelanin);
    get("highlightPheomelanin", s.highlightPheomelanin);
    get("tipLighten", s.tipLighten);
}

bool FBHairStudio::applyPreset(const std::string& name) {
    for (const auto& p : fbh::builtinPresets()) {
        if (p.name == name) { spec = p; applySubjectPigment(spec); manualMode_ = false; return true; }
    }
    return false;
}

bool FBHairStudio::applyPresetOrFile(const std::string& nameOrPath) {
    if (applyPreset(nameOrPath)) return true;
    if (!fs::exists(nameOrPath)) return false;
    try {
        std::ifstream f(nameOrPath);
        setSpec(nlohmann::json::parse(f).get<fbh::StyleSpec>());
        return true;
    } catch (...) { return false; }
}

void FBHairStudio::requestRegenerate() {
    // a request while a groom is still generating is queued and runs when it lands, with the spec as it is then.
    // Before, it was dropped: a style picked during generation never appeared (found by the 13-style GUI catalog test).
    if (pending_.valid()) { regenQueued_ = true; status = "Queued " + (manualMode_ ? "groom " + manualDoc.name : spec.name) + " ..."; return; }
    if (manualMode_) {
        if (!groomSurface()) { status = "Cannot generate: no head surface"; return; }
        std::shared_ptr<fbh::GroomSurface> surf = surface_;   // keeps the surface alive for the job
        auto doc = std::make_shared<fbh::ManualGroomDoc>(manualDoc);
        const float lodFrac = renderer_.lodPointFraction;
        const uint64_t gen = ++generation_;
        status = "Generating groom " + doc->name + " ...";
        pending_ = std::async(std::launch::async, [surf, doc, lodFrac, gen]() {
            GenResult r;
            r.manual = std::make_shared<fbh::ManualBuildResult>(fbh::buildManualGroom(*surf, *doc));
            r.groom = std::move(r.manual->groom);
            r.prep = FBHairRenderer::prepare(r.groom, lodFrac);   // GL-free renderer arrays, off the render thread
            r.generation = gen;
            return r;
        });
        return;
    }
    auto issues = fbh::validate(spec);
    for (const auto& is : issues) if (is.fatal) { status = "Cannot generate: " + is.message; return; }
    fbh::StyleSpec s = spec;
    fbh::GroomSettings gs = settings;
    const fbh::HeadModel* h = &head_;
    const float lodFrac = renderer_.lodPointFraction;
    const uint64_t gen = ++generation_;
    status = "Generating " + s.name + " ...";
    pending_ = std::async(std::launch::async, [h, s, gs, lodFrac, gen]() {
        GenResult r;
        r.groom = fbh::generateSettledGroom(*h, s, gs);
        r.prep = FBHairRenderer::prepare(r.groom, lodFrac);   // GL-free renderer arrays, off the render thread
        r.generation = gen;
        return r;
    });
}

bool FBHairStudio::regenerateBlocking() {
    if (manualMode_) {
        if (!groomSurface()) { status = "Cannot generate: no head surface"; return false; }
        regenQueued_ = false;
        auto m = std::make_shared<fbh::ManualBuildResult>(fbh::buildManualGroom(*surface_, manualDoc));
        groom_ = std::move(m->groom);
        lastGenMs = groom_.stats.ms;
        uploadGroom();
        adoptManualResult(m);
        return groom_.stats.strands > 0;
    }
    auto issues = fbh::validate(spec);
    for (const auto& is : issues) if (is.fatal) { status = "Cannot generate: " + is.message; return false; }
    regenQueued_ = false;   // this builds the current spec already
    groom_ = fbh::generateSettledGroom(head_, spec, settings);
    lastGenMs = groom_.stats.ms;
    uploadGroom();
    return groom_.stats.strands > 0;
}

void FBHairStudio::pollAsync() {
    if (!pending_.valid()) return;
    if (pending_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
    GenResult r = pending_.get();
    groom_ = std::move(r.groom);
    lastGenMs = groom_.stats.ms;
    uploadGroom(std::move(r.prep));
    if (r.manual) adoptManualResult(r.manual);
    else manualBinding_ = fbh::ManualBinding{};
    if (regenQueued_) { regenQueued_ = false; requestRegenerate(); }
}

// ---------------------------------------------------------------------------
// manual (guide-driven) grooming
// ---------------------------------------------------------------------------
const fbh::GroomSurface* FBHairStudio::groomSurface() {
    if (head_.bvh.tris.empty()) return nullptr;
    if (!surface_ || surfaceDirty_ || surfaceHeadHash_ != head_.meshHash || surfaceHeadVerts_ != head_.bvh.V.size()) {
        if (pending_.valid()) pending_.wait();   // a running build reads the head through the old surface
        surface_ = fbh::makeHeadSurface(head_);
        surfaceHeadHash_ = head_.meshHash;
        surfaceHeadVerts_ = head_.bvh.V.size();
        surfaceDirty_ = false;
    }
    return surface_.get();
}

void FBHairStudio::enterManualMode() {
    const fbh::GroomSurface* S = groomSurface();
    if (manualDoc.descs.empty()) {
        manualDoc = fbh::ManualGroomDoc{};
        manualDoc.descs.push_back(fbh::makeDescription(fbh::DescKind::Scalp, "HeadHair_desc", "Hair_coll"));
        // pigment from the current style / subject, so a new groom starts in the character's colour
        manualDoc.descs[0].eumelanin = spec.eumelanin;
        manualDoc.descs[0].pheomelanin = spec.pheomelanin;
    }
    if (S) manualDoc.surfaceVerts = S->V.size();
    manualMode_ = true;
}

void FBHairStudio::exitManualMode() {
    if (!manualMode_) return;
    manualMode_ = false;
    manualBinding_ = fbh::ManualBinding{};
    requestRegenerate();
}

void FBHairStudio::adoptManualResult(const std::shared_ptr<fbh::ManualBuildResult>& m) {
    if (!m) return;
    manualBinding_ = m->binding;
    manualStats_ = m->descStats;
    manualWarnings_ = m->warnings;
    ++manualBuilds_;
    for (const auto& w : manualWarnings_) status += "\nNote: " + w;
}

bool FBHairStudio::manualPreviewValid() const {
    if (!manualMode_ || !manualBinding_.valid() || manualBinding_.guideCounts.size() != manualDoc.descs.size()) return false;
    for (size_t i = 0; i < manualDoc.descs.size(); ++i)
        if (manualDoc.descs[i].guides.size() != manualBinding_.guideCounts[i]) return false;
    return true;
}

bool FBHairStudio::previewManualGuides() {
    if (!manualMode_ || pending_.valid() || !renderer_.loaded()) return false;
    const fbh::GroomSurface* S = groomSurface();
    if (!S) return false;
    std::vector<glm::vec3> cur;
    if (!fbh::manualDriverCurves(*S, manualDoc, manualBinding_, cur) || cur.size() != groom_.guideRest.size()) return false;
    joinSim();
    if (!sim_.poseTo(cur, headM_)) return false;
    previewing_ = true;   // until the groom is rebuilt: the simulation still knows the old shape and would pull the comb stroke back
    drawM_ = headM_;
    renderer_.updateGuides(sim_.positions(), sim_.outFrames(), sim_.outContact());
    renderer_.invalidateSortCache();
    volumeDirty_ = true;
    return true;
}

bool FBHairStudio::saveManualDoc(const std::string& path, std::string& err) const {
    std::error_code ec;
    if (fs::path(path).has_parent_path()) fs::create_directories(fs::path(path).parent_path(), ec);
    std::ofstream f(path);
    if (!f) { err = "cannot write " + path; return false; }
    f << fbh::docToJson(manualDoc).dump(1);
    if (!f.good()) { err = "write failed: " + path; return false; }
    return true;
}

bool FBHairStudio::loadManualDoc(const std::string& path, std::string& err) {
    nlohmann::json j;
    try {
        std::ifstream f(path);
        if (!f) { err = "cannot read " + path; return false; }
        j = nlohmann::json::parse(f);
    } catch (const std::exception& e) { err = e.what(); return false; }
    fbh::ManualGroomDoc d;
    if (!fbh::docFromJson(j, d, err)) return false;
    const fbh::GroomSurface* S = groomSurface();
    if (S && d.surfaceVerts != 0 && d.surfaceVerts != S->V.size())
        status = "Note: the groom's density masks / region maps were painted on another head; they are ignored here";
    manualDoc = std::move(d);
    manualMode_ = true;
    return true;
}

void FBHairStudio::uploadGroom(std::shared_ptr<HairUploadPrep> prep) {
    using Clk = std::chrono::steady_clock;
    auto ms = [](Clk::time_point a, Clk::time_point b) { return std::chrono::duration<double, std::milli>(b - a).count(); };
    const auto t0 = Clk::now();
    joinSim();
    const auto t1 = Clk::now();
    pollVolumeJob(true);
    const auto t2 = Clk::now();
    // the head SDF depends only on the head, and every head change uploads it (loadSubjectHead / updateDeformedHead);
    // re-uploading it with every groom cost ~75 ms of CPU resampling per style change (Phase 19 profile)
    if (!headSdfUploaded_) { renderer_.uploadHeadSDF(head_); headSdfUploaded_ = true; }
    const auto t3 = Clk::now();
    renderer_.partLine = {fbh::Groomer::partLineX(groom_.spec, head_), head_.C.z, !manualMode_ && fbh::Groomer::hasPartLine(groom_.spec) ? 1.0f : 0.0f};
    renderer_.combGloss = manualMode_ ? 1.0f : fbh::Groomer::combGloss(groom_.spec);
    renderer_.allTied = false;
    if (!manualMode_) for (const auto& t : groom_.spec.ties) renderer_.allTied = renderer_.allTied || (t.region == fbh::TieRegion::All && t.kind != fbh::TieKind::ScalpBraid);
    renderer_.upload(groom_, std::move(prep));
    const auto t4 = Clk::now();
    sim_.init(groom_, &head_);
    torsoReach_ = sim_.reachesTorso();
    previewing_ = false;
    sim_.reset(headM_);
    wakeHair();
    const auto t5 = Clk::now();
    renderer_.updateGuides(sim_.positions(), sim_.outFrames(), sim_.outContact());
    const auto t6 = Clk::now();
    uploadProfile = {ms(t0, t1), ms(t1, t2), ms(t2, t3), ms(t3, t4), ms(t4, t5), ms(t5, t6), ms(t0, t6)};   // Phase 19 profile
    if (std::getenv("FBH_UPLOAD_PROF"))
        std::fprintf(stderr, "[hair-upload] joinSim %.1f vol %.1f sdf %.1f upload %.1f (cpu-before-gl %.1f, prep off-thread %d, vbo %.1f locks %.1f shells %.1f) sim %.1f guides %.1f total %.1f ms\n",
                     uploadProfile[0], uploadProfile[1], uploadProfile[2], uploadProfile[3], renderer_.lastUploadCpuMs, int(renderer_.lastPrepOffThread), renderer_.uploadStageMs[0], renderer_.uploadStageMs[1], renderer_.uploadStageMs[2], uploadProfile[4], uploadProfile[5], uploadProfile[6]);
    volumeDirty_ = true;
    char buf[280];
    std::snprintf(buf, sizeof(buf), "%s: %d strands, %d guides, %d pts in %.0f ms (pen %d, earOcc %d)",
                  groom_.spec.name.c_str(), groom_.stats.strands, groom_.stats.guides, groom_.stats.points,
                  groom_.stats.ms, groom_.stats.penetratingPoints, groom_.stats.earPinnaOccludingPts);
    status = buf;
    for (const auto& is : groom_.issues) status += std::string("\nNote: ") + is.message;
}

void FBHairStudio::setQuality(int q) {
    quality_ = std::clamp(q, 0, 2);
    // 1 balanced: 68% strands, reduced-vertex MSAA lines, full skin shader
    // 2 full hero: 100% strands, full-vertex camera-facing coverage-alpha ribbons, full skin shader
    // 0 interactive (fast skin shader, reduced-vertex MSAA lines): a fixed vertex budget (160k line indices ~ 18 ms of HD 2000 hair time, incl. collision clamp) filled with as
    //   many strands as the style affords, so short styles are drawn far denser than long ones at equal cost
    // balanced draws the same absolute strand count as before the 3x groom (0.68 of 36k = 0.23 of 108k); the
    // interactive tier is index-budget limited and the hero tier draws everything
    const float frac[3] = {1.0f, 0.36f, 1.0f};
    const uint32_t budget[3] = {150000u, 0u, 0u};
    const int stride[3] = {2, 2, 1};
    const int volEv[3]  = {5, 3, 3};
    if (std::getenv("FBH_OLD_WIND")) { simParams.windLinear = 1.0f; simParams.windLoad = 0.0f; simParams.pendulum = 0.0f; }
    renderer_.lodFraction = frac[quality_];
    renderer_.indexBudget = budget[quality_];
    renderer_.autoBudget = (quality_ == 0) && !std::getenv("FBH_FIXED_BUDGET");
    if (const char* e = std::getenv("FBH_IDX_BUDGET")) if (quality_ == 0) renderer_.indexBudget = uint32_t(std::atoi(e));
    // the loop starts at the density floor and grows only on measured headroom: starting at 160k it spent ~80 frames
    // walking down after every style or tier change, all of them in the slow tail
    if (renderer_.autoBudget) renderer_.indexBudget = renderer_.budgetMin;
    renderer_.resetBudgetControl();
    renderer_.pointStride = stride[quality_];
    renderer_.useLines = (quality_ < 2);
    volumeEveryN = volEv[quality_];
    if (const char* ve = std::getenv("FBH_VOL_EVERY")) volumeEveryN = std::max(1, std::atoi(ve)); // diagnostic
    simParams.workerThreads = asyncSim ? 2 : 0;
}

glm::mat4 FBHairStudio::animatedHead(double t) const {
    if (anim.externalDriven) return anim.external;
    float yaw = anim.manualYawDeg, pitch = anim.manualPitchDeg, roll = anim.manualRollDeg;
    glm::vec3 off = anim.manualOffset;
    float w = float(2.0 * 3.14159265 * anim.frequencyHz * t);
    switch (anim.mode) {
        case 1: yaw += anim.amplitudeDeg * std::sin(w); break;
        case 2: pitch += anim.amplitudeDeg * 0.6f * std::sin(w); break;
        case 3: yaw += anim.amplitudeDeg * std::sin(w * 3.2f) * float(0.5 + 0.5 * std::sin(w * 0.37)); break;
        case 4:
            off.y += 0.012f * std::sin(w * 2.0f);
            off.x += 0.010f * std::sin(w);
            roll += 4.0f * std::sin(w);
            yaw += 8.0f * std::sin(w * 0.5f);
            break;
        case 5: {
            double ph = std::fmod(t * anim.frequencyHz, 1.0);
            float s = float(glm::smoothstep(0.0, 0.12, ph) - glm::smoothstep(0.5, 0.62, ph));
            yaw += anim.amplitudeDeg * s;
        } break;
        default: break;
    }
    glm::vec3 pivot = head_.C + glm::vec3(0.0f, -0.10f, -0.01f);
    glm::mat4 R = glm::translate(glm::mat4(1.0f), pivot + off);
    R = glm::rotate(R, glm::radians(yaw), glm::vec3(0, 1, 0));
    R = glm::rotate(R, glm::radians(pitch), glm::vec3(1, 0, 0));
    R = glm::rotate(R, glm::radians(roll), glm::vec3(0, 0, 1));
    R = glm::translate(R, -pivot);
    return R;
}

void FBHairStudio::resetPose() {
    joinSim();
    wakeHair();
    anim.t = 0.0;
    headM_ = animatedHead(0.0);
    drawM_ = headM_;
    sim_.reset(headM_);
    renderer_.updateGuides(sim_.positions(), sim_.outFrames(), sim_.outContact());
    renderer_.invalidateSortCache();
    volumeDirty_ = true;
}

void FBHairStudio::startWorker() {
    if (!simThread_.joinable()) {
        simStop_ = false;
        simBusy_ = false;
        simHasResult_ = false;
        simThread_ = std::thread([this]() {
            while (true) {
                std::function<void()> fn;
                {
                    std::unique_lock<std::mutex> lk(simMtx_);
                    simCv_.wait(lk, [this]() { return simStop_ || bool(simTask_); });
                    if (simStop_ && !simTask_) break;
                    fn = std::move(simTask_);
                    simTask_ = nullptr;
                }
                if (fn) fn();
                {
                    std::lock_guard<std::mutex> lk(simMtx_);
                    simBusy_ = false;
                    simHasResult_ = true;
                }
                simDoneCv_.notify_all();
            }
        });
    }
    if (!volThread_.joinable()) {
        volStop_ = false;
        volBusy_ = false;
        volHasResult_ = false;
        volThread_ = std::thread([this]() {
            while (true) {
                std::function<void()> fn;
                {
                    std::unique_lock<std::mutex> lk(volMtx_);
                    volCv_.wait(lk, [this]() { return volStop_ || bool(volTask_); });
                    if (volStop_ && !volTask_) break;
                    fn = std::move(volTask_);
                    volTask_ = nullptr;
                }
                if (fn) fn();
                {
                    std::lock_guard<std::mutex> lk(volMtx_);
                    volBusy_ = false;
                    volHasResult_ = true;
                }
                volDoneCv_.notify_all();
            }
        });
    }
}

void FBHairStudio::stopWorker() {
    if (simThread_.joinable()) {
        {
            std::lock_guard<std::mutex> lk(simMtx_);
            simStop_ = true;
        }
        simCv_.notify_all();
        simThread_.join();
    }
    if (volThread_.joinable()) {
        {
            std::lock_guard<std::mutex> lk(volMtx_);
            volStop_ = true;
        }
        volCv_.notify_all();
        volThread_.join();
    }
}

void FBHairStudio::submitSimJob(std::function<void()> fn) {
    startWorker();
    {
        std::lock_guard<std::mutex> lk(simMtx_);
        simTask_ = std::move(fn);
        simBusy_ = true;
    }
    simCv_.notify_one();
}

void FBHairStudio::submitVolJob(std::function<void()> fn) {
    startWorker();
    {
        std::lock_guard<std::mutex> lk(volMtx_);
        volTask_ = std::move(fn);
        volBusy_ = true;
    }
    volCv_.notify_one();
}

void FBHairStudio::pollVolumeJob(bool wait) {
    bool ready = false;
    {
        std::unique_lock<std::mutex> lk(volMtx_);
        if (wait && volBusy_) {
            volDoneCv_.wait(lk, [this]() { return !volBusy_; });
        }
        if (!volBusy_ && volHasResult_) {
            volHasResult_ = false;
            ready = true;
        }
    }
    if (ready) renderer_.uploadLightVolume();
}

bool FBHairStudio::joinSim(bool block) {
    bool applyRes = false;
    {
        std::unique_lock<std::mutex> lk(simMtx_);
        if (simBusy_) {
            if (block) {
                simDoneCv_.wait(lk, [this]() { return !simBusy_; });
            } else {
                // Bounded 1.5 ms grace wait avoids DRI2 double-queue oscillation when OS scheduling briefly preempts simThread_
                simDoneCv_.wait_for(lk, std::chrono::microseconds(1500), [this]() { return !simBusy_; });
                if (simBusy_) return false;
            }
        }
        if (simHasResult_) {
            simHasResult_ = false;
            applyRes = true;
        }
    }
    if (!applyRes) return true;
    lastSimMs = sim_.stats.ms;
    drawM_ = simM_;
    moving_ = sim_.movingShare();
    if (torsoOn_ && torsoReach_) { shownX_ = sim_.positions(); shownQ_ = sim_.outFrames(); shownC_ = sim_.outContact(); }
    renderer_.updateGuides(sim_.positions(), sim_.outFrames(), sim_.outContact());
    if (volComputed_) { renderer_.uploadLightVolume(); volComputed_ = false; }
    return true;
}

// The finished step belongs to an earlier frame. Shirts jump by centimetres in between, so what hangs over the shoulders is
// put on the clothes of this frame before it is drawn. The simulation does not see this.
void FBHairStudio::layOnTorso() {
    if (!torsoOn_ || !torsoReach_ || !trunk_.on || !physicsOn || asleep_ || previewing_ || shownX_.empty() || shownX_.size() != sim_.positions().size()) return;
    CC_PERF_SCOPE("hair.update.lay_on_torso");
    trunk_.place(glm::inverse(headM_) * torso_);
    const glm::mat4 toHead = glm::inverse(drawM_);
    const glm::mat3 out(drawM_);
    layX_ = shownX_;
    layC_ = shownC_;
    for (size_t i = 0; i < layX_.size(); ++i) {
        glm::vec3 n;
        const glm::vec3 q(toHead * glm::vec4(layX_[i], 1.0f));
        const float d = trunk_.dist(q, n), want = simParams.collisionRadius;
        if (d < want) layX_[i] += out * (n * std::min(want - d, 0.08f));
        if (d < layC_[i].w) layC_[i].w = std::max(d, want);
    }
    renderer_.updateGuides(layX_, shownQ_, layC_);
}

void FBHairStudio::update(double dt, const FBHairLights& lights) {
    step(dt, lights);
    layOnTorso();
}

void FBHairStudio::step(double dt, const FBHairLights& lights) {
    pollAsync();
    if (!renderer_.loaded()) return;
    if (torsoOn_ && torsoFresh_) { trunk_.build(torsoSkin_, torsoCloth_, glm::inverse(torso_), sim_.torsoTop()); torsoFresh_ = false; }
    if (!torsoOn_) trunk_.on = false;
    if (physicsOn && asyncSim && dt > 0.0) {
        if (!joinSim(false)) {
            if (anim.mode != 0) anim.t += dt;
            headM_ = animatedHead(anim.t);
            simAccumDt_ += dt;
            pollVolumeJob(false);
            return;
        }
    } else {
        joinSim(true);
    }
    frame_++;
    bool moving = (anim.mode != 0);
    if (moving) anim.t += dt;
    glm::mat4 newM = animatedHead(anim.t);
    bool poseChanged = (newM != headM_);
    headM_ = newM;
    bool lightChanged = glm::length(lights.keyDir - lastKey_) > 1e-4f;
    // Nothing pushes the hair any more: let it come to rest, then stop stepping until something moves again.
    {
        const bool torsoMoved = torsoOn_ && torso_ != lastTorso_;
        const bool changed = std::memcmp(&simParams, &lastParams_, sizeof(simParams)) != 0;
        if (poseChanged || torsoMoved || changed || simParams.windSpeed > 0.0f) { wakeHair(); driven_ = true; }
        else if (physicsOn && !asleep_) {
            driven_ = false;
            if (previewing_) moving_ = 0.0f;
            stillFor_ += dt;
            if ((stillFor_ > 0.35 && moving_ < 0.004f) || stillFor_ > 6.0) { asleep_ = true; volumeDirty_ = true; }
        }
        lastTorso_ = torso_;
        std::memcpy(&lastParams_, &simParams, sizeof(simParams));
        const std::vector<fbh::Capsule>* posed = nullptr;
        if (torsoOn_) {
            sim_.surface = trunk_;
            posed = &sim_.setBody(glm::inverse(headM_) * torso_, sim_.surface.on ? 0.0f : 0.010f);   // 1 cm for what is worn, when only guessed
        } else sim_.clearBody();
        renderer_.setBody(posed ? *posed : head_.body);
        renderer_.setSpine(sim_.surface.on ? glm::vec4(glm::vec3(glm::inverse(headM_) * torso_ * glm::vec4(sim_.surface.top, 1.0f)), 1.0f) : glm::vec4(0.0f),
                           glm::normalize(glm::mat3(glm::inverse(headM_) * torso_) * glm::vec3(0.0f, 1.0f, 0.0f)));
    }
    if (physicsOn && !asleep_ && !previewing_ && dt > 0.0) {
        bool doVol = volumeDirty_ || lightChanged || (frame_ % volumeEveryN == 0);
        volumeDirty_ = false;
        lastKey_ = lights.keyDir;
        simM_ = headM_;
        float fdt = float(dt + simAccumDt_), t = float(anim.t);
        simAccumDt_ = 0.0;
        fbh::SimParams P = simParams;
        if (asyncSim && P.workerThreads <= 0) P.workerThreads = 2;
        glm::vec3 kd = lights.keyDir, rd = lights.rimDir;
        if (asyncSim) {
            pollVolumeJob(false);
            bool volIdle = false;
            {
                std::lock_guard<std::mutex> vlk(volMtx_);
                volIdle = !volBusy_;
            }
            if (doVol && volIdle) {
                volSnap_ = sim_.positions();
                submitVolJob([this, kd, rd]() { renderer_.computeLightVolume(volSnap_, kd, rd); });
            } else if (doVol) {
                volumeDirty_ = true;
            }
            submitSimJob([this, fdt, P, t]() { sim_.step(fdt, simM_, P, t); });
        } else {
            auto job = [this, fdt, P, t, doVol, kd, rd]() {
                sim_.step(fdt, simM_, P, t);
                if (doVol) { renderer_.computeLightVolume(sim_.positions(), kd, rd); volComputed_ = true; }
            };
            job();
            lastSimMs = sim_.stats.ms;
            drawM_ = simM_;
            renderer_.updateGuides(sim_.positions(), sim_.outFrames(), sim_.outContact());
            if (volComputed_) { renderer_.uploadLightVolume(); volComputed_ = false; }
        }
        return;
    }
    if (poseChanged && !(physicsOn && asleep_)) {
        CC_PERF_SCOPE("hair.update.pose_reset_guides");
        sim_.reset(headM_);
        renderer_.updateGuides(sim_.positions(), sim_.outFrames(), sim_.outContact());
        volumeDirty_ = true;
    }
    drawM_ = headM_;
    if (lightChanged) volumeDirty_ = true;
    CC_PERF_SCOPE("hair.update.light_volume");
    pollVolumeJob(false);   // upload a finished background march (from a moving-head frame)
    if (asyncSim && poseChanged) {
        // Off the main thread, as the physics path does (there it refreshes only every volumeEveryN frames). A moving
        // head (body animation) re-marks the volume every frame: the march (~3 ms) runs on the volume worker and the
        // result is uploaded on a later frame. The flag stays set until a job takes the latest pose, so the volume
        // always converges to the final pose once the head stops. Static changes (groom upload, light) stay
        // synchronous, so a single-frame capture after them is exact.
        if (volumeDirty_) {
            bool volIdle = false;
            {
                std::lock_guard<std::mutex> vlk(volMtx_);
                volIdle = !volBusy_;
            }
            if (volIdle) {
                volSnap_ = sim_.positions();
                const glm::vec3 kd = lights.keyDir, rd = lights.rimDir;
                submitVolJob([this, kd, rd]() { renderer_.computeLightVolume(volSnap_, kd, rd); });
                lastKey_ = lights.keyDir;
                volumeDirty_ = false;
            }
        }
    } else if (volumeDirty_) {
        pollVolumeJob(true);
        renderer_.updateLightVolume(sim_.positions(), lights.keyDir, lights.rimDir);
        lastKey_ = lights.keyDir;
        volumeDirty_ = false;
    }
}

void FBHairStudio::draw(const glm::mat4& view, const glm::mat4& proj, const glm::vec3& camPos, const glm::vec2& viewport,
                        const FBHairLights& lights) {
    if (drawM_ == headM_) { renderer_.draw(view, proj, camPos, viewport, drawM_, lights); return; }
    // The step for this frame is still running: carry the last finished one along with the head. (The head used to wait for
    // the hair instead, one to three frames behind the body: in a run it came off the neck.)
    const glm::mat4 X = headM_ * glm::inverse(drawM_), Xi = glm::inverse(X);
    FBHairLights l = lights;
    for (glm::vec3* d : {&l.keyDir, &l.fillDir, &l.rimDir}) *d = glm::mat3(Xi) * *d;
    renderer_.draw(view * X, proj, glm::vec3(Xi * glm::vec4(camPos, 1.0f)), viewport, drawM_, l);
}

// ---------------------------------------------------------------------------
// persistence & licensing
// ---------------------------------------------------------------------------
bool FBHairStudio::saveBundle(const std::string& dir, const nlohmann::json& appState, std::string& err, bool commercialOnly) {
    if (commercialOnly && !subject_.commercialCleared) {
        err = "Commercial release export refused for subject '" + subject_.id + "' [" + subject_.licenseTier + "]: " + subject_.licence;
        return false;
    }
    joinSim();
    std::error_code ec;
    fs::create_directories(dir, ec);
    fbh::GroomMeta meta;
    meta.subjectId = subject_.id;
    meta.headPath = head_.sourcePath;
    meta.headHash = head_.meshHash;
    if (!fbh::saveGroom((fs::path(dir) / "hair.fbhg").string(), groom_, meta)) { err = "cannot write hair.fbhg"; return false; }
    nlohmann::json j;
    j["schema"] = "facebuilder-character-hair-2";
    j["generator"] = fbh::kGeneratorVersion;
    j["subject_id"] = subject_.id;
    j["identity"] = subject_.identity;
    j["variant"] = subject_.variant;
    j["license_tier"] = subject_.licenseTier;
    j["commercial_cleared"] = subject_.commercialCleared;
    j["licence"] = subject_.licence;
    char hb[32];
    std::snprintf(hb, sizeof(hb), "%016llx", (unsigned long long)head_.meshHash);
    j["head_hash"] = hb;
    j["head_path"] = head_.sourcePath;
    j["style"] = spec;
    j["groom_seed"] = settings.seed;
    j["groom_target_strands"] = settings.targetStrands;
    j["quality"] = quality_;
    j["physics"] = {{"enabled", physicsOn}, {"controls", hairphys::toJson(*this)}, {"wind_speed", simParams.windSpeed},
                    {"wind_dir", {simParams.windDir.x, simParams.windDir.y, simParams.windDir.z}},
                    {"stiffness", simParams.stiffnessScale}, {"friction", simParams.friction}};
    j["animation"] = {{"mode", anim.mode}, {"amplitude_deg", anim.amplitudeDeg}, {"frequency_hz", anim.frequencyHz},
                      {"yaw", anim.manualYawDeg}, {"pitch", anim.manualPitchDeg}, {"roll", anim.manualRollDeg}};
    j["app"] = appState;
    j["manual_groom"] = manualMode_;
    if (manualMode_ && !saveManualDoc((fs::path(dir) / "manual_groom.json").string(), err)) return false;
    std::ofstream f(fs::path(dir) / "character.json");
    f << j.dump(2);
    if (!f.good()) { err = "cannot write character.json"; return false; }
    if (!exportStrandsOBJ((fs::path(dir) / "hair_strands.obj").string(), err)) return false;
    return true;
}

bool FBHairStudio::loadBundle(const std::string& dir, nlohmann::json& appStateOut, std::string& err) {
    joinSim();
    nlohmann::json j;
    try {
        std::ifstream f(fs::path(dir) / "character.json");
        if (!f) { err = "character.json missing"; return false; }
        j = nlohmann::json::parse(f);
    } catch (const std::exception& e) { err = std::string("character.json: ") + e.what(); return false; }
    std::string sid = j.value("subject_id", "");
    uint64_t hh = std::stoull(j.value("head_hash", std::string("0")), nullptr, 16);
    if (sid != subject_.id) { err = "bundle subject '" + sid + "' does not match loaded subject '" + subject_.id + "'"; return false; }
    if (hh != head_.meshHash) { err = "bundle head hash does not match the loaded head mesh"; return false; }
    fbh::Groom g;
    fbh::GroomMeta meta;
    auto st = fbh::loadGroom((fs::path(dir) / "hair.fbhg").string(), g, meta, subject_.id, head_.meshHash);
    spec = j.at("style").get<fbh::StyleSpec>();
    settings.seed = j.value("groom_seed", settings.seed);
    settings.targetStrands = j.value("groom_target_strands", settings.targetStrands);
    manualMode_ = false;
    if (j.value("manual_groom", false)) {
        // manual grooms are rebuilt from their document (width ramps / facial fibres are not in hair.fbhg)
        if (!loadManualDoc((fs::path(dir) / "manual_groom.json").string(), err)) { err = "manual_groom.json: " + err; return false; }
        if (!regenerateBlocking()) { err = "manual groom rebuild produced no strands"; return false; }
    } else if (st == fbh::LoadStatus::Ok) {
        groom_ = std::move(g);
        groom_.spec = spec;
        uploadGroom();
    } else if (st == fbh::LoadStatus::Missing) {
        if (!regenerateBlocking()) { err = "groom missing and regeneration failed"; return false; }
    } else {
        err = std::string("hair.fbhg rejected: ") + fbh::loadStatusName(st);
        return false;
    }
    setQuality(j.value("quality", 1));
    if (j.contains("physics")) {
        const auto& p = j["physics"];
        physicsOn = p.value("enabled", false);
        simParams.windSpeed = p.value("wind_speed", 0.0f);
        if (p.contains("wind_dir")) simParams.windDir = {p["wind_dir"][0], p["wind_dir"][1], p["wind_dir"][2]};
        simParams.stiffnessScale = p.value("stiffness", 1.0f);
        simParams.friction = p.value("friction", 0.12f);
        if (p.contains("controls")) {
            if (const std::string bad = hairphys::applyJson(*this, p["controls"]); !bad.empty()) std::cerr << "[fbhair] saved hair physics: " << bad << "\n";
        } else {   // saved before the hair had its own controls: physics was only on while something played
            physicsOn = true;
            simParams.friction = fbh::SimParams{}.friction;
        }
    }
    if (j.contains("animation")) {
        const auto& a = j["animation"];
        anim.mode = a.value("mode", 0);
        anim.amplitudeDeg = a.value("amplitude_deg", 30.0f);
        anim.frequencyHz = a.value("frequency_hz", 0.35f);
        anim.manualYawDeg = a.value("yaw", 0.0f);
        anim.manualPitchDeg = a.value("pitch", 0.0f);
        anim.manualRollDeg = a.value("roll", 0.0f);
    }
    appStateOut = j.value("app", nlohmann::json::object());
    resetPose();
    status = "Loaded bundle " + dir;
    return true;
}

bool FBHairStudio::exportStrandsOBJ(const std::string& path, std::string& err) const {
    std::ofstream f(path);
    if (!f) { err = "cannot write " + path; return false; }
    f << "# FaceBuilder hair strands (" << fbh::kGeneratorVersion << "), subject " << subject_.id
      << ", license_tier " << subject_.licenseTier
      << ", style " << groom_.spec.name << "\n# polylines in metres, rest pose, one 'l' element per strand\n";
    for (const auto& p : groom_.pos) f << "v " << p.x << ' ' << p.y << ' ' << p.z << '\n';
    for (size_t s = 0; s < groom_.strandFirst.size(); ++s) {
        f << 'l';
        for (uint32_t k = 0; k < groom_.strandCount[s]; ++k) f << ' ' << (groom_.strandFirst[s] + k + 1);
        f << '\n';
    }
    return f.good();
}

// ---------------------------------------------------------------------------
// UI
// ---------------------------------------------------------------------------
bool FBHairStudio::drawUI(int& lightPreset, int* outSwitchSubjectIdx) {
    bool lightChanged = false;
    if (!registry_.empty() && outSwitchSubjectIdx != nullptr) {
        int curSub = -1;
        std::vector<const char*> subLabels;
        for (size_t i = 0; i < registry_.size(); ++i) {
            subLabels.push_back(registry_[i].label.c_str());
            if (registry_[i].headHash == subject_.headHash) curSub = int(i);
        }
        int selSub = std::max(0, curSub);
        ImGui::SetNextItemWidth(240);
        if (ImGui::Combo("Character", &selSub, subLabels.data(), int(subLabels.size())) && selSub != curSub) {
            *outSwitchSubjectIdx = selSub;
        }
    }
    ImGui::Text("Subject: %s", subject_.id.c_str());
    if (subject_.commercialCleared) {
        ImGui::TextColored(ImVec4(0.35f, 0.92f, 0.48f, 1.0f), "License: %s", subject_.licenseTier.c_str());
    } else {
        ImGui::TextColored(ImVec4(0.96f, 0.78f, 0.25f, 1.0f), "License: %s (Non-Commercial / Consent Pending)", subject_.licenseTier.c_str());
    }
    ImGui::TextWrapped("%s", status.c_str());
    if (busy()) ImGui::TextColored(ImVec4(1, 0.8f, 0.3f, 1), "Generating...");

    static int presetSel = 0;
    auto presets = fbh::builtinPresets();
    std::vector<const char*> names;
    for (size_t i = 0; i < presets.size(); ++i) {
        names.push_back(presets[i].name.c_str());
        if (presets[i].name == spec.name) presetSel = int(i);
    }
    ImGui::SetNextItemWidth(200);
    if (ImGui::Combo("Preset", &presetSel, names.data(), int(names.size()))) {
        applyPreset(presets[presetSel].name);
        requestRegenerate();
    }
    bool ch = false;
    if (ImGui::TreeNodeEx("Length & cut", ImGuiTreeNodeFlags_DefaultOpen)) {
        ch |= ImGui::SliderFloat("Top cm", &spec.lengthTopCm, 1.0f, 70.0f);
        ch |= ImGui::SliderFloat("Side cm", &spec.lengthSideCm, 1.0f, 70.0f);
        ch |= ImGui::SliderFloat("Back cm", &spec.lengthBackCm, 1.0f, 70.0f);
        ch |= ImGui::SliderFloat("Layering", &spec.layering, 0.0f, 1.0f);
        ch |= ImGui::SliderFloat("Tip jitter", &spec.lengthJitter, 0.0f, 0.4f);
        ch |= ImGui::Checkbox("Blunt cut", &spec.cutEnabled);
        if (spec.cutEnabled) {
            ch |= ImGui::SliderFloat("Cut height cm", &spec.cutHeightCm, -25.0f, 12.0f);
            ch |= ImGui::SliderFloat("A-line drop cm", &spec.cutFrontDropCm, -5.0f, 8.0f);
        }
        ch |= ImGui::SliderFloat("Bangs cm", &spec.bangsLengthCm, 0.0f, 20.0f);
        if (spec.bangsLengthCm > 0) {
            ch |= ImGui::SliderFloat("Bangs width", &spec.bangsWidth, 0.0f, 1.0f);
            ch |= ImGui::SliderFloat("Bangs wispy", &spec.bangsWispy, 0.0f, 1.0f);
        }
        ImGui::TreePop();
    }
    if (ImGui::TreeNodeEx("Direction & volume", ImGuiTreeNodeFlags_DefaultOpen)) {
        int part = int(spec.part);
        if (ImGui::Combo("Part", &part, "None\0Center\0Side\0")) { spec.part = fbh::PartType(part); ch = true; }
        if (spec.part == fbh::PartType::Side) ch |= ImGui::SliderFloat("Part offset", &spec.partOffset, -1.0f, 1.0f);
        int flow = int(spec.flow);
        if (ImGui::Combo("Flow", &flow, "Fall\0Swept back\0Radial\0")) { spec.flow = fbh::FlowMode(flow); ch = true; }
        ch |= ImGui::SliderFloat("Root lift", &spec.rootLift, 0.0f, 1.0f);
        ch |= ImGui::SliderFloat("Volume", &spec.bulk, 0.0f, 1.0f);
        ch |= ImGui::SliderFloat("Stiffness cm", &spec.stiffnessCm, 1.0f, 30.0f);
        ch |= ImGui::Checkbox("Tuck behind ears", &spec.tuckBehindEars);
        ch |= ImGui::SliderFloat("Hairline mm", &spec.hairlineOffsetMm, -8.0f, 15.0f);
        ch |= ImGui::SliderFloat("Density", &spec.density, 0.3f, 1.5f);
        ImGui::TreePop();
    }
    if (ImGui::TreeNodeEx("Texture", ImGuiTreeNodeFlags_DefaultOpen)) {
        ch |= ImGui::SliderFloat("Curl type (1-4.8)", &spec.curlPattern, 1.0f, 4.8f);
        ch |= ImGui::SliderFloat("Curl size", &spec.curlRadiusScale, 0.4f, 2.0f);
        ch |= ImGui::SliderFloat("Irregularity", &spec.curlIrregularity, 0.0f, 1.0f);
        ch |= ImGui::SliderFloat("Clumping", &spec.clumping, 0.0f, 1.0f);
        ch |= ImGui::SliderFloat("Clump mm", &spec.clumpSizeMm, 3.0f, 25.0f);
        ch |= ImGui::SliderFloat("Frizz", &spec.frizz, 0.0f, 1.0f);
        ch |= ImGui::SliderFloat("Flyaways", &spec.flyaways, 0.0f, 1.0f);
        ImGui::TreePop();
    }
    if (ImGui::TreeNode("Ties / braids / buns")) {
        for (size_t i = 0; i < spec.ties.size(); ++i) {
            auto& t = spec.ties[i];
            ImGui::PushID(int(i));
            int kind = int(t.kind), reg = int(t.region);
            if (ImGui::Combo("Kind", &kind, "Ponytail\0Bun\0Braid\0Scalp braid\0")) { t.kind = fbh::TieKind(kind); ch = true; }
            if (ImGui::Combo("Region", &reg, "All\0Top\0Left\0Right\0")) { t.region = fbh::TieRegion(reg); ch = true; }
            ch |= ImGui::SliderFloat("Azimuth", &t.azimuthDeg, -180.0f, 180.0f);
            ch |= ImGui::SliderFloat("Elevation", &t.elevationDeg, -45.0f, 75.0f);
            ch |= ImGui::SliderFloat("Tail cm", &t.tailLengthCm, 3.0f, 60.0f);
            if (t.kind == fbh::TieKind::Ponytail) ch |= ImGui::SliderFloat("Spread", &t.tailSpread, 0.0f, 1.0f);
            if (t.kind == fbh::TieKind::Bun) ch |= ImGui::SliderFloat("Bun cm", &t.bunRadiusCm, 1.0f, 6.0f);
            if (t.kind == fbh::TieKind::Braid || t.kind == fbh::TieKind::ScalpBraid) {
                ch |= ImGui::SliderFloat("Braid width cm", &t.braidWidthCm, 1.0f, 6.0f);
                ch |= ImGui::SliderFloat("Braid period cm", &t.braidPeriodCm, 1.5f, 6.0f);
            }
            if (ImGui::Button("Remove tie")) { spec.ties.erase(spec.ties.begin() + long(i)); ch = true; ImGui::PopID(); break; }
            ImGui::Separator();
            ImGui::PopID();
        }
        if (ImGui::Button("Add ponytail")) { fbh::TieSpec t; spec.ties.push_back(t); ch = true; }
        ImGui::SameLine();
        if (ImGui::Button("Add bun")) { fbh::TieSpec t; t.kind = fbh::TieKind::Bun; t.elevationDeg = 45; spec.ties.push_back(t); ch = true; }
        ImGui::TreePop();
    }
    if (ImGui::TreeNode("Colour")) {
        ImGui::TextDisabled("Subject-measured defaults; edits override for this style.");
        ch |= ImGui::SliderFloat("Eumelanin", &spec.eumelanin, 0.0f, 12.0f);
        ch |= ImGui::SliderFloat("Pheomelanin", &spec.pheomelanin, 0.0f, 6.0f);
        ch |= ImGui::SliderFloat("Variation", &spec.pigmentVariation, 0.0f, 0.5f);
        ch |= ImGui::SliderFloat("Highlights", &spec.highlightFraction, 0.0f, 1.0f);
        ch |= ImGui::SliderFloat("Hi eumelanin", &spec.highlightEumelanin, 0.0f, 12.0f);
        ch |= ImGui::SliderFloat("Hi pheomelanin", &spec.highlightPheomelanin, 0.0f, 6.0f);
        ch |= ImGui::SliderFloat("Gray", &spec.gray, 0.0f, 1.0f);
        if (ImGui::Button("Reset to subject pigment")) { applySubjectPigment(spec); ch = true; }
        ImGui::TreePop();
    }
    static bool autoRegen = true;
    static bool pendingEdit = false;
    ImGui::Checkbox("Auto regenerate", &autoRegen);
    ImGui::SameLine();
    if (ch) pendingEdit = true;
    bool manual = ImGui::Button("Regenerate");
    if ((manual || (pendingEdit && autoRegen && !ImGui::IsMouseDown(0))) && !busy()) {
        requestRegenerate();
        pendingEdit = false;
    }
    for (const auto& is : fbh::validate(spec))
        ImGui::TextColored(is.fatal ? ImVec4(1, 0.3f, 0.3f, 1) : ImVec4(0.9f, 0.8f, 0.4f, 1), "%s", is.message.c_str());

    ImGui::Separator();
    int q = quality_;
    if (ImGui::Combo("Quality", &q, "Interactive (vertex budget)\0Balanced (68%)\0Full Hero (100%)\0")) setQuality(q);
    ImGui::SameLine();
    ImGui::TextDisabled("%.0f%% drawn", 100.0 * renderer_.lastStats.drawnStrands / std::max(1, groom_.stats.strands));
    ImGui::Checkbox("Scalp base", &renderer_.drawScalpBase);
    ImGui::SameLine();   // same row: recorded GUI replays click by position
    ImGui::Checkbox("Section shells", &renderer_.drawShells);
    ImGui::SliderFloat("Specular", &renderer_.specularScale, 0.0f, 3.0f);
    ImGui::SliderFloat("Self shadow", &renderer_.shadowStrength, 0.0f, 1.0f);
    ImGui::SliderFloat("Width", &renderer_.widthScale, 0.4f, 3.0f);
    if (ImGui::Combo("Lighting", &lightPreset, "Neutral studio\0Soft frontal\0Left oblique\0Right oblique\0Warm 3200K\0Cool daylight\0Raking\0"))
        lightChanged = true;

    ImGui::Separator();
    ImGui::Checkbox("Physics", &physicsOn);
    ImGui::SameLine();
    if (ImGui::Button("Reset pose")) resetPose();
    ImGui::Combo("Head motion", &anim.mode, "Still\0Turn\0Nod\0Shake\0Walk\0Turn & hold\0");
    ImGui::SliderFloat("Amplitude", &anim.amplitudeDeg, 0.0f, 70.0f);
    ImGui::SliderFloat("Frequency", &anim.frequencyHz, 0.05f, 2.0f);
    ImGui::SliderFloat("Head yaw", &anim.manualYawDeg, -80.0f, 80.0f);
    ImGui::SliderFloat("Head pitch", &anim.manualPitchDeg, -40.0f, 40.0f);
    ImGui::SliderFloat("Wind m/s", &simParams.windSpeed, 0.0f, 12.0f);
    static float windAz = 30.0f;
    if (ImGui::SliderFloat("Wind dir", &windAz, -180.0f, 180.0f))
        simParams.windDir = glm::vec3(std::sin(glm::radians(windAz)), 0.0f, std::cos(glm::radians(windAz)));
    ImGui::SliderFloat("Hair stiffness", &simParams.stiffnessScale, 0.0f, 3.0f);
    ImGui::SliderFloat("Hair friction", &simParams.friction, 0.0f, 0.8f);
    const auto& st = sim_.stats;
    ImGui::Text("Sim %.2f ms | stretch %.4f | contacts in %d | vmax %.2f m/s", st.ms, st.maxStretch, st.penetrations, st.maxSpeed);
    ImGui::Text("Draw: %u strands, %u idx, sort %.2f ms%s, vol %.1f ms",
                renderer_.lastStats.drawnStrands, renderer_.lastStats.drawnVertices,
                renderer_.lastStats.cpuSortMs, renderer_.lastStats.sortReused ? " (cached)" : "",
                renderer_.lastStats.volumeMs);
    return lightChanged;
}

} // namespace fb
