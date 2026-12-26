#pragma once
// FaceBuilder Final Production — in-app hair & character studio:
// - Strict 64-bit FNV-1a mesh-hash subject registry with blocklist & commercial-license gates
// - Live character switching & deformed-head SDF synchronization
// - Async groom generation, coupled simulation + head animation, 3 hardware quality tiers
// - Complete character + hair bundle save / reload / OBJ export

#include "FBHairRenderer.hpp"
#include "fbhair/HairIO.hpp"
#include "fbhair/HairSim.hpp"
#include "fbhair/ManualGroom.hpp"

#include <array>
#include <atomic>
#include <condition_variable>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace fb {

struct FBSubject {
    std::string id;
    std::string identity;
    std::string variant;
    std::string label;
    std::string headPath;
    std::string rigPath;
    uint64_t headHash = 0;
    std::string photos;
    std::string defaultStyle;
    std::string skinOverride;
    bool skinRestored = false; // derived atlas without baked photo hair (facebuilder_next8/tools/skin_atlas_restore.py)
    glm::vec3 earToneScale{1.0f, 1.0f, 1.0f};
    std::string licence;
    std::string licenseTier;
    bool commercialCleared = false;
    nlohmann::json pigment;
};

struct FBBlockedMesh {
    uint64_t headHash = 0;
    std::string knownPath;
    std::string licenseTier;
    std::string reason;
};

struct FBHeadAnim {
    int mode = 0; // 0 still, 1 turn (yaw), 2 nod (pitch), 3 shake (fast yaw), 4 walk (bob + sway), 5 turn-and-stop
    float amplitudeDeg = 30.0f;
    float frequencyHz = 0.35f;
    double t = 0.0;
    float manualYawDeg = 0.0f, manualPitchDeg = 0.0f, manualRollDeg = 0.0f;
    glm::vec3 manualOffset{0.0f};
    // when the full body carries the head, the head transform comes from SMPL joint 15 (BodySystem::headWorld)
    bool externalDriven = false;
    glm::mat4 external{1.0f};
};

class FBHairStudio {
public:
    FBHairStudio() = default;
    ~FBHairStudio() { stopWorker(); }
    FBHairStudio(const FBHairStudio&) = delete;
    FBHairStudio& operator=(const FBHairStudio&) = delete;

    bool init(const std::string& registryPath, const std::string& headObjPath, const std::string& shaderDir,
              const std::string& cacheDir, std::string& err, bool allowResearchAssets = false);
    bool loadSubjectHead(const std::string& headObjPath, std::string& err, bool allowResearchAssets = false);
    void updateDeformedHead(const std::vector<glm::vec3>& verts, const std::vector<std::array<int, 3>>& faces,
                            const std::vector<int>& regions);
    void destroy();

    // style
    bool applyPreset(const std::string& name);
    void setSpec(const fbh::StyleSpec& s) { spec = s; }
    void resetToSubjectPigment() { applySubjectPigment(spec); }
    bool applyPresetOrFile(const std::string& nameOrPath);
    void requestRegenerate();
    bool regenerateBlocking();
    bool busy() const { return pending_.valid() || regenQueued_; }
    void pollAsync();

    // frame
    void update(double dt, const FBHairLights& lights);
    glm::mat4 headModel() const { return headM_; }
    void drawDepthPrepass(const glm::mat4& view, const glm::mat4& proj) { renderer_.drawScalpDepthPrepass(view, proj, headM_); }
    void draw(const glm::mat4& view, const glm::mat4& proj, const glm::vec3& camPos, const glm::vec2& viewport,
              const FBHairLights& lights);
    void bindVolume(GLuint unit) const { renderer_.bindLightVolume(unit); }
    glm::vec3 volumeMin() const { return renderer_.volumeMin() + carryShift(); }
    glm::vec3 volumeMax() const { return renderer_.volumeMax() + carryShift(); }
    bool ready() const { return renderer_.loaded(); }
    void resetPose();

    // persistence & licensing
    bool saveBundle(const std::string& dir, const nlohmann::json& appState, std::string& err, bool commercialOnly = false);
    bool loadBundle(const std::string& dir, nlohmann::json& appStateOut, std::string& err);
    bool exportStrandsOBJ(const std::string& path, std::string& err) const;

    // ---- manual (guide-driven, XGen-style) grooming: fbhair/ManualGroom.hpp
    // In manual mode every regenerate builds `manualDoc` (descriptions, guides, modifiers) instead of the procedural
    // StyleSpec; picking a preset style leaves manual mode. The render path (GPU strands, simulation) is the same.
    fbh::ManualGroomDoc manualDoc;
    bool manualMode() const { return manualMode_; }
    void enterManualMode();                  // starts an empty document when there is none
    void exitManualMode();                   // back to the procedural StyleSpec (regenerates)
    const fbh::GroomSurface* groomSurface(); // head surface for guides / painting (rebuilt with the head)
    // live GPU preview: re-derive the driver guides from manualDoc's current guides and re-skin every render strand
    // on the GPU (no regeneration). False when guides were added / removed since the last build (regenerate then).
    bool previewManualGuides();
    bool manualPreviewValid() const;
    const std::vector<fbh::ManualDescStats>& manualStats() const { return manualStats_; }
    const std::vector<std::string>& manualWarnings() const { return manualWarnings_; }
    uint64_t manualBuildCount() const { return manualBuilds_; }
    bool saveManualDoc(const std::string& path, std::string& err) const;
    bool loadManualDoc(const std::string& path, std::string& err);

    // quality: 0 interactive (30+ FPS), 1 balanced, 2 full hero
    void setQuality(int q);
    int quality() const { return quality_; }

    // UI. lightPreset: in/out preset index; outSwitchSubjectIdx: >=0 if user chose another registered character.
    bool drawUI(int& lightPreset, int* outSwitchSubjectIdx = nullptr);

    // public state
    fbh::StyleSpec spec;
    fbh::GroomSettings settings;
    fbh::SimParams simParams;
    FBHeadAnim anim;
    bool physicsOn = false;
    // Where the upper body is (rest world -> world), set each frame while a body carries the head; hair then lies on the
    // shoulders as they are posed. Without a body the bust moves with the head.
    void setTorso(const glm::mat4* m) { torsoOn_ = m != nullptr; if (m) torso_ = *m; }
    // Points on the posed trunk and the clothes (world space), wanted only for moving hair that reaches the shoulders.
    bool wantsTorsoSurface() const { return physicsOn && torsoReach_; }
    std::vector<glm::vec3>& torsoSkin() { torsoFresh_ = true; return torsoSkin_; }
    std::vector<glm::vec3>& torsoCloth() { torsoFresh_ = true; return torsoCloth_; }
    // The simulation rests while nothing moves (no cost, and the refined still picture can settle).
    bool hairAsleep() const { return !physicsOn || asleep_; }
    bool hairSettling() const { return physicsOn && !asleep_ && !driven_ && simParams.windSpeed <= 0.0f; }
    void wakeHair() { asleep_ = false; stillFor_ = 0.0; driven_ = false; }
    void pushHair(const glm::vec3& velocity) { joinSim(true); sim_.push(velocity); physicsOn = true; wakeHair(); }
    const FBSubject* subject() const { return subject_.id.empty() ? nullptr : &subject_; }
    const std::vector<FBSubject>& registry() const { return registry_; }
    const fbh::Groom& groom() const { return groom_; }
    const fbh::HeadModel& head() const { return head_; }
    const fbh::HairSim& sim() const { return sim_; }
    void setSimAudit(bool every) { sim_.alwaysAudit = every; }
    FBHairRenderer& renderer() { return renderer_; }
    std::string status;
    double lastGenMs = 0.0;
    std::array<double, 7> uploadProfile{};   // joinSim, volume, head SDF, renderer upload, sim init, guides, total (ms)
    double lastSimMs = 0.0;
    int volumeEveryN = 3;
    bool asyncSim = true;

private:
    void applySubjectPigment(fbh::StyleSpec& s) const;
    void uploadGroom(std::shared_ptr<HairUploadPrep> prep = nullptr);
    glm::mat4 animatedHead(double t) const;

    FBSubject subject_;
    std::vector<FBSubject> registry_;
    std::vector<FBBlockedMesh> blocked_;
    fbh::HeadModel head_;
    fbh::Groom groom_;
    fbh::HairSim sim_;
    FBHairRenderer renderer_;
    // the worker returns the groom AND its GL-free renderer arrays (FBHairRenderer::prepare), so the frame that
    // receives it only uploads buffers. `generation` tags each job; a job superseded by a newer request is still applied
    // in order (requests queue, Phase 16), never out of order.
    struct GenResult {
        fbh::Groom groom;
        std::shared_ptr<HairUploadPrep> prep;
        uint64_t generation = 0;
        std::shared_ptr<fbh::ManualBuildResult> manual;   // manual builds: binding + per-description stats
    };
    void adoptManualResult(const std::shared_ptr<fbh::ManualBuildResult>& m);
    bool manualMode_ = false;
    std::shared_ptr<fbh::GroomSurface> surface_;
    uint64_t surfaceHeadHash_ = 0;
    size_t surfaceHeadVerts_ = 0;
    bool surfaceDirty_ = true;
    fbh::ManualBinding manualBinding_;
    std::vector<fbh::ManualDescStats> manualStats_;
    std::vector<std::string> manualWarnings_;
    uint64_t manualBuilds_ = 0;
    std::future<GenResult> pending_;
    uint64_t generation_ = 0;
    bool headSdfUploaded_ = false;
    std::shared_ptr<HairUploadPrep> pendingPrep_;
    bool regenQueued_ = false;    // a regenerate requested while pending_ was running (Phase 16)
    void startWorker();
    void stopWorker();
    void submitSimJob(std::function<void()> fn);
    bool joinSim(bool block = true);
    glm::mat4 headM_{1.0f};
    glm::mat4 drawM_{1.0f};      // the head pose the uploaded guides belong to: behind headM_ while a step is still running
    glm::vec3 carryShift() const { return drawM_ == headM_ ? glm::vec3(0.0f) : glm::vec3(headM_ * glm::vec4(head_.C, 1.0f)) - glm::vec3(drawM_ * glm::vec4(head_.C, 1.0f)); }
    glm::mat4 simM_{1.0f};
    double simAccumDt_ = 0.0;
    glm::mat4 torso_{1.0f}, lastTorso_{1.0f};
    bool previewing_ = false;        // a comb stroke is shown that the groom does not have yet
    bool torsoOn_ = false, torsoReach_ = false, torsoFresh_ = false;
    std::vector<glm::vec3> torsoSkin_, torsoCloth_;
    fbh::TorsoSurface trunk_;                              // of this frame; the simulation gets a copy with each step
    std::vector<glm::vec3> shownX_, layX_;                   // the last finished step, and it laid on this frame's clothes
    std::vector<glm::quat> shownQ_;
    std::vector<glm::vec4> shownC_, layC_;
    void step(double dt, const FBHairLights& lights);
    void layOnTorso();
    bool asleep_ = false;
    bool driven_ = false;         // the head, the body or the wind moved the hair in the last frame
    double stillFor_ = 0.0;       // seconds the head has been at rest
    float moving_ = 1.0f;         // share of the guide points still moving after the last step
    fbh::SimParams lastParams_{};
    std::thread simThread_;
    std::mutex simMtx_;
    std::condition_variable simCv_, simDoneCv_;
    std::function<void()> simTask_;
    bool simBusy_ = false;
    bool simHasResult_ = false;
    bool simStop_ = false;
    std::atomic<bool> volComputed_{false};
    // Persistent LightVol worker eliminates per-5-frame pthread_create/join OS scheduling spikes
    std::thread volThread_;
    std::mutex volMtx_;
    std::condition_variable volCv_, volDoneCv_;
    std::function<void()> volTask_;
    bool volBusy_ = false;
    bool volHasResult_ = false;
    bool volStop_ = false;
    std::vector<glm::vec3> volSnap_;
    void submitVolJob(std::function<void()> fn);
    void pollVolumeJob(bool wait);
    std::string cacheDir_;
    int quality_ = 1;
    long frame_ = 0;
    bool volumeDirty_ = true;
    glm::vec3 lastKey_{0.0f};
};

} // namespace fb
