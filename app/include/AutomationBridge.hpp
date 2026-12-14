#pragma once
// Local automation bridge: newline-delimited JSON-RPC 2.0 over a same-user local endpoint
// (cc::platform::LocalIpcServer: a Unix socket on Linux, a named pipe on Windows).
//
// Threading: the transport's I/O thread only frames lines, parses them and queues requests. Every request is
// executed by the editor's main thread (ImGui/OpenGL ownership), which calls reply() when the action has really
// completed, possibly frames later. reply()/fail()/notify() may be called from any thread.
#include <cc/platform/LocalIpcServer.hpp>

#include <nlohmann/json.hpp>

#include <deque>
#include <map>
#include <mutex>
#include <string>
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
    // endpoint empty: the per-user default (Linux $XDG_RUNTIME_DIR/character-creator/<pid>.sock,
    // Windows \\.\pipe\character-creator-<user>-<pid>)
    bool start(const std::string& endpoint, std::string& err);
    void stop();
    bool running() const { return server_.running(); }
    const std::string& path() const { return server_.endpoint(); }

    bool pop(BridgeRequest& out);                                      // main thread
    void reply(int conn, const nlohmann::json& id, const nlohmann::json& result);
    void fail(int conn, const nlohmann::json& id, const std::string& code, const std::string& message,
              const nlohmann::json& data = nlohmann::json());
    void notify(int conn, const std::string& method, const nlohmann::json& params);   // conn 0: broadcast
    std::vector<int> connections();
    std::vector<int> takeClosed();                                      // connections closed since the last call
    static double now();

private:
    void onData(int conn, std::string_view bytes);   // I/O thread
    void send(int conn, const std::string& line);

    cc::platform::LocalIpcServer server_;
    std::mutex mu_;
    std::deque<BridgeRequest> in_;
    std::vector<int> closed_;
    std::vector<int> live_;
    std::map<int, std::string> rbuf_;   // partial request line per connection (I/O thread only)
};

}  // namespace fb
