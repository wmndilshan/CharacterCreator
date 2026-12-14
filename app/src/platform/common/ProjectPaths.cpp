#include "cc/platform/ProjectPaths.hpp"

#include "cc/platform/Platform.hpp"

#include <system_error>

namespace cc::platform {

namespace fs = std::filesystem;

fs::path findProjectRoot(const fs::path& start) {
    std::error_code ec;
    fs::path p = fs::weakly_canonical(start, ec);
    if (ec) p = start;
    if (!fs::is_directory(p, ec)) p = p.parent_path();
    for (; !p.empty(); p = p.parent_path()) {
        if (fs::exists(p / "app" / "CMakeLists.txt", ec) && fs::is_directory(p / "pipeline", ec)) return p;
        if (p == p.parent_path()) break;   // reached the drive / filesystem root
    }
    return {};
}

const fs::path& projectRoot() {
    // Function-local static: initialised once, thread-safe, read-only afterwards.
    static const fs::path root = [] {
        const fs::path exe = executablePath();
        fs::path r = findProjectRoot(exe);
        if (r.empty()) r = exe.parent_path();   // packaged install: data sits next to the program
        return r;
    }();
    return root;
}

}  // namespace cc::platform
