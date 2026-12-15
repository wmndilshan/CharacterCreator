// Counts heap allocations for the CPU frame profiler (cc/perf/CpuProfiler.hpp).
//
// Replaces the global scalar operator new / delete of the editor executable only. The array and nothrow forms in
// libstdc++ forward to these, so every non-aligned C++ allocation is counted. Over-aligned allocations keep the
// library implementation (they are rare and use a different allocator pair). Cost: one relaxed atomic add per
// allocation.
#include "cc/perf/CpuProfiler.hpp"

#include <cstdlib>
#include <new>

namespace {
// FB_NO_ALLOC_COUNT=1 keeps the replacement operator new but skips counting (measures the counter's own overhead).
bool countingEnabled() {
    static const bool on = std::getenv("FB_NO_ALLOC_COUNT") == nullptr;
    return on;
}
struct EnableCounting {
    EnableCounting() { cc::perf::gAllocCounting.store(countingEnabled()); }
} gEnableCounting;
}  // namespace

void* operator new(std::size_t n) {
    if (countingEnabled()) {
        cc::perf::gAllocCount.fetch_add(1, std::memory_order_relaxed);
        cc::perf::gAllocBytes.fetch_add(n, std::memory_order_relaxed);
    }
    if (n == 0) n = 1;
    for (;;) {
        if (void* p = std::malloc(n)) return p;
        std::new_handler h = std::get_new_handler();
        if (!h) throw std::bad_alloc();
        h();
    }
}

void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
