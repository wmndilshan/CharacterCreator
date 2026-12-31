#include "MotionLibrary.hpp"

#include "BodySystem.hpp"
#include "StudioPresets.hpp"
#include "cc/app/PipelineRunner.hpp"
#include "cc/platform/Platform.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <future>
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

namespace {
std::vector<float> readFloats(const std::string& path) {
    std::ifstream f(cc::platform::fromUtf8(path), std::ios::binary | std::ios::ate);
    if (!f) return {};
    std::vector<float> v(size_t(f.tellg()) / sizeof(float));
    f.seekg(0);
    f.read(reinterpret_cast<char*>(v.data()), std::streamsize(v.size() * sizeof(float)));
    return v;
}
}  // namespace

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
    out.solver = j.value("solver", std::string("v1"));
    out.bin = cc::platform::toUtf8(dir / cc::platform::fromUtf8(j.value("bin", std::string())));
    out.rootBin = cc::platform::toUtf8(dir / cc::platform::fromUtf8(j.value("root_bin", std::string())));
    out.fps = j.value("fps", 30.0f);
    out.frames = j.value("frames", 0);
    out.duration = j.value("duration", 0.0f);
    out.trackedRatio = j.value("tracked_ratio", 0.0f);
    out.trackS = j.value("track_s", 0.0f);
    out.tracker = j.value("tracker", std::string());
    std::error_code ec;
    out.hasLandmarks = fs::exists(dir / "landmarks.npz", ec);
    if (j.contains("preview") && j["preview"].is_object()) {
        out.previewFps = j["preview"].value("fps", 15.0f);
        out.previewCount = j["preview"].value("count", 0);
    }
    if (j.contains("quality") && j["quality"].is_object()) {
        const auto& q = j["quality"];
        out.reprojPx = q.value("reproj_px", -1.0f);
        out.skateCmS = q.value("skate_cm_s", -1.0f);
        out.cameraTiltDeg = q.value("camera_tilt_deg", 0.0f);
        out.gravityFrom = q.value("gravity_from", std::string());
        out.solveS = q.value("solve_s", 0.0f);
        out.srcHeightM = q.value("body_height_m", 0.0f);
        out.srcLegFrac = q.value("leg_frac", 0.0f);
    }
    if (j.contains("edits") && j["edits"].is_array())
        for (const auto& e : j["edits"]) {
            if (!e.is_object()) continue;
            VideoTake::Edit ed{e.value("type", std::string()), e.value(e.contains("region") ? "region" : "side", std::string()), e.value("start", 0.0f), e.value("end", 0.0f)};
            if (!ed.type.empty()) out.edits.push_back(std::move(ed));
        }
    if (j.contains("contacts") && j["contacts"].is_object())
        for (int s = 0; s < 2; ++s)
            if (const char* k = s ? "right" : "left"; j["contacts"].contains(k) && j["contacts"][k].is_array())
                for (const auto& iv : j["contacts"][k])
                    if (iv.is_array() && iv.size() == 2 && iv[0].is_number() && iv[1].is_number()) out.contacts[s].push_back({iv[0].get<float>(), iv[1].get<float>()});
    if (j.contains("frame_fit")) out.frameFitPx = readFloats(cc::platform::toUtf8(dir / cc::platform::fromUtf8(j.value("frame_fit", std::string()))));
    if (j.contains("settings") && j["settings"].is_object()) {
        out.smooth = j["settings"].value("smooth", 1.0f);
        out.lock = j["settings"].value("lock", 1.0f);
    }
    if (j.contains("correct") && j["correct"].is_object()) {
        const auto& c = j["correct"];
        out.tiltDeg = std::clamp(c.value("tilt_deg", 0.0f), -45.0f, 45.0f);
        out.rollDeg = std::clamp(c.value("roll_deg", 0.0f), -45.0f, 45.0f);
        out.travel = std::clamp(c.value("travel", 1.0f), 0.0f, 3.0f);
        out.inPlace = c.value("in_place", false);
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

bool loadVideoTake(BodySystem& body, const VideoTake& t, std::string& err) {
    const std::vector<float> raw = readFloats(t.bin), rr = readFloats(t.rootBin);
    if (raw.empty() || raw.size() % 72) { err = t.bin + ": not a pose file"; return false; }
    const size_t n = raw.size() / 72;
    std::vector<glm::mat3> frames(n * kBodyJoints);
    glm::vec2 heading(0.0f);
    for (size_t fr = 0; fr < n; ++fr)
        for (int j = 0; j < kBodyJoints; ++j) {
            const float* a = &raw[fr * 72 + size_t(j) * 3];
            frames[fr * kBodyJoints + size_t(j)] = axisAngleToMat(glm::vec3(a[0], a[1], a[2]));
        }
    for (size_t fr = 0; fr < n; ++fr) { const glm::vec3 fw = frames[fr * kBodyJoints] * glm::vec3(0, 0, 1); heading += glm::vec2(fw.x, fw.z); }
    // facing +Z on average; then the corrections, about the character's own axes (tilt: + leans forward)
    const glm::mat3 fix = rotY(-glm::degrees(std::atan2(heading.x, heading.y)));
    const glm::mat3 pre = rotX(t.tiltDeg) * rotZ(t.rollDeg) * fix;
    for (size_t fr = 0; fr < n; ++fr) frames[fr * kBodyJoints] = pre * frames[fr * kBodyJoints];
    std::vector<glm::vec3> roots;
    if (rr.size() == n * 3) {
        // travel follows the character's size: a shorter character covers less ground with the same steps
        const float h = body.bodyHeightM();
        float s = t.srcHeightM > 0.5f && h > 0.5f ? h / t.srcHeightM : 1.0f;
        // steps are leg-driven: a long-legged character covers more ground than its height alone says
        if (t.srcLegFrac > 0.2f) {
            const auto len = [&](int a, int b) { return glm::length(body.jointWorld(a) - body.jointWorld(b)); };
            const float leg = len(1, 4) + len(4, 7), spine = len(0, 3) + len(3, 6) + len(6, 9) + len(9, 12) + len(12, 15);
            if (leg > 1e-4f) s *= std::clamp(leg / (leg + spine) / t.srcLegFrac, 0.7f, 1.4f);
        }
        s = std::clamp(s, 0.4f, 2.5f);
        const float ts = t.inPlace ? 0.0f : t.travel * s;
        roots.resize(n);
        for (size_t fr = 0; fr < n; ++fr) {
            const glm::vec3 r = fix * glm::vec3(rr[fr * 3], 0.0f, rr[fr * 3 + 2]);
            roots[fr] = glm::vec3(r.x * ts, rr[fr * 3 + 1] * s, r.z * ts);
        }
    }
    if (body.motion.addOrReplaceMocapClip(videoTakeMotion(t.name), std::move(frames), std::move(roots), t.fps) < 0) { err = "no frames in " + t.bin; return false; }
    return true;
}

bool saveVideoTakeCorrection(const VideoTake& t, std::string& err) {
    const auto path = cc::platform::fromUtf8(t.dir) / "take.json";
    nlohmann::json j;
    {
        std::ifstream f(path);
        j = nlohmann::json::parse(f, nullptr, false);
    }
    if (!j.is_object()) { err = "cannot read " + cc::platform::toUtf8(path); return false; }
    j["correct"] = {{"tilt_deg", t.tiltDeg}, {"roll_deg", t.rollDeg}, {"travel", t.travel}, {"in_place", t.inPlace}};
    auto& ed = j["edits"] = nlohmann::json::array();
    for (const auto& e : t.edits) {
        nlohmann::json o{{"type", e.type}, {"start", e.start}, {"end", e.end}};
        if (e.type == "ignore") o["region"] = e.part;
        else if (e.type == "plant" || e.type == "free") o["side"] = e.part;
        ed.push_back(std::move(o));
    }
    const auto tmp = path.parent_path() / "take.json.tmp";
    {
        std::ofstream o(tmp);
        o << j.dump(1);
        if (!o) { err = "cannot write " + cc::platform::toUtf8(tmp); return false; }
    }
    std::error_code ec;
    std::filesystem::rename(tmp, path, ec);
    if (ec) { err = ec.message(); return false; }
    return true;
}

bool deleteVideoTake(const VideoTake& t, std::string& err) {
    namespace fs = std::filesystem;
    const fs::path dir = cc::platform::fromUtf8(t.dir);
    std::error_code ec;
    // only a take folder under artifacts/motion/takes: never a path a take.json could point elsewhere
    if (dir.parent_path() != cc::app::artifactsDir("motion/takes") || !fs::exists(dir / "take.json", ec)) { err = "not a take folder: " + t.dir; return false; }
    fs::remove_all(dir, ec);
    if (ec) { err = ec.message(); return false; }
    return true;
}

std::string videoTakeSafeName(const std::string& s) {
    std::string o;
    for (char c : s) {
        const bool ok = std::isalnum((unsigned char)c) || c == '_' || c == '-';
        if (ok) o += c;
        else if (o.empty() || o.back() != '_') o += '_';
    }
    while (!o.empty() && o.front() == '_') o.erase(0, 1);
    while (!o.empty() && o.back() == '_') o.pop_back();
    if (o.size() > 48) o.resize(48);
    return o.empty() ? "take" : o;
}

namespace {
struct JobState {
    VideoJob st;
    std::future<int> fut;
    std::filesystem::path progress;
    std::chrono::steady_clock::time_point t0;
    bool consumed = true;
    std::atomic<bool> cancel{false};
    ~JobState() { cancel = true; }   // quitting the editor kills a running job instead of waiting for it (fut waits after this)
};
JobState& jobState() { static JobState j; return j; }

// the script's own reason, from the last {"ok": false, "error": ...} line it printed into the log
std::string scriptError(const std::string& fallback) {
    std::ifstream f(cc::app::artifactsDir("logs") / "video_to_clip.log", std::ios::binary | std::ios::ate);
    if (!f) return fallback;
    const std::streamoff n = std::min<std::streamoff>(f.tellg(), 16384);
    f.seekg(-n, std::ios::end);
    std::string tail(size_t(n), '\0');
    f.read(tail.data(), n);
    const size_t at = tail.rfind("{\"ok\": false");
    if (at == std::string::npos) return fallback;
    const nlohmann::json j = nlohmann::json::parse(tail.substr(at, tail.find('\n', at) - at), nullptr, false);
    return j.is_object() && j.contains("error") ? j["error"].get<std::string>() : fallback;
}

bool launchJob(std::vector<std::string> args, const std::string& name, bool resolve, bool add, std::string& err) {
    JobState& J = jobState();
    if (J.st.running) { err = "a video is being processed (" + J.st.name + ")"; return false; }
    const auto dir = cc::app::artifactsDir("motion/takes");
    J.st = VideoJob{J.st.id + 1, true, false, resolve, add, false, name, "starting", "", "", 0.0f, 0.0};
    J.progress = dir / name / "progress.json";
    std::error_code ec;
    std::filesystem::remove(J.progress, ec);   // a stale "done" from the last run must not be read
    J.t0 = std::chrono::steady_clock::now();
    J.consumed = false;
    J.cancel = false;
    args.insert(args.end(), {"--out-dir", cc::platform::toUtf8(dir), "--name", name});
    J.fut = std::async(std::launch::async, [args, &J]() { return cc::app::runPipelineScript("video_to_clip.py", args, "video_to_clip.log", nullptr, &J.cancel); });
    return true;
}
}  // namespace

bool startVideoTrackJob(const std::string& video, const std::string& name, float start, float end, bool addAtPlayhead, std::string& err) {
    const auto vp = cc::platform::fromUtf8(video);
    std::error_code ec;
    if (!std::filesystem::is_regular_file(vp, ec)) { err = "no video at " + video; return false; }
    return launchJob({video, "--start", std::to_string(start), "--end", std::to_string(end)},
                     videoTakeSafeName(name.empty() ? cc::platform::toUtf8(vp.stem()) : name), false, addAtPlayhead, err);
}

bool startVideoResolveJob(const VideoTake& t, float smooth, float lock, std::string& err) {
    if (!t.hasLandmarks) { err = "this take has no saved landmarks: track the video again"; return false; }
    return launchJob({"--resolve", "--smooth", std::to_string(std::clamp(smooth, 0.1f, 10.0f)), "--lock", std::to_string(std::clamp(lock, 0.0f, 5.0f))},
                     t.name, true, false, err);
}

const VideoJob& pollVideoJob() {
    JobState& J = jobState();
    if (!J.st.running) return J.st;
    J.st.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - J.t0).count();
    {
        std::ifstream f(J.progress);
        const nlohmann::json p = f ? nlohmann::json::parse(f, nullptr, false) : nlohmann::json();
        if (p.is_object()) { J.st.stage = p.value("stage", J.st.stage); J.st.progress = p.value("progress", J.st.progress); }
    }
    if (J.fut.valid() && J.fut.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready) {
        const int rc = J.fut.get();
        const auto tj = J.progress.parent_path() / "take.json";
        std::error_code ec;
        J.st.running = false;
        J.st.finished = true;
        J.st.ok = rc == 0 && std::filesystem::exists(tj, ec);
        J.st.takeJson = J.st.ok ? cc::platform::toUtf8(tj) : std::string();
        J.st.stage = J.st.ok ? "done" : rc == cc::platform::kCancelled ? "cancelled" : "failed";
        if (!J.st.ok) J.st.error = rc == cc::platform::kCancelled ? "cancelled"
                                 : rc == -1 ? "could not start Python (see artifacts/logs/video_to_clip.log)"
                                            : scriptError("video tracking failed (artifacts/logs/video_to_clip.log)");
    }
    return J.st;
}

bool cancelVideoJob() {
    JobState& J = jobState();
    if (!J.st.running) return false;
    J.cancel = true;
    return true;
}

bool finishVideoJob(BodySystem& body, Timeline* tl, VideoTake& out, std::string& err) {
    JobState& J = jobState();
    pollVideoJob();
    if (!J.st.finished || J.consumed) return false;
    J.consumed = true;
    if (!J.st.ok) { err = J.st.error; return false; }
    if (!readVideoTake(J.st.takeJson, out, err) || !loadVideoTake(body, out, err)) { J.st.ok = false; J.st.error = err; return false; }
    if (tl) rebakeVideoTake(*tl, body, out.name);
    return true;
}

int rebakeVideoTake(Timeline& tl, const BodySystem& body, const std::string& takeName) {
    const std::string motion = videoTakeMotion(takeName);
    const MotionPlayer& mp = body.motion;
    const int ci = mp.findClipIndex(motion);
    if (ci < 0) return 0;
    int n = 0;
    for (auto& c : tl.clips)
        if (c.source == "motion:" + motion) {   // strips already on the timeline play the new version
            c.tracks.clear();
            bake(c, mp.clips()[size_t(ci)].duration, 30.0f, [&](double t, int, glm::mat3* R, glm::vec3& root) { mp.sampleClipAt(ci, t, R, root); });
            ++n;
        }
    return n;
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
