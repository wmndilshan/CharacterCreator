// Hair that is combed the way its style says and moves like hair (fbhair/Groom.hpp, HairSim.hpp).
//   usage: hair_motion_test head.obj [cache dir]      skips without the head
#include "fbhair/HairSim.hpp"
#include "fbhair/StyleSpec.hpp"

#include <array>
#include <cstdio>
#include <filesystem>
#include <map>
#include <string>

using namespace fbh;
using glm::mat4;
using glm::vec3;
static int gFails = 0;
#define CHECK(cond, ...) do { const bool ok_ = (cond); std::printf("%s %s", ok_ ? "PASS" : "FAIL", #cond); std::printf("  " __VA_ARGS__); std::printf("\n"); gFails += !ok_; } while (0)

static StyleSpec style(const char* name) {
    for (const auto& s : builtinPresets()) if (s.name == name) return s;
    std::printf("no style %s\n", name);
    std::exit(2);
}

int main(int argc, char** argv) {
    if (argc < 2 || !std::filesystem::exists(argv[1])) { std::printf("SKIP: no head mesh\n"); return 0; }
    const std::string cache = argc > 2 ? argv[2] : (std::filesystem::temp_directory_path() / "cc_hair_motion_test").string();
    std::filesystem::create_directories(cache);
    HeadModel H;
    std::string err;
    if (!H.load(argv[1], cache, err)) { std::printf("cannot load the head: %s\n", err.c_str()); return 1; }
    const mat4 I(1.0f);
    const vec3 pivot = H.C + vec3(0.0f, -0.10f, -0.01f);
    auto turn = [&](float yaw, float pitch, float roll) {
        mat4 R = glm::translate(I, pivot);
        R = glm::rotate(R, glm::radians(yaw), vec3(0, 1, 0));
        R = glm::rotate(R, glm::radians(pitch), vec3(1, 0, 0));
        R = glm::rotate(R, glm::radians(roll), vec3(0, 0, 1));
        return glm::translate(R, -pivot);
    };
    for (const char* name : {"medium_flow", "long_straight_layered", "ponytail_high"}) {
        std::printf("== %s\n", name);
        const StyleSpec sp = style(name);
        GroomSettings gs;
        gs.targetStrands = 8000;
        const Groom g = generateSettledGroom(H, sp, gs);
        const size_t nS = g.strandFirst.size();

        if (!sp.ties.empty()) {   // brushed to a tie the hair lies in locks: spots next to each other differ in shade, one spot does not
            struct Cell { double n = 0, sum = 0, sq = 0; };
            std::map<std::array<int, 3>, Cell> cells;
            bool finite = true;
            for (size_t s = 0; s < nS; ++s)
                for (uint32_t k = 0; k < g.strandCount[s]; ++k) {
                    const vec3& p = g.pos[g.strandFirst[s] + k];
                    finite = finite && std::isfinite(p.x + p.y + p.z);
                    vec3 n;
                    if (g.strandVellus[s] || p.y < H.C.y || H.sdf(p, n) > 0.02f) continue;
                    const double v = g.vertShade[g.strandFirst[s] + k] & 0x7F;
                    Cell& c = cells[{int(std::floor(p.x / 0.005f)), int(std::floor(p.y / 0.005f)), int(std::floor(p.z / 0.005f))}];
                    c.n += 1; c.sum += v; c.sq += v * v;
                }
            double m = 0, mq = 0, in = 0, n = 0;
            for (const auto& [at, c] : cells) if (c.n >= 6) { const double a = c.sum / c.n; m += a; mq += a * a; in += c.sq / c.n - a * a; n += 1; }
            const double between = std::sqrt(std::max(0.0, mq / n - m / n * (m / n))), within = std::sqrt(in / n);
            CHECK(finite, "(no broken point)");
            CHECK(n > 200 && between > 6.0 && within < 1.2 * between, "(shade differs by %.1f from spot to spot, %.1f inside a spot, %.0f spots)", between, within, n);
            // locks that slipped out of the tie hang beside the face in smooth bends, on both sides, and are not cut off at the ear
            StyleSpec slipped = sp;
            slipped.faceStrands = 0.5f; slipped.faceStrandsCm = 16.0f;
            GroomSettings full;                                       // (8000 strands leave too few of them to judge)
            const Groom lg = generateGroom(H, slipped, full);
            size_t left = 0, right = 0, bends = 0, corners = 0;
            for (size_t s = 0; s < lg.strandFirst.size(); ++s) {
                const vec3* p = &lg.pos[lg.strandFirst[s]];
                const uint32_t c = lg.strandCount[s];
                if (lg.strandVellus[s] || c < 4 || p[0].z < H.C.z + 0.008f || p[c - 1].z < H.C.z - 0.03f || p[c - 1].y > H.C.y - 0.06f) continue;
                ++(p[0].x > H.C.x ? left : right);
                for (uint32_t k = 1; k + 1 < c; ++k) {
                    ++bends;
                    corners += glm::dot(glm::normalize(p[k] - p[k - 1]), glm::normalize(p[k + 1] - p[k])) < 0.94f;   // 20 degrees
                }
            }
            CHECK(left >= 5 && right >= 5, "(%zu and %zu loose hairs reach below the cheek)", left, right);
            CHECK(corners * 50 < bends, "(%zu corners in %zu bends)", corners, bends);
            auto looseHairs = [&](float thick) {
                StyleSpec v = slipped;
                v.faceStrandsThick = thick;
                const Groom q = generateGroom(H, v, full);
                size_t c = 0;
                for (size_t s = 0; s < q.strandFirst.size(); ++s) {
                    const vec3 a = q.pos[q.strandFirst[s]], b = q.pos[q.strandFirst[s] + q.strandCount[s] - 1];
                    c += !q.strandVellus[s] && a.z > H.C.z + 0.008f && b.z > H.C.z - 0.03f && b.y < H.C.y - 0.06f;
                }
                return c;
            };
            const size_t thin = looseHairs(0.0f), thick = looseHairs(1.0f);
            CHECK(thin >= 2 && thick > 2 * thin, "(%zu loose hairs at the thinnest, %zu at the thickest)", thin, thick);
            // a fanned bun: a ring with a hollow in the middle
            StyleSpec bun = sp;
            bun.ties[0].kind = TieKind::Bun; bun.ties[0].bunRadiusCm = 4.5f; bun.ties[0].bunFan = true; bun.ties[0].elevationDeg = -10.0f; bun.ties[0].azimuthDeg = 180.0f;
            const Groom bg = generateGroom(H, bun, gs);
            vec3 bn;
            const vec3 A = H.surfacePoint(180.0f, -10.0f, bun.ties[0].liftMm * 1e-3f, &bn);
            std::vector<float> mid, ring;
            bool ok = true;
            for (const vec3& p : bg.pos) {
                ok = ok && std::isfinite(p.x + p.y + p.z);
                const vec3 d = p - A;
                const float h = glm::dot(d, bn), r = glm::length(d - bn * h);
                if (h > 0.0f && r < 0.006f) mid.push_back(h);
                if (h > 0.0f && r > 0.018f && r < 0.030f) ring.push_back(h);
            }
            CHECK(ok && mid.size() > 50 && ring.size() > 500, "(%zu points in the middle, %zu on the ring)", mid.size(), ring.size());
            if (mid.size() > 50 && ring.size() > 500) {
                auto top = [](std::vector<float>& v) { std::nth_element(v.begin(), v.begin() + long(v.size() * 9 / 10), v.end()); return v[v.size() * 9 / 10]; };
                const float hm = top(mid), hr = top(ring);
                CHECK(hr > hm + 0.006f, "(the ring stands %.0f mm, the middle %.0f mm off the head)", 1e3f * hr, 1e3f * hm);
            }
            StyleSpec dark = sp, fair = sp, loose = sp;
            dark.eumelanin = 9.0f; fair.eumelanin = 1.0f; loose.eumelanin = 9.0f; loose.ties.clear();
            CHECK(Groomer::combGloss(dark) > 1.4f && Groomer::combGloss(fair) == 1.0f && Groomer::combGloss(loose) == 1.0f, "(only dark tied hair is glossier)");
        }
        if (sp.ties.empty()) {   // the comb: no wings beside the head, ears free, front hair combed back and not along the hairline
            const auto& e = H.anat.earL;
            const float earOut = std::max(std::abs(float(e.bmax.x) - H.C.x), std::abs(float(e.bmin.x) - H.C.x));
            size_t wing = 0, atEar = 0, onEar = 0, pts = 0, front = 0, sideways = 0;
            for (size_t s = 0; s < nS; ++s) {
                const uint32_t a = g.strandFirst[s], n = g.strandCount[s];
                for (uint32_t k = 0; k < n; ++k) {
                    const vec3& p = g.pos[a + k];
                    ++pts;
                    if (p.y < float(e.bmax.y) + 0.01f && p.y > H.chinY) { ++atEar; wing += std::abs(p.x - H.C.x) > earOut + 0.020f; onEar += H.onAuricle(p); }
                }
                const vec3 r = g.pos[a], d = g.pos[a + std::min(n - 1, 4u)] - r;
                if (sp.flow == FlowMode::SweptBack && r.z > H.C.z + 0.055f && r.y > H.C.y + 0.03f && !g.strandVellus[s] && glm::length(d) > 1e-4f) { ++front; sideways += std::abs(glm::normalize(d).x) > 0.75f; }
            }
            CHECK(wing < atEar / 50, "(%zu of %zu points at ear height stand off the head)", wing, atEar);
            CHECK(onEar < atEar / 200, "(%zu points on the ear)", onEar);
            if (sp.flow == FlowMode::SweptBack) CHECK(front > 50 && sideways * 12 < front, "(%zu of %zu front hairs run sideways)", sideways, front);
        }

        HairSim sim;
        sim.init(g, &H);
        sim.reset(I);
        sim.alwaysAudit = true;
        SimParams P;
        P.workerThreads = 2;
        float t = 0.0f, stretch = 0.0f;
        auto go = [&](const mat4& M, float dt) { t += dt; sim.setBody(glm::inverse(M)); sim.step(dt, M, P, t); stretch = std::max(stretch, sim.stats.maxStretch); };
        auto away = [&](const mat4& M, float* most = nullptr) {   // mean distance from the combed place, metres
            double m = 0.0;
            float mx = 0.0f;
            const auto& x = sim.positions();
            for (size_t i = 0; i < x.size(); ++i) { const float d = glm::length(x[i] - vec3(M * glm::vec4(g.guideRest[i], 1.0f))); m += d; mx = std::max(mx, d); }
            if (most) *most = mx;
            return float(m / double(x.size()));
        };
        for (int i = 0; i < 20; ++i) go(I, 0.05f);
        CHECK(away(I) < 0.0008f, "(at rest %.2f mm)", 1e3f * away(I));

        float swing = 0.0f;   // shaking the head
        mat4 M = I;
        for (int i = 1; i <= 25; ++i) { M = turn(40.0f * std::sin(float(i) * 0.25f), 0, 0); go(M, 0.05f); swing = std::max(swing, away(M)); }
        CHECK(swing > 0.004f && swing < 0.06f, "(moves %.1f mm)", 1e3f * swing);
        // neighbours stay together: a point and the mean of the guides around it
        {
            const auto& x = sim.positions();
            const int m = g.M, nG = int(g.guideGroup.size());
            double apart = 0.0; int cnt = 0;
            for (int a = 0; a < nG; a += 5) for (int b = 0; b < nG; ++b) {
                const size_t ia = size_t(a) * m + m / 2, ib = size_t(b) * m + m / 2;
                const float r0 = glm::length(g.guideRest[ia] - g.guideRest[ib]);
                if (a == b || r0 > 0.012f || g.guideGroup[a] != g.guideGroup[b]) continue;
                apart += std::max(0.0f, glm::length(x[ia] - x[ib]) - r0); ++cnt;
            }
            CHECK(cnt == 0 || apart / cnt < 0.004, "(neighbours drift %.2f mm)", 1e3 * apart / std::max(1, cnt));
        }
        for (int i = 0; i < 70; ++i) go(I, 0.05f);
        CHECK(away(I) < 0.0045f && sim.movingShare() < 0.02f, "(back to %.2f mm, %.1f%% still moving)", 1e3f * away(I), 100.0f * sim.movingShare());

        float fly = 0.0f;     // running: 10 cm up and down three times a second, at an uneven 12 to 20 frames a second
        double time = 0.0;
        for (int i = 0; i < 30; ++i) {
            const float dt = i % 3 ? 0.05f : 0.083f;
            time += dt;
            M = glm::translate(I, vec3(0.0f, 0.05f * float(std::sin(time * 18.85)), 0.0f)) * turn(0, 5.0f * float(std::sin(time * 18.85)), 0);
            go(M, dt);
            fly = std::max(fly, away(M));
        }
        CHECK(fly < 0.05f, "(running lifts it %.1f mm)", 1e3f * fly);

        for (int i = 1; i <= 60; ++i) { M = turn(0, 60.0f * std::min(1.0f, float(i) / 12.0f), 0); go(M, 0.05f); }   // bowing: long hair falls down
        double down = 0.0;
        const auto& x = sim.positions();
        const int nG = int(g.guideGroup.size());
        for (int gi = 0; gi < nG; ++gi) down += vec3(M * glm::vec4(g.guideRest[size_t(gi + 1) * g.M - 1], 1.0f)).y - x[size_t(gi + 1) * g.M - 1].y;
        CHECK(down / nG > 0.01, "(the ends hang %.0f mm lower than stiff hair would)", 1e3 * down / nG);

        if (sim.reachesTorso()) {   // a back that stands out 5 cm further than the generic bust, under a loose shirt
            std::vector<vec3> skin, cloth;
            const vec3 top = sim.torsoTop();
            for (int y = 0; y < 60; ++y)
                for (int a = 0; a < 120; ++a) {
                    const float th = 6.2831853f * float(a) / 120.0f, r = 0.07f + 0.09f * std::min(1.0f, float(y) / 12.0f);
                    const vec3 d(std::sin(th), 0.0f, std::cos(th)), c = top - vec3(0.0f, 0.0085f * float(y), 0.0f);
                    skin.push_back(c + d * r);
                    cloth.push_back(c + d * (r + 0.02f));
                    if (a < 6) cloth.push_back(c + d * (r + 0.20f));   // a sleeve far off is no wall
                }
            sim.surface.build(skin, cloth, I, top);
            sim.surface.place(I);
            vec3 n;
            const float in = sim.surface.dist(top + vec3(0.0f, -0.30f, -0.15f), n);
            CHECK(std::abs(in + 0.033f) < 0.003f && n.z < -0.98f, "(3 cm under the shirt reads %.1f mm)", 1e3f * in);
            const float fwd = sim.surface.dist(top + vec3(0.0f, -0.30f, 0.25f), n);
            CHECK(std::abs(fwd - 0.067f) < 0.004f, "(the far sleeve is ignored: %.1f mm)", 1e3f * fwd);
            CHECK(sim.surface.dist(top + vec3(0.0f, 0.02f, -0.02f), n) > 0.5f, "(nothing above the shoulders)");
            for (int i = 0; i < 30; ++i) go(I, 0.05f);
            size_t under = 0, below = 0;
            for (const vec3& q : sim.positions()) if (q.y < top.y - 0.05f) { ++below; under += sim.surface.dist(q, n) < -0.001f; }
            CHECK((below > 100 || std::string(name) == "medium_flow") && under * 100 <= below, "(%zu of %zu points under the shirt)", under, below);
            sim.surface.on = false;
        }

        go(glm::translate(I, vec3(1.0f, 0, 0)), 0.05f);       // put somewhere else: arrives with the head
        CHECK(away(glm::translate(I, vec3(1.0f, 0, 0))) < 1e-4f, "(placed anew)");
        CHECK(stretch < 0.01f, "(longest stretch %.4f)", stretch);
    }
    {   // a groom combed closer to the skin and the ear than hair falls by itself still rests as combed, and comes back
        const StyleSpec sp = style("long_straight_layered");
        GroomSettings gs;
        gs.targetStrands = 8000;
        Groom g = generateSettledGroom(H, sp, gs);
        size_t close = 0;
        for (size_t gi = 0; gi < g.guideGroup.size(); ++gi)
            for (int k = g.guidePinned[gi]; k < g.M; ++k) {
                vec3 n, &q = g.guideRest[gi * size_t(g.M) + size_t(k)];
                const float d = H.sdf(q, n);
                if (d < 0.012f) { q -= n * (d + 0.001f); ++close; }
            }
        HairSim sim;
        sim.init(g, &H);
        sim.reset(I);
        SimParams P;
        P.workerThreads = 2;
        float t = 0.0f;
        auto off = [&] { float mx = 0.0f; for (size_t i = 0; i < g.guideRest.size(); ++i) mx = std::max(mx, glm::length(sim.positions()[i] - g.guideRest[i])); return mx; };
        for (int i = 0; i < 30; ++i) sim.step(0.05f, I, P, t += 0.05f);
        CHECK(close > 1000 && off() < 0.0005f, "(hand-combed close to the skin: moves %.2f mm at rest, %zu points)", 1e3f * off(), close);
    }
    std::printf("%d failed\n", gFails);
    return gFails ? 1 : 0;
}
