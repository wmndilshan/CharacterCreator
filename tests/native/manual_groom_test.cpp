// Manual (guide-driven) groom core: guides -> interpolated strands -> modifier stack -> fbh::Groom, the GPU-preview
// driver binding, painting, sculpting and the document format. Runs on an analytic sphere "head" (no assets needed).
#include "fbhair/ManualGroom.hpp"
#include "fbhair/HairSim.hpp"

#include <cstdio>
#include <cstdlib>
#include <string>

static int gFails = 0;
#define CHECK(cond, ...)                                                   \
    do {                                                                   \
        if (!(cond)) {                                                     \
            std::printf("FAIL %s:%d  %s  ", __FILE__, __LINE__, #cond);    \
            std::printf(__VA_ARGS__);                                      \
            std::printf("\n");                                             \
            ++gFails;                                                      \
        }                                                                  \
    } while (0)

static constexpr float kR = 0.1f;

static std::shared_ptr<fbh::GroomSurface> sphere(int nLat = 48, int nLon = 96) {
    auto S = std::make_shared<fbh::GroomSurface>();
    for (int i = 0; i <= nLat; ++i) {
        const float th = fbh::kPi * float(i) / float(nLat);
        for (int j = 0; j < nLon; ++j) {
            const float ph = 2.0f * fbh::kPi * float(j) / float(nLon);
            const glm::vec3 n(std::sin(th) * std::sin(ph), std::cos(th), std::sin(th) * std::cos(ph));
            S->V.push_back(n * kR);
            S->N.push_back(n);
        }
    }
    for (int i = 0; i < nLat; ++i)
        for (int j = 0; j < nLon; ++j) {
            const uint32_t a = uint32_t(i * nLon + j), b = uint32_t(i * nLon + (j + 1) % nLon);
            const uint32_t c = uint32_t((i + 1) * nLon + j), d = uint32_t((i + 1) * nLon + (j + 1) % nLon);
            S->T.push_back(glm::uvec3(a, c, b));
            S->T.push_back(glm::uvec3(b, c, d));
        }
    S->C = glm::vec3(0.0f);
    S->sdf = [](const glm::vec3& p, glm::vec3& g) {
        const float l = glm::length(p);
        g = l > 1e-9f ? p / l : glm::vec3(0, 1, 0);
        return l - kR;
    };
    S->finalize();
    for (size_t t = 0; t < S->T.size(); ++t) S->triScalp[t] = S->triCent[t].y > -0.02f ? 1 : 0;   // upper sphere = scalp
    return S;
}

static fbh::GuideCurve guideAt(const fbh::GroomSurface& S, float az, float el, const std::string& flow, float lenCm, int cvs = 10) {
    fbh::GuideCurve g;
    glm::vec3 p, n;
    if (!S.surfacePoint(az, el, p, n)) return g;
    glm::vec3 d;
    fbh::flowDirection(S, flow, p, n, d);
    g.cv = fbh::growGuide(S, p, n, d, lenCm * 0.01f, cvs);
    g.n = n;
    return g;
}

static float meanTipSpread(const fbh::Groom& g, const std::vector<int>& strands) {
    glm::vec3 c(0.0f);
    for (int s : strands) c += g.pos[g.strandFirst[size_t(s)] + g.strandCount[size_t(s)] - 1];
    c /= float(std::max<size_t>(1, strands.size()));
    float acc = 0.0f;
    for (int s : strands) acc += glm::length(g.pos[g.strandFirst[size_t(s)] + g.strandCount[size_t(s)] - 1] - c);
    return acc / float(std::max<size_t>(1, strands.size()));
}

int main() {
    auto Sp = sphere();
    const fbh::GroomSurface& S = *Sp;

    // ---- surface helpers
    {
        glm::vec3 p, n;
        CHECK(S.surfacePoint(0.0f, 30.0f, p, n), "surfacePoint");
        CHECK(std::abs(glm::length(p) - kR) < 1e-3f, "surface point radius %f", glm::length(p));
        CHECK(glm::dot(n, glm::normalize(p)) > 0.99f, "normal");
        glm::vec3 hp, hn;
        CHECK(S.raycast(glm::vec3(0, 0, 1), glm::vec3(0, 0, -1), hp, hn) && std::abs(hp.z - kR) < 1e-3f, "raycast front hit z=%f", hp.z);
    }

    // ---- guides grown on the sphere stay outside it and have the requested length
    {
        auto g = guideAt(S, 30.0f, 40.0f, "down", 20.0f, 12);
        CHECK(g.cv.size() == 12, "cv count %zu", g.cv.size());
        CHECK(std::abs(fbh::polyLength(g.cv) - 0.2f) < 2e-3f, "guide length %f", fbh::polyLength(g.cv));
        float minD = 1e9f;
        for (size_t k = 1; k < g.cv.size(); ++k) minD = std::min(minD, glm::length(g.cv[k]) - kR);
        CHECK(minD > 0.0f, "guide inside sphere by %f", minD);
        CHECK(g.cv.back().y < g.cv.front().y - 0.05f, "guide falls (tip y %f root y %f)", g.cv.back().y, g.cv.front().y);
    }

    // ---- a scalp description built from 8 guides (screenshot workflow: guides on a sphere -> generated primitives)
    fbh::ManualGroomDoc doc;
    doc.name = "sphere_test";
    {
        auto d = fbh::makeDescription(fbh::DescKind::Scalp, "Character_desc", "Hair_coll");
        d.modifiers.clear();
        d.density = 30.0f;
        for (int i = 0; i < 8; ++i) d.guides.push_back(guideAt(S, -150.0f + 40.0f * float(i), 45.0f, "down", 18.0f, 10));
        doc.descs.push_back(d);
    }
    auto R0 = fbh::buildManualGroom(S, doc);
    const fbh::Groom& g0 = R0.groom;
    CHECK(g0.manual, "manual flag");
    CHECK(g0.stats.strands > 500, "strands %d", g0.stats.strands);
    CHECK(g0.stats.guides > 10, "drivers %d", g0.stats.guides);
    CHECK(int(g0.guideRest.size()) == g0.stats.guides * g0.M, "guide rest size");
    CHECK(g0.guideStrandBegin.size() == size_t(g0.stats.guides) + 1 && g0.guideStrandBegin.back() == uint32_t(g0.stats.strands), "strand ranges");
    CHECK(g0.stats.penetratingPoints == 0, "penetrating points %d", g0.stats.penetratingPoints);
    CHECK(g0.ptWidth.size() == g0.pos.size() && g0.gParam.size() == g0.pos.size() && g0.u.size() == g0.pos.size(), "per-point arrays");
    {
        // density: strands ~ density * eligible area (upper sphere above y=-0.02: 2*pi*R*(R+0.02) = 754 cm^2)
        const float expect = 30.0f * 2.0f * fbh::kPi * 10.0f * 12.0f;
        CHECK(std::abs(float(g0.stats.strands) - expect) < 0.1f * expect, "strand count %d vs %f", g0.stats.strands, expect);
        // the eligible area without generating equals the build's; requested / generated / kept are reported apart
        const float a0 = fbh::eligibleAreaCm2(S, doc.descs[0]);
        CHECK(!R0.descStats.empty() && std::abs(a0 - R0.descStats[0].areaCm2) < 1e-3f * a0, "eligible area %f vs build %f", a0,
              R0.descStats.empty() ? 0.0f : R0.descStats[0].areaCm2);
        CHECK(!R0.descStats.empty() && R0.descStats[0].requested == int(std::lround(30.0 * double(a0))) &&
              R0.descStats[0].strands == std::min(R0.descStats[0].requested, doc.descs[0].maxStrands) &&
              R0.descStats[0].kept == g0.stats.strands, "requested %d generated %d kept %d", R0.descStats.empty() ? 0 : R0.descStats[0].requested,
              R0.descStats.empty() ? 0 : R0.descStats[0].strands, R0.descStats.empty() ? 0 : R0.descStats[0].kept);
        {   // a point budget below the groom drops strands: kept < generated, and it is reported
            auto tight = doc;
            tight.pointBudget = int(g0.pos.size() / 2);
            auto Rt = fbh::buildManualGroom(S, tight);
            bool warned = false;
            for (const auto& w : Rt.warnings) warned = warned || w.find("point budget: kept") != std::string::npos;
            CHECK(!Rt.descStats.empty() && Rt.descStats[0].kept < Rt.descStats[0].strands && Rt.groom.stats.clampedByBudget > 0 && warned,
                  "budget drop reported: kept %d of %d", Rt.descStats.empty() ? 0 : Rt.descStats[0].kept, Rt.descStats.empty() ? 0 : Rt.descStats[0].strands);
        }
        // strands sorted by driver, every strand bound to its driver range
        bool sorted = true;
        for (size_t s = 1; s < g0.strandGuide.size(); ++s) sorted = sorted && g0.strandGuide[s] >= g0.strandGuide[s - 1];
        CHECK(sorted, "strands sorted by driver");
        // width ramp: tip width = width * ramp(1)
        const size_t s = 0;
        const size_t tip = g0.strandFirst[s] + g0.strandCount[s] - 1;
        CHECK(std::abs(g0.ptWidth[tip] / g0.strandWidth[s] - 0.15f) < 0.02f, "tip width ratio %f", g0.ptWidth[tip] / g0.strandWidth[s]);
        // every strand roughly the guides' length
        float meanL = 0.0f;
        for (size_t t = 0; t < g0.strandFirst.size(); ++t) {
            std::vector<glm::vec3> P(g0.pos.begin() + g0.strandFirst[t], g0.pos.begin() + g0.strandFirst[t] + g0.strandCount[t]);
            meanL += fbh::polyLength(P);
        }
        meanL /= float(g0.strandFirst.size());
        CHECK(std::abs(meanL - 0.18f) < 0.02f, "mean strand length %f", meanL);
    }

    // ---- interpolation reproduces a guide at its own root
    {
        const auto Gs = fbh::makeGuideSet(doc.descs[0], S, 10);
        const auto& g = doc.descs[0].guides[3];
        const auto W = fbh::interpWeights(Gs, g.cv[0], g.n, 0);
        std::vector<glm::vec3> c;
        fbh::interpolateShape(Gs, W, g.cv[0], g.n, 1.0f, c);
        float err = 0.0f;
        const auto gr = fbh::resampleByArc(g.cv, 10);
        for (size_t k = 0; k < c.size(); ++k) err = std::max(err, glm::length(c[k] - gr[k]));
        CHECK(err < 1e-3f, "guide reproduction error %f m", err);
    }

    // ---- GPU-preview binding: unchanged guides give the built driver curves; edits move them; topology edits invalidate
    {
        std::vector<glm::vec3> cur;
        CHECK(fbh::manualDriverCurves(S, doc, R0.binding, cur), "driver curves");
        float err = 0.0f, rootErr = 0.0f;
        for (size_t i = 0; i < cur.size(); ++i) err = std::max(err, glm::length(cur[i] - g0.guideRest[i]));
        for (int gi = 0; gi < g0.stats.guides; ++gi) rootErr = std::max(rootErr, glm::length(cur[size_t(gi * g0.M)] - g0.guideRest[size_t(gi * g0.M)]));
        CHECK(rootErr < 1e-6f, "driver roots %f", rootErr);
        CHECK(err < 1e-5f, "unedited driver preview vs build %f m", err);
        auto doc2 = doc;
        fbh::sculptGuides(S, doc2.descs[0], doc2.descs[0].guides[0].cv[0], 0.05f, fbh::GuideBrush::Comb, glm::vec3(0.0f, 0.0f, 0.08f), 1.0f, false);
        std::vector<glm::vec3> moved;
        CHECK(fbh::manualDriverCurves(S, doc2, R0.binding, moved), "driver curves after comb");
        float mv = 0.0f;
        for (size_t i = 0; i < moved.size(); ++i) mv = std::max(mv, glm::length(moved[i] - cur[i]));
        CHECK(mv > 0.01f, "comb moved drivers by %f", mv);
        doc2.descs[0].guides.push_back(doc2.descs[0].guides[0]);
        CHECK(!fbh::manualDriverCurves(S, doc2, R0.binding, moved), "binding must reject a changed guide count");

        // HairSim::poseTo turns the driver frames with the edited curves (what the GPU skinning reads)
        fbh::HairSim sim;
        sim.init(g0, nullptr);
        sim.reset(glm::mat4(1.0f));
        CHECK(sim.poseTo(cur, glm::mat4(1.0f)), "poseTo");
        float fe = 0.0f;
        for (size_t i = 0; i < sim.outFrames().size(); ++i) fe = std::max(fe, 1.0f - std::abs(glm::dot(sim.outFrames()[i], g0.guideRestFrame[i])));
        CHECK(fe < 1e-3f, "frames at rest pose differ %f", fe);
        CHECK(sim.poseTo(moved.size() == cur.size() ? moved : cur, glm::mat4(1.0f)), "poseTo moved");
    }

    // ---- region map keeps a parting: left guides comb left, right guides comb right; no strand crosses
    {
        fbh::ManualGroomDoc rd;
        auto d = fbh::makeDescription(fbh::DescKind::Scalp, "Part_desc", "Hair_coll");
        d.modifiers.clear();
        d.density = 20.0f;
        // a centre parting: guide rows just either side of the mid line, combed away from it
        // sparse guides: a strand near the parting has neighbours on both sides, so only the region map keeps it clean
        for (int i = 0; i < 2; ++i)
            for (float az : {-45.0f, 45.0f, 135.0f, 225.0f}) {
                const float side = (az > 0.0f && az < 180.0f) ? 1.0f : -1.0f;   // +x = subject's left
                auto gc = guideAt(S, az > 180.0f ? az - 360.0f : az, 45.0f + 15.0f * float(i), side > 0 ? "left" : "right", 12.0f, 8);
                d.guides.push_back(gc);
            }
        rd.descs.push_back(d);
        // strands rooted near the parting (|x| < 2 cm): mean sideways travel away from the mid line
        auto travel = [&](const fbh::Groom& g, int& crossed, int& n) {
            float acc = 0.0f;
            crossed = n = 0;
            for (size_t s = 0; s < g.strandFirst.size(); ++s) {
                const glm::vec3 r = g.pos[g.strandFirst[s]], t = g.pos[g.strandFirst[s] + g.strandCount[s] - 1];
                // skip the one-triangle band at the mid line: a per-vertex region map resolves the parting to a triangle
                if (std::abs(r.x) > 0.02f || std::abs(r.x) < 0.006f || r.y < 0.04f) continue;
                const float away = (r.x > 0.0f ? 1.0f : -1.0f) * (t.x - r.x);
                acc += away;
                n++;
                if (away < 0.0f) crossed++;
            }
            return acc / float(std::max(1, n));
        };
        auto Rno = fbh::buildManualGroom(S, rd);
        fbh::regionSplitX(S, rd.descs[0], 0.0f);
        auto Rr = fbh::buildManualGroom(S, rd);
        int cNo, nNo, cR, nR;
        const float tNo = travel(Rno.groom, cNo, nNo), tR = travel(Rr.groom, cR, nR);
        CHECK(nR > 100 && cR == 0, "parting with regions: %d of %d strands crossed the mid line", cR, nR);
        CHECK(tR > tNo + 0.01f, "regions keep the parting: travel %f m vs %f m without (%d crossed)", tR, tNo, cNo);
    }

    // ---- modifiers: clump tightens tips, cut shortens, curl lengthens the path, noise displaces
    {
        auto withMods = [&](std::vector<fbh::GroomModifier> mods) {
            fbh::ManualGroomDoc d2 = doc;
            d2.descs[0].modifiers = mods;
            d2.descs[0].cvCount = 24;
            return fbh::buildManualGroom(S, d2);
        };
        auto base = withMods({});
        auto clump = fbh::makeModifier(fbh::ModType::Clump, "Clumping1");
        clump.clump = 1.0f;
        clump.clumpScale = fbh::Ramp{{0.0f, 1.0f}, {1.0f, 0.0f}};
        clump.clumpVariance = 0.0f;
        clump.clumpDensity = 0.4f;
        auto rc = withMods({clump});
        // clumping gathers tips: mean distance from a tip to its nearest other tip drops
        auto spread = [&](const fbh::Groom& g) {
            std::vector<glm::vec3> tips;
            for (size_t s = 0; s < g.strandFirst.size(); ++s) tips.push_back(g.pos[g.strandFirst[s] + g.strandCount[s] - 1]);
            float acc = 0.0f; int n = 0;
            for (size_t i = 0; i < tips.size(); i += 37) {
                float best = 1e9f;
                for (size_t j = 0; j < tips.size(); ++j) if (j != i) best = std::min(best, glm::length(tips[j] - tips[i]));
                acc += best; n++;
            }
            return acc / float(std::max(1, n));
        };
        CHECK(spread(rc.groom) < 0.8f * spread(base.groom), "clump tip spread %f vs %f", spread(rc.groom), spread(base.groom));
        auto cut = fbh::makeModifier(fbh::ModType::Cut, "Cut1");
        cut.cutAmount = 0.3f;
        cut.cutRandom = 0.0f;
        auto rcut = withMods({cut});
        auto meanLen = [](const fbh::Groom& g) {
            float a = 0.0f;
            for (size_t t = 0; t < g.strandFirst.size(); ++t) {
                std::vector<glm::vec3> P(g.pos.begin() + g.strandFirst[t], g.pos.begin() + g.strandFirst[t] + g.strandCount[t]);
                a += fbh::polyLength(P);
            }
            return a / float(std::max<size_t>(1, g.strandFirst.size()));
        };
        CHECK(std::abs(meanLen(rcut.groom) / meanLen(base.groom) - 0.7f) < 0.03f, "cut length ratio %f", meanLen(rcut.groom) / meanLen(base.groom));
        auto curl = fbh::makeModifier(fbh::ModType::Curl, "Curl1");
        curl.curlRadiusMm = 4.0f;
        curl.curlCount = 5.0f;
        auto rcurl = withMods({curl});
        CHECK(meanLen(rcurl.groom) > 1.1f * meanLen(base.groom), "curl path %f vs %f", meanLen(rcurl.groom), meanLen(base.groom));
        CHECK(rcurl.groom.stats.penetratingPoints == 0, "curl penetration %d", rcurl.groom.stats.penetratingPoints);
        auto noise = fbh::makeModifier(fbh::ModType::Noise, "Noise1");
        noise.magnitude = 1.0f;
        auto rn = withMods({noise});
        float dmax = 0.0f;
        // match strands by root position (trajectory-aware re-binding can move a modified strand to a neighbour driver)
        auto rootKey = [](const glm::vec3& p) {
            return (int64_t(std::llround(p.x * 1e5)) * 73856093LL) ^
                   (int64_t(std::llround(p.y * 1e5)) * 19349663LL) ^
                   (int64_t(std::llround(p.z * 1e5)) * 83492791LL);
        };
        std::unordered_map<int64_t, glm::vec3> baseTip;
        baseTip.reserve(base.groom.strandFirst.size());
        for (size_t t = 0; t < base.groom.strandFirst.size(); ++t)
            baseTip[rootKey(base.groom.pos[base.groom.strandFirst[t]])] =
                base.groom.pos[base.groom.strandFirst[t] + base.groom.strandCount[t] - 1];
        for (size_t t = 0; t < rn.groom.strandFirst.size(); ++t) {
            const auto it = baseTip.find(rootKey(rn.groom.pos[rn.groom.strandFirst[t]]));
            if (it == baseTip.end()) continue;
            const glm::vec3 a = rn.groom.pos[rn.groom.strandFirst[t] + rn.groom.strandCount[t] - 1];
            dmax = std::max(dmax, glm::length(a - it->second));
        }
        CHECK(dmax > 0.003f && dmax < 0.04f, "noise displacement %f", dmax);
    }

    // ---- density mask: painting zero over the back removes those roots
    {
        fbh::ManualGroomDoc md = doc;
        auto& d = md.descs[0];
        fbh::paintMask(S, d, glm::vec3(0, 0, 0), glm::vec3(0, 1, 0), 1.0f, 1.0f, fbh::PaintMode::Flood);
        for (size_t i = 0; i < S.V.size(); ++i) if (S.V[i].z < 0.0f) d.mask[i] = 0.0f;
        auto Rm = fbh::buildManualGroom(S, md);
        int back = 0;
        for (size_t s = 0; s < Rm.groom.strandFirst.size(); ++s) if (Rm.groom.pos[Rm.groom.strandFirst[s]].z < -0.008f) back++;   // one triangle straddles z = 0
        CHECK(back == 0, "%d roots in the erased area", back);
        CHECK(Rm.groom.stats.strands > 0.3f * g0.stats.strands && Rm.groom.stats.strands < 0.7f * g0.stats.strands,
              "masked strands %d vs %d", Rm.groom.stats.strands, g0.stats.strands);
        // brush paint: erase a disc
        auto d2 = doc.descs[0];
        glm::vec3 p, n;
        S.surfacePoint(0.0f, 30.0f, p, n);
        const int touched = fbh::paintMask(S, d2, p, n, 0.02f, 0.0f, fbh::PaintMode::Erase);
        CHECK(touched > 5 && d2.mask[size_t(S.nearestVertex(p))] < 0.05f, "erase brush touched %d", touched);
    }

    // ---- natural hairline prior: an unpainted scalp description grows inside it only; painting starts from it
    {
        fbh::GroomSurface S2 = S;
        S2.hairPrior.assign(S2.V.size(), 1.0f);
        for (size_t i = 0; i < S2.V.size(); ++i) if (S2.V[i].z > 0.0f) S2.hairPrior[i] = 0.0f;   // "face" side bald
        auto Rp = fbh::buildManualGroom(S2, doc);
        int front = 0;
        for (size_t s = 0; s < Rp.groom.strandFirst.size(); ++s) if (Rp.groom.pos[Rp.groom.strandFirst[s]].z > 0.008f) front++;
        CHECK(front == 0 && Rp.groom.stats.strands > 0.3f * g0.stats.strands, "prior: %d roots past the hairline, %d strands", front, Rp.groom.stats.strands);
        auto d3 = doc.descs[0];
        glm::vec3 p, n;
        S2.surfacePoint(180.0f, 20.0f, p, n);
        fbh::paintMask(S2, d3, p, n, 0.01f, 0.0f, fbh::PaintMode::Erase);
        const int fv = S2.nearestVertex(glm::vec3(0.0f, 0.0f, kR));
        CHECK(d3.mask.size() == S2.V.size() && d3.mask[size_t(fv)] < 0.01f, "painting starts from the prior (front %f)", d3.mask.empty() ? -1.0f : d3.mask[size_t(fv)]);
        fbh::GroomDescription brow = fbh::makeDescription(fbh::DescKind::Brows, "b", "c");
        CHECK(fbh::maskAt(S2, brow, size_t(fv)) == 1.0f, "the prior only applies to scalp descriptions");

        // a parting: a strand between a guide combed left and one combed right follows its own side; averaged, the
        // blend ran straight down through the head (the collision then dragged it into whatever surface was nearest
        // inside). Guides that agree are still blended.
        {
            fbh::GroomDescription dp = doc.descs[0];
            dp.guides = {guideAt(S, 8.0f, 50.0f, "left", 25.0f, 16), guideAt(S, -8.0f, 50.0f, "right", 25.0f, 16)};
            const auto Gp = fbh::makeGuideSet(dp, S, 24);
            glm::vec3 rp, rn;
            S.surfacePoint(0.5f, 50.0f, rp, rn);   // nearly midway: the two weights are close
            const auto Wp = fbh::interpWeights(Gp, rp, rn, 0);
            std::vector<glm::vec3> sp;
            fbh::interpolateShape(Gp, Wp, rp, rn, 1.0f, sp);
            float deepest = 1.0f;
            for (const auto& q : sp) { glm::vec3 gr; deepest = std::min(deepest, S.sdf(q, gr)); }
            CHECK(deepest > -0.004f && sp.back().x > 0.02f, "strand at a parting: deepest %.1f mm inside, tip x %.1f mm",
                  deepest * 1000.0f, sp.back().x * 1000.0f);
            dp.guides[1] = guideAt(S, -8.0f, 50.0f, "left", 25.0f, 16);
            const auto Ga = fbh::makeGuideSet(dp, S, 24);
            const auto Wa = fbh::interpWeights(Ga, rp, rn, 0);
            CHECK(Wa.n == 2 && Wa.w[0] > 0.2f && Wa.w[1] > 0.2f, "agreeing guides blend (%f, %f)", Wa.w[0], Wa.w[1]);
        }

        // a head with an inner surface (a cavity, like the orbits): a curve point that ends up deep inside is put back
        // next to its predecessor on the skin, not dragged to the cavity (the nearest surface from deep inside)
        {
            fbh::GroomSurface Sh = S;
            const glm::vec3 cav(0.0f, -0.02f, 0.045f);
            Sh.sdf = [cav](const glm::vec3& p, glm::vec3& g) {
                const float l = glm::length(p), lc = glm::length(p - cav);
                const float outer = l - kR, inner = 0.03f - lc;   // solid = inside the sphere and outside the cavity
                if (outer >= inner) { g = l > 1e-9f ? p / l : glm::vec3(0, 1, 0); return outer; }
                g = lc > 1e-9f ? (cav - p) / lc : glm::vec3(0, 1, 0);
                return inner;
            };
            // a strand leaving the back of the head, then diving inward in 5 mm steps toward the cavity (an interpolated
            // shape that cut through the head), then out again
            std::vector<glm::vec3> c = {glm::vec3(0.0f, 0.0f, -kR), glm::vec3(0.0f, 0.0f, -kR - 0.003f)};
            for (int k = 1; k <= 17; ++k) c.push_back(glm::vec3(0.0f, -0.0008f * float(k), -kR - 0.003f + 0.005f * float(k)));
            c.push_back(glm::vec3(0.0f, -0.03f, -kR - 0.01f));
            fbh::collideCurve(Sh, c, 0.001f);
            float worstSeg = 0.0f, nearCav = 1.0f, minR = 1.0f;
            for (size_t k = 1; k < c.size(); ++k) {
                if (k + 1 < c.size()) worstSeg = std::max(worstSeg, glm::length(c[k] - c[k - 1]));   // the dive's 5 mm steps
                nearCav = std::min(nearCav, glm::length(c[k] - cav));
                minR = std::min(minR, glm::length(c[k]));
            }
            CHECK(nearCav > 0.04f && minR > kR + 0.0005f && worstSeg < 0.0125f,
                  "a strand cutting through a head with an inner surface stays on the skin: %.1f mm from the cavity, "
                  "min radius %.1f mm, longest segment %.1f mm", nearCav * 1000.0f, minR * 1000.0f, worstSeg * 1000.0f);
        }

        // coarse mesh (triangles ~2.6 cm): inside a triangle that straddles the hairline the roots follow the interpolated
        // mask, so none lands past the 6 mm fade band (placed uniformly, the far corner of such a triangle grew hair
        // 1-2.6 cm down the "forehead"); the count is unchanged
        {
            auto Cp = sphere(12, 24);
            fbh::GroomSurface Sc = *Cp;
            Sc.hairSd.resize(Sc.V.size());
            Sc.hairPrior.resize(Sc.V.size());
            for (size_t i = 0; i < Sc.V.size(); ++i) {   // hairline at z = 0, the "face" (z > 0) bald
                Sc.hairSd[i] = -Sc.V[i].z;
                Sc.hairPrior[i] = fbh::hairPriorFromSd(Sc.hairSd[i]);
            }
            fbh::GroomDescription dc = doc.descs[0];
            dc.density = 40.0f;
            dc.maxStrands = 200000;
            dc.area = fbh::GenArea::Surface;
            std::mt19937 rng(5);
            float area = 0.0f;
            std::vector<std::string> warn;
            const auto roots = fbh::manual_detail::sampleRoots(Sc, dc, fbh::GuideSet{}, rng, area, warn);
            int deep = 0, past = 0;
            for (const auto& r : roots) { if (r.p.z > 0.0065f) deep++; if (r.p.z > 0.0f) past++; }
            const int expect = int(std::lround(double(dc.density) * area));
            CHECK(int(roots.size()) == std::min(expect, dc.maxStrands), "count kept: %zu roots for %d expected", roots.size(), expect);
            CHECK(deep == 0 && past > 0, "roots past the 6 mm hairline band on a coarse mesh: %d of %zu (in the band %d)", deep, roots.size(), past);
            CHECK(std::abs(fbh::eligibleAreaCm2(Sc, dc) - area) < 1e-3f * area, "eligible area matches the sampler (%f vs %f)",
                  fbh::eligibleAreaCm2(Sc, dc), area);
        }

        // hairline softness: fine short vellus hairs appear where the prior fades, none deep inside
        S2.hairPrior.assign(S2.V.size(), 1.0f);
        for (size_t i = 0; i < S2.V.size(); ++i) S2.hairPrior[i] = glm::smoothstep(-0.02f, 0.03f, -S2.V[i].z);   // soft edge band
        auto dh = doc;
        dh.descs[0].hairlineSoftness = 0.8f;
        auto Rh = fbh::buildManualGroom(S2, dh);
        int vel = 0, velDeep = 0;
        float velLen = 0.0f, allLen = 0.0f;
        for (size_t s = 0; s < Rh.groom.strandFirst.size(); ++s) {
            std::vector<glm::vec3> P(Rh.groom.pos.begin() + Rh.groom.strandFirst[s], Rh.groom.pos.begin() + Rh.groom.strandFirst[s] + Rh.groom.strandCount[s]);
            const float L = fbh::polyLength(P);
            allLen += L;
            if (Rh.groom.strandVellus[s]) { vel++; velLen += L; if (P[0].z < -0.04f) velDeep++; }
        }
        float velMax = 0.0f;
        for (size_t s = 0; s < Rh.groom.strandFirst.size(); ++s)
            if (Rh.groom.strandVellus[s])
                velMax = std::max(velMax, fbh::polyLength(std::vector<glm::vec3>(Rh.groom.pos.begin() + Rh.groom.strandFirst[s],
                                                                                 Rh.groom.pos.begin() + Rh.groom.strandFirst[s] + Rh.groom.strandCount[s])));
        CHECK(vel > 20 && velDeep == 0 && velLen / std::max(1, vel) < 0.35f * allLen / float(Rh.groom.strandFirst.size()),
              "hairline vellus %d (deep %d), mean length %f vs %f", vel, velDeep, velLen / std::max(1, vel), allLen / float(Rh.groom.strandFirst.size()));
        CHECK(velMax < 0.031f, "vellus hairs are short in absolute terms (longest %.1f mm)", velMax * 1000.0f);
        // scalp coverage layer: built for scalp descriptions, valid triangles, alpha 0..1, flow tangent to the skin
        CHECK(!Rh.groom.scalpPos.empty() && Rh.groom.scalpIdx.size() % 3 == 0 && Rh.groom.scalpSd.size() == Rh.groom.scalpPos.size(),
              "scalp layer %zu verts %zu idx", Rh.groom.scalpPos.size(), Rh.groom.scalpIdx.size());
        float maxDot = 0.0f;
        for (size_t v = 0; v < Rh.groom.scalpPos.size(); ++v) maxDot = std::max(maxDot, std::abs(glm::dot(Rh.groom.scalpFlow[v], Rh.groom.scalpNrm[v])));
        CHECK(maxDot < 0.05f, "scalp flow off the tangent plane %f", maxDot);
    }

    // ---- realism layers: volume, self-shadow, point reduction, frizz, curl period, new fields round trip
    {
        auto flat = doc;
        flat.descs[0].volumeMm = 0.0f;
        auto vol = doc;
        vol.descs[0].volumeMm = 10.0f;
        auto Rf = fbh::buildManualGroom(S, flat), Rv = fbh::buildManualGroom(S, vol);
        auto meanTipLift = [&](const fbh::Groom& g) {
            double a = 0.0;
            for (size_t s = 0; s < g.strandFirst.size(); ++s) a += glm::length(g.pos[g.strandFirst[s] + g.strandCount[s] / 2] - S.C);
            return a / double(std::max<size_t>(1, g.strandFirst.size()));
        };
        CHECK(meanTipLift(Rv.groom) > meanTipLift(Rf.groom) + 0.003, "volume: mid-strand radius %f vs %f", meanTipLift(Rv.groom), meanTipLift(Rf.groom));
        CHECK(Rv.groom.stats.penetratingPoints == 0, "volume penetration %d", Rv.groom.stats.penetratingPoints);
        int lo = 255, hi = 0;
        for (uint8_t v : Rf.groom.vertShade) { lo = std::min(lo, int(v)); hi = std::max(hi, int(v)); }
        CHECK(lo < 95 && hi > 105 && hi < 128, "self-shadow range %d..%d", lo, hi);
        {   // sleek hair (no noise / clump) at a high CV count: straight runs are reduced, the shape is kept
            auto sleek = flat;
            sleek.descs[0].modifiers.clear();
            sleek.descs[0].cvCount = 40;
            auto Rs = fbh::buildManualGroom(S, sleek);
            CHECK(float(Rs.groom.pos.size()) < 0.7f * float(Rs.groom.strandFirst.size()) * 40.0f,
                  "point reduction: %zu points for %zu strands", Rs.groom.pos.size(), Rs.groom.strandFirst.size());
        }
        auto fr = doc;
        auto fz = fbh::makeModifier(fbh::ModType::Frizz, "Frizz1");
        fz.frizzFraction = 0.3f;
        fz.flyawayFraction = 0.0f;
        fz.frizzMm = 3.0f;
        fr.descs[0].modifiers = {fz};
        auto nf = doc;
        nf.descs[0].modifiers.clear();
        auto Rfr = fbh::buildManualGroom(S, fr), Rnf = fbh::buildManualGroom(S, nf);
        int moved = 0;
        const size_t nS = std::min(Rfr.groom.strandFirst.size(), Rnf.groom.strandFirst.size());
        auto rKey = [](const glm::vec3& p) {
            return (int64_t(std::llround(p.x * 1e5)) * 73856093LL) ^
                   (int64_t(std::llround(p.y * 1e5)) * 19349663LL) ^
                   (int64_t(std::llround(p.z * 1e5)) * 83492791LL);
        };
        std::unordered_map<int64_t, glm::vec3> nfTip;
        nfTip.reserve(Rnf.groom.strandFirst.size());
        for (size_t t = 0; t < Rnf.groom.strandFirst.size(); ++t)
            nfTip[rKey(Rnf.groom.pos[Rnf.groom.strandFirst[t]])] =
                Rnf.groom.pos[Rnf.groom.strandFirst[t] + Rnf.groom.strandCount[t] - 1];
        for (size_t t = 0; t < Rfr.groom.strandFirst.size(); ++t) {
            const auto it = nfTip.find(rKey(Rfr.groom.pos[Rfr.groom.strandFirst[t]]));
            if (it == nfTip.end()) continue;
            const glm::vec3 a = Rfr.groom.pos[Rfr.groom.strandFirst[t] + Rfr.groom.strandCount[t] - 1];
            if (glm::length(a - it->second) > 0.0005f) moved++;
        }
        CHECK(moved > 0.2f * float(nS) && moved < 0.4f * float(nS), "frizz affected %d of %zu strands", moved, nS);
        auto cp = doc;
        auto cm = fbh::makeModifier(fbh::ModType::Curl, "Curl1");
        cm.curlRadiusMm = 4.0f;
        cm.curlPeriodCm = 2.0f;
        cp.descs[0].modifiers = {cm};
        cp.descs[0].cvCount = 60;
        CHECK(fbh::manualCurlPattern(cp) > 2.6f && fbh::manualCurlPattern(nf) == 1.0f, "curl class %f", fbh::manualCurlPattern(cp));
        {   // ~9 turns on 18 cm: 60 CVs is enough, 20 is under-sampled and the build says so
            auto warns = [&](int cvs) {
                auto c2 = cp;
                c2.descs[0].cvCount = cvs;
                const auto Rw = fbh::buildManualGroom(S, c2);
                for (const auto& w : Rw.warnings) if (w.find("under-sampled") != std::string::npos) return true;
                return false;
            };
            CHECK(!warns(60) && warns(20), "curl under-sampling warning (60 CVs: %d, 20 CVs: %d)", int(warns(60)), int(warns(20)));
        }
        auto j = fbh::docToJson(vol);
        j["descriptions"][0]["hairline_softness"] = 0.33;
        fbh::ManualGroomDoc back;
        std::string err;
        CHECK(fbh::docFromJson(j, back, err) && std::abs(back.descs[0].volumeMm - 10.0f) < 1e-5f && std::abs(back.descs[0].hairlineSoftness - 0.33f) < 1e-5f,
              "new fields round trip (%s)", err.c_str());
        nlohmann::json mj = fbh::modifierToJson(fz);
        fbh::GroomModifier fz2 = fbh::makeModifier(fbh::ModType::Frizz, "x");
        fbh::modifierFromJson(mj, fz2);
        CHECK(std::abs(fz2.frizzMm - 3.0f) < 1e-5f && std::abs(fz2.frizzFraction - 0.3f) < 1e-5f, "frizz json");
    }

    // ---- curl coherence: neighbouring strands coil together (ringlets) instead of each on its own phase (a net)
    {
        auto offsets = [](float coherence) {
            fbh::GroomModifier cm = fbh::makeModifier(fbh::ModType::Curl, "c");
            cm.curlRadiusMm = 5.0f;
            cm.curlPeriodCm = 2.0f;
            cm.curlCoherence = coherence;
            cm.curlGroupMm = 8.0f;
            std::vector<std::vector<glm::vec3>> P;
            std::vector<fbh::manual_detail::Root> R;
            for (int s = 0; s < 6; ++s) {   // six roots within 0.25 mm, inside a ringlet cell (8 mm)
                fbh::manual_detail::Root r;
                r.p = glm::vec3(0.0213f + 0.00005f * float(s), 0.0371f, 0.0157f);
                r.n = glm::vec3(0, 0, 1);
                R.push_back(r);
                std::vector<glm::vec3> c;
                for (int k = 0; k < 40; ++k) c.push_back(r.p + glm::vec3(0.0f, -0.2f * float(k) / 39.0f, 0.0f));
                P.push_back(c);
            }
            auto base = P;
            fbh::manual_detail::applyCurl(cm, P, R);
            int same = 0;   // strands whose helix offset follows strand 0's (mean mid/tip deviation < 0.2 mm)
            for (int s = 1; s < 6; ++s) {
                float dev = 0.0f;
                for (int k = 10; k < 40; ++k) dev += glm::length((P[size_t(s)][size_t(k)] - base[size_t(s)][size_t(k)]) - (P[0][size_t(k)] - base[0][size_t(k)]));
                if (dev / 30.0f < 0.0002f) same++;
            }
            return same;
        };
        const int locked = offsets(1.0f), loose = offsets(0.0f);
        CHECK(locked == 5 && loose == 0, "curl coherence: %d of 5 neighbours coil with strand 0 when locked, %d when independent", locked, loose);
        fbh::GroomModifier cj = fbh::makeModifier(fbh::ModType::Curl, "c");
        cj.curlCoherence = 0.3f;
        cj.curlGroupMm = 12.0f;
        fbh::GroomModifier cj2 = fbh::makeModifier(fbh::ModType::Curl, "c");
        fbh::modifierFromJson(fbh::modifierToJson(cj), cj2);
        CHECK(std::abs(cj2.curlCoherence - 0.3f) < 1e-5f && std::abs(cj2.curlGroupMm - 12.0f) < 1e-5f, "curl coherence json");
    }

    // ---- XGen-style expressions: rand(lo, hi) per strand; clumps from guides
    {
        glm::vec2 e;
        CHECK(fbh::parseRandExpr("rand(0.05, 0.09)", e) && std::abs(e.x - 0.05f) < 1e-6f && std::abs(e.y - 0.09f) < 1e-6f, "parse rand");
        CHECK(fbh::parseRandExpr(" rand( 2 ,1 ) ", e) && e.x == 1.0f && e.y == 2.0f, "parse rand, swapped bounds");
        CHECK(!fbh::parseRandExpr("rand(1)", e) && !fbh::parseRandExpr("rand(1,2)x", e) && !fbh::parseRandExpr("0.5", e) &&
              !fbh::parseRandExpr("rand(a,b)", e), "reject non-expressions");

        auto plain = doc;
        plain.descs[0].volumeMm = 0.0f;
        plain.descs[0].hairlineSoftness = 0.0f;
        auto rx = plain;
        rx.descs[0].expr.setRange("width_mm", glm::vec2(0.03f, 0.09f));
        rx.descs[0].expr.setRange("length_scale", glm::vec2(0.5f, 1.0f));
        auto Rp = fbh::buildManualGroom(S, plain), Rx = fbh::buildManualGroom(S, rx);
        auto ratio = [](const std::vector<float>& v) {
            auto mm = std::minmax_element(v.begin(), v.end());
            return v.empty() ? 0.0f : *mm.second / std::max(1e-9f, *mm.first);
        };
        auto lengths = [](const fbh::Groom& g) {
            std::vector<float> L;
            for (size_t s = 0; s < g.strandFirst.size(); ++s)
                L.push_back(fbh::polyLength(std::vector<glm::vec3>(g.pos.begin() + g.strandFirst[s], g.pos.begin() + g.strandFirst[s] + g.strandCount[s])));
            return L;
        };
        CHECK(ratio(Rp.groom.strandWidth) < 1.45f && ratio(Rx.groom.strandWidth) > 2.5f, "rand width: max/min %f (plain %f)",
              ratio(Rx.groom.strandWidth), ratio(Rp.groom.strandWidth));
        {   // same roots with and without the expression: each strand's length is scaled by its own draw in [0.5, 1]
            const auto Lx = lengths(Rx.groom), Lp = lengths(Rp.groom);
            // (collision moves a few strands: assert the distribution, not the extremes)
            int out = 0;
            std::vector<float> rs;
            for (size_t s = 0; s < std::min(Lx.size(), Lp.size()); ++s) { rs.push_back(Lx[s] / Lp[s]); if (rs.back() < 0.48f || rs.back() > 1.02f) out++; }
            std::sort(rs.begin(), rs.end());
            const float p1 = rs.empty() ? 0.0f : rs[rs.size() / 100], p50 = rs.empty() ? 0.0f : rs[rs.size() / 2], p99 = rs.empty() ? 0.0f : rs[rs.size() * 99 / 100];
            CHECK(Lx.size() == Lp.size() && out < int(rs.size() / 200) && p1 > 0.48f && p1 < 0.55f && std::abs(p50 - 0.75f) < 0.03f && p99 > 0.95f && p99 < 1.01f,
                  "rand length: per-strand scale p1 %f p50 %f p99 %f, %d outside", p1, p50, p99, out);
        }
        CHECK(Rx.groom.stats.penetratingPoints == 0, "rand groom penetration %d", Rx.groom.stats.penetratingPoints);

        // clump with use_guides: one clump per guide; at full clump down to the tip every tip joins its guide's clump
        auto cg = plain;
        auto cl = fbh::makeModifier(fbh::ModType::Clump, "Clumping1");
        cl.clump = 1.0f;
        cl.clumpVariance = 0.0f;
        cl.clumpScale = fbh::Ramp{{0.0f, 0.0f}, {1.0f, 0.0f}};
        cl.clumpUseGuides = true;
        cg.descs[0].modifiers = {cl};
        auto Rc = fbh::buildManualGroom(S, cg);
        std::vector<glm::vec3> tips;
        for (size_t s = 0; s < Rc.groom.strandFirst.size(); ++s) {
            const glm::vec3 t = Rc.groom.pos[Rc.groom.strandFirst[s] + Rc.groom.strandCount[s] - 1];
            bool seen = false;
            for (const auto& u : tips) if (glm::length(u - t) < 0.002f) { seen = true; break; }
            if (!seen) tips.push_back(t);
        }
        CHECK(Rc.groom.stats.strands > 100 && tips.size() <= cg.descs[0].guides.size() + 2, "clumps from guides: %zu tip clusters for %zu guides (%d strands)",
              tips.size(), cg.descs[0].guides.size(), Rc.groom.stats.strands);

        // JSON: expressions survive save / load and show as text
        auto mx = fbh::makeModifier(fbh::ModType::Noise, "n");
        fbh::modifierFromJson(nlohmann::json{{"magnitude_cm", "rand(0.2, 0.8)"}}, mx);
        const auto mj = fbh::modifierToJson(mx);
        CHECK(mx.expr.has("magnitude_cm") && std::abs(mx.magnitude - 0.5f) < 1e-5f && mj["magnitude_cm"] == "rand(0.2, 0.8)", "modifier expression json");
        fbh::modifierFromJson(nlohmann::json{{"magnitude_cm", 0.3}}, mx);
        CHECK(!mx.expr.has("magnitude_cm") && std::abs(mx.magnitude - 0.3f) < 1e-5f, "a number replaces the expression");
        rx.descs[0].modifiers = {cl};
        fbh::ManualGroomDoc back;
        std::string err;
        CHECK(fbh::docFromJson(fbh::docToJson(rx), back, err) && back.descs[0].expr.has("width_mm") && back.descs[0].expr.has("length_scale") &&
              [&] { glm::vec2 r; return back.descs[0].expr.range("width_mm", r) && std::abs(r.y - 0.09f) < 1e-5f; }() &&
              back.descs[0].modifiers[0].clumpUseGuides, "doc expression json (%s)", err.c_str());

        // ---- general expressions (GroomExpr): context variables, determinism, errors, non-finite results
        {
            auto ge = plain;
            fbh::ExprError xe;
            CHECK(ge.descs[0].expr.set("length_scale", "lerp(0.4, 1.0, root_v)", xe), "set general expression (%s)", xe.message.c_str());
            auto Rg = fbh::buildManualGroom(S, ge), Rg2 = fbh::buildManualGroom(S, ge);
            const auto Lg = lengths(Rg.groom), Lp = lengths(Rp.groom);
            // strands rooted higher up keep more of their length: rank correlation of root height and length ratio
            double sxy = 0.0, sx = 0.0, sy = 0.0, sxx = 0.0, syy = 0.0;
            const size_t n = std::min(Lg.size(), Lp.size());
            for (size_t s2 = 0; s2 < n; ++s2) {
                const double x = Rg.groom.pos[Rg.groom.strandFirst[s2]].y, y = Lg[s2] / std::max(1e-6f, Lp[s2]);
                sx += x; sy += y; sxy += x * y; sxx += x * x; syy += y * y;
            }
            const double cov = sxy / double(n) - sx * sy / double(n * n);
            const double corr = cov / std::sqrt(std::max(1e-18, (sxx / double(n) - sx * sx / double(n * n)) * (syy / double(n) - sy * sy / double(n * n))));
            CHECK(n > 100 && corr > 0.8, "length_scale = lerp(0.4, 1, root_v): root height vs kept length correlation %f", corr);
            CHECK(Rg.groom.pos == Rg2.groom.pos && Rg.groom.strandWidth == Rg2.groom.strandWidth, "expression build is deterministic");

            auto gw = plain;
            CHECK(gw.descs[0].expr.set("width_mm", "value * (0.5 + noise(root_u * 6, root_v * 6))", xe), "noise width");
            auto Rw = fbh::buildManualGroom(S, gw);
            CHECK(ratio(Rw.groom.strandWidth) > 1.6f, "noise width varies: max/min %f", ratio(Rw.groom.strandWidth));

            // a modifier attribute reading the strand context
            auto gm = plain;
            auto nz = fbh::makeModifier(fbh::ModType::Noise, "n2");
            fbh::modifierFromJson(nlohmann::json{{"magnitude_cm", "region_id == 0 ? value * rand(0.5, 1.5) : 0"}}, nz);
            glm::vec2 rr;
            CHECK(nz.expr.has("magnitude_cm") && !nz.expr.range("magnitude_cm", rr), "general modifier expression");
            gm.descs[0].modifiers = {nz};
            auto Rm = fbh::buildManualGroom(S, gm);
            CHECK(Rm.groom.stats.strands == Rp.groom.stats.strands && Rm.groom.pos != Rp.groom.pos, "modifier expression applied");

            // invalid text: rejected, attribute unchanged, reported; a document with one fails to load with the reason
            auto mbad = fbh::makeModifier(fbh::ModType::Noise, "n3");
            const float before = mbad.magnitude;
            std::vector<std::string> invalid;
            fbh::modifierFromJson(nlohmann::json{{"magnitude_cm", "rand(1)"}}, mbad, nullptr, &invalid);
            CHECK(!mbad.expr.has("magnitude_cm") && mbad.magnitude == before && invalid.size() == 1 &&
                  invalid[0].find("rand() takes 2") != std::string::npos, "invalid modifier expression rejected (%s)", invalid.empty() ? "" : invalid[0].c_str());
            auto dj = fbh::docToJson(plain);
            dj["descriptions"][0]["width_mm"] = "value * foo(2)";
            fbh::ManualGroomDoc bad;
            std::string berr;
            CHECK(!fbh::docFromJson(dj, bad, berr) && berr.find("unknown function 'foo'") != std::string::npos, "invalid document expression fails the load (%s)", berr.c_str());

            // non-finite per strand: plain value used, counted in the build warnings (not silent)
            auto gn = plain;
            CHECK(gn.descs[0].expr.set("width_mm", "1 / (root_v - root_v)", xe), "compiles");
            CHECK(gn.descs[0].expr.set("length_scale", "sqrt(root_v - 2)", xe), "compiles");
            auto Rn = fbh::buildManualGroom(S, gn);
            bool wW = false, wL = false;
            for (const auto& w : Rn.warnings) {
                if (w.find("width_mm expression gave no finite value") != std::string::npos) wW = true;
                if (w.find("length_scale expression gave no finite value") != std::string::npos) wL = true;
            }
            CHECK(wW && wL, "non-finite expression results are reported (width %d, length %d)", int(wW), int(wL));
            CHECK(lengths(Rn.groom) == lengths(Rp.groom), "non-finite length_scale falls back to the plain value for every strand");
        }
    }

    // ---- lashes: roots along the guide-root line, count = density per cm
    {
        fbh::ManualGroomDoc ld;
        auto d = fbh::makeDescription(fbh::DescKind::Lashes, "Lashes_desc", "Brows_coll");
        d.modifiers.clear();
        for (int i = 0; i < 6; ++i) d.guides.push_back(guideAt(S, -15.0f + 6.0f * float(i), 0.0f, "forward", 1.0f, 6));
        ld.descs.push_back(d);
        auto Rl = fbh::buildManualGroom(S, ld);
        std::vector<glm::vec3> roots;
        for (const auto& g : d.guides) roots.push_back(g.cv[0]);
        float L = 0.0f;
        for (size_t i = 1; i < roots.size(); ++i) L += glm::length(roots[i] - roots[i - 1]);
        const float expect = d.density * L * 100.0f;
        CHECK(std::abs(float(Rl.groom.stats.strands) - expect) <= 2.0f, "lash count %d vs %f", Rl.groom.stats.strands, expect);
        CHECK(!Rl.groom.strandFace.empty() && Rl.groom.strandFace[0] == 1, "lashes are facial fibres");
        // two lid lines in one description: no lashes in the gap between them
        fbh::ManualGroomDoc two;
        auto d2 = d;
        d2.guides.clear();
        for (int i = 0; i < 5; ++i) d2.guides.push_back(guideAt(S, -40.0f + 4.0f * float(i), 0.0f, "forward", 1.0f, 6));
        for (int i = 0; i < 5; ++i) d2.guides.push_back(guideAt(S, 24.0f + 4.0f * float(i), 0.0f, "forward", 1.0f, 6));
        two.descs.push_back(d2);
        auto R2 = fbh::buildManualGroom(S, two);
        int inGap = 0;
        for (size_t s2 = 0; s2 < R2.groom.strandFirst.size(); ++s2) {
            float az, el;
            S.toSph(R2.groom.pos[R2.groom.strandFirst[s2]], az, el);
            if (az > -22.0f && az < 22.0f) inGap++;
        }
        CHECK(R2.groom.stats.strands > 20 && inGap == 0, "%d of %d lashes in the gap between the lid lines", inGap, R2.groom.stats.strands);
        CHECK(Rl.groom.guidePinned[0] == Rl.groom.M, "lash drivers kinematic");
    }

    // ---- sculpt / guide tools
    {
        auto d = doc.descs[0];
        const float L0 = fbh::polyLength(d.guides[0].cv);
        fbh::setCurveLength(d.guides[0].cv, L0 * 1.5f);
        CHECK(std::abs(fbh::polyLength(d.guides[0].cv) - 1.5f * L0) < 1e-3f, "setCurveLength grow");
        fbh::setCurveLength(d.guides[0].cv, L0 * 0.5f);
        CHECK(std::abs(fbh::polyLength(d.guides[0].cv) - 0.5f * L0) < 1e-3f, "setCurveLength trim");
        CHECK(d.guides[0].cv.size() == 10, "point count kept");
        const int changed = fbh::sculptGuides(S, d, d.guides[2].cv[0], 0.03f, fbh::GuideBrush::Length, glm::vec3(0.0f), 0.5f, false);
        CHECK(changed >= 1, "length brush changed %d", changed);
        auto before = d.guides[4].cv.back();
        fbh::moveGuideCV(S, d.guides[4], 5, d.guides[4].cv[5] + glm::vec3(0.0f, 0.0f, 0.03f));
        CHECK(glm::length(d.guides[4].cv.back() - before) > 0.005f, "move CV carries the tip");
        float minD = 1e9f;
        for (const auto& g : d.guides) for (size_t k = 1; k < g.cv.size(); ++k) minD = std::min(minD, glm::length(g.cv[k]) - kR);
        CHECK(minD > 0.0f, "sculpted guides stay outside (%f)", minD);
        const size_t n0 = d.guides.size();
        const int mirrored = fbh::mirrorGuides(S, d, true);
        CHECK(mirrored > 0 && d.guides.size() > 0, "mirror created %d (from %zu)", mirrored, n0);
        bool symmetric = true;
        for (const auto& g : d.guides) {
            if (g.cv[0].x > -0.002f) continue;
            bool found = false;
            for (const auto& h : d.guides) found = found || glm::length(glm::vec3(-h.cv[0].x, h.cv[0].y, h.cv[0].z) - g.cv[0]) < 1e-5f;
            symmetric = symmetric && found;
        }
        CHECK(symmetric, "mirrored guides have a source");
    }

    // ---- document round trip (guides, modifiers, ramps, RLE masks / regions)
    {
        fbh::ManualGroomDoc d = doc;
        d.descs[0].modifiers.push_back(fbh::makeModifier(fbh::ModType::Curl, "Curl1"));
        d.descs[0].widthRamp = fbh::Ramp{{0.0f, 0.9f}, {0.5f, 0.6f}, {1.0f, 0.1f}};
        fbh::paintMask(S, d.descs[0], glm::vec3(0, kR, 0), glm::vec3(0, 1, 0), 0.03f, 0.0f, fbh::PaintMode::Erase);
        fbh::regionSplitX(S, d.descs[0], 0.0f);
        d.descs.push_back(fbh::makeDescription(fbh::DescKind::Brows, "Brows_desc", "Brows_coll"));
        const auto j = fbh::docToJson(d);
        fbh::ManualGroomDoc back;
        std::string err;
        CHECK(fbh::docFromJson(nlohmann::json::parse(j.dump()), back, err), "parse: %s", err.c_str());
        CHECK(back.descs.size() == 2 && back.descs[0].guides.size() == d.descs[0].guides.size(), "descs / guides");
        CHECK(back.descs[0].modifiers.size() == d.descs[0].modifiers.size() && back.descs[0].modifiers.back().type == fbh::ModType::Curl, "modifiers");
        CHECK(back.descs[0].region == d.descs[0].region, "region map round trip");
        CHECK(back.descs[0].mask.size() == d.descs[0].mask.size(), "mask size");
        float me = 0.0f;
        for (size_t i = 0; i < d.descs[0].mask.size(); ++i) me = std::max(me, std::abs(back.descs[0].mask[i] - d.descs[0].mask[i]));
        CHECK(me <= 1.0f / 255.0f + 1e-6f, "mask quantisation %f", me);
        CHECK(std::abs(back.descs[0].widthRamp.eval(0.5f) - 0.6f) < 1e-5f, "width ramp");
        CHECK(back.descs[1].kind == fbh::DescKind::Brows && !back.descs[1].simulate, "brow description");
        // the saved document rebuilds identically (the mask is stored at 8 bits, so compare saved against re-saved)
        fbh::ManualGroomDoc back2;
        CHECK(fbh::docFromJson(nlohmann::json::parse(fbh::docToJson(back).dump()), back2, err), "re-parse");
        auto Rb = fbh::buildManualGroom(S, back);
        auto Rb2 = fbh::buildManualGroom(S, back2);
        CHECK(Rb.groom.stats.strands == Rb2.groom.stats.strands && Rb.groom.pos == Rb2.groom.pos, "deterministic rebuild after round trip");
        CHECK(fbh::rleDecode(fbh::rleEncode({1, 1, 2, 2, 2, 0})) == std::vector<uint8_t>({1, 1, 2, 2, 2, 0}), "rle");
    }

    // ---- ramp evaluation
    {
        fbh::Ramp r{{0.0f, 0.0f}, {0.5f, 1.0f}, {1.0f, 0.0f}};
        CHECK(std::abs(r.eval(0.25f) - 0.5f) < 1e-6f && std::abs(r.eval(0.75f) - 0.5f) < 1e-6f && r.eval(-1.0f) == 0.0f, "ramp");
    }

    // ---- manual conversion safety: guide resampling clearance, auricle exclusion, exact SDF root offset, DP chord check
    {
        // guidesFromGroom resamples and keeps every CV outside the SDF
        fbh::Groom src;
        src.M = 12;
        src.guideGroup.push_back(0);
        for (int k = 0; k < src.M; ++k) {
            const float th = 0.3f + 0.14f * float(k);
            // Chord slightly dips inside sphere radius kR when resampled straight
            const float rad = (k == 0 || k == src.M - 1) ? kR + 0.0005f : kR + 0.0001f;
            src.guideRest.push_back(glm::vec3(rad * std::sin(th), rad * std::cos(th), 0.0f));
        }
        const auto resampled = fbh::guidesFromGroom(src, S, 0.02f, 5);
        CHECK(resampled.size() == 1 && resampled[0].cv.size() == 5, "guidesFromGroom count");
        float minCvSd = 1e9f;
        for (size_t k = 1; k < resampled[0].cv.size(); ++k) {
            glm::vec3 g;
            minCvSd = std::min(minCvSd, S.sdf(resampled[0].cv[k], g));
        }
        CHECK(minCvSd >= 0.0010f, "guidesFromGroom keeps resampled CVs clear (min %.3f mm)", minCvSd * 1000.0f);

        // exact SDF root offset & auricle exclusion
        fbh::GroomSurface Se = S;
        Se.sdfExact = Se.sdf;
        const glm::vec3 aurC(kR, 0.02f, 0.0f);
        Se.onAuricle = [aurC](const glm::vec3& p, float pad) { return glm::length(p - aurC) < 0.025f + pad; };
        Se.segEntersEarPinna = [aurC](const glm::vec3& a, const glm::vec3& b) {
            for (float t : {0.0f, 0.25f, 0.5f, 0.75f, 1.0f})
                if (glm::length(glm::mix(a, b, t) - aurC) < 0.020f) return true;
            return false;
        };
        auto Re = fbh::buildManualGroom(Se, doc);
        int aurRoots = 0, earCross = 0;
        float minRootE = 1e9f;
        for (size_t s = 0; s < Re.groom.strandFirst.size(); ++s) {
            const uint32_t f = Re.groom.strandFirst[s], cnt = Re.groom.strandCount[s];
            const glm::vec3 root = Re.groom.pos[f];
            if (Se.onAuricle(root, 0.0f)) ++aurRoots;
            glm::vec3 g;
            minRootE = std::min(minRootE, Se.sdfExact(root, g));
            for (uint32_t k = 1; k < cnt; ++k)
                if (Se.segEntersEarPinna(Re.groom.pos[f + k - 1], Re.groom.pos[f + k])) ++earCross;
        }
        CHECK(aurRoots == 0, "no scalp roots placed on auricle (%d)", aurRoots);
        CHECK(earCross == 0, "no strands cross outer ear pinna (%d)", earCross);
        CHECK(minRootE >= 0.0002f, "exact root clearance >= 0.2 mm (%.3f mm)", minRootE * 1000.0f);
        CHECK(Re.groom.stats.penetratingPoints == 0 && Re.groom.stats.earPinnaOccludingPts == 0,
              "exact audit reports zero pen/ear (%d/%d)", Re.groom.stats.penetratingPoints, Re.groom.stats.earPinnaOccludingPts);

        // hairline offset round trip and zero-length freedom
        {
            fbh::ManualGroomDoc od = doc;
            od.descs[0].hairlineOffsetMm = -10.0f;
            od.descs[0].napeOffsetMm = 3.0f;
            fbh::ManualGroomDoc back;
            std::string e3;
            CHECK(fbh::docFromJson(nlohmann::json::parse(fbh::docToJson(od).dump()), back, e3) &&
                  std::abs(back.descs[0].hairlineOffsetMm + 10.0f) < 1e-5f && std::abs(back.descs[0].napeOffsetMm - 3.0f) < 1e-5f &&
                  back.descs[0].mask.empty(), "hairline offset json round trip (%s)", e3.c_str());
            int zero = 0;
            for (size_t s = 0; s < Re.groom.strandFirst.size(); ++s)
                for (uint32_t k = 1; k < Re.groom.strandCount[s]; ++k)
                    if (glm::length(Re.groom.pos[Re.groom.strandFirst[s] + k] - Re.groom.pos[Re.groom.strandFirst[s] + k - 1]) == 0.0f) ++zero;
            CHECK(zero == 0, "no zero-length strand segments (%d)", zero);
        }

        // concave-crease bisection fallback when gradient cannot clear inside one step
        {
            fbh::GroomSurface Sc = S;
            Sc.sdf = [](const glm::vec3& p, glm::vec3& g) {
                g = glm::vec3(0.0f, 1.0f, 0.0f);
                return p.y > 0.0f ? p.y : -0.005f;   // discontinuous wall at y=0
            };
            Sc.sdfExact = Sc.sdf;
            glm::vec3 prev(0.0f, 0.003f, 0.0f), cur(0.0f, -0.002f, 0.0f);
            fbh::collidePointExact(Sc, prev, cur, 0.0012f, glm::vec3(0, 1, 0));
            glm::vec3 gg;
            CHECK(Sc.sdfExact(cur, gg) >= 0.0010f, "concave bisection clears point (%.3f mm)", Sc.sdfExact(cur, gg) * 1000.0f);
        }

        // chord subdivision removes long-segment skin crossings without changing driver point count M
        {
            fbh::GroomSurface Sx = S;
            Sx.sdfExact = Sx.sdf;
            Sx.segmentCrossesSkin = [](const glm::vec3& a, const glm::vec3& b, glm::vec3& hitP, glm::vec3& hitN) {
                const glm::vec3 d = b - a;
                const float A = glm::dot(d, d);
                if (A < 1e-12f) return false;
                const float B = 2.0f * glm::dot(a, d);
                const float C = glm::dot(a, a) - kR * kR;
                const float disc = B * B - 4.0f * A * C;
                if (disc <= 0.0f) return false;
                const float t = (-B - std::sqrt(disc)) / (2.0f * A);
                if (t > 1e-4f && t < 1.0f - 1e-4f) {
                    hitP = a + d * t;
                    hitN = glm::normalize(hitP);
                    return true;
                }
                return false;
            };
            fbh::ManualGroomDoc xd = doc;
            xd.descs[0].cvCount = 4;   // deliberately coarse segments whose chords dip through the sphere
            xd.descs[0].modifiers.clear();
            auto Rx = fbh::buildManualGroom(Sx, xd);
            int chordCross = 0;
            for (size_t s = 0; s < Rx.groom.strandFirst.size(); ++s) {
                const uint32_t f = Rx.groom.strandFirst[s], cnt = Rx.groom.strandCount[s];
                for (uint32_t k = 1; k < cnt; ++k) {
                    glm::vec3 hp, hn;
                    if (Sx.segmentCrossesSkin(Rx.groom.pos[f + k - 1], Rx.groom.pos[f + k], hp, hn)) ++chordCross;
                }
            }
            CHECK(chordCross == 0, "chord subdivision eliminated sphere crossings (%d left)", chordCross);
            CHECK(int(Rx.groom.guideRest.size()) == Rx.groom.stats.guides * Rx.groom.M,
                  "driver curves keep exact length M after strand subdivision");
        }

        // HeadModel deformed-sphere SDF parity and head-switch cache invalidation
        {
            auto makeSphereTris = [](float rad, const glm::vec3& center,
                                     std::vector<glm::vec3>& verts,
                                     std::vector<std::array<int, 3>>& faces) {
                const int nLat = 20, nLon = 32;
                verts.clear();
                faces.clear();
                for (int i = 0; i <= nLat; ++i) {
                    const float th = fbh::kPi * float(i) / float(nLat);
                    for (int j = 0; j < nLon; ++j) {
                        const float ph = 2.0f * fbh::kPi * float(j) / float(nLon);
                        verts.push_back(center + rad * glm::vec3(std::sin(th) * std::sin(ph),
                                                                 std::cos(th),
                                                                 std::sin(th) * std::cos(ph)));
                    }
                }
                for (int i = 0; i < nLat; ++i)
                    for (int j = 0; j < nLon; ++j) {
                        const int a = i * nLon + j, b = i * nLon + (j + 1) % nLon;
                        const int c = (i + 1) * nLon + j, d = (i + 1) * nLon + (j + 1) % nLon;
                        faces.push_back({a, c, b});
                        faces.push_back({b, c, d});
                    }
            };
            std::vector<glm::vec3> vA, vB;
            std::vector<std::array<int, 3>> fA, fB;
            makeSphereTris(0.095f, glm::vec3(0.0f), vA, fA);
            makeSphereTris(0.110f, glm::vec3(0.015f, 0.0f, 0.0f), vB, fB);
            fbh::HeadModel hm;
            hm.loadFromBuffers(vA, fA, "");
            glm::vec3 g;
            const glm::vec3 pTest(0.105f, 0.0f, 0.0f);   // outside A (r=0.095), inside B (center x=0.015, r=0.110)
            const float dA1 = hm.sdfExact(pTest, g);
            CHECK(dA1 > 0.005f, "sphere A: pTest outside (%.3f mm)", dA1 * 1000.0f);
            hm.loadFromBuffers(vB, fB, "");
            const float dB = hm.sdfExact(pTest, g);
            CHECK(dB < -0.010f, "sphere B after deform: pTest inside (%.3f mm)", dB * 1000.0f);
            hm.loadFromBuffers(vA, fA, "");
            const float dA2 = hm.sdfExact(pTest, g);
            CHECK(dA2 > 0.005f && std::abs(dA2 - dA1) < 0.002f,
                  "sphere A after switch-back matches original (%.3f vs %.3f mm)", dA2 * 1000.0f, dA1 * 1000.0f);
        }

        // ear-proximity segment tightening prevents chords > 8 mm bridging thin ridges near auricle
        {
            fbh::GroomSurface Sa = S;
            Sa.sdfExact = Sa.sdf;
            const glm::vec3 aurC(kR, 0.02f, 0.0f);
            Sa.onAuricle = [aurC](const glm::vec3& p, float pad) { return glm::length(p - aurC) < 0.020f + pad; };
            fbh::ManualGroomDoc ad = doc;
            ad.descs[0].cvCount = 8;
            ad.descs[0].modifiers.clear();
            auto Ra = fbh::buildManualGroom(Sa, ad);
            float maxEarSeg = 0.0f;
            for (size_t s = 0; s < Ra.groom.strandFirst.size(); ++s) {
                const uint32_t f = Ra.groom.strandFirst[s], cnt = Ra.groom.strandCount[s];
                for (uint32_t k = 1; k < cnt; ++k) {
                    const glm::vec3 a = Ra.groom.pos[f + k - 1], b = Ra.groom.pos[f + k];
                    if (Sa.onAuricle(a, 0.020f) || Sa.onAuricle(b, 0.020f)) {
                        maxEarSeg = std::max(maxEarSeg, glm::length(b - a));
                    }
                }
            }
            CHECK(maxEarSeg < 0.012f, "ear-proximity segments tightened (max %.2f mm)", maxEarSeg * 1000.0f);
        }

        // trajectory-aware driver binding keeps strands near flow splits bound to matching-direction drivers
        {
            fbh::ManualGroomDoc td;
            auto d = fbh::makeDescription(fbh::DescKind::Scalp, "FlowSplit_desc", "Hair_coll");
            d.modifiers.clear();
            d.density = 12.0f;
            d.cvCount = 12;
            // Side-by-side roots going opposite directions (down-left vs down-right)
            d.guides.push_back(guideAt(S, 10.0f, 55.0f, "left", 16.0f, 12));
            d.guides.push_back(guideAt(S, -10.0f, 55.0f, "right", 16.0f, 12));
            d.guides.push_back(guideAt(S, 45.0f, 45.0f, "left", 16.0f, 12));
            d.guides.push_back(guideAt(S, -45.0f, 45.0f, "right", 16.0f, 12));
            td.descs.push_back(d);
            auto Rt = fbh::buildManualGroom(S, td);
            float maxOff = 0.0f;
            for (size_t s = 0; s < Rt.groom.strandFirst.size(); ++s) {
                const int gi = Rt.groom.strandGuide[s];
                const uint32_t f = Rt.groom.strandFirst[s], cnt = Rt.groom.strandCount[s];
                for (uint32_t k = 0; k < cnt; ++k) {
                    const size_t pi = f + k;
                    const float gp = std::clamp(Rt.groom.gParam[pi], 0.0f, float(Rt.groom.M - 1));
                    const int k0 = std::min(int(gp), Rt.groom.M - 2);
                    const float t = gp - float(k0);
                    const glm::vec3 G0 = glm::mix(Rt.groom.guideRest[size_t(gi) * Rt.groom.M + k0],
                                                  Rt.groom.guideRest[size_t(gi) * Rt.groom.M + k0 + 1], t);
                    maxOff = std::max(maxOff, glm::length(Rt.groom.pos[pi] - G0));
                }
            }
            CHECK(maxOff < 0.080f, "trajectory-aware binding keeps max |offW| bounded (%.1f mm)", maxOff * 1000.0f);
        }

        // dynamic gale + head rotation: attached roots rigid, bounded stretch, no vertex teleport, clampEar guard
        {
            auto makeSphereTris = [](float rad, const glm::vec3& center,
                                     std::vector<glm::vec3>& verts,
                                     std::vector<std::array<int, 3>>& faces) {
                const int nLat = 20, nLon = 32;
                verts.clear();
                faces.clear();
                for (int i = 0; i <= nLat; ++i) {
                    const float th = fbh::kPi * float(i) / float(nLat);
                    for (int j = 0; j < nLon; ++j) {
                        const float ph = 2.0f * fbh::kPi * float(j) / float(nLon);
                        verts.push_back(center + rad * glm::vec3(std::sin(th) * std::sin(ph),
                                                                 std::cos(th),
                                                                 std::sin(th) * std::cos(ph)));
                    }
                }
                for (int i = 0; i < nLat; ++i)
                    for (int j = 0; j < nLon; ++j) {
                        const int a = i * nLon + j, b = i * nLon + (j + 1) % nLon;
                        const int c = (i + 1) * nLon + j, d = (i + 1) * nLon + (j + 1) % nLon;
                        faces.push_back({a, c, b});
                        faces.push_back({b, c, d});
                    }
            };
            std::vector<glm::vec3> vH;
            std::vector<std::array<int, 3>> fH;
            makeSphereTris(0.100f, glm::vec3(0.0f), vH, fH);
            fbh::HeadModel hm;
            hm.loadFromBuffers(vH, fH, "");
            auto hs = fbh::makeHeadSurface(hm);
            fbh::ManualGroomDoc gd;
            auto d = fbh::makeDescription(fbh::DescKind::Scalp, "Dyn_desc", "Hair_coll");
            d.modifiers.clear();
            d.density = 18.0f;
            for (int i = 0; i < 6; ++i) d.guides.push_back(guideAt(*hs, -150.0f + 60.0f * float(i), 45.0f, "down", 14.0f, 12));
            gd.descs.push_back(d);
            auto Rg = fbh::buildManualGroom(*hs, gd);
            // Save/reload round-trip via JSON before animation
            fbh::ManualGroomDoc gd2;
            std::string e4;
            CHECK(fbh::docFromJson(nlohmann::json::parse(fbh::docToJson(gd).dump()), gd2, e4), "dyn doc json round trip");
            auto Rg2 = fbh::buildManualGroom(*hs, gd2);
            const auto& gm = Rg2.groom;
            fbh::HairSim sim;
            sim.init(gm, &hm);
            sim.alwaysAudit = true;
            sim.reset(glm::mat4(1.0f));
            fbh::SimParams P;
            P.windSpeed = 8.5f;
            P.windDir = glm::normalize(glm::vec3(-0.95f, 0.0f, -0.25f));
            float maxRootDrift = 0.0f, maxStretch = 0.0f, maxStepJump = 0.0f;
            std::vector<glm::vec3> prevHead;
            for (int f = 0; f < 45; ++f) {
                const float yaw = 35.0f * std::sin(float(f) / 60.0f * 3.2f);
                const glm::mat4 M = glm::rotate(glm::mat4(1.0f), glm::radians(yaw), glm::vec3(0, 1, 0));
                const glm::mat4 Mi = glm::inverse(M);
                const glm::quat hq = glm::quat_cast(glm::mat3(M));
                sim.step(1.0f / 60.0f, M, P, float(f) / 60.0f);
                maxStretch = std::max(maxStretch, sim.stats.maxStretch);
                std::vector<glm::vec3> curHead;
                curHead.reserve(gm.strandFirst.size());
                for (size_t s = 0; s < gm.strandFirst.size(); s += 4) {
                    const uint32_t fi = gm.strandFirst[s], cnt = gm.strandCount[s];
                    const int gi = gm.strandGuide[s];
                    const glm::vec3 rw = fbh::evalRenderedStrandPointWorld(gm, hm, sim, M, Mi, hq, gi, fi);
                    const glm::vec3 rh = glm::vec3(Mi * glm::vec4(rw, 1.0f));
                    maxRootDrift = std::max(maxRootDrift, glm::length(rh - gm.pos[fi]));
                    const glm::vec3 tw = fbh::evalRenderedStrandPointWorld(gm, hm, sim, M, Mi, hq, gi, fi + cnt - 1);
                    curHead.push_back(glm::vec3(Mi * glm::vec4(tw, 1.0f)));
                }
                if (!prevHead.empty()) {
                    for (size_t i = 0; i < curHead.size(); ++i)
                        maxStepJump = std::max(maxStepJump, glm::length(curHead[i] - prevHead[i]));
                }
                prevHead.swap(curHead);
            }
            CHECK(maxRootDrift < 5e-5f, "attached roots stay rigid under wind+turn (max drift %.4f mm)", maxRootDrift * 1000.0f);
            CHECK(maxStretch < 1e-3f, "dynamic guide stretch bounded (%.6f)", maxStretch);
            CHECK(maxStepJump < 0.040f, "no vertex teleport during wind+turn (max jump %.1f mm)", maxStepJump * 1000.0f);
        }
    }

    if (gFails) { std::printf("manual_groom_test: FAILED (%d failure(s))\n", gFails); return 1; }
    std::printf("manual_groom_test: OK\n");
    return 0;
}
