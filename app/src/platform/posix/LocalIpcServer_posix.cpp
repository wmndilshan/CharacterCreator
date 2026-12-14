// Unix-domain-socket implementation of cc/platform/LocalIpcServer.hpp (the original Linux bridge transport,
// moved here unchanged in behaviour: 0600 socket in a 0700 per-user directory, SO_PEERCRED uid check, poll loop
// with a self-pipe for wake-ups).
#include "cc/platform/LocalIpcServer.hpp"

#include "cc/platform/Platform.hpp"

#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>

namespace cc::platform {

struct LocalIpcServer::Impl {
    struct Conn { int fd; int id; std::string wbuf; };
    std::string endpoint;
    Callbacks cb;
    std::atomic<bool> running{false};
    std::thread th;
    int listenFd = -1, wakeR = -1, wakeW = -1;
    std::mutex mu;
    std::deque<std::pair<int, std::string>> outbox;
    std::vector<int> closeReq;
    std::vector<Conn> conns;   // I/O thread only
    int nextId = 1;

    void wakeUp() { if (wakeW >= 0) { char c = 'w'; (void)!::write(wakeW, &c, 1); } }

    void loop() {
        while (running) {
            std::vector<int> dead;
            {
                std::lock_guard<std::mutex> lk(mu);
                while (!outbox.empty()) {
                    auto& o = outbox.front();
                    for (auto& c : conns) if (c.id == o.first) c.wbuf += o.second;
                    outbox.pop_front();
                }
                dead.swap(closeReq);
            }
            std::vector<pollfd> fds;
            fds.push_back({listenFd, POLLIN, 0});
            fds.push_back({wakeR, POLLIN, 0});
            for (auto& c : conns) fds.push_back({c.fd, short(POLLIN | (c.wbuf.empty() ? 0 : POLLOUT)), 0});
            if (dead.empty() && ::poll(fds.data(), fds.size(), 250) < 0) { if (errno == EINTR) continue; break; }
            if (fds[1].revents & POLLIN) { char b[256]; while (::read(wakeR, b, sizeof(b)) > 0) {} }
            if (fds[0].revents & POLLIN) {
                const int fd = ::accept4(listenFd, nullptr, nullptr, SOCK_CLOEXEC | SOCK_NONBLOCK);
                if (fd >= 0) {
                    bool ok = true;
#ifdef SO_PEERCRED
                    ucred cr{};
                    socklen_t len = sizeof(cr);
                    if (::getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cr, &len) == 0 && cr.uid != getuid()) ok = false;
#endif
                    if (!ok) ::close(fd);
                    else {
                        conns.push_back({fd, nextId++, {}});
                        if (cb.onOpen) cb.onOpen(conns.back().id);
                    }
                }
            }
            for (size_t i = 0; i + 2 < fds.size() && i < conns.size(); ++i) {
                Conn& c = conns[i];
                const short re = fds[i + 2].revents;
                if (re & POLLOUT && !c.wbuf.empty()) {
                    const ssize_t n = ::send(c.fd, c.wbuf.data(), c.wbuf.size(), MSG_NOSIGNAL);
                    if (n > 0) c.wbuf.erase(0, size_t(n));
                    else if (n < 0 && errno != EAGAIN) { dead.push_back(c.id); continue; }
                }
                if (re & (POLLIN | POLLHUP | POLLERR)) {
                    char buf[65536];
                    const ssize_t n = ::recv(c.fd, buf, sizeof(buf), 0);
                    if (n <= 0) { if (n == 0 || errno != EAGAIN) dead.push_back(c.id); continue; }
                    if (cb.onData) cb.onData(c.id, std::string_view(buf, size_t(n)));
                }
            }
            for (int id : dead) {
                auto it = std::find_if(conns.begin(), conns.end(), [&](const Conn& c) { return c.id == id; });
                if (it == conns.end()) continue;
                ::close(it->fd);
                conns.erase(it);
                if (cb.onClose) cb.onClose(id);
            }
        }
        for (auto& c : conns) { ::close(c.fd); if (cb.onClose) cb.onClose(c.id); }
        conns.clear();
    }
};

LocalIpcServer::LocalIpcServer() : impl_(std::make_unique<Impl>()) {}
LocalIpcServer::~LocalIpcServer() { stop(); }

std::string LocalIpcServer::defaultEndpoint(std::string* err) {
    const fs::path dir = runtimeDir(err);
    if (dir.empty()) return {};
    return (dir / (std::to_string(processId()) + ".sock")).string();
}

bool LocalIpcServer::start(const std::string& endpoint, Callbacks callbacks, std::string& err) {
    Impl& m = *impl_;
    if (m.running) { err = "already running"; return false; }
    std::string p = endpoint.empty() ? defaultEndpoint(&err) : endpoint;
    if (p.empty()) return false;
    sockaddr_un addr{};
    if (p.size() >= sizeof(addr.sun_path)) { err = "socket path too long"; return false; }
    ::unlink(p.c_str());
    m.listenFd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (m.listenFd < 0) { err = std::string("socket: ") + std::strerror(errno); return false; }
    addr.sun_family = AF_UNIX;
    std::memcpy(addr.sun_path, p.c_str(), p.size() + 1);
    const mode_t old = ::umask(0177);   // the socket file is created 0600
    const int rc = ::bind(m.listenFd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
    ::umask(old);
    if (rc != 0 || ::listen(m.listenFd, 4) != 0) {
        err = std::string("bind/listen ") + p + ": " + std::strerror(errno);
        ::close(m.listenFd); m.listenFd = -1;
        return false;
    }
    ::chmod(p.c_str(), 0600);
    int pf[2];
    if (::pipe2(pf, O_CLOEXEC | O_NONBLOCK) != 0) { err = "pipe"; ::close(m.listenFd); m.listenFd = -1; return false; }
    m.wakeR = pf[0]; m.wakeW = pf[1];
    m.endpoint = p;
    m.cb = std::move(callbacks);
    m.running = true;
    m.th = std::thread([this] { impl_->loop(); });
    return true;
}

void LocalIpcServer::stop() {
    Impl& m = *impl_;
    if (!m.running) return;
    m.running = false;
    m.wakeUp();
    if (m.th.joinable()) m.th.join();
    if (m.listenFd >= 0) ::close(m.listenFd);
    if (m.wakeR >= 0) ::close(m.wakeR);
    if (m.wakeW >= 0) ::close(m.wakeW);
    m.listenFd = m.wakeR = m.wakeW = -1;
    if (!m.endpoint.empty()) ::unlink(m.endpoint.c_str());
}

bool LocalIpcServer::running() const { return impl_->running; }
const std::string& LocalIpcServer::endpoint() const { return impl_->endpoint; }

void LocalIpcServer::send(int conn, std::string bytes) {
    { std::lock_guard<std::mutex> lk(impl_->mu); impl_->outbox.emplace_back(conn, std::move(bytes)); }
    impl_->wakeUp();
}

void LocalIpcServer::close(int conn) {
    { std::lock_guard<std::mutex> lk(impl_->mu); impl_->closeReq.push_back(conn); }
    impl_->wakeUp();
}

}  // namespace cc::platform
