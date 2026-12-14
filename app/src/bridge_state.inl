// automation bridge state, included in main() right after ReplayCmd (the replay lambdas below tag, fail and
// acknowledge bridge requests). The dispatcher is bridge_dispatch.inl.
    static bool gAutoExclusive = false;       // automation is driving the window: real OS input is held back
    int replayMods = 0;                       // injected modifier bitmask (GLFW_MOD_*)
    bool replayTypingEnter = true;            // press Enter after typed text (P16 typeui behaviour)
    bool replayReleasePending = false;        // drag: release on the frame after the last move
    bool bridgeLockInput = false;             // session option: hold back real input for the whole session
    fb::AutomationBridge bridge;
    bool bridgeOn = false;
    fs::path bridgeOutDir;
    struct BridgePending {
        int conn = 0;
        nlohmann::json id;
        std::string method;
        nlohmann::json result = nlohmann::json::object();
        double t0 = 0.0, deadline = 0.0;
        int frame0 = 0;
        uint64_t version0 = 0;
        bool dead = false;
        uint32_t targetId = 0;
        bool checkValue = false;
        double expectValue = 0.0, tolerance = 0.0;
    };
    std::map<int, BridgePending> bridgePending;
    int bridgeNextReq = 1;
    int bridgeFrame = 0;
    int lastVpX = 0, lastVpY = 0, lastVpW = 1, lastVpH = 1, lastFbW = 1, lastFbH = 1;   // GL viewport of the 3D view
    std::deque<nlohmann::json> bridgeErrors;
    std::ofstream bridgeTrace;
    auto bridgeLogError = [&](const nlohmann::json& e) {
        bridgeErrors.push_back(e);
        if (bridgeErrors.size() > 200) bridgeErrors.pop_front();
    };
    static std::mutex bridgeTraceMu;   // the capture worker also writes the trace
    auto bridgeTraceWrite = [&](const nlohmann::json& e) {
        std::lock_guard<std::mutex> lk(bridgeTraceMu);
        if (bridgeTrace.is_open()) bridgeTrace << e.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace) << "\n" << std::flush;
    };
    auto bridgeReqDead = [&](int r) {
        auto it = bridgePending.find(r);
        return it == bridgePending.end() || it->second.dead;
    };
    auto bridgeFailReq = [&](int r, const std::string& code, const std::string& msg) {
        auto it = bridgePending.find(r);
        if (it == bridgePending.end() || it->second.dead) return;
        it->second.dead = true;
        bridge.fail(it->second.conn, it->second.id, code, msg, it->second.result);
        const double ms = (fb::AutomationBridge::now() - it->second.t0) * 1000.0;
        bridgeLogError({{"method", it->second.method}, {"code", code}, {"message", msg}, {"frame", bridgeFrame}});
        bridgeTraceWrite({{"dir", "fail"}, {"req", r}, {"method", it->second.method}, {"code", code}, {"message", msg}, {"ms", ms}});
        bridgePending.erase(it);
    };
    auto bridgeNoteTarget = [&](int r, const std::string& label, float x0, float y0, float x1, float y1) {
        auto it = bridgePending.find(r);
        if (it == bridgePending.end()) return;
        it->second.result["target"] = {{"selector", label}, {"rect", {x0, y0, x1, y1}}};
    };
    // forward declared: completes a UI-event request (defined in bridge_dispatch.inl, needs the probe + state)
    std::function<void(int)> bridgeAck;
