// Phase 20 Photo Workspace (Character Creator Headshot style) on the repo's photo pipeline:
//   prepare_photo_views.py (BiSeNet parsing + MediaPipe) -> photo_points.py (alignment points per view + reference views)
//   -> this window: four view cards, the generic reference head beside the photo with the SAME numbered points and
//      curves, part filters, drag to correct (edited points survive re-detection), segmentation repaint, and
//      "Build head" (photo_to_character.py with the corrected 68 front points).
// Included by CharacterCreatorUI.cpp after pictograms.inl. Open with photo20::open(); FB_PHOTO_OBS=<dir> preloads a cache.

#include "stb_image_write.h"
#include <atomic>
#include <thread>

namespace photo20 {

struct RefView { GLuint tex = 0; int size = 0; std::map<std::string, ImVec2> pts; };
struct View {
    std::string name, ref, method, setKind;   // setKind: ibug68 | named
    GLuint photo = 0, overlay = 0;
    int w = 0, h = 0, tw = 0, th = 0;         // full image size, texture size (half)
    std::vector<uint8_t> labels;              // full-resolution BiSeNet labels
    bool labelsDirty = false, overlayDirty = false;
    std::vector<std::string> order;           // point ids in display order
    std::map<std::string, ImVec2> pts;
    std::map<std::string, bool> edited;
    std::map<std::string, std::pair<std::string, std::string>> info;   // id -> (name, description)
    std::map<std::string, std::string> group;
};
struct State {
    bool open = false, loaded = false;
    std::string dir, root;
    View views[4];
    std::map<std::string, RefView> refs;
    int view = 0, mode = 0, part = 0;
    std::string sel;
    float zoom = 1.0f;
    ImVec2 pan{0, 0};
    int brushLabel = 1;
    float brush = 18.0f, opacity = 0.45f;
    bool dragging = false, painting = false, symDrag = true;
    std::atomic<int> busy{0};
    std::atomic<bool> reload{false};
    std::string status;
    std::thread worker;
    char paths[4][512] = {"", "", "", ""};
};
static State S;
static const char* kViewNames[4] = {"front", "left", "right", "back"};
static const char* kViewLabels[4] = {"Front", "Left", "Right", "Back"};

static const ImU32 kPal[19] = {IM_COL32(0, 0, 0, 0),       IM_COL32(222, 160, 120, 255), IM_COL32(120, 80, 40, 255),  IM_COL32(140, 90, 50, 255),
                               IM_COL32(60, 200, 240, 255),  IM_COL32(40, 170, 220, 255),  IM_COL32(200, 200, 200, 255), IM_COL32(250, 210, 90, 255),
                               IM_COL32(240, 190, 70, 255),  IM_COL32(250, 250, 120, 255), IM_COL32(90, 220, 200, 255),  IM_COL32(250, 250, 250, 255),
                               IM_COL32(240, 90, 90, 255),   IM_COL32(150, 230, 120, 255), IM_COL32(60, 120, 110, 255),  IM_COL32(60, 120, 110, 255),
                               IM_COL32(150, 70, 200, 255),  IM_COL32(70, 200, 120, 255),  IM_COL32(200, 70, 140, 255)};
struct Cls { int id; const char* name; };
static const Cls kPaint[] = {{1, "Skin"}, {17, "Hair"}, {2, "Brow"}, {4, "Eye"}, {10, "Nose"}, {12, "Upper lip"}, {13, "Lower lip"},
                             {7, "Ear"}, {14, "Neck"}, {16, "Clothes"}, {0, "Background"}};

static std::string projectRoot() {
    if (!S.root.empty()) return S.root;
    std::error_code ec;
    const fs::path exe = fs::read_symlink("/proc/self/exe", ec);
    for (fs::path p = exe.parent_path(); !p.empty() && p != p.parent_path(); p = p.parent_path())
        if (fs::exists(p / "pipeline/photo_points.py")) { S.root = p.string(); break; }
    return S.root;
}

static GLuint upload(const unsigned char* rgba, int w, int h, GLuint tex = 0) {
    if (!tex) glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    glBindTexture(GL_TEXTURE_2D, 0);
    return tex;
}

// half-resolution RGBA texture of an image file (photos are 2-4 K; the editor never needs more)
static GLuint loadHalf(const std::string& path, int& w, int& h, int& tw, int& th) {
    int ch = 0;
    unsigned char* px = stbi_load(path.c_str(), &w, &h, &ch, 4);
    if (!px) return 0;
    tw = w / 2; th = h / 2;
    std::vector<unsigned char> half(size_t(tw) * th * 4);
    for (int y = 0; y < th; ++y)
        for (int x = 0; x < tw; ++x)
            for (int c = 0; c < 4; ++c) {
                int s = 0;
                for (int dy = 0; dy < 2; ++dy)
                    for (int dx = 0; dx < 2; ++dx) s += px[(size_t(2 * y + dy) * w + (2 * x + dx)) * 4 + c];
                half[(size_t(y) * tw + x) * 4 + c] = (unsigned char)(s / 4);
            }
    stbi_image_free(px);
    return upload(half.data(), tw, th);
}

static void buildOverlay(View& v) {
    if (v.labels.empty() || !v.tw) return;
    std::vector<unsigned char> o(size_t(v.tw) * v.th * 4);
    for (int y = 0; y < v.th; ++y)
        for (int x = 0; x < v.tw; ++x) {
            const int l = std::min<int>(18, v.labels[size_t(2 * y) * v.w + 2 * x]);
            const ImU32 c = kPal[l];
            unsigned char* p = &o[(size_t(y) * v.tw + x) * 4];
            p[0] = (unsigned char)(c & 0xff); p[1] = (unsigned char)((c >> 8) & 0xff); p[2] = (unsigned char)((c >> 16) & 0xff); p[3] = l ? 255 : 0;
        }
    v.overlay = upload(o.data(), v.tw, v.th, v.overlay);
    v.overlayDirty = false;
}

static void unload() {
    for (auto& v : S.views) {
        if (v.photo) glDeleteTextures(1, &v.photo);
        if (v.overlay) glDeleteTextures(1, &v.overlay);
        v = View{};
    }
    for (auto& [k, r] : S.refs) if (r.tex) glDeleteTextures(1, &r.tex);
    S.refs.clear();
    S.loaded = false;
}

static bool load(const std::string& dir) {
    unload();
    S.dir = dir;
    nlohmann::json al;
    try {
        std::ifstream f(fs::path(dir) / "alignment.json");
        al = nlohmann::json::parse(f);
    } catch (...) { S.status = "No alignment.json in " + dir + " - run Detect"; return false; }
    const std::string refDir = (fs::path(projectRoot()) / "assets/ui/photo_ref").string();
    nlohmann::json rj;
    try { std::ifstream f(fs::path(refDir) / "ref_points.json"); rj = nlohmann::json::parse(f); } catch (...) {}
    for (auto& [name, e] : rj.items()) {
        RefView r;
        int w = 0, h = 0, ch = 0;
        if (unsigned char* px = stbi_load((fs::path(refDir) / e.value("image", "")).string().c_str(), &w, &h, &ch, 4)) {
            r.tex = upload(px, w, h);
            r.size = w;
            stbi_image_free(px);
        }
        for (auto& [k, p] : e["points"].items()) r.pts[k] = ImVec2(p[0].get<float>(), p[1].get<float>());
        S.refs[name] = r;
    }
    for (int i = 0; i < 4; ++i) {
        View& v = S.views[i];
        v.name = kViewNames[i];
        if (!al["views"].contains(v.name)) continue;
        const auto& e = al["views"][v.name];
        v.ref = e.value("ref", std::string());
        v.method = e.value("method", std::string());
        v.photo = loadHalf((fs::path(dir) / e.value("image", "")).string(), v.w, v.h, v.tw, v.th);
        int pw = 0, ph = 0, pc = 0;
        if (unsigned char* lp = stbi_load((fs::path(dir) / e.value("parsing", "")).string().c_str(), &pw, &ph, &pc, 1)) {
            if (pw == v.w && ph == v.h) v.labels.assign(lp, lp + size_t(pw) * ph);
            stbi_image_free(lp);
        }
        buildOverlay(v);
        if (e["set"].is_string()) {
            v.setKind = "ibug68";
            static const char* grp[] = {"", "contour", "eyes", "nose", "mouth"};
            for (int k = 0; k < 68; ++k) {
                const std::string id = std::to_string(k);
                v.order.push_back(id);
                const auto& m = kIbug68Info[size_t(k)];
                v.info[id] = {"Point " + std::to_string(k + 1), m.desc};
                v.group[id] = (k >= 17 && k <= 26) ? "brows" : grp[m.part];
            }
        } else {
            v.setKind = "named";
            for (const auto& s : e["set"]) {
                const std::string id = s.value("id", std::string());
                v.order.push_back(id);
                v.info[id] = {s.value("name", id), s.value("desc", std::string())};
                v.group[id] = s.value("group", std::string("contour"));
            }
        }
        for (auto& [k, p] : e["points"].items()) {
            v.pts[k] = ImVec2(p.value("x", 0.0f), p.value("y", 0.0f));
            v.edited[k] = p.value("edited", false);
        }
    }
    // the original photo paths (obs.json "source") feed Build head
    try {
        std::ifstream f(fs::path(dir) / "obs.json");
        const nlohmann::json ob = nlohmann::json::parse(f);
        for (int i = 0; i < 4; ++i)
            if (!S.paths[i][0] && ob["panels"].contains(kViewNames[i]))
                std::snprintf(S.paths[i], sizeof(S.paths[i]), "%s", ob["panels"][kViewNames[i]].value("source", std::string()).c_str());
    } catch (...) {}
    S.loaded = true;
    S.status = "Loaded " + fs::path(dir).filename().string();
    return true;
}

static void save() {
    if (!S.loaded) return;
    nlohmann::json al;
    try { std::ifstream f(fs::path(S.dir) / "alignment.json"); al = nlohmann::json::parse(f); } catch (...) { return; }
    for (auto& v : S.views) {
        if (!al["views"].contains(v.name)) continue;
        auto& pj = al["views"][v.name]["points"];
        for (auto& [k, p] : v.pts) pj[k] = {{"x", p.x}, {"y", p.y}, {"edited", v.edited[k]}};
        if (v.labelsDirty && !v.labels.empty()) {
            stbi_write_png((fs::path(S.dir) / (v.name + "_parsing.png")).string().c_str(), v.w, v.h, 1, v.labels.data(), v.w);
            v.labelsDirty = false;
        }
    }
    std::ofstream(fs::path(S.dir) / "alignment.json") << al.dump(1);
    // the head builder reads the front 68 points from here
    const View& f = S.views[0];
    if (f.pts.size() >= 68) {
        nlohmann::json lj;
        for (int k = 0; k < 68; ++k) { const ImVec2 p = f.pts.at(std::to_string(k)); lj["landmarks_68_px"].push_back({p.x, p.y}); }
        std::ofstream(fs::path(S.dir) / "landmarks_68.json") << lj.dump();
    }
    S.status = "Saved";
}

static std::string python() {   // repo-local .venv, then a venv next to the checkout, then the system python
    for (const fs::path& venv : {fs::path(projectRoot()) / ".venv/bin/python", fs::path(projectRoot()).parent_path() / "venv/bin/python"})
        if (fs::exists(venv)) return venv.string();
    return std::string("python3");
}

// background: parsing + MediaPipe for every given photo, then alignment points (keeps edited points)
static void detect() {
    if (S.busy.load()) return;
    std::string dir = S.dir.empty() ? (fs::path(projectRoot()) / "artifacts/photo_ws/obs").string() : S.dir;
    std::string args;
    for (int i = 0; i < 4; ++i)
        if (S.paths[i][0] && fs::exists(S.paths[i])) args += std::string(" ") + kViewNames[i] + "=\"" + S.paths[i] + "\"";
    if (args.empty()) { S.status = "Choose at least the front photo"; return; }
    S.busy = 1;
    S.status = "Detecting landmarks and segmenting views...";
    const std::string py = python(), root = projectRoot();
    S.worker = std::thread([=]() {
        fs::create_directories(dir);
        const std::string c1 = "MPLCONFIGDIR=/tmp \"" + py + "\" \"" + root + "/pipeline/prepare_photo_views.py\" \"" + dir + "\"" + args + " > \"" + dir + "/prep.log\" 2>&1";
        const std::string c2 = "\"" + py + "\" \"" + root + "/pipeline/photo_points.py\" \"" + dir + "\" > \"" + dir + "/points.log\" 2>&1";
        const int rc = std::system(c1.c_str()) == 0 ? std::system(c2.c_str()) : -1;
        S.dir = dir;
        S.status = rc == 0 ? "Detection finished" : "Detection failed (see " + dir + "/prep.log)";
        S.reload = true;
        S.busy = 0;
    });
    S.worker.detach();   // never joined: the app may quit while a detection runs
}

void open() { S.open = true; }
bool isOpen() { return S.open; }
void toggle() { S.open = !S.open; }

// ---- drawing helpers ----
struct Xf { ImVec2 o; float s; };   // image px -> screen
static ImVec2 toScr(const Xf& x, ImVec2 p) { return ImVec2(x.o.x + p.x * x.s, x.o.y + p.y * x.s); }
static ImVec2 toImg(const Xf& x, ImVec2 q) { return ImVec2((q.x - x.o.x) / x.s, (q.y - x.o.y) / x.s); }

static std::vector<std::vector<std::string>> curves(const View& v) {
    std::vector<std::vector<std::string>> c;
    auto seq = [&](int a, int b, bool closed) {
        std::vector<std::string> s;
        for (int k = a; k <= b; ++k) s.push_back(std::to_string(k));
        if (closed) s.push_back(std::to_string(a));
        c.push_back(s);
    };
    if (v.setKind == "ibug68") {
        seq(0, 16, false); seq(17, 21, false); seq(22, 26, false); seq(27, 30, false); seq(31, 35, false);
        seq(36, 41, true); seq(42, 47, true); seq(48, 59, true); seq(60, 67, true);
    } else if (v.name == "back") {
        c = {{"skull_l", "apex", "skull_r"}, {"ear_top_l", "ear_bottom_l"}, {"ear_top_r", "ear_bottom_r"}, {"nape_l", "nape_r"}};
    } else {
        c = {{"apex", "forehead", "glabella", "nasion", "pronasale", "subnasale", "upper_lip", "stomion", "lower_lip", "mentolabial",
              "pogonion", "menton", "gonion"},
             {"ear_top", "tragus", "ear_bottom"}, {"apex", "skull_back", "nape"}};
    }
    return c;
}

static const char* kParts[] = {"all", "contour", "brows", "eyes", "nose", "mouth", "ears"};
static bool inPart(const View& v, const std::string& id) {
    if (S.part == 0) return true;
    auto it = v.group.find(id);
    return it != v.group.end() && it->second == kParts[S.part];
}

// fit transform: the bounding box of the visible points (part filter) or the whole image
static Xf fitXf(ImVec2 p0, ImVec2 sz, float iw, float ih, const std::map<std::string, ImVec2>& pts, const View& v, bool usePart, float zoom, ImVec2 pan) {
    float x0 = 0, y0 = 0, x1 = iw, y1 = ih;
    if (usePart && S.part != 0) {
        x0 = y0 = 1e9f; x1 = y1 = -1e9f;
        int n = 0;
        for (const auto& [k, p] : pts)
            if (inPart(v, k)) { x0 = std::min(x0, p.x); y0 = std::min(y0, p.y); x1 = std::max(x1, p.x); y1 = std::max(y1, p.y); ++n; }
        if (n == 0) { x0 = 0; y0 = 0; x1 = iw; y1 = ih; }
        const float m = std::max(x1 - x0, y1 - y0) * 0.45f + iw * 0.02f;
        x0 -= m; y0 -= m; x1 += m; y1 += m;
    }
    const float s = std::min(sz.x / (x1 - x0), sz.y / (y1 - y0)) * zoom;
    const ImVec2 c((x0 + x1) * 0.5f, (y0 + y1) * 0.5f);
    return Xf{ImVec2(p0.x + sz.x * 0.5f - c.x * s + pan.x, p0.y + sz.y * 0.5f - c.y * s + pan.y), s};
}

static void drawPoints(ImDrawList* d, const Xf& x, const View& v, const std::map<std::string, ImVec2>& pts, bool numbers, const char* probePrefix) {
    const ImU32 line = IM_COL32(120, 220, 90, 200);
    for (const auto& cv : curves(v)) {
        std::vector<ImVec2> poly;
        for (const auto& id : cv) {
            auto it = pts.find(id);
            if (it != pts.end() && inPart(v, id)) poly.push_back(toScr(x, it->second));
            else if (poly.size() > 1) { d->AddPolyline(poly.data(), int(poly.size()), line, 0, 1.6f); poly.clear(); } else poly.clear();
        }
        if (poly.size() > 1) d->AddPolyline(poly.data(), int(poly.size()), line, 0, 1.6f);
    }
    int n = 0;
    for (const auto& id : v.order) {
        ++n;
        auto it = pts.find(id);
        if (it == pts.end() || !inPart(v, id)) continue;
        const ImVec2 q = toScr(x, it->second);
        const bool sel = id == S.sel;
        const bool ed = v.edited.count(id) && v.edited.at(id);
        const ImU32 col = sel ? IM_COL32(236, 72, 200, 255) : (ed ? IM_COL32(250, 200, 70, 255) : IM_COL32(110, 230, 90, 255));
        d->AddRectFilled(ImVec2(q.x - 3.5f, q.y - 3.5f), ImVec2(q.x + 3.5f, q.y + 3.5f), col);
        d->AddRect(ImVec2(q.x - 4.5f, q.y - 4.5f), ImVec2(q.x + 4.5f, q.y + 4.5f), IM_COL32(10, 12, 16, 220));
        if (sel) d->AddCircle(q, 10.0f, col, 20, 1.5f);
        if (numbers) {
            char b[8];
            std::snprintf(b, sizeof(b), "%d", n);
            d->AddText(ImVec2(q.x + 6, q.y - 7), IM_COL32(10, 10, 10, 200), b);
            d->AddText(ImVec2(q.x + 5, q.y - 8), IM_COL32(240, 242, 245, 255), b);
        }
        uiProbeRect(std::string(probePrefix) + id, q.x - 5, q.y - 5, q.x + 5, q.y + 5);
    }
}

}  // namespace photo20

static void drawPhotoWorkspace(CharacterCreatorContext& ctx, CharacterCreatorActions& act, CharacterCreatorUIState& ui) {
    using namespace photo20;
    if (!S.open) {
        if (const char* e = std::getenv("FB_PHOTO_OBS"); e && !S.loaded && S.dir.empty()) { S.dir = e; }
        return;
    }
    if (!S.loaded && !S.dir.empty() && !S.busy.load()) load(S.dir);
    if (!S.loaded && S.dir.empty()) {
        if (const char* e = std::getenv("FB_PHOTO_OBS")) load(e);
    }
    if (S.reload.exchange(false)) load(S.dir);
    for (int i = 0; i < 4; ++i) if (!S.paths[i][0]) {
        const char* src = i == 0 ? ui.photoFrontPath : (i == 1 ? ui.photoLeftPath : (i == 2 ? ui.photoRightPath : ""));
        if (src && *src) std::snprintf(S.paths[i], sizeof(S.paths[i]), "%s", src);
    }
    ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(vp->Pos.x + vp->Size.x * 0.06f, vp->Pos.y + 70.0f), ImGuiCond_Appearing);
    ImGui::SetNextWindowSize(ImVec2(vp->Size.x * 0.88f, vp->Size.y - 110.0f), ImGuiCond_Appearing);
    if (!ImGui::Begin("Photo Workspace", &S.open, ImGuiWindowFlags_NoCollapse)) { ImGui::End(); return; }
    const float W = ImGui::GetContentRegionAvail().x;

    // ---- views strip ----
    const float cardH = 92.0f;
    for (int i = 0; i < 4; ++i) {
        View& v = S.views[i];
        ImGui::PushID(i);
        const float cw = cardH * 0.7f + 64.0f;
        const ImVec2 o = ImGui::GetCursorScreenPos();
        if (ImGui::InvisibleButton("##view", ImVec2(cw, cardH))) { S.view = i; S.sel.clear(); S.zoom = 1.0f; S.pan = ImVec2(0, 0); }
        uiProbeNote(std::string("View ") + kViewLabels[i]);
        uiProbeSetSelected(S.view == i);
        ImDrawList* d = ImGui::GetWindowDrawList();
        const bool on = S.view == i;
        d->AddRectFilled(o, ImVec2(o.x + cw, o.y + cardH), on ? IM_COL32(38, 62, 86, 255) : IM_COL32(30, 33, 39, 255), 5.0f);
        d->AddRect(o, ImVec2(o.x + cw, o.y + cardH), on ? kU32Accent : IM_COL32(58, 63, 72, 255), 5.0f, 0, on ? 2.0f : 1.0f);
        const float th = cardH - 10.0f, tw = th * 0.56f;
        if (v.photo) d->AddImageRounded((ImTextureID)(intptr_t)v.photo, ImVec2(o.x + 5, o.y + 5), ImVec2(o.x + 5 + tw, o.y + 5 + th), ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, 3.0f);
        else d->AddRectFilled(ImVec2(o.x + 5, o.y + 5), ImVec2(o.x + 5 + tw, o.y + 5 + th), IM_COL32(44, 48, 56, 255), 3.0f);
        d->AddText(ctx.fontSemibold, 15.0f, ImVec2(o.x + tw + 12, o.y + 8), kU32TextPrimary, kViewLabels[i]);
        int ed = 0;
        for (auto& [k, b] : v.edited) ed += b;
        const ImU32 st = v.pts.empty() ? IM_COL32(220, 90, 80, 255) : (v.method == "template" ? IM_COL32(240, 180, 70, 255) : IM_COL32(110, 210, 110, 255));
        d->AddCircleFilled(ImVec2(o.x + tw + 16, o.y + 36), 4.0f, st);
        char b[48];
        std::snprintf(b, sizeof(b), "%d pts", int(v.pts.size()));
        d->AddText(ImVec2(o.x + tw + 24, o.y + 28), IM_COL32(170, 176, 186, 255), b);
        std::snprintf(b, sizeof(b), "%s", v.pts.empty() ? "missing" : (v.method == "mediapipe" ? "detected" : v.method.c_str()));
        d->AddText(ImVec2(o.x + tw + 12, o.y + 48), IM_COL32(130, 136, 146, 255), b);
        if (ed) { std::snprintf(b, sizeof(b), "%d edited", ed); d->AddText(ImVec2(o.x + tw + 12, o.y + 66), IM_COL32(250, 200, 70, 255), b); }
        ImGui::PopID();
        ImGui::SameLine(0.0f, 8.0f);
    }
    // inputs + actions at the right of the strip
    ImGui::BeginGroup();
    for (int i = 0; i < 4; ++i) {
        ImGui::PushID(100 + i);
        ImGui::SetNextItemWidth(std::max(140.0f, W - ImGui::GetCursorPosX() - 230.0f));
        ImGui::InputTextWithHint("##p", (std::string(kViewLabels[i]) + " photo path").c_str(), S.paths[i], sizeof(S.paths[i]));
        ImGui::PopID();
    }
    ImGui::EndGroup();
    ImGui::SameLine();
    ImGui::BeginGroup();
    if (S.busy.load()) ImGui::BeginDisabled();
    if (ui20::iconLabelButton(fbicon::kScanFace, "Detect##Detect landmarks and segment all views", nullptr,
                              "Runs MediaPipe and BiSeNet on every view, then places the alignment points (your edited points are kept)",
                              false, ImVec2(104, 0))) detect();
    if (S.busy.load()) ImGui::EndDisabled();
    if (ui20::iconLabelButton(fbicon::kSave, "Save##Save alignment", "Ctrl+S", "Writes the points, the repainted segmentation and landmarks_68.json",
                              false, ImVec2(104, 0))) save();
    const std::string frontPathOrFallback = S.paths[0][0] ? std::string(S.paths[0]) : ((fs::path(S.dir) / "front.png").string());
    const bool canBuild = S.loaded && S.views[0].pts.size() >= 68 && fs::exists(frontPathOrFallback) && act.launchPhotoTo3DWithLandmarks && !S.busy.load();
    if (!canBuild) ImGui::BeginDisabled();
    if (ui20::iconLabelButton(fbicon::kUser, "Build head##Build the head from the aligned photos", nullptr,
                              "photo_to_character.py with 1-4 views, alignment.json, BiSeNet masks, skin & eye textures", false, ImVec2(104, 0))) {
        save();
        const std::string lj = (fs::path(S.dir) / "landmarks_68.json").string();
        act.launchPhotoTo3DWithLandmarks(frontPathOrFallback, S.paths[1], S.paths[2], ui.photoGenderMode, lj);
        S.status = "Building the head (photo_to_character)...";
    }
    if (!canBuild) ImGui::EndDisabled();
    if (ui20::iconLabelButton(fbicon::kX, "Close##Close Photo Workspace", "Esc", "Back to the 3D view (the build keeps running)", false, ImVec2(104, 0)))
        S.open = false;
    ImGui::EndGroup();
    ImGui::SameLine();
    ImGui::BeginGroup();
    ImGui::TextColored(kColTextMuted, "%s", S.busy.load() ? "Working\xe2\x80\xa6" : "");
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + 110.0f);
    ImGui::TextColored(kColTextDisabled, "%s", S.status.c_str());
    ImGui::PopTextWrapPos();
    ImGui::EndGroup();

    // ---- mode + part filter + tools ----
    {
        static const ui20::Seg modes[] = {{fbicon::kScanFace, "Align", "Alignment points", "Reference head beside the photo with the same numbered points"},
                                          {fbicon::kBrush, "Segment", "Segmentation", "Repaint the parsed classes (skin, hair, ears...)"}};
        ui20::segmented("##pwmode", &S.mode, modes, 2, 30.0f);
        ImGui::SameLine(0.0f, 14.0f);
        static const char* partBadge[] = {nullptr, "headWidthMm", "brow.archHeight", "eyeSizePct", "nose.tipProjectionMm", "mouthWidthMm", "earSizePct"};
        static const char* partName[] = {"All parts", "Contour", "Brows", "Eyes", "Nose", "Mouth", "Ears"};
        for (int p = 0; p < 7; ++p) {
            ImGui::PushID(200 + p);
            const ImVec2 o = ImGui::GetCursorScreenPos();
            const float sz = 30.0f;
            if (ImGui::InvisibleButton("##part", ImVec2(sz, sz))) { S.part = p; S.zoom = 1.0f; S.pan = ImVec2(0, 0); }
            uiProbeNote(std::string("Part ") + partName[p]);
            uiProbeSetSelected(S.part == p);
            ImDrawList* d = ImGui::GetWindowDrawList();
            if (partBadge[p]) {
                if (GLuint t = paramIcon(partBadge[p])) d->AddImage((ImTextureID)(intptr_t)t, o, ImVec2(o.x + sz, o.y + sz));
            } else {
                d->AddCircleFilled(ImVec2(o.x + sz / 2, o.y + sz / 2), sz / 2, IM_COL32(44, 48, 56, 255));
                d->AddText(ImVec2(o.x + 7, o.y + 7), kU32TextPrimary, "All");
            }
            if (S.part == p) d->AddCircle(ImVec2(o.x + sz / 2, o.y + sz / 2), sz / 2 + 1.5f, kU32Accent, 24, 2.0f);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", partName[p]);
            ImGui::PopID();
            ImGui::SameLine(0.0f, 4.0f);
        }
        ImGui::SameLine(0.0f, 14.0f);
        View& v = S.views[S.view];
        if (ui20::iconButton(fbicon::kFocus, "Fit view", "F", "Fit the photo / the selected part")) { S.zoom = 1.0f; S.pan = ImVec2(0, 0); }
        ImGui::SameLine(0.0f, 2.0f);
        if (ui20::iconButton(fbicon::kRotateCcw, "Reset point", nullptr, "Mark the selected point as not edited (next Detect re-places it)") && !S.sel.empty())
            v.edited[S.sel] = false;
        if (S.mode == 0 && S.view == 0 && v.pts.size() >= 68) {
            ImGui::SameLine(0.0f, 6.0f);
            ImGui::Checkbox("Sym", &S.symDrag);
            auto mirrorFront = [&](bool l2r) {
                if (!v.pts.count("27") || !v.pts.count("30")) return;
                const float midX = 0.5f * (v.pts["27"].x + v.pts["30"].x);
                static const std::pair<int, int> kPairs[] = {
                    {0,16},{1,15},{2,14},{3,13},{4,12},{5,11},{6,10},{7,9},
                    {17,26},{18,25},{19,24},{20,23},{21,22},{31,35},{32,34},
                    {36,45},{37,44},{38,43},{39,42},{40,47},{41,46},
                    {48,54},{49,53},{50,52},{55,59},{56,58},{60,64},{61,63},{65,67}
                };
                for (const auto& pr : kPairs) {
                    const std::string kl = std::to_string(pr.first), kr = std::to_string(pr.second);
                    if (!v.pts.count(kl) || !v.pts.count(kr)) continue;
                    const std::string& src = l2r ? kl : kr;
                    const std::string& dst = l2r ? kr : kl;
                    v.pts[dst] = ImVec2(2.0f * midX - v.pts[src].x, v.pts[src].y);
                    v.edited[dst] = true;
                }
            };
            ImGui::SameLine(0.0f, 4.0f);
            if (ImGui::SmallButton("L->R")) mirrorFront(true);
            ImGui::SameLine(0.0f, 2.0f);
            if (ImGui::SmallButton("R->L")) mirrorFront(false);
            ImGui::SameLine(0.0f, 6.0f);
            if (ImGui::SmallButton("Open Mesh Editor")) { S.open = false; ui.meshEdit = true; }
        }
        if (S.mode == 1) {
            ImGui::SameLine(0.0f, 14.0f);
            ImGui::SetNextItemWidth(130.0f);
            ImGui::SliderFloat("##brush", &S.brush, 2.0f, 80.0f, "Brush %.0f px");
            ImGui::SameLine(0.0f, 6.0f);
            ImGui::SetNextItemWidth(120.0f);
            ImGui::SliderFloat("##opac", &S.opacity, 0.1f, 0.9f, "Overlay %.2f");
        }
    }

    // ---- info bar ----
    View& v = S.views[S.view];
    {
        std::string title = "Drag a point on the photo to correct it. Click a point on either side to select it.";
        if (!S.sel.empty() && v.info.count(S.sel)) title = v.info[S.sel].first + "  \xe2\x80\x94  " + v.info[S.sel].second;
        if (S.mode == 1) title = "Paint with the selected class (left mouse). Right mouse: pick the class under the cursor.";
        ImGui::TextColored(kColAccent, "%s %s", fbicon::kInfo, title.c_str());
    }

    // ---- panes ----
    const ImVec2 area = ImGui::GetContentRegionAvail();
    const float refW = S.mode == 0 ? std::floor(area.x * 0.36f) : 0.0f;
    const float palW = S.mode == 1 ? 150.0f : 0.0f;
    ImDrawList* d = ImGui::GetWindowDrawList();
    if (!S.loaded || !v.photo) {
        ImGui::Dummy(ImVec2(area.x, 40));
        ImGui::TextColored(kColTextMuted, S.busy.load() ? "Running detection\xe2\x80\xa6" : "No photos loaded. Enter the photo paths above and press Detect.");
        ImGui::End();
        return;
    }
    // reference pane (Align)
    if (S.mode == 0) {
        const ImVec2 o = ImGui::GetCursorScreenPos();
        ImGui::InvisibleButton("##PhotoRefPane", ImVec2(refW, area.y));
        const bool hov = ImGui::IsItemHovered();
        d->AddRectFilled(o, ImVec2(o.x + refW, o.y + area.y), IM_COL32(41, 43, 48, 255), 4.0f);
        auto it = S.refs.find(v.ref);
        if (it != S.refs.end() && it->second.tex) {
            RefView& r = it->second;
            d->PushClipRect(o, ImVec2(o.x + refW, o.y + area.y), true);
            const Xf x = fitXf(o, ImVec2(refW, area.y), float(r.size), float(r.size), r.pts, v, true, 1.0f, ImVec2(0, 0));
            d->AddImage((ImTextureID)(intptr_t)r.tex, toScr(x, ImVec2(0, 0)), toScr(x, ImVec2(float(r.size), float(r.size))));
            drawPoints(d, x, v, r.pts, true, "refpt:");
            if (hov && ImGui::IsMouseClicked(0)) {
                float best = 144.0f;
                for (auto& [k, p] : r.pts) {
                    if (!inPart(v, k)) continue;
                    const ImVec2 q = toScr(x, p);
                    const float dd = (q.x - ImGui::GetIO().MousePos.x) * (q.x - ImGui::GetIO().MousePos.x) + (q.y - ImGui::GetIO().MousePos.y) * (q.y - ImGui::GetIO().MousePos.y);
                    if (dd < best) { best = dd; S.sel = k; }
                }
            }
            d->PopClipRect();
        }
        d->AddText(ctx.fontSemibold, 15.0f, ImVec2(o.x + 10, o.y + 8), kU32TextPrimary, "Reference");
        ImGui::SameLine(0.0f, 6.0f);
    }
    // photo pane
    {
        const float pw = area.x - refW - palW - (S.mode == 0 ? 6.0f : 0.0f) - (palW > 0 ? 6.0f : 0.0f);
        const ImVec2 o = ImGui::GetCursorScreenPos();
        ImGui::InvisibleButton("##PhotoPane", ImVec2(pw, area.y), ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
        const bool hov = ImGui::IsItemHovered();
        const ImGuiIO& io = ImGui::GetIO();
        if (hov && std::abs(io.MouseWheel) > 1e-3f) {   // zoom about the cursor
            const float z0 = S.zoom;
            S.zoom = std::clamp(S.zoom * (io.MouseWheel > 0 ? 1.15f : 0.87f), 0.5f, 12.0f);
            const ImVec2 c(o.x + pw * 0.5f + S.pan.x, o.y + area.y * 0.5f + S.pan.y);
            S.pan.x += (io.MousePos.x - c.x) * (1.0f - S.zoom / z0);
            S.pan.y += (io.MousePos.y - c.y) * (1.0f - S.zoom / z0);
        }
        if (hov && ImGui::IsMouseDragging(ImGuiMouseButton_Middle)) { S.pan.x += io.MouseDelta.x; S.pan.y += io.MouseDelta.y; }
        if (S.mode == 0 && hov && ImGui::IsMouseDragging(ImGuiMouseButton_Right)) { S.pan.x += io.MouseDelta.x; S.pan.y += io.MouseDelta.y; }
        d->AddRectFilled(o, ImVec2(o.x + pw, o.y + area.y), IM_COL32(18, 20, 24, 255), 4.0f);
        d->PushClipRect(o, ImVec2(o.x + pw, o.y + area.y), true);
        const Xf x = fitXf(o, ImVec2(pw, area.y), float(v.w), float(v.h), v.pts, v, S.mode == 0, S.zoom, S.pan);
        d->AddImage((ImTextureID)(intptr_t)v.photo, toScr(x, ImVec2(0, 0)), toScr(x, ImVec2(float(v.w), float(v.h))));
        if (S.mode == 1 && v.overlay) {
            if (v.overlayDirty) buildOverlay(v);
            d->AddImage((ImTextureID)(intptr_t)v.overlay, toScr(x, ImVec2(0, 0)), toScr(x, ImVec2(float(v.w), float(v.h))), ImVec2(0, 0), ImVec2(1, 1),
                        IM_COL32(255, 255, 255, int(255 * S.opacity)));
        }
        if (S.mode == 0) {
            drawPoints(d, x, v, v.pts, true, "photopt:");
            // pick / drag
            if (hov && ImGui::IsMouseClicked(0)) {
                float best = 144.0f;
                std::string hit;
                for (auto& [k, p] : v.pts) {
                    if (!inPart(v, k)) continue;
                    const ImVec2 q = toScr(x, p);
                    const float dd = (q.x - io.MousePos.x) * (q.x - io.MousePos.x) + (q.y - io.MousePos.y) * (q.y - io.MousePos.y);
                    if (dd < best) { best = dd; hit = k; }
                }
                if (!hit.empty()) { S.sel = hit; S.dragging = true; }
            }
            if (S.dragging) {
                if (ImGui::IsMouseDown(0) && v.pts.count(S.sel)) {
                    const ImVec2 prev = v.pts[S.sel];
                    const ImVec2 now = toImg(x, io.MousePos);
                    const ImVec2 delta(now.x - prev.x, now.y - prev.y);
                    v.pts[S.sel] = now;
                    v.edited[S.sel] = true;
                    if (S.symDrag && S.view == 0 && v.pts.size() >= 68) {
                        static const std::pair<int, int> kPairs[] = {
                            {0,16},{1,15},{2,14},{3,13},{4,12},{5,11},{6,10},{7,9},
                            {17,26},{18,25},{19,24},{20,23},{21,22},{31,35},{32,34},
                            {36,45},{37,44},{38,43},{39,42},{40,47},{41,46},
                            {48,54},{49,53},{50,52},{55,59},{56,58},{60,64},{61,63},{65,67}
                        };
                        for (const auto& pr : kPairs) {
                            std::string mate;
                            if (S.sel == std::to_string(pr.first)) mate = std::to_string(pr.second);
                            else if (S.sel == std::to_string(pr.second)) mate = std::to_string(pr.first);
                            if (!mate.empty() && v.pts.count(mate)) {
                                v.pts[mate].x -= delta.x;
                                v.pts[mate].y += delta.y;
                                v.edited[mate] = true;
                                break;
                            }
                        }
                    }
                    // magnifier
                    const ImVec2 m(io.MousePos.x + 24, io.MousePos.y - 124);
                    const ImVec2 ip = v.pts[S.sel];
                    const float r = 22.0f / v.w;
                    d->AddImage((ImTextureID)(intptr_t)v.photo, m, ImVec2(m.x + 100, m.y + 100), ImVec2(ip.x / v.w - r, ip.y / v.h - r * v.w / v.h),
                                ImVec2(ip.x / v.w + r, ip.y / v.h + r * v.w / v.h));
                    d->AddRect(m, ImVec2(m.x + 100, m.y + 100), kU32Accent, 0, 0, 1.5f);
                    d->AddLine(ImVec2(m.x + 50, m.y + 42), ImVec2(m.x + 50, m.y + 58), IM_COL32(236, 72, 200, 255), 1.5f);
                    d->AddLine(ImVec2(m.x + 42, m.y + 50), ImVec2(m.x + 58, m.y + 50), IM_COL32(236, 72, 200, 255), 1.5f);
                } else {
                    S.dragging = false;
                }
            }
        } else if (!v.labels.empty()) {
            const ImVec2 ip = toImg(x, io.MousePos);
            if (hov) d->AddCircle(io.MousePos, S.brush * x.s, IM_COL32(255, 255, 255, 200), 32, 1.2f);
            if (hov && ImGui::IsMouseDown(0)) {
                const int r = int(S.brush), cx = int(ip.x), cy = int(ip.y);
                for (int yy = std::max(0, cy - r); yy <= std::min(v.h - 1, cy + r); ++yy)
                    for (int xx = std::max(0, cx - r); xx <= std::min(v.w - 1, cx + r); ++xx)
                        if ((xx - cx) * (xx - cx) + (yy - cy) * (yy - cy) <= r * r) v.labels[size_t(yy) * v.w + xx] = uint8_t(S.brushLabel);
                v.labelsDirty = v.overlayDirty = true;
            }
            if (hov && ImGui::IsMouseClicked(1) && ip.x >= 0 && ip.y >= 0 && ip.x < v.w && ip.y < v.h)
                S.brushLabel = v.labels[size_t(ip.y) * v.w + size_t(ip.x)];
        }
        d->PopClipRect();
        d->AddText(ctx.fontSemibold, 15.0f, ImVec2(o.x + 10, o.y + 8), kU32TextPrimary, (std::string("Photo \xc2\xb7 ") + kViewLabels[S.view]).c_str());
    }
    // class palette (Segment)
    if (S.mode == 1) {
        ImGui::SameLine(0.0f, 6.0f);
        ImGui::BeginGroup();
        for (const auto& c : kPaint) {
            ImGui::PushID(c.id);
            const ImVec2 o = ImGui::GetCursorScreenPos();
            const bool on = S.brushLabel == c.id;
            if (ImGui::InvisibleButton("##cls", ImVec2(palW, 26))) S.brushLabel = c.id;
            uiProbeNote(std::string("Class ") + c.name);
            uiProbeSetSelected(on);
            ImDrawList* dd = ImGui::GetWindowDrawList();
            dd->AddRectFilled(o, ImVec2(o.x + palW, o.y + 26), on ? IM_COL32(38, 62, 86, 255) : IM_COL32(30, 33, 39, 255), 4.0f);
            dd->AddRectFilled(ImVec2(o.x + 6, o.y + 6), ImVec2(o.x + 20, o.y + 20), c.id ? kPal[c.id] : IM_COL32(20, 20, 20, 255), 3.0f);
            dd->AddText(ImVec2(o.x + 28, o.y + 5), kU32TextPrimary, c.name);
            ImGui::PopID();
        }
        ImGui::EndGroup();
    }
    ImGui::End();
}
