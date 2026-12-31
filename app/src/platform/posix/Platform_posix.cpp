// POSIX (Linux) implementation of cc/platform/Platform.hpp. Behaviour matches the pre-port editor.
#include "cc/platform/Platform.hpp"

#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>
#include <csignal>
#include <cstdio>
#include <ctime>

#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <system_error>

extern char** environ;

namespace cc::platform {

namespace {

void (*gOnTerminate)() = nullptr;
void onSignal(int) { if (gOnTerminate) gOnTerminate(); }

std::vector<std::string> mergedEnvironment(const std::vector<std::pair<std::string, std::string>>& extra) {
    std::vector<std::string> out;
    for (char** e = environ; e && *e; ++e) {
        const std::string kv(*e);
        bool overridden = false;
        for (const auto& [k, v] : extra) if (kv.rfind(k + "=", 0) == 0) { overridden = true; break; }
        if (!overridden) out.push_back(kv);
    }
    for (const auto& [k, v] : extra) out.push_back(k + "=" + v);
    return out;
}

pid_t launch(const ProcessSpec& spec, bool detached, std::string* err) {
    std::string program = spec.program.string();
    if (program.find('/') == std::string::npos) {
        const fs::path p = findOnPath(program);
        if (p.empty()) { if (err) *err = "program not found on PATH: " + program; return -1; }
        program = p.string();
    }
    std::vector<std::string> argv = {program};
    argv.insert(argv.end(), spec.args.begin(), spec.args.end());
    std::vector<char*> av;
    for (auto& a : argv) av.push_back(a.data());
    av.push_back(nullptr);
    std::vector<std::string> envs = mergedEnvironment(spec.env);
    std::vector<char*> ev;
    for (auto& e : envs) ev.push_back(e.data());
    ev.push_back(nullptr);

    const pid_t pid = ::fork();
    if (pid < 0) { if (err) *err = std::string("fork: ") + std::strerror(errno); return -1; }
    if (pid == 0) {
        if (detached) ::setsid();
        if (!spec.workingDir.empty() && ::chdir(spec.workingDir.c_str()) != 0) _exit(126);
        if (!spec.outputLog.empty()) {
            const int fd = ::open(spec.outputLog.c_str(), O_WRONLY | O_CREAT | O_APPEND, 0600);
            if (fd >= 0) { ::dup2(fd, 1); ::dup2(fd, 2); ::close(fd); }
        }
        ::execve(program.c_str(), av.data(), ev.data());
        _exit(127);
    }
    return pid;
}

}  // namespace

fs::path executablePath() {
    std::error_code ec;
    return fs::read_symlink("/proc/self/exe", ec);
}

int processId() { return int(::getpid()); }

fs::path runtimeDir(std::string* err) {
    const char* rt = std::getenv("XDG_RUNTIME_DIR");
    const std::string dir = rt && *rt ? std::string(rt) + "/character-creator" : "/tmp/character-creator-" + std::to_string(::getuid());
    ::mkdir(dir.c_str(), 0700);
    struct stat st{};
    if (::stat(dir.c_str(), &st) != 0 || st.st_uid != ::getuid() || (st.st_mode & 0077)) {
        if (err) *err = "directory " + dir + " is not private to this user";
        return {};
    }
    return dir;
}

fs::path userConfigDir() {
    if (const char* x = std::getenv("XDG_CONFIG_HOME"); x && *x) return fs::path(x) / "character-creator";
    if (const char* h = std::getenv("HOME"); h && *h) return fs::path(h) / ".config" / "character-creator";
    return {};
}

std::string toUtf8(const fs::path& p) { return p.string(); }
fs::path fromUtf8(std::string_view utf8) { return fs::path(std::string(utf8)); }

fs::path pythonExecutable(const fs::path& projectRoot) {
    std::error_code ec;
    for (const fs::path& c : {projectRoot / ".venv/bin/python", projectRoot.parent_path() / "venv/bin/python"})
        if (fs::exists(c, ec)) return c;
    if (fs::path p = findOnPath("python3"); !p.empty()) return p;
    return "python3";
}

fs::path findOnPath(std::string_view name) {
    const char* path = std::getenv("PATH");
    if (!path) return {};
    std::stringstream ss(path);
    std::string dir;
    while (std::getline(ss, dir, ':')) {
        if (dir.empty()) continue;
        const fs::path cand = fs::path(dir) / std::string(name);
        if (::access(cand.c_str(), X_OK) == 0) return cand;
    }
    return {};
}

MemoryStatus memoryStatus() {
    MemoryStatus m;
    std::ifstream f("/proc/meminfo");
    std::string key;
    std::uint64_t kb = 0;
    std::string unit;
    while (f >> key >> kb >> unit) {
        if (key == "MemTotal:") m.totalBytes = kb * 1024;
        else if (key == "MemAvailable:") m.availableBytes = kb * 1024;
    }
    return m;
}

ProcessUsage processUsage() {
    ProcessUsage u;
    struct rusage ru{};
    if (::getrusage(RUSAGE_SELF, &ru) == 0) {
        u.peakRssMiB = double(ru.ru_maxrss) / 1024.0;   // Linux reports KiB
        u.majorFaults = std::uint64_t(ru.ru_majflt);
        u.minorFaults = std::uint64_t(ru.ru_minflt);
        u.voluntaryCtxSwitches = ru.ru_nvcsw;
        u.involuntaryCtxSwitches = ru.ru_nivcsw;
        u.hasFaultSplit = u.hasContextSwitches = true;
    }
    if (FILE* f = std::fopen("/proc/self/statm", "r")) {   // pages: size resident ...
        unsigned long size = 0, resident = 0;
        if (std::fscanf(f, "%lu %lu", &size, &resident) == 2) u.rssMiB = double(resident) * double(::sysconf(_SC_PAGESIZE)) / (1024.0 * 1024.0);
        std::fclose(f);
    }
    return u;
}

double threadCpuMs() {
    timespec ts{};
    if (::clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts) != 0) return -1.0;
    return double(ts.tv_sec) * 1e3 + double(ts.tv_nsec) / 1e6;
}

void lowerCurrentThreadPriority() { ::setpriority(PRIO_PROCESS, pid_t(::syscall(SYS_gettid)), 10); }

int runProcess(const ProcessSpec& spec, std::string* err, const std::atomic<bool>* cancel) {
    const pid_t pid = launch(spec, false, err);
    if (pid < 0) return -1;
    int status = 0;
    if (cancel) {
        for (;;) {
            const pid_t r = ::waitpid(pid, &status, WNOHANG);
            if (r == pid) break;
            if (r < 0 && errno != EINTR) return -1;
            if (cancel->load()) {
                ::kill(pid, SIGKILL);
                while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
                return kCancelled;
            }
            ::usleep(100000);
        }
        return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    }
    while (::waitpid(pid, &status, 0) < 0) if (errno != EINTR) return -1;
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

int spawnDetached(const ProcessSpec& spec, std::string* err) {
    // Double fork so the daemon is reparented to init and never becomes a zombie of the editor.
    const pid_t mid = ::fork();
    if (mid < 0) { if (err) *err = "fork failed"; return 0; }
    if (mid == 0) {
        const pid_t child = launch(spec, true, nullptr);
        _exit(child > 0 ? 0 : 1);
    }
    int status = 0;
    ::waitpid(mid, &status, 0);
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) { if (err) *err = "could not start " + spec.program.string(); return 0; }
    return 1;   // the grandchild's pid is not observable here; callers only test for success
}

void installTerminationHandler(void (*onTerminate)()) {
    gOnTerminate = onTerminate;
    std::signal(SIGTERM, onSignal);
    std::signal(SIGINT, onSignal);
}

}  // namespace cc::platform
