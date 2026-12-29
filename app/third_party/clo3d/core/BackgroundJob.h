#pragma once
// One background computation at a time, owned by the main thread (phase 16; docs/engineering/ASYNC_FINAL_FIT.md).
//
// The lifecycle shared by the document outfit build, the saree outfit build and the final fit. It was introduced for the
// document build in phase 15 and moved here unchanged. Rules:
//   * Creation: start() replaces whatever ran before. The body owns (by value) everything it reads or writes; the main
//     thread keeps no reference to it, so there is no shared mutable state apart from the Run.
//   * Identity: every start is a Run of its own, carrying the Owner (the state of the application it was started for). The
//     job does not judge the owner: the caller compares it when the result is ready and discards a stale one.
//   * States: Idle -> Building -> Ready | Failed | Cancelled -> (take / acknowledge) Idle.
//   * Cancellation is cooperative: the body asks Run::report() / cancelRequested() at points where it can stop.
//     requestCancel() leaves the job Building until the body has stopped. cancel() ends the job for the main thread at
//     once: the worker is retired and stops by itself, its result dies with its Run and can reach nothing.
//   * Bounded: at most kMaxRetired retired workers per job; beyond that the oldest is waited for. No thread is detached:
//     the destructor joins all of them.
//   * Failure: an exception ends the job as Failed. Leaving the thread it would terminate the application and with it the
//     user's unsaved work.
// Test hook: called on the worker at "begin", at "publish" (result computed, not visible yet) and wherever the body calls
// Run::point(), so tests can hold a job at a known point instead of sleeping. Unset in the application.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <exception>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace clo3d {

enum class BackgroundJobState { Idle = 0, Building = 1, Ready = 2, Failed = 3, Cancelled = 4 };

template <class Result, class OwnerT>
class BackgroundJob {
public:
    using State = BackgroundJobState;
    using Owner = OwnerT;
    using Clock = std::chrono::steady_clock;

    class Run;
    using TestHook = std::function<void(const char* point, const Run& run)>;

    // One computation. The worker holds a reference, so it stays valid however long the worker takes to stop.
    class Run {
    public:
        bool cancelRequested() const { return cancel_.load(); }
        // Worker: publishes progress. False = stop now.
        bool report(const char* phase, float fraction) {
            {
                std::lock_guard<std::mutex> lock(mutex_);
                if (phase_ != phase) {
                    phaseTimes_.push_back({phase_, std::chrono::duration<double>(Clock::now() - started_).count()});
                    phase_ = phase;
                }
            }
            progress_ = fraction;
            return !cancel_.load();
        }
        // Worker: a test point (see above).
        void point(const char* name) {
            if (!hook_) return;
            ++points_[name];
            hook_(name, *this);
        }
        // For the hook, on the worker: how often `name` has been reached, this time included.
        int pointCount(const std::string& name) const { const auto it = points_.find(name); return it == points_.end() ? 0 : it->second; }
        const Owner& owner() const { return owner_; }
    private:
        friend class BackgroundJob;
        std::atomic<State> state_{State::Idle};
        std::atomic<float> progress_{0.0f};
        std::atomic<bool> cancel_{false}, finished_{false};
        mutable std::mutex mutex_;   // phase_, phaseTimes_, error_, result_, milliseconds_, ended_
        std::string phase_, error_;
        std::vector<std::pair<std::string, double>> phaseTimes_;
        Result result_{};
        double milliseconds_ = 0.0;
        Clock::time_point ended_{};
        Owner owner_{};              // these three are set before the worker starts
        TestHook hook_;
        Clock::time_point started_{};
        std::map<std::string, int> points_;   // worker only
    };
    static constexpr size_t kMaxRetired = 2;

    BackgroundJob() = default;
    BackgroundJob(const BackgroundJob&) = delete;
    BackgroundJob& operator=(const BackgroundJob&) = delete;
    ~BackgroundJob() {
        cancel();
        for (Retired& r : retired_) r.worker.join();
    }

    // body: bool(Run&, Result& out, std::string& error); false = failed (or stopped, if a cancel was requested).
    template <class Body>
    void start(Owner owner, Body body) {
        cancel();
        run_ = std::make_shared<Run>();
        run_->phase_ = "starting";
        run_->owner_ = std::move(owner);
        run_->hook_ = testHook_;
        run_->started_ = Clock::now();
        run_->state_ = State::Building;
        try {
            worker_ = std::thread([run = run_, b = std::move(body)]() mutable {
                work(*run, b);
                run->finished_ = true;
            });
        } catch (const std::system_error& e) {   // the system refused another thread
            run_->error_ = std::string("THREAD_UNAVAILABLE: ") + e.what();
            run_->finished_ = true;
            run_->state_ = State::Failed;
        }
    }

    // Ends the job for the main thread (Cancelled) and returns; see above. lastCancelMilliseconds(): time spent here.
    void cancel() {
        const auto t0 = Clock::now();
        reap(false);
        if (!worker_.joinable()) return;
        run_->cancel_ = true;
        const bool building = run_->state_ == State::Building;
        if (run_->finished_) worker_.join();
        else {
            retired_.push_back({std::move(worker_), run_});
            reap(true);
        }
        if (building) {   // over for everyone but its worker
            auto over = std::make_shared<Run>();
            over->owner_ = run_->owner_;
            over->error_ = "cancelled";
            over->cancel_ = true;
            over->state_ = State::Cancelled;
            run_ = std::move(over);
        }
        lastCancelMs_ = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
    }
    // The job ends as Cancelled, also if its result was just finished but not taken: publishing uses the same lock.
    void requestCancel() {
        std::lock_guard<std::mutex> lock(run_->mutex_);
        run_->cancel_ = true;
        if (run_->state_ == State::Ready) { run_->state_ = State::Cancelled; run_->error_ = "cancelled"; run_->result_ = Result{}; }
    }
    bool cancelRequested() const { return run_->cancel_.load(); }
    double lastCancelMilliseconds() const { return lastCancelMs_; }
    void setTestHook(TestHook hook) { testHook_ = std::move(hook); }   // applies to jobs started afterwards

    // Joins cancelled workers that have ended, which frees their memory. Never waits. Call it regularly.
    void collect() { reap(false); }
    // Cancelled workers that have not ended yet.
    size_t stoppingWorkers() const {
        return static_cast<size_t>(std::count_if(retired_.begin(), retired_.end(), [](const Retired& r) { return !r.run->finished_; }));
    }
    size_t workers() const { return stoppingWorkers() + (worker_.joinable() && !run_->finished_ ? 1 : 0); }

    State state() const { return run_->state_.load(); }
    bool busy() const { return state() == State::Building; }
    // Running, or ended and not yet taken / acknowledged.
    bool pending() const { return state() != State::Idle; }
    float progress() const { return run_->progress_.load(); }
    std::string phase() const { std::lock_guard<std::mutex> lock(run_->mutex_); return run_->phase_; }
    std::vector<std::pair<std::string, double>> phaseTimes() const { std::lock_guard<std::mutex> lock(run_->mutex_); return run_->phaseTimes_; }
    std::string error() const { std::lock_guard<std::mutex> lock(run_->mutex_); return run_->error_; }
    double seconds() const { return std::chrono::duration<double>(Clock::now() - run_->started_).count(); }
    double buildMilliseconds() const { std::lock_guard<std::mutex> lock(run_->mutex_); return run_->milliseconds_; }
    Clock::time_point endedAt() const { std::lock_guard<std::mutex> lock(run_->mutex_); return run_->ended_; }
    Owner owner() const { return run_->owner_; }

    // Moves the finished result out (Ready -> Idle). False if there is none.
    bool take(Result& out) {
        if (state() != State::Ready) return false;
        if (worker_.joinable()) worker_.join();
        std::lock_guard<std::mutex> lock(run_->mutex_);
        out = std::move(run_->result_);
        run_->result_ = Result{};
        run_->state_ = State::Idle;
        return true;
    }
    // Acknowledges a failed / cancelled job (-> Idle) and returns its error.
    std::string acknowledge() {
        if (worker_.joinable() && state() != State::Building) worker_.join();
        std::lock_guard<std::mutex> lock(run_->mutex_);
        run_->state_ = State::Idle;
        run_->result_ = Result{};   // a result nobody wants
        return run_->error_;
    }

private:
    struct Retired { std::thread worker; std::shared_ptr<Run> run; };

    // On the worker thread. Touches only the run and the body.
    template <class Body>
    static void work(Run& run, Body& body) {
        Result r{};
        std::string error;
        bool ok = false;
        try {
            run.point("begin");
            ok = body(run, r, error);
            run.point("publish");
        } catch (const std::exception& e) {
            ok = false;
            error = std::string("BUILD_EXCEPTION: ") + e.what();
        } catch (...) {
            ok = false;
            error = "BUILD_EXCEPTION: unknown error";
        }
        std::lock_guard<std::mutex> lock(run.mutex_);
        run.ended_ = Clock::now();
        run.milliseconds_ = std::chrono::duration<double, std::milli>(run.ended_ - run.started_).count();
        if (run.cancel_) { run.error_ = "cancelled"; run.state_ = State::Cancelled; return; }
        if (!ok) { run.error_ = error; run.state_ = State::Failed; return; }
        run.result_ = std::move(r);
        run.state_ = State::Ready;
    }
    // Joins the cancelled workers that have ended; waits only for those beyond kMaxRetired (`limited`), oldest first.
    void reap(bool limited) {
        for (size_t i = 0; i < retired_.size();) {
            if (retired_[i].run->finished_ || (limited && retired_.size() > kMaxRetired)) {
                retired_[i].worker.join();
                retired_.erase(retired_.begin() + static_cast<std::ptrdiff_t>(i));
            } else ++i;
        }
    }

    std::shared_ptr<Run> run_ = std::make_shared<Run>();
    std::thread worker_;
    std::vector<Retired> retired_;
    double lastCancelMs_ = 0.0;
    TestHook testHook_;
};

}   // namespace clo3d
