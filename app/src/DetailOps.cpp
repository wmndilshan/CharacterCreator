#include "DetailOps.hpp"
#include "FeatureFields.hpp"

#include "LivePose.hpp"
#include "cc/platform/ProjectPaths.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <memory>

namespace fb {
namespace {

using json = nlohmann::json;
struct OpError { std::string code, msg; };
[[noreturn]] void fail(const std::string& code, const std::string& msg) { throw OpError{code, msg}; }

std::string lower(std::string s) { for (char& c : s) c = char(std::tolower((unsigned char)c)); return s; }
std::string num(float x) { char b[32]; std::snprintf(b, sizeof b, "%g", double(x)); return b; }

float ranged(const json& x, float lo, float hi, const std::string& what) {
    if (!x.is_number() || !std::isfinite(x.get<double>())) fail("INVALID_ARGUMENTS", what + " must be a number");
    const float v = x.get<float>();
    if (v < lo - 1e-4f || v > hi + 1e-4f) fail("OUT_OF_RANGE", what + " lies in [" + num(lo) + ", " + num(hi) + "]");
    return std::clamp(v, lo, hi);
}
bool flag(const json& a, const char* k, bool d) {
    if (!a.contains(k)) return d;
    if (!a[k].is_boolean()) fail("INVALID_ARGUMENTS", std::string(k) + " is true or false");
    return a[k].get<bool>();
}
std::string text(const json& a, const char* k, const std::string& d = "") {
    if (!a.contains(k)) return d;
    if (!a[k].is_string()) fail("INVALID_ARGUMENTS", std::string(k) + " is a text");
    return a[k].get<std::string>();
}
const json& object(const json& a, const char* k) {
    static const json none = json::object();
    if (!a.contains(k)) return none;
    if (!a[k].is_object()) fail("INVALID_ARGUMENTS", std::string(k) + " is an object {id: value}");
    return a[k];
}
glm::vec3 colour(const json& x, const std::string& what) {
    if (!x.is_array() || x.size() != 3) fail("INVALID_ARGUMENTS", what + " is [r, g, b], 0 to 1");
    glm::vec3 c;
    for (int k = 0; k < 3; ++k) c[k] = ranged(x[size_t(k)], 0.0f, 1.0f, what);
    return c;
}
// values {id: number} checked against a table, all of them before anything changes
template <class S, class T> void values(const T& table, const json& v, S& to) {
    for (const auto& [k, x] : v.items()) {
        bool found = false;
        for (const auto& f : table) if (k == f.id) { to.*(f.ptr) = ranged(x, f.lo, f.hi, k); found = true; }
        if (!found) {
            std::string ids;
            for (const auto& f : table) ids += (ids.empty() ? "" : ", ") + std::string(f.id);
            fail("UNKNOWN_FIELD", "'" + k + "' is not one of: " + ids);
        }
    }
}
template <class S, class T> json listed(const T& table, const S& s) {
    json j = json::object();
    for (const auto& f : table) j[f.id] = s.*(f.ptr);
    return j;
}
template <class T> json ranges(const T& table) {
    json j = json::array();
    for (const auto& f : table) j.push_back({{"id", f.id}, {"label", f.label}, {"range", {f.lo, f.hi}}});
    return j;
}

// ------------------------------------------------------------------ saved hand and foot poses
std::filesystem::path poseFile() { return cc::platform::projectRoot() / "cache" / "limb_poses.json"; }
json poseToJson(const LimbPose& p) {
    json j = json::array();
    for (const auto& d : p) j.push_back({d.curl, d.spread, d.bend[0], d.bend[1], d.bend[2]});
    return j;
}
struct SavedPoses { bool loaded = false; std::vector<std::string> name[2]; std::vector<LimbPose> pose[2]; };
SavedPoses& saved() {
    static SavedPoses s;
    if (s.loaded) return s;
    s.loaded = true;
    std::ifstream f(poseFile());
    const json j = f ? json::parse(f, nullptr, false) : json();
    for (int k = 0; k < 2; ++k) {
        const char* key = k ? "foot" : "hand";
        if (!j.is_object() || !j.contains(key) || !j[key].is_object()) continue;
        for (const auto& [n, p] : j[key].items()) {
            LimbPose q{};
            if (!p.is_array() || p.size() != kDigits) continue;
            bool good = true;
            for (size_t d = 0; d < kDigits; ++d) {
                if (!p[d].is_array() || p[d].size() != 5) { good = false; break; }
                float v[5];
                for (size_t i = 0; i < 5; ++i) v[i] = p[d][i].is_number() ? p[d][i].get<float>() : 0.0f;
                q[d].curl = std::clamp(v[0], -0.25f, 1.0f); q[d].spread = std::clamp(v[1], -15.0f, 25.0f);
                for (size_t i = 0; i < 3; ++i) q[d].bend[i] = std::clamp(v[2 + i], -60.0f, 90.0f);
            }
            if (good) { s.name[k].push_back(n); s.pose[k].push_back(q); }
        }
    }
    return s;
}
bool writeSaved() {
    const SavedPoses& s = saved();
    json j = {{"hand", json::object()}, {"foot", json::object()}};
    for (int k = 0; k < 2; ++k) for (size_t i = 0; i < s.name[k].size(); ++i) j[k ? "foot" : "hand"][s.name[k][i]] = poseToJson(s.pose[k][i]);
    std::error_code ec;
    std::filesystem::create_directories(poseFile().parent_path(), ec);
    std::ofstream f(poseFile());
    f << j.dump(1);
    return bool(f);
}
std::string cleanName(const std::string& n) {
    std::string o;
    for (char c : n) if (std::isalnum((unsigned char)c) || c == ' ' || c == '_' || c == '-') o += c;
    while (!o.empty() && o.front() == ' ') o.erase(o.begin());
    while (!o.empty() && o.back() == ' ') o.pop_back();
    return o.substr(0, 40);
}

// ------------------------------------------------------------------ hands and feet
void sides(const json& a, bool side[2]) {
    const std::string s = text(a, "side", "both");
    if (s != "left" && s != "right" && s != "both") fail("INVALID_ARGUMENTS", "side is left, right or both");
    side[0] = s != "right"; side[1] = s != "left";
}
template <class Shape, class Table>
void limbOp(BodySystem& b, const json& a, bool foot, std::array<Shape, 2>& shape, std::array<LimbPose, 2>& pose, const Table& table, json& out) {
    bool side[2];
    sides(a, side);
    std::array<Shape, 2> ns = shape;
    std::array<LimbPose, 2> np = pose;
    const std::string reset = text(a, "reset");
    if (!reset.empty() && reset != "shape" && reset != "pose" && reset != "all") fail("INVALID_ARGUMENTS", "reset is shape, pose or all");
    const std::string from = text(a, "copy_from");
    if (!from.empty() && from != "left" && from != "right") fail("INVALID_ARGUMENTS", "copy_from is left or right");
    const std::string pn = lower(text(a, "pose"));
    const LimbPose* preset = nullptr;
    const auto all = limbPoses(foot);
    if (!pn.empty()) {
        for (const auto& p : all) if (pn == lower(p.id)) preset = &p.pose;
        if (!preset) {
            std::string ids;
            for (const auto& p : all) ids += (ids.empty() ? "" : ", ") + std::string(p.id);
            fail("UNKNOWN_POSE", "poses: " + ids);
        }
    }
    const float amount = a.contains("amount") ? ranged(a["amount"], 0.0f, 1.0f, "amount") : 1.0f;
    if (!from.empty()) { const int f = from == "left" ? 0 : 1; ns[size_t(1 - f)] = ns[size_t(f)]; np[size_t(1 - f)] = np[size_t(f)]; }
    for (size_t i = 0; i < 2; ++i) {
        if (!side[i]) continue;
        if (reset == "shape" || reset == "all") ns[i] = Shape{};
        if (reset == "pose" || reset == "all") np[i] = LimbPose{};
        if (preset) setLimbPose(np[i], *preset, amount);
        values(table, object(a, "shape"), ns[i]);
        const json& dig = object(a, foot ? "toes" : "fingers");
        for (const auto& [k, v] : dig.items()) {
            std::vector<int> which;
            for (int d = 0; d < kDigits; ++d) if (k == "all" || k == digitName(foot, d)) which.push_back(d);
            if (which.empty()) fail("UNKNOWN_DIGIT", foot ? "toes: big, second, third, fourth, little, all" : "fingers: thumb, index, middle, ring, little, all");
            if (!v.is_object()) fail("INVALID_ARGUMENTS", k + " is {curl, spread, bend: [knuckle, middle, end]}");
            for (const auto& [f, x] : v.items()) {
                for (int d : which) {
                    DigitPose& p = np[i][size_t(d)];
                    if (f == "curl") p.curl = ranged(x, -0.25f, 1.0f, k + ".curl");
                    else if (f == "spread") p.spread = ranged(x, -15.0f, 25.0f, k + ".spread");
                    else if (f == "bend") {
                        if (!x.is_array() || x.size() != 3) fail("INVALID_ARGUMENTS", "bend is [knuckle, middle, end] in degrees");
                        for (size_t q = 0; q < 3; ++q) p.bend[q] = ranged(x[q], -60.0f, 90.0f, k + ".bend");
                    } else fail("UNKNOWN_FIELD", "'" + f + "' is not one of: curl, spread, bend");
                }
            }
        }
    }
    const std::string save = text(a, "save_pose");
    if (!save.empty()) {
        const std::string n = cleanName(save);
        if (n.empty()) fail("INVALID_ARGUMENTS", "save_pose needs a name");
        SavedPoses& s = saved();
        const size_t k = foot ? 1 : 0, i = side[0] ? 0 : 1;
        const auto it = std::find(s.name[k].begin(), s.name[k].end(), n);
        if (it != s.name[k].end()) s.pose[k][size_t(it - s.name[k].begin())] = np[i];
        else { s.name[k].push_back(n); s.pose[k].push_back(np[i]); }
        if (!writeSaved()) fail("SAVE_FAILED", "could not write " + poseFile().string());
        out["saved"] = n;
    }
    const std::string del = text(a, "delete_pose");
    if (!del.empty()) {
        SavedPoses& s = saved();
        const size_t k = foot ? 1 : 0;
        const auto it = std::find(s.name[k].begin(), s.name[k].end(), del);
        if (it == s.name[k].end()) fail("UNKNOWN_POSE", "no saved pose '" + del + "'");
        s.pose[k].erase(s.pose[k].begin() + (it - s.name[k].begin()));
        s.name[k].erase(it);
        writeSaved();
    }
    shape = ns; pose = np;
    b.markShapeDirty();
    for (size_t i = 0; i < 2; ++i) if (side[i]) out[i ? "right" : "left"] = {{"shape", listed(table, shape[i])}, {"pose", poseToJson(pose[i])}};
}

json fabricJson(const FabricValues& v) {
    json j;
    for (const auto& f : fabricFields()) j[f.id] = v.*(f.ptr);
    j["weave"] = weaveNames()[size_t(std::clamp(int(v.weave + 0.5f), 0, int(weaveNames().size()) - 1))];
    j["print"] = printNames()[size_t(std::clamp(int(v.pattern + 0.5f), 0, int(printNames().size()) - 1))];
    j["color"] = {v.color.r, v.color.g, v.color.b};
    j["print_color"] = {v.patternColor.r, v.patternColor.g, v.patternColor.b};
    return j;
}

json markerJson(const MeshEditor& me, int i) {
    const auto& m = me.markers[size_t(i)];
    const glm::vec3 o = me.markerOffsetMm(i);
    return {{"id", m.id}, {"name", m.name}, {"offset_mm", {o.x, o.y, o.z}}, {"pinned", m.pinned}, {"vertex", m.v}};
}

}  // namespace

const std::vector<std::string>& detailOpNames() {
    static const std::vector<std::string> n = {"face.eye_motion", "face.lashes", "face.smile", "face.teeth", "face.makeup", "face.markers", "body.hand", "body.foot", "body.nails",
                                               "body.limb_focus", "fabric.set", "fabric.state", "view.ruler", "detail.state"};
    return n;
}
bool detailHandles(const std::string& op) { const auto& n = detailOpNames(); return std::find(n.begin(), n.end(), op) != n.end(); }

const std::vector<std::string>& savedLimbPoses(bool foot) { return saved().name[foot ? 1 : 0]; }
std::vector<LimbPosePreset> limbPoses(bool foot) {
    std::vector<LimbPosePreset> p = foot ? footPoses() : handPoses();
    const SavedPoses& s = saved();
    const size_t k = foot ? 1 : 0;
    for (size_t i = 0; i < s.name[k].size(); ++i) p.push_back({s.name[k][i].c_str(), s.name[k][i].c_str(), s.pose[k][i]});
    return p;
}
void setLimbPose(LimbPose& to, const LimbPose& pose, float w) {
    for (size_t d = 0; d < kDigits; ++d) {
        to[d].curl += (pose[d].curl - to[d].curl) * w;
        to[d].spread += (pose[d].spread - to[d].spread) * w;
        for (size_t i = 0; i < 3; ++i) to[d].bend[i] += (pose[d].bend[i] - to[d].bend[i]) * w;
    }
}

void focusLimb(CharacterCreatorContext& ctx, int limb) {
    if (!ctx.body || !ctx.body->ready() || !ctx.camera) return;
    ctx.body->enabled = true;
    const glm::vec3 c = ctx.body->limbFocusWorld(limb), n = ctx.body->limbNormalWorld(limb);
    // from the back of the hand / over the toes, but never from inside the body or below the floor
    glm::vec3 d = limb < 2 ? n + glm::vec3(limb == 0 ? 0.35f : -0.35f, 0.15f, 0.45f) : glm::vec3(limb == 2 ? 0.35f : -0.35f, 0.85f, 1.0f);
    if (glm::length(d) < 1e-3f) d = glm::vec3(0, 0, 1);
    d = glm::normalize(d);
    ctx.camera->setOrbitExact(glm::degrees(std::atan2(d.x, d.z)), std::clamp(glm::degrees(std::asin(std::clamp(d.y, -1.0f, 1.0f))), -20.0f, 70.0f), limb < 2 ? 0.52f : 0.62f, c, 28.0f);
    if (ctx.activePhotoView) ctx.activePhotoView->clear();
}

float standingHeightM(const CharacterCreatorContext& ctx) {
    if (!ctx.body || !ctx.body->ready()) return 0.0f;
    if (!ctx.meshData || ctx.meshData->currentPositions.empty()) return ctx.body->bodyHeightM();
    const glm::vec4 r(ctx.headModel[0][1], ctx.headModel[1][1], ctx.headModel[2][1], ctx.headModel[3][1]);
    float top = -1e9f;
    for (const glm::vec3& p : ctx.meshData->currentPositions) top = std::max(top, glm::dot(r, glm::vec4(p, 1.0f)));
    return top - ctx.body->floorY();
}

json limbMeasures(const BodySystem& body, int limb) {
    const HandFootRig& r = body.limbRig();
    json j = json::object();
    if (!r.ready()) return j;
    const bool foot = limb >= 2;
    json len = json::object();
    for (int d = 0; d < kDigits; ++d) {
        float l = 0.0f;
        for (int k = 0; k < 3; ++k) l += glm::length(r.joint(limb, d, k + 1) - r.joint(limb, d, k));
        len[digitName(foot, d)] = l * 100.0f;
    }
    j[foot ? "toe_length_cm" : "finger_length_cm"] = len;
    j[foot ? "ankle_to_toe_cm" : "wrist_to_tip_cm"] = glm::length(r.joint(limb, foot ? 0 : 2, 3) - r.root(limb)) * 100.0f;
    j["knuckle_width_cm"] = glm::length(r.joint(limb, 4, 0) - r.joint(limb, foot ? 0 : 1, 0)) * 100.0f;
    return j;
}

json detailCatalog() {
    json c;
    c["ops"] = detailOpNames();
    c["eye_motion"] = {"off", "idle", "pointer"};
    c["lash_styles"] = json::array();
    for (const auto& s : lashStyles()) c["lash_styles"].push_back(s.id);
    c["lash_fields"] = ranges(kLashFields);
    c["smile_fields"] = ranges(kSmileFields);
    c["mouth_previews"] = {"none", "inspect", "smile", "laugh"};
    c["tooth_presets"] = json::array();
    for (const auto& p : toothPresets()) c["tooth_presets"].push_back(p.id);
    c["tooth_fields"] = json::object();
    for (const auto& f : featureFields()) if (std::string(f.group) == "teeth") c["tooth_fields"][std::string(f.name).substr(6)] = {{"min", f.lo}, {"max", f.hi}, {"unit", f.unit}, {"label", f.label}};
    c["tooth_material"] = {{"whiteness", {0.6, 1.5}}, {"gloss", {0.3, 2.0}}, {"gum_tone", {0.5, 1.5}}, {"plaque", {0.0, 1.0}}};
    for (int k = 0; k < int(MakeupPart::Count); ++k) for (const auto& st : makeupStyles(MakeupPart(k))) c["makeup_styles"][makeupPartId(MakeupPart(k))].push_back(st.id);
    c["makeup_fields"] = ranges(makeupFields());
    for (const auto& m : makeupColours()) c["makeup_colors"].push_back(m.id);
    for (const auto& m : foundationPalette()) c["foundation_palette"].push_back({m.r, m.g, m.b});
    c["hand_fields"] = ranges(handFields());
    c["foot_fields"] = ranges(footFields());
    c["nail_fields"] = ranges(kNailFields);
    c["nail_shapes"] = json::array();
    for (int i = 0; i < int(NailShape::Count); ++i) c["nail_shapes"].push_back(nailShapeId(i));
    for (int k = 0; k < 2; ++k) for (const auto& p : limbPoses(k == 1)) c[k ? "foot_poses" : "hand_poses"].push_back(p.id);
    c["fingers"] = {"thumb", "index", "middle", "ring", "little"};
    c["toes"] = json::array();
    for (int d = 0; d < kDigits; ++d) c["toes"].push_back(digitName(true, d));
    c["fabric_fields"] = ranges(fabricFields());
    c["fabric_presets"] = json::array();
    for (const auto& p : fabricPresets()) c["fabric_presets"].push_back(p.id);
    c["weaves"] = weaveNames();
    c["prints"] = printNames();
    return c;
}

json detailState(const CharacterCreatorContext& ctx, const CharacterCreatorUIState& ui) {
    json s;
    static const char* kMotion[] = {"off", "idle", "pointer"};
    static const char* kPrev[] = {"none", "inspect", "smile", "laugh"};
    s["eye_motion"] = {{"mode", kMotion[std::clamp(ui.eyeMotion, 0, 2)]}, {"blinks", ui.eyeBlinks}};
    if (ctx.lash) {
        s["lashes"] = {{"style", lashStyles()[size_t(ctx.lash->style)].id}, {"enabled", ctx.lash->enabled}, {"available", ctx.lashReady}, {"values", listed(kLashFields, *ctx.lash)},
                       {"dye_color", {ctx.lash->dyeColor.r, ctx.lash->dyeColor.g, ctx.lash->dyeColor.b}}};
    }
    if (ctx.smile) s["smile"] = {{"values", listed(kSmileFields, *ctx.smile)}, {"preview", kPrev[std::clamp(ui.mouthPreview, 0, 3)]}};
    if (ctx.expr && ctx.nose && ctx.lipDental) {
        json v = json::object();
        for (const auto& f : featureFields()) if (std::string(f.group) == "teeth") v[std::string(f.name).substr(6)] = *featurePtr(ctx.expr->sculpt, *ctx.nose, f.name);
        const LipDentalParams& d = *ctx.lipDental;
        s["teeth"] = {{"values", v}, {"whiteness", d.teethWhiteness}, {"gloss", d.teethGloss}, {"gum_tone", d.gumPinkness}, {"colors", oralToJson(d)}, {"preview", kPrev[std::clamp(ui.mouthPreview, 0, 3)]}};
    }
    if (ctx.makeup) s["makeup"] = makeupToJson(*ctx.makeup);
    s["ruler"] = ui.showRuler;
    if (ctx.body && ctx.body->ready()) {
        const HandFootState& l = ctx.body->limbs;
        for (size_t i = 0; i < 2; ++i) {
            const char* k = i ? "right" : "left";
            s["hands"][k] = {{"shape", listed(handFields(), l.hand[i])}, {"pose", poseToJson(l.fingers[i])}, {"measures", limbMeasures(*ctx.body, int(i))}};
            s["feet"][k] = {{"shape", listed(footFields(), l.foot[i])}, {"pose", poseToJson(l.toes[i])}, {"measures", limbMeasures(*ctx.body, int(i) + 2)}};
        }
        for (const auto& [k, n] : {std::pair<const char*, const NailStyle*>{"fingernails", &l.fingernails}, {"toenails", &l.toenails}})
            s[k] = {{"enabled", n->enabled}, {"shape", nailShapeId(n->shape)}, {"values", listed(kNailFields, *n)}, {"color", {n->color.r, n->color.g, n->color.b}}};
        s["body_height_cm"] = standingHeightM(ctx) * 100.0f;
    }
    return s;
}

DetailOpResult detailApply(CharacterCreatorContext& ctx, CharacterCreatorActions& act, CharacterCreatorUIState& ui, const std::string& op, const json& a) {
    DetailOpResult R;
    json& out = R.data;
    try {
        if (!a.is_object()) fail("INVALID_ARGUMENTS", "args is an object");
        auto needBody = [&]() -> BodySystem& { if (!ctx.body || !ctx.body->ready()) fail("UNAVAILABLE", "the body is not loaded"); return *ctx.body; };
        if (op == "detail.state") {
            out = detailState(ctx, ui);
            R.read = true;
        } else if (op == "face.eye_motion") {
            const std::string m = text(a, "mode", ui.eyeMotion == 1 ? "idle" : ui.eyeMotion == 2 ? "pointer" : "off");
            const int i = m == "off" ? 0 : m == "idle" ? 1 : m == "pointer" ? 2 : -1;
            if (i < 0) fail("INVALID_ARGUMENTS", "mode is off, idle or pointer");
            ui.eyeBlinks = flag(a, "blinks", ui.eyeBlinks);
            ui.eyeMotion = i;
            if (i) ui.lookAtViewer = false;
            out = {{"mode", m}, {"blinks", ui.eyeBlinks}};
            R.read = true;
        } else if (op == "face.lashes") {
            if (!ctx.lash) fail("UNAVAILABLE", "no eyelashes");
            FBLashParams p = *ctx.lash;
            const std::string st = text(a, "style");
            if (!st.empty()) {
                const int i = lashStyleIndex(st);
                if (i < 0) { std::string ids; for (const auto& s : lashStyles()) ids += (ids.empty() ? "" : ", ") + std::string(s.id); fail("UNKNOWN_STYLE", "styles: " + ids); }
                applyLashStyle(i, p);
                p.enabled = true;
            }
            values(kLashFields, object(a, "values"), p);
            if (a.contains("dye_color")) { p.dyeColor = colour(a["dye_color"], "dye_color"); if (!object(a, "values").contains("dye") && p.dye < 0.05f) p.dye = 1.0f; }
            p.enabled = flag(a, "enabled", p.enabled);
            *ctx.lash = p;
            ctx.dirtyGeometry = true;
            out = detailState(ctx, ui)["lashes"];
        } else if (op == "face.smile") {
            if (!ctx.smile || !ctx.expr) fail("UNAVAILABLE", "no head");
            SmileStyle s = flag(a, "reset", false) ? SmileStyle{} : *ctx.smile;
            values(kSmileFields, object(a, "values"), s);
            const std::string p = text(a, "preview"), apply = text(a, "apply");
            const int pi = p.empty() ? ui.mouthPreview : p == "none" ? 0 : p == "inspect" ? 1 : p == "smile" ? 2 : p == "laugh" ? 3 : -1;
            if (pi < 0) fail("INVALID_ARGUMENTS", "preview is none, inspect, smile or laugh");
            if (!apply.empty() && apply != "smile" && apply != "laugh") fail("INVALID_ARGUMENTS", "apply is smile or laugh");
            const float amount = a.contains("amount") ? ranged(a["amount"], 0.0f, 1.2f, "amount") : 1.0f;
            if (a.contains("inspect_jaw_deg")) ui.inspectJawDeg = ranged(a["inspect_jaw_deg"], 4.0f, 24.0f, "inspect_jaw_deg");
            *ctx.smile = s;
            ui.mouthPreview = pi;
            if (!apply.empty()) {      // from a look to a pose that is saved, keyed and exported
                addSmile(*ctx.expr, s, amount, apply == "laugh");
                ui.mouthPreview = 0;
                ctx.dirtyGeometry = true;
            }
            R.read = !a.contains("values") && !a.contains("reset") && apply.empty();
            out = detailState(ctx, ui)["smile"];
        } else if (op == "face.teeth") {
            if (!ctx.expr || !ctx.nose || !ctx.lipDental) fail("UNAVAILABLE", "no head");
            HeadSculptParams sc = ctx.expr->sculpt;
            LipDentalParams d = *ctx.lipDental;
            if (flag(a, "reset", false)) {
                for (const auto& f : featureFields()) if (std::string(f.group) == "teeth") *featurePtr(sc, *ctx.nose, f.name) = 0.0f;
                const LipDentalParams def;
                d.teethWhiteness = def.teethWhiteness; d.teethGloss = def.teethGloss; d.gumPinkness = def.gumPinkness;
                d.teethColor = def.teethColor; d.gumColor = def.gumColor; d.plaqueColor = def.plaqueColor; d.plaque = def.plaque;
            }
            const std::string preset = text(a, "preset");
            if (!preset.empty()) {
                bool found = false;
                for (const auto& p : toothPresets()) if (preset == p.id) { applyToothPreset(p, sc); found = true; }
                if (!found) fail("UNKNOWN_PRESET", "tooth presets: natural, front_pair, spaced, pointed, uneven, rounded, worn");
            }
            for (const auto& [k, x] : object(a, "values").items()) {
                const std::string n = k.rfind("teeth.", 0) == 0 ? k : "teeth." + k;
                const FeatureField* f = featureField(n.c_str());
                if (!f || std::string(f->group) != "teeth") fail("UNKNOWN_FIELD", "unknown tooth value: " + k);
                *featurePtr(sc, *ctx.nose, f->name) = ranged(x, f->lo, f->hi, k);
            }
            if (a.contains("whiteness")) d.teethWhiteness = ranged(a["whiteness"], 0.6f, 1.5f, "whiteness");
            if (a.contains("gloss")) d.teethGloss = ranged(a["gloss"], 0.3f, 2.0f, "gloss");
            if (a.contains("gum_tone")) d.gumPinkness = ranged(a["gum_tone"], 0.5f, 1.5f, "gum_tone");
            if (a.contains("plaque")) d.plaque = ranged(a["plaque"], 0.0f, 1.0f, "plaque");
            if (a.contains("teeth_color")) d.teethColor = colour(a["teeth_color"], "teeth_color");
            if (a.contains("gum_color")) d.gumColor = colour(a["gum_color"], "gum_color");
            if (a.contains("plaque_color")) d.plaqueColor = colour(a["plaque_color"], "plaque_color");
            const std::string pv = text(a, "preview");
            const int pi = pv.empty() ? ui.mouthPreview : pv == "none" ? 0 : pv == "inspect" ? 1 : pv == "smile" ? 2 : pv == "laugh" ? 3 : -1;
            if (pi < 0) fail("INVALID_ARGUMENTS", "preview is none, inspect, smile or laugh");
            ctx.expr->sculpt = sc; *ctx.lipDental = d; ui.mouthPreview = pi;
            ctx.dirtyGeometry = true;
            R.read = a.empty() || (a.size() == 1 && a.contains("preview"));
            out = detailState(ctx, ui)["teeth"];
        } else if (op == "face.makeup") {
            if (!ctx.makeup) fail("UNAVAILABLE", "no head");
            MakeupParams m = *ctx.makeup;
            const std::string look = text(a, "look");
            if (look == "default") m = defaultMakeup();
            else if (look == "none") m.foundation = m.eyes = m.blush = m.lips = 0;       // colours and values stay for the next time
            else if (!look.empty()) fail("INVALID_ARGUMENTS", "look is default or none");
            if (flag(a, "reset", false)) m = MakeupParams{};
            for (int k = 0; k < int(MakeupPart::Count); ++k) {
                const auto part = MakeupPart(k);
                const std::string id = text(a, makeupPartId(part));
                if (id.empty()) continue;
                const int i = makeupStyleIndex(part, id);
                if (i < 0) { std::string ids; for (const auto& st : makeupStyles(part)) ids += (ids.empty() ? "" : ", ") + std::string(st.id); fail("UNKNOWN_STYLE", std::string(makeupPartId(part)) + " styles: " + ids); }
                makeupStyle(m, part) = i;
            }
            values(makeupFields(), object(a, "values"), m);
            for (const auto& [k, x] : object(a, "colors").items()) {
                bool found = false;
                for (const auto& f : makeupColours()) if (k == f.id) { m.*(f.ptr) = colour(x, k); found = true; if (f.ptr == &MakeupParams::foundationColor) m.foundationMatch = 0; }
                if (!found) fail("UNKNOWN_FIELD", "'" + k + "' is not a makeup colour: foundation_color, eye_primary, eye_secondary, blush_color, lip_color");
            }
            m.foundationMatch = flag(a, "foundation_match", m.foundationMatch != 0) ? 1 : 0;
            R.read = m == *ctx.makeup;
            *ctx.makeup = m;
            out = makeupToJson(m);
        } else if (op == "face.markers") {
            if (!ctx.meshEditor || !ctx.meshEditor->ready() || !ctx.meshData || !ctx.expr) fail("UNAVAILABLE", "the head mesh is not ready");
            MeshEditor& me = *ctx.meshEditor;
            const std::string what = text(a, "action", "list");
            auto pick = [&]() {
                const std::string id = text(a, "marker");
                const int i = me.markerIndex(id);
                if (i < 0) fail("UNKNOWN_MARKER", "no marker '" + id + "' (action list names them)");
                return i;
            };
            auto vec = [&](const char* k) {
                if (!a[k].is_array() || a[k].size() != 3) fail("INVALID_ARGUMENTS", std::string(k) + " is [x, y, z] in mm: x to the character's left, y up, z out of the face");
                glm::vec3 v;
                for (int c = 0; c < 3; ++c) v[c] = ranged(a[k][size_t(c)], -30.0f, 30.0f, k);
                return v;
            };
            MeshEditor::MarkerMove o;
            o.reachMm = a.contains("reach_mm") ? ranged(a["reach_mm"], 4.0f, 80.0f, "reach_mm") : ui.markerReachMm;
            o.smoothing = a.contains("smoothing") ? ranged(a["smoothing"], 0.0f, 1.0f, "smoothing") : ui.markerSmooth;
            o.stabilise = flag(a, "stabilise", ui.markerHold);
            o.symmetry = flag(a, "symmetric", ui.markerSymmetry);
            me.loadLayer(ctx.expr->sculpt);
            if (what == "list") {
                R.read = true;
            } else if (what == "move") {
                const int i = pick();
                if (a.contains("offset_mm") == a.contains("by_mm")) fail("INVALID_ARGUMENTS", "move needs offset_mm (from the original face) or by_mm (from where it is now)");
                const glm::vec3 to = a.contains("offset_mm") ? vec("offset_mm") : me.markerOffsetMm(i) + vec("by_mm");
                if (me.markers[size_t(i)].pinned) fail("PINNED", "this marker is pinned: unpin it first");
                out["vertices"] = me.moveMarker(ctx.meshData->currentPositions, i, to, o);
                out["marker"] = markerJson(me, i);
            } else if (what == "restore") {
                const int i = pick();
                out["vertices"] = me.moveMarker(ctx.meshData->currentPositions, i, glm::vec3(0.0f), o);
                out["marker"] = markerJson(me, i);
            } else if (what == "restore_all") {
                for (glm::vec3& d : me.layer) d = glm::vec3(0.0f);
            } else if (what == "pin" || what == "unpin") {
                me.markers[size_t(pick())].pinned = what == "pin";
                R.read = true;
            } else if (what == "add") {
                if (!a.contains("vertex") || !a["vertex"].is_number_integer()) fail("INVALID_ARGUMENTS", "add needs vertex (face.mesh.pick finds one) and may take a name");
                const int i = me.addMarker(a["vertex"].get<int>(), text(a, "name"));
                if (i < 0) fail("OUT_OF_RANGE", "no such vertex");
                out["marker"] = markerJson(me, i);
                R.read = true;
            } else if (what == "remove") {
                me.markers.erase(me.markers.begin() + pick());
                ui.marker = -1;
                R.read = true;
            } else fail("INVALID_ARGUMENTS", "action is list, move, restore, restore_all, pin, unpin, add or remove");
            if (!R.read) { me.storeLayer(ctx.expr->sculpt); ctx.dirtyGeometry = true; }
            if (what == "list") { out["markers"] = json::array(); for (size_t i = 0; i < me.markers.size(); ++i) out["markers"].push_back(markerJson(me, int(i))); }
        } else if (op == "body.hand" || op == "body.foot") {
            BodySystem& b = needBody();
            if (op == "body.hand") limbOp(b, a, false, b.limbs.hand, b.limbs.fingers, handFields(), out);
            else limbOp(b, a, true, b.limbs.foot, b.limbs.toes, footFields(), out);
            if (op == "body.foot" && b.shod()) out["hidden_by_shoes"] = true;
            if (act.bodyChanged) act.bodyChanged();
        } else if (op == "body.nails") {
            BodySystem& b = needBody();
            const std::string w = text(a, "which", "fingers");
            if (w != "fingers" && w != "toes" && w != "both") fail("INVALID_ARGUMENTS", "which is fingers, toes or both");
            const std::string sh = lower(text(a, "shape"));
            int si = -1;
            for (int i = 0; i < int(NailShape::Count); ++i) if (sh == nailShapeId(i)) si = i;
            if (!sh.empty() && si < 0) { std::string ids; for (int i = 0; i < int(NailShape::Count); ++i) ids += (i ? ", " : "") + std::string(nailShapeId(i)); fail("UNKNOWN_SHAPE", "shapes: " + ids); }
            HandFootState n = b.limbs;
            for (NailStyle* s : {&n.fingernails, &n.toenails}) {
                if ((s == &n.fingernails && w == "toes") || (s == &n.toenails && w == "fingers")) continue;
                if (flag(a, "reset", false)) *s = s == &n.fingernails ? HandFootState{}.fingernails : HandFootState{}.toenails;
                if (si >= 0) s->shape = si;
                values(kNailFields, object(a, "values"), *s);
                if (a.contains("color")) { s->color = colour(a["color"], "color"); if (!object(a, "values").contains("polish") && s->polish < 0.05f) s->polish = 1.0f; }
                s->enabled = flag(a, "enabled", s->enabled);
            }
            b.limbs = n;
            b.markShapeDirty();
            const json st = detailState(ctx, ui);
            out = {{"fingernails", st["fingernails"]}, {"toenails", st["toenails"]}};
            if (act.bodyChanged) act.bodyChanged();
        } else if (op == "body.limb_focus") {
            needBody();
            const std::string p = text(a, "part");
            static const char* kPart[] = {"left_hand", "right_hand", "left_foot", "right_foot"};
            int i = -1;
            for (int k = 0; k < 4; ++k) if (p == kPart[k]) i = k;
            if (i < 0) fail("INVALID_ARGUMENTS", "part is left_hand, right_hand, left_foot or right_foot");
            focusLimb(ctx, i);
            R.read = true;
        } else if (op == "fabric.set" || op == "fabric.state") {
            BodySystem& b = needBody();
            const std::string gn = lower(text(a, "garment"));
            BodyGarment* g = nullptr;
            json names = json::array();
            for (auto& x : b.garments()) {
                if (!x.visible) continue;
                names.push_back(x.name);
                if (!gn.empty() && lower(x.name) == gn) g = &x;
            }
            if (gn.empty() && names.size() == 1) for (auto& x : b.garments()) if (x.visible) g = &x;
            if (op == "fabric.state") {
                R.read = true;
                out["garments"] = json::array();
                for (auto& x : b.garments()) {
                    if (!x.visible || (g && &x != g)) continue;
                    json jr = json::object(), regions = json::array();
                    for (const auto& r : BodySystem::fabricRegionNames(x)) regions.push_back(r.empty() ? "whole" : r);
                    if (const auto it = b.fabric.find(BodySystem::fabricKey(x)); it != b.fabric.end())
                        for (const auto& [r, s] : it->second) jr[r.empty() ? "whole" : r] = fabricJson(b.fabricOf(x, r));
                    out["garments"].push_back({{"name", x.name}, {"regions", regions}, {"whole", fabricJson(b.fabricOf(x, ""))}, {"changed_regions", jr}});
                }
                return R;
            }
            if (!g) fail("UNKNOWN_GARMENT", "garment is one of the worn ones: " + names.dump());
            std::string region = text(a, "region");
            if (region == "whole") region.clear();
            const auto regions = BodySystem::fabricRegionNames(*g);
            if (std::find(regions.begin(), regions.end(), region) == regions.end()) { std::string ids; for (const auto& r : regions) ids += (ids.empty() ? "" : ", ") + (r.empty() ? std::string("whole") : r); fail("UNKNOWN_REGION", "regions: " + ids); }
            const std::string key = BodySystem::fabricKey(*g);
            FabricRegions all = b.fabric.count(key) ? b.fabric[key] : FabricRegions{};
            if (flag(a, "reset_all", false)) all.clear();
            FabricSet s = flag(a, "reset", false) ? FabricSet{} : all[region];
            const std::string pr = lower(text(a, "preset"));
            if (!pr.empty()) {
                const FabricPreset* p = nullptr;
                for (const auto& x : fabricPresets()) if (pr == x.id) p = &x;
                if (!p) { std::string ids; for (const auto& x : fabricPresets()) ids += (ids.empty() ? "" : ", ") + std::string(x.id); fail("UNKNOWN_PRESET", "presets: " + ids); }
                for (const auto& [k, x] : p->v) s[k] = x;
            }
            for (const auto& [k, x] : object(a, "values").items()) {
                const FabricField* f = nullptr;
                for (const auto& q : fabricFields()) if (k == q.id) f = &q;
                if (!f) { std::string ids; for (const auto& q : fabricFields()) ids += (ids.empty() ? "" : ", ") + std::string(q.id); fail("UNKNOWN_FIELD", "'" + k + "' is not one of: " + ids); }
                s[k] = ranged(x, f->lo, f->hi, k);
            }
            auto named = [&](const char* arg, const char* to, const std::vector<const char*>& ids) {
                const std::string n = lower(text(a, arg));
                if (n.empty()) return;
                for (size_t i = 0; i < ids.size(); ++i) if (n == ids[i]) { s[to] = float(i); return; }
                std::string l; for (const char* i : ids) l += (l.empty() ? "" : ", ") + std::string(i);
                fail("INVALID_ARGUMENTS", std::string(arg) + " is one of: " + l);
            };
            named("weave", "weave", weaveNames());
            named("print", "pattern", printNames());
            for (const auto& [arg, to] : {std::pair<const char*, const char*>{"color", "color"}, {"print_color", "pattern_color"}}) {
                if (!a.contains(arg)) continue;
                const glm::vec3 c = colour(a[arg], arg);
                for (int k = 0; k < 3; ++k) s[std::string(to) + (k == 0 ? ".r" : k == 1 ? ".g" : ".b")] = c[k];
            }
            if (s.empty()) all.erase(region); else all[region] = s;
            if (all.empty()) b.fabric.erase(key); else b.fabric[key] = all;
            out = {{"garment", g->name}, {"region", region.empty() ? "whole" : region}, {"now", fabricJson(b.fabricOf(*g, region))}};
            if (act.bodyChanged) act.bodyChanged();
        } else if (op == "view.ruler") {
            ui.showRuler = flag(a, "on", !ui.showRuler);
            out["on"] = ui.showRuler;
            if (ctx.body && ctx.body->ready()) out["height_cm"] = standingHeightM(ctx) * 100.0f;
            R.read = true;
        } else fail("UNKNOWN_OP", "unknown op '" + op + "'");
    } catch (const OpError& e) {
        R.ok = false; R.code = e.code; R.message = e.msg;
    } catch (const std::exception& e) {
        R.ok = false; R.code = "INVALID_ARGUMENTS"; R.message = e.what();
    }
    return R;
}

}  // namespace fb
