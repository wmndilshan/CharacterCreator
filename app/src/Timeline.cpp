#include "Timeline.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

namespace fb {

const char* channelUnit(const std::string& id) {
    if (id.rfind("body.root", 0) == 0) return "m";
    if (id.rfind("body.j", 0) == 0 || id == "face.jaw" || id.rfind("gaze.", 0) == 0 || id.rfind("head.", 0) == 0) return "deg";
    return "";
}

namespace {
// Euler degrees <-> quaternion, BodyMotion convention R = Rx * Ry * Rz (eulerDegToMat / matToEulerDeg)
glm::quat eulerXYZToQuat(const float e[3]) {
    return glm::angleAxis(glm::radians(e[0]), glm::vec3(1, 0, 0)) * glm::angleAxis(glm::radians(e[1]), glm::vec3(0, 1, 0)) *
           glm::angleAxis(glm::radians(e[2]), glm::vec3(0, 0, 1));
}
void quatToEulerXYZ(const glm::quat& q, const float hint[3], float out[3]) {
    const glm::mat3 m = glm::mat3_cast(q);   // column-major: m[c][r]
    // R = Rx Ry Rz: R[0][2] (row 0, col 2) = sin(y)
    const float sy = std::clamp(m[2][0], -1.0f, 1.0f);
    float y = std::asin(sy), x, z;
    if (std::abs(sy) < 0.9999f) {
        x = std::atan2(-m[2][1], m[2][2]);
        z = std::atan2(-m[1][0], m[0][0]);
    } else {   // gimbal: fix x, solve z
        x = 0.0f;
        z = std::atan2(m[0][1], m[1][1]);
    }
    float e[3] = {glm::degrees(x), glm::degrees(y), glm::degrees(z)};
    // keep the branch nearest the keyed (hint) angles: +-360 unwrap per axis, then the alternative (x+180, 180-y, z+180)
    auto unwrap = [](float a, float h) { while (a - h > 180.0f) a -= 360.0f; while (a - h < -180.0f) a += 360.0f; return a; };
    float A[3], B[3] = {e[0] + 180.0f, 180.0f - e[1], e[2] + 180.0f};
    for (int k = 0; k < 3; ++k) { A[k] = unwrap(e[k], hint[k]); B[k] = unwrap(B[k], hint[k]); }
    float da = 0, db = 0;
    for (int k = 0; k < 3; ++k) { da += std::abs(A[k] - hint[k]); db += std::abs(B[k] - hint[k]); }
    for (int k = 0; k < 3; ++k) out[k] = (da <= db) ? A[k] : B[k];
}
}  // namespace

bool Timeline::evaluateJointQuat(int joint, float t, float outDeg[3]) const {
    if (!quatJoints) return false;
    char id[3][32];
    const TimelineTrack* tr[3];
    for (int a = 0; a < 3; ++a) {
        std::snprintf(id[a], sizeof(id[a]), "body.j%d.%c", joint, "xyz"[a]);
        tr[a] = find(id[a]);
        if (!tr[a] || tr[a]->muted || tr[a]->keys.size() < 2) return false;
    }
    const size_t n = tr[0]->keys.size();
    if (tr[1]->keys.size() != n || tr[2]->keys.size() != n) return false;
    for (size_t k = 0; k < n; ++k)
        if (std::abs(tr[1]->keys[k].t - tr[0]->keys[k].t) > 1e-4f || std::abs(tr[2]->keys[k].t - tr[0]->keys[k].t) > 1e-4f) return false;
    const auto& K = tr[0]->keys;
    size_t s = 0;
    if (t <= K.front().t) s = 0;
    else if (t >= K.back().t) s = n - 2;
    else while (s + 1 < n && K[s + 1].t <= t) ++s;
    s = std::min(s, n - 2);
    float e0[3], e1[3];
    for (int a = 0; a < 3; ++a) { e0[a] = tr[a]->keys[s].v; e1[a] = tr[a]->keys[s + 1].v; }
    if (t <= K.front().t || t >= K.back().t) {   // outside the keys: hold the end key (as the curves do)
        for (int a = 0; a < 3; ++a) outDeg[a] = (t <= K.front().t) ? e0[a] : e1[a];
        return true;
    }
    // segment progress from the dominant axis curve (its interpolation, easing and handles shape the timing)
    int dom = 0;
    for (int a = 1; a < 3; ++a) if (std::abs(e1[a] - e0[a]) > std::abs(e1[dom] - e0[dom])) dom = a;
    float u;
    const float dv = e1[dom] - e0[dom];
    if (std::abs(dv) < 1e-3f) {   // all axes static: linear in time (or step)
        u = (K[s].interp == KeyInterp::Step) ? 0.0f : (t - K[s].t) / std::max(1e-6f, K[s + 1].t - K[s].t);
    } else {
        u = (tr[dom]->evaluate(t) - e0[dom]) / dv;
    }
    u = std::clamp(u, -0.5f, 1.5f);   // Bezier overshoot extrapolates along the same arc
    glm::quat q0 = eulerXYZToQuat(e0), q1 = eulerXYZToQuat(e1);
    if (glm::dot(q0, q1) < 0.0f) q1 = -q1;   // shortest arc
    glm::quat q;
    if (u >= 0.0f && u <= 1.0f) q = glm::slerp(q0, q1, u);
    else {   // overshoot: continue along the same rotation axis (axis-angle of q0^-1 q1 scaled by u)
        const glm::quat dq = glm::inverse(q0) * q1;
        const float ang = glm::angle(dq);
        q = ang > 1e-6f ? glm::normalize(q0 * glm::angleAxis(ang * u, glm::axis(dq))) : q0;
    }
    float hint[3];
    for (int a = 0; a < 3; ++a) hint[a] = e0[a] + (e1[a] - e0[a]) * std::clamp(u, 0.0f, 1.0f);
    quatToEulerXYZ(q, hint, outDeg);
    return true;
}

const char* keyInterpName(KeyInterp k) {
    static const char* n[kKeyInterpCount] = {"Linear", "Smooth", "Constant", "Bezier", "Ease In", "Ease Out", "Ease In-Out"};
    const int i = int(k);
    return (i >= 0 && i < kKeyInterpCount) ? n[i] : "?";
}

// auto-clamped Bezier handles (Blender's default): Catmull-Rom slope, flattened at the ends and at local extrema
// so curves never overshoot between keys; handle length one third of the neighbouring segment.
void TimelineTrack::handlesOf(size_t i, float& lt, float& lv, float& rt, float& rv) const {
    const TimelineKey& k = keys[i];
    if (k.handleMode != 0) { lt = k.lt; lv = k.lv; rt = k.rt; rv = k.rv; return; }
    const float dl = i > 0 ? k.t - keys[i - 1].t : 0.0f;
    const float dr = i + 1 < keys.size() ? keys[i + 1].t - k.t : 0.0f;
    float m = 0.0f;
    if (i > 0 && i + 1 < keys.size()) {
        const float a = keys[i - 1].v, b = keys[i + 1].v;
        const bool extremum = (k.v - a) * (b - k.v) <= 0.0f;
        if (!extremum) m = (b - a) / std::max(1e-6f, keys[i + 1].t - keys[i - 1].t);
    }
    lt = -dl / 3.0f; lv = lt * m;
    rt = dr / 3.0f; rv = rt * m;
}

void TimelineTrack::autoHandles() {
    for (size_t i = 0; i < keys.size(); ++i)
        if (keys[i].handleMode == 0) handlesOf(i, keys[i].lt, keys[i].lv, keys[i].rt, keys[i].rv);
}

float TimelineTrack::evaluate(float t) const {
    if (keys.empty()) return 0.0f;
    if (t <= keys.front().t) return keys.front().v;
    if (t >= keys.back().t) return keys.back().v;
    const size_t i = size_t(std::upper_bound(keys.begin(), keys.end(), t, [](float x, const TimelineKey& k) { return x < k.t; }) - keys.begin()) - 1;
    const TimelineKey& a = keys[i];
    const TimelineKey& b = keys[i + 1];
    const float span = std::max(1e-6f, b.t - a.t);
    const float u = (t - a.t) / span;
    switch (a.interp) {
        case KeyInterp::Step: return a.v;
        case KeyInterp::Linear: return a.v + (b.v - a.v) * u;
        case KeyInterp::EaseIn: return a.v + (b.v - a.v) * (u * u);
        case KeyInterp::EaseOut: return a.v + (b.v - a.v) * (1.0f - (1.0f - u) * (1.0f - u));
        case KeyInterp::EaseInOut: return a.v + (b.v - a.v) * (u * u * (3.0f - 2.0f * u));
        case KeyInterp::Bezier: {
            float alt, alv, art, arv, blt, blv, brt, brv;
            handlesOf(i, alt, alv, art, arv);
            handlesOf(i + 1, blt, blv, brt, brv);
            // control points; handle times clamped inside the segment so x(s) stays monotonic
            const float x0 = a.t, x1 = a.t + std::clamp(art, 0.0f, span), x2 = b.t + std::clamp(blt, -span, 0.0f), x3 = b.t;
            const float y0 = a.v, y1 = a.v + arv, y2 = b.v + blv, y3 = b.v;
            auto bz = [](float p0, float p1, float p2, float p3, float s) {
                const float r = 1.0f - s;
                return r * r * r * p0 + 3.0f * r * r * s * p1 + 3.0f * r * s * s * p2 + s * s * s * p3;
            };
            float lo = 0.0f, hi = 1.0f, s = u;
            for (int it = 0; it < 32; ++it) {   // x(s) = t by bisection (robust; 32 halvings ~ 1e-10 of the segment)
                s = 0.5f * (lo + hi);
                if (bz(x0, x1, x2, x3, s) < t) lo = s; else hi = s;
            }
            return bz(y0, y1, y2, y3, s);
        }
        case KeyInterp::Smooth:
        default: {
            // Catmull-Rom tangents (finite differences over neighbouring keys), one-sided at the ends
            const float m0 = (i > 0) ? (b.v - keys[i - 1].v) / std::max(1e-6f, b.t - keys[i - 1].t) * span : (b.v - a.v);
            const float m1 = (i + 2 < keys.size()) ? (keys[i + 2].v - a.v) / std::max(1e-6f, keys[i + 2].t - a.t) * span : (b.v - a.v);
            const float u2 = u * u, u3 = u2 * u;
            return (2 * u3 - 3 * u2 + 1) * a.v + (u3 - 2 * u2 + u) * m0 + (-2 * u3 + 3 * u2) * b.v + (u3 - u2) * m1;
        }
    }
}

int TimelineTrack::keyAt(float t, float eps) const {
    for (size_t i = 0; i < keys.size(); ++i) if (std::abs(keys[i].t - t) <= eps) return int(i);
    return -1;
}

void TimelineTrack::setKey(float t, float v, KeyInterp interp, float eps) {
    const int k = keyAt(t, eps);
    if (k >= 0) { keys[size_t(k)].v = v; keys[size_t(k)].interp = interp; return; }
    keys.push_back({t, v, interp});
    sortKeys();
}

bool TimelineTrack::removeKeyAt(float t, float eps) {
    const int k = keyAt(t, eps);
    if (k < 0) return false;
    keys.erase(keys.begin() + k);
    return true;
}

void TimelineTrack::sortKeys() {
    std::stable_sort(keys.begin(), keys.end(), [](const TimelineKey& a, const TimelineKey& b) { return a.t < b.t; });
}

TimelineTrack* Timeline::find(const std::string& id) {
    for (auto& t : tracks) if (t.id == id) return &t;
    return nullptr;
}
const TimelineTrack* Timeline::find(const std::string& id) const {
    for (const auto& t : tracks) if (t.id == id) return &t;
    return nullptr;
}
TimelineTrack& Timeline::getOrAdd(const std::string& id) {
    if (TimelineTrack* t = find(id)) return *t;
    tracks.push_back(TimelineTrack{id, {}});
    return tracks.back();
}

float NlaStrip::out(const std::vector<NlaClip>& cl) const {
    const float len = (clip >= 0 && clip < int(cl.size())) ? cl[size_t(clip)].length : 0.0f;
    return clipOut < 0.0f ? len : std::clamp(clipOut, clipIn, len);
}
float NlaStrip::cycle(const std::vector<NlaClip>& cl) const { return std::max(1e-4f, out(cl) - clipIn) / std::max(0.01f, speed); }
float NlaStrip::end(const std::vector<NlaClip>& cl) const { return start + cycle(cl) * float(std::max(1, repeats)); }

float Timeline::fadeIn(size_t i) const {
    const NlaStrip& s = strips[i];
    float f = s.blendIn;
    if (s.blend != 0) return f;
    const float e = s.end(clips);
    for (size_t k = 0; k < strips.size(); ++k) {
        const NlaStrip& o = strips[k];
        if (k == i || o.layer != s.layer || o.muted || o.blend != 0) continue;
        if (o.start > s.start || (o.start == s.start && k > i) || faceClip(o.clip) != faceClip(s.clip)) continue;
        f = std::max(f, std::min(o.end(clips), e) - s.start);
    }
    return f;
}

bool Timeline::stripTime(size_t i, float t, float& local, float& w) const {
    const NlaStrip& s = strips[i];
    const float e = s.end(clips);
    if (t < s.start || t > e) return false;
    const float L = std::max(1e-4f, s.out(clips) - s.clipIn);
    local = (t - s.start) * std::max(0.01f, s.speed);
    if (local >= L * float(std::max(1, s.repeats)) - 1e-6f) local = L;
    else local = std::fmod(local, L);
    local += s.clipIn;
    w = std::clamp(s.influence, 0.0f, 1.0f);
    const float f = fadeIn(i);
    if (f > 1e-6f) w *= std::clamp((t - s.start) / f, 0.0f, 1.0f);
    if (s.blendOut > 1e-6f) w *= std::clamp((e - t) / s.blendOut, 0.0f, 1.0f);
    return true;
}

bool Timeline::faceClip(int clip) const {
    if (clip < 0 || clip >= int(clips.size())) return false;
    for (const auto& tr : clips[size_t(clip)].tracks) if (tr.id.rfind("body.", 0) == 0) return false;
    return !clips[size_t(clip)].tracks.empty();
}

bool Timeline::evaluateChannel(const std::string& id, float t, float& out) const {
    if (quatJoints && id.size() > 7 && id.rfind("body.j", 0) == 0) {   // orientation-interpolated joints
        const size_t dot = id.rfind('.');
        const int j = std::atoi(id.c_str() + 6), a = id[dot + 1] - 'x';
        float e[3];
        if (a >= 0 && a < 3 && evaluateJointQuat(j, t, e)) { out = e[a]; return true; }
    }
    const TimelineTrack* act = find(id);
    if (act && !act->muted && !act->keys.empty()) { out = act->evaluate(t); return true; }
    return evaluateNla(id, t, out);
}

bool Timeline::evaluateNla(const std::string& id, float t, float& out) const {
    if (!nlaEnabled || strips.empty()) return false;
    std::vector<size_t> order(strips.size());
    for (size_t i = 0; i < order.size(); ++i) order[i] = i;
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
        return strips[a].layer != strips[b].layer ? strips[a].layer < strips[b].layer : strips[a].start < strips[b].start;
    });
    // a body joint turns as a whole: its three axes blend as one orientation, so cross-fades take the short way round
    const bool joint = quatJoints && id.size() > 7 && id.rfind("body.j", 0) == 0;
    const int nc = joint ? 3 : 1;
    const int axis = joint ? std::clamp(id.back() - 'x', 0, 2) : 0;
    const std::string stem = joint ? id.substr(0, id.size() - 1) : id;
    struct Val { float v[3] = {0.0f, 0.0f, 0.0f}; bool any = false; };
    auto tracksOf = [&](const NlaClip& c, const TimelineTrack* tr[3]) {
        bool any = false;
        for (int k = 0; k < 3; ++k) tr[k] = nullptr;
        for (const auto& x : c.tracks) {
            if (x.keys.empty() || x.id.compare(0, stem.size(), stem) != 0) continue;
            for (int k = 0; k < nc; ++k)
                if (joint ? (x.id.size() == stem.size() + 1 && x.id.back() == "xyz"[k]) : x.id == id) { tr[k] = &x; any = true; }
        }
        return any;
    };
    auto blendTo = [&](Val& a, const float b[3], float w) {
        if (!joint || w >= 1.0f || (a.v[0] == b[0] && a.v[1] == b[1] && a.v[2] == b[2])) {
            for (int k = 0; k < nc; ++k) a.v[k] += (b[k] - a.v[k]) * std::min(w, 1.0f);
            return;
        }
        glm::quat q0 = eulerXYZToQuat(a.v), q1 = eulerXYZToQuat(b);
        if (glm::dot(q0, q1) < 0.0f) q1 = -q1;
        float hint[3];
        for (int k = 0; k < 3; ++k) hint[k] = a.v[k] + (b[k] - a.v[k]) * w;
        quatToEulerXYZ(glm::slerp(q0, q1, w), hint, a.v);
    };
    Val v, hold;
    const TimelineTrack* tr[3];
    // hold: before a strip starts to act, the one that ended last keeps its final value; before the first strip, its first value
    float holdEnd = -1e30f, holdStart = 1e30f;
    for (size_t oi : order) {
        const NlaStrip& s = strips[oi];
        if (s.muted || s.clip < 0 || s.clip >= int(clips.size())) continue;
        const NlaClip& c = clips[size_t(s.clip)];
        const float e = s.end(clips);
        const bool ended = t > e;
        if (!(t < s.start || ended) || (ended ? e < holdEnd : (holdEnd > -1e29f || s.start >= holdStart)) || !tracksOf(c, tr)) continue;
        if (ended) holdEnd = e; else holdStart = s.start;
        for (int k = 0; k < nc; ++k) hold.v[k] = tr[k] ? tr[k]->evaluate(ended ? s.out(clips) : s.clipIn) : 0.0f;
        hold.any = true;
    }
    for (size_t oi : order) {
        const NlaStrip& s = strips[oi];
        float local, w;
        if (s.muted || s.clip < 0 || s.clip >= int(clips.size()) || !stripTime(oi, t, local, w) || !tracksOf(clips[size_t(s.clip)], tr)) continue;
        float cv[3] = {0.0f, 0.0f, 0.0f};
        for (int k = 0; k < nc; ++k) if (tr[k]) cv[k] = tr[k]->evaluate(local);
        // the bottom strip fades from the pose held by the one before it, or from rest (0), as in Blender
        if (!v.any && holdEnd > -1e29f) v = hold;
        if (s.blend == 1) for (int k = 0; k < nc; ++k) v.v[k] += cv[k] * w;
        else blendTo(v, cv, w);
        v.any = true;
    }
    if (v.any) { out = v.v[axis]; return true; }
    if (hold.any) { out = hold.v[axis]; return true; }
    return false;
}

int Timeline::pushDownAction(const std::string& name) {
    if (!hasKeys()) return -1;
    NlaClip c;
    c.name = name;
    float len = 1.0f / std::max(1.0f, fps);
    for (const auto& tr : tracks) if (!tr.keys.empty()) { len = std::max(len, tr.keys.back().t); c.tracks.push_back(tr); }
    for (auto& tr : c.tracks) for (auto& k : tr.keys) k.selected = false;
    c.length = len;
    clips.push_back(std::move(c));
    int top = -1;
    for (const auto& s : strips) top = std::max(top, s.layer);
    tracks.clear();
    return addStrip(int(clips.size()) - 1, 0.0f, top + 1);
}

int Timeline::addStrip(int clip, float start, int layer) {
    if (clip < 0 || clip >= int(clips.size())) return -1;
    NlaStrip s;
    s.clip = clip;
    s.name = clips[size_t(clip)].name;
    s.start = std::max(0.0f, start);
    s.layer = std::max(0, layer);
    strips.push_back(s);
    duration = std::max(duration, strips.back().end(clips));
    return int(strips.size()) - 1;
}

int Timeline::stripAt(int layer, float t) const {
    for (size_t i = 0; i < strips.size(); ++i)
        if (strips[i].layer == layer && t >= strips[i].start && t <= strips[i].end(clips)) return int(i);
    return -1;
}

int Timeline::splitStrip(int si, float t) {
    if (si < 0 || si >= int(strips.size())) return -1;
    const NlaStrip s = strips[size_t(si)];
    const float cyc = s.cycle(clips), e = s.end(clips), eps = 0.5f / std::max(1.0f, fps);
    if (t <= s.start + eps || t >= e - eps) return -1;
    std::vector<NlaStrip> part;
    const int k = std::min(int((t - s.start) / cyc + 1e-4f), std::max(1, s.repeats) - 1);
    const float in = (t - s.start - cyc * float(k));
    const bool cut = in > eps && in < cyc - eps;
    const int before = cut ? k : int(std::lround((t - s.start) / cyc)), after = std::max(1, s.repeats) - before - (cut ? 1 : 0);
    auto add = [&](float start, float a, float b, int rep) {
        NlaStrip x = s;
        x.start = start; x.clipIn = a; x.clipOut = b; x.repeats = rep; x.blendIn = x.blendOut = 0.0f;
        part.push_back(x);
    };
    const float mid = s.clipIn + in * std::max(0.01f, s.speed);
    if (before > 0) add(s.start, s.clipIn, s.clipOut, before);
    if (cut) add(s.start + cyc * float(k), s.clipIn, mid, 1);
    const size_t right = part.size();
    if (cut) add(t, mid, s.clipOut, 1);
    if (after > 0) add(s.start + cyc * float(before + (cut ? 1 : 0)), s.clipIn, s.clipOut, after);
    part.front().blendIn = s.blendIn;
    part.back().blendOut = s.blendOut;
    strips[size_t(si)] = part.front();
    for (size_t i = 1; i < part.size(); ++i) strips.push_back(part[i]);
    return int(strips.size() - part.size() + right);
}

int Timeline::duplicateStrip(int si) {
    if (si < 0 || si >= int(strips.size())) return -1;
    NlaStrip s = strips[size_t(si)];
    const float e = s.end(clips);
    s.start = e;
    s.layer = freeLayer(e, e + (e - strips[size_t(si)].start), 1e-3f, faceClip(s.clip));
    s.selected = false;
    strips.push_back(s);
    duration = std::max(duration, s.end(clips));
    return int(strips.size()) - 1;
}

void Timeline::removeStrip(int si) {
    if (si < 0 || si >= int(strips.size())) return;
    const int c = strips[size_t(si)].clip;
    strips.erase(strips.begin() + si);
    if (c < 0 || c >= int(clips.size()) || clips[size_t(c)].source.empty()) return;
    for (const auto& s : strips) if (s.clip == c) return;
    clips.erase(clips.begin() + c);
    for (auto& s : strips) if (s.clip > c) --s.clip;
}

bool Timeline::unpackStrip(int si) {
    if (si < 0 || si >= int(strips.size())) return false;
    const NlaStrip s = strips[size_t(si)];
    if (s.clip < 0 || s.clip >= int(clips.size())) return false;
    const float a = s.clipIn, b = s.out(clips), cyc = s.cycle(clips), sp = std::max(0.01f, s.speed), e = s.end(clips), eps = 0.25f / std::max(1.0f, fps);
    const NlaClip c = clips[size_t(s.clip)];
    for (const auto& src : c.tracks) {
        if (src.keys.empty()) continue;
        TimelineTrack& dst = getOrAdd(src.id);
        dst.keys.erase(std::remove_if(dst.keys.begin(), dst.keys.end(), [&](const TimelineKey& k) { return k.t >= s.start - eps && k.t <= e + eps; }), dst.keys.end());
        for (int r = 0; r < std::max(1, s.repeats); ++r) {
            const float t0 = s.start + cyc * float(r);
            auto put = [&](TimelineKey k, float lt) {
                k.t = t0 + (lt - a) / sp;
                k.lt /= sp; k.rt /= sp; k.selected = false;
                if (!dst.keys.empty() && k.t - dst.keys.back().t < eps && k.t >= dst.keys.back().t - eps) dst.keys.back() = k;
                else dst.keys.push_back(k);
            };
            put({a, src.evaluate(a), src.keys.front().interp}, a);
            for (const auto& k : src.keys) if (k.t > a + eps && k.t < b - eps) put(k, k.t);
            put({b, src.evaluate(b), src.keys.back().interp}, b);
        }
        dst.sortKeys();
    }
    removeStrip(si);
    duration = std::max(duration, e);
    return true;
}

int Timeline::freeLayer(float a, float b, float overlap, bool face) const {
    for (int L = 0;; ++L) {
        bool room = true;
        for (const auto& s : strips)
            if (s.layer == L && (faceClip(s.clip) != face || (s.start < b - overlap && s.end(clips) > a + overlap))) { room = false; break; }
        if (room) return L;
    }
}

bool Timeline::hasKeys() const {
    for (const auto& t : tracks) if (!t.keys.empty()) return true;
    return false;
}

float Timeline::snap(float t) const { return fps > 0.0f ? std::round(t * fps) / fps : t; }

int Timeline::keyChannels(const std::vector<TimelineChannel>& ch, bool onlyChanged) {
    const float t = snap(time), eps = 0.5f / std::max(1.0f, fps);
    int n = 0;
    for (const TimelineChannel& c : ch) {
        if (!c.get) continue;
        const float v = c.get();
        const TimelineTrack* tr = find(c.id);
        if (onlyChanged) {
            const float ref = (tr && !tr->keys.empty()) ? tr->evaluate(t) : 0.0f;
            const bool keyedHere = tr && tr->keyAt(t, eps) >= 0;
            if (!keyedHere && std::abs(v - ref) < 1e-4f * std::max(1.0f, std::abs(c.hi - c.lo))) continue;
        }
        getOrAdd(c.id).setKey(t, v, defaultInterp, eps);
        ++n;
    }
    return n;
}

int Timeline::deleteKeysAt(float t) {
    const float eps = 0.5f / std::max(1.0f, fps);
    int n = 0;
    for (auto& tr : tracks) n += tr.removeKeyAt(t, eps) ? 1 : 0;
    tracks.erase(std::remove_if(tracks.begin(), tracks.end(), [](const TimelineTrack& t) { return t.keys.empty(); }), tracks.end());
    return n;
}

int Timeline::apply(const std::vector<TimelineChannel>& ch) {
    int n = 0;
    float v = 0.0f;
    for (const TimelineChannel& c : ch) {
        if (!c.set) continue;
        if (evaluateChannel(c.id, time, v)) {
            if (c.get) rest_.emplace(c.id, c.get());     // kept from the first time only
            c.set(v);
            ++n;
        } else if (auto it = rest_.find(c.id); it != rest_.end()) {
            c.set(it->second);
            rest_.erase(it);
        }
    }
    return n;
}

bool Timeline::advance(double dt) {
    if (!playing) return false;
    const float a = std::clamp(rangeStart, 0.0f, duration), b = std::max(a + 1e-3f, playEnd());
    time += float(dt) * speed;
    if (time > b) {
        if (loop) time = a + std::fmod(time - a, b - a);
        else { time = b; playing = false; }
    }
    if (time < a) time = loop ? b - std::fmod(a - time, b - a) : a;
    return true;
}

std::vector<float> Timeline::keyTimes() const {
    std::vector<float> ts;
    for (const auto& tr : tracks) for (const auto& k : tr.keys) ts.push_back(k.t);
    std::sort(ts.begin(), ts.end());
    const float eps = 0.5f / std::max(1.0f, fps);
    ts.erase(std::unique(ts.begin(), ts.end(), [&](float a, float b) { return std::abs(a - b) <= eps; }), ts.end());
    return ts;
}

std::string Timeline::toJson() const {
    nlohmann::json j;
    j["schema"] = "facebuilder-timeline-1";
    j["duration"] = duration;
    j["fps"] = fps;
    j["loop"] = loop;
    j["speed"] = speed;
    j["joint_rotation"] = quatJoints ? "quaternion" : "euler";   // Phase 20
    auto tracksJson = [](const std::vector<TimelineTrack>& ts) {
        nlohmann::json tj = nlohmann::json::array();
        for (const auto& t : ts) {
            nlohmann::json kj = nlohmann::json::array();
            for (const auto& k : t.keys) {
                // 1e-5 s / deg is far below a frame: baked motions stay small in the project and in every undo step
                auto q = [](float x) { return std::round(double(x) * 1e5) / 1e5; };
                if (k.handleMode == 0) kj.push_back({q(k.t), q(k.v), int(k.interp)});
                else kj.push_back({q(k.t), q(k.v), int(k.interp), k.lt, k.lv, k.rt, k.rv, k.handleMode});
            }
            nlohmann::json o = {{"id", t.id}, {"keys", kj}};
            if (t.muted) o["muted"] = true;
            tj.push_back(o);
        }
        return tj;
    };
    j["tracks"] = tracksJson(tracks);
    if (rangeStart > 0.0f || rangeEnd >= 0.0f) j["range"] = {rangeStart, rangeEnd};
    if (!clips.empty() || !strips.empty()) {
        nlohmann::json cj = nlohmann::json::array(), sj = nlohmann::json::array();
        for (const auto& c : clips) {
            cj.push_back({{"name", c.name}, {"length", c.length}, {"tracks", tracksJson(c.tracks)}});
            if (!c.source.empty()) cj.back()["source"] = c.source;
        }
        for (const auto& s : strips)
            sj.push_back({{"name", s.name}, {"clip", s.clip}, {"layer", s.layer}, {"start", s.start}, {"speed", s.speed}, {"repeats", s.repeats},
                          {"influence", s.influence}, {"blend_in", s.blendIn}, {"blend_out", s.blendOut}, {"blend", s.blend == 1 ? "add" : "replace"},
                          {"muted", s.muted}, {"clip_in", s.clipIn}, {"clip_out", s.clipOut}});
        j["nla"] = {{"enabled", nlaEnabled}, {"clips", cj}, {"strips", sj}};
    }
    return j.dump();
}

bool Timeline::fromJson(const std::string& text) {
    nlohmann::json j = nlohmann::json::parse(text, nullptr, false);
    if (j.is_discarded() || !j.is_object()) return false;
    duration = j.value("duration", duration);
    fps = j.value("fps", fps);
    loop = j.value("loop", loop);
    speed = j.value("speed", speed);
    quatJoints = j.value("joint_rotation", std::string("euler")) == "quaternion";   // Phase 15-19 files: Euler (unchanged playback)
    auto readTracks = [](const nlohmann::json& arr) {
        std::vector<TimelineTrack> out;
        for (const auto& tj : arr) {
            TimelineTrack t;
            t.id = tj.value("id", std::string());
            t.muted = tj.value("muted", false);
            for (const auto& k : tj["keys"]) {
                if (!k.is_array() || k.size() < 3) continue;
                TimelineKey key;
                key.t = k[0].get<float>(); key.v = k[1].get<float>();
                key.interp = KeyInterp(std::clamp(k[2].get<int>(), 0, kKeyInterpCount - 1));
                if (k.size() >= 8) { key.lt = k[3].get<float>(); key.lv = k[4].get<float>(); key.rt = k[5].get<float>(); key.rv = k[6].get<float>(); key.handleMode = k[7].get<int>(); }
                t.keys.push_back(key);
            }
            t.sortKeys();
            if (!t.id.empty()) out.push_back(std::move(t));
        }
        return out;
    };
    tracks.clear();
    if (j.contains("tracks")) tracks = readTracks(j["tracks"]);
    rangeStart = 0.0f; rangeEnd = -1.0f;
    if (j.contains("range") && j["range"].is_array() && j["range"].size() == 2) { rangeStart = j["range"][0].get<float>(); rangeEnd = j["range"][1].get<float>(); }
    clips.clear(); strips.clear();
    nlaEnabled = true;
    if (j.contains("nla")) {
        const auto& n = j["nla"];
        nlaEnabled = n.value("enabled", true);
        for (const auto& c : n.value("clips", nlohmann::json::array()))
            clips.push_back({c.value("name", std::string("clip")), c.value("length", 1.0f), readTracks(c.value("tracks", nlohmann::json::array())), c.value("source", std::string())});
        for (const auto& s : n.value("strips", nlohmann::json::array())) {
            NlaStrip st;
            st.name = s.value("name", std::string());
            st.clip = s.value("clip", 0); st.layer = s.value("layer", 0); st.start = s.value("start", 0.0f);
            st.speed = std::max(0.01f, s.value("speed", 1.0f)); st.repeats = std::max(1, s.value("repeats", 1));
            st.influence = s.value("influence", 1.0f); st.blendIn = s.value("blend_in", 0.0f); st.blendOut = s.value("blend_out", 0.0f);
            st.blend = s.value("blend", std::string("replace")) == "add" ? 1 : 0;
            st.muted = s.value("muted", false);
            st.clipIn = std::max(0.0f, s.value("clip_in", 0.0f)); st.clipOut = s.value("clip_out", -1.0f);
            if (st.clip >= 0 && st.clip < int(clips.size())) strips.push_back(st);
        }
    }
    time = std::clamp(time, 0.0f, duration);
    return true;
}

}  // namespace fb
