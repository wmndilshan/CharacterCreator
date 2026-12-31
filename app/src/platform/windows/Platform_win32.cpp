// Win32 implementation of cc/platform/Platform.hpp.
#include "cc/platform/Platform.hpp"

#include <windows.h>
#include <shlobj.h>
#include <psapi.h>

#include <atomic>
#include <cstdlib>
#include <mutex>
#include <system_error>

namespace cc::platform {

namespace {

std::wstring widen(std::string_view s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
    std::wstring w(size_t(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), w.data(), n);
    return w;
}

std::string narrow(std::wstring_view w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(size_t(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

fs::path knownFolder(REFKNOWNFOLDERID id) {
    PWSTR p = nullptr;
    fs::path out;
    if (SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_CREATE, nullptr, &p)) && p) out = fs::path(p);
    CoTaskMemFree(p);
    return out;
}

// Quote one argument for CreateProcessW following the MSVC CRT parsing rules (CommandLineToArgvW): backslashes are
// literal unless they precede a quote, in which case they are doubled. Every program the editor starts (python,
// node) parses its command line with these rules.
void appendQuoted(std::wstring& cmd, const std::wstring& arg) {
    if (!cmd.empty()) cmd += L' ';
    if (!arg.empty() && arg.find_first_of(L" \t\n\v\"") == std::wstring::npos) { cmd += arg; return; }
    cmd += L'"';
    for (size_t i = 0;; ++i) {
        size_t slashes = 0;
        while (i < arg.size() && arg[i] == L'\\') { ++i; ++slashes; }
        if (i == arg.size()) { cmd.append(slashes * 2, L'\\'); break; }
        if (arg[i] == L'"') { cmd.append(slashes * 2 + 1, L'\\'); cmd += L'"'; }
        else { cmd.append(slashes, L'\\'); cmd += arg[i]; }
    }
    cmd += L'"';
}

std::wstring lastErrorText(DWORD e = GetLastError()) {
    wchar_t* buf = nullptr;
    FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, e,
                   0, reinterpret_cast<LPWSTR>(&buf), 0, nullptr);
    std::wstring s = buf ? buf : L"unknown error";
    LocalFree(buf);
    while (!s.empty() && (s.back() == L'\n' || s.back() == L'\r')) s.pop_back();
    return s;
}

// Environment block: the parent's variables with the spec's overrides (names compared case-insensitively, as Windows
// does). Sorted output is not required by CreateProcessW for a Unicode block.
std::wstring buildEnvironment(const std::vector<std::pair<std::string, std::string>>& extra) {
    std::vector<std::wstring> vars;
    if (wchar_t* env = GetEnvironmentStringsW()) {
        for (const wchar_t* p = env; *p; p += wcslen(p) + 1) vars.emplace_back(p);
        FreeEnvironmentStringsW(env);
    }
    for (const auto& [k, v] : extra) {
        const std::wstring wk = widen(k);
        const std::wstring prefix = wk + L"=";
        for (auto it = vars.begin(); it != vars.end();) {
            if (it->size() >= prefix.size() && _wcsnicmp(it->c_str(), prefix.c_str(), prefix.size()) == 0) it = vars.erase(it);
            else ++it;
        }
        vars.push_back(prefix + widen(v));
    }
    std::wstring block;
    for (const auto& v : vars) { block += v; block += L'\0'; }
    block += L'\0';
    return block;
}

// One job object for every blocking child: JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE ends the children when the editor's
// last handle closes (normal exit, crash or Task Manager), mirroring the Linux build's systemd-run scope.
HANDLE childJob() {
    static HANDLE job = [] {
        HANDLE j = CreateJobObjectW(nullptr, nullptr);
        if (j) {
            JOBOBJECT_EXTENDED_LIMIT_INFORMATION info{};
            info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
            SetInformationJobObject(j, JobObjectExtendedLimitInformation, &info, sizeof(info));
        }
        return j;
    }();
    return job;
}

struct Launched {
    PROCESS_INFORMATION pi{};
    bool ok = false;
};

Launched launch(const ProcessSpec& spec, bool detached, std::string* err, HANDLE runJob = nullptr) {
    Launched r;
    fs::path program = spec.program;
    if (!program.is_absolute() && !program.has_parent_path()) {
        const fs::path found = findOnPath(toUtf8(program));
        if (found.empty()) {
            if (err) *err = "program not found on PATH: " + toUtf8(program);
            return r;
        }
        program = found;
    }
    std::wstring cmd;
    appendQuoted(cmd, program.wstring());
    for (const auto& a : spec.args) appendQuoted(cmd, widen(a));

    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE log = INVALID_HANDLE_VALUE;
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    if (!spec.outputLog.empty()) {
        std::error_code ec;
        fs::create_directories(spec.outputLog.parent_path(), ec);
        log = CreateFileW(spec.outputLog.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_ALWAYS,
                          FILE_ATTRIBUTE_NORMAL, nullptr);
        if (log != INVALID_HANDLE_VALUE) {
            si.dwFlags |= STARTF_USESTDHANDLES;
            si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
            si.hStdOutput = log;
            si.hStdError = log;
        }
    }
    std::wstring env = buildEnvironment(spec.env);
    DWORD flags = CREATE_UNICODE_ENVIRONMENT | CREATE_NO_WINDOW;
    if (detached) flags |= CREATE_NEW_PROCESS_GROUP | CREATE_BREAKAWAY_FROM_JOB;
    else flags |= CREATE_SUSPENDED;   // join the job before the child can start grandchildren
    const std::wstring cwd = spec.workingDir.wstring();
    BOOL ok = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, log != INVALID_HANDLE_VALUE ? TRUE : FALSE, flags,
                             env.data(), cwd.empty() ? nullptr : cwd.c_str(), &si, &r.pi);
    if (!ok && detached && GetLastError() == ERROR_ACCESS_DENIED) {
        // The editor itself may run inside a job that forbids breakaway (some IDE terminals): start it normally.
        flags &= ~DWORD(CREATE_BREAKAWAY_FROM_JOB);
        ok = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, log != INVALID_HANDLE_VALUE ? TRUE : FALSE, flags,
                            env.data(), cwd.empty() ? nullptr : cwd.c_str(), &si, &r.pi);
    }
    if (log != INVALID_HANDLE_VALUE) CloseHandle(log);
    if (!ok) {
        if (err) *err = "could not start " + toUtf8(program) + ": " + narrow(lastErrorText());
        return r;
    }
    if (!detached) {
        if (HANDLE job = childJob()) AssignProcessToJobObject(job, r.pi.hProcess);
        if (runJob) AssignProcessToJobObject(runJob, r.pi.hProcess);   // nested (Windows 8+): this run alone can be killed
        ResumeThread(r.pi.hThread);
    }
    r.ok = true;
    return r;
}

std::atomic<void (*)()> gOnTerminate{nullptr};

BOOL WINAPI consoleCtrl(DWORD type) {
    switch (type) {
        case CTRL_C_EVENT:
        case CTRL_BREAK_EVENT:
        case CTRL_CLOSE_EVENT:
        case CTRL_LOGOFF_EVENT:
        case CTRL_SHUTDOWN_EVENT:
            if (auto f = gOnTerminate.load()) {
                f();
                // CTRL_CLOSE_EVENT kills the process when this handler returns; give the main loop time to close the
                // bridge and free GL objects (Windows allows ~5 s).
                if (type == CTRL_CLOSE_EVENT || type == CTRL_LOGOFF_EVENT || type == CTRL_SHUTDOWN_EVENT) Sleep(4000);
                return TRUE;
            }
            return FALSE;
        default:
            return FALSE;
    }
}

}  // namespace

fs::path executablePath() {
    std::wstring buf(MAX_PATH, L'\0');
    for (;;) {
        const DWORD n = GetModuleFileNameW(nullptr, buf.data(), DWORD(buf.size()));
        if (n == 0) return {};
        if (n < buf.size()) { buf.resize(n); break; }
        buf.resize(buf.size() * 2);   // long-path installs (> MAX_PATH)
    }
    return fs::path(buf);
}

int processId() { return int(GetCurrentProcessId()); }

fs::path runtimeDir(std::string* err) {
    // %LOCALAPPDATA% is inside the user profile, whose ACL already restricts access to the user, SYSTEM and admins.
    fs::path base = knownFolder(FOLDERID_LocalAppData);
    if (base.empty()) {
        if (err) *err = "LOCALAPPDATA is not available";
        return {};
    }
    const fs::path dir = base / "CharacterCreator" / "run";
    std::error_code ec;
    fs::create_directories(dir, ec);
    if (ec) {
        if (err) *err = "cannot create " + toUtf8(dir) + ": " + ec.message();
        return {};
    }
    return dir;
}

fs::path userConfigDir() {
    const fs::path base = knownFolder(FOLDERID_RoamingAppData);
    return base.empty() ? fs::path() : base / "CharacterCreator";
}

std::string toUtf8(const fs::path& p) { return narrow(p.native()); }

fs::path fromUtf8(std::string_view utf8) { return fs::path(widen(utf8)); }

fs::path pythonExecutable(const fs::path& projectRoot) {
    std::error_code ec;
    for (const fs::path& c : {projectRoot / ".venv" / "Scripts" / "python.exe", projectRoot.parent_path() / "venv" / "Scripts" / "python.exe"})
        if (fs::exists(c, ec)) return c;
    if (fs::path p = findOnPath("python"); !p.empty()) return p;
    return fs::path(L"py.exe");   // the Python launcher
}

fs::path findOnPath(std::string_view name) {
    const std::wstring wname = widen(name);
    std::vector<std::wstring> exts = {L""};
    if (fs::path(wname).extension().empty()) {
        wchar_t pe[512];
        const DWORD n = GetEnvironmentVariableW(L"PATHEXT", pe, 512);
        std::wstring list = (n && n < 512) ? std::wstring(pe, n) : std::wstring(L".COM;.EXE;.BAT;.CMD");
        exts.clear();
        size_t s = 0;
        for (size_t i = 0; i <= list.size(); ++i)
            if (i == list.size() || list[i] == L';') { if (i > s) exts.push_back(list.substr(s, i - s)); s = i + 1; }
    }
    const DWORD n = GetEnvironmentVariableW(L"PATH", nullptr, 0);
    std::wstring path(n, L'\0');
    GetEnvironmentVariableW(L"PATH", path.data(), n);
    if (!path.empty() && path.back() == L'\0') path.pop_back();
    size_t s = 0;
    std::error_code ec;
    for (size_t i = 0; i <= path.size(); ++i) {
        if (i != path.size() && path[i] != L';') continue;
        std::wstring dir = path.substr(s, i - s);
        s = i + 1;
        if (dir.empty()) continue;
        if (dir.front() == L'"' && dir.back() == L'"' && dir.size() >= 2) dir = dir.substr(1, dir.size() - 2);
        for (const auto& e : exts) {
            const fs::path cand = fs::path(dir) / (wname + e);
            if (fs::is_regular_file(cand, ec)) return cand;
        }
    }
    return {};
}

MemoryStatus memoryStatus() {
    MEMORYSTATUSEX m{};
    m.dwLength = sizeof(m);
    MemoryStatus out;
    if (GlobalMemoryStatusEx(&m)) {
        out.totalBytes = m.ullTotalPhys;
        out.availableBytes = m.ullAvailPhys;
    }
    return out;
}

ProcessUsage processUsage() {
    ProcessUsage u;
    PROCESS_MEMORY_COUNTERS pmc{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc))) {
        u.peakRssMiB = double(pmc.PeakWorkingSetSize) / (1024.0 * 1024.0);
        u.rssMiB = double(pmc.WorkingSetSize) / (1024.0 * 1024.0);
        u.minorFaults = pmc.PageFaultCount;   // Windows counts soft + hard faults together
    }
    return u;
}

double threadCpuMs() {
    FILETIME c, e, k, u;
    if (!GetThreadTimes(GetCurrentThread(), &c, &e, &k, &u)) return -1.0;
    auto ms = [](const FILETIME& f) { return double((std::uint64_t(f.dwHighDateTime) << 32) | f.dwLowDateTime) / 1e4; };   // 100 ns units
    return ms(k) + ms(u);
}

void lowerCurrentThreadPriority() { SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL); }

int runProcess(const ProcessSpec& spec, std::string* err, const std::atomic<bool>* cancel) {
    HANDLE runJob = cancel ? CreateJobObjectW(nullptr, nullptr) : nullptr;
    Launched l = launch(spec, false, err, runJob);
    if (!l.ok) {
        if (runJob) CloseHandle(runJob);
        return -1;
    }
    bool cancelled = false;
    while (WaitForSingleObject(l.pi.hProcess, cancel ? 100 : INFINITE) == WAIT_TIMEOUT)
        if (cancel && cancel->load()) {
            // the venv's python.exe is a launcher that starts the real interpreter: kill the whole run
            if (!runJob || !TerminateJobObject(runJob, 1)) TerminateProcess(l.pi.hProcess, 1);
            WaitForSingleObject(l.pi.hProcess, 5000);
            cancelled = true;
            break;
        }
    DWORD code = DWORD(-1);
    GetExitCodeProcess(l.pi.hProcess, &code);
    CloseHandle(l.pi.hThread);
    CloseHandle(l.pi.hProcess);
    if (runJob) CloseHandle(runJob);
    return cancelled ? kCancelled : int(code);
}

int spawnDetached(const ProcessSpec& spec, std::string* err) {
    Launched l = launch(spec, true, err);
    if (!l.ok) return 0;
    const int pid = int(l.pi.dwProcessId);
    CloseHandle(l.pi.hThread);
    CloseHandle(l.pi.hProcess);
    return pid;
}

void installTerminationHandler(void (*onTerminate)()) {
    gOnTerminate = onTerminate;
    SetConsoleCtrlHandler(consoleCtrl, TRUE);
}

}  // namespace cc::platform
