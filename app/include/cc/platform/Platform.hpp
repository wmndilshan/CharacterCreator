#pragma once
/// @file Platform.hpp
/// Operating-system services used by the editor. This header is the only boundary between the character/rendering
/// code and the OS: implementations live in src/platform/windows (Win32) and src/platform/posix (Linux).
///
/// Paths are std::filesystem::path throughout. On Windows they are wide (UTF-16) internally, so a head or photo under
/// a non-ASCII folder name loads correctly; convert to UTF-8 std::string only for JSON, logs and ImGui text
/// (see toUtf8()).
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace cc::platform {

namespace fs = std::filesystem;

#ifdef _WIN32
inline constexpr const char* kPlatformName = "windows";
#elif defined(__APPLE__)
inline constexpr const char* kPlatformName = "macos";
#else
inline constexpr const char* kPlatformName = "linux";
#endif

// ------------------------------------------------------------------------------------------------ identity / paths

/// Absolute path of the running executable (Linux: /proc/self/exe, Windows: GetModuleFileNameW).
fs::path executablePath();

/// Process id of this process.
int processId();

/// Per-user private directory for run-time rendezvous files (the bridge's current.json).
/// Linux: $XDG_RUNTIME_DIR/character-creator (0700), fallback /tmp/character-creator-<uid>.
/// Windows: %LOCALAPPDATA%\CharacterCreator\run (inherits the user-only ACL of the profile).
/// The directory is created if needed; an empty path means it could not be created privately.
fs::path runtimeDir(std::string* err = nullptr);

/// Per-user configuration directory (Windows %APPDATA%\CharacterCreator, Linux $XDG_CONFIG_HOME/character-creator).
fs::path userConfigDir();

/// UTF-8 text of a path (Windows: converts from UTF-16; Linux: the native bytes).
std::string toUtf8(const fs::path& p);
/// Path from UTF-8 text (Windows: converts to UTF-16).
fs::path fromUtf8(std::string_view utf8);

/// Python interpreter of the project's virtual environment (.venv/Scripts/python.exe on Windows,
/// .venv/bin/python elsewhere), then a "venv" next to the checkout, then the interpreter on PATH.
fs::path pythonExecutable(const fs::path& projectRoot);

/// First executable with this name on PATH (Windows also tries PATHEXT suffixes). Empty if none.
fs::path findOnPath(std::string_view name);

// ------------------------------------------------------------------------------------------------ resources

struct MemoryStatus {
    std::uint64_t totalBytes = 0;
    std::uint64_t availableBytes = 0;
};
/// Physical memory of the machine (Linux /proc/meminfo, Windows GlobalMemoryStatusEx).
MemoryStatus memoryStatus();

/// Resource counters of this process. Fields the OS does not provide stay at their defaults and the matching
/// has* flag is false, so reports never present a missing counter as a measured zero.
struct ProcessUsage {
    double peakRssMiB = 0.0;           ///< peak resident set / peak working set
    double rssMiB = 0.0;               ///< current resident set / working set
    std::uint64_t majorFaults = 0;     ///< Linux: hard faults (disk); Windows: not separable (hasFaultSplit=false)
    std::uint64_t minorFaults = 0;     ///< Linux: soft faults; Windows: total PageFaultCount
    std::int64_t voluntaryCtxSwitches = 0;
    std::int64_t involuntaryCtxSwitches = 0;
    bool hasFaultSplit = false;
    bool hasContextSwitches = false;
};
ProcessUsage processUsage();
/// CPU time consumed by the calling thread so far (user + kernel), in ms; -1 when unavailable. A frame whose wall time
/// is far above its main-thread CPU time was spent blocked or descheduled, not computing.
double threadCpuMs();

/// Run the calling thread below normal priority (background capture / bake workers must never steal frames).
void lowerCurrentThreadPriority();

// ------------------------------------------------------------------------------------------------ processes

/// A child program. Arguments are passed as a vector, never through a shell: no quoting or injection problems with
/// paths containing spaces, quotes or non-ASCII characters, and no dependency on sh/cmd.
struct ProcessSpec {
    fs::path program;                                        ///< absolute path, or a name resolved on PATH
    std::vector<std::string> args;                           ///< UTF-8 arguments (program name not included)
    fs::path workingDir;                                     ///< empty: inherit
    std::vector<std::pair<std::string, std::string>> env;    ///< added to / overriding the parent environment
    fs::path outputLog;                                      ///< stdout+stderr appended here; empty: inherit
};

/// Run to completion and return the exit code, or -1 if the program could not be started (err says why).
/// On Windows the child is placed in a job object that is killed with the editor, so a pipeline step can never
/// outlive the process that started it. When *cancel becomes true the child and everything it started are killed and
/// kCancelled is returned.
inline constexpr int kCancelled = -2;
int runProcess(const ProcessSpec& spec, std::string* err = nullptr, const std::atomic<bool>* cancel = nullptr);

/// Start without waiting; the child survives the editor (used for the AI agent daemon). Returns the child pid, or 0.
int spawnDetached(const ProcessSpec& spec, std::string* err = nullptr);

/// Arrange for `onTerminate` to be called when the OS asks the process to stop (SIGTERM/SIGINT on POSIX;
/// Ctrl+C / Ctrl+Break / console close / logoff on Windows). The handler must only set a flag.
void installTerminationHandler(void (*onTerminate)());

}  // namespace cc::platform
