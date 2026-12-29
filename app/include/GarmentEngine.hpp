#pragma once
// in-app garment engine (clo3d, vendored in third_party/clo3d).
//
// The wardrobe is ONE clo3d outfit document (garmentKind "outfit"): garment instances built from clo3d's parametric
// generators or from free-form 2D patterns (pieces, curved edges, notches, seams, placement), a fabric library (visual +
// physical preset) and per-instance layers. Every edit is a clo3d design command (doc::applyDesignCommand, the same
// language as clo3d's desktop pattern editor, engine CLI and agent tools), so the editor UI, the automation bridge and
// the AI agent all change garments the same way, with undo/redo.
//
// Fitting runs on a worker thread against the character's own SMPL shape (the creator's betas):
//   outfit::plan -> outfit::assemble (inner layers fitted first) -> XPBD sew + fit -> settle into the display pose
//   -> per-instance split -> CPU surface binding (BodySystem::bindGarmentCpu).
// The main thread only takes the finished result and uploads it (BodySystem::adoptEngineGarments). Render-only edits
// (fabric colour, roughness) never refit: they are applied to the displayed garments immediately.
#include <nlohmann/json.hpp>
#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace clo3d {
class GarmentSimulation;
class DeformableBodyCollider;
}  // namespace clo3d

namespace fb {

struct BodyGarment;

// Phase 20 upgrade: 3D seam lines (colour-matched to 2D Pattern Window) & clo3d GarmentDetails mesh
struct SeamEdge3D {
    uint32_t a = 0, b = 0;
    uint32_t seam = 0;
};

struct GarmentDetailMesh {
    std::vector<float> pos, nrm, col;
    std::vector<uint32_t> idx;
    std::vector<uint32_t> anchorVert;   // nearest vertex in EngineGarmentPart::pos
    std::vector<float> anchorOff;       // offset (world m) from anchorVert in settled pose
};

// One fitted garment instance (CPU, produced on the worker).
struct EngineGarmentPart {
    std::string instanceId, name, kind, fabricId;
    int layer = 0;
    bool dynamic = true;                 // real-time XPBD cloth simulation (every outer/mid garment; tight briefs stay bound)
    float color[3] = {0.5f, 0.5f, 0.5f}, roughness = 0.85f, sheen = 0.35f, weaveStrength = 0.0f, weaveScaleMm = 1.0f;
    float density = 0.16f, stretchStiffness = 1500.0f, bendingStiffness = 4e-6f, friction = 0.30f;
    int weave = 0;
    int clothPattern = 0;
    float patternColor[3] = {0.92f, 0.92f, 0.94f};
    float patternScaleCm = 2.5f;
    float patternAngleDeg = 0.0f;
    float foldShading = 0.55f;
    size_t simVertexBegin = 0, simVertexEnd = 0;
    struct SareeVisual {
        bool enabled = false;
        int family = 0;
        float bodyColor[3] = {0.55f, 0.06f, 0.12f};
        float secondaryColor[3] = {0.85f, 0.45f, 0.10f};
        float borderColor[3] = {0.20f, 0.05f, 0.25f};
        float palluColor[3] = {0.45f, 0.05f, 0.10f};
        float zariColor[3] = {0.86f, 0.68f, 0.30f};
        float layout[4] = {5.0f, 0.95f, 4.1f, 0.0f};
        float widths[4] = {0.10f, 0.012f, 0.015f, 0.12f};
        float motif[4] = {0.045f, 0.12f, 0.8f, 1.0f};
        float options[4] = {0.0f, 2.0f, 1.0f, 1.0f};
    } saree;
    std::vector<float> pos, fitPos, uv; // settled (display pose), fit pose (same particle order), pattern-space metres
    std::vector<uint32_t> idx;
    std::vector<int> panel;              // per vertex: index into panelNames
    std::vector<float> strain;           // per vertex: largest stretch of its edges vs the flat pattern (settled pose)
    std::vector<std::string> panelNames;
    std::vector<SeamEdge3D> seamEdges;
    GarmentDetailMesh details;
    nlohmann::json metrics;
};

struct EngineFitResult {
    bool ok = false;
    std::string errorCode, error;
    uint64_t revision = 0;               // document revision the fit was made from
    std::string buildKey;
    std::string quality = "final";
    float betas[10] = {0};
    float regionMm[11] = {0};
    std::vector<EngineGarmentPart> parts;
    std::vector<float> body, fitBody;    // SMPL 6890 x 3 in the display pose / fit pose
    nlohmann::json report;
    // filled on the worker by the bind hook (BodySystem::bindGarmentCpu), consumed on the main thread
    std::vector<std::shared_ptr<BodyGarment>> bound;
    std::shared_ptr<clo3d::DeformableBodyCollider> liveCollider;
    std::shared_ptr<clo3d::GarmentSimulation> liveSim;
};

class GarmentEngine {
public:
    GarmentEngine();
    ~GarmentEngine();
    GarmentEngine(const GarmentEngine&) = delete;
    GarmentEngine& operator=(const GarmentEngine&) = delete;

    // clo3dAssetDir: directory holding avatars/smpl (assets/clo3d). Cheap; the body loads on first use.
    bool init(const std::string& clo3dAssetDir, std::string& err);
    // Optional: directory for finished fits keyed by (document build key, body shape, quality). A request whose key is
    // cached skips the simulation (undo/redo back to a fitted state, project reload); only the binding is redone.
    void setCacheDir(const std::string& dir) { cacheDir_ = dir; }
    bool ready() const { return ready_; }

    // ---- document ----
    // A clo3d design command ({"op": ..., ...}). Returns {ok, summary, created, issues, error_code, error, refit}.
    // refit = the change alters construction or physics (a fit is needed); false = render-only, already applied.
    nlohmann::json command(const nlohmann::json& cmd, bool dryRun = false);
    nlohmann::json commands(const nlohmann::json& list);   // atomic batch (all or nothing, one undo step)
    bool undo();
    bool redo();
    bool canUndo() const;
    bool canRedo() const;
    void resetDocument();                                  // empty outfit with the default fabric library
    nlohmann::json documentJson() const;                   // full clo3d document (schema v4)
    bool loadDocumentJson(const nlohmann::json& j, std::string& err);
    uint64_t revision() const;
    uint64_t version() const { return version_.load(); }   // bumps on every change (UI / bridge polling)

    // ---- views (read-only) ----
    nlohmann::json library() const;                        // styles, their parameters (with ranges), templates, fabric presets, ops
    nlohmann::json outfitView() const;                     // instances, layers, fabrics (clo3d outfitView)
    nlohmann::json garmentView(const std::string& instanceId) const;   // parameters + pattern pieces/seams of one instance
    nlohmann::json fabrics() const;
    nlohmann::json lastReport() const;                     // metrics of the last finished fit
    // The outfit's cloth-physics switches [{name, label, value}] (self collision, surface contact, pressed seams, contact
    // friction, joined seams, moving fit, crossing guard, thread stretch; all off by default). Every garment of the
    // outfit is simulated with them; clo3d applies them to pattern garments. Set with the engine command
    // {"op": "set_outfit_simulation", "parameter": <name>, "value": true|false} (undoable, refits).
    nlohmann::json simulationOptions() const;
    // Sewing check of one editable-pattern garment (GarmentSewing.hpp): every seam with both lengths and a status
    // (matched / eased / gathered / mismatch / too_long), the openings, other unsewn edges and suggested seams.
    // Also reachable as the engine command {"op": "sewing_check", "instance"}; {"op": "sew_edges", "instance",
    // "a": {piece, edge}, "b": {piece, edge}, "gather"?} sews two edges named by id or by name (one undo step).
    nlohmann::json sewingCheck(const std::string& instanceId) const;
    std::vector<std::string> instanceIds() const;
    // Front orthographic silhouette of the engine's SMPL avatar (bind pose, pattern frame: x right, y up, metres) as a
    // coverage mask with `cell` metres per texel; (x0, y0) is the world position of texel (0, h-1)'s lower-left corner.
    // The 2D Pattern Window draws it behind the pieces (the pieces' coordinates are in this frame).
    bool avatarSilhouette(float cell, std::vector<uint8_t>& mask, int& w, int& h, float& x0, float& y0);
    // Printable 1:1 sewing pattern (PatternSvg.hpp) of one garment, or of every visible garment when instanceId is empty:
    // stitch and cut lines (per-edge seam allowance), notches, seam marks, grainlines, labels and a 100 mm calibration
    // square, written to `svgPath`. options: sheet_width_mm (marker width, default 1500), tiles (bool: A4 tiles in
    // <svgPath stem>_tiles/), title. Generator garments export their drafted pattern ("approximate": true).
    // Returns {ok, path, width_mm, height_mm, pieces[...], tiles[...], approximate} or {ok:false, error_code, error}.
    nlohmann::json exportPattern(const std::string& instanceId, const std::string& svgPath, const nlohmann::json& options = {});

    // ---- fitting ----
    void setBetas(const float* b10);                       // the character's shape (a change marks the fit stale)
    void setBodyShape(const float* b10, const float* regionMm11, const std::vector<float>& shapedRestVerts);
    // Starts (or restarts) a fit of the current document on the worker. quality "final": the document's own clo3d
    // settings (default: accurate, 8 substeps, 25 mm cloth mesh); "preview": clo3d's interactive quality (4 substeps)
    // on a 35 mm mesh, for live feedback while editing (auto fits). The document itself is never changed by the tier.
    bool requestFit(const std::string& reason = "", const std::string& quality = "final");
    void cancelFit();
    bool fitting() const { return state_.load() == 1; }
    bool fitStale() const;                                 // document or shape changed since the displayed fit
    float progress() const { return progress_.load(); }
    std::string phase() const;
    std::string lastError() const;
    nlohmann::json status() const;
    // Main thread: moves a finished fit out (true once per finished fit).
    bool poll(EngineFitResult& out);
    // Worker hook: turns the fitted parts into bound BodyGarments (CPU only; set by the creator to BodySystem's binder).
    std::function<void(EngineFitResult&)> bindHook;
    // Applies render-only fabric visuals of the current document to already displayed garments (by instance id).
    void applyVisuals(std::vector<BodyGarment>& shown) const;
    bool autoFit = true;                                   // refit automatically after construction edits (debounced)
    double autoFitDelay = 0.35;
    std::string autoFitQuality = "preview";
    void tick(double nowSeconds);                          // main thread: starts debounced auto fits

private:
    struct Impl;
    std::unique_ptr<Impl> d_;
    bool ready_ = false;
    std::atomic<int> state_{0};                            // 0 idle, 1 fitting, 2 ready (result waiting)
    std::atomic<float> progress_{0.0f};
    std::atomic<uint64_t> version_{1};
    // One job per fit request. A superseded or cancelled job is flagged and retired: the UI thread never waits for it
    // (a phase without a cancellation point, e.g. binding, simply finishes in the background); it is joined once done.
    struct Job { std::atomic<bool> cancel{false}, done{false}; std::thread th; };
    std::shared_ptr<Job> job_;
    std::vector<std::shared_ptr<Job>> retired_;
    std::string cacheDir_;
    mutable std::mutex mu_;
    void reapRetired(bool wait = false);
};

}  // namespace fb
