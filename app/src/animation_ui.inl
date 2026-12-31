// Phase 18 animation dock: Timeline, Dope Sheet, Graph Editor (F-curves) and NLA clip editor over the same Timeline data
// (Timeline.hpp). Included by CharacterCreatorUI.cpp after studio_ui.inl. Every edit writes the Timeline that playback
// evaluates (and pushes an undo snapshot); nothing here is decorative. Keys, handles and strips are registered with the UI
// probe ("key:<track>:<i>", "gkey:..", "handle:<track>:<i>:L|R", "strip:<i>") so the automation bridge can drag them.

namespace {
// (shared with the AI Assistant panel, included after this file)
struct PreviewTex { GLuint tex = 0; int w = 0, h = 0; bool failed = false; };
std::unordered_map<std::string, PreviewTex>& previewCache() { static std::unordered_map<std::string, PreviewTex> c; return c; }
// screenshot previews: PNGs written by the bridge (downsampled to <= 480 px wide on load)
const PreviewTex& previewTexture(const std::string& path) {
    auto& c = previewCache();
    auto it = c.find(path);
    if (it != c.end()) return it->second;
    PreviewTex t;
    int w = 0, h = 0, n = 0;
    unsigned char* px = stbi_load(path.c_str(), &w, &h, &n, 4);
    if (!px) { t.failed = true; return c[path] = t; }
    int step = 1;
    while (w / step > 480) ++step;
    const int ow = w / step, oh = h / step;
    std::vector<unsigned char> d(size_t(ow) * oh * 4);
    for (int y = 0; y < oh; ++y)
        for (int x = 0; x < ow; ++x) std::memcpy(&d[(size_t(y) * ow + x) * 4], &px[(size_t(y * step) * w + x * step) * 4], 4);
    stbi_image_free(px);
    glGenTextures(1, &t.tex);
    glBindTexture(GL_TEXTURE_2D, t.tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, ow, oh, 0, GL_RGBA, GL_UNSIGNED_BYTE, d.data());
    t.w = ow; t.h = oh;
    return c[path] = t;
}

}  // namespace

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
    enum Mode { None, MoveKeys, Box, Handle, Scrub, MoveStrip, TrimLeft, TrimRight, RangeStart, RangeEnd } mode = None;
    ImVec2 press;
    float pressT = 0.0f, pressV = 0.0f;
    std::vector<std::pair<KeyRef, TimelineKey>> orig;   // keys at press time
    KeyRef handleKey{-1, -1};
    bool handleLeft = false;
    int strip = -1;
    float stripStart0 = 0.0f;
    int stripLayer0 = 0;
    NlaStrip strip0;                      // the strip as it was when the drag began
    float laneH = 34.0f;
    // motion library
    int libTab = 0;                       // 0 motions, 1 expressions, 2 clips
    char libFind[48] = "";
    std::string mgFit;                    // motion graph the canvas was last framed for
    bool moved = false;
    uint64_t lastHistoryVersion = 0;
};
static View& view() { static View v; return v; }

static const char* groupOf(const std::string& id) {
    if (id.rfind("body.root", 0) == 0) return "Root";
    if (id.rfind("body.", 0) == 0) return "Body";
    if (id.rfind("facs", 0) == 0) return "FACS";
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

// stick figure in a box: left limbs green, right limbs red, as animation tools colour them
static void drawStick(ImDrawList* d, ImVec2 a, ImVec2 b, const StickPose& s, float alpha = 1.0f, float yaw = 0.45f) {
    if (!s.ok) return;
    static const int kBone[21][3] = {{0, 3, 0}, {3, 6, 0}, {6, 9, 0}, {9, 12, 0}, {12, 15, 0}, {9, 13, 1}, {13, 16, 1}, {16, 18, 1}, {18, 20, 1}, {20, 22, 1}, {9, 14, 2},
                                     {14, 17, 2}, {17, 19, 2}, {19, 21, 2}, {21, 23, 2}, {0, 1, 1}, {1, 4, 1}, {4, 7, 1}, {0, 2, 2}, {2, 5, 2}, {5, 8, 2}};
    const float h = b.y - a.y, k = h / 2.05f, cy = a.y + h * 0.47f, cx = 0.5f * (a.x + b.x), c = std::cos(yaw), sn = std::sin(yaw);
    auto P = [&](int j) { return ImVec2(cx + (s.p[j].x * c + s.p[j].z * sn) * k, cy - s.p[j].y * k); };
    const int A = int(255 * alpha);
    const ImU32 col[3] = {IM_COL32(214, 220, 230, A), IM_COL32(112, 204, 140, A), IM_COL32(236, 122, 112, A)};
    const float w = std::clamp(h * 0.045f, 1.1f, 3.0f);
    for (const auto& e : kBone) if (e[2] == 2) d->AddLine(P(e[0]), P(e[1]), col[2], w);
    for (const auto& e : kBone) if (e[2] == 0) d->AddLine(P(e[0]), P(e[1]), col[0], w * 1.25f);
    for (const auto& e : kBone) if (e[2] == 1) d->AddLine(P(e[0]), P(e[1]), col[1], w);
    d->AddLine(P(7), P(10), col[1], w); d->AddLine(P(8), P(11), col[2], w);
    const ImVec2 hd = P(15), nk = P(12);
    d->AddCircleFilled(ImVec2(hd.x + (hd.x - nk.x) * 0.6f, hd.y - h * 0.035f), h * 0.058f, col[0], 14);
}

static std::string clipped(const std::string& t, float w) {
    if (ImGui::CalcTextSize(t.c_str()).x <= w) return t;
    std::string s = t;
    while (s.size() > 1 && ImGui::CalcTextSize((s + "..").c_str()).x > w) s.pop_back();
    return s + "..";
}

// a library item lands on the timeline: the editor shows and plays it at once
static bool addFromLibrary(CharacterCreatorContext& ctx, CharacterCreatorUIState& ui, const std::string& name, float t, int layer) {
    Timeline& tl = *ctx.timeline;
    const bool first = !tl.hasAnimation();
    if (ctx.body && liveMotionActive(ctx.body)) { ctx.body->useMotionGraph = false; ctx.body->motion.setClip(-1); ctx.body->motion.playing = false; }
    const int si = addLibraryStrip(tl, ctx.body, name, t, layer);
    if (si < 0) { setStudioToast(ui, "That motion is not available"); return false; }
    ui.nlaSelStrip = si;
    if (ctx.body && !tl.faceClip(tl.strips[size_t(si)].clip)) ctx.body->enabled = true;
    tl.nlaEnabled = true;
    view().t1 = -1.0f; view().t0 = 0.0f;
    if (first) { tl.time = tl.strips[size_t(si)].start; tl.playing = true; }
    char msg[96];
    std::snprintf(msg, sizeof(msg), "%s added at %.2f s", tl.strips[size_t(si)].name.c_str(), tl.strips[size_t(si)].start);
    setStudioToast(ui, msg);
    return true;
}

// ---- Video tab (after RGB MoCap's flow): pick or drop a video, trim it, track it into a take, review the tracked video
// beside the character, then use the take like any library motion (click: at the playhead; drag: onto a lane).
struct VideoTabState {
    char name[48] = "";
    float start = 0.0f, end = 0.0f;
    std::vector<VideoTake> takes;
    bool listed = false;
    int captured = 0;                     // "Video: " motions registered when the list was read
    GLuint refTex = 0;
    int refW = 0, refH = 0;
    std::string refPath;
    struct RefPixels { std::string path; int w = 0, h = 0; unsigned char* px = nullptr; };
    std::future<RefPixels> refJob;   // the next frame, decoded off the UI thread
    std::string sel;                      // take shown in CORRECT
    float smooth = 1.0f, lock = 1.0f;     // re-solve settings, from the take shown (settingsOf) until edited
    std::string settingsOf;
    int edType = 0, edPart = 0;           // the edit being added (kEdTypes, kEdRegions / kEdSides)
    float edFrom = 0.0f, edTo = 0.5f;
};
static VideoTabState& vtab() { static VideoTabState s; return s; }

// lists artifacts/motion/takes and registers every take's motion, so the Motions tab, drag-and-drop and the bridge see them
static int capturedMotions(const BodySystem* body) {
    int n = 0;
    if (body) for (const auto& c : body->motion.clips()) n += c.name.rfind("Video: ", 0) == 0;
    return n;
}
static void refreshTakes(CharacterCreatorContext& ctx) {
    VideoTabState& S = vtab();
    S.takes = listVideoTakes(cc::platform::toUtf8(cc::app::artifactsDir("motion/takes")));
    S.listed = true;
    if (ctx.body)
        for (const auto& t : S.takes) {
            std::string err;
            if (ctx.body->motion.findClipIndex(videoTakeMotion(t.name)) < 0) loadVideoTake(*ctx.body, t, err);
        }
    S.captured = capturedMotions(ctx.body);
}

// one texture re-uploaded when the frame changes: a long take has hundreds of preview frames. Each is decoded on a worker
// (a cold disk read held whole frames up to 100 ms during playback); the panel shows the previous frame meanwhile
static bool refFrame(const std::string& path) {
    VideoTabState& S = vtab();
    using RP = VideoTabState::RefPixels;
    if (S.refJob.valid() && S.refJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        RP r = S.refJob.get();
        if (r.px) {
            if (!S.refTex) glGenTextures(1, &S.refTex);
            glBindTexture(GL_TEXTURE_2D, S.refTex);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, r.w, r.h, 0, GL_RGBA, GL_UNSIGNED_BYTE, r.px);
            stbi_image_free(r.px);
            S.refW = r.w; S.refH = r.h;
        }
    }
    if (path != S.refPath && !S.refJob.valid()) {
        S.refPath = path;
        S.refJob = std::async(std::launch::async, [path]() {
            RP r; r.path = path;
            int n = 0;
            r.px = stbi_load(path.c_str(), &r.w, &r.h, &n, 4);
            return r;
        });
    }
    return S.refTex != 0 && S.refW > 0;
}

// the take playing under the playhead (top-most unmuted strip of a video motion) and the take time there
static const VideoTake* takeAtPlayhead(const Timeline& tl, float& local) {
    const VideoTake* best = nullptr;
    int bestLayer = -1;
    for (const auto& s : tl.strips) {
        if (s.muted || s.clip < 0 || s.clip >= int(tl.clips.size()) || s.layer < bestLayer) continue;
        if (tl.time < s.start || tl.time >= s.end(tl.clips)) continue;
        const std::string& src = tl.clips[size_t(s.clip)].source;
        for (const auto& t : vtab().takes)
            if (src == "motion:" + videoTakeMotion(t.name)) {
                best = &t;
                bestLayer = s.layer;
                local = s.clipIn + std::fmod(tl.time - s.start, s.cycle(tl.clips)) * s.speed;
            }
    }
    return best;
}

// picture-in-picture over the viewport's bottom-left corner (above the dock): the tracked video with its skeleton at the
// playhead, beside the 3D character, while a take strip plays there (or, with the Video tab open, the newest take)
static void drawVideoReference(CharacterCreatorContext& ctx, ImVec2 bottomLeft, bool tabOpen) {
    VideoTabState& S = vtab();
    if (!ctx.timeline) return;
    if (!S.listed || S.captured != capturedMotions(ctx.body)) refreshTakes(ctx);
    float local = 0.0f;
    const VideoTake* t = takeAtPlayhead(*ctx.timeline, local);
    if (!t && tabOpen && !S.takes.empty()) t = &S.takes.front();
    if (!t || !refFrame(videoTakeFrame(*t, local))) return;
    const float h = 160.0f, w = std::min(320.0f, h * float(S.refW) / float(std::max(1, S.refH)));   // clear of a centred character
    ImGui::SetNextWindowPos(bottomLeft, ImGuiCond_Always, ImVec2(0.0f, 1.0f));
    ImGui::SetNextWindowBgAlpha(0.9f);
    const ImGuiWindowFlags fl = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                                ImGuiWindowFlags_NoNav | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoInputs;
    if (ImGui::Begin("##videoRef", nullptr, fl)) {
        ImGui::Image((ImTextureID)(intptr_t)S.refTex, ImVec2(w, w * float(S.refH) / float(std::max(1, S.refW))));
        uiProbeNote("Video reference");
        ScopedFont sm(ctx.fontSmall);
        ImGui::TextColored(kColTextMuted, "%s  %.2f / %.2f s", t->name.c_str(), local, t->duration);
    }
    ImGui::End();
}

// every frame: a finished tracking / re-solve job (started here, or by the agent through the bridge) is loaded once, on the main thread
static void pumpVideoJob(CharacterCreatorContext& ctx, CharacterCreatorUIState& ui) {
    const VideoJob& j = pollVideoJob();
    if (!j.finished || !ctx.body) return;
    const bool add = j.addAtPlayhead, again = j.resolve;
    VideoTake t;
    std::string err;
    if (finishVideoJob(*ctx.body, ctx.timeline, t, err)) {
        refreshTakes(ctx);
        vtab().sel = t.name;
        if (add && ctx.timeline) addFromLibrary(ctx, ui, videoTakeMotion(t.name), ctx.timeline->time);
        else setStudioToast(ui, again ? "Take solved again: its strips updated" : "Video tracked into a take");
    } else if (!err.empty()) setStudioToast(ui, err == "cancelled" ? "Video job cancelled" : err.c_str());
}

// take edits (pipeline/mocap/edits.py): ids as take.json stores them, labels as the panel shows them
static const char* const kEdTypes[] = {"ignore", "plant", "free", "hold", "upright"};
static const char* const kEdRegions[] = {"head", "left_arm", "right_arm", "arms", "left_leg", "right_leg", "legs", "body"};
static const char* const kEdSides[] = {"left", "right"};

// the take's quality over time: fit to the video per frame (green good, amber, red poor, grey not seen), the left and
// right foot contacts below, edits outlined, the playhead. Click sets where a new edit starts, Shift+click where it ends.
static void drawTakeStrip(const VideoTake& t, float at, float width) {
    VideoTabState& S = vtab();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float hFit = 12.0f, hLane = 5.0f, H = hFit + 2.0f * (hLane + 2.0f);
    ImGui::InvisibleButton("##takeStrip", ImVec2(width, H));
    uiProbeNote("Take quality strip");
    const float dur = std::max(t.duration, 1e-3f);
    const auto X = [&](float sec) { return p.x + width * std::clamp(sec / dur, 0.0f, 1.0f); };
    dl->AddRectFilled(p, ImVec2(p.x + width, p.y + H), IM_COL32(28, 28, 32, 255));
    const size_t n = t.frameFitPx.size();
    for (size_t i = 0; i < n; ++i) {
        const float v = t.frameFitPx[i];
        const ImU32 c = v < 0.0f ? IM_COL32(70, 70, 76, 255) : v < 8.0f ? IM_COL32(70, 170, 90, 255) : v < 20.0f ? IM_COL32(210, 160, 50, 255) : IM_COL32(200, 70, 60, 255);
        dl->AddRectFilled(ImVec2(p.x + width * float(i) / float(n), p.y), ImVec2(p.x + width * float(i + 1) / float(n) + 0.5f, p.y + hFit), c);
    }
    for (int sd = 0; sd < 2; ++sd) {
        const float y = p.y + hFit + 2.0f + float(sd) * (hLane + 2.0f);
        for (const auto& iv : t.contacts[sd]) dl->AddRectFilled(ImVec2(X(iv.x), y), ImVec2(std::max(X(iv.y), X(iv.x) + 1.0f), y + hLane), IM_COL32(90, 140, 230, 255));
    }
    for (const auto& e : t.edits) dl->AddRect(ImVec2(X(e.start), p.y), ImVec2(std::max(X(e.end), X(e.start) + 2.0f), p.y + H), IM_COL32(240, 240, 240, 220));
    dl->AddRectFilled(ImVec2(X(S.edFrom), p.y + H - 2.0f), ImVec2(std::max(X(S.edTo), X(S.edFrom) + 1.0f), p.y + H), IM_COL32(255, 255, 255, 160));
    if (at >= 0.0f) dl->AddLine(ImVec2(X(at), p.y), ImVec2(X(at), p.y + H), IM_COL32(255, 255, 255, 255));
    if (ImGui::IsItemHovered()) {
        const float sec = std::clamp((ImGui::GetIO().MousePos.x - p.x) / width, 0.0f, 1.0f) * dur;
        const size_t fi = std::min(n ? n - 1 : 0, size_t(sec * t.fps));
        if (n && t.frameFitPx[fi] >= 0.0f) ImGui::SetTooltip("%.2f s: %.0f px from the video\nclick: edit from here, shift+click: edit to here", sec, t.frameFitPx[fi]);
        else ImGui::SetTooltip("%.2f s: %s\nclick: edit from here, shift+click: edit to here", sec, n ? "not seen in the video" : "fit not recorded (solve again)");
        if (ImGui::IsItemClicked()) {
            (ImGui::GetIO().KeyShift ? S.edTo : S.edFrom) = sec;
            if (S.edTo < S.edFrom) std::swap(S.edFrom, S.edTo);
        }
    }
}

// a take's corrections changed: save them, reload the motion and re-bake the strips made from it
static void applyTakeCorrection(CharacterCreatorContext& ctx, CharacterCreatorUIState& ui, const VideoTake& t) {
    std::string err;
    if (!saveVideoTakeCorrection(t, err) || !ctx.body || !loadVideoTake(*ctx.body, t, err)) { setStudioToast(ui, err.c_str()); return; }
    if (ctx.timeline) rebakeVideoTake(*ctx.timeline, *ctx.body, t.name);
    ctx.body->markPoseDirty();
}

static bool drawVideoTab(CharacterCreatorContext& ctx, CharacterCreatorUIState& ui) {
    VideoTabState& S = vtab();
    Timeline& tl = *ctx.timeline;
    bool changed = false;
    if (!S.listed || S.captured != capturedMotions(ctx.body)) refreshTakes(ctx);   // also takes the agent tracked meanwhile
    const VideoJob& job = pollVideoJob();

    ImGui::BeginChild("##vidScroll", ImVec2(0, 0));
    const float avail = ImGui::GetContentRegionAvail().x;
    ImGui::TextColored(kColTextMuted, "TRACK A VIDEO");
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##vtPath", "Drop a video on the window, or its path", ui.mgVideoPath, sizeof(ui.mgVideoPath));
    uiProbeNote("Video path");
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##vtName", "Take name (default: the file name)", S.name, sizeof(S.name));
    uiProbeNote("Take name");
    const float hw = std::floor((avail - 4.0f) * 0.5f);
    ImGui::SetNextItemWidth(hw);
    ImGui::DragFloat("##vtStart", &S.start, 0.05f, 0.0f, 3600.0f, "From %.2f s");
    uiProbeNote("Trim start");
    ImGui::SameLine(0, 4);
    ImGui::SetNextItemWidth(hw);
    ImGui::DragFloat("##vtEnd", &S.end, 0.05f, 0.0f, 3600.0f, S.end > 0.0f ? "To %.2f s" : "To the end");
    uiProbeNote("Trim end");
    if (job.running) {
        char ov[64];
        std::snprintf(ov, sizeof(ov), "%s %d%%", job.stage.c_str(), int(std::lround(job.progress * 100.0f)));
        ImGui::ProgressBar(job.stage == "solving" ? -1.0f * float(ImGui::GetTime()) : job.progress, ImVec2(avail - 64.0f, 0), ov);
        uiProbeNote("Video job");
        ImGui::SameLine(0, 4);
        if (ImGui::Button("Cancel", ImVec2(-1, 0))) cancelVideoJob();
        ui20::tip("Cancel", nullptr, "Stops tracking or solving. An existing take of the same name is kept.");
        ImGui::TextColored(kColAccent, "%s %s... %.0f s  (the editor stays usable)", job.resolve ? "Solving" : "Tracking", job.name.c_str(), job.seconds);
    } else {
        ImGui::BeginDisabled(!ui.mgVideoPath[0]);
        if (ImGui::Button("Track Video", ImVec2(-1, 0))) {
            std::string err;
            if (!startVideoTrackJob(ui.mgVideoPath, S.name, S.start, S.end, true, err)) setStudioToast(ui, err.c_str());
        }
        ImGui::EndDisabled();
        ui20::tip("Track Video", nullptr, "MediaPipe body tracking on the CPU, then the whole take is fitted to the video with gravity, joint "
                                          "limits and foot contacts. Runs in the background; the take is added at the playhead.");
    }

    ImGui::Spacing();
    ImGui::TextColored(kColTextMuted, "TAKES");
    ImGui::SameLine(avail - 54.0f);
    if (ImGui::SmallButton("Refresh")) refreshTakes(ctx);
    if (S.takes.empty()) ImGui::TextColored(kColTextMuted, "No takes yet. Track a video above.");
    for (const auto& t : S.takes) {
        ImGui::PushID(t.name.c_str());
        const std::string motion = videoTakeMotion(t.name);
        const ImVec2 a = ImGui::GetCursorScreenPos(), sz(avail, 46.0f);
        const bool hit = ImGui::InvisibleButton("##take", sz);
        uiProbeNote("take:" + t.name);
        const bool hov = ImGui::IsItemHovered();
        ImDrawList* d = ImGui::GetWindowDrawList();
        const ImVec2 b(a.x + sz.x, a.y + sz.y);
        d->AddRectFilled(a, b, hov ? IM_COL32(44, 52, 66, 255) : IM_COL32(30, 34, 42, 255), 5.0f);
        d->AddRect(a, b, t.name == S.sel ? kU32Accent : hov ? kU32Accent : kU32Border, 5.0f);
        float tx = a.x + 6.0f;
        if (const PreviewTex& th = previewTexture(videoTakeFrame(t, t.duration * 0.25f)); th.tex) {
            const float ih = sz.y - 8.0f, iw = ih * float(th.w) / float(std::max(1, th.h));
            d->AddImageRounded((ImTextureID)(intptr_t)th.tex, ImVec2(a.x + 4, a.y + 4), ImVec2(a.x + 4 + iw, a.y + 4 + ih), ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, 3.0f);
            tx += iw + 2.0f;
        }
        d->AddText(ImVec2(tx, a.y + 6), kU32TextPrimary, clipped(t.name, b.x - tx - 6.0f).c_str());
        char info[96];
        if (t.reprojPx >= 0.0f)
            std::snprintf(info, sizeof(info), "%.1f s  %d%% tracked  fit %.0f px", t.duration, int(std::lround(t.trackedRatio * 100.0f)), t.reprojPx);
        else std::snprintf(info, sizeof(info), "%.1f s  %d%% tracked  (old solver)", t.duration, int(std::lround(t.trackedRatio * 100.0f)));
        const bool weak = t.trackedRatio < 0.8f || t.reprojPx > 25.0f;
        d->AddText(ImVec2(tx, a.y + 25), weak ? IM_COL32(235, 170, 80, 255) : kU32TextDisabled, info);
        ui20::tip(t.name.c_str(), nullptr, "Click: add at the playhead (and edit it below). Drag onto a lane: add it there. "
                                           "Fit: how far the solved body lands from the tracked joints in the video (lower is better).");
        if (ImGui::BeginDragDropSource()) {
            ImGui::SetDragDropPayload("FB_MOTION", motion.c_str(), motion.size() + 1);
            ImGui::TextUnformatted(motion.c_str());
            ImGui::EndDragDropSource();
        }
        if (hit) { changed |= addFromLibrary(ctx, ui, motion, tl.time); S.sel = t.name; }
        ImGui::PopID();
    }

    // CORRECT: load-time corrections (instant) and a re-solve from the saved landmarks (seconds, in the background)
    VideoTake* ct = nullptr;
    for (auto& t : S.takes) if (t.name == S.sel) ct = &t;
    if (!ct && !S.takes.empty()) { ct = &S.takes.front(); S.sel = ct->name; }
    if (ct) {
        VideoTake& t = *ct;
        if (const std::string k = t.name + "@" + std::to_string(t.smooth) + "/" + std::to_string(t.lock); k != S.settingsOf) {
            S.settingsOf = k;
            S.smooth = t.smooth;
            S.lock = t.lock;
        }
        ImGui::Spacing();
        ImGui::TextColored(kColTextMuted, "CORRECT  %s", t.name.c_str());
        uiProbeNote("Correct take");
        if (t.reprojPx >= 0.0f) {
            ScopedFont sm(ctx.fontSmall);
            ImGui::TextColored(kColTextMuted, "camera tilt %.0f deg  foot skate %.0f cm/s  solved in %.0f s", t.cameraTiltDeg, t.skateCmS, t.solveS);
            if (!t.gravityFrom.empty()) {
                ImGui::TextColored(kColTextMuted, "up from: %s", t.gravityFrom.c_str());
                uiProbeNote("Take up source");
                ui20::tip("Up", nullptr, "Where the solver took gravity from (the camera's tilt): the standing body, the learned estimate, the "
                                         "balance of the body over its feet, the floor, or frames marked \"Stands upright\". If the whole take leans or "
                                         "tips, mark a range where the performer stands straight and solve again.");
            }
        }
        bool edit = false;
        ImGui::SetNextItemWidth(hw);
        ImGui::DragFloat("##vtTilt", &t.tiltDeg, 0.1f, -30.0f, 30.0f, "Lean %+.1f deg");
        uiProbeNote("Take lean");
        edit |= ImGui::IsItemDeactivatedAfterEdit();
        ui20::tip("Lean", nullptr, "Tilts the whole performance forwards (+) or back: for a camera that looked up or down more than the solver estimated.");
        ImGui::SameLine(0, 4);
        ImGui::SetNextItemWidth(hw);
        ImGui::DragFloat("##vtRoll", &t.rollDeg, 0.1f, -30.0f, 30.0f, "Roll %+.1f deg");
        uiProbeNote("Take roll");
        edit |= ImGui::IsItemDeactivatedAfterEdit();
        ImGui::SetNextItemWidth(hw);
        ImGui::BeginDisabled(t.inPlace);
        ImGui::DragFloat("##vtTravel", &t.travel, 0.01f, 0.0f, 3.0f, "Travel x%.2f");
        uiProbeNote("Take travel");
        edit |= ImGui::IsItemDeactivatedAfterEdit();
        ImGui::EndDisabled();
        ui20::tip("Travel", nullptr, "Scales the distance the character covers (already scaled to its height). Depth travel from one camera is the least certain part.");
        ImGui::SameLine(0, 4);
        edit |= ImGui::Checkbox("In place", &t.inPlace);
        uiProbeNote("Take in place");
        if (edit) { applyTakeCorrection(ctx, ui, t); changed = true; }

        ImGui::SetNextItemWidth(hw);
        ImGui::DragFloat("##vtSmooth", &S.smooth, 0.02f, 0.1f, 10.0f, "Smooth x%.2f");
        uiProbeNote("Take smoothing");
        ui20::tip("Smooth", nullptr, "Less (< 1) follows fast moves such as sprints more closely; more (> 1) removes more jitter.");
        ImGui::SameLine(0, 4);
        ImGui::SetNextItemWidth(hw);
        ImGui::DragFloat("##vtLock", &S.lock, 0.02f, 0.0f, 5.0f, S.lock > 0.0f ? "Foot lock x%.2f" : "Foot lock off");
        uiProbeNote("Take foot lock");
        ui20::tip("Foot lock", nullptr, "How firmly feet in contact with the floor are held still (0: off, e.g. for a treadmill).");
        // EDITS: time-range corrections for the next solve (reversible: remove one and solve again)
        {
            float at = -1.0f;
            if (const VideoTake* pt = takeAtPlayhead(tl, at); !pt || pt->name != t.name) at = -1.0f;
            drawTakeStrip(t, at, avail);
            static const char* const kTypesUi = "Ignore\0Plant foot\0Free foot\0Hold in place\0Stands upright\0";
            static const char* const kRegionsUi = "Head\0Left arm\0Right arm\0Arms\0Left leg\0Right leg\0Legs\0Whole body\0";
            ImGui::SetNextItemWidth(hw);
            if (ImGui::Combo("##edType", &S.edType, kTypesUi)) S.edPart = 0;
            uiProbeNote("Edit type");
            ui20::tip("Edit", nullptr, "Ignore: drop the video's evidence for a body part (occluded, mistracked). Plant / Free: a foot is on / off "
                                       "the ground. Hold: no travel. Stands upright: the performer stands straight here, so the take's \"up\" (the camera's "
                                       "tilt) is taken from these frames. Applied when the take is solved again; remove it and solve again to undo.");
            ImGui::SameLine(0, 4);
            ImGui::SetNextItemWidth(hw);
            if (S.edType == 0) ImGui::Combo("##edPart", &S.edPart, kRegionsUi);
            else if (S.edType <= 2) ImGui::Combo("##edPart", &S.edPart, "Left foot\0Right foot\0");
            else ImGui::TextColored(kColTextMuted, "the whole body");
            uiProbeNote("Edit part");
            ImGui::SetNextItemWidth(hw);
            ImGui::DragFloat("##edFrom", &S.edFrom, 0.01f, 0.0f, t.duration, "From %.2f s");
            uiProbeNote("Edit from");
            ImGui::SameLine(0, 4);
            ImGui::SetNextItemWidth(hw);
            ImGui::DragFloat("##edTo", &S.edTo, 0.01f, 0.0f, t.duration, "To %.2f s");
            uiProbeNote("Edit to");
            if (ImGui::Button("Add Edit", ImVec2(-1, 0))) {
                const int part = std::clamp(S.edPart, 0, S.edType == 0 ? 7 : 1);
                t.edits.push_back({kEdTypes[S.edType], S.edType == 0 ? kEdRegions[part] : S.edType <= 2 ? kEdSides[part] : "",
                                   std::min(S.edFrom, S.edTo), std::max(S.edFrom, S.edTo)});
                std::string err;
                if (!saveVideoTakeCorrection(t, err)) setStudioToast(ui, err.c_str());
            }
            for (size_t i = 0; i < t.edits.size(); ++i) {
                const auto& e = t.edits[i];
                ImGui::PushID(int(i));
                if (ImGui::SmallButton("x")) {
                    t.edits.erase(t.edits.begin() + std::ptrdiff_t(i));
                    std::string err;
                    if (!saveVideoTakeCorrection(t, err)) setStudioToast(ui, err.c_str());
                    ImGui::PopID();
                    break;
                }
                uiProbeNote("Remove edit " + std::to_string(i + 1));
                ImGui::SameLine();
                ImGui::Text("%s %s  %.2f-%.2f s", e.type.c_str(), e.part.c_str(), e.start, e.end);
                ImGui::PopID();
            }
            if (!t.edits.empty()) { ScopedFont sm(ctx.fontSmall); ImGui::TextColored(kColTextMuted, "Edits apply when the take is solved again."); }
        }
        ImGui::BeginDisabled(job.running || !t.hasLandmarks);
        if (ImGui::Button("Solve Again", ImVec2(hw, 0))) {
            std::string err;
            if (!startVideoResolveJob(t, S.smooth, S.lock, err)) setStudioToast(ui, err.c_str());
        }
        ImGui::EndDisabled();
        ui20::tip("Solve Again", nullptr, t.hasLandmarks ? "Fits the saved tracking again with these settings; strips of this take update."
                                                         : "This take has no saved tracking (an older take): track the video again.");
        ImGui::SameLine(0, 4);
        ImGui::BeginDisabled(job.running);
        if (ImGui::Button("Delete Take", ImVec2(hw, 0))) ImGui::OpenPopup("##delTake");
        ImGui::EndDisabled();
        if (ImGui::BeginPopup("##delTake")) {
            ImGui::Text("Delete %s and its tracking?", t.name.c_str());
            ImGui::TextColored(kColTextMuted, "Strips already on the timeline keep their keys.");
            if (ImGui::Button("Delete")) {
                std::string err;
                if (!deleteVideoTake(t, err)) setStudioToast(ui, err.c_str());
                S.sel.clear();
                ImGui::CloseCurrentPopup();
                ImGui::EndPopup();
                refreshTakes(ctx);
                ImGui::EndChild();
                return changed;
            }
            ImGui::SameLine();
            if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
    }
    ImGui::EndChild();
    return changed;
}

// searchable library: click adds at the playhead, dragging a tile onto the lanes adds it there
static bool drawMotionLibrary(CharacterCreatorContext& ctx, CharacterCreatorUIState& ui, bool withClips) {
    View& V = view();
    Timeline& tl = *ctx.timeline;
    bool changed = false;
    static const ui20::Seg kTabs[4] = {{fbicon::kPersonStanding, "Motions", "Motions library", "Body motions: click to add at the playhead, or drag onto the lanes"},
                                       {fbicon::kSmile, "Faces", "Expressions library", "Facial expressions: click to add at the playhead"},
                                       {fbicon::kFilm, "Video", "Video capture", "Track a video into a motion take and review it beside the character"},
                                       {fbicon::kLayers, "Clips", "Clips", "Your own clips: pushed-down actions and baked motion graphs"}};
    if (ui.openVideoTab) { V.libTab = 2; ui.openVideoTab = false; }
    if (!withClips && V.libTab == 3) V.libTab = 0;
    const int nt = withClips ? 4 : 3;
    ui20::segmented("##animLib", &V.libTab, kTabs, nt, ui20::kDense, std::floor((ImGui::GetContentRegionAvail().x - float(nt - 1)) / float(nt)));
    if (V.libTab == 2) return drawVideoTab(ctx, ui);
    if (V.libTab == 3) {
        if (ImGui::Button("Push Down", ImVec2(-1, 0))) {   // action -> clip + strip
            if (tl.pushDownAction("Clip " + std::to_string(tl.clips.size() + 1)) >= 0) { changed = true; setStudioToast(ui, "Action pushed down to an NLA strip"); }
            else setStudioToast(ui, "Nothing to push down: key the action first");
        }
        ui20::tip("Push Down", nullptr, "Store the keyed action as a clip and place it as a strip on a new layer");
        static int selClip = 0;
        for (size_t i = 0; i < tl.clips.size(); ++i) {
            char lb[96];
            std::snprintf(lb, sizeof(lb), "%s  (%.2fs)##clip%zu", tl.clips[i].name.c_str(), tl.clips[i].length, i);
            if (ImGui::Selectable(lb, selClip == int(i))) selClip = int(i);
        }
        if (!tl.clips.empty()) {
            selClip = std::clamp(selClip, 0, int(tl.clips.size()) - 1);
            if (ImGui::Button("Add Strip at Playhead", ImVec2(-1, 0))) {
                const float a = tl.snap(tl.time);
                ui.nlaSelStrip = tl.addStrip(selClip, a, tl.freeLayer(a, a + tl.clips[size_t(selClip)].length, 1e-3f, tl.faceClip(selClip)));
                changed = true;
            }
        } else ImGui::TextColored(kColTextMuted, "No clips yet. Key an action and\npress Push Down to store it.");
        ImGui::Checkbox("Evaluate NLA", &tl.nlaEnabled);
        return changed;
    }
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##libFind", V.libTab ? "Search expressions" : "Search motions", V.libFind, sizeof(V.libFind));
    uiProbeNote("Library search");
    ImGui::BeginChild("##libScroll", ImVec2(0, 0));
    const float avail = ImGui::GetContentRegionAvail().x, gap = 5.0f;
    const int cols = std::max(2, int(avail / 96.0f));
    const float cw = std::floor((avail - gap * float(cols - 1)) / float(cols));
    int n = 0;
    std::string cat;
    for (const auto& it : motionLibrary(ctx.body)) {
        if (it.face != (V.libTab == 1)) continue;
        if (V.libFind[0] && !containsCI(it.name.c_str(), V.libFind) && !containsCI(it.category.c_str(), V.libFind)) continue;
        if (it.category != cat) {
            cat = it.category; n = 0;
            ScopedFont sm(ctx.fontSmall);
            ImGui::TextColored(kColTextMuted, "%s", cat.c_str());
        }
        if (n % cols) ImGui::SameLine(0, gap);
        ++n;
        ImGui::PushID(it.name.c_str());
        bool hit = false;
        if (it.face) {
            int slot = 0;
            for (size_t i = 0; i < kExprStyleLibrary.size(); ++i) if (it.name == kExprStyleLibrary[i].label) slot = int(i);
            hit = previewCard(ctx, 1900 + slot, "expr/" + it.name, 0, it.name.c_str(), "Adds this expression at the playhead", false, cw, true);
        } else {
            const ImVec2 a = ImGui::GetCursorScreenPos(), sz(cw, 84.0f);
            hit = ImGui::InvisibleButton("##tile", sz);
            uiProbeNote("motion:" + it.name);
            const bool hov = ImGui::IsItemHovered();
            ImDrawList* d = ImGui::GetWindowDrawList();
            const ImVec2 b(a.x + sz.x, a.y + sz.y);
            d->AddRectFilled(a, b, hov ? IM_COL32(44, 52, 66, 255) : IM_COL32(30, 34, 42, 255), 5.0f);
            d->AddRect(a, b, hov ? kU32Accent : kU32Border, 5.0f);
            d->AddLine(ImVec2(a.x + 14, a.y + 61), ImVec2(b.x - 14, a.y + 61), IM_COL32(255, 255, 255, 22));
            if (ImGui::IsItemVisible()) drawStick(d, ImVec2(a.x, a.y + 5), ImVec2(b.x, a.y + 65), stickOfMotion(*ctx.body, it.name, hov ? ImGui::GetTime() : 0.28 * it.duration));
            {
                ScopedFont sm(ctx.fontSmall);
                const std::string nm = clipped(it.name, cw - 10.0f);
                d->AddText(ImVec2(a.x + 5, b.y - 18), kU32TextPrimary, nm.c_str());
                char du[16];
                std::snprintf(du, sizeof(du), "%.1fs", it.duration);
                d->AddText(ImVec2(b.x - ImGui::CalcTextSize(du).x - 5, a.y + 3), kU32TextDisabled, du);
            }
            ui20::tip(it.name.c_str(), nullptr, "Click: add at the playhead. Drag onto a lane: add it there.");
            if (ImGui::BeginDragDropSource()) {
                ImGui::SetDragDropPayload("FB_MOTION", it.name.c_str(), it.name.size() + 1);
                ImGui::TextUnformatted(it.name.c_str());
                ImGui::EndDragDropSource();
            }
        }
        if (hit) changed |= addFromLibrary(ctx, ui, it.name, tl.time);
        ImGui::PopID();
    }
    if (!n && cat.empty()) ImGui::TextColored(kColTextMuted, "Nothing matches.");
    ImGui::EndChild();
    return changed;
}

// columns by distance from the first state, so transitions read left to right
static void arrangeGraph(MotionGraphPlayer& mg) {
    if (mg.nodes().empty()) return;
    std::map<int, int> depth;
    std::vector<int> queue;
    auto visit = [&](int id, int d0) { if (!depth.count(id)) { depth[id] = d0; queue.push_back(id); } };
    for (const auto& n0 : mg.nodes()) {
        visit(n0.id, 0);
        for (size_t q = 0; q < queue.size(); ++q)
            for (const auto& e : mg.edges()) if (e.fromNode == queue[q]) visit(e.toNode, depth[queue[q]] + 1);
        queue.clear();
    }
    std::map<int, std::vector<int>> col;
    for (const auto& n : mg.nodes()) col[depth[n.id]].push_back(n.id);
    const int rows = std::max(2, int(std::ceil(std::sqrt(double(mg.nodes().size()) / 2.0))));
    float x = 30.0f;
    for (auto& [d0, ids] : col)
        for (size_t i = 0; i < ids.size(); i += size_t(rows), x += 236.0f) {
            const size_t k = std::min(ids.size() - i, size_t(rows));
            for (size_t j = 0; j < k; ++j) {
                MotionGraphNode n = mg.nodes()[size_t(mg.nodeIndexById(ids[i + j]))];
                n.canvasX = x;
                n.canvasY = 30.0f + (float(j) + 0.5f * float(size_t(rows) - k)) * 104.0f;
                mg.updateNode(n.id, n);
            }
        }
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
            {fbicon::kTimer, "Timeline", "Timeline", "Motions and expressions as strips: add from the library, drag, trim, cross-fade"},
            {fbicon::kDiamond, "Dope Sheet", "Dope Sheet", "Keys per channel: select, move, scale, copy"},
            {fbicon::kChartSpline, "Graph", "Graph Editor", "F-curves with values, units and Bezier tangents"},
            {fbicon::kLayers, "NLA", "NLA", "Clips as strips: move, trim, repeat, speed, blend"},
            {fbicon::kWaypoints, "Motion Graph", "Motion Graph", "States and transitions: a live, interactive motion"}};
        ui20::segmented("##AnimEditors", &ui.animEditor, kEd, 5, bh);
        ui20::vsep(bh);
        // ---------------- transport. Without anything on the timeline, Play runs what the character does live (motion or graph)
        const bool live = !tl.hasAnimation() && liveMotionActive(ctx.body);
        const bool livePlaying = live && (ctx.body->useMotionGraph ? ctx.body->motionGraph.playing : ctx.body->motion.playing);
        const bool playing = live ? livePlaying : tl.playing;
        auto togglePlay = [&]() {
            if (live) { (ctx.body->useMotionGraph ? ctx.body->motionGraph.playing : ctx.body->motion.playing) = !livePlaying; return; }
            if (!tl.hasAnimation()) setStudioToast(ui, "Nothing to play yet: add a motion or key a pose");
            tl.playing = !tl.playing;
            if (tl.playing && tl.time >= tl.playEnd() - 0.5f / tl.fps) tl.time = tl.rangeStart;
            if (tl.playing && ctx.body && liveMotionActive(ctx.body)) { ctx.body->useMotionGraph = false; ctx.body->motion.setClip(-1); ctx.body->motion.playing = false; }
        };
        if (!io.WantTextInput && !ImGui::IsAnyItemActive() && ImGui::IsKeyPressed(ImGuiKey_Space, false)) togglePlay();
        const bool overDock = ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows);
        if (overDock && !io.WantTextInput && !ImGui::IsAnyItemActive()) {
            if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow)) { tl.time = io.KeyShift ? tl.rangeStart : std::max(0.0f, tl.snap(tl.time) - fstep); changed = true; }
            if (ImGui::IsKeyPressed(ImGuiKey_RightArrow)) { tl.time = io.KeyShift ? tl.playEnd() : std::min(tl.duration, tl.snap(tl.time) + fstep); changed = true; }
        }
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(1.0f, 0.0f));
        if (ui20::iconButton(fbicon::kSkipBack, "Jump to start", "Shift+Left", nullptr, false, bh)) { tl.time = tl.rangeStart; changed = true; }
        ImGui::SameLine();
        if (ui20::iconButton(fbicon::kStepBack, "Previous frame", "Left", nullptr, false, bh)) { tl.time = std::max(0.0f, tl.snap(tl.time) - fstep); changed = true; }
        ImGui::SameLine();
        if (ui20::iconButton(playing ? fbicon::kPause : fbicon::kPlay, playing ? "Pause" : "Play", "Space", nullptr, playing, bh)) {
            togglePlay();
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
            ImGui::TextColored(kColTextMuted, "%5.2fs", tl.time);
        }
        ImGui::SameLine(0, kSp2);
        {   // playback range, always in sight (as in Blender's timeline header)
            int rs = int(std::lround(tl.rangeStart * tl.fps)), re = int(std::lround(tl.playEnd() * tl.fps));
            ImGui::SetNextItemWidth(62.0f);
            if (ImGui::DragInt("##startf", &rs, 0.25f, 0, std::max(0, re - 1), "In %d")) tl.rangeStart = std::clamp(float(rs) / tl.fps, 0.0f, float(re - 1) / tl.fps);
            if (ImGui::IsItemDeactivatedAfterEdit()) commit = true;
            uiProbeNote("Start frame");
            ui20::tip("Start frame", nullptr, "First frame of the playback range");
            ImGui::SameLine(0, 2);
            ImGui::SetNextItemWidth(70.0f);
            if (ImGui::DragInt("##endf", &re, 0.25f, rs + 1, 18000, "Out %d")) {   // past the end: the timeline grows
                tl.duration = std::max(tl.duration, float(re) / tl.fps);
                tl.rangeEnd = float(std::max(re, rs + 1)) / tl.fps;
            }
            if (ImGui::IsItemDeactivatedAfterEdit()) commit = true;
            uiProbeNote("End frame");
            ui20::tip("End frame", nullptr, "Last frame of the playback range; a later frame makes the timeline longer");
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
        const float listW = (ui.animEditor == 4 || ui.animEditor == 0 || ui.animEditor == 3) ? std::clamp(W * 0.25f, 260.0f, 345.0f) : std::clamp(W * 0.19f, 210.0f, 300.0f);
        const ImVec2 area = ImGui::GetContentRegionAvail();
        std::vector<Row> rows = buildRows(tl, ch, ui);
        const float rowH = 20.0f, rulerH = 20.0f;

        // left: channel list (or NLA clip library / strip properties)
        ImGui::BeginChild("##animList", ImVec2(listW, area.y), ImGuiChildFlags_Borders);
        {
            ScopedFont rf(ctx.fontRegular);
            if (ui.animEditor == 0 || ui.animEditor == 3) {
                if (drawMotionLibrary(ctx, ui, ui.animEditor == 3)) commit = changed = true;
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
                            sVidBusy = true;
                            sVidFut = std::async(std::launch::async, [vp]() -> std::string { return cc::app::importVideoMotionGraph(vp); });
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
                if (rows.empty()) ImGui::TextColored(kColTextMuted, "No keys yet. Pose the body or\nface and press Pose / Face (K),\nor turn a strip into keys.");
            }
        }
        ImGui::EndChild();
        drawVideoReference(ctx, ImVec2(vm.leftW + 12.0f, y0 - 10.0f), (ui.animEditor == 0 || ui.animEditor == 3) && view().libTab == 2);
        ImGui::SameLine(0, 4);

        // right: editor area
        ImGui::BeginChild("##animArea", ImVec2(0, area.y), ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoScrollbar);
        ImDrawList* d = ImGui::GetWindowDrawList();
        const ImVec2 p0 = ImGui::GetCursorScreenPos();
        const ImVec2 sz = ImGui::GetContentRegionAvail();
        if (ui.animEditor == 4) {
            d->AddRectFilled(p0, ImVec2(p0.x + sz.x, p0.y + rulerH + 2.0f), kU32Surface);
            if (!ctx.body || !ctx.body->motionGraph.loaded()) {
                d->AddText(ImVec2(p0.x + 12.0f, p0.y + 4.0f), kU32TextMuted, "No states yet: add one on the left");
            } else {
                MotionGraphPlayer& mg = ctx.body->motionGraph;
                const int curIdx = mg.nodeIndexById(mg.currentNode());
                const char* curNm = (curIdx >= 0) ? mg.nodes()[size_t(curIdx)].name.c_str() : "-";
                char hdr[200];
                std::snprintf(hdr, sizeof(hdr), "%s    playing: %s  %.0f%%",
                              mg.presetName().c_str(), curNm, mg.currentNormalizedTime() * 100.0f);
                d->AddText(ImVec2(p0.x + 10.0f, p0.y + 3.0f), kU32TextMuted, hdr);
                ImGui::SetNextItemAllowOverlap();
                ImGui::InvisibleButton("##mgCanvas", sz, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
                const bool mgHovered = ImGui::IsItemHovered();
                const ImVec2 mpMouse = io.MousePos;

                const float baseW = 178.0f, baseH = 74.0f;
                auto frameAll = [&]() {
                    float x0 = 1e9f, yy0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
                    for (const auto& n : mg.nodes()) { x0 = std::min(x0, n.canvasX); yy0 = std::min(yy0, n.canvasY); x1 = std::max(x1, n.canvasX + baseW); y1 = std::max(y1, n.canvasY + baseH); }
                    ui.mgZoom = std::clamp(std::min((sz.x - 40.0f) / std::max(1.0f, x1 - x0), (sz.y - rulerH - 60.0f) / std::max(1.0f, y1 - yy0)), 0.45f, 1.25f);
                    ui.mgPanX = 0.5f * (sz.x - (x1 + x0) * ui.mgZoom);
                    ui.mgPanY = 0.5f * (sz.y - rulerH + 12.0f - (y1 + yy0) * ui.mgZoom);
                };
                {   // a graph that is opened, or a changed canvas size, starts with every state in view and none on top of another
                    char key[160];
                    std::snprintf(key, sizeof(key), "%s/%zu/%d/%d", mg.presetName().c_str(), mg.nodes().size(), int(sz.x), int(sz.y));
                    if (V.mgFit != key && ui.mgDragNode < 0) {
                        bool clash = false;
                        for (const auto& n : mg.nodes()) for (const auto& o : mg.nodes())
                            clash |= n.id < o.id && std::abs(n.canvasX - o.canvasX) < baseW && std::abs(n.canvasY - o.canvasY) < baseH;
                        if (clash) arrangeGraph(mg);
                        frameAll();
                        V.mgFit = key;
                    }
                }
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
                if (mgHovered && ImGui::IsKeyPressed(ImGuiKey_Home, false)) frameAll();

                const float Z = ui.mgZoom;
                const float cardW = baseW * Z, cardH = baseH * Z;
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
                    // a condition is written only where it can be read: not half under a state card
                    if (ctxt[0] && !selE) {
                        const ImVec2 ts = ImGui::CalcTextSize(ctxt);
                        const ImRect want(mid.x - ts.x * 0.5f - 4.0f, mid.y - ts.y * 0.5f - 2.0f, mid.x + ts.x * 0.5f + 4.0f, mid.y + ts.y * 0.5f + 2.0f);
                        for (const auto& n : mg.nodes()) {
                            const ImVec2 q(p0.x + ui.mgPanX + n.canvasX * Z, p0.y + rulerH + ui.mgPanY + n.canvasY * Z);
                            if (want.Overlaps(ImRect(q, ImVec2(q.x + baseW * Z, q.y + baseH * Z)))) { ctxt[0] = 0; break; }
                        }
                    }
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

                    ImFont* cf = ImGui::GetFont();
                    const float fs = std::clamp(ImGui::GetFontSize() * Z, 8.0f, 17.0f);
                    const ImVec4 textBox(r.Min.x, r.Min.y, r.Max.x - 4.0f, r.Max.y);
                    d->AddText(cf, fs, ImVec2(r.Min.x + 8.0f * Z, r.Min.y + 1.0f * Z), IM_COL32(246, 249, 255, 255), nd.name.c_str(), nullptr, 0.0f, &textBox);
                    if (nd.kind != StateNodeKind::Pose) {   // the state's motion; it moves while it plays or is pointed at
                        const std::string motion = nd.kind == StateNodeKind::BlendSpace2D ? (nd.blendChildren.empty() ? std::string() : nd.blendChildren.front().clipName)
                                                 : nd.clipName.empty() ? std::string("Dance (MediaPipe)") : nd.clipName;
                        const double mt = (isCur || isHov ? ImGui::GetTime() : 0.6) + (nd.clipName.empty() ? double(nd.startFrame) / 30.0 : 0.0);
                        if (!motion.empty()) drawStick(d, ImVec2(r.Max.x - 60.0f * Z, r.Min.y + 19.0f * Z), ImVec2(r.Max.x - 4.0f * Z, r.Max.y - 7.0f * Z), stickOfMotion(*ctx.body, motion, mt));
                    }
                    const std::string sub = (nd.kind == StateNodeKind::BlendSpace2D) ? "2D BlendSpace"
                                          : ((nd.kind == StateNodeKind::Pose) ? ("Pose: " + posePresetNames()[size_t(std::clamp(nd.poseIndex, 0, int(posePresetNames().size()) - 1))])
                                                                              : (nd.clipName.empty() ? "Mocap" : nd.clipName));
                    const ImVec4 subBox(r.Min.x, r.Min.y, r.Max.x - 58.0f * Z, r.Max.y);
                    d->AddText(cf, fs * 0.9f, ImVec2(r.Min.x + 8.0f * Z, r.Min.y + 24.0f * Z), kU32TextMuted, sub.c_str(), nullptr, r.GetWidth() - 66.0f * Z, &subBox);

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
                if (mgHovered && ImGui::IsKeyPressed(ImGuiKey_F, false)) frameAll();
                if (mgHovered && ImGui::IsKeyPressed(ImGuiKey_Delete, false)) {
                    if (ui.mgSelEdge >= 0) { mg.removeEdge(ui.mgSelEdge); ui.mgSelEdge = -1; }
                    else if (ui.mgSelNode >= 0 && mg.nodes().size() > 1) { mg.removeNode(ui.mgSelNode); ui.mgSelNode = mg.currentNode(); }
                }
                {   // canvas tools
                    ImGui::SetCursorScreenPos(ImVec2(p0.x + 8.0f, p0.y + rulerH + 7.0f));
                    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(3.0f, 0.0f));
                    if (ui20::iconButton(fbicon::kMaximize2, "Frame all states", "F", nullptr, false, ui20::kDense, true, false)) frameAll();
                    ImGui::SameLine();
                    if (ui20::iconButton(fbicon::kGitBranch, "Arrange states", nullptr, "Lay the states out left to right along their transitions", false, ui20::kDense, true, false)) { arrangeGraph(mg); frameAll(); }
                    ImGui::SameLine();
                    const bool toTl = ui20::iconLabelButton(fbicon::kFilm, "To timeline##mgTl", nullptr, "Record 8 seconds of this graph as an editable strip on the timeline");
                    uiProbeNote("To timeline");
                    if (toTl) {
                        ui.nlaSelStrip = liveToTimeline(tl, *ctx.body, 8.0f, tl.snap(tl.time));
                        if (ui.nlaSelStrip < 0) { ctx.body->useMotionGraph = true; ui.nlaSelStrip = liveToTimeline(tl, *ctx.body, 8.0f, tl.snap(tl.time)); }
                        if (ui.nlaSelStrip >= 0) { ctx.body->enabled = true; ui.animEditor = 0; V.t1 = -1.0f; tl.playing = true; commit = changed = true; setStudioToast(ui, "Motion graph recorded to the timeline"); }
                    }
                    ImGui::PopStyleVar();
                    if (ui.mgSelNode < 0 && ui.mgSelEdge < 0) {
                        ScopedFont sm(ctx.fontSmall);
                        d->AddText(ImVec2(p0.x + 10.0f, p0.y + sz.y - 20.0f), kU32TextDisabled,
                                   "Double-click a state to go there   |   drag from its right dot to another state to connect   |   right-drag pans, wheel zooms");
                    }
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
            if (dope) for (const auto& s : tl.strips) d->AddRectFilled(ImVec2(tx(s.start), y + rowH - 3), ImVec2(tx(s.end(tl.clips)), y + rowH - 1), s.muted ? kU32Border : kU32Good);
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
        }
        const bool lanes = ui.animEditor == 0 || ui.animEditor == 3;
        if (lanes) {
            // ------------------------------------------------- lanes with strips (Timeline and NLA), the active action on top
            const float top = lane0.y + (ui.animEditor == 0 ? rowH : 0.0f) + (ui.animEditor == 3 ? 24.0f : 0.0f);
            const float room = p0.y + sz.y - top;
            int layers = 1;
            for (const auto& s : tl.strips) layers = std::max(layers, s.layer + 1);
            ++layers;   // an empty lane to drop into
            const float lh = std::clamp(room / float(layers), 24.0f, 58.0f);
            V.laneH = lh;
            float yTop = top;
            if (ui.animEditor == 3 && tl.hasKeys()) {   // the active action evaluates on top of the strips (Blender order)
                float a0 = 1e9f, a1 = -1e9f;
                for (auto& tr : tl.tracks) for (auto& k : tr.keys) { a0 = std::min(a0, k.t); a1 = std::max(a1, k.t); }
                d->AddRectFilled(ImVec2(tx(a0), yTop), ImVec2(std::max(tx(a1), tx(a0) + 6), yTop + 14), IM_COL32(226, 172, 88, 140), 3.0f);
                d->AddText(ImVec2(tx(a0) + 4, yTop), IM_COL32(20, 20, 20, 255), "Action");
                yTop += 17.0f;
            }
            auto laneY = [&](int L) { return yTop + lh * float(layers - 1 - L); };
            auto layerAt = [&](float y) { return std::clamp(layers - 1 - int(std::floor((y - yTop) / lh)), 0, layers - 1); };
            for (int L = 0; L < layers; ++L) {
                const float yb = laneY(L);
                d->AddRectFilled(ImVec2(p0.x, yb), ImVec2(p0.x + sz.x, yb + lh - 2), (L & 1) ? IM_COL32(255, 255, 255, 5) : IM_COL32(255, 255, 255, 11));
            }
            std::vector<size_t> order(tl.strips.size());
            for (size_t i = 0; i < order.size(); ++i) order[i] = i;
            std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return tl.strips[a].start < tl.strips[b].start; });
            for (size_t i : order) {
                const NlaStrip& s = tl.strips[i];
                const bool okClip = s.clip >= 0 && s.clip < int(tl.clips.size());
                const float yb = laneY(s.layer), e = s.end(tl.clips);
                const ImRect r(ImVec2(tx(s.start), yb + 2), ImVec2(std::max(tx(e), tx(s.start) + 8), yb + lh - 4));
                stripRects.push_back({int(i), r});
                uiProbeRect("strip:" + std::to_string(i), r.Min.x, r.Min.y, r.Max.x, r.Max.y);
                if (r.GetWidth() > 24.0f) uiProbeRect("trim:" + std::to_string(i), r.Max.x - 6, r.Min.y, r.Max.x, r.Max.y);
                const bool sel = ui.nlaSelStrip == int(i), face = tl.faceClip(s.clip);
                const ImU32 body = s.muted ? IM_COL32(58, 62, 70, 255) : s.blend == 1 ? IM_COL32(92, 70, 130, 255) : face ? IM_COL32(134, 92, 44, 255) : IM_COL32(38, 92, 104, 255);
                const ImU32 head = s.muted ? IM_COL32(80, 84, 92, 255) : s.blend == 1 ? IM_COL32(128, 98, 178, 255) : face ? IM_COL32(196, 138, 66, 255) : IM_COL32(56, 142, 156, 255);
                const float hh = lh >= 34.0f ? 15.0f : r.GetHeight();
                d->AddRectFilled(r.Min, r.Max, body, 4.0f);
                d->AddRectFilled(r.Min, ImVec2(r.Max.x, r.Min.y + hh), head, 4.0f, hh < r.GetHeight() ? ImDrawFlags_RoundCornersTop : 0);
                d->PushClipRect(r.Min, r.Max, true);
                if (okClip && !face && hh < r.GetHeight() - 14.0f) {   // the poses along the strip
                    const float ph = r.GetHeight() - hh - 2.0f, step = std::max(20.0f, ph * 0.95f);
                    for (float x = std::max(r.Min.x, p0.x - step); x < std::min(r.Max.x, p0.x + sz.x); x += step) {
                        const float t = xt(x + step * 0.5f);
                        float local, w;
                        if (tl.stripTime(i, t, local, w)) drawStick(d, ImVec2(x, r.Min.y + hh + 1), ImVec2(x + step, r.Min.y + hh + 1 + ph), stickOfClip(tl.clips[size_t(s.clip)], local), s.muted ? 0.35f : 0.85f);
                    }
                }
                const float cyc = s.cycle(tl.clips);
                if (cyc * pxPerS > 7.0f) for (int k = 1; k < s.repeats; ++k) {
                    const float x = tx(s.start + cyc * float(k));
                    d->AddLine(ImVec2(x, r.Min.y), ImVec2(x, r.Max.y), IM_COL32(0, 0, 0, 110));
                }
                // fades: the part where this strip is not yet (or no longer) at full weight is darkened
                const float fi = std::min(tl.fadeIn(i), e - s.start), fo = std::min(s.blendOut, e - s.start);
                if (fi > 1e-3f) {
                    d->AddTriangleFilled(r.Min, ImVec2(tx(s.start + fi), r.Min.y), ImVec2(r.Min.x, r.Max.y), IM_COL32(10, 12, 16, 150));
                    d->AddLine(ImVec2(r.Min.x, r.Max.y), ImVec2(tx(s.start + fi), r.Min.y), IM_COL32(255, 255, 255, 170), 1.3f);
                }
                if (fo > 1e-3f) {
                    d->AddTriangleFilled(ImVec2(tx(e - fo), r.Min.y), ImVec2(r.Max.x, r.Min.y), r.Max, IM_COL32(10, 12, 16, 150));
                    d->AddLine(ImVec2(tx(e - fo), r.Min.y), r.Max, IM_COL32(255, 255, 255, 170), 1.3f);
                }
                {
                    ScopedFont sm(ctx.fontSmall);
                    std::string b = s.name;
                    char x[40];
                    if (s.repeats > 1) { std::snprintf(x, sizeof(x), "  x%d", s.repeats); b += x; }
                    if (std::abs(s.speed - 1.0f) > 1e-3f) { std::snprintf(x, sizeof(x), "  %.2gx", s.speed); b += x; }
                    d->AddText(ImVec2(std::max(r.Min.x, p0.x) + 6, r.Min.y + 1), IM_COL32(250, 252, 255, 255), b.c_str());
                }
                d->PopClipRect();
                const bool hovS = hovered && r.Contains(m);
                d->AddRect(r.Min, r.Max, sel ? kU32Warn : hovS ? kU32Accent : IM_COL32(0, 0, 0, 130), 4.0f, 0, sel ? 2.0f : 1.0f);
                if (sel || hovS) for (float x : {r.Min.x + 2.5f, r.Max.x - 2.5f}) d->AddLine(ImVec2(x, r.Min.y + 4), ImVec2(x, r.Max.y - 4), IM_COL32(255, 255, 255, 200), 2.0f);
            }
            if (tl.strips.empty() && (ui.animEditor == 0 || !tl.hasKeys())) {
                const char* line = liveMotionActive(ctx.body) ? "This motion plays live. Put it on the timeline to cut, blend and edit it."
                                                              : "Click a motion on the left, or drag it here.";
                d->AddText(ImVec2(p0.x + sz.x * 0.5f - ImGui::CalcTextSize(line).x * 0.5f, laneY(0) + 6.0f), kU32TextMuted, line);
            }
            // a library tile hovering over the lanes shows where it will land
            if (const ImGuiPayload* pl = ImGui::GetDragDropPayload(); pl && pl->IsDataType("FB_MOTION") && ImRect(ImVec2(p0.x, top), ImVec2(p0.x + sz.x, p0.y + sz.y)).Contains(m)) {
                const std::string nm = static_cast<const char*>(pl->Data);
                const int L = layerAt(m.y);
                const float t = snapT(xt(m.x)), dur = std::max(3.0f, ctx.body ? ctx.body->motion.clipDurationByName(nm) : 3.0f);
                d->AddRectFilled(ImVec2(tx(t), laneY(L) + 2), ImVec2(tx(t + dur), laneY(L) + lh - 4), IM_COL32(72, 169, 230, 70), 4.0f);
                d->AddRect(ImVec2(tx(t), laneY(L) + 2), ImVec2(tx(t + dur), laneY(L) + lh - 4), kU32Accent, 4.0f);
                if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
                    bool faces = false;
                    for (const auto& s : tl.strips) faces |= s.layer == L && tl.faceClip(s.clip);
                    if (addFromLibrary(ctx, ui, nm, t, faces ? -1 : L)) commit = changed = true;
                }
            }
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
                V.strip = hit.strip; V.strip0 = tl.strips[size_t(hit.strip)]; V.stripStart0 = V.strip0.start; V.stripLayer0 = V.strip0.layer;
                V.mode = View::MoveStrip;
                for (auto& [i, r] : stripRects) if (i == hit.strip && r.GetWidth() > 24.0f)
                    V.mode = cp.x > r.Max.x - 7.0f ? View::TrimRight : cp.x < r.Min.x + 7.0f ? View::TrimLeft : View::MoveStrip;
            } else {
                if (!io.KeyShift && !lanes) clearSelection(tl);
                V.mode = ui.animEditor == 0 ? View::Scrub : (ui.animEditor == 3 ? View::Scrub : View::Box);
                if (lanes) ui.nlaSelStrip = -1;
            }
        }
        if (ImGui::IsItemActive() && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            const float dt = xt(m.x) - V.pressT;
            if (std::abs(m.x - V.press.x) > 2 || std::abs(m.y - V.press.y) > 2) V.moved = true;
            // edges stick to the playhead and to other strips' ends
            auto magnet = [&](float t, float len) {
                float best = 7.0f / std::max(1.0f, pxPerS), out = t;
                auto test = [&](float at) { for (float o : {0.0f, len}) if (std::abs(t + o - at) < best) { best = std::abs(t + o - at); out = at - o; } };
                if (!V.snap || io.KeyCtrl) return t;
                test(tl.time);
                for (size_t i = 0; i < tl.strips.size(); ++i) if (int(i) != V.strip) { test(tl.strips[i].start); test(tl.strips[i].end(tl.clips)); }
                return out;
            };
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
                    s.start = std::max(0.0f, magnet(V.snap ? tl.snap(V.stripStart0 + dt) : V.stripStart0 + dt, s.end(tl.clips) - s.start));
                    s.layer = std::clamp(V.stripLayer0 + int(std::round((V.press.y - m.y) / std::max(1.0f, V.laneH))), 0, 16);
                    // the duration grows on release only: growing it here rescaled the view under the pointer mid-drag
                    changed = true;
                    break;
                }
                case View::TrimRight: {   // shorter: the clip is cut; longer than the clip: it loops; Alt: it is stretched
                    NlaStrip& s = tl.strips[size_t(V.strip)];
                    const NlaStrip& o = V.strip0;
                    const float len = tl.clips[size_t(s.clip)].length, fr = 1.0f / std::max(1.0f, tl.fps);
                    const float e = std::max(o.start + 2.0f * fr, magnet(V.snap ? tl.snap(o.end(tl.clips) + dt) : o.end(tl.clips) + dt, 0.0f)), want = e - o.start;
                    if (io.KeyAlt) { s.speed = std::clamp(o.speed * (o.end(tl.clips) - o.start) / want, 0.05f, 20.0f); }
                    else if (want * o.speed <= len - o.clipIn + 1e-3f) { s.repeats = 1; s.clipOut = o.clipIn + want * o.speed; if (s.clipOut > len - 1e-3f) s.clipOut = -1.0f; }
                    else { s.clipOut = o.repeats > 1 ? o.clipOut : -1.0f; s.repeats = std::clamp(int(std::lround(want / s.cycle(tl.clips))), 1, 100); }
                    changed = true;
                    break;
                }
                case View::TrimLeft: {
                    NlaStrip& s = tl.strips[size_t(V.strip)];
                    const NlaStrip& o = V.strip0;
                    const float cyc = o.cycle(tl.clips), e = o.end(tl.clips), fr = 1.0f / std::max(1.0f, tl.fps);
                    const float st = std::clamp(magnet(V.snap ? tl.snap(o.start + dt) : o.start + dt, 0.0f), 0.0f, e - 2.0f * fr);
                    if (io.KeyAlt) { s.start = st; s.speed = std::clamp(o.speed * (e - o.start) / (e - st), 0.05f, 20.0f); }
                    else if (o.repeats > 1) { s.repeats = std::clamp(int(std::lround((e - st) / cyc)), 1, 100); s.start = std::max(0.0f, e - cyc * float(s.repeats)); }
                    else { s.clipOut = o.out(tl.clips); s.clipIn = std::clamp(o.clipIn + (st - o.start) * o.speed, 0.0f, s.clipOut - fr); s.start = e - (s.clipOut - s.clipIn) / o.speed; }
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
            if ((V.mode == View::MoveStrip || V.mode == View::TrimLeft || V.mode == View::TrimRight) && V.strip >= 0 && V.strip < int(tl.strips.size())) tl.duration = std::max(tl.duration, tl.strips[size_t(V.strip)].end(tl.clips));
            if (V.mode == View::Handle || V.mode == View::MoveStrip || V.mode == View::TrimLeft || V.mode == View::TrimRight || V.mode == View::RangeStart || V.mode == View::RangeEnd) commit = true;
            V.mode = View::None;
        }
        if (hovered && V.mode == View::None && hit.kind == 3)
            for (auto& [i, r] : stripRects) if (i == hit.strip && r.GetWidth() > 24.0f && (m.x > r.Max.x - 7.0f || m.x < r.Min.x + 7.0f)) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
        // strip commands, shared by the menu and the keyboard
        auto stripCmd = [&](int c) {
            const int si = ui.nlaSelStrip;
            if (si < 0 || si >= int(tl.strips.size())) return;
            if (c == 0) { const int n = tl.splitStrip(si, tl.time); if (n < 0) { setStudioToast(ui, "Move the playhead inside the strip to split it"); return; } ui.nlaSelStrip = n; }
            else if (c == 1) ui.nlaSelStrip = tl.duplicateStrip(si);
            else if (c == 2) tl.strips[size_t(si)].muted = !tl.strips[size_t(si)].muted;
            else if (c == 3) { tl.unpackStrip(si); ui.nlaSelStrip = -1; ui.animEditor = 1; setStudioToast(ui, "The strip is now editable keys"); }
            else { tl.removeStrip(si); ui.nlaSelStrip = -1; }
            commit = changed = true;
        };
        if (lanes && hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right) && hit.kind == 3) { ui.nlaSelStrip = hit.strip; ImGui::OpenPopup("##stripCtx"); }
        if (ImGui::BeginPopup("##stripCtx")) {
            if (ImGui::MenuItem("Split at playhead", "S")) stripCmd(0);
            if (ImGui::MenuItem("Duplicate strip", "Ctrl+D")) stripCmd(1);
            if (ImGui::MenuItem("Mute / unmute", "M")) stripCmd(2);
            if (ImGui::MenuItem("Edit keys")) stripCmd(3);
            ImGui::Separator();
            if (ImGui::MenuItem("Delete strip", "Del")) stripCmd(4);
            ImGui::EndPopup();
        }
        if (lanes && hovered && !io.WantTextInput && ui.nlaSelStrip >= 0) {
            if (ImGui::IsKeyPressed(ImGuiKey_S, false) && !io.KeyCtrl) stripCmd(0);
            else if (ImGui::IsKeyPressed(ImGuiKey_D, false) && (io.KeyCtrl || io.KeyShift)) stripCmd(1);
            else if (ImGui::IsKeyPressed(ImGuiKey_M, false)) stripCmd(2);
            else if (ImGui::IsKeyPressed(ImGuiKey_Delete, false) || (ImGui::IsKeyPressed(ImGuiKey_X, false) && !io.KeyCtrl)) stripCmd(4);
        }
        // context menu (right click): interpolation, copy/paste/delete
        if (hovered && !lanes && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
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
        if (hovered && !lanes && !io.WantTextInput) {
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
        // ---------------- a motion or graph that plays live is one click away from being editable
        if (ui.animEditor <= 1 && !tl.hasAnimation() && ctx.body && liveMotionActive(ctx.body)) {
            const char* lb = "Put the playing motion on the timeline##liveTl";
            const float bw = ImGui::CalcTextSize(lb, nullptr, true).x + 44.0f;
            ImGui::SetCursorScreenPos(ImVec2(p0.x + sz.x * 0.5f - bw * 0.5f, p0.y + sz.y - 44.0f));
            if (ui20::iconLabelButton(fbicon::kFilm, lb, nullptr, "Records what the character is doing as a strip")) {
                ui.nlaSelStrip = liveToTimeline(tl, *ctx.body, 0.0f, 0.0f);
                if (ui.nlaSelStrip >= 0) { ui.animEditor = 0; V.t0 = 0.0f; V.t1 = -1.0f; tl.time = 0.0f; tl.playing = true; commit = changed = true; }
            }
        } else if (ui.animEditor == 1 && !tl.hasKeys() && !tl.strips.empty()) {
            const int si = std::clamp(ui.nlaSelStrip, 0, int(tl.strips.size()) - 1);
            const std::string lb = "Edit the keys of \"" + tl.strips[size_t(si)].name + "\"##unpack";
            ImGui::SetCursorScreenPos(ImVec2(p0.x + sz.x * 0.5f - ImGui::CalcTextSize(lb.c_str(), nullptr, true).x * 0.5f - 22.0f, p0.y + sz.y * 0.5f - 10.0f));
            if (ui20::iconLabelButton(fbicon::kKeyRound, lb.c_str(), nullptr, "Turns the strip into keys you can move, scale and delete")) { ui.nlaSelStrip = si; stripCmd(3); }
        }
        // ---------------- Timeline: tools of the selected strip
        if (ui.animEditor == 0 && ui.nlaSelStrip >= 0 && ui.nlaSelStrip < int(tl.strips.size())) {
            NlaStrip& s = tl.strips[size_t(ui.nlaSelStrip)];
            ImGui::SetCursorScreenPos(ImVec2(p0.x + sz.x - 330.0f, p0.y + sz.y - 32.0f));
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(3.0f, 0.0f));
            if (ui20::iconButton(fbicon::kScissors, "Split strip", "S", "Cut at the playhead", false, ui20::kDense, true, false)) stripCmd(0);
            ImGui::SameLine();
            if (ui20::iconButton(fbicon::kCopy, "Duplicate strip", "Ctrl+D", nullptr, false, ui20::kDense, true, false)) stripCmd(1);
            ImGui::SameLine();
            if (ui20::iconButton(s.muted ? fbicon::kEyeOff : fbicon::kEye, "Mute strip", "M", nullptr, s.muted, ui20::kDense, true, false)) stripCmd(2);
            ImGui::SameLine();
            if (ui20::iconButton(fbicon::kKeyRound, "Edit keys", nullptr, "Turn the strip into keys in the Dope Sheet and Graph Editor", false, ui20::kDense, true, false)) stripCmd(3);
            ImGui::SameLine();
            if (ui20::iconButton(fbicon::kTrash2, "Delete strip", "Del", nullptr, false, ui20::kDense, true, false)) stripCmd(4);
            if (ui.nlaSelStrip >= 0 && ui.nlaSelStrip < int(tl.strips.size())) {
                NlaStrip& q = tl.strips[size_t(ui.nlaSelStrip)];
                ImGui::SameLine(0, 8);
                ImGui::SetNextItemWidth(76);
                if (ImGui::DragFloat("##stSpeed", &q.speed, 0.01f, 0.05f, 20.0f, "Speed %.2f")) { q.speed = std::max(0.05f, q.speed); changed = true; }
                uiProbeNote("Strip speed");
                if (ImGui::IsItemDeactivatedAfterEdit()) { tl.duration = std::max(tl.duration, q.end(tl.clips)); commit = true; }
                ImGui::SameLine();
                ImGui::SetNextItemWidth(76);
                if (ImGui::DragInt("##stLoops", &q.repeats, 0.05f, 1, 100, "Loops %d")) { q.repeats = std::max(1, q.repeats); changed = true; }
                uiProbeNote("Strip loops");
                if (ImGui::IsItemDeactivatedAfterEdit()) { tl.duration = std::max(tl.duration, q.end(tl.clips)); commit = true; }
            }
            ImGui::PopStyleVar();
        }
        // ---------------- NLA strip properties (compact row over the lanes)
        if (ui.animEditor == 3 && ui.nlaSelStrip >= 0 && ui.nlaSelStrip < int(tl.strips.size())) {
            NlaStrip& s = tl.strips[size_t(ui.nlaSelStrip)];
            ScopedFont sm(ctx.fontSmall);
            ImGui::SetCursorScreenPos(ImVec2(p0.x + 6.0f, p0.y + rulerH + 2.0f));
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(5, 2));
            bool e = false, done = false;
            auto fld = [&](const char* lbl, float* v, float spd, float lo, float hi, const char* fmt) {
                // the name sits inside the field, so the whole row fits a narrow window
                ImGui::PushID(lbl);
                ImGui::SetNextItemWidth(ImGui::CalcTextSize(lbl).x + 50.0f); e |= ImGui::DragFloat("##v", v, spd, lo, hi, (std::string(lbl) + " " + fmt).c_str()); uiProbeNote(lbl);
                ImGui::PopID();
                done |= ImGui::IsItemDeactivatedAfterEdit(); ImGui::SameLine(0, 6);
            };
            ImGui::TextColored(kColAccent, "%s", s.name.c_str()); ImGui::SameLine(0, 8);
            fld("Start", &s.start, 0.02f, 0.0f, 600.0f, "%.2fs");
            fld("Speed", &s.speed, 0.01f, 0.05f, 20.0f, "%.2fx");
            ImGui::SetNextItemWidth(76); e |= ImGui::DragInt("##nlaRepeats", &s.repeats, 0.05f, 1, 100, "Repeats %d"); uiProbeNote("Repeats"); done |= ImGui::IsItemDeactivatedAfterEdit(); ImGui::SameLine(0, 6);
            ImGui::SetNextItemWidth(94); e |= ImGui::SliderFloat("##nlaInfluence", &s.influence, 0.0f, 1.0f, "Influence %.2f"); uiProbeNote("Influence"); done |= ImGui::IsItemDeactivatedAfterEdit(); ImGui::SameLine(0, 6);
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
            if (del) { tl.removeStrip(ui.nlaSelStrip); ui.nlaSelStrip = -1; commit = changed = true; }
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
    if ((changed || commit) && (tl.hasAnimation() || tl.drivesChannels())) {   // every edit previews immediately through the evaluated timeline
        tl.apply(ch);
        ctx.dirtyGeometry = true;
    }
}
