#pragma once
// local automation bridge. A Unix domain socket (mode 0600, in a 0700 per-user directory) carrying
// newline-delimited JSON-RPC 2.0. The socket thread only parses and queues; every request is executed by the editor's
// main thread (ImGui/OpenGL ownership), which replies when the action has really completed (possibly frames later).
#include <nlohmann/json.hpp>

#include <atomic>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace fb {

struct BridgeRequest {
    int conn = 0;                 // connection id (0 = none)
    nlohmann::json id;            // JSON-RPC id (null for notifications)
    std::string method;
    nlohmann::json params;
    double received = 0.0;        // seconds (steady clock)
};

class AutomationBridge {
public:
    static constexpr const char* kProtocol = "fb-automation/1";
    ~AutomationBridge();
    // path empty: $XDG_RUNTIME_DIR/facebuilder/<pid>.sock (fallback /tmp/character-creator-<uid>/<pid>.sock)
    bool start(const std::string& path, std::string& err);
    void stop();
    bool running() const { return running_; }
    const std::string& path() const { return path_; }

    bool pop(BridgeRequest& out);                                      // main thread
    void reply(int conn, const nlohmann::json& id, const nlohmann::json& result);
    void fail(int conn, const nlohmann::json& id, const std::string& code, const std::string& message,
              const nlohmann::json& data = nlohmann::json());
    void notify(int conn, const std::string& method, const nlohmann::json& params);   // conn 0: broadcast
    std::vector<int> connections();
    std::vector<int> takeClosed();                                      // connections closed since the last call
    static double now();

private:
    void loop();
    void send(int conn, const std::string& line);
    std::string path_;
    int listenFd_ = -1, wakeR_ = -1, wakeW_ = -1;
    std::thread th_;
    std::atomic<bool> running_{false};
    std::mutex mu_;
    std::deque<BridgeRequest> in_;
    std::deque<std::pair<int, std::string>> out_;
    std::vector<int> closed_;
    struct Conn { int fd; int id; std::string rbuf, wbuf; };
    std::vector<Conn> conns_;          // socket thread only
    std::vector<int> live_;            // guarded by mu_
    int nextId_ = 1;
};

}  // namespace fb
