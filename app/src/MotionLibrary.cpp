#include "MotionLibrary.hpp"

#include "BodySystem.hpp"
#include "StudioPresets.hpp"
#include "cc/platform/Platform.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>

namespace fb {

namespace {
std::string lower(std::string s) {
    for (char& c : s) c = char(std::tolower((unsigned char)c));
    return s;
}

const char* motionCategory(const std::string& name) {
    const std::string n = lower(name);
    auto has = [&](std::initializer_list<const char*> ws) { for (const char* w : ws) if (n.find(w) != std::string::npos) return true; return false; };
    if (n.rfind("video: ", 0) == 0) return "Captured";
    if (has({"dance", "moonwalk", "pop hits"})) return "Dance";
    if (has({"squat", "jumping", "stretch"})) return "Exercise";
    if (has({"wave", "talk", "look"})) return "Gesture";
    return "Move";
}

// SMPL's average joints relative to the pelvis (metres) and parents: enough for a figure a few centimetres tall
constexpr int kPar[24] = {-1, 0, 0, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 9, 9, 12, 13, 14, 16, 17, 18, 19, 20, 21};
const glm::vec3 kBone[24] = {
    {0, 0, 0}, {0.06f, -0.09f, 0}, {-0.06f, -0.09f, 0}, {0, 0.12f, -0.02f}, {0.04f, -0.38f, 0}, {-0.04f, -0.38f, 0}, {0, 0.13f, 0},
    {-0.01f, -0.41f, -0.04f}, {0.01f, -0.41f, -0.04f}, {0, 0.05f, 0.03f}, {0.03f, -0.06f, 0.12f}, {-0.03f, -0.06f, 0.12f}, {0, 0.21f, -0.03f},
    {0.08f, 0.11f, -0.02f}, {-0.08f, 0.11f, -0.02f}, {0, 0.09f, 0.05f}, {0.10f, 0.03f, -0.01f}, {-0.10f, 0.03f, -0.01f}, {0.26f, -0.01f, -0.02f},
    {-0.26f, -0.01f, -0.02f}, {0.25f, 0.01f, 0}, {-0.25f, 0.01f, 0}, {0.08f, -0.01f, -0.01f}, {-0.08f, -0.01f, -0.01f}};

StickPose stick(const glm::mat3 R[24], const glm::vec3& root) {
    StickPose s;
    glm::mat3 G[24];
    for (int j = 0; j < 24; ++j) {
        const int p = kPar[j];
        G[j] = p < 0 ? R[j] : G[p] * R[j];
        s.p[j] = p < 0 ? root : s.p[p] + G[p] * kBone[j];
    }
    s.ok = true;
    return s;
}

std::string channelId(int j, int a) {
    char id[32];
    std::snprintf(id, sizeof(id), "body.j%d.%c", j, "xyz"[a]);
    return id;
}

// samples sampler(t, R, root) into the clip's tracks and reduces them
template <class F>
void bake(NlaClip& c, float dur, float fps, F&& sampler) {
    const int n = std::max(2, int(std::lround(dur * fps)) + 1);
    std::vector<TimelineTrack> tr(24 * 3 + 3);
    for (int j = 0; j < 24; ++j) for (int a = 0; a < 3; ++a) tr[size_t(j * 3 + a)].id = channelId(j, a);
    for (int a = 0; a < 3; ++a) tr[size_t(72 + a)].id = std::string("body.root.") + "xyz"[a];
    glm::mat3 R[24];
    glm::vec3 root(0.0f), last[24];
    for (int i = 0; i < n; ++i) {
        const float t = std::min(dur, float(i) * dur / float(n - 1));
        sampler(i == n - 1 ? double(dur) - 1e-4 : double(t), i, R, root);
        for (int j = 0; j < 24; ++j) {
            glm::vec3 e = matToEulerDeg(R[j]);
            if (i) {   // the branch next to the previous sample: no 360 degree jump and no flip between equal orientations
                glm::vec3 f(e.x + 180.0f, 180.0f - e.y, e.z + 180.0f);
                for (int a = 0; a < 3; ++a) { e[a] -= 360.0f * std::round((e[a] - last[j][a]) / 360.0f); f[a] -= 360.0f * std::round((f[a] - last[j][a]) / 360.0f); }
                const glm::vec3 de = glm::abs(e - last[j]), df = glm::abs(f - last[j]);
                if (df.x + df.y + df.z < de.x + de.y + de.z) e = f;
            }
            last[j] = e;
            for (int a = 0; a < 3; ++a) tr[size_t(j * 3 + a)].keys.push_back({t, e[a], KeyInterp::Linear});
        }
        for (int a = 0; a < 3; ++a) tr[size_t(72 + a)].keys.push_back({t, root[a], KeyInterp::Linear});
    }
    for (size_t k = 0; k < tr.size(); ++k) {
        reduceKeys(tr[k], k < 72 ? 0.6f : 0.003f);
        // every joint keeps a track: at a cross-fade the motion must be able to bring it back to rest
        c.tracks.push_back(std::move(tr[k]));
    }
    c.length = dur;
}

int clipOfItem(Timeline& tl, const BodySystem* body, const MotionItem& it) {
    const std::string src = (it.face ? "expression:" : "motion:") + it.name;
    for (size_t i = 0; i < tl.clips.size(); ++i) if (tl.clips[i].source == src) return int(i);
    NlaClip c;
    c.name = it.name;
    c.source = src;
    if (it.face) {
        ExpressionParams rest, e;
        for (size_t i = 0; i < kExprStyleLibrary.size(); ++i) if (it.name == kExprStyleLibrary[i].label) applyExprStyle(int(i), e);
        const auto a = buildCharacterChannels(&rest, nullptr), b = buildCharacterChannels(&e, nullptr);
        c.length = it.duration;
        for (size_t i = 0; i < a.size(); ++i) {
            const float v = b[i].get();
            if (std::abs(v - a[i].get()) < 1e-4f) continue;
            TimelineTrack tr;
            tr.id = a[i].id;
            tr.keys = {{0.0f, 0.0f, KeyInterp::EaseInOut}, {0.35f, v, KeyInterp::Linear}, {c.length - 0.45f, v, KeyInterp::EaseInOut}, {c.length, 0.0f, KeyInterp::Linear}};
            c.tracks.push_back(std::move(tr));
        }
        if (c.tracks.empty()) return -1;
    } else {
        const MotionPlayer& mp = body->motion;
        const int ci = mp.findClipIndex(it.name);
        if (ci < 0) return -1;
        bake(c, it.duration, 30.0f, [&](double t, int, glm::mat3* R, glm::vec3& root) { mp.sampleClipAt(ci, t, R, root); });
    }
    tl.clips.push_back(std::move(c));
    return int(tl.clips.size()) - 1;
}
}  // namespace

void reduceKeys(TimelineTrack& tr, float tol) {
    const auto& k = tr.keys;
    if (k.size() < 3) return;
    std::vector<char> keep(k.size(), 0);
    keep.front() = keep.back() = 1;
    std::vector<std::pair<size_t, size_t>> todo{{0, k.size() - 1}};
    while (!todo.empty()) {
        const auto [a, b] = todo.back();
        todo.pop_back();
        float worst = tol;
        size_t at = 0;
        for (size_t i = a + 1; i < b; ++i) {
            const float u = (k[i].t - k[a].t) / std::max(1e-6f, k[b].t - k[a].t);
            const float d = std::abs(k[i].v - (k[a].v + (k[b].v - k[a].v) * u));
            if (d > worst) { worst = d; at = i; }
        }
        if (!at) continue;
        keep[at] = 1;
        todo.push_back({a, at});
        todo.push_back({at, b});
    }
    std::vector<TimelineKey> out;
    for (size_t i = 0; i < k.size(); ++i) if (keep[i]) out.push_back(k[i]);
    if (out.size() == 2 && std::abs(out[0].v - out[1].v) < tol) out.pop_back();
    tr.keys = std::move(out);
}

std::vector<MotionItem> motionLibrary(const BodySystem* body) {
    std::vector<MotionItem> out;
    if (body) for (const MotionClip& c : body->motion.clips()) out.push_back({c.name, motionCategory(c.name), c.duration, false});
    static const char* const kOrder[] = {"Move", "Dance", "Gesture", "Exercise"};
    auto rank = [&](const std::string& c) { for (int i = 0; i < 4; ++i) if (c == kOrder[i]) return i; return 4; };
    std::stable_sort(out.begin(), out.end(), [&](const MotionItem& a, const MotionItem& b) { return rank(a.category) < rank(b.category); });
    for (const auto& e : kExprStyleLibrary) out.push_back({e.label, kExprStyleCategories[size_t(e.category)], 2.0f, true});
    return out;
}

bool readVideoTake(const std::string& takeJson, VideoTake& out, std::string& err) {
    namespace fs = std::filesystem;
    std::ifstream f{cc::platform::fromUtf8(takeJson)};
    if (!f) { err = "cannot open " + takeJson; return false; }
    const nlohmann::json j = nlohmann::json::parse(f, nullptr, false);
    if (!j.is_object() || !j.value("ok", false) || !j.contains("bin")) { err = takeJson + " is not a finished take"; return false; }
    const fs::path dir = cc::platform::fromUtf8(takeJson).parent_path();
    out = VideoTake{};
    out.name = j.value("name", cc::platform::toUtf8(dir.filename()));
    out.dir = cc::platform::toUtf8(dir);
    out.video = j.value("video", std::string());
    out.bin = cc::platform::toUtf8(dir / cc::platform::fromUtf8(j.value("bin", std::string())));
    out.rootBin = cc::platform::toUtf8(dir / cc::platform::fromUtf8(j.value("root_bin", std::string())));
    out.fps = j.value("fps", 30.0f);
    out.frames = j.value("frames", 0);
    out.duration = j.value("duration", 0.0f);
    out.trackedRatio = j.value("tracked_ratio", 0.0f);
    if (j.contains("preview") && j["preview"].is_object()) {
        out.previewFps = j["preview"].value("fps", 15.0f);
        out.previewCount = j["preview"].value("count", 0);
    }
    if (out.fps <= 0.0f || out.frames < 4) { err = takeJson + ": no frames"; return false; }
    return true;
}

std::vector<VideoTake> listVideoTakes(const std::string& takesDir) {
    namespace fs = std::filesystem;
    std::vector<std::pair<fs::file_time_type, VideoTake>> found;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(cc::platform::fromUtf8(takesDir), ec)) {
        const fs::path tj = e.path() / "take.json";
        VideoTake t;
        std::string err;
        if (e.is_directory(ec) && fs::exists(tj, ec) && readVideoTake(cc::platform::toUtf8(tj), t, err)) found.push_back({fs::last_write_time(tj, ec), t});
    }
    std::sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    std::vector<VideoTake> out;
    for (auto& f : found) out.push_back(std::move(f.second));
    return out;
}

std::string videoTakeMotion(const std::string& takeName) { return "Video: " + takeName; }

bool loadVideoTake(BodySystem& body, const VideoTake& take, std::string& err) {
    return body.motion.loadMocapWithRoot(take.bin, take.rootBin, videoTakeMotion(take.name), take.fps, err);
}

std::string videoTakeFrame(const VideoTake& take, float seconds) {
    if (take.previewCount <= 0) return {};
    const int k = std::clamp(int(std::lround(seconds * take.previewFps)), 0, take.previewCount - 1);
    char f[32];
    std::snprintf(f, sizeof(f), "f_%05d.jpg", k);
    return cc::platform::toUtf8(cc::platform::fromUtf8(take.dir) / "frames" / f);
}

int addLibraryStrip(Timeline& tl, const BodySystem* body, const std::string& name, float start, int layer, float fade, float seconds) {
    const auto lib = motionLibrary(body);
    const std::string want = lower(name);
    const MotionItem* it = nullptr;
    for (const auto& m : lib) if (!it && lower(m.name) == want) it = &m;
    for (const auto& m : lib) if (!it && want.size() > 2 && lower(m.name).find(want) != std::string::npos) it = &m;
    if (!it) return -1;
    const bool first = tl.strips.empty() && !tl.hasKeys();
    const int clip = clipOfItem(tl, body, *it);
    if (clip < 0) return -1;
    NlaStrip s;
    s.clip = clip;
    s.name = it->name;
    const float len = tl.clips[size_t(clip)].length;
    if (!it->face) s.repeats = std::clamp(int(std::ceil((seconds > 0.0f ? seconds : 3.0f) / std::max(0.1f, len) - 0.05f)), 1, 100);
    if (seconds > 0.0f && it->face) s.speed = std::clamp(len / seconds, 0.05f, 20.0f);
    else if (seconds > 0.0f && len > seconds) s.clipOut = seconds;
    const float dur = s.cycle(tl.clips) * float(s.repeats);
    start = std::max(0.0f, tl.snap(start));
    if (layer < 0) {   // body motions share the lowest body layer, expressions the lowest face layer
        for (layer = 0;; ++layer) {
            bool other = false;
            for (const auto& o : tl.strips) other |= o.layer == layer && tl.faceClip(o.clip) != it->face;
            if (!other) break;
        }
    }
    fade = std::min(fade, 0.4f * dur);
    for (bool moved = true; moved;) {   // behind whatever already plays there, overlapping it by the fade
        moved = false;
        for (const auto& o : tl.strips) {
            const float oe = o.end(tl.clips), f = std::min(fade, 0.4f * (oe - o.start));
            if (o.layer != layer || start >= oe - f - 1e-3f || start + dur <= o.start + f + 1e-3f) continue;
            start = tl.snap(oe - f);
            if (start < oe - f) start += 1.0f / std::max(1.0f, tl.fps);
            moved = true;
        }
    }
    s.start = start;
    s.layer = layer;
    tl.strips.push_back(s);
    const float e = tl.strips.back().end(tl.clips);
    tl.duration = first ? std::max(1.0f, e) : std::max(tl.duration, e);
    if (tl.rangeEnd >= 0.0f && tl.rangeEnd < e) tl.rangeEnd = -1.0f;
    return int(tl.strips.size()) - 1;
}

bool liveMotionActive(const BodySystem* body) {
    return body && ((body->useMotionGraph && body->motionGraph.loaded()) || body->motion.active());
}

int liveToTimeline(Timeline& tl, BodySystem& body, float seconds, float start) {
    int si = -1;
    if (body.useMotionGraph && body.motionGraph.loaded()) {
        MotionGraphPlayer sim = body.motionGraph;
        sim.playing = true;
        NlaClip c;
        c.name = "Motion graph " + std::to_string(tl.clips.size() + 1);
        int prev = -1;
        const float dur = std::clamp(seconds > 0.0f ? seconds : 8.0f, 0.5f, 120.0f);
        const double dt = double(dur) / std::max(1.0, std::round(double(dur) * 30.0));
        bake(c, dur, 30.0f, [&](double, int i, glm::mat3* R, glm::vec3& root) {
            if (i != prev && i > 0) sim.update(dt);
            prev = i;
            sim.sample(R, root);
        });
        const bool first = tl.strips.empty() && !tl.hasKeys();
        tl.clips.push_back(std::move(c));
        si = tl.addStrip(int(tl.clips.size()) - 1, start, tl.freeLayer(start, start + dur, 1e-3f, false));
        if (first && si >= 0) tl.duration = tl.strips[size_t(si)].end(tl.clips);
    } else if (body.motion.active()) {
        si = addLibraryStrip(tl, &body, body.motion.clips()[size_t(body.motion.clip)].name, start, -1, 0.35f, seconds);
    }
    if (si < 0) return -1;
    body.useMotionGraph = false;
    body.motion.setClip(-1);
    body.motion.playing = false;
    body.markPoseDirty();
    return si;
}

StickPose stickOfMotion(const BodySystem& body, const std::string& name, double t) {
    glm::mat3 R[24];
    glm::vec3 root(0.0f);
    const int ci = body.motion.findClipIndex(name);
    if (ci < 0 || !body.motion.sampleClipAt(ci, t, R, root)) return {};
    return stick(R, glm::vec3(0.0f, root.y, 0.0f));
}

StickPose stickOfClip(const NlaClip& clip, float t) {
    glm::vec3 e[24] = {}, root(0.0f);
    bool any = false;
    for (const auto& tr : clip.tracks) {
        int j = 0;
        char ax = 'x';
        if (tr.keys.empty()) continue;
        if (std::sscanf(tr.id.c_str(), "body.j%d.%c", &j, &ax) == 2 && j >= 0 && j < 24 && ax >= 'x' && ax <= 'z') { e[j][ax - 'x'] = tr.evaluate(t); any = true; }
        else if (tr.id == "body.root.y") root.y = tr.evaluate(t);
    }
    if (!any) return {};
    glm::mat3 R[24];
    for (int j = 0; j < 24; ++j) R[j] = eulerDegToMat(e[j]);
    return stick(R, root);
}

}  // namespace fb
