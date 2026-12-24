// mathematical correctness of the animation model (Timeline.hpp) with known values.
// Build target: timeline_math_test (app/CMakeLists.txt). Prints one line per check and a JSON summary; exit 1 on failure.
#include "Timeline.hpp"

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

using namespace fb;

static int gFail = 0, gPass = 0;
static void check(const char* name, bool ok, double a = 0, double b = 0) {
    std::printf("%s %s  (%.6g, %.6g)\n", ok ? "ok  " : "FAIL", name, a, b);
    (ok ? gPass : gFail)++;
}
static bool near(double a, double b, double eps) { return std::abs(a - b) <= eps; }

static TimelineTrack track(const std::vector<std::pair<float, float>>& kv, KeyInterp ip) {
    TimelineTrack t;
    t.id = "test";
    for (auto [time, v] : kv) { TimelineKey k; k.t = time; k.v = v; k.interp = ip; t.keys.push_back(k); }
    t.autoHandles();
    return t;
}
static glm::quat qXYZ(float x, float y, float z) {   // BodyMotion convention R = Rx Ry Rz
    return glm::angleAxis(glm::radians(x), glm::vec3(1, 0, 0)) * glm::angleAxis(glm::radians(y), glm::vec3(0, 1, 0)) *
           glm::angleAxis(glm::radians(z), glm::vec3(0, 0, 1));
}
static float angDeg(const glm::quat& a, const glm::quat& b) { return glm::degrees(2.0f * std::acos(std::min(1.0f, std::abs(glm::dot(a, b))))); }

int main() {
    // ---- interpolation at and between keys
    for (int ip = 0; ip < kKeyInterpCount; ++ip) {
        TimelineTrack t = track({{0.0f, 1.0f}, {1.0f, 3.0f}, {2.0f, -2.0f}}, KeyInterp(ip));
        char n[96];
        std::snprintf(n, sizeof(n), "%s: exact values at keys", keyInterpName(KeyInterp(ip)));
        check(n, near(t.evaluate(0.0f), 1, 1e-5) && near(t.evaluate(1.0f), 3, 1e-5) && near(t.evaluate(2.0f), -2, 1e-5), t.evaluate(1.0f), 3);
        std::snprintf(n, sizeof(n), "%s: hold before first / after last key", keyInterpName(KeyInterp(ip)));
        check(n, near(t.evaluate(-1.0f), 1, 1e-5) && near(t.evaluate(5.0f), -2, 1e-5), t.evaluate(-1.0f), t.evaluate(5.0f));
    }
    {
        TimelineTrack t = track({{0.0f, 0.0f}, {2.0f, 10.0f}}, KeyInterp::Linear);
        check("Linear: midpoint 5.0, quarter 2.5", near(t.evaluate(1.0f), 5, 1e-5) && near(t.evaluate(0.5f), 2.5, 1e-5), t.evaluate(1.0f), 5);
        TimelineTrack s = track({{0.0f, 0.0f}, {2.0f, 10.0f}}, KeyInterp::Step);
        check("Constant: holds the left key until the next key", near(s.evaluate(1.999f), 0, 1e-5) && near(s.evaluate(2.0f), 10, 1e-5), s.evaluate(1.999f), 0);
        TimelineTrack ei = track({{0.0f, 0.0f}, {1.0f, 1.0f}}, KeyInterp::EaseIn), eo = track({{0.0f, 0.0f}, {1.0f, 1.0f}}, KeyInterp::EaseOut);
        check("Ease In is below linear, Ease Out above, at 25%", ei.evaluate(0.25f) < 0.25f && eo.evaluate(0.25f) > 0.25f, ei.evaluate(0.25f), eo.evaluate(0.25f));
        TimelineTrack eio = track({{0.0f, 0.0f}, {1.0f, 1.0f}}, KeyInterp::EaseInOut);
        check("Ease In-Out symmetric: f(0.5) = 0.5", near(eio.evaluate(0.5f), 0.5, 1e-3), eio.evaluate(0.5f), 0.5);
    }
    {   // Smooth (auto-clamped): C1 at an interior key, no overshoot between keys
        TimelineTrack t = track({{0.0f, 0.0f}, {1.0f, 1.0f}, {2.0f, 3.0f}}, KeyInterp::Smooth);
        const float h = 1e-3f;
        const float dl = (t.evaluate(1.0f) - t.evaluate(1.0f - h)) / h, dr = (t.evaluate(1.0f + h) - t.evaluate(1.0f)) / h;
        check("Smooth: tangent continuous at an interior key (C1)", near(dl, dr, 0.05 * std::max(1.0f, std::abs(dl))), dl, dr);
        TimelineTrack m = track({{0.0f, 0.0f}, {1.0f, 1.0f}, {2.0f, 0.0f}}, KeyInterp::Smooth);
        float mx = -1e9f;
        for (int i = 0; i <= 200; ++i) mx = std::max(mx, m.evaluate(2.0f * i / 200.0f));
        check("Smooth: clamped at an extremum (no overshoot above the peak key)", mx <= 1.0f + 1e-4f, mx, 1.0);
    }
    {   // Bezier with edited handles: passes through keys, handles shape the segment
        TimelineTrack t = track({{0.0f, 0.0f}, {1.0f, 1.0f}}, KeyInterp::Bezier);
        const float mid0 = t.evaluate(0.5f);
        t.keys[0].handleMode = 1; t.keys[0].rt = 0.33f; t.keys[0].rv = 0.9f; t.keys[0].lt = -0.33f; t.keys[0].lv = -0.9f;
        t.keys[1].handleMode = 1; t.keys[1].lt = -0.33f; t.keys[1].lv = 0.0f; t.keys[1].rt = 0.33f; t.keys[1].rv = 0.0f;
        const float mid1 = t.evaluate(0.5f);
        check("Bezier: a steep out-handle raises the midpoint; ends unchanged", mid1 > mid0 + 0.1f && near(t.evaluate(1.0f), 1, 1e-4), mid0, mid1);
        float mx = -1e9f;
        TimelineTrack o = t;
        o.keys[0].rv = 3.0f;
        for (int i = 0; i <= 200; ++i) mx = std::max(mx, o.evaluate(i / 200.0f));
        check("Bezier: a long handle overshoots (allowed, like Maya / Blender free handles)", mx > 1.0f, mx, 1.0);
    }
    // ---- NLA: offset, speed, repeats, blend, add
    {
        Timeline tl;
        tl.duration = 10.0f;
        NlaClip c;
        c.name = "ramp";
        c.length = 1.0f;
        c.tracks.push_back(track({{0.0f, 0.0f}, {1.0f, 10.0f}}, KeyInterp::Linear));
        c.tracks[0].id = "face.smile";
        tl.clips.push_back(c);
        NlaStrip s;
        s.clip = 0; s.start = 2.0f; s.speed = 2.0f; s.repeats = 3;
        tl.strips.push_back(s);
        float v = 0;
        tl.evaluateChannel("face.smile", 2.25f, v);
        check("NLA: offset 2 s, speed x2 -> clip time 0.5 at t = 2.25", near(v, 5.0, 1e-4), v, 5.0);
        tl.evaluateChannel("face.smile", 2.75f, v);
        check("NLA: repeats wrap (clip time 0.5 again at t = 2.75)", near(v, 5.0, 1e-4), v, 5.0);
        tl.strips[0].blendIn = 0.5f;
        tl.evaluateChannel("face.smile", 2.25f, v);
        check("NLA: blend-in halves the strip at 50% of the fade", near(v, 2.5, 1e-4), v, 2.5);
        tl.strips[0].blendIn = 0.0f;
        NlaStrip a = tl.strips[0];
        a.layer = 1; a.blend = 1; a.influence = 0.5f;
        tl.strips.push_back(a);
        tl.evaluateChannel("face.smile", 2.25f, v);
        check("NLA: an additive layer at influence 0.5 adds half its value", near(v, 7.5, 1e-4), v, 7.5);
        TimelineTrack& act = tl.getOrAdd("face.smile");
        act.setKey(0.0f, 1.0f, KeyInterp::Linear, 1e-4f);
        tl.evaluateChannel("face.smile", 2.25f, v);
        check("NLA: a keyed action channel overrides the strips", near(v, 1.0, 1e-5), v, 1.0);
    }
    // ---- joint rotations: quaternion path vs naive Euler
    {
        Timeline tl;
        tl.duration = 2.0f;
        // e1 = (180, 0, 180) is the same orientation as (0, 180, 0): a pure 180 deg turn about Y
        const float e0[3] = {0, 0, 0}, e1[3] = {180, 0, 180};
        for (int a = 0; a < 3; ++a) {
            TimelineTrack& t = tl.getOrAdd(std::string("body.j15.") + "xyz"[a]);
            t.setKey(0.0f, e0[a], KeyInterp::Linear, 1e-4f);
            t.setKey(1.0f, e1[a], KeyInterp::Linear, 1e-4f);
        }
        float q[3];
        const bool ok = tl.evaluateJointQuat(15, 0.5f, q);
        const glm::quat Q0 = qXYZ(0, 0, 0), Q1 = qXYZ(180, 0, 180), Qm = qXYZ(q[0], q[1], q[2]);
        check("quaternion joint: midpoint is 90 deg from both keys (geodesic)", ok && near(angDeg(Qm, Q0), 90, 0.5) && near(angDeg(Qm, Q1), 90, 0.5),
              angDeg(Qm, Q0), angDeg(Qm, Q1));
        const glm::quat Qn = qXYZ(90, 0, 90);   // what independent Euler curves give at t = 0.5
        check("naive Euler midpoint leaves the geodesic (reference: 120 deg from the start)", angDeg(Qn, Q0) > 100.0f, angDeg(Qn, Q0), 90);
        float qe[3];
        tl.evaluateJointQuat(15, 1.0f, qe);
        check("quaternion joint: exact orientation at the key", angDeg(qXYZ(qe[0], qe[1], qe[2]), Q1) < 0.05f, angDeg(qXYZ(qe[0], qe[1], qe[2]), Q1), 0);
        float v = 0;
        tl.evaluateChannel("body.j15.y", 0.5f, v);
        check("evaluateChannel uses the quaternion path for keyed joints", near(v, q[1], 1e-4), v, q[1]);
        // timing comes from the dominant curve: an Ease In key slows the start of the slerp
        for (int a = 0; a < 3; ++a) tl.find(std::string("body.j15.") + "xyz"[a])->keys[0].interp = KeyInterp::EaseIn;
        float qs[3];
        tl.evaluateJointQuat(15, 0.25f, qs);
        check("quaternion joint: easing of the curve shapes the slerp timing (Ease In < 25% of the arc at t = 0.25)",
              angDeg(qXYZ(qs[0], qs[1], qs[2]), Q0) < 0.25f * 180.0f, angDeg(qXYZ(qs[0], qs[1], qs[2]), Q0), 45);
        // Euler round trip of random orientations (branch nearest the hint)
        int bad = 0;
        for (int i = 0; i < 200; ++i) {
            const float x = float((i * 37) % 340 - 170), y = float((i * 53) % 170 - 85), z = float((i * 71) % 340 - 170);
            Timeline t2;
            for (int a = 0; a < 3; ++a) {
                TimelineTrack& tr = t2.getOrAdd(std::string("body.j1.") + "xyz"[a]);
                const float e[3] = {x, y, z};
                tr.setKey(0.0f, e[a], KeyInterp::Linear, 1e-4f);
                tr.setKey(1.0f, e[a], KeyInterp::Linear, 1e-4f);
            }
            float r[3];
            t2.evaluateJointQuat(1, 0.5f, r);
            if (angDeg(qXYZ(r[0], r[1], r[2]), qXYZ(x, y, z)) > 0.2f || std::abs(r[0] - x) > 0.05f || std::abs(r[1] - y) > 0.05f || std::abs(r[2] - z) > 0.05f) {
                if (bad < 4) std::printf("     key (%.1f %.1f %.1f) -> (%.3f %.3f %.3f) ang %.4f\n", x, y, z, r[0], r[1], r[2], angDeg(qXYZ(r[0], r[1], r[2]), qXYZ(x, y, z)));
                ++bad;
            }
        }
        check("Euler <-> quaternion round trip keeps the keyed branch (200 orientations)", bad == 0, bad, 0);
        // JSON round trip keeps playback identical
        Timeline t3;
        t3.fromJson(tl.toJson());
        float a1 = 0, a2 = 0;
        tl.evaluateChannel("body.j15.x", 0.37f, a1);
        t3.evaluateChannel("body.j15.x", 0.37f, a2);
        check("save/load (JSON) round trip evaluates identically", near(a1, a2, 1e-5) && t3.quatJoints, a1, a2);
        Timeline legacy;
        legacy.fromJson("{\"schema\":\"facebuilder-timeline-1\",\"duration\":2,\"fps\":30,\"tracks\":[]}");
        check("Phase 15-19 timelines load with Euler joints (unchanged playback)", !legacy.quatJoints, legacy.quatJoints, 0);
    }
    {   // strips: trim, automatic cross-fade, hold, split, unpack, release
        auto clip = [](const char* id, float a, float b, float len) {
            NlaClip c;
            c.name = id; c.length = len; c.source = std::string("motion:") + id;
            TimelineTrack t;
            t.id = "body.j16.z";
            t.keys = {{0.0f, a, KeyInterp::Linear}, {len, b, KeyInterp::Linear}};
            c.tracks.push_back(t);
            return c;
        };
        auto at = [](const Timeline& t, float x) { float v = -999.0f; t.evaluateChannel("body.j16.z", x, v); return v; };
        Timeline tl;
        tl.duration = 20.0f;
        tl.clips = {clip("a", 0.0f, 40.0f, 4.0f), clip("b", 80.0f, 80.0f, 4.0f)};
        tl.addStrip(0, 1.0f, 0);
        tl.strips[0].clipIn = 1.0f; tl.strips[0].clipOut = 3.0f;
        check("trimmed strip: length follows the trim", near(tl.strips[0].end(tl.clips), 3.0, 1e-4), tl.strips[0].end(tl.clips), 3);
        check("trimmed strip: plays the trimmed part", near(at(tl, 2.0f), 20.0, 1e-3), at(tl, 2.0f), 20);
        tl.addStrip(1, 2.0f, 0);
        check("overlap in a layer cross-fades by itself", near(tl.fadeIn(1), 1.0, 1e-4), tl.fadeIn(1), 1);
        check("cross-fade midpoint lies halfway along the turn", near(at(tl, 2.5f), 0.5 * (25.0 + 80.0), 0.01), at(tl, 2.5f), 52.5);
        tl.strips[1].start = 5.0f;
        check("a gap holds the last pose, not the next one", near(at(tl, 4.9f), 30.0, 1e-3), at(tl, 4.9f), 30);
        float before[40], worst = 0.0f;
        for (int i = 0; i < 40; ++i) before[i] = at(tl, 0.25f * float(i));
        const int right = tl.splitStrip(0, 1.7f);
        for (int i = 0; i < 40; ++i) worst = std::max(worst, std::abs(at(tl, 0.25f * float(i)) - before[i]));
        check("split: playback is unchanged", right > 0 && worst < 1e-2f, worst, 0);
        Timeline lp;
        lp.duration = 20.0f;
        lp.clips = {clip("a", 0.0f, 40.0f, 2.0f)};
        lp.addStrip(0, 0.0f, 0);
        lp.strips[0].repeats = 4;
        for (int i = 0; i < 40; ++i) before[i] = at(lp, 0.19f * float(i) + 0.01f);
        lp.splitStrip(0, 5.0f);
        worst = 0.0f;
        for (int i = 0; i < 40; ++i) worst = std::max(worst, std::abs(at(lp, 0.19f * float(i) + 0.01f) - before[i]));
        check("split inside a looped strip: playback is unchanged", lp.strips.size() > 2 && worst < 1e-2f, worst, 0);
        Timeline un;
        un.duration = 8.0f;
        un.clips = {clip("a", 0.0f, 40.0f, 4.0f)};
        un.addStrip(0, 1.0f, 0);
        const float mid = at(un, 3.0f);
        check("unpack: the strip becomes keys with the same motion", un.unpackStrip(0) && un.strips.empty() && un.clips.empty() && un.hasKeys() && near(at(un, 3.0f), mid, 1e-3), at(un, 3.0f), mid);
        float live = 7.0f;
        std::vector<TimelineChannel> ch(1);
        ch[0].id = "body.j16.z"; ch[0].get = [&]() { return live; }; ch[0].set = [&](float v) { live = v; };
        un.time = 3.0f;
        un.apply(ch);
        const float driven = live;
        un.tracks.clear();
        un.apply(ch);
        check("removing the animation returns the channel to its own value", near(driven, mid, 1e-3) && near(live, 7.0, 1e-6), live, 7);
        Timeline rt;
        rt.fromJson(lp.toJson());
        check("trims survive save / load", rt.strips.size() == lp.strips.size() && near(at(rt, 5.3f), at(lp, 5.3f), 1e-3), at(rt, 5.3f), at(lp, 5.3f));
    }
    std::printf("{\"pass\": %d, \"fail\": %d}\n", gPass, gFail);
    return gFail ? 1 : 0;
}
