// Regression test for the bridge shutdown hang (fixed in e5a3af9): the Windows pipe server used to FlushFileBuffers
// each pipe before disconnecting it, which blocks until the client has read every byte. A client that stopped reading
// (tests/test_capture.py leaves replies unread) hung the I/O thread, so the editor never exited after studio.quit.
//
//   1. a client that never reads while the server queues megabytes of replies: stop() returns promptly
//   2. a client that vanishes mid-reply: the server keeps serving, and a new client gets a correct echo
//   3. an idle connected client: stop() returns promptly and onClose fires for it
//
// Each stop() runs under a watchdog: a hang fails the test (exit 2) instead of hanging ctest.
#include "cc/platform/LocalIpcServer.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <thread>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#endif

using cc::platform::LocalIpcServer;
using Clock = std::chrono::steady_clock;

static int gFails = 0;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); ++gFails; } } while (0)

namespace {

// Minimal blocking client over the platform's native endpoint.
struct Client {
#ifdef _WIN32
    HANDLE h = INVALID_HANDLE_VALUE;
    bool open(const std::string& ep) {
        for (int i = 0; i < 50; ++i) {
            h = CreateFileA(ep.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
            if (h != INVALID_HANDLE_VALUE) return true;
            if (GetLastError() == ERROR_PIPE_BUSY) WaitNamedPipeA(ep.c_str(), 200);
            else std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        return false;
    }
    bool write(const std::string& s) { DWORD n = 0; return WriteFile(h, s.data(), DWORD(s.size()), &n, nullptr) && n == s.size(); }
    std::string readAtLeast(size_t want) {
        std::string out; char buf[65536]; DWORD n = 0;
        while (out.size() < want && ReadFile(h, buf, sizeof buf, &n, nullptr) && n) out.append(buf, n);
        return out;
    }
    void close() { if (h != INVALID_HANDLE_VALUE) CloseHandle(h); h = INVALID_HANDLE_VALUE; }
#else
    int fd = -1;
    bool open(const std::string& ep) {
        fd = socket(AF_UNIX, SOCK_STREAM, 0);
        sockaddr_un a{}; a.sun_family = AF_UNIX;
        std::snprintf(a.sun_path, sizeof a.sun_path, "%s", ep.c_str());
        for (int i = 0; i < 50; ++i) {
            if (connect(fd, reinterpret_cast<sockaddr*>(&a), sizeof a) == 0) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        return false;
    }
    bool write(const std::string& s) { return ::write(fd, s.data(), s.size()) == ssize_t(s.size()); }
    std::string readAtLeast(size_t want) {
        std::string out; char buf[65536];
        while (out.size() < want) { ssize_t n = ::read(fd, buf, sizeof buf); if (n <= 0) break; out.append(buf, size_t(n)); }
        return out;
    }
    void close() { if (fd >= 0) ::close(fd); fd = -1; }
#endif
    ~Client() { close(); }
};

// stop() under a watchdog. Returns the elapsed milliseconds; exits the process if stop() never returns.
double stopWithWatchdog(LocalIpcServer& s, double limitMs) {
    std::atomic<bool> done{false};
    const auto t0 = Clock::now();
    std::thread w([&] {
        while (!done.load()) {
            if (std::chrono::duration<double, std::milli>(Clock::now() - t0).count() > limitMs) {
                std::fprintf(stderr, "FAIL: LocalIpcServer::stop() still blocked after %.0f ms (shutdown hang)\n", limitMs);
                std::fflush(stderr);
                std::_Exit(2);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    });
    s.stop();
    done = true;
    w.join();
    return std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
}

struct Counters {
    std::mutex m;
    std::condition_variable cv;
    int opens = 0, closes = 0, requests = 0;
    int lastConn = -1;
};

LocalIpcServer::Callbacks echoCallbacks(LocalIpcServer& srv, Counters& k, size_t replyBytes) {
    LocalIpcServer::Callbacks cb;
    cb.onOpen = [&k](int c) { std::lock_guard<std::mutex> l(k.m); ++k.opens; k.lastConn = c; k.cv.notify_all(); };
    cb.onClose = [&k](int) { std::lock_guard<std::mutex> l(k.m); ++k.closes; k.cv.notify_all(); };
    cb.onData = [&srv, &k, replyBytes](int c, std::string_view bytes) {
        int reqs = 0;
        for (char ch : bytes) reqs += (ch == '\n');
        for (int i = 0; i < reqs; ++i) srv.send(c, replyBytes ? std::string(replyBytes, 'x') + "\n" : std::string("ok\n"));
        std::lock_guard<std::mutex> l(k.m); k.requests += reqs; k.cv.notify_all();
    };
    return cb;
}

template <class P> bool waitFor(Counters& k, P pred, int ms = 5000) {
    std::unique_lock<std::mutex> l(k.m);
    return k.cv.wait_for(l, std::chrono::milliseconds(ms), [&] { return pred(); });
}

std::string uniqueEndpoint(const char* tag) {
    std::string err;
    std::string ep = LocalIpcServer::defaultEndpoint(&err);
    return ep.empty() ? ep : ep + "-" + tag;
}

}  // namespace

int main() {
    // 1. client stops reading while 8 x 1 MiB replies are queued (more than any pipe / socket buffer)
    {
        LocalIpcServer srv; Counters k; std::string err;
        CHECK(srv.start(uniqueEndpoint("noread"), echoCallbacks(srv, k, 1u << 20), err));
        Client c;
        CHECK(c.open(srv.endpoint()));
        CHECK(c.write("a\nb\nc\nd\ne\nf\ng\nh\n"));
        CHECK(waitFor(k, [&] { return k.requests == 8; }));
        std::this_thread::sleep_for(std::chrono::milliseconds(200));   // let the server block on the full pipe
        const double ms = stopWithWatchdog(srv, 5000.0);
        std::printf("stop() with an unread 8 MiB backlog: %.1f ms\n", ms);
        CHECK(ms < 2000.0);
        CHECK(!srv.running());
    }
    // 1b. the exact test_capture.py shape: 8 small replies completed into the pipe buffer and never read (no write in
    //     flight to cancel). FlushFileBuffers in the disconnect path blocked forever here.
    {
        LocalIpcServer srv; Counters k; std::string err;
        CHECK(srv.start(uniqueEndpoint("unread"), echoCallbacks(srv, k, 4096), err));
        Client c;
        CHECK(c.open(srv.endpoint()));
        CHECK(c.write("a\nb\nc\nd\ne\nf\ng\nh\n"));
        CHECK(waitFor(k, [&] { return k.requests == 8; }));
        std::this_thread::sleep_for(std::chrono::milliseconds(200));   // replies land in the pipe buffer
        const double ms = stopWithWatchdog(srv, 5000.0);
        std::printf("stop() with 8 unread buffered replies: %.1f ms\n", ms);
        CHECK(ms < 2000.0);
    }
    // 2. a client vanishes mid-reply; the server keeps serving
    {
        LocalIpcServer srv; Counters k; std::string err;
        CHECK(srv.start(uniqueEndpoint("vanish"), echoCallbacks(srv, k, 256u << 10), err));
        {
            Client c;
            CHECK(c.open(srv.endpoint()));
            CHECK(c.write("a\nb\nc\nd\n"));
            CHECK(waitFor(k, [&] { return k.requests == 4; }));
            c.close();
        }
        CHECK(waitFor(k, [&] { return k.closes == 1; }));
        CHECK(srv.running());
        Client d;
        CHECK(d.open(srv.endpoint()));
        CHECK(d.write("z\n"));
        const std::string r = d.readAtLeast((256u << 10) + 1);
        CHECK(r.size() == (256u << 10) + 1 && r.back() == '\n' && r.front() == 'x');
        d.close();
        CHECK(stopWithWatchdog(srv, 5000.0) < 2000.0);
    }
    // 3. an idle connected client
    {
        LocalIpcServer srv; Counters k; std::string err;
        CHECK(srv.start(uniqueEndpoint("idle"), echoCallbacks(srv, k, 0), err));
        Client c;
        CHECK(c.open(srv.endpoint()));
        CHECK(waitFor(k, [&] { return k.opens == 1; }));
        const double ms = stopWithWatchdog(srv, 5000.0);
        CHECK(ms < 2000.0);
        std::lock_guard<std::mutex> l(k.m);
        CHECK(k.closes == 1);
    }
    if (gFails) { std::fprintf(stderr, "ipc_shutdown_test: %d failure(s)\n", gFails); return 1; }
    std::printf("ipc_shutdown_test: all passed\n");
    return 0;
}
