// Phase 20 modular interactive loop & preview subsystem (split out from main.cpp)
        noseParams.alarFlareMm = 1.4f;
        controller.applyPreset(fb::ExpressionPreset::OpenSmile, exprParams);
        exprParams.eyeYawDeg = 6.0f;
        evaluateAndUpload(dms, ums);
        fb::ExportReport expRep = fb::ExportManager::exportCurrentAssembly(
            meshData, noseParams, exprParams,
            (fs::path(cfg.captureSuiteDir) / "exported_sample").string(),
            "phase_n17_exported_sample", true);

        bench["mean_deform_ms"] = sumDeformMs / jobs.size();
        bench["mean_upload_ms"] = sumUploadMs / jobs.size();
        bench["mean_draw_ms"] = sumDrawMs / jobs.size();
        bench["interactive_60frame_avg_ms"] = avgFullFrameMs;
        bench["interactive_fps_estimate"] = (avgFullFrameMs > 0.0) ? (1000.0 / avgFullFrameMs) : 0.0;
        bench["full_quality_60frame_avg_ms"] = avgFullFrameMs;
        bench["full_quality_fps_estimate"] = (avgFullFrameMs > 0.0) ? (1000.0 / avgFullFrameMs) : 0.0;
        bench["preview_lod_60frame_avg_ms"] = avgPrevFrameMs;
        bench["preview_lod_fps_estimate"] = (avgPrevFrameMs > 0.0) ? (1000.0 / avgPrevFrameMs) : 0.0;
        bench["preview_hair_strands"] = hairRenderer.previewStrandCount();
        bench["preview_hair_segments"] = hairRenderer.previewSegmentCount();
        bench["gpu_head_eye_ms"] = gpuHeadMs;
        bench["gpu_hair_full_ms"] = gpuHairFullMs;
        bench["gpu_hair_preview_ms"] = gpuHairPreviewMs;
        bench["gl_errors"] = glErrors;
        bench["export_verified"] = expRep.reloadVerified;
        bench["export_max_reload_error_mm"] = expRep.reloadMaxVertexErrorMm;
        bench["export_time_ms"] = expRep.exportTimeMs;

        std::ofstream bfs(fs::path(cfg.captureSuiteDir) / "native_benchmark.json");
        bfs << bench.dump(2) << "\n";

        std::cout << "Capture suite complete in " << cfg.captureSuiteDir
                  << " | fullAvgMs=" << avgFullFrameMs << " (" << (1000.0 / avgFullFrameMs) << " FPS)"
                  << " | previewAvgMs=" << avgPrevFrameMs << " (" << (1000.0 / avgPrevFrameMs) << " FPS)"
                  << " | gpuHeadMs=" << gpuHeadMs << " gpuHairFullMs=" << gpuHairFullMs
                  << " gpuHairPrevMs=" << gpuHairPreviewMs
                  << " | glErrors=" << glErrors << "\n";

        ImGui_ImplOpenGL3_Shutdown();
        ImGui_ImplGlfw_Shutdown();
        ImGui::DestroyContext();
        glfwDestroyWindow(window);
        glfwTerminate();
        return (glErrors == 0 && expRep.reloadVerified) ? 0 : 4;
    }

    // Interactive Desktop GUI Loop
    bool dirtyGeometry = true;
    double lastDeformMs = 0.0, lastUploadMs = 0.0, lastDrawMs = 0.0;
    double smoothFps = 0.0;
#include "fbh_scripted_modes.inl"
    auto prevTime = std::chrono::high_resolution_clock::now();
    fb::ExportReport lastExport;
    int frameCount = 0;

    // ---- UI replay: scripted input through the installed GLFW callbacks (the path real input takes) ----
    struct ReplayCmd { std::string op; std::vector<std::string> a; int req = 0; };   // req = bridge request tag
#include "bridge_state.inl"

    std::vector<ReplayCmd> replay;
    size_t replayPc = 0;
    int replayWait = 0;
    int replayFindRetries = 0;
    std::string replaySnap;
    std::vector<std::pair<double, double>> replayDrag;
    nlohmann::json replayLog = nlohmann::json::array();
    if (!cfg.uiReplayPath.empty()) {
        std::ifstream rf(cfg.uiReplayPath);
        std::string line;
        while (std::getline(rf, line)) {
            std::istringstream ls(line);
            ReplayCmd c;
            if (!(ls >> c.op) || c.op[0] == '#') continue;
            std::string t;
            while (ls >> t) c.a.push_back(t);
            replay.push_back(c);
        }
        fb::uiProbeEnable(true);   // label-addressed widgets for the GUI tests
    }
    // full character state for GUI test assertions (replay op "dump <name>")
    fb::CharacterCreatorUIState* ccUiForDump = nullptr;   // set once the studio UI state exists (declared below)
    fb::GazeTarget gazeTarget;    // eyes on the viewer (ccUi.lookAtViewer)
    nlohmann::json pendingMarkers;   // pins and added markers of a project that was just loaded
    fb::StillView stillView;      // the refined picture shown while nothing moves
    bool stillTouched = false;    // a command arrived this frame
    auto buildState = [&]() {
        using SC = std::chrono::steady_clock;
        const auto tBs0 = SC::now();
        double tBody = 0, tTl = 0;
        nlohmann::json st;
        if (gBody) { std::string bj; gBody->toJson(bj); st["body"] = nlohmann::json::parse(bj); st["height_cm"] = gBody->measured()[fb::kMeasHeight];
                     st["motion_t"] = gBody->motion.t; st["pose_hash_e16"] = {gBody->pose.e[16].x, gBody->pose.e[16].y, gBody->pose.e[16].z};
                     st["hand_l"] = {gBody->jointWorld(20).x, gBody->jointWorld(20).y, gBody->jointWorld(20).z};
                     st["hand_r"] = {gBody->jointWorld(21).x, gBody->jointWorld(21).y, gBody->jointWorld(21).z};   // Phase 20
                     st["pelvis"] = {gBody->jointWorld(0).x, gBody->jointWorld(0).y, gBody->jointWorld(0).z};
                     // Phase 16 cloth replay: per visible garment, an FNV-1a hash of the displayed vertex positions (bitwise
                     // determinism) and the lowest vertex height (floor/hem sanity)
                     nlohmann::json cl = nlohmann::json::array();
                     for (const auto& g : gBody->garments()) {
                         if (!g.visible || g.pos.empty()) continue;
                         uint64_t hsh = 1469598103934665603ull;
                         float minY = 1e9f;
                         for (const auto& p : g.pos) {
                             const unsigned char* b = reinterpret_cast<const unsigned char*>(&p);
                             for (size_t k = 0; k < sizeof(p); ++k) { hsh ^= b[k]; hsh *= 1099511628211ull; }
                             minY = std::min(minY, p.y);
                         }
                         cl.push_back({{"name", g.name}, {"dynamic", g.dynamic}, {"verts", g.pos.size()}, {"hash", std::to_string(hsh)}, {"min_y", minY}});
                     }
                     st["cloth"] = cl; }
        if (gGarmentEngine) {   // garment engine state (wait_for_condition pointer /garments/state)
            nlohmann::json gst = gGarmentEngine->status();
            nlohmann::json worn = nlohmann::json::array();
            if (gBody)
                for (const auto& g : gBody->garments())
                    if (!g.engineInstance.empty())
                        worn.push_back({{"instance", g.engineInstance}, {"name", g.name}, {"kind", g.engineKind}, {"layer", g.layer},
                                        {"verts", g.pos.size()}, {"color", {g.color.r, g.color.g, g.color.b}}});
            gst["displayed"] = worn;
            gst["strain_map"] = gBody ? gBody->showStrainMap : false;
            st["garments"] = gst;
        }
        tBody = std::chrono::duration<double, std::milli>(SC::now() - tBs0).count();
        const auto tTl0 = SC::now();
        st["timeline"] = nlohmann::json::parse(timeline.toJson());
        tTl = std::chrono::duration<double, std::milli>(SC::now() - tTl0).count();
        st["timeline_time"] = timeline.time;
        st["timeline_playing"] = timeline.playing;
        if (ccUiForDump) {
            const auto& u = *ccUiForDump;
            st["ui"] = {{"left_w", u.leftWUser}, {"right_w", u.rightWUser}, {"anim_h", u.animHUser}, {"workspace", u.workspace},
                        {"show_left", u.showLeftDock}, {"show_right", u.showRightDock}, {"ui_scale", cfg.uiScale},
                        {"show_ai", u.showAIPanel}, {"ai_w", u.aiWUser}, {"tool", u.tool}, {"anim_editor", u.animEditor}, {"auto_key", u.autoKey},
                        {"selected_joint", u.selJoint}, {"gizmo_local", u.gizmoLocal}, {"viewport", {lastVpX, lastVpY, lastVpW, lastVpH}}};
            int ww = 0, wh = 0;
            glfwGetFramebufferSize(window, &ww, &wh);
            st["ui"]["fb"] = nlohmann::json::array({ww, wh});
        }
        nlohmann::json fx = nlohmann::json::array();
        for (float v : exprParams.facs) fx.push_back(v);
        st["expr"] = {{"preset", int(exprParams.preset)}, {"photoFlameWeight", exprParams.photoFlameWeight},
                      {"smile", exprParams.smileWeight}, {"openSmile", exprParams.openSmileWeight}, {"browRaise", exprParams.browRaise},
                      {"browAsym", exprParams.browAsym}, {"blink", exprParams.eyelidBlink}, {"blinkL", exprParams.eyelidBlinkL},
                      {"blinkR", exprParams.eyelidBlinkR}, {"jaw", exprParams.jawAngleDeg},
                      {"eyeYaw", exprParams.eyeYawDeg}, {"eyePitch", exprParams.eyePitchDeg}, {"speech", exprParams.speechWeight},
                      {"purse", exprParams.lipPurseWeight}, {"facs", fx}};
        {   // every face control by name (FaceRig.hpp)
            nlohmann::json fc = nlohmann::json::object();
            for (int i = 0; i < int(fb::faceControls().size()); ++i) fc[fb::faceControls()[size_t(i)].id] = fb::faceControlGet(exprParams, i);
            st["face_controls"] = fc;
        }
        const auto& sc = exprParams.sculpt;
        st["sculpt"] = {{"headWidthMm", sc.headWidthMm}, {"jawWidthMm", sc.jawWidthMm}, {"chinProjectionMm", sc.chinProjectionMm},
                        {"cheekFullnessMm", sc.cheekFullnessMm}, {"eyeSizePct", sc.eyeSizePct}, {"mouthWidthMm", sc.mouthWidthMm}};
        {   // features: every editable facial-feature parameter by its command name, from the ONE shared table
            // (include/FeatureFields.hpp) behind the Feature Editor's sliders and handles, face.morph and face.brow. The
            // values are the live fields (sculpt / nose / brow params), so they round-trip through the project bundle,
            // which stores those structs. "sculpt" above is the older 6-field subset, kept for existing clients.
            nlohmann::json fe = nlohmann::json::object();
            for (const auto& f : fb::featureFields())
                if (const float* fp = fb::featurePtr(exprParams.sculpt, noseParams, f.name)) fe[f.name] = *fp;
            for (const auto& bf : fb::browFields()) fe[bf.name] = gResearch.browParams.*(bf.ptr);
            st["features"] = fe;
        }
        {   // facial hair
            const auto& bp = gResearch.beardParams;
            nlohmann::json bj = {{"enabled", bp.enabled}, {"preset", fb::FBBeardRenderer::presetName(bp.preset)},
                                 {"hairs", gResearch.beardRenderer ? gResearch.beardRenderer->hairCount() : 0}};
            for (const auto& f : fb::beardFields()) bj[f.name] = bp.*(f.ptr);
            bj["painted_cells"] = bp.paint ? bp.paint->toArray().size() / 5 : size_t(0);
            st["beard"] = bj;
        }
        const auto& sg = gResearch.skinGrade;
        st["skin"] = {{"melaninShift", sg.melaninShift}, {"brightness", sg.brightness}, {"roughnessScale", sg.roughnessScale},
                      {"hemoglobinWarmth", sg.hemoglobinWarmth}, {"atlasPreset", sg.skinAtlasPreset},
                      {"atlasOverride", gResearch.skinAtlasOverride}};
        if (gFBH) {
            nlohmann::json hs = gFBH->spec;
            hs["photoHair"] = gFBH->spec.photoHair.empty() ? "" : "measured";   // ~40 kB of map text nobody reads here
            st["hair"] = {{"spec", hs}, {"physics", gFBH->physicsOn}, {"wind", gFBH->simParams.windSpeed}, {"dynamics", fb::hairphys::toJson(*gFBH)}, {"quality", gFBH->quality()},
                          {"busy", gFBH->busy()}, {"strands", gFBH->groom().stats.strands}, {"specular", gFBH->renderer().specularScale}, {"subject", gFBH->subject() ? gFBH->subject()->id : "?"},
                          {"visible", istate.showHair},
                          {"groom", gFBH->manualMode() ? fb::groomState(*gFBH) : nlohmann::json{{"manual", false}}}};
        }
        st["light"] = {{"preset", light.presetIdx}, {"key", light.keyIntensity}, {"keyAz", light.keyAzimuthDeg}};
        st["history"] = {{"depth", fb::studioHistoryDepth()}, {"cursor", fb::studioHistoryCursor()}};
        if (ccUiForDump) st["look_at_viewer"] = ccUiForDump->lookAtViewer;
        if (ccUiForDump) st["still_view"] = {{"on", ccUiForDump->stillView}, {"refined", stillView.refined()}, {"refines", stillView.refines()}, {"last_refine_ms", stillView.lastRefineMs}};
        st["camera"] = {{"yaw", camera.yawDeg()}, {"pitch", camera.pitchDeg()}, {"dist", camera.distance()},
                        {"target", {camera.target().x, camera.target().y, camera.target().z}}};
        st["version"] = fb::studioHistoryVersion();
        st["_build_ms"] = {{"body", tBody}, {"timeline", tTl}, {"total", std::chrono::duration<double, std::milli>(SC::now() - tBs0).count()}};
        if (gBody) st["root_offset"] = {gBody->pose.rootOffset.x, gBody->pose.rootOffset.y, gBody->pose.rootOffset.z};
        {   // AI panel state (no credentials ever live in this process)
            const auto& as = fb::assistantState();
            nlohmann::json pl = nlohmann::json::array();
            for (const auto& s : as.plan) pl.push_back({{"text", s.text}, {"status", s.status}});
            nlohmann::json ap = nlohmann::json::array();
            for (const auto& a : as.approvals) ap.push_back({{"id", a.id}, {"title", a.title}, {"state", a.state}});
            st["assistant"] = {{"connected", as.agentConnected}, {"provider", as.provider}, {"model", as.model}, {"status", as.status},
                               {"messages", as.messages.size()}, {"last", as.messages.empty() ? std::string() : as.messages.back().text},
                               {"last_role", as.messages.empty() ? std::string() : as.messages.back().role}, {"plan", pl}, {"approvals", ap},
                               {"results", as.results}};
        }
        // photo build (Photo Workspace "Build head"): busy until the whole build, including the real ears, is adopted
        {
            std::lock_guard<std::mutex> plk(photoWorker.mtx);
            st["photo"] = {{"busy", photoWorker.running || photoWorker.completed}, {"head", gHeadObjPath},
                           {"head_vertices", meshData.restPositions.size()},
                           {"last_inputs", {{"front", photoWorker.inFront}, {"left", photoWorker.inLeft},
                                            {"right", photoWorker.inRight}, {"source", photoWorker.source}}}};
        }
        if (ccUiForDump) {   // what the photo dialog shows and where it drew it (clipping / overlap checks in tests)
            const auto& u = *ccUiForDump;
            const auto& l = u.photoDialogLayout;
            auto r4 = [](const float* r) { return nlohmann::json::array({r[0], r[1], r[2], r[3]}); };
            st["photo"]["status"] = {{"headline", u.photoStatusMsg}, {"detail", u.photoStatusDetail}, {"full", u.photoStatusFull},
                                     {"error", u.photoStatusError}};
            st["photo"]["fields"] = {{"front", u.photoFrontPath}, {"left", u.photoLeftPath}, {"right", u.photoRightPath}, {"back", u.photoBackPath}};
            st["photo"]["dialog"] = {{"open", u.showPhotoModal}, {"drawn", l.drawn}, {"window", r4(l.win)}, {"headline", r4(l.headline)},
                                     {"detail", r4(l.detail)}, {"generate", r4(l.generate)}, {"window_scroll_max_y", l.winScrollMaxY},
                                     {"detail_scroll_max_y", l.detailScrollMaxY}, {"detail_content_h", l.detailContentH},
                                     {"detail_lines", l.detailLines}};
        }
        st["previews"] = {{"pending", gPreviewStatus.pending}, {"hair_pending", gPreviewStatus.hairPending},
                          {"rendered", gPreviewStatus.rendered}, {"disk_hits", gPreviewStatus.diskHits},
                          {"gpu_bytes", gPreviewStatus.gpuBytes}, {"hair_batch", gPreviewStatus.hairBatch},
                          {"dir", gPreviewStatus.dir}};
        return st;
    };
    auto dumpState = [&](const std::string& name) {
        nlohmann::json st = buildState();
        fs::path dir = fs::path(cfg.uiReplayPath).parent_path() / "replay_out";
        fs::create_directories(dir);
        std::ofstream(dir / (name + ".json")) << st.dump(1);
    };
    double replayX = 640.0, replayY = 360.0;
    std::string replayTyping;                 // chars still to type into the focused field
    double replayWheel = 0.0;                 // wheel notches to send once the pointer has arrived
    GLFWcharfun replayTypeChf = nullptr;
    // during a replay the real OS input is shut out. The installed callbacks are captured once and replaced by
    // no-ops, and the replay drives the captured ones. (The test windows open on the live desktop: real mouse and keyboard
    // events reached them and made GUI runs flaky, e.g. a camera orbit between two snapshots with no camera step.)
    static GLFWcursorposfun cpos = nullptr;
    static GLFWmousebuttonfun mbtn = nullptr;
    static GLFWscrollfun scr = nullptr;
    static GLFWkeyfun keyf = nullptr;
    static GLFWcharfun chfOrig = nullptr;
    static GLFWcursorenterfun cent = nullptr;
    static bool replayInputCaptured = false;
    auto replayStep = [&]() {
        // with the automation bridge the captured callbacks pass real input through whenever automation is not
        // driving the window (gAutoExclusive); an --ui-replay script keeps the Phase 16 behaviour (real input shut out).
        const bool uiOpsPending = replayPc < replay.size() || !replayDrag.empty() || !replayTyping.empty() || replayWheel != 0.0 || replayReleasePending;
        gAutoExclusive = !cfg.uiReplayPath.empty() || uiOpsPending || bridgeLockInput;
        ImGui_ImplGlfw_InjectedMods = gAutoExclusive ? replayMods : -1;
        if (replay.empty() && !bridgeOn) return;
        if (!replayInputCaptured) {
            replayInputCaptured = true;
            cpos = glfwSetCursorPosCallback(window, [](GLFWwindow* w, double x, double y) { if (!gAutoExclusive && cpos) cpos(w, x, y); });
            mbtn = glfwSetMouseButtonCallback(window, [](GLFWwindow* w, int b, int a, int m) { if (!gAutoExclusive && mbtn) mbtn(w, b, a, m); });
            scr = glfwSetScrollCallback(window, [](GLFWwindow* w, double x, double y) { if (!gAutoExclusive && scr) scr(w, x, y); });
            keyf = glfwSetKeyCallback(window, [](GLFWwindow* w, int k, int s, int a, int m) { if (!gAutoExclusive && keyf) keyf(w, k, s, a, m); });
            chfOrig = glfwSetCharCallback(window, [](GLFWwindow* w, unsigned int c) { if (!gAutoExclusive && chfOrig) chfOrig(w, c); });
            cent = glfwSetCursorEnterCallback(window, [](GLFWwindow* w, int e) { if (!gAutoExclusive && cent) cent(w, e); });
        }
        if (!gAutoExclusive) return;
        // the replayed pointer is "inside" the window: otherwise ImGui's backend polls the real OS cursor whenever
        // the window has focus and overrides the injected position
        if (cent) cent(window, GLFW_TRUE);
        auto moveTo = [&](double x, double y) { replayX = x; replayY = y; if (cpos) cpos(window, x, y); };
        // the button is released one frame AFTER the last pointer move. Releasing in the same frame made ImGui
        // process the final move and the release together, so the last drag step was lost (1-step drags did nothing).
        if (replayReleasePending) { replayReleasePending = false; if (mbtn) mbtn(window, GLFW_MOUSE_BUTTON_LEFT, GLFW_RELEASE, replayMods); replayWait = 1; return; }
        if (!replayDrag.empty()) { moveTo(replayDrag.front().first, replayDrag.front().second); replayDrag.erase(replayDrag.begin());
                                   if (replayDrag.empty()) replayReleasePending = true; return; }
        if (replayWheel != 0.0) { if (scr) scr(window, 0.0, replayWheel); replayWheel = 0.0; replayWait = 2; return; }
        if (!replayTyping.empty() && replayWait <= 0) {   // type one character per frame, then Enter
            if (replayTypeChf) replayTypeChf(window, (unsigned int)(unsigned char)replayTyping.front());
            replayTyping.erase(replayTyping.begin());
            if (replayTyping.empty() && keyf && replayTypingEnter) { keyf(window, GLFW_KEY_ENTER, 0, GLFW_PRESS, 0); keyf(window, GLFW_KEY_ENTER, 0, GLFW_RELEASE, 0); }
            if (replayTyping.empty()) replayTypingEnter = true;
            return;
        }
        if (replayWait > 0) { --replayWait; return; }
        while (replayPc < replay.size()) {
            const auto c = replay[replayPc++];   // copy (ops below insert into `replay`)
            if (c.req && bridgeReqDead(c.req)) continue;   // cancelled / failed / timed out bridge request
            if (c.req == 0) replayLog.push_back({{"frame", replayLog.size()}, {"op", c.op}, {"args", c.a}});
            auto f = [&](size_t i) { return i < c.a.size() ? std::atof(c.a[i].c_str()) : 0.0; };
            if (c.op == "move") moveTo(f(0), f(1));
            else if (c.op == "click") { moveTo(f(0), f(1)); replayWait = 1;
                                        replay.insert(replay.begin() + long(replayPc), ReplayCmd{"press", {}, c.req});
                                        replay.insert(replay.begin() + long(replayPc) + 1, ReplayCmd{"release", {}, c.req}); return; }
            else if (c.op == "release") { if (mbtn) mbtn(window, GLFW_MOUSE_BUTTON_LEFT, GLFW_RELEASE, replayMods); }
            // ---- Phase 18 bridge ops ----
            else if (c.op == "__ack") { bridgeAck(c.req); continue; }
            // modifier keys are sent as real key events (press/release of LEFT_CONTROL etc.): ImGui only refreshes its
            // Ctrl/Shift/Alt state inside key/mouse callbacks, so without an explicit release it kept Ctrl "held" after
            // Ctrl+A and InputText dropped every typed character (Phase 18 finding)
            else if (c.op == "mods") {
                const int prev = replayMods;
                replayMods = int(f(0)); ImGui_ImplGlfw_InjectedMods = replayMods;
                static const int kModKeys[3][2] = {{GLFW_MOD_CONTROL, GLFW_KEY_LEFT_CONTROL}, {GLFW_MOD_SHIFT, GLFW_KEY_LEFT_SHIFT}, {GLFW_MOD_ALT, GLFW_KEY_LEFT_ALT}};
                for (const auto& mk : kModKeys)
                    if (keyf && (prev & mk[0]) != (replayMods & mk[0])) keyf(window, mk[1], 0, (replayMods & mk[0]) ? GLFW_PRESS : GLFW_RELEASE, replayMods);
                replayWait = 1;
                return;
            }
            else if (c.op == "keyev") {   // keyev <glfw key> <mods>: modifiers down, key press + release, modifiers up
                const int k = int(f(0)), m = int(f(1));
                static const int kModKeys2[3][2] = {{GLFW_MOD_CONTROL, GLFW_KEY_LEFT_CONTROL}, {GLFW_MOD_SHIFT, GLFW_KEY_LEFT_SHIFT}, {GLFW_MOD_ALT, GLFW_KEY_LEFT_ALT}};
                replayMods = m; ImGui_ImplGlfw_InjectedMods = m;
                for (const auto& mk : kModKeys2) if (keyf && (m & mk[0])) keyf(window, mk[1], 0, GLFW_PRESS, m);
                if (keyf) { keyf(window, k, 0, GLFW_PRESS, m); keyf(window, k, 0, GLFW_RELEASE, m); }
                replay.insert(replay.begin() + long(replayPc), ReplayCmd{"mods", {"0"}, c.req});
                replayWait = 1;
                return;
            }
            else if (c.op == "chars") {   // type text (any characters, spaces included) into the focused widget
                replayTyping = c.a.empty() ? std::string() : c.a[0];
                replayTypeChf = chfOrig;
                replayTypingEnter = c.a.size() > 1 && c.a[1] == "enter";
                replayWait = 0;
                return;
            }
            else if (c.op == "moveto") { moveTo(f(0), f(1)); replayWait = 1; return; }
            // the press happens one frame after the pointer arrives (hover first, like a person). Pressing in the
            // same frame as the move skipped ImGui's hover pass, which allow-overlap widgets (canvases) require.
            else if (c.op == "press") {
                // a bridge click must land on its target. The pointer arrived a frame ago, so ImGui's hover state
                // tells whether another window covers the control (a submitted control can still be occluded, e.g. by a
                // floating window). Custom handles (joints, keys, gizmos) have no ImGui item hover and are not checked.
                if (c.req && !bridgeReqDead(c.req) && bridgePending.count(c.req) && bridgePending[c.req].targetId) {
                    fb::UiControl uc;
                    ImGuiContext* g = ImGui::GetCurrentContext();
                    if (g && fb::uiProbeById(bridgePending[c.req].targetId, uc)) {
                        const std::string over = g->HoveredWindow ? std::string(g->HoveredWindow->RootWindow->Name) : std::string();
                        // ImGui items: the item itself must be hovered. Drawn handles: the window under the pointer must be the
                        // handle's own panel (dock editors), or none at all for viewport handles (joints, gizmos).
                        const bool handle = uc.role == "handle";
                        const bool covered = handle ? (!over.empty() && over.find(uc.panel) == std::string::npos) : (!uc.hovered && uc.role != "custom");
                        if (covered) {
                            bridgeFailReq(c.req, "CONTROL_OCCLUDED", "'" + uc.label + "' is covered by window '" + (over.empty() ? "?" : over) + "' at the click point");
                            continue;
                        }
                    }
                }
                if (mbtn) mbtn(window, GLFW_MOUSE_BUTTON_LEFT, GLFW_PRESS, replayMods);
                replayWait = 1;
                return;
            }
            else if (c.op == "rpress") { if (mbtn) { mbtn(window, GLFW_MOUSE_BUTTON_RIGHT, GLFW_PRESS, replayMods); mbtn(window, GLFW_MOUSE_BUTTON_RIGHT, GLFW_RELEASE, replayMods); } replayWait = 1; return; }
            else if (c.op == "dragto") {   // dragto <x> <y> <steps>: pointer path from the current position, release at the end
                const int n = std::max(1, int(f(2)));
                const double sx = replayX, sy = replayY;
                for (int k = 1; k <= n; ++k) replayDrag.push_back({sx + (f(0) - sx) * k / n, sy + (f(1) - sy) * k / n});
                return;
            }
            else if (c.op == "wheelat") { moveTo(f(0), f(1)); replayWheel = f(2); replayWait = 1; return; }
            else if (c.op == "drag") { moveTo(f(0), f(1));
                                       replay.insert(replay.begin() + long(replayPc), ReplayCmd{"press", {}, c.req});
                                       replay.insert(replay.begin() + long(replayPc) + 1, ReplayCmd{"dragto", {c.a.size() > 2 ? c.a[2] : "0", c.a.size() > 3 ? c.a[3] : "0", c.a.size() > 4 ? c.a[4] : "1"}, c.req});
                                       replayWait = 1; return; }
            else if (c.op == "wheel") { if (scr) scr(window, 0.0, f(0)); }
            else if (c.op == "key") { int k = c.a.empty() ? 0 : (c.a[0] == "ESC" ? GLFW_KEY_ESCAPE : int(c.a[0][0]));
                                      if (keyf) { keyf(window, k, 0, GLFW_PRESS, 0); keyf(window, k, 0, GLFW_RELEASE, 0); } }
            else if (c.op == "wait") { replayWait = int(f(0)); return; }
            else if (c.op == "snap") { replaySnap = c.a.empty() ? "snap" : c.a[0]; return; }
            else if (c.op == "quit") { glfwSetWindowShouldClose(window, GLFW_TRUE); return; }
            // ---- Phase 16 label-addressed ops (labels may contain spaces; optional trailing "@n" picks the n-th match) ----
            else if (c.op == "clickui" || c.op == "rclickui" || c.op == "setui" || c.op == "dragui" || c.op == "typeui" || c.op == "dblclickui" || c.op == "wheelui"
                     || c.op == "hoverui" || c.op == "setvalui") {
                // syntax: clickui <label words...> | setui <frac> <label...> | dragui <dx> <dy> <steps> <label...> | typeui <text> <label...>
                //         wheelui <notches> <label...> (scroll the panel under that widget, like a mouse wheel)
                size_t first = (c.op == "setui" || c.op == "typeui" || c.op == "wheelui" || c.op == "setvalui") ? 1 : (c.op == "dragui" ? 3 : 0);
                std::string label;
                int nth = 0;
                for (size_t i = first; i < c.a.size(); ++i) {
                    if (i + 1 == c.a.size() && c.a[i].size() > 1 && c.a[i][0] == '@') { nth = std::atoi(c.a[i].c_str() + 1); break; }
                    label += (label.empty() ? "" : " ") + c.a[i];
                }
                float x0, y0, x1, y1;
                bool found = false, disabled = false;
                if (label.rfind("#id:", 0) == 0) {   // stable control id from the bridge
                    fb::UiControl uc;
                    if (fb::uiProbeById(uint32_t(std::stoul(label.substr(4), nullptr, 16)), uc) && uc.visible && uc.x1 > uc.x0 && uc.y1 > uc.y0) {
                        found = true; disabled = !uc.enabled; x0 = uc.x0; y0 = uc.y0; x1 = uc.x1; y1 = uc.y1;
                    }
                } else found = fb::uiProbeFind(label, nth, x0, y0, x1, y1);
                if (!found) {
                    // like ImGui Test Engine's item lookup: yield frames (up to 30) while the layout settles before failing
                    if (replayFindRetries < 30) { ++replayFindRetries; --replayPc; if (c.req == 0) replayLog.erase(replayLog.size() - 1); replayWait = 1; return; }
                    replayFindRetries = 0;
                    if (c.req) { bridgeFailReq(c.req, "CONTROL_NOT_VISIBLE", "control '" + label + "' is not visible/clickable (scrolled out, hidden or gone)"); continue; }
                    replayLog.push_back({{"error", "widget not found"}, {"op", c.op}, {"label", label}});
                    std::cerr << "[replay] widget not found: '" << label << "'\n";
                    continue;
                }
                if (disabled && c.req && c.op != "hoverui") { replayFindRetries = 0; bridgeFailReq(c.req, "CONTROL_DISABLED", "control '" + label + "' is disabled"); continue; }
                if (replayFindRetries > 0) replayLog.push_back({{"found_after_frames", replayFindRetries}, {"label", label}});
                replayFindRetries = 0;
                const double cx = 0.5 * (x0 + x1), cy = 0.5 * (y0 + y1);
                if (c.req) bridgeNoteTarget(c.req, label, x0, y0, x1, y1);
                if (c.op == "hoverui") { moveTo(cx, cy); replayWait = 2; return; }
                if (c.op == "setvalui") {   // Ctrl+click turns an ImGui slider/drag into a text field (all text selected), then type
                    moveTo(cx, cy);
                    replayMods = GLFW_MOD_CONTROL; ImGui_ImplGlfw_InjectedMods = replayMods;
                    if (keyf) keyf(window, GLFW_KEY_LEFT_CONTROL, 0, GLFW_PRESS, replayMods);
                    replay.insert(replay.begin() + long(replayPc), ReplayCmd{"press", {}, c.req});
                    replay.insert(replay.begin() + long(replayPc) + 1, ReplayCmd{"release", {}, c.req});
                    replay.insert(replay.begin() + long(replayPc) + 2, ReplayCmd{"mods", {"0"}, c.req});
                    replay.insert(replay.begin() + long(replayPc) + 3, ReplayCmd{"chars", {c.a.empty() ? std::string("0") : c.a[0], "enter"}, c.req});
                    replay.insert(replay.begin() + long(replayPc) + 4, ReplayCmd{"wait", {"2"}, c.req});
                    replayWait = 1;
                    return;
                }
                if (c.op == "wheelui") { moveTo(cx, cy); replayWheel = f(0); replayWait = 1; return; }
                if (c.op == "clickui" || c.op == "dblclickui") {
                    moveTo(cx, cy);
                    replayWait = 1;
                    replay.insert(replay.begin() + long(replayPc), ReplayCmd{"press", {}, c.req});
                    replay.insert(replay.begin() + long(replayPc) + 1, ReplayCmd{"release", {}, c.req});
                    if (c.op == "dblclickui") {
                        replay.insert(replay.begin() + long(replayPc) + 2, ReplayCmd{"press", {}, c.req});
                        replay.insert(replay.begin() + long(replayPc) + 3, ReplayCmd{"release", {}, c.req});
                    }
                    return;
                }
                if (c.op == "rclickui") {
                    moveTo(cx, cy);
                    replay.insert(replay.begin() + long(replayPc), ReplayCmd{"rpress", {}, c.req});
                    replayWait = 1;
                    return;
                }
                if (c.op == "setui") {   // click a slider at a fraction of its width (AlwaysClamp sliders jump to the click)
                    const double fx = std::clamp(f(0), 0.0, 1.0);
                    const double px = x0 + 6.0 + (x1 - x0 - 12.0) * fx;
                    moveTo(px, cy);
                    replayWait = 1;
                    replay.insert(replay.begin() + long(replayPc), ReplayCmd{"press", {}, c.req});
                    replay.insert(replay.begin() + long(replayPc) + 1, ReplayCmd{"wait", {"1"}, c.req});
                    replay.insert(replay.begin() + long(replayPc) + 2, ReplayCmd{"release", {}, c.req});
                    return;
                }
                if (c.op == "dragui") {
                    moveTo(cx, cy);
                    replay.insert(replay.begin() + long(replayPc), ReplayCmd{"press", {}, c.req});
                    replay.insert(replay.begin() + long(replayPc) + 1, ReplayCmd{"dragto", {std::to_string(cx + f(0)), std::to_string(cy + f(1)), std::to_string(std::max(1, int(f(2))))}, c.req});
                    replayWait = 1;
                    return;
                }
                if (c.op == "typeui") {   // double-click into the field (ImGui sliders enter text mode on ctrl/dbl-click), type, Enter
                    moveTo(cx, cy);
                    replay.insert(replay.begin() + long(replayPc), ReplayCmd{"press", {}, c.req});
                    replay.insert(replay.begin() + long(replayPc) + 1, ReplayCmd{"release", {}, c.req});
                    replay.insert(replay.begin() + long(replayPc) + 2, ReplayCmd{"chars", {c.a.empty() ? std::string() : c.a[0], "enter"}, c.req});
                    replayWait = 1;
                    return;
                }
            }
            else if (c.op == "dump") { dumpState(c.a.empty() ? "state" : c.a[0]); }
            else if (c.op == "listui") {
                auto labels = fb::uiProbeVisibleLabels();
                std::sort(labels.begin(), labels.end());
                replayLog.push_back({{"listui", labels}});
            }
            else if (c.op == "resize") { glfwSetWindowSize(window, int(f(0)), int(f(1))); replayWait = 4; return; }
        }
    };
    auto replaySnapshot = [&]() {
        if (replaySnap.empty()) return;
        int w = 0, h = 0; glfwGetFramebufferSize(window, &w, &h);
        std::vector<unsigned char> px(size_t(w) * h * 4), flipped(px.size());
        glReadBuffer(GL_BACK); glPixelStorei(GL_PACK_ALIGNMENT, 1);
        glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
        for (int y = 0; y < h; ++y) std::memcpy(&flipped[size_t(y) * w * 4], &px[size_t(h - 1 - y) * w * 4], size_t(w) * 4);
        for (size_t i = 3; i < flipped.size(); i += 4) flipped[i] = 255;
        fs::path dir = fs::path(cfg.uiReplayPath).parent_path() / "replay_out";
        fs::create_directories(dir);
        stbi_write_png((dir / (replaySnap + ".png")).string().c_str(), w, h, 4, flipped.data(), w * 4);
        nlohmann::json st = {{"snap", replaySnap}, {"fps", smoothFps},
                             {"camera", {{"yaw", camera.yawDeg()}, {"pitch", camera.pitchDeg()}, {"dist", camera.distance()}}},
                             {"imgui_want_mouse", ImGui::GetIO().WantCaptureMouse}};
        if (gFBH) st["hair"] = {{"status", gFBH->status}, {"style", gFBH->spec.name}, {"quality", gFBH->quality()},
                                {"drawn", gFBH->renderer().lastStats.drawnStrands}, {"total", gFBH->groom().stats.strands},
                                {"physics", gFBH->physicsOn}, {"wind", gFBH->simParams.windSpeed},
                                {"subject", gFBH->subject() ? gFBH->subject()->id : "?"}};
        replayLog.push_back(st);
        std::ofstream(dir / "replay_log.json") << replayLog.dump(2);
        replaySnap.clear();
    };

    fb::CharacterCreatorUIState ccUi;
    ccUiForDump = &ccUi;
    fb::SkinBuilderState skinBuilder;
    skinBuilder.layers = fb::defaultSkinLayers();
    fb::EyeBuilderState eyeBuilder;
    fb::PartAssetLibrary partLibrary;
    partLibrary.setRootDir(cc::assets::resolve("custom_parts").string());
    auto bakeProceduralSkinNow = [&]() {
        skinBuilder.dirty = false;
        std::vector<uint8_t> rgba;
        fb::bakeProceduralSkinRGBA8(skinBuilder, 512, 512, rgba);
        auto& slot = textures["__skingen_custom__"];
        if (!slot) slot = std::make_unique<fb::Texture2D>();
        slot->loadFromRGBA8(512, 512, rgba.data(), true, true);
        if (skinBuilder.useProceduralBase) gResearch.skinAtlasOverride = "__skingen_custom__";
        if (skinBuilder.syncBodySkin && gBody) fb::syncSkinBuilderToBody(skinBuilder, gBody->look);
    };
    auto bakeProceduralEyeNow = [&]() {
        eyeBuilder.dirty = false;
        std::vector<uint8_t> rgba;
        fb::bakeProceduralEyeRGBA8(eyeBuilder, 512, 512, rgba);
        auto& slot = textures["__eyegen_custom__"];
        if (!slot) slot = std::make_unique<fb::Texture2D>();
        slot->loadFromRGBA8(512, 512, rgba.data(), true, false);
        if (eyeBuilder.useProceduralEye) gResearch.eyeAtlasOverride = "__eyegen_custom__";
        else if (gResearch.eyeAtlasOverride == "__eyegen_custom__") gResearch.eyeAtlasOverride.clear();
    };
    if (gBody && gBody->enabled) {   // interactive start with the body on (--body ...)
        syncBody(0.0);
        if (cfg.bodyCam >= 0) setBodyCamera(cfg.bodyCam);
    }
    ccUi.leftTab = cfg.uiLeftTab;
    ccUi.rightTab = cfg.uiRightTab;
    if (cfg.workspace >= 0) ccUi.pendingWorkspace = cfg.workspace;
    ccUi.layoutPath = std::getenv("FB_UI_LAYOUT") ? std::string(std::getenv("FB_UI_LAYOUT")) : (finalRoot / "cache" / "ui_layout.json").string();
    ccUi.poseDir = (finalRoot / "artifacts" / "saved_character" / "poses").string();
    if (!cfg.bundleDir.empty()) std::snprintf(ccUi.bundleDir, sizeof(ccUi.bundleDir), "%s", cfg.bundleDir.c_str());
    ccUi.morphTreeNode = cfg.uiMorphNode;
    ccUi.uiScale = cfg.uiScale;
    ccUi.thumbsDir = !cfg.thumbsDir.empty() ? cfg.thumbsDir : cc::assets::resolve("thumbs").string();
    ccUi.showEditFacial = cfg.uiEditFacial;
    ccUi.showActorMixer = cfg.uiActorMixer;
    ccUi.showHDFaceControl = cfg.uiHdFaceControl;
    ccUi.showRefineFace = cfg.uiRefineFace;
    ccUi.showFaceHandles = cfg.uiFaceHandles;
    if (cfg.uiExprTab) ccUi.editFacialSubTab = 2;
    if (!startupPhotoMetaPath.empty()) {   // --from-photo-meta: the dialog describes the loaded build (not opened)
        const cc::PhotoResultView pv = cc::describePhotoResult(readPhotoMeta(startupPhotoMetaPath), cc::PhotoInputs{"", "", "", "loaded"});
        ccUi.photoStatusMsg = pv.ok ? pv.headline : std::string();
        ccUi.photoStatusDetail = pv.ok ? pv.detail : std::vector<std::string>{};
        ccUi.photoStatusFull = pv.ok ? pv.fullText : std::string();
    }
    if (photoPreview.valid) {
        std::snprintf(ccUi.photoFrontPath, sizeof(ccUi.photoFrontPath), "%s", photoPreview.frontPhoto.c_str());
        ccUi.refinePhotoTex = photoPreview.tex ? photoPreview.tex->id() : 0u;
        ccUi.refineImgW = photoPreview.imgW;
        ccUi.refineImgH = photoPreview.imgH;
        ccUi.hasRefineLandmarks = true;
        for (int k = 0; k < 68; ++k) {
            ccUi.refineLmk[k][0] = photoPreview.lmk[k][0];
            ccUi.refineLmk[k][1] = photoPreview.lmk[k][1];
            ccUi.refineLmkOrig[k][0] = photoPreview.lmk[k][0];
            ccUi.refineLmkOrig[k][1] = photoPreview.lmk[k][1];
        }
        if (cfg.uiRefineFace) {
            ccUi.refinePart = 3; // Showcase Nose refinement cleanly!
            ccUi.refineActivePt = 31; // Right Nose Wing highlight & hint
        }
    }
    ccUi.showPerfDrawer = cfg.uiPerfDrawer;
    if (const char* ap = std::getenv("FB_AI_PANEL")) ccUi.showAIPanel = std::string(ap) != "0";   // Phase 18 A/B benches
    double autoBlinkClock = 0.0;
    float prevAutoBlinkVal = 0.0f;
    ccUi.vsyncEnabled = (cfg.vsync != 0);
    ccUi.adaptivePerf = cfg.adaptivePerf;
    if (std::getenv("FBH_GUI_PERF_DRAWER") != nullptr) ccUi.showPerfDrawer = true;
    if (std::getenv("FBH_GUI_HIDE_UI") != nullptr) istate.hideUi = true;
    bool prevVsync = ccUi.vsyncEnabled;
    const bool useLegacyUiGlobal = (std::getenv("FBH_LEGACY_UI") != nullptr) || (!cfg.uiReplayPath.empty() && std::getenv("FBH_STUDIO_UI") == nullptr);
    istate.escQuits = useLegacyUiGlobal;
    AppTelemetry telemetry;
    double lastSimMs = 0.0, lastUiMs = 0.0, lastGpuHeadMs = 0.0, lastGpuHairMs = 0.0;
    double dtSec = 1.0 / 60.0;
    auto prevSwapTime = std::chrono::high_resolution_clock::now();

    GLuint adapFbo = 0, adapColor = 0, adapDepth = 0;
    int adapW = 0, adapH = 0;
    int lastClearedFbw = 0, lastClearedFbh = 0, fullClearCountdown = 3;

    GLuint qHeadRing[3]{}, qHairRing[3]{};
    bool qHeadArmed[3]{}, qHairArmed[3]{};
    int qRingIdx = 0;
    glGenQueries(3, qHeadRing);
    glGenQueries(3, qHairRing);

    const bool guiBenchActive = !cfg.fbhGuiBenchPath.empty();
    const int guiBenchWarm = 40;
    const int guiBenchFrames = (std::getenv("FBH_GUI_FRAMES") != nullptr) ? std::max(30, std::atoi(std::getenv("FBH_GUI_FRAMES"))) : 240;
    std::vector<double> guiBenchSwapMs;
    double guiBenchAppSum = 0.0, guiBenchUiSum = 0.0, guiBenchSubSum = 0.0, guiBenchSimSum = 0.0;
    double guiBenchGpuHeadSum = 0.0, guiBenchGpuHairSum = 0.0;
    int guiBenchGpuSamples = 0;
    if (guiBenchActive && gFBH) {
        if (std::getenv("FBH_GUI_STATIC") == nullptr) {
            gFBH->anim = fb::FBHeadAnim{};
            gFBH->anim.mode = 1; gFBH->anim.amplitudeDeg = 35.0f; gFBH->anim.frequencyHz = 0.3f;
        }
        gFBH->physicsOn = (std::getenv("FBH_GUI_NO_PHYSICS") == nullptr);
        gFBH->simParams.windSpeed = gFBH->physicsOn ? 2.5f : 0.0f;
        gFBH->resetPose();
        guiBenchSwapMs.reserve(guiBenchFrames);
    }

    // Phase 16 live profiler (FB_PROFILE_LIVE=1): GPU pass timestamps + CPU stages in the real editor loop, panels visible.
    // FB_PROFILE_FRAMES (default 240, after 60 warm-up frames), FB_PROFILE_OUT (json). glFinish per sampled frame: use a
    // separate run without the profiler for FPS.
    const bool liveProf = std::getenv("FB_PROFILE_LIVE") != nullptr;
    const int liveProfFrames = std::getenv("FB_PROFILE_FRAMES") ? std::atoi(std::getenv("FB_PROFILE_FRAMES")) : 240;
    std::map<std::string, double> liveCpu;
    std::vector<double> liveFrameMs;
    int liveN = 0;
    // hair follows the head with its physics in the live editor (it sleeps at rest); FB_HAIR_PHYSICS=0 keeps it rigid
    if (gFBH && !guiBenchActive) { const char* e = std::getenv("FB_HAIR_PHYSICS"); gFBH->physicsOn = !e || std::atoi(e) != 0; }
    if (const char* e = std::getenv("FB_STILL_VIEW")) ccUi.stillView = std::atoi(e) != 0;   // 0 in the test suites: one quality per picture
#include "bridge_dispatch.inl"
    cc::platform::installTerminationHandler(fbOnTermSignal);   // SIGTERM/SIGINT, or Ctrl+C / console close on Windows
    // ---------------------------------------------------------------- Phase 20 character-specific preview renders
    static fb::PreviewService previewSvc;
    previewSvc.setCacheDir((finalRoot / "cache" / "previews").string());
    constexpr const char* kPreviewRendererVer = "p20.preview.11";   // 8: lids of photo heads without the lining in front; makeup cards
    const int PW = 256, PH = 256;
    GLuint pvFbo = 0, pvCol = 0, pvDep = 0;
    // once per frame: every preview card asks for it (four file times from disk each time: 4 ms a frame with the hair cards shown)
    int headSigFrame = -1;
    uint64_t headSigCached = 0;
    auto headSig = [&]() {
        if (headSigFrame == frameCount) return headSigCached;
        uint64_t h = fb::hashStr(fb::kHashSeed, gHeadObjPath);
        h = fb::hashStr(h, (gFBH && gFBH->subject()) ? gFBH->subject()->id : std::string());
        h = fb::hashPod(h, meshData.restPositions.size());
        for (size_t i = 0; i < meshData.restPositions.size(); i += 97) h = fb::hashPod(h, meshData.restPositions[i]);
        // the skin and eye atlases decide whose face the preview shows as much as the mesh does
        h = fb::hashStr(h, gResearch.skinAtlasOverride);
        h = fb::hashStr(h, gResearch.eyeAtlasOverride);
        // a head built again into the same folder keeps its names: the pictures of its skin and eyes tell the builds apart
        for (const char* f : {"skin.png", "eye.png", "brow_map.png", "skin_folds.png"}) {
            std::error_code ec;
            const auto t = fs::last_write_time(fs::path(gHeadObjPath).parent_path() / f, ec);
            if (!ec) h = fb::hashPod(h, (long long)(t.time_since_epoch().count()));
        }
        headSigFrame = frameCount;
        headSigCached = h;
        return h;
    };
    auto identitySig = [&](uint64_t h) {
        const auto& sc = exprParams.sculpt;
        h = fb::hashBytes(h, &sc.headWidthMm, size_t(reinterpret_cast<const char*>(&sc.philtrumDepthMm + 1) - reinterpret_cast<const char*>(&sc.headWidthMm)));
        h = fb::hashPod(h, int(sc.useParametricBase));
        h = fb::hashPod(h, sc.genderBlend); h = fb::hashPod(h, sc.ageFactor); h = fb::hashPod(h, sc.weightFactor);
        h = fb::hashBytes(h, sc.shapePC, sizeof(sc.shapePC));
        for (float f : {sc.teethSizePct, sc.teethLengthPct, sc.teethArchWidthMm, sc.teethUpperProtrusionMm, sc.teethLowerProtrusionMm,
                        sc.teethWorn, sc.teethLowerShiftMm, sc.teethGapMm, sc.teethCrowding, sc.teethCanineMm, sc.teethGumLineMm,
                        sc.teethSpacingMm, sc.teethFrontPairMm, sc.teethRoundness, sc.teethOverbiteMm, sc.teethUpperShiftMm, sc.teethUpperDropMm}) h = fb::hashPod(h, f);
        h = fb::hashBytes(h, sc.meshIdx.data(), sc.meshIdx.size() * sizeof(uint32_t));
        h = fb::hashBytes(h, sc.meshDelta.data(), sc.meshDelta.size() * sizeof(glm::vec3));
        h = fb::hashPod(h, noseParams);
        h = fb::hashPod(h, exprParams.identityBlend);
        return h;
    };
    auto previewKey = [&](const std::string& slot) -> uint64_t {
        uint64_t h = fb::hashStr(fb::kHashSeed, kPreviewRendererVer);
        h = fb::hashStr(h, slot);
        h = fb::hashPod(h, headSig());
        if (slot.rfind("expr/", 0) == 0) h = fb::hashStr(h, "rig.3");   // 2: the FACS names reach the right muscles
        h = fb::hashPod(h, PW);
        const bool lookCard = slot.rfind("skin/", 0) == 0 || slot.rfind("eyes/", 0) == 0 || slot.rfind("light/", 0) == 0;
        if (lookCard) {     // what these cards show besides the head: the rest of the look
            const auto& g = gResearch.skinGrade;
            if (slot.rfind("skin/", 0) != 0) for (float f : {g.melaninShift, g.hemoglobinWarmth, g.undertoneShift, g.oiliness}) h = fb::hashPod(h, f);
            for (float f : {g.contrast, g.brightness, g.roughnessScale, g.poreStrength}) h = fb::hashPod(h, f);
            const auto& e = gResearch.eyeGrade;
            if (slot.rfind("eyes/", 0) != 0) { h = fb::hashPod(h, e.irisTint); h = fb::hashPod(h, e.irisBrightness); }
            if (gFBH && slot.rfind("eyes/", 0) != 0) { h = fb::hashStr(h, gFBH->spec.name); h = fb::hashPod(h, gFBH->spec.eumelanin); }
        }
        if (slot.rfind("makeup/", 0) == 0) {
            const auto& m = gResearch.makeup;
            for (const auto& f : fb::makeupFields()) if (slot.rfind(std::string("makeup/") + fb::makeupPartId(f.part), 0) == 0) h = fb::hashPod(h, m.*(f.ptr));
            for (const auto& c : fb::makeupColours()) if (slot.rfind(std::string("makeup/") + fb::makeupPartId(c.part), 0) == 0) h = fb::hashPod(h, m.*(c.ptr));
        } else if (slot.rfind("hair/", 0) != 0 && slot.rfind("body", 0) != 0 && slot.rfind("field", 0) != 0 && gResearch.makeup.any()) {
            h = fb::hashPod(h, gResearch.makeup);      // the other face cards wear it too
        }
        if (slot.rfind("hair/", 0) == 0) {
            if (gFBH) {
                const auto& s = gFBH->spec;
                h = fb::hashPod(h, s.eumelanin); h = fb::hashPod(h, s.pheomelanin); h = fb::hashPod(h, s.gray);
                h = fb::hashPod(h, s.highlightFraction); h = fb::hashPod(h, s.tipLighten);
            }
        } else if (slot.rfind("field", 0) == 0) {
            h = fb::hashPod(h, int(exprParams.sculpt.useParametricBase));
        } else if (slot.rfind("body/", 0) != 0 && slot.rfind("bodyreg/", 0) != 0) {
            h = identitySig(h);
            h = fb::hashPod(h, int(skinBuilder.useProceduralBase));
            if (skinBuilder.useProceduralBase) {
                h = fb::hashPod(h, skinBuilder.baseTone);
                h = fb::hashPod(h, skinBuilder.layers.size());
                for (const auto& ly : skinBuilder.layers) {
                    h = fb::hashPod(h, int(ly.visible));
                    h = fb::hashPod(h, ly.opacity);
                    h = fb::hashPod(h, ly.color);
                }
            }
            h = fb::hashPod(h, int(eyeBuilder.useProceduralEye));
            if (eyeBuilder.useProceduralEye) {
                h = fb::hashPod(h, eyeBuilder.irisBaseColor);
                h = fb::hashPod(h, eyeBuilder.irisOuterColor);
            }
        }
        return h;
    };
    auto worldOf = [&](const glm::vec3& local) { return glm::vec3(gResearch.headModel * glm::vec4(local, 1.0f)); };
    auto headYawDeg = [&]() {
        const glm::vec3 f = glm::vec3(gResearch.headModel * glm::vec4(0.0f, 0.0f, 1.0f, 0.0f));
        return glm::degrees(std::atan2(f.x, f.z));
    };
    auto lmLocal = [&](std::initializer_list<int> ids) {
        glm::vec3 c(0.0f);
        int n = 0;
        if (gMeshEd && gMeshEd->hasLandmarks() && meshData.currentPositions.size() == gMeshEd->vertexCount())
            for (int i : ids) { c += gMeshEd->landmark(meshData.currentPositions, i); ++n; }
        return n ? c / float(n) : 0.5f * (controller.leftEyeCenter() + controller.rightEyeCenter()) + glm::vec3(0.0f, -0.03f, 0.03f);
    };
    struct Framing { glm::vec3 target; float dist, yaw, pitch, fov; bool hair; int mode = 0; };
    auto faceFraming = [&](const std::string& cat) -> Framing {
        const float hy = headYawDeg();
        if (cat == "Nose")        return {worldOf(lmLocal({30, 33})), 0.21f, hy - 34.0f, 4.0f, 22.0f, false};
        if (cat == "NoseProfile") return {worldOf(lmLocal({27, 30, 33})), 0.19f, hy - 82.0f, 2.0f, 22.0f, false};
        if (cat == "Eyes")        return {worldOf(lmLocal({36, 39, 42, 45})), 0.22f, hy - 8.0f, 2.0f, 22.0f, false};
        if (cat == "Mouth")       return {worldOf(lmLocal({48, 54, 51, 57})), 0.15f, hy - 14.0f, 2.0f, 22.0f, false};
        if (cat == "Cheek")       return {worldOf(lmLocal({1, 15, 30})), 0.30f, hy - 32.0f, 3.0f, 22.0f, false};
        if (cat == "Jaw")         return {worldOf(lmLocal({3, 8, 13})), 0.36f, hy - 40.0f, 6.0f, 22.0f, false};
        if (cat == "Ear") {
            glm::vec3 e(0.0f); int n = 0;
            if (gMeshEd) for (size_t i = 0; i < meshData.currentPositions.size(); i += 3)
                if (gMeshEd->regionName(gMeshEd->regionOf(int(i))) == "Ear" && meshData.restPositions[i].x > 0.0f) { e += meshData.currentPositions[i]; ++n; }
            return {worldOf(n ? e / float(n) : glm::vec3(0.075f, 0.0f, -0.06f)), 0.17f, hy + 88.0f, 2.0f, 22.0f, false};
        }
        if (cat == "Expr")        return {worldOf(lmLocal({27, 30, 51, 8})), 0.34f, hy - 14.0f, 3.0f, 22.0f, true};
        if (cat == "Front")       return {worldOf(lmLocal({27, 30, 51})), 0.44f, hy, 3.0f, 22.0f, false};
        if (cat == "Profile")     return {worldOf(lmLocal({27, 30, 51})), 0.46f, hy - 84.0f, 2.0f, 22.0f, false};
        if (cat == "Brow")        return {worldOf(lmLocal({19, 24, 27})), 0.22f, hy - 10.0f, 2.0f, 22.0f, false};
        if (cat == "EyeProfile")  return {worldOf(lmLocal({36, 39, 27})), 0.21f, hy - 70.0f, 2.0f, 22.0f, false};
        if (cat == "MouthProfile")return {worldOf(lmLocal({51, 57, 33})), 0.19f, hy - 80.0f, 2.0f, 22.0f, false};
        if (cat == "ChinProfile") return {worldOf(lmLocal({8, 57})), 0.24f, hy - 80.0f, 2.0f, 22.0f, false};
        if (cat == "JawFront")    return {worldOf(lmLocal({3, 8, 13})), 0.34f, hy, 4.0f, 22.0f, false};
        if (cat == "Teeth")       return {worldOf(lmLocal({48, 54, 51, 57})), 0.13f, hy - 6.0f, 2.0f, 22.0f, false};
        return {worldOf(lmLocal({27, 30, 51})), 0.44f, hy - 20.0f, 3.0f, 24.0f, false};
    };
    std::vector<fb::PreviewJob> hairJobs;
    struct HairBatch { bool active = false; std::string style; fbh::StyleSpec origSpec; bool origManual = false; } hairBatch;
    auto renderPreview = [&](const fb::PreviewJob& job) {
        if (!pvFbo) {
            glGenFramebuffers(1, &pvFbo);
            glGenTextures(1, &pvCol);
            glGenRenderbuffers(1, &pvDep);
            glBindFramebuffer(GL_FRAMEBUFFER, pvFbo);
            glBindTexture(GL_TEXTURE_2D, pvCol);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, PW, PH, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, pvCol, 0);
            glBindRenderbuffer(GL_RENDERBUFFER, pvDep);
            glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, PW, PH);
            glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, pvDep);
            glBindFramebuffer(GL_FRAMEBUFFER, 0);
        }
        const fb::Camera savedCam = camera;
        const auto savedExpr = exprParams;
        const auto savedNose = noseParams;
        const auto savedLight = light;
        const auto savedSkinGrade = gResearch.skinGrade;
        const auto savedEyeGrade = gResearch.eyeGrade;
        const auto savedMakeup = gResearch.makeup;
        const int savedBd = gResearch.ccBackdropMode;
        const int savedDm = gDisplayMode;
        const bool savedShowHair = istate.showHair;
        const int savedRenderMode = istate.renderMode;
        const bool savedMeshOver = gMeshEditOverlay;
        const bool savedBodyEn = gBody ? gBody->enabled : false;
        const bool savedBodyClay = gBody ? gBody->clay : false;
        const auto savedBodyShape = gBody ? gBody->shape : fb::BodyShapeParams{};
        const auto savedBodyPose = gBody ? gBody->pose : fb::BodyPoseEuler{};
        std::vector<bool> savedGarVis;
        if (gBody) for (const auto& g : gBody->garments()) savedGarVis.push_back(g.visible);

        gResearch.ccBackdropMode = 1;
        gMeshEditOverlay = false;
        gDisplayMode = 0;
        light.presetIdx = 0; light.keyAzimuthDeg = 32.0f; light.keyElevationDeg = 22.0f;
        light.keyIntensity = 1.4f; light.fillIntensity = 0.55f; light.rimIntensity = 0.45f; light.ambientStrength = 0.35f;

        bool changedFace = false, changedBody = false;
        const std::string& slot = job.slot;
        const float hy = headYawDeg();
        Framing fr{worldOf(lmLocal({27, 30, 51})), 0.44f, hy - 20.0f, 3.0f, 24.0f, false, 0};

        if (slot.rfind("morph/", 0) == 0 || slot.rfind("morph_base/", 0) == 0) {
            const bool isBase = (slot.rfind("morph_base/", 0) == 0);
            const std::string pname = slot.substr(isBase ? 11 : 6);
            int idx = fb::featureMorphIndex(pname);
            if (idx >= 0) {
                const auto& pr = fb::kFeatureMorphPresets[size_t(idx)];
                std::string cat = pr.category;
                if (cat == "Eye") cat = "Eyes";
                fb::setFeatureMorphWeight(idx, isBase ? 0.0f : 1.0f, exprParams, noseParams);
                controller.evaluate(meshData, noseParams, exprParams);
                gpuMesh.upload(meshData);
                changedFace = true;
                fr = faceFraming(cat);
            }
            istate.showHair = false;
            if (gBody) gBody->enabled = false;
        } else if (slot.rfind("expr/", 0) == 0) {
            const std::string lbl = slot.substr(5);
            for (size_t i = 0; i < fb::kExprStyleLibrary.size(); ++i) {
                if (lbl == fb::kExprStyleLibrary[i].label) {
                    fb::applyExprStyle(int(i), exprParams);
                    syncMouthOpenQ0();   // teeth and mouth interior of an open mouth
                    controller.evaluate(meshData, noseParams, exprParams);
                    gpuMesh.upload(meshData);
                    changedFace = true;
                    break;
                }
            }
            fr = faceFraming("Expr");
            istate.showHair = true;
            if (gBody) gBody->enabled = false;
        } else if (slot.rfind("skin/", 0) == 0 || slot.rfind("eyes/", 0) == 0 || slot.rfind("light/", 0) == 0) {
            const size_t i = size_t(std::max(0, std::atoi(slot.c_str() + slot.find('/') + 1)));
            fr = faceFraming("Expr");
            applyLightingPreset(1, light);
            istate.showHair = true;
            if (slot[0] == 's' && i < fb::kSkinPresets.size()) {
                const auto& sp = fb::kSkinPresets[i];
                auto& g = gResearch.skinGrade;
                g.melaninShift = sp.melanin; g.hemoglobinWarmth = sp.warmth; g.undertoneShift = sp.undertone; g.oiliness = sp.oiliness;
            } else if (slot[0] == 'e' && i < fb::kHDEyePresets.size()) {
                const auto& ep = fb::kHDEyePresets[i];
                auto& g = gResearch.eyeGrade;
                g.irisTint = ep.tint; g.irisBrightness = ep.bright; g.limbusDarkness = ep.limbus; g.scleraWarmth = ep.warm; g.pupilScale = ep.pupilScale; g.corneaWetness = ep.wetness;
                const glm::vec3 e = 0.5f * (lmLocal({36, 39}) + lmLocal({37, 41}));
                fr = {worldOf(e), 0.105f, hy, 0.0f, 22.0f, false, 0};
            } else if (slot[0] == 'l') applyLightingPreset(int(i), light);
            if (gBody) gBody->enabled = false;
        } else if (slot.rfind("makeup/", 0) == 0) {       // one style in the colours that are chosen now, the rest of the face bare
            const size_t sl2 = slot.find('/', 7);
            fb::MakeupParams m = gResearch.makeup;
            m.foundation = m.eyes = m.blush = m.lips = 0;
            for (int k = 0; k < int(fb::MakeupPart::Count) && sl2 != std::string::npos; ++k) {
                const auto part = fb::MakeupPart(k);
                if (slot.substr(7, sl2 - 7) != fb::makeupPartId(part)) continue;
                fb::makeupStyle(m, part) = std::max(0, fb::makeupStyleIndex(part, slot.substr(sl2 + 1)));
                if (part == fb::MakeupPart::Eyes) fr = {worldOf(0.5f * (lmLocal({36, 39}) + lmLocal({37, 41}))), 0.115f, hy, 0.0f, 22.0f, false, 0};
                else if (part == fb::MakeupPart::Lips) fr = {worldOf(lmLocal({48, 54, 51, 57})), 0.17f, hy, 1.0f, 22.0f, false, 0};
                else fr = {worldOf(lmLocal({1, 15, 30})), 0.36f, hy - 24.0f, 2.0f, 22.0f, false, 0};
            }
            gResearch.makeup = m;
            applyLightingPreset(1, light);
            istate.showHair = true;
            if (gBody) gBody->enabled = false;
        } else if (slot.rfind("body/", 0) == 0 && gBody) {
            const std::string bname = slot.substr(5);
            const auto& names = fb::BodySystem::bodyPresetNames();
            for (size_t i = 0; i < names.size(); ++i) {
                if (names[i] == bname) {
                    gBody->applyBodyPreset(int(i));
                    break;
                }
            }
            gBody->enabled = true;
            gBody->clay = true;
            for (auto& g : gBody->garments()) g.visible = false;
            syncBody(0.0);
            changedBody = true;
            fr = {gBody->bodyCenterWorld(), 2.35f, 18.0f, 4.0f, 34.0f, false, 6};
            istate.showHair = false;
        } else if (slot.rfind("bodyreg/", 0) == 0 && gBody) {
            const std::string rid = slot.substr(8);
            const auto& defs = fb::regionMorphDefs();
            int rIdx = 0;
            for (int r = 0; r < fb::kRegionMorphs; ++r) {
                if (rid == defs[size_t(r)].id) {
                    rIdx = r;
                    gBody->shape.regionMm[r] = defs[size_t(r)].hi;
                    gBody->markShapeDirty();
                    break;
                }
            }
            gBody->enabled = true;
            gBody->clay = true;
            for (auto& g : gBody->garments()) g.visible = false;
            syncBody(0.0);
            changedBody = true;
            fr = {gBody->regionCentroidWorld(rIdx), 0.72f, 26.0f, 5.0f, 28.0f, false, 6};
            istate.showHair = false;
        } else if (slot.rfind("hair/", 0) == 0) {
            const size_t sl2 = slot.find('/', 5);
            const std::string v = (sl2 != std::string::npos) ? slot.substr(sl2 + 1) : "primary";
            const glm::vec3 c = gFBH ? gFBH->head().C : worldOf(lmLocal({27, 30, 51}));
            if (v == "front") fr = {c + glm::vec3(0.0f, -0.02f, 0.0f), 0.62f, hy, 4.0f, 28.0f, true, 0};
            else if (v == "side") fr = {c + glm::vec3(0.0f, -0.02f, 0.0f), 0.65f, hy - 82.0f, 3.0f, 28.0f, true, 0};
            else if (v == "rear") fr = {c + glm::vec3(0.0f, -0.02f, 0.0f), 0.66f, hy + 178.0f, 4.0f, 28.0f, true, 0};
            else fr = {c + glm::vec3(0.0f, -0.02f, 0.0f), 0.64f, hy - 26.0f, 5.0f, 28.0f, true, 0};
            istate.showHair = true;
            if (gBody) gBody->enabled = false;
        } else if (slot.rfind("field/", 0) == 0) {
            const size_t sl2 = slot.find('/', 6);
            const std::string fam = (sl2 != std::string::npos) ? slot.substr(6, sl2 - 6) : "Front";
            fr = faceFraming(fam);
            fr.mode = 6;
            istate.showHair = false;
            if (gBody) gBody->enabled = false;
        }

        istate.renderMode = fr.mode;
        camera.setOrbitExact(fr.yaw, fr.pitch, fr.dist, fr.target, fr.fov);
        glBindFramebuffer(GL_FRAMEBUFFER, pvFbo);
        glDisable(GL_MULTISAMPLE);
        double dMs = 0.0;
        const fb::HairRenderer& ah =
            ((!useHairN19 || exprParams.identityBlend < 0.5f) && hairOriginal.isLoaded()) ? hairOriginal : hairRenderer;
        drawScene(PW, PH, faceShader, eyeShader, hairShader, camera, meshData, gpuMesh, ah,
                  controller, textures, poreNormalTex.get(), light, matTuning,
                  istate.renderMode, false, cfg.showHead, cfg.showOral,
                  cfg.showEyes, cfg.showLashes, fr.hair && istate.showHair, dMs, false,
                  nullptr, nullptr, 0, 0, 0, 0);
        glFinish();
        std::vector<unsigned char> rgba(size_t(PW) * size_t(PH) * 4);
        glReadPixels(0, 0, PW, PH, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glEnable(GL_MULTISAMPLE);
        previewSvc.store(job, rgba, PW, PH);

        camera = savedCam;
        exprParams = savedExpr;
        noseParams = savedNose;
        light = savedLight;
        gResearch.skinGrade = savedSkinGrade;
        gResearch.eyeGrade = savedEyeGrade;
        gResearch.makeup = savedMakeup;
        gResearch.ccBackdropMode = savedBd;
        gDisplayMode = savedDm;
        istate.showHair = savedShowHair;
        istate.renderMode = savedRenderMode;
        gMeshEditOverlay = savedMeshOver;
        if (changedFace) {
            const fb::LivePoseScope live(exprParams, livePose);   // a mouth preview or moving eyes stay on
            controller.evaluate(meshData, noseParams, exprParams);
            gpuMesh.upload(meshData);
        }
        if (gBody) {
            gBody->enabled = savedBodyEn;
            gBody->clay = savedBodyClay;
            for (size_t i = 0; i < savedGarVis.size() && i < gBody->garments().size(); ++i)
                gBody->garments()[i].visible = savedGarVis[i];
            if (changedBody) {
                gBody->shape = savedBodyShape;
                gBody->pose = savedBodyPose;
                gBody->markShapeDirty();
                gBody->markPoseDirty();
                syncBody(0.0);
            }
        }
    };
    auto processPreviews = [&]() {
        fb::PreviewJob job;
        if (previewSvc.next(job)) {
            renderPreview(job);
            return;
        }
        if (!hairJobs.empty()) {
            if (!hairBatch.active) {
                hairBatch.active = true;
                // the user's groom exactly as it is (a custom spec or a manual guide groom, not just a preset name)
                if (gFBH) { hairBatch.origSpec = gFBH->spec; hairBatch.origManual = gFBH->manualMode(); }
            }
            const fb::PreviewJob hj = hairJobs.front();
            hairJobs.erase(hairJobs.begin());
            const size_t sl2 = hj.slot.find('/', 5);
            const std::string st = (hj.slot.rfind("hair/", 0) == 0 && sl2 != std::string::npos) ? hj.slot.substr(5, sl2 - 5) : "";
            if (gFBH && !st.empty() && gFBH->spec.name != st) {
                gFBH->applyPreset(st);
                gFBH->regenerateBlocking();
                hairBatch.style = st;
            }
            renderPreview(hj);
            if (hairJobs.empty()) {
                if (gFBH && !hairBatch.style.empty()) {   // a preview style was grown: put the user's groom back
                    gFBH->spec = hairBatch.origSpec;
                    if (hairBatch.origManual) gFBH->enterManualMode();   // applyPreset left manual mode; manualDoc is untouched
                    gFBH->regenerateBlocking();
                }
                hairBatch.active = false;
                hairBatch.style.clear();
            }
        }
    };
    // CPU frame stages (cc::perf): flat sections of the loop below, charged with Lap::lap()
    cc::perf::setMainThread();
    cc::perf::reset();
    const int kPsInput = cc::perf::stageId("frame.input_bridge");
    const int kPsFaceDirty = cc::perf::stageId("face.blink_and_dirty");
    const int kPsHairLive = cc::perf::stageId("hair.live_physics");
    const int kPsTimeline = cc::perf::stageId("timeline_and_view");
    const int kPsBody = cc::perf::stageId("body.sync_and_face_coupling");
    const int kPsHair = cc::perf::stageId("hair.update");
    const int kPsPreviews = cc::perf::stageId("previews");
    const int kPsRender = cc::perf::stageId("render.scene");
    const int kPsUi = cc::perf::stageId("ui");
    const int kPsPost = cc::perf::stageId("frame.post_bridge_capture");
    const int kPsSwap = cc::perf::stageId("present.swap");
    while (!glfwWindowShouldClose(window)) {
        auto tFrameStart = std::chrono::high_resolution_clock::now();
        cc::perf::Lap perfLap;
        glfwPollEvents();
        if (gTermRequested) glfwSetWindowShouldClose(window, GLFW_TRUE);
        replayStep();
        bridgePump();
        {   // "Start Assistant" in the AI panel: bridge on demand, then the agent daemon as a detached process.
            // The key (if any) comes from the editor's own environment; nothing is written to disk.
            auto& as = fb::assistantState();
            if (as.requestBridge) { as.requestBridge = false; startBridge(); }
            if (as.launchAgentPending && bridgeOn) {
                as.launchAgentPending = false;
                const fs::path daemon = fs::path(as.agentDir) / "dist/src/api/daemon.js";
                if (!fs::exists(daemon)) {
                    as.launchMsg = "Agent not built: run 'npm install && npm run build' in agent/";
                } else {
                    // node from PATH, else an nvm install (a desktop launch does not source the shell profile)
                    fs::path node = cc::platform::findOnPath("node");
#ifndef _WIN32
                    if (node.empty()) {
                        std::error_code nec;
                        const char* home = std::getenv("HOME");
                        for (const char* rel : {"/.config/nvm/versions/node", "/.nvm/versions/node"}) {
                            if (!home) break;
                            for (const auto& d : fs::directory_iterator(fs::path(std::string(home) + rel), nec))
                                if (fs::exists(d.path() / "bin/node")) node = d.path() / "bin/node";
                        }
                    }
#endif
                    if (node.empty()) {
                        as.launchMsg = "Node.js not found: install Node 20+ to use the assistant";
                    } else {
                        cc::platform::ProcessSpec ps;
                        ps.program = node;
                        ps.args = {daemon.string()};
                        ps.workingDir = as.agentDir;
                        ps.env = {{"FB_BRIDGE_SOCKET", as.bridgeSocket}};
                        ps.outputLog = as.agentLog;
                        std::string spawnErr;
                        as.launchMsg = cc::platform::spawnDetached(ps, &spawnErr) ? "Starting the assistant..." : "Could not start the assistant: " + spawnErr;
                    }
                    as.launchT = fb::AutomationBridge::now();
                }
            }
        }
        perfLap.lap(kPsInput);
        if (liveProf && frameCount == 60) { fbprof::st().on = true; fbprof::reset(); }
        fbprof::frameBegin();
        if (ccUi.vsyncEnabled != prevVsync) {
            glfwSwapInterval(ccUi.vsyncEnabled ? 1 : 0);
            prevVsync = ccUi.vsyncEnabled;
        }

        auto now = std::chrono::high_resolution_clock::now();
        dtSec = std::chrono::duration<double>(now - prevTime).count();
        prevTime = now;
        if (frameCount >= 6 && dtSec > 1e-6) {
            double instFps = 1.0 / dtSec;
            smoothFps = (smoothFps < 1.0) ? instFps : (0.9 * smoothFps + 0.1 * instFps);
        }

        if (ccUi.autoBlinkMode > 0) {
            autoBlinkClock += std::min(dtSec, 0.1);
            const double period = (ccUi.autoBlinkMode == 2) ? 2.5 : ((ccUi.autoBlinkMode == 3) ? 6.0 : 4.0);
            const double tIn = std::fmod(autoBlinkClock, period);
            float pulse = 0.0f;
            if (tIn < 0.16) {
                float s = float(std::sin((tIn / 0.16) * 3.14159265));
                pulse = s * s * 0.94f;
            }
            if (std::abs(pulse - prevAutoBlinkVal) > 1e-3f) {
                float savedB = exprParams.eyelidBlink;
                exprParams.eyelidBlink = std::max(savedB, pulse);
                evaluateAndUpload(lastDeformMs, lastUploadMs);
                exprParams.eyelidBlink = savedB;
                prevAutoBlinkVal = pulse;
                dirtyGeometry = false;
            }
        } else if (prevAutoBlinkVal > 0.0f) {
            prevAutoBlinkVal = 0.0f;
            dirtyGeometry = true;
        }

        {   // keyed gaze wins while the timeline plays
            const glm::vec3 eye = glm::vec3(glm::inverse(gResearch.headModel) * glm::vec4(camera.position(), 1.0f));
            if (gazeTarget.step(ccUi.lookAtViewer && !timeline.playing, exprParams, controller.leftEyeCenter(), controller.rightEyeCenter(), eye, float(std::min(dtSec, 0.1))))
                dirtyGeometry = true;
        }
        {   // eyes that move by themselves, and the mouth previews: laid over the pose for the picture only
            const fb::EyeMotionMode em = timeline.playing ? fb::EyeMotionMode::Off : fb::EyeMotionMode(std::clamp(ccUi.eyeMotion, 0, 2));
            float ty = 0.0f, tp = 0.0f;
            if (em == fb::EyeMotionMode::Pointer) {
                const ImVec2 mp = ImGui::GetIO().MousePos;
                int gx, gy, gw, gh, fbw = 1280, fbh = 720;
                glfwGetFramebufferSize(window, &fbw, &fbh);
                fb::computeCharacterCreatorViewport(fbw, fbh, ccUi, gx, gy, gw, gh);
                const float u = (mp.x - float(gx)) / float(std::max(gw, 1)) * 2.0f - 1.0f, w = 1.0f - (mp.y - float(fbh - gy - gh)) / float(std::max(gh, 1)) * 2.0f;
                if (std::abs(u) < 1.6f && std::abs(w) < 1.6f) {
                    const glm::mat4 toHead = glm::inverse(gResearch.headModel);
                    const glm::vec3 eyes = 0.5f * (controller.leftEyeCenter() + controller.rightEyeCenter()), cam = glm::vec3(toHead * glm::vec4(camera.position(), 1.0f));
                    glm::vec3 ro, rd;
                    fb::MeshEditor::viewRay(camera.projectionMatrix(float(gw) / float(std::max(gh, 1))), camera.viewMatrix(), gResearch.headModel, u, w, ro, rd);
                    const glm::vec3 axis = glm::normalize(cam - eyes);      // the pointer is a point half way between the face and the viewer
                    const float dist = 0.5f * glm::length(cam - eyes), den = glm::dot(rd, axis);
                    if (std::abs(den) > 1e-4f) {
                        const glm::vec3 at = ro + rd * (glm::dot(eyes + axis * dist - ro, axis) / den);
                        const fb::GazeAngles g = fb::gazeAt(eyes, at);
                        if (g.seen) { ty = std::clamp(g.yaw, -26.0f, 26.0f) - exprParams.eyeYawDeg; tp = std::clamp(g.pitch, -16.0f, 16.0f) - exprParams.eyePitchDeg; }
                    }
                }
            }
            const fb::EyeLive e = eyeMotion.step(em, ty, tp, float(std::min(dtSec, 0.1)), ccUi.eyeBlinks);
            const auto& s = livePose.eyes;
            const bool settle = !(e.yaw || e.pitch || e.blink) && (s.yaw || s.pitch || s.blink);
            if (std::abs(e.yaw - s.yaw) > 0.15f || std::abs(e.pitch - s.pitch) > 0.15f || std::abs(e.blink - s.blink) > 0.02f || settle) {
                livePose.eyes = e;
                dirtyGeometry = true;
            }
            const fb::MouthPreview mp = timeline.playing ? fb::MouthPreview::None : fb::MouthPreview(std::clamp(ccUi.mouthPreview, 0, 3));
            if (mp != livePose.mouth || livePose.inspectJawDeg != ccUi.inspectJawDeg ||
                (mp >= fb::MouthPreview::Smile && std::memcmp(&livePose.smile, &gResearch.smile, sizeof(fb::SmileStyle)) != 0)) {
                livePose.mouth = mp; livePose.smile = gResearch.smile; livePose.inspectJawDeg = ccUi.inspectJawDeg;
                dirtyGeometry = true;
            }
        }
        if (dirtyGeometry) {
            evaluateAndUpload(lastDeformMs, lastUploadMs);
            dirtyGeometry = false;
        }

        perfLap.lap(kPsFaceDirty);
        // Live Interactive Hair Physics Step inside the desktop GUI loop when enabled!
        if (prodStudio.livePhysicsEnabled && prodStudio.simInitialized && hairRenderer.isLoaded()) {
            int curLod = (gResearch.hairQualityTier == 0) ? 2 : ((gResearch.hairQualityTier == 1) ? 1 : 0);
            uint32_t nPts = hairRenderer.pointsPerStrand();
            uint32_t nStr = hairRenderer.strandCount();
            int ptStride = (curLod == 2 && nPts >= 28) ? 2 : 1;
            uint32_t lodCount = hairRenderer.activeLodStrandCount(curLod);
            const auto& lodOrder = hairRenderer.lodStrandOrder();
            float azRad = glm::radians(prodStudio.windAzimuthDeg);
            double gustEnv = 0.65 + 0.35 * std::sin(double(frameCount) / 25.0);
            v5h7::Vec3 wVec{std::cos(azRad) * prodStudio.windSpeed * gustEnv, 0.35, std::sin(azRad) * prodStudio.windSpeed * gustEnv};
            prodStudio.lastPhysMs = prodStudio.liveSim.stepGuides(wVec, prodStudio.headYawInertia, double(frameCount) / 60.0, false, true);
            prodStudio.lastSkinMs = prodStudio.liveSim.skinFollowersSubset(prodStudio.liveStrands, lodOrder.data(), lodCount, true, ptStride);
            if (prodStudio.flatLivePts.size() != static_cast<size_t>(nStr) * nPts)
                prodStudio.flatLivePts.resize(static_cast<size_t>(nStr) * nPts);
            #pragma omp parallel for schedule(static) num_threads(3)
            for (uint32_t li = 0; li < lodCount; ++li) {
                uint32_t si = lodOrder[li];
                size_t base = static_cast<size_t>(si) * nPts;
                for (uint32_t k = 0; k < nPts; k += uint32_t(ptStride)) {
                    const auto& q = prodStudio.liveStrands[si].pts[k];
                    prodStudio.flatLivePts[base + k] = glm::vec3(float(q.x), float(q.y), float(q.z));
                }
                if (ptStride == 2 && ((nPts - 1u) % 2u == 1u)) {
                    const auto& q = prodStudio.liveStrands[si].pts[nPts - 1u];
                    prodStudio.flatLivePts[base + nPts - 1u] = glm::vec3(float(q.x), float(q.y), float(q.z));
                }
            }
            hairRenderer.packSplitStreamFromLive(prodStudio.flatLivePts, curLod, prodStudio.dynStageBuf, ptStride);
            glm::vec3 kDir = dirFromAngles(light.keyAzimuthDeg, light.keyElevationDeg);
            glm::vec3 rDir = dirFromAngles(160.0f, 24.0f);
            hairRenderer.uploadSplitStreamPose(prodStudio.dynStageBuf, curLod, (frameCount % 4 == 0), kDir, rDir);
        }

        perfLap.lap(kPsHairLive);
        if (istate.triggerExport) {
            lastExport = fb::ExportManager::exportCurrentAssembly(
                meshData, noseParams, exprParams, cfg.exportDir, "phase_n16_exported_face", true);
            if (!prodStudio.liveStrands.empty()) {
                v5h7::writeFBH2((fs::path(cfg.exportDir) / "exported_hair.fbh2").string(), prodStudio.liveStrands);
            }
            istate.triggerExport = false;
        }

        int fbw = 1280, fbh = 720;
        glfwGetFramebufferSize(window, &fbw, &fbh);
        if (camera.photoAspect() <= 0.0f) activePhotoView.clear();   // user orbited away from the photo camera
        if (syncResearchScalar(istate.renderMode)) {
            evaluateAndUpload(lastDeformMs, lastUploadMs);
        }
        bodyHeadYaw = exprParams.headYawDeg;
        istate.leftTool = (ccUi.tool >= 4 && ccUi.tool <= 6) ? ccUi.interactiveTool : 0;   // Phase 18 viewport tools
        bodyHeadPitch = exprParams.headPitchDeg;
        bodyHeadRoll = exprParams.headRollDeg;
        if (timeline.playing && timeline.hasAnimation()) {   // keyframe playback drives the body and the face
            timeline.advance(std::min(dtSec, 0.1));
            if (applyTimelineNow()) evaluateAndUpload(lastDeformMs, lastUploadMs);
        }
        perfLap.lap(kPsTimeline);
        {   // FB_FIXED_DT=<seconds> steps the body/motion/cloth with a fixed timestep (deterministic replays)
            static const double kFixedDt = std::getenv("FB_FIXED_DT") ? std::atof(std::getenv("FB_FIXED_DT")) : 0.0;
            const double stepDt = kFixedDt > 0.0 ? kFixedDt : std::min(dtSec, 0.1);
            syncBody(stepDt);
            static double coupleBlinkT = 0.0;
            static float prevHeadYaw = 0.0f, prevHeadPitch = 0.0f, lastAppliedLeadY = 0.0f, lastAppliedLeadP = 0.0f;
            coupleBlinkT += stepDt;
            if (gBody && gBody->enabled && gBody->faceMotionCoupling && (gBody->motion.active() || gBody->useMotionGraph)) {
                const glm::vec3 fwd = gBody->jointWorldRot(15) * glm::vec3(0.0f, 0.0f, 1.0f);
                const float hy = glm::degrees(std::atan2(fwd.x, fwd.z));
                const float hp = glm::degrees(std::asin(std::clamp(fwd.y, -1.0f, 1.0f)));
                const float dtSafe = float(std::max(0.008, stepDt));
                const float leadY = std::clamp((hy - prevHeadYaw) / dtSafe * 0.045f, -4.5f, 4.5f);
                const float leadP = std::clamp((hp - prevHeadPitch) / dtSafe * 0.035f, -3.5f, 3.5f);
                prevHeadYaw = hy;
                prevHeadPitch = hp;
                float blinkPulse = 0.0f;
                if (ccUi.autoBlinkMode == 0) {
                    const double bPh = std::fmod(coupleBlinkT, 4.6);
                    if (bPh < 0.14) {
                        float bs = float(std::sin((bPh / 0.14) * 3.14159265));
                        blinkPulse = bs * bs * 0.90f;
                    }
                }
                if (std::abs(leadY - lastAppliedLeadY) > 0.45f || std::abs(leadP - lastAppliedLeadP) > 0.45f || blinkPulse > 0.02f) {
                    const float savedY = exprParams.eyeYawDeg, savedP = exprParams.eyePitchDeg, savedB = exprParams.eyelidBlink;
                    exprParams.eyeYawDeg = std::clamp(savedY + leadY, -24.0f, 24.0f);
                    exprParams.eyePitchDeg = std::clamp(savedP + leadP, -14.0f, 14.0f);
                    exprParams.eyelidBlink = std::max(savedB, blinkPulse);
                    evaluateAndUpload(lastDeformMs, lastUploadMs);
                    exprParams.eyeYawDeg = savedY; exprParams.eyePitchDeg = savedP; exprParams.eyelidBlink = savedB;
                    lastAppliedLeadY = leadY; lastAppliedLeadP = leadP;
                }
            }
        }
        perfLap.lap(kPsBody);
        if (gFBH) {
            if (ccUi.timelinePlaying) {
                ccUi.timelineFrame = std::fmod(ccUi.timelineFrame + float(std::min(dtSec, 0.1) * 30.0), 240.0f);
            }
            if (gFBH->anim.mode == 0) {
                gFBH->anim.manualYawDeg = exprParams.headYawDeg;
                gFBH->anim.manualPitchDeg = exprParams.headPitchDeg;
                gFBH->anim.manualRollDeg = exprParams.headRollDeg;
            }
            auto tSim0 = std::chrono::high_resolution_clock::now();
            gFBH->update(std::min(dtSec, 0.1), fbhLights());   // the time the body moved: with less, every bounce hit the hair harder
            lastSimMs = std::chrono::duration<double, std::milli>(std::chrono::high_resolution_clock::now() - tSim0).count();
            gResearch.headModel = gFBH->headModel();
            gResearch.useFastHeadShader = (gFBH->quality() == 0);
            syncTies();
        }
        perfLap.lap(kPsHair);
        int vx = 0, vy = 0, vw = fbw, vh = fbh;
        {   // preview jobs (~0.3-0.5 s each on HD 2000) run only while the user is not interacting
            static double lastPreviewT = 0.0, lastBusyT = 0.0;
            const double nowT = glfwGetTime();
            const bool busy = ImGui::GetCurrentContext() && (ImGui::IsAnyItemActive() || ImGui::IsMouseDown(0) || ImGui::IsMouseDown(2)) ||
                              timeline.playing || ccUi.meshEdit || (gBody && gBody->motion.playing);
            if (busy) lastBusyT = nowT;
            const bool hairBatchRunning = gPreviewStatus.hairBatch;
            if (!istate.hideUi && !useLegacyUiGlobal && camera.photoAspect() <= 0.0f &&
                (hairBatchRunning || (nowT - lastBusyT > 0.35 && nowT - lastPreviewT > 0.4))) {
                const uint64_t serial = gSceneSerial;
                processPreviews();
                if (!hairBatchRunning && !gPreviewStatus.hairBatch) gSceneSerial = serial;   // it put the character back as it was
                lastPreviewT = nowT;
            }
        }
        perfLap.lap(kPsPreviews);
        const bool ccUiActive = !istate.hideUi && !useLegacyUiGlobal;
        gResearch.ccBackdropMode = ccUiActive ? (ccUi.backdropMode == 4 ? 5 : ccUi.backdropMode + 1) : 0;   // 4 copies the still picture
        if (ccUiActive) {
            glBindFramebuffer(GL_FRAMEBUFFER, 0);
            if (camera.photoAspect() <= 0.0f) {
                fb::computeCharacterCreatorViewport(fbw, fbh, ccUi, vx, vy, vw, vh);
            } else {
                computeViewport(fbw, fbh, vx, vy, vw, vh);
            }
        } else {
            computeViewport(fbw, fbh, vx, vy, vw, vh);
        }
        lastVpX = vx; lastVpY = vy; lastVpW = vw; lastVpH = vh; lastFbW = fbw; lastFbH = fbh;   // viewport captures
        const fb::HairRenderer& activeHair =
            ((!useHairN19 || exprParams.identityBlend < 0.5f) && hairOriginal.isLoaded()) ? hairOriginal : hairRenderer;
        // Zero-stall 3-deep non-blocking GPU timer ring: read completed slots without draining GPU pipeline
        bool gotAsyncGpuSample = false;
        const int readSlot = (qRingIdx + 1) % 3;
        if (qHeadArmed[readSlot]) {
            GLint avail = 0;
            glGetQueryObjectiv(qHeadRing[readSlot], GL_QUERY_RESULT_AVAILABLE, &avail);
            if (avail == GL_TRUE) {
                GLuint64 ns = 0;
                glGetQueryObjectui64v(qHeadRing[readSlot], GL_QUERY_RESULT, &ns);
                lastGpuHeadMs = static_cast<double>(ns) / 1.0e6;
                qHeadArmed[readSlot] = false;
                gotAsyncGpuSample = true;
            }
        }
        if (qHairArmed[readSlot]) {
            GLint avail = 0;
            glGetQueryObjectiv(qHairRing[readSlot], GL_QUERY_RESULT_AVAILABLE, &avail);
            if (avail == GL_TRUE) {
                GLuint64 ns = 0;
                glGetQueryObjectui64v(qHairRing[readSlot], GL_QUERY_RESULT, &ns);
                lastGpuHairMs = static_cast<double>(ns) / 1.0e6;
                qHairArmed[readSlot] = false;
            }
        }
        const bool armHairQ = istate.showHair && gResearch.isolateMask == 0 &&
                              (gResearch.hairBsdfMode == 9 || hairRenderer.isLoaded());
        fb::StillView::Step still = fb::StillView::Step::Live;
        {
            const ImGuiIO& io = ImGui::GetIO();
            const auto& R = cc::rendering::features();
            bool touched = stillTouched || io.MouseWheel != 0.0f || io.MouseReleased[0] || io.MouseReleased[1] || io.MouseReleased[2] || !io.InputQueueCharacters.empty();
            for (int k = ImGuiKey_NamedKey_BEGIN; k < ImGuiKey_NamedKey_END && !touched; ++k)
                touched = (k < ImGuiKey_MouseLeft || k > ImGuiKey_MouseWheelY) && ImGui::IsKeyPressed(ImGuiKey(k), false);
            stillTouched = false;
            const bool allowed = ccUi.stillView && ccUiActive && !ccUi.adaptivePerf && cfg.fboWidth == 0 && !guiBenchActive && !liveProf &&
                                 cfg.uiReplayPath.empty() && cfg.screenshotWithUiPath.empty() && camera.photoAspect() <= 0.0f &&
                                 istate.renderMode == 0 && !istate.wireframeOverlay && gDisplayMode == 0 && !gMeshEditOverlay && !ccUi.meshEdit &&
                                 !timeline.playing && !(gBody && gBody->motion.playing) && ccUi.autoBlinkMode == 0 && ccUi.eyeMotion == 0 && !ccUi.timelinePlaying &&
                                 vw > 64 && vh > 64 && !(gFBH && gFBH->busy()) && !dirtyGeometry;
            const bool held = std::max({io.MouseDownDuration[0], io.MouseDownDuration[1], io.MouseDownDuration[2]}) > 0.12f;   // a click keeps the picture
            fb::StateHash H;
            H << camera.viewMatrix() << camera.projectionMatrix(float(vw) / float(std::max(vh, 1))) << vx << vy << vw << vh << fbw << fbh
              << light << matTuning << gResearch.skinGrade << gResearch.eyeGrade << gResearch.lipDental << gResearch.makeup << gResearch.headModel << gResearch.lashSerial
              << istate.showHair << ccUi.backdropMode << ccUi.renderTier << gSceneSerial << fb::studioHistoryVersion()
              << R.shadow.enabled << R.shadow.lightSize << R.shadow.maxPenumbraMm << R.shadow.strength << R.skin.model << R.skin.penumbraScatter << R.skin.scatter << R.skin.scatterWidth
              << R.colour.exactSrgb << R.colour.toneMap;
            if (gFBH) H << gFBH->renderer().contentSerial() << gFBH->quality();
            if (gBody) H << gBody->enabled << gBody->showFloor;
            still = stillView.step(allowed, H.h, held, touched, glfwGetTime());
        }
        const bool armSlot = still == fb::StillView::Step::Live && (!qHeadArmed[qRingIdx] && !qHairArmed[qRingIdx]);
        const GLuint curAsyncHeadQ = armSlot ? qHeadRing[qRingIdx] : 0;
        const GLuint curAsyncHairQ = (armSlot && armHairQ) ? qHairRing[qRingIdx] : 0;
        if (armSlot) {
            qHeadArmed[qRingIdx] = true;
            qHairArmed[qRingIdx] = (curAsyncHairQ != 0);
            qRingIdx = (qRingIdx + 1) % 3;
        }
        const bool sampleGpuTimers = gotAsyncGpuSample;
        auto blitToViewport = [&](GLuint tex) {
            glDisable(GL_SCISSOR_TEST);
            glViewport(vx, vy, vw, vh);
            glDisable(GL_DEPTH_TEST);
            glDepthMask(GL_FALSE);
            glDisable(GL_BLEND);
            if (gResearch.ccBackdropShader && gResearch.ccBackdropShader->id() != 0) {
                if (gResearch.ccBackdropVao == 0) glGenVertexArrays(1, &gResearch.ccBackdropVao);
                glActiveTexture(GL_TEXTURE0);
                glBindTexture(GL_TEXTURE_2D, tex);
                gResearch.ccBackdropShader->use();
                gResearch.ccBackdropShader->setInt("uBackdropMode", 4);
                gResearch.ccBackdropShader->setInt("uBlitTex", 0);
                glBindVertexArray(gResearch.ccBackdropVao);
                glDrawArrays(GL_TRIANGLES, 0, 3);
                glBindVertexArray(0);
            }
            glDepthMask(GL_TRUE);
            glEnable(GL_DEPTH_TEST);
        };
        int renderW = vw, renderH = vh;
        bool useAdapFbo = ccUi.adaptivePerf && vw > 64 && vh > 64 && cfg.fboWidth == 0;
        if (useAdapFbo) {
            if (ccUiActive && (fbw != lastClearedFbw || fbh != lastClearedFbh || fullClearCountdown > 0 || ccUi.showEditFacial || ccUi.showActorMixer || ccUi.showHDFaceControl || ccUi.showRefineFace)) {
                glDisable(GL_SCISSOR_TEST);
                glViewport(0, 0, fbw, fbh);
                glClearColor(0.067f, 0.075f, 0.094f, 1.0f);
                glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
                lastClearedFbw = fbw;
                lastClearedFbh = fbh;
                if (fullClearCountdown > 0) fullClearCountdown--;
            }
            renderW = std::max(64, int(std::lround(float(vw) * ccUi.adaptiveScale)));
            renderH = std::max(64, int(std::lround(float(vh) * ccUi.adaptiveScale)));
            if (adapFbo == 0 || adapW != renderW || adapH != renderH) {
                if (adapFbo) { glDeleteFramebuffers(1, &adapFbo); adapFbo = 0; }
                if (adapColor) { glDeleteTextures(1, &adapColor); adapColor = 0; }
                if (adapDepth) { glDeleteRenderbuffers(1, &adapDepth); adapDepth = 0; }
                glGenFramebuffers(1, &adapFbo);
                glGenTextures(1, &adapColor);
                glGenRenderbuffers(1, &adapDepth);
                glBindFramebuffer(GL_FRAMEBUFFER, adapFbo);
                glBindTexture(GL_TEXTURE_2D, adapColor);
                glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, renderW, renderH, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
                glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, adapColor, 0);
                glBindRenderbuffer(GL_RENDERBUFFER, adapDepth);
                glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, renderW, renderH);
                glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, adapDepth);
                adapW = renderW;
                adapH = renderH;
            }
            glBindFramebuffer(GL_FRAMEBUFFER, adapFbo);
            glDisable(GL_MULTISAMPLE);
            drawScene(renderW, renderH, faceShader, eyeShader, hairShader, camera, meshData, gpuMesh, activeHair,
                      controller, textures, poreNormalTex.get(), light, matTuning,
                      istate.renderMode, istate.wireframeOverlay, cfg.showHead, cfg.showOral,
                      cfg.showEyes, cfg.showLashes, istate.showHair, lastDrawMs, istate.hairPreviewLod,
                      nullptr, nullptr, 0, 0, curAsyncHeadQ, curAsyncHairQ);
            drawOverlays(renderW, renderH);
            glBindFramebuffer(GL_FRAMEBUFFER, 0);
            blitToViewport(adapColor);
            glEnable(GL_MULTISAMPLE);
        } else if (still == fb::StillView::Step::Keep) {
            glDisable(GL_SCISSOR_TEST);
            glViewport(0, 0, fbw, fbh);
            glClearColor(0.067f, 0.075f, 0.094f, 1.0f);
            glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
            blitToViewport(stillView.texture());
        } else if (still == fb::StillView::Step::Refine) {   // one High preview frame, then the live tier's settings back
            const auto t0 = std::chrono::high_resolution_clock::now();
            auto& R = cc::rendering::features();
            const int tier = std::max(ccUi.renderTier, 2), savedRes = R.shadow.resolution;
            const bool savedHD = gResearch.studioHD, savedFastHead = gResearch.useFastHeadShader, savedFastBody = gBody && gBody->fastShading;
            fb::FBHairRenderer::Detail savedHair{};
            if (gFBH) { savedHair = gFBH->renderer().detail(); gFBH->renderer().setDetail(fb::FBHairRenderer::fullDetail()); }
            gResearch.studioHD = true;
            gResearch.useFastHeadShader = false;
            if (gBody) gBody->fastShading = false;
            R.shadow.resolution = std::max(savedRes, cc::rendering::shadowResolutionForTier(tier));
            double ms = 0.0;
            drawScene(vw, vh, faceShader, eyeShader, hairShader, camera, meshData, gpuMesh, activeHair,
                      controller, textures, poreNormalTex.get(), light, matTuning,
                      istate.renderMode, istate.wireframeOverlay, cfg.showHead, cfg.showOral,
                      cfg.showEyes, cfg.showLashes, istate.showHair, ms, istate.hairPreviewLod,
                      nullptr, nullptr, vx, vy, 0, 0);
            stillView.store(vx, vy, vw, vh);
            if (gFBH) gFBH->renderer().setDetail(savedHair);
            gResearch.studioHD = savedHD;
            gResearch.useFastHeadShader = savedFastHead;
            if (gBody) gBody->fastShading = savedFastBody;
            R.shadow.resolution = savedRes;
            glFinish();
            stillView.lastRefineMs = std::chrono::duration<double, std::milli>(std::chrono::high_resolution_clock::now() - t0).count();
        } else {
            drawScene(vw, vh, faceShader, eyeShader, hairShader, camera, meshData, gpuMesh, activeHair,
                      controller, textures, poreNormalTex.get(), light, matTuning,
                      istate.renderMode, istate.wireframeOverlay, cfg.showHead, cfg.showOral,
                      cfg.showEyes, cfg.showLashes, istate.showHair, lastDrawMs, istate.hairPreviewLod,
                      nullptr, nullptr, vx, vy, curAsyncHeadQ, curAsyncHairQ);
            drawOverlays(vw, vh);
        }
        glDisable(GL_SCISSOR_TEST);
        glViewport(0, 0, fbw, fbh);
        perfLap.lap(kPsRender);

        if (!istate.hideUi) {
            auto tUi0 = std::chrono::high_resolution_clock::now();
            ImGui_ImplOpenGL3_NewFrame();
            ImGui_ImplGlfw_NewFrame();
            ImGui::NewFrame();
            fb::uiProbeNewFrame();

            if (!useLegacyUiGlobal) {
                fb::CharacterCreatorContext ccCtx;
                ccCtx.fbWidth = fbw;
                ccCtx.fbHeight = fbh;
                ccCtx.vpX = vx;
                ccCtx.vpY = vy;
                ccCtx.vpW = vw;
                ccCtx.vpH = vh;
                ccCtx.headModel = gResearch.headModel;
                ccCtx.smoothFps = telemetry.meanFps > 0.1 ? telemetry.meanFps : smoothFps;
                ccCtx.meanFps = telemetry.meanFps;
                ccCtx.p50Fps = telemetry.p50Fps;
                ccCtx.fps1PctLow = telemetry.fps1PctLow;
                ccCtx.worstFrameMs = telemetry.worstFrameMs;
                ccCtx.appFrameMs = telemetry.appFrameMs;
                ccCtx.uiMs = lastUiMs;
                ccCtx.cpuSubmitMs = lastDrawMs;
                ccCtx.simMs = lastSimMs;
                ccCtx.gpuHeadMs = lastGpuHeadMs;
                ccCtx.gpuHairMs = lastGpuHairMs;
                ccCtx.peakRssMiB = telemetry.peakRssMiB;
                ccCtx.msaaSamples = ccUi.adaptivePerf ? 1 : cfg.msaaSamples;
                ccCtx.renderW = renderW;
                ccCtx.renderH = renderH;
                ccCtx.frameCount = frameCount;
                ccCtx.lastDrawMs = lastDrawMs;
                ccCtx.lastDeformMs = lastDeformMs;
                ccCtx.lastUploadMs = lastUploadMs;
                ccCtx.glRenderer = glRenderer;
                ccCtx.meshVerts = meshData.restPositions.size();
                ccCtx.meshFaces = meshData.sourceFaces.size();
                ccCtx.fontRegular = studioFontRegular;
                ccCtx.fontSemibold = studioFontSemibold;
                ccCtx.fontTitle = studioFontTitle;
                ccCtx.fontSmall = studioFontSmall;
                ccCtx.fontBold = studioFontBold;
                ccCtx.fontMono = studioFontMono;
                ccCtx.camera = &camera;
                ccCtx.studio = gFBH;
                ccCtx.body = gBody;
                ccCtx.garments = gGarmentEngine;
                {   // Phase 20 Face Mesh editor: (re)built for each loaded head; region map next to the OBJ
                    static fb::MeshEditor meshEd;
                    static std::string meshEdFor;
                    static size_t meshEdN = 0;
                    if (meshEdFor != gHeadObjPath || meshEdN != meshData.restPositions.size()) {
                        std::string rp = gHeadObjPath;
                        const size_t k = rp.rfind("_head.obj");
                        rp = (k != std::string::npos) ? rp.substr(0, k) + "_regions.json" : fs::path(rp).replace_extension("").string() + "_regions.json";
                        if (!fs::exists(rp))   // heads built from a photo share the vertices of a shipped head, and so its region map
                            for (const char* name : {"heads/face5_ohp_regions.json", "heads/girl_ohp_regions.json"}) {
                                const std::string shared = cc::assets::resolve(name).string();
                                std::ifstream in(shared);
                                const auto j = nlohmann::json::parse(in, nullptr, false);
                                if (j.is_object() && j.value("vertex_count", size_t(0)) == meshData.restPositions.size()) { rp = shared; break; }
                            }
                        std::string merr;
                        meshEd.releaseGL();
                        meshEd.init(meshData, rp, merr);
                        meshEd.loadLayer(exprParams.sculpt);
                        meshEd.buildMarkers(meshData.restPositions);
                        ccUi.marker = -1;
                        if (meshEd.hasLandmarks()) {   // the extra rig channels are shaped by this head's landmarks
                            std::array<glm::vec3, 68> lm;
                            for (int l = 0; l < 68; ++l) lm[size_t(l)] = meshEd.landmark(meshData.restPositions, l);
                            controller.buildRigFields(meshData, lm);
                            gWrinkles.build(meshData, lm);
                            evaluateAndUpload(lastDeformMs, lastUploadMs);
                        }
                        if (!merr.empty()) std::cerr << "Face Mesh editor: " << merr << "\n";
                        else std::cout << "Face Mesh editor: " << meshEd.vertexCount() << " vertices, " << meshEd.tris().size() << " triangles, "
                                       << meshEd.regionCount() << " regions, mirror " << int(meshEd.mirrorCoverage() * 100.0f) << "%\n";
                        meshEdFor = gHeadObjPath;
                        meshEdN = meshData.restPositions.size();
                    }
                    gMeshEd = meshEd.ready() ? &meshEd : nullptr;
                    if (gMeshEd && !pendingMarkers.is_null()) {   // from a loaded project: after the head it brought has its own markers
                        meshEd.buildMarkers(meshData.restPositions);
                        ccUi.marker = -1;
                        for (const auto& mj : pendingMarkers) {
                            int i = meshEd.markerIndex(mj.value("id", std::string()));
                            if (i < 0 || meshEd.markers[size_t(i)].v != mj.value("vertex", -1)) i = meshEd.addMarker(mj.value("vertex", -1), mj.value("name", std::string()));
                            if (i >= 0) meshEd.markers[size_t(i)].pinned = mj.value("pinned", false);
                        }
                        pendingMarkers = nullptr;
                    }
                    ccCtx.meshEditor = gMeshEd;
                    ccCtx.meshData = &meshData;
                    ccCtx.headPath = gHeadObjPath;
                    gMeshEditOverlay = ccUi.meshEdit;
                    gDisplayMode = ccUi.displayMode;
                    if (gBody) gBody->clay = (ccUi.displayMode == 1 || ccUi.displayMode == 3);
                }
                previewSvc.setOwner(headSig());   // cards never show a picture of another head (PreviewService.hpp)
                ccCtx.preview = [&](const std::string& slot, bool* stale, int prio, bool queue) -> unsigned {
                    // hairstyle slots are never queued here: each one regrows a groom on this thread (seconds); they
                    // render on "Render style previews" (renderHairPreviews)
                    return previewSvc.get(slot, previewKey(slot), stale, prio, queue && slot.rfind("hair/", 0) != 0);
                };
                ccCtx.renderHairPreviews = [&](const std::vector<std::string>& styles) {
                    for (const auto& st : styles)
                        for (const char* v : {"primary", "front", "side", "rear"}) {
                            const std::string slot = "hair/" + st + "/" + v;
                            if (!previewSvc.has(slot, previewKey(slot))) {
                                bool stale = false;
                                if (!previewSvc.get(slot, previewKey(slot), &stale, 1, false) || stale) hairJobs.push_back({slot, previewKey(slot), 1});
                            }
                        }
                };
                ccCtx.cancelPreviews = [&]() { previewSvc.cancelAll(); hairJobs.clear(); };
                ccCtx.previewPending = int(previewSvc.pending() + hairJobs.size());
                ccCtx.previewHairBatch = hairBatch.active || !hairJobs.empty();
                ccCtx.previewHairStyle = hairBatch.style;
                gPreviewStatus = {int(previewSvc.pending()), int(hairJobs.size()), previewSvc.rendered(), previewSvc.diskHits(), previewSvc.gpuBytes(),
                                  hairBatch.active || !hairJobs.empty(), (finalRoot / "cache" / "previews").string()};
                ccCtx.timeline = &timeline;
                ccCtx.controller = &controller;
                ccCtx.nose = &noseParams;
                ccCtx.expr = &exprParams;
                ccCtx.skin = &gResearch.skinGrade;
                ccCtx.eye = &gResearch.eyeGrade;
                ccCtx.lipDental = &gResearch.lipDental;
                ccCtx.makeup = &gResearch.makeup;
                ccCtx.skinTone = gMakeup.skinTone();
                ccCtx.brow = &gResearch.browParams;
                ccCtx.lash = &gResearch.lashParams;
                ccCtx.lashReady = lashRenderer.ready();
                ccCtx.smile = &gResearch.smile;
                syncShavenSkin(meshData);
                syncGeneratedSkin(textures);
                ccCtx.beard = &gResearch.beardParams;
                ccCtx.beardPhoto = gResearch.hasBeardPhoto ? &gResearch.beardPhoto : nullptr;
                ccCtx.browRenderer = &browRenderer;
                ccCtx.skinBuilder = &skinBuilder;
                ccCtx.generatedSkin = !gGenSkin.skin.empty();
                ccCtx.eyeBuilder = &eyeBuilder;
                ccCtx.partLibrary = &partLibrary;
                ccCtx.lightPresetIdx = &light.presetIdx;
                ccCtx.keyAzDeg = &light.keyAzimuthDeg;
                ccCtx.keyElDeg = &light.keyElevationDeg;
                ccCtx.keyIntensity = &light.keyIntensity;
                ccCtx.fillIntensity = &light.fillIntensity;
                ccCtx.rimIntensity = &light.rimIntensity;
                ccCtx.ambientStrength = &light.ambientStrength;
                ccCtx.keyTint = &light.keyTint;
                ccCtx.fillTint = &light.fillTint;
                ccCtx.rigYawDeg = &light.rigYawDeg;
                ccCtx.bgColor = &gResearch.bgColor;
                ccCtx.renderMode = &istate.renderMode;
                ccCtx.studioHD = &gResearch.studioHD;
                ccCtx.enablePoreNormal = &matTuning.enablePoreNormal;
                ccCtx.enableSSS = &matTuning.enableSSS;
                ccCtx.showHead = &cfg.showHead;
                ccCtx.showOral = &cfg.showOral;
                ccCtx.showEyes = &cfg.showEyes;
                ccCtx.showLashes = &cfg.showLashes;
                ccCtx.showHair = &istate.showHair;
                ccCtx.wireframeOverlay = &istate.wireframeOverlay;
                ccCtx.autoSyncCollider = &gResearch.autoSyncCollider;
                ccCtx.overlayAlpha = &overlayAlpha;
                ccCtx.overlaySplit = &overlaySplit;
                ccCtx.showLandmarks = &showLandmarks;
                ccCtx.activePhotoView = &activePhotoView;
                ccCtx.hasPhotoFront = (photoCams.count("front") > 0);
                ccCtx.hasPhotoLeft = (photoCams.count("left") > 0);
                ccCtx.hasPhotoRight = (photoCams.count("right") > 0);
                ccCtx.hasPhotoBack = (photoCams.count("back") > 0);
                ccCtx.researchScalarMode = &researchScalarMode;
                ccCtx.isolateMask = &gResearch.isolateMask;
                ccCtx.autoBlinkMode = &ccUi.autoBlinkMode;
                if (lastExport.success) {
                    ccCtx.statusBanner = "Exported: " + lastExport.objPath;
                }

                fb::CharacterCreatorActions ccAct;
                ccAct.setBodyCamera = setBodyCamera;
                ccAct.saveTimelineClip = [&]() {
                    fs::path d = finalRoot / "artifacts" / "saved_character";
                    fs::create_directories(d);
                    std::ofstream((d / "timeline_clip.json").string()) << timeline.toJson();
                    if (gFBH) gFBH->status = "Saved clip " + (d / "timeline_clip.json").string();
                };
                ccAct.evaluateWithoutMeshSculpt = [&]() {
                    static fb::FaceMeshData scratch;
                    if (scratch.restPositions.size() != meshData.restPositions.size() || scratch.restPositions != meshData.restPositions) scratch = meshData;
                    fb::ExpressionParams e = exprParams;
                    e.sculpt.meshIdx.clear();
                    e.sculpt.meshDelta.clear();
                    controller.evaluate(scratch, noseParams, e);
                    if (gBody && gBody->ready() && gBody->enabled) gBody->applyNeckWeld(scratch);
                    return scratch.currentPositions;
                };
                ccAct.loadTimelineClip = [&]() {
                    std::ifstream f((finalRoot / "artifacts" / "saved_character" / "timeline_clip.json").string());
                    std::string txt((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
                    if (timeline.fromJson(txt) && applyTimelineNow()) evaluateAndUpload(lastDeformMs, lastUploadMs);
                };
                ccAct.exportGlb = [&](int mode) {
                    fs::path d = finalRoot / "artifacts" / "exports";
                    nlohmann::json rep;
                    const std::string path = (d / (mode == 0 ? "character_redistributable.glb" : "character_research_full.glb")).string();
                    const bool ok = exportCharacterGlb(path, mode, rep);
                    if (gFBH) gFBH->status = ok ? "Exported " + path : "Export failed: " + rep.value("error", std::string());
                };
                ccAct.bodyChanged = [&]() {};
                ccAct.switchSubject = [&](int idx) {
                    if (switchCharacterToSubject(idx)) {
                        dirtyGeometry = false;
                        glm::vec3 c = gFBH ? gFBH->head().C : glm::vec3(0.0f);
                        camera.setOrbitExact(-20.0f, 4.0f, 0.72f, c + glm::vec3(0.0f, -0.036f, 0.010f), 26.5f);
                        activePhotoView.clear();
                    }
                };
                ccAct.applySkinAtlasPreset = [&](int idx) {
                    applySkinAtlasPreset(idx);
                };
                ccAct.loadCustomSkinPath = [&](const std::string& p) {
                    if (p.empty() || !fs::exists(p)) return;
                    if (textures.find(p) == textures.end()) {
                        auto tex = std::make_unique<fb::Texture2D>();
                        std::string terr;
                        if (tex->loadFromFile(p, true, terr)) textures[p] = std::move(tex);
                    }
                    if (textures.find(p) != textures.end()) {
                        gResearch.skinAtlasOverride = p;
                        gResearch.skinGrade.skinAtlasPreset = 4;
                    }
                };
                ccAct.bakeProceduralSkin = [&]() { bakeProceduralSkinNow(); };
                ccAct.bakeProceduralEye = [&]() { bakeProceduralEyeNow(); };
                ccAct.fitCustomPartAsset = [&](const fb::CustomPartAsset& asset) {
                    return fb::applyAndFitCustomPart(asset, ccCtx, ccAct, &ccUi.lockedFields);
                };
                ccAct.applyLightingPreset = [&](int idx) {
                    applyLightingPreset(idx, light);
                    // the soft presets are large lamps: their shadows have wide edges
                    auto& sh = cc::rendering::features().shadow;
                    const cc::rendering::ShadowSettings hard;
                    sh.lightSize = idx >= 7 ? 0.40f : hard.lightSize;
                    sh.maxPenumbraMm = idx >= 7 ? 9.0f : hard.maxPenumbraMm;
                };
                ccAct.setDentalCandidate = [&](int idx) {
                    setDentalCandidate(idx);
                };
                ccAct.syncCollider = [&]() {
                    syncDeformedHeadToHairStudio();
                };
                ccAct.activatePhotoView = [&](const std::string& v) {
                    activatePhotoView(v);
                };
                ccAct.saveBundle = [&]() {
                    if (!gFBH) return;
                    std::string e;
                    fb::ExportReport hExp = fb::ExportManager::exportCurrentAssembly(
                        meshData, noseParams, exprParams, ccUi.bundleDir, "character_head", true);
                    const auto& sc = exprParams.sculpt;
                    const auto& sg = gResearch.skinGrade;
                    const auto& eg = gResearch.eyeGrade;
                    const auto& ld = gResearch.lipDental;
                    const auto& br = gResearch.browParams;
                    nlohmann::json app = {
                        {"light_preset", light.presetIdx},
                        {"backdrop", ccUi.backdropMode},
                        {"head_export_obj", hExp.objPath},
                        {"skin_atlas_override", gResearch.skinAtlasOverride},
                        {"skin_atlas_preset", sg.skinAtlasPreset},
                        {"expr", {
                            {"preset", int(exprParams.preset)},
                            {"smileWeight", exprParams.smileWeight}, {"openSmileWeight", exprParams.openSmileWeight},
                            {"lipPurseWeight", exprParams.lipPurseWeight}, {"speechWeight", exprParams.speechWeight},
                            {"jawAngleDeg", exprParams.jawAngleDeg}, {"eyeYawDeg", exprParams.eyeYawDeg},
                            {"eyePitchDeg", exprParams.eyePitchDeg}, {"eyelidBlink", exprParams.eyelidBlink},
                            {"eyelidBlinkL", exprParams.eyelidBlinkL}, {"eyelidBlinkR", exprParams.eyelidBlinkR},
                            {"browRaise", exprParams.browRaise}, {"browAsym", exprParams.browAsym},
                            {"squintWeight", exprParams.squintWeight}, {"photoFlameWeight", exprParams.photoFlameWeight},
                            {"au", {exprParams.au[0], exprParams.au[1], exprParams.au[2], exprParams.au[3], exprParams.au[4], exprParams.au[5]}}
                        }},
                        {"skin", {
                            {"melaninShift", sg.melaninShift}, {"hemoglobinWarmth", sg.hemoglobinWarmth},
                            {"undertoneShift", sg.undertoneShift}, {"contrast", sg.contrast},
                            {"brightness", sg.brightness}, {"shadowLift", sg.shadowLift},
                            {"roughnessScale", sg.roughnessScale}, {"oiliness", sg.oiliness},
                            {"poreStrength", sg.poreStrength}, {"poreScale", sg.poreScale},
                            {"specScale", sg.specScale}, {"freckleContrast", sg.freckleContrast},
                            {"sssStrength", sg.sssStrength}, {"underEyeConcealer", sg.underEyeConcealer},
                            {"blushStrength", sg.blushStrength},
                            {"blushColor", {sg.blushColor.r, sg.blushColor.g, sg.blushColor.b}},
                            {"noseRedness", sg.noseRedness}, {"bakedBrowShadow", sg.bakedBrowShadow},
                            {"earToneMatch", sg.earToneMatch}, {"earRedness", sg.earRedness},
                            {"earTranslucency", sg.earTranslucency}, {"earCavityAO", sg.earCavityAO},
                            {"vellusSheen", sg.vellusSheen}, {"strainWrinkleGain", sg.strainWrinkleGain},
                            {"microRoughnessBreakup", sg.microRoughnessBreakup},
                            {"subsurfaceTranslucency", sg.subsurfaceTranslucency},
                            {"photoMarks", sg.photoMarks}, {"photoSkin", sg.photoSkin}
                        }},
                        {"eye", {
                            {"irisTint", {eg.irisTint.r, eg.irisTint.g, eg.irisTint.b}},
                            {"irisBrightness", eg.irisBrightness}, {"irisScale", eg.irisScale},
                            {"limbusDarkness", eg.limbusDarkness}, {"corneaWetness", eg.corneaWetness},
                            {"scleraBrightness", eg.scleraBrightness}, {"scleraWarmth", eg.scleraWarmth},
                            {"pupilScale", eg.pupilScale}, {"refractionStrength", eg.refractionStrength},
                            {"lashDarkness", eg.lashDarkness}
                        }},
                        {"lipDental", {
                            {"lipTintColor", {ld.lipTintColor.r, ld.lipTintColor.g, ld.lipTintColor.b}},
                            {"lipTintStrength", ld.lipTintStrength}, {"lipRoughness", ld.lipRoughness},
                            {"lipCreaseDepth", ld.lipCreaseDepth}, {"lipWetline", ld.lipWetline},
                            {"teethWhiteness", ld.teethWhiteness}, {"teethGloss", ld.teethGloss},
                            {"gumPinkness", ld.gumPinkness}, {"oral", fb::oralToJson(ld)}
                        }},
                        {"makeup", fb::makeupToJson(gResearch.makeup)},
                        {"brow", {
                            {"enabled", br.enabled}, {"preset", br.preset}, {"density", br.density},
                            {"thickness", br.thickness}, {"archHeight", br.archHeight}, {"archPeakPos", br.archPeakPos},
                            {"innerSlant", br.innerSlant}, {"tailLength", br.tailLength}, {"hairLengthMm", br.hairLengthMm},
                            {"widthScale", br.widthScale}, {"taper", br.taper}, {"clumping", br.clumping},
                            {"messiness", br.messiness}, {"verticalOffsetMm", br.verticalOffsetMm},
                            {"eumelanin", br.eumelanin}, {"pheomelanin", br.pheomelanin},
                            {"tintColor", {br.tintColor.r, br.tintColor.g, br.tintColor.b}},
                            {"tintMix", br.tintMix}, {"photoShape", br.photoShape}, {"curve", br.curve}, {"lift", br.lift}, {"strays", br.strays}
                        }},
                        {"lashes", [&] {
                            const auto& lp = gResearch.lashParams;
                            nlohmann::json lj = {{"enabled", lp.enabled}, {"style", fb::lashStyles()[size_t(lp.style)].id}, {"dyeColor", {lp.dyeColor.r, lp.dyeColor.g, lp.dyeColor.b}}};
                            for (const auto& f : fb::kLashFields) lj[f.id] = lp.*(f.ptr);
                            return lj;
                        }()},
                        {"smile_style", [&] {
                            nlohmann::json sj = nlohmann::json::object();
                            for (const auto& f : fb::kSmileFields) sj[f.id] = gResearch.smile.*(f.ptr);
                            return sj;
                        }()},
                        {"beard", [&] {
                            nlohmann::json bj = {{"enabled", gResearch.beardParams.enabled}, {"preset", gResearch.beardParams.preset}};
                            for (const auto& f : fb::beardFields()) bj[f.name] = gResearch.beardParams.*(f.ptr);
                            if (gResearch.beardParams.paint && !gResearch.beardParams.paint->empty()) bj["paint"] = gResearch.beardParams.paint->toArray();
                            return bj;
                        }()},
                        {"hairVisible", istate.showHair},   // hair.set_bald / bald photo: part of the character
                        {"sculpt", {
                            {"headWidthMm", sc.headWidthMm}, {"craniumHeightMm", sc.craniumHeightMm},
                            {"templeWidthMm", sc.templeWidthMm}, {"cheekboneProminenceMm", sc.cheekboneProminenceMm},
                            {"cheekFullnessMm", sc.cheekFullnessMm}, {"jawWidthMm", sc.jawWidthMm},
                            {"jawlineDefinition", sc.jawlineDefinition}, {"chinProjectionMm", sc.chinProjectionMm},
                            {"chinHeightMm", sc.chinHeightMm}, {"chinWidthMm", sc.chinWidthMm},
                            {"earProtrusionDeg", sc.earProtrusionDeg}, {"earSizePct", sc.earSizePct},
                            {"earVerticalMm", sc.earVerticalMm}, {"earTiltDeg", sc.earTiltDeg},
                            {"earLobeSizePct", sc.earLobeSizePct}, {"earHelixFlareMm", sc.earHelixFlareMm},
                            {"earCartilageRelief", sc.earCartilageRelief}, {"eyeSizePct", sc.eyeSizePct},
                            {"eyeDepthMm", sc.eyeDepthMm}, {"canthalTiltDeg", sc.canthalTiltDeg},
                            {"interpupillaryMm", sc.interpupillaryMm}, {"upperLidFoldMm", sc.upperLidFoldMm},
                            {"tearTroughSmooth", sc.tearTroughSmooth}, {"mouthWidthMm", sc.mouthWidthMm},
                            {"upperLipVolume", sc.upperLipVolume}, {"lowerLipVolume", sc.lowerLipVolume},
                            {"cupidsBow", sc.cupidsBow}, {"lipCornerLiftMm", sc.lipCornerLiftMm},
                            {"philtrumDepthMm", sc.philtrumDepthMm},
                            {"teethSizePct", sc.teethSizePct}, {"teethLengthPct", sc.teethLengthPct}, {"teethArchWidthMm", sc.teethArchWidthMm},
                            {"teethUpperProtrusionMm", sc.teethUpperProtrusionMm}, {"teethLowerProtrusionMm", sc.teethLowerProtrusionMm},
                            {"teethWorn", sc.teethWorn}, {"teethLowerShiftMm", sc.teethLowerShiftMm}, {"teethGapMm", sc.teethGapMm}, {"teethCrowding", sc.teethCrowding}, {"teethCanineMm", sc.teethCanineMm}, {"teethGumLineMm", sc.teethGumLineMm},
                            {"teethSpacingMm", sc.teethSpacingMm}, {"teethFrontPairMm", sc.teethFrontPairMm}, {"teethRoundness", sc.teethRoundness}, {"teethOverbiteMm", sc.teethOverbiteMm}, {"teethUpperShiftMm", sc.teethUpperShiftMm}, {"teethUpperDropMm", sc.teethUpperDropMm}
                        }},
                        {"nose", {
                            {"bridgeHeightMm", noseParams.bridgeHeightMm}, {"bridgeWidthMm", noseParams.bridgeWidthMm},
                            {"dorsumCurvatureMm", noseParams.dorsumCurvatureMm}, {"tipProjectionMm", noseParams.tipProjectionMm},
                            {"tipRotationDeg", noseParams.tipRotationDeg}, {"tipWidthMm", noseParams.tipWidthMm},
                            {"alarWidthMm", noseParams.alarWidthMm}, {"alarFlareMm", noseParams.alarFlareMm},
                            {"nostrilWidthMm", noseParams.nostrilWidthMm}, {"nostrilOrientationDeg", noseParams.nostrilOrientationDeg},
                            {"columellaProjectionMm", noseParams.columellaProjectionMm}, {"nostrilDepthOffsetMm", noseParams.nostrilDepthOffsetMm}
                        }}
                    };
                    if (gBody) { std::string bj; gBody->toJson(bj); app["body"] = nlohmann::json::parse(bj); }
                    if (gGarmentEngine) app["garment_document"] = gGarmentEngine->documentJson();   // Phase 19 (clo3d schema v4)
                    app["timeline"] = nlohmann::json::parse(timeline.toJson());
                    {   // Face Mesh editor layer: sparse rest-frame offsets (metres) by OBJ vertex index
                        nlohmann::json idx = nlohmann::json::array(), delta = nlohmann::json::array();
                        for (size_t k = 0; k < sc.meshIdx.size() && k < sc.meshDelta.size(); ++k) {
                            idx.push_back(sc.meshIdx[k]);
                            delta.push_back({sc.meshDelta[k].x, sc.meshDelta[k].y, sc.meshDelta[k].z});
                        }
                        app["mesh_sculpt"] = {{"vertex_count", meshData.restPositions.size()}, {"idx", idx}, {"delta_m", delta}};
                    }
                    {   // facial expression state (FACS, smile, brows, blink, gaze, jaw, visemes)
                        nlohmann::json fx = nlohmann::json::array();
                        for (float v : exprParams.facs) fx.push_back(v);
                        app["expr_state"] = {{"preset", int(exprParams.preset)}, {"photoFlameWeight", exprParams.photoFlameWeight},
                                             {"smile", exprParams.smileWeight}, {"openSmile", exprParams.openSmileWeight},
                                             {"purse", exprParams.lipPurseWeight}, {"speech", exprParams.speechWeight},
                                             {"jaw", exprParams.jawAngleDeg}, {"browRaise", exprParams.browRaise}, {"browAsym", exprParams.browAsym},
                                             {"squint", exprParams.squintWeight}, {"blink", exprParams.eyelidBlink}, {"blinkL", exprParams.eyelidBlinkL},
                                             {"blinkR", exprParams.eyelidBlinkR}, {"eyeYaw", exprParams.eyeYawDeg}, {"eyePitch", exprParams.eyePitchDeg},
                                             {"facs", fx}, {"facsL", exprParams.facsL}, {"facsR", exprParams.facsR}, {"wrinkle", exprParams.wrinkle},
                                             {"wrinkleAuto", exprParams.wrinkleAuto}, {"jawShiftX", exprParams.jawShiftX}, {"jawForward", exprParams.jawForward},
                                             {"headYaw", exprParams.headYawDeg}, {"headPitch", exprParams.headPitchDeg}, {"headRoll", exprParams.headRollDeg}};
                        nlohmann::json rx = nlohmann::json::object();
                        for (int k = 0; k < fb::kRxCount; ++k) if (exprParams.rigx[k] != 0.0f) rx[fb::kRigXName[k]] = exprParams.rigx[k];
                        app["expr_state"]["rigx"] = rx;
                    }
                    {   // a photo-built head: the build folder is shared (the next build overwrites it), so the project keeps
                        // its own copy (head, rig, textures, fit report) and reload adopts it before the rest is restored
                        std::string pm = savePhotoHeadCopy(ccUi.bundleDir);
                        if (!pm.empty()) app["photo_head_meta"] = pm;
                    }
                    if (gMeshEd) {   // markers the user added or pinned
                        nlohmann::json mk = nlohmann::json::array();
                        for (const auto& m : gMeshEd->markers) if (m.custom || m.pinned) mk.push_back({{"id", m.id}, {"name", m.name}, {"vertex", m.v}, {"pinned", m.pinned}});
                        app["face_markers"] = mk;
                    }
                    app["face_detail"] = {
                        {"mode", int(gFaceDetail.mode)},
                        {"strength", gFaceDetail.strength},
                        {"expression_override", gFaceDetail.expressionOverride},
                        {"bundle_dir", gFaceDetail.bundleDir}
                    };
                    gFBH->status = (hExp.success && gFBH->saveBundle(ccUi.bundleDir, app, e, cfg.commercialExport))
                                 ? std::string("Saved ") + ccUi.bundleDir : "Save failed: " + e;
                };
                ccAct.loadBundle = [&]() {
                    if (!gFBH) return;
                    std::string e;
                    nlohmann::json app;
                    try {   // re-adopt the project's photo head first (the bundle refuses a different head)
                        std::ifstream cf(fs::path(ccUi.bundleDir) / "character.json");
                        if (cf) {
                            const nlohmann::json cj = nlohmann::json::parse(cf);
                            const std::string pm = cj.contains("app") ? cj["app"].value("photo_head_meta", std::string()) : std::string();
                            if (!pm.empty() && fs::exists(pm) && !loadPhotoMetaResult(pm)) { gFBH->status = "Reload refused: the project's photo head did not load"; return; }
                        }
                    } catch (...) {}
                    if (!gFBH->loadBundle(ccUi.bundleDir, app, e)) {
                        gFBH->status = "Reload refused: " + e;
                        return;
                    }
                    auto restorePreset = [](const nlohmann::json& j, fb::ExpressionPreset fallback) {
                        const int p = j.value("preset", int(fallback));
                        return p >= int(fb::ExpressionPreset::Neutral) && p <= int(fb::ExpressionPreset::PhotoMatchFLAME)
                             ? static_cast<fb::ExpressionPreset>(p) : fallback;
                    };
                    ccAct.applyLightingPreset(app.value("light_preset", light.presetIdx));     // with the width of its shadows
                    ccUi.backdropMode = std::clamp(app.value("backdrop", ccUi.backdropMode), 0, 4);
                    if (gBody && app.contains("body")) gBody->fromJson(app["body"].dump());
                    if (gGarmentEngine && app.contains("garment_document")) {
                        std::string ge;
                        if (gGarmentEngine->loadDocumentJson(app["garment_document"], ge)) {
                            if (gBody) gGarmentEngine->setBetas(gBody->shape.betas);
                            gGarmentEngine->requestFit("project loaded", "final");
                        } else gFBH->status = "Garment document refused: " + ge;
                    }
                    timeline.forgetRest();
                    if (app.contains("timeline")) timeline.fromJson(app["timeline"].dump());
                    if (app.contains("expr_state")) {
                        const auto& e = app["expr_state"];
                        exprParams.preset = restorePreset(e, exprParams.preset);
                        exprParams.photoFlameWeight = std::clamp(e.value("photoFlameWeight", exprParams.photoFlameWeight), 0.0f, 1.0f);
                        exprParams.smileWeight = e.value("smile", 0.0f); exprParams.openSmileWeight = e.value("openSmile", 0.0f);
                        exprParams.lipPurseWeight = e.value("purse", 0.0f); exprParams.speechWeight = e.value("speech", 0.0f);
                        exprParams.jawAngleDeg = e.value("jaw", 0.0f); exprParams.browRaise = e.value("browRaise", 0.0f);
                        exprParams.browAsym = e.value("browAsym", 0.0f); exprParams.squintWeight = e.value("squint", 0.0f);
                        exprParams.eyelidBlink = e.value("blink", 0.0f); exprParams.eyelidBlinkL = e.value("blinkL", 0.0f);
                        exprParams.eyelidBlinkR = e.value("blinkR", 0.0f); exprParams.eyeYawDeg = e.value("eyeYaw", 0.0f);
                        exprParams.eyePitchDeg = e.value("eyePitch", 0.0f);
                        exprParams.jawShiftX = e.value("jawShiftX", 0.0f); exprParams.jawForward = e.value("jawForward", 0.0f);
                        exprParams.headYawDeg = e.value("headYaw", 0.0f); exprParams.headPitchDeg = e.value("headPitch", 0.0f); exprParams.headRollDeg = e.value("headRoll", 0.0f);
                        exprParams.wrinkleAuto = e.value("wrinkleAuto", 1.0f);
                        auto arr = [&](const char* k, float* to, size_t n) { for (size_t i = 0; i < n; ++i) to[i] = e.contains(k) && e[k].size() == n ? e[k][i].get<float>() : 0.0f; };
                        arr("facsL", exprParams.facsL, 20); arr("facsR", exprParams.facsR, 20); arr("wrinkle", exprParams.wrinkle, fb::kWrinkleRegions);
                        for (int k = 0; k < fb::kRxCount; ++k) exprParams.rigx[k] = e.contains("rigx") ? e["rigx"].value(fb::kRigXName[k], 0.0f) : 0.0f;
                        if (e.contains("facs") && e["facs"].size() == 20) for (int k = 0; k < 20; ++k) exprParams.facs[k] = e["facs"][size_t(k)];
                    }
                    if (app.contains("face_detail") && app["face_detail"].is_object()) {
                        const auto& fd = app["face_detail"];
                        const std::string savedDir = fd.value("bundle_dir", std::string());
                        if (!gFaceDetail.valid() && !savedDir.empty() && fs::exists(savedDir)) {
                            gFaceDetail.loadFromDir(savedDir, gHeadObjPath);
                        }
                        const int dm = fd.value("mode", int(gFaceDetail.mode));
                        if (dm >= int(fb::FaceDetailMode::Disabled) && dm <= int(fb::FaceDetailMode::Combined))
                            gFaceDetail.mode = static_cast<fb::FaceDetailMode>(dm);
                        gFaceDetail.strength = std::clamp(fd.value("strength", gFaceDetail.strength), 0.0f, 1.0f);
                        gFaceDetail.expressionOverride = fd.value("expression_override", gFaceDetail.expressionOverride);
                        if (gFaceDetail.expressionOverride >= 0.0f)
                            gFaceDetail.expressionOverride = std::clamp(gFaceDetail.expressionOverride, 0.0f, 1.0f);
                    }
                    int ap = app.value("skin_atlas_preset", gResearch.skinGrade.skinAtlasPreset);
                    std::string customAt = app.value("skin_atlas_override", std::string());
                    if (ap == 4 && !customAt.empty() && fs::exists(customAt)) {
                        ccAct.loadCustomSkinPath(customAt);
                    } else {
                        applySkinAtlasPreset(ap);
                    }
                    if (app.contains("skin")) {
                        const auto& s = app["skin"];
                        auto& sg = gResearch.skinGrade;
                        sg.melaninShift = s.value("melaninShift", sg.melaninShift);
                        sg.hemoglobinWarmth = s.value("hemoglobinWarmth", sg.hemoglobinWarmth);
                        sg.undertoneShift = s.value("undertoneShift", sg.undertoneShift);
                        sg.contrast = s.value("contrast", sg.contrast);
                        sg.brightness = s.value("brightness", sg.brightness);
                        sg.shadowLift = s.value("shadowLift", sg.shadowLift);
                        sg.roughnessScale = s.value("roughnessScale", sg.roughnessScale);
                        sg.oiliness = s.value("oiliness", sg.oiliness);
                        sg.poreStrength = s.value("poreStrength", sg.poreStrength);
                        sg.poreScale = s.value("poreScale", sg.poreScale);
                        sg.specScale = s.value("specScale", sg.specScale);
                        sg.freckleContrast = s.value("freckleContrast", sg.freckleContrast);
                        sg.sssStrength = s.value("sssStrength", sg.sssStrength);
                        sg.underEyeConcealer = s.value("underEyeConcealer", sg.underEyeConcealer);
                        sg.blushStrength = s.value("blushStrength", sg.blushStrength);
                        if (s.contains("blushColor") && s["blushColor"].size() == 3)
                            sg.blushColor = glm::vec3(s["blushColor"][0], s["blushColor"][1], s["blushColor"][2]);
                        sg.noseRedness = s.value("noseRedness", sg.noseRedness);
                        sg.bakedBrowShadow = s.value("bakedBrowShadow", sg.bakedBrowShadow);
                        sg.earToneMatch = s.value("earToneMatch", sg.earToneMatch);
                        sg.earRedness = s.value("earRedness", sg.earRedness);
                        sg.earTranslucency = s.value("earTranslucency", sg.earTranslucency);
                        sg.earCavityAO = s.value("earCavityAO", sg.earCavityAO);
                        sg.vellusSheen = s.value("vellusSheen", sg.vellusSheen);
                        sg.strainWrinkleGain = s.value("strainWrinkleGain", sg.strainWrinkleGain);
                        sg.microRoughnessBreakup = s.value("microRoughnessBreakup", sg.microRoughnessBreakup);
                        sg.subsurfaceTranslucency = s.value("subsurfaceTranslucency", sg.subsurfaceTranslucency);
                        sg.photoMarks = s.value("photoMarks", sg.photoMarks);
                        sg.photoSkin = s.value("photoSkin", sg.photoSkin);
                    }
                    if (app.contains("eye")) {
                        const auto& ej = app["eye"];
                        auto& eg = gResearch.eyeGrade;
                        if (ej.contains("irisTint") && ej["irisTint"].size() == 3)
                            eg.irisTint = glm::vec3(ej["irisTint"][0], ej["irisTint"][1], ej["irisTint"][2]);
                        eg.irisBrightness = ej.value("irisBrightness", eg.irisBrightness);
                        eg.irisScale = ej.value("irisScale", eg.irisScale);
                        eg.limbusDarkness = ej.value("limbusDarkness", eg.limbusDarkness);
                        eg.corneaWetness = ej.value("corneaWetness", eg.corneaWetness);
                        eg.scleraBrightness = ej.value("scleraBrightness", eg.scleraBrightness);
                        eg.scleraWarmth = ej.value("scleraWarmth", eg.scleraWarmth);
                        eg.pupilScale = ej.value("pupilScale", eg.pupilScale);
                        eg.refractionStrength = ej.value("refractionStrength", eg.refractionStrength);
                        eg.lashDarkness = ej.value("lashDarkness", eg.lashDarkness);
                    }
                    if (app.contains("lipDental")) {
                        const auto& lj = app["lipDental"];
                        auto& ld = gResearch.lipDental;
                        if (lj.contains("lipTintColor") && lj["lipTintColor"].size() == 3)
                            ld.lipTintColor = glm::vec3(lj["lipTintColor"][0], lj["lipTintColor"][1], lj["lipTintColor"][2]);
                        ld.lipTintStrength = lj.value("lipTintStrength", ld.lipTintStrength);
                        ld.lipRoughness = lj.value("lipRoughness", ld.lipRoughness);
                        ld.lipCreaseDepth = lj.value("lipCreaseDepth", ld.lipCreaseDepth);
                        ld.lipWetline = lj.value("lipWetline", ld.lipWetline);
                        ld.teethWhiteness = lj.value("teethWhiteness", ld.teethWhiteness);
                        ld.teethGloss = lj.value("teethGloss", ld.teethGloss);
                        ld.gumPinkness = lj.value("gumPinkness", ld.gumPinkness);
                        fb::oralFromJson(lj.value("oral", nlohmann::json::object()), ld);
                    }
                    if (app.contains("brow")) {
                        const auto& bj = app["brow"];
                        auto& br = gResearch.browParams;
                        br.enabled = bj.value("enabled", br.enabled);
                        br.preset = bj.value("preset", br.preset);
                        br.density = bj.value("density", br.density);
                        br.thickness = bj.value("thickness", br.thickness);
                        br.archHeight = bj.value("archHeight", br.archHeight);
                        br.archPeakPos = bj.value("archPeakPos", br.archPeakPos);
                        br.innerSlant = bj.value("innerSlant", br.innerSlant);
                        br.tailLength = bj.value("tailLength", br.tailLength);
                        br.hairLengthMm = bj.value("hairLengthMm", br.hairLengthMm);
                        br.widthScale = bj.value("widthScale", br.widthScale);
                        br.taper = bj.value("taper", br.taper);
                        br.clumping = bj.value("clumping", br.clumping);
                        br.messiness = bj.value("messiness", br.messiness);
                        br.verticalOffsetMm = bj.value("verticalOffsetMm", br.verticalOffsetMm);
                        br.eumelanin = bj.value("eumelanin", br.eumelanin);
                        br.pheomelanin = bj.value("pheomelanin", br.pheomelanin);
                        if (bj.contains("tintColor") && bj["tintColor"].size() == 3)
                            br.tintColor = glm::vec3(bj["tintColor"][0], bj["tintColor"][1], bj["tintColor"][2]);
                        br.tintMix = bj.value("tintMix", br.tintMix);
                        br.photoShape = bj.value("photoShape", br.photoShape);
                        br.curve = bj.value("curve", br.curve);
                        br.lift = bj.value("lift", br.lift);
                        br.strays = bj.value("strays", br.strays);
                    }
                    {   // facial hair; a project without one is clean shaven
                        auto& bp = gResearch.beardParams;
                        bp = fb::FBBeardParams{};
                        if (app.contains("beard")) {
                            const auto& bj = app["beard"];
                            bp.enabled = bj.value("enabled", false);
                            bp.preset = bj.value("preset", 0);
                            for (const auto& f : fb::beardFields()) bp.*(f.ptr) = bj.value(f.name, bp.*(f.ptr));
                            if (bj.contains("paint")) bp.paint = fb::BeardPaint::fromArray(bj["paint"].get<std::vector<float>>());
                        }
                    }
                    istate.showHair = app.value("hairVisible", true);   // older projects: hair shown
                    gPhotoHairVisibleRequest = -1;   // the saved state wins over the re-adopted photo head's bald flag
                    {   // Face Mesh editor layer; a project without one clears any sculpt of the current session
                        auto& sc = exprParams.sculpt;
                        sc.meshIdx.clear();
                        sc.meshDelta.clear();
                        const auto& ms = app.value("mesh_sculpt", nlohmann::json::object());
                        const size_t nV = meshData.restPositions.size();
                        if (ms.value("vertex_count", size_t(0)) != nV && ms.contains("idx")) {
                            gFBH->status = "Mesh sculpt skipped: it was made on a head with a different vertex count";
                        } else if (ms.contains("idx") && ms.contains("delta_m") && ms["idx"].size() == ms["delta_m"].size()) {
                            for (size_t k = 0; k < ms["idx"].size(); ++k) {
                                const uint32_t vi = ms["idx"][k].get<uint32_t>();
                                const auto& d = ms["delta_m"][k];
                                if (vi >= nV || !d.is_array() || d.size() != 3) continue;
                                sc.meshIdx.push_back(vi);
                                sc.meshDelta.push_back(glm::vec3(d[0].get<float>(), d[1].get<float>(), d[2].get<float>()));
                            }
                        }
                        if (gMeshEd) gMeshEd->loadLayer(sc);
                        pendingMarkers = app.contains("face_markers") && app["face_markers"].is_array() ? app["face_markers"] : nlohmann::json::array();
                    }
                    if (app.contains("sculpt")) {
                        const auto& scj = app["sculpt"];
                        auto& sc = exprParams.sculpt;
                        sc.headWidthMm = scj.value("headWidthMm", sc.headWidthMm);
                        sc.craniumHeightMm = scj.value("craniumHeightMm", sc.craniumHeightMm);
                        sc.templeWidthMm = scj.value("templeWidthMm", sc.templeWidthMm);
                        sc.cheekboneProminenceMm = scj.value("cheekboneProminenceMm", sc.cheekboneProminenceMm);
                        sc.cheekFullnessMm = scj.value("cheekFullnessMm", sc.cheekFullnessMm);
                        sc.jawWidthMm = scj.value("jawWidthMm", sc.jawWidthMm);
                        sc.jawlineDefinition = scj.value("jawlineDefinition", sc.jawlineDefinition);
                        sc.chinProjectionMm = scj.value("chinProjectionMm", sc.chinProjectionMm);
                        sc.chinHeightMm = scj.value("chinHeightMm", sc.chinHeightMm);
                        sc.chinWidthMm = scj.value("chinWidthMm", sc.chinWidthMm);
                        sc.earProtrusionDeg = scj.value("earProtrusionDeg", sc.earProtrusionDeg);
                        sc.earSizePct = scj.value("earSizePct", sc.earSizePct);
                        sc.earVerticalMm = scj.value("earVerticalMm", sc.earVerticalMm);
                        sc.earTiltDeg = scj.value("earTiltDeg", sc.earTiltDeg);
                        sc.earLobeSizePct = scj.value("earLobeSizePct", sc.earLobeSizePct);
                        sc.earHelixFlareMm = scj.value("earHelixFlareMm", sc.earHelixFlareMm);
                        sc.earCartilageRelief = scj.value("earCartilageRelief", sc.earCartilageRelief);
                        sc.eyeSizePct = scj.value("eyeSizePct", sc.eyeSizePct);
                        sc.eyeDepthMm = scj.value("eyeDepthMm", sc.eyeDepthMm);
                        sc.canthalTiltDeg = scj.value("canthalTiltDeg", sc.canthalTiltDeg);
                        sc.interpupillaryMm = scj.value("interpupillaryMm", sc.interpupillaryMm);
                        sc.upperLidFoldMm = scj.value("upperLidFoldMm", sc.upperLidFoldMm);
                        sc.tearTroughSmooth = scj.value("tearTroughSmooth", sc.tearTroughSmooth);
                        sc.mouthWidthMm = scj.value("mouthWidthMm", sc.mouthWidthMm);
                        sc.upperLipVolume = scj.value("upperLipVolume", sc.upperLipVolume);
                        sc.lowerLipVolume = scj.value("lowerLipVolume", sc.lowerLipVolume);
                        sc.cupidsBow = scj.value("cupidsBow", sc.cupidsBow);
                        sc.lipCornerLiftMm = scj.value("lipCornerLiftMm", sc.lipCornerLiftMm);
                        sc.philtrumDepthMm = scj.value("philtrumDepthMm", sc.philtrumDepthMm);
                        sc.teethSizePct = scj.value("teethSizePct", sc.teethSizePct);
                        sc.teethLengthPct = scj.value("teethLengthPct", sc.teethLengthPct);
                        sc.teethArchWidthMm = scj.value("teethArchWidthMm", sc.teethArchWidthMm);
                        sc.teethUpperProtrusionMm = scj.value("teethUpperProtrusionMm", sc.teethUpperProtrusionMm);
                        sc.teethLowerProtrusionMm = scj.value("teethLowerProtrusionMm", sc.teethLowerProtrusionMm);
                        sc.teethWorn = scj.value("teethWorn", 0.0f);
                        sc.teethLowerShiftMm = scj.value("teethLowerShiftMm", 0.0f);
                        sc.teethGapMm = scj.value("teethGapMm", 0.0f);
                        sc.teethCrowding = scj.value("teethCrowding", 0.0f);
                        sc.teethCanineMm = scj.value("teethCanineMm", 0.0f);
                        sc.teethGumLineMm = scj.value("teethGumLineMm", 0.0f);
                        sc.teethSpacingMm = scj.value("teethSpacingMm", 0.0f);
                        sc.teethFrontPairMm = scj.value("teethFrontPairMm", 0.0f);
                        sc.teethRoundness = scj.value("teethRoundness", 0.0f);
                        sc.teethOverbiteMm = scj.value("teethOverbiteMm", 0.0f);
                        sc.teethUpperShiftMm = scj.value("teethUpperShiftMm", 0.0f);
                        sc.teethUpperDropMm = scj.value("teethUpperDropMm", 0.0f);
                    }
                    if (app.contains("lashes") && app["lashes"].is_object()) {
                        const auto& lj = app["lashes"];
                        fb::FBLashParams lp;
                        lp.enabled = lj.value("enabled", true);
                        const int st = fb::lashStyleIndex(lj.value("style", std::string("natural")));
                        lp.style = std::max(0, st);
                        for (const auto& f : fb::kLashFields) lp.*(f.ptr) = std::clamp(lj.value(f.id, lp.*(f.ptr)), f.lo, f.hi);
                        if (lj.contains("dyeColor") && lj["dyeColor"].size() == 3) for (int k = 0; k < 3; ++k) lp.dyeColor[k] = std::clamp(lj["dyeColor"][size_t(k)].get<float>(), 0.0f, 1.0f);
                        gResearch.lashParams = lp;
                    }
                    gResearch.makeup = fb::makeupFromJson(app.value("makeup", nlohmann::json::object()));   // none in files from before
                    if (app.contains("smile_style") && app["smile_style"].is_object())
                        for (const auto& f : fb::kSmileFields) gResearch.smile.*(f.ptr) = std::clamp(app["smile_style"].value(f.id, 0.0f), f.lo, f.hi);
                    if (app.contains("nose")) {
                        const auto& nj = app["nose"];
                        noseParams.bridgeHeightMm = nj.value("bridgeHeightMm", noseParams.bridgeHeightMm);
                        noseParams.bridgeWidthMm = nj.value("bridgeWidthMm", noseParams.bridgeWidthMm);
                        noseParams.dorsumCurvatureMm = nj.value("dorsumCurvatureMm", noseParams.dorsumCurvatureMm);
                        noseParams.tipProjectionMm = nj.value("tipProjectionMm", noseParams.tipProjectionMm);
                        noseParams.tipRotationDeg = nj.value("tipRotationDeg", noseParams.tipRotationDeg);
                        noseParams.tipWidthMm = nj.value("tipWidthMm", noseParams.tipWidthMm);
                        noseParams.alarWidthMm = nj.value("alarWidthMm", noseParams.alarWidthMm);
                        noseParams.alarFlareMm = nj.value("alarFlareMm", noseParams.alarFlareMm);
                        noseParams.nostrilWidthMm = nj.value("nostrilWidthMm", noseParams.nostrilWidthMm);
                        noseParams.nostrilOrientationDeg = nj.value("nostrilOrientationDeg", noseParams.nostrilOrientationDeg);
                        noseParams.columellaProjectionMm = nj.value("columellaProjectionMm", noseParams.columellaProjectionMm);
                        noseParams.nostrilDepthOffsetMm = nj.value("nostrilDepthOffsetMm", noseParams.nostrilDepthOffsetMm);
                    }
                    if (app.contains("expr")) {
                        const auto& ex = app["expr"];
                        exprParams.preset = restorePreset(ex, exprParams.preset);
                        exprParams.smileWeight = ex.value("smileWeight", exprParams.smileWeight);
                        exprParams.openSmileWeight = ex.value("openSmileWeight", exprParams.openSmileWeight);
                        exprParams.lipPurseWeight = ex.value("lipPurseWeight", exprParams.lipPurseWeight);
                        exprParams.speechWeight = ex.value("speechWeight", exprParams.speechWeight);
                        exprParams.jawAngleDeg = ex.value("jawAngleDeg", exprParams.jawAngleDeg);
                        exprParams.eyeYawDeg = ex.value("eyeYawDeg", exprParams.eyeYawDeg);
                        exprParams.eyePitchDeg = ex.value("eyePitchDeg", exprParams.eyePitchDeg);
                        exprParams.eyelidBlink = ex.value("eyelidBlink", exprParams.eyelidBlink);
                        exprParams.eyelidBlinkL = ex.value("eyelidBlinkL", exprParams.eyelidBlinkL);
                        exprParams.eyelidBlinkR = ex.value("eyelidBlinkR", exprParams.eyelidBlinkR);
                        exprParams.browRaise = ex.value("browRaise", exprParams.browRaise);
                        exprParams.browAsym = ex.value("browAsym", exprParams.browAsym);
                        exprParams.squintWeight = ex.value("squintWeight", exprParams.squintWeight);
                        exprParams.photoFlameWeight = std::clamp(ex.value("photoFlameWeight", exprParams.photoFlameWeight), 0.0f, 1.0f);
                        if (ex.contains("au") && ex["au"].is_array() && ex["au"].size() == 6) {
                            for (int k = 0; k < 6; ++k) exprParams.au[k] = ex["au"][k].get<float>();
                        }
                    }
                    evaluateAndUpload(lastDeformMs, lastUploadMs);
                    browRenderer.rebuildAndUpload(meshData, controller.leftEyeCenter(), controller.rightEyeCenter(), gResearch.browParams);
                };
                ccAct.exportObj = [&]() {
                    istate.triggerExport = true;
                };
                ccAct.saveScreenshot = [&]() {
                    fs::path shotDir = finalRoot / "artifacts" / "studio_v2";
                    fs::create_directories(shotDir);
                    std::string sp = (shotDir / ("shot_" + std::to_string(frameCount) + ".png")).string();
                    saveFramebufferPNG(sp, fbw, fbh);
                    if (gFBH) gFBH->status = "Saved screenshot: " + sp;
                };
                ccAct.captureStill = [&]() {   // the Render tab button was unwired (P15 decorative control)
                    fs::path shotDir = finalRoot / "artifacts" / "studio_v2";
                    fs::create_directories(shotDir);
                    std::string sp = (shotDir / ("still_" + std::to_string(frameCount) + ".png")).string();
                    saveFramebufferPNG(sp, fbw, fbh);
                    std::printf("Still captured: %s\n", sp.c_str());
                    if (gFBH) gFBH->status = "Saved still: " + sp;
                };
                ccAct.applyAblation = [&](const std::string& id) {
                    applyAblationConfig(id);
                };
                ccAct.applyExpressionPreset = [&](fb::ExpressionPreset p) {
                    controller.applyPreset(p, exprParams);
                    dirtyGeometry = true;
                };
                ccAct.applyViseme = [&](int vIdx, float strength) {
                    controller.applyViseme(vIdx, strength, exprParams);
                    dirtyGeometry = true;
                };
                ccAct.startFromScratch = [&](int archIdx) {
                    applyParametricArchetype(archIdx);
                    dirtyGeometry = false;
                };
                ccAct.randomizeHuman = [&]() {
                    if (!ensureParametricNeutralHead(false)) return;
                    static std::mt19937 rng(std::random_device{}());
                    std::uniform_real_distribution<float> ug(-1.0f, 1.0f);
                    std::normal_distribution<float> upc(0.0f, 0.72f);
                    auto& sc = exprParams.sculpt;
                    sc.useParametricBase = true;
                    sc.genderBlend = ug(rng);
                    sc.ageFactor = std::uniform_real_distribution<float>(-0.35f, 0.75f)(rng);
                    sc.weightFactor = std::uniform_real_distribution<float>(-0.65f, 0.75f)(rng);
                    for (int k = 0; k < 16; ++k) sc.shapePC[k] = std::clamp(upc(rng), -1.8f, 1.8f);
                    gResearch.skinGrade.melaninShift = std::uniform_real_distribution<float>(-0.18f, 0.30f)(rng);
                    gResearch.skinGrade.hemoglobinWarmth = std::uniform_real_distribution<float>(-0.04f, 0.12f)(rng);
                    gResearch.browParams.eumelanin = std::uniform_real_distribution<float>(3.0f, 8.2f)(rng);
                    gFBH->spec.eumelanin = gResearch.browParams.eumelanin;
                    gFBH->spec.pheomelanin = std::uniform_real_distribution<float>(0.2f, 2.2f)(rng);
                    controller.evaluate(meshData, noseParams, exprParams);
                    gpuMesh.upload(meshData);
                    browRenderer.rebuildAndUpload(meshData, controller.leftEyeCenter(), controller.rightEyeCenter(), gResearch.browParams);
                    syncDeformedHeadToHairStudio();
                    dirtyGeometry = false;
                };
                ccAct.launchPhotoTo3DWithLandmarks = [&](const std::string& fPath, const std::string& lPath, const std::string& rPath, int gMode, const std::string& lmkJsonPath) {
                    std::lock_guard<std::mutex> lk(photoWorker.mtx);
                    if (photoWorker.running) return;
                    if (photoWorker.worker.joinable()) photoWorker.worker.join();
                    photoWorker.running = true;
                    photoWorker.completed = false; photoWorker.finished = false;
                    photoWorker.detectOnly = false;
                    photoWorker.ok = false;
                    photoWorker.errMsg.clear();
                    photoWorker.profileMsg.clear();
                    photoWorker.inFront = fPath; photoWorker.inLeft = lPath; photoWorker.inRight = rPath;
                    photoWorker.source = photoNextSource.empty() ? std::string("dialog") : photoNextSource;
                    photoNextSource = "dialog";
                    ccUi.photoBusy = true;
                    ccUi.photoStatusDetail.clear(); ccUi.photoStatusFull.clear(); ccUi.photoStatusError = false;
                    ccUi.photoStatusMsg = lmkJsonPath.empty()
                        ? "Reconstructing 3D head & UV skin from photo..."
                        : "Refitting 3D head & UV skin to refined landmarks...";
                    const std::string gStr = (gMode == 1) ? "female" : ((gMode == 2) ? "male" : "auto");
                    // CC_PHOTO_BUILD_DIR (tests only): build somewhere else than the shared studio_photo folder, which
                    // holds the user's last photo character
                    const char* outEnv = std::getenv("CC_PHOTO_BUILD_DIR");
                    const std::string outD = (outEnv && *outEnv) ? std::string(outEnv)
                                                                 : (finalRoot / "artifacts/photo_builds/studio_photo").string();
                    photoWorker.worker = std::thread([&, fPath, lPath, rPath, gStr, outD, lmkJsonPath, bPath = std::string(ccUi.photoBackPath)]() {
                        std::string metaOut;
                        bool ok = runPhotoBuilderSync(fPath, lPath, rPath, gStr, outD, lmkJsonPath, false, metaOut, bPath);
                        std::lock_guard<std::mutex> lk2(photoWorker.mtx);
                        photoWorker.running = false;
                        photoWorker.completed = true; photoWorker.finished = true;
                        photoWorker.ok = ok;
                        photoWorker.metaPath = metaOut;
                        if (!ok) photoWorker.errMsg = photoMetaError(metaOut, "No face detected or photo build failed");
                        else photoWorker.profileMsg = photoMetaProfiles(metaOut);
                    });
                };
                ccAct.launchPhotoTo3D = [&](const std::string& fPath, const std::string& lPath, const std::string& rPath, int gMode) {
                    ccAct.launchPhotoTo3DWithLandmarks(fPath, lPath, rPath, gMode, "");
                };
                ccAct.detectPhotoLandmarks = [&](const std::string& fPath) {
                    std::lock_guard<std::mutex> lk(photoWorker.mtx);
                    if (photoWorker.running) return;
                    if (photoWorker.worker.joinable()) photoWorker.worker.join();
                    photoWorker.running = true;
                    photoWorker.completed = false; photoWorker.finished = false;
                    photoWorker.detectOnly = true;
                    photoWorker.ok = false;
                    photoWorker.errMsg.clear();
                    ccUi.photoBusy = true;
                    ccUi.photoStatusDetail.clear(); ccUi.photoStatusFull.clear(); ccUi.photoStatusError = false;
                    ccUi.photoStatusMsg = "Detecting 68 facial landmarks...";
                    const std::string outD = (finalRoot / "artifacts/photo_builds/studio_detect").string();
                    photoWorker.worker = std::thread([&, fPath, outD]() {
                        std::string metaOut;
                        bool ok = runPhotoBuilderSync(fPath, "", "", "auto", outD, "", true, metaOut);
                        std::lock_guard<std::mutex> lk2(photoWorker.mtx);
                        photoWorker.running = false;
                        photoWorker.completed = true; photoWorker.finished = true;
                        photoWorker.ok = ok;
                        photoWorker.metaPath = metaOut;
                        if (!ok) photoWorker.errMsg = photoMetaError(metaOut, "Could not detect face landmarks");
                    });
                };
                ccAct.applyHairSpec = [&](const fbh::StyleSpec& sp) {
                    if (!gFBH) return;
                    gFBH->setSpec(sp);
                    gFBH->regenerateBlocking();
                };
                ccAct.resetAll = [&]() {
                    noseParams = fb::NoseParams{};
                    exprParams = fb::ExpressionParams{};
                    gResearch.skinGrade = fb::SkinGradingParams{};
                    gResearch.eyeGrade = fb::EyeGradingParams{};
                    gResearch.lipDental = fb::LipDentalParams{};
                    gResearch.makeup = fb::MakeupParams{};
                    gResearch.browParams = fb::FBBrowParams{};
                    syncSubjectAppearance();
                    // a full reset also returns the body (shape, pose, motion, skin, outfit) and clears the keyframes
                    if (gBody) {
                        const bool wasOn = gBody->enabled;
                        gBody->applyBodyPreset(0);
                        gBody->pose = fb::posePreset(2);
                        gBody->motion.setClip(-1);
                        gBody->motion.playing = false;
                        gBody->look = fb::BodyLook{};
                        for (auto& g : gBody->garments()) g.visible = false;
                        for (auto& a : gBody->headAccessories()) a.visible = false;
                        gBody->markGarmentsDirty();
                        gBody->enabled = wasOn;
                    }
                    timeline = fb::Timeline{};
                    evaluateAndUpload(lastDeformMs, lastUploadMs);
                    browRenderer.rebuildAndUpload(meshData, controller.leftEyeCenter(), controller.rightEyeCenter(), gResearch.browParams);
                };
                ccAct.importCustomHead = [&](const std::string& objPath) -> bool {
                    if (!gFBH || objPath.empty() || !fs::exists(objPath)) return false;
                    fb::FaceMeshData newMesh;
                    std::string lerr;
                    if (!fb::MeshLoader::loadOBJ(objPath, newMesh, lerr)) return false;
                    if (!gFBH->loadSubjectHead(objPath, lerr, true)) return false;
                    clearGeneratedSkin();
                    fb::AnatomyController newCtrl;
                    for (const auto& kv : newMesh.materials) {
                        const std::string& tp = kv.second.diffuseTexPath;
                        if (!tp.empty() && textures.find(tp) == textures.end()) {
                            auto tex = std::make_unique<fb::Texture2D>();
                            std::string terr;
                            if (tex->loadFromFile(tp, true, terr)) textures[tp] = std::move(tex);
                        }
                    }
                    meshData = std::move(newMesh);
                    controller = std::move(newCtrl);
                    cfg.objPath = objPath;
                    cfg.rigPath.clear();
                    noseParams = fb::NoseParams{};
                    exprParams = fb::ExpressionParams{};
                    syncSubjectAppearance();
                    controller.applyPreset(fb::ExpressionPreset::Neutral, exprParams);
                    controller.evaluate(meshData, noseParams, exprParams);
                    applyBakedAO(false);
                    gpuMesh.upload(meshData);
                    browRenderer.rebuildAndUpload(meshData, controller.leftEyeCenter(), controller.rightEyeCenter(), gResearch.browParams);
                    gFBH->regenerateBlocking();
                    dirtyGeometry = false;
                    glm::vec3 c = gFBH->head().C;
                    camera.setOrbitExact(-20.0f, 4.0f, 0.72f, c + glm::vec3(0.0f, -0.036f, 0.010f), 26.5f);
                    activePhotoView.clear();
                    return true;
                };
                ccAct.regenerateThumbs = [&]() {
                    int n = generateThumbsToDir(ccUi.thumbsDir);
                    if (gFBH) {
                        gFBH->status = (n >= 0) ? ("Regenerated " + std::to_string(n) + " thumbnails")
                                                : "Thumbnail regeneration failed";
                    }
                };

                // Poll asynchronous photo-to-3D completion on main GL thread + handle Viewport Drop
                {
                    bool loadNow = false;
                    bool detectOnlyNow = false;
                    bool okNow = false;
                    std::string metaNow, errNow, profNow;
                    cc::PhotoInputs inNow;
                    {
                        std::lock_guard<std::mutex> lk(photoWorker.mtx);
                        if (photoWorker.completed) {
                            photoWorker.completed = false;
                            loadNow = true;
                            detectOnlyNow = photoWorker.detectOnly;
                            okNow = photoWorker.ok;
                            metaNow = photoWorker.metaPath;
                            errNow = photoWorker.errMsg;
                            profNow = photoWorker.profileMsg;
                            inNow = cc::PhotoInputs{photoWorker.inFront, photoWorker.inLeft, photoWorker.inRight, photoWorker.source};
                        }
                    }
                    if (loadNow) {
                        ccUi.photoBusy = false;
                        auto syncUiPhotoFields = [&]() {
                            if (photoPreview.valid) {
                                std::snprintf(ccUi.photoFrontPath, sizeof(ccUi.photoFrontPath), "%s", photoPreview.frontPhoto.c_str());
                                ccUi.refinePhotoTex = photoPreview.tex ? photoPreview.tex->id() : 0u;
                                ccUi.refineImgW = photoPreview.imgW;
                                ccUi.refineImgH = photoPreview.imgH;
                                ccUi.hasRefineLandmarks = true;
                                for (int k = 0; k < 68; ++k) {
                                    ccUi.refineLmk[k][0] = photoPreview.lmk[k][0];
                                    ccUi.refineLmk[k][1] = photoPreview.lmk[k][1];
                                    ccUi.refineLmkOrig[k][0] = photoPreview.lmk[k][0];
                                    ccUi.refineLmkOrig[k][1] = photoPreview.lmk[k][1];
                                }
                            }
                        };
                        if (okNow && detectOnlyNow) {
                            try {
                                nlohmann::json jm = nlohmann::json::parse(std::ifstream(metaNow));
                                updatePhotoPreviewFromJson(jm);
                                syncUiPhotoFields();
                                ccUi.showRefineFace = true;
                                ccUi.photoStatusMsg = "68 landmarks detected - edit in Refine Face";
                            } catch (...) {
                                ccUi.photoStatusMsg = "Failed to parse detect metadata";
                            }
                        } else if (okNow && loadPhotoMetaResult(metaNow)) {
                            syncUiPhotoFields();
                            // with side profiles the dialog stays (or opens): a one-line headline plus a details box with
                            // each profile's decision, reason, the geometry source and the inputs (photo_status.hpp);
                            // front-only builds close it as before
                            const cc::PhotoResultView pv = cc::describePhotoResult(readPhotoMeta(metaNow), inNow);
                            // the profile slots show what this build used, like the front slot does, so "Generate" repeats
                            // it; a path the user already typed is never replaced
                            if (ccUi.photoLeftPath[0] == '\0' && !inNow.left.empty())
                                std::snprintf(ccUi.photoLeftPath, sizeof(ccUi.photoLeftPath), "%s", inNow.left.c_str());
                            if (ccUi.photoRightPath[0] == '\0' && !inNow.right.empty())
                                std::snprintf(ccUi.photoRightPath, sizeof(ccUi.photoRightPath), "%s", inNow.right.c_str());
                            ccUi.showPhotoModal = pv.hasProfiles;
                            ccUi.photoStatusMsg = pv.headline;
                            ccUi.photoStatusDetail = pv.detail;
                            ccUi.photoStatusFull = pv.fullText;
                            ccUi.photoStatusError = false;
                            ccUi.photoModalRefit = 3;
                            std::snprintf(ccUi.toastText, sizeof(ccUi.toastText), "%s",
                                          pv.profileDropped ? "Built 3D human from photo - a side profile was left out"
                                                            : "Built 3D human from photo");
                            ccUi.toastTimer = 3.0f;
                        } else {
                            nlohmann::json em = readPhotoMeta(metaNow);
                            if (!em.is_object()) em = nlohmann::json::object();
                            if (!em.contains("error") || !em["error"].is_string() || em["error"].get<std::string>().empty())
                                em["error"] = errNow.empty() ? std::string("Photo reconstruction failed") : errNow;
                            em["ok"] = false;
                            const cc::PhotoResultView pv = cc::describePhotoResult(em, inNow);
                            ccUi.photoStatusMsg = pv.headline;
                            ccUi.photoStatusDetail = pv.detail;
                            ccUi.photoStatusFull = pv.fullText;
                            ccUi.photoStatusError = true;
                            ccUi.photoModalRefit = 3;
                        }
                    }
                    if (istate.hasDroppedPath) {
                        istate.hasDroppedPath = false;
                        std::string ext = fs::path(istate.droppedPath).extension().string();
                        for (char& ch : ext) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                        if (ext == ".obj") {
                            std::snprintf(ccUi.customHeadPath, sizeof(ccUi.customHeadPath), "%s", istate.droppedPath.c_str());
                            ccUi.showImportHeadModal = true;
                        } else if (ext == ".jpg" || ext == ".jpeg" || ext == ".png" || ext == ".bmp") {
                            std::snprintf(ccUi.photoFrontPath, sizeof(ccUi.photoFrontPath), "%s", istate.droppedPath.c_str());
                            ccUi.showPhotoModal = true;
                            ccUi.photoStatusMsg = "Photo loaded - click Generate 3D Human";
                            ccUi.photoStatusDetail.clear(); ccUi.photoStatusFull.clear(); ccUi.photoStatusError = false;
                        } else if (ext == ".mp4" || ext == ".mov" || ext == ".avi" || ext == ".mkv" || ext == ".webm" || ext == ".m4v") {
                            std::snprintf(ccUi.mgVideoPath, sizeof(ccUi.mgVideoPath), "%s", istate.droppedPath.c_str());
                            ccUi.pendingWorkspace = 7;   // Animation: the library's Video tab tracks it
                            ccUi.showAnimDock = true;
                            ccUi.openVideoTab = true;
                        }
                    }
                }
                { CC_PERF_SCOPE("ui.bridge"); bridgeCtxPump(ccCtx, ccAct); }   // explicit bridge commands with the live context
                { CC_PERF_SCOPE("ui.panels"); fb::drawCharacterCreatorUI(ccCtx, ccAct, ccUi); }
                if (skinBuilder.dirty) bakeProceduralSkinNow();
                if (eyeBuilder.dirty) bakeProceduralEyeNow();
                if (ccCtx.dirtyAppearance) applySkinAtlasPreset(gResearch.skinGrade.skinAtlasPreset);
                if (ccCtx.dirtyGeometry) dirtyGeometry = true;
                if (ccCtx.dirtyBrows) {
                    browRenderer.rebuildAndUpload(meshData, controller.leftEyeCenter(), controller.rightEyeCenter(), gResearch.browParams);
                }
                if (gPhotoHairVisibleRequest >= 0) {
                    istate.showHair = gPhotoHairVisibleRequest == 1;
                    if (light.presetIdx == 0 && ccUi.backdropMode == 0) {   // a head made from photos starts in the light photos are taken in
                        ccAct.applyLightingPreset(9);
                        ccUi.backdropMode = 4;
                    }
                    gPhotoHairVisibleRequest = -1;
                }
                // facial hair: rebuilds itself when the head or its settings changed (cheap check otherwise)
                if (gFBH) {   // no follicles on the ears of this head
                    const fbh::HeadModel& hm = gFBH->head();
                    beardRenderer.setEarDistance([&hm](const glm::vec3& q) { return hm.onAuricle(q) ? std::min(-0.001f, hm.earMaskDist(q, true)) : hm.earMaskDist(q, true); }, hm.meshHash);
                }
                { CC_PERF_SCOPE("ui.beard_sync"); beardRenderer.sync(meshData, controller.leftEyeCenter(), controller.rightEyeCenter(), gResearch.beardParams, false); }
            } else {
            ImGui::SetNextWindowPos(ImVec2(12, 12), ImGuiCond_FirstUseEver);
            ImGui::SetNextWindowSize(ImVec2(360, static_cast<float>(fbh - 24)), ImGuiCond_FirstUseEver);
            if (ImGui::Begin("Hair Studio & Workbench###FaceBuilder Production Hair Studio & Workbench")) {
                ImGui::Text("Renderer: %s", glRenderer ? glRenderer : "OpenGL");
                ImGui::Text("OpenGL %s | %.1f FPS (%.2f ms draw)",
                            glVersion ? glVersion : "3.3", smoothFps, lastDrawMs);
                // the active hair system is the FaceBuilder groom when present; the legacy v5 renderer otherwise
                if (gFBH && gFBH->ready() && gResearch.hairBsdfMode == 9)
                    ImGui::Text("Head: V=%zu F=%zu | Hair: %u/%d strands drawn",
                                meshData.restPositions.size(), meshData.sourceFaces.size(),
                                gFBH->renderer().lastStats.drawnStrands, gFBH->groom().stats.strands);
                else
                    ImGui::Text("Head: V=%zu F=%zu | Hair: %u/%u strands",
                                meshData.restPositions.size(),
                                meshData.sourceFaces.size(),
                                hairRenderer.activeLodStrandCount(gResearch.hairQualityTier == 0 ? 2 : (gResearch.hairQualityTier == 1 ? 1 : 0)),
                                hairRenderer.strandCount());
                if (gFBH && ImGui::CollapsingHeader("Hair Studio", ImGuiTreeNodeFlags_DefaultOpen)) {
                    int lp = light.presetIdx;
                    int swSubj = -1;
                    if (gFBH->drawUI(lp, &swSubj)) applyLightingPreset(lp, light);
                    if (swSubj >= 0) {
                        if (switchCharacterToSubject(swSubj)) {
                            dirtyGeometry = false;
                            camera.setOrbitExact(38.0f, 6.0f, 0.70f, gFBH->head().C + glm::vec3(0.0f, -0.04f, 0.0f));
                        }
                    }
                    if (ImGui::Button("Sync Hair Collider to Facial Rig")) {
                        syncDeformedHeadToHairStudio();
                    }
                    static char bundleDir[256] = "artifacts/saved_character";
                    static bool commOnly = false;
                    ImGui::InputText("Bundle dir", bundleDir, sizeof(bundleDir));
                    ImGui::Checkbox("Commercial release export", &commOnly);
                    if (ImGui::Button("Save + export")) {
                        std::string e;
                        fb::ExportReport hExp = fb::ExportManager::exportCurrentAssembly(
                            meshData, noseParams, exprParams, bundleDir, "character_head", true);
                        nlohmann::json app = {{"light_preset", light.presetIdx}, {"head_export_obj", hExp.objPath}};
                        gFBH->status = (hExp.success && gFBH->saveBundle(bundleDir, app, e, commOnly || cfg.commercialExport))
                                     ? std::string("Saved ") + bundleDir : "Save failed: " + e;
                    }
                    ImGui::SameLine();
                    if (ImGui::Button("Reload")) {
                        std::string e;
                        nlohmann::json app;
                        if (gFBH->loadBundle(bundleDir, app, e)) applyLightingPreset(app.value("light_preset", light.presetIdx), light);
                        else gFBH->status = "Reload refused: " + e;
                    }
                }
                if (!gFBH && ImGui::CollapsingHeader("Production Hair Studio (In-Process Generator & Live Physics)", ImGuiTreeNodeFlags_DefaultOpen)) {
                    ImGui::Text("Active Style %02d: %s", activeFace5Style, face5Styles[activeFace5Style].name.c_str());
                    for (int sid = 1; sid <= 10; ++sid) {
                        char blab[48];
                        std::snprintf(blab, sizeof(blab), "%d: %s", sid, face5Styles[sid].name.c_str());
                        if (ImGui::Button(blab)) {
                            switchFace5HairStyle(sid);
                        }
                        if (sid % 2 == 1) ImGui::SameLine();
                    }
                    const char* tierLabels[4] = {
                        "Tier 0: Interactive 30+ FPS (25% Fast Rational)",
                        "Tier 1: Smooth Interactive (50% Chiang LUT)",
                        "Tier 2: Production Balanced (100% Dual-Pass)",
                        "Tier 3: Hero Ultra WBOIT (100% McGuire WBOIT)"
                    };
                    if (ImGui::Combo("Quality Tier", &gResearch.hairQualityTier, tierLabels, 4)) {
                        gResearch.useFastHeadShader = (gResearch.hairQualityTier == 0);
                    }
                    ImGui::SliderFloat("Length Scale", &prodStudio.lengthScale, 0.65f, 1.45f, "%.2fx");
                    ImGui::SliderFloat("Curl/Wave Scale", &prodStudio.curlScale, 0.40f, 1.60f, "%.2fx");
                    ImGui::SliderFloat("Eumelanin (Dark)", &gResearch.hairEumelanin, 0.1f, 10.0f, "%.2f");
                    ImGui::SliderFloat("Pheomelanin (Red)", &gResearch.hairPheomelanin, 0.0f, 6.0f, "%.2f");
                    ImGui::SliderFloat("Balayage Highlight", &gResearch.hairStreakPheo, 0.0f, 6.0f, "%.2f");
                    if (ImGui::Button("Generate / Adapt Hair In-Process on Current Head")) {
                        generateProductionHairInProcess(prodStudio.styleIdx, true);
                    }
                    ImGui::Checkbox("Live Real-Time Coupled Hair Physics", &prodStudio.livePhysicsEnabled);
                    if (prodStudio.livePhysicsEnabled) {
                        ImGui::SliderFloat("Wind Speed (m/s)", &prodStudio.windSpeed, 0.0f, 10.0f, "%.1f");
                        ImGui::SliderFloat("Wind Azimuth (deg)", &prodStudio.windAzimuthDeg, -180.0f, 180.0f, "%.0f");
                        ImGui::SliderFloat("Head-Turn Inertia", &prodStudio.headYawInertia, -4.0f, 4.0f, "%.2f");
                        ImGui::Text("Live CPU: phys=%.1f ms, skin=%.1f ms", prodStudio.lastPhysMs, prodStudio.lastSkinMs);
                    }
                    if (ImGui::Button("Save Character+Hair Bundle")) {
                        fs::create_directories(prodStudio.lastBundleDir);
                        lastExport = fb::ExportManager::exportCurrentAssembly(
                            meshData, noseParams, exprParams, prodStudio.lastBundleDir, "character_head", true);
                        v5h7::writeFBH2((fs::path(prodStudio.lastBundleDir) / "character_hair.fbh2").string(), prodStudio.liveStrands);
                        prodStudio.lastStatusMsg = "Saved bundle to " + prodStudio.lastBundleDir;
                    }
                    ImGui::SameLine();
                    if (ImGui::Button("Reload Saved Bundle")) {
                        std::string bHair = (fs::path(prodStudio.lastBundleDir) / "character_hair.fbh2").string();
                        std::string herr;
                        if (fs::exists(bHair) && hairRenderer.loadFromBinary(bHair, herr)) {
                            v5h7::readFBH2(bHair, prodStudio.liveStrands);
                            initLiveStudioSimFromStrands(kProdStyleNames[prodStudio.styleIdx], prodStudio.liveStrands);
                            prodStudio.lastStatusMsg = "Reloaded bundle from " + prodStudio.lastBundleDir;
                        }
                    }
                    ImGui::TextWrapped("Status: %s", prodStudio.lastStatusMsg.c_str());
                    if (isFace5Mode) {
                        if (ImGui::Button("F5 Front")) activatePhotoView("face5_front");
                        ImGui::SameLine();
                        if (ImGui::Button("F5 Right")) activatePhotoView("face5_right");
                        ImGui::SameLine();
                        if (ImGui::Button("F5 Left")) activatePhotoView("face5_left");
                        ImGui::SameLine();
                        if (ImGui::Button("F5 Rear")) activatePhotoView("face5_rear");
                    }
                }
                ImGui::Separator();

                if (ImGui::CollapsingHeader("Camera & Subsystems")) {
                    const char* modes[] = {
                        "0: Full PBR Shader",
                        "1: Neutral Clay",
                        "2: Wireframe",
                        "3: Surface Normals",
                        "4: Anatomical Subunits",
                        "5: Depth Buffer",
                        "6: Diag Flat Neutral",
                        "7: Diag Raw Texture Unlit",
                        "8: Diag Diffuse-Only",
                        "9: Diag Specular-Only",
                        "10: Diag Normal-Map Off",
                        "11: Diag AO Disabled",
                        "12: Diag SSS Disabled",
                        "13: Diag UV Coords",
                        "14: N1.4 Identity Displacement (mm)",
                        "15: N1.4 Evidence Confidence",
                        "16: N1.6 Dynamic Deformation Heat (mm)",
                        "17: N1.7 Engineering Edge-Strain Heat (<=0.45)",
                        "18: N1.7 Short-Edge Inspection (<0.50 mm)",
                        "19: N1.7 Safety Clearance Overlay",
                        "20: N1.7 6-Class Texel Provenance Map",
                        "21: N1.8 G7 Safety Margin Heat (<=0.45)",
                        "22: N1.8 Ear Anatomical Subunits",
                        "23: N1.8 Ear Protrusion Relief (mm)",
                        "24: N1.8 Nose Anatomical Subunits",
                        "25: N1.8 Candidate Delta Diff (mm)",
                        "26: N1.10 Per-Material ID Diagnostic",
                        "27: N1.10 Surface Curvature / Tangent Rim"
                    };
                    if (ImGui::Combo("Mode (M)", &istate.renderMode, modes, 28)) {
                        researchScalarMode = -1;
                        dirtyGeometry = true;
                    }
                    ImGui::Checkbox("Wire Overlay (W)", &istate.wireframeOverlay);
                    ImGui::SameLine();
                    ImGui::Checkbox("Pore Normal", &matTuning.enablePoreNormal);
                    ImGui::Checkbox("Skin/Ear SSS", &matTuning.enableSSS);
                    ImGui::SameLine();
                    ImGui::Checkbox("Hair + Tie (F)", &istate.showHair);
                    ImGui::Checkbox("Hair Preview LOD (L)", &istate.hairPreviewLod);
                    ImGui::Checkbox("Skin", &cfg.showHead);
                    ImGui::SameLine();
                    ImGui::Checkbox("Oral", &cfg.showOral);
                    ImGui::SameLine();
                    ImGui::Checkbox("3D Eyes", &cfg.showEyes);
                    ImGui::SameLine();
                    ImGui::Checkbox("Lashes", &cfg.showLashes);

                    if (ImGui::Button("Front [1]")) camera.setPreset(fb::CameraPreset::Front);
                    ImGui::SameLine();
                    if (ImGui::Button("L Prof [2]")) camera.setPreset(fb::CameraPreset::LeftProfile);
                    ImGui::SameLine();
                    if (ImGui::Button("R Prof [3]")) camera.setPreset(fb::CameraPreset::RightProfile);
                    if (ImGui::Button("3/4 [4]")) camera.setPreset(fb::CameraPreset::ThreeQuarter);
                    ImGui::SameLine();
                    if (ImGui::Button("Nostrils [5]")) camera.setPreset(fb::CameraPreset::SubmentalNostrils);
                    ImGui::SameLine();
                    if (ImGui::Button("Oral [6]")) camera.setPreset(fb::CameraPreset::OralCloseUp);
                    if (ImGui::Button("Nose [7]")) camera.setPreset(fb::CameraPreset::NoseCloseUp);
                    ImGui::SameLine();
                    if (ImGui::Button("Back [8]")) camera.setPreset(fb::CameraPreset::BackView);
                    ImGui::SameLine();
                    if (ImGui::Button("Top [9]")) camera.setPreset(fb::CameraPreset::TopDown);
                    if (ImGui::Button("Eyes [0]")) camera.setPreset(fb::CameraPreset::EyesCloseUp);
                    ImGui::SameLine();
                    if (ImGui::Button("L Ear")) camera.setPreset(fb::CameraPreset::LeftEarCloseUp);
                    ImGui::SameLine();
                    if (ImGui::Button("L Ear Oblq")) camera.setPreset(fb::CameraPreset::EarObliqueLeft);
                    ImGui::SameLine();
                    if (ImGui::Button("L Ear Rear")) camera.setPreset(fb::CameraPreset::EarRearLeft);
                    if (ImGui::Button("R Ear")) camera.setPreset(fb::CameraPreset::RightEarCloseUp);
                    ImGui::SameLine();
                    if (ImGui::Button("Nose R Prof")) camera.setPreset(fb::CameraPreset::NoseProfileRight);
                    ImGui::SameLine();
                    if (ImGui::Button("Reset [R]")) camera.reset();
                    if (ImGui::Button("Photo Front")) { camera.setPreset(fb::CameraPreset::PhotoFront); activePhotoView = "front"; }
                    ImGui::SameLine();
                    if (ImGui::Button("Photo L Prof")) { camera.setPreset(fb::CameraPreset::PhotoLeftProfile); activePhotoView = "left"; }
                    ImGui::SameLine();
                    if (ImGui::Button("Photo R Prof")) { camera.setPreset(fb::CameraPreset::PhotoRightProfile); activePhotoView = "right"; }
                    ImGui::SameLine();
                    if (ImGui::Button("Photo Back")) { camera.setPreset(fb::CameraPreset::PhotoBack); activePhotoView = "back"; }
                }

                if (ImGui::CollapsingHeader("Phase N1.10 Dental, Nasal, Ocular, Skin & Ablations", ImGuiTreeNodeFlags_DefaultOpen)) {
                    bool n19ch = false;
                    ImGui::TextUnformatted("Controlled Ablation States (A0..A12):");
                    const char* ablIds[13] = {"A0", "A1", "A2", "A3", "A4", "A5", "A6", "A7", "A8", "A9", "A10", "A11", "A12"};
                    for (int ai = 0; ai < 13; ++ai) {
                        if (ImGui::Button(ablIds[ai])) {
                            applyAblationConfig(ablIds[ai]);
                            researchScalarMode = -1;
                            n19ch = true;
                        }
                        if (ai != 5 && ai != 12) ImGui::SameLine();
                    }
                    const char* dentalLabels[6] = {
                        "D0: N1.9 Baseline (12-gon block + diastema)",
                        "D1: Broadened Smile Arch + Tight Contacts",
                        "D2: High-Res 28-Ring Anatomical Crowns",
                        "D3: D2 + Physical Multi-Lobe Enamel Shader",
                        "D4: D2 + Scalloped Gingiva & Corridor Expansion",
                        "D5: N1.10 Production Dentition (Selected)"
                    };
                    if (ImGui::Combo("Dental Candidate", &exprParams.dentalVariant, dentalLabels, 6)) {
                        setDentalCandidate(exprParams.dentalVariant);
                        n19ch = true;
                    }
                    const char* isoLabels[5] = {"0: All Meshes", "1: Teeth Only", "2: Gingiva Only", "3: Oral Cavity Only", "4: Nose Skin+Vestibule"};
                    ImGui::Combo("Diagnostic Isolate", &gResearch.isolateMask, isoLabels, 5);
                    const char* earLabels[7] = {
                        "E0: A2R Baseline (Retained Safe)",
                        "E1: Helix & Rim Contour",
                        "E2: Auriculocephalic Protrusion (+11.5 deg)",
                        "E3: Antihelix/Scapha Fold Definition",
                        "E4: N1.8 Combined Ear (E1+E2+E3)",
                        "E5: N1.9 Antero-Inferior Placement + Cup Flare + Lobule",
                        "E6: N1.9 Multi-View Constrained Ear (Recommended)"
                    };
                    n19ch |= ImGui::Combo("Ear Variant", &exprParams.earVariant, earLabels, 7);
                    const char* noseLabels[9] = {
                        "N0: N1.7 Baseline (30.5mm alar, 118 deg NLA)",
                        "N1: Upper Bridge/Dorsum Refinement",
                        "N2: Tip Projection & Downward Rotation",
                        "N3: Alar Width & Nostril-Rim Flare",
                        "N4: Columella & Nasolabial Transition",
                        "N5: N1.8 Combined Nose (32.8mm alar)",
                        "N6: N1.9 Extended Alar Base + Rounded Tip (36.5mm)",
                        "N7: N1.9 Multi-View Constrained Nose",
                        "N8: N1.10 Unfolded Nostril Sill (Recommended)"
                    };
                    n19ch |= ImGui::Combo("Nose Variant", &exprParams.noseVariant, noseLabels, 9);
                    const char* eyeLabels[3] = {
                        "Eye0: N1.8 Baseline Palpebral Fissure",
                        "Eye19: N1.9 Almond Fissure + Tear-Trough",
                        "Eye110: N1.10 Lid-Shelf & Symmetry Fix (Recommended)"
                    };
                    n19ch |= ImGui::Combo("Eye/Eyelid Variant", &exprParams.eyeVariant, eyeLabels, 3);
                    const char* faceLabels[2] = {
                        "Face0: N1.8 Baseline Jaw/Submental Contour",
                        "Face19: N1.9 Tapered Jowl + Clean Submental Line"
                    };
                    n19ch |= ImGui::Combo("Face Contour Variant", &exprParams.faceVariant, faceLabels, 2);
                    const char* hairLabels[2] = {
                        "Hair0: N1.9 ScalpCap (Frosted Skirt)",
                        "Hair110: N1.10 Tucked Matte Hairline (Recommended)"
                    };
                    if (ImGui::Combo("Hairline ScalpCap", &exprParams.hairVariant, hairLabels, 2)) {
                        gResearch.hairShaderMode = exprParams.hairVariant;
                        n19ch = true;
                    }
                    const char* skinLabels[6] = {
                        "C0: T2 Baseline + N1.7 Shader",
                        "S0 (T2/C1): Accepted Classical Texture + N1.8 Shader",
                        "C2: N1.8 Peripheral Harmonized + N1.8 Shader",
                        "S1: N1.9 Forensic Root-Cause Albedo + N1.8 Shader",
                        "S2: N1.9 Forensic Albedo + N1.9 Shader",
                        "S110: N1.10 Clean M4.1 Nose + Temple Grain (Selected)"
                    };
                    if (ImGui::Combo("Skin Candidate", &activeSkinIdx, skinLabels, 6)) {
                        applySkinCandidate(activeSkinIdx);

                        n19ch = true;
                    }
                    ImGui::Checkbox("N1.9/N1.10 Auburn Hair Groom", &useHairN19);
                    ImGui::SameLine();
                    n19ch |= ImGui::Checkbox("Rig18/19 Safety", &exprParams.useN18RigWeights);
                    if (ImGui::Button("Material IDs (26)")) { istate.renderMode = 26; }
                    ImGui::SameLine();
                    if (ImGui::Button("Nose Subunits (24)")) { istate.renderMode = 24; researchScalarMode = -1; dirtyGeometry = true; }
                    ImGui::SameLine();
                    if (ImGui::Button("Diff Map (25)")) { istate.renderMode = 25; researchScalarMode = -1; dirtyGeometry = true; }
                    if (n19ch) dirtyGeometry = true;
                }

                if (ImGui::CollapsingHeader("N1.4 Identity / Photo Research")) {
                    if (controller.hasIdentityDelta()) {
                        if (ImGui::SliderFloat("Identity N1.3 <-> N1.4", &exprParams.identityBlend, 0.0f, 1.0f, "%.2f")) dirtyGeometry = true;
                        if (ImGui::Button("N1.3 identity")) { exprParams.identityBlend = 0.0f; dirtyGeometry = true; }
                        ImGui::SameLine();
                        if (ImGui::Button("N1.4 identity")) { exprParams.identityBlend = 1.0f; dirtyGeometry = true; }
                        ImGui::Text("Max identity displacement: %.2f mm", controller.identityMaxDeltaMm());
                    } else {
                        ImGui::TextDisabled("Rig has no N1.4 identity delta");
                    }
                    if (hasOriginalAtlas) {
                        if (ImGui::Checkbox("Use previous-phase atlas (N1.4)", &useOriginalAtlas)) {
                            gResearch.skinAtlasOverride = useOriginalAtlas ? cfg.atlasOriginalPath : std::string();
                        }
                    }
                    ImGui::TextUnformatted("Matched 1536x2752 Photo Cameras:");
                    for (const char* nm : {"front", "left", "right", "back"}) {
                        if (photoCams.count(nm)) {
                            if (ImGui::Button((std::string("Fit ") + nm).c_str())) activatePhotoView(nm);
                            ImGui::SameLine();
                        }
                    }
                    ImGui::NewLine();
                    if (ImGui::Button("Front D=0.96m")) activatePhotoView("front_096");
                    ImGui::SameLine();
                    if (ImGui::Button("Front D=1.50m")) activatePhotoView("front");
                    ImGui::SameLine();
                    if (ImGui::Button("Front D=2.50m")) activatePhotoView("front_250");
                    ImGui::Text("Active camera: %s", camera.presetName());
                    if (ImGui::Button("Expression: N1.9 Photo Smile Match")) {
                        controller.applyPreset(fb::ExpressionPreset::PhotoMatchN19, exprParams);
                        dirtyGeometry = true;
                    }
                    ImGui::SliderFloat("Photo overlay alpha", &overlayAlpha, 0.0f, 1.0f, "%.2f");
                    bool split = overlaySplit >= 0.0f;
                    if (ImGui::Checkbox("Split wipe", &split)) overlaySplit = split ? 0.5f : -1.0f;
                    if (split) ImGui::SliderFloat("Split position", &overlaySplit, 0.0f, 1.0f, "%.2f");
                    ImGui::Checkbox("Front landmark residuals (green=photo, red=model)", &showLandmarks);
                    if (activePhotoView.empty()) ImGui::TextDisabled("Overlays need a fitted photo camera");
                    if (ImGui::Button("Show displacement map")) istate.renderMode = 14;
                    ImGui::SameLine();
                    if (ImGui::Button("Show confidence")) istate.renderMode = 15;
                    ImGui::SameLine();
                    if (ImGui::Button("PBR")) istate.renderMode = 0;
                }

                if (ImGui::CollapsingHeader("N1.7 Strain Audit & Evidence-Gated Textures")) {
                    if (ImGui::Checkbox("N1.7 Rigid Lash Blink (0.0000 lash strain)", &exprParams.n17RigidLashBlink)) {
                        dirtyGeometry = true;
                    }
                    const char* tcLabels[7] = {
                        texCandidates[0].label, texCandidates[1].label, texCandidates[2].label,
                        texCandidates[3].label, texCandidates[4].label, texCandidates[5].label,
                        texCandidates[6].label
                    };
                    if (ImGui::Combo("Texture Candidate", &activeTexCandidateIdx, tcLabels, 7)) {
                        gResearch.skinAtlasOverride = texCandidates[activeTexCandidateIdx].resolvedPath;
                    }
                    const char* lightLabels[7] = {
                        "L0: Neutral Studio", "L1: Soft Frontal", "L2: Left-Side Oblique",
                        "L3: Right-Side Oblique", "L4: Warm 3200K Indoor", "L5: Cool 6500K Daylight",
                        "L6: Low-Ambient Directional"
                    };
                    if (ImGui::Combo("Multi-Light Preset", &light.presetIdx, lightLabels, 7)) {
                        applyLightingPreset(light.presetIdx, light);
                    }
                    if (ImGui::Button("Strain Heat (17)")) istate.renderMode = 17;
                    ImGui::SameLine();
                    if (ImGui::Button("Short Edges (18)")) istate.renderMode = 18;
                    ImGui::SameLine();
                    if (ImGui::Button("Provenance (20)")) istate.renderMode = 20;
                    ImGui::SameLine();
                    if (ImGui::Button("PBR (0)")) istate.renderMode = 0;
                }

                if (ImGui::CollapsingHeader("N1.6 Safe Natural Smile Rig", ImGuiTreeNodeFlags_DefaultOpen)) {
                    bool ch = false;
                    if (!controller.hasAUComponents()) ImGui::TextDisabled("Rig has no AU components");
                    if (ImGui::Button("Neutral##n16")) { controller.applyPreset(fb::ExpressionPreset::Neutral, exprParams); ch = true; }
                    ImGui::SameLine();
                    if (ImGui::Button(controller.hasPhotoFlameExpression() ? "Photo match (FLAME)" : "Photo match")) {
                        controller.applyPreset(controller.hasPhotoFlameExpression() ? fb::ExpressionPreset::PhotoMatchFLAME : fb::ExpressionPreset::PhotoMatchN15, exprParams);
                        ch = true;
                    }
                    ImGui::SameLine();
                    if (ImGui::Button("N1.4 fit (old rig)")) { controller.applyPreset(fb::ExpressionPreset::PhotoMatchN14, exprParams); ch = true; }
                    ch |= ImGui::Checkbox("N1.6 C^1 Safety Envelope", &exprParams.useSafetyEnvelope);
                    ImGui::SameLine();
                    if (ImGui::Button("Deform heat (16)")) istate.renderMode = 16;
                    ch |= ImGui::Checkbox("Smile macro", &exprParams.useSmileMacro);
                    if (exprParams.useSmileMacro) {
                        ch |= ImGui::SliderFloat("Smile intensity", &exprParams.smileIntensity, 0.0f, 3.0f, "%.2f");
                        ch |= ImGui::SliderFloat("Lip corner pull (AU12 x)", &exprParams.cornerPull, 0.0f, 1.5f, "%.2f");
                        ch |= ImGui::SliderFloat("Cheek raise (AU6 x)", &exprParams.cheekRaise, 0.0f, 4.0f, "%.2f");
                        ch |= ImGui::SliderFloat("Upper lip raise (AU10/S)", &exprParams.upperLipRaise, 0.0f, 1.5f, "%.2f");
                        ch |= ImGui::SliderFloat("Lips part (AU25/S)", &exprParams.lipsPart, 0.0f, 1.5f, "%.2f");
                        ch |= ImGui::SliderFloat("Jaw participation (deg/S)", &exprParams.jawParticipation, 0.0f, 8.0f, "%.1f");
                        ch |= ImGui::SliderFloat("Smile asymmetry (L-R)", &exprParams.asymmetry, -1.0f, 1.0f, "%.2f");
                        fb::ExpressionParams shown = exprParams;
                        controller.applySmileMacro(shown);
                        ImGui::Text("AU12 %.2f/%.2f  AU6 %.2f/%.2f  AU10 %.2f  AU25 %.2f", shown.au[0], shown.au[1], shown.au[2], shown.au[3], shown.au[4], shown.au[5]);
                    } else {
                        const char* names[6] = {"AU12_L corner pull", "AU12_R corner pull", "AU6_L cheek raise", "AU6_R cheek raise", "AU10 upper lip raise", "AU25 lips part"};
                        for (int k = 0; k < 6; ++k) ch |= ImGui::SliderFloat(names[k], &exprParams.au[k], 0.0f, 3.0f, "%.2f");
                    }
                    fb::EnvelopeStatus es = controller.computeEnvelopeStatus(exprParams);
                    if (!exprParams.useSafetyEnvelope) {
                        ImGui::TextColored(ImVec4(1.0f, 0.35f, 0.3f, 1.0f), "RAW UNSAFE MODE (--raw-envelope): L2=%.2f (lip flips possible)", es.rawL2);
                    } else if (es.active) {
                        ImGui::TextColored(ImVec4(0.95f, 0.78f, 0.2f, 1.0f), "ENVELOPE SATURATING: L2 %.2f -> %.2f (r*=%.2f)", es.rawL2, es.effectiveL2, es.jointBudgetL2);
                    } else {
                        ImGui::TextColored(ImVec4(0.4f, 0.9f, 0.5f, 1.0f), "SAFE LINEAR CORE: L2 %.2f (budget %.2f)", es.rawL2, es.jointBudgetL2);
                    }
                    if (ch) { exprParams.preset = fb::ExpressionPreset::Custom; dirtyGeometry = true; }
                }

                if (ImGui::CollapsingHeader("N1.5 Camera Hypotheses & Calibration", ImGuiTreeNodeFlags_DefaultOpen)) {
                    ImGui::Text("Calibration: %s", controller.calibrationState().c_str());
                    if (!controller.calibrationMessage().empty()) ImGui::TextWrapped("%s", controller.calibrationMessage().c_str());
                    ImGui::TextWrapped("Front camera distance is NOT identifiable from the photo; each hypothesis refits camera + expression:");
                    for (const auto& kv : hypotheses) {
                        bool active = (activeHypothesis == kv.first && camera.photoAspect() > 0.0f);
                        if (active) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.2f, 0.55f, 0.3f, 1.0f));
                        if (ImGui::Button(kv.first.c_str())) { activateHypothesis(kv.first); dirtyGeometry = true; }
                        if (active) ImGui::PopStyleColor();
                        ImGui::SameLine();
                    }
                    ImGui::NewLine();
                    for (const auto& kv : hypotheses) {
                        if (activeHypothesis == kv.first) {
                            ImGui::Text("%s: f=%.0f px (fovY %.1f deg), landmark rms %.1f px, AU12 %.2f AU25 %.2f jaw %.1f",
                                        kv.first.c_str(), (2752.0f / 2.0f) / std::tan(glm::radians(kv.second.cam.fovYDeg) / 2.0f), kv.second.cam.fovYDeg,
                                        kv.second.rms, kv.second.au[0], kv.second.au[5], kv.second.jaw);
                        }
                    }
                }

                if (ImGui::CollapsingHeader("Ocular Gaze & Eyelid Rig")) {
                    bool eyeChanged = false;
                    eyeChanged |= ImGui::SliderFloat("Gaze Yaw (deg)", &exprParams.eyeYawDeg, -25.0f, 25.0f, "%.1f");
                    eyeChanged |= ImGui::SliderFloat("Gaze Pitch (deg)", &exprParams.eyePitchDeg, -16.0f, 16.0f, "%.1f");
                    eyeChanged |= ImGui::SliderFloat("Eyelid Blink", &exprParams.eyelidBlink, 0.0f, 1.0f, "%.2f");
                    if (ImGui::Button("Reset Gaze & Blink")) {
                        exprParams.eyeYawDeg = 0.0f;
                        exprParams.eyePitchDeg = 0.0f;
                        exprParams.eyelidBlink = 0.0f;
                        eyeChanged = true;
                    }
                    if (eyeChanged) dirtyGeometry = true;
                }

                if (ImGui::CollapsingHeader("Nasal Anatomy Controls (12 DoFs)")) {
                    bool changed = false;
                    changed |= ImGui::SliderFloat("Bridge Height (mm)", &noseParams.bridgeHeightMm, -4.0f, 5.0f, "%.2f");
                    changed |= ImGui::SliderFloat("Bridge Width (mm)", &noseParams.bridgeWidthMm, -4.0f, 4.0f, "%.2f");
                    changed |= ImGui::SliderFloat("Dorsum Curve (mm)", &noseParams.dorsumCurvatureMm, -3.5f, 4.5f, "%.2f");
                    changed |= ImGui::SliderFloat("Tip Projection (mm)", &noseParams.tipProjectionMm, -4.0f, 6.0f, "%.2f");
                    changed |= ImGui::SliderFloat("Tip Rotation (deg)", &noseParams.tipRotationDeg, -14.0f, 16.0f, "%.1f");
                    changed |= ImGui::SliderFloat("Tip Width (mm)", &noseParams.tipWidthMm, -4.0f, 4.0f, "%.2f");
                    changed |= ImGui::SliderFloat("Alar Width (mm)", &noseParams.alarWidthMm, -4.5f, 5.0f, "%.2f");
                    changed |= ImGui::SliderFloat("Alar Flare (mm)", &noseParams.alarFlareMm, -3.0f, 4.0f, "%.2f");
                    changed |= ImGui::SliderFloat("Nostril Width (mm)", &noseParams.nostrilWidthMm, -2.5f, 3.0f, "%.2f");
                    changed |= ImGui::SliderFloat("Nostril Tilt (deg)", &noseParams.nostrilOrientationDeg, -18.0f, 18.0f, "%.1f");
                    changed |= ImGui::SliderFloat("Columella Show (mm)", &noseParams.columellaProjectionMm, -3.0f, 4.0f, "%.2f");
                    changed |= ImGui::SliderFloat("Vestibule Depth (mm)", &noseParams.nostrilDepthOffsetMm, -3.0f, 5.0f, "%.2f");
                    if (ImGui::Button("Reset Nose Parameters")) {
                        noseParams = fb::NoseParams{};
                        changed = true;
                    }
                    if (changed) dirtyGeometry = true;
                }

                if (ImGui::CollapsingHeader("Oral Anatomy & Jaw Articulation")) {
                    bool changed = false;
                    const char* presets[] = {"Neutral", "Closed Smile", "Open Smile", "Mouth Open", "Lip Purse", "Speech Pose (/a/)", "Photo Smile (N1.3 preset)", "Photo Match (N1.4 fit)", "Photo Match (N1.5 AU)", "Photo Match (N1.9 Smile)", "Custom"};
                    int pIdx = static_cast<int>(exprParams.preset);
                    if (ImGui::Combo("Preset", &pIdx, presets, 11)) {
                        controller.applyPreset(static_cast<fb::ExpressionPreset>(pIdx), exprParams);
                        changed = true;
                    }
                    bool sliderChanged = false;
                    sliderChanged |= ImGui::SliderFloat("Closed Smile", &exprParams.smileWeight, 0.0f, 1.0f, "%.2f");
                    sliderChanged |= ImGui::SliderFloat("Open Smile", &exprParams.openSmileWeight, 0.0f, 1.0f, "%.2f");
                    sliderChanged |= ImGui::SliderFloat("Lip Purse", &exprParams.lipPurseWeight, 0.0f, 1.0f, "%.2f");
                    sliderChanged |= ImGui::SliderFloat("Speech Vowel", &exprParams.speechWeight, 0.0f, 1.0f, "%.2f");
                    sliderChanged |= ImGui::SliderFloat("Jaw Angle (deg)", &exprParams.jawAngleDeg, 0.0f, 24.0f, "%.1f");
                    if (sliderChanged) {
                        exprParams.preset = fb::ExpressionPreset::Custom;
                        changed = true;
                    }
                    if (ImGui::Button("Reset Oral Pose")) {
                        controller.applyPreset(fb::ExpressionPreset::Neutral, exprParams);
                        changed = true;
                    }
                    if (changed) dirtyGeometry = true;
                }

                if (ImGui::CollapsingHeader("Skin Shader & Studio Lighting")) {
                    ImGui::SliderFloat("Pore Micro-Bump", &matTuning.poreStrength, 0.0f, 1.0f, "%.2f");
                    ImGui::SliderFloat("SSS Strength", &matTuning.sssStrength, 0.0f, 1.8f, "%.2f");
                    ImGui::SliderFloat("Key Azimuth", &light.keyAzimuthDeg, -120.0f, 120.0f, "%.0f deg");
                    ImGui::SliderFloat("Key Elevation", &light.keyElevationDeg, -45.0f, 75.0f, "%.0f deg");
                    ImGui::SliderFloat("Key Power", &light.keyIntensity, 0.2f, 5.0f, "%.2f");
                    ImGui::SliderFloat("Fill Power", &light.fillIntensity, 0.0f, 2.5f, "%.2f");
                    ImGui::SliderFloat("Rim Power", &light.rimIntensity, 0.0f, 3.0f, "%.2f");
                    ImGui::SliderFloat("Ambient", &light.ambientStrength, 0.0f, 1.0f, "%.2f");
                }

                if (ImGui::CollapsingHeader("Export & Diagnostics", ImGuiTreeNodeFlags_DefaultOpen)) {
                    if (ImGui::Button("Export OBJ/MTL/PNG/JSON [E]")) {
                        istate.triggerExport = true;
                    }
                    ImGui::Text("Deform: %.2f ms | Upload: %.2f ms", lastDeformMs, lastUploadMs);
                    ImGui::Text("Non-nasal drift: %.4f mm", controller.lastMaxNonNasalDriftMm());
                    if (lastExport.success) {
                        ImGui::TextWrapped("Exported: %s (%.1f ms, reloadErr=%.5f mm)",
                                           lastExport.objPath.c_str(),
                                           lastExport.exportTimeMs,
                                           lastExport.reloadMaxVertexErrorMm);
                    }
                }
            }
            ImGui::End();
            }

            {
                CC_PERF_SCOPE("ui.imgui_draw");
                ImGui::Render();
                glDisable(GL_MULTISAMPLE);
                ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
                glEnable(GL_MULTISAMPLE);
            }
            fbprof::mark("ui");
            lastUiMs = std::chrono::duration<double, std::milli>(std::chrono::high_resolution_clock::now() - tUi0).count();
        } else {
            lastUiMs = 0.0;
        }

        perfLap.lap(kPsUi);
        if (!cfg.screenshotWithUiPath.empty() && frameCount >= cfg.screenshotDelay) {
            glFinish();
            saveFramebufferPNG(cfg.screenshotWithUiPath, fbw, fbh);
            glfwSwapBuffers(window);
            std::cout << "Saved interactive UI screenshot: " << cfg.screenshotWithUiPath
                      << " meanFps=" << telemetry.meanFps
                      << " fps1PctLow=" << telemetry.fps1PctLow
                      << " glErr=" << glGetError() << "\n";
            break;
        }

        double preSwapAppMs = std::chrono::duration<double, std::milli>(std::chrono::high_resolution_clock::now() - tFrameStart).count();
        if (liveProf && fbprof::st().on) {
            fbprof::frameEnd();
            liveCpu["cpu_app_pre_swap"] += preSwapAppMs;
            liveCpu["cpu_ui_build_and_submit"] += lastUiMs;
            liveCpu["cpu_hair_update"] += lastSimMs;
            liveCpu["cpu_head_draw_submit"] += lastDrawMs;
            if (gBody && gBody->enabled) {
                liveCpu["cpu_body_pose"] += gBody->lastPoseMs; liveCpu["cpu_body_subdiv_normals"] += gBody->lastSubdivMs;
                liveCpu["cpu_body_upload"] += gBody->lastUploadMs; liveCpu["cpu_neck_weld"] += gBody->lastWeldMs;
                liveCpu["cpu_cloth"] += gBody->lastClothMs; liveCpu["cpu_garment_binding"] += gBody->lastGarmentMs;
            }
            liveFrameMs.push_back(dtSec * 1000.0);
            {   // per-stage maxima and the dominant stage of each slow frame (1%-low attribution)
                std::map<std::string, double> fr = {{"cpu_ui_build_and_submit", lastUiMs}, {"cpu_hair_update", lastSimMs},
                                                    {"cpu_head_draw_submit", lastDrawMs}, {"swap_wait", std::max(0.0, dtSec * 1000.0 - preSwapAppMs)}};
                if (gBody && gBody->enabled) { fr["cpu_body_pose"] = gBody->lastPoseMs; fr["cpu_body_subdiv_normals"] = gBody->lastSubdivMs;
                                               fr["cpu_neck_weld"] = gBody->lastWeldMs; fr["cpu_cloth"] = gBody->lastClothMs;
                                               fr["cpu_garment_binding"] = gBody->lastGarmentMs; fr["cpu_body_shape"] = gBody->lastShapeMs; }
                for (auto& kv : fr) liveCpu["max_" + kv.first] = std::max(liveCpu["max_" + kv.first], kv.second);
                if (dtSec * 1000.0 > 40.0) {
                    auto big = std::max_element(fr.begin(), fr.end(), [](auto& a, auto& b) { return a.second < b.second; });
                    liveCpu["slow_frames"] += 1.0;
                    liveCpu["slow_dominant_" + big->first] += 1.0;
                }
            }
            if (++liveN >= liveProfFrames) {
                nlohmann::json out;
                out["frames"] = liveN;
                for (auto& kv : liveCpu) {
                    const bool raw = kv.first.rfind("max_", 0) == 0 || kv.first.rfind("slow_", 0) == 0;
                    out["cpu_ms"][kv.first] = raw ? kv.second : kv.second / liveN;
                }
                for (auto& kv : fbprof::st().sumMs) out["gpu_ms"][kv.first] = kv.second / std::max(1, fbprof::st().frames);
                std::sort(liveFrameMs.begin(), liveFrameMs.end());
                out["frame_ms_p50"] = liveFrameMs[liveFrameMs.size() / 2];
                out["frame_ms_p99"] = liveFrameMs[size_t(liveFrameMs.size() * 0.99)];
                out["gl_renderer"] = glRenderer ? glRenderer : "?";
                out["viewport"] = {fbw, fbh};
                const char* po = std::getenv("FB_PROFILE_OUT");
                std::ofstream(po ? po : "live_profile.json") << out.dump(1);
                std::cout << "Live profile written\n";
                break;
            }
        }
        replaySnapshot();
        bridgeFramePost();
        perfLap.lap(kPsPost);
        glfwSwapBuffers(window);
        perfLap.lap(kPsSwap);
        auto afterSwap = std::chrono::high_resolution_clock::now();
        double swapDtMs = std::chrono::duration<double, std::milli>(afterSwap - prevSwapTime).count();
        prevSwapTime = afterSwap;
        {   // main-thread CPU time and page faults per frame (a stall with little CPU was a wait, not work)
            static double lastCpu = cc::platform::threadCpuMs();
            static std::uint64_t lastFaults = cc::platform::processUsage().minorFaults;
            const double cpuNow = cc::platform::threadCpuMs();
            const std::uint64_t faultsNow = cc::platform::processUsage().minorFaults;
            cc::perf::frameEnd(swapDtMs, cpuNow >= 0.0 && lastCpu >= 0.0 ? cpuNow - lastCpu : -1.0, faultsNow - lastFaults);
            lastCpu = cpuNow;
            lastFaults = faultsNow;
        }
        telemetry.recordFrame(frameCount, swapDtMs, preSwapAppMs, lastUiMs, lastDrawMs, lastSimMs, lastGpuHeadMs, lastGpuHairMs);
        if (guiBenchActive) {
            if (frameCount == guiBenchWarm - 1) {
                glFinish();
                prevSwapTime = std::chrono::high_resolution_clock::now();
            } else if (frameCount >= guiBenchWarm) {
                guiBenchSwapMs.push_back(swapDtMs);
                guiBenchAppSum += preSwapAppMs;
                guiBenchUiSum += lastUiMs;
                guiBenchSubSum += lastDrawMs;
                guiBenchSimSum += lastSimMs;
                if (sampleGpuTimers) {
                    guiBenchGpuHeadSum += lastGpuHeadMs;
                    guiBenchGpuHairSum += lastGpuHairMs;
                    guiBenchGpuSamples++;
                }
                if (int(guiBenchSwapMs.size()) >= guiBenchFrames) {
                    glFinish();
                    std::vector<double> s = guiBenchSwapMs;
                    std::sort(s.begin(), s.end());
                    double meanMs = std::accumulate(guiBenchSwapMs.begin(), guiBenchSwapMs.end(), 0.0) / guiBenchSwapMs.size();
                    auto pct = [&](double p) { return s[std::min(s.size() - 1, size_t(p * s.size()))]; };
                    nlohmann::json gj = {
                        {"subject", (gFBH && gFBH->subject()) ? gFBH->subject()->id : "?"},
                        {"style", gFBH ? gFBH->spec.name : cfg.fbhStyle},
                        {"quality", cfg.fbhQuality},
                        {"gl_renderer", glRenderer ? glRenderer : "?"},
                        {"window", {fbw, fbh}},
                        {"viewport", {vx, vy, vw, vh}},
                        {"render_size", {renderW, renderH}},
                        {"msaa_samples", ccUi.adaptivePerf ? 1 : cfg.msaaSamples},
                        {"vsync", ccUi.vsyncEnabled},
                        {"adaptive_perf", ccUi.adaptivePerf},
                        {"ui_visible", !istate.hideUi},
                        {"perf_drawer", ccUi.showPerfDrawer},
                        {"physics_on", gFBH ? gFBH->physicsOn : false},
                        {"frames", int(guiBenchSwapMs.size())},
                        {"mean_ms", meanMs},
                        {"fps_mean", 1000.0 / std::max(1e-4, meanMs)},
                        {"p50_ms", pct(0.5)},
                        {"fps_p50", 1000.0 / std::max(1e-4, pct(0.5))},
                        {"p95_ms", pct(0.95)},
                        {"p99_ms", pct(0.99)},
                        {"fps_1pct_low", 1000.0 / std::max(1e-4, pct(0.99))},
                        {"max_ms", s.back()},
                        {"app_frame_ms_mean", guiBenchAppSum / guiBenchSwapMs.size()},
                        {"cpu_submit_ms_mean", guiBenchSubSum / guiBenchSwapMs.size()},
                        {"ui_ms_mean", guiBenchUiSum / guiBenchSwapMs.size()},
                        {"sim_ms_mean", guiBenchSimSum / guiBenchSwapMs.size()},
                        {"gpu_head_ms", guiBenchGpuHeadSum / std::max(1, guiBenchGpuSamples)},
                        {"gpu_hair_ms", guiBenchGpuHairSum / std::max(1, guiBenchGpuSamples)},
                        {"peak_rss_mib", telemetry.peakRssMiB},
                        {"gl_error", int(glGetError())}
                    };
                    fs::path gp(cfg.fbhGuiBenchPath);
                    if (gp.has_parent_path()) fs::create_directories(gp.parent_path());
                    std::ofstream(cfg.fbhGuiBenchPath) << gj.dump(2);
                    std::cout << "GUI_BENCH " << gj.dump() << "\n";
                    break;
                }
            }
        }
        frameCount++;
        if (cfg.benchmarkFrames > 0 && frameCount >= cfg.benchmarkFrames) {
            break;
        }
    }

    glDeleteQueries(3, qHeadRing);
    glDeleteQueries(3, qHairRing);
    if (adapFbo) glDeleteFramebuffers(1, &adapFbo);
    if (adapColor) glDeleteTextures(1, &adapColor);
    if (adapDepth) glDeleteRenderbuffers(1, &adapDepth);
    if (pvFbo) glDeleteFramebuffers(1, &pvFbo);
    if (pvCol) glDeleteTextures(1, &pvCol);
    if (pvDep) glDeleteRenderbuffers(1, &pvDep);
    previewSvc.releaseGL();
    if (gMeshEd) gMeshEd->releaseGL();
    stillView.destroy();
    bridgeCaptureShutdown();   // drain the capture worker, free PBOs/fences while the context exists
    bridge.stop();
    fb::destroyCharacterCreatorUI();
    if (gResearch.ccBackdropVao) { glDeleteVertexArrays(1, &gResearch.ccBackdropVao); gResearch.ccBackdropVao = 0; }
    browRenderer.destroy();
    lashRenderer.destroy();
    beardRenderer.destroy();
    if (gFBH) { gFBH->destroy(); gFBH = nullptr; } // GL objects must die before the context
    overlay.destroy();
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();
    glfwDestroyWindow(window);
    glfwTerminate();
    return 0;
}
