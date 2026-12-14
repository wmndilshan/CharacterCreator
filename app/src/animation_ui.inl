// Phase 18 animation dock: Timeline, Dope Sheet, Graph Editor (F-curves) and NLA clip editor over the same Timeline data
// (Timeline.hpp). Included by CharacterCreatorUI.cpp after studio_ui.inl. Every edit writes the Timeline that playback
// evaluates (and pushes an undo snapshot); nothing here is decorative. Keys, handles and strips are registered with the UI
// probe ("key:<track>:<i>", "gkey:..", "handle:<track>:<i>:L|R", "strip:<i>") so the automation bridge can drag them.

namespace anim18 {

struct KeyRef { int track; int key; };
struct ClipKey { std::string track; float dt; TimelineKey k; };

// editor view state (per process; the dock is a singleton)
struct View {
    float t0 = 0.0f, t1 = -1.0f;          // visible time range (t1 < 0: fit duration)
    bool snap = true;
    bool showAll = false;                 // list every channel, not only keyed ones
    bool normalize = false;               // Phase 20 Graph Editor: overlay curves of different units, each scaled to [-1, 1]
    bool fitSel = false;                  // F pressed: frame the selected keys
    float fitLo = 0.0f, fitHi = -1.0f;    // value range kept after a fit (cleared by Home / zoom reset)
    std::set<std::string> collapsed;      // collapsed channel groups
    std::vector<ClipKey> clipboard;
    // drag state
    enum Mode { None, MoveKeys, Box, Handle, Scrub, MoveStrip, RangeStart, RangeEnd } mode = None;
    ImVec2 press;
    float pressT = 0.0f, pressV = 0.0f;
    std::vector<std::pair<KeyRef, TimelineKey>> orig;   // keys at press time
    KeyRef handleKey{-1, -1};
    bool handleLeft = false;
    int strip = -1;
    float stripStart0 = 0.0f;
    int stripLayer0 = 0;
    bool moved = false;
    uint64_t lastHistoryVersion = 0;
};
static View& view() { static View v; return v; }

static const char* groupOf(const std::string& id) {
    if (id.rfind("body.root", 0) == 0) return "Root";
    if (id.rfind("body.", 0) == 0) return "Body";
    if (id.rfind("facs.", 0) == 0) return "FACS";
    if (id.rfind("gaze.", 0) == 0 || id.find("blink") != std::string::npos) return "Eyes";
    return "Face";
}
static int groupBit(const char* g) {
    static const char* kG[5] = {"Body", "Face", "Eyes", "FACS", "Root"};
    for (int i = 0; i < 5; ++i) if (std::strcmp(g, kG[i]) == 0) return 1 << i;
    return 1;
}

struct Row { bool group; std::string label; std::string id; int track; float lo, hi; };

// rows shown in the channel list / dope sheet: group header rows + keyed (or all) channels, filtered
static std::vector<Row> buildRows(Timeline& tl, const std::vector<TimelineChannel>& ch, CharacterCreatorUIState& ui) {
    View& v = view();
    std::vector<Row> rows;
    std::string lastGroup;
    for (const auto& c : ch) {
        const TimelineTrack* tr = tl.find(c.id);
        const bool keyed = tr && !tr->keys.empty();
        if (!keyed && !v.showAll) continue;
        const char* g = groupOf(c.id);
        if (!(ui.dopeGroupMask & groupBit(g))) continue;
        if (!ui.dopeFilter.empty() && !containsCI(c.label.c_str(), ui.dopeFilter.c_str()) && !containsCI(c.id.c_str(), ui.dopeFilter.c_str())) continue;
        if (g != lastGroup) { rows.push_back({true, g, g, -1, 0, 0}); lastGroup = g; }
        if (v.collapsed.count(g)) continue;
        int ti = -1;
        for (size_t i = 0; i < tl.tracks.size(); ++i) if (tl.tracks[i].id == c.id) ti = int(i);
        rows.push_back({false, c.label, c.id, ti, c.lo, c.hi});
    }
    return rows;
}

static void clearSelection(Timeline& tl) { for (auto& tr : tl.tracks) for (auto& k : tr.keys) k.selected = false; }
static std::vector<KeyRef> selectedKeys(Timeline& tl) {
    std::vector<KeyRef> out;
    for (size_t t = 0; t < tl.tracks.size(); ++t)
        for (size_t k = 0; k < tl.tracks[t].keys.size(); ++k) if (tl.tracks[t].keys[k].selected) out.push_back({int(t), int(k)});
    return out;
}
static void sortAll(Timeline& tl) {
    for (auto& tr : tl.tracks) tr.sortKeys();
    tl.tracks.erase(std::remove_if(tl.tracks.begin(), tl.tracks.end(), [](const TimelineTrack& t) { return t.keys.empty(); }), tl.tracks.end());
}
static int deleteSelected(Timeline& tl) {
    int n = 0;
    for (auto& tr : tl.tracks) {
        const size_t before = tr.keys.size();
        tr.keys.erase(std::remove_if(tr.keys.begin(), tr.keys.end(), [](const TimelineKey& k) { return k.selected; }), tr.keys.end());
        n += int(before - tr.keys.size());
    }
    sortAll(tl);
    return n;
}
static void copySelected(Timeline& tl) {
    View& v = view();
    v.clipboard.clear();
    float tmin = 1e9f;
    for (auto& tr : tl.tracks) for (auto& k : tr.keys) if (k.selected) tmin = std::min(tmin, k.t);
    for (auto& tr : tl.tracks) for (auto& k : tr.keys) if (k.selected) v.clipboard.push_back({tr.id, k.t - tmin, k});
}
static int pasteAt(Timeline& tl, float t) {
    View& v = view();
    clearSelection(tl);
    const float eps = 0.5f / std::max(1.0f, tl.fps);
    for (auto& c : v.clipboard) {
        TimelineTrack& tr = tl.getOrAdd(c.track);
        const float nt = std::clamp(tl.snap(t + c.dt), 0.0f, tl.duration);
        tr.setKey(nt, c.k.v, c.k.interp, eps);
        const int k = tr.keyAt(nt, eps);
        if (k >= 0) { TimelineKey& d = tr.keys[size_t(k)]; d.lt = c.k.lt; d.lv = c.k.lv; d.rt = c.k.rt; d.rv = c.k.rv; d.handleMode = c.k.handleMode; d.selected = true; }
    }
    return int(v.clipboard.size());
}
// scale selected keys in time around the playhead
static void scaleSelectedTime(Timeline& tl, float s) {
    for (auto& tr : tl.tracks) for (auto& k : tr.keys) if (k.selected) k.t = std::clamp(tl.snap(tl.time + (k.t - tl.time) * s), 0.0f, tl.duration);
    sortAll(tl);
}
// scale selected key values around their mean (curve scaling)
static void scaleSelectedValue(Timeline& tl, float s) {
    double sum = 0; int n = 0;
    for (auto& tr : tl.tracks) for (auto& k : tr.keys) if (k.selected) { sum += k.v; ++n; }
    if (!n) return;
    const float m = float(sum / n);
    for (auto& tr : tl.tracks) for (auto& k : tr.keys) if (k.selected) { k.v = m + (k.v - m) * s; k.lv *= s; k.rv *= s; }
}
static void setSelectedInterp(Timeline& tl, KeyInterp ip) {
    for (auto& tr : tl.tracks) for (auto& k : tr.keys) if (k.selected) k.interp = ip;
}

}  // namespace anim18

static void drawAnimationDock(CharacterCreatorContext& ctx, CharacterCreatorActions& act, CharacterCreatorUIState& ui, const ViewportMetrics& vm) {
    using namespace anim18;
    if (!ctx.timeline) return;
    Timeline& tl = *ctx.timeline;
    View& V = view();
    // auto-key is global (any workspace): a committed edit (slider release, preset, pose) keys the changed channels at the
    // playhead. Found by the Phase 18 GUI test: it only worked while the animation dock was visible.
    if (ui.autoKey && studioHistoryVersion() != V.lastHistoryVersion && V.lastHistoryVersion != 0 && !tl.playing) {
        std::vector<TimelineChannel> ach = buildCharacterChannels(ctx.expr, ctx.body);
        if (tl.keyChannels(ach, true) > 0) gHistory.pushIfChanged(ctx);
    }
    if (!ui.showAnimDock) { V.lastHistoryVersion = studioHistoryVersion(); return; }
    const float W = float(std::max(320, ctx.fbWidth));
    const float H = float(std::max(240, ctx.fbHeight));
    const float y0 = H - vm.totalBotH;
    ImGui::SetNextWindowPos(ImVec2(0.0f, y0), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(W, vm.botBarH), ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(kSp2, 6.0f));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, kColPanelBg);
    std::vector<TimelineChannel> ch = buildCharacterChannels(ctx.expr, ctx.body);
    bool changed = false, commit = false;
    ImGuiIO& io = ImGui::GetIO();


    if (ImGui::Begin("##FBAnimDock", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings)) {
        ScopedFont sf(ctx.fontSemibold);
        const float bh = ImGui::GetFrameHeight();
        const float fstep = 1.0f / std::max(1.0f, tl.fps);
        // ---------------- Phase 20 header: [editor tabs] | transport | frame/time | keying | menus
        const float ib = ui20::kDense;
        static const ui20::Seg kEd[5] = {
            {fbicon::kTimer, "Timeline", "Timeline", "Summary of every key and NLA strip"},
            {fbicon::kDiamond, "Dope Sheet", "Dope Sheet", "Keys per channel: select, move, scale, copy"},
            {fbicon::kChartSpline, "Graph", "Graph Editor", "F-curves with values, units and Bezier tangents"},
            {fbicon::kLayers, "NLA", "NLA", "Clips as strips: move, trim, repeat, speed, blend"},
            {fbicon::kWaypoints, "Motion Graph", "Motion Graph", "Interactive 2D Motion Map & Dijkstra SCC transitions"}};
        ui20::segmented("##AnimEditors", &ui.animEditor, kEd, 5, bh);
        ui20::vsep(bh);
        // ---------------- transport
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(1.0f, 0.0f));
        if (ui20::iconButton(fbicon::kSkipBack, "Jump to start", "Shift+Left", nullptr, false, bh)) { tl.time = tl.rangeStart; changed = true; }
        ImGui::SameLine();
        if (ui20::iconButton(fbicon::kStepBack, "Previous frame", "Left", nullptr, false, bh)) { tl.time = std::max(0.0f, tl.snap(tl.time) - fstep); changed = true; }
        ImGui::SameLine();
        if (ui20::iconButton(tl.playing ? fbicon::kPause : fbicon::kPlay, tl.playing ? "Pause" : "Play", "Space", nullptr, tl.playing, bh)) {
            tl.playing = !tl.playing;
            if (tl.playing && ctx.body && ctx.body->motion.active()) { ctx.body->motion.setClip(-1); ctx.body->motion.playing = false; }
        }
        ImGui::SameLine();
        if (ui20::iconButton(fbicon::kStepForward, "Next frame", "Right", nullptr, false, bh)) { tl.time = std::min(tl.duration, tl.snap(tl.time) + fstep); changed = true; }
        ImGui::SameLine();
        if (ui20::iconButton(fbicon::kSkipForward, "Jump to end", "Shift+Right", nullptr, false, bh)) { tl.time = tl.playEnd(); changed = true; }
        ImGui::SameLine();
        if (ui20::iconButton(fbicon::kRepeat, "Loop", nullptr, "Loop playback over the range", tl.loop, bh)) tl.loop = !tl.loop;
        ImGui::PopStyleVar();
        ImGui::SameLine(0, kSp2);
        // frame field + time readout (frames and seconds)
        int frame = int(std::lround(tl.time * tl.fps));
        ImGui::SetNextItemWidth(58.0f);
        if (ImGui::DragInt("##frame", &frame, 0.25f, 0, int(std::lround(tl.duration * tl.fps)), "%d")) { tl.time = std::clamp(float(frame) / tl.fps, 0.0f, tl.duration); changed = true; }
        uiProbeNote("Current frame");
        ui20::tip("Current frame", nullptr, "Drag or type a frame number");
        ImGui::SameLine(0, 4);
        {
            ScopedFont mf(ctx.fontMono);
            ImGui::AlignTextToFramePadding();
            ImGui::TextColored(kColTextMuted, "/ %d  %5.2fs", int(std::lround(tl.playEnd() * tl.fps)), tl.time);
        }
        ui20::vsep(bh);
        // keying
        {
            ImGui::PushStyleColor(ImGuiCol_Text, ui.autoKey ? kColError : kColTextMuted);
            char ak[48];
            std::snprintf(ak, sizeof(ak), "%s##Auto-key", fbicon::kCircleDot);
            ImGui::PushStyleColor(ImGuiCol_Button, ui.autoKey ? ImVec4(0.871f, 0.420f, 0.459f, 0.22f) : ImVec4(0, 0, 0, 0));
            if (ImGui::Button(ak, ImVec2(bh, bh))) ui.autoKey = !ui.autoKey;
            uiProbeSetSelected(ui.autoKey);
            ImGui::PopStyleColor(2);
            ui20::tip("Auto-key", "N", "Record: key every committed edit at the playhead (any workspace)");
        }
        ImGui::SameLine(0, 4);
        // keying: interpolation for new keys + keying sets
        int di = int(tl.defaultInterp);
        ImGui::SetNextItemWidth(92.0f);
        if (ImGui::BeginCombo("##newinterp", keyInterpName(tl.defaultInterp))) {
            for (int i = 0; i < kKeyInterpCount; ++i) if (ImGui::Selectable(keyInterpName(KeyInterp(i)), di == i)) tl.defaultInterp = KeyInterp(i);
            ImGui::EndCombo();
        }
        uiProbeNote("New key interpolation");
        ui20::tip("New key interpolation", nullptr, "Interpolation of newly inserted keys");
        auto keyGroup = [&](const char* g, bool all) {
            std::vector<TimelineChannel> sub;
            for (auto& c : ch) if (!g || c.group == g || (std::string(g) == "Face" && (c.group == "Eyes" || c.group == "FACS"))) sub.push_back(c);
            const int n = tl.keyChannels(sub, !all);
            char msg[64];
            std::snprintf(msg, sizeof(msg), "Keyed %d channels at %.2fs", n, tl.snap(tl.time));
            setStudioToast(ui, msg);
            commit = true;
        };
        ImGui::SameLine(0, 4);
        {
            char kp[64], kf[64];
            std::snprintf(kp, sizeof(kp), "%s Pose##Key Pose", fbicon::kDiamondPlus);
            std::snprintf(kf, sizeof(kf), "%s Face##Key Face", fbicon::kDiamondPlus);
            if (ImGui::Button(kp, ImVec2(0, bh))) keyGroup("Body", true);
            ui20::tip("Key Pose", "K", "Key every body joint at the playhead");
            ImGui::SameLine(0, 2);
            if (ImGui::Button(kf, ImVec2(0, bh))) keyGroup("Face", false);
            ui20::tip("Key Face", "Shift+K", "Key the changed face, eye and FACS channels");
        }
        ImGui::SameLine(0, 2);
        // compact menus keep the dock header inside 1280 px (Phase 18 layout fix: the P15/P16 row overflowed the window)
        if (ui20::iconButton(fbicon::kEllipsis, "Keys", nullptr, "Key / delete / clear", false, bh)) ImGui::OpenPopup("##keysMenu");
        if (ImGui::BeginPopup("##keysMenu")) {
            if (ImGui::MenuItem("Key Changed")) keyGroup(nullptr, false);
            if (ImGui::MenuItem("Key All Channels")) keyGroup(nullptr, true);
            if (ImGui::MenuItem("Delete Keys at Playhead")) { tl.deleteKeysAt(tl.snap(tl.time)); commit = changed = true; }
            if (ImGui::MenuItem("Delete Keys", "Del", false, true)) { if (selectedKeys(tl).empty()) tl.deleteKeysAt(tl.snap(tl.time)); else deleteSelected(tl); commit = changed = true; }
            ImGui::Separator();
            if (ImGui::MenuItem("Clear All Keys")) { tl.tracks.clear(); commit = changed = true; }
            ImGui::EndPopup();
        }
        ImGui::SameLine(0, 2);
        if (ui20::iconButton(fbicon::kSettings, "Playback", nullptr, "Speed, duration, FPS and playback range", false, bh)) ImGui::OpenPopup("##playMenu");
        if (ImGui::BeginPopup("##playMenu")) {
            ImGui::Checkbox("Loop", &tl.loop);
            if (ImGui::Checkbox("Quaternion joints", &tl.quatJoints)) commit = true;
            ui20::tip("Quaternion joints", nullptr, "Joints keyed on all three axes interpolate their orientation along the shortest arc (off: independent Euler curves)");
            ImGui::SetNextItemWidth(120.0f);
            ImGui::SliderFloat("Speed##pb", &tl.speed, 0.1f, 2.0f, "%.2fx");
            uiProbeNote("Playback speed");
            ImGui::SetNextItemWidth(120.0f);
            if (ImGui::DragFloat("Duration##pb", &tl.duration, 0.05f, 0.5f, 600.0f, "%.2f s")) commit = true;
            uiProbeNote("Duration");
            ImGui::SetNextItemWidth(120.0f);
            if (ImGui::DragFloat("FPS##pb", &tl.fps, 1.0f, 6.0f, 120.0f, "%.0f")) commit = true;
            uiProbeNote("FPS");
            int rs = int(std::lround(tl.rangeStart * tl.fps)), re = int(std::lround(tl.playEnd() * tl.fps));
            ImGui::SetNextItemWidth(120.0f);
            if (ImGui::DragInt("Range start", &rs, 0.25f, 0, re - 1)) { tl.rangeStart = float(rs) / tl.fps; commit = true; }
            ImGui::SetNextItemWidth(120.0f);
            if (ImGui::DragInt("Range end", &re, 0.25f, rs + 1, int(std::lround(tl.duration * tl.fps)))) { tl.rangeEnd = float(re) / tl.fps; commit = true; }
            if (ImGui::Button("Reset range")) { tl.rangeStart = 0.0f; tl.rangeEnd = -1.0f; commit = true; }
            ImGui::EndPopup();
        }
        ImGui::SameLine(0, 2);
        if (ui20::iconButton(fbicon::kClapperboard, "Clip", nullptr, "Save / load the action as a clip file", false, bh)) ImGui::OpenPopup("##clipMenu");
        if (ImGui::BeginPopup("##clipMenu")) {
            if (ImGui::MenuItem("Save clip") && act.saveTimelineClip) act.saveTimelineClip();
            if (ImGui::MenuItem("Load clip") && act.loadTimelineClip) { act.loadTimelineClip(); changed = true; }
            ImGui::EndPopup();
        }
        ImGui::SameLine(0, kSp2);
        {
            ScopedFont sm(ctx.fontSmall);
            ImGui::AlignTextToFramePadding();
            ImGui::TextColored(kColTextMuted, "%.0f fps", tl.fps);
        }

        // ---------------- body: channel list | editor area
        const float listW = (ui.animEditor == 4) ? std::clamp(W * 0.25f, 260.0f, 345.0f) : std::clamp(W * 0.19f, 210.0f, 300.0f);
        const ImVec2 area = ImGui::GetContentRegionAvail();
        std::vector<Row> rows = buildRows(tl, ch, ui);
        const float rowH = 20.0f, rulerH = 20.0f;

        // left: channel list (or NLA clip library / strip properties)
        ImGui::BeginChild("##animList", ImVec2(listW, area.y), ImGuiChildFlags_Borders);
        {
            ScopedFont rf(ctx.fontRegular);
            if (ui.animEditor == 3) {
                ImGui::TextColored(kColTextMuted, "CLIPS (%zu)", tl.clips.size());
                if (ImGui::Button("Push Down", ImVec2(-1, 0))) {   // action -> clip + strip
                    if (tl.pushDownAction("Clip " + std::to_string(tl.clips.size() + 1)) >= 0) { commit = true; changed = true; setStudioToast(ui, "Action pushed down to an NLA strip"); }
                    else setStudioToast(ui, "Nothing to push down: key the action first");
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Store the keyed action as a clip and place it as a strip on a new layer");
                static int selClip = 0;
                for (size_t i = 0; i < tl.clips.size(); ++i) {
                    char lb[96];
                    std::snprintf(lb, sizeof(lb), "%s  (%.2fs, %zu ch)##clip%zu", tl.clips[i].name.c_str(), tl.clips[i].length, tl.clips[i].tracks.size(), i);
                    if (ImGui::Selectable(lb, selClip == int(i))) selClip = int(i);
                }
                if (!tl.clips.empty()) {
                    selClip = std::clamp(selClip, 0, int(tl.clips.size()) - 1);
                    if (ImGui::Button("Add Strip at Playhead", ImVec2(-1, 0))) {
                        int layer = 0;
                        while (tl.stripAt(layer, tl.time) >= 0) ++layer;
                        ui.nlaSelStrip = tl.addStrip(selClip, tl.snap(tl.time), layer);
                        commit = true; changed = true;
                    }
                }
                ImGui::Checkbox("Evaluate NLA", &tl.nlaEnabled);
                ImGui::Separator();
                ImGui::TextColored(kColTextMuted, "Select a strip: its offset, speed,\nrepeats and blending appear above\nthe NLA lanes.");
            } else if (ui.animEditor == 4) {
                if (!ctx.body) {
                    ImGui::TextColored(kColTextMuted, "Body system unavailable.");
                } else {
                    BodySystem& bd = *ctx.body;
                    MotionGraphPlayer& mg = bd.motionGraph;
                    bool on = bd.useMotionGraph;
                    if (ImGui::Checkbox("Enable##mgOn", &on)) {
                        bd.useMotionGraph = on;
                        if (on) {
                            bd.enabled = true;
                            bd.motion.setClip(-1);
                            bd.motion.playing = false;
                            mg.playing = true;
                        }
                        bd.markPoseDirty();
                    }
                    ImGui::SameLine();
                    ImGui::Checkbox("Play##mg", &mg.playing);
                    ImGui::SameLine();
                    ImGui::Checkbox("Auto##mgAuto", &mg.autoExplore);

                    // State-machine Preset selector
                    static const char* kMgPresets[4] = {"Locomotion & Dance", "MediaPipe Dance Clusters", "ZD-ECN Performance", "Blank"};
                    ImGui::SetNextItemWidth(-1);
                    if (ImGui::BeginCombo("##mgPreset", mg.presetName().c_str())) {
                        for (int pi = 0; pi < 4; ++pi) {
                            if (ImGui::Selectable(kMgPresets[pi], mg.presetName() == kMgPresets[pi])) {
                                std::string perr;
                                bd.reloadMotionGraphPreset(kMgPresets[pi], perr);
                                ui.mgSelNode = mg.currentNode();
                                ui.mgSelEdge = -1;
                                bd.markPoseDirty();
                            }
                        }
                        ImGui::EndCombo();
                    }

                    // Toolbar actions: + State | + Blend2D | Auto-Match | Bake
                    const float bw = std::floor((ImGui::GetContentRegionAvail().x - 6.0f) * 0.5f);
                    if (ImGui::Button("+ State##mgAddS", ImVec2(bw, 0))) {
                        MotionGraphNode n;
                        n.name = "State " + std::to_string(mg.nodes().size() + 1);
                        n.kind = StateNodeKind::Clip;
                        n.clipName = bd.motion.clips().empty() ? "Idle (breathing)" : bd.motion.clips().front().name;
                        n.canvasX = 140.0f + float(mg.nodes().size() % 4) * 195.0f;
                        n.canvasY = 90.0f + float(mg.nodes().size() / 4) * 110.0f;
                        ui.mgSelNode = mg.addNode(n);
                        ui.mgSelEdge = -1;
                        ui.mgInspectorTab = 0;
                    }
                    ImGui::SameLine(0, 4);
                    if (ImGui::Button("+ Blend2D##mgAddB", ImVec2(bw, 0))) {
                        MotionGraphNode n;
                        n.name = "Blend2D " + std::to_string(mg.nodes().size() + 1);
                        n.kind = StateNodeKind::BlendSpace2D;
                        n.blendChildren = {{"Idle (breathing)", 0.0f, 0.1f, 1.0f}, {"Walk (procedural)", 0.6f, 0.4f, 1.0f}, {"Dance groove", 0.5f, 0.9f, 1.0f}};
                        n.canvasX = 180.0f + float(mg.nodes().size() % 4) * 195.0f;
                        n.canvasY = 120.0f + float(mg.nodes().size() / 4) * 110.0f;
                        ui.mgSelNode = mg.addNode(n);
                        ui.mgSelEdge = -1;
                        ui.mgInspectorTab = 0;
                    }
                    if (ImGui::Button("Auto-Match##mgMatch", ImVec2(bw, 0))) {
                        int added = mg.autoConnectByPoseMatch(2.6f);
                        char msg[64]; std::snprintf(msg, sizeof(msg), "Added %d pose-matched transitions", added);
                        setStudioToast(ui, msg);
                    }
                    ImGui::SameLine(0, 4);
                    static float bakeSec = 4.0f;
                    if (ImGui::Button("Bake Clip##mgBake", ImVec2(bw, 0))) {
                        int keysW = 0;
                        int ci = bd.bakeMotionGraphToTimeline(tl, bakeSec, 2, &keysW);
                        if (ci >= 0) {
                            char msg[96]; std::snprintf(msg, sizeof(msg), "Baked %d keys -> NLA Clip %d", keysW, ci + 1);
                            setStudioToast(ui, msg);
                            commit = changed = true;
                        }
                    }

                    // Sub-tabs inside left inspector
                    const float tw3 = std::floor((ImGui::GetContentRegionAvail().x - 8.0f) / 3.0f);
                    if (studioTabBtn("Node/Edge", ui.mgInspectorTab == 0, ImVec2(tw3, 21.0f))) ui.mgInspectorTab = 0;
                    ImGui::SameLine(0, 4);
                    if (studioTabBtn("Params", ui.mgInspectorTab == 1, ImVec2(tw3, 21.0f))) ui.mgInspectorTab = 1;
                    ImGui::SameLine(0, 4);
                    if (studioTabBtn("Adjust", ui.mgInspectorTab == 2, ImVec2(tw3, 21.0f))) ui.mgInspectorTab = 2;
                    ImGui::Separator();

                    if (ui.mgInspectorTab == 0) {
                        int nIdx = mg.nodeIndexById(ui.mgSelNode);
                        int eIdx = mg.edgeIndexById(ui.mgSelEdge);
                        if (eIdx >= 0) {
                            MotionGraphEdge ed = mg.edges()[size_t(eIdx)];
                            int fIdx = mg.nodeIndexById(ed.fromNode), tIdx = mg.nodeIndexById(ed.toNode);
                            ImGui::TextColored(kColAccent, "Transition: %s -> %s",
                                               fIdx >= 0 ? mg.nodes()[size_t(fIdx)].name.c_str() : "?",
                                               tIdx >= 0 ? mg.nodes()[size_t(tIdx)].name.c_str() : "?");
                            bool dirtyE = false;
                            ImGui::SetNextItemWidth(-1);
                            dirtyE |= ImGui::SliderFloat("##eblend", &ed.blendSec, 0.05f, 1.8f, "Blend %.2f s");
                            int cv = int(ed.curve);
                            ImGui::SetNextItemWidth(-1);
                            if (ImGui::Combo("Curve##ecurve", &cv, "Smoothstep\0Linear\0EaseInOut\0Inertial\0")) { ed.curve = BlendCurve(cv); dirtyE = true; }
                            dirtyE |= ImGui::Checkbox("Auto Pose Match##em", &ed.autoMatchEntry);
                            dirtyE |= ImGui::Checkbox("Has Exit Time##eex", &ed.hasExitTime);
                            if (ed.hasExitTime) {
                                ImGui::SetNextItemWidth(-1);
                                dirtyE |= ImGui::SliderFloat("##eext", &ed.exitTime, 0.10f, 1.0f, "Exit @ %.2f");
                            }
                            int opi = int(ed.condOp);
                            ImGui::SetNextItemWidth(-1);
                            if (ImGui::Combo("Cond Op##eop", &opi, "None\0>\0<\0>=\0<=\0==\0Trigger\0")) { ed.condOp = CondOp(opi); dirtyE = true; }
                            if (ed.condOp != CondOp::None) {
                                if (!mg.params().empty()) {
                                    ImGui::SetNextItemWidth(-1);
                                    if (ImGui::BeginCombo("Param##ep", ed.condParam.empty() ? "(select)" : ed.condParam.c_str())) {
                                        for (const auto& pr : mg.params())
                                            if (ImGui::Selectable(pr.name.c_str(), pr.name == ed.condParam)) { ed.condParam = pr.name; dirtyE = true; }
                                        ImGui::EndCombo();
                                    }
                                }
                                if (ed.condOp != CondOp::Trigger) {
                                    ImGui::SetNextItemWidth(-1);
                                    dirtyE |= ImGui::SliderFloat("##eval", &ed.condValue, -1.0f, 2.0f, "Threshold %.2f");
                                }
                            }
                            if (dirtyE) mg.updateEdge(ed.id, ed);
                            if (ImGui::Button("Delete Transition##edDel", ImVec2(-1, 0))) {
                                mg.removeEdge(ed.id);
                                ui.mgSelEdge = -1;
                            }
                        } else if (nIdx >= 0) {
                            MotionGraphNode nd = mg.nodes()[size_t(nIdx)];
                            bool dirtyN = false;
                            char nbuf[64]; std::snprintf(nbuf, sizeof(nbuf), "%s", nd.name.c_str());
                            ImGui::SetNextItemWidth(-1);
                            if (ImGui::InputText("##ndName", nbuf, sizeof(nbuf))) { nd.name = nbuf; dirtyN = true; }
                            int knd = int(nd.kind);
                            ImGui::SetNextItemWidth(-1);
                            if (ImGui::Combo("Type##ndKind", &knd, "Clip State\0Static Pose\0BlendSpace 2D\0")) {
                                nd.kind = StateNodeKind(knd);
                                if (nd.kind == StateNodeKind::BlendSpace2D && nd.blendChildren.empty()) {
                                    nd.blendChildren = {{"Idle (breathing)", 0.0f, 0.1f, 1.0f}, {"Walk (procedural)", 0.6f, 0.4f, 1.0f}, {"Dance groove", 0.5f, 0.9f, 1.0f}};
                                }
                                dirtyN = true;
                            }
                            if (nd.kind == StateNodeKind::Clip) {
                                const char* curClip = nd.clipName.empty() ? "(Primary Mocap)" : nd.clipName.c_str();
                                ImGui::SetNextItemWidth(-1);
                                if (ImGui::BeginCombo("Clip##ndClip", curClip)) {
                                    for (const auto& c : bd.motion.clips())
                                        if (ImGui::Selectable(c.name.c_str(), nd.clipName == c.name)) { nd.clipName = c.name; dirtyN = true; }
                                    ImGui::EndCombo();
                                }
                            } else if (nd.kind == StateNodeKind::Pose) {
                                const auto& pnames = posePresetNames();
                                nd.poseIndex = std::clamp(nd.poseIndex, 0, int(pnames.size()) - 1);
                                ImGui::SetNextItemWidth(-1);
                                if (ImGui::BeginCombo("Pose##ndPose", pnames[size_t(nd.poseIndex)].c_str())) {
                                    for (size_t pi = 0; pi < pnames.size(); ++pi)
                                        if (ImGui::Selectable(pnames[pi].c_str(), nd.poseIndex == int(pi))) { nd.poseIndex = int(pi); dirtyN = true; }
                                    ImGui::EndCombo();
                                }
                            } else if (nd.kind == StateNodeKind::BlendSpace2D) {
                                ImGui::TextColored(kColTextMuted, "Children (%zu) [%s, %s]", nd.blendChildren.size(), nd.paramX.c_str(), nd.paramY.c_str());
                                for (size_t ci = 0; ci < nd.blendChildren.size(); ++ci) {
                                    ImGui::PushID(int(ci));
                                    ImGui::Text("%s (%.2f, %.2f)", nd.blendChildren[ci].clipName.c_str(), nd.blendChildren[ci].x, nd.blendChildren[ci].y);
                                    ImGui::PopID();
                                }
                            }
                            int bmsk = int(nd.boneMask);
                            ImGui::SetNextItemWidth(-1);
                            if (ImGui::Combo("Mask##ndMask", &bmsk, "FullBody\0UpperBody\0LowerBody\0HeadNeck\0RightArm\0LeftArm\0")) { nd.boneMask = BoneMask(bmsk); dirtyN = true; }
                            ImGui::SetNextItemWidth(-1);
                            dirtyN |= ImGui::SliderFloat("##ndSpd", &nd.speed, 0.1f, 2.5f, "Node Speed %.2fx");
                            ImGui::SetNextItemWidth(-1);
                            dirtyN |= ImGui::SliderFloat("##ndInt", &nd.intensity, 0.0f, 1.8f, "Intensity %.2f");
                            dirtyN |= ImGui::Checkbox("Loop##ndLoop", &nd.loop);
                            ImGui::SameLine();
                            dirtyN |= ImGui::Checkbox("Mirror##ndMir", &nd.mirror);
                            if (dirtyN) { mg.updateNode(nd.id, nd); bd.markPoseDirty(); }
                            if (ImGui::Button("Transition To##ndGo", ImVec2(bw, 0))) {
                                mg.requestNode(nd.id);
                                bd.useMotionGraph = true; bd.enabled = true; bd.motion.setClip(-1); bd.motion.playing = false; mg.playing = true; bd.markPoseDirty();
                            }
                            ImGui::SameLine(0, 4);
                            if (ImGui::Button("Jump Now##ndJmp", ImVec2(bw, 0))) {
                                mg.jumpToNode(nd.id);
                                bd.useMotionGraph = true; bd.enabled = true; bd.motion.setClip(-1); bd.motion.playing = false; mg.playing = true; bd.markPoseDirty();
                            }
                            if (mg.nodes().size() > 1 && ImGui::Button("Delete State##ndDel", ImVec2(-1, 0))) {
                                mg.removeNode(nd.id);
                                ui.mgSelNode = mg.currentNode();
                            }
                        } else {
                            ImGui::TextColored(kColTextMuted, "Click any State card or wire\non the canvas to inspect/edit.\nDrag from right pin -> card\nto create transitions.");
                        }
                    } else if (ui.mgInspectorTab == 1) {
                        ImGui::TextColored(kColTextMuted, "BLACKBOARD PARAMETERS");
                        for (auto& pr : mg.paramsMut()) {
                            ImGui::PushID(pr.name.c_str());
                            if (pr.isTrigger) {
                                if (ImGui::Button((std::string("Trigger: ") + pr.name).c_str(), ImVec2(-1, 0))) {
                                    mg.fireTrigger(pr.name);
                                    bd.useMotionGraph = true; bd.enabled = true; mg.playing = true;
                                }
                            } else {
                                ImGui::SetNextItemWidth(-1);
                                if (ImGui::SliderFloat("##prm", &pr.value, pr.minVal, pr.maxVal, (pr.name + " %.2f").c_str())) bd.markPoseDirty();
                            }
                            ImGui::PopID();
                        }
                        ImGui::Separator();
                        ImGui::TextColored(kColTextMuted, "UPPER-BODY LAYER");
                        MotionLayerState& ul = mg.upperLayer();
                        if (ImGui::Checkbox("Enable Upper Layer##ulEn", &ul.enabled)) bd.markPoseDirty();
                        if (ul.enabled) {
                            ImGui::SetNextItemWidth(-1);
                            if (ImGui::BeginCombo("Layer Clip##ulClip", ul.clipName.c_str())) {
                                for (const auto& c : bd.motion.clips())
                                    if (ImGui::Selectable(c.name.c_str(), ul.clipName == c.name)) { ul.clipName = c.name; bd.markPoseDirty(); }
                                ImGui::EndCombo();
                            }
                            int um = int(ul.mask);
                            ImGui::SetNextItemWidth(-1);
                            if (ImGui::Combo("Layer Mask##ulMsk", &um, "FullBody\0UpperBody\0LowerBody\0HeadNeck\0RightArm\0LeftArm\0")) { ul.mask = BoneMask(um); bd.markPoseDirty(); }
                            ImGui::SetNextItemWidth(-1);
                            if (ImGui::SliderFloat("##ulW", &ul.weight, 0.0f, 1.0f, "Weight %.2f")) bd.markPoseDirty();
                            ImGui::SetNextItemWidth(-1);
                            if (ImGui::SliderFloat("##ulS", &ul.speed, 0.2f, 2.5f, "Speed %.2fx")) bd.markPoseDirty();
                        }
                        ImGui::Separator();
                        ImGui::TextColored(kColTextMuted, "VIDEO / GRAPH I/O");
                        ImGui::SetNextItemWidth(-1);
                        ImGui::InputTextWithHint("##mgVid", "Video path (.mp4) for MediaPipe...", ui.mgVideoPath, sizeof(ui.mgVideoPath));
                        static std::future<std::string> sVidFut;
                        static bool sVidBusy = false;
                        if (sVidBusy && sVidFut.valid() && sVidFut.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready) {
                            std::string outJson = sVidFut.get();
                            sVidBusy = false;
                            if (!outJson.empty()) {
                                std::string lerr;
                                if (mg.loadGraph(outJson, lerr)) { setStudioToast(ui, "Imported MediaPipe video into Motion Graph"); bd.markPoseDirty(); }
                                else setStudioToast(ui, lerr.c_str());
                            } else setStudioToast(ui, "MediaPipe import failed");
                        }
                        if (sVidBusy) {
                            ImGui::TextColored(kColAccent, "Extracting MediaPipe poses...");
                        } else if (ImGui::Button("Import Video (MediaPipe)##mgImpVid", ImVec2(-1, 0)) && ui.mgVideoPath[0]) {
                            std::string vp = ui.mgVideoPath;
                            std::string outG = bd.assetDir() + "/imported_mp_graph.json";
                            sVidBusy = true;
                            sVidFut = std::async(std::launch::async, [vp, outG]() -> std::string {
                                std::string cmd = "python3 pipeline/video_to_motion_graph.py \"" + vp + "\" --out-graph \"" + outG + "\" >/tmp/fb_mp_import.log 2>&1";
                                int rc = std::system(cmd.c_str());
                                return rc == 0 ? outG : std::string();
                            });
                        }
                        ImGui::SetNextItemWidth(-1);
                        ImGui::InputTextWithHint("##mgJsonPath", "Graph file (.fbmg.json)", ui.mgGraphPath, sizeof(ui.mgGraphPath));
                        if (ImGui::Button("Save Graph##mgSv", ImVec2(bw, 0))) {
                            std::string serr;
                            std::filesystem::create_directories(std::filesystem::path(ui.mgGraphPath).parent_path());
                            setStudioToast(ui, mg.saveGraph(ui.mgGraphPath, serr) ? "Saved Motion Graph" : serr.c_str());
                        }
                        ImGui::SameLine(0, 4);
                        if (ImGui::Button("Load Graph##mgLd", ImVec2(bw, 0))) {
                            std::string lerr;
                            setStudioToast(ui, mg.loadGraph(ui.mgGraphPath, lerr) ? "Loaded Motion Graph" : lerr.c_str());
                            bd.markPoseDirty();
                        }
                    } else {
                        ImGui::TextColored(kColTextMuted, "LIVE MOTION ADJUSTMENTS");
                        MotionAdjustments& adj = mg.adjustments();
                        bool dirtyA = false;
                        ImGui::SetNextItemWidth(-1);
                        dirtyA |= ImGui::SliderFloat("##adjSpd", &adj.speedScale, 0.2f, 2.5f, "Speed Scale %.2fx");
                        ImGui::SetNextItemWidth(-1);
                        dirtyA |= ImGui::SliderFloat("##adjInt", &adj.intensityScale, 0.0f, 1.8f, "Intensity %.2f");
                        ImGui::SetNextItemWidth(-1);
                        dirtyA |= ImGui::SliderFloat("##adjArm", &adj.armEnergy, 0.0f, 1.8f, "Arm Energy %.2f");
                        ImGui::SetNextItemWidth(-1);
                        dirtyA |= ImGui::SliderFloat("##adjLean", &adj.spineLeanDeg, -25.0f, 25.0f, "Spine Lean %.1f deg");
                        ImGui::SetNextItemWidth(-1);
                        dirtyA |= ImGui::SliderFloat("##adjStab", &adj.headStabilize, 0.0f, 1.0f, "Head Stabilize %.2f");
                        dirtyA |= ImGui::Checkbox("Mirror L/R##adjMir", &adj.mirror);
                        ImGui::SameLine();
                        dirtyA |= ImGui::Checkbox("Face Couple##adjFc", &bd.faceMotionCoupling);
                        ImGui::Separator();
                        ImGui::TextColored(kColTextMuted, "Additive Head/Shoulder Offsets");
                        ImGui::SetNextItemWidth(-1);
                        dirtyA |= ImGui::SliderFloat("##adjHy", &adj.jointOffsetDeg[15].y, -35.0f, 35.0f, "Head Yaw %.0f");
                        ImGui::SetNextItemWidth(-1);
                        dirtyA |= ImGui::SliderFloat("##adjHp", &adj.jointOffsetDeg[15].x, -25.0f, 25.0f, "Head Pitch %.0f");
                        ImGui::SetNextItemWidth(-1);
                        dirtyA |= ImGui::SliderFloat("##adjLs", &adj.jointOffsetDeg[16].z, -45.0f, 45.0f, "L Shoulder Lift %.0f");
                        ImGui::SetNextItemWidth(-1);
                        dirtyA |= ImGui::SliderFloat("##adjRs", &adj.jointOffsetDeg[17].z, -45.0f, 45.0f, "R Shoulder Lift %.0f");
                        if (ImGui::Button("Reset Adjustments##adjRst", ImVec2(-1, 0))) { adj.reset(); dirtyA = true; }
                        if (dirtyA) bd.markPoseDirty();
                    }
                }
            } else {
                char fb[64];
                std::snprintf(fb, sizeof(fb), "%s", ui.dopeFilter.c_str());
                ImGui::SetNextItemWidth(-1);
                if (ImGui::InputTextWithHint("##chfilter", "Filter channels...", fb, sizeof(fb))) ui.dopeFilter = fb;
                uiProbeNote("Channel filter");
                static const char* kG[5] = {"Body", "Face", "Eyes", "FACS", "Root"};
                for (int i = 0; i < 5; ++i) {
                    if (i) ImGui::SameLine(0, 2);
                    const bool on = ui.dopeGroupMask & (1 << i);
                    char lb[32]; std::snprintf(lb, sizeof(lb), "%s##grpf", kG[i]);
                    if (studioTabBtn(lb, on, ImVec2((listW - 24.0f) / 5.0f, 0))) ui.dopeGroupMask ^= (1 << i);
                }
                ImGui::Checkbox("All channels", &V.showAll);
                ImGui::SameLine();
                ImGui::Checkbox("Snap", &V.snap);
                for (const Row& r : rows) {
                    if (r.group) {
                        const bool col = V.collapsed.count(r.id) != 0;
                        ImGui::PushStyleColor(ImGuiCol_Text, kColAccent);
                        if (ImGui::Selectable((std::string(col ? "+ " : "- ") + r.label + "##grp").c_str(), false)) { if (col) V.collapsed.erase(r.id); else V.collapsed.insert(r.id); }
                        ImGui::PopStyleColor();
                        continue;
                    }
                    ImGui::PushID(r.id.c_str());
                    TimelineTrack* tr = r.track >= 0 ? &tl.tracks[size_t(r.track)] : nullptr;
                    // graph visibility toggle
                    bool vis = std::find(ui.graphVisible.begin(), ui.graphVisible.end(), r.id) != ui.graphVisible.end();
                    if (ImGui::Checkbox("##vis", &vis)) {
                        if (vis) ui.graphVisible.push_back(r.id);
                        else ui.graphVisible.erase(std::remove(ui.graphVisible.begin(), ui.graphVisible.end(), r.id), ui.graphVisible.end());
                    }
                    uiProbeNote("show:" + r.id);
                    ImGui::SameLine(0, 2);
                    if (tr) {
                        bool mute = tr->muted;
                        if (studioTabBtn("M", mute, ImVec2(20, 0))) { tr->muted = !tr->muted; commit = true; changed = true; }
                        uiProbeNote("mute:" + r.id);
                        ImGui::SameLine(0, 4);
                    }
                    char lb[96];
                    std::snprintf(lb, sizeof(lb), "%s%s", r.label.c_str(), tr ? "" : "  -");
                    if (ImGui::Selectable(lb, ui.tlSelTrack == r.id)) {
                        ui.tlSelTrack = r.id;
                        if (tr) { if (!io.KeyShift) clearSelection(tl); for (auto& k : tr->keys) k.selected = true; }
                    }
                    ImGui::PopID();
                }
                if (rows.empty()) ImGui::TextColored(kColTextMuted, "No keys yet. Pose the body or\nface, then Key Pose / Key Face,\nor enable Auto-key.");
            }
        }
        ImGui::EndChild();
        ImGui::SameLine(0, 4);

        // right: editor area
        ImGui::BeginChild("##animArea", ImVec2(0, area.y), ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoScrollbar);
        ImDrawList* d = ImGui::GetWindowDrawList();
        const ImVec2 p0 = ImGui::GetCursorScreenPos();
        const ImVec2 sz = ImGui::GetContentRegionAvail();
        if (ui.animEditor == 4) {
            d->AddRectFilled(p0, ImVec2(p0.x + sz.x, p0.y + rulerH + 2.0f), kU32Surface);
            if (!ctx.body || !ctx.body->motionGraph.loaded()) {
                d->AddText(ImVec2(p0.x + 12.0f, p0.y + 4.0f), kU32TextMuted, "STATE MACHINE — NO STATES");
            } else {
                MotionGraphPlayer& mg = ctx.body->motionGraph;
                const int curIdx = mg.nodeIndexById(mg.currentNode());
                const char* curNm = (curIdx >= 0) ? mg.nodes()[size_t(curIdx)].name.c_str() : "-";
                char hdr[200];
                std::snprintf(hdr, sizeof(hdr), "STATE MACHINE [%s]  |  Active: %s (%.0f%%)  |  Drag cards, Drag right pin -> wire, DblClick: go, RDrag: pan, Wheel: zoom",
                              mg.presetName().c_str(), curNm, mg.currentNormalizedTime() * 100.0f);
                d->AddText(ImVec2(p0.x + 10.0f, p0.y + 3.0f), kU32TextMuted, hdr);
                ImGui::InvisibleButton("##mgCanvas", sz, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
                const bool mgHovered = ImGui::IsItemHovered();
                const ImVec2 mpMouse = io.MousePos;

                // Pan & Zoom
                if (mgHovered && io.MouseWheel != 0.0f) {
                    const float zOld = ui.mgZoom;
                    ui.mgZoom = std::clamp(ui.mgZoom * (io.MouseWheel > 0.0f ? 1.1f : 0.9f), 0.45f, 1.85f);
                    const float rx = (mpMouse.x - p0.x - ui.mgPanX) / zOld;
                    const float ry = (mpMouse.y - (p0.y + rulerH) - ui.mgPanY) / zOld;
                    ui.mgPanX = mpMouse.x - p0.x - rx * ui.mgZoom;
                    ui.mgPanY = mpMouse.y - (p0.y + rulerH) - ry * ui.mgZoom;
                }
                if (mgHovered && (ImGui::IsMouseDragging(ImGuiMouseButton_Right) || ImGui::IsMouseDragging(ImGuiMouseButton_Middle))) {
                    ui.mgPanX += io.MouseDelta.x;
                    ui.mgPanY += io.MouseDelta.y;
                }
                if (mgHovered && ImGui::IsKeyPressed(ImGuiKey_Home, false)) { ui.mgPanX = 0.0f; ui.mgPanY = 0.0f; ui.mgZoom = 1.0f; }

                const float Z = ui.mgZoom;
                const float cardW = 152.0f * Z, cardH = 56.0f * Z;
                const ImVec2 origin(p0.x + ui.mgPanX, p0.y + rulerH + ui.mgPanY);
                auto cardRect = [&](const MotionGraphNode& nd) -> ImRect {
                    const ImVec2 tl(origin.x + nd.canvasX * Z, origin.y + nd.canvasY * Z);
                    return ImRect(tl, ImVec2(tl.x + cardW, tl.y + cardH));
                };
                auto inPinPos = [&](const MotionGraphNode& nd) -> ImVec2 {
                    ImRect r = cardRect(nd);
                    return ImVec2(r.Min.x, 0.5f * (r.Min.y + r.Max.y));
                };
                auto outPinPos = [&](const MotionGraphNode& nd) -> ImVec2 {
                    ImRect r = cardRect(nd);
                    return ImVec2(r.Max.x, 0.5f * (r.Min.y + r.Max.y));
                };
                auto isPlannedEdge = [&](int a, int b) -> bool {
                    const auto& q = mg.plannedPath();
                    if (q.empty()) return false;
                    if (mg.currentNode() == a && q.front() == b) return true;
                    for (size_t k = 0; k + 1 < q.size(); ++k) if (q[k] == a && q[k + 1] == b) return true;
                    return false;
                };

                d->PushClipRect(ImVec2(p0.x, p0.y + rulerH), ImVec2(p0.x + sz.x, p0.y + sz.y), true);
                // Blender-like dot/line grid
                const float gStep = 36.0f * Z;
                for (float gx = std::fmod(ui.mgPanX, gStep); gx < sz.x; gx += gStep)
                    d->AddLine(ImVec2(p0.x + gx, p0.y + rulerH), ImVec2(p0.x + gx, p0.y + sz.y), IM_COL32(255, 255, 255, 10));
                for (float gy = std::fmod(ui.mgPanY, gStep); gy < sz.y; gy += gStep)
                    d->AddLine(ImVec2(p0.x, p0.y + rulerH + gy), ImVec2(p0.x + sz.x, p0.y + rulerH + gy), IM_COL32(255, 255, 255, 10));

                // Draw Bezier Transition Wires & detect edge click
                int clickedEdgeId = -1;
                for (const auto& e : mg.edges()) {
                    if (e.fromNode == e.toNode) continue;
                    int fi = mg.nodeIndexById(e.fromNode), ti = mg.nodeIndexById(e.toNode);
                    if (fi < 0 || ti < 0) continue;
                    const ImVec2 a = outPinPos(mg.nodes()[size_t(fi)]);
                    const ImVec2 b = inPinPos(mg.nodes()[size_t(ti)]);
                    const float tang = std::max(45.0f * Z, 0.45f * std::abs(b.x - a.x));
                    const ImVec2 c1(a.x + tang, a.y), c2(b.x - tang, b.y);
                    const bool planned = isPlannedEdge(e.fromNode, e.toNode);
                    const bool selE = (e.id == ui.mgSelEdge);
                    const ImU32 wc = selE ? kU32Warn : (planned ? IM_COL32(72, 225, 255, 255) : IM_COL32(130, 175, 195, 175));
                    d->AddBezierCubic(a, c1, c2, b, wc, (selE || planned) ? 2.8f : 1.7f, 20);
                    // Arrowhead near target pin
                    const ImVec2 prev = ImBezierCubicCalc(a, c1, c2, b, 0.90f);
                    ImVec2 dir(b.x - prev.x, b.y - prev.y);
                    const float dl = std::max(1.0f, std::hypot(dir.x, dir.y));
                    dir.x /= dl; dir.y /= dl;
                    const ImVec2 nrm(-dir.y, dir.x);
                    d->AddTriangleFilled(b, ImVec2(b.x - dir.x * 9.0f + nrm.x * 4.5f, b.y - dir.y * 9.0f + nrm.y * 4.5f),
                                         ImVec2(b.x - dir.x * 9.0f - nrm.x * 4.5f, b.y - dir.y * 9.0f - nrm.y * 4.5f), wc);
                    // Midpoint condition pill
                    const ImVec2 mid = ImBezierCubicCalc(a, c1, c2, b, 0.5f);
                    char ctxt[48] = "";
                    if (e.condOp == CondOp::Trigger) std::snprintf(ctxt, sizeof(ctxt), "%s!", e.condParam.c_str());
                    else if (e.condOp != CondOp::None) std::snprintf(ctxt, sizeof(ctxt), "%s%s%.1f", e.condParam.c_str(), condOpName(e.condOp), e.condValue);
                    else if (e.hasExitTime) std::snprintf(ctxt, sizeof(ctxt), "exit %.0f%%", e.exitTime * 100.0f);
                    if (ctxt[0]) {
                        const ImVec2 ts = ImGui::CalcTextSize(ctxt);
                        const ImRect pr(ImVec2(mid.x - ts.x * 0.5f - 4.0f, mid.y - ts.y * 0.5f - 2.0f),
                                        ImVec2(mid.x + ts.x * 0.5f + 4.0f, mid.y + ts.y * 0.5f + 2.0f));
                        d->AddRectFilled(pr.Min, pr.Max, selE ? IM_COL32(72, 55, 22, 235) : IM_COL32(25, 30, 38, 220), 4.0f);
                        d->AddRect(pr.Min, pr.Max, wc, 4.0f);
                        d->AddText(ImVec2(mid.x - ts.x * 0.5f, mid.y - ts.y * 0.5f), IM_COL32(225, 232, 240, 255), ctxt);
                    }
                    if (mgHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && std::hypot(mpMouse.x - mid.x, mpMouse.y - mid.y) < 14.0f) {
                        clickedEdgeId = e.id;
                    }
                }

                // Draw pending wire when user drags from an output pin
                if (ui.mgLinkFrom >= 0) {
                    int fi = mg.nodeIndexById(ui.mgLinkFrom);
                    if (fi >= 0) {
                        const ImVec2 a = outPinPos(mg.nodes()[size_t(fi)]);
                        const float tang = std::max(40.0f * Z, 0.4f * std::abs(mpMouse.x - a.x));
                        d->AddBezierCubic(a, ImVec2(a.x + tang, a.y), ImVec2(mpMouse.x - tang, mpMouse.y), mpMouse, kU32Warn, 2.4f, 16);
                    }
                }

                // Draw State Nodes & Handle Drag / Connect / Selection
                const float pulse = 0.5f + 0.5f * std::sin(float(ImGui::GetTime()) * 6.0f);
                const float normT = mg.currentNormalizedTime();
                int hitNodeId = -1;
                for (const auto& nd : mg.nodes()) {
                    const ImRect r = cardRect(nd);
                    const bool isCur = (nd.id == mg.currentNode());
                    const bool isTgt = (nd.id == mg.targetNode());
                    const bool isSel = (nd.id == ui.mgSelNode);
                    const bool isHov = mgHovered && r.Contains(mpMouse);
                    const ImVec2 op = outPinPos(nd), ip = inPinPos(nd);
                    const bool hovOut = mgHovered && std::hypot(mpMouse.x - op.x, mpMouse.y - op.y) <= 9.0f * Z;

                    if (isCur) d->AddRect(ImVec2(r.Min.x - 3.0f, r.Min.y - 3.0f), ImVec2(r.Max.x + 3.0f, r.Max.y + 3.0f),
                                          IM_COL32(72, 225, 255, int(130 + 90 * pulse)), 8.0f, 0, 2.4f);
                    d->AddRectFilled(r.Min, r.Max, IM_COL32(34, 38, 46, 245), 6.0f);
                    const ImU32 hdrCol = (nd.kind == StateNodeKind::BlendSpace2D) ? IM_COL32(118, 74, 168, 240)
                                       : ((nd.kind == StateNodeKind::Pose) ? IM_COL32(52, 138, 102, 240) : IM_COL32(45, 118, 166, 240));
                    d->AddRectFilled(r.Min, ImVec2(r.Max.x, r.Min.y + 18.0f * Z), hdrCol, 6.0f, ImDrawFlags_RoundCornersTop);
                    d->AddRect(r.Min, r.Max, isSel ? kU32Warn : (isTgt ? kU32Accent : (isHov ? kU32Accent : IM_COL32(80, 90, 105, 210))), 6.0f, 0, isSel ? 2.0f : 1.2f);

                    d->AddText(ImVec2(r.Min.x + 8.0f * Z, r.Min.y + 2.0f * Z), IM_COL32(246, 249, 255, 255), nd.name.c_str());
                    const std::string sub = (nd.kind == StateNodeKind::BlendSpace2D) ? "2D BlendSpace"
                                          : ((nd.kind == StateNodeKind::Pose) ? ("Pose: " + posePresetNames()[size_t(std::clamp(nd.poseIndex, 0, int(posePresetNames().size()) - 1))])
                                                                              : (nd.clipName.empty() ? "Mocap" : nd.clipName));
                    d->AddText(ImVec2(r.Min.x + 8.0f * Z, r.Min.y + 22.0f * Z), kU32TextMuted, sub.c_str());

                    if (isCur) {
                        d->AddRectFilled(ImVec2(r.Min.x + 4.0f, r.Max.y - 6.0f), ImVec2(r.Max.x - 4.0f, r.Max.y - 2.0f), IM_COL32(20, 24, 30, 220), 2.0f);
                        d->AddRectFilled(ImVec2(r.Min.x + 4.0f, r.Max.y - 6.0f), ImVec2(r.Min.x + 4.0f + (cardW - 8.0f) * normT, r.Max.y - 2.0f),
                                         IM_COL32(72, 225, 255, 245), 2.0f);
                    }

                    // Input & Output connector pins
                    d->AddCircleFilled(ip, 5.0f * Z, IM_COL32(95, 110, 130, 235));
                    d->AddCircleFilled(op, hovOut ? 6.5f * Z : 5.0f * Z, hovOut ? kU32Warn : kU32Accent);

                    if (hovOut && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                        ui.mgLinkFrom = nd.id;
                        hitNodeId = nd.id;
                    } else if (isHov && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                        hitNodeId = nd.id;
                        ui.mgSelNode = nd.id;
                        ui.mgSelEdge = -1;
                        ui.mgDragNode = nd.id;
                        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                            if (io.KeyShift) mg.jumpToNode(nd.id);
                            else mg.requestNode(nd.id);
                            ctx.body->useMotionGraph = true;
                            ctx.body->enabled = true;
                            ctx.body->motion.setClip(-1);
                            ctx.body->motion.playing = false;
                            mg.playing = true;
                            ctx.body->markPoseDirty();
                        }
                    }
                }

                if (clickedEdgeId >= 0 && hitNodeId < 0) {
                    ui.mgSelEdge = clickedEdgeId;
                    ui.mgSelNode = -1;
                }
                if (ui.mgDragNode >= 0 && ImGui::IsMouseDragging(ImGuiMouseButton_Left)) {
                    int di = mg.nodeIndexById(ui.mgDragNode);
                    if (di >= 0) {
                        MotionGraphNode dn = mg.nodes()[size_t(di)];
                        dn.canvasX += io.MouseDelta.x / Z;
                        dn.canvasY += io.MouseDelta.y / Z;
                        mg.updateNode(dn.id, dn);
                    }
                }
                if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
                    if (ui.mgLinkFrom >= 0) {
                        for (const auto& nd : mg.nodes()) {
                            if (nd.id != ui.mgLinkFrom && cardRect(nd).Contains(mpMouse)) {
                                MotionGraphEdge ne;
                                ne.fromNode = ui.mgLinkFrom;
                                ne.toNode = nd.id;
                                ui.mgSelEdge = mg.addEdge(ne);
                                ui.mgSelNode = -1;
                                break;
                            }
                        }
                        ui.mgLinkFrom = -1;
                    }
                    ui.mgDragNode = -1;
                }
                if (mgHovered && ImGui::IsKeyPressed(ImGuiKey_Delete, false)) {
                    if (ui.mgSelEdge >= 0) { mg.removeEdge(ui.mgSelEdge); ui.mgSelEdge = -1; }
                    else if (ui.mgSelNode >= 0 && mg.nodes().size() > 1) { mg.removeNode(ui.mgSelNode); ui.mgSelNode = mg.currentNode(); }
                }
                d->PopClipRect();
            }
            ImGui::EndChild();
        } else {
        const float vt0 = V.t0, vt1 = V.t1 > V.t0 ? V.t1 : std::max(tl.duration, 0.1f);
        auto tx = [&](float t) { return p0.x + 10.0f + (t - vt0) / std::max(1e-4f, vt1 - vt0) * (sz.x - 20.0f); };
        auto xt = [&](float x) { return vt0 + (x - p0.x - 10.0f) / std::max(1.0f, sz.x - 20.0f) * (vt1 - vt0); };
        auto snapT = [&](float t) { return std::clamp(V.snap ? tl.snap(t) : t, 0.0f, tl.duration); };
        // ruler: seconds + frame numbers, playback range shading, markers
        d->AddRectFilled(p0, ImVec2(p0.x + sz.x, p0.y + rulerH), kU32Surface);
        const float pxPerS = (sz.x - 20.0f) / std::max(1e-4f, vt1 - vt0);
        float step = 1.0f / tl.fps;
        while (step * pxPerS < 9.0f) step *= (std::fmod(step * tl.fps, 5.0f) < 1e-3f) ? 2.0f : 5.0f;
        const int firstTick = int(std::ceil(vt0 / step));
        for (int i = firstTick; float(i) * step <= vt1 + 1e-4f; ++i) {
            const float t = float(i) * step;
            const int f = int(std::lround(t * tl.fps));
            const bool major = (f % int(std::max(1.0f, std::round(tl.fps / ((pxPerS > 220.0f) ? 6.0f : (pxPerS > 90.0f ? 2.0f : 1.0f))))) == 0);
            d->AddLine(ImVec2(tx(t), p0.y + (major ? 4.0f : 13.0f)), ImVec2(tx(t), p0.y + rulerH), major ? kU32TextMuted : kU32Border);
            if (major) { char b[16]; std::snprintf(b, sizeof(b), "%d", f); d->AddText(ImVec2(tx(t) + 3, p0.y + 2), kU32TextMuted, b); }
        }
        // playback range: dim outside, draggable start/end markers
        d->AddRectFilled(ImVec2(p0.x, p0.y + rulerH), ImVec2(tx(tl.rangeStart), p0.y + sz.y), IM_COL32(0, 0, 0, 60));
        d->AddRectFilled(ImVec2(tx(tl.playEnd()), p0.y + rulerH), ImVec2(p0.x + sz.x, p0.y + sz.y), IM_COL32(0, 0, 0, 60));
        uiProbeRect("range:start", tx(tl.rangeStart) - 5, p0.y, tx(tl.rangeStart) + 5, p0.y + rulerH);
        uiProbeRect("range:end", tx(tl.playEnd()) - 5, p0.y, tx(tl.playEnd()) + 5, p0.y + rulerH);
        d->AddTriangleFilled(ImVec2(tx(tl.rangeStart), p0.y + rulerH), ImVec2(tx(tl.rangeStart) + 7, p0.y + rulerH), ImVec2(tx(tl.rangeStart), p0.y + rulerH - 9), kU32Good);
        d->AddTriangleFilled(ImVec2(tx(tl.playEnd()), p0.y + rulerH), ImVec2(tx(tl.playEnd()) - 7, p0.y + rulerH), ImVec2(tx(tl.playEnd()), p0.y + rulerH - 9), kU32Error);

        ImGui::SetNextItemAllowOverlap();   // the selection toolbar is submitted later inside this child, on top of the canvas
        ImGui::InvisibleButton("##animCanvas", sz, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
        uiProbeNote("Animation editor");
        const bool hovered = ImGui::IsItemHovered();
        const ImVec2 m = io.MousePos;
        const ImVec2 lane0(p0.x, p0.y + rulerH + 2.0f);
        const float laneH = sz.y - rulerH - 2.0f;
        // horizontal zoom (Ctrl+wheel) and pan (wheel)
        if (hovered && io.MouseWheel != 0.0f) {
            const float span = vt1 - vt0, at = xt(m.x);
            if (io.KeyCtrl) { const float ns = std::clamp(span * (io.MouseWheel > 0 ? 0.8f : 1.25f), 0.2f, std::max(1.0f, tl.duration * 1.5f)); V.t0 = std::max(0.0f, at - (at - vt0) * ns / span); V.t1 = V.t0 + ns; }
            else if (ui.animEditor == 2) ui.graphZoomY = std::clamp(ui.graphZoomY * (io.MouseWheel > 0 ? 1.15f : 0.87f), 0.2f, 20.0f);
            else { const float sh = -io.MouseWheel * span * 0.1f; V.t0 = std::max(0.0f, vt0 + sh); V.t1 = V.t0 + span; }
        }
        if (hovered && ImGui::IsKeyPressed(ImGuiKey_Home, false)) { V.t0 = 0; V.t1 = -1; ui.graphZoomY = 1.0f; V.fitLo = 0.0f; V.fitHi = -1.0f; }
        if (hovered && ImGui::IsKeyPressed(ImGuiKey_F, false) && ui.animEditor == 2) V.fitSel = true;

        // ----------------------------------------------------------- hit tests shared by the editors
        struct Hit { int kind = 0; KeyRef ref{-1, -1}; bool left = false; int strip = -1; };   // 1 key, 2 handle, 3 strip
        Hit hit;
        std::vector<std::pair<KeyRef, ImVec2>> keyPos;   // screen positions of keys in the current editor
        std::vector<std::tuple<KeyRef, bool, ImVec2>> handlePos;
        std::vector<std::pair<int, ImRect>> stripRects;
        // graph value mapping
        float glo = -1.0f, ghi = 1.0f;
        std::vector<int> graphTracks, hiddenTracks;   // curves of another unit are not drawn on this axis
        std::string graphUnit;                         // unit of the value axis ("deg", "m", "" = weight, "norm")
        std::map<int, std::pair<float, float>> norm;   // track -> (offset, scale) into the axis (normalize mode)
        auto toAxis = [&](int track, float v) { auto it = norm.find(track); return it == norm.end() ? v : (v - it->second.first) * it->second.second; };
        auto axisScale = [&](int track) { auto it = norm.find(track); return it == norm.end() ? 1.0f : it->second.second; };
        if (ui.animEditor == 2) {
            std::vector<std::string> ids = ui.graphVisible;
            if (ids.empty() && !ui.tlSelTrack.empty()) ids.push_back(ui.tlSelTrack);
            if (ids.empty()) for (size_t t = 0; t < tl.tracks.size() && ids.size() < 6; ++t) ids.push_back(tl.tracks[t].id);
            const std::string activeId = (!ui.tlSelTrack.empty() && std::find(ids.begin(), ids.end(), ui.tlSelTrack) != ids.end()) ? ui.tlSelTrack
                                         : (ids.empty() ? std::string() : ids.front());
            const std::string activeUnit = channelUnit(activeId);
            graphUnit = V.normalize ? "norm" : activeUnit;
            bool first = true;
            for (const auto& id : ids)
                for (size_t t = 0; t < tl.tracks.size(); ++t)
                    if (tl.tracks[t].id == id) {
                        if (!V.normalize && channelUnit(id) != activeUnit) { hiddenTracks.push_back(int(t)); continue; }
                        graphTracks.push_back(int(t));
                        float mn = 1e30f, mx = -1e30f;
                        for (int s = 0; s <= 64; ++s) {
                            float v = 0.0f;
                            if (!tl.evaluateChannel(id, vt0 + (vt1 - vt0) * s / 64.0f, v)) v = tl.tracks[t].evaluate(vt0 + (vt1 - vt0) * s / 64.0f);
                            mn = std::min(mn, v); mx = std::max(mx, v);
                        }
                        for (const auto& k : tl.tracks[t].keys) { mn = std::min(mn, k.v); mx = std::max(mx, k.v); }
                        if (V.normalize) {
                            const float half = std::max(1e-4f, 0.5f * (mx - mn));
                            norm[int(t)] = {0.5f * (mx + mn), 1.0f / half};
                            mn = -1.0f; mx = 1.0f;
                        }
                        if (first) { glo = mn; ghi = mx; first = false; }
                        glo = std::min(glo, mn); ghi = std::max(ghi, mx);
                    }
            if (V.fitSel) {   // F: fit the selected keys
                float mn = 1e30f, mx = -1e30f, t0 = 1e30f, t1 = -1e30f;
                for (int t : graphTracks) for (const auto& k : tl.tracks[size_t(t)].keys)
                    if (k.selected) { mn = std::min(mn, toAxis(t, k.v)); mx = std::max(mx, toAxis(t, k.v)); t0 = std::min(t0, k.t); t1 = std::max(t1, k.t); }
                if (mn <= mx) {
                    ui.graphZoomY = 1.0f;
                    V.fitLo = mn; V.fitHi = mx;
                    const float pad = std::max(2.0f / tl.fps, 0.15f * (t1 - t0));
                    V.t0 = std::max(0.0f, t0 - pad); V.t1 = std::min(tl.duration, t1 + pad);
                    if (V.t1 - V.t0 < 0.1f) V.t1 = V.t0 + 0.1f;
                }
                V.fitSel = false;
            }
            if (V.fitLo < V.fitHi) { glo = V.fitLo; ghi = V.fitHi; }
            const float mid = 0.5f * (glo + ghi), half = std::max(graphUnit == "deg" ? 2.0f : 0.05f, 0.5f * (ghi - glo)) * 1.15f / ui.graphZoomY;
            glo = mid - half; ghi = mid + half;
        }
        auto vy = [&](float v) { return lane0.y + laneH - (v - glo) / std::max(1e-5f, ghi - glo) * laneH; };
        auto yv = [&](float y) { return glo + (lane0.y + laneH - y) / std::max(1.0f, laneH) * (ghi - glo); };

        d->PushClipRect(ImVec2(p0.x, lane0.y), ImVec2(p0.x + sz.x, p0.y + sz.y), true);
        if (ui.animEditor == 0 || ui.animEditor == 1) {
            // ------------------------------------------------- Timeline (summary) / Dope Sheet (per channel rows)
            const bool dope = ui.animEditor == 1;
            float y = lane0.y;
            auto drawDiamond = [&](ImVec2 c, float r, ImU32 fill, bool sel) {
                d->AddQuadFilled(ImVec2(c.x, c.y - r), ImVec2(c.x + r, c.y), ImVec2(c.x, c.y + r), ImVec2(c.x - r, c.y), sel ? kU32Warn : fill);
                d->AddQuad(ImVec2(c.x, c.y - r), ImVec2(c.x + r, c.y), ImVec2(c.x, c.y + r), ImVec2(c.x - r, c.y), IM_COL32(0, 0, 0, 160));
            };
            // summary row
            d->AddRectFilled(ImVec2(p0.x, y), ImVec2(p0.x + sz.x, y + rowH), IM_COL32(255, 255, 255, 10));
            d->AddText(ImVec2(p0.x + 4, y + 3), kU32TextMuted, "Summary");
            for (float t : tl.keyTimes()) drawDiamond(ImVec2(tx(t), y + rowH * 0.5f), 6.0f, kU32Accent, false);
            for (const auto& s : tl.strips) d->AddRectFilled(ImVec2(tx(s.start), y + rowH - 3), ImVec2(tx(s.end(tl.clips)), y + rowH - 1), s.muted ? kU32Border : kU32Good);
            y += rowH;
            if (dope) {
                for (const Row& r : rows) {
                    if (y > p0.y + sz.y) break;
                    if (r.group) {
                        d->AddRectFilled(ImVec2(p0.x, y), ImVec2(p0.x + sz.x, y + rowH), IM_COL32(72, 169, 230, 18));
                        // group summary keys
                        std::vector<float> ts;
                        for (const auto& tr : tl.tracks) if (std::strcmp(groupOf(tr.id), r.id.c_str()) == 0) for (const auto& k : tr.keys) ts.push_back(k.t);
                        for (float t : ts) drawDiamond(ImVec2(tx(t), y + rowH * 0.5f), 5.0f, IM_COL32(120, 170, 210, 255), false);
                        y += rowH;
                        continue;
                    }
                    if ((int((y - lane0.y) / rowH) & 1) == 0) d->AddRectFilled(ImVec2(p0.x, y), ImVec2(p0.x + sz.x, y + rowH), IM_COL32(255, 255, 255, 6));
                    if (r.track >= 0) {
                        TimelineTrack& tr = tl.tracks[size_t(r.track)];
                        for (size_t k = 0; k < tr.keys.size(); ++k) {
                            const ImVec2 c(tx(tr.keys[k].t), y + rowH * 0.5f);
                            keyPos.push_back({{r.track, int(k)}, c});
                            uiProbeRect("key:" + tr.id + ":" + std::to_string(k), c.x - 5, c.y - 5, c.x + 5, c.y + 5);
                            // interpolation hint between keys
                            if (k + 1 < tr.keys.size()) {
                                const ImU32 lc = tr.keys[k].interp == KeyInterp::Step ? kU32Border : IM_COL32(110, 120, 135, 140);
                                d->AddLine(ImVec2(c.x + 6, c.y), ImVec2(tx(tr.keys[k + 1].t) - 6, c.y), lc, tr.keys[k].interp == KeyInterp::Step ? 1.0f : 2.0f);
                            }
                            drawDiamond(c, 5.5f, tr.muted ? kU32TextDisabled : IM_COL32(220, 226, 235, 255), tr.keys[k].selected);
                        }
                    }
                    y += rowH;
                }
            } else {
                d->AddText(ImVec2(p0.x + 12, y + 6), kU32TextMuted, tl.hasAnimation() ? "Summary of all keys and NLA strips. Dope Sheet / Graph Editor / NLA for editing."
                                                                                  : "No animation yet: pose the character and press Key Pose / Key Face (or enable Auto-key).");
            }
        } else if (ui.animEditor == 2) {
            // ------------------------------------------------- Graph Editor: F-curves with Bezier handles (Phase 20 axes)
            auto unitSuffix = [](const std::string& u) { return u == "deg" ? "\xc2\xb0" : (u == "m" ? " m" : ""); };
            auto unitTitle = [](const std::string& u) {
                return u == "deg" ? "Rotation / angle (deg)" : u == "m" ? "Translation (m)" : u == "norm" ? "Normalised (each curve to -1..1)" : "Weight (0-1)";
            };
            // value axis: "nice" ticks (1/2/5 x 10^n) labelled in the axis unit, left gutter
            {
                const float span = std::max(1e-6f, ghi - glo);
                const float raw = span / std::max(2.0f, laneH / 42.0f);
                const float p10 = std::pow(10.0f, std::floor(std::log10(raw)));
                const float stepV = raw / p10 < 1.5f ? p10 : raw / p10 < 3.5f ? 2.0f * p10 : raw / p10 < 7.5f ? 5.0f * p10 : 10.0f * p10;
                for (float v = std::ceil(glo / stepV) * stepV; v <= ghi; v += stepV) {
                    const bool zero = std::abs(v) < stepV * 1e-3f;
                    d->AddLine(ImVec2(p0.x + 46.0f, vy(v)), ImVec2(p0.x + sz.x, vy(v)), zero ? kU32TextDisabled : kU32Border);
                    char b[32];
                    const int prec = stepV >= 1.0f ? 0 : (stepV >= 0.1f ? 1 : 2);
                    std::snprintf(b, sizeof(b), "%.*f%s", prec, zero ? 0.0f : v, graphUnit == "norm" ? "" : unitSuffix(graphUnit));
                    const ImVec2 ts = ImGui::CalcTextSize(b);
                    d->AddText(ImVec2(p0.x + 42.0f - ts.x, vy(v) - ts.y * 0.5f), kU32TextMuted, b);
                }
                d->AddLine(ImVec2(p0.x + 46.0f, lane0.y), ImVec2(p0.x + 46.0f, lane0.y + laneH), kU32Border);
                d->AddText(ImVec2(p0.x + 52.0f, lane0.y + 2.0f), kU32TextDisabled, unitTitle(graphUnit));
                // time axis title (seconds at the bottom edge; frames are on the ruler)
                const float sStep = (vt1 - vt0) > 8.0f ? 2.0f : ((vt1 - vt0) > 3.0f ? 1.0f : 0.5f);
                for (float t = std::ceil(vt0 / sStep) * sStep; t <= vt1; t += sStep) {
                    char b[16];
                    std::snprintf(b, sizeof(b), "%.1fs", t);
                    d->AddText(ImVec2(tx(t) + 2.0f, lane0.y + laneH - 15.0f), kU32TextDisabled, b);
                }
            }
            static const ImU32 kCurveCols[6] = {IM_COL32(230, 120, 110, 255), IM_COL32(120, 200, 120, 255), IM_COL32(110, 160, 240, 255),
                                                IM_COL32(230, 190, 90, 255), IM_COL32(200, 130, 220, 255), IM_COL32(110, 210, 210, 255)};
            static const char kInterpGlyph[kKeyInterpCount] = {'L', 'S', 'C', 'B', 'I', 'O', 'E'};
            float legendY = lane0.y + 26.0f;   // below the key toolbar row
            for (size_t gi = 0; gi < graphTracks.size(); ++gi) {
                const int ti = graphTracks[gi];
                TimelineTrack& tr = tl.tracks[size_t(ti)];
                const bool active = tr.id == ui.tlSelTrack || (ui.tlSelTrack.empty() && gi == 0);
                const ImU32 col = tr.muted ? kU32TextDisabled : kCurveCols[gi % 6];
                ImVec2 prev;
                const int N = int(std::clamp(sz.x / 3.0f, 60.0f, 400.0f));
                for (int s = 0; s <= N; ++s) {
                    const float t = vt0 + (vt1 - vt0) * s / float(N);
                    float ev = 0.0f;   // the EVALUATED channel (quaternion joints, NLA) - what playback applies
                    if (!tl.evaluateChannel(tr.id, t, ev)) ev = tr.evaluate(t);
                    const ImVec2 q(tx(t), vy(toAxis(ti, ev)));
                    if (s) d->AddLine(prev, q, col, active ? 2.6f : 1.6f);
                    prev = q;
                }
                // legend: label, unit, value at the playhead
                std::string label = tr.id;
                for (const auto& c : ch) if (c.id == tr.id) label = c.label;
                float pv = 0.0f;
                if (!tl.evaluateChannel(tr.id, tl.time, pv)) pv = tr.evaluate(tl.time);
                char lg[160];
                const std::string u = channelUnit(tr.id);
                std::snprintf(lg, sizeof(lg), "%s  %.3g%s", label.c_str(), pv, unitSuffix(u));
                const float lx = p0.x + sz.x - 250.0f;
                d->AddRectFilled(ImVec2(lx, legendY + 4.0f), ImVec2(lx + 10.0f, legendY + 10.0f), col);
                d->AddText(ImVec2(lx + 16.0f, legendY), active ? kU32TextPrimary : kU32TextMuted, lg);
                legendY += 15.0f;
                // playhead value marker
                d->AddCircleFilled(ImVec2(tx(tl.time), vy(toAxis(ti, pv))), 3.5f, col);
                for (size_t k = 0; k < tr.keys.size(); ++k) {
                    TimelineKey& key = tr.keys[k];
                    const ImVec2 c(tx(key.t), vy(toAxis(ti, key.v)));
                    keyPos.push_back({{ti, int(k)}, c});
                    uiProbeRect("gkey:" + tr.id + ":" + std::to_string(k), c.x - 5, c.y - 5, c.x + 5, c.y + 5);
                    // handles of selected keys on Bezier segments (left: previous segment Bezier; right: own segment Bezier)
                    if (key.selected) {
                        float lt, lv, rt, rv;
                        tr.handlesOf(k, lt, lv, rt, rv);
                        const bool hasL = k > 0 && tr.keys[k - 1].interp == KeyInterp::Bezier, hasR = k + 1 < tr.keys.size() && key.interp == KeyInterp::Bezier;
                        if (hasL) {
                            const ImVec2 h(tx(key.t + lt), vy(toAxis(ti, key.v + lv)));
                            d->AddLine(c, h, IM_COL32(200, 200, 200, 160)); d->AddCircleFilled(h, 4.0f, IM_COL32(240, 240, 240, 255));
                            handlePos.push_back({{ti, int(k)}, true, h});
                            uiProbeRect("handle:" + tr.id + ":" + std::to_string(k) + ":L", h.x - 5, h.y - 5, h.x + 5, h.y + 5);
                        }
                        if (hasR) {
                            const ImVec2 h(tx(key.t + rt), vy(toAxis(ti, key.v + rv)));
                            d->AddLine(c, h, IM_COL32(200, 200, 200, 160)); d->AddCircleFilled(h, 4.0f, IM_COL32(240, 240, 240, 255));
                            handlePos.push_back({{ti, int(k)}, false, h});
                            uiProbeRect("handle:" + tr.id + ":" + std::to_string(k) + ":R", h.x - 5, h.y - 5, h.x + 5, h.y + 5);
                        }
                    }
                    d->AddCircleFilled(c, 5.0f, key.selected ? kU32Warn : IM_COL32(240, 240, 240, 255));
                    d->AddCircle(c, 5.0f, IM_COL32(0, 0, 0, 180));
                    // interpolation of the segment that starts here (L linear, S smooth, C constant, B bezier, I/O/E ease)
                    if (k + 1 < tr.keys.size()) {
                        const char g[2] = {kInterpGlyph[int(key.interp) % kKeyInterpCount], 0};
                        d->AddText(ImVec2(c.x + 6.0f, c.y + 3.0f), kU32TextDisabled, g);
                    }
                    if (std::abs(m.x - c.x) < 6.0f && std::abs(m.y - c.y) < 6.0f && hovered) {
                        ImGui::SetTooltip("%s\nframe %d  (%.3f s)\n%.4g%s   %s", label.c_str(), int(std::lround(key.t * tl.fps)), key.t, key.v, unitSuffix(u),
                                          keyInterpName(key.interp));
                    }
                }
            }
            // playhead
            d->AddLine(ImVec2(tx(tl.time), lane0.y), ImVec2(tx(tl.time), lane0.y + laneH), IM_COL32(222, 107, 117, 200), 1.5f);
            for (int ti : hiddenTracks) {   // other units: listed, not drawn on a misleading shared axis
                std::string label = tl.tracks[size_t(ti)].id;
                for (const auto& c : ch) if (c.id == label) label = c.label;
                char lg[160];
                std::snprintf(lg, sizeof(lg), "%s  (%s - other unit, enable Normalize)", label.c_str(), unitTitle(channelUnit(tl.tracks[size_t(ti)].id)));
                d->AddText(ImVec2(p0.x + sz.x - 250.0f, legendY), kU32TextDisabled, lg);
                legendY += 15.0f;
            }
            if (graphTracks.empty()) d->AddText(ImVec2(p0.x + 52, lane0.y + 22), kU32TextMuted, "No curves: key some channels, then tick them in the channel list.");
        } else {
            // ------------------------------------------------- NLA: layers with strips
            int layers = 1;
            for (const auto& s : tl.strips) layers = std::max(layers, s.layer + 2);
            const float lh = std::min(34.0f, laneH / float(std::max(1, layers)));
            for (int L = 0; L < layers; ++L) {
                const float yb = lane0.y + laneH - lh * float(L + 1);
                d->AddRectFilled(ImVec2(p0.x, yb), ImVec2(p0.x + sz.x, yb + lh - 2), (L & 1) ? IM_COL32(255, 255, 255, 6) : IM_COL32(255, 255, 255, 12));
                char b[24]; std::snprintf(b, sizeof(b), "Layer %d", L);
                d->AddText(ImVec2(p0.x + 4, yb + 2), kU32TextDisabled, b);
            }
            if (tl.hasKeys()) {   // the active action evaluates on top of the strips (Blender order)
                const float yb = lane0.y + 2;
                float a0 = 1e9f, a1 = -1e9f;
                for (auto& tr : tl.tracks) for (auto& k : tr.keys) { a0 = std::min(a0, k.t); a1 = std::max(a1, k.t); }
                d->AddRectFilled(ImVec2(tx(a0), yb), ImVec2(std::max(tx(a1), tx(a0) + 6), yb + 14), IM_COL32(226, 172, 88, 140), 3.0f);
                d->AddText(ImVec2(tx(a0) + 4, yb), IM_COL32(20, 20, 20, 255), "Action");
            }
            for (size_t i = 0; i < tl.strips.size(); ++i) {
                const NlaStrip& s = tl.strips[i];
                const float yb = lane0.y + laneH - lh * float(s.layer + 1);
                const ImRect r(ImVec2(tx(s.start), yb + 3), ImVec2(std::max(tx(s.end(tl.clips)), tx(s.start) + 8), yb + lh - 5));
                stripRects.push_back({int(i), r});
                uiProbeRect("strip:" + std::to_string(i), r.Min.x, r.Min.y, r.Max.x, r.Max.y);
                const bool sel = ui.nlaSelStrip == int(i);
                d->AddRectFilled(r.Min, r.Max, s.muted ? IM_COL32(80, 84, 92, 200) : (s.blend == 1 ? IM_COL32(150, 110, 200, 220) : IM_COL32(75, 183, 139, 220)), 4.0f);
                if (sel) d->AddRect(r.Min, r.Max, kU32Warn, 4.0f, 0, 2.0f);
                // repeat boundaries + blend ramps
                const float clen = (s.clip >= 0 && s.clip < int(tl.clips.size())) ? tl.clips[size_t(s.clip)].length / std::max(0.01f, s.speed) : 0.0f;
                for (int k = 1; k < s.repeats; ++k) d->AddLine(ImVec2(tx(s.start + clen * k), r.Min.y), ImVec2(tx(s.start + clen * k), r.Max.y), IM_COL32(0, 0, 0, 120));
                if (s.blendIn > 0) d->AddLine(ImVec2(r.Min.x, r.Max.y), ImVec2(tx(s.start + s.blendIn), r.Min.y), IM_COL32(255, 255, 255, 150));
                if (s.blendOut > 0) d->AddLine(ImVec2(tx(s.end(tl.clips) - s.blendOut), r.Min.y), ImVec2(r.Max.x, r.Max.y), IM_COL32(255, 255, 255, 150));
                char b[96]; std::snprintf(b, sizeof(b), "%s%s x%d", s.name.c_str(), s.speed != 1.0f ? " (speed)" : "", s.repeats);
                d->AddText(ImVec2(r.Min.x + 5, r.Min.y + 2), IM_COL32(15, 18, 22, 255), b);
            }
            if (tl.strips.empty()) d->AddText(ImVec2(p0.x + 12, lane0.y + 8), kU32TextMuted, "No strips: key an action, then Push Down (left) to make a clip.");
        }
        d->PopClipRect();

        // ----------------------------------------------------------- mouse interaction
        for (auto& [ref, isL, pos] : handlePos) if (std::hypot(m.x - pos.x, m.y - pos.y) < 7.0f) { hit.kind = 2; hit.ref = ref; hit.left = isL; }
        if (!hit.kind) for (auto& [ref, pos] : keyPos) if (std::abs(m.x - pos.x) < 7.0f && std::abs(m.y - pos.y) < 7.0f) { hit.kind = 1; hit.ref = ref; }
        if (!hit.kind) for (auto& [i, r] : stripRects) if (r.Contains(m)) { hit.kind = 3; hit.strip = i; }
        if (ImGui::IsItemActivated() && io.MouseDown[0]) {
            // the press position is ImGui's recorded click point: by the frame the item activates the pointer may already
            // have moved (found by the Phase 18 GUI drag test: keys landed ~2 frames short)
            const ImVec2 cp = io.MouseClickedPos[0];
            V.press = cp; V.pressT = xt(cp.x); V.pressV = yv(cp.y); V.moved = false; V.orig.clear();
            hit = Hit{};
            for (auto& [ref, isL, pos] : handlePos) if (std::hypot(cp.x - pos.x, cp.y - pos.y) < 7.0f) { hit.kind = 2; hit.ref = ref; hit.left = isL; }
            if (!hit.kind) for (auto& [ref, pos] : keyPos) if (std::abs(cp.x - pos.x) < 7.0f && std::abs(cp.y - pos.y) < 7.0f) { hit.kind = 1; hit.ref = ref; }
            if (!hit.kind) for (auto& [i, r] : stripRects) if (r.Contains(cp)) { hit.kind = 3; hit.strip = i; }
            const bool inRuler = cp.y < p0.y + rulerH;
            if (inRuler) {
                V.mode = std::abs(m.x - tx(tl.rangeStart)) < 6 ? View::RangeStart : std::abs(m.x - tx(tl.playEnd())) < 6 ? View::RangeEnd : View::Scrub;
            } else if (hit.kind == 2) {
                V.mode = View::Handle; V.handleKey = hit.ref; V.handleLeft = hit.left;
            } else if (hit.kind == 1) {
                TimelineKey& k = tl.tracks[size_t(hit.ref.track)].keys[size_t(hit.ref.key)];
                if (io.KeyShift) k.selected = !k.selected;
                else if (!k.selected) { clearSelection(tl); k.selected = true; }
                ui.tlSelTrack = tl.tracks[size_t(hit.ref.track)].id;
                V.mode = View::MoveKeys;
                for (auto r : selectedKeys(tl)) V.orig.push_back({r, tl.tracks[size_t(r.track)].keys[size_t(r.key)]});
            } else if (hit.kind == 3) {
                ui.nlaSelStrip = hit.strip;
                V.mode = View::MoveStrip; V.strip = hit.strip; V.stripStart0 = tl.strips[size_t(hit.strip)].start; V.stripLayer0 = tl.strips[size_t(hit.strip)].layer;
            } else {
                if (!io.KeyShift && ui.animEditor != 3) clearSelection(tl);
                V.mode = ui.animEditor == 0 ? View::Scrub : (ui.animEditor == 3 ? View::Scrub : View::Box);
                if (ui.animEditor == 3) ui.nlaSelStrip = -1;
            }
        }
        if (ImGui::IsItemActive() && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            const float dt = xt(m.x) - V.pressT;
            if (std::abs(m.x - V.press.x) > 2 || std::abs(m.y - V.press.y) > 2) V.moved = true;
            switch (V.mode) {
                case View::Scrub: tl.time = snapT(xt(m.x)); changed = true; break;
                case View::RangeStart: tl.rangeStart = std::clamp(snapT(xt(m.x)), 0.0f, tl.playEnd() - 1.0f / tl.fps); break;
                case View::RangeEnd: tl.rangeEnd = std::clamp(snapT(xt(m.x)), tl.rangeStart + 1.0f / tl.fps, tl.duration); break;
                case View::MoveKeys:
                    if (V.moved)
                        for (auto& [r, k0] : V.orig) {
                            TimelineKey& k = tl.tracks[size_t(r.track)].keys[size_t(r.key)];
                            k.t = std::clamp(V.snap ? tl.snap(k0.t + dt) : k0.t + dt, 0.0f, tl.duration);
                            if (ui.animEditor == 2) k.v = k0.v + (yv(m.y) - V.pressV) / axisScale(r.track);   // graph: time and value (track units)
                            changed = true;
                        }
                    break;
                case View::Handle: {
                    TimelineTrack& tr = tl.tracks[size_t(V.handleKey.track)];
                    TimelineKey& k = tr.keys[size_t(V.handleKey.key)];
                    float lt, lv, rt, rv;
                    tr.handlesOf(size_t(V.handleKey.key), lt, lv, rt, rv);
                    const float ht = xt(m.x) - k.t, hv = (yv(m.y) - toAxis(V.handleKey.track, k.v)) / axisScale(V.handleKey.track);
                    if (V.handleLeft) { lt = std::min(-1e-3f, ht); lv = hv; } else { rt = std::max(1e-3f, ht); rv = hv; }
                    if (!io.KeyAlt) {   // aligned: the opposite handle keeps its length, mirrors the direction
                        const float len = V.handleLeft ? std::hypot(rt, rv) : std::hypot(lt, lv);
                        const float dx = V.handleLeft ? -lt : -rt, dy = V.handleLeft ? -lv : -rv, dl = std::max(1e-6f, std::hypot(dx, dy));
                        if (V.handleLeft) { rt = std::max(1e-3f, dx / dl * len); rv = dy / dl * len; } else { lt = std::min(-1e-3f, dx / dl * len); lv = dy / dl * len; }
                    }
                    k.lt = lt; k.lv = lv; k.rt = rt; k.rv = rv; k.handleMode = io.KeyAlt ? 1 : 2;
                    changed = true;
                    break;
                }
                case View::MoveStrip: {
                    NlaStrip& s = tl.strips[size_t(V.strip)];
                    s.start = std::max(0.0f, V.snap ? tl.snap(V.stripStart0 + dt) : V.stripStart0 + dt);
                    const int layers = std::max(1, int(laneH / 30.0f));
                    s.layer = std::clamp(V.stripLayer0 + int(std::round((V.press.y - m.y) / std::min(34.0f, laneH / float(layers)))), 0, 16);
                    // the duration grows on release only: growing it here rescaled the view under the pointer mid-drag
                    changed = true;
                    break;
                }
                case View::Box: {
                    d->AddRectFilled(V.press, m, IM_COL32(72, 169, 230, 40));
                    d->AddRect(V.press, m, kU32Accent);
                    break;
                }
                default: break;
            }
        }
        if (ImGui::IsItemDeactivated()) {
            if (V.mode == View::Box) {
                const ImRect box(ImMin(V.press, m), ImMax(V.press, m));
                for (auto& [r, pos] : keyPos) if (box.Contains(pos)) tl.tracks[size_t(r.track)].keys[size_t(r.key)].selected = true;
                if (!V.moved) tl.time = snapT(xt(m.x)), changed = true;   // plain click on empty space: move the playhead
            }
            if (V.mode == View::MoveKeys && V.moved) { sortAll(tl); commit = true; }
            if (V.mode == View::MoveStrip && V.strip >= 0 && V.strip < int(tl.strips.size())) tl.duration = std::max(tl.duration, tl.strips[size_t(V.strip)].end(tl.clips));
            if (V.mode == View::Handle || V.mode == View::MoveStrip || V.mode == View::RangeStart || V.mode == View::RangeEnd) commit = true;
            V.mode = View::None;
        }
        // context menu (right click): interpolation, copy/paste/delete
        if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
            if (hit.kind == 1) { TimelineKey& k = tl.tracks[size_t(hit.ref.track)].keys[size_t(hit.ref.key)]; if (!k.selected) { clearSelection(tl); k.selected = true; } }
            ImGui::OpenPopup("##animCtx");
        }
        if (ImGui::BeginPopup("##animCtx")) {
            const bool any = !selectedKeys(tl).empty();
            if (ImGui::BeginMenu("Interpolation", any)) {
                for (int i = 0; i < kKeyInterpCount; ++i) if (ImGui::MenuItem(keyInterpName(KeyInterp(i)))) { setSelectedInterp(tl, KeyInterp(i)); commit = changed = true; }
                ImGui::EndMenu();
            }
            if (ImGui::MenuItem("Copy", "Ctrl+C", false, any)) copySelected(tl);
            if (ImGui::MenuItem("Paste at playhead", "Ctrl+V", false, !V.clipboard.empty())) { pasteAt(tl, tl.time); commit = changed = true; }
            if (ImGui::MenuItem("Duplicate to playhead", "Ctrl+D", false, any)) { copySelected(tl); pasteAt(tl, tl.time); commit = changed = true; }
            if (ImGui::MenuItem("Delete", "X", false, any)) { deleteSelected(tl); commit = changed = true; }
            if (ImGui::MenuItem("Auto handles", nullptr, false, any)) { for (auto& tr : tl.tracks) for (auto& k : tr.keys) if (k.selected) k.handleMode = 0; commit = changed = true; }
            ImGui::EndPopup();
        }
        // keyboard (while the editor is hovered)
        if (hovered && !io.WantTextInput) {
            if (ImGui::IsKeyPressed(ImGuiKey_A, false) && !io.KeyCtrl) { if (io.KeyAlt) clearSelection(tl); else for (auto& tr : tl.tracks) for (auto& k : tr.keys) k.selected = true; }
            if (ImGui::IsKeyPressed(ImGuiKey_Delete, false) || (ImGui::IsKeyPressed(ImGuiKey_X, false) && !io.KeyCtrl)) { if (deleteSelected(tl)) commit = changed = true; }
            if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_C, false)) copySelected(tl);
            if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_V, false)) { pasteAt(tl, tl.time); commit = changed = true; }
            if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_D, false)) { copySelected(tl); pasteAt(tl, tl.time); commit = changed = true; }
            if (ImGui::IsKeyPressed(ImGuiKey_T, false)) ImGui::OpenPopup("##animCtx");
        }
        // playhead
        d->AddLine(ImVec2(tx(tl.time), p0.y), ImVec2(tx(tl.time), p0.y + sz.y), IM_COL32(225, 106, 112, 255), 2.0f);
        {
            char tb[40];
            std::snprintf(tb, sizeof(tb), " %d ", int(std::lround(tl.time * tl.fps)));
            const ImVec2 ts = ImGui::CalcTextSize(tb);
            d->AddRectFilled(ImVec2(tx(tl.time) - ts.x * 0.5f, p0.y), ImVec2(tx(tl.time) + ts.x * 0.5f, p0.y + rulerH - 2), IM_COL32(225, 106, 112, 255), 3.0f);
            d->AddText(ImVec2(tx(tl.time) - ts.x * 0.5f, p0.y + 2), IM_COL32(20, 20, 24, 255), tb);
        }
        // ---------------- NLA strip properties (compact row over the lanes)
        if (ui.animEditor == 3 && ui.nlaSelStrip >= 0 && ui.nlaSelStrip < int(tl.strips.size())) {
            NlaStrip& s = tl.strips[size_t(ui.nlaSelStrip)];
            ScopedFont sm(ctx.fontSmall);
            ImGui::SetCursorScreenPos(ImVec2(p0.x + 70.0f, p0.y + rulerH + 2.0f));
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(5, 2));
            bool e = false, done = false;
            auto fld = [&](const char* lbl, float* v, float spd, float lo, float hi, const char* fmt) {
                ImGui::SetNextItemWidth(70); e |= ImGui::DragFloat(lbl, v, spd, lo, hi, fmt); done |= ImGui::IsItemDeactivatedAfterEdit(); ImGui::SameLine(0, 6);
            };
            ImGui::TextColored(kColAccent, "%s", s.name.c_str()); ImGui::SameLine(0, 8);
            fld("Start", &s.start, 0.02f, 0.0f, 600.0f, "%.2fs");
            fld("Speed", &s.speed, 0.01f, 0.05f, 20.0f, "%.2fx");
            ImGui::SetNextItemWidth(48); e |= ImGui::DragInt("Repeats", &s.repeats, 0.05f, 1, 100); done |= ImGui::IsItemDeactivatedAfterEdit(); ImGui::SameLine(0, 6);
            ImGui::SetNextItemWidth(60); e |= ImGui::SliderFloat("Influence", &s.influence, 0.0f, 1.0f, "%.2f"); done |= ImGui::IsItemDeactivatedAfterEdit(); ImGui::SameLine(0, 6);
            fld("Blend in", &s.blendIn, 0.01f, 0.0f, 10.0f, "%.2fs");
            fld("Blend out", &s.blendOut, 0.01f, 0.0f, 10.0f, "%.2fs");
            static const char* kBl[2] = {"Replace", "Add"};
            ImGui::SetNextItemWidth(78); if (ImGui::Combo("##stripblend", &s.blend, kBl, 2)) { e = done = true; }
            uiProbeNote("Blend mode");
            ImGui::SameLine(0, 6);
            if (ImGui::Checkbox("Mute", &s.muted)) e = done = true;
            ImGui::SameLine(0, 6);
            const bool del = ImGui::SmallButton("Delete Strip");
            ImGui::PopStyleVar();
            if (e) { s.speed = std::max(0.05f, s.speed); s.repeats = std::max(1, s.repeats); changed = true; }
            if (done) { tl.duration = std::max(tl.duration, s.end(tl.clips)); commit = true; }
            if (del) { tl.strips.erase(tl.strips.begin() + ui.nlaSelStrip); ui.nlaSelStrip = -1; commit = changed = true; }
        }
        // ---------------- Phase 20 graph view tools (bottom-right): normalise units, fit selection, fit all
        if (ui.animEditor == 2) {
            ImGui::SetCursorScreenPos(ImVec2(p0.x + sz.x - 3.0f * (ui20::kDense + 2.0f) - 10.0f, p0.y + sz.y - ui20::kDense - 6.0f));
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(2.0f, 0.0f));
            if (ui20::iconButton(fbicon::kSigma, "Normalize", nullptr, "Overlay curves of different units, each scaled to -1..1 (off: one unit per axis)",
                                 V.normalize, ui20::kDense, true, false)) V.normalize = !V.normalize;
            ImGui::SameLine();
            if (ui20::iconButton(fbicon::kFocus, "Frame selected keys", "F", nullptr, false, ui20::kDense, true, false)) V.fitSel = true;
            ImGui::SameLine();
            if (ui20::iconButton(fbicon::kMaximize2, "Frame all", "Home", nullptr, false, ui20::kDense, true, false)) {
                V.t0 = 0; V.t1 = -1; ui.graphZoomY = 1.0f; V.fitLo = 0.0f; V.fitHi = -1.0f;
            }
            ImGui::PopStyleVar();
        }
        // ---------------- selection tools (inside the editor child, on top of the canvas: allow-overlap canvas)
        const auto sel = selectedKeys(tl);
        if ((ui.animEditor == 1 || ui.animEditor == 2) && !sel.empty()) {
            ImGui::SetCursorScreenPos(ImVec2(std::max(p0.x + 60.0f, p0.x + sz.x - 600.0f), p0.y + rulerH + 3.0f));
            ScopedFont sm(ctx.fontSmall);
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(6, 2));
            static const KeyInterp kQuick[6] = {KeyInterp::Step, KeyInterp::Linear, KeyInterp::Bezier, KeyInterp::EaseIn, KeyInterp::EaseOut, KeyInterp::EaseInOut};
            for (int i = 0; i < 6; ++i) {
                if (i) ImGui::SameLine(0, 2);
                if (ImGui::SmallButton(keyInterpName(kQuick[i]))) { setSelectedInterp(tl, kQuick[i]); commit = changed = true; }
            }
            ImGui::SameLine(0, 8);
            if (ImGui::SmallButton("Copy##k")) copySelected(tl);
            ImGui::SameLine(0, 2);
            if (ImGui::SmallButton("Paste##k")) { pasteAt(tl, tl.time); commit = changed = true; }
            ImGui::SameLine(0, 2);
            if (ImGui::SmallButton("Duplicate##k")) { copySelected(tl); pasteAt(tl, tl.time); commit = changed = true; }
            ImGui::SameLine(0, 2);
            if (ImGui::SmallButton("Delete##k")) { deleteSelected(tl); commit = changed = true; }
            ImGui::SameLine(0, 6);
            static float scaleT = 1.0f;
            ImGui::SetNextItemWidth(70);
            ImGui::DragFloat("##kscale", &scaleT, 0.01f, 0.1f, 4.0f, ui.animEditor == 2 ? "val x%.2f" : "time x%.2f");
            uiProbeNote("Scale factor");
            ImGui::SameLine(0, 2);
            if (ImGui::SmallButton("Scale##k")) { if (ui.animEditor == 2) scaleSelectedValue(tl, scaleT); else scaleSelectedTime(tl, scaleT); commit = changed = true; }
            ImGui::PopStyleVar();
            // numeric properties of the active key (single selection)
            if (sel.size() == 1 && ui.animEditor == 2) {
                TimelineTrack& tr = tl.tracks[size_t(sel[0].track)];
                TimelineKey& k = tr.keys[size_t(sel[0].key)];
                ImGui::SetCursorScreenPos(ImVec2(p0.x + 14.0f, p0.y + sz.y - 26.0f));
                float kf = k.t * tl.fps;
                ImGui::SetNextItemWidth(80);
                if (ImGui::DragFloat("##kframe", &kf, 0.1f, 0.0f, tl.duration * tl.fps, "frame %.1f")) { k.t = std::clamp(kf / tl.fps, 0.0f, tl.duration); changed = true; }
                uiProbeNote("Key frame");
                if (ImGui::IsItemDeactivatedAfterEdit()) { sortAll(tl); commit = true; }
                ImGui::SameLine(0, 4);
                ImGui::SetNextItemWidth(90);
                {
                    const std::string u = channelUnit(tr.id);
                    const char* fmt = u == "deg" ? "value %.2f deg" : u == "m" ? "value %.4f m" : "value %.3f";
                    if (ImGui::DragFloat("##kval", &k.v, u == "deg" ? 0.1f : 0.005f, -1000.0f, 1000.0f, fmt)) changed = true;
                }
                uiProbeNote("Key value");
                if (ImGui::IsItemDeactivatedAfterEdit()) commit = true;
                ImGui::SameLine(0, 4);
                ImGui::TextColored(kColTextMuted, "%s  %s", tr.id.c_str(), keyInterpName(k.interp));
            }
        }
        ImGui::EndChild();
        }

    }

    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
    if (commit) gHistory.pushIfChanged(ctx);
    V.lastHistoryVersion = studioHistoryVersion();
    if ((changed || commit) && tl.hasAnimation()) {   // every edit previews immediately through the evaluated timeline
        tl.apply(ch);
        ctx.dirtyGeometry = true;
    }
}
