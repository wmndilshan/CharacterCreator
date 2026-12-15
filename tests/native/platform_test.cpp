// Native tests for the platform layer: project-root discovery, asset overlay resolution, process launch with
// awkward arguments, and a real automation-bridge round trip over the OS transport (named pipe / Unix socket).
// No GPU and no character assets are needed.
#include "AutomationBridge.hpp"
#include "cc/assets/AssetResolver.hpp"
#include "cc/platform/Platform.hpp"
#include "cc/platform/ProjectPaths.hpp"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <string>
#include <thread>

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;
namespace pf = cc::platform;

static int gFailures = 0;
#define CHECK(cond)                                                                       \
    do {                                                                                  \
        if (!(cond)) { std::cerr << "FAIL " << __LINE__ << ": " #cond "\n"; ++gFailures; } \
    } while (0)

// Minimal blocking client for the bridge endpoint (what Python's open() / Node's net.connect do).
class Client {
public:
    explicit Client(const std::string& ep) {
#ifdef _WIN32
        for (int i = 0; i < 50 && h_ == INVALID_HANDLE_VALUE; ++i) {
            h_ = CreateFileA(ep.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
            if (h_ == INVALID_HANDLE_VALUE) { WaitNamedPipeA(ep.c_str(), 100); }
        }
#else
        fd_ = ::socket(AF_UNIX, SOCK_STREAM, 0);
        sockaddr_un a{};
        a.sun_family = AF_UNIX;
        std::snprintf(a.sun_path, sizeof(a.sun_path), "%s", ep.c_str());
        if (::connect(fd_, reinterpret_cast<sockaddr*>(&a), sizeof(a)) != 0) { ::close(fd_); fd_ = -1; }
#endif
    }
    ~Client() { closeNow(); }
    bool ok() const {
#ifdef _WIN32
        return h_ != INVALID_HANDLE_VALUE;
#else
        return fd_ >= 0;
#endif
    }
    void write(const std::string& s) {
#ifdef _WIN32
        DWORD n = 0;
        WriteFile(h_, s.data(), DWORD(s.size()), &n, nullptr);
#else
        (void)!::write(fd_, s.data(), s.size());
#endif
    }
    std::string readLine() {
        std::string line;
        char c;
        for (;;) {
#ifdef _WIN32
            DWORD n = 0;
            if (!ReadFile(h_, &c, 1, &n, nullptr) || n == 0) return line;
#else
            if (::read(fd_, &c, 1) != 1) return line;
#endif
            if (c == '\n') return line;
            line += c;
        }
    }
    void closeNow() {
#ifdef _WIN32
        if (h_ != INVALID_HANDLE_VALUE) CloseHandle(h_);
        h_ = INVALID_HANDLE_VALUE;
#else
        if (fd_ >= 0) ::close(fd_);
        fd_ = -1;
#endif
    }

private:
#ifdef _WIN32
    HANDLE h_ = INVALID_HANDLE_VALUE;
#else
    int fd_ = -1;
#endif
};

static void testProjectRoot() {
    const fs::path root = pf::projectRoot();
    std::cout << "project root: " << pf::toUtf8(root) << "\n";
    CHECK(fs::exists(root / "app" / "CMakeLists.txt"));
    CHECK(pf::findProjectRoot(root / "app" / "src" / "main.cpp") == pf::findProjectRoot(root));
    CHECK(!pf::executablePath().empty());
    CHECK(pf::processId() > 0);
}

static void testAssetOverlay() {
    // Two layers; the higher one shadows a file, the lower one supplies another. Non-ASCII folder name on purpose.
    const fs::path tmp = fs::temp_directory_path() / pf::fromUtf8("cc_platform_test_\xC3\xA9");
    fs::remove_all(tmp);
    fs::create_directories(tmp / "hi" / "assets" / "heads");
    fs::create_directories(tmp / "lo" / "heads");
    fs::create_directories(tmp / "lo" / "fonts");
    std::ofstream(tmp / "hi" / "assets" / "heads" / "a.obj") << "hi";
    std::ofstream(tmp / "lo" / "heads" / "a.obj") << "lo";
    std::ofstream(tmp / "lo" / "fonts" / "f.ttf") << "font";

    cc::assets::ResolverConfig cfg;
    cfg.explicitRoots = {tmp / "hi", tmp / "lo"};   // "hi" given as the parent of assets/
    cfg.readEnvironment = false;
    cfg.readUserConfig = false;
    cc::assets::configure(cc::assets::discoverLayers(cfg));
    CHECK(cc::assets::layers().size() == 2);
    {
        std::ifstream a(cc::assets::resolve("assets/heads/a.obj"));
        std::string s;
        a >> s;
        CHECK(s == "hi");
    }
    CHECK(cc::assets::exists("fonts/f.ttf"));
    CHECK(cc::assets::exists("fonts\\f.ttf"));
    CHECK(!cc::assets::exists("heads/missing.obj"));
    CHECK(cc::assets::resolve("heads/missing.obj").parent_path().parent_path() == cc::assets::layers()[0].dir);
    CHECK(cc::assets::resolveAll("heads").size() == 2);
    cc::assets::configure({});
    std::error_code ec;
    fs::remove_all(tmp, ec);
}

static void testProcess() {
    const fs::path tmp = fs::temp_directory_path() / "cc_platform_proc";
    fs::create_directories(tmp);
    const fs::path log = tmp / "out.log";
    fs::remove(log);
#ifdef _WIN32
    // cmd.exe parses its own command line differently from the CRT, so check argument fidelity with PowerShell-free
    // tooling: the test re-runs itself in "echo" mode.
    pf::ProcessSpec spec{pf::executablePath(), {"--echo", "a b", "q\"uote", "back\\slash\\", ""}, tmp, {{"CC_TEST_VAR", "v1"}}, log};
#else
    pf::ProcessSpec spec{pf::executablePath(), {"--echo", "a b", "q\"uote", "back\\slash\\", ""}, tmp, {{"CC_TEST_VAR", "v1"}}, log};
#endif
    std::string err;
    const int rc = pf::runProcess(spec, &err);
    CHECK(rc == 7);
    std::ifstream f(log);
    std::string all((std::istreambuf_iterator<char>(f)), {});
    CHECK(all.find("[a b]") != std::string::npos);
    CHECK(all.find("[q\"uote]") != std::string::npos);
    CHECK(all.find("[back\\slash\\]") != std::string::npos);
    CHECK(all.find("[]") != std::string::npos);
    CHECK(all.find("env=v1") != std::string::npos);
    if (gFailures) std::cerr << "child output:\n" << all << "\n";
    pf::ProcessSpec missing{"definitely-not-a-program-cc", {}, {}, {}, {}};
    CHECK(pf::runProcess(missing, &err) == -1);
    std::error_code ec;
    fs::remove_all(tmp, ec);
}

static void testBridgeRoundTrip() {
    fb::AutomationBridge bridge;
    std::string err;
    const bool started = bridge.start("", err);
    if (!started) std::cerr << "bridge start: " << err << "\n";
    CHECK(started);
    if (!started) return;
    std::cout << "bridge endpoint: " << bridge.path() << "\n";

    // The main-thread role: answer requests until told to stop.
    std::atomic<bool> stop{false};
    std::thread server([&] {
        while (!stop) {
            fb::BridgeRequest r;
            if (bridge.pop(r)) {
                if (r.method == "echo") bridge.reply(r.conn, r.id, {{"echo", r.params}});
                else bridge.fail(r.conn, r.id, "UNKNOWN_METHOD", "no such method: " + r.method);
            } else {
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
        }
    });

    for (int round = 0; round < 2; ++round) {   // second round = reconnect after a clean disconnect
        Client c(bridge.path());
        CHECK(c.ok());
        if (!c.ok()) break;
        c.write("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"echo\",\"params\":{\"x\":" + std::to_string(round) + "}}\r\n");
        const auto j1 = nlohmann::json::parse(c.readLine());
        CHECK(j1["id"] == 1 && j1["result"]["echo"]["x"] == round);
        c.write("{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"nope\"}\n");
        const auto j2 = nlohmann::json::parse(c.readLine());
        CHECK(j2["error"]["data"]["fb_code"] == "UNKNOWN_METHOD");
        c.write("not json\n");
        const auto j3 = nlohmann::json::parse(c.readLine());
        CHECK(j3["error"]["data"]["fb_code"] == "PARSE_ERROR");
        // a large request split across many writes must still be framed as one line
        std::string big(200000, 'z');
        const std::string req = "{\"jsonrpc\":\"2.0\",\"id\":3,\"method\":\"echo\",\"params\":{\"s\":\"" + big + "\"}}\n";
        for (size_t i = 0; i < req.size(); i += 4096) c.write(req.substr(i, 4096));
        const auto j4 = nlohmann::json::parse(c.readLine());
        CHECK(j4["result"]["echo"]["s"].get<std::string>().size() == big.size());
        CHECK(bridge.connections().size() == 1);
        c.closeNow();
        for (int i = 0; i < 200 && bridge.takeClosed().empty(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    CHECK(bridge.connections().empty());
    stop = true;
    server.join();
    bridge.stop();
    CHECK(!bridge.running());
}

int main(int argc, char** argv) {
    if (argc >= 2 && std::string(argv[1]) == "--echo") {   // child mode for testProcess()
        for (int i = 2; i < argc; ++i) std::cout << "[" << argv[i] << "]\n";
        const char* v = std::getenv("CC_TEST_VAR");
        std::cout << "env=" << (v ? v : "") << "\n";
        return 7;
    }
    testProjectRoot();
    testAssetOverlay();
    testProcess();
    testBridgeRoundTrip();
    std::cout << (gFailures ? "platform_test: FAILED (" + std::to_string(gFailures) + ")" : std::string("platform_test: OK")) << "\n";
    return gFailures ? 1 : 0;
}
