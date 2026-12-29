#pragma once
// Footwear construction off the main thread, following OutfitBuildJob (docs/engineering/ASYNC_OUTFIT_BUILD.md): the worker owns
// what it writes, reads only the immutable bind-pose body, never touches OpenGL, reports progress through atomics, can be
// cancelled between fitting chunks, and hands its result over once on the main thread.
//
// Fitting always happens in the bind pose, on the worker's own collider, so a footwear build does not depend on, or disturb, the
// pose or collider of the garment simulation. FootwearSession transfers the fitted sock to the current pose.
#include "../core/BackgroundJob.h"
#include "FootwearFactory.h"
#include "SockGarments.h"
#include <chrono>
#include <functional>
#include <memory>

namespace clo3d {

struct FootwearBuild {
    FootwearDefinition definition;
    std::string error;
    FootwearAssembly assembly;
    std::shared_ptr<SockBuild> sock;
    std::shared_ptr<DeformableBodyCollider> sockCollider;   // keeps the fitted simulation's collider alive
    std::shared_ptr<GarmentSimulation> fittedSock;
    FitReport sockFit;
    double rigidMilliseconds = 0.0, sockBuildMilliseconds = 0.0, sockFitMilliseconds = 0.0;
    bool ok() const { return error.empty(); }
};

class FootwearBuilder {
public:
    using Progress = std::function<bool(const char* phase, float fraction)>;   // returns false to cancel

    // Everything from a definition and the immutable bind-pose body.
    static FootwearBuild build(const FootwearDefinition& def, const CharacterAsset& body, const Progress& progress = {}) {
        using Clock = std::chrono::steady_clock;
        auto report = [&](const char* phase, float f) { return !progress || progress(phase, f); };
        auto since = [](Clock::time_point t) { return std::chrono::duration<double, std::milli>(Clock::now() - t).count(); };
        FootwearBuild b;
        b.definition = def;
        if (!report("measuring the feet", 0.02f)) { b.error = "cancelled"; return b; }
        const auto t0 = Clock::now();
        b.assembly = FootwearFactory::build(def, body.renderMesh, body.rig);
        b.rigidMilliseconds = since(t0);
        if (!b.assembly.ok) { b.error = b.assembly.error; return b; }
        if (!def.hasSock()) { report("done", 1.0f); return b; }
        if (!report("sock pattern", 0.2f)) { b.error = "cancelled"; return b; }
        const auto t1 = Clock::now();
        b.sock = std::make_shared<SockBuild>(SockGarments::build(def.sock, def.sockFit, def.sockDesign, body.renderMesh, body.rig));
        b.sockBuildMilliseconds = since(t1);
        if (!b.sock->ok) { b.error = "sock: " + b.sock->error; return b; }
        b.sockCollider = std::make_shared<DeformableBodyCollider>();
        if (!buildBodyCollider(*b.sockCollider, body, true)) { b.error = "sock: body collider could not be built"; return b; }
        b.sockCollider->snapToCurrent();
        b.fittedSock = std::make_shared<GarmentSimulation>();
        if (!b.fittedSock->setupSewn(b.sock->sewn, *b.sockCollider, b.sock->sim)) { b.error = "sock: simulation setup failed"; return b; }
        b.fittedSock->beginFit(b.sock->fit);
        const auto t2 = Clock::now();
        while (b.fittedSock->advanceFit(10)) {
            if (!report("fitting the sock", 0.25f + 0.7f * b.fittedSock->fitProgress())) { b.error = "cancelled"; return b; }
        }
        b.sockFit = b.fittedSock->finishFit();
        b.sockFitMilliseconds = since(t2);
        if (!b.sockFit.finite) { b.error = "sock: fit produced non-finite positions"; return b; }
        b.sock->computeRetention(*b.fittedSock, *b.sockCollider);
        report("done", 1.0f);
        return b;
    }
};

// The lifecycle is BackgroundJob's (phase 16).
class FootwearBuildJob : public BackgroundJob<FootwearBuild, uint64_t> {
public:
    // Starts a build, cancelling any running one. `body` must outlive the job and stay unchanged (the session's bind pose).
    void start(const FootwearDefinition& def, const CharacterAsset& body) {
        BackgroundJob::start(++started_, [def, body = &body](Run& run, FootwearBuild& out, std::string& error) {
            out = FootwearBuilder::build(def, *body, [&run](const char* phase, float f) { return run.report(phase, f); });
            error = out.error;
            return out.ok();
        });
    }
private:
    uint64_t started_ = 0;
};

} // namespace clo3d
