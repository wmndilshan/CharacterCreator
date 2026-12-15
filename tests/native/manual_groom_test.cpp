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
        for (size_t i = 0; i < rn.groom.pos.size() && i < base.groom.pos.size(); ++i) dmax = std::max(dmax, glm::length(rn.groom.pos[i] - base.groom.pos[i]));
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

    if (gFails) { std::printf("manual_groom_test: FAILED (%d failure(s))\n", gFails); return 1; }
    std::printf("manual_groom_test: OK\n");
    return 0;
}
