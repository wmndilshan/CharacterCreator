#pragma once
/// @file LocalIpcServer.hpp
/// Byte-stream server reachable only by the current user on this machine. It carries the automation bridge.
///
///   Linux:   Unix domain socket, mode 0600 inside a 0700 directory, peer uid checked with SO_PEERCRED.
///   Windows: named pipe \\.\pipe\character-creator-<user-sid-hash>-<pid> with a DACL that grants access to the
///            current user's SID only, PIPE_REJECT_REMOTE_CLIENTS (never reachable over SMB), and
///            FILE_FLAG_FIRST_PIPE_INSTANCE (another process cannot pre-create the name to intercept clients).
///
/// Node's net.connect(path) and Python file I/O both open these endpoints natively on each platform, so the AI agent
/// and the test clients need no platform-specific transport code.
///
/// Threading: callbacks run on the server's own I/O thread. send() and close() may be called from any thread.
/// Lifetime: stop() (or the destructor) joins the I/O thread; no callback runs after stop() returns.
#include <functional>
#include <memory>
#include <string>
#include <string_view>

namespace cc::platform {

class LocalIpcServer {
public:
    struct Callbacks {
        std::function<void(int conn)> onOpen;
        std::function<void(int conn, std::string_view bytes)> onData;
        std::function<void(int conn)> onClose;
    };

    LocalIpcServer();
    ~LocalIpcServer();
    LocalIpcServer(const LocalIpcServer&) = delete;
    LocalIpcServer& operator=(const LocalIpcServer&) = delete;

    /// Default endpoint for this process (socket path / pipe name), unique per user and pid.
    static std::string defaultEndpoint(std::string* err = nullptr);

    /// Start listening. An empty endpoint selects defaultEndpoint().
    bool start(const std::string& endpoint, Callbacks callbacks, std::string& err);
    void stop();
    bool running() const;
    const std::string& endpoint() const;

    /// Queue bytes for a connection. Unknown or closed connection ids are ignored.
    void send(int conn, std::string bytes);
    /// Close a connection (onClose follows on the I/O thread).
    void close(int conn);

    struct Impl;   // per-platform state (public only so the platform files can define it)

private:
    std::unique_ptr<Impl> impl_;
};

}  // namespace cc::platform
