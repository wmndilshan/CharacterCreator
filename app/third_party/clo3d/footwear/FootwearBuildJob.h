#pragma once
// Footwear construction off the main thread, following OutfitBuildJob (docs/engineering/ASYNC_OUTFIT_BUILD.md): the worker owns
// what it writes, reads only the immutable bind-pose body, never touches OpenGL, reports progress through atomics, can be
// cancelled between fitting chunks, and hands its result over once on the main thread.
//
// Fitting always happens in the bind pose, on the worker's own collider, so a footwear build does not depend on, or disturb, the
// pose or collider of the garment simulation. FootwearSession transfers the fitted sock to the current pose.
#include "FootwearFactory.h"
#include "SockGarments.h"
#include <atomic>
#include <chrono>
#include <memory>
#include <mutex>
#include <thread>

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

class FootwearBuildJob {
public:
    enum class State { Idle = 0, Building = 1, Ready = 2, Failed = 3, Cancelled = 4 };

    FootwearBuildJob() = default;
    FootwearBuildJob(const FootwearBuildJob&) = delete;
    FootwearBuildJob& operator=(const FootwearBuildJob&) = delete;
    ~FootwearBuildJob() { cancel(); }

    // Starts a build, cancelling any running one. `body` must outlive the job and stay unchanged (the session's bind pose).
    void start(const FootwearDefinition& def, const CharacterAsset& body) {
        cancel();
        cancel_ = false;
        progress_ = 0.0f;
        state_ = State::Building;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            phase_ = "starting";
            result_ = FootwearBuild{};
            error_.clear();
        }
        const CharacterAsset* bodyPtr = &body;
        worker_ = std::thread([this, def, bodyPtr]() {
            FootwearBuild out = FootwearBuilder::build(def, *bodyPtr, [this](const char* phase, float f) {
                { std::lock_guard<std::mutex> lock(mutex_); phase_ = phase; }
                progress_ = f;
                return !cancel_.load();
            });
            std::lock_guard<std::mutex> lock(mutex_);
            if (cancel_) { state_ = State::Cancelled; error_ = "cancelled"; return; }
            if (!out.ok()) { error_ = out.error; state_ = State::Failed; return; }
            result_ = std::move(out);
            state_ = State::Ready;
        });
    }
    void cancel() {
        if (worker_.joinable()) {
            cancel_ = true;
            worker_.join();
        }
    }
    void requestCancel() { cancel_ = true; }
    State state() const { return state_.load(); }
    bool busy() const { return state_ == State::Building; }
    float progress() const { return progress_.load(); }
    std::string phase() const { std::lock_guard<std::mutex> lock(mutex_); return phase_; }

    bool take(FootwearBuild& out) {
        if (state_ != State::Ready) return false;
        if (worker_.joinable()) worker_.join();
        std::lock_guard<std::mutex> lock(mutex_);
        out = std::move(result_);
        result_ = FootwearBuild{};
        state_ = State::Idle;
        return true;
    }
    std::string acknowledge() {
        if (worker_.joinable() && state_ != State::Building) worker_.join();
        std::lock_guard<std::mutex> lock(mutex_);
        state_ = State::Idle;
        return error_;
    }

private:
    std::thread worker_;
    std::atomic<State> state_{State::Idle};
    std::atomic<float> progress_{0.0f};
    std::atomic<bool> cancel_{false};
    mutable std::mutex mutex_;
    std::string phase_, error_;
    FootwearBuild result_;
};

} // namespace clo3d
