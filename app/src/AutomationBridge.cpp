// JSON-RPC framing of the automation bridge (see AutomationBridge.hpp). The byte transport is
// cc::platform::LocalIpcServer; this file is identical on every platform.
#include "AutomationBridge.hpp"

#include <algorithm>
#include <chrono>

namespace fb {

namespace {
constexpr size_t kMaxLine = 4u << 20;   // 4 MiB per request line; a client exceeding it is disconnected
}

double AutomationBridge::now() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

AutomationBridge::~AutomationBridge() { stop(); }

bool AutomationBridge::start(const std::string& endpoint, std::string& err) {
    cc::platform::LocalIpcServer::Callbacks cb;
    cb.onOpen = [this](int c) {
        std::lock_guard<std::mutex> lk(mu_);
        live_.push_back(c);
    };
    cb.onData = [this](int c, std::string_view b) { onData(c, b); };
    cb.onClose = [this](int c) {
        rbuf_.erase(c);
        std::lock_guard<std::mutex> lk(mu_);
        live_.erase(std::remove(live_.begin(), live_.end(), c), live_.end());
        closed_.push_back(c);
    };
    if (!server_.start(endpoint, std::move(cb), err)) {
        err = "automation bridge: " + err;
        return false;
    }
    return true;
}

void AutomationBridge::stop() { server_.stop(); }

void AutomationBridge::onData(int conn, std::string_view bytes) {
    std::string& buf = rbuf_[conn];
    buf.append(bytes.data(), bytes.size());
    size_t nl;
    while ((nl = buf.find('\n')) != std::string::npos) {
        std::string line = buf.substr(0, nl);
        buf.erase(0, nl + 1);
        if (!line.empty() && line.back() == '\r') line.pop_back();   // CRLF from Windows clients
        if (line.empty()) continue;
        BridgeRequest r;
        r.conn = conn;
        r.received = now();
        try {
            auto j = nlohmann::json::parse(line);
            r.id = j.value("id", nlohmann::json());
            r.method = j.value("method", std::string());
            r.params = j.value("params", nlohmann::json::object());
            if (r.method.empty()) throw std::runtime_error("missing method");
        } catch (const std::exception& e) {
            server_.send(conn, nlohmann::json{{"jsonrpc", "2.0"}, {"id", nullptr},
                                              {"error", {{"code", -32700}, {"message", std::string("parse error: ") + e.what()},
                                                         {"data", {{"fb_code", "PARSE_ERROR"}}}}}}.dump() + "\n");
            continue;
        }
        std::lock_guard<std::mutex> lk(mu_);
        in_.push_back(std::move(r));
    }
    if (buf.size() > kMaxLine) server_.close(conn);
}

bool AutomationBridge::pop(BridgeRequest& out) {
    std::lock_guard<std::mutex> lk(mu_);
    if (in_.empty()) return false;
    out = std::move(in_.front());
    in_.pop_front();
    return true;
}

void AutomationBridge::send(int conn, const std::string& line) { server_.send(conn, line + "\n"); }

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

}  // namespace fb
