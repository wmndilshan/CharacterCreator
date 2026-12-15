// Win32 named-pipe implementation of cc/platform/LocalIpcServer.hpp.
//
// One I/O thread drives every pipe instance with overlapped I/O and WaitForMultipleObjects:
//   - one listening instance with a pending ConnectNamedPipe (a new instance is created as soon as a client takes it);
//   - per connection, one outstanding ReadFile and at most one outstanding WriteFile;
//   - an auto-reset wake event so send()/close()/stop() from other threads are picked up immediately.
// WaitForMultipleObjects accepts at most 64 handles, which bounds the number of simultaneous clients (kMaxConns);
// the editor normally has one or two (agent + a test client).
#include "cc/platform/LocalIpcServer.hpp"

#include "cc/platform/Platform.hpp"

#include <windows.h>
#include <sddl.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>

namespace cc::platform {

namespace {

constexpr size_t kReadChunk = 64 * 1024;
constexpr size_t kMaxConns = 30;   // 2 handles each + wake + listen <= 64
constexpr DWORD kPipeBuffer = 256 * 1024;

std::wstring currentUserSid() {
    HANDLE tok = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok)) return {};
    DWORD len = 0;
    GetTokenInformation(tok, TokenUser, nullptr, 0, &len);
    std::vector<unsigned char> buf(len);
    std::wstring out;
    if (GetTokenInformation(tok, TokenUser, buf.data(), len, &len)) {
        LPWSTR s = nullptr;
        if (ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(buf.data())->User.Sid, &s)) { out = s; LocalFree(s); }
    }
    CloseHandle(tok);
    return out;
}

std::string fnvHex(const std::wstring& s) {
    std::uint64_t h = 1469598103934665603ull;
    for (wchar_t c : s) { h ^= std::uint64_t(c); h *= 1099511628211ull; }
    char b[17];
    snprintf(b, sizeof(b), "%016llx", static_cast<unsigned long long>(h));
    return std::string(b, 12);
}

std::wstring widen(const std::string& s) { return fromUtf8(s).wstring(); }

}  // namespace

struct LocalIpcServer::Impl {
    struct Conn {
        int id = 0;
        HANDLE pipe = INVALID_HANDLE_VALUE;
        OVERLAPPED rov{};
        OVERLAPPED wov{};
        bool readPending = false;
        bool writePending = false;
        std::vector<char> rbuf = std::vector<char>(kReadChunk);
        std::string wcur;                 // bytes of the write in flight
        std::deque<std::string> wq;       // waiting behind it
        bool dead = false;
    };

    std::string endpoint;
    std::wstring pipeName;
    Callbacks cb;
    std::atomic<bool> running{false};
    std::thread th;
    HANDLE wake = nullptr;

    std::mutex mu;                                       // guards outbox / closeReq
    std::deque<std::pair<int, std::string>> outbox;
    std::vector<int> closeReq;

    // I/O thread only
    HANDLE listenPipe = INVALID_HANDLE_VALUE;
    OVERLAPPED cov{};
    bool connectPending = false;
    std::vector<Conn*> conns;
    int nextId = 1;
    PSECURITY_DESCRIPTOR sd = nullptr;
    SECURITY_ATTRIBUTES sa{};

    bool createListener(bool first, std::string* err) {
        DWORD openMode = PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED;
        if (first) openMode |= FILE_FLAG_FIRST_PIPE_INSTANCE;
        listenPipe = CreateNamedPipeW(pipeName.c_str(), openMode,
                                      PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
                                      PIPE_UNLIMITED_INSTANCES, kPipeBuffer, kPipeBuffer, 0, &sa);
        if (listenPipe == INVALID_HANDLE_VALUE) {
            if (err) *err = "CreateNamedPipe failed (error " + std::to_string(GetLastError()) + ")";
            return false;
        }
        ResetEvent(cov.hEvent);
        connectPending = false;
        if (ConnectNamedPipe(listenPipe, &cov)) {
            SetEvent(cov.hEvent);
        } else {
            const DWORD e = GetLastError();
            if (e == ERROR_IO_PENDING) connectPending = true;
            else if (e == ERROR_PIPE_CONNECTED) SetEvent(cov.hEvent);   // client raced in before ConnectNamedPipe
            else {
                CloseHandle(listenPipe);
                listenPipe = INVALID_HANDLE_VALUE;
                if (err) *err = "ConnectNamedPipe failed (error " + std::to_string(e) + ")";
                return false;
            }
        }
        return true;
    }

    void startRead(Conn& c) {
        if (c.dead || c.readPending) return;
        ResetEvent(c.rov.hEvent);
        if (ReadFile(c.pipe, c.rbuf.data(), DWORD(c.rbuf.size()), nullptr, &c.rov) || GetLastError() == ERROR_IO_PENDING)
            c.readPending = true;   // completion (synchronous or not) signals rov.hEvent
        else
            c.dead = true;
    }

    void startWrite(Conn& c) {
        if (c.dead || c.writePending || c.wq.empty()) return;
        c.wcur = std::move(c.wq.front());
        c.wq.pop_front();
        ResetEvent(c.wov.hEvent);
        if (WriteFile(c.pipe, c.wcur.data(), DWORD(c.wcur.size()), nullptr, &c.wov) || GetLastError() == ERROR_IO_PENDING)
            c.writePending = true;
        else
            c.dead = true;
    }

    void destroy(Conn* c) {
        if (c->readPending || c->writePending) {
            CancelIoEx(c->pipe, nullptr);
            DWORD n = 0;
            if (c->readPending) GetOverlappedResult(c->pipe, &c->rov, &n, TRUE);
            if (c->writePending) GetOverlappedResult(c->pipe, &c->wov, &n, TRUE);
        }
        // No FlushFileBuffers: on a pipe server it blocks until the client has read everything, so a client that
        // stopped reading would hang this I/O thread (and editor shutdown) forever. Output the client has not read
        // yet is discarded by the disconnect.
        DisconnectNamedPipe(c->pipe);
        CloseHandle(c->pipe);
        CloseHandle(c->rov.hEvent);
        CloseHandle(c->wov.hEvent);
        delete c;
    }

    void loop() {
        while (running) {
            {   // hand queued output and close requests to their connections
                std::lock_guard<std::mutex> lk(mu);
                while (!outbox.empty()) {
                    auto& o = outbox.front();
                    for (Conn* c : conns) if (c->id == o.first) { c->wq.push_back(std::move(o.second)); break; }
                    outbox.pop_front();
                }
                for (int id : closeReq)
                    for (Conn* c : conns) if (c->id == id) c->dead = true;
                closeReq.clear();
            }
            for (Conn* c : conns) startWrite(*c);
            reapDead();

            std::vector<HANDLE> hs;
            hs.push_back(wake);
            const bool canAccept = listenPipe != INVALID_HANDLE_VALUE;
            if (canAccept) hs.push_back(cov.hEvent);
            const size_t base = hs.size();
            for (Conn* c : conns) { hs.push_back(c->rov.hEvent); hs.push_back(c->wov.hEvent); }
            const DWORD w = WaitForMultipleObjects(DWORD(hs.size()), hs.data(), FALSE, 250);
            if (!running) break;
            if (w == WAIT_TIMEOUT || w == WAIT_FAILED) continue;
            const size_t idx = size_t(w - WAIT_OBJECT_0);
            if (idx == 0) continue;   // woken: loop top moves the outbox

            if (canAccept && idx == 1) {
                DWORD n = 0;
                const bool ok = !connectPending || GetOverlappedResult(listenPipe, &cov, &n, FALSE);
                if (ok && conns.size() < kMaxConns) {
                    Conn* c = new Conn();
                    c->id = nextId++;
                    c->pipe = listenPipe;
                    c->rov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
                    c->wov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
                    conns.push_back(c);
                    if (cb.onOpen) cb.onOpen(c->id);
                    startRead(*c);
                } else {
                    DisconnectNamedPipe(listenPipe);
                    CloseHandle(listenPipe);
                }
                listenPipe = INVALID_HANDLE_VALUE;
                createListener(false, nullptr);   // keep accepting
                continue;
            }

            // A connection event. Several may be signalled; service every one that is ready, not only `idx`.
            for (size_t i = 0; i < conns.size(); ++i) {
                Conn& c = *conns[i];
                DWORD n = 0;
                if (c.readPending && WaitForSingleObject(c.rov.hEvent, 0) == WAIT_OBJECT_0) {
                    c.readPending = false;
                    if (GetOverlappedResult(c.pipe, &c.rov, &n, FALSE) && n > 0) {
                        if (cb.onData) cb.onData(c.id, std::string_view(c.rbuf.data(), n));
                        startRead(c);
                    } else if (GetLastError() == ERROR_MORE_DATA) {   // message-mode only; byte pipes never report it
                        startRead(c);
                    } else {
                        c.dead = true;   // ERROR_BROKEN_PIPE: the client closed
                    }
                }
                if (c.writePending && WaitForSingleObject(c.wov.hEvent, 0) == WAIT_OBJECT_0) {
                    c.writePending = false;
                    if (GetOverlappedResult(c.pipe, &c.wov, &n, FALSE)) {
                        if (n < c.wcur.size()) c.wq.push_front(c.wcur.substr(n));
                        c.wcur.clear();
                        startWrite(c);
                    } else {
                        c.dead = true;
                    }
                }
            }
            (void)base;
        }
        for (Conn* c : conns) { const int id = c->id; destroy(c); if (cb.onClose) cb.onClose(id); }
        conns.clear();
        if (listenPipe != INVALID_HANDLE_VALUE) {
            CancelIoEx(listenPipe, nullptr);
            CloseHandle(listenPipe);
            listenPipe = INVALID_HANDLE_VALUE;
        }
    }

    void reapDead() {
        for (auto it = conns.begin(); it != conns.end();) {
            if ((*it)->dead) {
                const int id = (*it)->id;
                destroy(*it);
                it = conns.erase(it);
                if (cb.onClose) cb.onClose(id);
            } else {
                ++it;
            }
        }
    }
};

LocalIpcServer::LocalIpcServer() : impl_(std::make_unique<Impl>()) {}
LocalIpcServer::~LocalIpcServer() { stop(); }

std::string LocalIpcServer::defaultEndpoint(std::string* err) {
    const std::wstring sid = currentUserSid();
    if (sid.empty()) {
        if (err) *err = "cannot read the current user's SID";
        return {};
    }
    return "\\\\.\\pipe\\character-creator-" + fnvHex(sid) + "-" + std::to_string(processId());
}

bool LocalIpcServer::start(const std::string& endpoint, Callbacks callbacks, std::string& err) {
    if (impl_->running) { err = "already running"; return false; }
    Impl& m = *impl_;
    m.endpoint = endpoint.empty() ? defaultEndpoint(&err) : endpoint;
    if (m.endpoint.empty()) return false;
    if (m.endpoint.rfind("\\\\.\\pipe\\", 0) != 0) { err = "a Windows bridge endpoint must be \\\\.\\pipe\\<name>"; return false; }
    m.pipeName = widen(m.endpoint);
    m.cb = std::move(callbacks);

    // DACL: generic-all for the current user only ("P" = protected, nothing inherited). Administrators and other
    // users on the machine cannot open the pipe.
    const std::wstring sid = currentUserSid();
    const std::wstring sddl = L"D:P(A;;GA;;;" + sid + L")";
    if (sid.empty() || !ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1, &m.sd, nullptr)) {
        err = "cannot build the pipe security descriptor";
        return false;
    }
    m.sa = {sizeof(SECURITY_ATTRIBUTES), m.sd, FALSE};
    m.wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    m.cov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!m.createListener(true, &err)) {
        CloseHandle(m.wake); CloseHandle(m.cov.hEvent);
        m.wake = m.cov.hEvent = nullptr;
        LocalFree(m.sd); m.sd = nullptr;
        if (GetLastError() == ERROR_ACCESS_DENIED) err += ": the pipe name is already in use";
        return false;
    }
    m.running = true;
    m.th = std::thread([this] { impl_->loop(); });
    return true;
}

void LocalIpcServer::stop() {
    Impl& m = *impl_;
    if (!m.running) return;
    m.running = false;
    SetEvent(m.wake);
    if (m.th.joinable()) m.th.join();
    CloseHandle(m.wake);
    CloseHandle(m.cov.hEvent);
    m.wake = m.cov.hEvent = nullptr;
    if (m.sd) { LocalFree(m.sd); m.sd = nullptr; }
}

bool LocalIpcServer::running() const { return impl_->running; }
const std::string& LocalIpcServer::endpoint() const { return impl_->endpoint; }

void LocalIpcServer::send(int conn, std::string bytes) {
    {
        std::lock_guard<std::mutex> lk(impl_->mu);
        impl_->outbox.emplace_back(conn, std::move(bytes));
    }
    if (impl_->wake) SetEvent(impl_->wake);
}

void LocalIpcServer::close(int conn) {
    {
        std::lock_guard<std::mutex> lk(impl_->mu);
        impl_->closeReq.push_back(conn);
    }
    if (impl_->wake) SetEvent(impl_->wake);
}

}  // namespace cc::platform
