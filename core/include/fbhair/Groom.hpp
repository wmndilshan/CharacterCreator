#pragma once
// FaceBuilder hair recovery — generalized groom generator.
//
// Every render strand is grown individually from its follicle through a style flow
// field on a rising shell above the scalp (hair stacks on hair), relaxed toward
// gravity with a style bending length, collided against the head SDF and body
// capsules, terminated by a length field and/or a blunt cut surface, optionally
// routed into ties (ponytail / bun / hanging braid / scalp braid). Clumping, curl,
// frizz and flyaways are applied relative to a coherent clump centre strand so locks
// and ringlets form naturally instead of as identical springs.
//
// Guides are a Poisson subset of the same strands (un-curled centre lines) and drive
// the simulation; every render strand is bound to one guide with rest offsets in the
// guide's parallel-transport frames (GPU skinned at runtime).

#include "HeadModel.hpp"
#include "StyleSpec.hpp"
#include "Melanin.hpp"

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <functional>
#include <cstdint>
#include <numeric>
#include <random>
#include <unordered_map>

namespace fbh {

static constexpr float kPi = 3.14159265358979f;

struct GroomSettings {
    int targetStrands = 72000;   // right-sized for Multi-Fiber Sheaf ribbons (~500 MB RSS vs 902 MB, >=185k pts on pixie, 2x faster q2)
    int guideCount = 1120;
    int guidePoints = 24;
    int maxPointsPerStrand = 92;
    int pointBudget = 780000;    // total render points; each Multi-Fiber Sheaf wisp resolves 7-10 internal sub-fibers
    float simplifyTolMm = 0.22f; // Douglas-Peucker tolerance for render strands (sub-pixel at 720p/1080p)
    float fiberWidthMm = 0.168f; // root width of one render wisp
    uint32_t seed = 20261123u;
};

struct GroomStats {
    int strands = 0, guides = 0, points = 0, vellus = 0;
    double ms = 0.0;
    int penetratingPoints = 0;  // render points left inside head/body after cleanup
    int earPinnaOccludingPts = 0;
    float minRootClearanceMm = 0.0f;
    int clampedByBudget = 0;
    int promotedGuides = 0;
    int droppedLongBind = 0;   // strands dropped: no guide could skin them within 6 cm
    float frontHairlineY = 0.0f;
    // P9 structure audit, measured on the final render strands (-1 = style has no such tie)
    float braidStitchRatio = -1.0f;  // median per fibre: lateral crossings on the hanging plait / 2 per braid period
    float braidContained = -1.0f;    // fraction of plait fibres staying inside the braid envelope (wisps excluded by design)
    float bunRimGapMm = -1.0f;       // P10: 10th-percentile head clearance of coiled bun points at its rim (r > 0.6 R, h < 0.6 R): the bun sits on the head
    int shellVerts = 0;              // P10 X80: section-shell vertices
    float bunTurns = -1.0f;          // median angular sweep of bun fibres around the bun axis, turns
    float bunSpiralFrac = -1.0f;     // fraction of bun fibres whose coil radius grows with the sweep (wound rope)
};

struct Groom {
    // Guides (simulation)
    int M = 24;
    std::vector<glm::vec3> guideRest;      // nG * M
    std::vector<glm::quat> guideRestFrame; // nG * M (columns: T, N, B)
    std::vector<int> guideGroup;
    std::vector<int> guidePinned;          // points kinematically attached to the head
    std::vector<float> guideStiff;         // global shape stiffness 0..1
    std::vector<float> guideLocalStiff;    // local bending stiffness 0..1
    std::vector<float> guideSegLen;

    // Render strands, sorted by guide; strands of guide g are [guideStrandBegin[g], guideStrandBegin[g+1])
    std::vector<uint32_t> strandFirst, strandCount;
    std::vector<int> strandGuide;
    std::vector<uint32_t> guideStrandBegin;
    std::vector<glm::vec3> pos;       // rest positions
    std::vector<float> u;             // 0 root .. 1 tip
    std::vector<float> gParam;        // guide param (0..M-1)
    std::vector<float> strandSeed;
    std::vector<float> strandWidth;   // metres
    std::vector<glm::vec3> strandSigma; // root absorption coefficient (per unit fibre diameter)
    std::vector<float> strandHighlight;  // 0..1 highlight (balayage) weight, ramped along the fibre
    glm::vec3 hiSigma{0.0f};            // highlight absorption
    float tipLighten = 0.0f;
    std::vector<uint8_t> strandVellus;
    std::vector<uint8_t> strandBlunt;   // 1 = blunt-cut tip (renderer keeps width/opacity to the end)
    std::vector<uint8_t> strandLoose;   // P9: fibre escaping the hair mass (bun pulled loop, braid wisp, flyaway): no interior core
    std::vector<uint8_t> vertShade;     // 7-bit 3D lock/weave/crevice micro-AO per render point (110 = 1.0 neutral)

    // Scalp base layer (follicle-dense hair base under the strands)
    std::vector<glm::vec3> scalpPos, scalpNrm, scalpFlow;
    std::vector<float> scalpAlpha;
    std::vector<float> scalpSd;   // P7: raw signed hairline distance (m, >0 inside); hairline shaped per fragment
    std::vector<float> scalpAux;  // P7: ear-margin x radial-style factor (alpha without the hairline ramp)
    std::vector<uint32_t> scalpIdx;
    glm::vec3 baseSigma{0.0f};

    std::vector<glm::vec3> tieCenters, tieAxes;
    std::vector<float> tieRadii;

    // P10 X80 section shells: opaque tube surfaces inside each woven braid bundle and bun section (rest pose, head
    // space), drawn before the fibres so an over-section hides the one it crosses. Rings of kShellRing vertices.
    std::vector<glm::vec3> shellPos, shellNrm, shellTan;
    std::vector<float> shellShade;     // structural occlusion (weave crest / seam, coil groove), 1 = neutral
    std::vector<float> shellAcross;    // place around the section 0..1 (+ section id): fibre striation phase
    std::vector<int> shellGroup;       // guide group of the hair the section belongs to (binding)
    std::vector<uint32_t> shellIdx;    // triangles
    GroomStats stats;
    std::vector<ValidationIssue> issues;
    StyleSpec spec;

    // Manual (guide-driven) grooms, fbhair/ManualGroom.hpp. Empty for procedural grooms.
    bool manual = false;
    std::vector<float> ptWidth;        // per render point width (metres): the description's width ramp
    std::vector<uint8_t> strandFace;   // 1 = facial fibre (brow / lash): no lock ribbons
};

// ---------------------------------------------------------------------------
// utilities
// ---------------------------------------------------------------------------
inline float hash11(uint32_t x) {
    x ^= x >> 16; x *= 0x7feb352dU; x ^= x >> 15; x *= 0x846ca68bU; x ^= x >> 16;
    return float(x & 0xffffff) / float(0x1000000);
}
inline float vnoise(const glm::vec3& p) { return float(v5h7::noise3D(toV(p))); }
inline glm::vec3 vnoise3(const glm::vec3& p) {
    return glm::vec3(vnoise(p), vnoise(p + glm::vec3(31.7f, 11.3f, 5.9f)), vnoise(p + glm::vec3(7.1f, 47.3f, 19.1f))) - 0.5f;
}
inline glm::vec3 projT(const glm::vec3& v, const glm::vec3& n) { return v - n * glm::dot(v, n); }
inline glm::vec3 safeNorm(const glm::vec3& v, const glm::vec3& fb = glm::vec3(0, -1, 0)) {
    float l = glm::length(v);
    return l > 1e-8f ? v / l : fb;
}

// melaninSigma(eu, pheo): Melanin.hpp (shared with the beard, brows and the colour swatches)

inline std::vector<glm::vec3> resampleByArc(const std::vector<glm::vec3>& in, int n) {
    std::vector<glm::vec3> out;
    if (in.size() < 2 || n < 2) return in;
    std::vector<float> acc(in.size(), 0.0f);
    for (size_t i = 1; i < in.size(); ++i) acc[i] = acc[i - 1] + glm::length(in[i] - in[i - 1]);
    float L = acc.back();
    out.resize(n);
    size_t j = 0;
    for (int k = 0; k < n; ++k) {
        float s = L * float(k) / float(n - 1);
        while (j + 2 < in.size() && acc[j + 1] < s) ++j;
        float seg = std::max(1e-9f, acc[j + 1] - acc[j]);
        float t = glm::clamp((s - acc[j]) / seg, 0.0f, 1.0f);
        out[k] = glm::mix(in[j], in[j + 1], t);
    }
    return out;
}
inline float polyLength(const std::vector<glm::vec3>& p) {
    float L = 0;
    for (size_t i = 1; i < p.size(); ++i) L += glm::length(p[i] - p[i - 1]);
    return L;
}
inline glm::vec3 sampleCurve(const std::vector<glm::vec3>& c, float t) { // t in [0,1], uniform-arc curve
    float f = glm::clamp(t, 0.0f, 1.0f) * float(c.size() - 1);
    int i = std::min(int(f), int(c.size()) - 2);
    return glm::mix(c[i], c[i + 1], f - float(i));
}

// Douglas-Peucker simplification; returns kept indices (always keeps ends).
inline void simplifyDP(const std::vector<glm::vec3>& p, float tol, std::vector<int>& keep, float maxSeg = 0.022f) {
    keep.clear();
    if (p.size() <= 2) { for (size_t i = 0; i < p.size(); ++i) keep.push_back(int(i)); return; }
    std::vector<char> mark(p.size(), 0);
    mark.front() = mark.back() = 1;
    std::vector<std::pair<int, int>> stack{{0, int(p.size()) - 1}};
    while (!stack.empty()) {
        auto [a, b] = stack.back();
        stack.pop_back();
        glm::vec3 ab = p[b] - p[a];
        float l2 = glm::dot(ab, ab);
        float best = -1.0f; int bi = -1;
        for (int i = a + 1; i < b; ++i) {
            float t = l2 > 0 ? glm::clamp(glm::dot(p[i] - p[a], ab) / l2, 0.0f, 1.0f) : 0.0f;
            float d = glm::length(p[i] - (p[a] + ab * t));
            if (d > best) { best = d; bi = i; }
        }
        // also cap segment length so skinning/shading stay smooth along long straight runs
        if (bi >= 0 && (best > tol || std::sqrt(l2) > maxSeg)) { mark[bi] = 1; stack.push_back({a, bi}); stack.push_back({bi, b}); }
    }
    for (size_t i = 0; i < p.size(); ++i) if (mark[i]) keep.push_back(int(i));
}

// Douglas-Peucker to a point budget: repeatedly split the span with the largest deviation until nKeep
// points are kept (ends always kept). Keeps curl extremes and drops redundant points on straight runs.
// tol: go on past the budget while a span still misses the curve by more than this (a wide ribbon must not cut across a wave).
inline void simplifyDPBudget(const std::vector<glm::vec3>& p, int nKeep, std::vector<int>& keep, float tol = 1e9f) {
    keep.clear();
    int n = int(p.size());
    if (n <= 2 || nKeep >= n) { for (int i = 0; i < n; ++i) keep.push_back(i); return; }
    nKeep = std::max(2, nKeep);
    struct Span { float dev; int a, b, m; };
    auto eval = [&](int a, int b) {
        Span sp{-1.0f, a, b, -1};
        glm::vec3 ab = p[b] - p[a];
        float l2 = glm::dot(ab, ab);
        for (int i = a + 1; i < b; ++i) {
            float t = l2 > 0 ? glm::clamp(glm::dot(p[i] - p[a], ab) / l2, 0.0f, 1.0f) : 0.0f;
            float d = glm::length(p[i] - (p[a] + ab * t));
            if (d > sp.dev) { sp.dev = d; sp.m = i; }
        }
        return sp;
    };
    auto cmp = [](const Span& x, const Span& y) { return x.dev < y.dev; };
    std::vector<Span> heap{eval(0, n - 1)};
    std::vector<char> mark(n, 0);
    mark[0] = mark[n - 1] = 1;
    int kept = 2;
    while (!heap.empty() && (kept < nKeep || heap.front().dev > tol)) {
        std::pop_heap(heap.begin(), heap.end(), cmp);
        Span sp = heap.back(); heap.pop_back();
        if (sp.m < 0) continue;
        mark[sp.m] = 1; kept++;
        heap.push_back(eval(sp.a, sp.m)); std::push_heap(heap.begin(), heap.end(), cmp);
        heap.push_back(eval(sp.m, sp.b)); std::push_heap(heap.begin(), heap.end(), cmp);
    }
    for (int i = 0; i < n; ++i) if (mark[i]) keep.push_back(i);
}

// Parallel-transport frames along a polyline; root normal hint n0.
inline void transportFrames(const std::vector<glm::vec3>& p, const glm::vec3& n0, std::vector<glm::mat3>& F) {
    size_t n = p.size();
    F.resize(n);
    glm::vec3 T = safeNorm(p[1] - p[0]);
    glm::vec3 N = safeNorm(projT(n0, T), glm::vec3(1, 0, 0));
    if (glm::length(projT(n0, T)) < 1e-4f) N = safeNorm(projT(glm::vec3(0, 0, 1), T), glm::vec3(1, 0, 0));
    for (size_t k = 0; k < n; ++k) {
        glm::vec3 Tk = (k + 1 < n) ? safeNorm(p[k + 1] - p[k], T) : T;
        if (k > 0) {
            glm::vec3 axis = glm::cross(T, Tk);
            float s = glm::length(axis), c = glm::dot(T, Tk);
            if (s > 1e-7f) {
                axis /= s;
                float ang = std::atan2(s, c);
                N = glm::angleAxis(ang, axis) * N;
            }
            N = safeNorm(projT(N, Tk), N);
            T = Tk;
        } else T = Tk;
        F[k] = glm::mat3(T, N, glm::cross(T, N));
    }
}

// ---------------------------------------------------------------------------
// Generator
// ---------------------------------------------------------------------------
class Groomer {
public:
    Groomer(const HeadModel& head, const StyleSpec& spec, const GroomSettings& gs) : H(head), S(spec), G(gs), photo_(PhotoHair::decode(spec.photoHair, spec.photoHairStrength)) {
        if (ph()) findPhotoFront();
        // diagnostics (style tuning): override spec fields without rebuilding presets
        if (const char* e = std::getenv("FBH_CURL_ONSET")) S.curlOnset = float(std::atof(e));
        if (const char* e = std::getenv("FBH_HAIRLINE_MM")) S.hairlineOffsetMm = float(std::atof(e));
        if (const char* e = std::getenv("FBH_BULK")) S.bulk = float(std::atof(e));
        if (const char* e = std::getenv("FBH_TUCK")) S.tuckBehindEars = std::atoi(e) != 0;
        for (auto& t : S.ties) {   // P10 diagnostics: braid width / period multipliers, bun radius
            if (const char* e = std::getenv("FBH_BRAID_WMUL")) t.braidWidthCm *= float(std::atof(e));
            if (const char* e = std::getenv("FBH_BRAID_PMUL")) t.braidPeriodCm *= float(std::atof(e));
            if (const char* e = std::getenv("FBH_BUN_R")) if (t.kind == TieKind::Bun) t.bunRadiusCm = float(std::atof(e));
            if (const char* e = std::getenv("FBH_BRAID_START_EL")) if (t.kind == TieKind::ScalpBraid) t.startElevationDeg = float(std::atof(e));
        }
    }

    Groom run() {
        auto t0 = std::chrono::steady_clock::now();
        static const bool genProfile = std::getenv("FBH_GEN_PROFILE") != nullptr; // diagnostic stage timings
        auto tStage = t0; std::string stageName = "setup";
        auto stageMark = [&](const char* next) {
            auto now = std::chrono::steady_clock::now();
            if (genProfile) std::printf("  gen stage %-18s %7.0f ms\n", stageName.c_str(), std::chrono::duration<double, std::milli>(now - tStage).count());
            tStage = now; stageName = next;
        };
        Groom out;
        out.spec = S;
        out.issues = validate(S);
        for (const auto& is : out.issues) if (is.fatal) return out;
        out.M = G.guidePoints;
        setupTies();
        stageMark("follicles");
        // ---------------- follicles
        std::mt19937 rng(G.seed);
        float curlLoad = glm::clamp((S.curlPattern - 2.6f) / 2.2f, 0.0f, 1.0f);
        float lenLoad = glm::clamp(std::max({S.lengthTopCm, S.lengthSideCm, S.lengthBackCm}) / 48.0f, 0.18f, 1.0f);
        int nStrands = int(float(G.targetStrands) * glm::clamp(S.density, 0.2f, 2.0f) * (1.0f - 0.22f * curlLoad * lenLoad));
        float occBoost = (S.curlPattern >= 2.5f && S.ties.empty()) ? 1.45f : 1.15f;
        auto roots = H.sampleScalp(nStrands, S.hairlineOffsetMm * 1e-3f, S.napeOffsetMm * 1e-3f, 0.0f, rng, occBoost, ph());
        // hairline density ramp: thin out the first few millimetres
        std::uniform_real_distribution<float> u01(0.0f, 1.0f);
        std::vector<ScalpPoint> fol;
        fol.reserve(roots.size());
        for (auto& r : roots) {
            // uneven over a few millimetres, as follicles are: a clean contour line reads as a wig
            const float edge = r.scalpDist - 0.0055f * vnoise(r.p * 110.0f) - 0.0025f * vnoise(r.p * 420.0f);
            float keep = 0.30f + 0.70f * glm::smoothstep(-0.001f, 0.012f, edge);
            if (ph()) keep *= photo_.at(r.p).density;
            if (hasPartLine(S)) {   // no root on the parting itself
                const float w = glm::smoothstep(H.C.z + 0.002f, H.C.z + 0.020f, r.p.z) * glm::smoothstep(H.C.y + 0.02f, H.C.y + 0.05f, r.p.y);
                keep *= 1.0f - 0.95f * w * (1.0f - glm::smoothstep(0.0003f, 0.0014f, std::abs(r.p.x - partX() - partWobble(r.p.z))));
            }
            if (u01(rng) < keep) fol.push_back(r);
        }
        // a lock that slipped out of a tie is a few dozen hairs; the thinning to the point budget below leaves one in five
        if (S.faceStrands > 0.01f && !S.ties.empty()) {
            const size_t n = fol.size();
            std::unordered_map<int, int> rootsOf;   // how many roots a lock happens to have differs a lot: all get about as many hairs
            const float thick = faceStrandThick();
            int c = 0, c2 = 0; bool nape = false;
            for (size_t i = 0; i < n; ++i) if (isFaceStrand(fol[i], &c)) ++rootsOf[c];
            for (size_t i = 0; i < n; ++i) {
                const ScalpPoint f = fol[i];
                if (!isFaceStrand(f, &c, &nape)) continue;
                const int extra = std::clamp(int((nape ? 28.0f : 48.0f) * thick) / rootsOf[c] - 1, 0, 60);   // wisps at the neck, locks beside the face
                for (int k = 0; k < extra; ++k) {
                    ScalpPoint q = f;
                    const glm::vec3 d(u01(rng) - 0.5f, u01(rng) - 0.5f, u01(rng) - 0.5f);
                    q.p += projT(d, f.n) * 0.0016f;
                    if (isFaceStrand(q, &c2) && c2 == c) fol.push_back(q);
                }
            }
        }
        // a fringe is cut from a small, dense section: scale extra follicles inversely with bangsWispy so wispy/pixie fringes stay airy!
        if (S.bangsLengthCm > 0.1f) {
            float extraMult = 0.34f * std::max(0.18f, 1.0f - 0.85f * glm::clamp(S.bangsWispy, 0.0f, 1.0f));
            if (ph() && S.lengthTopCm > 9.0f) extraMult *= 2.0f;     // a photographed full fringe covers the forehead
            auto extra = H.sampleScalp(int(float(nStrands) * extraMult), S.hairlineOffsetMm * 1e-3f, S.napeOffsetMm * 1e-3f, 0.0f, rng, occBoost, ph());
            int added = 0;
            for (auto& r : extra) if (isBang(r) && u01(rng) < 1.0f - 0.72f * S.bangsWispy) { fol.push_back(r); added++; }
            (void)added;
        }
        // baby hairs: on short cuts (a few cm or less) they read as a line of squiggles along the hairline, so fewer of them
        int nVellus = std::getenv("FBH_NO_VELLUS") ? 0 : int(float(fol.size()) * (0.02f + 0.03f * glm::smoothstep(0.5f, 1.0f, vellusShortness())) * vellusShortness()); // (env: diagnostic)
        auto vel = H.sampleScalp(nVellus * 3, S.hairlineOffsetMm * 1e-3f, S.napeOffsetMm * 1e-3f, -0.002f, rng, 1.0f, ph());
        std::vector<ScalpPoint> vellus;
        for (auto& v : vel) if (v.scalpDist < 0.006f && (int)vellus.size() < nVellus) vellus.push_back(v);

        stageMark("groups");
        // ---------------- groups
        size_t nF = fol.size();
        std::vector<int> grp(nF);
        for (size_t i = 0; i < nF; ++i) grp[i] = classify(fol[i]);

        // ---------------- budget-aware root count: the point budget keeps only as many strands as fit (e.g. ~33k of
        // ~108k for long hair), so growing and detailing every root wasted ~2/3 of generation time (5.2 s, over the
        // 5 s limit). A pilot of 1500 roots estimates points per strand with detail()'s own resampling rule; roots are
        // then thinned at random (spatially uniform) to the budget plus a 2.2x margin for later simplification
        // (measured: simplification removes 30-60 % of points on straight and tied styles).
        {
            static const size_t envBudget = std::getenv("FBH_POINT_BUDGET") ? size_t(std::atol(std::getenv("FBH_POINT_BUDGET"))) : 0;
            const size_t pb = envBudget ? envBudget : size_t(G.pointBudget);
            size_t n0 = fol.size();
            size_t pilot = std::min<size_t>(n0, 1500);
            if (pilot > 0) {
                CurlModel cm = curlModel();
                bool curly = cm.r > 1e-4f;
                float segLen = curly ? std::max(0.0008f, cm.period / float(cm.ptsPerTurn)) : 0.004f;
                std::vector<double> pts(pilot, 0.0);
                #pragma omp parallel for schedule(dynamic, 16)
                for (int k = 0; k < int(pilot); ++k) {
                    size_t i = size_t(k) * n0 / pilot;
                    auto b0 = grow(fol[i], grp[i], uint32_t(i) * 2654435761u + G.seed, false);
                    float L = polyLength(b0);
                    int n = std::clamp(int(L / segLen) + 2, 4, G.maxPointsPerStrand);
                    if (L < 0.05f && !curly) n = std::clamp(n, 4, 18);
                    pts[size_t(k)] = double(n);
                }
                double mean = 0.0;
                for (double v : pts) mean += v;
                mean /= double(pilot);
                size_t fit = size_t(double(pb) / std::max(1.0, mean) * 2.2);
                if (fit < n0) {
                    std::vector<size_t> idx(n0);
                    std::iota(idx.begin(), idx.end(), size_t(0));
                    std::shuffle(idx.begin(), idx.end(), rng);
                    idx.resize(fit);
                    std::sort(idx.begin(), idx.end());
                    std::vector<ScalpPoint> f2; std::vector<int> g2;
                    f2.reserve(fit); g2.reserve(fit);
                    for (size_t i : idx) { f2.push_back(fol[i]); g2.push_back(grp[i]); }
                    fol.swap(f2); grp.swap(g2);
                    nF = fol.size();
                }
            }
        }
        stageMark("guides");
        // ---------------- guides: Poisson subset per group
        std::vector<int> guideOf = pickPoisson(fol, grp, G.guideCount, rng);
        std::vector<int> guideIdx;
        for (size_t i = 0; i < nF; ++i) if (guideOf[i] == int(i)) guideIdx.push_back(int(i));
        // clump centres: coarser Poisson subset of guides
        float clumpR = glm::clamp(S.clumpSizeMm, 2.0f, 30.0f) * 1e-3f;

        coversEarsOff_ = (!S.ties.empty() || S.tuckBehindEars || S.flow == FlowMode::Radial || S.lengthSideCm < 8.0f);
        // ---------------- French braid sections: root-strip centroid per (tie, crossing, side)
        {
            std::unordered_map<long long, std::pair<glm::vec3, int>> acc;
            std::vector<std::pair<long long, size_t>> members;
            for (size_t i = 0; i < nF; ++i) {
                if (grp[i] < 2) continue;
                int ti = grp[i] - 2;
                const TieSpec& t = S.ties[ti];
                if (t.kind != TieKind::ScalpBraid || braidPath_[ti].size() < 2) continue;   // P10 X82: Dutch sections too
                float side; int bi, kq;
                scalpBraidJoin(fol[i].p + fol[i].n * 0.0004f, ti, uint32_t(i) * 2654435761u + G.seed, side, bi, kq);
                long long sk = (long long)ti * 100000 + kq * 2 + (side > 0.0f ? 1 : 0);
                auto& a2 = acc[sk];
                a2.first += fol[i].p; a2.second++;
                members.push_back({sk, i});
            }
            sectionRoot_.clear();
            std::unordered_map<long long, std::pair<float, int>> var;
            for (auto& kv : acc) kv.second.first /= float(kv.second.second);
            for (auto& m : members) { auto& v = var[m.first]; float d = glm::length(fol[m.second].p - acc[m.first].first); v.first += d * d; v.second++; }
            for (auto& kv : acc) sectionRoot_[kv.first] = glm::vec4(kv.second.first, std::sqrt(var[kv.first].first / float(std::max(1, var[kv.first].second))));
            if (std::getenv("FBH_SECTION_DEBUG")) for (auto& kv : acc) std::printf("section %lld: %d roots, centroid rel C (%.0f %.0f %.0f) mm, rms %.1f mm\n", kv.first, kv.second.second,
                (kv.second.first.x - H.C.x) * 1e3f, (kv.second.first.y - H.C.y) * 1e3f, (kv.second.first.z - H.C.z) * 1e3f, sectionRoot_[kv.first].w * 1e3f);
        }
        stageMark("grow");
        // ---------------- grow all base curves (centre lines) in parallel
        std::vector<std::vector<glm::vec3>> base(nF);
        std::vector<std::vector<float>> baseCrest(nF);   // P9 X66: woven braid / bun coil occlusion per base point
        std::vector<float> lenEff(nF), bareRun(nF, 0.0f);
        #pragma omp parallel for schedule(dynamic, 64)
        for (int i = 0; i < (int)nF; ++i) {
            base[i] = grow(fol[i], grp[i], uint32_t(i) * 2654435761u + G.seed, false, &baseCrest[i], &bareRun[i]);
        }
        if (ph()) followNeighbours(base, bareRun, fol, grp);
        // Only regularize outer silhouette when loose hair genuinely drapes OVER the ears (!coversEarsOff_);
        // running this on tucked bobs (coversEarsOff_ == true) propagated temple/ear radius behind the ears into lateral puffs!
        if (!coversEarsOff_ && S.curlPattern < 2.5f) regularizeSilhouette(base, grp);
        // clump assignment: nearest clump-centre guide within the group
        std::vector<int> clumpOf(nF, -1);
        {
            std::vector<int> centres;
            std::vector<glm::vec3> cpos;
            for (int gi : guideIdx) {
                bool far = true;
                for (size_t c = 0; c < centres.size() && far; ++c)
                    if (grp[centres[c]] == grp[gi] && glm::length(cpos[c] - fol[gi].p) < clumpR) far = false;
                if (far) { centres.push_back(gi); cpos.push_back(fol[gi].p); }
            }
            auto cellOf = [&](const glm::vec3& p) {
                return glm::ivec3(glm::floor(p / (clumpR * 2.0f)));
            };
            std::unordered_map<long long, std::vector<int>> grid;
            auto key = [](glm::ivec3 c) { return ((long long)(c.x + 512) << 40) | ((long long)(c.y + 512) << 20) | (long long)(c.z + 512); };
            for (size_t c = 0; c < centres.size(); ++c) grid[key(cellOf(cpos[c]))].push_back(int(c));
            // a strand clumps with the nearby centre whose hair actually travels with it (mean base-curve
            // distance); never across a part or onto hair that falls elsewhere
            auto meanDiv = [&](int a, int b) {
                const auto& A = base[a]; const auto& B = base[b];
                float La = polyLength(A), Lb = polyLength(B), acc = 0.0f;
                float Lm = std::min(La, Lb);
                if (Lm < 1e-4f) return 1e9f;
                for (int k = 1; k <= 6; ++k) {
                    float sAbs = Lm * float(k) / 6.0f;
                    acc += glm::length(sampleCurve(A, sAbs / La) - sampleCurve(B, sAbs / Lb));
                }
                return acc / 6.0f;
            };
            #pragma omp parallel for schedule(dynamic, 64)
            for (int i = 0; i < (int)nF; ++i) {
                glm::ivec3 ci = cellOf(fol[i].p);
                int cand[4] = {-1, -1, -1, -1}; float cd[4] = {1e9f, 1e9f, 1e9f, 1e9f};
                for (int dz = -1; dz <= 1; ++dz) for (int dy = -1; dy <= 1; ++dy) for (int dx = -1; dx <= 1; ++dx) {
                    auto it = grid.find(key(ci + glm::ivec3(dx, dy, dz)));
                    if (it == grid.end()) continue;
                    for (int c : it->second) {
                        if (grp[centres[c]] != grp[i]) continue;
                        float d = glm::length(cpos[c] - fol[i].p);
                        if (d >= cd[3]) continue;
                        int m = 3;
                        while (m > 0 && cd[m - 1] > d) { cd[m] = cd[m - 1]; cand[m] = cand[m - 1]; --m; }
                        cd[m] = d; cand[m] = centres[c];
                    }
                }
                float bestDiv = 0.012f; int best = -1;
                for (int m = 0; m < 4; ++m) {
                    if (cand[m] < 0) continue;
                    float dv = meanDiv(i, cand[m]);
                    if (dv < bestDiv) { bestDiv = dv; best = cand[m]; }
                }
                clumpOf[i] = best;
            }
        }
        // guide binding: nearest guide in group (precomputed by pickPoisson)

        stageMark("detail");
        // ---------------- render strands: clump + curl + frizz + 3D micro-AO
        std::vector<std::vector<glm::vec3>> fin(nF);
        std::vector<std::vector<float>> finBaseT(nF);
        std::vector<std::vector<uint8_t>> finShade(nF);
        #pragma omp parallel for schedule(dynamic, 64)
        for (int i = 0; i < (int)nF; ++i) {
            const auto& own = base[i];
            const std::vector<glm::vec3>* cc = (clumpOf[i] >= 0) ? &base[clumpOf[i]] : nullptr;
            detail(fol[i], grp[i], own, cc, clumpOf[i] >= 0 ? uint32_t(clumpOf[i]) : uint32_t(i), uint32_t(i), fin[i], finBaseT[i], finShade[i],
                   baseCrest[i].size() == own.size() ? &baseCrest[i] : nullptr);
        }
        // vellus / baby hairs along the hairline (bound to the nearest guide of the loose/bang group)
        std::vector<std::vector<glm::vec3>> velFin(vellus.size());
        std::vector<std::vector<float>> velT(vellus.size());
        #pragma omp parallel for schedule(static)
        for (int i = 0; i < (int)vellus.size(); ++i) growVellus(vellus[i], uint32_t(i) * 747796405u + 17u, velFin[i], velT[i]);

        stageMark("assemble_guides");
        // ---------------- assemble guides
        {
            std::vector<int> activeGuides;
            activeGuides.reserve(guideIdx.size());
            for (int fi : guideIdx) if (fin[fi].size() >= 2) activeGuides.push_back(fi);
            if (!activeGuides.empty()) guideIdx.swap(activeGuides);
        }
        int M = out.M;
        std::vector<int> guideSlot(nF, -1);
        for (size_t gi = 0; gi < guideIdx.size(); ++gi) guideSlot[guideIdx[gi]] = int(gi);
        int nG = int(guideIdx.size());
        out.guideRest.resize(size_t(nG) * M);
        out.guideRestFrame.resize(size_t(nG) * M);
        out.guideGroup.resize(nG);
        out.guidePinned.resize(nG);
        out.guideStiff.resize(nG);
        out.guideLocalStiff.resize(nG);
        out.guideSegLen.resize(nG);
        std::vector<std::vector<glm::mat3>> gFrames(nG);
        for (int g = 0; g < nG; ++g) {
            int fi = guideIdx[g];
            // braid guides follow the braid centre line (own scalp route, then the shared braid path), so a
            // braid moves as one rope instead of unravelling woven guide paths
            auto rs = resampleByArc(isBraidGroup(grp[fi]) ? braidCentreGuide(base[fi], grp[fi] - 2) : base[fi], M);
            restClear(rs);
            transportFrames(rs, fol[fi].n, gFrames[g]);
            for (int k = 0; k < M; ++k) {
                out.guideRest[size_t(g) * M + k] = rs[k];
                out.guideRestFrame[size_t(g) * M + k] = glm::quat_cast(gFrames[g][k]);
            }
            out.guideGroup[g] = grp[fi];
            out.guideSegLen[g] = polyLength(rs) / float(M - 1);
            guidePhysics(grp[fi], rs, out.guidePinned[g], out.guideStiff[g], out.guideLocalStiff[g]);
        }

        // vellus binding: nearest guide by root
        std::vector<int> velGuide(vellus.size(), -1);
        for (size_t v = 0; v < vellus.size(); ++v) {
            float bd = 1e9f;
            for (int g = 0; g < nG; ++g) {
                float d = glm::length(out.guideRest[size_t(g) * M] - vellus[v].p);
                if (d < bd) { bd = d; velGuide[v] = g; }
            }
        }

        stageMark("assemble_strands");
        // ---------------- assemble render strands sorted by guide
        struct Item { int guide; int src; bool vel; };
        std::vector<Item> items;
        items.reserve(nF + vellus.size());
        // binding: among the 6 nearest same-group guides (by root), the one closest to the whole strand
        // (mean distance at matching parameter) -> small skinning offsets, no long lever arms
        std::vector<int> bindG(nF, -1);
        std::vector<float> bindDist(nF, 0.0f);
        #pragma omp parallel for schedule(dynamic, 64)
        for (int i = 0; i < (int)nF; ++i) {
            if (guideOf[i] < 0 || fin[i].size() < 2) continue;
            int cand[7]; float cd[7];
            for (int c = 0; c < 7; ++c) { cand[c] = -1; cd[c] = 1e9f; }
            for (int g = 0; g < nG; ++g) {
                if (out.guideGroup[g] != grp[i]) continue;
                float d = glm::length(out.guideRest[size_t(g) * M] - fol[i].p);
                if (d >= cd[5]) continue;
                int c = 5;
                while (c > 0 && cd[c - 1] > d) { cd[c] = cd[c - 1]; cand[c] = cand[c - 1]; --c; }
                cd[c] = d; cand[c] = g;
            }
            // the clump centre the strand is pulled toward is always a candidate
            if (clumpOf[i] >= 0 && guideSlot[clumpOf[i]] >= 0) cand[6] = guideSlot[clumpOf[i]];
            float best = 1e9f; int bg = (guideOf[i] >= 0 && guideSlot[guideOf[i]] >= 0) ? guideSlot[guideOf[i]] : cand[0];
            if (bg < 0) continue;
            const auto& P = fin[i];
            const auto& T = finBaseT[i];
            for (int c = 0; c < 7; ++c) {
                if (cand[c] < 0) continue;
                float acc = 0.0f; int cnt = 0;
                for (size_t k = 0; k < P.size(); k += 2) {
                    float gp = glm::clamp(T[k] / std::max(1e-4f, out.guideSegLen[cand[c]] * float(M - 1)), 0.0f, 1.0f) * float(M - 1);
                    int k0 = std::min(int(gp), M - 2);
                    glm::vec3 G = glm::mix(out.guideRest[size_t(cand[c]) * M + k0], out.guideRest[size_t(cand[c]) * M + k0 + 1], gp - float(k0));
                    acc += glm::length(P[k] - G); cnt++;
                }
                acc /= float(std::max(1, cnt));
                if (acc < best) { best = acc; bg = cand[c]; }
            }
            bindG[i] = bg;
            // divergence of the un-curled base curve from the chosen guide (curl structure excluded)
            {
                const auto& B = base[i];
                float Lb = polyLength(B), acc = 0.0f; int cnt = 0;
                float Lg = std::max(1e-4f, out.guideSegLen[bg] * float(M - 1));
                for (int k = 0; k < 8; ++k) {
                    float sAbs = Lb * float(k) / 7.0f;
                    glm::vec3 pb = sampleCurve(resampleByArc(B, 16), float(k) / 7.0f);
                    float gp = glm::clamp(sAbs / Lg, 0.0f, 1.0f) * float(M - 1);
                    int k0 = std::min(int(gp), M - 2);
                    acc += glm::length(pb - glm::mix(out.guideRest[size_t(bg) * M + k0], out.guideRest[size_t(bg) * M + k0 + 1], gp - float(k0)));
                    cnt++;
                }
                bindDist[i] = acc / float(cnt);
            }
        }
        // strands that diverge from every nearby guide (e.g. draping on the other side of a shoulder)
        // become guides themselves, so they are simulated instead of inferred from a distant guide
        int promoted = 0;
        for (size_t i = 0; i < nF; ++i) {
            if (bindG[i] < 0 || bindDist[i] < 0.015f || guideSlot[i] >= 0) continue;
            if (promoted >= G.guideCount / 3) break; // simulation budget
            auto rs = resampleByArc(base[i], M);
            if (rs.size() != size_t(M)) continue;
            restClear(rs);
            std::vector<glm::mat3> Fr;
            transportFrames(rs, fol[i].n, Fr);
            for (int k = 0; k < M; ++k) {
                out.guideRest.push_back(rs[k]);
                out.guideRestFrame.push_back(glm::quat_cast(Fr[k]));
            }
            out.guideGroup.push_back(grp[i]);
            out.guideSegLen.push_back(polyLength(rs) / float(M - 1));
            int pin; float st, ls;
            guidePhysics(grp[i], rs, pin, st, ls);
            out.guidePinned.push_back(pin); out.guideStiff.push_back(st); out.guideLocalStiff.push_back(ls);
            bindG[i] = nG++;
            promoted++;
        }
        out.stats.promotedGuides = promoted;
        out.stats.frontHairlineY = frontHairlineY_;
        static const bool onlyVellus = std::getenv("FBH_ONLY_VELLUS") != nullptr; // diagnostic
        for (size_t i = 0; i < nF; ++i) if (bindG[i] >= 0 && !onlyVellus) items.push_back({bindG[i], int(i), false});
        for (size_t v = 0; v < vellus.size(); ++v) if (velGuide[v] >= 0 && velFin[v].size() >= 2) items.push_back({velGuide[v], int(v), true});
        std::stable_sort(items.begin(), items.end(), [](const Item& a, const Item& b) { return a.guide < b.guide; });
        // shuffle within each guide so LOD prefixes are spatially uniform
        for (size_t b = 0; b < items.size();) {
            size_t e = b;
            while (e < items.size() && items[e].guide == items[b].guide) ++e;
            std::shuffle(items.begin() + b, items.begin() + e, rng);
            b = e;
        }
        // point budget: keep a uniform random subset of strands, widen the remaining wisps to conserve coverage
        float widthComp = 1.0f;
        {
            size_t tot = 0;
            for (auto& it : items) tot += it.vel ? velFin[it.src].size() : fin[it.src].size();
            static const size_t envBudget = std::getenv("FBH_POINT_BUDGET") ? size_t(std::atol(std::getenv("FBH_POINT_BUDGET"))) : 0; // diagnostic
            const size_t pb = envBudget ? envBudget : size_t(G.pointBudget);
            if (tot > pb) {
                std::vector<Item> sh = items;
                std::shuffle(sh.begin(), sh.end(), rng);
                std::vector<Item> kept;
                size_t acc = 0;
                for (auto& it : sh) {
                    size_t c = it.vel ? velFin[it.src].size() : fin[it.src].size();
                    if (acc + c > pb) continue;
                    acc += c; kept.push_back(it);
                }
                widthComp = std::sqrt(float(items.size()) / float(std::max<size_t>(1, kept.size())));
                std::stable_sort(kept.begin(), kept.end(), [](const Item& a, const Item& b) { return a.guide < b.guide; });
                out.stats.clampedByBudget = int(items.size() - kept.size());
                items.swap(kept);
            }
        }
        stageMark("longbind");
        // Strands whose rest offset from their bound guide exceeds 6 cm anywhere cannot be skinned plausibly (e.g. a
        // sideburn strand bound to a much shorter tied guide: its arc length saturates at the guide's free tip and a
        // 10-13 cm lever swung its root through the face in strong wind). The promotion budget above is exhausted on
        // tied styles, so they are dropped and counted.
        {
            std::vector<Item> kept;
            kept.reserve(items.size());
            for (const auto& it : items) {
                const auto& P = it.vel ? velFin[it.src] : fin[it.src];
                const auto& BT = it.vel ? velT[it.src] : finBaseT[it.src];
                float Lg = std::max(1e-4f, out.guideSegLen[it.guide] * float(M - 1));
                bool braid = !it.vel && isBraidGroup(grp[it.src]);
                // only the hazard: a long lever on the near-root half carried by a free (simulated) guide node; bun
                // wraps and braid weaves sit at large offsets from pinned, rigid guide sections and are kept
                // "near-root" by the rendered strand's own arc fraction (braid fibres map to their guide by normalized
                // base parameter, which can place a root vertex on the free tail)
                float worst = 0.0f, Ls = std::max(1e-5f, polyLength(P)), acc = 0.0f;
                for (size_t k = 0; k < P.size(); ++k) {
                    if (k) acc += glm::length(P[k] - P[k - 1]);
                    float tMap = (braid && BT.back() > 0.7f * Lg) ? BT[k] / std::max(1e-5f, BT.back()) : BT[k] / Lg; // coverage strands: absolute arc
                    float gp = glm::clamp(tMap, 0.0f, 1.0f) * float(M - 1);
                    int k0 = std::min(int(gp), M - 2);
                    if (gp < float(out.guidePinned[it.guide] - 1) || acc / Ls > 0.5f) continue;
                    glm::vec3 Gp = glm::mix(out.guideRest[size_t(it.guide) * M + k0], out.guideRest[size_t(it.guide) * M + k0 + 1], gp - float(k0));
                    worst = std::max(worst, glm::length(P[k] - Gp));
                }
                if (worst > 0.06f) { out.stats.droppedLongBind++; continue; }
                kept.push_back(it);
            }
            items.swap(kept);
        }
        // Core-first order within each guide: lower tiers draw a prefix of each guide's strands. A random prefix drew
        // single fibres scattered across every lock (the interactive "wire" look: ~1.5k curly strands on HD 2000); the
        // strands nearest the guide centre line form each lock's core, so a prefix of them reads as coherent locks and
        // ringlets. The full set (hero tier) is unchanged. Vellus keep their place at the end of the order.
        if (!std::getenv("FBH_RANDOM_PREFIX")) {
            auto coreDist = [&](const Item& it) -> float {
                if (it.vel) return 1e9f;
                const auto& P = fin[it.src];
                if (P.size() < 2) return 1e9f;
                float acc = 0.0f;
                for (int j = 1; j <= 4; ++j) {
                    float t = float(j) / 5.0f;
                    glm::vec3 sp = P[std::min(P.size() - 1, size_t(t * float(P.size() - 1)))];
                    glm::vec3 gp = out.guideRest[size_t(it.guide) * size_t(M) + size_t(std::min(M - 1, int(t * float(M - 1))))];
                    acc += glm::length(sp - gp);
                }
                return acc;
            };
            std::vector<float> cd(items.size());
            for (size_t i = 0; i < items.size(); ++i) cd[i] = coreDist(items[i]);
            std::vector<size_t> ord(items.size());
            std::iota(ord.begin(), ord.end(), size_t(0));
            std::stable_sort(ord.begin(), ord.end(), [&](size_t a2, size_t b2) {
                if (items[a2].guide != items[b2].guide) return items[a2].guide < items[b2].guide;
                return cd[a2] < cd[b2];
            });
            std::vector<Item> re;
            re.reserve(items.size());
            for (size_t i : ord) re.push_back(items[i]);
            // Stratified Lock-Shell Interleaving within each guide:
            // Pure core-first placed all q0 strands on the dead-center 0.3mm spine (creating macaroni tubes) and hid 100% of vellus hairs.
            // Interleaving 4 radial shells (core -> mid -> outer -> halo) keeps locks anchored while giving q0 genuine 3D ribbon width & hairline softness!
            for (size_t b = 0; b < re.size();) {
                size_t e = b;
                while (e < re.size() && re[e].guide == re[b].guide) ++e;
                size_t eReg = b;
                while (eReg < e && !re[eReg].vel) ++eReg;
                size_t nReg = eReg - b;
                if (nReg >= 6) {
                    std::vector<Item> strat;
                    strat.reserve(e - b);
                    size_t q = (nReg + 3) / 4;
                    for (size_t r = 0; r < q; ++r) {
                        for (size_t s = 0; s < 4; ++s) {
                            size_t idx = s * q + r;
                            if (idx < nReg) strat.push_back(re[b + idx]);
                        }
                    }
                    for (size_t v = eReg; v < e; ++v) strat.push_back(re[v]);
                    std::copy(strat.begin(), strat.end(), re.begin() + long(b));
                }
                b = e;
            }
            items.swap(re);
        }
        out.guideStrandBegin.assign(nG + 1, 0);
        size_t totalPts = 0;
        for (auto& it : items) totalPts += it.vel ? velFin[it.src].size() : fin[it.src].size();
        out.pos.reserve(totalPts); out.u.reserve(totalPts); out.gParam.reserve(totalPts); out.vertShade.reserve(totalPts);
        glm::vec3 sigBase = melaninSigma(S.eumelanin, S.pheomelanin);
        glm::vec3 sigHi = melaninSigma(S.highlightEumelanin, S.highlightPheomelanin);
        int curGuide = -1;
        for (size_t si = 0; si < items.size(); ++si) {
            const auto& it = items[si];
            while (curGuide < it.guide) { ++curGuide; out.guideStrandBegin[curGuide] = uint32_t(si); }
            const auto& P = it.vel ? velFin[it.src] : fin[it.src];
            const auto& BT = it.vel ? velT[it.src] : finBaseT[it.src];
            out.strandFirst.push_back(uint32_t(out.pos.size()));
            out.strandCount.push_back(uint32_t(P.size()));
            out.strandGuide.push_back(it.guide);
            uint32_t seedKey = uint32_t(it.src) * 9781u + (it.vel ? 7u : 0u);
            float seed = hash11(seedKey);
            out.strandSeed.push_back(seed);
            out.strandVellus.push_back(it.vel ? 1 : 0);
            // blunt-cut ends: sleek cut lengths stay crisp, while wispy fringes taper softly into feathered hair tips!
            out.strandBlunt.push_back(!it.vel && S.cutEnabled && (grp[it.src] == 0 || (grp[it.src] == 1 && S.bangsWispy < 0.25f)) ? 1 : 0);
            {
                // the same hashes that made the fibre escape in growTied / followBraid / detail
                const uint32_t gk = uint32_t(it.src) * 2654435761u + G.seed;
                const int gs = grp[it.src];
                bool loose = !it.vel && gs != 1 && hash11(uint32_t(it.src) ^ 0x34u) < S.flyaways * 0.05f;
                if (!it.vel && gs >= 2 && S.ties[gs - 2].kind == TieKind::Bun) loose = loose || hash11(gk ^ 0x3du) < kBunPulled() * S.flyaways;
                if (!it.vel && isBraidGroup(gs)) loose = loose || hash11(gk ^ 0x7au) < 0.035f * glm::clamp(S.flyaways * 3.0f, 0.3f, 1.3f);
                out.strandLoose.push_back(loose ? 1 : 0);
            }
            float wmul = 0.75f + 0.5f * hash11(seedKey ^ 0x51u);
            if (it.vel) wmul *= 0.45f;
            else if (isFaceStrand(fol[it.src])) wmul *= 1.25f;
            else if (grp[it.src] != 1) wmul *= glm::mix(1.0f, glm::mix(0.28f, 1.0f, edgeIn(fol[it.src])), std::max(std::max(edgeShort(), sweptEdge()), 0.75f));   // fine hair at the edge, tied or loose
            else if (grp[it.src] == 1) wmul *= 0.95f + 0.55f * (1.0f - S.bangsWispy);
            out.strandWidth.push_back(G.fiberWidthMm * 1e-3f * wmul * std::min(widthComp, 2.6f));
            // pigment: per-strand variation, highlights assigned per clump so streaks follow locks
            int clumpKey = (it.vel || clumpOf[it.src] < 0) ? it.src : clumpOf[it.src]; // unclumped strands select individually
            float hiSel = hash11(uint32_t(clumpKey) * 2246822519u + 3u);
            glm::vec3 sig = sigBase * (1.0f + S.pigmentVariation * (hash11(seedKey ^ 0xa7u) * 2.0f - 1.0f));
            // highlights are balayage-like: dark roots, pigment shifting toward the highlight along the lengths
            float hiW = (hiSel < S.highlightFraction) ? 0.75f + 0.25f * hash11(seedKey ^ 0x3cu) : 0.0f;
            out.strandHighlight.push_back(hiW);
            if (ph() && grp[it.src] < 2 && !P.empty()) sig *= photo_.tint(isFaceStrand(fol[it.src]) ? P[0] : P[P.size() * (S.lengthTopCm > 9.0f ? 6 : 3) / 10]);   // (a loose lock hangs over skin)
                // photographed colour where the strand shows
            if (hash11(seedKey ^ 0x99u) < S.gray) sig *= 0.03f;
            out.strandSigma.push_back(sig);
            float L = polyLength(P);
            float acc = 0;
            for (size_t k = 0; k < P.size(); ++k) {
                if (k) acc += glm::length(P[k] - P[k - 1]);
                out.pos.push_back(P[k]);
                out.u.push_back(L > 0 ? acc / L : 0.0f);
                out.vertShade.push_back(it.vel ? uint8_t(108) : finShade[it.src][k]);
                float Lg = std::max(1e-4f, out.guideSegLen[it.guide] * float(M - 1));
                // woven braid fibres are longer than the centre line they follow: map by normalized parameter
                float tMap = (!it.vel && isBraidGroup(grp[it.src]) && BT.back() > 0.7f * Lg) ? BT[k] / std::max(1e-5f, BT.back()) : BT[k] / Lg;
                out.gParam.push_back(glm::clamp(tMap, 0.0f, 1.0f) * float(M - 1));
            }
        }
        while (curGuide < nG) { ++curGuide; out.guideStrandBegin[curGuide] = uint32_t(items.size()); }
        out.baseSigma = sigBase;
        out.hiSigma = sigHi;
        out.tipLighten = S.tipLighten;
        buildScalpBase(out);
        out.tieCenters = tieCenter_; out.tieAxes = tieAxis_; out.tieRadii = tieRad_;
        if (!std::getenv("FBH_NO_SHELLS")) buildShells(out);
        out.stats.shellVerts = int(out.shellPos.size());

        stageMark("audit");
        // ---------------- audit (independent exact SDF + ear-pinna audit on ALL render points)
        int pen = 0, earOcc = 0;
        float minRoot = 1e9f;
        const bool exposeEars = (!S.ties.empty() || S.tuckBehindEars || S.flow == FlowMode::Radial || S.lengthSideCm < 8.0f);
        #pragma omp parallel for reduction(+:pen,earOcc) schedule(static)
        for (int s = 0; s < (int)out.strandFirst.size(); ++s) {
            uint32_t f0 = out.strandFirst[s], cnt = out.strandCount[s];
            for (uint32_t k = 1; k < cnt; ++k) {
                size_t pi = f0 + k;
                if (out.u[pi] >= 0.02f) {
                    glm::vec3 gg;
                    if (H.sdfExact(out.pos[pi], gg) < -0.0005f) {
                        pen++;
                        if (std::getenv("FBH_PEN_DEBUG")) {
                            glm::vec3 r = (out.pos[pi] - H.C) * 1e3f;
                            std::fprintf(stderr, "pen s%d k%u u=%.2f rel (%.1f %.1f %.1f) mm sd %.2f mm\n", s, k, out.u[pi], r.x, r.y, r.z, H.sdfExact(out.pos[pi], gg) * 1e3f);
                        }
                    }
                }
                if (exposeEars && H.anat.segmentEntersOuterEarPinna(toV(out.pos[pi - 1]), toV(out.pos[pi]), true)) {
                    earOcc++;
                }
            }
        }
        for (size_t s = 0; s < out.strandFirst.size(); ++s) {
            glm::vec3 gg;
            minRoot = std::min(minRoot, H.sdfExact(out.pos[out.strandFirst[s]], gg));
        }
        structureAudit(fin, grp, out.stats, &finShade);
        out.stats.penetratingPoints = pen;
        out.stats.earPinnaOccludingPts = earOcc;
        out.stats.minRootClearanceMm = minRoot * 1000.0f;
        out.stats.strands = int(out.strandFirst.size());
        out.stats.guides = nG;
        out.stats.points = int(out.pos.size());
        out.stats.vellus = int(vellus.size());
        stageMark("end");
        out.stats.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        return out;
    }

private:
    // P9: does the plait still weave and the bun still coil after detailing and collision cleanup?
    void structureAudit(const std::vector<std::vector<glm::vec3>>& fin, const std::vector<int>& grp, GroomStats& st,
                        const std::vector<std::vector<uint8_t>>* shade = nullptr) const {
        std::vector<float> ratios, turns;
        int contained = 0, braidN = 0, spiral = 0, bunN = 0;
        for (size_t i = 0; i < fin.size(); ++i) {
            const auto& P = fin[i];
            if (P.size() < 6 || grp[i] < 2) continue;
            int ti = grp[i] - 2;
            const TieSpec& t = S.ties[ti];
            if (isBraidGroup(grp[i])) {
                const auto& path = braidPath_[ti];
                const auto& F = braidFrames_[ti];
                if (path.size() < 8 || F.size() != path.size()) continue;
                int n = int(path.size());
                float Lp = polyLength(path), W = t.braidWidthCm * 0.01f, per = t.braidPeriodCm * 0.01f;
                int j0 = int((braidScalpFrac_[ti] + 0.04f) * float(n - 1)), j1 = int(0.85f * float(n - 1));
                if (j1 - j0 < 4) continue;
                int j = 0, crossings = 0, lastSign = 0, inHang = 0, out = 0;
                for (const auto& p : P) {
                    while (j + 1 < n && glm::length(path[j + 1] - p) <= glm::length(path[j] - p)) ++j;
                    if (j >= j0 && j <= j1) {
                        float lat = glm::dot(p - path[j], F[j][2]), dep = glm::dot(p - path[j], F[j][1]);
                        inHang++;
                        if (std::abs(lat) > 0.75f * W || std::abs(dep) > 0.60f * W) out++;
                        int sg = lat > 0.06f * W ? 1 : (lat < -0.06f * W ? -1 : 0);
                        if (sg != 0) { if (lastSign != 0 && sg != lastSign) crossings++; lastSign = sg; }
                    }
                }
                if (inHang < 8) continue;
                // expected: 2 crossings per weave cycle over the hanging path this fibre covered (P10 X84: the cycle
                // length follows the plait width; with a fixed period the expectation = 2 * arc / period)
                float sA = float(j0) / float(n - 1) * Lp, sB = float(std::min(j, j1)) / float(n - 1) * Lp;
                float expect = 2.0f * (braidPhaseAt(ti, sB) - braidPhaseAt(ti, sA));
                (void)per;
                if (expect >= 2.0f) ratios.push_back(float(crossings) / expect);
                braidN++;
                if (out <= inHang / 20) contained++;
            } else if (t.kind == TieKind::Bun) {
                glm::vec3 A = tieCenter_[ti], ax = tieAxis_[ti];
                glm::vec3 b1 = safeNorm(glm::cross(ax, glm::vec3(0, 1, 0)), glm::vec3(1, 0, 0)), b2 = glm::cross(ax, b1);
                float R = t.bunRadiusCm * 0.01f;
                float sweep = 0.0f, lastA = 0.0f; bool have = false;
                double sa = 0, sr = 0, saa = 0, sar = 0; int m = 0;
                for (const auto& p : P) {
                    glm::vec3 d = p - A;
                    glm::vec2 q(glm::dot(d, b1), glm::dot(d, b2));
                    float r = glm::length(q);
                    if (glm::length(d) > 1.6f * R || r < 0.05f * R) { have = false; continue; }
                    float ang = std::atan2(q.y, q.x);
                    if (have) { float da = ang - lastA; while (da > kPi) da -= 2.0f * kPi; while (da < -kPi) da += 2.0f * kPi; sweep += da; }
                    lastA = ang; have = true;
                    sa += std::abs(sweep); sr += r; saa += double(sweep) * sweep; sar += std::abs(sweep) * r; ++m;
                }
                if (m < 8) continue;
                bunN++;
                turns.push_back(std::abs(sweep) / (2.0f * kPi));
                double cov = sar / m - (sa / m) * (sr / m);
                if (cov > 0.0) spiral++;
            }
        }
        auto median = [](std::vector<float> v) { if (v.empty()) return -1.0f; std::nth_element(v.begin(), v.begin() + v.size() / 2, v.end()); return v[v.size() / 2]; };
        {   // bun rim clearance
            std::vector<float> gaps;
            for (size_t i = 0; i < fin.size(); ++i) {
                if (grp[i] < 2 || S.ties[grp[i] - 2].kind != TieKind::Bun) continue;
                int ti = grp[i] - 2;
                glm::vec3 A = tieCenter_[ti], ax = tieAxis_[ti];
                float R = S.ties[ti].bunRadiusCm * 0.01f;
                for (size_t k = 0; k < fin[i].size(); ++k) {
                    // coiled points only (shade bit 0): the sleek route climbing the scalp into the bun is not the bun
                    if (!shade || i >= shade->size() || k >= (*shade)[i].size() || !((*shade)[i][k] & 1u)) continue;
                    const glm::vec3& p = fin[i][k];
                    glm::vec3 d = p - A;
                    float h = glm::dot(d, ax), r = glm::length(d - ax * h);
                    if (r > 0.6f * R && r < 1.6f * R && h < 0.6f * R) { glm::vec3 g; gaps.push_back(H.sdf(p, g) * 1000.0f); }
                }
            }
            if (!gaps.empty()) {
                size_t q = gaps.size() / 10;
                std::nth_element(gaps.begin(), gaps.begin() + q, gaps.end());
                st.bunRimGapMm = gaps[q];
            }
        }
        if (braidN) { st.braidStitchRatio = median(ratios); st.braidContained = float(contained) / float(braidN); }
        if (bunN) { st.bunTurns = median(turns); st.bunSpiralFrac = float(spiral) / float(bunN); }
    }

    const HeadModel& H;
    StyleSpec S;
    GroomSettings G;
    float phFront_[2] = {1.6f, 1.6f};                // photographed long hair: azimuth (rad) of its front edge beside the neck, +x / -x side
    void findPhotoFront() {
        for (int sd = 0; sd < 2; ++sd)
            for (int k = 30; k <= 120; k += 3) {
                const float a = glm::radians(float(k)), e = glm::radians(-42.0f);
                const PhotoHair::Sample q = photo_.at(photo_.centre + glm::vec3((sd ? -1.0f : 1.0f) * std::sin(a) * std::cos(e), std::sin(e), std::cos(a) * std::cos(e)));
                if (q.density > 0.5f && q.heightW > 0.3f && q.height > 0.004f) { phFront_[sd] = a - 0.08f; break; }
            }
    }
    PhotoHair photo_;                                // decoded StyleSpec::photoHair (invalid = none)
    const PhotoHair* ph() const { return photo_.valid() ? &photo_ : nullptr; }

    // tie geometry
    std::vector<glm::vec3> tieCenter_, tieAxis_, tieNormal_;
    std::vector<float> tieRad_;
    std::vector<std::vector<glm::vec3>> tailCentre_; // ponytail tail centre line (falls from the elastic, collides)
    std::vector<std::vector<glm::vec3>> braidPath_;   // centre line (uniform arc), for Braid & ScalpBraid
    std::vector<std::vector<glm::mat3>> braidFrames_;
    std::vector<float> braidScalpFrac_;              // fraction of the path lying on the scalp
    std::vector<std::vector<float>> braidPhase_;     // P10 X84: weave phase (cycles) at each path node
    std::vector<float> braidLen_;                    // path length (cached for the phase lookups)
    bool coversEarsOff_ = true;                      // loose hair does not drape over the ears (tied / tucked / short)
    std::unordered_map<long long, glm::vec4> sectionRoot_; // French braid: root centroid + rms spread per (tie, crossing, side)

    // groups: 0 loose, 1 bangs, 2+i tie i
    int classify(const ScalpPoint& f) const {
        if (isBang(f)) return 1;
        if (isFaceStrand(f)) return 0;
        float px = partX();
        for (size_t i = 0; i < S.ties.size(); ++i) {
            const auto& t = S.ties[i];
            switch (t.region) {
                case TieRegion::All: return 2 + int(i);
                case TieRegion::Left: if (f.p.x >= px) return 2 + int(i); break;
                case TieRegion::Right: if (f.p.x < px) return 2 + int(i); break;
                case TieRegion::Top: {
                    float az, el; H.toSph(f.p, az, el);
                    float line = t.elevationDeg - 4.0f + 10.0f * std::cos(glm::radians(az)); // dips toward the back
                    if (el > line) return 2 + int(i);
                } break;
            }
        }
        return 0;
    }
    float partX() const { return partLineX(S, H); }
public:
    static float partLineX(const StyleSpec& s, const HeadModel& h) { return h.C.x + (s.part == PartType::Side ? s.partOffset * float(h.anat.rx) * 0.75f : 0.0f); }
    // a parting is combed by hand: not a ruled line (the same curve in fbh_scalp.frag)
    static float partWobble(float z) { return 0.0011f * std::sin(z * 95.0f) + 0.0005f * std::sin(z * 260.0f + 1.0f); }
    // Dark hair brushed to a tie lies in one direction and is glossier than the same hair hanging loose (fitted on photos).
    static float combGloss(const StyleSpec& sp) {
        for (const auto& t : sp.ties)
            if (t.kind == TieKind::Bun || t.kind == TieKind::Ponytail) return 1.0f + 0.5f * glm::smoothstep(3.0f, 7.0f, sp.eumelanin);
        return 1.0f;
    }
    // hair gathered as one from both sides of a parting shows it; hair combed straight back has none
    static bool hasPartLine(const StyleSpec& s) {
        return s.part != PartType::None && s.ties.size() == 1 && s.ties[0].region == TieRegion::All && s.ties[0].kind != TieKind::ScalpBraid;
    }
private:
    // Hair that slipped out of the tie: small groups of roots at the hairline before the ears and at the nape.
    // which: the group, side: +1 / -1, nape: behind the ear
    bool isFaceStrand(const ScalpPoint& f, int* which = nullptr, bool* nape = nullptr) const {
        if (S.faceStrands < 0.01f || S.ties.empty() || f.scalpDist > 0.011f || f.scalpDist < 0.002f) return false;
        const glm::vec3 d = f.p - H.C;
        if (std::abs(d.x) < 0.012f || d.y > 0.050f) return false;
        const float az = std::abs(std::atan2(d.x, d.z));
        const bool back = az > 2.0f;
        if (!back && (az < 1.02f || az > 1.34f)) return false;   // in front of the ear, not above it
        // along the hairline: by height beside the face, down behind the ear and round the nape at the back
        const float along = back ? az * 0.080f - d.y + 0.5f : d.y + 0.5f;
        const float cell = back ? 0.014f : 0.011f;
        const int c = int(std::floor(along / cell)) * 4 + (d.x > 0.0f ? 1 : 0) + (back ? 2 : 0);
        const uint32_t h = uint32_t(c) * 2654435761u + 0x5bd1u;
        // both sides loosen at about the same places, not in the same way
        if (hash11(uint32_t(c & ~1) * 2654435761u + 0x5bd1u) >= glm::clamp(S.faceStrands * (back ? 1.1f : 2.0f), 0.0f, 1.0f)) return false;
        const float mid = (std::floor(along / cell) + 0.3f + 0.4f * hash11(h ^ 0x11u)) * cell;
        if (std::abs(along - mid) > ((back ? 0.0007f : 0.0014f) + 0.0010f * hash11(h ^ 0x12u)) * std::min(1.3f, 0.4f + 0.6f * faceStrandThick())) return false;
        if (which) *which = c;
        if (nape) *nape = back;
        return true;
    }
    float faceStrandThick() const { const float t = glm::clamp(S.faceStrandsThick, 0.0f, 1.0f); return t < 0.5f ? 0.2f + 1.6f * t : 1.0f + 2.4f * (t - 0.5f); }   // 0.2 .. 1 .. 2.2 times the hairs
    // one such lock: out of the hairline, round the cheek or down the neck in one long bend of its own, hanging free. Its hairs start
    // together and drift apart towards the ends, a few of them on their own way
    std::vector<glm::vec3> growFaceStrand(const ScalpPoint& f, uint32_t key) const {
        int c = 0; bool back = false;
        isFaceStrand(f, &c, &back);
        const uint32_t h = uint32_t(c) * 2246822519u + 0x77u;
        const float own = hash11(key ^ 0x7u);
        float L = S.faceStrandsCm * 0.01f * (0.60f + 0.55f * hash11(h)) * (0.55f + 0.45f * std::sqrt(own));
        if (back) L *= 0.22f + 0.28f * hash11(h ^ 9u);
        const float sx = f.p.x >= H.C.x ? 1.0f : -1.0f;
        glm::vec3 dir = safeNorm(projT(back ? glm::vec3(sx * 0.25f, -1.0f, 0.1f) : glm::vec3(0.0f, -1.0f, 0.05f + 0.25f * hash11(h ^ 3u)), f.n) + f.n * 0.30f);
        const float wave = std::max(0.090f, L) * (0.85f + 0.50f * hash11(h ^ 5u)), ph0 = 2.0f * kPi * hash11(h ^ 6u);
        const float sway = 0.16f + 0.22f * hash11(h ^ 7u);
        const float shell = 0.0020f + 0.0022f * hash11(h ^ 8u) + 0.0010f * hash11(key ^ 0x9u);
        const float stray = hash11(key ^ 0x15u) < 0.20f ? 2.2f : 1.0f, fan = (back ? 0.11f : 0.028f) * stray;
        const glm::vec3 apart = glm::vec3(hash11(key ^ 0x16u) - 0.5f, 0.0f, hash11(key ^ 0x17u) - 0.5f) * (2.0f * fan);
        const glm::vec3 root = f.p + f.n * 0.0004f;
        std::vector<glm::vec3> pts{root};
        const float ds = 0.004f;
        for (float s = ds; s < L; s += ds) {
            const float a = 2.0f * kPi * s / wave + ph0, k = glm::smoothstep(0.0f, 0.05f, s);
            const glm::vec3 want = safeNorm(glm::vec3(sx * 0.6f * std::cos(a * 0.8f) * sway * k, -1.0f, std::sin(a) * sway * k) + apart * k);
            dir = safeNorm(dir + (want - dir) * 0.16f);
            pts.push_back(pts.back() + dir * ds);
        }
        const auto& ear = sx > 0.0f ? H.anat.earL : H.anat.earR;
        const float earRoom = 0.0065f + std::min(0.012f, 1.5f * curlModel().r);   // waves swing to both sides of this line
        // clear of the skin in one bend: pushed out point by point it followed every hollow with a kink
        for (int pass = 0; pass < 5; ++pass) {
            for (size_t k = 1; k < pts.size(); ++k) {
                glm::vec3 g;
                const float sd = H.sdf(pts[k], g), need = shell * glm::smoothstep(0.0f, 0.02f, float(k) * ds) + 0.0006f;
                if (sd < need) pts[k] += g * (need - sd);
                // past the ear on its own side of it: a lock that touches the ear is cut off there
                for (int e = 0; ear.valid && e < 30 && std::abs(pts[k].y - float(ear.center.y)) < 0.06f && H.earMaskDist(pts[k]) < earRoom; ++e) pts[k].z += back ? -0.001f : 0.001f;
            }
            if (pass == 4 || pts.size() < 5) break;
            for (int it = 0; it < 6; ++it)
                for (size_t k = 2; k + 1 < pts.size(); ++k) pts[k] = glm::mix(pts[k], 0.5f * (pts[k - 1] + pts[k + 1]), 0.5f);
        }
        return pts;
    }
    bool isBang(const ScalpPoint& f) const {
        if (S.bangsLengthCm <= 0.1f) return false;
        glm::vec3 d = f.p - H.C;
        if (d.z < 0.012f) return false;
        float az, el; H.toSph(f.p, az, el);
        float halfW = glm::mix(18.0f, 62.0f, glm::clamp(S.bangsWidth, 0.0f, 1.0f));
        float azRel = az;
        if (std::abs(azRel) > halfW) return false;
        // fringe section: front wedge reaching back from the hairline
        float depth = glm::mix(0.030f, 0.055f, glm::clamp(S.bangsWidth, 0.0f, 1.0f)) * (1.0f - 0.45f * std::pow(std::abs(azRel) / halfW, 2.0f));
        return f.scalpDist < depth;
    }

    float frontHairlineY_ = 0.1f;
    void computeFrontHairline() {
        frontHairlineY_ = H.C.y + 0.06f;
        for (float el = -10.0f; el < 80.0f; el += 1.0f) {
            glm::vec3 n;
            glm::vec3 p = H.surfacePoint(0.0f, el, 0.0f, &n);
            if (H.scalpDist(p, n, S.hairlineOffsetMm * 1e-3f, S.napeOffsetMm * 1e-3f, ph()) > 0.0f) { frontHairlineY_ = p.y - 0.004f; break; }
        }
    }
    void setupTies() {
        computeFrontHairline();
        for (size_t i = 0; i < S.ties.size(); ++i) {
            const auto& t = S.ties[i];
            glm::vec3 n;
            glm::vec3 c = H.surfacePoint(t.azimuthDeg, t.elevationDeg, t.liftMm * 1e-3f, &n);
            tieCenter_.push_back(c);
            tieNormal_.push_back(n);
            tieRad_.push_back(t.tieRadiusMm * 1e-3f);
            glm::vec3 axis;
            if (t.kind == TieKind::Bun) axis = n;
            else {
                // Natural elastic exit: arches gently out of the tie and falls cleanly with gravity
                axis = safeNorm(n * 0.48f + glm::vec3(0, -0.78f, 0));
            }
            tieAxis_.push_back(axis);
            tailCentre_.push_back(t.kind == TieKind::Ponytail
                ? resampleByArc(hangCurve(c + axis * 0.006f, axis, t.tailLengthCm * 0.012f, 0.040f, 0.012f), 96)
                : std::vector<glm::vec3>{});
            std::vector<glm::vec3> path;
            float scalpFrac = 0.0f;
            if (t.kind == TieKind::ScalpBraid) {
                path = scalpPath(t);
                float onScalp = polyLength(path);
                auto tail = hangCurve(path.back(), safeNorm(path.back() - path[path.size() - 2]), t.tailLengthCm * 0.01f, 0.06f, 0.012f);
                path.insert(path.end(), tail.begin() + 1, tail.end());
                scalpFrac = onScalp / std::max(1e-4f, polyLength(path));
            } else if (t.kind == TieKind::Braid) {
                path = hangCurve(c, axis, t.tailLengthCm * 0.01f, 0.05f, 0.010f);
            }
            if (!path.empty()) {
                path = resampleByArc(path, std::max(16, int(polyLength(path) / 0.003f)));
                std::vector<glm::mat3> F;
                // braid width plane: normal = outward from head (depth), binormal = lateral
                glm::vec3 nOut = safeNorm(path[0] - H.C);
                transportFrames(path, nOut, F);
                braidFrames_.push_back(F);
            } else braidFrames_.emplace_back();
            braidPath_.push_back(path);
            braidScalpFrac_.push_back(scalpFrac);
        }
        // P10 X84: a stitch is about as long as its section is wide. With one fixed period the wide scalp sections
        // (up to 1.4x the plait) wove short, steep stitches (photo: long, shallow chevrons) and the tapering tail kept
        // full-length ones. The phase advances by ds / (period * w(s)^gamma), w = the plait's common width factor.
        static const float gamma = std::getenv("FBH_PER_GAMMA") ? float(std::atof(std::getenv("FBH_PER_GAMMA"))) : 1.0f;
        braidPhase_.assign(S.ties.size(), {});
        braidLen_.assign(S.ties.size(), 0.0f);
        for (int ti = 0; ti < int(S.ties.size()); ++ti) {
            const auto& path = braidPath_[ti];
            if (path.size() < 2) continue;
            braidLen_[ti] = polyLength(path);
            const TieSpec& t = S.ties[ti];
            float Lp = polyLength(path), per = t.braidPeriodCm * 0.01f;
            int n = int(path.size());
            auto& ph = braidPhase_[ti];
            ph.assign(n, 0.0f);
            for (int k = 1; k < n; ++k) {
                float w = std::pow(std::max(0.2f, braidWidthFactor(ti, 0.5f * (float(k) + float(k - 1)) / float(n - 1))), gamma);
                ph[k] = ph[k - 1] + (Lp / float(n - 1)) / (per * w);
            }
        }
    }
    // French (flat) scalp section broadening over the hanging plait. P10 X84: 0.8 (P9 0.42): the photographed scalp
    // plait spans about half the head width with long chevron stitches; the hanging plait keeps its width
    static float kScalpBroad() {
        static const float b = std::getenv("FBH_BROAD") ? float(std::atof(std::getenv("FBH_BROAD"))) : 0.80f;
        return b;
    }
    // the plait's common width factor along its path (gather on the scalp x tail taper x scalp broadening)
    float braidWidthFactor(int ti, float a) const {
        const TieSpec& t = S.ties[ti];
        const float frac = braidScalpFrac_[ti];
        const bool flat = !t.raised && frac > 0.0f;
        float gather = 1.0f;
        if (frac > 0.0f) {
            float s01 = glm::clamp(a / std::max(0.05f, frac), 0.0f, 1.0f);
            gather = flat ? glm::mix(0.38f, 1.0f, glm::smoothstep(0.0f, 0.55f, s01)) : glm::mix(0.28f, 1.0f, std::sqrt(s01));
        }
        float taper = (a > frac) ? glm::mix(1.0f, flat ? 0.58f : 0.66f, glm::clamp((a - frac) / std::max(0.05f, 1.0f - frac), 0.0f, 1.0f)) : 1.0f;
        float broad = flat ? 1.0f + kScalpBroad() * (1.0f - glm::smoothstep(frac * 0.78f, frac * 1.05f, a)) * glm::smoothstep(0.05f, frac * 0.35f, a) : 1.0f;
        return gather * taper * broad;
    }
    // weave phase in cycles at arc length s along the braid path, and its inverse
    float braidPhaseAt(int ti, float sArc) const {
        const auto& ph = braidPhase_[ti];
        int n = int(ph.size());
        float Lp = braidLen_[ti];
        float f = glm::clamp(sArc / std::max(1e-6f, Lp), 0.0f, 1.0f) * float(n - 1);
        int i = std::min(int(f), n - 2);
        float e = sArc - Lp;   // beyond the end: continue at the last rate
        if (e > 0.0f) return ph[n - 1] + e * (ph[n - 1] - ph[n - 2]) / std::max(1e-6f, Lp / float(n - 1));
        if (sArc < 0.0f) return sArc * (ph[1] - ph[0]) / std::max(1e-6f, Lp / float(n - 1));
        return glm::mix(ph[i], ph[i + 1], f - float(i));
    }
    float braidArcAtPhase(int ti, float phase) const {
        const auto& ph = braidPhase_[ti];
        int n = int(ph.size());
        float Lp = braidLen_[ti], seg = Lp / float(n - 1);
        if (phase <= 0.0f) return phase / std::max(1e-6f, ph[1] - ph[0]) * seg;
        if (phase >= ph[n - 1]) return Lp + (phase - ph[n - 1]) / std::max(1e-6f, ph[n - 1] - ph[n - 2]) * seg;
        int i = int(std::upper_bound(ph.begin(), ph.end(), phase) - ph.begin()) - 1;
        i = std::clamp(i, 0, n - 2);
        return (float(i) + (phase - ph[i]) / std::max(1e-6f, ph[i + 1] - ph[i])) * seg;
    }

    // Surface path between two head-spherical points, lifted above the scalp.
    // Interpolated in sagittal coordinates (lateral angle, pitch in the y-z plane) so a braid that starts
    // beside the part runs back over the crown parallel to the midline, as scalp braids are plaited. A great
    // circle between an off-centre front point and a lateral nape point runs over the ear instead.
    std::vector<glm::vec3> scalpPath(const TieSpec& t) const {
        std::vector<glm::vec3> p;
        float lift = (t.raised ? 0.30f : 0.08f) * t.braidWidthCm * 0.01f; // a French braid lies in the hair, not on it
        int n = 64;
        auto sag = [](const glm::vec3& d, float& lam, float& th) {
            lam = std::asin(glm::clamp(d.x, -1.0f, 1.0f));
            th = std::atan2(d.y, d.z);
        };
        float l0, t0, l1, t1;
        // a scalp braid begins at the hairline: walk the start down the meridian to ~6 mm inside this
        // head's hairline (the preset elevation is only a hint, hairlines differ between subjects)
        float startEl = t.startElevationDeg;
        for (float el = t.startElevationDeg; el > -5.0f; el -= 1.0f) {
            glm::vec3 n;
            glm::vec3 q = H.surfacePoint(t.startAzimuthDeg, el, 0.0f, &n);
            if (H.scalpDist(q, n, S.hairlineOffsetMm * 1e-3f, S.napeOffsetMm * 1e-3f, ph()) < 0.006f) break;
            startEl = el;
        }
        sag(H.sphDir(t.startAzimuthDeg, startEl), l0, t0);
        sag(H.sphDir(t.azimuthDeg, t.elevationDeg), l1, t1);
        if (t1 < t0) t1 += 2.0f * kPi; // always pass over the top, front to back
        for (int i = 0; i < n; ++i) {
            float a = float(i) / float(n - 1);
            // the lateral offset widens mostly over the crown, then holds down the occiput
            float lam = glm::mix(l0, l1, glm::smoothstep(0.0f, 0.65f, a));
            float th = glm::mix(t0, t1, a);
            glm::vec3 d(std::sin(lam), std::cos(lam) * std::sin(th), std::cos(lam) * std::cos(th));
            float az, el;
            H.toSph(H.C + d, az, el);
            p.push_back(H.surfacePoint(az, el, lift));
        }
        return p;
    }

    // A strand falling from p0 in direction d0 under gravity, colliding with head/body.
    std::vector<glm::vec3> hangCurve(glm::vec3 p, glm::vec3 d, float L, float bendLen, float shell) const {
        std::vector<glm::vec3> out{p};
        float ds = 0.003f, s = 0;
        while (s < L) {
            d = safeNorm(d + (glm::vec3(0, -1, 0) - d) * std::min(1.0f, ds / bendLen));
            glm::vec3 q = p + d * ds;
            glm::vec3 g;
            float sd = H.sdf(q, g);
            if (sd < shell) q += g * (shell - sd);
            d = safeNorm(q - p, d);
            p = q; s += ds;
            out.push_back(p);
        }
        return out;
    }

    // Guide rest nodes keep >= 3 mm head clearance (the sim collides at 2.2 mm): bun wraps and braid paths touching
    // the scalp were projected out on the first simulation step, a 50-75 mm "settle pop" when physics started.
    // Render offsets are derived from the guide rest at upload, so skinning stays consistent.
    void restClear(std::vector<glm::vec3>& rs) const {
        if (rs.size() < 2) return;
        const std::vector<glm::vec3> rs0 = rs;
        glm::vec3 carry(0.0f);
        for (size_t k = 1; k < rs.size(); ++k) {
            const float seg0 = glm::length(rs0[k] - rs0[k - 1]);
            rs[k] = rs0[k] + carry;
            for (int it = 0; it < 3; ++it) {
                glm::vec3 g;
                float sd = H.sdf(rs[k], g);
                if (sd >= 0.003f) break;
                rs[k] += g * (0.0032f - sd);
            }
            const float maxStep = std::max(0.0035f, seg0 * 1.6f);
            glm::vec3 d = rs[k] - rs[k - 1];
            float dl = glm::length(d);
            if (dl > maxStep) {
                glm::vec3 q = rs[k - 1] + (d / dl) * maxStep;
                for (int it = 0; it < 3; ++it) {
                    glm::vec3 g;
                    float sd = H.sdf(q, g);
                    if (sd >= 0.003f) break;
                    q += g * (0.0032f - sd);
                }
                if (glm::length(q - rs[k - 1]) < dl) rs[k] = q;
            }
            carry = rs[k] - rs0[k];
        }
    }

    bool isBraidGroup(int grp) const {
        if (grp < 2) return false;
        auto k = S.ties[grp - 2].kind;
        return k == TieKind::Braid || k == TieKind::ScalpBraid;
    }
    std::vector<glm::vec3> braidCentreGuide(const std::vector<glm::vec3>& strand, int ti) const {
        const auto& path = braidPath_[ti];
        if (path.size() < 2 || strand.size() < 2) return strand;
        float joinR = S.ties[ti].braidWidthCm * 0.01f * 0.6f;
        for (size_t k = 0; k < strand.size(); ++k) {
            float bd = 1e9f; size_t bi = 0;
            for (size_t j = 0; j < path.size(); ++j) { float d = glm::length(path[j] - strand[k]); if (d < bd) { bd = d; bi = j; } }
            if (bd < joinR) {
                std::vector<glm::vec3> c(strand.begin(), strand.begin() + long(k) + 1);
                c.insert(c.end(), path.begin() + long(bi), path.end());
                return c;
            }
        }
        return strand;
    }

    // ---- length & texture fields
    float lengthField(const ScalpPoint& f) const {
        float az, el; H.toSph(f.p, az, el);
        float a = std::abs(az);
        float front = 1.0f - glm::smoothstep(30.0f, 100.0f, a), back = glm::smoothstep(100.0f, 165.0f, a);
        float side = std::max(0.0f, 1.0f - front - back);
        float top = glm::smoothstep(25.0f, 65.0f, el);
        float L = S.lengthSideCm * side + S.lengthBackCm * back + S.lengthSideCm * front;
        L = glm::mix(L, S.lengthTopCm, top * 0.7f);
        // layering: shorter layers higher on the head
        float layer = glm::clamp(S.layering, 0.0f, 1.0f) * glm::smoothstep(-10.0f, 60.0f, el);
        L *= (1.0f - 0.55f * layer);
        // taper: sides and back run down to clipper length below the taper line (barber's fade), the top keeps its length
        if (S.taper > 0.0f) {
            float low = 1.0f - glm::smoothstep(S.taperHeightDeg - 30.0f, S.taperHeightDeg + 10.0f, el);
            L = glm::mix(L, std::min(L, 0.6f), glm::clamp(S.taper, 0.0f, 1.0f) * low * (1.0f - top));
        }
        if (ph()) {
            const PhotoHair::Sample s = photo_.at(f.p);
            if (s.lengthK != 1.0f) return std::max(0.25f, L * s.lengthK) * 0.01f;
        }
        L = std::max(S.taper > 0.0f ? 0.5f : 0.8f, L);
        // the last centimetre before the hairline carries finer, shorter hair: without it short cuts and coils ended in
        // full-length strands lying on the bare forehead, temple and nape
        L = glm::mix(L, glm::mix(std::min(0.32f * L, 0.7f), L, edgeIn(f)), edgeShort());
        return L * 0.01f;
    }
    // 0 on the hairline (or at the ear) .. 1 well inside the hair; how much of the edge treatment a style takes
    // (all of it for short cuts and afros, none for hair long enough to fall over the edge)
    static float edgeIn(const ScalpPoint& f) { return glm::smoothstep(0.002f, 0.018f, f.scalpDist); }
    float edgeShort() const {
        if (S.flow == FlowMode::Radial) return 1.0f;
        return 1.0f - glm::smoothstep(7.0f, 14.0f, std::max(S.lengthSideCm, 0.7f * S.lengthTopCm));
    }
    // hair combed back shows its whole front edge at any length: fine hairs, not all parallel (a comb's teeth otherwise)
    float sweptEdge() const { return S.flow == FlowMode::SweptBack ? 0.85f : 0.0f; }
    // Geometric curl model (Andre-style types). Waves are planar sines; curls are helices whose
    // pitch follows from radius and shrinkage: P = 2 pi r s / sqrt(1 - s^2), so the fibre length per
    // unit of hanging length is exactly 1/s (no hidden extra length, no chord "bristles").
    struct CurlModel { float r = 0, shrink = 1, period = 1, helix = 0; int ptsPerTurn = 10; };
    CurlModel curlModel() const {
        CurlModel c;
        float p = glm::clamp(S.curlPattern, 1.0f, 4.8f);
        auto helixPitch = [](float r, float s) { return 2.0f * kPi * r * s / std::sqrt(std::max(1e-4f, 1.0f - s * s)); };
        auto sineShrink = [](float A, float lam) { float k = kPi * A / lam; return 1.0f / std::sqrt(1.0f + 2.0f * k * k); };
        if (p < 2.0f) {
            float t = p - 1.0f;
            c.r = 0.008f * t; c.period = glm::mix(0.16f, 0.075f, t); c.helix = 0.0f;
            c.shrink = sineShrink(c.r, c.period); c.ptsPerTurn = 8;
        } else if (p < 3.0f) {
            float t = p - 2.0f;
            c.r = 0.008f; c.helix = t;
            float sHel = 0.65f;
            c.shrink = glm::mix(sineShrink(0.008f, 0.075f), sHel, t);
            c.period = glm::mix(0.075f, helixPitch(0.008f, sHel), t);
            c.ptsPerTurn = 8;
        } else if (p < 4.0f) {
            float t = p - 3.0f;
            c.r = glm::mix(0.008f, 0.0036f, t); c.shrink = glm::mix(0.65f, 0.45f, t); c.helix = 1.0f;
            c.ptsPerTurn = 9; // 6 drew hexagonal ringlets in close-up
        } else {
            float t = (p - 4.0f) / 0.8f;
            c.r = glm::mix(0.0036f, 0.0019f, t); c.shrink = glm::mix(0.45f, 0.34f, t); c.helix = 1.0f; c.ptsPerTurn = 8; // 5 = pentagonal coils
        }
        c.r *= S.curlRadiusScale;
        if (p >= 3.0f) c.period = helixPitch(c.r, c.shrink);
        return c;
    }
    float curlShrink() const { return curlModel().shrink; }

    // ---- flow field on the scalp
    glm::vec3 flowDir(const glm::vec3& p, const glm::vec3& n, int grp) const {
        glm::vec3 down(0, -1, 0), back(0, 0, -1);
        glm::vec3 v;
        float top = glm::smoothstep(H.C.y + 0.01f, H.C.y + 0.10f, p.y);
        if (grp == 1) { // bangs: forward and down from the fringe origin; with a side part they sweep away from it
            float sweep = std::abs(S.bangsSweep) > 0.01f ? glm::clamp(S.bangsSweep, -1.0f, 1.0f) * 1.1f
                        : ((S.part == PartType::Side) ? -glm::sign(S.partOffset) * 0.75f : 0.0f);
            v = glm::vec3(0, 0, 1) * 0.6f + down * 0.9f + glm::vec3((p.x - H.C.x) * 1.5f + sweep, 0, 0);
        } else if (grp >= 2) {
            v = safeNorm(tieCenter_[grp - 2] - p);
        } else if (S.flow == FlowMode::Radial) {
            // Spherical halo origin slightly below/behind head center so side, temple & nape coils fan out roundly
            glm::vec3 haloC = H.C + glm::vec3(0.0f, -0.018f, -0.022f);
            v = safeNorm(n * 0.65f + safeNorm(p - haloC) * 0.55f);
        } else if (S.flow == FlowMode::SweptBack) {
            // combed back: over the forehead edge straight up and back (the downward pull there cancelled the backward one
            // on the steep skin and left the strands running sideways along the hairline), then down past the crown
            const float front = glm::smoothstep(H.C.z - 0.010f, H.C.z + 0.055f, p.z) * glm::smoothstep(H.C.y - 0.005f, H.C.y + 0.045f, p.y);
            const float rear = glm::smoothstep(H.C.z + 0.010f, H.C.z - 0.060f, p.z);
            v = back + down * (0.32f + 0.55f * (1.0f - top) + 0.75f * rear) * (1.0f - front) + glm::vec3(0, 0.55f, 0) * front;
        } else if (S.part == PartType::None) {
            glm::vec3 crown = H.C + glm::vec3(0.0f, 0.075f, -0.055f);
            v = safeNorm(p - crown) * (0.35f + 1.15f * top) + down;
            // On tucked bobs (S.tuckBehindEars), lateral temple follicles sweep backward behind the ear instead of forward onto the cheek!
            if (S.tuckBehindEars) {
                float latW = glm::smoothstep(0.030f, 0.058f, std::abs(p.x - H.C.x));
                float antW = glm::smoothstep(H.C.z - 0.025f, H.C.z + 0.035f, p.z);
                v = glm::mix(v, back * 0.95f + down * 0.72f, latW * antW * 0.92f);
            }
        } else {
            float sx = (p.x >= partX()) ? 1.0f : -1.0f;
            float nearPart = 1.0f - glm::smoothstep(0.0f, 0.05f, std::abs(p.x - partX()));
            // Part runs strictly from front hairline to upper vertex; behind vertex, hair fans evenly across rear occiput!
            float partZone = glm::smoothstep(H.C.z - 0.035f, H.C.z + 0.005f, p.z);
            glm::vec3 crown = H.C + glm::vec3(0.0f, 0.075f, -0.055f);
            glm::vec3 fromCrown = safeNorm(p - crown);
            float rearCenterFill = (1.0f - partZone) * (1.0f - glm::smoothstep(0.0f, 0.045f, std::abs(p.x - H.C.x)));
            const float rx = std::max(0.045f, float(H.anat.rx));
            const float templeLat = glm::smoothstep(rx * 0.46f, rx * 0.72f, std::abs(p.x - H.C.x))
                                  * (1.0f - glm::smoothstep(frontHairlineY_ - 0.020f, frontHairlineY_ + 0.006f, p.y));
            float frontEdge = glm::smoothstep(H.C.z + 0.025f, H.C.z + 0.070f, p.z) * (1.0f - templeLat);
            v = down * (1.0f + 0.45f * rearCenterFill) * (1.0f - 0.88f * frontEdge) * (1.0f - 0.35f * templeLat)
              + glm::vec3(sx, 0, 0) * (0.35f + 1.45f * top) * (0.35f + 0.65f * nearPart) * partZone * (1.0f - 0.65f * templeLat)
              + fromCrown * (1.0f - partZone) * (0.28f + 0.85f * top) * (1.0f - 0.55f * rearCenterFill)
              + back * (0.35f * top * partZone + 0.95f * templeLat)
              + glm::vec3(sx * 0.55f, 0.42f, -1.15f) * frontEdge;
            // hair worn over the ears falls down past the temple: swept back there it ran above the ear and hung behind it
            // as a wide wing with the bare ear in front
            if (!coversEarsOff_) {
                const float lat = glm::smoothstep(rx * 0.35f, rx * 0.75f, std::abs(p.x - H.C.x)) * partZone;
                v = glm::mix(v, down + back * 0.22f + glm::vec3(sx * 0.35f * top, 0, 0), lat);
            }
        }
        glm::vec3 t = safeNorm(projT(v, n), safeNorm(projT(down, n), glm::vec3(0, 0, -1)));
        if (grp < 2 && ph()) {
            const glm::vec3 pf = photo_.at(p).flow;
            const float w = glm::clamp(glm::length(pf), 0.0f, 1.0f);
            if (w > 0.02f) t = safeNorm(projT(t * (1.0f - w) + pf, n), t);
        }
        return t;
    }

    // photographed hair: a strand that still ran across skin the photos show bare (over an ear, down a cheek) takes the
    // course of the nearest root's strand that did not
    void followNeighbours(std::vector<std::vector<glm::vec3>>& base, const std::vector<float>& bareRun, const std::vector<ScalpPoint>& fol,
                          const std::vector<int>& grp) const {
        const float most = 0.008f;
        #pragma omp parallel for schedule(dynamic, 16)
        for (int i = 0; i < int(base.size()); ++i) {
            if (grp[i] != 0 || bareRun[i] <= most) continue;
            int j = -1;
            float best = 0.05f * 0.05f;
            for (size_t k = 0; k < base.size(); ++k) {
                if (grp[k] != 0 || bareRun[k] > most) continue;
                const glm::vec3 d = fol[k].p - fol[i].p;
                if (const float d2 = glm::dot(d, d); d2 < best && base[k].size() > 4) { best = d2; j = int(k); }
            }
            if (j < 0) continue;
            const glm::vec3 off = base[i][0] - base[j][0];
            std::vector<glm::vec3> p = base[j];                  // read only: good strands are never rewritten
            float s = 0.0f;
            for (size_t k = 0; k < p.size(); ++k) {
                if (k) s += glm::length(base[j][k] - base[j][k - 1]);
                p[k] += off * std::max(0.15f, 1.0f - s / 0.05f);
            }
            base[i].swap(p);
        }
    }

    // ---- growth of an un-curled centre line
    std::vector<glm::vec3> grow(const ScalpPoint& f, int grp, uint32_t key, bool, std::vector<float>* crest = nullptr, float* bareRun = nullptr) const {
        if (grp >= 2) return growTied(f, grp - 2, key, crest);
        if (isFaceStrand(f)) return growFaceStrand(f, key);
        std::vector<glm::vec3> pts;
        float jitter = 1.0f + S.lengthJitter * (hash11(key ^ 0x1u) * 2.0f - 1.0f);
        float L;
        if (grp == 1) {
            L = (S.bangsLengthCm * 0.01f + f.scalpDist * 0.6f) * (1.0f + 0.5f * S.lengthJitter * (hash11(key ^ 0x2u) * 2.0f - 1.0f));
        } else L = lengthField(f) * jitter;
        L *= curlShrink();
        float amp = curlModel().r;
        float lift = glm::clamp(S.rootLift, 0.0f, 1.0f);
        // photographed hair: this strand's place in the layer between the scalp and the measured outer surface, and how
        // firmly it keeps the photographed combing direction instead of falling
        // a full fringe has its measured volume and ends where the photos show the forehead bare, wherever it is swept to
        const bool phBang = ph() && grp == 1 && S.lengthTopCm > 9.0f && photo_.at(f.p).heightW > 0.5f && photo_.at(f.p).height > 0.006f;
        if (phBang) L = std::max(L, 0.12f * jitter * curlShrink());
        const PhotoHair::Sample phs = ph() && (grp == 0 || phBang) ? photo_.at(f.p) : PhotoHair::Sample{};
        const float phLayer = 0.15f + 0.85f * std::sqrt(hash11(key ^ 0x77u));
        const float phShort = 1.0f - glm::smoothstep(0.08f, 0.20f, L);
        if (phs.heightW > 0.0f) lift = glm::mix(lift, glm::clamp(1.3f * phs.height / std::max(L, 0.004f), 0.0f, 1.0f), phs.heightW);
        glm::vec3 dir;
        if (S.flow == FlowMode::Radial && grp == 0) dir = safeNorm(f.n + vnoise3(f.p * 60.0f) * 0.6f);
        else dir = safeNorm(flowDir(f.p, f.n, grp) * (1.0f - 0.55f * lift) + f.n * (0.12f + 0.55f * lift));
        if (S.flow == FlowMode::SweptBack && grp == 0) {
            const float e = 1.0f - glm::smoothstep(0.002f, 0.026f, f.scalpDist);
            if (e > 0.0f) {
                const float turn = e * ((hash11(key ^ 0x91u) + hash11(key ^ 0x92u) - 1.0f) * 0.75f + (vnoise(f.p * 160.0f) - 0.5f) * 1.1f);
                dir = safeNorm(dir * std::cos(turn) + glm::cross(f.n, dir) * std::sin(turn));
            }
        }
        float bend = S.stiffnessCm * 0.01f * (1.0f + 0.4f * (hash11(key ^ 0x3u) - 0.5f));
        float ds = (L > 0.12f) ? 0.004f : 0.0025f;
        if (L < 0.04f) ds = 0.0015f;
        glm::vec3 p = f.p + f.n * 0.0004f;
        pts.push_back(p);
        float s = 0.0f;
        float bulkK = (0.02f + 0.11f * glm::clamp(S.bulk, 0.0f, 1.0f)) * (1.0f + 0.6f * glm::clamp(S.curlPattern - 2.0f, 0.0f, 1.5f));
        // region volume: the crown and the sides / back stand off the scalp independently (a short tapered side under a
        // full curly top); 1 / 1 is the previous uniform shell
        float volK = 1.0f;
        if (grp == 0) {
            float faz, fel; H.toSph(f.p, faz, fel);
            volK = glm::mix(glm::clamp(S.sideVolume, 0.0f, 2.0f), glm::clamp(S.crownVolume, 0.0f, 2.0f), glm::smoothstep(25.0f, 65.0f, fel));
        }
        // short curls: hair shorter than ~1.5 curl periods cannot form a free curl and lies close to the scalp
        float ampK = 1.0f;
        if (S.shortCurlDamping > 0.0f) {
            const CurlModel cm = curlModel();
            ampK = glm::mix(1.0f, glm::clamp(L / std::max(1e-4f, 1.5f * cm.period), 0.15f, 1.0f), glm::clamp(S.shortCurlDamping, 0.0f, 1.0f));
        }
        float yCut = H.chinY + S.cutHeightCm * 0.01f + (hash11(key ^ 0x4u) - 0.5f) * 0.006f;
        float phBare = 0.0f;                             // how far it ran across skin the photos show bare
        float phLand = -1.0f;                            // and how far out it came to rest on the shoulder
        float phEntry = -1.0f;                           // photographed long hair: azimuth at which the strand passes below the ears
        while (s < L) {
            // relax toward gravity, keep combing along the flow while hugging the scalp
            glm::vec3 g;
            float sd0 = H.sdf(p, g);
            glm::vec3 grav(0, -1, 0);
            float relax = std::min(1.0f, ds / std::max(0.005f, bend));
            if (S.flow == FlowMode::Radial && grp == 0) relax *= 0.25f;
            PhotoHair::Sample phq;
            float phFlow = 0.0f;
            if (ph() && (grp == 0 || phBang)) {
                phq = photo_.at(p - g * glm::clamp(sd0, 0.0f, 0.12f));     // the scalp or neck below the strand: hair hangs well clear of it
                phFlow = glm::clamp(glm::length(phq.flow), 0.0f, 1.0f);
                // skin the photos show bare: a strand lying across it ends (a fringe covers it and counts as hair there)
                if (!phBang && phq.hairlineW > 0.5f && phq.hairline < -0.005f && sd0 < 0.014f && p.y > H.chinY + 0.05f && s > 0.004f) break;
                // below the photographed hem no hair hangs (hair longer than the photos show has none)
                if ((S.cutEnabled || L < 0.16f) && phq.density < 0.30f + 0.40f * hash11(key ^ 0x78u) && s > 0.02f && p.y < H.C.y + 0.03f) break;
                relax *= 1.0f - phFlow * glm::mix(0.55f * phq.heightW * glm::smoothstep(H.C.y - 0.09f, H.C.y - 0.01f, p.y), 0.85f, phShort);
            }
            dir = safeNorm(dir + (grav - dir) * relax);
            // long hair spreads over the width it has in the photos: from the frontmost place beside the neck where hair is
            // seen round to the nape, strands keeping their order. Left to gravity all of it slid behind the neck
            // below the chin the map measures from the shoulders: hair falls straight from the width it has there
            const float phLow = glm::smoothstep(H.chinY + 0.045f, H.chinY + 0.005f, p.y);
            const float phHang = grp == 0 && phq.heightW > 0.3f && L > 0.16f ? phq.heightW * glm::smoothstep(H.C.y - 0.005f, H.C.y - 0.05f, p.y) : 0.0f;
            if (phHang > 0.0f) {
                const int sd = p.x >= H.C.x ? 0 : 1;
                const float a = std::abs(std::atan2(p.x - H.C.x, p.z - H.C.z)), a0 = phFront_[sd];
                if (phEntry < 0.0f) phEntry = a;
                const float want = glm::mix(a0, 1.02f * kPi, glm::clamp((phEntry - 1.75f) / (kPi - 1.75f), 0.0f, 1.0f));
                const glm::vec3 aft = glm::vec3(std::cos(a) * (sd ? -1.0f : 1.0f), 0.0f, -std::sin(a));   // toward the nape
                dir = safeNorm(dir + aft * (0.45f * phHang * (1.0f - phLow) * glm::clamp((want - a) / 0.5f, -1.0f, 1.0f)));
            }
            // combed around what the photos show bare (ear, temple, neck), not across it
            if (ph() && grp == 0 && S.lengthTopCm > 9.0f && s > 0.004f) {
                const float open = photo_.at(p + dir * 0.018f - g * glm::clamp(sd0, 0.0f, 0.12f)).density;
                if (phq.density < 0.3f && s > 0.015f && p.y > H.chinY + 0.02f) phBare += ds;
                if (open < 0.8f) {
                    const float sx = p.x >= H.C.x ? 1.0f : -1.0f;
                    const glm::vec3 r = safeNorm(glm::vec3(p.x - H.C.x, 0.0f, p.z - H.C.z), glm::vec3(sx, 0, 0));
                    const glm::vec3 aft(sx * r.z, 0.0f, -sx * r.x);
                    dir = safeNorm(dir + (aft + glm::vec3(0, 0.25f, 0)) * (1.6f * (1.0f - open / 0.8f)));
                }
            }
            float shell = 0.0006f + volK * (lift * 0.004f * glm::smoothstep(0.0f, 0.03f, s) + bulkK * std::min(s, 0.18f)) + ampK * amp * 0.8f;
            if (phq.heightW > 0.0f) {
                // rises over about its own height; the volume sliders keep their meaning (1 = as photographed)
                const float hs = 0.0006f + phq.height * volK * phLayer * glm::smoothstep(0.0f, 0.8f * phq.height * volK + 0.004f, s);
                shell = glm::mix(shell, hs, phq.heightW);
            }
            if (phLow > 0.0f && phEntry >= 0.0f) shell = glm::mix(shell, std::min(shell, std::max(0.0025f, sd0)), phLow);
            if (grp == 1 && !phBang) {
                // 3-tier feathered fringe volume + gentle inward brow bevel (eliminates flat ruler visor & barcode needles!)
                float depthLayer = glm::clamp(f.scalpDist / 0.036f, 0.0f, 1.0f);
                shell = 0.0007f + (0.0014f + 0.0024f * depthLayer) * glm::smoothstep(0.0f, 0.024f, s);
                float tipBevel = glm::smoothstep(frontHairlineY_ - 0.012f, frontHairlineY_ - 0.048f, p.y);
                float latCorner = glm::smoothstep(0.028f, 0.056f, std::abs(f.p.x - H.C.x));
                float sxB = (f.p.x >= H.C.x) ? 1.0f : -1.0f;
                dir = safeNorm(dir + glm::vec3(sxB * 0.14f * latCorner, -0.10f, -0.22f * tipBevel));
            }
            // Pre-auricular behind-ear sweep for tucked styles (prevents vertical sideburn locks hanging in front of the ear!)
            if (grp == 0 && S.tuckBehindEars) {
                const auto& e = (p.x >= H.C.x) ? H.anat.earL : H.anat.earR;
                if (e.valid && std::abs(p.x - H.C.x) > 0.034f &&
                    p.z > float(e.bmin.z - 0.008) && p.z < float(e.bmax.z + 0.052) &&
                    p.y < frontHairlineY_ + 0.022f && p.y > float(e.bmin.y - 0.018)) {
                    float preW = glm::smoothstep(float(e.bmax.z + 0.052), float(e.bmax.z + 0.002), p.z)
                               * glm::smoothstep(float(e.bmin.y - 0.018), float(e.center.y + 0.018), p.y);
                    dir = safeNorm(dir + glm::vec3(0.0f, -0.12f, -0.92f) * (preW * 0.78f));
                }
            }
            // over the forehead, swept (non-fringe) hair lies on the hairline and turns back along the temple
            // Smooth tangential brow & cheek deflection (replaces hard q.x teleport that created horizontal forehead-corner wings!)
            if (grp == 0 && S.flow != FlowMode::SweptBack && p.z > H.C.z + 0.008f && p.y < frontHairlineY_ + 0.030f && p.y > H.chinY - 0.05f) {
                const float rx = std::max(0.045f, float(H.anat.rx));
                float sx = (S.part == PartType::None)
                         ? glm::clamp((p.x - H.C.x) / (rx * 0.35f), -1.0f, 1.0f)
                         : ((f.p.x >= partX()) ? 1.0f : -1.0f);
                float templeRoot = glm::smoothstep(rx * 0.46f, rx * 0.68f, std::abs(f.p.x - H.C.x))
                                 * (1.0f - glm::smoothstep(frontHairlineY_ - 0.018f, frontHairlineY_ + 0.004f, f.p.y));
                float antW = glm::smoothstep(H.C.z + 0.008f, H.C.z + 0.052f, p.z);
                float medW = (1.0f - glm::smoothstep(0.042f, 0.076f, std::abs(p.x - H.C.x))) * (1.0f - 0.85f * templeRoot);
                float steer = antW * medW * (1.0f - phFlow);
                if (steer > 1e-3f) {
                    shell = std::min(shell, glm::mix(shell, 0.0018f, steer));
                    dir = safeNorm(dir + glm::vec3(sx * 0.62f, 0.10f * (1.0f - templeRoot), -0.72f) * (steer * 0.78f));
                }
            }
            if (sd0 < shell + 0.006f && !(S.flow == FlowMode::Radial && grp == 0))
                dir = safeNorm(dir + flowDir(p, g, grp) * ((0.30f + 0.5f * phFlow) * (1.0f - (phEntry >= 0.0f ? std::max(0.9f * phHang, phLow) : 0.0f))));
            // photographed: neither above its layer of the measured surface
            if (phq.heightW > 0.0f && sd0 > shell + 0.0015f && phLow < 0.5f)
                dir = safeNorm(dir - g * (0.35f * phq.heightW * glm::smoothstep(0.0015f, 0.012f, sd0 - shell)));
            // loose hair lies against the head contour: once it has left its shell (e.g. after arching over an
            // ear) it turns back toward the head instead of continuing on a tangent into a sideways "wing"
            if (grp == 0 && S.flow != FlowMode::Radial && p.y > H.chinY - 0.02f && sd0 > shell + 0.008f && sd0 < 0.06f) {
                float pull = 0.22f * (1.0f - 0.6f * lift) * glm::smoothstep(0.008f, 0.03f, sd0 - shell);
                dir = safeNorm(dir - g * pull);
            }
            // hair that crossed the ear settles gently back toward the neck over ~6 cm below the lobe (its weight); kept at
            // the ear's lateral extent it left a dark hollow under the ear, seen from the side as a loop
            if (grp == 0 && S.flow != FlowMode::Radial) {
                const auto& e = (p.x >= H.C.x) ? H.anat.earL : H.anat.earR;
                float below = glm::smoothstep(float(e.bmin.y) + 0.004f, float(e.bmin.y) - 0.060f, p.y);
                if (below > 0.0f && e.valid && std::abs(p.z - float(e.center.z)) < 0.05f) {
                    glm::vec3 toAxis = safeNorm(glm::vec3(H.C.x - p.x, 0.0f, 0.0f), glm::vec3(0));
                    float stand = glm::smoothstep(shell + 0.004f, shell + 0.020f, sd0);
                    dir = safeNorm(dir + toAxis * (0.15f * below * stand));
                }
            }
            // Jaw-level natural inward tip curve on sleek blunt-cut bobs (matches test/face5/style-1.jpg)
            if (S.cutEnabled && grp == 0 && S.curlPattern < 1.6f && p.y < H.chinY + 0.045f) {
                float bevel = glm::smoothstep(H.chinY + 0.045f, H.chinY + 0.005f, p.y);
                glm::vec3 toNeck = safeNorm(glm::vec3(H.C.x - p.x, 0.0f, (H.C.z - 0.025f) - p.z), glm::vec3(0));
                dir = safeNorm(dir + toNeck * (0.34f * bevel));
            }
            glm::vec3 q = p + dir * ds;
            bool behind = false;                                         // seen from the side, no hair lies in front of the shoulder here
            if (grp == 0 && ph() && p.y < photo_.centre.y + 0.06f) {     // hanging hair stays inside the photographed outline, layer by layer
                const PhotoHair::Outline o = photo_.outline(q);
                if (o.none && s > 0.02f && hash11(key ^ 0x7bu) < 0.6f) break;
                const float in = 0.020f * (1.0f - phLayer), most = 0.7f * ds;
                if (o.x) {
                    const float x = q.x - photo_.centre.x, c = glm::clamp(x, std::min(o.lo + in, 0.0f), std::max(o.hi - in, 0.0f));
                    q.x += glm::clamp(c - x, -most, most);
                    // and the hair at the sides fills it: the outer layers spread to where the photos show the edge
                    const float lat = std::abs(x) / std::max(0.02f, std::hypot(x, q.z - photo_.centre.z));
                    const float out = glm::smoothstep(0.45f, 0.75f, lat) * glm::smoothstep(0.45f, 0.75f, phLayer) * glm::smoothstep(photo_.centre.y + 0.01f, photo_.centre.y - 0.03f, p.y);
                    if (out > 0.0f && sd0 > 0.004f) q.x += out * glm::clamp((x > 0.0f ? o.hi - in : o.lo + in) - q.x + photo_.centre.x, -0.6f * ds, 0.6f * ds);
                }
                if (o.front && p.y < photo_.centre.y - 0.04f) {
                    behind = o.zhi < 0.035f;
                    q.z -= std::min(most, std::max(0.0f, (q.z - photo_.centre.z) - o.zhi));
                }
                if (o.back) q.z += std::min(most, std::max(0.0f, std::min(o.zlo + in, 0.0f) - (q.z - photo_.centre.z)));
            }
            float sd = H.sdf(q, g);
            if (sd < shell) q += g * (shell - sd);
            // hair resting on the shoulders: friction stops it sliding sideways down the shoulder slope; it drapes
            // over the front or the back of the shoulder, whichever side it reached it from
            // (applied to the step itself: the heading is re-derived from the actual displacement below)
            if (q.y < H.meshBottomY + 0.07f && sd < (phLow > 0.0f && phEntry >= 0.0f ? 0.007f : shell + 0.004f)) {
                float fz = (!behind && q.z >= H.C.z - 0.005f) ? 1.0f : -1.0f;
                glm::vec3 st = q - p;
                // wide hair meets the shoulder where it slopes: it drops over the front or the back, never along the arm
                const bool wide = phLow > 0.0f && phEntry >= 0.0f;
                st.x *= wide ? 0.0f : 0.25f;
                st.z += fz * (wide ? 1.2f : 0.5f) * ds;
                q = p + safeNorm(st, dir) * ds;
                float sd2 = H.sdf(q, g);
                if (sd2 < shell) q += g * (shell - sd2);
                if (wide) {     // hair that would still run down the arm ends on the shoulder
                    if (phLand < 0.0f) phLand = std::abs(q.x - H.C.x);
                    if (std::abs(q.x - H.C.x) > phLand + 0.010f + 0.008f * hash11(key ^ 0x79u)) break;
                }
            }
            // Smooth anterior facial shield for non-bang loose strands (eyes / nose / lips)
            if (grp == 0) {
                glm::vec3 fg;
                float fsd = H.faceShieldSdf(q, fg);
                if (fsd < 0.003f) {
                    float sx = (f.p.x >= H.C.x) ? 1.0f : -1.0f;
                    glm::vec3 slide = safeNorm(fg + glm::vec3(sx * 0.55f, 0.0f, -0.25f), fg);
                    q += slide * (0.003f - fsd);
                }
            }
            if (grp == 0 && (S.tuckBehindEars || (S.flow == FlowMode::SweptBack && coversEarsOff_) || S.flow == FlowMode::Radial))
                tuckEar(q, f.p, S.flow == FlowMode::Radial);
            // Hair that covers the ears drapes over them as one sheet: inside the ear's side silhouette (blended over
            // 15 mm around it) a strand stays a shell outside the ear's outermost point. Left to the SDF alone, hair
            // from above slid around the ear outline and framed a visible ear in a ring (the "headphones" lobes).
            if (grp == 0 && !coversEarsOff_) {
                float em = H.earMaskDist(q, true);
                float axq = std::abs(q.x - H.C.x);
                const float reach = 0.015f;
                if (em < reach && axq > 0.04f) {
                    const auto& m = H.earMask_[q.x >= H.C.x ? 0 : 1];
                    float target = m.maxLat + 0.002f + 0.35f * std::min(shell, 0.010f);
                    float w = glm::smoothstep(reach, 0.0f, em);
                    if (axq < target) q.x = H.C.x + ((q.x >= H.C.x) ? 1.0f : -1.0f) * glm::mix(axq, target, w);
                }
            }
            dir = safeNorm(q - p, dir);
            p = q;
            s += ds;
            pts.push_back(p);
            // a fringe is cut to a height below the front hairline, with soft tip variation — never by
            // follicle-to-tip length alone. Fringe hair rises from roots 3-5 cm behind the hairline, so its visible
            // drop is ~45% of its fibre length: 9.5 cm reaches the brows of a 5.3 cm forehead (F5.2: eyes at 33 mm)
            if (phBang && s > 0.02f && phq.density < 0.30f + 0.40f * hash11(key ^ 0x7au)) break;
            if (grp == 1 && !phBang) {
                // Softly arched brow-grazing fringe with longer temple-framing outer corners (matches test/face5/style-1.jpg!)
                float halfFw = std::max(0.030f, 0.072f * S.bangsWidth);
                float latFrac = glm::clamp(std::abs(f.p.x - H.C.x) / halfFw, 0.0f, 1.25f);
                float cornerDrop = (S.part == PartType::None && std::abs(S.bangsSweep) < 0.01f) ? (0.013f * glm::smoothstep(0.68f, 1.08f, latFrac) - 0.0025f * (1.0f - latFrac * latFrac)) : 0.0f;
                float microSec = 0.0035f * (vnoise(glm::vec3((f.p.x - H.C.x) * 140.0f, f.scalpDist * 80.0f, 3.7f)) - 0.5f) * 2.0f;
                // a side-swept fringe is cut on a slant: longer on the side it falls to
                float slant = glm::clamp(S.bangsSweep, -1.0f, 1.0f) * 0.32f * (f.p.x - H.C.x);
                float fringeY = frontHairlineY_ - S.bangsLengthCm * 0.0045f - cornerDrop + microSec - slant
                              + (hash11(key ^ 0x41u) - 0.5f) * (0.0035f + 0.0055f * S.bangsWispy);
                if (p.y < fringeY && s > 0.01f) break;
            }
            if (S.cutEnabled && grp == 0) {
                float front = glm::smoothstep(H.C.z - 0.02f, H.C.z + 0.06f, p.z);
                if (p.y < yCut - S.cutFrontDropCm * 0.01f * front && s > 0.02f) break;
            }
        }
        if (grp == 0 && !coversEarsOff_) drapeOverEar(pts);
        if (bareRun) *bareRun = phBare;
        return pts;
    }

    // Hair worn over the ear leaves the head well above it and comes back below it: the sideways distance the ear forces
    // on the strand is spread along it at a gentle slope (a sudden step at the ear's edge made a round bump on each side).
    void drapeOverEar(std::vector<glm::vec3>& p) const {
        const int n = int(p.size());
        std::vector<float> lat(static_cast<size_t>(n), 0.0f);
        bool any = false;
        for (int i = 0; i < n; ++i)
            if (std::abs(p[i].x - H.C.x) > 0.04f && H.earMaskDist(p[i], true) < 0.004f) { lat[i] = std::abs(p[i].x - H.C.x); any = true; }
        if (!any) return;
        for (int i = n - 2; i >= 0; --i) lat[i] = std::max(lat[i], lat[i + 1] - 0.42f * glm::length(p[i + 1] - p[i]));   // toward the root
        for (int i = 1; i < n; ++i) lat[i] = std::max(lat[i], lat[i - 1] - 0.30f * glm::length(p[i] - p[i - 1]));          // toward the tip
        float s = 0.0f;
        for (int i = 1; i < n; ++i) {
            s += glm::length(p[i] - p[i - 1]);
            const float ax = std::abs(p[i].x - H.C.x), w = glm::smoothstep(0.0f, 0.03f, s);
            if (ax > 0.02f && lat[i] > ax) p[i].x += (p[i].x >= H.C.x ? 1.0f : -1.0f) * (lat[i] - ax) * w;
        }
    }

    void tuckEar(glm::vec3& q, const glm::vec3& root, bool radialMode = false) const {
        const auto& e = (q.x >= H.C.x) ? H.anat.earL : H.anat.earR;
        if (!e.valid) return;
        float ax = std::abs(q.x - H.C.x);
        if (ax < float(e.rootLatX - 0.003)) return;
        // the ear zone is an ellipse in (y, z) but only over the ear's own lateral extent: unbounded in x it held
        // hair beside the head at ear height on every step, so strands could never fall and grew sideways
        float earOuter = std::max(std::abs(float(e.bmax.x) - H.C.x), std::abs(float(e.bmin.x) - H.C.x));
        if (ax > earOuter + 0.008f) return;
        glm::vec3 c = toGlm(e.center);
        float ry = float(e.ry * (S.tuckBehindEars && !radialMode ? 1.24 : 1.12));
        float rz = (S.tuckBehindEars && !radialMode && q.z > c.z) ? float(e.rz * 1.85) : float(e.rz * 1.14);
        float dy = (q.y - c.y) / ry, dz = (q.z - c.z) / rz;
        float ell2 = dy * dy + dz * dz;
        if (ell2 >= 1.0f) return;
        if (radialMode) {
            // Radial afro coils smoothly part above, in front of, or behind the ear rim
            float r = std::max(1e-4f, std::sqrt(ell2));
            q.y = c.y + (dy / r) * ry;
            q.z = c.z + (dz / r) * rz;
            return;
        }
        if (root.y > float(e.bmax.y - 0.002) && root.z > c.z - 0.010f && !S.tuckBehindEars) {
            // Swept-back above ear: arch cleanly over the superior helix
            q.y = std::max(q.y, float(e.bmax.y + 0.0025));
        } else {
            // Tuck smoothly behind the posterior helix into the retro-auricular groove.
            float zBehind = float(e.bmin.z) - 0.0040f;
            if (q.z > zBehind) q.z = glm::mix(q.z, zBehind, 0.78f);
            float sx = (q.x >= H.C.x) ? 1.0f : -1.0f;
            float groove = float(e.rootLatX) + 0.0048f;
            float w = 1.0f - glm::smoothstep(0.82f, 1.0f, ell2);
            if (ax > groove) q.x = H.C.x + sx * glm::mix(ax, groove, 0.84f * w);
        }
    }

    // crest (optional): per-point structural occlusion of a woven braid / bun coil fibre, +2 on woven/coiled points
    // (the scalp route before the braid or coil keeps 1 = neutral, not woven), see followBraid
    std::vector<glm::vec3> growTied(const ScalpPoint& f, int ti, uint32_t key, std::vector<float>* crest = nullptr) const {
        const TieSpec& t = S.ties[ti];
        std::vector<glm::vec3> pts;
        glm::vec3 p = f.p + f.n * 0.0004f;
        pts.push_back(p);
        glm::vec3 A = tieCenter_[ti];
        float tr = tieRad_[ti];
        bool scalpBraid = (t.kind == TieKind::ScalpBraid);
        const auto& path = braidPath_[ti];
        // destination: anchor ring, or a join point on the scalp braid path
        float joinT = 0.0f;
        glm::vec3 dest = A;
        int secKey = -1;
        glm::vec2 place(0.0f);   // P10 X82: the fibre's place across its bundle (unit disc), set by an ordered entry
        bool ordered = false;
        if (scalpBraid) {
            float side; int bi, kq;
            scalpBraidJoin(p, ti, key, side, bi, kq);
            secKey = kq * 2 + (side > 0.0f ? 1 : 0);
            joinT = float(bi) / float(path.size() - 1);
            float gatherJ = t.raised ? glm::mix(0.30f, 1.0f, std::sqrt(glm::clamp(joinT / std::max(0.05f, braidScalpFrac_[ti]), 0.0f, 1.0f))) : 0.9f;
            float sinkJ = t.raised ? (1.0f - gatherJ) * 0.30f * t.braidWidthCm * 0.01f : 0.0f;
            dest = path[bi] + braidFrames_[ti][bi][2] * (side * 0.45f * t.braidWidthCm * 0.01f * gatherJ) - braidFrames_[ti][bi][1] * sinkJ;
            // P10 X82: combed hair keeps its order. A fibre's place across the bundle it joins follows its root's place
            // across its section (random places crossed fibres from the two edges of a section over each other where
            // the section entered the plait), and the route ends at that exact entry point of the bundle (P9 bent every
            // fibre of a section onto one point from a band 64 % as wide as its roots: a fan of crossing fibres)
            static const bool orderedOn = !std::getenv("FBH_ORDERED") || std::atoi(std::getenv("FBH_ORDERED")) != 0;
            auto it = sectionRoot_.find((long long)ti * 100000 + secKey);
            if (orderedOn && it != sectionRoot_.end()) {
                int bundle = chooseBundle(ti, joinT, p);
                BundleSample B0 = bundleAt(ti, bundle, bi);
                if (!B0.tail) {
                    glm::vec3 c0 = glm::vec3(it->second);
                    float rms = std::max(0.002f, it->second.w);
                    float pu = glm::clamp(glm::dot(p - c0, B0.bin) / (1.7f * rms), -0.95f, 0.95f);
                    float pv = std::sqrt(std::max(0.0f, 1.0f - pu * pu)) * (hash11(key ^ 0x22u) * 2.0f - 1.0f);
                    place = glm::vec2(pu, pv);
                    ordered = true;
                    dest = B0.base + B0.off + (B0.bin * (pu * B0.rLat) + B0.nrm * (pv * B0.rDep)) - B0.sinkV + B0.meander;
                }
            }
        }
        // French braid: a strand travels with its section. Roots of one section (same side and crossing) form a
        // strip; the strand converges toward the strip's band line (centroid -> join) to 30 % of its offset within
        // the first third, so each section reads as a separate diagonal band with a parting line between bands,
        // and the band rides 1.5-4.5 mm proud toward the braid (later sections over earlier ones).
        std::vector<glm::vec3> band;
        float bandLift = 0.0f, bandRound = 0.0f;
        if (scalpBraid && (!t.raised || ordered) && secKey >= 0) {
            auto it = sectionRoot_.find((long long)ti * 100000 + secKey);
            if (it != sectionRoot_.end()) {
                glm::vec3 c0 = glm::vec3(it->second), off0 = p - c0;
                // place across the band (0 = centre line, 1 = edge): the band is a flattened tube, highest at its
                // centre line, so each section shades as a separate rounded band
                float across = glm::clamp(glm::length(off0) / std::max(0.003f, 1.6f * it->second.w), 0.0f, 1.0f);
                bandRound = 0.0028f * (1.0f - across * across);
                const int NB = 32;
                for (int k = 0; k <= NB; ++k) {
                    float u = float(k) / float(NB);
                    // Keep 64% strip width so diagonal French-braid subsections overlap lushly with ZERO bare-scalp gaps!
                    // X82: a section is combed as a parallel sheet and gathers onto the fibres' own entry points only
                    // over its last part (a fan converging over the whole route spread neighbouring fibres by ~10 deg)
                    static const float conv0 = std::getenv("FBH_CONV0") ? float(std::atof(std::getenv("FBH_CONV0"))) : 0.0f;
                    float conv = ordered ? 1.0f - glm::smoothstep(conv0, 1.0f, u)
                                         : glm::mix(1.0f, 0.64f, glm::smoothstep(0.0f, 0.55f, u));
                    glm::vec3 q = glm::mix(c0, dest, u) + off0 * conv;
                    glm::vec3 g; float sd = H.sdf(q, g);
                    q -= g * sd; // onto the surface; the shell is applied while walking
                    band.push_back(q);
                }
                bandLift = 0.0015f + 0.0030f * glm::clamp(joinT / std::max(0.05f, braidScalpFrac_[ti]), 0.0f, 1.0f);
            }
        }
        size_t bandIdx = 1;
        // route along the scalp to the destination (tight, slicked layers)
        float ds = 0.003f, s = 0.0f;
        float shellBase = 0.0005f + 0.0012f * hash11(key ^ 0x6u);
        const bool parted = hasPartLine(S);
        // hair beside a parting stands up from its roots at once: rising as slowly as elsewhere it left a valley ~4 cm wide in the outline
        const float byPart = parted ? glm::smoothstep(0.034f, 0.010f, std::abs(f.p.x - partX())) * glm::smoothstep(H.C.y + 0.025f, H.C.y + 0.060f, f.p.y) : 0.0f;
        const float partRise = byPart > 0.0f ? (0.35f + 0.65f * std::sqrt(hash11(key ^ 0x77u))) * (0.003f + (ph() ? 0.45f * photo_.at(f.p).height * photo_.at(f.p).heightW : 0.0f)) : 1.0f;
        for (int it = 0; it < 400; ++it) {
            glm::vec3 g;
            H.sdf(p, g);
            glm::vec3 to = dest - p;
            if (!band.empty()) {
                while (bandIdx + 1 < band.size() && glm::length(band[bandIdx] - p) < 0.005f) ++bandIdx;
                if (bandIdx + 1 < band.size()) to = band[bandIdx] - p;
            }
            float dist = glm::length(to);
            if (dist < (scalpBraid ? 0.006f : tr * 1.6f)) break;
            glm::vec3 dir = safeNorm(projT(to, g) * 1.0f + to * 0.15f);
            if (parted) {   // combed away from the parting first, over the side of the head, and only then back to the tie
                const float w = 0.92f * glm::smoothstep(H.C.z - 0.045f, H.C.z + 0.020f, p.z) * glm::smoothstep(H.C.y + 0.025f, H.C.y + 0.080f, p.y);
                if (w > 0.01f) {
                    glm::vec3 side = glm::vec3(f.p.x >= partX() ? 1.0f : -1.0f, 0.0f, -0.50f);
                    if (H.scalpDist(p, g, S.hairlineOffsetMm * 1e-3f, S.napeOffsetMm * 1e-3f, ph()) < 0.003f) side.z -= 0.8f;    // not over the bare forehead
                    dir = safeNorm(glm::mix(dir, safeNorm(projT(side, g), dir), w), dir);
                }
            }
            // up first, then over: beside a parting on the side of the head "away from the skin" alone already points down to the ear
            if (byPart > 0.0f) dir = safeNorm(glm::mix(dir, glm::vec3(0.0f, 1.0f, 0.0f), 0.88f * byPart * glm::smoothstep(partRise, 0.35f * partRise, s)), dir);
            glm::vec3 q = p + dir * std::min(ds, dist);
            float shell = shellBase + 0.0022f * std::min(1.0f, s / 0.15f);
            if (ph() && !scalpBraid) {   // loosely gathered hair stands off the head as photographed and closes in on the tie
                const PhotoHair::Sample ps = photo_.at(p);
                const float hs = ps.height * (0.25f + 0.75f * std::sqrt(hash11(key ^ 0x77u))) * glm::smoothstep(0.0f, glm::mix(0.8f * ps.height + 0.006f, 0.25f * ps.height + 0.002f, byPart), s)
                               * glm::smoothstep(0.0f, 1.5f * ps.height + 0.012f, dist - tr);
                shell = glm::mix(shell, std::max(hs, shellBase), ps.heightW);
            }
            // a section entering a scalp braid is lifted and folded in, not laid flat up to the braid edge: the raised
            // entry folds are what make the woven sections visible (flat routing read as a slicked helmet + ridge)
            if (scalpBraid) shell += band.empty() ? (t.raised ? 0.004f : 0.007f) * glm::smoothstep(0.035f, 0.004f, dist)
                                                  : (bandLift + bandRound) * glm::smoothstep(0.0f, 0.5f, float(bandIdx) / float(band.size()))
                                                    + 0.003f * glm::smoothstep(0.030f, 0.004f, dist);
            // Smoothly route tied strands over or behind the ear pinna so sleek ponytails/buns/braids never cover the ear!
            {
                // Route tied hair over (or behind) the ear before reaching it: steering starts in a widened zone and
                // is a hard clearance inside the ear outline. Nudging only once inside let sideburn hair cross the
                // concha on its way up to the elastic.
                const auto& e = (q.x >= H.C.x) ? H.anat.earL : H.anat.earR;
                float earOuter = std::max(std::abs(float(e.bmax.x) - H.C.x), std::abs(float(e.bmin.x) - H.C.x));
                float axq = std::abs(q.x - H.C.x);
                if (e.valid && axq > float(e.rootLatX) - 0.006f && axq < earOuter + 0.010f) {
                    float ry = float(e.ry * 1.10), rz = float(e.rz * 1.15);
                    float dy = (q.y - float(e.center.y)) / ry, dz = (q.z - float(e.center.z)) / rz;
                    float r2 = dy * dy + dz * dz;
                    bool over = (f.p.y >= float(e.center.y - 0.004) || dest.y > float(e.center.y));
                    float targetY = float(e.bmax.y + 0.004), targetZ = float(e.bmin.z - 0.004);
                    if (r2 < 2.9f) { // ~1.7x outline: start steering early
                        float w = glm::smoothstep(2.9f, 1.0f, r2);
                        if (over) q.y = std::max(q.y, glm::mix(q.y, targetY, w));
                        else q.z = std::min(q.z, glm::mix(q.z, targetZ, w));
                    }
                    if (r2 < 1.0f) { if (over) q.y = std::max(q.y, targetY); else q.z = std::min(q.z, targetZ); }
                }
            }
            float sd = H.sdf(q, g);
            if (sd < shell) q += g * (shell - sd);
            // gathered (braided) hair travels over the scalp, never across the bare nape below the hairline
            if (scalpBraid) {
                for (int up = 0; up < 6; ++up) {
                    glm::vec3 gs; H.sdf(q, gs);
                    if (H.scalpDist(q - gs * (shell + 0.0004f), gs, S.hairlineOffsetMm * 1e-3f, S.napeOffsetMm * 1e-3f, ph()) > -0.001f) break;
                    q += safeNorm(projT(glm::vec3(0, 1, 0), gs)) * 0.002f;
                    float sd2 = H.sdf(q, gs);
                    if (sd2 < shell) q += gs * (shell - sd2);
                }
            }
            p = q; s += ds;
            pts.push_back(p);
        }
        float total = lengthField(f) * (1.0f + S.lengthJitter * (hash11(key ^ 0x7u) * 2.0f - 1.0f)) * curlShrink();
        float remain = std::max(0.02f, total - s);
        if (t.kind == TieKind::Ponytail) {
            // enter the elastic: a point inside the tie ring
            glm::vec3 ax = tieAxis_[ti];
            glm::vec3 e1 = safeNorm(glm::cross(ax, glm::vec3(1, 0, 0)), glm::vec3(0, 1, 0));
            glm::vec3 e2 = glm::cross(ax, e1);
            float r = tr * std::sqrt(hash11(key ^ 0x8u)), th = 2.0f * kPi * hash11(key ^ 0x9u);
            glm::vec3 ring = A + (e1 * std::cos(th) + e2 * std::sin(th)) * r;
            pts.push_back(ring);
            pts.push_back(ring + ax * 0.006f);
            float tailL = t.tailLengthCm * 0.01f * (1.0f + 0.16f * (hash11(key ^ 0xau) * 2.0f - 1.0f));
            tailL = std::min(tailL, remain + 0.05f);
            // A tail is a volume, not a rod: every fibre keeps a place in a flattened oval cross-section (wider
            // side to side than front to back) that opens within ~6 cm of the elastic and tapers toward the ends,
            // around the shared, collision-aware tail centre line. (A per-fibre launch angle alone was cancelled by
            // gravity within a few cm, leaving ~1 cm rods.)
            const auto& cl = tailCentre_[ti];
            const TailLock tl = tailLock(key);
            float halfW = 0.012f + 0.030f * glm::clamp(t.tailSpread, 0.0f, 1.0f);
            glm::vec3 start = pts.back();
            float Lc = polyLength(cl);
            int nT = std::max(4, int(tailL / 0.004f));
            for (int k = 1; k <= nT; ++k) {
                float sArc = tailL * float(k) / float(nT);
                glm::vec3 c = sampleCurve(cl, glm::clamp(sArc / std::max(1e-4f, Lc), 0.0f, 1.0f));
                glm::vec3 tg = safeNorm(sampleCurve(cl, glm::clamp((sArc + 0.004f) / std::max(1e-4f, Lc), 0.0f, 1.0f)) - c, glm::vec3(0, -1, 0));
                glm::vec3 lat = safeNorm(projT(glm::vec3(1, 0, 0), tg), glm::vec3(1, 0, 0));
                glm::vec3 dep = safeNorm(glm::cross(tg, lat), glm::vec3(0, 0, -1));
                float open = glm::smoothstep(0.0f, 0.06f, sArc);
                float taper = 1.0f - 0.55f * glm::smoothstep(0.45f * tailL, tailL, sArc);
                float w = halfW * open * taper;
                glm::vec3 q = c + lat * (tl.at.x * w) + dep * (tl.at.y * w * 0.6f);
                if (k * 0.004f < 0.012f) q = glm::mix(start, q, glm::smoothstep(0.0f, 0.012f, sArc));
                glm::vec3 g;
                float sd = H.sdf(q, g);
                if (sd < 0.002f) q += g * (0.002f - sd);
                pts.push_back(q);
            }
        } else if (t.kind == TieKind::Bun && !std::getenv("FBH_BUN_P9")) {
            messyBun(ti, key, remain, pts, crest);
        } else if (t.kind == TieKind::Bun) {
            glm::vec3 ax0 = tieAxis_[ti];
            glm::vec3 b1 = safeNorm(glm::cross(ax0, glm::vec3(0, 1, 0)), glm::vec3(1, 0, 0)), b2 = glm::cross(ax0, b1);
            float R = t.bunRadiusCm * 0.01f;
            float messy = S.flyaways;
            // P9 X69: a chignon is the gathered tail twisted into one rope and wound around its own base
            // (test/face5/style-8.jpg): the rope rises from the elastic at the centre and spirals outward ~1.8 turns,
            // inner turns standing higher (dome), its end tucked under the outer turn. Fibres keep their place in
            // the rope cross-section and follow the rope's own twist (one turn per ~6 cm), so the surface shows
            // diagonal fibre flow, grooves between turns and a twisted band in profile. (P8's five randomly tilted
            // loops crossed each other and read as a smooth ball or, once lit, as a ball of scribbled wire.)
            const float turns = 1.8f;
            const float Theta = turns * 2.0f * kPi;
            const float r0 = R * 0.12f, r1 = R * 0.85f;
            const float ropeR = 0.80f * (r1 - r0) / turns;   // neighbouring turns press together: grooves, no gaps
            const float phi0 = 2.0f * kPi * hash11(uint32_t(ti) * 7919u + 0x61u);
            auto spiral = [&](float th, glm::vec3& radial) {
                float a01 = th / Theta;
                float irr = 1.0f + 0.06f * std::sin(th * 1.7f + phi0) + 0.10f * messy * (vnoise(glm::vec3(th * 0.8f, float(ti), 3.3f)) - 0.5f);
                float r = (r0 + (r1 - r0) * a01) * irr;
                float h = R * (0.95f - 0.58f * a01) + ropeR * 0.25f * std::sin(th * 2.3f + phi0);
                radial = b1 * std::cos(th + phi0) + b2 * std::sin(th + phi0);
                return A + ax0 * h + radial * r;
            };
            const float Lrope = Theta * 0.5f * (r0 + r1) * 1.05f;
            float rx = std::sqrt(hash11(key ^ 0x53u)), tho = 2.0f * kPi * hash11(key ^ 0x54u);
            float fu = rx * std::cos(tho), fv = rx * std::sin(tho);
            bool pulled = hash11(key ^ 0x3du) < 0.10f * messy; // a few fibres stand off the rope (loose loops)
            float sEnd = std::min(remain, Lrope * (0.50f + 0.50f * std::sqrt(hash11(key ^ 0x52u))));
            // rise from the elastic into the rope start
            glm::vec3 rad0;
            glm::vec3 S0 = spiral(0.0f, rad0);
            for (int k = 1; k <= 3; ++k) {
                pts.push_back(glm::mix(A, S0 + (rad0 * fu + ax0 * fv) * ropeR * 0.8f, float(k) / 3.0f));
                if (crest) crest->push_back(2.62f);
            }
            float th = 0.0f, s = 0.0f;
            const float ds = 0.004f;
            while (s < sEnd && th < Theta * 1.05f) {
                glm::vec3 radial;
                glm::vec3 C = spiral(th, radial);
                glm::vec3 radN; glm::vec3 Cn = spiral(th + 0.05f, radN);
                th += 0.05f * ds / std::max(1e-4f, glm::length(Cn - C));
                s += ds;
                float taper = 1.0f - 0.50f * glm::smoothstep(0.55f, 1.0f, th / Theta);
                float tw = tho + 2.0f * kPi * s / 0.06f;
                float rr = ropeR * taper;
                float o1 = (fu * std::cos(tw) - fv * std::sin(tw)) * rr;
                float o2 = (fu * std::sin(tw) + fv * std::cos(tw)) * rr * 0.85f;
                float lift = pulled ? R * 0.18f * std::pow(std::max(0.0f, std::sin(kPi * s / std::max(1e-3f, sEnd))), 2.0f) : 0.0f;
                glm::vec3 q = C + radial * (o1 + lift) + ax0 * o2;
                pts.push_back(q);
                if (crest) {
                    // X66 coil crest / seam: the rope's face toward the bun surface is lit, its flanks pressed into the
                    // neighbouring turns are shadowed; turns nearer the scalp sit deeper
                    glm::vec3 outB = safeNorm(C - (A - ax0 * (0.30f * R)), ax0);
                    glm::vec2 ow(glm::dot(outB, radial), glm::dot(outB, ax0));
                    float owl = glm::length(ow);
                    float c01 = (owl > 1e-4f) ? (o1 * ow.x + o2 / 0.85f * ow.y) / (owl * std::max(1e-5f, rr)) : 0.0f;
                    float hRel = glm::clamp(glm::dot(q - A, ax0) / std::max(0.01f, R), 0.0f, 1.4f);
                    float cv = (0.50f + 0.50f * glm::smoothstep(-0.75f, 0.70f, c01)) * (0.80f + 0.18f * hRel);
                    crest->push_back(2.0f + (pulled ? std::max(cv, 0.90f) : cv));
                }
            }
            // tuck: the end slips under the rope toward the base
            glm::vec3 radE; glm::vec3 CE = spiral(std::min(th, Theta), radE);
            pts.push_back(glm::mix(pts.back(), CE - ax0 * (ropeR * 0.9f) - radE * (ropeR * 0.6f), 0.6f));
            if (crest) crest->push_back(2.50f);
        } else {
            // Braid (hanging from a tie) or ScalpBraid: follow one of three bundles
            if (t.kind == TieKind::Braid) {
                pts.push_back(A);
                joinT = 0.0f;
            }
            followBraid(ti, joinT, key, f.p, remain, pts, crest, ordered ? &place : nullptr);
        }
        if (crest && crest->size() < pts.size()) crest->insert(crest->begin(), pts.size() - crest->size(), 1.0f);
        return pts;
    }

    // Where a scalp-braid strand joins the braid: the next crossing on its own side at or beyond the nearest path
    // point plus a lead that grows with the distance from the path (sections run diagonally back). A raised
    // (Dutch) braid keeps a per-strand random lead; a flat (French) braid uses a smooth 2 cm noise instead, so
    // neighbouring roots share a section and sections form contiguous strips with irregular boundaries.
    void scalpBraidJoin(const glm::vec3& p, int ti, uint32_t key, float& side, int& bi, int& kq) const {
        const TieSpec& t = S.ties[ti];
        const auto& path = braidPath_[ti];
        float bd = 1e9f; bi = 0;
        int nScalp = std::max(2, int(braidScalpFrac_[ti] * float(path.size() - 1)));
        for (int k = 0; k <= nScalp; ++k) {
            float d = glm::length(path[k] - p);
            if (d < bd) { bd = d; bi = k; }
        }
        float spacing = braidLen_[ti] / float(path.size() - 1);
        float per = t.braidPeriodCm * 0.01f;
        side = glm::dot(p - path[bi], braidFrames_[ti][bi][2]) >= 0.0f ? 1.0f : -1.0f;
        float lead = t.raised ? 0.012f + 0.022f * hash11(key ^ 0x5u)
                              : 0.014f + 0.45f * bd + 0.008f * vnoise(p * 50.0f + glm::vec3(3.1f * float(ti)));
        float sJ = float(bi) * spacing + lead;
        // stitches on this side every third of a weave cycle (P10 X84: in phase, not arc length)
        float q0 = side > 0.0f ? 0.25f : 0.75f;
        kq = int(std::ceil((braidPhaseAt(ti, sJ) - q0) * 3.0f));
        sJ = braidArcAtPhase(ti, q0 + float(kq) / 3.0f);
        bi = std::clamp(int(sJ / spacing + 0.5f), 0, nScalp);
        (void)per;
    }

    // ---- P10 X85 messy chignon (test/face5/style-8.jpg): collected hair, not a rope.
    // The P9 chignon (the whole tail twisted into one rope and wound 1.8 turns) read as a small, neat, machine-regular
    // spiral. A messy bun is made of sections: one section is twisted and wrapped round the base (the twisted band
    // visible in profile), the rest are pulled through as folded loops of different thickness and size that fan
    // over a dome and overlap their neighbours, their ends tucked into the knot; a few loops stand proud and some
    // fibres escape. Each loop is a flat band of parallel fibres (fibres keep their place across it), so the bun
    // shows coherent fibre flow through every fold. Section layout is per tie and deterministic.
    // share of bun fibres (x flyaways) pulled out of their loop (P9 rope 0.10; also flags them loose: no interior core)
    static float kBunPulled() { return std::getenv("FBH_BUN_P9") ? 0.10f : 0.16f; }
    struct BunSection {
        bool wrap = false, fan = false;
        float weight = 1.0f;      // share of the bun's fibres
        float th0 = 0.0f;         // start angle round the knot
        float turns = 1.4f;       // how far the section winds round the knot
        float r1 = 0.85f;         // outer radius / R at the end of the winding
        float h0 = 0.0f;          // stacking offset (sections lie over / under each other)
        float w = 0.012f, d = 0.006f;   // band half-width / half-thickness
        float pullU[3] = {0, 0, 0}, pullA[3] = {0, 0, 0}, pullW[3] = {1, 1, 1};   // pulled loops along the winding
        float offX = 0.0f, offY = 0.0f;   // P11 X105: the section's own winding centre (m, in the knot plane)
        float tilt = 0.0f, tiltDir = 0.0f;   // and the tilt of its winding plane (rad) about an in-plane axis
    };
    std::vector<BunSection> bunSections(int ti) const {
        const TieSpec& t = S.ties[ti];
        float R = t.bunRadiusCm * 0.01f;
        float messy = glm::clamp(S.flyaways, 0.0f, 1.0f);
        std::vector<BunSection> v;
        float a0 = 2.0f * kPi * hash11(uint32_t(ti) * 7919u + 0x61u);
        BunSection wr; wr.wrap = true; wr.weight = 1.0f; wr.th0 = a0; wr.turns = 1.15f; wr.w = 0.15f * R; wr.d = 0.13f * R;
        v.push_back(wr);
        if (t.bunFan) {   // locks laid out of the middle over a ring and under its rim, all leaning the same way
            const int K = 13;
            const float lean = hash11(uint32_t(ti) * 331u + 5u) < 0.5f ? -1.0f : 1.0f;
            v[0].weight = 1.3f;
            for (int k = 0; k < K; ++k) {
                const uint32_t h = uint32_t(ti) * 131u + uint32_t(k) * 977u + 40009u;
                BunSection b;
                b.fan = true;
                b.weight = 0.7f + 0.6f * hash11(h + 1u);
                b.th0 = a0 + 2.0f * kPi * (float(k) + 0.45f * hash11(h + 2u)) / float(K);
                b.turns = lean * (0.10f + 0.10f * hash11(h + 3u) + 0.05f * messy);
                b.r1 = 0.93f + 0.13f * hash11(h + 4u);
                b.h0 = R * 0.09f * (hash11(h + 5u) - 0.5f);
                b.w = R * kPi / float(K) * (0.95f + 0.22f * b.weight);
                b.d = R * (0.08f + 0.05f * b.weight);
                v.push_back(b);
            }
            return v;
        }
        const int K = 5;
        for (int k = 0; k < K; ++k) {
            uint32_t h = uint32_t(ti) * 131u + uint32_t(k) * 977u;
            BunSection b;
            b.weight = 0.55f + 0.9f * hash11(h + 1u);                           // sections of different thickness
            b.th0 = a0 + 2.0f * kPi * (float(k) + 0.6f * hash11(h + 2u)) / float(K);
            b.turns = 1.30f + 0.35f * hash11(h + 3u);
            b.r1 = 0.78f + 0.20f * hash11(h + 4u);
            b.h0 = R * 0.10f * (hash11(h + 5u) - 0.5f);
            b.w = R * (0.17f + 0.08f * b.weight);
            b.d = R * (0.07f + 0.04f * b.weight);
            // P11 X105: sections wound about one centre in one plane read as a single smooth swirl from behind; each
            // is wound about its own centre (up to ~0.3 R off) on a plane tilted up to 20 deg, so they overlap as lobes
            static const bool lobes = std::getenv("FBH_BUN_LOBES") != nullptr && std::getenv("FBH_BUN_P9") == nullptr;   // not adopted: opt-in
            if (lobes) {
                float oa = 2.0f * kPi * hash11(h + 21u), orr = R * (0.12f + 0.20f * hash11(h + 22u)) * (0.5f + 0.5f * messy);
                b.offX = orr * std::cos(oa); b.offY = orr * std::sin(oa);
                b.tilt = (0.15f + 0.20f * hash11(h + 23u)) * (hash11(h + 24u) < 0.5f ? -1.0f : 1.0f);
                b.tiltDir = 2.0f * kPi * hash11(h + 25u);
            }
            int np = 2 + int(hash11(h + 6u) * 1.99f);                           // 2-3 loops pulled out of the winding
            for (int j = 0; j < 3; ++j) {
                b.pullU[j] = (float(j) + 0.35f + 0.5f * hash11(h + 7u + uint32_t(j))) / float(np) * 0.92f;
                b.pullA[j] = j < np ? (0.60f + 0.40f * hash11(h + 11u + uint32_t(j))) * (0.6f + 0.6f * messy) : 0.0f;
                b.pullW[j] = 0.05f + 0.04f * hash11(h + 15u + uint32_t(j));
            }
            v.push_back(b);
        }
        return v;
    }
    struct BunFrame { glm::vec3 c, tan, bin, nrm; float hRel; float ws = 1.0f, occ = 1.0f; };   // ws: width of the section here, occ: shade of the hollow and the rim
    // dome over the elastic: height above the anchor plane at radius r
    float bunDome(float R, float r) const { return 0.95f * R * std::sqrt(std::max(0.0f, 1.0f - (r * r) / (1.10f * 1.10f * R * R))); }
    // centre line of section sec at parameter u in [0, 1]
    BunFrame bunSectionAt(int ti, const BunSection& b, float u) const {
        const TieSpec& t = S.ties[ti];
        glm::vec3 A = tieCenter_[ti], ax = tieAxis_[ti];
        glm::vec3 b1 = safeNorm(glm::cross(ax, glm::vec3(0, 1, 0)), glm::vec3(1, 0, 0)), b2 = glm::cross(ax, b1);
        float R = t.bunRadiusCm * 0.01f;
        auto ringAngle = [](float uu) { return glm::mix(1.02f * kPi, -0.42f * kPi, uu); };   // round the ring: from its hole over the top to under the rim
        auto P = [&](float uu) {
            float phi = b.th0 + 2.0f * kPi * b.turns * uu, r, h;
            if (b.fan) {
                const float a = ringAngle(uu);
                r = R * (0.53f + 0.45f * std::cos(a)) * glm::mix(1.0f, b.r1, uu);
                h = R * (0.34f + 0.44f * std::sin(a)) + b.h0 * std::sin(kPi * uu);
            } else if (b.wrap) {
                // twisted band wound round the base, low against the head (the band seen in profile)
                r = R * (0.80f + 0.05f * std::sin(uu * 9.0f));
                h = 0.20f * R + 0.08f * R * uu;
            } else {
                // a section wound round the knot, spiralling outward and down the dome; pulled loops bulge out and up
                float pull = 0.0f;
                for (int j = 0; j < 3; ++j) { float x = (uu - b.pullU[j]) / b.pullW[j]; pull += b.pullA[j] * std::exp(-x * x); }
                r = R * (0.14f + (b.r1 - 0.14f) * std::pow(uu, 0.8f)) * (1.0f + 0.45f * pull);
                h = bunDome(R, std::min(r, 1.05f * R)) + b.h0 + 0.30f * R * pull;
            }
            // (the bun sits on the head like a cap: built on the elastic's tangent plane its rim stood ~1.5 cm off the
            // curved scalp, a bun on a stalk; every point drops by the head's curvature at its radius, below)
            glm::vec3 rad = b1 * std::cos(phi) + b2 * std::sin(phi);
            if (b.wrap || b.fan || (b.tilt == 0.0f && b.offX == 0.0f && b.offY == 0.0f)) {   // P10 bun, bit for bit
                h -= r * r / (2.0f * 0.085f);
                return A + ax * h + rad * r;
            }
            glm::vec3 loc = ax * h + rad * r;
            {
                // P11 X105: own centre (reached as the section winds outward) and a progressively tilted plane
                float g = std::min(1.0f, uu * 1.6f);
                loc += (b1 * b.offX + b2 * b.offY) * g;
                glm::vec3 k = b1 * std::cos(b.tiltDir) + b2 * std::sin(b.tiltDir);
                loc = glm::angleAxis(b.tilt * g, k) * loc;
            }
            float rr2 = glm::dot(loc - ax * glm::dot(loc, ax), loc - ax * glm::dot(loc, ax));
            loc -= ax * (rr2 / (2.0f * 0.085f));
            return A + loc;
        };
        BunFrame F;
        F.c = P(u);
        F.tan = safeNorm(P(std::min(1.0f, u + 0.01f)) - P(std::max(0.0f, u - 0.01f)), ax);
        glm::vec3 outN = safeNorm(F.c - (A - ax * (0.45f * R)), ax);     // dome normal
        if (b.fan) {   // the ring's own normal
            const float a = ringAngle(u), phi = b.th0 + 2.0f * kPi * b.turns * u;
            outN = safeNorm((b1 * std::cos(phi) + b2 * std::sin(phi)) * std::cos(a) + ax * std::sin(a), ax);
            const float r = 0.53f + 0.45f * std::cos(a);
            F.ws = std::max(0.16f, r);
            F.occ = glm::mix(0.50f, 1.0f, glm::smoothstep(0.10f, 0.45f, a > 0.5f * kPi ? r : 1.0f)) * glm::mix(0.60f, 1.0f, glm::smoothstep(-0.35f * kPi, 0.12f * kPi, a));
        }
        F.bin = safeNorm(glm::cross(F.tan, outN), b1);
        F.nrm = safeNorm(glm::cross(F.bin, F.tan), outN);
        F.hRel = glm::clamp(glm::dot(F.c - A, ax) / std::max(0.01f, R), 0.0f, 1.5f);
        return F;
    }
    float bunSectionLength(int ti, const BunSection& b) const {
        float L = 0.0f; glm::vec3 pr = bunSectionAt(ti, b, 0.0f).c;
        for (int i = 1; i <= 48; ++i) { glm::vec3 q = bunSectionAt(ti, b, float(i) / 48.0f).c; L += glm::length(q - pr); pr = q; }
        return L;
    }
    void messyBun(int ti, uint32_t key, float remain, std::vector<glm::vec3>& pts, std::vector<float>* crest) const {
        const TieSpec& t = S.ties[ti];
        glm::vec3 A = tieCenter_[ti], ax = tieAxis_[ti];
        float R = t.bunRadiusCm * 0.01f;
        float messy = glm::clamp(S.flyaways, 0.0f, 1.0f);
        auto secs = bunSections(ti);
        float tot = 0.0f;
        for (const auto& b : secs) tot += b.weight;
        float pick = hash11(key ^ 0x53u) * tot;
        int si = 0;
        for (; si + 1 < int(secs.size()); ++si) { if (pick < secs[si].weight) break; pick -= secs[si].weight; }
        const BunSection& b = secs[si];
        // place across the band (u: across, v: depth), kept along the section
        float pu = hash11(key ^ 0x54u) * 2.0f - 1.0f;
        float pv = (hash11(key ^ 0x55u) * 2.0f - 1.0f) * std::sqrt(std::max(0.0f, 1.0f - 0.6f * pu * pu));
        bool pulled = !b.wrap && hash11(key ^ 0x3du) < kBunPulled() * messy;   // escaped fibres stand off their loop
        float L = bunSectionLength(ti, b);
        float sEnd = std::min(remain, L * (b.wrap ? 0.98f : 1.0f));
        // rise from the elastic to the section start
        // each section is made of locks: hairs drawn together, one lock a little higher than the next, dark between them
        const CombLock lk = combLock(0.4999f * (pu + 1.0f), b.fan || b.wrap ? 2 : 4, 4001u + uint32_t(ti) * 97u + uint32_t(si) * 13u);
        const float place = pu;
        pu = glm::clamp(pu - lk.x * (b.fan || b.wrap ? 0.12f : 0.06f), -1.0f, 1.0f);
        const float ridge = 1.0f * (1.0f - lk.x * lk.x) - 0.7f * place * place + 0.60f * lk.a - 0.60f;   // each lock and the section itself bulge
        const float gap = glm::mix(0.88f, 0.48f, 0.35f + 0.65f * lk.cut);
        BunFrame F0 = bunSectionAt(ti, b, 0.0f);
        glm::vec3 S0 = F0.c + F0.bin * (pu * b.w * F0.ws) + F0.nrm * (pv * b.d);
        for (int k = 1; k <= 3; ++k) {
            pts.push_back(glm::mix(A, S0, float(k) / 3.0f));
            if (crest) crest->push_back(2.62f);
        }
        const float ds = 0.004f;
        int nS = std::max(2, int(sEnd / ds));
        for (int k = 1; k <= nS; ++k) {
            float u = float(k) / float(nS) * (sEnd / std::max(1e-4f, L));
            BunFrame F = bunSectionAt(ti, b, u);
            float taper = 1.0f - 0.35f * glm::smoothstep(0.75f, 1.0f, u);
            glm::vec3 o;
            if (b.wrap) {   // twisted band: fibres twist round its centre (one turn per ~5 cm)
                float tw = 2.0f * kPi * (u * L) / 0.05f;
                float cu = pu * std::cos(tw) - pv * std::sin(tw), sv = pu * std::sin(tw) + pv * std::cos(tw);
                o = (F.bin * cu * b.w + F.nrm * sv * b.d) * taper;
            } else {
                o = (F.bin * pu * b.w * F.ws + F.nrm * (0.55f * pv + ridge) * b.d) * taper;
            }
            float lift = pulled ? R * 0.16f * std::pow(std::max(0.0f, std::sin(kPi * u)), 2.0f) : 0.0f;
            glm::vec3 q = F.c + o + F.nrm * lift;
            glm::vec3 g;
            float sd = H.sdf(q, g);
            if (sd < 0.003f) q += g * (0.003f - sd);
            pts.push_back(q);
            if (crest) {
                // band crest (outer face lit, inner face pressed on the loop below), deeper toward the knot and for
                // loops lying lower on the dome
                float cv = (0.52f + 0.48f * glm::smoothstep(-0.8f, 0.7f, pv)) * (0.78f + 0.20f * glm::clamp(F.hRel, 0.0f, 1.1f));
                cv *= 1.0f - 0.20f * glm::smoothstep(0.80f, 1.0f, std::abs(pu));
                const float wave = 0.5f + 0.5f * std::sin(2.0f * kPi * (u * L / (0.040f + 0.030f * lk.b) + lk.a) + 0.8f * lk.x);
                cv *= F.occ * glm::mix(1.14f, gap, glm::smoothstep(0.45f, 1.0f, std::abs(lk.x))) * glm::mix(0.76f, 1.08f, wave);
                crest->push_back(2.0f + (pulled ? std::max(cv, 0.90f) : cv));
            }
        }
        // tuck: the end slips under into the knot
        pts.push_back(glm::mix(pts.back(), A + ax * (0.35f * R), 0.5f));
        if (crest) crest->push_back(2.50f);
    }

    // ---- P10 X80 section shells
    // Line hair cannot occlude itself: between 1-px fibres every crossing section shows through the one on top, so
    // the plait on the scalp read as two crossing fibre directions (crosshatch) at every tier (the P9 core, a 6k-vertex
    // hashed ribbon sample, covers only part of it). Each woven bundle now also gets a low-poly elliptical tube at
    // kShellScale of its fibre envelope, from the same bundleAt() geometry the fibres use: the outer fibres lie on it,
    // the bundle it crosses and its own far side are hidden by it.
    static constexpr int kShellRing = 8;
    void addShellRing(Groom& out, int grp, const glm::vec3& c, const glm::vec3& tan, const glm::vec3& bin, const glm::vec3& nrm,
                      float rl, float rd, float id, const std::function<float(float, float)>& shadeAt) const {
        for (int j = 0; j < kShellRing; ++j) {
            float th = 2.0f * kPi * float(j) / float(kShellRing);
            float cu = std::cos(th), sv = std::sin(th);
            glm::vec3 p = c + bin * (cu * rl) + nrm * (sv * rd);
            glm::vec3 g;
            float sd = H.sdf(p, g);
            if (sd < 0.0012f) p += g * (0.0012f - sd);
            out.shellPos.push_back(p);
            out.shellNrm.push_back(safeNorm(bin * (cu / std::max(1e-5f, rl)) + nrm * (sv / std::max(1e-5f, rd)), nrm));
            out.shellTan.push_back(tan);
            out.shellShade.push_back(shadeAt(cu, sv));
            out.shellAcross.push_back(id + float(j) / float(kShellRing));
            out.shellGroup.push_back(grp);
        }
    }
    void addShellQuads(Groom& out, uint32_t r0, uint32_t r1) const {
        for (int j = 0; j < kShellRing; ++j) {
            uint32_t a = r0 + uint32_t(j), b = r0 + uint32_t((j + 1) % kShellRing);
            uint32_t c = r1 + uint32_t(j), d = r1 + uint32_t((j + 1) % kShellRing);
            out.shellIdx.insert(out.shellIdx.end(), {a, c, b, b, c, d});
        }
    }
    // fibre count of a group's render points within radius rad of c (grid of the group's points, see buildShells)
    struct PointGrid {
        float cell = 0.006f;
        std::unordered_map<long long, std::vector<glm::vec3>> m;
        static long long key(const glm::ivec3& c) { return ((long long)(c.x + 4096) << 26) ^ ((long long)(c.y + 4096) << 13) ^ (long long)(c.z + 4096); }
        void add(const glm::vec3& p) { m[key(glm::ivec3(glm::floor(p / cell)))].push_back(p); }
        int count(const glm::vec3& c, float rad) const {
            int n = 0, rc = int(std::ceil(rad / cell));
            glm::ivec3 cc = glm::ivec3(glm::floor(c / cell));
            for (int dz = -rc; dz <= rc; ++dz) for (int dy = -rc; dy <= rc; ++dy) for (int dx = -rc; dx <= rc; ++dx) {
                auto it = m.find(key(cc + glm::ivec3(dx, dy, dz)));
                if (it == m.end()) continue;
                for (const auto& p : it->second) if (glm::length(p - c) < rad) ++n;
            }
            return n;
        }
    };
    void buildShells(Groom& out) const {
        static const float scale = std::getenv("FBH_SHELL_SCALE") ? float(std::atof(std::getenv("FBH_SHELL_SCALE"))) : 0.72f;
        for (int ti = 0; ti < int(S.ties.size()); ++ti) {
            const TieSpec& t = S.ties[ti];
            if ((t.kind == TieKind::Braid || t.kind == TieKind::ScalpBraid) && braidPath_[ti].size() >= 4) {
                int n = int(braidPath_[ti].size());
                // X80b: a shell is as full as its bundle. Where few fibres have joined (the start of a scalp braid) a
                // full-size shell stood bare above the hair as a black ridge; each ring is scaled by the fibre count
                // inside the bundle envelope relative to the full plait (median over the hanging part)
                PointGrid pg;
                for (size_t si = 0; si < out.strandFirst.size(); ++si) {
                    if (out.strandVellus[si] || out.guideGroup[out.strandGuide[si]] != ti + 2) continue;
                    for (uint32_t k = 0; k < out.strandCount[si]; ++k) pg.add(out.pos[out.strandFirst[si] + k]);
                }
                std::vector<std::array<float, 3>> fill(n, {0.0f, 0.0f, 0.0f});
                std::vector<float> ref;
                for (int k = 0; k < n; ++k) for (int b = 0; b < 3; ++b) {
                    BundleSample B = bundleAt(ti, b, k);
                    if (B.tail) continue;
                    float rad = std::max(B.rLat, B.rDep);
                    fill[k][b] = float(pg.count(B.c, rad)) / std::max(1e-6f, rad * rad);   // per envelope area
                    if (!B.onScalp && B.a < 0.8f) ref.push_back(fill[k][b]);
                }
                float fRef = 1.0f;
                if (!ref.empty()) { std::nth_element(ref.begin(), ref.begin() + ref.size() / 2, ref.end()); fRef = std::max(1e-6f, ref[ref.size() / 2]); }
                for (int b = 0; b < 3; ++b) {
                    int prev = -1;
                    for (int k = 0; k < n; ++k) {
                        BundleSample B = bundleAt(ti, b, k);
                        if (B.tail) break;   // the brush past the elastic stays fibres only
                        float startFade = glm::smoothstep(0.0f, 0.03f, B.sArc);   // no bare knot at the hairline
                        float f = 0.0f;      // smoothed along the bundle (+-2 nodes)
                        for (int d = -2; d <= 2; ++d) f += fill[std::clamp(k + d, 0, n - 1)][b];
                        float sc = scale * startFade * std::sqrt(glm::clamp(f / 5.0f / fRef, 0.0f, 1.0f));
                        uint32_t r = uint32_t(out.shellPos.size());
                        addShellRing(out, ti + 2, B.c, B.tan, B.bin, B.nrm, B.rLat * sc, B.rDep * sc, float(ti * 3 + b),
                                     [&](float cu, float sv) { return weaveCrest(t, B, cu * sc, sv * sc); });
                        if (prev >= 0) addShellQuads(out, uint32_t(prev), r);
                        prev = int(r);
                    }
                }
            }
            if (t.kind == TieKind::Bun && !std::getenv("FBH_BUN_P9")) {
                auto secs = bunSections(ti);
                for (int si = 0; si < int(secs.size()); ++si) {
                    const auto& b = secs[si];
                    const int nR = int(36.0f * b.turns);
                    int prev = -1;
                    for (int k = 0; k <= nR; ++k) {
                        float u = float(k) / float(nR);
                        BunFrame F = bunSectionAt(ti, b, u);
                        float taper = 1.0f - 0.35f * glm::smoothstep(0.75f, 1.0f, u);
                        float sc = scale * taper * (b.wrap ? 1.0f : 0.2f + 0.8f * glm::smoothstep(0.0f, 0.06f, u));
                        uint32_t r = uint32_t(out.shellPos.size());
                        addShellRing(out, ti + 2, F.c, F.tan, F.bin, F.nrm, b.w * F.ws * sc, b.d * sc, float(100 + ti * 20 + si),
                                     [&](float cu, float sv) {
                                         float cv = (0.52f + 0.48f * glm::smoothstep(-0.8f, 0.7f, sv)) * (0.78f + 0.20f * glm::clamp(F.hRel, 0.0f, 1.1f));
                                         return 0.85f * F.occ * cv * (1.0f - 0.20f * glm::smoothstep(0.80f, 1.0f, std::abs(cu)));
                                     });
                        if (prev >= 0) addShellQuads(out, uint32_t(prev), r);
                        prev = int(r);
                    }
                }
            }
        }
    }

    // One braid bundle at path node k (P10: shared by the fibres in followBraid and the section shells, X80).
    // Three flattened bundles cross on a figure-8; a.k.a. the stitch geometry of the plait.
    struct BundleSample {
        glm::vec3 c{0.0f};                 // bundle centre (= base + off - sinkV + meander)
        glm::vec3 base{0.0f}, off{0.0f}, sinkV{0.0f}, meander{0.0f};   // kept apart: fibres sum them in P9's order
        glm::vec3 tan{0, -1, 0}, bin{1, 0, 0}, nrm{0, 0, -1};   // bundle tangent, across (lateral) and depth axes
        float rLat = 0.0f, rDep = 0.0f;    // cross-section semi-axes
        float lat = 0.0f, dep = 0.0f, ph = 0.0f, Wk = 0.0f, cuff = 1.0f, a = 0.0f, sArc = 0.0f;
        bool flatHere = false, onScalp = false, tail = false;   // tail: brush past the elastic
    };
    float braidDepOf(const TieSpec& t, bool flatHere, float phx, float Wk) const {
        // P10 X79: a French stitch crossing to the middle lies OVER the bundle it crosses. P9's flat-section offset
        // (0.055 W: +-1.5 mm) was smaller than a bundle's own half-depth (3.5 mm), so crossing bundles interpenetrated
        // and their fibres interleaved at two angles (the scalp crosshatch); 0.16 W separates them (FBH_FLAT_DEP)
        static const float kFlatDep = std::getenv("FBH_FLAT_DEP") ? float(std::atof(std::getenv("FBH_FLAT_DEP"))) : 0.16f;
        return flatHere ? (0.45f - 0.55f * std::sin(2.0f * phx)) * kFlatDep * Wk
                        : (t.raised ? 1.0f : -1.0f) * std::sin(2.0f * phx) * 0.135f * Wk;
    }
    BundleSample bundleAt(int ti, int bundle, int k) const {
        const TieSpec& t = S.ties[ti];
        const auto& path = braidPath_[ti];
        const auto& F = braidFrames_[ti];
        BundleSample B;
        int n = int(path.size());
        float Lp = braidLen_[ti];
        float W = t.braidWidthCm * 0.01f;
        float tieAt = 1.0f - std::min(0.45f, 0.06f / std::max(0.05f, Lp)); // elastic near the end, short loose tail
        const float frac = braidScalpFrac_[ti];
        const bool flat = !t.raised && frac > 0.0f;
        // P5 X46: one section is usually pulled fuller than the others (constant per bundle and braid)
        const float bundleBias = 1.0f + 0.10f * (hash11(uint32_t(ti) * 31u + uint32_t(bundle) * 7u + 0x5bu) - 0.5f) * 2.0f;
        float a = float(k) / float(n - 1);
        float sArc = a * Lp;
        B.a = a; B.sArc = sArc;
        bool onScalp = a < frac;
        B.onScalp = onScalp;
        float gather = 1.0f, sink = 0.0f;
        if (frac > 0.0f) {
            float s01 = glm::clamp(a / std::max(0.05f, frac), 0.0f, 1.0f);
            // Smooth flush crown start (eliminates top-of-head bump!) building to full thick plait
            gather = flat ? glm::mix(0.38f, 1.0f, glm::smoothstep(0.0f, 0.55f, s01))
                          : glm::mix(0.28f, 1.0f, std::sqrt(s01));
            sink = (1.0f - gather) * (flat ? 0.16f : 0.26f) * W;
        }
        float taper = (a > frac) ? glm::mix(1.0f, flat ? 0.58f : 0.66f, glm::clamp((a - frac) / std::max(0.05f, 1.0f - frac), 0.0f, 1.0f)) : 1.0f;
        float broad = flat ? 1.0f + kScalpBroad() * (1.0f - glm::smoothstep(frac * 0.78f, frac * 1.05f, a)) * glm::smoothstep(0.05f, frac * 0.35f, a) : 1.0f;
        // Stitch-to-stitch hand-tension irregularity. P5 X46: +-17 % (was +-8.5 %) at a slower rate plus a
        // per-bundle bias; at viewing distance the old amplitude still read as a machine-regular rope
        float stitchIrr = 1.0f + 0.17f * (vnoise(glm::vec3(sArc * 12.0f, float(ti * 13 + bundle * 5), 2.7f)) - 0.5f) * 2.0f;
        float Wk = W * gather * taper * broad * stitchIrr * bundleBias;
        B.Wk = Wk;
        if (a >= tieAt) {
            float fan = (a - tieAt) / std::max(1e-3f, 1.0f - tieAt);
            float brushR = W * (0.10f + 0.26f * fan * (1.0f - 0.28f * fan));
            B.tail = true;
            B.c = path[k];
            B.tan = F[k][0]; B.bin = F[k][2]; B.nrm = F[k][1];
            B.rLat = brushR; B.rDep = 0.80f * brushR;
            return B;
        }
        float sJitter = sArc + 0.006f * (vnoise(glm::vec3(sArc * 9.0f, float(ti * 7 + bundle), 6.1f)) - 0.5f) * 2.0f;
        float ph = 2.0f * kPi * braidPhaseAt(ti, sJitter) + 2.0f * kPi * float(bundle) / 3.0f;
        float perLocal = 1.0f / std::max(1e-3f, (braidPhaseAt(ti, sArc + 0.002f) - braidPhaseAt(ti, sArc - 0.002f)) / 0.004f);   // X84
        // Rounded-shoulder figure-8 chevron wave + bundle-tangent-aligned cross-section (eliminates beaded spheres!)
        float latWave = 0.93f * std::sin(ph) - 0.07f * std::sin(3.0f * ph);
        float dLatDs = (2.0f * kPi / std::max(0.02f, perLocal)) * (0.93f * std::cos(ph) - 0.21f * std::cos(3.0f * ph)) * (0.28f * Wk);
        float lat = latWave * (0.28f * Wk);
        bool flatHere = onScalp && flat;
        float dep = braidDepOf(t, flatHere, ph, Wk);
        float cuffCinch = 1.0f - 0.52f * glm::smoothstep(tieAt - 0.045f, tieAt, a);
        glm::vec3 off = (F[k][2] * lat + F[k][1] * dep) * cuffCinch;
        B.tan = safeNorm(F[k][0] + F[k][2] * dLatDs, F[k][0]);
        B.bin = safeNorm(projT(F[k][2], B.tan), F[k][2]);
        B.nrm = safeNorm(glm::cross(B.bin, B.tan), F[k][1]);
        // P9 X70: a section is a flat ribbon of parallel fibres (test/face5/style-10.jpg), wider than deep, and
        // its fibres keep their place across it: the residual per-fibre twist (0.42 rad/rad) spiralled fibres
        // round each section, a cord, and scribbled the lobes once the weave was lit
        B.rLat = 0.29f * Wk * cuffCinch;
        B.rDep = (flatHere ? 0.070f : 0.125f) * Wk * cuffCinch;
        if (flatHere) sink += 0.012f * W;
        // P5 X46: the hanging plait's centre line wanders a few mm (shared by all bundles); scalp sections
        // keep their exact path so head clearance is unchanged
        glm::vec3 meander(0.0f);
        if (!onScalp) {
            float mA = glm::clamp((a - frac) / 0.08f, 0.0f, 1.0f);
            meander = (F[k][2] * (vnoise(glm::vec3(sArc * 6.0f, float(ti * 3), 9.3f)) - 0.5f)
                     + F[k][1] * (vnoise(glm::vec3(sArc * 5.0f, float(ti * 3 + 1), 4.1f)) - 0.5f) * 0.6f) * (0.005f * mA);
        }
        B.base = path[k]; B.off = off; B.sinkV = F[k][1] * sink; B.meander = meander;
        B.c = path[k] + off - B.sinkV + meander;
        B.lat = lat; B.dep = dep; B.ph = ph; B.cuff = cuffCinch; B.flatHere = flatHere;
        return B;
    }
    // P9 X66: structural occlusion of the weave at a place (uF, vF) across a bundle (unit disc). A stitch reads by
    // its lit crest and the dark seams where it passes under the neighbouring sections; on dark hair
    // (specular-dominated) only an occlusion strong enough to gate the highlight shows it. Own crest = the place
    // across its bundle (outer face lit, inner face dark); seam = the outer surface of the two other bundles
    // (widened ellipses) standing above this place at its lateral position.
    float weaveCrest(const TieSpec& t, const BundleSample& B, float uF, float vF) const {
        float X = B.lat + uF * B.rLat, Z = B.dep + vF * B.rDep;
        float occ = 0.0f;
        for (int ob = 1; ob <= 2; ++ob) {
            float phO = B.ph + 2.0f * kPi * float(ob) / 3.0f;
            float latO = (0.93f * std::sin(phO) - 0.07f * std::sin(3.0f * phO)) * (0.28f * B.Wk) * B.cuff;
            float depO = braidDepOf(t, B.flatHere, phO, B.Wk) * B.cuff;
            float dx = (X - latO) / (1.30f * B.rLat);
            if (std::abs(dx) >= 1.0f) continue;
            float hO = depO + B.rDep * std::sqrt(1.0f - dx * dx);
            occ = std::max(occ, glm::clamp((hO - Z) / (1.1f * B.rDep) + 0.10f, 0.0f, 1.0f));
        }
        float crestF = 0.60f + 0.40f * glm::smoothstep(-0.85f, 0.70f, vF);
        float edgeF = 1.0f - 0.22f * glm::smoothstep(0.72f, 1.0f, std::abs(uF));
        return crestF * edgeF * (1.0f - 0.68f * occ);
    }

    // the outermost bundle on the strand's side at the join point (how braids gather hair)
    int chooseBundle(int ti, float joinT, const glm::vec3& root) const {
        const TieSpec& t = S.ties[ti];
        const auto& path = braidPath_[ti];
        const auto& F = braidFrames_[ti];
        float Lp = braidLen_[ti];
        float per = t.braidPeriodCm * 0.01f;
        int n = int(path.size());
        int j0 = std::clamp(int(joinT * float(n - 1)), 0, n - 1);
        float phi0 = 2.0f * kPi * braidPhaseAt(ti, joinT * Lp);
        (void)per;
        float side = glm::dot(root - path[j0], F[j0][2]);
        int bundle = 0; float best = -1e9f;
        for (int b = 0; b < 3; ++b) {
            float lat = std::sin(phi0 + 2.0f * kPi * float(b) / 3.0f);
            float score = (side >= 0 ? lat : -lat);
            if (score > best) { best = score; bundle = b; }
        }
        return bundle;
    }

    void followBraid(int ti, float joinT, uint32_t key, const glm::vec3& root, float, std::vector<glm::vec3>& pts,
                     std::vector<float>* crest = nullptr, const glm::vec2* place = nullptr) const {
        const TieSpec& t = S.ties[ti];
        const auto& path = braidPath_[ti];
        const auto& F = braidFrames_[ti];
        if (path.size() < 2) return;
        float Lp = braidLen_[ti];
        int n = int(path.size());
        int j0 = std::clamp(int(joinT * float(n - 1)), 0, n - 1);
        int bundle = chooseBundle(ti, joinT, root);
        // Fibres keep a fixed place inside their bundle: braid bundles are flat ribbons of parallel hair, not
        // twisted ropes (a per-fibre twist is what made earlier braids read as cords). P10 X82: an ordered entry
        // passes the place (root order across the section) in.
        float rx = std::sqrt(hash11(key ^ 0x21u)), tho = 2.0f * kPi * hash11(key ^ 0x22u);
        if (place) { rx = std::min(1.0f, glm::length(*place)); tho = std::atan2(place->y, place->x); }
        float fu = rx * std::cos(tho), fv = rx * std::sin(tho);
        const float frac = braidScalpFrac_[ti];
        const bool flat = !t.raised && frac > 0.0f;
        const bool coverage = flat && hash11(key ^ 0x31u) < 0.56f && joinT < frac;
        const float tuckArc = joinT * Lp + 0.045f + 0.045f * hash11(key ^ 0x32u);
        // P5 X46: more fibres escape the plait (3.5 % -> 7 %): real braids are never perfectly contained
        const bool braidWisp = !coverage && (hash11(key ^ 0x7au) < 0.035f * glm::clamp(S.flyaways * 3.0f, 0.3f, 1.3f)); // P9 X70: 7 % scribbled the lit lobes
        for (int k = j0; k < n; ++k) {
            BundleSample B = bundleAt(ti, bundle, k);
            if (coverage && B.sArc > tuckArc) {
                pts.push_back(glm::mix(pts.back(), path[k], 0.55f));
                if (crest) crest->push_back(2.55f); // tucked under the braid (crest values on woven/coiled points carry +2)
                break;
            }
            float growIn = glm::clamp((B.a - joinT) / 0.038f, 0.0f, 1.0f);
            glm::vec3 p;
            float cr = 0.92f;
            if (!B.tail) {
                float twist = tho;
                glm::vec3 lo = (B.bin * (std::cos(twist) * B.rLat) + B.nrm * (std::sin(twist) * B.rDep)) * rx;
                cr = weaveCrest(t, B, std::cos(twist) * rx, std::sin(twist) * rx);
                if (braidWisp && B.a > joinT + 0.04f) {
                    lo += (F[k][1] * 0.0022f + F[k][2] * (0.0026f * std::sin(B.sArc * 42.0f + float(key % 31)))) * growIn;
                }
                p = B.base + B.off + lo - B.sinkV + B.meander;
            } else {
                glm::vec3 lo = (F[k][2] * fu + F[k][1] * (0.80f * fv)) * B.rLat;
                p = path[k] + lo;
            }
            if (growIn < 1.0f) p = glm::mix(pts.back(), p, 0.35f + 0.65f * growIn);
            pts.push_back(p);
            if (crest) crest->push_back(2.0f + (braidWisp && B.a > joinT + 0.04f ? std::max(cr, 0.85f) : cr));
        }
    }

    // A tail is made of locks that wave together. With a place of its own for every hair it was a dark mass with a furry edge.
    struct TailLock { int id = 0; glm::vec2 at{0.0f}; float x = 0.0f, out = 0.0f, rim = 0.0f; };   // place in the tail's section (unit disc); in its lock: -1..1 sideways, -1..1 outwards; 0 inner lock .. 1 outer
    static TailLock tailLock(uint32_t key) {   // key as in growTied
        const int n = 30;
        TailLock t;
        t.id = std::min(n - 1, int(hash11(key ^ 0x71u) * float(n)));
        t.rim = std::sqrt((float(t.id) + 0.5f) / float(n));
        const float a = float(t.id) * 2.39996f, r = std::sqrt(hash11(key ^ 0x8u)), b = 2.0f * kPi * hash11(key ^ 0x9u);
        const glm::vec2 o(std::cos(a), std::sin(a)), s(-o.y, o.x);
        t.x = r * std::cos(b); t.out = r * std::sin(b);
        t.at = o * (0.88f * t.rim) + (s * t.x + o * t.out) * (0.15f + 0.05f * hash11(uint32_t(t.id) * 977u + 3u));
        return t;
    }
    // Locks of hair combed to a tie. Hair from the front lies over hair rooted behind it, so a lock is what runs together on the
    // way to the tie, not what shares a root: grouped by root, every lock covered the grooves of the one below.
    struct CombLock { float x = 0.0f, a = 0.0f, b = 0.0f, cut = 0.0f; };   // x -1..1 across the lock, two random numbers of the lock, depth 0..1 of the nearer groove
    float combTurn(const std::vector<glm::vec3>& P, int ti) const {   // 0..1 round the tie, taken where the hair is ~6 cm away from it
        const glm::vec3 A = tieCenter_[ti], N = safeNorm(tieNormal_[ti]);
        const glm::vec3 U = safeNorm(glm::cross(std::abs(N.y) < 0.9f ? glm::vec3(0, 1, 0) : glm::vec3(1, 0, 0), N)), V = glm::cross(N, U);
        size_t k = 0;
        while (k + 1 < P.size() && glm::length(P[k] - A) > 0.06f) ++k;
        const float a = std::atan2(glm::dot(P[k] - A, V), glm::dot(P[k] - A, U)) / (2.0f * kPi);
        return a - std::floor(a);
    }
    static CombLock combLock(float turn, int n, uint32_t salt) {   // n locks of uneven width round the tie
        auto at = [&](int i) { const int w = ((i % n) + n) % n; return float(i) + 0.90f * (hash11(uint32_t(w) * 2654435761u + salt) - 0.5f); };
        const float x = turn * float(n);
        int i = int(std::floor(x));
        if (x < at(i)) --i; else if (x >= at(i + 1)) ++i;
        const float lo = at(i), hi = at(i + 1);
        const uint32_t w = uint32_t(((i % n) + n) % n) * 2246822519u + salt;
        const int near = x - lo < hi - x ? i : i + 1;   // some grooves are deep, some locks melt into each other
        const float d = hash11(uint32_t(((near % n) + n) % n) * 2654435761u + salt + 77u);
        return {glm::clamp(2.0f * (x - lo) / std::max(1e-3f, hi - lo) - 1.0f, -1.0f, 1.0f), hash11(w + 1u), hash11(w + 2u), d * d};
    }
    // ---- clumping, multi-scale curl bifurcation, frizz, flyaways, and 3D lock/weave micro-AO
    void detail(const ScalpPoint& f, int grp, const std::vector<glm::vec3>& own, const std::vector<glm::vec3>* clump,
                uint32_t clumpKey, uint32_t key, std::vector<glm::vec3>& out, std::vector<float>& baseT,
                std::vector<uint8_t>& shadeOut, const std::vector<float>* crest = nullptr) const {
        CurlModel cm = curlModel();
        bool curly = cm.r > 1e-4f;
        float L = polyLength(own);
        if (L < 1e-4f) { out = own; baseT.assign(own.size(), 0.0f); shadeOut.assign(own.size(), uint8_t(110)); return; }
        float segLen = curly ? std::max(0.0008f, cm.period / float(cm.ptsPerTurn)) : 0.004f;
        const bool looseLock = grp == 0 && isFaceStrand(f);
        if (looseLock) segLen = std::min(segLen, 0.004f);                         // seen one by one against the skin: no corners
        int n = std::clamp(int(L / segLen) + 2, 4, G.maxPointsPerStrand);
        if (L < 0.05f && !curly) n = std::clamp(n, 5, 18);
        auto P = resampleByArc(own, n);
        // crest of the base curve resampled to the same arc parameter as P
        std::vector<float> crestP;
        if (crest && (isBraidGroup(grp) || (grp >= 2 && S.ties[grp - 2].kind == TieKind::Bun))) {
            std::vector<float> cum(own.size(), 0.0f);
            for (size_t j = 1; j < own.size(); ++j) cum[j] = cum[j - 1] + glm::length(own[j] - own[j - 1]);
            crestP.resize(n);
            size_t j = 0;
            for (int k = 0; k < n; ++k) {
                float sA = cum.back() * float(k) / float(n - 1);
                while (j + 2 < own.size() && cum[j + 1] < sA) ++j;
                float seg = std::max(1e-7f, cum[j + 1] - cum[j]);
                crestP[k] = glm::mix((*crest)[j], (*crest)[j + 1], glm::clamp((sA - cum[j]) / seg, 0.0f, 1.0f));
            }
        }
        std::vector<glm::vec3> Cc;
        if (clump && clump->size() >= 2) {
            float Lc = polyLength(*clump);
            auto Cr = resampleByArc(*clump, std::max(8, int(Lc / 0.002f)));
            Cc.resize(n);
            int kEnd = -1;
            for (int k = 0; k < n; ++k) {
                float sAbs = L * float(k) / float(n - 1);
                if (sAbs <= Lc) { Cc[k] = sampleCurve(Cr, sAbs / std::max(1e-5f, Lc)); kEnd = k; }
                else Cc[k] = (kEnd >= 0) ? Cc[kEnd] + (P[k] - P[kEnd]) : P[k];
            }
        }
        float tieStart = 0.0f;
        bool bunStrand = false;
        if (grp >= 2) {
            const auto& t = S.ties[grp - 2];
            glm::vec3 A = tieCenter_[grp - 2];
            int kk = 0; float bd = 1e9f;
            for (int k = 0; k < n; ++k) { float d = glm::length(P[k] - A); if (d < bd) { bd = d; kk = k; } }
            tieStart = float(kk) / float(n - 1);
            if (t.kind != TieKind::Ponytail && t.kind != TieKind::Bun) tieStart = 1.1f;
            bunStrand = (t.kind == TieKind::Bun);
        }
        static const bool noStray = std::getenv("FBH_NO_STRAY") != nullptr;
        bool tightRinglet = (S.clumping > 0.85f && cm.helix > 0.5f);
        bool stray = !noStray && hash11(key ^ 0x32u) < ((tightRinglet ? 0.012f : 0.025f) + 0.12f * S.frizz * cm.helix);
        float cl = glm::clamp(S.clumping, 0.0f, 1.0f) * (0.62f + 0.45f * hash11(key ^ 0x31u));
        if (stray) cl *= 0.25f;
        if (looseLock) cl *= 0.25f;                                               // it hangs as separate hairs, not as a rope
        const float edgeW = grp == 0 ? edgeShort() * (1.0f - edgeIn(f)) : 0.0f;   // 1 at the hairline of a short style
        cl *= 1.0f - 0.88f * edgeW;                                               // no comb-tooth tufts along the nape
        if (grp == 1) {
            // Side-swept pixie fringes gather into airy tapered wisps; full bangs feather into soft curtain micro-sections
            if (S.part == PartType::Side && L < 0.11f) cl = std::max(cl, 0.72f + 0.20f * hash11(clumpKey * 977u + 5u));
            else cl *= (0.28f + 0.42f * hash11(clumpKey * 977u + 5u)) * (1.0f - 0.55f * S.bangsWispy);
        }
        std::vector<glm::mat3> Fr;
        transportFrames(Cc.empty() ? P : Cc, f.n, Fr);
        const bool tail = grp >= 2 && S.ties[grp - 2].kind == TieKind::Ponytail;
        const TailLock tl = tail ? tailLock(key * 2654435761u + G.seed) : TailLock{};
        if (tail)   // hairs of one lock come from all over the head: past the tie they share the lock's frame, not their root's
            for (int k = int(tieStart * float(n - 1)); k < n; ++k) {
                const glm::vec3 T = safeNorm(P[std::min(k + 1, n - 1)] - P[std::max(k - 1, 0)], glm::vec3(0, -1, 0)), N = safeNorm(projT(glm::vec3(1, 0, 0), T), glm::vec3(1, 0, 0));
                Fr[k] = glm::mat3(T, N, glm::cross(T, N));
            }
        uint32_t ck = (tail ? 90001u + uint32_t(grp * 100 + tl.id) : clumpKey) * 2654435761u;
        // Multi-scale sub-lock bifurcation: afro/wavy hair branches into 3 organic sub-coils, while high-clumping
        // long_curly ringlets stay phase-coherent so spirals form crisp glossy ribbons with clean negative space!
        int subLock = int(hash11(key ^ 0x61u) * 3.0f) % 3;
        uint32_t sk = ck ^ (uint32_t(subLock + 1) * 2246822519u);
        float subAng = 2.0f * kPi * (float(subLock) / 3.0f + 0.25f * hash11(ck + 19u));
        float subSpread = (cm.helix > 0.2f && !stray) ? ((tightRinglet ? 0.0009f : 0.0018f) + (tightRinglet ? 0.0008f : 0.0026f) * hash11(sk + 1u)) * cm.helix : 0.0f;
        float subPerMul = (subLock == 0 || tightRinglet) ? 1.0f : (0.89f + 0.22f * hash11(sk + 2u));
        float subPhOff  = (subLock == 0 || tightRinglet) ? 0.0f : ((hash11(sk + 3u) - 0.5f) * 1.15f * cm.helix);
        float ellip1    = 0.85f + 0.28f * hash11(sk + 4u);
        float ellip2    = 2.0f - ellip1;

        float phC = 2.0f * kPi * hash11(ck + 1u) + subPhOff;
        float phJ = (hash11(key ^ 0x33u) - 0.5f) * (stray ? 0.95f : (tightRinglet ? 0.10f : 0.20f));
        float planeRot = 2.0f * kPi * hash11(ck + 2u);
        float hand = hash11(ck + 5u) < 0.5f ? 1.0f : -1.0f;
        float perC = cm.period * (0.76f + 0.48f * hash11(ck + 3u)) * subPerMul;
        if (tail) {   // neighbouring locks wave nearly together, else they cross like a plait
            phC = 2.0f * kPi * 0.30f * hash11(ck + 1u) + subPhOff; planeRot = 0.9f * hash11(ck + 2u); hand = 1.0f;
            perC = cm.period * (0.94f + 0.12f * hash11(ck + 3u));
        }
        float ampC = cm.r * (0.62f + 0.76f * hash11(ck + 4u)) * (0.92f + 0.16f * hash11(ck + 29u));
        float wanderA = (0.0038f + 0.011f * cm.helix) * glm::clamp(S.curlPattern - 1.0f, 0.0f, 1.0f) * (0.5f + hash11(ck + 6u));
        if (S.flow == FlowMode::Radial) wanderA *= 0.45f;
        float wanderF = 2.0f * kPi / (0.08f + 0.10f * hash11(ck + 7u));
        float wanderPh = 2.0f * kPi * hash11(ck + 8u);
        float uRadLock = std::sqrt(hash11(key ^ 0x36u));
        float maxRopeR = tightRinglet ? 0.0017f : 0.0028f;
        ampC *= 1.0f - 0.94f * edgeW;                                             // fine waves instead of lone springs
        wanderA *= 1.0f - 0.90f * edgeW;
        subSpread *= 1.0f - 0.90f * edgeW;
        float ropeR = std::min(0.32f * ampC + 0.0007f, maxRopeR) * (0.5f + 0.5f * cm.helix) * (stray ? 1.50f : 1.0f);
        float rho = ropeR * uRadLock, th = 2.0f * kPi * hash11(key ^ 0x37u);
        bool frontRoot = (f.p.z > H.C.z + 0.03f && f.scalpDist < 0.02f);
        bool flyaway = !frontRoot && grp != 1 && hash11(key ^ 0x34u) < S.flyaways * 0.05f;

        const float edgeStray = grp != 1 && L > 0.05f ? 0.0030f * (1.0f - edgeIn(f)) : 0.0f;
        const bool combed = grp >= 2 && !stray && tieStart > 0.05f && (S.ties[grp - 2].kind == TieKind::Bun || S.ties[grp - 2].kind == TieKind::Ponytail);
        CombLock lock, sub;
        if (combed) {
            const float turn = combTurn(P, grp - 2);
            const int locks = std::max(6, int(0.50f / (1.7e-3f * glm::clamp(S.clumpSizeMm, 4.0f, 30.0f))));   // around ~50 cm of head
            lock = combLock(turn, locks, 101u + uint32_t(grp)); sub = combLock(turn, locks * 3 + 1, 907u + uint32_t(grp));
        }
        float frizzA = S.frizz * 0.0010f * (0.5f + hash11(key ^ 0x35u)) * (stray ? 2.0f : 1.0f) * (1.0f - 0.85f * edgeW);
        out.resize(n);
        baseT.resize(n);
        shadeOut.resize(n, uint8_t(110));
        float phase = phC + phJ;
        float prevS = 0.0f;
        float lockShadeBase = 0.90f + 0.12f * hash11(sk + 11u);
        for (int k = 0; k < n; ++k) {
            float t = float(k) / float(n - 1);
            float sArc = t * L;
            baseT[k] = t * L;
            glm::vec3 p = P[k];
            // the first hairs do not leave the skin parallel to each other: combed together after a few centimetres
            if (edgeStray > 0.0f && k > 0 && sArc < 0.045f)
                p += vnoise3(glm::vec3(float(key % 1013) * 1.37f, float(key % 389) * 2.11f, sArc * 55.0f)) * (edgeStray * std::sin(kPi * sArc / 0.045f));
            float tt = (t - tieStart) / std::max(0.05f, 1.0f - tieStart);
            float active = (tieStart > 0.0f) ? glm::clamp(tt, 0.0f, 1.0f) : t;
            const float onset = glm::clamp(S.curlOnset, 0.0f, 0.8f);
            float curlRamp = curly ? glm::smoothstep(onset, onset + (S.flow == FlowMode::Radial ? 0.09f : 0.22f), active) : 0.0f;
            if (!Cc.empty() && active > 0.0f && !tail) {
                // Short pixie & wispy bangs taper into pointed micro-locks toward tips; curls gather smoothly
                float prof = (grp == 1 || L < 0.10f)
                           ? glm::smoothstep(0.12f, 0.90f, active)
                           : (glm::smoothstep(0.0f, 0.52f, active) * (0.58f + 0.42f * active));
                float w = cl * prof * 0.92f;
                if (cm.helix > 0.0f && !stray) w = std::max(w, cm.helix * curlRamp * (0.86f + 0.11f * cl));
                p = glm::mix(p, Cc[k], w);
            }
            // hair on its way to the tie lies in flat locks as the brush left them: each rises and sinks a little on its own, so it
            // catches the light in patches, and is dark in the grooves between. Without them it was one smooth black shell
            float groove = 1.0f;
            if (combed) {
                const float ramp = glm::smoothstep(0.004f, 0.030f, sArc) * (1.0f - glm::smoothstep(0.85f * tieStart, tieStart, t));
                const float amount = std::min(1.0f, 2.0f * S.clumping) * ramp;
                const float r = glm::length(P[k] - tieCenter_[grp - 2]);   // distance to the tie, not along the hair: layers agree
                const float wave = 0.5f + 0.5f * std::sin(2.0f * kPi * (r / (0.050f + 0.045f * lock.b) + lock.a) + 0.8f * lock.x);
                const float edge = std::abs(lock.x), subEdge = std::abs(sub.x);
                p += safeNorm(p - H.C) * (amount * (0.0020f * lock.a + 0.0012f * wave + 0.0022f * (1.0f - edge * edge)));
                groove = glm::mix(1.0f, glm::mix(1.12f, glm::mix(0.98f, 0.56f, lock.cut * (0.45f + 0.55f * wave)), glm::smoothstep(0.50f, 1.0f, edge)) * glm::mix(1.04f, glm::mix(1.0f, 0.70f, sub.cut), glm::smoothstep(0.55f, 1.0f, subEdge))
                                        * glm::mix(0.70f, 1.06f, wave) * (0.86f + 0.24f * lock.b), amount);
            }
            if (curly && active > 0.0f) {
                float irr = S.curlIrregularity;
                // Gravity-progressive pitch elongation: upper hanging curls stretch under hair weight, tips spring tighter!
                float gravStretch = (S.flow == FlowMode::Radial) ? 1.0f : (1.16f - 0.26f * active);
                float localPer = perC * gravStretch * (1.0f + irr * 0.36f * (vnoise(glm::vec3(sArc * 14.0f, float(sk % 977), 1.3f)) - 0.5f) * 2.0f);
                phase += hand * 2.0f * kPi * (sArc - prevS) / std::max(0.0015f, localPer);
                float localAmp = ampC * curlRamp * (1.0f + irr * 0.48f * (vnoise(glm::vec3(sArc * 9.0f, float(sk % 613), 7.7f)) - 0.5f))
                               * (cm.helix < 1.0f ? (1.0f + 0.35f * active) : (0.86f + 0.26f * active));
                glm::vec3 N = Fr[k][1], B = Fr[k][2], T = Fr[k][0];
                glm::vec3 a1 = N * std::cos(planeRot) + B * std::sin(planeRot);
                glm::vec3 a2 = -N * std::sin(planeRot) + B * std::cos(planeRot);
                glm::vec3 radial = a1 * (std::sin(phase) * ellip1) + a2 * (std::cos(phase) * cm.helix * ellip2);
                p += radial * localAmp;
                // Sub-lock bifurcation offset grows smoothly past the crown so locks branch organically
                float splitRamp = glm::smoothstep(0.18f, 0.72f, active);
                p += (a1 * std::cos(subAng) + a2 * std::sin(subAng)) * (subSpread * splitRamp);
                p += (a2 * std::sin(sArc * wanderF + wanderPh) + a1 * std::cos(sArc * wanderF * 0.7f + wanderPh)) * wanderA * active * (S.curlOnset > 0.0f ? curlRamp : 1.0f);
                glm::vec3 erH = safeNorm(a1 * std::sin(phase) + a2 * std::cos(phase), a1);
                glm::vec3 er = safeNorm(glm::mix(a2, erH, cm.helix), a2);
                glm::vec3 e2 = safeNorm(glm::cross(T, er), a1);
                p += (er * std::cos(th) + e2 * std::sin(th)) * rho * curlRamp;
            }
            prevS = sArc;
            if (active > 0.0f) {
                float fz = frizzA * std::pow(active, 1.5f) * ((bunStrand && !flyaway) ? (std::getenv("FBH_BUN_P9") ? 0.2f : 0.45f) : 1.0f);   // P10 X85: messier bun
                p += vnoise3(p * 45.0f + glm::vec3(float(key % 1013))) * fz * 2.0f;
                if (flyaway) {
                    glm::vec3 outv = safeNorm(p - H.C);
                    p += (outv * 0.35f + vnoise3(p * 30.0f + glm::vec3(float(key % 389)))) * (bunStrand ? 0.004f : 0.011f) * std::pow(active, 2.0f); // P9 X70: full-size bun flyaways scribbled across the coil
                }
            }
            if (grp == 0 && k > 0 && ph() && curly) {   // curls stay inside the photographed outline: pressed together above ~70 % of it
                glm::vec3 gs;
                const float sd = H.sdf(p, gs);
                const PhotoHair::Sample ps = photo_.at(p - gs * glm::clamp(sd, 0.0f, 0.12f));
                const float top = std::max(ps.height, 0.002f), soft = 0.7f * top;
                if (ps.heightW > 0.0f && sd > soft) p -= gs * (ps.heightW * (sd - soft - 0.35f * top * (1.0f - std::exp(-(sd - soft) / (0.35f * top)))));
            }
            // 3D lock/weave/crevice micro-AO (110 = 1.0 neutral)
            float sh = lockShadeBase * (0.84f + 0.20f * uRadLock);
            bool woven = false;
            if (!crestP.empty() && crestP[k] > 1.5f) {
                sh = (crestP[k] - 2.0f) * (0.92f + 0.10f * uRadLock);
                woven = true;
            } else if (!crestP.empty() && bunStrand) {
                // route over the scalp to the elastic: sleek loose hair (P8 shading)
            } else if (isBraidGroup(grp) && crestP.empty()) {
                int ti = grp - 2;
                const auto& path = braidPath_[ti];
                const auto& BFr = braidFrames_[ti];
                if (!path.empty()) {
                    int bi = std::clamp(int(t * float(path.size() - 1)), 0, int(path.size()) - 1);
                    float outDot = glm::dot(p - path[bi], BFr[bi][1]);
                    float wB = std::max(0.010f, S.ties[ti].braidWidthCm * 0.01f * 0.16f);
                    sh = glm::clamp(0.84f + 0.28f * (outDot / wB), 0.56f, 1.08f) * (0.88f + 0.14f * uRadLock);
                }
            } else if (bunStrand && t > 0.35f) {
                glm::vec3 outN = tieNormal_[grp - 2];
                float hRel = glm::dot(p - tieCenter_[grp - 2], outN) / std::max(0.02f, S.ties[grp - 2].bunRadiusCm * 0.01f);
                sh = glm::clamp(0.76f + 0.30f * hRel, 0.58f, 1.06f) * (0.86f + 0.16f * uRadLock);
            }
            if (tail && active > 0.0f)   // each lock is bright where it bulges out, dark at its sides, and the inner ones lie in shade
                sh *= glm::mix(1.0f, glm::mix(0.62f, 1.0f, tl.rim) * glm::mix(1.12f, 0.60f, glm::smoothstep(0.35f, 0.95f, std::abs(tl.x))) * (0.90f + 0.14f * tl.out), glm::smoothstep(0.0f, 0.12f, active));
            sh *= groove;
            // bit 0: point belongs to a woven plait or coiled bun (X77: only these carry the interior core)
            shadeOut[k] = uint8_t((uint8_t(glm::clamp(sh * 110.0f, 40.0f, 125.0f)) & 0xFEu) | (woven ? 1u : 0u));
            out[k] = p;
        }
        if (grp == 0 && !looseLock) {   // (a loose lock is meant to hang beside the face)
            const float hl = S.hairlineOffsetMm * 1e-3f, np = S.napeOffsetMm * 1e-3f;
            const float foreHalfW = std::max(0.036f, float(H.anat.rx) * 0.58f);
            for (int k = 1; k < n; ++k) {
                const glm::vec3& q = out[k];
                if (q.z > H.C.z + 0.042f && q.y < frontHairlineY_ && q.y > H.chinY - 0.05f && std::abs(q.x - H.C.x) < foreHalfW) {
                    glm::vec3 gs;
                    float sdSurf = H.sdf(q, gs);
                    if (sdSurf < 0.014f && H.scalpDist(q - gs * sdSurf, gs, hl, np, ph()) < -0.014f) {
                        if (k < 3) { out.clear(); baseT.clear(); shadeOut.clear(); return; }
                        out.resize(k); baseT.resize(k); shadeOut.resize(k);
                        n = k;
                        break;
                    }
                }
            }
        }
        // short and afro styles: a strand ends where it would lie on bare skin beyond the hairline or in front of the ear
        if (grp == 0 && curly && edgeShort() > 0.5f) {
            const float hl = S.hairlineOffsetMm * 1e-3f, np = S.napeOffsetMm * 1e-3f;
            for (int k = 1; k < n; ++k) {
                glm::vec3 gs;
                const float sd = H.sdf(out[k], gs);
                if (sd > 0.012f || H.scalpDist(out[k] - gs * sd, gs, hl, np, ph()) > -0.0012f - 0.35f * std::max(0.0f, sd)) continue;
                if (k < 3) { out.clear(); baseT.clear(); shadeOut.clear(); return; }
                out.resize(k); baseT.resize(k); shadeOut.resize(k);
                n = k;
                break;
            }
        }
        // Simplify first, then enforce exact outer-ear pinna clearance + exact multi-res SDF surface clearance
        std::vector<int> keep;
        bool hasBraidOrBun = false;
        for (const auto& ts : S.ties) if (ts.kind != TieKind::Ponytail) hasBraidOrBun = true;
        float dpTolMm = G.simplifyTolMm;
        if (S.curlPattern >= 3.0f) dpTolMm = std::max(dpTolMm, 0.28f);
        else if (hasBraidOrBun) dpTolMm = std::max(dpTolMm, 0.26f);
        if (looseLock) dpTolMm = std::min(dpTolMm, 0.05f);
        simplifyDP(out, dpTolMm * 1e-3f, keep);
        if (keep.size() < out.size()) {
            std::vector<glm::vec3> o2; std::vector<float> t2; std::vector<uint8_t> s2;
            o2.reserve(keep.size()); t2.reserve(keep.size()); s2.reserve(keep.size());
            for (int i : keep) { o2.push_back(out[i]); t2.push_back(baseT[i]); s2.push_back(shadeOut[i]); }
            out.swap(o2); baseT.swap(t2); shadeOut.swap(s2);
            n = int(out.size());
        }
        const bool exposeEars = (!S.ties.empty() || S.tuckBehindEars || S.flow == FlowMode::Radial || S.lengthSideCm < 8.0f);
        auto projectOutsideExact = [&](glm::vec3& pt, float targetClr, const glm::vec3* prev = nullptr) {
            for (int it = 0; it < 6; ++it) {
                glm::vec3 g(0.0f, 1.0f, 0.0f);
                float sd = H.sdfExact(pt, g);
                if (sd >= targetClr) break;
                if (glm::length(g) < 0.5f) g = safeNorm(pt - H.C, glm::vec3(0, 1, 0));
                pt += g * (targetClr + 0.0002f - sd);
            }
            // P11: in the concave crease between the clipped neck mesh and a body capsule the pushes alternate between the
            // two solids; if still inside, back along the strand to the (already cleared) previous point
            glm::vec3 g;
            if (prev && H.sdfExact(pt, g) < 0.0f && H.sdfExact(*prev, g) >= targetClr) {
                float lo = 0.0f, hi = 1.0f;
                for (int it = 0; it < 8; ++it) {
                    float mid = 0.5f * (lo + hi);
                    if (H.sdfExact(glm::mix(*prev, pt, mid), g) >= targetClr) lo = mid; else hi = mid;
                }
                pt = glm::mix(*prev, pt, lo);
            }
        };
        for (int k = 1; k < n; ++k) projectOutsideExact(out[k], 0.0014f, &out[k - 1]);
        if (exposeEars && n >= 2) {
            std::vector<v5h7::Vec3> vp(n);
            for (int k = 0; k < n; ++k) vp[k] = toV(out[k]);
            if (v5h7::smoothClearStrandFromOuterEar(H.bvh, H.anat, vp, !S.ties.empty(), true)) {
                for (int k = 1; k < n; ++k) out[k] = toGlm(vp[k]);
            }
            for (int pass = 0; pass < 3; ++pass) {
                for (int k = 1; k < n; ++k) {
                    if (!H.anat.segmentEntersOuterEarPinna(toV(out[k - 1]), toV(out[k]), true)) continue;
                    const auto& e = (out[k].x >= H.C.x) ? H.anat.earL : H.anat.earR;
                    if (!e.valid) continue;
                    glm::vec3 ec = toGlm(e.center);
                    float ry = float(e.ry * 1.10), rz = float(e.rz * 1.10);
                    for (int idxPt : {k - 1, k}) {
                        if (idxPt == 0) continue;
                        glm::vec3& q = out[idxPt];
                        float dy = (q.y - ec.y) / ry, dz = (q.z - ec.z) / rz;
                        float r = std::sqrt(dy * dy + dz * dz);
                        if (r < 1.12f) {
                            if (r > 1e-4f) {
                                q.y = ec.y + (dy / r) * ry * 1.12f;
                                q.z = ec.z + (dz / r) * rz * 1.12f;
                            } else {
                                q.y = float(e.bmax.y + 0.004);
                            }
                        }
                        projectOutsideExact(q, 0.0014f);
                    }
                }
            }
            // If a strand rooted right on the ear crease still crosses the outer ear silhouette, trim before the ear
            for (int k = 1; k < n; ++k) {
                if (H.anat.segmentEntersOuterEarPinna(toV(out[k - 1]), toV(out[k]), true) ||
                    glm::length(out[k] - out[k - 1]) > 0.022f) {
                    if (k < 2) { out.clear(); baseT.clear(); shadeOut.clear(); return; }
                    out.resize(k); baseT.resize(k); shadeOut.resize(k); n = k;
                    break;
                }
            }
        }
        for (int k = 1; k < n; ++k) projectOutsideExact(out[k], 0.0014f, &out[k - 1]);
        // Ear bowl: on styles that expose the ears no hair lies on the auricle itself (the rim-zone test above
        // does not see strands lying in the concha). Loose strands end before the ear; tied strands are lifted over it.
        if (exposeEars) {
            auto inBowl = [&](const glm::vec3& q, const v5h7::EarEnvelope*& eo) {
                eo = (q.x >= H.C.x) ? &H.anat.earL : &H.anat.earR;
                return H.onAuricle(q, 0.004f);
            };
            int pushLo = n, pushHi = -1;
            for (int k = 1; k < n; ++k) {
                const v5h7::EarEnvelope* e = nullptr;
                if (!inBowl(out[k], e)) continue;
                if (grp < 2) {
                    if (k < 3) { out.clear(); baseT.clear(); shadeOut.clear(); return; }
                    out.resize(k); baseT.resize(k); shadeOut.resize(k); n = k;
                    break;
                }
                // tied strands leave the silhouette by its nearest edge (over the top, or behind the ear)
                if (!H.earMaskPushOut(out[k], 0.0045f)) out[k].y = std::max(out[k].y, float(e->bmax.y) + 0.004f);
                projectOutsideExact(out[k], 0.0014f);
                pushLo = std::min(pushLo, k); pushHi = std::max(pushHi, k);
            }
            if (pushHi >= pushLo) {
                int lo = std::max(1, pushLo - 3), hi = std::min(n - 2, pushHi + 3);
                for (int it = 0; it < 6; ++it) {
                    std::vector<glm::vec3> prev(out.begin(), out.begin() + n);
                    for (int k = lo; k <= hi; ++k) out[k] = 0.5f * prev[k] + 0.25f * (prev[k - 1] + prev[k + 1]);
                    for (int k = lo; k <= hi; ++k) {
                        const v5h7::EarEnvelope* e = nullptr;
                        if (inBowl(out[k], e)) H.earMaskPushOut(out[k], 0.0045f);
                        projectOutsideExact(out[k], 0.0014f);
                    }
                }
            }
        }
        // the surface projection above can push a tip back over the helix: trim again after it
        if (exposeEars) {
            for (int k = 1; k < n; ++k) {
                if (H.anat.segmentEntersOuterEarPinna(toV(out[k - 1]), toV(out[k]), true) ||
                    glm::length(out[k] - out[k - 1]) > 0.022f) {
                    if (k < 2) { out.clear(); baseT.clear(); shadeOut.clear(); return; }
                    out.resize(k); baseT.resize(k); shadeOut.resize(k);
                    break;
                }
            }
        }
    }

    // A blunt-cut mass hangs as one rounded shell. Hair that passes a prominent ear falls at the ear's lateral
    // extent while the back hugs the neck, leaving concave dips ("headphone" flaps). Per 1 cm height slice the
    // outer radius around the head axis is closed (circular max-filter, then blur) and the hair is pushed
    // outward to it; inner layers follow proportionally so layering is kept. Outward only; the face sector and
    // the ear itself are left alone.
    void regularizeSilhouette(std::vector<std::vector<glm::vec3>>& fin, const std::vector<int>& grp) const { // fin: base centre lines
        const int NA = 72;
        const float yTop = H.C.y - 0.005f, yBot = H.chinY - 0.08f, dy = 0.01f;
        const int NY = std::max(1, int((yTop - yBot) / dy) + 1);
        const glm::vec2 ax(H.C.x, H.C.z - 0.012f);
        auto binOf = [&](const glm::vec3& p, int& ia, int& iy, float& r) {
            glm::vec2 d(p.x - ax.x, p.z - ax.y);
            r = glm::length(d);
            float th = std::atan2(d.x, d.y); // 0 = face
            ia = (int(std::floor((th + kPi) / (2.0f * kPi) * NA)) % NA + NA) % NA;
            iy = int((yTop - p.y) / dy);
            return p.y <= yTop && p.y >= yBot && iy >= 0 && iy < NY;
        };
        std::vector<std::vector<float>> rs(size_t(NA) * NY);
        for (size_t i = 0; i < fin.size(); ++i) {
            if (grp[i] != 0) continue;
            for (const auto& p : fin[i]) { int ia, iy; float r; if (binOf(p, ia, iy, r)) rs[size_t(iy) * NA + ia].push_back(r); }
        }
        std::vector<float> rOut(size_t(NA) * NY, 0.0f), target(size_t(NA) * NY, 0.0f);
        for (size_t b = 0; b < rs.size(); ++b) {
            auto& v = rs[b];
            if (v.size() < 6) continue;
            size_t k = size_t(0.95f * float(v.size() - 1));
            std::nth_element(v.begin(), v.begin() + long(k), v.end());
            rOut[b] = v[k];
        }
        const int halfMax = 3, halfBlur = 4; // +-15 deg closing (+-25 deg pushed the hair behind the ears out into lobes), +-20 deg smoothing
        for (int iy = 0; iy < NY; ++iy) {
            std::vector<float> mx(NA, 0.0f);
            for (int a = 0; a < NA; ++a)
                for (int o = -halfMax; o <= halfMax; ++o) mx[a] = std::max(mx[a], rOut[size_t(iy) * NA + (a + o + NA) % NA]);
            for (int a = 0; a < NA; ++a) {
                if (rOut[size_t(iy) * NA + a] <= 0.0f) continue; // no hair here (face opening, nape gap): leave it
                float acc = 0.0f;
                for (int o = -halfBlur; o <= halfBlur; ++o) acc += mx[(a + o + NA) % NA];
                target[size_t(iy) * NA + a] = std::max(rOut[size_t(iy) * NA + a], acc / float(2 * halfBlur + 1));
            }
        }
        // displacement field (target - outer radius), blurred over +-2 cm in height and sampled bilinearly so a
        // strand crossing bins moves smoothly (piecewise-constant bins kinked the lengths)
        std::vector<float> dz(size_t(NA) * NY, 0.0f), dzb(size_t(NA) * NY, 0.0f);
        for (size_t b = 0; b < dz.size(); ++b) if (rOut[b] > 0.0f) dz[b] = target[b] - rOut[b];
        for (int iy = 0; iy < NY; ++iy)
            for (int a = 0; a < NA; ++a) {
                float acc = 0.0f, wsum = 0.0f;
                for (int o = -2; o <= 2; ++o) {
                    int y2 = iy + o;
                    if (y2 < 0 || y2 >= NY) continue;
                    float w = 3.0f - float(std::abs(o));
                    acc += w * dz[size_t(y2) * NA + a]; wsum += w;
                }
                dzb[size_t(iy) * NA + a] = acc / wsum;
            }
        auto field = [&](float th, float y, float& ro) {
            float fa = (th + kPi) / (2.0f * kPi) * float(NA) - 0.5f;
            float fy = (yTop - y) / dy - 0.5f;
            int a0 = int(std::floor(fa)), y0 = std::clamp(int(std::floor(fy)), 0, NY - 1), y1 = std::min(y0 + 1, NY - 1);
            float ta = fa - float(a0), ty = glm::clamp(fy - float(y0), 0.0f, 1.0f);
            int a1 = ((a0 + 1) % NA + NA) % NA; a0 = (a0 % NA + NA) % NA;
            auto at = [&](const std::vector<float>& v, int yy, int aa) { return v[size_t(yy) * NA + aa]; };
            float d = glm::mix(glm::mix(at(dzb, y0, a0), at(dzb, y0, a1), ta), glm::mix(at(dzb, y1, a0), at(dzb, y1, a1), ta), ty);
            ro = glm::mix(glm::mix(at(rOut, y0, a0), at(rOut, y0, a1), ta), glm::mix(at(rOut, y1, a0), at(rOut, y1, a1), ta), ty);
            return d;
        };
        const float fadeY = H.C.y - 0.025f;
        for (size_t i = 0; i < fin.size(); ++i) {
            if (grp[i] != 0) continue;
            for (auto& p : fin[i]) {
                int ia, iy; float r;
                if (!binOf(p, ia, iy, r) || r < 1e-4f) continue;
                float thS = std::atan2(p.x - ax.x, p.z - ax.y);
                float th = std::abs(thS);
                if (H.anat.inOuterEarPinnaOccludingZone(toV(p), true)) continue;
                float ro = 0.0f;
                float d = field(thS, p.y, ro);
                if (ro <= 0.0f || d <= 1e-4f) continue;
                // the outer 2 cm move as one layer (keeps its thickness); deeper hair follows less;
                // fades out toward the face sector
                float layer = 1.0f - glm::smoothstep(0.020f, 0.035f, ro - r);
                float push = d * layer * glm::smoothstep(yTop, fadeY, p.y) * glm::smoothstep(glm::radians(45.0f), glm::radians(65.0f), th);
                glm::vec2 rd = glm::normalize(glm::vec2(p.x - ax.x, p.z - ax.y));
                p.x += rd.x * push; p.z += rd.y * push;
            }
        }
    }

    // Baby hairs: short, fine, combed along the hairline flow (never down onto the face or across the ear pinna).
    // 1 for hair longer than ~11 cm at the top and sides, down to 0.15 for a buzz cut: scales the count, length and
    // waywardness of the hairline baby hairs (long, wayward ones looked like a curly fringe on a 1 cm crop)
    float vellusShortness() const {
        return std::clamp((std::min(S.lengthTopCm, S.lengthSideCm) - 1.0f) / 10.0f, 0.15f, 1.0f);
    }
    void growVellus(const ScalpPoint& f, uint32_t key, std::vector<glm::vec3>& out, std::vector<float>& t) const {
        const float k = vellusShortness();
        float L = (0.003f + 0.011f * hash11(key ^ 1u)) * (0.4f + 0.6f * k);
        glm::vec3 fl = flowDir(f.p, f.n, 0);
        glm::vec3 inward = safeNorm(projT(H.C + glm::vec3(0, 0.08f, -0.04f) - f.p, f.n), fl);
        glm::vec3 dir = safeNorm(fl * (0.5f + 0.8f * (1.0f - k)) + inward * 0.6f * k + f.n * 0.25f + vnoise3(f.p * 200.0f) * (0.15f + 0.35f * k));
        int n = 5;
        glm::vec3 p = f.p + f.n * 0.0005f;
        out.clear(); t.clear();
        if (H.anat.inOuterEarPinnaOccludingZone(toV(p), true) || H.onAuricle(p, 0.004f)) return;
        for (int k = 0; k < n; ++k) {
            if (k > 0) {
                for (int it = 0; it < 5; ++it) {
                    glm::vec3 g(0, 1, 0);
                    float sd = H.sdfExact(p, g);
                    if (sd >= 0.0012f) break;
                    if (glm::length(g) < 0.5f) g = safeNorm(p - H.C, glm::vec3(0, 1, 0));
                    p += g * (0.0013f - sd);
                }
                if (H.anat.segmentEntersOuterEarPinna(toV(out.back()), toV(p), true) || H.onAuricle(p, 0.004f)) break;
            }
            out.push_back(p);
            t.push_back(0.0f);
            dir = safeNorm(dir + vnoise3(p * 160.0f + glm::vec3(float(key % 97))) * (0.1f + 0.10f * k));
            p += dir * (L / float(n - 1));
        }
    }

    // Poisson-like subset per group; every follicle gets the nearest guide of its group.
    std::vector<int> pickPoisson(const std::vector<ScalpPoint>& fol, const std::vector<int>& grp, int nTarget, std::mt19937& rng) const {
        size_t n = fol.size();
        std::vector<int> order(n);
        std::iota(order.begin(), order.end(), 0);
        std::shuffle(order.begin(), order.end(), rng);
        // radius from scalp area estimate: area ~ n_samples spacing
        double area = 0.0;
        for (const auto& t : H.bvh.tris) if (t.region == 0) {
            glm::vec3 c = toGlm(t.cent);
            if (H.scalpDist(c, toGlm(t.fnorm), S.hairlineOffsetMm * 1e-3f, S.napeOffsetMm * 1e-3f, ph()) > 0 &&
                glm::dot(toGlm(t.fnorm), glm::normalize(c - H.C)) > 0.15f) area += t.area;
        }
        float r = float(std::sqrt(area / std::max(1, nTarget)) * 0.92);
        float cell = r;
        auto key = [&](const glm::vec3& p) {
            glm::ivec3 c = glm::ivec3(glm::floor(p / cell));
            return ((long long)(c.x + 1024) << 42) | ((long long)(c.y + 1024) << 21) | (long long)(c.z + 1024);
        };
        std::unordered_map<long long, std::vector<int>> grid;
        std::vector<int> chosen;
        for (int i : order) {
            glm::ivec3 c = glm::ivec3(glm::floor(fol[i].p / cell));
            bool ok = true;
            for (int dz = -1; dz <= 1 && ok; ++dz) for (int dy = -1; dy <= 1 && ok; ++dy) for (int dx = -1; dx <= 1 && ok; ++dx) {
                glm::ivec3 cc = c + glm::ivec3(dx, dy, dz);
                long long k = ((long long)(cc.x + 1024) << 42) | ((long long)(cc.y + 1024) << 21) | (long long)(cc.z + 1024);
                auto it = grid.find(k);
                if (it == grid.end()) continue;
                for (int j : it->second) if (grp[j] == grp[i] && glm::length(fol[j].p - fol[i].p) < r) { ok = false; break; }
            }
            if (ok) { chosen.push_back(i); grid[key(fol[i].p)].push_back(i); }
        }
        // nearest chosen guide per follicle (same group), search growing rings
        std::vector<int> guideOf(n, -1);
        #pragma omp parallel for schedule(static)
        for (int i = 0; i < (int)n; ++i) {
            glm::ivec3 c = glm::ivec3(glm::floor(fol[i].p / cell));
            float bd = 1e9f; int best = -1;
            for (int ring = 1; ring <= 4 && best < 0; ++ring)
                for (int dz = -ring; dz <= ring; ++dz) for (int dy = -ring; dy <= ring; ++dy) for (int dx = -ring; dx <= ring; ++dx) {
                    glm::ivec3 cc = c + glm::ivec3(dx, dy, dz);
                    long long k = ((long long)(cc.x + 1024) << 42) | ((long long)(cc.y + 1024) << 21) | (long long)(cc.z + 1024);
                    auto it = grid.find(k);
                    if (it == grid.end()) continue;
                    for (int j : it->second) {
                        if (grp[j] != grp[i]) continue;
                        float d = glm::length(fol[j].p - fol[i].p);
                        if (d < bd) { bd = d; best = j; }
                    }
                }
            guideOf[i] = best;
        }
        return guideOf;
    }

    void guidePhysics(int grp, const std::vector<glm::vec3>& rs, int& pinned, float& stiff, float& localStiff) const {
        int M = int(rs.size());
        float curl = glm::clamp((S.curlPattern - 1.0f) / 3.0f, 0.0f, 1.0f);
        pinned = 2;
        // styling stiffness: strong enough that the groom is close to a gravity equilibrium (small settle sag)
        stiff = 0.14f + 0.16f * curl + 0.08f * glm::clamp(S.stiffnessCm / 10.0f, 0.0f, 1.0f);
        localStiff = 0.55f + 0.3f * curl;
        if (S.flow == FlowMode::Radial) { stiff = 0.35f; localStiff = 0.9f; }
        if (grp >= 2) {
            const auto& t = S.ties[grp - 2];
            glm::vec3 A = tieCenter_[grp - 2];
            int kk = 0; float bd = 1e9f;
            for (int k = 0; k < M; ++k) { float d = glm::length(rs[k] - A); if (d < bd) { bd = d; kk = k; } }
            pinned = std::max(2, kk + 1);
            if (t.kind == TieKind::Bun) {
                // Pin up to the elastic base so the coiled bun exhibits subtle damped inertial motion instead of freezing rigidly!
                pinned = std::max(2, kk);
                stiff = 0.72f;
                localStiff = 0.94f;
            }
            if (t.kind == TieKind::ScalpBraid) {
                // the scalp section of the braid is attached; the hanging tail swings coherently as one woven plait
                const auto& path = braidPath_[grp - 2];
                glm::vec3 E = path[std::min(path.size() - 1, size_t(braidScalpFrac_[grp - 2] * float(path.size() - 1)))];
                int ke = 0; bd = 1e9f;
                for (int k = 0; k < M; ++k) { float d = glm::length(rs[k] - E); if (d < bd) { bd = d; ke = k; } }
                pinned = std::max(2, ke);
                stiff = 0.26f; localStiff = 0.92f;
            }
            if (t.kind == TieKind::Braid) { stiff = 0.22f; localStiff = 0.92f; }
        }
    }

    // Hair base on the scalp: skin triangles inside the hairline, offset outward, with 1-level adaptive boundary refinement.
    // Gathered hair stands off the head as photographed, but its dark base lay on the skin: over the crest of the head the
    // background shone through between the two. The base follows just under the lowest hairs, flat at every edge.
    float baseLift(const glm::vec3& p, float sd, int grp) const {
        if (!ph() || grp < 2 || size_t(grp - 2) >= tieCenter_.size() || S.ties[size_t(grp - 2)].kind == TieKind::ScalpBraid) return 0.0f;
        const PhotoHair::Sample ps = photo_.at(p);
        float w = ps.heightW * glm::smoothstep(0.012f, 0.035f, sd) * glm::smoothstep(0.006f, 0.030f, H.earMaskDist(p, true));
        if (hasPartLine(S)) w *= std::max(glm::smoothstep(0.004f, 0.022f, std::abs(p.x - partX())), glm::smoothstep(H.C.y + 0.060f, H.C.y + 0.025f, p.y));
        w *= glm::smoothstep(0.0f, 1.5f * ps.height + 0.012f, glm::length(tieCenter_[size_t(grp - 2)] - p) - tieRad_[size_t(grp - 2)]);
        return 0.40f * ps.height * w;
    }
    void buildScalpBase(Groom& out) const {
        float hl = S.hairlineOffsetMm * 1e-3f, np = S.napeOffsetMm * 1e-3f;
        const int nOrig = int(H.bvh.V.size());
        struct MidPt { glm::vec3 p, n; };
        std::vector<MidPt> mids;
        auto edgeKeySigned = [](int a, int b) -> uint64_t {
            uint32_t lo = uint32_t(std::min(a, b)), hi = uint32_t(std::max(a, b));
            return (uint64_t(lo) << 32) | uint64_t(hi);
        };
        auto posOf = [&](int vi) -> glm::vec3 {
            return vi < nOrig ? toGlm(H.bvh.V[vi]) : mids[size_t(vi - nOrig)].p;
        };
        auto nrmOf = [&](int vi) -> glm::vec3 {
            return vi < nOrig ? toGlm(H.bvh.vnorm[vi]) : mids[size_t(vi - nOrig)].n;
        };

        std::unordered_map<int, uint32_t> remap;
        auto vtx = [&](int vi) -> uint32_t {
            auto it = remap.find(vi);
            if (it != remap.end()) return it->second;
            glm::vec3 p = posOf(vi);
            glm::vec3 n = nrmOf(vi);
            float sd = H.scalpDist(p, n, hl, np, ph());
            uint32_t id = uint32_t(out.scalpPos.size());
            ScalpPoint sp{p, n, sd};
            int grp = classify(sp);
            out.scalpPos.push_back(p + n * (0.00035f + baseLift(p, sd, grp)));
            out.scalpNrm.push_back(n);
            glm::vec3 fl = flowDir(p, n, grp);
            if (sd < 0.014f) {
                glm::vec3 t1 = safeNorm(glm::cross(n, std::abs(n.y) < 0.9f ? glm::vec3(0, 1, 0) : glm::vec3(1, 0, 0)), glm::vec3(1, 0, 0));
                glm::vec3 t2 = glm::cross(n, t1);
                const float h = 0.0015f;
                glm::vec3 gsd = t1 * (H.scalpDist(p + t1 * h, n, hl, np, ph()) - H.scalpDist(p - t1 * h, n, hl, np, ph())) +
                                t2 * (H.scalpDist(p + t2 * h, n, hl, np, ph()) - H.scalpDist(p - t2 * h, n, hl, np, ph()));
                if (glm::length(gsd) > 1e-6f) {
                    glm::vec3 outDir = -glm::normalize(gsd);
                    if (glm::dot(outDir, fl) < 0.0f) outDir = -outDir;
                    float w = 1.0f - glm::smoothstep(0.0f, 0.014f, sd);
                    fl = safeNorm(glm::mix(fl, outDir, 0.85f * w), fl);
                }
            }
            out.scalpFlow.push_back(fl);
            float aux = glm::smoothstep(0.002f, 0.015f, H.earMaskDist(p, true));
            if (S.flow == FlowMode::Radial) aux *= 0.85f;
            out.scalpAlpha.push_back(glm::smoothstep(-0.002f, 0.010f, sd) * aux);
            out.scalpSd.push_back(sd);
            out.scalpAux.push_back(aux);
            remap[vi] = id;
            return id;
        };

        struct CoarseTri { int i0, i1, i2; };
        std::vector<CoarseTri> coarseTris;
        std::unordered_map<uint64_t, int> splitMid;
        for (const auto& t : H.bvh.tris) {
            if (t.region != 0) continue;
            glm::vec3 c = toGlm(t.cent);
            glm::vec3 fn = toGlm(t.fnorm);
            if (c.y < H.C.y - 0.200f) continue;   // below any nape line: the hairline distance decides, not a height
            if (glm::dot(fn, glm::normalize(c - H.C)) < 0.05f) continue;
            float sdC = H.scalpDist(c, fn, hl, np, ph());
            if (sdC < -0.026f) continue;
            float emC = H.earMaskDist(c, true);
            coarseTris.push_back({int(t.i0), int(t.i1), int(t.i2)});
            if (sdC < 0.024f || emC < 0.024f) {
                splitMid[edgeKeySigned(t.i0, t.i1)] = -1;
                splitMid[edgeKeySigned(t.i1, t.i2)] = -1;
                splitMid[edgeKeySigned(t.i2, t.i0)] = -1;
            }
        }
        auto getMid = [&](int a, int b) -> int {
            auto it = splitMid.find(edgeKeySigned(a, b));
            if (it == splitMid.end()) return -1;
            if (it->second >= 0) return it->second;
            int id = nOrig + int(mids.size());
            mids.push_back({
                0.5f * (toGlm(H.bvh.V[a]) + toGlm(H.bvh.V[b])),
                safeNorm(toGlm(H.bvh.vnorm[a]) + toGlm(H.bvh.vnorm[b]), glm::vec3(0, 1, 0))
            });
            it->second = id;
            return id;
        };

        const size_t baseVtx = out.scalpPos.size();
        const size_t baseTriIdx = out.scalpIdx.size();
        auto emitSub = [&](int a, int b, int c) {
            glm::vec3 pa = posOf(a), pb = posOf(b), pc = posOf(c);
            glm::vec3 cent = (pa + pb + pc) * (1.0f / 3.0f);
            if (cent.y < H.C.y - 0.195f) return;
            glm::vec3 fn = safeNorm(glm::cross(pb - pa, pc - pa), glm::vec3(0, 1, 0));
            if (glm::dot(fn, glm::normalize(cent - H.C)) < 0.1f) return;
            if (H.scalpDist(cent, fn, hl, np, ph()) < -0.016f) return;
            if (H.onAuricle(pa, 0.0012f) || H.onAuricle(pb, 0.0012f) || H.onAuricle(pc, 0.0012f)) return;
            if (H.earMaskDist(cent, true) < 0.0012f) return;
            out.scalpIdx.push_back(vtx(a));
            out.scalpIdx.push_back(vtx(b));
            out.scalpIdx.push_back(vtx(c));
        };

        for (const auto& ct : coarseTris) {
            int m01 = getMid(ct.i0, ct.i1);
            int m12 = getMid(ct.i1, ct.i2);
            int m20 = getMid(ct.i2, ct.i0);
            int nSplit = (m01 >= 0 ? 1 : 0) + (m12 >= 0 ? 1 : 0) + (m20 >= 0 ? 1 : 0);
            if (nSplit == 0) {
                emitSub(ct.i0, ct.i1, ct.i2);
            } else if (nSplit == 3) {
                emitSub(ct.i0, m01, m20);
                emitSub(m01, ct.i1, m12);
                emitSub(m20, m12, ct.i2);
                emitSub(m01, m12, m20);
            } else if (nSplit == 1) {
                int a = ct.i0, b = ct.i1, c = ct.i2, mab = m01;
                if (m12 >= 0) { a = ct.i1; b = ct.i2; c = ct.i0; mab = m12; }
                else if (m20 >= 0) { a = ct.i2; b = ct.i0; c = ct.i1; mab = m20; }
                emitSub(a, mab, c);
                emitSub(mab, b, c);
            } else {
                // Rotate so the single unsplit edge is (b, c)
                int a = ct.i0, b = ct.i1, c = ct.i2, mab = m01, mca = m20;
                if (m01 < 0) { a = ct.i2; b = ct.i0; c = ct.i1; mab = m20; mca = m12; }
                else if (m20 < 0) { a = ct.i1; b = ct.i2; c = ct.i0; mab = m12; mca = m01; }
                emitSub(a, mab, mca);
                float d1 = glm::dot(posOf(mab) - posOf(c), posOf(mab) - posOf(c));
                float d2 = glm::dot(posOf(mca) - posOf(b), posOf(mca) - posOf(b));
                if (d1 <= d2) {
                    emitSub(mab, b, c);
                    emitSub(mab, c, mca);
                } else {
                    emitSub(mab, b, mca);
                    emitSub(b, c, mca);
                }
            }
        }
        // Topological boundary fade: any vertex on a naked boundary edge (e.g. next to dropped ear triangles)
        // must taper smoothly down to follicle fade-out instead of terminating abruptly at alpha=1.
        std::unordered_map<uint64_t, int> edgeCounts;
        edgeCounts.reserve((out.scalpIdx.size() - baseTriIdx));
        auto edgeKey = [](uint32_t a, uint32_t b) -> uint64_t {
            uint32_t lo = std::min(a, b), hi = std::max(a, b);
            return (uint64_t(lo) << 32) | uint64_t(hi);
        };
        for (size_t i = baseTriIdx; i + 2 < out.scalpIdx.size(); i += 3) {
            uint32_t i0 = out.scalpIdx[i], i1 = out.scalpIdx[i + 1], i2 = out.scalpIdx[i + 2];
            edgeCounts[edgeKey(i0, i1)]++;
            edgeCounts[edgeKey(i1, i2)]++;
            edgeCounts[edgeKey(i2, i0)]++;
        }
        std::vector<uint8_t> isBoundary(out.scalpPos.size(), 0);
        for (const auto& kv : edgeCounts) {
            if (kv.second == 1) {
                isBoundary[uint32_t(kv.first >> 32)] = 1;
                isBoundary[uint32_t(kv.first & 0xffffffffu)] = 1;
            }
        }
        for (size_t vi = baseVtx; vi < out.scalpPos.size(); ++vi) {
            if (isBoundary[vi] && out.scalpSd[vi] > 0.002f) {
                out.scalpSd[vi] = std::min(out.scalpSd[vi], -0.0050f);
                out.scalpAux[vi] = 0.0f;
                out.scalpAlpha[vi] = 0.0f;
            }
        }
    }
};

inline Groom generateGroom(const HeadModel& head, const StyleSpec& spec, const GroomSettings& gs) {
    Groomer g(head, spec, gs);
    return g.run();
}

} // namespace fbh
