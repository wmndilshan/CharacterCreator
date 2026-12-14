// automation bridge transport (see AutomationBridge.hpp). Linux/Unix only; on other platforms start() fails
// cleanly and the editor runs without automation.
#include "AutomationBridge.hpp"

#include <algorithm>
#include <chrono>
#include <cstring>

#if defined(__unix__) || defined(__APPLE__)
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#define FB_BRIDGE_UNIX 1
#endif

namespace fb {

namespace {
constexpr size_t kMaxLine = 4u << 20;   // 4 MiB per request line
}

double AutomationBridge::now() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

AutomationBridge::~AutomationBridge() { stop(); }

bool AutomationBridge::start(const std::string& path, std::string& err) {
#ifndef FB_BRIDGE_UNIX
    (void)path;
    err = "automation bridge: Unix domain sockets are not available on this platform";
    return false;
#else
    std::string p = path;
    if (p.empty()) {
        const char* rt = std::getenv("XDG_RUNTIME_DIR");
        std::string dir = rt && *rt ? std::string(rt) + "/character-creator" : "/tmp/character-creator-" + std::to_string(getuid());
        ::mkdir(dir.c_str(), 0700);
        struct stat st{};
        if (::stat(dir.c_str(), &st) != 0 || st.st_uid != getuid() || (st.st_mode & 0077)) {
            err = "automation bridge: socket directory " + dir + " is not private to this user";
            return false;
        }
        p = dir + "/" + std::to_string(getpid()) + ".sock";
    }
    sockaddr_un addr{};
    if (p.size() >= sizeof(addr.sun_path)) { err = "automation bridge: socket path too long"; return false; }
    ::unlink(p.c_str());
    listenFd_ = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (listenFd_ < 0) { err = std::string("socket: ") + std::strerror(errno); return false; }
    addr.sun_family = AF_UNIX;
    std::memcpy(addr.sun_path, p.c_str(), p.size() + 1);
    const mode_t old = ::umask(0177);   // the socket file is created 0600
    const int rc = ::bind(listenFd_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
    ::umask(old);
    if (rc != 0 || ::listen(listenFd_, 4) != 0) {
        err = std::string("bind/listen ") + p + ": " + std::strerror(errno);
        ::close(listenFd_); listenFd_ = -1;
        return false;
    }
    ::chmod(p.c_str(), 0600);
    int pf[2];
    if (::pipe2(pf, O_CLOEXEC | O_NONBLOCK) != 0) { err = "pipe"; ::close(listenFd_); listenFd_ = -1; return false; }
    wakeR_ = pf[0]; wakeW_ = pf[1];
    path_ = p;
    running_ = true;
    th_ = std::thread([this] { loop(); });
    return true;
#endif
}

void AutomationBridge::stop() {
#ifdef FB_BRIDGE_UNIX
    if (!running_) return;
    running_ = false;
    if (wakeW_ >= 0) { char c = 'q'; (void)!::write(wakeW_, &c, 1); }
    if (th_.joinable()) th_.join();
    for (auto& c : conns_) ::close(c.fd);
    conns_.clear();
    if (listenFd_ >= 0) ::close(listenFd_);
    if (wakeR_ >= 0) ::close(wakeR_);
    if (wakeW_ >= 0) ::close(wakeW_);
    listenFd_ = wakeR_ = wakeW_ = -1;
    if (!path_.empty()) ::unlink(path_.c_str());
#endif
}

bool AutomationBridge::pop(BridgeRequest& out) {
    std::lock_guard<std::mutex> lk(mu_);
    if (in_.empty()) return false;
    out = std::move(in_.front());
    in_.pop_front();
    return true;
}

void AutomationBridge::send(int conn, const std::string& line) {
    {
        std::lock_guard<std::mutex> lk(mu_);
        out_.push_back({conn, line + "\n"});
    }
#ifdef FB_BRIDGE_UNIX
    if (wakeW_ >= 0) { char c = 'w'; (void)!::write(wakeW_, &c, 1); }
#endif
}

void AutomationBridge::reply(int conn, const nlohmann::json& id, const nlohmann::json& result) {
    if (id.is_null()) return;
    send(conn, nlohmann::json{{"jsonrpc", "2.0"}, {"id", id}, {"result", result}}.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace));
}

void AutomationBridge::fail(int conn, const nlohmann::json& id, const std::string& code, const std::string& message, const nlohmann::json& data) {
    if (id.is_null()) return;
    nlohmann::json e = {{"code", -32000}, {"message", message}, {"data", {{"fb_code", code}}}};
    if (!data.is_null()) e["data"]["detail"] = data;
    send(conn, nlohmann::json{{"jsonrpc", "2.0"}, {"id", id}, {"error", e}}.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace));
}

void AutomationBridge::notify(int conn, const std::string& method, const nlohmann::json& params) {
    const std::string line = nlohmann::json{{"jsonrpc", "2.0"}, {"method", method}, {"params", params}}.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
    if (conn) { send(conn, line); return; }
    for (int c : connections()) send(c, line);
}

std::vector<int> AutomationBridge::connections() {
    std::lock_guard<std::mutex> lk(mu_);
    return live_;
}

std::vector<int> AutomationBridge::takeClosed() {
    std::lock_guard<std::mutex> lk(mu_);
    std::vector<int> c;
    c.swap(closed_);
    return c;
}

void AutomationBridge::loop() {
#ifdef FB_BRIDGE_UNIX
    while (running_) {
        {   // move queued output into the per-connection write buffers
            std::lock_guard<std::mutex> lk(mu_);
            while (!out_.empty()) {
                auto& o = out_.front();
                for (auto& c : conns_) if (c.id == o.first) c.wbuf += o.second;
                out_.pop_front();
            }
        }
        std::vector<pollfd> fds;
        fds.push_back({listenFd_, POLLIN, 0});
        fds.push_back({wakeR_, POLLIN, 0});
        for (auto& c : conns_) fds.push_back({c.fd, short(POLLIN | (c.wbuf.empty() ? 0 : POLLOUT)), 0});
        if (::poll(fds.data(), fds.size(), 250) < 0) { if (errno == EINTR) continue; break; }
        if (fds[1].revents & POLLIN) { char b[256]; while (::read(wakeR_, b, sizeof(b)) > 0) {} }
        if (fds[0].revents & POLLIN) {
            const int fd = ::accept4(listenFd_, nullptr, nullptr, SOCK_CLOEXEC | SOCK_NONBLOCK);
            if (fd >= 0) {
                // only the same user may connect (the socket mode already enforces it; checked again via SO_PEERCRED)
                bool ok = true;
#ifdef SO_PEERCRED
                ucred cr{};
                socklen_t len = sizeof(cr);
                if (::getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cr, &len) == 0 && cr.uid != getuid()) ok = false;
#endif
                if (!ok) ::close(fd);
                else {
                    conns_.push_back({fd, nextId_++, {}, {}});
                    std::lock_guard<std::mutex> lk(mu_);
                    live_.push_back(conns_.back().id);
                }
            }
        }
        std::vector<int> dead;
        for (size_t i = 0; i < conns_.size(); ++i) {
            Conn& c = conns_[i];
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
                c.rbuf.append(buf, size_t(n));
                size_t nl;
                while ((nl = c.rbuf.find('\n')) != std::string::npos) {
                    std::string line = c.rbuf.substr(0, nl);
                    c.rbuf.erase(0, nl + 1);
                    if (line.empty() || line == "\r") continue;
                    BridgeRequest r;
                    r.conn = c.id;
                    r.received = now();
                    try {
                        auto j = nlohmann::json::parse(line);
                        r.id = j.value("id", nlohmann::json());
                        r.method = j.value("method", std::string());
                        r.params = j.value("params", nlohmann::json::object());
                        if (r.method.empty()) throw std::runtime_error("missing method");
                    } catch (const std::exception& e) {
                        c.wbuf += nlohmann::json{{"jsonrpc", "2.0"}, {"id", nullptr},
                                                 {"error", {{"code", -32700}, {"message", std::string("parse error: ") + e.what()}, {"data", {{"fb_code", "PARSE_ERROR"}}}}}}.dump() + "\n";
                        continue;
                    }
                    std::lock_guard<std::mutex> lk(mu_);
                    in_.push_back(std::move(r));
                }
                if (c.rbuf.size() > kMaxLine) { dead.push_back(c.id); }
            }
        }
        for (int id : dead) {
            auto it = std::find_if(conns_.begin(), conns_.end(), [&](const Conn& c) { return c.id == id; });
            if (it == conns_.end()) continue;
            ::close(it->fd);
            conns_.erase(it);
            std::lock_guard<std::mutex> lk(mu_);
            live_.erase(std::remove(live_.begin(), live_.end(), id), live_.end());
            closed_.push_back(id);
        }
    }
#endif
}

}  // namespace fb
