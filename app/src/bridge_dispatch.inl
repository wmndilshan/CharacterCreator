// automation bridge dispatcher, included in main() after the studio UI state (ccUi) exists. Everything here runs
// on the main thread. Three execution paths, reported in every result as "path":
//   ui_event - mouse/keyboard events injected through the captured GLFW callbacks (the replay engine), exactly the path a
//              user's input takes; the request completes when the events have been consumed and the UI has re-laid out
//   command  - explicit typed application commands (timeline keys, channel values, camera, save/load/export) executed
//              between frames with an undo-history commit
//   read     - inspection only (UI tree, state, performance, screenshots)
    static const int kSmplParent[24] = {-1, 0, 0, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 9, 9, 12, 13, 14, 16, 17, 18, 19, 20, 21};
    std::vector<std::function<void(fb::CharacterCreatorContext&, fb::CharacterCreatorActions&)>> bridgeCtxQueue;
    struct BridgeCapture { int req; std::string name; std::string region; int maxW; };
    std::vector<BridgeCapture> bridgeCaptures;
    struct BridgeWaiter { int req; std::function<bool(nlohmann::json&)> test; int every; };
    std::vector<BridgeWaiter> bridgeWaiters;
    struct BridgeDeferred { int req; nlohmann::json params; std::function<int(void)> attempt; };   // attempt: 1 done, 0 retry, -1 failed
    std::vector<BridgeDeferred> bridgeDeferred;
    std::deque<double> bridgeFrameMs;
    int bridgeSessionConn = 0;
    std::string bridgeSessionClient;
    int bridgeCaptureSeq = 0;
    std::vector<fs::path> bridgeAllowedRoots;

    auto hex8 = [](uint32_t v) { char b[16]; std::snprintf(b, sizeof(b), "%08x", v); return std::string(b); };
    auto ctlJson = [&](const fb::UiControl& c) {
        nlohmann::json j = {{"id", hex8(c.id)}, {"label", c.label}, {"role", c.role}, {"panel", c.panel}, {"window", c.window},
                            {"rect", {std::round(c.x0), std::round(c.y0), std::round(c.x1), std::round(c.y1)}},
                            {"visible", c.visible}, {"clipped", c.clipped}, {"enabled", c.enabled}, {"selected", c.selected},
                            {"focused", c.focused}, {"hovered", c.hovered}, {"nth", c.nth}, {"ops", c.ops()}, {"icon", c.icon}};
        if (c.hasValue) {
            j["text"] = c.text;
            if (c.numeric) { j["value"] = c.value; j["min"] = c.vmin; j["max"] = c.vmax; }
            if (c.valueStale) j["value_stale"] = true;
        }
        return j;
    };
    auto lower = [](std::string s) { for (auto& ch : s) ch = char(std::tolower((unsigned char)ch)); return s; };
    // selector: "Label" | {"id": "1a2b3c4d"} | {"label": ..., "panel": ..., "role": ..., "nth": n, "match": "exact|contains"}
    auto resolveSelector = [&](const nlohmann::json& sel, fb::UiControl& out, std::string& code, std::string& msg, nlohmann::json& cand) {
        cand = nlohmann::json::array();
        if (sel.is_object() && sel.contains("id")) {
            const uint32_t id = uint32_t(std::stoul(sel["id"].get<std::string>(), nullptr, 16));
            if (!fb::uiProbeById(id, out)) { code = "CONTROL_NOT_FOUND"; msg = "no control with id " + sel["id"].get<std::string>(); return false; }
            if (!out.visible) { code = "CONTROL_NOT_VISIBLE"; msg = "control " + out.label + " is not currently submitted (hidden panel?)"; return false; }
            return true;
        }
        std::string label = sel.is_string() ? sel.get<std::string>() : (sel.is_object() && sel.contains("label") && sel["label"].is_string() ? sel["label"].get<std::string>() : std::string());
        const std::string panel = (sel.is_object() && sel.contains("panel") && sel["panel"].is_string()) ? sel["panel"].get<std::string>() : std::string();
        const std::string role = (sel.is_object() && sel.contains("role") && sel["role"].is_string()) ? sel["role"].get<std::string>() : std::string();
        const bool contains = sel.is_object() && sel.contains("match") && sel["match"].is_string() && sel["match"].get<std::string>() == "contains";
        const int nth = (sel.is_object() && sel.contains("nth") && sel["nth"].is_number_integer()) ? sel["nth"].get<int>() : -1;
        if (label.empty()) { code = "INVALID_PARAMS"; msg = "selector needs id or label"; return false; }
        std::vector<fb::UiControl> hits, near;
        for (const auto& c : fb::uiProbeControls(false)) {
            if (!panel.empty() && lower(c.panel).find(lower(panel)) == std::string::npos && lower(c.window).find(lower(panel)) == std::string::npos) continue;
            if (!role.empty() && c.role != role) continue;
            const bool eq = contains ? lower(c.label).find(lower(label)) != std::string::npos : c.label == label;
            if (eq) hits.push_back(c);
            else if (lower(c.label).find(lower(label)) != std::string::npos || lower(label).find(lower(c.label)) != std::string::npos) near.push_back(c);
        }
        if (hits.empty()) {
            code = "CONTROL_NOT_FOUND";
            msg = "no visible control matches '" + label + "'" + (panel.empty() ? "" : " in panel " + panel);
            for (size_t i = 0; i < near.size() && i < 12; ++i) cand.push_back(ctlJson(near[i]));
            return false;
        }
        // prefer fully visible (unclipped) controls when the same label appears clipped too
        if (nth >= 0) {
            if (nth >= int(hits.size())) { code = "CONTROL_NOT_FOUND"; msg = "only " + std::to_string(hits.size()) + " matches for '" + label + "'"; return false; }
            out = hits[size_t(nth)];
            return true;
        }
        if (hits.size() > 1) {
            std::vector<fb::UiControl> unclipped;
            for (auto& h : hits) if (!h.clipped && h.x1 > h.x0) unclipped.push_back(h);
            if (unclipped.size() == 1) { out = unclipped[0]; return true; }
            code = "AMBIGUOUS_CONTROL";
            msg = std::to_string(hits.size()) + " controls are labelled '" + label + "': pass id, panel, role or nth";
            for (size_t i = 0; i < hits.size() && i < 12; ++i) cand.push_back(ctlJson(hits[i]));
            return false;
        }
        out = hits[0];
        return true;
    };
    static double capCollectMsMax = 0.0, capIssueMsMax = 0.0, capCollectMsSum = 0.0, capIssueMsSum = 0.0;
    static int capCollectN = 0, capIssueN = 0;
    auto bridgePerf = [&]() {
        std::vector<double> v(bridgeFrameMs.begin(), bridgeFrameMs.end());
        nlohmann::json j = {{"fps_smooth", smoothFps}, {"frames_sampled", v.size()}};
        if (!v.empty()) {
            double sum = 0; for (double x : v) sum += x;
            std::sort(v.begin(), v.end());
            const double p99 = v[std::min(v.size() - 1, size_t(0.99 * v.size()))];
            j["frame_ms_mean"] = sum / v.size();
            j["frame_ms_p50"] = v[v.size() / 2];
            j["frame_ms_p99"] = p99;
            j["fps_mean"] = 1000.0 * v.size() / std::max(1e-6, sum);
            j["fps_1pct_low"] = 1000.0 / std::max(1e-6, p99);
            j["frame_ms_max"] = v.back();
            const double p50 = v[v.size() / 2];
            j["slow_frames_over_2x_p50"] = std::count_if(v.begin(), v.end(), [&](double x) { return x > 2.0 * p50; });
            j["frames_over_100ms"] = std::count_if(v.begin(), v.end(), [](double x) { return x > 100.0; });
            // P16 definition: mean of the slowest 1 % of frames (at least one frame)
            const size_t n1 = std::max<size_t>(1, v.size() / 100);
            double s1 = 0; for (size_t i = v.size() - n1; i < v.size(); ++i) s1 += v[i];
            j["fps_1pct_low_mean"] = 1000.0 * double(n1) / std::max(1e-6, s1);
        }
        j["ui_ms"] = lastUiMs; j["draw_ms"] = lastDrawMs; j["sim_ms"] = lastSimMs;
        j["capture_render_thread"] = {{"issue_ms_max", capIssueMsMax}, {"issue_ms_mean", capIssueN ? capIssueMsSum / capIssueN : 0.0}, {"issues", capIssueN},
                                      {"collect_ms_max", capCollectMsMax}, {"collect_ms_mean", capCollectN ? capCollectMsSum / capCollectN : 0.0}, {"collects", capCollectN}};
        if (gFBH) {
            // strands: in the groom (kept by the point budget); drawn_*: what the last frame actually drew (the
            // interactive tier draws an adaptive index budget, so drawn can be far below strands)
            const auto& rs = gFBH->renderer().lastStats;
            j["hair"] = {{"busy", gFBH->busy()}, {"status", gFBH->status}, {"strands", gFBH->groom().stats.strands}, {"quality", gFBH->quality()},
                         {"manual", gFBH->manualMode()}, {"points", gFBH->groom().pos.size()}, {"drawn_strands", rs.drawnStrands},
                         {"drawn_indices", rs.drawnVertices}, {"index_budget", gFBH->renderer().indexBudget},
                         {"auto_budget", gFBH->renderer().autoBudget}, {"lod_fraction", gFBH->renderer().effectiveLod()},
                         {"point_stride", gFBH->renderer().pointStride}, {"visible", istate.showHair}};
        }
        {
            const cc::platform::ProcessUsage pu = cc::platform::processUsage();
            const cc::rendering::GpuInfo gi = cc::rendering::queryCurrentContext();   // NVX counters (0 when the driver has none)
            j["memory"] = {{"rss_mib", pu.rssMiB}, {"peak_rss_mib", pu.peakRssMiB}, {"vram_total_mib", gi.vramTotalKiB / 1024.0},
                           {"vram_available_mib", gi.vramAvailableKiB / 1024.0}};
        }
        if (gBody) {   // non-live cloth rest detection: is the converged cloth asleep, and how far did it move last step
            const auto cr = gBody->clothRest();
            j["cloth"] = {{"asleep", cr.asleep}, {"idle_frames", cr.idleFrames}, {"calm_windows", cr.calmWindows}, {"jitter_p99_mm", cr.jitterP99Mm}, {"jitter_max_mm", cr.jitterMaxMm},
                          {"jitter_mean_mm", cr.jitterMeanMm}, {"drift_p99_mm", cr.driftP99Mm}, {"drift_max_mm", cr.driftMaxMm},
                          {"skipped_frames", cr.skippedFrames}, {"last_cloth_ms", gBody->lastClothMs},
                          {"sleep_enabled", gBody->clothRestSleep}, {"fixed_step", gBody->clothFixedStep},
                          {"ticks", cr.ticks}, {"dropped_ticks", cr.droppedTicks}};
        }
        {   // CPU frame stages (cc::perf): per-frame time of each stage over the same window
            const cc::perf::Report pr = cc::perf::report();
            nlohmann::json st = nlohmann::json::object();
            for (const auto& s : pr.stages)
                st[s.name] = {{"mean_ms", s.meanMs}, {"mean_active_ms", s.meanActiveMs}, {"p50_ms", s.p50Ms}, {"p95_ms", s.p95Ms},
                              {"p99_ms", s.p99Ms}, {"max_ms", s.maxMs}, {"active_frames", s.activeFrames},
                              {"calls_per_frame", s.callsPerFrame}, {"bytes_per_frame", s.bytesPerFrame},
                              {"allocs_per_frame", s.allocsPerFrame}};
            j["cpu"] = {{"frames", pr.frames}, {"frame_ms_mean", pr.frameMeanMs}, {"frame_ms_p50", pr.frameP50Ms}, {"frame_ms_p95", pr.frameP95Ms},
                        {"frame_ms_p99", pr.frameP99Ms}, {"frame_ms_max", pr.frameMaxMs},
                        {"allocs_per_frame", pr.allocsPerFrame}, {"allocs_per_frame_p99", pr.allocsP99},
                        {"alloc_bytes_per_frame", pr.allocBytesPerFrame}, {"alloc_counting", pr.allocCounting}, {"stages", st}};
            nlohmann::json sl = nlohmann::json::array();
            for (const auto& f : pr.slowest) {
                nlohmann::json fs = nlohmann::json::object();
                for (const auto& [nm, ms] : f.stages) fs[nm] = ms;
                sl.push_back({{"frame_ms", f.frameMs}, {"main_cpu_ms", f.mainCpuMs}, {"page_faults", f.faults}, {"allocs", f.allocs}, {"stages", fs}});
            }
            j["cpu"]["slowest"] = sl;
        }
        return j;
    };
    auto sceneHierarchy = [&]() {
        nlohmann::json ch = {{"type", "character"}, {"name", gFBH && gFBH->subject() ? gFBH->subject()->id : "character"}};
        nlohmann::json kids = nlohmann::json::array();
        kids.push_back({{"type", "head"}, {"name", "FLAME head"}, {"vertices", meshData.restPositions.size()}, {"licence", "FLAME 2020 (non-commercial)"}});
        if (gFBH) kids.push_back({{"type", "hair"}, {"name", gFBH->spec.name}, {"strands", gFBH->groom().stats.strands}, {"busy", gFBH->busy()}});
        if (gBody) {
            nlohmann::json joints = nlohmann::json::array();
            for (int j = 0; j < fb::kBodyJoints; ++j) {
                const glm::vec3 p = gBody->jointWorld(j);
                joints.push_back({{"index", j}, {"name", fb::smplJointName(j)}, {"parent", kSmplParent[j]},
                                  {"rot_deg", {gBody->pose.e[j].x, gBody->pose.e[j].y, gBody->pose.e[j].z}}, {"world", {p.x, p.y, p.z}}});
            }
            kids.push_back({{"type", "body"}, {"name", "SMPL body"}, {"enabled", gBody->enabled}, {"licence", "SMPL (non-commercial)"}, {"skeleton", joints}});
            nlohmann::json gs = nlohmann::json::array();
            for (const auto& g : gBody->garments())
                gs.push_back({{"name", g.name}, {"visible", g.visible}, {"category", g.category}, {"layer", g.layer}, {"dynamic", g.dynamic},
                              {"mode", !g.visible ? "off" : (g.dynamic && gBody->clothDynamics ? "dynamic_pbd" : "skin_following")},
                              {"color", {g.color.r, g.color.g, g.color.b}}, {"procedural", g.procedural}});
            kids.push_back({{"type", "garments"}, {"items", gs}});
            nlohmann::json acc = nlohmann::json::array();
            for (const auto& a : gBody->headAccessories()) acc.push_back({{"name", a.name}, {"visible", a.visible}});
            kids.push_back({{"type", "accessories"}, {"items", acc}});
        }
        ch["children"] = kids;
        return nlohmann::json{{"scene", {{"objects", nlohmann::json::array({ch})},
                                         {"camera", {{"yaw", camera.yawDeg()}, {"pitch", camera.pitchDeg()}, {"dist", camera.distance()}}},
                                         {"light", {{"preset", light.presetIdx}, {"key", light.keyIntensity}}}}}};
    };
    auto pathAllowed = [&](const fs::path& p) {
        std::error_code ec;
        const fs::path a = fs::weakly_canonical(fs::absolute(p), ec);
        for (const auto& r : bridgeAllowedRoots) {
            const fs::path rc = fs::weakly_canonical(r, ec);
            auto mm = std::mismatch(rc.begin(), rc.end(), a.begin(), a.end());
            if (mm.first == rc.end()) return true;
        }
        return false;
    };
    auto jsonPointerGet = [](const nlohmann::json& j, const std::string& ptr, nlohmann::json& out) {
        try { out = j.at(nlohmann::json::json_pointer(ptr)); return true; } catch (...) { return false; }
    };
    auto testCond = [&](const nlohmann::json& v, const std::string& op, const nlohmann::json& want) {
        if (op == "exists") return true;
        if (op == "eq") return v == want || (v.is_number() && want.is_number() && std::abs(v.get<double>() - want.get<double>()) < 1e-6);
        if (op == "ne") return v != want;
        if (op == "contains") return v.is_string() && want.is_string() && v.get<std::string>().find(want.get<std::string>()) != std::string::npos;
        if (v.is_number() && want.is_number()) {
            const double a = v.get<double>(), b = want.get<double>();
            if (op == "gt") return a > b;
            if (op == "lt") return a < b;
            if (op == "ge") return a >= b;
            if (op == "le") return a <= b;
            if (op == "near") return std::abs(a - b) <= 1e-3 + 1e-3 * std::abs(b);
        }
        return false;
    };
    auto isIdle = [&](nlohmann::json& why) {
        why = nlohmann::json::array();
        if (replayPc < replay.size() || !replayDrag.empty() || !replayTyping.empty() || replayReleasePending) why.push_back("ui_events_pending");
        if (gFBH && gFBH->busy()) why.push_back("hair_generating");
        if (gFBH && istate.showHair && gFBH->hairSettling()) why.push_back("hair_settling");   // at most 6 s after the last move
        if (dirtyGeometry) why.push_back("geometry_evaluation_pending");
        if (!bridgeCtxQueue.empty()) why.push_back("commands_pending");
        return why.empty();
    };

    // the bridge can also be started on demand from the AI Assistant panel ("Start Assistant"), so the
    // assistant works without launching the editor with --bridge.
    auto startBridge = [&]() {
        if (bridgeOn) return;
        std::string err;
        const std::string sock = !cfg.bridgeSocket.empty() ? cfg.bridgeSocket : (std::getenv("FB_BRIDGE_SOCKET") ? std::getenv("FB_BRIDGE_SOCKET") : "");
        if (bridge.start(sock, err)) {
            bridgeOn = true;
            fb::uiProbeEnable(true);
            bridgeOutDir = !cfg.bridgeOut.empty() ? fs::path(cfg.bridgeOut) : (std::getenv("FB_BRIDGE_OUT") ? fs::path(std::getenv("FB_BRIDGE_OUT")) : finalRoot / "artifacts" / "bridge");
            fs::create_directories(bridgeOutDir / "captures");
            bridgeTrace.open(bridgeOutDir / "bridge_trace.jsonl", std::ios::app);
            bridgeAllowedRoots = {finalRoot / "artifacts", bridgeOutDir, fs::path(ccUi.bundleDir).parent_path()};
            if (const char* r = std::getenv("FB_PROJECT_ROOTS")) {
#ifdef _WIN32
                constexpr char kRootSep = ';';   // ':' is part of a drive letter
#else
                constexpr char kRootSep = ':';
#endif
                std::stringstream ss(r); std::string item;
                while (std::getline(ss, item, kRootSep)) if (!item.empty()) bridgeAllowedRoots.push_back(cc::platform::fromUtf8(item));
            }
            // discovery file for agents (the socket path only; no secrets)
            // Linux: next to the socket; Windows: %LOCALAPPDATA%\CharacterCreator\run (a pipe has no directory).
            nlohmann::json disc = {{"socket", bridge.path()}, {"pid", cc::platform::processId()}, {"protocol", fb::AutomationBridge::kProtocol},
                                   {"out", cc::platform::toUtf8(bridgeOutDir)}, {"platform", cc::platform::kPlatformName}};
            if (const fs::path rd = cc::platform::runtimeDir(); !rd.empty()) std::ofstream(rd / "current.json") << disc.dump(1);
            std::cout << "[bridge] listening on " << bridge.path() << "\n";
            fb::assistantState().bridgeSocket = bridge.path();
            fb::assistantState().agentLog = (bridgeOutDir / "agent.log").string();
        } else {
            std::cerr << "[bridge] disabled: " << err << "\n";
            fb::assistantState().launchMsg = "Automation bridge failed: " + err;
        }
    };
    fb::assistantState().agentDir = (finalRoot / "agent").string();
    if (cfg.bridge || std::getenv("FB_BRIDGE")) startBridge();

    bridgeAck = [&](int r) {
        auto it = bridgePending.find(r);
        if (it == bridgePending.end() || it->second.dead) return;
        BridgePending& p = it->second;
        p.result["path"] = "ui_event";
        p.result["frames"] = bridgeFrame - p.frame0;
        p.result["ms"] = std::round((fb::AutomationBridge::now() - p.t0) * 10000.0) / 10.0;
        p.result["version_before"] = p.version0;
        p.result["version_after"] = fb::studioHistoryVersion();
        if (p.targetId) {
            fb::UiControl uc;
            if (fb::uiProbeById(p.targetId, uc)) {
                p.result["control_after"] = ctlJson(uc);
                if (p.checkValue && uc.numeric && std::abs(uc.value - p.expectValue) > p.tolerance) {
                    p.result["requested_value"] = p.expectValue;
                    bridgeFailReq(r, "VALUE_NOT_APPLIED", "control shows " + std::to_string(uc.value) + " after entering " + std::to_string(p.expectValue) + " (clamped or rejected)");
                    return;
                }
            }
        }
        bridge.reply(p.conn, p.id, p.result);
        bridgeTraceWrite({{"dir", "ok"}, {"req", r}, {"method", p.method}, {"path", "ui_event"}, {"ms", p.result["ms"]}, {"target", p.result.value("target", nlohmann::json())}});
        bridgePending.erase(it);
    };

    const std::set<std::string> kReadOnly = {"studio.hello", "studio.gpu", "studio.get_ui_tree", "studio.find_control", "studio.get_state", "studio.get_character_state",
                                             "studio.get_timeline_state", "studio.get_scene_hierarchy", "studio.get_selected_object", "studio.get_errors",
                                             "studio.get_performance", "studio.capture_screenshot", "studio.capture_viewport", "studio.wait_for_idle",
                                             "studio.wait_for_condition", "studio.cancel", "session.open", "session.close", "cmd.list_channels", "cmd.catalog",
                                             "assistant.attach", "assistant.poll", "assistant.post", "garment.library", "garment.state", "garment.view",
                                             "footwear.state", "wearable.state", "photo.status"};

    auto bridgeDispatch = [&](fb::BridgeRequest& rq) {
        const int r = bridgeNextReq++;
        BridgePending p;
        p.conn = rq.conn; p.id = rq.id; p.method = rq.method;
        p.t0 = rq.received;
        p.frame0 = bridgeFrame;
        p.version0 = fb::studioHistoryVersion();
        const double tmo = rq.params.value("timeout_ms", 20000.0);
        p.deadline = rq.received + std::clamp(tmo, 100.0, 600000.0) / 1000.0;
        bridgePending[r] = p;
        const std::string& m = rq.method;
        const nlohmann::json& a = rq.params;
        bridgeTraceWrite({{"dir", "req"}, {"req", r}, {"method", m}, {"params", a}, {"frame", bridgeFrame}});
        auto ok = [&](nlohmann::json res, const char* path) {
            res["path"] = path;
            res["version"] = fb::studioHistoryVersion();
            bridge.reply(rq.conn, rq.id, res);
            bridgeTraceWrite({{"dir", "ok"}, {"req", r}, {"method", m}, {"path", path}});
            bridgePending.erase(r);
        };
        auto fail = [&](const std::string& code, const std::string& msg, nlohmann::json data = nlohmann::json()) {
            if (data.is_object()) bridgePending[r].result.update(data);
            bridgeFailReq(r, code, msg);
        };
        if (bridgeSessionConn && rq.conn != bridgeSessionConn && !kReadOnly.count(m)) {
            fail("SESSION_LOCKED", "another automation client (" + bridgeSessionClient + ") holds the exclusive session");
            return;
        }
        try {
            // ------------------------------------------------------------ session / meta
            if (m == "studio.quit") {
                // Graceful shutdown on every platform (Windows has no SIGTERM): same path as the termination signal,
                // so the capture worker drains, GL objects are freed and the bridge endpoint is removed.
                ok({{"quitting", true}}, "command");
                gTermRequested = 1;
            } else if (m == "studio.gpu") {
                cc::rendering::GpuInfo g = cc::rendering::current();
                cc::rendering::refreshMemory(g);
                ok({{"gpu", cc::rendering::toJson(g)}}, "read");   // nested: ok() adds its own "version"
            } else if (m == "studio.hello") {
                ok({{"protocol", fb::AutomationBridge::kProtocol}, {"app", "Character Creator"}, {"pid", cc::platform::processId()}, {"platform", cc::platform::kPlatformName}, {"gpu", cc::rendering::toJson(cc::rendering::current())},
                    {"ui", useLegacyUiGlobal ? "legacy" : "studio"}, {"framebuffer", {lastFbW, lastFbH}},
                    {"out_dir", bridgeOutDir.string()}, {"session_owner", bridgeSessionClient},
                    {"paths", {"ui_event", "command", "read"}},
                    {"methods", {"session.open", "session.close", "studio.get_ui_tree", "studio.find_control", "studio.click_control",
                                 "studio.double_click_control", "studio.right_click_control", "studio.drag_control", "studio.drag_at", "studio.set_value",
                                 "studio.type_text", "studio.press_key", "studio.scroll", "studio.hover", "studio.capture_screenshot",
                                 "studio.capture_viewport", "studio.get_selected_object", "studio.get_scene_hierarchy", "studio.get_character_state",
                                 "studio.get_timeline_state", "studio.get_state", "studio.wait_for_idle", "studio.wait_for_condition", "studio.undo",
                                 "studio.redo", "studio.save_project", "studio.load_project", "studio.get_errors", "studio.get_performance",
                                 "studio.cancel", "cmd.list_channels", "cmd.catalog", "cmd.apply", "cmd.set_channel", "cmd.timeline", "cmd.camera", "cmd.export_glb",
                                 "assistant.attach", "assistant.poll", "assistant.post", "garment.library", "garment.state", "garment.view",
                                 "garment.command", "garment.fit", "garment.cancel", "garment.undo", "garment.redo", "garment.export_pattern",
                                 "footwear.set", "footwear.state", "wearable.add", "wearable.remove", "wearable.clear", "wearable.state",
                                 "photo.build", "photo.status"}}}, "read");
            } else if (m == "session.open") {
                if (bridgeSessionConn && bridgeSessionConn != rq.conn) { fail("SESSION_LOCKED", "session held by " + bridgeSessionClient); return; }
                bridgeSessionConn = rq.conn;
                bridgeSessionClient = a.value("client", std::string("agent"));
                bridgeLockInput = a.value("lock_input", false);
                ok({{"session", bridgeSessionClient}, {"exclusive", true}, {"lock_input", bridgeLockInput}}, "read");
            } else if (m == "session.close") {
                if (bridgeSessionConn == rq.conn) { bridgeSessionConn = 0; bridgeSessionClient.clear(); bridgeLockInput = false; }
                ok({{"closed", true}}, "read");
            } else if (m == "studio.cancel") {
                const nlohmann::json target = a.value("request_id", nlohmann::json());
                int n = 0;
                std::vector<int> kill;
                for (auto& [k, v] : bridgePending) if (k != r && v.conn == rq.conn && v.id == target) kill.push_back(k);
                for (int k : kill) { bridgeFailReq(k, "CANCELLED", "cancelled by client"); ++n; }
                ok({{"cancelled", n}}, "read");
            // ------------------------------------------------------------ inspection
            } else if (m == "studio.get_ui_tree") {
                const std::string panel = lower(a.value("panel", std::string()));
                const std::string role = a.value("role", std::string());
                const std::string contains = lower(a.value("contains", std::string()));
                const size_t limit = a.value("limit", 400);
                nlohmann::json arr = nlohmann::json::array();
                std::map<std::string, int> panels;
                size_t total = 0;
                for (const auto& c : fb::uiProbeControls(a.value("include_hidden", false))) {
                    panels[c.panel]++;
                    if (!panel.empty() && lower(c.panel).find(panel) == std::string::npos && lower(c.window).find(panel) == std::string::npos) continue;
                    if (!role.empty() && c.role != role) continue;
                    if (!contains.empty() && lower(c.label).find(contains) == std::string::npos) continue;
                    ++total;
                    if (arr.size() < limit) arr.push_back(ctlJson(c));
                }
                ok({{"controls", arr}, {"matched", total}, {"truncated", total > arr.size()}, {"panels", panels}, {"frame", bridgeFrame}}, "read");
            } else if (m == "studio.find_control") {
                fb::UiControl c; std::string code, msg; nlohmann::json cand;
                if (resolveSelector(a.value("selector", nlohmann::json(a.value("label", std::string()))), c, code, msg, cand)) ok({{"control", ctlJson(c)}}, "read");
                else fail(code, msg, {{"candidates", cand}});
            } else if (m == "studio.get_state" || m == "studio.get_character_state") {
                nlohmann::json st = buildState();
                if (m == "studio.get_character_state") st.erase("timeline");
                ok({{"state", st}}, "read");
            } else if (m == "studio.get_timeline_state") {
                ok({{"timeline", nlohmann::json::parse(timeline.toJson())}, {"time", timeline.time}, {"frame", int(std::lround(timeline.time * timeline.fps))},
                    {"playing", timeline.playing}, {"fps", timeline.fps}, {"duration", timeline.duration}, {"loop", timeline.loop},
                    {"range", {timeline.rangeStart, timeline.playEnd()}}}, "read");
            } else if (m == "studio.get_scene_hierarchy") {
                ok(sceneHierarchy(), "read");
            } else if (m == "studio.get_selected_object") {
                nlohmann::json s = {{"workspace", ccUi.workspace}, {"selected_joint", ccUi.selJoint}, {"selected_garment", ccUi.selGarment},
                                    {"selected_track", ccUi.tlSelTrack}};
                if (gBody && ccUi.selJoint >= 0 && ccUi.selJoint < fb::kBodyJoints) s["joint_name"] = fb::smplJointName(ccUi.selJoint);
                if (gBody && ccUi.selGarment >= 0 && ccUi.selGarment < int(gBody->garments().size())) s["garment_name"] = gBody->garments()[size_t(ccUi.selGarment)].name;
                ok(s, "read");
            } else if (m == "studio.get_errors") {
                nlohmann::json e = nlohmann::json::array();
                for (auto& x : bridgeErrors) e.push_back(x);
                if (a.value("clear", false)) bridgeErrors.clear();
                ok({{"errors", e}}, "read");
            } else if (m == "studio.get_performance") {
                if (a.value("reset", false)) { bridgeFrameMs.clear(); cc::perf::reset(); capCollectMsMax = capIssueMsMax = capCollectMsSum = capIssueMsSum = 0.0; capCollectN = capIssueN = 0; }
                ok(bridgePerf(), "read");
            } else if (m == "studio.capture_screenshot" || m == "studio.capture_viewport") {
                std::string name = a.value("name", std::string());
                for (auto& ch : name) if (!(std::isalnum((unsigned char)ch) || ch == '_' || ch == '-')) ch = '_';
                if (name.empty()) name = "cap";
                if (bridgeCaptures.size() >= 16) { fail("CAPTURE_BUSY", "16 captures already queued: retry later"); return; }
                bridgeCaptures.push_back({r, name, m == "studio.capture_viewport" ? "viewport" : a.value("region", std::string("full")), a.value("max_width", 0)});
            } else if (m == "studio.wait_for_idle") {
                bridgeWaiters.push_back({r, [&](nlohmann::json& res) { nlohmann::json why; const bool idle = isIdle(why); res["busy"] = why; return idle; }, 1});
            } else if (m == "studio.wait_for_condition") {
                const std::string ptr = a.value("pointer", std::string());
                const std::string op = a.value("op", std::string("exists"));
                const nlohmann::json want = a.value("value", nlohmann::json());
                if (ptr.empty() || ptr[0] != '/') { fail("INVALID_PARAMS", "pointer must be a JSON pointer into studio.get_state (e.g. /hair/spec/name)"); return; }
                bridgeWaiters.push_back({r, [&, ptr, op, want](nlohmann::json& res) {
                    nlohmann::json v;
                    const bool has = jsonPointerGet(buildState(), ptr, v);
                    res["value"] = has ? v : nlohmann::json();
                    return has && testCond(v, op, want);
                }, 4});
            // ------------------------------------------------------------ UI events (same path as a user's mouse/keyboard)
            } else if (m == "studio.click_control" || m == "studio.double_click_control" || m == "studio.right_click_control" || m == "studio.hover" ||
                       m == "studio.drag_control" || m == "studio.set_value" || m == "studio.type_text" || m == "studio.scroll" || m == "studio.undo" ||
                       m == "studio.redo") {
                if (useLegacyUiGlobal || istate.hideUi) { fail("UI_UNAVAILABLE", "the studio UI is not active"); return; }
                nlohmann::json sel = (a.contains("selector") && !a["selector"].is_null())
                                         ? a["selector"]
                                         : ((a.contains("label") && !a["label"].is_null()) || (a.contains("id") && !a["id"].is_null()) ? a : nlohmann::json());
                if (m == "studio.undo") sel = {{"label", "Undo"}, {"role", "button"}};
                if (m == "studio.redo") sel = {{"label", "Redo"}, {"role", "button"}};
                const bool needSel = !(m == "studio.type_text" && sel.is_null()) && !(m == "studio.scroll" && a.contains("x"));
                // resolve now; while the control is not yet laid out (workspace just switched, popup opening) retry for up to
                // `find_frames` frames like ImGui Test Engine's item lookup
                const int findFrames = a.value("find_frames", 30);
                auto params = a;
                auto attempt = [&, r, sel, needSel, params, findFrames, m]() -> int {
                    auto& pp = bridgePending[r];
                    fb::UiControl c; std::string code, msg; nlohmann::json cand;
                    if (needSel && !resolveSelector(sel, c, code, msg, cand)) {
                        if ((code == "CONTROL_NOT_FOUND" || code == "CONTROL_NOT_VISIBLE") && bridgeFrame - pp.frame0 < findFrames) return 0;
                        pp.result["candidates"] = cand;
                        bridgeFailReq(r, code, msg);
                        return -1;
                    }
                    if (needSel && !c.enabled) {
                        pp.result["control"] = ctlJson(c);
                        bridgeFailReq(r, "CONTROL_DISABLED", "'" + c.label + "' is disabled" + (m == "studio.undo" ? " (nothing to undo)" : m == "studio.redo" ? " (nothing to redo)" : ""));
                        return -1;
                    }
                    if (needSel && c.clipped && (c.x1 - c.x0 < 3 || c.y1 - c.y0 < 3)) {
                        pp.result["control"] = ctlJson(c);
                        bridgeFailReq(r, "CONTROL_CLIPPED", "'" + c.label + "' is scrolled out of view: scroll its panel first");
                        return -1;
                    }
                    const std::string tgt = needSel ? "#id:" + hex8(c.id) : std::string();
                    if (needSel) { pp.targetId = c.id; pp.result["control_before"] = ctlJson(c); }
                    auto push = [&](const std::string& op, std::vector<std::string> args) { replay.push_back(ReplayCmd{op, std::move(args), r}); };
                    if (m == "studio.click_control" || m == "studio.undo" || m == "studio.redo") push("clickui", {tgt});
                    else if (m == "studio.double_click_control") push("dblclickui", {tgt});
                    else if (m == "studio.right_click_control") push("rclickui", {tgt});
                    else if (m == "studio.hover") push("hoverui", {tgt});
                    else if (m == "studio.drag_control") {
                        push("dragui", {std::to_string(params.value("dx", 0.0)), std::to_string(params.value("dy", 0.0)), std::to_string(params.value("steps", 12)), tgt});
                    } else if (m == "studio.set_value") {
                        if (!params.contains("value") || !params["value"].is_number()) { bridgeFailReq(r, "INVALID_PARAMS", "value (number) required"); return -1; }
                        if (c.role != "slider") { bridgeFailReq(r, "WRONG_ROLE", "'" + c.label + "' is a " + c.role + ", not a slider/drag"); return -1; }
                        const double v = params["value"].get<double>();
                        if (c.vmax > c.vmin && (v < c.vmin - 1e-9 || v > c.vmax + 1e-9)) {
                            pp.result["min"] = c.vmin; pp.result["max"] = c.vmax;
                            bridgeFailReq(r, "OUT_OF_RANGE", "value " + std::to_string(v) + " outside [" + std::to_string(c.vmin) + ", " + std::to_string(c.vmax) + "]");
                            return -1;
                        }
                        char b[64]; std::snprintf(b, sizeof(b), "%.6g", v);
                        push("setvalui", {b, tgt});
                        pp.checkValue = true; pp.expectValue = v;
                        pp.tolerance = params.value("tolerance", std::max(1e-3, 0.002 * std::abs(c.vmax - c.vmin)));
                    } else if (m == "studio.type_text") {
                        const std::string text = params.value("text", std::string());
                        if (text.size() > 1000) { bridgeFailReq(r, "INVALID_PARAMS", "text longer than 1000 characters"); return -1; }
                        if (needSel) push("clickui", {tgt});
                        if (params.value("replace", true)) push("keyev", {std::to_string(GLFW_KEY_A), std::to_string(GLFW_MOD_CONTROL)});
                        push("chars", {text, params.value("submit", true) ? "enter" : "noenter"});
                        push("wait", {"2"});
                    } else if (m == "studio.scroll") {
                        if (needSel) push("wheelui", {std::to_string(params.value("notches", -3.0)), tgt});
                        else push("wheelat", {std::to_string(params.value("x", 0.0)), std::to_string(params.value("y", 0.0)), std::to_string(params.value("notches", -3.0))});
                    }
                    push("wait", {std::to_string(params.value("settle_frames", 2))});
                    push("__ack", {});
                    return 1;
                };
                bridgeDeferred.push_back({r, a, attempt});
            } else if (m == "studio.drag_at") {   // drag from window coordinates (box selection, empty canvas areas)
                if (useLegacyUiGlobal || istate.hideUi) { fail("UI_UNAVAILABLE", "the studio UI is not active"); return; }
                const double x = a.value("x", -1.0), y = a.value("y", -1.0);
                if (x < 0 || y < 0 || x >= lastFbW || y >= lastFbH) { fail("INVALID_PARAMS", "x/y must lie inside the window"); return; }
                const double x1 = std::clamp(x + a.value("dx", 0.0), 0.0, double(lastFbW - 1)), y1 = std::clamp(y + a.value("dy", 0.0), 0.0, double(lastFbH - 1));
                replay.push_back(ReplayCmd{"drag", {std::to_string(x), std::to_string(y), std::to_string(x1), std::to_string(y1), std::to_string(a.value("steps", 10))}, r});
                replay.push_back(ReplayCmd{"wait", {"2"}, r});
                replay.push_back(ReplayCmd{"__ack", {}, r});
            } else if (m == "studio.resize_window") {   // command path: set the window size (tests: resize-safe capture)
                const int nw = std::clamp(a.value("width", 0), 320, 8192), nh = std::clamp(a.value("height", 0), 240, 8192);
                glfwSetWindowSize(window, nw, nh);
                bridgeWaiters.push_back({r, [&, nw, nh](nlohmann::json& res) {
                    int fw = 0, fh = 0; glfwGetFramebufferSize(window, &fw, &fh);
                    res["framebuffer"] = {fw, fh};
                    res["requested"] = {nw, nh};
                    return std::abs(fw - nw) <= 8 && std::abs(fh - nh) <= 8;   // the window manager may clamp: then TIMEOUT
                }, 2});
            } else if (m == "studio.press_key") {
                if (useLegacyUiGlobal || istate.hideUi) { fail("UI_UNAVAILABLE", "the studio UI is not active"); return; }
                static const std::map<std::string, int> kKeys = {{"ENTER", GLFW_KEY_ENTER}, {"ESC", GLFW_KEY_ESCAPE}, {"ESCAPE", GLFW_KEY_ESCAPE},
                    {"TAB", GLFW_KEY_TAB}, {"BACKSPACE", GLFW_KEY_BACKSPACE}, {"DELETE", GLFW_KEY_DELETE}, {"LEFT", GLFW_KEY_LEFT},
                    {"RIGHT", GLFW_KEY_RIGHT}, {"UP", GLFW_KEY_UP}, {"DOWN", GLFW_KEY_DOWN}, {"HOME", GLFW_KEY_HOME}, {"END", GLFW_KEY_END},
                    {"SPACE", GLFW_KEY_SPACE}, {"F1", GLFW_KEY_F1}, {"F2", GLFW_KEY_F2}, {"F3", GLFW_KEY_F3}, {"F5", GLFW_KEY_F5}};
                std::string key = a.value("key", std::string());
                for (auto& ch : key) ch = char(std::toupper((unsigned char)ch));
                int k = -1;
                if (kKeys.count(key)) k = kKeys.at(key);
                else if (key.size() == 1 && ((key[0] >= 'A' && key[0] <= 'Z') || (key[0] >= '0' && key[0] <= '9'))) k = key[0];
                if (k < 0) { fail("INVALID_PARAMS", "unsupported key '" + key + "'"); return; }
                int mods = 0;
                for (const auto& mo : a.value("mods", nlohmann::json::array())) {
                    const std::string s = lower(mo.get<std::string>());
                    if (s == "ctrl" || s == "control") mods |= GLFW_MOD_CONTROL;
                    else if (s == "shift") mods |= GLFW_MOD_SHIFT;
                    else if (s == "alt") mods |= GLFW_MOD_ALT;
                }
                replay.push_back(ReplayCmd{"keyev", {std::to_string(k), std::to_string(mods)}, r});
                replay.push_back(ReplayCmd{"wait", {"2"}, r});
                replay.push_back(ReplayCmd{"__ack", {}, r});
            // ------------------------------------------------------------ garment engine (clo3d design commands)
            } else if (m.rfind("garment.", 0) == 0) {
                if (!gGarmentEngine) { fail("UNAVAILABLE", "the garment engine is not available (body / clo3d assets missing)"); return; }
                fb::GarmentEngine& ge = *gGarmentEngine;
                if (m == "garment.library") ok({{"library", ge.library()}}, "read");
                else if (m == "garment.state") ok({{"outfit", ge.outfitView()}, {"status", ge.status()}, {"report", ge.lastReport()}}, "read");
                else if (m == "garment.view") {
                    nlohmann::json v = ge.garmentView(a.value("instance", std::string()));
                    if (!v.value("ok", false)) { fail(v.value("error_code", std::string("UNKNOWN_INSTANCE")), v.value("error", std::string())); return; }
                    if (!a.value("geometry", false)) v.erase("edge_geometry");
                    ok({{"garment", v}}, "read");
                } else if (m == "garment.command") {
                    // one clo3d design command ("command") or an atomic batch ("commands"): one undo step
                    nlohmann::json res;
                    if (a.contains("commands")) res = ge.commands(a["commands"]);
                    else if (a.contains("command")) res = ge.command(a["command"], a.value("dry_run", false));
                    else { fail("INVALID_PARAMS", "garment.command needs 'command' (object) or 'commands' (array)"); return; }
                    if (!res.value("ok", false)) {
                        fail(res.value("error_code", std::string("COMMAND_FAILED")), res.value("error", std::string()),
                             {{"failed_index", res.value("failed_index", 0)}, {"issues", res.value("issues", nlohmann::json::array())}});
                        return;
                    }
                    res["status"] = ge.status();
                    ok(res, "command");
                } else if (m == "garment.fit") {
                    const std::string q = a.value("quality", std::string("final"));
                    if (q != "final" && q != "preview") { fail("INVALID_PARAMS", "quality must be 'final' or 'preview'"); return; }
                    if (gBody) ge.setBetas(gBody->shape.betas);
                    ge.requestFit(a.value("reason", std::string("bridge")), q);
                    ok({{"started", true}, {"quality", q}, {"status", ge.status()},
                        {"wait_hint", "studio.wait_for_condition pointer=/garments/state op=eq value=idle"}}, "command");
                } else if (m == "garment.cancel") { ge.cancelFit(); ok({{"status", ge.status()}}, "command"); }
                else if (m == "garment.undo") { const bool d = ge.undo(); ok({{"undone", d}, {"status", ge.status()}}, "command"); }
                else if (m == "garment.redo") { const bool d = ge.redo(); ok({{"redone", d}, {"status", ge.status()}}, "command"); }
                else if (m == "garment.export_pattern") {
                    // printable 1:1 sewing pattern (SVG, optional A4 tiles) of one garment or of every visible garment
                    const std::string inst = a.value("instance", std::string());
                    fs::path out = a.contains("path") ? fs::path(a.value("path", std::string()))
                                                      : finalRoot / "artifacts" / "patterns" / ((inst.empty() ? std::string("outfit") : inst) + ".svg");
                    if (!pathAllowed(out)) { fail("PATH_NOT_ALLOWED", "'" + out.string() + "' is outside the approved roots"); return; }
                    nlohmann::json o = nlohmann::json::object();
                    for (const char* k : {"tiles", "sheet_width_mm", "title"}) if (a.contains(k)) o[k] = a[k];
                    nlohmann::json res = ge.exportPattern(inst, out.string(), o);
                    if (!res.value("ok", false)) { fail(res.value("error_code", std::string("EXPORT_FAILED")), res.value("error", std::string())); return; }
                    // the reply envelope owns "path" (the dispatch route), so the written file travels as "file"
                    if (res.contains("path")) { res["file"] = res["path"]; res.erase("path"); }
                    ok(res, "command");
                }
                else fail("UNKNOWN_METHOD", "unknown garment method '" + m + "'");
            // ------------------------------------------------------------ clo3d Footwear & Wearables
            } else if (m == "footwear.state" || m == "wearable.state") {
                if (!gBody) { fail("UNAVAILABLE", "body system is not active"); return; }
                ok(nlohmann::json::parse(gBody->wearables().statusJson()), "read");
            } else if (m == "footwear.set" || m == "wearable.add" || m == "wearable.remove" || m == "wearable.clear") {
                if (useLegacyUiGlobal || istate.hideUi) { fail("UI_UNAVAILABLE", "the studio UI is not active"); return; }
                auto params = a;
                bridgeCtxQueue.push_back([&, r, m, params](fb::CharacterCreatorContext& ctx, fb::CharacterCreatorActions&) {
                    if (bridgeReqDead(r)) return;
                    if (!ctx.body) { bridgeFailReq(r, "UNAVAILABLE", "body system not active"); return; }
                    auto& we = ctx.body->wearables();
                    if (m == "footwear.set") {
                        if (params.value("clear", false)) {
                            we.clearFootwear();
                        } else {
                            clo3d::FootwearDefinition fdef;
                            if (const std::string why = fb::readFootwear(params, fdef); !why.empty()) { bridgeFailReq(r, "INVALID_PARAMS", why); return; }
                            std::string err;
                            if (!we.applyFootwearDefinition(fdef, &err)) { bridgeFailReq(r, "FOOTWEAR_FAILED", err); return; }
                            if (!ctx.body->enabled) ctx.body->enabled = true;
                            for (fb::BodyGarment& bg : ctx.body->garments()) if (bg.procedural && bg.name == "shoes") bg.visible = false;
                        }
                        ctx.body->markPoseDirty();
                    } else if (m == "wearable.add") {
                        const auto ak = clo3d::accessoryKindFromKey(params.value("kind", std::string("spectacles")));
                        if (ak == clo3d::AccessoryKind::None) { bridgeFailReq(r, "INVALID_PARAMS", "unknown wearable kind"); return; }
                        const auto side = clo3d::accessorySideFromKey(params.value("side", std::string("left")));
                        auto def = clo3d::AccessoryDefinition::make(ak, side);
                        if (params.contains("offsetMm") && params["offsetMm"].is_array() && params["offsetMm"].size() >= 3) {
                            const auto& o = params["offsetMm"];
                            def.placement.offset = clo3d::Vec3(o[0].get<float>(), o[1].get<float>(), o[2].get<float>()) * 0.001f;
                        }
                        if (params.contains("rotationDeg") && params["rotationDeg"].is_array() && params["rotationDeg"].size() >= 3) {
                            const auto& rd = params["rotationDeg"];
                            def.placement.rotationDeg = clo3d::Vec3(rd[0].get<float>(), rd[1].get<float>(), rd[2].get<float>());
                        }
                        if (params.contains("primaryColor") && params["primaryColor"].is_array() && params["primaryColor"].size() >= 3) {
                            const auto& c = params["primaryColor"];
                            def.primary.overrideColor = true;
                            def.primary.color = clo3d::Vec3(c[0].get<float>(), c[1].get<float>(), c[2].get<float>());
                        }
                        if (params.contains("secondaryColor") && params["secondaryColor"].is_array() && params["secondaryColor"].size() >= 3) {
                            const auto& c = params["secondaryColor"];
                            def.secondary.overrideColor = true;
                            def.secondary.color = clo3d::Vec3(c[0].get<float>(), c[1].get<float>(), c[2].get<float>());
                        }
                        std::string err;
                        if (we.addAccessory(def, &err) < 0) { bridgeFailReq(r, "WEARABLE_FAILED", err); return; }
                        if (!ctx.body->enabled) ctx.body->enabled = true;
                        ctx.body->markPoseDirty();
                    } else if (m == "wearable.remove") {
                        we.removeAccessory(params.value("index", 0));
                        ctx.body->markPoseDirty();
                    } else if (m == "wearable.clear") {
                        we.clearAccessories();
                        ctx.body->markPoseDirty();
                    }
                    nlohmann::json res = nlohmann::json::parse(we.statusJson());
                    res["path"] = "command";
                    res["version"] = fb::studioHistoryVersion();
                    bridge.reply(bridgePending[r].conn, bridgePending[r].id, res);
                    bridgeTraceWrite({{"dir", "ok"}, {"req", r}, {"method", m}, {"path", "command"}});
                    bridgePending.erase(r);
                });
            // ------------------------------------------------------------ typed internal commands (agent path)
            } else if (m == "cmd.catalog") {
                nlohmann::json hair = nlohmann::json::array(), hf = nlohmann::json::array(), mf = nlohmann::json::array(), ex = nlohmann::json::array();
                for (const auto& [id, label] : apply19::hairStyles()) hair.push_back({{"id", id}, {"label", label}});
                for (const auto& f : apply19::hairFields()) hf.push_back({{"name", f.name}, {"min", f.lo}, {"max", f.hi}, {"regenerates", f.geometry}});
                for (const auto& f : apply19::morphFields()) mf.push_back({{"name", f.name}, {"group", f.group}, {"min", f.lo}, {"max", f.hi}});
                for (const auto& e : fb::kExprStyleLibrary) ex.push_back(e.label);
                if (controller.hasPhotoFlameExpression()) ex.push_back("photo_flame");
                nlohmann::json body = nlohmann::json::object();
                if (gBody) {
                    nlohmann::json meas = nlohmann::json::array(), clips = nlohmann::json::array(), acc = nlohmann::json::array();
                    for (int k = 0; k < fb::kMeasCount; ++k) meas.push_back({{"name", fb::bodyMeasureName(k)}, {"value", gBody->measured()[size_t(k)]}});
                    for (const auto& c : gBody->motion.clips()) clips.push_back(c.name);
                    for (const auto& g : gBody->garments()) if (g.procedural) acc.push_back(g.name);
                    for (const auto& a : gBody->headAccessories()) acc.push_back(a.name);
                    body = {{"presets", fb::BodySystem::bodyPresetNames()}, {"poses", fb::posePresetNames()}, {"measurements", meas},
                            {"proportions", [] { std::vector<std::string> n; for (const auto& d : fb::proportionDefs()) n.push_back(d.id); return n; }()},
                            {"motions", clips}, {"accessories", acc}, {"regions", [&]() {
                                nlohmann::json rr = nlohmann::json::array();
                                for (const auto& d : fb::regionMorphDefs()) rr.push_back({{"id", d.id}, {"label", d.label}, {"lo_mm", d.lo}, {"hi_mm", d.hi}});
                                return rr; }()}, {"ik_chains", {"left_arm", "right_arm", "left_leg", "right_leg"}},
                            {"motion_graph_presets", {"Locomotion & Dance", "MediaPipe Dance Clusters", "ZD-ECN Performance", "Blank"}},
                            {"bone_masks", {"FullBody", "UpperBody", "LowerBody", "HeadNeck", "RightArm", "LeftArm"}},
                            {"blend_curves", {"Smoothstep", "Linear", "EaseInOut", "Inertial"}}};
                }
                nlohmann::json meshRegions = nlohmann::json::array();   // Phase 20 face mesh regions (face.mesh.select / sculpt)
                if (gMeshEd && gMeshEd->ready())
                    for (int rr = 1; rr < gMeshEd->regionCount(); ++rr) if (gMeshEd->regionIsSkin(rr)) meshRegions.push_back(gMeshEd->regionName(rr));
                ok({{"hair_styles", hair}, {"hair_fields", hf}, {"morphs", mf}, {"expressions", ex}, {"visemes", {"AA", "EE", "IH", "OH", "OO", "FV", "MBP", "SH"}},
                    {"mesh_regions", meshRegions}, {"skin_fields", [&]() {
                        nlohmann::json a = nlohmann::json::array();
                        for (const auto& x : fb::skinFields()) a.push_back({{"name", x.name}, {"min", x.lo}, {"max", x.hi}, {"label", x.label}, {"value", gResearch.skinGrade.*(x.ptr)}});
                        return a; }()}, {"brow_fields", [&]() {
                        nlohmann::json bf = nlohmann::json::array();
                        for (const auto& x : fb::browFields()) bf.push_back({{"name", x.name}, {"lo", x.lo}, {"hi", x.hi}, {"unit", x.unit}});
                        return bf; }()}, {"beard_fields", [&]() {
                        nlohmann::json bf = nlohmann::json::array();
                        for (const auto& x : fb::beardFields()) bf.push_back({{"name", x.name}, {"lo", x.lo}, {"hi", x.hi}, {"unit", x.unit}});
                        return bf; }()}, {"beard_presets", [&]() {
                        nlohmann::json bp = nlohmann::json::array();
                        for (int i = 0; i < fb::FBBeardRenderer::presetCount(); ++i) bp.push_back(fb::FBBeardRenderer::presetName(i));
                        return bp; }()}, {"beard_styles", fb::beardlib::list(finalRoot / "cache" / "beards")}, {"face_controls", [&]() {
                            nlohmann::json a = nlohmann::json::array(), w = nlohmann::json::array();
                            for (const auto& c : fb::faceControls()) a.push_back({{"id", c.id}, {"label", c.label}, {"group", c.group}, {"side", std::string(1, c.side)}, {"lo", c.lo}, {"hi", c.hi}, {"unit", c.unit}, {"what", c.what}});
                            for (const auto& r : fb::kWrinkleRegion) w.push_back({{"id", r.id}, {"label", r.label}, {"from", r.from}});
                            return nlohmann::json{{"controls", a}, {"wrinkles", w}}; }()}, {"morph_presets", [&]() {
                        nlohmann::json mp = nlohmann::json::array();
                        for (const auto& fp : fb::kFeatureMorphPresets) mp.push_back({{"name", fp.name}, {"category", fp.category}});
                        return mp; }()}, {"mesh_brushes", {"grab", "draw", "inflate", "smooth", "flatten", "pinch"}},
                    {"body", body}, {"lighting", apply19::lightNames()}, {"quality", apply19::qualityTiers()},
                    {"ops", [] {
                        std::vector<std::string> n = {"hair.style", "hair.set", "hair.set_region", "hair.set_bald", "hair.wind", "hair.physics", "face.expression", "face.rig", "face.rig.measure", "face.viseme", "face.morph", "face.morph_preset", "face.brow", "face.beard", "face.muscle", "face.detail", "face.reset_morphs", "face.landmarks.report", "character.subject", "face.mesh.info", "face.mesh.pick", "face.mesh.project", "face.mesh.vertex", "face.mesh.select", "face.mesh.transform", "face.mesh.sculpt", "face.mesh.clear", "face.mesh.lock", "face.mesh.validate",
                             "body.preset", "body.shape", "body.proportions", "body.pose", "body.motion",
                             "body.motion_graph.state", "body.motion_graph.goto", "body.motion_graph.enable", "body.motion_graph.bake",
                             "body.motion_graph.add_node", "body.motion_graph.update_node", "body.motion_graph.remove_node",
                             "body.motion_graph.add_edge", "body.motion_graph.update_edge", "body.motion_graph.remove_edge",
                             "body.motion_graph.set_param", "body.motion_graph.set_layer", "body.motion_graph.adjust",
                             "body.motion_graph.auto_connect", "body.motion_graph.build_sequence",
                             "body.motion_graph.save", "body.motion_graph.load", "body.motion_graph.import_video", "body.motion.track_video", "body.motion.track_status", "body.motion.cancel_job", "body.motion.resolve_take", "body.motion.correct_take",
                             "body.ik", "body.grab", "body.untangle", "body.enable", "accessory.wear", "accessory.fit", "footwear.set", "footwear.state", "wearable.add", "wearable.remove", "wearable.clear", "wearable.state", "body.region", "cloth.dynamics",
                             "body.cloth.config", "body.cloth.action", "body.cloth.stats",
                             "part.create_scratch", "part.save_asset", "part.list_assets", "part.fit_asset",
                             "skin.layer", "skin.look", "skin.finish", "hair.new", "hair.layout", "hair.ties", "garment.new_blank",
                             "render.lighting", "render.backdrop", "render.quality", "render.still_view", "face.look_at", "render.shadows", "render.skin_model", "render.colour", "render.light", "render.light_rig", "render.features", "render.debug_view", "timeline.save_clip", "history.undo", "history.redo"};
                        n.insert(n.end(), fb::detailOpNames().begin(), fb::detailOpNames().end());
                        return n;
                    }()},
                    {"detail", fb::detailCatalog()},
                    {"groom", {{"ops", fb::groomOpNames()}, {"kinds", {"scalp", "brows", "lashes", "custom"}},
                               {"areas", {"surface", "near_guides", "along_guides"}}, {"modifiers", {"clump", "noise", "cut", "curl", "frizz"}},
                               {"render", {"specular", "roughness", "cuticle_tilt_deg", "self_shadow", "width_scale", "sky_sheen", "lock_opacity",
                                           "scalp_layer", "volume_layer", "lock_ribbons"}},
                               {"flows", {"down", "back", "forward", "left", "right", "up", "out", "radial", "lateral"}},
                               {"brushes", {"comb", "length", "cut", "smooth", "puff", "grab", "part", "pinch", "scissors"}}, {"guide_patterns", {"scalp_grid", "brows", "lashes"}},
                               {"coordinates", "az_deg 0 = face (+z), 90 = subject's left (+x), 180 = back; el_deg up; head space in metres"}}}}, "read");
            } else if (m == "cmd.apply") {
                if (useLegacyUiGlobal || istate.hideUi) { fail("UI_UNAVAILABLE", "the studio UI is not active"); return; }
                auto params = a;
                bridgeCtxQueue.push_back([&, r, m, params](fb::CharacterCreatorContext& ctx, fb::CharacterCreatorActions& act) {
                    if (bridgeReqDead(r)) return;
                    auto& pp = bridgePending[r];
                    const std::string op = params.value("op", std::string());
                    const nlohmann::json& v = params.contains("args") ? params["args"] : params;
                    auto bad = [&](const std::string& code, const std::string& msg) { bridgeFailReq(r, code, msg); };
                    auto num = [&](const char* k, double d) { return v.contains(k) && v[k].is_number() ? v[k].get<double>() : d; };
                    nlohmann::json res = {{"op", op}};
                    // the procedural style controls do nothing while a manual (guide) groom is on the head: say so
                    if ((op == "hair.set" || op == "hair.set_region" || op == "hair.new" || op == "hair.layout" || op == "hair.ties") && ctx.studio && ctx.studio->manualMode()) {
                        bad("MANUAL_GROOM_ACTIVE", "the head carries a manual guide groom: edit it with groom.* ops, or groom.exit to return to style editing");
                        return;
                    }
                    if (fb::detailHandles(op)) {   // eyes, lashes, smile, markers, hands, feet, nails, fabric, ruler (DetailOps.cpp)
                        const fb::DetailOpResult dr = fb::detailApply(ctx, act, ccUi, op, v);
                        if (!dr.ok) { bad(dr.code, dr.message); return; }
                        for (const auto& [dk, dv] : dr.data.items()) res[dk] = dv;
                        if (dr.read) {
                            res["path"] = "read";
                            bridge.reply(pp.conn, pp.id, res);
                            bridgePending.erase(r);
                            return;
                        }
                    } else if (op == "hair.style") {
                        if (!ctx.studio) { bad("UNAVAILABLE", "hair studio not active"); return; }
                        std::string id = v.value("style", std::string());
                        for (const auto& [hid, label] : apply19::hairStyles()) if (apply19::lc(label) == apply19::lc(id)) id = hid;
                        const std::string before = ctx.studio->spec.name;
                        if (!ctx.studio->applyPreset(id)) { bad("UNKNOWN_STYLE", "unknown hair style '" + v.value("style", std::string()) + "' (cmd.catalog hair_styles)"); return; }
                        ctx.studio->requestRegenerate();
                        res["before"] = before; res["after"] = ctx.studio->spec.name; res["regenerating"] = true;
                    } else if (op == "hair.set") {
                        if (!ctx.studio || !v.contains("values") || !v["values"].is_object()) { bad("INVALID_PARAMS", "hair.set needs values {field: number}"); return; }
                        nlohmann::json spec = ctx.studio->spec, applied = nlohmann::json::object();
                        bool geom = false, any = false;
                        for (const auto& [k, val] : v["values"].items()) {
                            const apply19::HairField* f = nullptr;
                            for (const auto& h : apply19::hairFields()) if (k == h.name) f = &h;
                            if (!f || !val.is_number()) { bad("UNKNOWN_FIELD", "'" + k + "' is not a settable hair field (cmd.catalog hair_fields)"); return; }
                            const float x = val.get<float>();
                            if (x < f->lo - 1e-4f || x > f->hi + 1e-4f) { bad("OUT_OF_RANGE", k + " range is [" + std::to_string(f->lo) + ", " + std::to_string(f->hi) + "]"); return; }
                            applied[k] = {{"before", spec.value(k, 0.0)}, {"after", x}};
                            spec[k] = x;
                            geom |= f->geometry;
                            any = true;
                        }
                        ctx.studio->spec = spec.get<fbh::StyleSpec>();
                        // pigment is per-strand groom data, so colour edits regenerate too (see apply19::hairFields)
                        if (any) ctx.studio->requestRegenerate();
                        res["applied"] = applied; res["regenerating"] = any; res["geometry"] = geom;
                    } else if (op == "hair.set_region") {
                        // region-based hairstyle editing: {top: {length_cm, volume}, sides: {length_cm, volume, taper,
                        // taper_height_deg}, back: {length_cm}, hairline_mm, nape_mm, curl: {pattern, radius_scale,
                        // short_damping, coherence}, density, root_lift, part: {type: none|center|side, offset}}.
                        // Every number maps onto a StyleSpec field and is range-checked like hair.set.
                        if (!ctx.studio) { bad("UNAVAILABLE", "hair studio not active"); return; }
                        static const std::vector<std::tuple<const char*, const char*, const char*>> map = {
                            {"top", "length_cm", "lengthTopCm"}, {"top", "volume", "crownVolume"},
                            {"sides", "length_cm", "lengthSideCm"}, {"sides", "volume", "sideVolume"}, {"sides", "taper", "taper"},
                            {"sides", "taper_height_deg", "taperHeightDeg"}, {"back", "length_cm", "lengthBackCm"},
                            {"curl", "pattern", "curlPattern"}, {"curl", "radius_scale", "curlRadiusScale"},
                            {"curl", "short_damping", "shortCurlDamping"}, {"curl", "coherence", "clumping"},
                            {"", "hairline_mm", "hairlineOffsetMm"}, {"", "nape_mm", "napeOffsetMm"}, {"", "density", "density"},
                            {"", "root_lift", "rootLift"}, {"", "bulk", "bulk"}};
                        nlohmann::json spec = ctx.studio->spec, applied = nlohmann::json::object();
                        bool any = false;
                        for (const auto& [grp, key, field] : map) {
                            const nlohmann::json* src = &v;
                            if (*grp) { if (!v.contains(grp) || !v[grp].is_object()) continue; src = &v[grp]; }
                            if (!src->contains(key)) continue;
                            const auto& val = (*src)[key];
                            if (!val.is_number()) { bad("INVALID_PARAMS", std::string(*grp ? grp : "") + (*grp ? "." : "") + key + " must be a number"); return; }
                            const float x = val.get<float>();
                            float lo = -1e9f, hi = 1e9f;
                            for (const auto& h : apply19::hairFields()) if (std::string(field) == h.name) { lo = h.lo; hi = h.hi; }
                            if (std::string(field) == "density") { lo = 0.2f; hi = 2.0f; }
                            if (x < lo - 1e-4f || x > hi + 1e-4f) { bad("OUT_OF_RANGE", std::string(field) + " range is [" + std::to_string(lo) + ", " + std::to_string(hi) + "]"); return; }
                            applied[field] = {{"before", spec.value(field, 0.0)}, {"after", x}};
                            spec[field] = x;
                            any = true;
                        }
                        if (v.contains("part") && v["part"].is_object()) {
                            const std::string t = v["part"].value("type", spec.value("part", std::string("center")));
                            if (t != "none" && t != "center" && t != "side") { bad("INVALID_PARAMS", "part.type is none, center or side"); return; }
                            applied["part"] = {{"before", spec.value("part", std::string())}, {"after", t}};
                            spec["part"] = t;
                            if (v["part"].contains("offset")) {
                                const float o = std::clamp(v["part"].value("offset", 0.0f), -1.0f, 1.0f);
                                applied["partOffset"] = {{"before", spec.value("partOffset", 0.0)}, {"after", o}};
                                spec["partOffset"] = o;
                            }
                            any = true;
                        }
                        if (!any) { bad("INVALID_PARAMS", "hair.set_region needs at least one of top, sides, back, curl, part, hairline_mm, nape_mm, density, root_lift, bulk"); return; }
                        ctx.studio->spec = spec.get<fbh::StyleSpec>();
                        ctx.studio->requestRegenerate();
                        res["applied"] = applied; res["regenerating"] = true;
                    } else if (op == "hair.set_bald") {
                        // the same switch as the Hair workspace's "Bald (hide hair)" button: the groom is kept, only
                        // the render of hair (and tie) stops, so un-balding restores the exact previous hair
                        const bool before = !istate.showHair;
                        istate.showHair = !v.value("bald", true);
                        res["before"] = {{"bald", before}}; res["after"] = {{"bald", !istate.showHair}};
                    } else if (op == "hair.wind") {
                        if (!ctx.studio) { bad("UNAVAILABLE", "hair studio not active"); return; }
                        // the wind only: with it off the hair still moves with the head (hair.physics {on} switches that)
                        const bool on = v.value("on", true);
                        ctx.studio->simParams.windSpeed = on ? float(std::clamp(num("speed", 3.0), 0.0, 8.0)) : 0.0f;
                        if (v.contains("direction_deg")) fb::hairphys::setWindAngle(*ctx.studio, float(num("direction_deg", 90.0)));
                        if (on) ctx.studio->physicsOn = true;
                        ctx.studio->wakeHair();
                        res["physics"] = ctx.studio->physicsOn; res["wind_speed"] = ctx.studio->simParams.windSpeed;
                    } else if (op == "hair.physics") {
                        // {on, preset, hold, swing, weight, bend, together, friction, air, wind:{speed, direction_deg, gusts,
                        // turbulence}, push:[x,y,z] m/s}; with no arguments it only reads
                        if (!ctx.studio) { bad("UNAVAILABLE", "hair studio not active"); return; }
                        glm::vec3 push(0.0f);
                        if (v.contains("push")) {
                            const auto& q = v["push"];
                            if (!q.is_array() || q.size() != 3 || !q[0].is_number() || !q[1].is_number() || !q[2].is_number()) { bad("INVALID_PARAMS", "push is [x, y, z] in m/s"); return; }
                            for (int k = 0; k < 3; ++k) push[k] = std::clamp(q[size_t(k)].get<float>(), -5.0f, 5.0f);
                        }
                        if (const std::string e = fb::hairphys::applyJson(*ctx.studio, v); !e.empty()) { bad("OUT_OF_RANGE", e); return; }
                        if (glm::length(push) > 0.0f) ctx.studio->pushHair(push);
                        res["after"] = fb::hairphys::toJson(*ctx.studio);
                    } else if (op == "face.expression") {
                        const std::string name = v.value("name", std::string());
                        int idx = -1;
                        for (size_t i = 0; i < fb::kExprStyleLibrary.size(); ++i) if (apply19::lc(fb::kExprStyleLibrary[i].label) == apply19::lc(name)) idx = int(i);
                        if (apply19::lc(name) == "neutral") { if (act.applyExpressionPreset) act.applyExpressionPreset(fb::ExpressionPreset::Neutral); res["after"] = "Neutral"; }
                        else if (apply19::lc(name) == "photo_flame") {
                            if (!controller.hasPhotoFlameExpression()) { bad("UNAVAILABLE", "this head has no fitted FLAME photo expression"); return; }
                            if (act.applyExpressionPreset) act.applyExpressionPreset(fb::ExpressionPreset::PhotoMatchFLAME);
                            ctx.expr->photoFlameWeight = float(std::clamp(num("intensity", 1.0), 0.0, 1.0));
                            res["after"] = "Photo FLAME fit";
                        }
                        else if (idx < 0) { bad("UNKNOWN_EXPRESSION", "unknown expression '" + name + "' (cmd.catalog expressions)"); return; }
                        else {
                            const float w = float(std::clamp(num("intensity", 1.0), 0.0, 1.0));
                            fb::ExpressionParams before = *ctx.expr;
                            fb::applyExprStyle(idx, *ctx.expr);
                            if (w < 0.999f) {   // blend from the current expression
                                auto mix = [&](float a0, float b0) { return a0 + (b0 - a0) * w; };
                                ctx.expr->smileWeight = mix(before.smileWeight, ctx.expr->smileWeight);
                                ctx.expr->openSmileWeight = mix(before.openSmileWeight, ctx.expr->openSmileWeight);
                                for (size_t k = 0; k < std::size(ctx.expr->facs); ++k) {
                                    ctx.expr->facs[k] = mix(before.facs[k], ctx.expr->facs[k]);
                                    ctx.expr->facsL[k] = mix(before.facsL[k], 0.0f); ctx.expr->facsR[k] = mix(before.facsR[k], 0.0f);
                                }
                                for (int k = 0; k < fb::kRxCount; ++k) ctx.expr->rigx[k] = mix(before.rigx[k], 0.0f);
                            }
                            res["after"] = fb::kExprStyleLibrary[size_t(idx)].label;
                        }
                        ctx.dirtyGeometry = true;
                    } else if (op == "face.viseme") {
                        const int i = int(num("index", -1));
                        if (i < 0 || i > 7 || !act.applyViseme) { bad("OUT_OF_RANGE", "viseme index 0-7 (cmd.catalog visemes)"); return; }
                        act.applyViseme(i, float(std::clamp(num("weight", 1.0), 0.0, 1.0)));
                        res["viseme"] = i;
                    } else if (op == "face.morph") {
                        if (!ctx.expr || !ctx.nose || !v.contains("values") || !v["values"].is_object()) { bad("INVALID_PARAMS", "face.morph needs values {field: number}"); return; }
                        nlohmann::json applied = nlohmann::json::object();
                        for (const auto& [k, val] : v["values"].items()) {
                            float* p = apply19::morphPtr(ctx.expr->sculpt, *ctx.nose, k);
                            const apply19::FloatField* f = nullptr;
                            for (const auto& x : apply19::morphFields()) if (k == x.name) f = &x;
                            if (!p || !f || !val.is_number()) { bad("UNKNOWN_FIELD", "'" + k + "' is not a morph (cmd.catalog morphs)"); return; }
                            const float x = val.get<float>();
                            if (x < f->lo - 1e-4f || x > f->hi + 1e-4f) { bad("OUT_OF_RANGE", k + " range is [" + std::to_string(f->lo) + ", " + std::to_string(f->hi) + "]"); return; }
                            applied[k] = {{"before", *p}, {"after", x}};
                            *p = x;
                        }
                        ctx.dirtyGeometry = true;
                        res["applied"] = applied;
                    } else if (op == "face.landmarks.report") {
                        // Phase 20 landmark correspondence audit: detected 2D landmarks of the front photograph vs. the model's
                        // embedded surface points (triangle + barycentric) projected with the photo-calibrated camera. Errors are
                        // in PIXELS of the photograph; no metric (mm) accuracy is claimed (camera distance is not measured).
                        // Jaw-contour landmarks are silhouette points, not fixed surface points: reported, never averaged in.
                        const auto& lo = controller.landmarkOverlay();
                        if (lo.tri.size() != 68) { bad("UNAVAILABLE", "this head has no photo landmark overlay"); return; }
                        const float sy = camera.yawDeg(), spt = camera.pitchDeg(), sd = camera.distance(), sf = camera.fovDeg();
                        const glm::vec3 st = camera.target();
                        const std::string prevView = activePhotoView;
                        if (!activatePhotoView(v.value("view", std::string("front")))) { bad("UNAVAILABLE", "no calibrated photo camera"); return; }
                        // compare in the photograph's own expression (rig photo-expression fit), not the neutral face
                        const bool photoExpr = v.value("photo_expression", true);
                        const fb::ExpressionParams savedExprLm = exprParams;
                        if (photoExpr) {
                            const auto fitPreset = controller.hasPhotoFlameExpression() ? fb::ExpressionPreset::PhotoMatchFLAME : fb::ExpressionPreset::PhotoMatchN15;
                            controller.applyPreset(fitPreset, exprParams);
                            double dms = 0.0, ums = 0.0;
                            evaluateAndUpload(dms, ums);
                        }
                        res["expression"] = photoExpr ? (controller.hasPhotoFlameExpression() ? "photo fit (FLAME)" : "photo fit (PhotoMatchN15)") : "current";
                        const float aspect = camera.photoAspect();
                        const glm::mat4 vp = camera.projectionMatrix(aspect) * camera.viewMatrix();
                        static const char* kGroup[8] = {"", "Jaw contour", "Brows", "Nose bridge", "Nostrils / nose base", "Eyes", "Outer lips", "Inner lips"};
                        auto groupOf = [](int i) { return i <= 16 ? 1 : i <= 26 ? 2 : i <= 30 ? 3 : i <= 35 ? 4 : i <= 47 ? 5 : i <= 59 ? 6 : 7; };
                        nlohmann::json rows = nlohmann::json::array();
                        std::map<int, std::vector<float>> byGroup;
                        std::vector<std::pair<float, int>> surf;
                        for (int i = 0; i < 68; ++i) {
                            const auto& t = lo.tri[size_t(i)];
                            const auto& bc = lo.bary[size_t(i)];
                            const glm::vec3 p3 = meshData.currentPositions[t.x] * bc.x + meshData.currentPositions[t.y] * bc.y + meshData.currentPositions[t.z] * bc.z;
                            const glm::vec4 c = vp * glm::vec4(p3, 1.0f);
                            const glm::vec2 px((c.x / c.w * 0.5f + 0.5f) * lo.imageSize.x, (0.5f - c.y / c.w * 0.5f) * lo.imageSize.y);
                            const float err = glm::length(px - lo.observedPx[size_t(i)]);
                            const bool strict = lo.weight[size_t(i)] > 0.0f;
                            rows.push_back({{"id", i}, {"name", fb::kIbug68Info[size_t(i)].desc}, {"group", kGroup[groupOf(i)]},
                                            {"observed_px", {lo.observedPx[size_t(i)].x, lo.observedPx[size_t(i)].y}}, {"model_px", {px.x, px.y}},
                                            {"error_px", err}, {"kind", strict ? "surface" : "silhouette"}, {"fit_weight", lo.weight[size_t(i)]}});
                            if (strict) { byGroup[groupOf(i)].push_back(err); surf.push_back({err, i}); }
                        }
                        nlohmann::json groups = nlohmann::json::object();
                        double sq = 0.0;
                        for (auto& [g, e] : byGroup) {
                            std::sort(e.begin(), e.end());
                            double m = 0.0;
                            for (float x : e) { m += x; sq += double(x) * x; }
                            groups[kGroup[g]] = {{"n", e.size()}, {"mean_px", m / double(e.size())}, {"median_px", e[e.size() / 2]}, {"max_px", e.back()}};
                        }
                        std::sort(surf.rbegin(), surf.rend());
                        nlohmann::json worst = nlohmann::json::array();
                        for (size_t k = 0; k < std::min<size_t>(6, surf.size()); ++k)
                            worst.push_back({{"id", surf[k].second}, {"name", fb::kIbug68Info[size_t(surf[k].second)].desc}, {"error_px", surf[k].first}});
                        res["image_size"] = {lo.imageSize.x, lo.imageSize.y};
                        res["surface_landmarks"] = surf.size();
                        res["rms_px"] = surf.empty() ? 0.0 : std::sqrt(sq / double(surf.size()));
                        res["groups"] = groups; res["worst"] = worst; res["landmarks"] = rows;
                        res["units"] = "pixels of the source photograph; no metric accuracy claimed";
                        if (prevView.empty()) { camera.setOrbitExact(sy, spt, sd, st, sf); activePhotoView.clear(); } else activatePhotoView(prevView);
                        if (photoExpr) { exprParams = savedExprLm; double dms = 0.0, ums = 0.0; evaluateAndUpload(dms, ums); }
                    } else if (op == "face.brow") {   // brow shape + groom (shared table with the Feature Editor)
                        if (!ctx.brow || !v.contains("values") || !v["values"].is_object()) { bad("INVALID_PARAMS", "face.brow needs values {field: number}"); return; }
                        nlohmann::json applied = nlohmann::json::object();
                        for (const auto& [k, val] : v["values"].items()) {
                            const fb::BrowField* bf = nullptr;
                            for (const auto& x : fb::browFields()) if (k == x.name) bf = &x;
                            if (!bf || !val.is_number()) { bad("UNKNOWN_FIELD", "'" + k + "' is not a brow field (cmd.catalog brow_fields)"); return; }
                            const float x = val.get<float>();
                            if (x < bf->lo - 1e-4f || x > bf->hi + 1e-4f) { bad("OUT_OF_RANGE", k + " range is [" + std::to_string(bf->lo) + ", " + std::to_string(bf->hi) + "]"); return; }
                            applied[k] = {{"before", ctx.brow->*(bf->ptr)}, {"after", x}};
                            ctx.brow->*(bf->ptr) = x;
                        }
                        ctx.dirtyBrows = true;
                        res["applied"] = applied;
                    } else if (op == "face.beard") {   // facial hair: preset, on/off and fields (same table as the Hair panel)
                        if (!ctx.beard) { bad("UNAVAILABLE", "facial hair unavailable"); return; }
                        fb::FBBeardParams nb = *ctx.beard;
                        if (v.value("photo", false)) {   // back to the beard the photos show
                            if (!ctx.beardPhoto) { bad("UNAVAILABLE", "this head has no photographed beard"); return; }
                            nb = *ctx.beardPhoto;
                        }
                        if (v.contains("preset")) {
                            const int pi = v["preset"].is_number_integer() ? v["preset"].get<int>()
                                         : fb::FBBeardRenderer::presetIndex(v["preset"].is_string() ? v["preset"].get<std::string>() : std::string());
                            if (pi < 0 || pi >= fb::FBBeardRenderer::presetCount()) {
                                std::string names;
                                for (int i = 0; i < fb::FBBeardRenderer::presetCount(); ++i) names += std::string(i ? ", " : "") + fb::FBBeardRenderer::presetName(i);
                                bad("UNKNOWN_PRESET", "beard presets: " + names); return;
                            }
                            fb::FBBeardRenderer::applyPreset(pi, nb);
                        }
                        if (v.contains("enabled")) {
                            nb.enabled = v["enabled"].get<bool>();
                            if (!nb.enabled) nb.photoSkin = 0.0f;   // off means shaved, in the skin too
                        }
                        nlohmann::json applied = nlohmann::json::object();
                        if (v.contains("values")) {
                            if (!v["values"].is_object()) { bad("INVALID_PARAMS", "values must be {field: number}"); return; }
                            for (const auto& [k, val] : v["values"].items()) {
                                const fb::BeardField* bf = nullptr;
                                for (const auto& x : fb::beardFields()) if (k == x.name) bf = &x;
                                if (!bf || !val.is_number()) { bad("UNKNOWN_FIELD", "'" + k + "' is not a beard field (cmd.catalog beard_fields)"); return; }
                                const float x = val.get<float>();
                                if (x < bf->lo - 1e-4f || x > bf->hi + 1e-4f) { bad("OUT_OF_RANGE", k + " range is [" + std::to_string(bf->lo) + ", " + std::to_string(bf->hi) + "]"); return; }
                                applied[k] = {{"before", nb.*(bf->ptr)}, {"after", x}};
                                nb.*(bf->ptr) = x;
                            }
                            if (!v.contains("enabled") && !v.contains("preset")) nb.enabled = true;   // setting fields shows the beard
                        }
                        // own styles and the brush: the same functions as the Hair panel
                        const fs::path beardDir = finalRoot / "cache" / "beards";
                        std::string berr;
                        if (v.contains("style")) {
                            if (!fb::beardlib::load(beardDir, v.value("style", std::string()), nb, berr)) { bad("UNKNOWN_STYLE", berr); return; }
                        }
                        if (v.value("clear_paint", false)) nb.paint.reset();
                        if (v.contains("paint")) {   // [{az_deg, up_mm, radius_mm, strength, mode, symmetric}]: az 0 = front, up from the mouth
                            static const char* const kModes[] = {"grow", "shave", "longer", "shorter", "restore"};
                            if (!v["paint"].is_array() || !gResearch.beardRenderer) { bad("INVALID_PARAMS", "paint must be a list of dabs"); return; }
                            auto live = nb.paint ? std::make_shared<fb::BeardPaint>(*nb.paint) : std::make_shared<fb::BeardPaint>();
                            const glm::vec3 eye = 0.5f * (controller.leftEyeCenter() + controller.rightEyeCenter());
                            int hits = 0;
                            for (const auto& d : v["paint"]) {
                                const std::string mode = d.value("mode", std::string("grow"));
                                int mi = -1;
                                for (int i = 0; i < 5; ++i) if (mode == kModes[i]) mi = i;
                                if (mi < 0) { bad("INVALID_PARAMS", "paint mode must be grow, shave, longer, shorter or restore"); return; }
                                const float az = glm::radians(d.value("az_deg", 0.0f)), r = std::clamp(d.value("radius_mm", 8.0f), 1.0f, 40.0f) * 1e-3f;
                                const glm::vec3 dir(std::sin(az), 0.0f, std::cos(az));
                                const glm::vec3 c(eye.x, eye.y - 0.068f + 0.001f * d.value("up_mm", 0.0f), eye.z - 0.075f);
                                glm::vec3 p, n, rest;
                                if (!fb::beardSurfaceHit(meshData, c + dir * 0.4f, -dir, p, n, rest)) continue;
                                const float k = std::clamp(d.value("strength", 1.0f), 0.0f, 1.0f);
                                live->dab(rest, r, k, fb::BeardPaint::Mode(mi));
                                if (d.value("symmetric", true) && std::abs(rest.x) > 0.001f) live->dab(glm::vec3(-rest.x, rest.y, rest.z), r, k, fb::BeardPaint::Mode(mi));
                                ++hits;
                            }
                            live->touch();
                            nb.paint = live;
                            nb.enabled = true;
                            res["dabs"] = hits;
                        }
                        if (v.contains("save_style")) {
                            if (!fb::beardlib::save(beardDir, v.value("save_style", std::string()), nb, berr)) { bad("INVALID_PARAMS", berr); return; }
                            res["saved"] = fb::beardlib::cleanName(v.value("save_style", std::string()));
                        }
                        if (v.contains("delete_style")) {
                            if (!fb::beardlib::remove(beardDir, v.value("delete_style", std::string()))) { bad("UNKNOWN_STYLE", "no saved beard style of that name"); return; }
                        }
                        res["styles"] = fb::beardlib::list(beardDir);
                        *ctx.beard = nb;
                        res["applied"] = applied;
                        res["enabled"] = nb.enabled;
                        res["preset"] = fb::FBBeardRenderer::presetName(nb.preset);
                    } else if (op == "face.look_at") {   // the eyes stay on the viewer (camera) while it or the head turns, or let go
                        const std::string t = v.value("target", std::string());
                        if (t != "viewer" && t != "off") { bad("INVALID_ARGUMENTS", "target must be viewer | off"); return; }
                        ccUi.lookAtViewer = t == "viewer";
                        res["target"] = t;
                    } else if (op == "face.rig") {   // any face control by name, one side or both; the same table as the board and the map
                        if (!ctx.expr) { bad("UNAVAILABLE", "no head"); return; }
                        const auto& T = fb::faceControls();
                        const bool sym = v.value("symmetric", false);
                        auto valuesOk = [&](const char* key) { return !v.contains(key) || v[key].is_object(); };
                        if (!valuesOk("values") || !valuesOk("wrinkles")) { bad("INVALID_PARAMS", "values and wrinkles are objects {id: number}"); return; }
                        const nlohmann::json vals = v.value("values", nlohmann::json::object()), wr = v.value("wrinkles", nlohmann::json::object());
                        // check everything first: a request with one mistake changes nothing
                        for (const auto& [k, x] : vals.items()) {
                            const int i = fb::faceControlIndex(k);
                            if (i < 0) { bad("UNKNOWN_CONTROL", "unknown face control '" + k + "' (cmd.catalog face_controls)"); return; }
                            if (!x.is_number() || !std::isfinite(x.get<double>()) || x.get<float>() < T[size_t(i)].lo - 1e-4f || x.get<float>() > T[size_t(i)].hi + 1e-4f) {
                                char m[160]; std::snprintf(m, sizeof m, "%s lies in [%g, %g]%s%s", T[size_t(i)].id, T[size_t(i)].lo, T[size_t(i)].hi, *T[size_t(i)].unit ? " " : "", T[size_t(i)].unit);
                                bad("OUT_OF_RANGE", m); return;
                            }
                        }
                        for (const auto& [k, x] : wr.items()) {
                            if (fb::wrinkleRegionIndex(k) < 0) { bad("UNKNOWN_REGION", "unknown wrinkle region '" + k + "' (cmd.catalog face_controls)"); return; }
                            if (!x.is_number() || x.get<double>() < 0.0 || x.get<double>() > 1.0) { bad("OUT_OF_RANGE", "wrinkles lie in [0, 1]"); return; }
                        }
                        if (v.contains("wrinkle_auto") && (!v["wrinkle_auto"].is_number() || v["wrinkle_auto"].get<double>() < 0.0 || v["wrinkle_auto"].get<double>() > 2.0)) { bad("OUT_OF_RANGE", "wrinkle_auto lies in [0, 2]"); return; }
                        if (v.value("reset", false)) { fb::faceControlsReset(*ctx.expr); for (float& w : ctx.expr->wrinkle) w = 0.0f; }
                        nlohmann::json out = nlohmann::json::object();
                        for (const auto& [k, x] : vals.items()) {
                            const int i = fb::faceControlIndex(k);
                            const bool both = sym || k.size() < std::string(T[size_t(i)].id).size();   // "mouth.smile" without a side means both
                            fb::faceControlSet(*ctx.expr, i, x.get<float>(), both);
                            out[T[size_t(i)].id] = fb::faceControlGet(*ctx.expr, i);
                            if (both && T[size_t(i)].side != 'C') out[T[size_t(fb::faceControlMirror(i))].id] = fb::faceControlGet(*ctx.expr, fb::faceControlMirror(i));
                        }
                        for (const auto& [k, x] : wr.items()) ctx.expr->wrinkle[fb::wrinkleRegionIndex(k)] = x.get<float>();
                        if (v.contains("wrinkle_auto")) ctx.expr->wrinkleAuto = v["wrinkle_auto"].get<float>();
                        float shown[fb::kWrinkleRegions];
                        fb::wrinkleAmounts(*ctx.expr, shown);
                        nlohmann::json wj = nlohmann::json::object();
                        for (int i = 0; i < fb::kWrinkleRegions; ++i) if (shown[i] > 0.01f) wj[fb::kWrinkleRegion[i].id] = shown[i];
                        res["values"] = out; res["wrinkles_shown"] = wj;
                        ctx.dirtyGeometry = true;
                    } else if (op == "face.rig.measure") {   // what a control does to the face: where it moves and how far, without changing anything
                            if (!ctx.expr || !v.contains("values") || !v["values"].is_object()) { bad("INVALID_PARAMS", "face.rig.measure needs values {id: number}"); return; }
                            const auto& T = fb::faceControls();
                            const nlohmann::json vals = v["values"];
                            for (const auto& [k, x] : vals.items()) if (fb::faceControlIndex(k) < 0 || !x.is_number()) { bad("UNKNOWN_CONTROL", "unknown face control '" + k + "'"); return; }
                            nlohmann::json out = nlohmann::json::object();
                            const fb::ExpressionParams keep = *ctx.expr;
                            auto eval = [&](const fb::ExpressionParams& e) { controller.evaluate(meshData, noseParams, e); return meshData.currentPositions; };
                            fb::ExpressionParams rest = keep;
                            fb::faceControlsReset(rest);
                            const std::vector<glm::vec3> P0 = eval(rest);
                            for (const auto& [k, x] : vals.items()) {
                                const int i = fb::faceControlIndex(k);
                                fb::ExpressionParams e = rest;
                                fb::faceControlSet(e, i, x.get<float>(), k.size() < std::string(T[size_t(i)].id).size());
                                const std::vector<glm::vec3> P = eval(e);
                                double sum = 0, left = 0; float mx = 0; glm::dvec3 c(0), dir(0);
                                std::map<std::string, double> reg;
                                for (size_t q = 0; q < P.size(); ++q) {
                                    const glm::vec3 d = P[q] - P0[q];
                                    const float l = glm::length(d);
                                    if (!std::isfinite(l)) { mx = l; break; }
                                    if (l < 1e-5f) continue;
                                    mx = std::max(mx, l); sum += l; c += glm::dvec3(P0[q]) * double(l); dir += glm::dvec3(d);
                                    if (P0[q].x > 0) left += l;
                                    if (gMeshEd) reg[gMeshEd->regionName(gMeshEd->regionOf(int(q)))] += l;
                                }
                                std::string top; double tb = -1;
                                for (const auto& [n, w] : reg) if (w > tb) { tb = w; top = n; }
                                if (sum > 0) { c /= sum; dir /= sum; }
                                out[T[size_t(i)].id] = {{"max_mm", mx * 1000.0f}, {"centre_mm", {c.x * 1000, c.y * 1000, c.z * 1000}}, {"direction", {dir.x, dir.y, dir.z}},
                                                        {"left_share", sum > 0 ? left / sum : 0.5}, {"region", top}};
                            }
                            res["measured"] = out;
                            ctx.dirtyGeometry = true;   // back to the shown expression
                    } else if (op == "face.muscle") {   // the muscles of Edit Facial: pull by an amount, set a control, or let go
                        if (!ctx.expr) { bad("UNAVAILABLE", "no head"); return; }
                        const int z = fb::faceMuscleIndex(v.value("muscle", std::string()));
                        if (z < 0) {
                            std::string names;
                            for (int i = 0; i < fb::kFaceMuscleCount; ++i) names += std::string(i ? ", " : "") + fb::kFaceMuscles[i].name;
                            bad("UNKNOWN_MUSCLE", "muscles: " + names); return;
                        }
                        const bool sym = v.value("symmetric", true);
                        const double up = num("up", 0.0), side = num("side", 0.0);
                        if (std::abs(up) > 2.0 || std::abs(side) > 2.0) { bad("OUT_OF_RANGE", "up and side lie in [-2, 2] (1 = the muscle's full range)"); return; }
                        if (v.value("reset", false)) fb::resetFaceMuscle(*ctx.expr, z, sym);
                        if (up != 0.0 || side != 0.0) fb::moveFaceMuscle(*ctx.expr, z, float(up), float(side), sym);
                        nlohmann::json cs = nlohmann::json::array();
                        for (int i : fb::faceMuscleControls(z)) { const auto& c = fb::faceControls()[size_t(i)]; cs.push_back({{"control", c.label}, {"id", c.id}, {"value", fb::faceControlGet(*ctx.expr, i)}, {"lo", c.lo}, {"hi", c.hi}}); }
                        res["muscle"] = fb::kFaceMuscles[z].name; res["motion"] = fb::kFaceMuscles[z].motion; res["controls"] = cs;
                        ctx.dirtyGeometry = true;
                    } else if (op == "face.morph_preset") {   // the morph browser's shape presets (same function as the cards)
                        if (!ctx.expr || !ctx.nose) { bad("UNAVAILABLE", "no head"); return; }
                        const int fi = fb::featureMorphIndex(v.value("name", std::string()));
                        if (fi < 0) { bad("UNKNOWN_PRESET", "unknown shape preset (cmd.catalog morph_presets)"); return; }
                        const float w = float(num("weight", 1.0));
                        if (w < 0.0f || w > 1.5f) { bad("OUT_OF_RANGE", "weight range is [0, 1.5]"); return; }
                        res["before"] = fb::featureMorphWeight(fi, *ctx.expr);
                        fb::setFeatureMorphWeight(fi, w, *ctx.expr, *ctx.nose);
                        res["after"] = w;
                        res["category"] = fb::kFeatureMorphPresets[size_t(fi)].category;
                        ctx.dirtyGeometry = true;
                    } else if (op == "face.detail") {
                        bool mutated = false;
                        if (v.value("clear", false)) {
                            gFaceDetail.clearBundle();
                            mutated = true;
                        }
                        if (v.contains("load_dir") && v["load_dir"].is_string()) {
                            const std::string ldir = v["load_dir"].get<std::string>();
                            if (!ldir.empty()) {
                                gFaceDetail.loadFromDir(ldir, gHeadObjPath);
                            }
                            mutated = true;
                        }
                        if (v.contains("mode")) {
                            if (!v["mode"].is_string()) { bad("INVALID_ARGUMENTS", "face.detail mode must be off|identity|expression|combined"); return; }
                            const std::string ms = apply19::lc(v["mode"].get<std::string>());
                            if (ms == "off" || ms == "disabled") gFaceDetail.mode = fb::FaceDetailMode::Disabled;
                            else if (ms == "identity") gFaceDetail.mode = fb::FaceDetailMode::IdentityOnly;
                            else if (ms == "expression") gFaceDetail.mode = fb::FaceDetailMode::ExpressionOnly;
                            else if (ms == "combined") gFaceDetail.mode = fb::FaceDetailMode::Combined;
                            else { bad("INVALID_ARGUMENTS", "face.detail mode must be off|identity|expression|combined"); return; }
                            mutated = true;
                        }
                        if (v.contains("strength")) {
                            if (!v["strength"].is_number()) { bad("INVALID_ARGUMENTS", "face.detail strength must be a number in [0, 1]"); return; }
                            const double sv = v["strength"].get<double>();
                            if (!std::isfinite(sv) || sv < 0.0 || sv > 1.0) { bad("OUT_OF_RANGE", "face.detail strength must be in [0, 1]"); return; }
                            gFaceDetail.strength = float(sv);
                            mutated = true;
                        }
                        if (v.contains("expression_weight")) {
                            const auto& ew = v["expression_weight"];
                            if (ew.is_string() && apply19::lc(ew.get<std::string>()) == "auto") {
                                gFaceDetail.expressionOverride = -1.0f;
                            } else if (ew.is_number()) {
                                const double wv = ew.get<double>();
                                if (!std::isfinite(wv) || wv < 0.0 || wv > 1.0) { bad("OUT_OF_RANGE", "face.detail expression_weight must be 'auto' or in [0, 1]"); return; }
                                gFaceDetail.expressionOverride = float(wv);
                            } else {
                                bad("INVALID_ARGUMENTS", "face.detail expression_weight must be 'auto' or a number in [0, 1]");
                                return;
                            }
                            mutated = true;
                        }
                        const auto skinIt = meshData.materials.find("Material_Skin");
                        const std::string legacyPath = (skinIt != meshData.materials.end()) ? skinIt->second.normalTexPath : std::string();
                        const bool legacyLoaded = !legacyPath.empty() && textures.find(legacyPath) != textures.end() &&
                                                  textures[legacyPath] && textures[legacyPath]->isValid();
                        const char* modeName = "combined";
                        switch (gFaceDetail.mode) {
                            case fb::FaceDetailMode::Disabled: modeName = "off"; break;
                            case fb::FaceDetailMode::IdentityOnly: modeName = "identity"; break;
                            case fb::FaceDetailMode::ExpressionOnly: modeName = "expression"; break;
                            case fb::FaceDetailMode::Combined: modeName = "combined"; break;
                        }
                        const float activeW = gFaceDetail.valid() ? gFaceDetail.evalExprWeight(exprParams, controller.hasPhotoFlameExpression()) : 0.0f;
                        gFaceDetail.lastActiveExprWeight = activeW;
                        res["layered_loaded"] = gFaceDetail.valid();
                        res["legacy_normal_loaded"] = legacyLoaded;
                        res["legacy_normal_path"] = legacyPath;
                        res["bundle_dir"] = gFaceDetail.bundleDir;
                        res["head_path"] = gFaceDetail.headPath;
                        res["resolution"] = {gFaceDetail.bundle.width, gFaceDetail.bundle.height};
                        res["texel_mm"] = {gFaceDetail.bundle.texelMm[0], gFaceDetail.bundle.texelMm[1]};
                        res["expression_driver"] = gFaceDetail.bundle.expressionDriver;
                        res["metric_displacement_recovered"] = gFaceDetail.bundle.metricDisplacementRecovered;
                        res["provenance_kind"] = gFaceDetail.bundle.provenanceKind;
                        res["identity_max_abs_mm"] = gFaceDetail.bundle.identityMaxAbsMm;
                        res["expression_max_abs_mm"] = gFaceDetail.bundle.expressionMaxAbsMm;
                        res["mode"] = modeName;
                        res["strength"] = gFaceDetail.strength;
                        res["expression_override"] = gFaceDetail.expressionOverride;
                        res["active_expression_weight"] = activeW;
                        res["load_ms"] = gFaceDetail.loadMs;
                        res["gpu_bytes"] = gFaceDetail.gpuBytes;
                        res["last_error"] = gFaceDetail.lastError;
                        if (!mutated) {
                            res["path"] = "read";
                            bridge.reply(pp.conn, pp.id, res);
                            bridgePending.erase(r);
                            return;
                        }
                    } else if (op == "character.subject") {
                        if (!ctx.studio || !act.switchSubject) { bad("UNAVAILABLE", "subject switching unavailable"); return; }
                        const auto& reg = ctx.studio->registry();
                        int target = -1;
                        if (v.contains("index") && v["index"].is_number_integer()) {
                            target = v["index"].get<int>();
                        } else if (v.contains("id") && v["id"].is_string()) {
                            const std::string want = v["id"].get<std::string>();
                            for (size_t i = 0; i < reg.size(); ++i) if (reg[i].id == want) { target = int(i); break; }
                        } else {
                            nlohmann::json list = nlohmann::json::array();
                            for (size_t i = 0; i < reg.size(); ++i) list.push_back({{"index", int(i)}, {"id", reg[i].id}, {"head_path", reg[i].headPath}});
                            res["subjects"] = list;
                            res["active_head_path"] = gHeadObjPath;
                            res["face_detail_loaded"] = gFaceDetail.valid();
                            res["path"] = "read";
                            bridge.reply(pp.conn, pp.id, res);
                            bridgePending.erase(r);
                            return;
                        }
                        if (target < 0 || size_t(target) >= reg.size()) { bad("OUT_OF_RANGE", "subject index/id not found in registry"); return; }
                        act.switchSubject(target);
                        res["index"] = target;
                        res["id"] = reg[size_t(target)].id;
                        res["head_path"] = gHeadObjPath;
                        res["face_detail_loaded"] = gFaceDetail.valid();
                        ctx.dirtyGeometry = true;
                    } else if (op == "face.reset_morphs") {
                        if (!ctx.expr || !ctx.nose) { bad("UNAVAILABLE", "no head"); return; }
                        const bool param = ctx.expr->sculpt.useParametricBase;
                        ctx.expr->sculpt = fb::HeadSculptParams{};
                        ctx.expr->sculpt.useParametricBase = param;
                        *ctx.nose = fb::NoseParams{};
                        ctx.dirtyGeometry = true;
                    } else if (op == "body.region") {   // Phase 20 HD regional detail morphs (mm along the body surface)
                        if (!ctx.body || !ctx.body->ready() || !v.contains("values") || !v["values"].is_object()) { bad("INVALID_PARAMS", "body.region needs values {region: mm}"); return; }
                        nlohmann::json applied = nlohmann::json::object();
                        for (const auto& [k, val] : v["values"].items()) {
                            int ri = -1;
                            for (int r = 0; r < fb::kRegionMorphs; ++r) if (k == fb::regionMorphDefs()[size_t(r)].id) ri = r;
                            if (ri < 0 || !val.is_number()) { bad("UNKNOWN_FIELD", "'" + k + "' is not a body region (cmd.catalog body.regions)"); return; }
                            const auto& d = fb::regionMorphDefs()[size_t(ri)];
                            const float x = val.get<float>();
                            if (x < d.lo - 1e-4f || x > d.hi + 1e-4f) { bad("OUT_OF_RANGE", k + " range is [" + std::to_string(d.lo) + ", " + std::to_string(d.hi) + "] mm"); return; }
                            applied[k] = {{"before", ctx.body->shape.regionMm[ri]}, {"after", x}};
                            ctx.body->shape.regionMm[ri] = x;
                        }
                        ctx.body->enabled = true;
                        ctx.body->markShapeDirty();
                        ctx.body->update(0.0);
                        res["applied"] = applied;
                        res["height_cm"] = ctx.body->measured()[fb::kMeasHeight];
                    } else if (op == "body.proportions") {   // bone lengths and soft tissue (standard deviations)
                        if (!ctx.body || !ctx.body->ready()) { bad("UNAVAILABLE", "body not available"); return; }
                        if (!v.contains("values") || !v["values"].is_object()) { bad("INVALID_PARAMS", "body.proportions needs values {name: -3 .. 3}"); return; }
                        if (!ctx.body->hasProportions()) { bad("UNAVAILABLE", "assets/body/proportions.bin is not installed (tools/body_proportions.py)"); return; }
                        for (const auto& [k, val] : v["values"].items()) {
                            if (fb::proportionIndex(k) < 0 || !val.is_number()) { bad("UNKNOWN_FIELD", "'" + k + "' is not a body proportion (cmd.catalog body.proportions)"); return; }
                            if (std::abs(val.get<float>()) > fb::kProportionRange + 1e-4f) { bad("OUT_OF_RANGE", k + " range is [-3, 3]"); return; }
                        }
                        nlohmann::json applied = nlohmann::json::object();
                        for (const auto& [k, val] : v["values"].items()) {
                            float& p = ctx.body->shape.proportion[fb::proportionIndex(k)];
                            applied[k] = {{"before", p}, {"after", val.get<float>()}};
                            p = val.get<float>();
                        }
                        ctx.body->enabled = true;
                        ctx.body->markShapeDirty();
                        ctx.body->update(0.0);
                        ctx.body->resetShapeTargetsToMeasured();   // the measurements follow, or the next one solved would pull the old limbs back
                        res["applied"] = applied;
                        res["height_cm"] = ctx.body->measured()[fb::kMeasHeight];
                    } else if (op == "accessory.fit") {   // read-only fit of worn body accessories (mm from the body surface)
                        if (!ctx.body || !ctx.body->ready()) { bad("UNAVAILABLE", "body not available"); return; }
                        nlohmann::json arr = nlohmann::json::array();
                        std::vector<glm::vec3> head;   // the welded head / neck surface in world space
                        for (size_t i = 0; i < meshData.currentPositions.size(); i += 2)
                            head.push_back(glm::vec3(gResearch.headModel * glm::vec4(meshData.currentPositions[i], 1.0f)));
                        for (const auto& f : ctx.body->accessoryFit(head))
                            arr.push_back({{"name", f.name}, {"verts", f.verts}, {"mean_mm", f.meanMm}, {"p95_mm", f.p95Mm}, {"max_mm", f.maxMm},
                                           {"floating_frac_gt25mm", f.floatingFrac}, {"half_width_mm", f.halfWidthMm},
                                           {"far_centroid_mm", {f.farCentroid.x, f.farCentroid.y, f.farCentroid.z}},
                                           {"farthest_mm", {f.farthest.x, f.farthest.y, f.farthest.z}}, {"farthest_body_vertex", f.farthestBodyIdx},
                                           {"farthest_body_mm", {f.farthestBody.x, f.farthestBody.y, f.farthestBody.z}}, {"farthest_anchor_tri", f.farthestAnchorTri},
                                           {"anchor_tri_posed_mm", {f.anchorTriPosed.x, f.anchorTriPosed.y, f.anchorTriPosed.z}},
                                           {"anchor_local_mm", {f.anchorLocal.x, f.anchorLocal.y, f.anchorLocal.z}}});
                        res["accessories"] = arr;
                    } else if (op.rfind("body.", 0) == 0 || op == "accessory.wear" || op == "cloth.dynamics") {
                        if (!ctx.body || !ctx.body->ready()) { bad("UNAVAILABLE", "body not available"); return; }
                        fb::BodySystem& b = *ctx.body;
                        if (op != "body.enable" && op != "accessory.wear" && !b.enabled) b.enabled = true;   // earrings and glasses need no body
                        if (op == "body.enable") b.enabled = v.value("on", true);
                        else if (op == "body.preset") {
                            const int i = apply19::indexOf(fb::BodySystem::bodyPresetNames(), v.value("name", std::string()));
                            if (i < 0) { bad("UNKNOWN_PRESET", "unknown body preset (cmd.catalog body.presets)"); return; }
                            b.applyBodyPreset(i);
                            b.update(0.0);   // re-shape and re-measure now (the frame loop would do it next frame)
                            res["height_cm"] = b.measured()[fb::kMeasHeight];
                        } else if (op == "body.shape") {
                            if (!v.contains("values") || !v["values"].is_object()) { bad("INVALID_PARAMS", "body.shape needs values {measurement: value}"); return; }
                            nlohmann::json applied = nlohmann::json::object();
                            for (const auto& [k, val] : v["values"].items()) {
                                int mi = -1;
                                for (int q = 0; q < fb::kMeasCount; ++q) if (apply19::lc(fb::bodyMeasureName(q)) == apply19::lc(k)) mi = q;
                                if (mi < 0 || !val.is_number()) { bad("UNKNOWN_FIELD", "'" + k + "' is not a body measurement (cmd.catalog body.measurements)"); return; }
                                applied[k] = {{"before", b.measured()[size_t(mi)]}, {"target", val.get<float>()}};
                                b.shape.target[size_t(mi)] = val.get<float>();
                                b.shape.lock[size_t(mi)] = true;
                            }
                            b.solveShapeFromTargets(true);
                            b.update(0.0);   // apply the solved betas and re-measure before reporting
                            for (auto& [k, x] : applied.items()) {
                                for (int q = 0; q < fb::kMeasCount; ++q) if (apply19::lc(fb::bodyMeasureName(q)) == apply19::lc(k)) x["after"] = b.measured()[size_t(q)];
                            }
                            res["applied"] = applied;
                        } else if (op == "body.pose") {
                            const int i = apply19::indexOf(fb::posePresetNames(), v.value("name", std::string()));
                            if (i < 0) { bad("UNKNOWN_POSE", "unknown pose (cmd.catalog body.poses)"); return; }
                            b.useMotionGraph = false;
                            b.motion.setClip(-1);
                            b.motion.playing = false;
                            b.pose = fb::posePreset(i);
                            b.markPoseDirty();
                        } else if (op == "body.motion") {
                            std::vector<std::string> names;
                            for (const auto& c : b.motion.clips()) names.push_back(c.name);
                            const int i = apply19::indexOf(names, v.value("name", std::string()));
                            if (i < 0) { bad("UNKNOWN_MOTION", "unknown motion (cmd.catalog body.motions)"); return; }
                            b.useMotionGraph = false;
                            b.motion.setClip(i);
                            b.motion.playing = v.value("play", true);
                        } else if (op == "body.motion_graph.state") {
                            const auto& mg = b.motionGraph;
                            nlohmann::json nodesJ = nlohmann::json::array();
                            for (const auto& n : mg.nodes()) {
                                nlohmann::json bc = nlohmann::json::array();
                                for (const auto& c : n.blendChildren)
                                    bc.push_back({{"clip", c.clipName}, {"x", c.x}, {"y", c.y}, {"speed", c.speed}});
                                nodesJ.push_back({{"id", n.id}, {"name", n.name}, {"kind", fb::stateNodeKindName(n.kind)},
                                                  {"clip", n.clipName}, {"pose_index", n.poseIndex}, {"speed", n.speed},
                                                  {"intensity", n.intensity}, {"loop", n.loop}, {"mirror", n.mirror},
                                                  {"bone_mask", fb::boneMaskName(n.boneMask)}, {"pos", {n.canvasX, n.canvasY}},
                                                  {"blend_children", bc}});
                            }
                            nlohmann::json edgesJ = nlohmann::json::array();
                            for (const auto& e : mg.edges()) {
                                edgesJ.push_back({{"id", e.id}, {"from", e.fromNode}, {"to", e.toNode},
                                                  {"blend_sec", e.blendSec}, {"curve", fb::blendCurveName(e.curve)},
                                                  {"has_exit_time", e.hasExitTime}, {"exit_time", e.exitTime},
                                                  {"auto_match", e.autoMatchEntry}, {"param", e.condParam},
                                                  {"op", fb::condOpName(e.condOp)}, {"value", e.condValue}, {"cost", e.cost}});
                            }
                            nlohmann::json paramsJ = nlohmann::json::array();
                            for (const auto& p : mg.params())
                                paramsJ.push_back({{"name", p.name}, {"value", p.value}, {"min", p.minVal}, {"max", p.maxVal}, {"trigger", p.isTrigger}});
                            nlohmann::json clipsJ = nlohmann::json::array();
                            for (const auto& c : b.motion.clips()) clipsJ.push_back(c.name);
                            const auto& ul = mg.upperLayer();
                            const auto& adj = mg.adjustments();
                            nlohmann::json jOff = nlohmann::json::object();
                            for (int jj = 0; jj < fb::kBodyJoints; ++jj) {
                                if (glm::length(adj.jointOffsetDeg[jj]) > 1e-4f)
                                    jOff[fb::smplJointName(jj)] = {adj.jointOffsetDeg[jj].x, adj.jointOffsetDeg[jj].y, adj.jointOffsetDeg[jj].z};
                            }
                            const int curIdx = mg.nodeIndexById(mg.currentNode());
                            res["loaded"] = mg.loaded();
                            res["preset"] = mg.presetName();
                            res["enabled"] = b.useMotionGraph;
                            res["playing"] = mg.playing;
                            res["auto_explore"] = mg.autoExplore;
                            res["current_node"] = mg.currentNode();
                            res["current_node_name"] = curIdx >= 0 ? mg.nodes()[size_t(curIdx)].name : std::string();
                            res["target_node"] = mg.targetNode();
                            res["progress"] = mg.currentNormalizedTime();
                            res["planned_path"] = mg.plannedPath();
                            res["nodes"] = nodesJ;
                            res["edges"] = edgesJ;
                            res["params"] = paramsJ;
                            res["upper_layer"] = {{"enabled", ul.enabled}, {"clip", ul.clipName},
                                                  {"bone_mask", fb::boneMaskName(ul.mask)}, {"weight", ul.weight}, {"speed", ul.speed}};
                            res["adjustments"] = {{"speed", adj.speedScale}, {"intensity", adj.intensityScale},
                                                  {"arm_energy", adj.armEnergy}, {"spine_lean_deg", adj.spineLeanDeg},
                                                  {"head_stabilize", adj.headStabilize}, {"mirror", adj.mirror},
                                                  {"face_coupling", b.faceMotionCoupling}, {"joint_offsets", jOff}};
                            res["available_clips"] = clipsJ;
                        } else if (op == "body.motion_graph.enable") {
                            if (v.contains("preset") && v["preset"].is_string()) {
                                std::string perr;
                                if (!b.reloadMotionGraphPreset(v["preset"].get<std::string>(), perr)) { bad("INVALID_PARAMS", perr); return; }
                            }
                            if (!b.motionGraph.loaded()) { bad("UNAVAILABLE", "motion graph has no states"); return; }
                            bool on = v.value("on", true);
                            b.useMotionGraph = on;
                            if (on) {
                                b.enabled = true;
                                b.motion.setClip(-1);
                                b.motion.playing = false;
                            }
                            b.motionGraph.playing = v.value("play", true);
                            b.motionGraph.autoExplore = v.value("auto_explore", b.motionGraph.autoExplore);
                            b.markPoseDirty();
                            res["enabled"] = b.useMotionGraph;
                            res["preset"] = b.motionGraph.presetName();
                            res["current_node"] = b.motionGraph.currentNode();
                        } else if (op == "body.motion_graph.goto") {
                            if (!b.motionGraph.loaded()) { bad("UNAVAILABLE", "motion graph has no states"); return; }
                            int nodeId = v.value("node", -1);
                            if (nodeId < 0 && v.contains("name") && v["name"].is_string()) {
                                nodeId = b.motionGraph.findNodeByName(v["name"].get<std::string>());
                            }
                            if (b.motionGraph.nodeIndexById(nodeId) < 0) { bad("INVALID_PARAMS", "invalid motion graph node id/name"); return; }
                            b.enabled = true;
                            b.useMotionGraph = true;
                            b.motion.setClip(-1);
                            b.motion.playing = false;
                            b.motionGraph.playing = true;
                            if (v.value("jump", false)) b.motionGraph.jumpToNode(nodeId);
                            else b.motionGraph.requestNode(nodeId);
                            b.markPoseDirty();
                            res["current_node"] = b.motionGraph.currentNode();
                            res["target_node"] = b.motionGraph.targetNode();
                            res["planned_path"] = b.motionGraph.plannedPath();
                        } else if (op == "body.motion_graph.add_node" || op == "body.motion_graph.update_node") {
                            auto parseMask = [&](const std::string& ms) {
                                const std::string m = apply19::lc(ms);
                                if (m.find("upper") != std::string::npos) return fb::BoneMask::UpperBody;
                                if (m.find("lower") != std::string::npos) return fb::BoneMask::LowerBody;
                                if (m.find("head") != std::string::npos) return fb::BoneMask::HeadNeck;
                                if (m.find("right") != std::string::npos) return fb::BoneMask::RightArm;
                                if (m.find("left") != std::string::npos) return fb::BoneMask::LeftArm;
                                return fb::BoneMask::FullBody;
                            };
                            fb::MotionGraphNode nd;
                            if (op == "body.motion_graph.update_node") {
                                int nid = v.value("id", -1);
                                if (nid < 0 && v.contains("name")) nid = b.motionGraph.findNodeByName(v.value("name", std::string()));
                                int idx = b.motionGraph.nodeIndexById(nid);
                                if (idx < 0) { bad("NOT_FOUND", "node id/name not found"); return; }
                                nd = b.motionGraph.nodes()[size_t(idx)];
                                if (v.contains("new_name")) nd.name = v["new_name"].get<std::string>();
                            } else {
                                nd.name = v.value("name", std::string("State"));
                            }
                            if (v.contains("kind")) {
                                const std::string ks = apply19::lc(v["kind"].get<std::string>());
                                nd.kind = (ks == "pose") ? fb::StateNodeKind::Pose : ((ks == "blend2d" || ks == "blendspace2d") ? fb::StateNodeKind::BlendSpace2D : fb::StateNodeKind::Clip);
                            }
                            if (v.contains("clip")) nd.clipName = v["clip"].get<std::string>();
                            if (v.contains("pose")) {
                                if (v["pose"].is_number_integer()) nd.poseIndex = v["pose"].get<int>();
                                else nd.poseIndex = std::max(0, apply19::indexOf(fb::posePresetNames(), v["pose"].get<std::string>()));
                            }
                            if (v.contains("speed")) nd.speed = float(std::clamp(num("speed", 1.0), 0.1, 3.0));
                            if (v.contains("intensity")) nd.intensity = float(std::clamp(num("intensity", 1.0), 0.0, 2.0));
                            if (v.contains("loop")) nd.loop = v["loop"].get<bool>();
                            if (v.contains("mirror")) nd.mirror = v["mirror"].get<bool>();
                            if (v.contains("bone_mask")) nd.boneMask = parseMask(v["bone_mask"].get<std::string>());
                            if (v.contains("pos") && v["pos"].is_array() && v["pos"].size() == 2) {
                                nd.canvasX = v["pos"][0].get<float>(); nd.canvasY = v["pos"][1].get<float>();
                            }
                            if (v.contains("blend_children") && v["blend_children"].is_array()) {
                                nd.blendChildren.clear();
                                for (const auto& c : v["blend_children"])
                                    nd.blendChildren.push_back({c.value("clip", std::string()), c.value("x", 0.0f), c.value("y", 0.0f), c.value("speed", 1.0f)});
                            }
                            int outId = (op == "body.motion_graph.add_node") ? b.motionGraph.addNode(nd) : (b.motionGraph.updateNode(nd.id, nd), nd.id);
                            b.markPoseDirty();
                            res["id"] = outId;
                            res["name"] = nd.name;
                        } else if (op == "body.motion_graph.remove_node") {
                            int nid = v.value("id", -1);
                            if (nid < 0 && v.contains("name")) nid = b.motionGraph.findNodeByName(v.value("name", std::string()));
                            if (!b.motionGraph.removeNode(nid)) { bad("NOT_FOUND", "cannot remove node (not found or last node)"); return; }
                            b.markPoseDirty();
                            res["removed"] = nid;
                        } else if (op == "body.motion_graph.add_edge" || op == "body.motion_graph.update_edge") {
                            auto parseCurve = [&](const std::string& cs) {
                                const std::string c = apply19::lc(cs);
                                if (c == "linear") return fb::BlendCurve::Linear;
                                if (c == "easeinout" || c == "ease_in_out") return fb::BlendCurve::EaseInOut;
                                if (c == "inertial") return fb::BlendCurve::Inertial;
                                return fb::BlendCurve::Smoothstep;
                            };
                            auto parseOp = [&](const std::string& os) {
                                const std::string o = apply19::lc(os);
                                if (o == ">" || o == "gt") return fb::CondOp::GT;
                                if (o == "<" || o == "lt") return fb::CondOp::LT;
                                if (o == ">=" || o == "ge") return fb::CondOp::GE;
                                if (o == "<=" || o == "le") return fb::CondOp::LE;
                                if (o == "==" || o == "eq") return fb::CondOp::EQ;
                                if (o == "trigger") return fb::CondOp::Trigger;
                                return fb::CondOp::None;
                            };
                            fb::MotionGraphEdge ed;
                            if (op == "body.motion_graph.update_edge") {
                                int eid = v.value("id", -1);
                                int idx = b.motionGraph.edgeIndexById(eid);
                                if (idx < 0) { bad("NOT_FOUND", "edge id not found"); return; }
                                ed = b.motionGraph.edges()[size_t(idx)];
                            } else {
                                auto resolveNode = [&](const char* key) -> int {
                                    if (!v.contains(key)) return -1;
                                    if (v[key].is_number_integer()) return v[key].get<int>();
                                    return b.motionGraph.findNodeByName(v[key].get<std::string>());
                                };
                                ed.fromNode = resolveNode("from");
                                ed.toNode = resolveNode("to");
                            }
                            if (v.contains("blend_sec")) ed.blendSec = float(std::clamp(num("blend_sec", 0.3), 0.05, 3.0));
                            if (v.contains("curve")) ed.curve = parseCurve(v["curve"].get<std::string>());
                            if (v.contains("has_exit_time")) ed.hasExitTime = v["has_exit_time"].get<bool>();
                            if (v.contains("exit_time")) { ed.hasExitTime = true; ed.exitTime = float(std::clamp(num("exit_time", 0.9), 0.05, 1.0)); }
                            if (v.contains("auto_match")) ed.autoMatchEntry = v["auto_match"].get<bool>();
                            if (v.contains("param")) ed.condParam = v["param"].get<std::string>();
                            if (v.contains("op")) ed.condOp = parseOp(v["op"].get<std::string>());
                            if (v.contains("value")) ed.condValue = float(num("value", 0.5));
                            if (v.contains("priority")) ed.priority = v["priority"].get<int>();
                            int eid = (op == "body.motion_graph.add_edge") ? b.motionGraph.addEdge(ed) : (b.motionGraph.updateEdge(ed.id, ed) ? ed.id : -1);
                            if (eid < 0) { bad("INVALID_PARAMS", "invalid from/to nodes or self-edge"); return; }
                            res["id"] = eid;
                        } else if (op == "body.motion_graph.remove_edge") {
                            int eid = v.value("id", -1);
                            if (!b.motionGraph.removeEdge(eid)) { bad("NOT_FOUND", "edge id not found"); return; }
                            res["removed"] = eid;
                        } else if (op == "body.motion_graph.set_param") {
                            const std::string pnm = v.value("name", std::string());
                            if (pnm.empty()) { bad("INVALID_PARAMS", "param name required"); return; }
                            if (v.value("trigger", false)) {
                                b.motionGraph.fireTrigger(pnm);
                                b.enabled = true; b.useMotionGraph = true; b.motionGraph.playing = true;
                                res["triggered"] = pnm;
                            } else {
                                float val = float(num("value", 0.0));
                                b.motionGraph.setParam(pnm, val, float(num("min", 0.0)), float(num("max", std::max(1.5, double(val)))));
                                res["name"] = pnm;
                                res["value"] = b.motionGraph.getParam(pnm);
                            }
                            b.markPoseDirty();
                        } else if (op == "body.motion_graph.set_layer") {
                            auto& ul = b.motionGraph.upperLayer();
                            if (v.contains("enabled")) ul.enabled = v["enabled"].get<bool>();
                            if (v.contains("clip")) ul.clipName = v["clip"].get<std::string>();
                            if (v.contains("weight")) ul.weight = float(std::clamp(num("weight", 0.85), 0.0, 1.0));
                            if (v.contains("speed")) ul.speed = float(std::clamp(num("speed", 1.0), 0.1, 3.0));
                            if (v.contains("bone_mask")) {
                                const std::string m = apply19::lc(v["bone_mask"].get<std::string>());
                                if (m.find("head") != std::string::npos) ul.mask = fb::BoneMask::HeadNeck;
                                else if (m.find("right") != std::string::npos) ul.mask = fb::BoneMask::RightArm;
                                else if (m.find("left") != std::string::npos) ul.mask = fb::BoneMask::LeftArm;
                                else if (m.find("lower") != std::string::npos) ul.mask = fb::BoneMask::LowerBody;
                                else if (m.find("full") != std::string::npos) ul.mask = fb::BoneMask::FullBody;
                                else ul.mask = fb::BoneMask::UpperBody;
                            }
                            b.markPoseDirty();
                            res["enabled"] = ul.enabled; res["clip"] = ul.clipName; res["weight"] = ul.weight;
                        } else if (op == "body.motion_graph.adjust") {
                            auto& adj = b.motionGraph.adjustments();
                            if (v.value("reset", false)) adj.reset();
                            if (v.contains("speed")) adj.speedScale = float(std::clamp(num("speed", 1.0), 0.1, 3.0));
                            if (v.contains("intensity")) adj.intensityScale = float(std::clamp(num("intensity", 1.0), 0.0, 2.0));
                            if (v.contains("arm_energy")) adj.armEnergy = float(std::clamp(num("arm_energy", 1.0), 0.0, 2.0));
                            if (v.contains("spine_lean_deg")) adj.spineLeanDeg = float(std::clamp(num("spine_lean_deg", 0.0), -30.0, 30.0));
                            if (v.contains("head_stabilize")) adj.headStabilize = float(std::clamp(num("head_stabilize", 0.35), 0.0, 1.0));
                            if (v.contains("mirror")) adj.mirror = v["mirror"].get<bool>();
                            if (v.contains("face_coupling")) b.faceMotionCoupling = v["face_coupling"].get<bool>();
                            if (v.contains("joint_offsets") && v["joint_offsets"].is_object()) {
                                auto normJ = [](std::string s) {
                                    std::string o; for (char c : s) if (std::isalnum((unsigned char)c)) o.push_back(char(std::tolower((unsigned char)c)));
                                    return o;
                                };
                                for (const auto& [jk, jv] : v["joint_offsets"].items()) {
                                    if (!jv.is_array() || jv.size() != 3) continue;
                                    int found = -1;
                                    for (int ji = 0; ji < fb::kBodyJoints; ++ji)
                                        if (normJ(fb::smplJointName(ji)) == normJ(jk)) { found = ji; break; }
                                    if (found >= 0) {
                                        adj.jointOffsetDeg[found] = glm::clamp(glm::vec3(jv[0].get<float>(), jv[1].get<float>(), jv[2].get<float>()),
                                                                               glm::vec3(-75.0f), glm::vec3(75.0f));
                                    }
                                }
                            }
                            b.markPoseDirty();
                            res["speed"] = adj.speedScale; res["intensity"] = adj.intensityScale;
                            res["arm_energy"] = adj.armEnergy; res["spine_lean_deg"] = adj.spineLeanDeg;
                            res["head_stabilize"] = adj.headStabilize; res["mirror"] = adj.mirror;
                        } else if (op == "body.motion_graph.auto_connect") {
                            int added = b.motionGraph.autoConnectByPoseMatch(float(num("max_cost", 2.6)));
                            res["added_edges"] = added;
                            res["total_edges"] = int(b.motionGraph.edges().size());
                        } else if (op == "body.motion_graph.build_sequence") {
                            if (!v.contains("phases") || !v["phases"].is_array() || v["phases"].empty()) {
                                bad("INVALID_PARAMS", "phases array required"); return;
                            }
                            b.motionGraph.loadPreset("Blank");
                            std::vector<int> blankIds;
                            for (const auto& nd : b.motionGraph.nodes()) blankIds.push_back(nd.id);
                            int firstId = -1, prevId = -1;
                            int idx = 0;
                            for (const auto& ph : v["phases"]) {
                                fb::MotionGraphNode nd;
                                nd.name = ph.value("name", ph.value("clip", std::string("Phase")) + " " + std::to_string(idx + 1));
                                nd.kind = fb::StateNodeKind::Clip;
                                nd.clipName = ph.value("clip", std::string("Idle (breathing)"));
                                nd.speed = float(std::clamp(double(ph.value("speed", 1.0)), 0.1, 3.0));
                                nd.intensity = float(std::clamp(double(ph.value("intensity", 1.0)), 0.0, 2.0));
                                nd.mirror = ph.value("mirror", false);
                                nd.loop = false;
                                nd.canvasX = 80.0f + float(idx % 4) * 210.0f;
                                nd.canvasY = 90.0f + float(idx / 4) * 120.0f;
                                int nid = b.motionGraph.addNode(nd);
                                if (firstId < 0) firstId = nid;
                                if (prevId >= 0) {
                                    fb::MotionGraphEdge ed;
                                    ed.fromNode = prevId; ed.toNode = nid;
                                    ed.blendSec = float(std::clamp(double(ph.value("blend_sec", 0.30)), 0.08, 2.0));
                                    ed.hasExitTime = true; ed.exitTime = 0.92f;
                                    ed.autoMatchEntry = true;
                                    b.motionGraph.addEdge(ed);
                                }
                                prevId = nid;
                                idx++;
                            }
                            for (int bid : blankIds) b.motionGraph.removeNode(bid);
                            if (v.value("loop", true) && firstId >= 0 && prevId >= 0 && firstId != prevId) {
                                fb::MotionGraphEdge ed;
                                ed.fromNode = prevId; ed.toNode = firstId;
                                ed.blendSec = 0.32f; ed.hasExitTime = true; ed.exitTime = 0.92f;
                                b.motionGraph.addEdge(ed);
                            }
                            b.enabled = true; b.useMotionGraph = true;
                            b.motion.setClip(-1); b.motion.playing = false;
                            b.motionGraph.playing = v.value("play", true);
                            b.motionGraph.autoExplore = false;
                            if (firstId >= 0) b.motionGraph.jumpToNode(firstId);
                            b.markPoseDirty();
                            res["nodes"] = int(b.motionGraph.nodes().size());
                            res["edges"] = int(b.motionGraph.edges().size());
                            res["current_node"] = b.motionGraph.currentNode();
                        } else if (op == "body.motion_graph.save") {
                            std::string gp = v.value("path", std::string("artifacts/saved_character/motion_graph.fbmg.json"));
                            fs::path fp(gp);
                            if (fp.is_relative()) fp = finalRoot / fp;
                            if (!pathAllowed(fp)) { bad("PATH_NOT_ALLOWED", "graph path outside approved roots"); return; }
                            fs::create_directories(fp.parent_path());
                            std::string serr;
                            if (!b.motionGraph.saveGraph(fp.string(), serr)) { bad("IO_ERROR", serr); return; }
                            res["graph_path"] = fp.string();
                        } else if (op == "body.motion_graph.load") {
                            std::string gp = v.value("path", std::string("artifacts/saved_character/motion_graph.fbmg.json"));
                            fs::path fp(gp);
                            if (fp.is_relative()) fp = finalRoot / fp;
                            if (!pathAllowed(fp) && fp.string().find(b.assetDir()) != 0) { bad("PATH_NOT_ALLOWED", "graph path outside approved roots"); return; }
                            std::string lerr;
                            if (!b.motionGraph.loadGraph(fp.string(), lerr)) { bad("IO_ERROR", lerr); return; }
                            b.enabled = true; b.useMotionGraph = true; b.motion.setClip(-1); b.motionGraph.playing = true;
                            b.markPoseDirty();
                            res["graph_path"] = fp.string();
                            res["nodes"] = int(b.motionGraph.nodes().size());
                        } else if (op == "body.motion_graph.import_video") {
                            std::string vp = v.value("video_path", std::string());
                            if (vp.empty() || !fs::exists(vp)) { bad("NOT_FOUND", "video file not found"); return; }
                            for (char ch : vp) if (std::string(";|&$`<>!\"'").find(ch) != std::string::npos) { bad("INVALID_PARAMS", "unsafe path characters"); return; }
                            std::string lerr;
                            const std::string outG = cc::app::importVideoMotionGraph(vp, &lerr);
                            if (outG.empty() || !b.motionGraph.loadGraph(outG, lerr)) { bad("IMPORT_FAILED", lerr.empty() ? "video_to_motion_graph.py failed" : lerr); return; }
                            b.enabled = true; b.useMotionGraph = true; b.motion.setClip(-1); b.motionGraph.playing = true;
                            b.markPoseDirty();
                            res["graph_json"] = outG;
                            res["nodes"] = int(b.motionGraph.nodes().size());
                        } else if (op == "body.motion.track_video") {   // starts tracking in the background; poll body.motion.track_status
                            std::string vp = v.value("video_path", std::string());
                            if (vp.empty() || !fs::exists(fs::u8path(vp))) { bad("NOT_FOUND", "video file not found"); return; }
                            std::string lerr;
                            if (!fb::startVideoTrackJob(vp, v.value("name", std::string()), float(num("start", 0.0)), float(num("end", 0.0)), false, lerr)) { bad("BUSY", lerr); return; }
                            const fb::VideoJob& j = fb::pollVideoJob();
                            res["started"] = true;
                            res["job_id"] = j.id;
                            res["name"] = j.name;
                            res["motion"] = fb::videoTakeMotion(j.name);
                        } else if (op == "body.motion.track_status") {   // progress; once done, the take is loaded as "Video: <name>"
                            fb::VideoTake take;
                            std::string lerr;
                            const bool fresh = fb::finishVideoJob(b, ctx.timeline, take, lerr);   // the UI may have loaded it already
                            const fb::VideoJob& j = fb::pollVideoJob();
                            res["job_id"] = j.id;
                            res["running"] = j.running;
                            res["stage"] = j.id ? j.stage : std::string("idle");
                            res["progress"] = j.progress;
                            res["seconds"] = j.seconds;
                            res["name"] = j.name;
                            if (j.finished) {
                                res["ok"] = j.ok;
                                if (!j.ok) res["error"] = j.error;
                                if (j.ok && (fresh || fb::readVideoTake(j.takeJson, take, lerr))) {
                                    res["motion"] = fb::videoTakeMotion(take.name);
                                    res["take"] = j.takeJson;
                                    res["duration"] = take.duration;
                                    res["frames"] = take.frames;
                                    res["tracked_ratio"] = take.trackedRatio;
                                    res["fit_px"] = take.reprojPx;
                                    res["foot_skate_cm_s"] = take.skateCmS;
                                    res["camera_tilt_deg"] = take.cameraTiltDeg;
                                }
                            }
                        } else if (op == "body.motion.cancel_job") {
                            res["cancelled"] = fb::cancelVideoJob();
                        } else if (op == "body.motion.resolve_take" || op == "body.motion.correct_take") {
                            const std::string nm = v.value("name", std::string());
                            fb::VideoTake take;
                            std::string lerr;
                            bool found = false;
                            for (const auto& t : fb::listVideoTakes(cc::platform::toUtf8(cc::app::artifactsDir("motion/takes")))) if (t.name == nm) { take = t; found = true; }
                            if (!found) { bad("NOT_FOUND", "no take named " + nm); return; }
                            if (op == "body.motion.resolve_take") {
                                if (!fb::startVideoResolveJob(take, float(num("smooth", 1.0)), float(num("foot_lock", 1.0)), lerr)) { bad("BUSY", lerr); return; }
                                res["started"] = true;
                                res["job_id"] = fb::pollVideoJob().id;
                            } else {
                                take.tiltDeg = std::clamp(float(num("lean_deg", take.tiltDeg)), -30.0f, 30.0f);
                                take.rollDeg = std::clamp(float(num("roll_deg", take.rollDeg)), -30.0f, 30.0f);
                                take.travel = std::clamp(float(num("travel", take.travel)), 0.0f, 3.0f);
                                if (v.contains("in_place") && v["in_place"].is_boolean()) take.inPlace = v["in_place"].get<bool>();
                                if (v.contains("edits")) {   // replaces the take's edits; applied by the next resolve_take
                                    static const std::set<std::string> kRegion = {"head", "left_arm", "right_arm", "arms", "left_leg", "right_leg", "legs", "body"};
                                    if (!v["edits"].is_array()) { bad("INVALID_PARAMS", "edits is a list"); return; }
                                    take.edits.clear();
                                    for (const auto& e : v["edits"]) {
                                        const std::string ty = e.is_object() ? e.value("type", std::string()) : std::string();
                                        const std::string part = ty == "ignore" ? e.value("region", std::string()) : (ty == "plant" || ty == "free") ? e.value("side", std::string()) : std::string();
                                        const bool okPart = ty == "hold" || ty == "upright" || (ty == "ignore" && kRegion.count(part)) || ((ty == "plant" || ty == "free") && (part == "left" || part == "right"));
                                        const float a = e.is_object() ? e.value("start", -1.0f) : -1.0f, z = e.is_object() ? e.value("end", -1.0f) : -1.0f;
                                        if (!okPart || !(a >= 0.0f) || !(z >= a)) { bad("INVALID_PARAMS", "edit: {type: ignore (region head|left_arm|right_arm|arms|left_leg|right_leg|legs|body) | plant|free (side left|right) | hold | upright, start, end (s, end >= start)}"); return; }
                                        take.edits.push_back({ty, part, a, z});
                                    }
                                }
                                if (!fb::saveVideoTakeCorrection(take, lerr) || !fb::loadVideoTake(b, take, lerr)) { bad("FAILED", lerr); return; }
                                res["strips_updated"] = ctx.timeline ? fb::rebakeVideoTake(*ctx.timeline, b, take.name) : 0;
                                res["edits"] = take.edits.size();
                                b.markPoseDirty();
                            }
                            res["motion"] = fb::videoTakeMotion(take.name);
                        } else if (op == "body.motion_graph.bake") {
                            if (!b.motionGraph.loaded() || !ctx.timeline) { bad("UNAVAILABLE", "motion graph or timeline unavailable"); return; }
                            double sec = num("seconds", 4.0);
                            int keysW = 0;
                            int ci = b.bakeMotionGraphToTimeline(*ctx.timeline, sec, 2, &keysW);
                            res["clip_index"] = ci;
                            res["keys_written"] = keysW;
                            res["duration"] = sec;
                        } else if (op == "body.grab") {   // a handle of the body picker, moved by centimetres
                            int h = -1; unsigned pins = 0;
                            for (int i = 0; i < fb::BodySystem::kHandleCount; ++i) {
                                const std::string n = fb::BodySystem::handleName(i);
                                if (v.value("handle", std::string()) == n) h = i;
                                if (i < 4 && v.contains("pinned") && v["pinned"].is_array()) for (const auto& q : v["pinned"]) if (q.is_string() && q.get<std::string>() == n) pins |= 1u << i;
                            }
                            if (h < 0 || !v.contains("delta_cm") || v["delta_cm"].size() != 3) { bad("INVALID_PARAMS", "body.grab needs handle (left_hand|right_hand|left_foot|right_foot|hips|chest|head) and delta_cm [x,y,z]"); return; }
                            glm::vec3 d(0.0f);
                            for (int k = 0; k < 3; ++k) { d[k] = v["delta_cm"][size_t(k)].get<float>() * 0.01f; if (!std::isfinite(d[k]) || std::abs(d[k]) > 1.0f) { bad("OUT_OF_RANGE", "delta_cm lies in [-100, 100]"); return; } }
                            const glm::vec3 m = b.moveHandle(h, d, pins) * 100.0f;
                            res["handle"] = fb::BodySystem::handleName(h); res["moved_cm"] = {m.x, m.y, m.z};
                            nlohmann::json hs = nlohmann::json::object();
                            for (int i = 0; i < fb::BodySystem::kHandleCount; ++i) { const glm::vec3 p = b.jointWorld(fb::BodySystem::handleJoint(i)); hs[fb::BodySystem::handleName(i)] = {p.x, p.y, p.z}; }
                            res["handles"] = hs;
                        } else if (op == "body.ik") {
                            static const std::map<std::string, int> kChains = {{"left_arm", 0}, {"right_arm", 1}, {"left_leg", 2}, {"right_leg", 3}};
                            const std::string c = v.value("chain", std::string());
                            if (!kChains.count(c) || !v.contains("target") || v["target"].size() != 3) { bad("INVALID_PARAMS", "body.ik needs chain (left_arm|right_arm|left_leg|right_leg) and target [x,y,z] (world m)"); return; }
                            const glm::vec3 t(v["target"][0].get<float>(), v["target"][1].get<float>(), v["target"][2].get<float>());
                            const bool was = b.ikAvoidBody;
                            b.ikAvoidBody = v.value("avoid_body", was);
                            res["error_m"] = b.solveIK(kChains.at(c), t, 8);
                            b.ikAvoidBody = was;
                        } else if (op == "body.untangle") {
                            res["moved_cm"] = b.untangleLimbs() * 100.0f;
                        } else if (op == "accessory.wear") {
                            const std::string n = apply19::lc(v.value("name", std::string()));
                            bool found = false;
                            for (auto& g : b.garments()) if (g.procedural && apply19::lc(g.name) == n) { g.visible = v.value("on", true); b.enabled = b.enabled || g.visible; found = true; }
                            for (auto& h : b.headAccessories()) if (apply19::lc(h.name) == n) {
                                h.visible = v.value("on", true); found = true;
                                if (v.contains("color") && v["color"].is_array() && v["color"].size() == 3 && v["color"][0].is_number() && v["color"][1].is_number() && v["color"][2].is_number())
                                    h.color = glm::clamp(glm::vec3(v["color"][0].get<float>(), v["color"][1].get<float>(), v["color"][2].get<float>()), 0.0f, 1.0f);
                                if (v.contains("material")) {
                                    const std::string mt = v["material"].is_string() ? v["material"].get<std::string>() : std::string();
                                    if (!h.canBePearl() || (mt != "metal" && mt != "pearl")) { bad("INVALID_PARAMS", "material is metal or pearl, for studs and earrings"); return; }
                                    h.setMetal(mt == "metal");
                                }
                            }
                            if (!found) { bad("UNKNOWN_ACCESSORY", "unknown accessory (cmd.catalog body.accessories)"); return; }
                            b.markGarmentsDirty();
                        } else if (op == "cloth.dynamics") {
                            b.clothDynamics = v.value("on", true);
                            if (v.contains("wind")) b.windStrength = float(std::clamp(num("wind", 0.0), 0.0, 12.0));
                            if (v.contains("wind_azimuth")) b.windAzimuthDeg = float(std::clamp(num("wind_azimuth", 25.0), -180.0, 180.0));
                            if (v.contains("playing")) b.clothPlaying = v.value("playing", true);
                            b.markGarmentsDirty();
                        } else if (op == "body.cloth.config") {
                            if (v.contains("on")) b.clothDynamics = v.value("on", true);
                            if (v.contains("dynamics")) b.clothDynamics = v.value("dynamics", true);
                            if (v.contains("playing")) b.clothPlaying = v.value("playing", true);
                            if (v.contains("wind")) b.windStrength = float(std::clamp(num("wind", 0.0), 0.0, 12.0));
                            if (v.contains("wind_azimuth")) b.windAzimuthDeg = float(std::clamp(num("wind_azimuth", 25.0), -180.0, 180.0));
                            if (v.contains("wind_turbulence")) b.windTurbulence = float(std::clamp(num("wind_turbulence", 0.45), 0.0, 1.0));
                            if (v.contains("gravity")) b.clothGravityScale = float(std::clamp(num("gravity", 1.0), 0.0, 2.0));
                            if (v.contains("stiffness")) b.clothStiffnessScale = float(std::clamp(num("stiffness", 1.0), 0.2, 3.0));
                            if (v.contains("bending")) b.clothBendingScale = float(std::clamp(num("bending", 1.0), 0.1, 4.0));
                            if (v.contains("friction")) b.clothFriction = float(std::clamp(num("friction", 0.35), 0.0, 1.0));
                            if (v.contains("carry")) b.clothCarry = float(std::clamp(num("carry", 1.0), 0.0, 1.0));
                            if (v.contains("swing")) b.clothSwing = float(std::clamp(num("swing", 0.35), 0.0, 1.0));
                            if (v.contains("damping")) b.clothDamping = float(std::clamp(num("damping", 0.02), 0.0, 0.2));
                            if (v.contains("substeps")) b.clothSubsteps = std::clamp(int(std::lround(num("substeps", 3.0))), 1, 6);
                            if (v.contains("fixed_step")) b.clothFixedStep = v.value("fixed_step", true);
                            if (v.contains("rest_sleep")) b.clothRestSleep = v.value("rest_sleep", true);
                            if (v.contains("rest_p99_mm")) b.clothRestP99Mm = float(std::clamp(num("rest_p99_mm", 1.5), 0.0, 20.0));
                            if (v.contains("rest_max_mm")) b.clothRestMaxMm = float(std::clamp(num("rest_max_mm", 6.0), 0.0, 50.0));
                            if (v.contains("rest_window")) b.clothRestWindow = std::clamp(int(std::lround(num("rest_window", 12.0))), 2, 240);
                            if (v.contains("rest_calm_windows")) b.clothRestCalmWindows = std::clamp(int(std::lround(num("rest_calm_windows", 5.0))), 1, 60);
                            if (v.contains("iterations")) b.clothIterations = std::clamp(int(std::lround(num("iterations", 6.0))), 2, 16);
                            if (v.contains("tool_mode")) b.clothToolMode = std::clamp(int(std::lround(num("tool_mode", 0.0))), 0, 2);
                            if (v.contains("show_seams")) b.show3DSeams = v.value("show_seams", false);
                            if (v.contains("show_details")) b.showGarmentDetails = v.value("show_details", true);
                            if (v.contains("show_strain")) b.showStrainMap = v.value("show_strain", false);
                            const std::string targetG = apply19::lc(v.value("garment", std::string()));
                            for (auto& g : b.garments()) {
                                if (!targetG.empty() && apply19::lc(g.name) != targetG) continue;
                                if (v.contains("pattern")) g.clothPattern = std::clamp(int(std::lround(num("pattern", 0.0))), 0, 3);
                                if (v.contains("pattern_scale_cm")) g.patternScaleCm = float(std::clamp(num("pattern_scale_cm", 2.5), 0.5, 12.0));
                                if (v.contains("fold_shading")) g.foldShading = float(std::clamp(num("fold_shading", 0.85), 0.0, 1.5));
                                if (v.contains("weave")) g.weave = std::clamp(int(std::lround(num("weave", 0.0))), 0, 3);
                                if (v.contains("weave_strength")) g.weaveStrength = float(std::clamp(num("weave_strength", 0.35), 0.0, 1.0));
                                if (v.contains("dynamic") && !g.procedural) g.dynamic = v.value("dynamic", true);
                                if (v.contains("pattern_color") && v["pattern_color"].is_array() && v["pattern_color"].size() == 3)
                                    g.patternColor = glm::vec3(v["pattern_color"][0].get<float>(), v["pattern_color"][1].get<float>(), v["pattern_color"][2].get<float>());
                            }
                            b.markGarmentsDirty();
                        } else if (op == "body.cloth.action") {
                            const std::string action = apply19::lc(v.value("action", std::string()));
                            if (action == "reset") { b.resetClothDrape(); }
                            else if (action == "snapshot_calm") { b.snapshotClothCalmRef(); }
                            else if (action == "clear_pins") { b.clearClothPins(); }
                            else if (action == "all_dynamic") { b.setAllGarmentsDynamic(v.value("on", true)); }
                            else if (action == "outfit_preset") {
                                b.enabled = true;
                                b.applyOutfitPreset(v.value("preset", 1));
                            } else if (action == "tug") {
                                if (!v.value("active", true)) { b.clothGrabActive = false; }
                                else {
                                    b.clothGrabActive = true;
                                    b.clothGrabGarment = v.value("garment_index", b.clothGrabGarment);
                                    b.clothGrabVert = v.value("vertex", b.clothGrabVert);
                                    if (v.contains("target") && v["target"].is_array() && v["target"].size() == 3)
                                        b.clothGrabTarget = glm::vec3(v["target"][0].get<float>(), v["target"][1].get<float>(), v["target"][2].get<float>());
                                }
                            } else { bad("UNKNOWN_ACTION", "body.cloth.action expects reset|snapshot_calm|clear_pins|all_dynamic|outfit_preset|tug"); return; }
                            b.markGarmentsDirty();
                        } else if (op == "body.cloth.stats") {
                            const auto cs = b.clothStats();
                            res["visible"] = cs.visible;
                            res["dynamic"] = cs.dynamic;
                            res["pins"] = cs.pins;
                            res["seam_pairs"] = cs.seamPairs;
                            res["max_seam_gap_mm"] = cs.maxSeamGapMm;
                            res["mean_dev_mm"] = cs.meanDevMm;
                            res["max_dev_mm"] = cs.maxDevMm;
                            res["calm_delta_mean_mm"] = cs.calmDeltaMeanMm;
                            res["calm_delta_max_mm"] = cs.calmDeltaMaxMm;
                            res["step_ms"] = cs.stepMs;
                            res["live_clo3d"] = cs.liveClo3d;
                            res["body_pen_frac"] = cs.bodyPenFrac;
                            res["body_max_depth_mm"] = cs.bodyMaxDepthMm;
                            res["wind"] = b.windStrength;
                            res["wind_azimuth"] = b.windAzimuthDeg;
                            res["playing"] = b.clothPlaying;
                            res["dynamics"] = b.clothDynamics;
                            nlohmann::json gs = nlohmann::json::array();
                            for (const auto& g : b.garments()) {
                                // how far the cloth is from where the body carries it, and whether the furthest point sits on a seam
                                // whose two sides the pose itself pulls apart (under a raised arm)
                                nlohmann::json away;
                                if (g.visible && !g.target.empty() && g.simPos.size() == g.target.size()) {
                                    std::vector<float> dv(g.target.size());
                                    for (size_t i = 0; i < dv.size(); ++i) dv[i] = glm::length(g.simPos[i] - g.target[i]) * 1000.0f;
                                    const size_t w = size_t(std::max_element(dv.begin(), dv.end()) - dv.begin());
                                    float apart = 0.0f;
                                    for (const auto& c : g.clothSeams)
                                        if (c.a == w || c.b == w) apart = std::max(apart, glm::length(g.target[c.a] - g.target[c.b]) * 1000.0f);
                                    std::vector<float> o = dv;
                                    std::sort(o.begin(), o.end());
                                    away = {{"p95_mm", o[o.size() * 95 / 100]}, {"p99_mm", o[o.size() * 99 / 100]}, {"max_mm", dv[w]}, {"vertex", w},
                                            {"seam_pulled_apart_mm", apart}, {"below_neck_mm", (b.jointWorld(12).y - g.target[w].y) * 1000.0f}};
                                }
                                gs.push_back({{"name", g.name}, {"away", away}, {"visible", g.visible}, {"dynamic", g.dynamic},
                                              {"verts", g.pos.size()}, {"from_engine", !g.engineInstance.empty()},
                                              {"seam_edges", g.seamEdges.size()}, {"detail_tris", g.detailIdx.size() / 3},
                                              {"pattern", g.clothPattern}});
                            }
                            res["garments"] = gs;
                        } else { bad("UNKNOWN_OP", "unknown op '" + op + "' (cmd.catalog ops)"); return; }
                        if (act.bodyChanged) act.bodyChanged();
                    } else if (op == "render.lighting") {
                        const int i = apply19::indexOf(apply19::lightNames(), v.value("name", std::string()));
                        if (i < 0 || !act.applyLightingPreset) { bad("UNKNOWN_PRESET", "unknown lighting (cmd.catalog lighting)"); return; }
                        act.applyLightingPreset(i);
                        if (ctx.lightPresetIdx) *ctx.lightPresetIdx = i;
                    } else if (op == "render.backdrop") {
                        static const std::vector<std::string> kNames = {"Dark Slate", "Warm Portrait", "Neutral Studio", "Minimal Dark", "Light Studio"};
                        const int i = apply19::indexOf(kNames, v.value("name", std::string()));
                        if (i < 0) { bad("UNKNOWN_PRESET", "backdrop: Dark Slate | Warm Portrait | Neutral Studio | Minimal Dark | Light Studio"); return; }
                        ccUi.backdropMode = i;
                        res["name"] = kNames[size_t(i)];
                    } else if (op == "render.quality") {
                        const int i = apply19::indexOf(apply19::qualityTiers(), v.value("name", std::string()));
                        if (i < 0) { bad("UNKNOWN_PRESET", "unknown quality tier (cmd.catalog quality)"); return; }
                        ccUi.renderTier = i;   // same effect as the Render tab buttons
                        if (ctx.studio) ctx.studio->setQuality(std::min(i, 2));
                        if (ctx.body) ctx.body->fastShading = (i == 0);
                        if (ctx.studioHD) *ctx.studioHD = (i >= 1);
                        cc::rendering::features().shadow.resolution = cc::rendering::shadowResolutionForTier(i);
                    } else if (op == "render.still_view") {   // the High picture while nothing moves (Render tab "Refine when still")
                        if (v.contains("on")) {
                            if (!v["on"].is_boolean()) { bad("INVALID_ARGUMENTS", "on must be true or false"); return; }
                            ccUi.stillView = v["on"].get<bool>();
                        }
                        res["on"] = ccUi.stillView; res["refined"] = stillView.refined(); res["refines"] = stillView.refines();
                        res["last_refine_ms"] = stillView.lastRefineMs;
                    } else if (op == "render.debug_view") {
                        // colour-pipeline stages of the head shader for calibration (same renderer, same frame state):
                        // the stage replaces the viewport shading until "final" is set again
                        static const std::pair<const char*, int> kStages[] = {
                            {"final", 0}, {"albedo", 7}, {"graded_albedo", 30}, {"irradiance", 31}, {"pre_tonemap", 32},
                            {"no_specular", 8}, {"specular", 9}, {"no_ao", 11}};
                        const std::string stg = v.value("stage", std::string());
                        int mode = -1;
                        for (const auto& [n, m] : kStages) if (stg == n) mode = m;
                        if (mode < 0) { bad("INVALID_ARGUMENTS", "stage must be final | albedo | graded_albedo | irradiance | pre_tonemap | no_specular | specular | no_ao"); return; }
                        istate.renderMode = mode;
                        res["stage"] = stg;
                        res["render_mode"] = mode;
                        res["head_shader"] = (gResearch.useFastHeadShader && mode == 0) ? "face_pbr_fast" : "face_pbr";
                        if (mode == 31) res["scale"] = 0.5;
                        res["encoding"] = (mode >= 30) ? "exact sRGB" : (cc::rendering::features().colour.exactSrgb ? "exact sRGB" : "legacy");
                    } else if (op == "render.light") {
                        // the sliders of Scene > Lights
                        const struct { const char* key; float* p; float lo, hi; } kF[] = {
                            {"key_azimuth_deg", ctx.keyAzDeg, -180.0f, 180.0f}, {"key_elevation_deg", ctx.keyElDeg, -30.0f, 80.0f}, {"key", ctx.keyIntensity, 0.0f, 6.0f},
                            {"fill", ctx.fillIntensity, 0.0f, 3.0f}, {"rim", ctx.rimIntensity, 0.0f, 3.0f}, {"ambient", ctx.ambientStrength, 0.0f, 1.5f}};
                        for (const auto& f : kF)      // check everything before anything changes
                            if (v.contains(f.key) && (!f.p || !v[f.key].is_number() || v[f.key].get<float>() < f.lo || v[f.key].get<float>() > f.hi)) {
                                bad("INVALID_ARGUMENTS", std::string(f.key) + " must be in [" + std::to_string(int(f.lo)) + ", " + std::to_string(f.hi).substr(0, 5) + "]"); return;
                            }
                        for (const auto& f : kF) {
                            if (f.p && v.contains(f.key)) *f.p = v[f.key].get<float>();
                            if (f.p) res[f.key] = *f.p;
                        }
                    } else if (op == "render.light_rig") {
                        // rotate the whole key/fill/rim rig about the vertical axis (the Render tab's "Rig rotation")
                        if (!v.contains("yaw_deg") || !v["yaw_deg"].is_number()) { bad("INVALID_ARGUMENTS", "render.light_rig needs yaw_deg"); return; }
                        const float yd = v["yaw_deg"].get<float>();
                        if (!(yd >= -180.0f && yd <= 180.0f)) { bad("INVALID_ARGUMENTS", "yaw_deg must be in [-180, 180]"); return; }
                        if (!ctx.rigYawDeg) { bad("UNAVAILABLE", "no light rig"); return; }
                        *ctx.rigYawDeg = yd;
                        res["yaw_deg"] = yd;
                    } else if (op == "render.shadows" || op == "render.skin_model" || op == "render.colour" || op == "render.features") {
                        // scene lighting features of the native renderer (cc::rendering::RenderFeatures): the same state the
                        // Render tab edits, read by every character shader on the next frame
                        auto& F = cc::rendering::features();
                        if (op == "render.shadows") {
                            if (v.contains("enabled")) F.shadow.enabled = v["enabled"].get<bool>();
                            if (v.contains("resolution")) {
                                const int res = v["resolution"].get<int>();
                                if (res != 1024 && res != 2048 && res != 4096) { bad("INVALID_ARGUMENTS", "resolution must be 1024, 2048 or 4096"); return; }
                                F.shadow.resolution = res;
                            }
                            if (v.contains("light_size")) {
                                const float ls = v["light_size"].get<float>();
                                if (!(ls >= 0.0f && ls <= 0.5f)) { bad("INVALID_ARGUMENTS", "light_size (tan of the light's half angle) must be in [0, 0.5]"); return; }
                                F.shadow.lightSize = ls;
                            }
                            if (v.contains("strength")) {
                                const float st = v["strength"].get<float>();
                                if (!(st >= 0.0f && st <= 1.0f)) { bad("INVALID_ARGUMENTS", "strength must be in [0, 1]"); return; }
                                F.shadow.strength = st;
                            }
                            if (v.contains("max_penumbra_mm")) {
                                const float mp = v["max_penumbra_mm"].get<float>();
                                if (!(mp >= 0.5f && mp <= 10.0f)) { bad("INVALID_ARGUMENTS", "max_penumbra_mm must be in [0.5, 10]"); return; }
                                F.shadow.maxPenumbraMm = mp;
                            }
                        } else if (op == "render.colour") {
                            if (v.contains("output")) {
                                const std::string o = v["output"].get<std::string>();
                                if (o == "srgb") F.colour.exactSrgb = true;
                                else if (o == "legacy") F.colour.exactSrgb = false;
                                else { bad("INVALID_ARGUMENTS", "output must be srgb | legacy"); return; }
                            }
                            if (v.contains("tone_map")) {
                                const std::string t = v["tone_map"].get<std::string>();
                                if (t == "calibrated") F.colour.toneMap = 1;
                                else if (t == "legacy") F.colour.toneMap = 0;
                                else { bad("INVALID_ARGUMENTS", "tone_map must be calibrated | legacy"); return; }
                            }
                        } else if (op == "render.skin_model") {
                            if (v.contains("model")) {
                                const std::string mdl = v["model"].get<std::string>();
                                if (mdl == "preintegrated") F.skin.model = 1;
                                else if (mdl == "legacy") F.skin.model = 0;
                                else { bad("INVALID_ARGUMENTS", "model must be preintegrated | legacy"); return; }
                            }
                            if (v.contains("penumbra_scatter")) {
                                const float ps = v["penumbra_scatter"].get<float>();
                                if (!(ps >= 0.0f && ps <= 2.0f)) { bad("INVALID_ARGUMENTS", "penumbra_scatter must be in [0, 2]"); return; }
                                F.skin.penumbraScatter = ps;
                            }
                            if ((v.contains("scatter") || v.contains("scatter_width")) && !F.blurProg) { bad("UNAVAILABLE", "start the editor with CC_SKIN_SPREAD=1"); return; }
                            if (v.contains("scatter")) F.skin.scatter = v["scatter"].get<bool>();
                            if (v.contains("scatter_width")) {
                                const float sw = v["scatter_width"].get<float>();
                                if (!(sw >= 0.2f && sw <= 3.0f)) { bad("INVALID_ARGUMENTS", "scatter_width must be in [0.2, 3]"); return; }
                                F.skin.scatterWidth = sw;
                            }
                        }
                        cc::rendering::pollShadowTimer();
                        res["available"] = F.ready;
                        if (!F.error.empty()) res["error"] = F.error;
                        res["shadows"] = {{"enabled", F.shadow.enabled}, {"resolution", F.shadow.resolution}, {"light_size", F.shadow.lightSize},
                                          {"strength", F.shadow.strength}, {"max_penumbra_mm", F.shadow.maxPenumbraMm},
                                          {"max_penumbra_texels", F.shadow.maxPenumbraTexels},
                                          {"last_texel_mm", F.fit.texelWorld * 1000.0f}, {"last_gpu_ms", F.lastShadowGpuMs},
                                          {"last_cpu_ms", F.lastShadowCpuMs}, {"passes", F.shadowPasses}, {"caster_draws", F.casterDraws},
                                          {"memory_mb", double(F.allocatedRes) * F.allocatedRes * 4.0 / (1024.0 * 1024.0)}};
                        res["head_shader"] = gResearch.useFastHeadShader ? "face_pbr_fast" : "face_pbr";
                        res["render_mode"] = istate.renderMode;
                        res["colour"] = {{"output", F.colour.exactSrgb ? "srgb" : "legacy"}, {"tone_map", F.colour.toneMap == 1 ? "calibrated (ACES on a hue-preserving norm)" : "legacy (per-channel ACES)"},
                                         {"albedo_decode", "GL_SRGB8_ALPHA8 (hardware)"}};
                        res["skin"] = {{"model", F.skin.model == 1 ? "preintegrated" : "legacy"}, {"penumbra_scatter", F.skin.penumbraScatter}, {"scatter", F.skin.scatter && F.blurProg}, {"scatter_width", F.skin.scatterWidth},
                                       {"lut", "Penner-Borshukov sphere LUT 256x128 RGBA16F, d'Eon-Luebke 6-Gaussian profile"}};
                        if (op == "render.features") {
                            res["path"] = "read";
                            bridge.reply(pp.conn, pp.id, res);
                            bridgePending.erase(r);
                            return;
                        }
                    } else if (op.rfind("face.mesh.", 0) == 0) {
                        // the Face Mesh editor's own operations (same MeshEditor + sculpt layer as the GUI)
                        if (!gMeshEd || !gMeshEd->ready() || !ctx.expr) { bad("UNAVAILABLE", "the face mesh editor is not ready"); return; }
                        fb::MeshEditor& me = *gMeshEd;
                        if (meshData.currentPositions.size() != me.vertexCount()) { bad("UNAVAILABLE", "head mesh changed; retry next frame"); return; }
                        me.loadLayer(ctx.expr->sculpt);
                        std::vector<glm::vec3> P = meshData.currentPositions;
                        auto regionByName = [&](const std::string& n) {
                            for (int rr = 0; rr < me.regionCount(); ++rr) if (apply19::lc(me.regionName(rr)) == apply19::lc(n)) return rr;
                            return -1;
                        };
                        auto sideOk = [&](size_t i, const std::string& side) {
                            if (side.empty() || side == "both") return true;
                            return (side == "left") == (meshData.restPositions[i].x > 0.0f);   // subject's left = +X
                        };
                        auto vnormal = [&](int vtx) {
                            glm::vec3 nn(0.0f);
                            for (const auto& f : me.tris())
                                if (int(f.x) == vtx || int(f.y) == vtx || int(f.z) == vtx) nn += glm::cross(P[f.y] - P[f.x], P[f.z] - P[f.x]);
                            nn = glm::length(nn) > 0.0f ? glm::normalize(nn) : glm::vec3(0, 0, 1);
                            // outward: away from the head centre (OBJ winding is not guaranteed)
                            if (glm::dot(nn, P[size_t(vtx)] - glm::vec3(0.0f, 0.0f, -0.02f)) < 0.0f) nn = -nn;
                            return nn;
                        };
                        auto validateNow = [&]() {
                            static fb::FaceMeshData sA, sB;
                            if (sA.restPositions != meshData.restPositions) { sA = meshData; sB = meshData; }
                            fb::ExpressionParams e = *ctx.expr;
                            me.storeLayer(e.sculpt);
                            controller.evaluate(sA, noseParams, e);
                            e.sculpt.meshIdx.clear(); e.sculpt.meshDelta.clear();
                            controller.evaluate(sB, noseParams, e);
                            const fb::MeshValidation vv = me.validate(sA.currentPositions, sB.currentPositions);
                            return nlohmann::json{{"flipped_tris", vv.flippedTris}, {"degenerate_tris", vv.degenerateTris}, {"max_offset_mm", vv.maxOffsetMm},
                                                  {"edge_stretch_min", vv.minEdgeStretch}, {"edge_stretch_max", vv.maxEdgeStretch}, {"sculpted_vertices", vv.sculptedVertices},
                                                  {"valid", vv.flippedTris == 0 && vv.degenerateTris == 0},
                                                  {"flipped_regions", [&]() {
                                                      std::map<std::string, int> fr;
                                                      for (int t : vv.flippedTriIds) fr[me.regionName(me.regionOf(int(me.tris()[size_t(t)].x)))]++;
                                                      return fr; }()}};
                        };
                        const std::string sub = op.substr(10);
                        bool changedLayer = false;
                        if (sub == "info") {
                            nlohmann::json regs = nlohmann::json::array();
                            std::vector<int> cnt(size_t(me.regionCount()), 0);
                            for (size_t i = 0; i < me.vertexCount(); ++i) { const int rr = me.regionOf(int(i)); if (rr >= 0) ++cnt[size_t(rr)]; }
                            for (int rr = 1; rr < me.regionCount(); ++rr)
                                regs.push_back({{"name", me.regionName(rr)}, {"vertices", cnt[size_t(rr)]}, {"skin", me.regionIsSkin(rr)}, {"locked", bool(me.regionLocked[size_t(rr)])}});
                            res["vertices"] = me.vertexCount(); res["triangles"] = me.tris().size(); res["edges"] = me.edgeCount();
                            res["regions"] = regs; res["landmarks"] = me.hasLandmarks() ? 68 : 0; res["mirror_coverage"] = me.mirrorCoverage();
                            res["sculpted_vertices"] = ctx.expr->sculpt.meshIdx.size(); res["selected_vertices"] = me.selectedVertexCount();
                            res["head"] = gHeadObjPath;
                        } else if (sub == "pick") {
                            // viewport-relative coordinates in [0,1] (x right, y down), like a click in the 3D view
                            const double ux = num("x", 0.5), uy = num("y", 0.5);
                            int vx0, vy0, vw0, vh0;
                            fb::computeCharacterCreatorViewport(ctx.fbWidth, ctx.fbHeight, ccUi, vx0, vy0, vw0, vh0);   // the studio 3D view
                            const float aspect = float(vw0) / float(std::max(1, vh0));
                            glm::vec3 a0, rd0;   // ray in double precision (MeshEditor::viewRay)
                            fb::MeshEditor::viewRay(camera.projectionMatrix(aspect), camera.viewMatrix(), gResearch.headModel, ux * 2.0 - 1.0, 1.0 - uy * 2.0, a0, rd0);
                            me.refit(P);
                            // same half-pixel silhouette snap as a click in the 3D view (snap_px overrides, 0 = exact ray test)
                            const float snapTol = float(std::max(0.0, num("snap_px", 0.5))) * fb::MeshEditor::pixelAngle(camera.fovDeg(), vh0);
                            const fb::MeshPickHit h = me.pick(P, a0, rd0, v.value("skin_only", true), snapTol);
                            res["hit"] = h.hit;
                            if (h.hit) {
                                res["vertex"] = h.vertex; res["triangle"] = h.tri; res["region"] = me.regionName(h.region);
                                res["position_mm"] = {h.pos.x * 1000.0f, h.pos.y * 1000.0f, h.pos.z * 1000.0f};
                                res["normal"] = {h.normal.x, h.normal.y, h.normal.z}; res["distance_m"] = h.t;
                                res["ray_origin_mm"] = {a0.x * 1000.0f, a0.y * 1000.0f, a0.z * 1000.0f};
                                res["edge"] = {h.edgeA, h.edgeB}; res["bary"] = {h.bary.x, h.bary.y, h.bary.z};
                                res["snapped"] = h.snapped;
                            }
                        } else if (sub == "project" || sub == "vertex") {
                            // project: viewport position [0,1] (x right, y down) of vertices / landmarks, for tests and agents
                            // vertex: current head-local positions (mm) of vertices
                            int vx0, vy0, vw0, vh0;
                            fb::computeCharacterCreatorViewport(ctx.fbWidth, ctx.fbHeight, ccUi, vx0, vy0, vw0, vh0);   // the studio 3D view
                            const float aspect = float(vw0) / float(std::max(1, vh0));
                            const glm::mat4 projM = camera.projectionMatrix(aspect), viewM = camera.viewMatrix();
                            nlohmann::json out = nlohmann::json::array();
                            std::vector<std::pair<std::string, glm::vec3>> pts;
                            if (v.contains("vertices"))
                                for (const auto& x : v["vertices"]) {
                                    const int vi = x.get<int>();
                                    if (vi < 0 || size_t(vi) >= P.size()) { bad("OUT_OF_RANGE", "vertex index out of range"); return; }
                                    pts.push_back({"v" + std::to_string(vi), P[size_t(vi)]});
                                }
                            if (v.contains("landmarks") && me.hasLandmarks())
                                for (const auto& x : v["landmarks"]) {
                                    const int li = x.get<int>();
                                    if (li < 0 || li >= 68) { bad("OUT_OF_RANGE", "landmark is 0..67"); return; }
                                    pts.push_back({"l" + std::to_string(li), me.landmark(P, li)});
                                }
                            for (const auto& [id, p3] : pts) {
                                nlohmann::json e = {{"id", id}, {"position_mm", {p3.x * 1000.0f, p3.y * 1000.0f, p3.z * 1000.0f}}};
                                if (id[0] == 'v') { const glm::vec3 nn = vnormal(std::stoi(id.substr(1))); e["normal"] = {nn.x, nn.y, nn.z}; }
                                if (sub == "project") {   // double precision, so face.mesh.pick at "uv" casts the ray through the point
                                    const glm::dvec3 c = fb::MeshEditor::projectNdc(projM, viewM, gResearch.headModel, p3);
                                    const glm::dvec2 uv(c.x * 0.5 + 0.5, 0.5 - c.y * 0.5);
                                    e["uv"] = {uv.x, uv.y};
                                    e["in_view"] = c.z > 0.0 && uv.x >= 0.0 && uv.x <= 1.0 && uv.y >= 0.0 && uv.y <= 1.0;
                                    e["viewport_px"] = {vw0, vh0};
                                    e["window_xy"] = {double(vx0) + uv.x * double(vw0), double(ctx.fbHeight - vy0 - vh0) + uv.y * double(vh0)};
                                }
                                out.push_back(e);
                            }
                            res["points"] = out;
                        } else if (sub == "select") {
                            const bool add = v.value("add", false);
                            if (!add) me.clearSelection();
                            if (v.contains("region")) {
                                const int rr = regionByName(v.value("region", std::string()));
                                if (rr < 0) { bad("UNKNOWN_REGION", "unknown region '" + v.value("region", std::string()) + "' (face.mesh.info regions)"); return; }
                                const std::string side = apply19::lc(v.value("side", std::string("both")));
                                for (size_t i = 0; i < me.vertexCount(); ++i) if (me.regionOf(int(i)) == rr && sideOk(i, side)) me.selV[i] = 1;
                            }
                            if (v.contains("vertices") && v["vertices"].is_array())
                                for (const auto& x : v["vertices"]) {
                                    const int vi = x.get<int>();
                                    if (vi < 0 || size_t(vi) >= me.vertexCount()) { bad("OUT_OF_RANGE", "vertex index out of range"); return; }
                                    me.selV[size_t(vi)] = 1;
                                }
                            res["selected_vertices"] = me.selectedVertexCount();
                            {
                                const auto ids = me.selectionVertices();
                                nlohmann::json smp = nlohmann::json::array();
                                const size_t stepN = std::max<size_t>(1, ids.size() / 64);
                                for (size_t k = 0; k < ids.size(); k += stepN) smp.push_back(ids[k]);
                                res["sample"] = smp;   // up to ~64 selected vertex ids (tests / agents)
                            }
                            res["centroid_mm"] = {me.selectionCentroid(P).x * 1000.0f, me.selectionCentroid(P).y * 1000.0f, me.selectionCentroid(P).z * 1000.0f};
                        } else if (sub == "transform") {
                            if (me.selectedVertexCount() == 0) { bad("EMPTY_SELECTION", "select vertices or a region first (face.mesh.select)"); return; }
                            glm::vec3 t(0.0f);
                            if (v.contains("translate_mm") && v["translate_mm"].size() == 3) t = glm::vec3(v["translate_mm"][0].get<float>(), v["translate_mm"][1].get<float>(), v["translate_mm"][2].get<float>()) * 0.001f;
                            const float sc = float(num("scale", 1.0));
                            const float soft = float(num("soft_radius_mm", 0.0));
                            if (glm::length(t) > 0.02f || sc < 0.5f || sc > 1.5f || soft < 0.0f || soft > 60.0f) { bad("OUT_OF_RANGE", "translate <= 20 mm, scale in [0.5,1.5], soft_radius_mm in [0,60]"); return; }
                            me.brush.maxOffsetMm = float(num("max_offset_mm", me.brush.maxOffsetMm));
                            res["moved_vertices"] = me.transformSelection(P, t, sc, soft);
                            changedLayer = true;
                        } else if (sub == "sculpt") {
                            static const char* kB[6] = {"grab", "draw", "inflate", "smooth", "flatten", "pinch"};
                            int bi = -1;
                            for (int k = 0; k < 6; ++k) if (apply19::lc(v.value("brush", std::string("draw"))) == kB[k]) bi = k;
                            if (bi < 0) { bad("UNKNOWN_BRUSH", "brush is one of grab, draw, inflate, smooth, flatten, pinch"); return; }
                            me.brush.type = fb::SculptBrush(bi);
                            me.brush.radiusMm = float(num("radius_mm", 10.0));
                            me.brush.strength = float(num("strength", 0.5));
                            me.brush.symmetry = v.value("symmetry", true);
                            me.brush.invert = v.value("invert", false);
                            me.brush.maxOffsetMm = float(num("max_offset_mm", 15.0));
                            const int dabs = int(num("dabs", 8));
                            if (me.brush.radiusMm < 1.0f || me.brush.radiusMm > 60.0f || me.brush.strength <= 0.0f || me.brush.strength > 1.0f || dabs < 1 || dabs > 200) {
                                bad("OUT_OF_RANGE", "radius_mm in [1,60], strength in (0,1], dabs in [1,200]"); return;
                            }
                            // target point on the surface
                            fb::MeshPickHit h;
                            const nlohmann::json at = v.contains("at") ? v["at"] : nlohmann::json::object();
                            int tv = -1;
                            if (at.contains("vertex")) tv = at["vertex"].get<int>();
                            else if (at.contains("landmark") && me.hasLandmarks()) {
                                const int li = at["landmark"].get<int>();
                                if (li < 0 || li >= 68) { bad("OUT_OF_RANGE", "landmark is 0..67 (iBUG-68)"); return; }
                                const glm::vec3 lp = me.landmark(P, li);
                                float bd = 1e9f;
                                for (size_t i = 0; i < me.vertexCount(); ++i) if (me.regionIsSkin(me.regionOf(int(i)))) { const float d = glm::length(P[i] - lp); if (d < bd) { bd = d; tv = int(i); } }
                            } else if (at.contains("region")) {
                                const int rr = regionByName(at.value("region", std::string()));
                                if (rr < 0) { bad("UNKNOWN_REGION", "unknown region (face.mesh.info regions)"); return; }
                                const std::string side = apply19::lc(at.value("side", std::string("left")));
                                glm::vec3 c(0.0f); int n = 0;
                                for (size_t i = 0; i < me.vertexCount(); ++i) if (me.regionOf(int(i)) == rr && sideOk(i, side)) { c += P[i]; ++n; }
                                if (!n) { bad("EMPTY_REGION", "no vertices on that side"); return; }
                                c /= float(n);
                                float bd = 1e9f;
                                for (size_t i = 0; i < me.vertexCount(); ++i) if (me.regionOf(int(i)) == rr && sideOk(i, side)) { const float d = glm::length(P[i] - c); if (d < bd) { bd = d; tv = int(i); } }
                            }
                            if (tv < 0 || size_t(tv) >= me.vertexCount()) { bad("INVALID_PARAMS", "at needs {vertex} | {landmark} | {region, side}"); return; }
                            h.hit = true; h.vertex = tv; h.pos = P[size_t(tv)]; h.normal = vnormal(tv); h.region = me.regionOf(tv);
                            glm::vec3 grab(0.0f);
                            if (v.contains("grab_mm") && v["grab_mm"].size() == 3) grab = glm::vec3(v["grab_mm"][0].get<float>(), v["grab_mm"][1].get<float>(), v["grab_mm"][2].get<float>()) * 0.001f;
                            me.beginStroke(P, h);
                            int moved = 0;
                            std::vector<glm::vec3> L0 = me.layer;
                            for (int k = 0; k < dabs; ++k) {
                                moved = std::max(moved, me.strokeDab(P, h, grab / float(dabs)));
                                for (size_t i = 0; i < P.size(); ++i) P[i] += me.layer[i] - L0[i];   // the next dab sees this one
                                L0 = me.layer;
                                h.pos = P[size_t(tv)];
                            }
                            me.endStroke();
                            res["moved_vertices"] = moved; res["fold_reverts"] = me.foldReverts();
                            res["target"] = {{"vertex", tv}, {"region", me.regionName(h.region)}, {"position_mm", {h.pos.x * 1000.0f, h.pos.y * 1000.0f, h.pos.z * 1000.0f}}};
                            changedLayer = true;
                        } else if (sub == "clear") {
                            std::fill(me.layer.begin(), me.layer.end(), glm::vec3(0.0f));
                            changedLayer = true;
                        } else if (sub == "lock") {
                            const int rr = regionByName(v.value("region", std::string()));
                            if (rr < 0) { bad("UNKNOWN_REGION", "unknown region"); return; }
                            me.regionLocked[size_t(rr)] = v.value("locked", true) ? 1 : 0;
                        } else if (sub != "validate") {
                            bad("UNKNOWN_OP", "face.mesh ops: info, pick, project, vertex, select, transform, sculpt, clear, lock, validate"); return;
                        }
                        if (changedLayer) {
                            me.storeLayer(ctx.expr->sculpt);
                            ctx.dirtyGeometry = true;
                        }
                        if (changedLayer || sub == "validate") res["validation"] = validateNow();
                        res["sculpted_vertices"] = ctx.expr->sculpt.meshIdx.size();
                    } else if (op == "part.create_scratch") {
                        const std::string kind = apply19::lc(v.value("kind", std::string()));
                        if (!fb::isValidPartKind(kind)) {
                            bad("INVALID_PARAMS", "unknown part kind '" + kind + "' (hair, eye, ear, eyebrows, nose, lips, teeth, skin, body, garment, head)");
                            return;
                        }
                        const nlohmann::json prm = (v.contains("params") && v["params"].is_object()) ? v["params"] : v;
                        nlohmann::json applied = nlohmann::json::object();
                        auto resetGroup = [&](const char* grp) {
                            if (!ctx.expr || !ctx.nose) return;
                            for (const auto& f : fb::featureFields()) {
                                if (std::strcmp(f.group, grp) == 0 && !ccUi.lockedFields.count(f.label)) {
                                    if (float* p = fb::featurePtr(ctx.expr->sculpt, *ctx.nose, f.name)) *p = 0.0f;
                                }
                            }
                            ctx.dirtyGeometry = true;
                        };
                        if (kind == "skin") {
                            if (!ctx.skinBuilder) { bad("UNAVAILABLE", "SkinGen builder unavailable"); return; }
                            auto& sb = *ctx.skinBuilder;
                            sb.useProceduralBase = true;
                            if (sb.layers.empty() || prm.value("reset_layers", false)) sb.layers = fb::defaultSkinLayers();
                            if (prm.contains("base_tone") && prm["base_tone"].is_array() && prm["base_tone"].size() == 3) {
                                sb.baseTone = {prm["base_tone"][0].get<float>(), prm["base_tone"][1].get<float>(), prm["base_tone"][2].get<float>()};
                            }
                            if (ctx.skin) {
                                if (prm.contains("melanin") && prm["melanin"].is_number()) ctx.skin->melaninShift = prm["melanin"].get<float>();
                                if (prm.contains("roughness") && prm["roughness"].is_number()) ctx.skin->roughnessScale = prm["roughness"].get<float>();
                                if (prm.contains("specular") && prm["specular"].is_number()) ctx.skin->specScale = prm["specular"].get<float>();
                            }
                            sb.dirty = true;
                            if (act.bakeProceduralSkin) act.bakeProceduralSkin();
                            if (act.bodyChanged) act.bodyChanged();
                        } else if (kind == "eye") {
                            resetGroup("eyes");
                            if (ctx.eyeBuilder) {
                                auto& eb = *ctx.eyeBuilder;
                                eb.useProceduralEye = true;
                                auto rdC = [&](const char* k, glm::vec3& dst) {
                                    if (prm.contains(k) && prm[k].is_array() && prm[k].size() == 3)
                                        dst = {prm[k][0].get<float>(), prm[k][1].get<float>(), prm[k][2].get<float>()};
                                };
                                rdC("iris_color", eb.irisBaseColor);
                                rdC("outer_color", eb.irisOuterColor);
                                rdC("collarette_color", eb.collaretteColor);
                                rdC("sclera_color", eb.scleraColor);
                                eb.pupilRadius = prm.value("pupil_radius", eb.pupilRadius);
                                eb.cryptDepth = prm.value("crypt_depth", eb.cryptDepth);
                                eb.fibreDensity = prm.value("fibre_density", eb.fibreDensity);
                                eb.limbalDarkness = prm.value("limbal_darkness", eb.limbalDarkness);
                                eb.scleraVeins = prm.value("sclera_veins", eb.scleraVeins);
                                eb.seed = prm.value("seed", eb.seed);
                                if (ctx.eye) {
                                    ctx.eye->irisTint = glm::vec3(1.0f);
                                    ctx.eye->irisBrightness = std::max(ctx.eye->irisBrightness, 1.05f);
                                }
                                eb.dirty = true;
                                if (act.bakeProceduralEye) act.bakeProceduralEye();
                            }
                        } else if (kind == "eyebrows") {
                            resetGroup("brows");
                            if (ctx.brow) {
                                *ctx.brow = fb::FBBrowParams{};
                                ctx.brow->enabled = true;
                                for (const auto& b : fb::browFields()) {
                                    if (prm.contains(b.name) && prm[b.name].is_number()) {
                                        float x = std::clamp(prm[b.name].get<float>(), b.lo, b.hi);
                                        ctx.brow->*(b.ptr) = x;
                                        applied[b.name] = x;
                                    }
                                }
                                ctx.dirtyBrows = true;
                            }
                        } else if (kind == "hair") {
                            if (!ctx.studio) { bad("UNAVAILABLE", "hair studio unavailable"); return; }
                            ctx.studio->spec = fbh::StyleSpec{};
                            ctx.studio->spec.name = prm.value("name", std::string("scratch_hair"));
                            nlohmann::json sj = ctx.studio->spec;
                            for (const auto& [pk, pv] : prm.items()) {
                                if (sj.contains(pk)) { sj[pk] = pv; applied[pk] = pv; }
                            }
                            ctx.studio->spec = sj.get<fbh::StyleSpec>();
                            ctx.studio->requestRegenerate();
                            res["regenerating"] = true;
                        } else if (kind == "garment") {
                            if (!ctx.garments) { bad("UNAVAILABLE", "garment engine unavailable"); return; }
                            res["garment"] = ctx.garments->command({{"op", "add_garment"}, {"style", "pattern"}, {"template", "blank"}});
                        } else if (kind == "body") {
                            if (!ctx.body) { bad("UNAVAILABLE", "body system unavailable"); return; }
                            ctx.body->applyBodyPreset(0);
                            ctx.body->enabled = true;
                            if (prm.contains("melanin") && prm["melanin"].is_number()) ctx.body->look.melanin = prm["melanin"].get<float>();
                            if (prm.contains("hair_density") && prm["hair_density"].is_number()) ctx.body->look.hairDensity = prm["hair_density"].get<float>();
                            if (prm.contains("freckles") && prm["freckles"].is_number()) ctx.body->look.freckles = prm["freckles"].get<float>();
                            ctx.body->markShapeDirty();
                            ctx.body->markPoseDirty();
                            if (act.bodyChanged) act.bodyChanged();
                        } else {
                            if (kind == "head") { resetGroup("head"); resetGroup("cheeks"); resetGroup("jaw"); }
                            else if (kind == "ear") resetGroup("ears");
                            else if (kind == "nose") resetGroup("nose");
                            else if (kind == "lips") resetGroup("mouth");
                            else if (kind == "teeth") resetGroup("teeth");
                        }
                        if (ctx.expr && ctx.nose) {
                            for (const auto& [pk, pv] : prm.items()) {
                                if (!pv.is_number()) continue;
                                if (float* fp = fb::featurePtr(ctx.expr->sculpt, *ctx.nose, pk)) {
                                    const fb::FeatureField* ff = fb::featureField(pk);
                                    float x = ff ? std::clamp(pv.get<float>(), ff->lo, ff->hi) : pv.get<float>();
                                    *fp = x;
                                    applied[pk] = x;
                                    ctx.dirtyGeometry = true;
                                }
                            }
                        }
                        if (act.syncCollider) act.syncCollider();
                        res["kind"] = kind;
                        res["target_model"] = fb::targetModelForKind(kind);
                        res["from_scratch"] = true;
                        res["applied"] = applied;
                    } else if (op == "part.save_asset") {
                        if (!ctx.partLibrary) { bad("UNAVAILABLE", "part library unavailable"); return; }
                        const std::string kind = apply19::lc(v.value("kind", std::string("hair")));
                        const std::string name = v.value("name", std::string("Custom Part"));
                        if (!fb::isValidPartKind(kind)) { bad("INVALID_PARAMS", "invalid part kind '" + kind + "'"); return; }
                        fb::CustomPartAsset asset = fb::captureCustomPartAsset(kind, name, ctx);
                        if (v.contains("id") && v["id"].is_string() && !v["id"].get<std::string>().empty())
                            asset.id = v["id"].get<std::string>();
                        if (!ctx.partLibrary->saveAsset(asset)) { bad("IO_ERROR", "failed to write custom part asset"); return; }
                        const fb::CustomPartAsset* saved = ctx.partLibrary->find(asset.name, asset.kind);
                        res["saved"] = true;
                        res["id"] = saved ? saved->id : asset.id;
                        res["name"] = asset.name;
                        res["kind"] = asset.kind;
                        res["target_model"] = asset.targetModel;
                    } else if (op == "part.list_assets") {
                        if (!ctx.partLibrary) { bad("UNAVAILABLE", "part library unavailable"); return; }
                        const std::string kindFlt = apply19::lc(v.value("kind", std::string()));
                        nlohmann::json arr = nlohmann::json::array();
                        for (const auto& a : ctx.partLibrary->assets()) {
                            if (!kindFlt.empty() && a.kind != kindFlt) continue;
                            arr.push_back({{"id", a.id}, {"name", a.name}, {"kind", a.kind}, {"target_model", a.targetModel}, {"from_scratch", a.fromScratch}});
                        }
                        res["assets"] = arr;
                        res["count"] = arr.size();
                    } else if (op == "part.fit_asset") {
                        if (!ctx.partLibrary) { bad("UNAVAILABLE", "part library unavailable"); return; }
                        const std::string idOrName = v.contains("id") ? v.value("id", std::string()) : v.value("name", std::string());
                        const std::string optKind = apply19::lc(v.value("kind", std::string()));
                        const fb::CustomPartAsset* found = ctx.partLibrary->find(idOrName, optKind);
                        if (!found) { bad("NOT_FOUND", "custom part asset '" + idOrName + "' not found"); return; }
                        const bool respectLocks = v.value("respect_locks", true);
                        bool okFit = fb::applyAndFitCustomPart(*found, ctx, act, respectLocks ? &ccUi.lockedFields : nullptr);
                        if (!okFit) { bad("FIT_FAILED", "failed to apply & fit part onto target model"); return; }
                        res["fitted"] = true;
                        res["id"] = found->id;
                        res["name"] = found->name;
                        res["kind"] = found->kind;
                        res["target_model"] = found->targetModel;
                    } else if (op == "skin.look") {   // the Skin tab's surface and tone sliders (shared table)
                        if (!ctx.skin || !v.contains("values") || !v["values"].is_object()) { bad("INVALID_PARAMS", "skin.look needs values {field: number}"); return; }
                        fb::SkinGradingParams next = *ctx.skin;
                        nlohmann::json applied = nlohmann::json::object();
                        for (const auto& [k, val] : v["values"].items()) {
                            const fb::SkinField* sf = nullptr;
                            for (const auto& x : fb::skinFields()) if (k == x.name) sf = &x;
                            if (!sf || !val.is_number()) { bad("UNKNOWN_FIELD", "'" + k + "' is not a skin field (cmd.catalog skin_fields)"); return; }
                            const float x = val.get<float>();
                            if (!(x >= sf->lo - 1e-4f && x <= sf->hi + 1e-4f)) { bad("OUT_OF_RANGE", k + " range is [" + std::to_string(sf->lo) + ", " + std::to_string(sf->hi) + "]"); return; }
                            if ((sf->ptr == &fb::SkinGradingParams::photoMarks || sf->ptr == &fb::SkinGradingParams::photoSkin) && !ctx.generatedSkin) {
                                bad("UNAVAILABLE", "this head has no generated skin from photos"); return;
                            }
                            applied[k] = {{"before", next.*(sf->ptr)}, {"after", x}};
                            next.*(sf->ptr) = x;
                        }
                        *ctx.skin = next;
                        res["applied"] = applied;
                    } else if (op == "skin.finish") {   // 1-click realistic skin finish presets
                        if (!ctx.skin) { bad("UNAVAILABLE", "Skin grading unavailable"); return; }
                        const std::string want = apply19::lc(v.value("name", std::string()));
                        if (want.empty()) { bad("INVALID_ARGUMENTS", "skin.finish needs name"); return; }
                        const fb::RealisticSkinFinishPreset* fp = nullptr;
                        for (const auto& p : fb::kRealisticSkinFinishes) {
                            if (want == apply19::lc(p.id) || want == apply19::lc(p.label)) { fp = &p; break; }
                        }
                        if (!fp) { bad("INVALID_ARGUMENTS", "unknown skin finish '" + want + "'"); return; }
                        fb::applyRealisticSkinFinish(*fp, *ctx.skin);
                        if (ctx.body) {
                            auto& bl = ctx.body->look;
                            bl.roughness = fp->roughnessScale * 0.92f;
                            bl.oiliness = fp->oiliness;
                            bl.sss = fp->sssStrength;
                            bl.vellusSheen = fp->vellusSheen;
                            bl.microRelief = std::clamp(fp->poreStrength * 1.65f, 0.35f, 1.5f);
                            bl.stretchWrinkle = std::clamp(fp->strainWrinkleGain, 0.3f, 1.5f);
                        }
                        res["preset"] = fp->id;
                        res["label"] = fp->label;
                        res["values"] = {
                            {"roughness", ctx.skin->roughnessScale}, {"oiliness", ctx.skin->oiliness},
                            {"pores", ctx.skin->poreStrength}, {"specular", ctx.skin->specScale},
                            {"scatter", ctx.skin->sssStrength}, {"vellus_sheen", ctx.skin->vellusSheen},
                            {"strain_wrinkles", ctx.skin->strainWrinkleGain},
                            {"micro_breakup", ctx.skin->microRoughnessBreakup},
                            {"thin_translucency", ctx.skin->subsurfaceTranslucency}
                        };
                    } else if (op == "skin.layer") {
                        if (!ctx.skinBuilder) { bad("UNAVAILABLE", "SkinGen builder unavailable"); return; }
                        auto& sb = *ctx.skinBuilder;
                        const std::string action = apply19::lc(v.value("action", std::string("update")));
                        if (action == "reset_scratch") {
                            sb.useProceduralBase = true;
                            sb.layers = fb::defaultSkinLayers();
                            if (v.contains("base_tone") && v["base_tone"].is_array() && v["base_tone"].size() == 3)
                                sb.baseTone = {v["base_tone"][0].get<float>(), v["base_tone"][1].get<float>(), v["base_tone"][2].get<float>()};
                        } else if (action == "add") {
                            fb::SkinLayer nl;
                            nl.kind = v.value("kind", std::string("freckles"));
                            nl.name = v.value("name", std::string("Layer ") + nl.kind);
                            nl.id = v.value("id", std::string("layer_") + nl.kind + "_" + std::to_string(sb.layers.size() + 1));
                            nl.visible = v.value("visible", true);
                            nl.locked = v.value("locked", false);
                            nl.opacity = std::clamp(v.value("opacity", 0.5f), 0.0f, 1.0f);
                            nl.scale = std::clamp(v.value("scale", 1.0f), 0.2f, 3.0f);
                            nl.seed = v.value("seed", 17 + int(sb.layers.size()) * 13);
                            if (v.contains("color") && v["color"].is_array() && v["color"].size() == 3)
                                nl.color = {v["color"][0].get<float>(), v["color"][1].get<float>(), v["color"][2].get<float>()};
                            sb.layers.push_back(std::move(nl));
                            sb.useProceduralBase = true;
                        } else if (action == "remove") {
                            const std::string idOrKind = v.value("id", v.value("kind", std::string()));
                            sb.layers.erase(std::remove_if(sb.layers.begin(), sb.layers.end(),
                                [&](const fb::SkinLayer& l) { return l.id == idOrKind || l.kind == idOrKind; }), sb.layers.end());
                        } else if (action == "sync_body") {
                            sb.syncBodySkin = v.value("sync_body", true);
                        } else {
                            if (v.contains("base_tone") && v["base_tone"].is_array() && v["base_tone"].size() == 3) {
                                sb.baseTone = {v["base_tone"][0].get<float>(), v["base_tone"][1].get<float>(), v["base_tone"][2].get<float>()};
                                sb.useProceduralBase = true;
                            }
                            const std::string idOrKind = v.value("id", v.value("kind", std::string()));
                            if (!idOrKind.empty()) {
                                fb::SkinLayer* hitL = nullptr;
                                for (auto& l : sb.layers) if (l.id == idOrKind || l.kind == idOrKind) { hitL = &l; break; }
                                if (!hitL) { bad("NOT_FOUND", "skin layer '" + idOrKind + "' not found"); return; }
                                if (v.contains("visible")) hitL->visible = v["visible"].get<bool>();
                                if (v.contains("locked")) hitL->locked = v["locked"].get<bool>();
                                if (v.contains("opacity")) hitL->opacity = std::clamp(v["opacity"].get<float>(), 0.0f, 1.0f);
                                if (v.contains("scale")) hitL->scale = std::clamp(v["scale"].get<float>(), 0.2f, 3.0f);
                                if (v.contains("seed")) hitL->seed = v["seed"].get<int>();
                                if (v.contains("color") && v["color"].is_array() && v["color"].size() == 3)
                                    hitL->color = {v["color"][0].get<float>(), v["color"][1].get<float>(), v["color"][2].get<float>()};
                                sb.useProceduralBase = true;
                            }
                        }
                        if (v.contains("sync_body")) sb.syncBodySkin = v["sync_body"].get<bool>();
                        sb.dirty = true;
                        if (act.bakeProceduralSkin) act.bakeProceduralSkin();
                        if (sb.syncBodySkin && ctx.body) {
                            fb::syncSkinBuilderToBody(sb, ctx.body->look);
                            if (act.bodyChanged) act.bodyChanged();
                        }
                        nlohmann::json larr = nlohmann::json::array();
                        for (const auto& l : sb.layers) larr.push_back({{"id", l.id}, {"kind", l.kind}, {"visible", l.visible}, {"opacity", l.opacity}});
                        res["use_procedural_base"] = sb.useProceduralBase;
                        res["sync_body"] = sb.syncBodySkin;
                        res["layers"] = larr;
                    } else if (op == "hair.new") {
                        if (!ctx.studio) { bad("UNAVAILABLE", "hair studio not active"); return; }
                        fbh::StyleSpec sp;
                        sp.name = v.value("name", std::string("scratch_hair"));
                        if (v.contains("length_cm") && v["length_cm"].is_number()) {
                            float L = std::clamp(v["length_cm"].get<float>(), 1.0f, 70.0f);
                            sp.lengthBackCm = L;
                            sp.lengthSideCm = std::max(2.0f, L * 0.85f);
                            sp.lengthTopCm = std::max(2.0f, L * 0.65f);
                        }
                        if (v.contains("curl") && v["curl"].is_number()) sp.curlPattern = std::clamp(v["curl"].get<float>(), 0.5f, 4.15f);
                        if (v.contains("eumelanin") && v["eumelanin"].is_number()) sp.eumelanin = std::clamp(v["eumelanin"].get<float>(), 0.1f, 12.0f);
                        if (v.contains("pheomelanin") && v["pheomelanin"].is_number()) sp.pheomelanin = std::clamp(v["pheomelanin"].get<float>(), 0.0f, 5.0f);
                        if (v.contains("part") && v["part"].is_string()) {
                            std::string pt = apply19::lc(v["part"].get<std::string>());
                            sp.part = (pt == "center") ? fbh::PartType::Center : (pt == "side" ? fbh::PartType::Side : fbh::PartType::None);
                        }
                        if (v.contains("flow") && v["flow"].is_string()) {
                            std::string fl = apply19::lc(v["flow"].get<std::string>());
                            sp.flow = (fl == "swept_back") ? fbh::FlowMode::SweptBack : (fl == "radial" ? fbh::FlowMode::Radial : fbh::FlowMode::Fall);
                        }
                        ctx.studio->spec = sp;
                        ctx.studio->requestRegenerate();
                        res["name"] = sp.name;
                        res["regenerating"] = true;
                    } else if (op == "hair.layout") {
                        if (!ctx.studio) { bad("UNAVAILABLE", "hair studio not active"); return; }
                        nlohmann::json sj = ctx.studio->spec;
                        if (v.contains("part")) sj["part"] = v["part"];
                        if (v.contains("part_offset")) sj["partOffset"] = v["part_offset"];
                        if (v.contains("flow")) sj["flow"] = v["flow"];
                        if (v.contains("bangs_length_cm")) sj["bangsLengthCm"] = v["bangs_length_cm"];
                        if (v.contains("bangs_width")) sj["bangsWidth"] = v["bangs_width"];
                        if (v.contains("tuck_behind_ears")) sj["tuckBehindEars"] = v["tuck_behind_ears"];
                        ctx.studio->spec = sj.get<fbh::StyleSpec>();
                        ctx.studio->requestRegenerate();
                        res["part"] = sj["part"];
                        res["flow"] = sj["flow"];
                        res["regenerating"] = true;
                    } else if (op == "hair.ties") {
                        if (!ctx.studio) { bad("UNAVAILABLE", "hair studio not active"); return; }
                        const std::string action = apply19::lc(v.value("action", std::string("set")));
                        if (action == "clear") {
                            ctx.studio->spec.ties.clear();
                        } else {
                            if (action == "set") ctx.studio->spec.ties.clear();
                            auto withFields = [&](fbh::TieSpec t, const nlohmann::json& tj) {
                                nlohmann::json base = t;
                                if (tj.contains("kind")) base["kind"] = tj["kind"];
                                if (tj.contains("region")) base["region"] = tj["region"];
                                if (tj.contains("azimuth_deg")) base["azimuthDeg"] = tj["azimuth_deg"];
                                if (tj.contains("elevation_deg")) base["elevationDeg"] = tj["elevation_deg"];
                                if (tj.contains("tail_length_cm")) base["tailLengthCm"] = tj["tail_length_cm"];
                                if (tj.contains("bun_radius_cm")) base["bunRadiusCm"] = tj["bun_radius_cm"];
                                if (tj.contains("bun_shape")) base["bunFan"] = tj["bun_shape"] == "fan";
                                if (tj.contains("braid_width_cm")) base["braidWidthCm"] = tj["braid_width_cm"];
                                return base.get<fbh::TieSpec>();
                            };
                            auto addTieObj = [&](const nlohmann::json& tj) { ctx.studio->spec.ties.push_back(withFields(fbh::TieSpec{}, tj)); };
                            if (action == "edit") {   // the ties that are there, all other settings kept
                                if (ctx.studio->spec.ties.empty()) { bad("NO_TIES", "the hair is not tied"); return; }
                                for (auto& t : ctx.studio->spec.ties) t = withFields(t, v);
                            } else if (v.contains("ties") && v["ties"].is_array()) {
                                for (const auto& tj : v["ties"]) addTieObj(tj);
                            } else {
                                addTieObj(v);
                            }
                        }
                        ctx.studio->requestRegenerate();
                        res["tie_count"] = ctx.studio->spec.ties.size();
                        res["regenerating"] = true;
                    } else if (op == "garment.new_blank") {
                        if (!ctx.garments) { bad("UNAVAILABLE", "garment engine not active"); return; }
                        nlohmann::json cmd = {{"op", "add_garment"}, {"style", "pattern"}, {"template", "blank"}};
                        if (v.contains("fabric") && v["fabric"].is_string()) cmd["fabric"] = v["fabric"];
                        nlohmann::json gr = ctx.garments->command(cmd);
                        if (!gr.value("ok", false)) { bad("COMMAND_FAILED", gr.value("error", std::string("failed to create blank pattern"))); return; }
                        res["garment"] = gr;
                    } else if (op == "footwear.set") {
                        if (!ctx.body) { bad("UNAVAILABLE", "body not active"); return; }
                        auto& we = ctx.body->wearables();
                        if (v.value("clear", false)) {
                            we.clearFootwear();
                        } else {
                            clo3d::FootwearDefinition fdef;
                            if (const std::string why = fb::readFootwear(v, fdef); !why.empty()) { bad("INVALID_PARAMS", why); return; }
                            std::string err;
                            if (!we.applyFootwearDefinition(fdef, &err)) { bad("FOOTWEAR_FAILED", err); return; }
                            if (!ctx.body->enabled) ctx.body->enabled = true;
                        }
                        ctx.body->markPoseDirty();
                        res["wearables"] = nlohmann::json::parse(we.statusJson());
                    } else if (op == "footwear.state" || op == "wearable.state") {
                        if (!ctx.body) { bad("UNAVAILABLE", "body not active"); return; }
                        res["wearables"] = nlohmann::json::parse(ctx.body->wearables().statusJson());
                    } else if (op == "wearable.add") {
                        if (!ctx.body) { bad("UNAVAILABLE", "body not active"); return; }
                        const auto ak = clo3d::accessoryKindFromKey(v.value("kind", std::string("spectacles")));
                        if (ak == clo3d::AccessoryKind::None) { bad("INVALID_PARAMS", "unknown wearable kind"); return; }
                        const auto side = clo3d::accessorySideFromKey(v.value("side", std::string("left")));
                        auto def = clo3d::AccessoryDefinition::make(ak, side);
                        std::string err;
                        if (ctx.body->wearables().addAccessory(def, &err) < 0) { bad("WEARABLE_FAILED", err); return; }
                        if (!ctx.body->enabled) ctx.body->enabled = true;
                        ctx.body->markPoseDirty();
                        res["wearables"] = nlohmann::json::parse(ctx.body->wearables().statusJson());
                    } else if (op == "wearable.remove") {
                        if (!ctx.body) { bad("UNAVAILABLE", "body not active"); return; }
                        ctx.body->wearables().removeAccessory(v.value("index", 0));
                        ctx.body->markPoseDirty();
                        res["wearables"] = nlohmann::json::parse(ctx.body->wearables().statusJson());
                    } else if (op == "wearable.clear") {
                        if (!ctx.body) { bad("UNAVAILABLE", "body not active"); return; }
                        ctx.body->wearables().clearAccessories();
                        ctx.body->markPoseDirty();
                        res["wearables"] = nlohmann::json::parse(ctx.body->wearables().statusJson());
                    } else if (op == "history.undo" || op == "history.redo") {
                        const uint64_t v0 = fb::studioHistoryVersion();
                        if (op == "history.undo") fb::studioHistoryUndo(ctx, act); else fb::studioHistoryRedo(ctx, act);
                        res["changed"] = fb::studioHistoryVersion() != v0;
                        res["path"] = "command"; res["version_before"] = v0; res["version_after"] = fb::studioHistoryVersion();
                        bridge.reply(pp.conn, pp.id, res);
                        bridgePending.erase(r);
                        return;
                    } else if (op == "timeline.save_clip") {
                        if (!act.saveTimelineClip) { bad("UNAVAILABLE", "clip saving unavailable"); return; }
                        act.saveTimelineClip();
                    } else if (op.rfind("groom.", 0) == 0) {
                        // manual (XGen-style) grooming: one implementation for the agent and the Groom panel (GroomOps.cpp)
                        fb::GroomOpContext gc;
                        gc.studio = ctx.studio;
                        gc.groomDir = (finalRoot / "cache" / "grooms").string();
                        gc.landmark = [&](int i, glm::vec3& out) {
                            if (!gMeshEd || !gMeshEd->hasLandmarks() || meshData.currentPositions.size() != gMeshEd->vertexCount()) return false;
                            out = gMeshEd->landmark(meshData.currentPositions, i);
                            return true;
                        };
                        gc.viewRay = [&](double ux, double uy, glm::vec3& ro, glm::vec3& rd) {
                            int vx0, vy0, vw0, vh0;
                            fb::computeCharacterCreatorViewport(ctx.fbWidth, ctx.fbHeight, ccUi, vx0, vy0, vw0, vh0);
                            const float aspect = float(vw0) / float(std::max(1, vh0));
                            fb::MeshEditor::viewRay(camera.projectionMatrix(aspect), camera.viewMatrix(), gResearch.headModel, ux * 2.0 - 1.0, 1.0 - uy * 2.0, ro, rd);
                            return true;
                        };
                        const fb::GroomOpResult gr = fb::groomApply(gc, op, v);
                        if (!gr.ok) { bad(gr.code, gr.message); return; }
                        for (const auto& [gk, gv] : gr.data.items()) res[gk] = gv;
                        if (op == "groom.state" || op == "groom.guide.list" || op == "groom.preview" || op == "groom.presets" || op == "groom.render" ||
                            op == "groom.expression.check" || op == "groom.inspect") {   // reads / view settings: no history entry
                            res["path"] = "read";
                            bridge.reply(pp.conn, pp.id, res);
                            bridgePending.erase(r);
                            return;
                        }
                    } else { bad("UNKNOWN_OP", "unknown op '" + op + "' (cmd.catalog ops)"); return; }
                    res["path"] = "command";
                    res["version_before"] = pp.version0;
                    fb::studioHistoryPush(ctx);
                    res["version_after"] = fb::studioHistoryVersion();
                    bridge.reply(pp.conn, pp.id, res);
                    bridgeTraceWrite({{"dir", "ok"}, {"req", r}, {"method", m}, {"path", "command"}, {"op", op}});
                    bridgePending.erase(r);
                });
            // ------------------------------------------------------------ explicit application commands
            // ------------------------------------------------------------ photo -> character pipeline (typed)
            } else if (m == "photo.status") {
                nlohmann::json rep;
                std::string metaP;
                {
                    std::lock_guard<std::mutex> plk(photoWorker.mtx);
                    rep = {{"busy", bool(photoWorker.running)}, {"completed", bool(photoWorker.finished)}, {"ok", bool(photoWorker.ok)},
                           {"error", photoWorker.errMsg}, {"profiles", photoWorker.profileMsg}, {"meta", photoWorker.metaPath},
                           {"head", gHeadObjPath},
                           {"inputs", {{"front", photoWorker.inFront}, {"left", photoWorker.inLeft}, {"right", photoWorker.inRight},
                                       {"source", photoWorker.source}}}};
                    if (photoWorker.finished && !photoWorker.running) metaP = photoWorker.metaPath;
                }
                // per-profile decisions as structured data (cc_profile_status_v1), when the finished build recorded them
                const nlohmann::json mj = metaP.empty() ? nlohmann::json() : readPhotoMeta(metaP);
                rep["profile_status"] = (mj.is_object() && mj.contains("profile_status")) ? mj["profile_status"] : nlohmann::json();
                ok(rep, "read");
            } else if (m == "photo.build") {
                // 1-4 local photos of one person -> FLAME head + photo skin + scan micro-detail (memory-capped steps).
                // Local files only; the photos never leave the machine.
                auto img = [&](const char* k) -> std::string {
                    const std::string v = a.value(k, std::string());
                    if (v.empty()) return v;
                    std::string ext = fs::path(v).extension().string();
                    for (auto& c : ext) c = char(std::tolower(c));
                    return (fs::is_regular_file(v) && (ext == ".jpg" || ext == ".jpeg" || ext == ".png")) ? v : std::string("!");
                };
                const std::string front = img("front"), left = img("left"), right = img("right"), back = img("back");
                const std::string gender = a.value("gender", std::string("auto"));
                const std::string lmk = a.value("landmarks_json", std::string());
                if (front.empty() || front == "!" || left == "!" || right == "!" || back == "!") { fail("INVALID_PARAMS", "front (required), left, right, back: existing .jpg/.png files"); return; }
                if (gender != "auto" && gender != "female" && gender != "male") { fail("INVALID_PARAMS", "gender must be auto|female|male"); return; }
                if (!lmk.empty() && !fs::is_regular_file(lmk)) { fail("INVALID_PARAMS", "landmarks_json not found"); return; }
                if (useLegacyUiGlobal || istate.hideUi) { fail("UI_UNAVAILABLE", "the studio UI is not active"); return; }
                { std::lock_guard<std::mutex> plk(photoWorker.mtx); if (photoWorker.running) { fail("BUSY", "a photo build is already running (poll photo.status)"); return; } }
                bridgeCtxQueue.push_back([&, r, front, left, right, back, gender, lmk](fb::CharacterCreatorContext&, fb::CharacterCreatorActions& act) {
                    if (bridgeReqDead(r)) return;
                    if (!act.launchPhotoTo3DWithLandmarks) { bridgeFailReq(r, "UI_UNAVAILABLE", "photo builder not available"); return; }
                    photoNextSource = "agent";   // the dialog lists this build's inputs as started by the assistant / bridge
                    if (ccUiForDump) std::snprintf(ccUiForDump->photoBackPath, sizeof(ccUiForDump->photoBackPath), "%s", back.c_str());
                    act.launchPhotoTo3DWithLandmarks(front, left, right, gender == "female" ? 1 : (gender == "male" ? 2 : 0), lmk);
                    auto& pp = bridgePending[r];
                    bridge.reply(pp.conn, pp.id, {{"started", true}, {"poll", "photo.status"}, {"path", "command"},
                                                  {"note", "about 2-4 min; the head is adopted automatically when done"}});
                    bridgeTraceWrite({{"dir", "ok"}, {"req", r}, {"method", "photo.build"}, {"path", "command"}});
                    bridgePending.erase(r);
                });
            } else if (m == "cmd.list_channels") {
                const std::string grp = a.value("group", std::string());
                nlohmann::json arr = nlohmann::json::array();
                for (const auto& c : fb::buildCharacterChannels(&exprParams, gBody && gBody->enabled ? gBody : nullptr))
                    if (grp.empty() || c.group == grp) arr.push_back({{"id", c.id}, {"label", c.label}, {"group", c.group}, {"min", c.lo}, {"max", c.hi}, {"value", c.get()}});
                ok({{"channels", arr}}, "read");
            } else if (m == "cmd.set_channel" || m == "cmd.timeline" || m == "cmd.camera" || m == "cmd.export_glb" || m == "studio.save_project" || m == "studio.load_project") {
                if (useLegacyUiGlobal || istate.hideUi) { fail("UI_UNAVAILABLE", "the studio UI is not active"); return; }
                auto params = a;
                bridgeCtxQueue.push_back([&, r, m, params](fb::CharacterCreatorContext& ctx, fb::CharacterCreatorActions& act) {
                    if (bridgeReqDead(r)) return;
                    auto& pp = bridgePending[r];
                    auto done = [&](nlohmann::json res) {
                        res["path"] = "command";
                        res["version_before"] = pp.version0;
                        fb::studioHistoryPush(ctx);
                        res["version_after"] = fb::studioHistoryVersion();
                        bridge.reply(pp.conn, pp.id, res);
                        bridgeTraceWrite({{"dir", "ok"}, {"req", r}, {"method", m}, {"path", "command"}});
                        bridgePending.erase(r);
                    };
                    auto chans = fb::buildCharacterChannels(ctx.expr, ctx.body && ctx.body->enabled ? ctx.body : nullptr);
                    auto findCh = [&](const std::string& id) -> fb::TimelineChannel* {
                        for (auto& c : chans) if (c.id == id) return &c;
                        return nullptr;
                    };
                    if (m == "cmd.set_channel") {
                        nlohmann::json applied = nlohmann::json::array();
                        nlohmann::json items = params.contains("values") ? params["values"] : nlohmann::json::array({{{"id", params.value("id", std::string())}, {"value", params.value("value", 0.0)}}});
                        for (const auto& it : items) {
                            fb::TimelineChannel* c = findCh(it.value("id", std::string()));
                            if (!c) { bridgeFailReq(r, "UNKNOWN_CHANNEL", "no channel '" + it.value("id", std::string()) + "' (cmd.list_channels)"); return; }
                            const float v = float(it.value("value", 0.0));
                            if (v < c->lo - 1e-4f || v > c->hi + 1e-4f) { bridgeFailReq(r, "OUT_OF_RANGE", c->id + " range is [" + std::to_string(c->lo) + ", " + std::to_string(c->hi) + "]"); return; }
                            const float before = c->get();
                            c->set(v);
                            applied.push_back({{"id", c->id}, {"before", before}, {"after", c->get()}});
                        }
                        ctx.dirtyGeometry = true;
                        if (act.bodyChanged && ctx.body) act.bodyChanged();
                        done({{"applied", applied}});
                    } else if (m == "cmd.timeline") {
                        fb::Timeline& tl = timeline;
                        const std::string op = params.value("op", std::string());
                        const float eps = 0.5f / std::max(1.0f, tl.fps);
                        auto interpOf = [&](const std::string& s) {
                            if (s == "linear") return fb::KeyInterp::Linear;
                            if (s == "constant" || s == "step") return fb::KeyInterp::Step;
                            if (s == "bezier") return fb::KeyInterp::Bezier;
                            if (s == "ease_in") return fb::KeyInterp::EaseIn;
                            if (s == "ease_out") return fb::KeyInterp::EaseOut;
                            if (s == "ease_in_out") return fb::KeyInterp::EaseInOut;
                            return fb::KeyInterp::Smooth;
                        };
                        const float t = params.contains("frame") ? float(params["frame"].get<double>()) / tl.fps : float(params.value("t", double(tl.time)));
                        if (op == "set_time") { tl.time = std::clamp(tl.snap(t), 0.0f, tl.duration); tl.apply(chans); ctx.dirtyGeometry = true; done({{"time", tl.time}}); }
                        else if (op == "play") { tl.playing = true; if (ctx.body && ctx.body->motion.active()) { ctx.body->motion.setClip(-1); ctx.body->motion.playing = false; } done({{"playing", true}}); }
                        else if (op == "pause") { tl.playing = false; done({{"playing", false}, {"time", tl.time}}); }
                        else if (op == "set_range") {
                            tl.duration = std::clamp(float(params.value("duration", double(tl.duration))), 0.25f, 600.0f);
                            tl.fps = std::clamp(float(params.value("fps", double(tl.fps))), 6.0f, 120.0f);
                            tl.loop = params.value("loop", tl.loop);
                            done({{"duration", tl.duration}, {"fps", tl.fps}, {"loop", tl.loop}});
                        } else if (op == "insert_key") {
                            fb::TimelineChannel* c = findCh(params.value("channel", std::string()));
                            if (!c) { bridgeFailReq(r, "UNKNOWN_CHANNEL", "no channel '" + params.value("channel", std::string()) + "'"); return; }
                            if (t < 0.0f || t > tl.duration + 1e-4f) { bridgeFailReq(r, "OUT_OF_RANGE", "time outside [0, duration]"); return; }
                            const float v = params.contains("value") ? float(params["value"].get<double>()) : c->get();
                            if (v < c->lo - 1e-4f || v > c->hi + 1e-4f) { bridgeFailReq(r, "OUT_OF_RANGE", c->id + " range is [" + std::to_string(c->lo) + ", " + std::to_string(c->hi) + "]"); return; }
                            fb::TimelineTrack& tr = tl.getOrAdd(c->id);
                            tr.setKey(tl.snap(t), v, interpOf(params.value("interp", std::string("smooth"))), eps);
                            tl.apply(chans);
                            ctx.dirtyGeometry = true;
                            done({{"channel", c->id}, {"t", tl.snap(t)}, {"value", v}, {"keys", tr.keys.size()}});
                        } else if (op == "delete_key" || op == "move_key" || op == "set_interp") {
                            fb::TimelineTrack* tr = tl.find(params.value("channel", std::string()));
                            const int k = tr ? tr->keyAt(t, eps) : -1;
                            if (k < 0) { bridgeFailReq(r, "KEY_NOT_FOUND", "no key on '" + params.value("channel", std::string()) + "' at t=" + std::to_string(t)); return; }
                            if (op == "delete_key") tr->keys.erase(tr->keys.begin() + k);
                            else if (op == "set_interp") tr->keys[size_t(k)].interp = interpOf(params.value("interp", std::string("smooth")));
                            else {
                                const float nt = params.contains("new_frame") ? float(params["new_frame"].get<double>()) / tl.fps : float(params.value("new_t", double(t)));
                                tr->keys[size_t(k)].t = std::clamp(tl.snap(nt), 0.0f, tl.duration);
                                if (params.contains("new_value")) tr->keys[size_t(k)].v = float(params["new_value"].get<double>());
                                tr->sortKeys();
                            }
                            tl.apply(chans);
                            ctx.dirtyGeometry = true;
                            done({{"channel", tr->id}, {"keys", tr->keys.size()}});
                        } else if (op == "evaluate") {
                            nlohmann::json out = nlohmann::json::object();
                            for (const auto& id : params.value("channels", nlohmann::json::array())) {
                                float v = 0.0f;
                                out[id.get<std::string>()] = tl.evaluateChannel(id.get<std::string>(), t, v) ? nlohmann::json(v) : nlohmann::json();
                            }
                            bridge.reply(pp.conn, pp.id, {{"path", "read"}, {"t", t}, {"values", out}});
                            bridgePending.erase(r);
                        } else if (op == "push_down") {   // NLA: store the action as a clip and place it as a strip
                            const int si = tl.pushDownAction(params.value("name", std::string("Clip ") + std::to_string(tl.clips.size() + 1)));
                            if (si < 0) { bridgeFailReq(r, "NOTHING_TO_PUSH", "the action has no keys"); return; }
                            done({{"strip", si}, {"clip", tl.strips[size_t(si)].clip}, {"clips", tl.clips.size()}});
                        } else if (op == "add_strip" || op == "set_strip" || op == "remove_strip") {
                            const int si = op == "add_strip" ? tl.addStrip(params.value("clip", -1), float(params.value("start", 0.0)), params.value("layer", 0))
                                                             : params.value("strip", -1);
                            if (si < 0 || si >= int(tl.strips.size())) { bridgeFailReq(r, "NOT_FOUND", "no such strip/clip"); return; }
                            if (op == "remove_strip") { tl.removeStrip(si); tl.apply(chans); ctx.dirtyGeometry = true; done({{"strips", tl.strips.size()}}); return; }
                            fb::NlaStrip& s = tl.strips[size_t(si)];
                            s.start = std::max(0.0f, float(params.value("start", double(s.start))));
                            s.speed = std::clamp(float(params.value("speed", double(s.speed))), 0.05f, 20.0f);
                            s.repeats = std::clamp(params.value("repeats", s.repeats), 1, 100);
                            s.influence = std::clamp(float(params.value("influence", double(s.influence))), 0.0f, 1.0f);
                            s.blendIn = std::max(0.0f, float(params.value("blend_in", double(s.blendIn))));
                            s.blendOut = std::max(0.0f, float(params.value("blend_out", double(s.blendOut))));
                            if (params.contains("blend")) s.blend = params["blend"].get<std::string>() == "add" ? 1 : 0;
                            if (params.contains("layer")) s.layer = std::max(0, params["layer"].get<int>());
                            s.muted = params.value("muted", s.muted);
                            if (params.contains("clip_in") || params.contains("clip_out")) {
                                const float len = tl.clips[size_t(s.clip)].length;
                                const float a = float(params.value("clip_in", double(s.clipIn))), b = float(params.value("clip_out", double(s.clipOut)));
                                if (a < 0.0f || a >= len || (b >= 0.0f && (b <= a || b > len + 1e-3f))) { bridgeFailReq(r, "OUT_OF_RANGE", "clip_in / clip_out must lie in [0, " + std::to_string(len) + "], in before out"); return; }
                                s.clipIn = a; s.clipOut = b;
                            }
                            tl.duration = std::max(tl.duration, s.end(tl.clips));
                            tl.apply(chans);
                            ctx.dirtyGeometry = true;
                            done({{"strip", si}, {"start", s.start}, {"end", s.end(tl.clips)}, {"speed", s.speed}, {"repeats", s.repeats}});
                        } else if (op == "list_motions") {
                            nlohmann::json mo = nlohmann::json::array(), ex = nlohmann::json::array();
                            for (const auto& it : fb::motionLibrary(ctx.body)) (it.face ? ex : mo).push_back({{"name", it.name}, {"category", it.category}, {"duration", it.duration}});
                            bridge.reply(pp.conn, pp.id, {{"path", "read"}, {"motions", mo}, {"expressions", ex}});
                            bridgePending.erase(r);
                        } else if (op == "add_motion" || op == "add_expression" || op == "from_live") {
                            // the library function behind the Animation panel's tiles; a taken place moves the strip behind its neighbour
                            int si = -1;
                            const float sec = float(std::clamp(params.value("seconds", 0.0), 0.0, 120.0));
                            if (op == "from_live") {
                                if (!fb::liveMotionActive(ctx.body)) { bridgeFailReq(r, "NOTHING_PLAYING", "no live motion or motion graph is active"); return; }
                                si = fb::liveToTimeline(tl, *ctx.body, sec, std::max(0.0f, t));
                            } else {
                                if (ctx.body && op == "add_motion") { ctx.body->useMotionGraph = false; ctx.body->motion.setClip(-1); ctx.body->motion.playing = false; ctx.body->enabled = true; }
                                const std::string name = params.value("name", std::string());
                                bool known = false;
                                for (const auto& it : fb::motionLibrary(ctx.body)) known |= it.face == (op == "add_expression") && apply19::lc(it.name).find(apply19::lc(name)) != std::string::npos;
                                if (name.empty() || !known) { bridgeFailReq(r, "UNKNOWN_MOTION", "'" + name + "' is not in the library (cmd.timeline op=list_motions)"); return; }
                                si = fb::addLibraryStrip(tl, ctx.body, name, std::max(0.0f, t), params.value("layer", -1), float(std::clamp(params.value("crossfade", 0.35), 0.0, 5.0)), sec);
                            }
                            if (si < 0) { bridgeFailReq(r, "FAILED", "the motion could not be placed"); return; }
                            tl.nlaEnabled = true;
                            tl.apply(chans);
                            ctx.dirtyGeometry = true;
                            const fb::NlaStrip& s = tl.strips[size_t(si)];
                            done({{"strip", si}, {"name", s.name}, {"layer", s.layer}, {"start", s.start}, {"end", s.end(tl.clips)}, {"crossfade", tl.fadeIn(size_t(si))}, {"duration", tl.duration}});
                        } else if (op == "split_strip" || op == "duplicate_strip" || op == "unpack_strip") {
                            const int si = params.value("strip", -1);
                            if (si < 0 || si >= int(tl.strips.size())) { bridgeFailReq(r, "NOT_FOUND", "no such strip"); return; }
                            const int n = op == "split_strip" ? tl.splitStrip(si, t) : op == "duplicate_strip" ? tl.duplicateStrip(si) : (tl.unpackStrip(si) ? 0 : -1);
                            if (n < 0) { bridgeFailReq(r, "OUT_OF_RANGE", "the time is not inside the strip"); return; }
                            tl.apply(chans);
                            ctx.dirtyGeometry = true;
                            if (op == "unpack_strip") done({{"tracks", tl.tracks.size()}, {"strips", tl.strips.size()}});
                            else done({{"strip", n}, {"start", tl.strips[size_t(n)].start}, {"end", tl.strips[size_t(n)].end(tl.clips)}, {"strips", tl.strips.size()}});
                        } else if (op == "clear") {
                            tl.tracks.clear(); tl.strips.clear(); tl.clips.clear();
                            tl.playing = false; tl.time = tl.rangeStart = 0.0f; tl.rangeEnd = -1.0f;
                            tl.apply(chans);
                            ctx.dirtyGeometry = true;
                            done({{"strips", 0}, {"tracks", 0}});
                        } else { bridgeFailReq(r, "INVALID_PARAMS", "op must be set_time|play|pause|set_range|insert_key|delete_key|move_key|set_interp|evaluate|push_down|add_strip|set_strip|remove_strip|"
                                                                    "list_motions|add_motion|add_expression|from_live|split_strip|duplicate_strip|unpack_strip|clear"); }
                    } else if (m == "cmd.camera") {
                        const std::string view = params.value("view", std::string());
                        static const std::map<std::string, int> kViews = {{"full", 0}, {"upper", 1}, {"back", 2}, {"face", 3}, {"three_quarter", 4}};
                        if (!view.empty()) {
                            if (!kViews.count(view) || !act.setBodyCamera) { bridgeFailReq(r, "INVALID_PARAMS", "view must be full|upper|back|face|three_quarter (body on)"); return; }
                            act.setBodyCamera(kViews.at(view));
                        }
                        glm::vec3 camTgt = camera.target();
                        if (params.contains("target") && params["target"].is_array() && params["target"].size() >= 3) {
                            camTgt = glm::vec3(params["target"][0].get<float>(), params["target"][1].get<float>(), params["target"][2].get<float>());
                        } else if (params.value("focus", std::string()) == "feet" && gBody) {
                            camTgt = 0.5f * (gBody->jointWorld(7) + gBody->jointWorld(8)) + glm::vec3(0.0f, -0.02f, 0.03f);
                        }
                        if (params.contains("yaw") || params.contains("pitch") || params.contains("dist") || params.contains("target") || params.contains("focus")) {
                            camera.setOrbitExact(float(params.value("yaw", double(camera.yawDeg()))), float(params.value("pitch", double(camera.pitchDeg()))),
                                                 float(params.value("dist", double(camera.distance()))), camTgt,
                                                 float(params.value("fov", 34.0)));
                        } else if (params.contains("fov")) {
                            camera.setFovDeg(float(params["fov"].get<double>()));
                        }
                        const glm::vec3 ct = camera.target();
                        bridge.reply(pp.conn, pp.id, {{"path", "command"}, {"camera", {{"yaw", camera.yawDeg()}, {"pitch", camera.pitchDeg()}, {"dist", camera.distance()},
                                                                                       {"target", {ct.x, ct.y, ct.z}}, {"fov", camera.fovDeg()}}}});
                        bridgePending.erase(r);
                    } else if (m == "cmd.export_glb") {
                        const int mode = params.value("mode", 0);
                        if (!act.exportGlb) { bridgeFailReq(r, "UNAVAILABLE", "export unavailable"); return; }
                        if (mode == 1 && !params.value("acknowledge_research_licence", false)) {
                            bridgeFailReq(r, "LICENCE_GATE", "mode 1 contains FLAME/SMPL research-only geometry: pass acknowledge_research_licence after user approval");
                            return;
                        }
                        act.exportGlb(mode);
                        const std::string status = gFBH ? gFBH->status : std::string(ccUi.toastText);
                        if (status.rfind("Exported ", 0) != 0) { bridgeFailReq(r, "EXPORT_FAILED", status); return; }
                        const std::string file = status.substr(9);
                        std::error_code ec;
                        bridge.reply(pp.conn, pp.id, {{"path", "command"}, {"mode", mode}, {"file", file}, {"bytes", fs::file_size(file, ec)},
                                                      {"licence", mode == 0 ? "garments/accessories only (no FLAME/SMPL geometry)" : "research-only: FLAME 2020 + SMPL non-commercial"}});
                        bridgePending.erase(r);
                    } else if (m == "studio.save_project" || m == "studio.load_project") {
                        std::string dir = params.value("dir", std::string(ccUi.bundleDir));
                        if (!pathAllowed(dir)) { bridgeFailReq(r, "PATH_NOT_ALLOWED", "'" + dir + "' is outside the approved project roots"); return; }
                        if (m == "studio.load_project" && !fs::exists(fs::path(dir) / "character.json") && !fs::exists(dir)) { bridgeFailReq(r, "NOT_FOUND", "no project at " + dir); return; }
                        std::snprintf(ccUi.bundleDir, sizeof(ccUi.bundleDir), "%s", dir.c_str());
                        if (m == "studio.save_project") { if (act.saveBundle) act.saveBundle(); }
                        else if (act.loadBundle) act.loadBundle();
                        nlohmann::json files = nlohmann::json::array();
                        std::error_code ec;
                        for (auto& e : fs::directory_iterator(dir, ec)) if (e.is_regular_file()) files.push_back(e.path().filename().string());
                        done({{"dir", dir}, {"files", files}, {"status", ccUi.toastText}});
                    }
                });
            // ------------------------------------------------------------ AI assistant panel link
            } else if (m == "assistant.attach") {
                auto& as = fb::assistantState();
                as.agentConnected = true;
                as.agentConn = rq.conn;
                as.lastSeen = fb::AutomationBridge::now();
                as.provider = a.value("provider", std::string("unknown"));
                as.model = a.value("model", std::string());
                as.models.clear();
                for (const auto& mm : a.value("models", nlohmann::json::array())) as.models.push_back(mm.get<std::string>());
                as.providerStatus = a.value("status", std::string("connected"));
                ok({{"attached", true}}, "read");
            } else if (m == "assistant.poll") {
                auto& as = fb::assistantState();
                as.lastSeen = fb::AutomationBridge::now();
                as.agentConnected = true;
                as.agentConn = rq.conn;
                nlohmann::json ev = nlohmann::json::array();
                while (!as.outbox.empty()) { ev.push_back(as.outbox.front()); as.outbox.pop_front(); }
                ok({{"events", ev}}, "read");
            } else if (m == "assistant.post") {
                auto& as = fb::assistantState();
                as.lastSeen = fb::AutomationBridge::now();
                const std::string kind = a.value("kind", std::string("message"));
                if (kind == "message") as.addMessage(a.value("role", std::string("assistant")), a.value("text", std::string()), a.value("image", std::string()), a.value("tag", std::string()));
                else if (kind == "plan") {
                    as.plan.clear();
                    for (const auto& s : a.value("steps", nlohmann::json::array())) as.plan.push_back({s.get<std::string>(), "pending"});
                    as.activeStep = -1;
                } else if (kind == "step") {
                    const int i = a.value("index", -1);
                    if (i >= 0 && i < int(as.plan.size())) { as.plan[size_t(i)].status = a.value("status", std::string("active")); if (as.plan[size_t(i)].status == "active") as.activeStep = i; }
                } else if (kind == "status") {
                    as.status = a.value("status", as.status);
                    as.taskId = a.value("task_id", as.taskId);
                    if (a.contains("provider_status")) as.providerStatus = a["provider_status"].get<std::string>();
                    if (a.contains("model")) as.model = a["model"].get<std::string>();
                    if (a.contains("usage")) as.usage = a["usage"];
                } else if (kind == "approval") {
                    fb::AssistantApproval ap;
                    ap.id = a.value("id", std::string());
                    ap.title = a.value("title", std::string());
                    ap.detail = a.value("detail", std::string());
                    ap.tool = a.value("tool", std::string());
                    ap.risk = a.value("risk", std::string("destructive"));
                    ap.impact = a.value("impact", std::string());
                    if (a.contains("suggestions") && a["suggestions"].is_array())
                        for (auto& sv : a["suggestions"]) if (sv.is_string()) ap.suggestions.push_back(sv.get<std::string>());
                    as.approvals.push_back(std::move(ap));
                    as.status = "waiting_approval";
                } else if (kind == "question") {
                    fb::AssistantQuestion q;
                    q.id = a.value("id", std::string());
                    q.question = a.value("question", std::string());
                    q.context = a.value("context", std::string());
                    if (a.contains("options") && a["options"].is_array())
                        for (auto& ov : a["options"]) if (ov.is_string()) q.options.push_back(ov.get<std::string>());
                    as.questions.push_back(std::move(q));
                    as.status = "waiting_input";
                } else if (kind == "suggestions") {
                    as.suggestions.clear();
                    if (a.contains("items") && a["items"].is_array())
                        for (auto& iv : a["items"]) if (iv.is_string()) as.suggestions.push_back(iv.get<std::string>());
                } else if (kind == "context") {
                    if (!as.contextInfo.is_object()) as.contextInfo = nlohmann::json::object();
                    for (auto& [k, v] : a.items()) if (k != "kind") as.contextInfo[k] = v;
                } else if (kind == "result") {
                    as.results.push_back(a.value("path", std::string()));
                    as.resultLabels.push_back(a.value("label", std::string()));
                    if (as.results.size() > 16) { as.results.erase(as.results.begin()); as.resultLabels.erase(as.resultLabels.begin()); }
                } else if (kind == "action_state") {   // current tool + progress
                    as.currentAction = a.value("text", std::string());
                    as.actionsDone = a.value("done", as.actionsDone);
                } else if (kind == "task") {           // finished task summary (history)
                    fb::AssistantTask t;
                    t.id = a.value("id", std::string()); t.request = a.value("request", std::string()); t.status = a.value("status", std::string());
                    t.tokens = a.value("tokens", 0.0); t.costUsd = a.value("cost_usd", 0.0); t.seconds = a.value("seconds", 0.0);
                    t.toolCalls = a.value("tool_calls", 0); t.failedCalls = a.value("failed_calls", 0);
                    as.tasks.push_back(t);
                    if (as.tasks.size() > 50) as.tasks.erase(as.tasks.begin());
                    as.currentAction.clear();
                } else { fail("INVALID_PARAMS", "kind must be message|plan|step|status|approval|question|suggestions|context|result|action_state|task"); return; }
                ok({{"posted", kind}}, "read");
            } else {
                fail("METHOD_NOT_FOUND", "unknown method '" + m + "'");
            }
        } catch (const std::exception& e) {
            fail("INVALID_PARAMS", std::string("bad parameters: ") + e.what());
        }
    };

    // per frame, after replayStep(): take new requests, retry deferred lookups, check waits and timeouts
    auto bridgePump = [&]() {
        if (!bridgeOn) return;
        ++bridgeFrame;
        bridgeFrameMs.push_back(dtSec * 1000.0);
        if (bridgeFrameMs.size() > 12000) bridgeFrameMs.pop_front();   // ~40 s at 300 fps: enough frames for a stable 1 % low
        for (int c : bridge.takeClosed()) {
            if (c == bridgeSessionConn) { bridgeSessionConn = 0; bridgeSessionClient.clear(); bridgeLockInput = false; }
            auto& as = fb::assistantState();
            if (c == as.agentConn) { as.agentConnected = false; as.providerStatus = "Agent disconnected"; as.status = "idle"; }
            for (auto& [k, v] : bridgePending) if (v.conn == c) v.dead = true;
        }
        fb::BridgeRequest rq;
        int n = 0;
        while (n++ < 32 && bridge.pop(rq)) {
            if (!kReadOnly.count(rq.method)) stillTouched = true;   // may change what the scene hash does not see
            bridgeDispatch(rq);
        }
        for (size_t i = 0; i < bridgeDeferred.size();) {
            const int st = bridgeReqDead(bridgeDeferred[i].req) ? -1 : bridgeDeferred[i].attempt();
            if (st != 0) bridgeDeferred.erase(bridgeDeferred.begin() + long(i)); else ++i;
        }
        for (size_t i = 0; i < bridgeWaiters.size();) {
            auto& w = bridgeWaiters[i];
            if (bridgeReqDead(w.req)) { bridgeWaiters.erase(bridgeWaiters.begin() + long(i)); continue; }
            nlohmann::json res;
            if ((bridgeFrame % w.every) == 0 && w.test(res)) {
                auto& pp = bridgePending[w.req];
                res["path"] = "read";
                res["frames"] = bridgeFrame - pp.frame0;
                res["ms"] = (fb::AutomationBridge::now() - pp.t0) * 1000.0;
                bridge.reply(pp.conn, pp.id, res);
                bridgePending.erase(w.req);
                bridgeWaiters.erase(bridgeWaiters.begin() + long(i));
                continue;
            }
            if (!res.is_null()) bridgePending[w.req].result["last"] = res;
            ++i;
        }
        const double t = fb::AutomationBridge::now();
        std::vector<int> late;
        for (auto& [k, v] : bridgePending) if (!v.dead && t > v.deadline) late.push_back(k);
        for (int k : late) bridgeFailReq(k, "TIMEOUT", "no completion before timeout_ms");
        for (auto it = bridgePending.begin(); it != bridgePending.end();) { if (it->second.dead) it = bridgePending.erase(it); else ++it; }
        if (replayPc >= replay.size() && !replay.empty() && cfg.uiReplayPath.empty()) { replay.clear(); replayPc = 0; }
        auto& as = fb::assistantState();
        if (as.agentConnected && t - as.lastSeen > 6.0) { as.agentConnected = false; as.providerStatus = "Agent not responding"; }
    };
    // inside the studio UI block, before drawCharacterCreatorUI: explicit commands with the live context/actions
    auto bridgeCtxPump = [&](fb::CharacterCreatorContext& ctx, fb::CharacterCreatorActions& act) {
        if (bridgeCtxQueue.empty()) return;
        auto q = std::move(bridgeCtxQueue);
        bridgeCtxQueue.clear();
        for (auto& fnc : q) fnc(ctx, act);
    };
    // after the UI is rendered, before swap: screenshots of exactly what the user sees
    // ---- Phase 19 asynchronous capture pipeline -------------------------------------------------------------------------
    // Measured on the target (Intel HD 2000, Mesa): any glReadPixels of a frame costs ~74-88 ms of CPU inside the driver,
    // whether into client memory or a pixel-pack buffer, RGBA or BGRA, immediately or 4 frames after a signalled fence.
    // Phase 18 paid that on the render thread (plus PNG encoding). Now:
    //   render thread : one queued GPU blit of the requested region from the (MSAA) back buffer into a slot renderbuffer,
    //                   plus a fence (~0.3 ms). Nothing waits for the GPU.
    //   capture worker: owns a second, invisible GL context SHARED with the editor's (renderbuffers and fences are shared
    //                   objects; framebuffer objects are not, so it makes its own). It waits on the fence in its own
    //                   context, reads the renderbuffer, frees the slot, flips/encodes the PNG and replies.
    // A slot is touched by exactly one thread at a time (render thread: free -> issued; worker: issued -> free).
    struct CapSlot {
        GLuint rb = 0; int rbW = 0, rbH = 0;                 // shared object (created by the render thread)
        GLuint fboMain = 0;                                  // render-thread FBO wrapping rb (blit target)
        GLsync fence = nullptr;
        std::atomic<bool> busy{false};
        int w = 0, h = 0, rx = 0, ry = 0, rw = 0, rh = 0, req = 0, issueFrame = 0;
        BridgeCapture cap; nlohmann::json meta;
    };
    struct CapJob { int slot; int conn; nlohmann::json id; std::string method; fs::path file; nlohmann::json meta; double t0; int maxW; };
    static CapSlot capSlots[3];
    static std::mutex capMu;
    static std::condition_variable capCv;
    static std::deque<CapJob> capJobs;
    static bool capStop = false;
    static std::thread capWorker;
    static GLFWwindow* capCtxWindow = nullptr;   // invisible window = the worker's shared context
    if (bridgeOn && !capWorker.joinable()) {
        glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
        capCtxWindow = glfwCreateWindow(16, 16, "fb-capture", nullptr, window);   // created on the main thread (GLFW rule)
        glfwDefaultWindowHints();
        glfwMakeContextCurrent(window);
        if (!capCtxWindow) std::cerr << "[bridge] capture: no shared context; captures will fail\n";
        capWorker = std::thread([&bridge, &bridgeTrace]() {
            cc::platform::lowerCurrentThreadPriority();   // background work below the render thread
            if (capCtxWindow) glfwMakeContextCurrent(capCtxWindow);
            std::unordered_map<GLuint, GLuint> fboOf;   // worker-context FBOs wrapping the shared renderbuffers
            for (;;) {
                CapJob j;
                {
                    std::unique_lock<std::mutex> lk(capMu);
                    capCv.wait(lk, [] { return capStop || !capJobs.empty(); });
                    if (capJobs.empty()) break;   // stop requested and drained
                    j = std::move(capJobs.front());
                    capJobs.pop_front();
                }
                CapSlot& s = capSlots[j.slot];
                std::vector<unsigned char> bgra(size_t(s.rw) * s.rh * 4);
                bool ok = capCtxWindow != nullptr;
                if (ok) {
                    // the render thread flushed after creating the fence; wait for the blit inside this context
                    const GLenum ws = glClientWaitSync(s.fence, GL_SYNC_FLUSH_COMMANDS_BIT, 5000000000ull);
                    ok = ws == GL_ALREADY_SIGNALED || ws == GL_CONDITION_SATISFIED;
                    glDeleteSync(s.fence);
                    s.fence = nullptr;
                }
                if (ok) {
                    GLuint& fb = fboOf[s.rb];
                    if (!fb) { glGenFramebuffers(1, &fb); }
                    glBindFramebuffer(GL_READ_FRAMEBUFFER, fb);
                    glFramebufferRenderbuffer(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, s.rb);
                    glReadBuffer(GL_COLOR_ATTACHMENT0);
                    glPixelStorei(GL_PACK_ALIGNMENT, 1);
                    glReadPixels(0, 0, s.rw, s.rh, GL_BGRA, GL_UNSIGNED_BYTE, bgra.data());
                    glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
                    ok = glGetError() == GL_NO_ERROR;
                }
                const int rw = s.rw, rh = s.rh;
                s.busy = false;   // the render thread may reuse the slot from here on
                int step = 1;
                if (j.maxW > 0) while (rw / step > j.maxW) ++step;
                const int ow = rw / step, oh = rh / step;
                std::vector<unsigned char> out(size_t(ow) * oh * 3);
                for (int y = 0; y < oh; ++y)   // GL rows are bottom-up
                    for (int x = 0; x < ow; ++x) {
                        const unsigned char* q = &bgra[(size_t(rh - 1 - y * step) * rw + size_t(x * step)) * 4];
                        unsigned char* d = &out[(size_t(y) * ow + x) * 3];
                        d[0] = q[2]; d[1] = q[1]; d[2] = q[0];
                    }
                ok = ok && stbi_write_png(j.file.string().c_str(), ow, oh, 3, out.data(), ow * 3) != 0;
                nlohmann::json res = j.meta;
                res["path"] = "read";
                res["file"] = j.file.string();
                res["width"] = ow; res["height"] = oh;
                res["latency_ms"] = std::round((fb::AutomationBridge::now() - j.t0) * 10000.0) / 10.0;
                if (ok) bridge.reply(j.conn, j.id, res);
                else bridge.fail(j.conn, j.id, "CAPTURE_FAILED", "readback or PNG write failed for " + j.file.string());
                std::lock_guard<std::mutex> lk(bridgeTraceMu);
                if (bridgeTrace.is_open()) bridgeTrace << nlohmann::json{{"dir", ok ? "ok" : "fail"}, {"method", j.method}, {"file", j.file.string()},
                                                                         {"latency_ms", res["latency_ms"]}}.dump() << "\n" << std::flush;
            }
            for (auto& kv : fboOf) glDeleteFramebuffers(1, &kv.second);
            glfwMakeContextCurrent(nullptr);
        });
    }
    auto bridgeCaptureShutdown = [&]() {   // before the editor's context dies: drain the worker, then free GL objects
        if (capWorker.joinable()) {
            { std::lock_guard<std::mutex> lk(capMu); capStop = true; }
            capCv.notify_all();
            capWorker.join();
        }
        if (capCtxWindow) { glfwDestroyWindow(capCtxWindow); capCtxWindow = nullptr; }
        glfwMakeContextCurrent(window);
        for (auto& s : capSlots) {
            if (s.fence) { glDeleteSync(s.fence); s.fence = nullptr; }
            if (s.fboMain) { glDeleteFramebuffers(1, &s.fboMain); s.fboMain = 0; }
            if (s.rb) { glDeleteRenderbuffers(1, &s.rb); s.rb = 0; }
        }
    };
    auto bridgeFramePost = [&]() {
        if (!bridgeOn) return;
        const double tIssue0 = fb::AutomationBridge::now();
        int w = 0, h = 0; glfwGetFramebufferSize(window, &w, &h);
        bool issued = false;
        for (size_t qi = 0; qi < bridgeCaptures.size();) {
            BridgeCapture cap = bridgeCaptures[qi];
            if (bridgeReqDead(cap.req)) { bridgeCaptures.erase(bridgeCaptures.begin() + long(qi)); continue; }
            int si = -1;
            for (int k = 0; k < 3; ++k) if (!capSlots[k].busy) { si = k; break; }
            if (si < 0) break;   // all slots with the worker: stays queued (backpressure)
            CapSlot& s = capSlots[si];
            int rx = 0, ry = 0, rw = w, rh = h;   // top-left origin
            if (cap.region == "viewport") { rx = lastVpX; rw = lastVpW; rh = lastVpH; ry = h - (lastVpY + lastVpH); }
            rx = std::clamp(rx, 0, w - 1); ry = std::clamp(ry, 0, h - 1);
            rw = std::clamp(rw, 1, w - rx); rh = std::clamp(rh, 1, h - ry);
            if (!s.rb) { glGenRenderbuffers(1, &s.rb); glGenFramebuffers(1, &s.fboMain); }
            GLint prevRead = 0, prevDraw = 0;
            glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &prevRead);
            glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &prevDraw);
            if (s.rbW != rw || s.rbH != rh) {   // resize-safe (the slot is idle here)
                glBindRenderbuffer(GL_RENDERBUFFER, s.rb);
                glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, rw, rh);
                glBindRenderbuffer(GL_RENDERBUFFER, 0);
                s.rbW = rw; s.rbH = rh;
            }
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, s.fboMain);
            glFramebufferRenderbuffer(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, s.rb);
            glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
            glReadBuffer(GL_BACK);
            const int gy = h - (ry + rh);
            glBlitFramebuffer(rx, gy, rx + rw, gy + rh, 0, 0, rw, rh, GL_COLOR_BUFFER_BIT, GL_NEAREST);
            glBindFramebuffer(GL_READ_FRAMEBUFFER, GLuint(prevRead));
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, GLuint(prevDraw));
            glReadBuffer(GL_BACK);
            s.fence = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
            glFlush();   // the fence must reach the GPU before another context waits on it
            s.w = w; s.h = h; s.rx = rx; s.ry = ry; s.rw = rw; s.rh = rh; s.req = cap.req; s.cap = cap; s.issueFrame = bridgeFrame;
            s.busy = true;
            auto& pp = bridgePending[cap.req];
            char nm[160];
            std::snprintf(nm, sizeof(nm), "%04d_%s.png", ++bridgeCaptureSeq, cap.name.c_str());
            CapJob j{si, pp.conn, pp.id, pp.method, bridgeOutDir / "captures" / nm, nlohmann::json(), pp.t0, cap.maxW};
            j.meta = {{"capture_id", "cap-" + std::to_string(bridgeCaptureSeq)}, {"region", cap.region}, {"rect", {rx, ry, rw, rh}}, {"frame", bridgeFrame},
                      {"version", fb::studioHistoryVersion()}, {"timeline_time", timeline.time},
                      {"camera", {{"yaw", camera.yawDeg()}, {"pitch", camera.pitchDeg()}, {"dist", camera.distance()}}},
                      {"hair", gFBH ? gFBH->spec.name : std::string()}, {"hair_busy", gFBH ? gFBH->busy() : false}};
            bridgeTraceWrite({{"dir", "handoff"}, {"req", cap.req}, {"method", pp.method}, {"file", j.file.string()}});
            bridgePending.erase(cap.req);   // the worker answers it
            { std::lock_guard<std::mutex> lk(capMu); capJobs.push_back(std::move(j)); }
            capCv.notify_one();
            bridgeCaptures.erase(bridgeCaptures.begin() + long(qi));
            issued = true;
        }
        if (issued) { const double d = (fb::AutomationBridge::now() - tIssue0) * 1000.0; capIssueMsMax = std::max(capIssueMsMax, d); capIssueMsSum += d; ++capIssueN; }
    };
