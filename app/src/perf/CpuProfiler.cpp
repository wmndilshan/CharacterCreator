#include "cc/perf/CpuProfiler.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <mutex>
#include <thread>

namespace cc::perf {

std::atomic<std::uint64_t> gAllocCount{0};
std::atomic<std::uint64_t> gAllocBytes{0};
std::atomic<bool> gAllocCounting{false};

namespace {

struct StageRing {
    std::array<float, kHistory> ms{};
    std::array<std::uint16_t, kHistory> calls{};
    std::array<std::uint32_t, kHistory> bytes{};
    std::array<std::uint32_t, kHistory> allocs{};
};

struct State {
    std::mutex regMutex;
    std::atomic<int> count{0};
    std::array<std::string, kMaxStages> names;
    // current frame accumulators (main thread only)
    std::array<double, kMaxStages> curMs{};
    std::array<std::uint32_t, kMaxStages> curCalls{};
    std::array<std::uint64_t, kMaxStages> curBytes{};
    std::array<std::uint64_t, kMaxStages> curAllocs{};
    std::vector<StageRing> rings = std::vector<StageRing>(kMaxStages);
    std::array<float, kHistory> frameMs{};
    std::array<float, kHistory> frameCpuMs{};
    std::array<std::uint32_t, kHistory> frameFaults{};
    std::array<std::uint32_t, kHistory> frameAllocs{};
    std::array<std::uint64_t, kHistory> frameAllocBytes{};
    int head = 0;     // next slot
    int filled = 0;   // valid frames in the ring
    std::uint64_t lastAllocCount = 0, lastAllocBytes = 0;
    std::thread::id mainThread{};
    bool mainSet = false;
};

State& st() {
    static State s;
    return s;
}

}  // namespace

int stageId(const char* name) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.regMutex);
    const int n = s.count.load();
    for (int i = 0; i < n; ++i)
        if (s.names[size_t(i)] == name) return i;
    if (n >= kMaxStages) return -1;
    s.names[size_t(n)] = name;
    s.count.store(n + 1);
    return n;
}

void setMainThread() {
    State& s = st();
    s.mainThread = std::this_thread::get_id();
    s.mainSet = true;
}

bool onMainThread() {
    const State& s = st();
    return s.mainSet && std::this_thread::get_id() == s.mainThread;
}

void addStageTime(int id, double ms, std::uint64_t allocs) {
    if (id < 0 || id >= kMaxStages) return;
    State& s = st();
    s.curMs[size_t(id)] += ms;
    s.curCalls[size_t(id)] += 1;
    s.curAllocs[size_t(id)] += allocs;
}

void addStageBytes(int id, std::uint64_t bytes) {
    if (id < 0 || id >= kMaxStages || !onMainThread()) return;
    st().curBytes[size_t(id)] += bytes;
}

void frameEnd(double frameMs, double mainCpuMs, std::uint64_t faults) {
    State& s = st();
    const int n = s.count.load();
    const int slot = s.head;
    for (int i = 0; i < n; ++i) {
        StageRing& r = s.rings[size_t(i)];
        r.ms[size_t(slot)] = float(s.curMs[size_t(i)]);
        r.calls[size_t(slot)] = std::uint16_t(std::min<std::uint32_t>(s.curCalls[size_t(i)], 65535u));
        r.bytes[size_t(slot)] = std::uint32_t(std::min<std::uint64_t>(s.curBytes[size_t(i)], 0xffffffffull));
        r.allocs[size_t(slot)] = std::uint32_t(std::min<std::uint64_t>(s.curAllocs[size_t(i)], 0xffffffffull));
        s.curAllocs[size_t(i)] = 0;
        s.curMs[size_t(i)] = 0.0;
        s.curCalls[size_t(i)] = 0;
        s.curBytes[size_t(i)] = 0;
    }
    const std::uint64_t ac = gAllocCount.load(std::memory_order_relaxed);
    const std::uint64_t ab = gAllocBytes.load(std::memory_order_relaxed);
    s.frameAllocs[size_t(slot)] = std::uint32_t(std::min<std::uint64_t>(ac - s.lastAllocCount, 0xffffffffull));
    s.frameAllocBytes[size_t(slot)] = ab - s.lastAllocBytes;
    s.lastAllocCount = ac;
    s.lastAllocBytes = ab;
    s.frameMs[size_t(slot)] = float(frameMs);
    s.frameCpuMs[size_t(slot)] = float(mainCpuMs);
    s.frameFaults[size_t(slot)] = std::uint32_t(std::min<std::uint64_t>(faults, 0xffffffffull));
    s.head = (slot + 1) % kHistory;
    s.filled = std::min(s.filled + 1, kHistory);
}

void reset() {
    State& s = st();
    s.head = 0;
    s.filled = 0;
    s.curMs.fill(0.0);
    s.curCalls.fill(0);
    s.curBytes.fill(0);
    s.curAllocs.fill(0);
    s.lastAllocCount = gAllocCount.load(std::memory_order_relaxed);
    s.lastAllocBytes = gAllocBytes.load(std::memory_order_relaxed);
}

double percentile(std::vector<double> v, double q) {
    if (v.empty()) return 0.0;
    q = std::clamp(q, 0.0, 1.0);
    const size_t k = std::min(v.size() - 1, size_t(std::ceil(q * double(v.size()))) - (q > 0.0 ? 1 : 0));
    std::nth_element(v.begin(), v.begin() + std::ptrdiff_t(k), v.end());
    return v[k];
}

Report report() {
    State& s = st();
    Report rep;
    rep.frames = s.filled;
    rep.allocCounting = gAllocCounting.load();
    if (s.filled == 0) return rep;
    // ring slots in use: the last `filled` frames ending at head-1
    std::vector<int> slots(size_t(s.filled));
    for (int i = 0; i < s.filled; ++i) slots[size_t(i)] = (s.head - s.filled + i + kHistory) % kHistory;

    std::vector<double> v(slots.size());
    double sum = 0.0;
    for (size_t i = 0; i < slots.size(); ++i) { v[i] = s.frameMs[size_t(slots[i])]; sum += v[i]; }
    rep.frameMeanMs = sum / double(v.size());
    rep.frameP50Ms = percentile(v, 0.50);
    rep.frameP95Ms = percentile(v, 0.95);
    rep.frameP99Ms = percentile(v, 0.99);
    rep.frameMaxMs = *std::max_element(v.begin(), v.end());

    std::vector<double> a(slots.size());
    double asum = 0.0, bsum = 0.0;
    for (size_t i = 0; i < slots.size(); ++i) {
        a[i] = s.frameAllocs[size_t(slots[i])];
        asum += a[i];
        bsum += double(s.frameAllocBytes[size_t(slots[i])]);
    }
    rep.allocsPerFrame = asum / double(a.size());
    rep.allocsP99 = percentile(a, 0.99);
    rep.allocBytesPerFrame = bsum / double(a.size());

    const int n = s.count.load();
    for (int id = 0; id < n; ++id) {
        const StageRing& r = s.rings[size_t(id)];
        StageStats ss;
        ss.name = s.names[size_t(id)];
        double tsum = 0.0, csum = 0.0, bysum = 0.0, alsum = 0.0;
        for (size_t i = 0; i < slots.size(); ++i) {
            const size_t sl = size_t(slots[i]);
            v[i] = r.ms[sl];
            tsum += v[i];
            csum += r.calls[sl];
            bysum += r.bytes[sl];
            alsum += r.allocs[sl];
            if (r.calls[sl] > 0) ss.activeFrames++;
        }
        if (ss.activeFrames == 0) continue;
        ss.meanMs = tsum / double(v.size());
        ss.meanActiveMs = tsum / double(ss.activeFrames);
        ss.p50Ms = percentile(v, 0.50);
        ss.p95Ms = percentile(v, 0.95);
        ss.p99Ms = percentile(v, 0.99);
        ss.maxMs = *std::max_element(v.begin(), v.end());
        ss.callsPerFrame = csum / double(v.size());
        ss.bytesPerFrame = bysum / double(v.size());
        ss.allocsPerFrame = alsum / double(v.size());
        rep.stages.push_back(std::move(ss));
    }
    {   // the 5 slowest frames with their own stage times
        std::vector<size_t> order(slots.size());
        for (size_t i = 0; i < order.size(); ++i) order[i] = i;
        const size_t k = std::min<size_t>(5, order.size());
        std::partial_sort(order.begin(), order.begin() + std::ptrdiff_t(k), order.end(),
                          [&](size_t a, size_t b) { return s.frameMs[size_t(slots[a])] > s.frameMs[size_t(slots[b])]; });
        for (size_t r = 0; r < k; ++r) {
            const size_t sl = size_t(slots[order[r]]);
            Report::SlowFrame f;
            f.frameMs = s.frameMs[sl];
            f.mainCpuMs = s.frameCpuMs[sl];
            f.faults = s.frameFaults[sl];
            f.allocs = s.frameAllocs[sl];
            for (int id = 0; id < n; ++id)
                if (s.rings[size_t(id)].ms[sl] >= 0.5f) f.stages.emplace_back(s.names[size_t(id)], s.rings[size_t(id)].ms[sl]);
            rep.slowest.push_back(std::move(f));
        }
    }
    return rep;
}

}  // namespace cc::perf
