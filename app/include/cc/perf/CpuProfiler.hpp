#pragma once
// CPU frame-stage profiler.
//
// CC_PERF_SCOPE("body.pose") times the enclosing block on the main thread and adds it to that stage's total for
// the current frame; frameEnd() commits every stage's per-frame total to a ring of the last kHistory frames, so a
// report gives per-frame mean / median / P95 / P99 / worst, how often the stage ran, and the share of frames it
// ran in at all (a stage that only runs when its input changed shows up as "active in 30 % of frames").
//
// Stage names are dotted paths and a parent's time includes its children ("body.update" contains "body.pose").
// Cost: two steady_clock reads per scope (QueryPerformanceCounter on Windows), no locks, no allocation after the
// stage was first seen. Scopes entered on other threads are ignored, so OpenMP regions are timed by the scope
// that encloses them on the main thread.
//
// The editor also counts heap allocations (AllocCounter.cpp replaces global operator new); other programs that
// link this library report zero allocations.
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace cc::perf {

constexpr int kMaxStages = 96;
constexpr int kHistory = 4096;   // frames kept for percentiles (about 13 s at 300 fps, 3 min at 20 fps)

using Clock = std::chrono::steady_clock;

// Register (once) and return the id of a stage. Thread-safe; meant to be cached in a function-local static.
int stageId(const char* name);

// The profiler only records scopes on the thread that called setMainThread() (the render/UI thread).
void setMainThread();
bool onMainThread();

void addStageTime(int id, double ms, std::uint64_t allocs = 0);
void addStageBytes(int id, std::uint64_t bytes);   // data volume attributed to a stage this frame (GPU uploads)

// Allocation counters, incremented by the editor's operator new replacement.
extern std::atomic<std::uint64_t> gAllocCount;
extern std::atomic<std::uint64_t> gAllocBytes;
extern std::atomic<bool> gAllocCounting;

class Scope {
public:
    explicit Scope(int id) : id_(onMainThread() ? id : -1) {
        if (id_ >= 0) {
            a0_ = gAllocCount.load(std::memory_order_relaxed);
            t0_ = Clock::now();
        }
    }
    ~Scope() {
        if (id_ >= 0)
            addStageTime(id_, std::chrono::duration<double, std::milli>(Clock::now() - t0_).count(),
                         gAllocCount.load(std::memory_order_relaxed) - a0_);
    }
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;

private:
    int id_;
    std::uint64_t a0_ = 0;
    Clock::time_point t0_{};
};

// Times consecutive sections of one flat block: lap(id) charges the time since the previous lap (or construction)
// to stage id. Used for the main loop, where the sections are not separate scopes.
class Lap {
public:
    Lap() : a_(gAllocCount.load(std::memory_order_relaxed)), t_(Clock::now()) {}
    void lap(int id) {
        const Clock::time_point now = Clock::now();
        const std::uint64_t a = gAllocCount.load(std::memory_order_relaxed);
        if (onMainThread()) addStageTime(id, std::chrono::duration<double, std::milli>(now - t_).count(), a - a_);
        t_ = now;
        a_ = a;
    }

private:
    std::uint64_t a_;
    Clock::time_point t_;
};

// Close the current frame: frameMs is the full frame interval (present to present); mainCpuMs the main thread's CPU
// time over the same interval (-1 = unknown); faults the process page faults over it.
void frameEnd(double frameMs, double mainCpuMs = -1.0, std::uint64_t faults = 0);
void reset();

struct StageStats {
    std::string name;
    int activeFrames = 0;        // frames in which the stage ran at least once
    double meanMs = 0.0;         // over all frames in the window (0 where it did not run)
    double meanActiveMs = 0.0;   // over the frames in which it ran
    double p50Ms = 0.0, p95Ms = 0.0, p99Ms = 0.0, maxMs = 0.0;
    double callsPerFrame = 0.0;
    double bytesPerFrame = 0.0;
    double allocsPerFrame = 0.0;   // heap allocations made while the stage ran (all threads)
};

struct Report {
    int frames = 0;
    double frameMeanMs = 0.0, frameP50Ms = 0.0, frameP95Ms = 0.0, frameP99Ms = 0.0, frameMaxMs = 0.0;
    double allocsPerFrame = 0.0, allocsP99 = 0.0, allocBytesPerFrame = 0.0;
    bool allocCounting = false;
    std::vector<StageStats> stages;   // registration order
    // the slowest frames of the window, each with its own breakdown (stages over 0.5 ms), slowest first
    struct SlowFrame {
        double frameMs = 0.0, mainCpuMs = -1.0;
        std::uint64_t faults = 0;
        std::uint32_t allocs = 0;
        std::vector<std::pair<std::string, double>> stages;
    };
    std::vector<SlowFrame> slowest;
};

Report report();

// Percentile helper used by report() and the unit test (nearest-rank on a copy; q in [0, 1]).
double percentile(std::vector<double> v, double q);

}  // namespace cc::perf

#define CC_PERF_CAT2(a, b) a##b
#define CC_PERF_CAT(a, b) CC_PERF_CAT2(a, b)
#define CC_PERF_SCOPE(name)                                                                  \
    static const int CC_PERF_CAT(cc_perf_id_, __LINE__) = ::cc::perf::stageId(name);          \
    ::cc::perf::Scope CC_PERF_CAT(cc_perf_scope_, __LINE__)(CC_PERF_CAT(cc_perf_id_, __LINE__))
