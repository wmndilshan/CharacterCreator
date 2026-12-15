// Unit test for cc::perf (app/include/cc/perf/CpuProfiler.hpp): per-frame stage accounting, percentiles,
// ring wrap-around, the active-frame share and the main-thread filter.
#include "cc/perf/CpuProfiler.hpp"

#include <cmath>
#include <cstdio>
#include <thread>

static int gFail = 0;
#define CHECK(c)                                                         \
    do {                                                                 \
        if (!(c)) { std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); ++gFail; } \
    } while (0)

static bool near(double a, double b, double eps = 1e-3) { return std::abs(a - b) <= eps; }

static const cc::perf::StageStats* find(const cc::perf::Report& r, const char* name) {
    for (const auto& s : r.stages)
        if (s.name == name) return &s;
    return nullptr;
}

int main() {
    using namespace cc::perf;
    // percentile: nearest rank
    CHECK(near(percentile({1, 2, 3, 4}, 0.5), 2));
    CHECK(near(percentile({1, 2, 3, 4}, 1.0), 4));
    CHECK(near(percentile({5}, 0.99), 5));
    CHECK(near(percentile({}, 0.5), 0));
    {
        std::vector<double> v;
        for (int i = 1; i <= 100; ++i) v.push_back(i);
        CHECK(near(percentile(v, 0.99), 99));
        CHECK(near(percentile(v, 0.95), 95));
    }

    setMainThread();
    const int a = stageId("test.a");
    const int b = stageId("test.b");
    CHECK(a >= 0 && b >= 0 && a != b);
    CHECK(stageId("test.a") == a);   // registration is idempotent

    // 10 frames: a runs twice per frame (1 ms + 2 ms), b only on even frames (4 ms)
    reset();
    for (int f = 0; f < 10; ++f) {
        addStageTime(a, 1.0);
        addStageTime(a, 2.0);
        if (f % 2 == 0) addStageTime(b, 4.0);
        addStageBytes(b, 1000);
        frameEnd(16.0 + f);
    }
    Report r = report();
    CHECK(r.frames == 10);
    const StageStats* sa = find(r, "test.a");
    const StageStats* sb = find(r, "test.b");
    CHECK(sa && sb);
    if (sa && sb) {
        CHECK(sa->activeFrames == 10);
        CHECK(near(sa->meanMs, 3.0));
        CHECK(near(sa->callsPerFrame, 2.0));
        CHECK(near(sa->maxMs, 3.0));
        CHECK(sb->activeFrames == 5);
        CHECK(near(sb->meanMs, 2.0));         // 0 on odd frames
        CHECK(near(sb->meanActiveMs, 4.0));
        CHECK(near(sb->bytesPerFrame, 1000.0));
        CHECK(near(sb->maxMs, 4.0));
    }
    CHECK(near(r.frameMaxMs, 25.0));
    CHECK(near(r.frameMeanMs, 20.5));

    // scopes on another thread are ignored
    reset();
    std::thread t([&] {
        CHECK(!onMainThread());
        CC_PERF_SCOPE("test.worker");
    });
    t.join();
    { CC_PERF_SCOPE("test.main"); }
    frameEnd(10.0);
    r = report();
    CHECK(find(r, "test.worker") == nullptr);
    CHECK(find(r, "test.main") != nullptr);

    // allocation attribution per stage
    reset();
    for (int f = 0; f < 4; ++f) {
        addStageTime(a, 1.0, 10);
        addStageTime(a, 1.0, 6);
        frameEnd(5.0);
    }
    r = report();
    sa = find(r, "test.a");
    CHECK(sa && near(sa->allocsPerFrame, 16.0));

    // ring wrap: only the last kHistory frames are reported
    reset();
    for (int f = 0; f < kHistory + 100; ++f) {
        addStageTime(a, f < 100 ? 1000.0 : 1.0);
        frameEnd(f < 100 ? 1000.0 : 5.0);
    }
    r = report();
    CHECK(r.frames == kHistory);
    sa = find(r, "test.a");
    CHECK(sa && near(sa->maxMs, 1.0));
    CHECK(near(r.frameMaxMs, 5.0));

    // reset clears the window
    reset();
    r = report();
    CHECK(r.frames == 0 && r.stages.empty());

    std::printf(gFail ? "perf_profiler_test: %d FAILED\n" : "perf_profiler_test: all passed\n", gFail);
    return gFail ? 1 : 0;
}
