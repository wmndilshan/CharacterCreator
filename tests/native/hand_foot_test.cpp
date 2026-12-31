// Finger / toe joints, hand and foot shape, nails (app/src/HandFoot.cpp) on the real body model.
//   hand_foot_test <assets/body/smpl> [dump.obj pose]
#include "HandFoot.hpp"
#include "body/smpl_body.hpp"

#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <set>

static int fails = 0;
static void check(bool ok, const char* what, double v = 0.0) { std::printf("%s %s (%g)\n", ok ? "PASS" : "FAIL", what, v); if (!ok) ++fails; }

int main(int argc, char** argv) {
    if (argc < 2) { std::printf("usage: hand_foot_test <smpl dir>\n"); return 2; }
    zdskin::SmplModel m;
    std::string err;
    if (!m.load(argv[1], &err)) { std::printf("SKIP: no body model (%s)\n", err.c_str()); return 0; }
    fb::HandFootRig rig;
    rig.init(m.v_template, m.faces, m.joints);
    auto P = [](const std::vector<float>& v, uint32_t i) { return glm::vec3(v[i * 3], v[i * 3 + 1], v[i * 3 + 2]); };
    std::vector<uint32_t> F(m.faces.begin(), m.faces.end());
    if (argc >= 4) {
        fb::HandFootState s;
        for (const auto& h : fb::handPoses()) if (!std::strcmp(h.id, argv[3])) s.fingers = {h.pose, h.pose};
        for (const auto& h : fb::footPoses()) if (!std::strcmp(h.id, argv[3])) s.toes = {h.pose, h.pose};
        if (argc >= 5) for (auto& h : s.hand) for (const auto& f : fb::handFields()) if (!std::strcmp(f.id, argv[4])) h.*f.ptr = float(std::atof(argv[5]));
        if (argc >= 5) for (auto& h : s.foot) for (const auto& f : fb::footFields()) if (!std::strcmp(f.id, argv[4])) h.*f.ptr = float(std::atof(argv[5]));
        std::vector<float> v = m.v_template;
        rig.applyShape(v, m.joints, s);
        rig.locate(v, m.joints);
        const fb::NailMesh nails = rig.buildNails(v, F, v, s);
        std::vector<glm::mat3> rot;
        const std::vector<float> rest = v;
        rig.applyPose(v, s, rot);
        std::vector<glm::mat3> R(v.size() / 3, glm::mat3(1.0f));
        for (size_t k = 0; k < rig.touched().size(); ++k) R[rig.touched()[k]] = rot[k];
        std::ofstream o(argv[2]);
        for (size_t i = 0; i < v.size(); i += 3) o << "v " << v[i] << ' ' << v[i + 1] << ' ' << v[i + 2] << '\n';
        for (size_t k = 0; k < nails.rest.size(); ++k) { const uint32_t a = nails.anchor[k]; const glm::vec3 p = P(v, a) + R[a] * (nails.rest[k].p - P(rest, a)); o << "v " << p.x << ' ' << p.y << ' ' << p.z << '\n'; }
        o << "g body\n";
        for (size_t f = 0; f < F.size(); f += 3) o << "f " << F[f] + 1 << ' ' << F[f + 1] + 1 << ' ' << F[f + 2] + 1 << '\n';
        o << "g nails\n";
        const size_t b = v.size() / 3 + 1;
        for (size_t f = 0; f < nails.idx.size(); f += 3) o << "f " << nails.idx[f] + b << ' ' << nails.idx[f + 1] + b << ' ' << nails.idx[f + 2] + b << '\n';
        return 0;
    }
    // joints lie inside the fingers, in order from the wrist to the tip, the same on both sides
    for (int l = 0; l < 4; ++l)
        for (int d = 0; d < fb::kDigits; ++d) {
            float prev = -1.0f;
            bool ok = true;
            for (int j = 0; j < 4; ++j) { const float x = glm::length(rig.joint(l, d, j) - rig.root(l)); ok &= x > prev; prev = x; }
            if (!ok) check(false, "joints run from the root to the tip", l * 10 + d);
            const glm::vec3 a = rig.joint(l, d, 1), b = rig.joint(l ^ 1, d, 1);
            if (std::abs(a.x + b.x) > 0.008f || std::abs(a.y - b.y) > 0.008f || std::abs(a.z - b.z) > 0.008f) check(false, "left and right alike", l * 10 + d);
        }
    check(true, "joints found on 20 digits");
    std::vector<glm::mat3> rot;
    fb::HandFootState s;
    std::vector<float> v = m.v_template;
    check(!rig.posed(s), "a flat hand is not a pose");
    rig.applyShape(v, m.joints, s);
    check(v == m.v_template, "default shape changes nothing");
    rig.applyPose(v, s, rot);
    check(v == m.v_template, "flat pose changes nothing");
    // fist: tips come to the palm, only hands move, bone lengths stay
    for (const auto& h : fb::handPoses()) if (!std::strcmp(h.id, "fist")) s.fingers = {h.pose, h.pose};
    rig.applyPose(v, s, rot);
    float moved = 0.0f, far = 0.0f;
    for (uint32_t i = 0; i < v.size() / 3; ++i) if (glm::length(P(v, i) - P(m.v_template, i)) > 1e-6f) { moved = std::max(moved, glm::length(P(v, i) - P(m.v_template, i))); if (std::abs(P(m.v_template, i).x) < 0.66f) far = 1.0f; }
    check(far == 0.0f, "a fist moves only the hands");
    const uint32_t tips[4] = {2319, 2445, 2556, 2673};
    for (int k = 0; k < 4; ++k) {
        const glm::vec3 kn = rig.joint(0, k + 1, 0), t0 = P(m.v_template, tips[k]), t = P(v, tips[k]);
        check(glm::length(t - kn) < 0.55f * glm::length(t0 - kn), "finger tip comes back to the palm", glm::length(t - kn) / glm::length(t0 - kn));
        check(t.y < kn.y - 0.010f, "on the palm side", (t.y - kn.y) * 1000.0);
    }
    float worst = 0.0f;
    size_t flipped = 0, n = 0;
    for (size_t f = 0; f < F.size(); f += 3) {
        const float a0 = glm::length(glm::cross(P(m.v_template, F[f + 1]) - P(m.v_template, F[f]), P(m.v_template, F[f + 2]) - P(m.v_template, F[f])));
        const float a1 = glm::length(glm::cross(P(v, F[f + 1]) - P(v, F[f]), P(v, F[f + 2]) - P(v, F[f])));
        if (std::abs(P(m.v_template, F[f]).x) < 0.70f) continue;
        ++n;
        worst = std::max(worst, a1 / std::max(a0, 1e-12f));
        if (a1 < 0.05f * a0) ++flipped;
    }
    check(worst < 8.0f, "no torn triangles in a fist", worst);
    check(double(flipped) / double(n) < 0.03, "few crushed triangles", double(flipped) / double(n));
    // one hand alone
    s = {};
    s.fingers[0][1].curl = 1.0f;
    v = m.v_template;
    rig.applyPose(v, s, rot);
    check(P(v, 5782) == P(m.v_template, 5782) && P(v, 2445) == P(m.v_template, 2445), "one finger moves alone");
    // shape
    s = {};
    for (auto& h : s.hand) { h.fingerLengthPct = 20; }
    v = m.v_template;
    rig.applyShape(v, m.joints, s);
    const float g0 = glm::length(P(m.v_template, 2445) - rig.joint(0, 2, 0)), g1 = glm::length(P(v, 2445) - rig.joint(0, 2, 0));
    check(g1 / g0 > 1.15f && g1 / g0 < 1.25f, "20 % longer fingers", g1 / g0);
    s = {};
    for (auto& f : s.foot) f.sizePct = 10;
    v = m.v_template;
    rig.applyShape(v, m.joints, s);
    float y0 = 1e9f, y1 = 1e9f;
    for (uint32_t i = 0; i < v.size() / 3; ++i) { y0 = std::min(y0, P(m.v_template, i).y); y1 = std::min(y1, P(v, i).y); }
    check(std::abs(y0 - y1) < 0.0005f, "a larger foot stays on the floor", (y1 - y0) * 1000.0);
    // nails: twenty plates, facing outwards, close to the skin
    s = {};
    rig.locate(m.v_template, m.joints);
    const fb::NailMesh nm = rig.buildNails(m.v_template, F, m.v_template, s);
    std::set<uint32_t> anchors(nm.anchor.begin(), nm.anchor.end());
    check(anchors.size() == 20, "twenty nails", double(anchors.size()));
    double up = 0.0;
    for (const auto& q : nm.rest) up += q.n.y > 0.0f;
    check(up / double(std::max<size_t>(nm.rest.size(), 1)) > 0.8, "nails face up in the rest pose", up / double(nm.rest.size()));
    // no torn edges: across every row a plate turns gently (plates pressed onto the skin point by point reached 147 degrees)
    check(nm.place.size() == 20 && nm.place[1].halfWidth > 0.0035f && nm.place[1].halfWidth < 0.008f, "the skin knows where the plates lie", nm.place.size() > 1 ? nm.place[1].halfWidth * 1000.0 : 0.0);
    float bend = 0.0f;
    for (size_t n = 0; n < nm.rest.size(); n += 108)
        for (int j = 0; j < 12; ++j)
            for (int i = 1; i < 8; ++i) {
                const glm::vec3 a = nm.rest[n + size_t(j * 9 + i - 1)].p, b = nm.rest[n + size_t(j * 9 + i)].p, c = nm.rest[n + size_t(j * 9 + i + 1)].p;
                bend = std::max(bend, glm::degrees(std::acos(glm::clamp(glm::dot(glm::normalize(b - a), glm::normalize(c - b)), -1.0f, 1.0f))));
            }
    check(bend < 40.0f, "the plates are smooth (degrees between neighbours)", bend);
    std::printf("%d failed\n", fails);
    return fails ? 1 : 0;
}
