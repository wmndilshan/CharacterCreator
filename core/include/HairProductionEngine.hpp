#pragma once
// ============================================================================
// FaceBuilder V5.HAIR.7 — Anatomical Temple/Ear Continuity, Validated .sdf7
// Sidecar Cache, Zero-Collision Sphere-Tangent Physics & 9-Anatomy Hair Engine
// ============================================================================
#include "HairSimRuntime.hpp"

#include <iomanip>
#include <iostream>
#include <random>

namespace v5h7 {

// ============================================================================
// V5.HAIR.7 Anatomical Hairline Signed Distance (Temple + Supra-Auricular Fix!)
// Anchors the temporal and supra-auricular boundary directly to the detected ear
// envelope (`ear.bmax.y`, `ear.center.y`, `ear.bmax.z`) instead of cutting a
// high horizontal line at `a.C.y - 0.006` (which left a 20mm bald notch above
// the ear and exposed the legacy temple UV triangle in V5.2..V5.6!).
// ============================================================================
static double hairlineSignedDist(const Vec3& p, const Vec3& n, const HeadAnatomy& a, bool pixieMode) {
    if (p.y < a.C.y - 0.132) return -0.05;
    double ax = std::abs(p.x - a.C.x);
    double dz = p.z - a.C.z;
    double dy = p.y - a.C.y;
    double nx = ax / std::max(0.045, a.rx);

    double microWave = (noise3D(p * 65.0) - 0.5) * 0.0030
                     + (noise3D(p * 180.0 + Vec3{7.1, 3.3, 9.7}) - 0.5) * 0.0015;

    // 1. Natural feminine forehead hairline arch
    double widow = 0.0026 * std::exp(-(nx / 0.17) * (nx / 0.17));
    double templeRecess = 0.0040 * std::exp(-std::pow((nx - 0.58) / 0.22, 2.0));
    double archDrop = 0.026 * smoothstep(0.32, 0.94, nx);
    double foreheadY = (a.C.y + 0.041 - widow + templeRecess) - archDrop + microWave;
    double frontWeight = smoothstep(0.018, 0.052, dz);
    // (the forehead limit must vanish behind the ears: with +0.075 it still cut the occipital hairline ~35 mm below
    // the head centre, leaving a bare nape on every style; the nape term below sets the real lower boundary there.
    // In front of the ears it keeps its old reach: lowering it there grew hair on the skin over the jaw joint,
    // which the jaw rig deforms through the fixed roots)
    const EarEnvelope& earF = (p.x >= a.C.x) ? a.earL : a.earR;
    double behindEar = smoothstep(earF.bmin.z + 0.004, earF.bmin.z - 0.010, p.z);
    double dForehead = (p.y - foreheadY) + (1.0 - frontWeight) * (0.075 + 0.175 * behindEar);

    const EarEnvelope& ear = (p.x >= a.C.x) ? a.earL : a.earR;

    // 2. Smooth C1 frontotemporal -> pre-auricular sideburn anterior limit (continuous transition above/ahead of auricle)
    double templeZLimit = (ear.bmax.z + 0.018) + 0.048 * smoothstep(ear.bmax.y - 0.008, a.C.y + 0.030, p.y) + microWave * 0.6;
    double templeXMask = smoothstep(a.rx * 0.48, a.rx * 0.64, ax);
    double templeYMask = 1.0 - smoothstep(a.C.y + 0.018, a.C.y + 0.048, p.y);
    double templeMask = templeXMask * templeYMask;
    double dZTemple = (1.0 - templeMask) * 0.06 + templeMask * (templeZLimit - p.z);
    double zFrontCap = a.C.z + 0.096 - 0.024 * smoothstep(0.35, 0.95, nx);
    double dZFront = (zFrontCap - p.z) + smoothstep(a.C.y + 0.042, a.C.y + 0.072, p.y) * 0.032;

    // 3. Smooth C1 elliptical ear-pinna exclusion (no sharp rectangular corner cutting into supra-auricular temple!)
    double earEll = std::sqrt(std::pow((p.y - ear.center.y) / std::max(0.016, ear.ry * 1.02), 2.0) +
                              std::pow((p.z - ear.center.z) / std::max(0.011, ear.rz * 1.02), 2.0));
    double earLatMask = smoothstep(ear.rootLatX - 0.007, ear.rootLatX + 0.002, ax);
    double dEar = 0.05 * (1.0 - earLatMask) + ((earEll - 1.02) * 0.026) * earLatMask;

    // 4. Sideburn & cheek floor (anterior to tragus, hair tapers cleanly; posterior to ear center, continues down to low nape!)
    double sideburnFloorY = ear.center.y - (pixieMode ? 0.014 : 0.008) + microWave * 0.5;
    double antBlend = smoothstep(ear.center.z - 0.002, ear.bmax.z + 0.008, p.z);
    // (the floor runs back to the ear's posterior edge: gated at the ear centre, the skin under the earlobe -
    // jaw angle / upper neck - became hair-bearing once the occipital cut was fixed)
    double dCheek = (p.z > ear.bmin.z + 0.004) ? ((p.y - sideburnFloorY) + (1.0 - antBlend) * 0.075) : 0.06;

    // 5. Natural low occipital & retro-auricular mastoid nape hairline (reaches below earlobe behind the ear)
    double napeBaseY = ear.bmin.y - 0.022; // ~2 cm below the earlobe (C.y - 0.122 reached onto the neck; it was
                                           // never active before the smoothstep fix)
    double napeArch = napeBaseY + 0.006 * smoothstep(0.55, 0.98, nx) + microWave * 0.6;
    if (pixieMode) napeArch -= 0.006;
    double dNape = p.y - napeArch;

    if (n.y < -0.84 && dy < -0.085) return -0.03;
    static const bool hlDebug = std::getenv("FBH_HL_DEBUG") != nullptr;
    if (hlDebug) std::printf("hairline terms (mm): forehead %.1f zFront %.1f zTemple %.1f ear %.1f cheek %.1f nape %.1f\n",
                             dForehead * 1e3, dZFront * 1e3, dZTemple * 1e3, dEar * 1e3, dCheek * 1e3, dNape * 1e3);
    return std::min({dForehead, dZFront, dZTemple, dEar, dCheek, dNape});
}

struct AuditStats {
    int vert_pen = 0;
    int seg_cross = 0;
    int seg0_cross = 0;
    int swept_cross = 0;
    int ear_pinna_occluding_pts = 0;
    double max_pen_mm = 0.0;
    double max_strain_pct = 0.0;
};

// Smooth Whole-Strand Ear-Pinna Clearance (NEVER warps individual adjacent points to opposite sides of the ear!)
// If any vertex or segment midpoint of `pts` enters `inOuterEarPinnaOccludingZone`, smoothly arches the entire
// affected contiguous arc cleanly OVER the superior ear helix (+Y) or BEHIND the posterior helix (-Z) so zero
// chord segments ever stretch across the ear bowl!
static bool smoothClearStrandFromOuterEar(const TriBVH& bvh, const HeadAnatomy& a, std::vector<Vec3>& pts,
                                          bool pulledBack, bool fullEarSilhouette) {
    int M = (int)pts.size();
    if (M < 2) return false;
    bool anyHit = false;
    int firstHit = M, lastHit = -1;
    for (int k = 0; k < M - 1; ++k) {
        if (a.segmentEntersOuterEarPinna(pts[k], pts[k + 1], fullEarSilhouette)) {
            anyHit = true;
            firstHit = std::min(firstHit, k);
            lastHit = std::max(lastHit, k + 1);
        }
    }
    if (!anyHit) return false;

    const Vec3& root = pts[0];
    const EarEnvelope& ear = (root.x >= a.C.x) ? a.earL : a.earR;
    if (!ear.valid) return false;

    // Decide ONE coherent escape direction for the ENTIRE strand so adjacent vertices NEVER split across the ear!
    bool goBehind = (!pulledBack && root.z < ear.center.z - 0.004 && root.y < ear.bmax.y - 0.004);
    bool goFront  = (!pulledBack && root.z > ear.bmax.z - 0.002 && root.y < ear.center.y + 0.006);
    double safeTopY  = ear.center.y + ear.ry * 1.06;
    double safeBackZ = ear.center.z - ear.rz * 1.06;
    double safeFrontZ = ear.center.z + ear.rz * 1.06;

    for (int it = 0; it < 6; ++it) {
        bool stillHit = false;
        for (int k = 1; k < M; ++k) {
            double u = double(k) / double(M - 1);
            double bell = smoothstep(0.0, 0.18, u);
            bool ptIn = a.inOuterEarPinnaOccludingZone(pts[k], fullEarSilhouette)
                     || (k > 0 && a.segmentEntersOuterEarPinna(pts[k - 1], pts[k], fullEarSilhouette));
            if (ptIn || (k >= std::max(1, firstHit - 2) && k <= std::min(M - 1, lastHit + 2))) {
                if (goBehind) {
                    if (pts[k].z > safeBackZ) pts[k].z = pts[k].z * (1.0 - 0.65 * bell) + safeBackZ * (0.65 * bell);
                } else if (goFront) {
                    if (pts[k].z < safeFrontZ) pts[k].z = pts[k].z * (1.0 - 0.65 * bell) + safeFrontZ * (0.65 * bell);
                } else {
                    // Arch smoothly upward over the superior helix rim and pull gently inward toward the cranium!
                    if (pts[k].y < safeTopY) pts[k].y = pts[k].y * (1.0 - 0.72 * bell) + (safeTopY + 0.002) * (0.72 * bell);
                }
            }
        }
        // Smooth neighboring points along the strand so zero kinks remain
        for (int sp = 0; sp < 2; ++sp) {
            for (int k = 1; k < M - 1; ++k) {
                pts[k] = pts[k - 1] * 0.20 + pts[k] * 0.60 + pts[k + 1] * 0.20;
            }
        }
        for (int k = 0; k < M - 1; ++k) {
            if (a.segmentEntersOuterEarPinna(pts[k], pts[k + 1], fullEarSilhouette)) {
                stillHit = true;
                break;
            }
        }
        if (!stillHit) break;
    }
    // Hard fallback: if a root right on the ear rim still has a short segment touching the outer ear box,
    // pull the strand softly inward onto the cranium or lift all k>=1 above safeTopY:
    for (int k = 0; k < M - 1; ++k) {
        if (a.segmentEntersOuterEarPinna(pts[k], pts[k + 1], fullEarSilhouette)) {
            for (int j = 1; j < M; ++j) {
                double ax = std::abs(pts[j].x - a.C.x);
                if (ax > ear.rootLatX - 0.003) {
                    if (goBehind) pts[j].z = std::min(pts[j].z, safeBackZ - 0.002);
                    else if (goFront) pts[j].z = std::max(pts[j].z, safeFrontZ + 0.002);
                    else pts[j].y = std::max(pts[j].y, safeTopY + 0.003);
                }
            }
            break;
        }
    }
    (void)bvh;
    return true;
}

static void guardStrandExact(const TriBVH& bvh, const HeadAnatomy& a, std::vector<Vec3>& pts,
                             double minClr, int passes = 32, bool pulledBack = false,
                             bool fullEarSilhouette = true) {
    int M = (int)pts.size();
    if (M < 2) return;
    {
        Vec3 n; double d = bvh.signedDistance(pts[0], n);
        if (d < 0.00050 || d > 0.00095) pts[0] += n * (0.00065 - d);
    }
    smoothClearStrandFromOuterEar(bvh, a, pts, pulledBack, fullEarSilhouette);
    const double errBand = bvh.lutMaxErrM + 0.0040;
    int maxPasses = std::max(passes, 34);
    for (int pass = 0; pass < maxPasses; ++pass) {
        bool any = false;
        bool radialEscape = (pass >= 14);
        for (int k = 1; k < M; ++k) {
            bool inEar = a.inEarProximity(pts[k]);
            double kClr = (k == 1) ? std::min(minClr, 0.0020) : (inEar ? std::max(minClr, 0.0044) : minClr);
            if (!inEar && bvh.querySDFLUT(pts[k]) > kClr + errBand) continue;
            Vec3 n; double d = bvh.signedDistance(pts[k], n);
            if (d < kClr) {
                Vec3 dir = computeSafePushDir(a, pts[k], n, inEar, radialEscape);
                pts[k] += dir * (kClr - d + 0.0007);
                any = true;
            }
        }
        for (int k = 0; k < M - 1; ++k) {
            double segL = len(pts[k + 1] - pts[k]);
            Vec3 midSeg = (pts[k] + pts[k + 1]) * 0.5;
            bool inEar = a.inEarProximity(midSeg) || a.inEarProximity(pts[k]) || a.inEarProximity(pts[k + 1]);
            if (!inEar && bvh.querySDFLUT(midSeg) > 0.55 * segL + errBand) continue;
            double tHit = 0.0; Vec3 hn;
            double tStart = (k == 0) ? 0.001 : 1e-6;
            if (bvh.segmentCrosses(pts[k], pts[k + 1], tHit, hn, tStart, 1.0 - 1e-6)) {
                Vec3 hitP = pts[k] * (1.0 - tHit) + pts[k + 1] * tHit;
                Vec3 nm; double dm = bvh.signedDistance(hitP, nm);
                Vec3 rawP = (dot(nm, hn) >= 0.0) ? nm : hn;
                Vec3 pushDir = computeSafePushDir(a, hitP, rawP, inEar, radialEscape);
                double lift = std::max(0.0026, minClr - dm + 0.0016);
                if (k == 0) {
                    pts[1] += pushDir * (lift * 1.15);
                    if (pass >= 8) {
                        Vec3 rn; bvh.signedDistance(pts[0], rn);
                        pts[0] += rn * 0.00040;
                        if (pass >= 18) pts[1] = pts[0] + norm(rn + pushDir) * std::max(0.0028, segL * 0.85);
                    }
                } else {
                    pts[k] += pushDir * (lift * 0.60);
                    pts[k + 1] += pushDir * (lift * 0.95);
                }
                any = true;
            }
        }
        if (!any) break;
    }
}

static AuditStats auditStrandsExact(const TriBVH& bvh, const HeadAnatomy& a,
                                    const std::vector<std::vector<Vec3>>& strands,
                                    const std::vector<std::vector<double>>& restL,
                                    const std::vector<std::vector<Vec3>>* prevStrands = nullptr,
                                    bool fullEarSilhouette = true) {
    AuditStats st;
    int N = (int)strands.size();
    int totalPen = 0, totalCross = 0, totalSeg0 = 0, totalSwept = 0, totalEarOcc = 0;
    double maxPen = 0.0, maxStrain = 0.0;
    const double errBand = bvh.lutMaxErrM + 0.0022;
    #pragma omp parallel for reduction(+:totalPen,totalCross,totalSeg0,totalSwept,totalEarOcc) reduction(max:maxPen,maxStrain) schedule(dynamic, 32)
    for (int i = 0; i < N; ++i) {
        const auto& pts = strands[i];
        int M = (int)pts.size();
        for (int k = 1; k < M; ++k) {
            bool inEar = a.inEarProximity(pts[k]);
            if (inEar || bvh.querySDFLUT(pts[k]) < errBand) {
                Vec3 n; double d = bvh.signedDistance(pts[k], n);
                if (d < -0.0001) { totalPen++; maxPen = std::max(maxPen, -d * 1000.0); }
            }
            if (prevStrands && i < (int)prevStrands->size() && k < (int)(*prevStrands)[i].size()) {
                const Vec3& pPrev = (*prevStrands)[i][k];
                double mv = len(pts[k] - pPrev);
                if (mv > 1e-4) {
                    Vec3 sm = (pPrev + pts[k]) * 0.5;
                    if (inEar || a.inEarProximity(pPrev) || bvh.querySDFLUT(sm) < 0.55 * mv + errBand) {
                        double th; Vec3 hn;
                        if (bvh.segmentCrosses(pPrev, pts[k], th, hn, 1e-5, 1.0 - 1e-5)) totalSwept++;
                    }
                }
            }
        }
        for (int k = 0; k < M - 1; ++k) {
            if (a.segmentEntersOuterEarPinna(pts[k], pts[k + 1], fullEarSilhouette)) totalEarOcc++;
            double segL = len(pts[k + 1] - pts[k]);
            Vec3 mid = (pts[k] + pts[k + 1]) * 0.5;
            bool inEar = a.inEarProximity(mid) || a.inEarProximity(pts[k]) || a.inEarProximity(pts[k + 1]);
            if (inEar || bvh.querySDFLUT(mid) < 0.55 * segL + errBand) {
                double th; Vec3 hn;
                double tStart = (k == 0) ? 0.001 : 1e-6;
                if (bvh.segmentCrosses(pts[k], pts[k + 1], th, hn, tStart, 1.0 - 1e-6)) {
                    totalCross++;
                    if (k == 0) totalSeg0++;
                }
            }
            if (!restL.empty() && k < (int)restL[i].size() && restL[i][k] > 1e-9) {
                double sr = std::abs(len(pts[k + 1] - pts[k]) - restL[i][k]) / restL[i][k] * 100.0;
                maxStrain = std::max(maxStrain, sr);
            }
        }
    }
    st.vert_pen = totalPen;
    st.seg_cross = totalCross;
    st.seg0_cross = totalSeg0;
    st.swept_cross = totalSwept;
    st.ear_pinna_occluding_pts = totalEarOcc;
    st.max_pen_mm = maxPen;
    st.max_strain_pct = maxStrain;
    return st;
}

struct ScalpSample {
    Vec3 pos;
    Vec3 norm;
    double hairlineDist = 0.02;
    int stratum = 0;
};

static std::vector<ScalpSample> sampleAnatomicalScalp(const TriBVH& bvh, const HeadAnatomy& a,
                                                      int nMain, int nVellus, bool pixieMode,
                                                      double centerPartGapM, std::mt19937& rng) {
    std::vector<int> candTris;
    std::vector<double> cdf;
    double areaSum = 0.0;
    const EarEnvelope& eL = a.earL;
    for (size_t fi = 0; fi < bvh.tris.size(); ++fi) {
        const auto& tr = bvh.tris[fi];
        if (tr.region != 0 || tr.area < 1e-10) continue;
        double d = hairlineSignedDist(tr.cent, tr.fnorm, a, pixieMode);
        if (d > -0.018) {
            double occBoost = (tr.cent.z < a.C.z - 0.015 && tr.cent.y < a.C.y - 0.005) ? 2.5 : 1.0;
            // Boost temporal & supra-auricular follicle density so temple/above-ear hairline is lush & gap-free!
            double ax = std::abs(tr.cent.x - a.C.x);
            if (ax > a.rx * 0.64 && tr.cent.y > eL.bmax.y - 0.006 && tr.cent.y < a.C.y + 0.025 &&
                tr.cent.z > eL.bmin.z - 0.008 && tr.cent.z < eL.bmax.z + 0.032) {
                occBoost = std::max(occBoost, 2.2);
            }
            areaSum += tr.area * occBoost;
            candTris.push_back((int)fi);
            cdf.push_back(areaSum);
        }
    }
    std::uniform_real_distribution<double> u01(0.0, 1.0);
    std::vector<ScalpSample> out;
    out.reserve(nMain + nVellus);
    if (candTris.empty()) return out;

    auto drawOnTri = [&](int ti) -> std::pair<Vec3, Vec3> {
        const auto& tr = bvh.tris[ti];
        double r1 = std::sqrt(u01(rng)), r2 = u01(rng);
        double w0 = 1.0 - r1, w1 = r1 * (1.0 - r2), w2 = r1 * r2;
        Vec3 p = tr.a * w0 + tr.b * w1 + tr.c * w2;
        Vec3 n = norm(bvh.vnorm[tr.i0] * w0 + bvh.vnorm[tr.i1] * w1 + bvh.vnorm[tr.i2] * w2);
        return {p, n};
    };

    int guard = 0;
    while ((int)out.size() < nMain && guard < nMain * 42) {
        guard++;
        double r = u01(rng) * areaSum;
        size_t idx = size_t(std::lower_bound(cdf.begin(), cdf.end(), r) - cdf.begin());
        if (idx >= candTris.size()) idx = candTris.size() - 1;
        auto [p, n] = drawOnTri(candTris[idx]);
        double dh = hairlineSignedDist(p, n, a, pixieMode);
        if (dh < -0.0005) continue;
        if (centerPartGapM > 1e-4) {
            double dxPart = std::abs(p.x - a.C.x);
            if (dxPart < centerPartGapM && p.y > a.C.y - 0.088) continue;
        }
        double keepProb = 0.22 + 0.78 * smoothstep(0.0, 0.014, dh);
        if (u01(rng) > keepProb) continue;
        out.push_back({p + n * 0.00060, n, dh, 0});
    }

    int vCount = 0;
    guard = 0;
    while (vCount < nVellus && guard < nVellus * 110) {
        guard++;
        double r = u01(rng) * areaSum;
        size_t idx = size_t(std::lower_bound(cdf.begin(), cdf.end(), r) - cdf.begin());
        if (idx >= candTris.size()) idx = candTris.size() - 1;
        auto [p, n] = drawOnTri(candTris[idx]);
        if (a.inEarConchaBowl(p)) continue;
        double dh = hairlineSignedDist(p, n, a, pixieMode);
        if (dh < -0.0055 || dh > 0.0110) continue;
        bool isAnterior = (p.z > a.C.z + 0.004);
        bool isNape = (p.z < a.C.z - 0.025 && p.y < a.C.y - 0.055);
        if (!isAnterior && !isNape && u01(rng) > 0.22) continue;
        int tier = (dh < 0.0025 || u01(rng) < 0.50) ? 1 : 2;
        out.push_back({p + n * 0.00050, n, dh, tier});
        vCount++;
    }
    return out;
}

// V5.HAIR.7 Temple-Aware Geodesic Surface Routing:
// Lateral temple and supra-auricular strands sweep horizontally backward just above the
// ear helix root (`ear.bmax.y + 4mm`) instead of being yanked steeply upward to the high crown!
static int routeGeodesicSurface(const TriBVH& bvh, const HeadAnatomy& a, const Vec3& root,
                                const Vec3& anchor, int maxK, std::vector<Vec3>& C, double minClr,
                                bool splitCenterPart = false, double diagonalDownBias = 0.0) {
    const int NS = 44;
    Vec3 v0 = norm(root - a.C), v1 = norm(anchor - a.C);
    double r0 = len(root - a.C), r1 = len(anchor - a.C);
    double lat = (root.x - a.C.x) / std::max(0.04, a.rx);
    double absLat = std::abs(lat);
    const EarEnvelope& ear = (root.x >= a.C.x) ? a.earL : a.earR;

    double frontAmt = smoothstep(a.C.z - 0.035, a.C.z + 0.042, root.z);
    double upperAmt = smoothstep(a.C.y - 0.022, a.C.y + 0.048, root.y);
    double overCrownW = frontAmt * upperAmt * smoothstep(a.C.z - 0.002, a.C.z - 0.032, anchor.z);

    auto slerpDir = [](const Vec3& a0, const Vec3& b0, double t) -> Vec3 {
        double om = std::acos(std::clamp(dot(a0, b0), -0.999, 0.999));
        double so = std::sin(om);
        if (so < 1e-4) return norm(a0 * (1.0 - t) + b0 * t);
        return norm(a0 * (std::sin((1.0 - t) * om) / so) + b0 * (std::sin(t * om) / so));
    };

    Vec3 directMid = slerpDir(v0, v1, 0.5);
    if (root.z > a.C.z - 0.015 && directMid.y < 0.16) {
        directMid = norm({lat * 0.72, std::max(0.24, v0.y * 0.65 + 0.30), -0.08});
    }
    Vec3 crownMid;
    if (splitCenterPart) {
        double sgn = (root.x >= a.C.x) ? 1.0 : -1.0;
        crownMid = norm({sgn * (0.48 + 0.40 * absLat), 0.70 - 0.22 * absLat, -0.06});
    } else {
        crownMid = norm({lat * 0.74, 0.78 - 0.22 * absLat - diagonalDownBias * 0.18, -0.08});
    }
    // Smooth wide vertical blend above the ear
    double nearEarW = smoothstep(0.32, 0.85, absLat) * smoothstep(ear.bmax.y + 0.055, ear.center.y - 0.028, root.y);
    double earUpNudge = (root.z > ear.center.z - 0.020) ? (0.20 * nearEarW) : (0.10 * nearEarW);
    Vec3 earClearMid = norm(directMid + Vec3{0.0, earUpNudge - diagonalDownBias * 0.06, 0.0});
    Vec3 vMid = slerpDir(earClearMid, crownMid, overCrownW);
    if (root.z > a.C.z + 0.005 && vMid.y < 0.18) {
        vMid = norm({vMid.x, 0.22, std::min(vMid.z, 0.0)});
    }

    std::vector<Vec3> raw(NS + 1);
    raw[0] = root;
    for (int i = 1; i <= NS; ++i) {
        double u = double(i) / double(NS);
        Vec3 d0 = slerpDir(v0, vMid, u);
        Vec3 d1 = slerpDir(vMid, v1, u);
        Vec3 dir = slerpDir(d0, d1, u);
        double rad = r0 * (1.0 - u) + r1 * u + minClr * 0.26 * std::sin(u * PI);
        Vec3 p = a.C + dir * rad;
        Vec3 n;
        double dv = bvh.signedDistance(p, n);
        if (dv < minClr) {
            Vec3 pdir = computeSafePushDir(a, p, n, a.inEarProximity(p), false);
            p += pdir * (minClr - dv);
        } else if (dv > minClr + 0.0065 && u > 0.08 && u < 0.90 && !a.inEarProximity(p)) {
            p -= n * ((dv - (minClr + 0.0022)) * 0.65);
        }
        raw[i] = p;
    }
    raw[NS] = anchor;
    for (int sp = 0; sp < 2; ++sp) {
        for (int i = 1; i < NS; ++i) {
            Vec3 sm = raw[i - 1] * 0.22 + raw[i] * 0.56 + raw[i + 1] * 0.22;
            Vec3 n; double dv = bvh.signedDistance(sm, n);
            if (dv < minClr) sm += computeSafePushDir(a, sm, n, a.inEarProximity(sm), false) * (minClr - dv);
            raw[i] = sm;
        }
    }

    std::vector<double> arc(NS + 1, 0.0);
    for (int i = 1; i <= NS; ++i) arc[i] = arc[i - 1] + len(raw[i] - raw[i - 1]);
    double totalL = arc[NS];
    int kEnd = std::clamp(int(std::floor(totalL / 0.011)), 3, maxK);
    C[0] = root;
    int j = 0;
    for (int k = 1; k <= kEnd; ++k) {
        double s = totalL * (double(k) / double(kEnd));
        while (j < NS - 1 && arc[j + 1] < s) j++;
        double seg = std::max(1e-8, arc[j + 1] - arc[j]);
        double alpha = std::clamp((s - arc[j]) / seg, 0.0, 1.0);
        Vec3 p = raw[j] * (1.0 - alpha) + raw[j + 1] * alpha;
        if (k < kEnd) {
            Vec3 n; double dv = bvh.signedDistance(p, n);
            if (dv < minClr) p += computeSafePushDir(a, p, n, a.inEarProximity(p), false) * (minClr - dv);
        }
        C[k] = p;
    }
    return kEnd;
}

static std::vector<Vec3> resampleCurvatureAdaptive(const std::vector<Vec3>& poly, int outP, double curvGain = 0.8) {
    int n = (int)poly.size();
    if (n <= 2 || n == outP) return poly;
    std::vector<double> w(n - 1, 0.0);
    std::vector<Vec3> T(n - 1);
    for (int i = 0; i < n - 1; ++i) {
        Vec3 d = poly[i + 1] - poly[i];
        w[i] = std::max(1e-8, len(d));
        T[i] = d / w[i];
    }
    if (curvGain > 0.0 && n > 2) {
        std::vector<double> kWeight(n - 1, 0.0);
        double kSum = 0.0;
        for (int i = 1; i < n - 1; ++i) {
            double ang = std::acos(std::clamp(dot(T[i - 1], T[i]), -1.0, 1.0));
            kWeight[i - 1] += ang;
            kWeight[i] += ang;
            kSum += 2.0 * ang;
        }
        double kMean = std::max(1e-6, kSum / double(n - 1));
        for (int i = 0; i < n - 1; ++i) w[i] *= (1.0 + curvGain * (kWeight[i] / kMean));
    }
    for (int i = 0; i < n - 1; ++i) {
        double u = double(i) / double(n - 1);
        w[i] *= (1.0 + 3.2 * std::exp(-u / 0.065));
    }
    std::vector<double> c(n, 0.0);
    for (int i = 1; i < n; ++i) c[i] = c[i - 1] + w[i - 1];
    double tot = std::max(1e-9, c.back());
    std::vector<Vec3> out(outP);
    out[0] = poly[0];
    int j = 0;
    for (int k = 1; k < outP - 1; ++k) {
        double s = tot * (double(k) / double(outP - 1));
        while (j < n - 2 && c[j + 1] < s) j++;
        double seg = std::max(1e-9, c[j + 1] - c[j]);
        double alpha = std::clamp((s - c[j]) / seg, 0.0, 1.0);
        out[k] = poly[j] * (1.0 - alpha) + poly[j + 1] * alpha;
    }
    out[outP - 1] = poly.back();
    return out;
}

struct TiePose {
    Vec3 center;
    Vec3 axis;
    double radius = 0.014;
};

struct PigmentConfig {
    Vec3 baseSrgb{0.052, 0.054, 0.058};
    double streakFraction = 0.0;
    Vec3 streakSrgb{0.34, 0.12, 0.048};
};

struct StyleParams {
    double lengthScale = 1.0;
    double curlScale = 1.0;
    double partingOffsetM = 0.0;
    double volumeScale = 1.0;
};

struct GroomOutput {
    std::vector<StrandOut> strands;
    std::vector<TiePose> ties;
    int vellusCount = 0;
    double composeMs = 0.0;
    double followerMs = 0.0;
    double guardMs = 0.0;
    AuditStats audit;
    double lengthCV = 0.0;
    double p95BendDeg = 0.0;
    double lowerOccPct = 0.0;
};

static StrandOut buildVellusStrand(const TriBVH& bvh, const HeadAnatomy& a, const ScalpSample& s,
                                   int outP, const PigmentConfig& pig, std::mt19937& rng,
                                   const std::string& style) {
    std::uniform_real_distribution<double> u01(0.0, 1.0);
    StrandOut st;
    st.pts.resize(outP);
    st.pts[0] = s.pos;
    bool isMicro = (s.stratum == 1);
    st.radiusScale = isMicro ? (0.24 + 0.10 * u01(rng)) : (0.36 + 0.14 * u01(rng));
    st.strandMeta = float(0.015 + 0.11 * u01(rng));
    st.baseColor = pig.baseSrgb * (0.90 + 0.22 * u01(rng));

    double side = std::tanh((s.pos.x - a.C.x) / 0.018);
    bool isAnterior = (s.pos.z > a.C.z + 0.008);
    bool isSideburn = (std::abs(s.pos.x - a.C.x) > a.rx * 0.70 && s.pos.y < a.C.y + 0.012 && s.pos.z > a.C.z - 0.005);
    bool pulledBack = (style == "ponytail_high" || style == "ponytail_low" ||
                       style == "french_braid" || style == "double_dutch_braids" ||
                       style == "chignon_bun" || style == "twin_pigtails" || style == "half_up_waves");
    bool isCoily = (style == "short_afro" || style == "long_curly");

    double L = isSideburn ? (0.016 + 0.012 * u01(rng))
             : (isMicro ? (0.010 + 0.008 * u01(rng)) : (0.016 + 0.013 * u01(rng)));
    Vec3 cur = s.pos;
    double ds = L / double(outP - 1);
    double swirlSgn = (side >= 0.0 ? 1.0 : -1.0) * (u01(rng) < 0.78 ? 1.0 : -1.0);
    double swirlAmp = isCoily ? (0.55 + 0.35 * u01(rng)) : (0.22 + 0.16 * u01(rng));
    double randYaw = (u01(rng) - 0.5) * 0.40;

    for (int k = 1; k < outP; ++k) {
        double u = double(k) / double(outP - 1);
        Vec3 n; bvh.signedDistance(cur, n);
        Vec3 rawDir;
        if (isSideburn) {
            rawDir = {side * 0.08, -0.90, -0.22 + 0.18 * u};
        } else if (isAnterior) {
            if (pulledBack) rawDir = {side * (0.68 - 0.18 * u) + randYaw * 0.25, 0.30 - 0.22 * u, -0.72};
            else            rawDir = {side * (0.72 + 0.18 * u) + randYaw * 0.25, -0.45 - 0.32 * u, -0.22};
        } else {
            rawDir = pulledBack ? Vec3{-side * 0.22, 0.58, -0.25} : Vec3{side * 0.14, -0.90, -0.15};
        }
        Vec3 tang = norm(rawDir - n * dot(rawDir, n));
        Vec3 bit = norm(cross(n, tang));
        Vec3 fl = norm(tang + bit * (swirlAmp * std::sin(u * PI * (isCoily ? 2.6 : 1.5)) * swirlSgn)
                       + n * (0.08 * std::exp(-4.5 * u)));
        cur += fl * ds;
        a.pushAroundEarPinnaSilhouette(cur, s.pos, pulledBack, true);
        Vec3 nc; double dv = bvh.signedDistance(cur, nc);
        double tgtClr = 0.0014 + 0.0014 * u;
        if (dv < tgtClr) cur += computeSafePushDir(a, cur, nc, a.inEarProximity(cur), false) * (tgtClr - dv);
        st.pts[k] = cur;
    }
    guardStrandExact(bvh, a, st.pts, 0.0016, 16, pulledBack, true);
    return st;
}

static GroomOutput generateV5Hair7Style(const TriBVH& bvh, const HeadAnatomy& a,
                                        const std::string& style, const PigmentConfig& pig,
                                        int targetStrands, int outP, uint32_t seed,
                                        const StyleParams& sp = StyleParams{}) {
    auto t0 = std::chrono::steady_clock::now();
    GroomOutput res;
    std::mt19937 rng(seed);
    std::uniform_real_distribution<double> u01(0.0, 1.0);

    const double lenMul = std::clamp(sp.lengthScale, 0.55, 1.65);
    const double curlMul = std::clamp(sp.curlScale, 0.20, 1.80);
    const bool pulledBackStyle = (style == "ponytail_high" || style == "ponytail_low" ||
                                  style == "french_braid" || style == "double_dutch_braids" ||
                                  style == "chignon_bun" || style == "twin_pigtails" || style == "half_up_waves");
    const bool fullEarSilhouette = !(style == "bob_bangs" || style == "long_curly");

    bool pixieMode = (style == "pixie_short");
    double centerPartGap = (style == "twin_pigtails" || style == "double_dutch_braids") ? 0.0038
                         : ((style == "long_curly") ? 0.0022 : 0.0);
    int nVellus = std::clamp(targetStrands / 10, 1600, 2400);
    int nGuides = std::clamp(targetStrands / 20, 840, 1250);
    int follPerGuide = std::max(14, (targetStrands - nVellus) / nGuides);

    auto samples = sampleAnatomicalScalp(bvh, a, nGuides, nVellus, pixieMode, centerPartGap, rng);
    std::vector<ScalpSample> guideSamples, vellusSamples;
    guideSamples.reserve(nGuides);
    vellusSamples.reserve(nVellus);
    for (const auto& s : samples) {
        if (s.stratum > 0) vellusSamples.push_back(s);
        else guideSamples.push_back(s);
    }

    int rearAll = 0, lowerOcc = 0;
    for (const auto& s : guideSamples) {
        if (s.pos.z < a.C.z - 0.015) {
            rearAll++;
            if (s.pos.y < a.C.y - 0.010) lowerOcc++;
        }
    }
    res.lowerOccPct = 100.0 * double(lowerOcc) / std::max(1, rearAll);

    int nLocks = (style == "short_afro") ? 136 : ((style == "long_curly") ? 96 : 112);
    std::vector<Vec3> lockPos(nLocks);
    std::vector<double> lockPhase(nLocks), lockHand(nLocks), lockLenVar(nLocks), lockRadMul(nLocks);
    std::vector<bool> lockIsStreak(nLocks, false);
    for (int li = 0; li < nLocks; ++li) {
        const auto& gs = guideSamples[(li * 131 + 7) % std::max<size_t>(1, guideSamples.size())];
        lockPos[li] = gs.pos;
        lockPhase[li] = u01(rng) * 2.0 * PI;
        lockHand[li] = (u01(rng) < 0.5) ? 1.0 : -1.0;
        lockLenVar[li] = 0.85 + 0.30 * u01(rng);
        lockRadMul[li] = 0.72 + 0.56 * u01(rng);
        lockIsStreak[li] = (pig.streakFraction > 0.001) && (u01(rng) < pig.streakFraction * 1.15);
    }
    auto nearestLock = [&](const Vec3& p) -> int {
        int best = 0; double bd = 1e30;
        for (int li = 0; li < nLocks; ++li) {
            double d = len2(p - lockPos[li]);
            if (d < bd) { bd = d; best = li; }
        }
        return best;
    };

    struct GuideData {
        std::vector<Vec3> pts;
        double clumpRoot = 0.0052;
        double clumpTip = 0.0018;
        double hairlineDist = 0.02;
        int lockId = 0;
        bool isBang = false;
        bool isBraidRibbon = false;
        bool isSleekScalp = false;
        bool isAfroCoil = false;
        double tipTaperPow = 1.0;
        double widthMul = 1.0;
    };

    const int M = outP;
    const int genM = std::max(M, 40);
    std::vector<GuideData> guides;
    guides.reserve(guideSamples.size() + 140);

    auto pushMesh = [&](Vec3& p, double clr) {
        bool inEar = a.inEarProximity(p);
        if (inEar || bvh.querySDFLUT(p) < clr + 0.008) {
            Vec3 n; double d = bvh.signedDistance(p, n);
            double effC = inEar ? std::max(clr, 0.0046) : clr;
            if (d < effC) p += computeSafePushDir(a, p, n, inEar, false) * (effC - d);
        }
    };

    // ------------------------------------------------------------------------
    // 1. PHOTOGRAPHIC SILKY FEATHERED CURTAIN BANGS + TEMPLE BRIDGE + C-CURL BOB (style-1.jpg)
    // ------------------------------------------------------------------------
    if (style == "bob_bangs") {
        double hemY = a.C.y - 0.124;
        for (size_t gi = 0; gi < guideSamples.size(); ++gi) {
            const auto& gs = guideSamples[gi];
            Vec3 root = gs.pos;
            int lid = nearestLock(root);
            double ax = std::abs(root.x - a.C.x);
            bool inBangWedge = (root.z > a.C.z + 0.018) && (root.y > a.C.y + 0.024) &&
                               (ax < 0.062 * smoothstep(a.C.z + 0.012, a.C.z + 0.072, root.z) + 0.016);
            bool isBang = inBangWedge && (u01(rng) < 0.86);

            if (isBang) {
                double relX = std::clamp((root.x - a.C.x) / 0.062, -1.0, 1.0);
                int bangLock = std::clamp(int((relX + 1.0) * 28.0), 0, 55);
                double lockCenterX = a.C.x + ((bangLock + 0.5) / 28.0 - 1.0) * 0.060;
                bool isSoftVeil = (u01(rng) < 0.68);
                // Graduated temple-framing bridge at |relX| > 0.72 blends fringe smoothly into side bob curtains!
                double templeBridge = smoothstep(0.68, 1.0, std::abs(relX));
                double browY = a.C.y + 0.004 - 0.026 * templeBridge + 0.006 * std::pow(std::abs(relX), 1.6)
                             + (u01(rng) - 0.5) * (isSoftVeil ? 0.005 : 0.004);
                double L = std::clamp((root.y - browY) * 1.28 + 0.025 + 0.028 * templeBridge, 0.048, 0.138);
                std::vector<Vec3> C(genM); C[0] = root;
                Vec3 cur = root;
                double ds = L / double(genM - 1);
                double sideSweep = relX * (0.16 + 0.16 * std::abs(relX));
                for (int k = 1; k < genM; ++k) {
                    double u = double(k) / double(genM - 1);
                    double domeOut = (0.42 - 0.14 * templeBridge) * std::exp(-2.8 * u) - 0.20 * smoothstep(0.58, 1.0, u);
                    double toLockX = isSoftVeil
                        ? (sideSweep * (0.46 + 0.54 * u) + 0.018 * std::sin(u * PI * 1.3 + lockPhase[lid]))
                        : ((lockCenterX - cur.x) * (0.18 + 0.42 * u) + sideSweep * u);
                    Vec3 fl = norm({toLockX, -0.80 - 0.56 * u + 0.18 * std::exp(-3.5 * u), domeOut});
                    cur += fl * ds;
                    pushMesh(cur, 0.0036 + 0.0024 * smoothstep(0.14, 0.78, u));
                    C[k] = cur;
                }
                C = resampleCurvatureAdaptive(C, M, 0.6);
                guardStrandExact(bvh, a, C, 0.0034, 14);
                guides.push_back({std::move(C), 0.0058, isSoftVeil ? 0.0046 : 0.0028, gs.hairlineDist, lid, true, false, false, false, 0.86, isSoftVeil ? 0.84 : 0.90});
                continue;
            }

            double partX = a.C.x + 0.003 * std::sin((root.z - a.C.z) * 24.0);
            double sideS = (root.x >= partX) ? 1.0 : -1.0;
            double partDist = std::abs(root.x - partX);
            double partWeight = smoothstep(a.C.z - 0.032, a.C.z + 0.022, root.z);
            double localHemY = hemY + 0.006 * smoothstep(a.C.z - 0.03, a.C.z + 0.04, root.z) + (u01(rng) - 0.5) * 0.004;
            double L = std::clamp((root.y - localHemY) * 1.18 + 0.042, 0.098, 0.246);

            std::vector<Vec3> C(genM); C[0] = root;
            Vec3 cur = root;
            double ds = L / double(genM - 1);
            Vec3 n0 = gs.norm;
            double crownLift = 0.0044 * smoothstep(a.C.y + 0.02, a.C.y + 0.09, root.y);
            for (int k = 1; k < genM; ++k) {
                double u = double(k) / double(genM - 1);
                double liftW = std::exp(-3.8 * u);
                double partLift = (partDist < 0.024 && root.y > a.C.y + 0.04) ? (1.0 - partDist / 0.024) * partWeight : 0.0;
                double radOut = smoothstep(0.06, 0.36, u) * (1.0 - smoothstep(0.46, 0.78, u));
                double tuckIn = smoothstep(0.56, 1.0, u);
                Vec3 radHoriz = norm({cur.x - a.C.x, 0.0, cur.z - a.C.z});
                bool isFront = (root.z > a.C.z + 0.008);
                // Keep side bob panels framing the temples closely (only deflect if truly crossing inner cheek!)
                double inFace = (cur.z > a.C.z + 0.046 && std::abs(cur.x - a.C.x) < a.rx * 0.80 && cur.y < a.C.y + 0.035) ? 1.0 : 0.0;
                Vec3 fl = norm({
                    sideS * partWeight * (isFront ? (0.62 * liftW + 0.75 * inFace) : 0.22 * liftW)
                        + radHoriz.x * (0.14 * radOut - 0.64 * tuckIn) * (0.45 + 0.55 * partWeight) + n0.x * 0.14 * liftW,
                    -0.58 - 0.86 * smoothstep(0.05, 0.42, u) + (0.32 * partLift + 0.15) * liftW + 0.18 * tuckIn * tuckIn,
                    (isFront ? (-0.34 * liftW - 0.26 * inFace) : -0.10 * liftW) + radHoriz.z * (0.14 * radOut - 0.54 * tuckIn)
                });
                cur += fl * ds;
                double earClr = a.inEarProximity(cur) ? 0.0050 : 0.0;
                pushMesh(cur, 0.0038 + crownLift * std::sin(u * PI * 0.65) + earClr);
                if (cur.y < localHemY) cur.y = localHemY + (cur.y - localHemY) * 0.12;
                C[k] = cur;
            }
            C = resampleCurvatureAdaptive(C, M, 0.65);
            guardStrandExact(bvh, a, C, 0.0035, 14);
            guides.push_back({std::move(C), 0.0058, 0.0024, gs.hairlineDist, lid, false, false, false, false, 0.96, 1.04});
        }
    }
    // ------------------------------------------------------------------------
    // 2. PHOTOGRAPHIC SEPARATED 3B/3C GLOSSY CORKSCREW RINGLETS (`long_curly` vs style-2.jpg)
    // ------------------------------------------------------------------------
    else if (style == "long_curly") {
        for (size_t gi = 0; gi < guideSamples.size(); ++gi) {
            const auto& gs = guideSamples[gi];
            Vec3 root = gs.pos;
            int lid = nearestLock(root);

            double partX = a.C.x + 0.003 * std::sin((root.z - a.C.z) * 24.0);
            double sideS = (root.x >= partX) ? 1.0 : -1.0;
            double partWeight = smoothstep(a.C.z - 0.032, a.C.z + 0.022, root.z);
            bool isFront = (root.z > a.C.z + 0.015);
            bool isOuterTendril = (u01(rng) < 0.14);
            double L = (0.232 + 0.065 * lockLenVar[lid] + 0.025 * u01(rng)) * (isFront ? 0.90 : 1.02);

            std::vector<Vec3> spine(genM); spine[0] = root;
            Vec3 cur = root;
            double ds = L / double(genM - 1);
            Vec3 n0 = gs.norm;
            for (int k = 1; k < genM; ++k) {
                double u = double(k) / double(genM - 1);
                double liftW = std::exp(-3.4 * u);
                Vec3 radH = norm({cur.x - a.C.x, 0.0, cur.z - a.C.z});
                double neckZone = smoothstep(a.C.y - 0.055, a.C.y - 0.125, cur.y);
                double tendrilOut = isOuterTendril ? (0.14 * smoothstep(0.35, 0.90, u)) : 0.0;
                Vec3 fl = norm({
                    sideS * partWeight * (isFront ? 0.66 * liftW : 0.22 * liftW)
                        + radH.x * (0.12 + 0.26 * neckZone + tendrilOut) * (0.35 + 0.65 * partWeight) + n0.x * 0.15 * liftW,
                    -0.56 - 0.88 * smoothstep(0.05, 0.38, u) + 0.14 * liftW,
                    (isFront ? -0.44 * liftW : -0.14 * liftW) + radH.z * (0.14 + 0.22 * neckZone + tendrilOut * 0.6)
                });
                cur += fl * ds;
                double earPush = a.inEarProximity(cur) ? 0.0075 : 0.0;
                double spineClr = 0.0048 + 0.0115 * smoothstep(0.22, 0.64, u) + earPush;
                pushMesh(cur, spineClr);
                spine[k] = cur;
            }

            std::vector<Vec3> C = spine;
            Vec3 T0 = norm(spine[1] - spine[0]);
            Vec3 N = norm(cross(T0, (std::abs(T0.y) > 0.85) ? Vec3{1, 0, 0} : Vec3{0, 1, 0}));
            double turns = 3.6 + 2.6 * lockRadMul[lid] + 0.35 * (u01(rng) - 0.5);
            double baseR = 0.0048 + 0.0048 * lockRadMul[lid] * (0.85 + 0.30 * u01(rng));
            double macroWaveA = 0.0044 + 0.0030 * u01(rng);
            double ph = lockPhase[lid] + (u01(rng) - 0.5) * 0.45;
            double hand = lockHand[lid];

            for (int k = 1; k < genM; ++k) {
                double u = double(k) / double(genM - 1);
                Vec3 Tk = norm(spine[k] - spine[k - 1]);
                N = norm(N - Tk * dot(N, Tk));
                Vec3 B = cross(Tk, N);
                double ramp = smoothstep(0.18, 0.50, u) * (1.0 - 0.16 * smoothstep(0.88, 1.0, u));
                double ang = hand * (u * turns * 2.0 * PI + 0.32 * std::sin(u * PI * 3.0 + ph)) + ph;
                double mAng = u * 1.5 * PI + lockPhase[lid] * 0.7;
                Vec3 cn = curlNoise3D(spine[k] * 17.0) * (0.0032 * ramp);
                Vec3 p = spine[k]
                       + (N * std::cos(ang) + B * std::sin(ang)) * (baseR * ramp)
                       + (N * std::sin(mAng) + B * std::cos(mAng)) * (macroWaveA * ramp * 0.58)
                       + cn;
                pushMesh(p, a.inEarProximity(p) ? 0.0062 : 0.0048);
                C[k] = p;
            }
            C = resampleCurvatureAdaptive(C, M, 1.20);
            guardStrandExact(bvh, a, C, 0.0042, 16);
            guides.push_back({std::move(C), 0.0054, 0.0016, gs.hairlineDist, lid, false, false, false, false, 1.05, 0.96});
        }
    }
    // ------------------------------------------------------------------------
    // 3. COMPACT GLOSSY 3C/4A SPIRAL-RING SHORT AFRO (matches style-4.jpg!)
    //    Includes explicit supra-auricular & retro-auricular ear-pinna clearance
    //    so zero afro coils spiral downward into the ear concha bowl!
    // ------------------------------------------------------------------------
    else if (style == "short_afro") {
        for (size_t gi = 0; gi < guideSamples.size(); ++gi) {
            const auto& gs = guideSamples[gi];
            Vec3 root = gs.pos;
            Vec3 nr = gs.norm;
            int lid = nearestLock(root);
            const EarEnvelope& ear = (root.x >= a.C.x) ? a.earL : a.earR;
            // In short_afro, keep the lower lateral ear-rim completely clean (no coils sprouting onto the tragus/concha!)
            if (std::abs(root.x - a.C.x) > a.craniumRx * 0.78 &&
                root.y < ear.bmax.y + 0.008 && root.z > ear.bmin.z - 0.010 && root.z < ear.bmax.z + 0.014) {
                continue;
            }

            double crownF = smoothstep(a.C.y - 0.070, a.C.y + 0.072, root.y);
            double edgeTaper = smoothstep(0.0, 0.022, gs.hairlineDist);
            // Taper coil radius cleanly near the ear arch so coils frame the ear without drooping over the helix!
            double earArchDist = std::sqrt(std::pow((root.y - ear.center.y) / (ear.ry * 1.45), 2.0) +
                                           std::pow((root.z - ear.center.z) / (ear.rz * 1.40), 2.0));
            double nearEarTaper = (std::abs(root.x - a.C.x) > a.craniumRx * 0.74)
                                ? (0.55 + 0.45 * smoothstep(0.95, 1.45, earArchDist)) : 1.0;
            double nearEarUpLift = (std::abs(root.x - a.C.x) > a.craniumRx * 0.72 && earArchDist < 1.55) ? 0.52 : 0.0;

            double macroLobe = 0.84 + 0.32 * noise3D(root * 24.0 + Vec3{3.1, 1.7, 5.9});
            bool isHaloFrizz = (u01(rng) < 0.11);
            double targetR = (0.015 + 0.017 * crownF) * (0.50 + 0.50 * edgeTaper) * nearEarTaper * macroLobe
                           * lenMul * (isHaloFrizz ? (1.14 + 0.14 * u01(rng)) : (0.85 + 0.30 * u01(rng)));
            double L = targetR * (2.15 + 0.45 * u01(rng));

            std::vector<Vec3> C(genM); C[0] = root;
            Vec3 dir = norm(nr + curlNoise3D(root * 26.0) * 0.48 + Vec3{0.0, 0.08 * crownF + nearEarUpLift, 0.0});
            Vec3 ref = (std::abs(dir.y) > 0.85) ? Vec3{1, 0, 0} : Vec3{0, 1, 0};
            Vec3 N = norm(cross(dir, ref));
            double ds = L / double(genM - 1);

            double f1 = 2.6 + 2.0 * u01(rng);
            double f2 = f1 * (2.05 + 0.30 * u01(rng));
            double r1 = (0.0032 + 0.0024 * lockRadMul[lid]) * nearEarTaper * curlMul;
            double r2 = (0.0010 + 0.0009 * u01(rng)) * nearEarTaper * curlMul;
            double ph1 = lockPhase[lid] + (u01(rng) - 0.5) * 0.75;
            double ph2 = u01(rng) * 2.0 * PI;
            double hand = lockHand[lid];

            Vec3 spinePt = root;
            for (int k = 1; k < genM; ++k) {
                double u = double(k) / double(genM - 1);
                Vec3 cn = curlNoise3D(spinePt * 25.0 + Vec3{0.15 * lid, 0.0, 0.0});
                Vec3 toOut = norm(spinePt - a.C);
                double curDistFromRoot = len(spinePt - root);
                double stayIn = (curDistFromRoot > targetR * 0.85) ? -0.64 : 0.22;
                dir = norm(dir * 0.58 + cn * 0.52 + toOut * stayIn + Vec3{0.0, -0.12 * u + nearEarUpLift * 0.45, 0.0});
                spinePt += dir * (ds * 0.44);
                a.pushAroundEarPinnaSilhouette(spinePt, root, false, true);
                pushMesh(spinePt, 0.0034);

                N = norm(N - dir * dot(N, dir));
                Vec3 B = cross(dir, N);
                double env = smoothstep(0.06, 0.24, u) * (1.0 - 0.12 * u * u);
                double a1 = hand * (u * f1 * 2.0 * PI) + ph1;
                double a2 = -hand * (u * f2 * 2.0 * PI) + ph2;
                Vec3 p = spinePt + (N * std::cos(a1) + B * std::sin(a1)) * (r1 * env)
                                 + (N * std::cos(a2) + B * std::sin(a2)) * (r2 * env);
                a.pushAroundEarPinnaSilhouette(p, root, false, true);
                pushMesh(p, 0.0030);
                C[k] = p;
            }
            C = resampleCurvatureAdaptive(C, M, 1.20);
            guardStrandExact(bvh, a, C, 0.0028, 16, false, true);
            guides.push_back({std::move(C), 0.0046 * nearEarTaper, 0.0030 * nearEarTaper, gs.hairlineDist, lid, false, false, false, true, 1.0, isHaloFrizz ? 0.48 : 0.78});
        }
    }
    // ------------------------------------------------------------------------
    // 4. TEXTURED FEATHERED SHORT PIXIE WITH SUPRA-AURICULAR LAYER & SIDEBURN (style-6.jpg)
    // ------------------------------------------------------------------------
    else if (style == "pixie_short") {
        Vec3 whorl{a.C.x + 0.014, a.C.y + 0.084, a.C.z - 0.026};
        for (size_t gi = 0; gi < guideSamples.size(); ++gi) {
            const auto& gs = guideSamples[gi];
            Vec3 root = gs.pos;
            int lid = nearestLock(root);
            double crownF = smoothstep(a.C.y - 0.075, a.C.y + 0.085, root.y);
            bool isFringe = (root.z > a.C.z + 0.022 && root.y > a.C.y + 0.012);
            bool isSideburn = (std::abs(root.x - a.C.x) > a.rx * 0.68 && root.z > a.C.z + 0.006 && root.y < a.C.y + 0.014);
            double L = isSideburn ? (0.024 + 0.012 * u01(rng))
                     : isFringe ? (0.036 + 0.016 * u01(rng))
                     : (0.022 + 0.034 * crownF) * (0.82 + 0.36 * u01(rng));

            std::vector<Vec3> C(genM); C[0] = root;
            Vec3 cur = root;
            double ds = L / double(genM - 1);
            for (int k = 1; k < genM; ++k) {
                double u = double(k) / double(genM - 1);
                Vec3 nc; bvh.signedDistance(cur, nc);
                Vec3 rawFl = isSideburn ? Vec3{0.0, -0.94, 0.10 - 0.20 * u}
                           : isFringe ? Vec3{0.68, -0.62 - 0.28 * u, 0.14 - 0.22 * u}
                           : (norm(cur - whorl) * (0.58 + 0.30 * crownF) + Vec3{0.06 * crownF, -0.80, -0.12});
                Vec3 tang = norm(rawFl - nc * dot(rawFl, nc));
                double lift = (0.20 * crownF + 0.06) * std::exp(-3.2 * u) - 0.14 * u * u;
                cur += norm(tang + nc * lift) * ds;
                pushMesh(cur, 0.0028 + 0.0024 * crownF * std::sin(u * PI * 0.8));
                C[k] = cur;
            }
            C = resampleCurvatureAdaptive(C, M, 0.55);
            guardStrandExact(bvh, a, C, 0.0028, 14);
            guides.push_back({std::move(C), 0.0046, isFringe ? 0.0012 : 0.0015, gs.hairlineDist, lid, isFringe, false, false, false, 1.35, 0.90});
        }
    }
    // ------------------------------------------------------------------------
    // 5 & 6. SLEEK HIGH PONYTAIL (style-7.jpg) & LOW MAHOGANY PONYTAIL (girl/back-1.jpeg)
    // ------------------------------------------------------------------------
    else if (style == "ponytail_high" || style == "ponytail_low") {
        bool isHigh = (style == "ponytail_high");
        Vec3 tieC = isHigh ? Vec3{a.C.x, a.C.y + 0.044, a.backZ + 0.008}
                           : Vec3{a.C.x, a.C.y - 0.052, a.backZ + 0.008};
        {
            Vec3 tn; double td = bvh.signedDistance(tieC, tn);
            double desired = isHigh ? 0.0135 : 0.0155;
            if (td < desired) tieC += tn * (desired - td);
        }
        Vec3 tieAxis = isHigh ? norm({0.0, 0.26, -0.96}) : norm({0.0, -0.45, -0.89});
        res.ties.push_back({tieC, tieAxis, isHigh ? 0.0140 : 0.0132});
        Vec3 tE1 = norm(cross(tieAxis, {0.0, 1.0, 0.0}));
        Vec3 tE2 = norm(cross(tieAxis, tE1));

        const int nTailLocks = 28;
        std::vector<Vec3> lockOff(nTailLocks);
        std::vector<double> lockWavePh(nTailLocks), lockLen(nTailLocks);
        for (int tl = 0; tl < nTailLocks; ++tl) {
            double ang = (double(tl) / nTailLocks) * 2.0 * PI + (u01(rng) - 0.5) * 0.22;
            double rad = (0.004 + 0.014 * std::sqrt(u01(rng))) * (isHigh ? 1.04 : 0.96);
            lockOff[tl] = {std::cos(ang) * rad, 0.0, std::sin(ang) * rad};
            lockWavePh[tl] = u01(rng) * 2.0 * PI;
            lockLen[tl] = (isHigh ? 0.242 : 0.175) * (0.86 + 0.28 * u01(rng));
        }

        for (size_t gi = 0; gi < guideSamples.size(); ++gi) {
            const auto& gs = guideSamples[gi];
            Vec3 root = gs.pos;
            double ra = std::atan2(root.y - tieC.y, root.x - tieC.x);
            double diskR = 0.002 + 0.0082 * std::sqrt(u01(rng));
            Vec3 anc = tieC + tE1 * (std::cos(ra) * diskR) + tE2 * (std::sin(ra) * diskR);
            pushMesh(anc, 0.0052);

            std::vector<Vec3> C(genM);
            int kPin = routeGeodesicSurface(bvh, a, root, anc, genM / 2, C, isHigh ? 0.0028 : 0.0036, false, 0.0);
            int tl = int(std::abs(std::fmod(ra + 2.0 * PI, 2.0 * PI) / (2.0 * PI) * nTailLocks)) % nTailLocks;
            double tailL = lockLen[tl] * (0.92 + 0.16 * u01(rng));
            double ph = lockWavePh[tl];
            for (int k = kPin + 1; k < genM; ++k) {
                double u = double(k - kPin) / double(genM - 1 - kPin);
                double flare = isHigh
                    ? (std::sin(std::pow(u, 0.72) * PI) * 1.08 + 0.28 * (1.0 - u))
                    : (std::sin(std::pow(u, 0.65) * PI) * 1.48 + 0.24 * (1.0 - u));
                double tipTaper = isHigh
                    ? (1.0 - 0.62 * smoothstep(0.58, 1.0, u))
                    : (1.0 - 0.78 * smoothstep(0.48, 1.0, u));
                double archY = isHigh ? (0.030 * std::sin(u * PI * 0.55) - tailL * std::pow(u, 1.10)) : (-tailL * u);
                double archZ = isHigh ? (-0.046 * std::sin(u * PI * 0.62) - 0.018 * u) : (-0.026 * std::sin(u * PI * 0.72) - 0.012 * u);
                double waveX = 0.0040 * std::sin(u * 2.2 * PI + ph) * smoothstep(0.18, 0.72, u);
                double waveZ = 0.0026 * std::cos(u * 2.2 * PI + ph) * smoothstep(0.18, 0.72, u);
                Vec3 p = anc + Vec3{lockOff[tl].x * flare * tipTaper + waveX, archY, archZ + lockOff[tl].z * 0.68 * flare * tipTaper + waveZ};
                pushMesh(p, 0.0052);
                C[k] = p;
            }
            C = resampleCurvatureAdaptive(C, M, 0.65);
            guardStrandExact(bvh, a, C, isHigh ? 0.0030 : 0.0036, 14);
            guides.push_back({std::move(C), 0.0054, 0.0018, gs.hairlineDist, tl, false, false, true, false, 1.25, 1.0});
        }
    }
    // ------------------------------------------------------------------------
    // 7. LUSH VOLUMINOUS ORGANIC 3D MESSY HIGH BUN (matches style-8.jpg!)
    // ------------------------------------------------------------------------
    else if (style == "chignon_bun") {
        Vec3 bunC{a.C.x, a.C.y + 0.040, a.backZ - 0.014};
        {
            Vec3 tn; double td = bvh.signedDistance(bunC, tn);
            if (td < 0.026) bunC += tn * (0.026 - td);
        }
        Vec3 bunAxis = norm({0.0, 0.32, -0.95});
        Vec3 bE1 = norm(cross(bunAxis, {0.0, 1.0, 0.0}));
        Vec3 bE2 = norm(cross(bunAxis, bE1));
        res.ties.push_back({bunC - bunAxis * 0.014, bunAxis, 0.019});

        for (size_t gi = 0; gi < guideSamples.size(); ++gi) {
            const auto& gs = guideSamples[gi];
            Vec3 root = gs.pos;
            int lid = nearestLock(root);
            double ra = std::atan2(root.y - bunC.y, root.x - bunC.x);
            Vec3 anc = bunC - bunAxis * 0.010 + bE1 * (std::cos(ra) * 0.013) + bE2 * (std::sin(ra) * 0.013);
            pushMesh(anc, 0.0055);

            std::vector<Vec3> C(genM);
            int kPin = routeGeodesicSurface(bvh, a, root, anc, genM / 2, C, 0.0028, false, 0.0);
            int stratum = int(gi % 3);
            bool isWispy = (u01(rng) < 0.11);
            double Rmaj = (stratum == 0) ? (0.030 + 0.012 * u01(rng))
                        : (stratum == 1) ? (0.022 + 0.011 * u01(rng))
                                         : (0.012 + 0.010 * u01(rng));
            double rMin = (0.012 + 0.009 * u01(rng)) * (isWispy ? 1.32 : 1.0);
            double turns = 1.4 + 0.9 * u01(rng);
            double hand = (stratum == 1) ? -1.0 : 1.0;
            double tubePh = lockPhase[lid] + (u01(rng) - 0.5) * 0.7;
            double zBase = (stratum == 0) ? 0.006 : ((stratum == 1) ? 0.024 : 0.042);

            for (int k = kPin + 1; k < genM; ++k) {
                double u = double(k - kPin) / double(genM - 1 - kPin);
                double theta = ra + hand * (u * turns * 2.0 * PI);
                double phi = tubePh + u * 2.6 * PI;
                double puff = 1.0 + 0.18 * std::sin(theta * 3.0 + lockPhase[lid]);
                double rLoc = (Rmaj * (0.55 + 0.48 * std::sin(u * PI * 0.85)) + rMin * std::cos(phi)) * puff;
                double zOff = zBase + 0.020 * std::sin(u * PI * 0.82) + rMin * 0.95 * std::sin(phi);
                if (isWispy) {
                    double wOut = smoothstep(0.45, 1.0, u) * 0.016;
                    rLoc += wOut;
                    zOff += wOut * 0.45 * std::cos(phi);
                }
                Vec3 p = bunC + bE1 * (std::cos(theta) * rLoc) + bE2 * (std::sin(theta) * rLoc) + bunAxis * zOff;
                pushMesh(p, 0.0052);
                C[k] = p;
            }
            C = resampleCurvatureAdaptive(C, M, 0.95);
            guardStrandExact(bvh, a, C, 0.0030, 14);
            guides.push_back({std::move(C), 0.0054, isWispy ? 0.0040 : 0.0026, gs.hairlineDist, lid, false, false, true, false, 1.0, isWispy ? 0.65 : 1.0});
        }
    }
    // ------------------------------------------------------------------------
    // 8. CRISP CENTER-PART + CASCADING WAVY TWIN PIGTAILS (matches style-3.jpg!)
    // ------------------------------------------------------------------------
    else if (style == "twin_pigtails") {
        Vec3 tieL{a.C.x + a.rx * 0.72, a.C.y + 0.026, a.backZ + 0.032};
        Vec3 tieR{a.C.x - a.rx * 0.72, a.C.y + 0.026, a.backZ + 0.032};
        for (Vec3* tp : {&tieL, &tieR}) {
            Vec3 tn; double td = bvh.signedDistance(*tp, tn);
            if (td < 0.0135) *tp += tn * (0.0135 - td);
        }
        res.ties.push_back({tieL, norm({ 0.50, 0.14, -0.85}), 0.0115});
        res.ties.push_back({tieR, norm({-0.50, 0.14, -0.85}), 0.0115});

        for (size_t gi = 0; gi < guideSamples.size(); ++gi) {
            const auto& gs = guideSamples[gi];
            Vec3 root = gs.pos;
            int lid = nearestLock(root);
            bool isLeft = (root.x >= a.C.x);
            double sideS = isLeft ? 1.0 : -1.0;
            Vec3 tieC = isLeft ? tieL : tieR;
            Vec3 tAx = norm({sideS * 0.50, 0.14, -0.85});
            Vec3 tE1 = norm(cross(tAx, {0.0, 1.0, 0.0}));
            Vec3 tE2 = norm(cross(tAx, tE1));
            double ra = std::atan2(root.y - tieC.y, root.z - tieC.z);
            double dr = 0.002 + 0.0062 * std::sqrt(u01(rng));
            Vec3 anc = tieC + tE1 * (std::cos(ra) * dr) + tE2 * (std::sin(ra) * dr);
            pushMesh(anc, 0.0052);

            std::vector<Vec3> C(genM);
            int kPin = routeGeodesicSurface(bvh, a, root, anc, genM / 2, C, 0.0028, true, 0.0);
            double tailL = 0.255 * (0.88 + 0.24 * u01(rng));
            double ph = lockPhase[lid] + (u01(rng) - 0.5) * 0.55;
            double flareA = u01(rng) * 2.0 * PI, flareR = 0.006 + 0.016 * std::sqrt(u01(rng));
            for (int k = kPin + 1; k < genM; ++k) {
                double u = double(k - kPin) / double(genM - 1 - kPin);
                double fl = std::sin(std::pow(u, 0.68) * PI) * 1.25 + 0.22 * (1.0 - u);
                double tap = 1.0 - 0.35 * smoothstep(0.75, 1.0, u);
                double wEnv = smoothstep(0.10, 0.45, u);
                double waveX = (0.0145 * std::sin(u * 4.2 * PI + ph) + 0.0055 * std::sin(u * 8.0 * PI + ph)) * wEnv;
                double waveZ = (0.0110 * std::cos(u * 4.2 * PI + ph) + 0.0045 * std::cos(u * 8.0 * PI + ph)) * wEnv;
                Vec3 p = anc + Vec3{
                    sideS * (0.032 * std::sin(u * PI * 0.52) + 0.004 * u) + std::cos(flareA) * flareR * fl * tap + waveX,
                    0.020 * std::sin(u * PI * 0.45) - tailL * std::pow(u, 1.05),
                    -0.022 * std::sin(u * PI * 0.55) + 0.010 * smoothstep(0.50, 1.0, u) + std::sin(flareA) * flareR * 0.72 * fl * tap + waveZ
                };
                pushMesh(p, 0.0052);
                C[k] = p;
            }
            C = resampleCurvatureAdaptive(C, M, 0.95);
            guardStrandExact(bvh, a, C, 0.0032, 14);
            guides.push_back({std::move(C), 0.0052, 0.0020, gs.hairlineDist, lid, false, false, true, false, 1.15, 1.0});
        }
    }
    // ------------------------------------------------------------------------
    // 9. PHOTOGRAPHIC DIAGONAL CHEVRON V-WOVEN FRENCH BRAID (matches style-10.jpg!)
    //    Adds genuine 35-deg diagonal chevron lobe pitch (`-0.0085 * cos(2*PI*cyc + ph)`)!
    // ------------------------------------------------------------------------
    else if (style == "french_braid") {
        auto spine = [&](double u) -> Vec3 {
            double y = a.C.y + 0.076 - u * 0.298;
            double z = a.backZ - 0.005 - 0.014 * smoothstep(0.55, 1.0, u);
            Vec3 p{a.C.x + 0.0020 * std::sin(u * PI * 1.4) * u, y, z};
            pushMesh(p, 0.0068);
            return p;
        };
        res.ties.push_back({spine(0.84), norm({0.0, -1.0, -0.08}), 0.0105});

        const int braidM = std::max(M, 48);
        for (size_t gi = 0; gi < guideSamples.size(); ++gi) {
            const auto& gs = guideSamples[gi];
            Vec3 root = gs.pos;
            int lid = nearestLock(root);
            double latFrac = std::clamp(std::abs(root.x - a.C.x) / std::max(0.04, a.rx), 0.0, 1.0);
            double rawFeed = (a.C.y + 0.076 - root.y) / 0.295 + 0.18 * latFrac + 0.06 * smoothstep(a.C.z - 0.02, a.C.z + 0.04, root.z);
            if (root.y < a.C.y - 0.036 && latFrac > 0.38) rawFeed = std::min(rawFeed, 0.50);
            double feedU = std::clamp(rawFeed, 0.05, 0.56);
            Vec3 anc = spine(feedU);
            std::vector<Vec3> C(braidM);
            int kPin = routeGeodesicSurface(bvh, a, root, anc, braidM / 2, C, 0.0026, false, 0.06 * latFrac);
            double lobePh = double(gi % 3) * (2.0 * PI / 3.0) + (u01(rng) - 0.5) * 0.14;
            double ribOff = ((int(gi / 3) % 5) - 2) * 0.0021;
            double tensVar = 0.90 + 0.22 * u01(rng);
            bool looseWisp = (u01(rng) < 0.07);
            double tasselAng = u01(rng) * 2.0 * PI;
            for (int k = kPin + 1; k < braidM; ++k) {
                double uRem = double(k - kPin) / double(braidM - 1 - kPin);
                double uSp = feedU + uRem * (0.99 - feedU);
                Vec3 sp = spine(uSp);
                double cyc = 4.6 * uSp + 0.50 * uSp * uSp;
                double wAmp = (uSp < 0.84) ? (0.0185 * (1.14 - 0.52 * uSp) * tensVar)
                                           : (0.0040 + std::pow((uSp - 0.84) / 0.16, 0.85) * 0.014);
                double dAmp = (uSp < 0.84) ? (wAmp * 0.46) : (wAmp * 0.62);
                double sx = std::sin(2.0 * PI * cyc + lobePh);
                double cz = std::cos(4.0 * PI * cyc + 2.0 * lobePh);
                Vec3 tassel = (uSp > 0.84)
                    ? Vec3{std::cos(tasselAng) * wAmp * 0.65, 0.0, std::sin(tasselAng) * dAmp * 0.65}
                    : Vec3{0, 0, 0};
                double wispLift = looseWisp ? (0.0030 * std::sin(uRem * PI)) : 0.0;
                // Symmetric downward V-chevron dip (`-0.0052 * (1 - |sx|)`) gives authentic interlocking 3-strand weave without upward folds!
                Vec3 p = sp + Vec3{sx * wAmp + ribOff * (1.0 - 0.52 * uSp) + tassel.x,
                                   -0.0052 * (1.0 - std::abs(sx)) * (1.0 - 0.45 * uSp),
                                   cz * dAmp - 0.0025 - wispLift + tassel.z};
                pushMesh(p, 0.0046);
                C[k] = p;
            }
            C = resampleCurvatureAdaptive(C, M, 1.15);
            guardStrandExact(bvh, a, C, 0.0032, 14);
            guides.push_back({std::move(C), 0.0054, 0.0018, gs.hairlineDist, lid, false, false, true, false, 1.15, looseWisp ? 0.72 : 1.0});
        }
        for (int bl = 0; bl < 3; ++bl) {
            double ph = bl * (2.0 * PI / 3.0);
            for (int rib = -2; rib <= 3; ++rib) {
                double rf = (double(rib) - 0.5) * 0.0028;
                std::vector<Vec3> C(braidM);
                for (int k = 0; k < braidM; ++k) {
                    double u = double(k) / double(braidM - 1);
                    Vec3 sp = spine(u);
                    double tap = (u < 0.84) ? (1.16 - 0.50 * u) : (0.36 + (u - 0.84) / 0.16 * 0.78);
                    double cyc = 4.6 * u + 0.50 * u * u;
                    double sx = std::sin(2.0 * PI * cyc + ph);
                    double cz = std::cos(4.0 * PI * cyc + 2.0 * ph);
                    Vec3 p = sp + Vec3{sx * 0.0195 * tap + rf * tap,
                                       -0.0055 * (1.0 - std::abs(sx)) * tap,
                                       cz * 0.0084 * tap - 0.0025};
                    pushMesh(p, 0.0048);
                    C[k] = p;
                }
                C = resampleCurvatureAdaptive(C, M, 1.15);
                guardStrandExact(bvh, a, C, 0.0034, 14);
                guides.push_back({std::move(C), 0.0052, 0.0022, 0.02, bl, false, true, false, false, 1.1, 1.02});
            }
        }
    }
    // ------------------------------------------------------------------------
    // 10. PLUMP HIGH-RELIEF DOUBLE DUTCH BRAIDS + CRISP CENTER PART (style-9.jpg!)
    //     Elevated occipital relief (`surfN * 0.0072`) so braids stand out from crown to nape!
    // ------------------------------------------------------------------------
    else if (style == "double_dutch_braids") {
        auto dutchSpine = [&](double sgn, double u) -> Vec3 {
            double arcLat = a.rx * (0.40 + 0.30 * std::sin(u * PI * 0.80) - 0.14 * smoothstep(0.62, 1.0, u));
            double y = (a.C.y + 0.082) - u * 0.288;
            double z = (a.C.z + 0.056) * (1.0 - smoothstep(0.0, 0.60, u))
                     + (a.backZ + 0.010) * smoothstep(0.0, 0.60, u)
                     - 0.012 * smoothstep(0.60, 1.0, u);
            Vec3 p{a.C.x + sgn * arcLat, y, z};
            pushMesh(p, 0.0110);
            return p;
        };
        res.ties.push_back({dutchSpine(+1.0, 0.86), norm({ 0.04, -0.99, -0.09}), 0.0110});
        res.ties.push_back({dutchSpine(-1.0, 0.86), norm({-0.04, -0.99, -0.09}), 0.0110});

        const int braidM = std::max(M, 48);
        for (size_t gi = 0; gi < guideSamples.size(); ++gi) {
            const auto& gs = guideSamples[gi];
            Vec3 root = gs.pos;
            int lid = nearestLock(root);
            double sgn = (root.x >= a.C.x) ? 1.0 : -1.0;
            double feedU = std::clamp((a.C.y + 0.084 - root.y) / 0.288 + 0.08 * smoothstep(a.C.z + 0.03, a.C.z - 0.06, root.z), 0.04, 0.56);
            Vec3 anc = dutchSpine(sgn, feedU);
            std::vector<Vec3> C(braidM);
            int kPin = routeGeodesicSurface(bvh, a, root, anc, braidM / 2, C, 0.0026, true, 0.16);

            double lobePh = double(gi % 3) * (2.0 * PI / 3.0) + (u01(rng) - 0.5) * 0.14;
            double ribOff = ((int(gi / 3) % 5) - 2) * 0.0020;
            double tasselAng = u01(rng) * 2.0 * PI;
            for (int k = kPin + 1; k < braidM; ++k) {
                double uRem = double(k - kPin) / double(braidM - 1 - kPin);
                double uSp = feedU + uRem * (0.99 - feedU);
                Vec3 sp = dutchSpine(sgn, uSp);
                Vec3 spNext = dutchSpine(sgn, std::min(1.0, uSp + 0.02));
                Vec3 tSp = norm(spNext - sp);
                Vec3 outN = norm(sp - a.C);
                Vec3 latB = norm(cross(tSp, outN));
                Vec3 surfN = norm(cross(latB, tSp));

                double cyc = 5.2 * uSp + 0.42 * uSp * uSp;
                double wAmp = (uSp < 0.86) ? (0.0160 * (1.08 - 0.42 * uSp))
                                           : (0.0038 + std::pow((uSp - 0.86) / 0.14, 0.85) * 0.012);
                double hAmp = wAmp * 0.65;
                double sx = std::sin(2.0 * PI * cyc + lobePh);
                double cx = std::cos(2.0 * PI * cyc + lobePh);
                double cn = std::cos(4.0 * PI * cyc + 2.0 * lobePh);
                Vec3 p = sp + latB * (sx * wAmp + ribOff * (1.0 - 0.48 * uSp))
                            + tSp * (0.0055 * cx * (1.0 - 0.45 * uSp))
                            + surfN * (0.0068 + cn * hAmp);
                if (uSp > 0.86) {
                    p += latB * (std::cos(tasselAng) * wAmp * 0.58) + surfN * (std::sin(tasselAng) * hAmp * 0.58);
                }
                pushMesh(p, 0.0048);
                C[k] = p;
            }
            C = resampleCurvatureAdaptive(C, M, 1.15);
            guardStrandExact(bvh, a, C, 0.0032, 14);
            guides.push_back({std::move(C), 0.0048, 0.0020, gs.hairlineDist, lid, false, false, true, false, 1.15, 0.98});
        }
        for (double sgn : {+1.0, -1.0}) {
            for (int bl = 0; bl < 3; ++bl) {
                double ph = bl * (2.0 * PI / 3.0);
                for (int rib = -2; rib <= 3; ++rib) {
                    double rf = (double(rib) - 0.5) * 0.0024;
                    std::vector<Vec3> C(braidM);
                    for (int k = 0; k < braidM; ++k) {
                        double u = double(k) / double(braidM - 1);
                        Vec3 sp = dutchSpine(sgn, u);
                        Vec3 spN = dutchSpine(sgn, std::min(1.0, u + 0.02));
                        Vec3 tSp = norm(spN - sp);
                        Vec3 outN = norm(sp - a.C);
                        Vec3 latB = norm(cross(tSp, outN));
                        Vec3 surfN = norm(cross(latB, tSp));
                        double tap = (u < 0.86) ? (1.10 - 0.40 * u) : (0.36 + (u - 0.86) / 0.14 * 0.72);
                        double cyc = 5.2 * u + 0.42 * u * u;
                        double sx = std::sin(2.0 * PI * cyc + ph);
                        double cx = std::cos(2.0 * PI * cyc + ph);
                        double cn = std::cos(4.0 * PI * cyc + 2.0 * ph);
                        Vec3 p = sp + latB * (sx * 0.0172 * tap + rf * tap)
                                    + tSp * (0.0062 * cx * tap)
                                    + surfN * (0.0074 + cn * 0.0098 * tap);
                        pushMesh(p, 0.0050);
                        C[k] = p;
                    }
                    C = resampleCurvatureAdaptive(C, M, 1.15);
                    guardStrandExact(bvh, a, C, 0.0034, 14);
                    guides.push_back({std::move(C), 0.0050, 0.0022, 0.02, bl, false, true, false, false, 1.1, 1.04});
                }
            }
        }
    }
    // ------------------------------------------------------------------------
    // 11. HYBRID HALF-UP SLEEK CROWN + LUSH 3D DISPERSED S-WAVES
    //     Routes upper half-up crown strands cleanly above the ear helix and
    //     tucks lower loose waves behind the ear so zero strands cross the ear pinna!
    // ------------------------------------------------------------------------
    else if (style == "half_up_waves") {
        Vec3 tieC{a.C.x, a.C.y + 0.036, a.backZ + 0.008};
        {
            Vec3 tn; double td = bvh.signedDistance(tieC, tn);
            if (td < 0.0145) tieC += tn * (0.0145 - td);
        }
        Vec3 tieAxis = norm({0.0, 0.18, -0.98});
        res.ties.push_back({tieC, tieAxis, 0.0115});
        Vec3 tE1 = norm(cross(tieAxis, {0.0, 1.0, 0.0}));
        Vec3 tE2 = norm(cross(tieAxis, tE1));

        for (size_t gi = 0; gi < guideSamples.size(); ++gi) {
            const auto& gs = guideSamples[gi];
            Vec3 root = gs.pos;
            int lid = nearestLock(root);
            const EarEnvelope& ear = (root.x >= a.C.x) ? a.earL : a.earR;
            // Any root in the upper half OR anterior temple above the ear helix roof goes to the half-up clip!
            bool inUpperHalf = (root.y > a.C.y + 0.008) || (root.z > ear.center.z - 0.006);
            if (inUpperHalf) {
                double ra = std::atan2(root.y - tieC.y, root.x - tieC.x);
                double dr = 0.002 + 0.0065 * std::sqrt(u01(rng));
                Vec3 anc = tieC + tE1 * (std::cos(ra) * dr) + tE2 * (std::sin(ra) * dr);
                pushMesh(anc, 0.0052);
                std::vector<Vec3> C(genM);
                int kPin = routeGeodesicSurface(bvh, a, root, anc, genM / 2, C, 0.0028, false, 0.0);
                for (int k = 1; k <= kPin; ++k) {
                    a.pushAroundEarPinnaSilhouette(C[k], root, true, true);
                    pushMesh(C[k], 0.0032);
                }
                double tailL = 0.215 * lenMul * (0.88 + 0.24 * u01(rng));
                double ph = lockPhase[lid] + (u01(rng) - 0.5) * 0.65;
                double flareA = u01(rng) * 2.0 * PI, flareR = 0.007 + 0.016 * std::sqrt(u01(rng));
                for (int k = kPin + 1; k < genM; ++k) {
                    double u = double(k - kPin) / double(genM - 1 - kPin);
                    double fl = std::sin(std::pow(u, 0.70) * PI) * 1.25 + 0.28 * (1.0 - u);
                    double waveX = 0.011 * curlMul * std::sin(u * 2.8 * PI + ph) * smoothstep(0.12, 0.52, u);
                    double waveZ = 0.007 * curlMul * std::cos(u * 2.8 * PI + ph) * smoothstep(0.12, 0.52, u);
                    Vec3 p = anc + Vec3{std::cos(flareA) * flareR * fl + waveX,
                                        0.018 * std::sin(u * PI * 0.50) - tailL * std::pow(u, 1.06),
                                        -0.036 * std::sin(u * PI * 0.62) - 0.014 * u + std::sin(flareA) * flareR * 0.70 * fl + waveZ};
                    a.pushAroundEarPinnaSilhouette(p, root, true, true);
                    pushMesh(p, 0.0052);
                    C[k] = p;
                }
                C = resampleCurvatureAdaptive(C, M, 0.85);
                guardStrandExact(bvh, a, C, 0.0032, 16, true, true);
                guides.push_back({std::move(C), 0.0052, 0.0024, gs.hairlineDist, lid, false, false, true, false, 1.05, 1.0});
            } else {
                double L = (0.205 + 0.055 * lockLenVar[lid] + 0.025 * u01(rng)) * lenMul;
                std::vector<Vec3> C(genM); C[0] = root;
                Vec3 cur = root;
                double ds = L / double(genM - 1);
                double ph = lockPhase[lid] + (u01(rng) - 0.5) * 0.85;
                double spreadAz = (u01(rng) - 0.5) * 0.14;
                for (int k = 1; k < genM; ++k) {
                    double u = double(k) / double(genM - 1);
                    Vec3 radH = norm({cur.x - a.C.x, 0.0, cur.z - a.C.z});
                    double neckZ = smoothstep(a.C.y - 0.050, a.C.y - 0.120, cur.y);
                    double wX = 0.24 * curlMul * std::cos(u * 3.2 * PI + ph) * smoothstep(0.14, 0.48, u) + spreadAz * u;
                    double wZ = 0.18 * curlMul * std::sin(u * 3.2 * PI + ph) * smoothstep(0.14, 0.48, u);
                    Vec3 fl = norm({radH.x * (0.16 + 0.26 * neckZ) + wX, -0.86 - 0.36 * u, radH.z * (0.16 + 0.22 * neckZ) - 0.18 + wZ});
                    cur += fl * ds;
                    a.pushAroundEarPinnaSilhouette(cur, root, true, true);
                    pushMesh(cur, 0.0046 + 0.0055 * smoothstep(0.25, 0.70, u));
                    C[k] = cur;
                }
                C = resampleCurvatureAdaptive(C, M, 0.85);
                guardStrandExact(bvh, a, C, 0.0038, 16, true, true);
                guides.push_back({std::move(C), 0.0062, 0.0036, gs.hairlineDist, lid, false, false, false, false, 0.90, 0.96});
            }
        }
    }

    if ((style != "short_afro" && style != "half_up_waves") &&
        (std::abs(lenMul - 1.0) > 1e-4 || std::abs(curlMul - 1.0) > 1e-4)) {
        int pinK = pulledBackStyle ? (M / 2) : 2;
        for (auto& gd : guides) {
            if ((int)gd.pts.size() != M) continue;
            std::vector<Vec3> orig = gd.pts;
            Vec3 axis = norm(orig[M - 1] - orig[pinK]);
            for (int k = pinK + 1; k < M; ++k) {
                Vec3 rel = orig[k] - orig[pinK];
                Vec3 along = axis * dot(rel, axis);
                Vec3 perp = rel - along;
                gd.pts[k] = orig[pinK] + along * lenMul + perp * curlMul;
            }
            guardStrandExact(bvh, a, gd.pts, 0.0032, 16, pulledBackStyle, fullEarSilhouette);
        }
    }

    auto t1 = std::chrono::steady_clock::now();
    res.composeMs = std::chrono::duration<double, std::milli>(t1 - t0).count();

    // ------------------------------------------------------------------------
    // Stage B: Parallel Multi-Stratum Follower Synthesis + Cohesive Lock Balayage
    // ------------------------------------------------------------------------
    size_t nG = guides.size();
    std::vector<size_t> offsets(nG + 1, 0);
    for (size_t gi = 0; gi < nG; ++gi) {
        int cnt = guides[gi].isBraidRibbon ? (follPerGuide * 2) : follPerGuide;
        offsets[gi + 1] = offsets[gi] + cnt;
    }
    size_t totalFoll = offsets.back();
    res.strands.resize(totalFoll + vellusSamples.size());

    #pragma omp parallel for schedule(dynamic, 16)
    for (size_t gi = 0; gi < nG; ++gi) {
        const auto& gd = guides[gi];
        int cnt = int(offsets[gi + 1] - offsets[gi]);
        std::mt19937 lrng(seed + uint32_t(gi * 2654435761u));
        std::uniform_real_distribution<double> lu(0.0, 1.0);
        int nSub = 3 + int(gi % 3);

        std::vector<Vec3> Ts(M), Ns(M), Bs(M);
        for (int k = 0; k < M; ++k) {
            Vec3 T = (k == 0) ? norm(gd.pts[1] - gd.pts[0])
                   : (k == M - 1) ? norm(gd.pts[M - 1] - gd.pts[M - 2])
                   : norm(gd.pts[k + 1] - gd.pts[k - 1]);
            Ts[k] = T;
            if (k == 0) {
                Vec3 ref = (std::abs(T.y) > 0.85) ? Vec3{1, 0, 0} : Vec3{0, 1, 0};
                Ns[0] = norm(cross(T, ref));
            } else {
                Ns[k] = norm(Ns[k - 1] - T * dot(Ns[k - 1], T));
            }
            Bs[k] = cross(T, Ns[k]);
        }

        std::vector<double> subAng(nSub), subRad(nSub);
        for (int s = 0; s < nSub; ++s) {
            subAng[s] = (double(s) / nSub) * 2.0 * PI + (lu(lrng) - 0.5) * 0.45;
            subRad[s] = 0.42 + 0.58 * lu(lrng);
        }

        double hlFeather = 0.56 + 0.44 * smoothstep(0.0, 0.015, gd.hairlineDist);
        bool guideBalayage = (pig.streakFraction > 0.001) && (gd.lockId < nLocks ? lockIsStreak[gd.lockId] : (lu(lrng) < pig.streakFraction));

        for (int f = 0; f < cnt; ++f) {
            int sub = f % nSub;
            bool isFly = (!gd.isBraidRibbon && lu(lrng) < 0.065);
            double rootAng = lu(lrng) * 2.0 * PI;
            double rootDist = std::sqrt(lu(lrng)) * gd.clumpRoot;
            double tipAng = subAng[sub] + (lu(lrng) - 0.5) * 0.85;
            double tipDist = std::sqrt(lu(lrng)) * gd.clumpTip * subRad[sub];
            double flyAng = lu(lrng) * 2.0 * PI;
            double flyAmp = isFly ? (0.0040 + 0.0075 * lu(lrng)) : 0.0;
            double lenFrac = gd.isBraidRibbon ? 1.0 : std::clamp(0.84 + 0.16 * lu(lrng), 0.78, 1.0);
            double microFreq = gd.isAfroCoil ? (3.5 + 3.2 * lu(lrng)) : (1.6 + 2.2 * lu(lrng));
            double microPh = lu(lrng) * 2.0 * PI;
            double microAmp = gd.isAfroCoil ? (0.0020 + 0.0018 * lu(lrng))
                            : ((style == "long_curly") ? (0.0014 + 0.0012 * lu(lrng)) : (0.00035 + 0.00055 * lu(lrng)));

            int bridgeGi = -1;
            if (gd.isAfroCoil && lu(lrng) < 0.22 && nG > 4) {
                bridgeGi = int((gi + 1 + (f % 7)) % nG);
                if (len(guides[bridgeGi].pts[0] - gd.pts[0]) > 0.025) bridgeGi = -1;
            }

            StrandOut st;
            st.pts.resize(M);
            st.lockId = gd.lockId;
            st.radiusScale = (isFly ? (0.52 + 0.14 * lu(lrng)) : (0.85 + 0.26 * lu(lrng))) * gd.widthMul * hlFeather;

            bool isStreak = (pig.streakFraction > 0.001) && (guideBalayage ? (lu(lrng) < 0.82) : (lu(lrng) < pig.streakFraction * 0.28));
            double lumJit = 0.88 + 0.26 * lu(lrng);
            if (isStreak) {
                st.baseColor = pig.streakSrgb * lumJit;
                st.strandMeta = float(0.86 + 0.13 * lu(lrng));
            } else {
                st.baseColor = pig.baseSrgb * lumJit;
                st.strandMeta = float(0.20 + 0.62 * lu(lrng));
            }

            for (int k = 0; k < M; ++k) {
                double u = double(k) / double(M - 1);
                double uG = u * lenFrac;
                double fk = uG * double(M - 1);
                int k0 = std::clamp(int(std::floor(fk)), 0, M - 2);
                double a0 = fk - k0;
                Vec3 pG = gd.pts[k0] * (1.0 - a0) + gd.pts[k0 + 1] * a0;
                if (bridgeGi >= 0) {
                    Vec3 pB = guides[bridgeGi].pts[k0] * (1.0 - a0) + guides[bridgeGi].pts[k0 + 1] * a0;
                    double bw = 0.35 * smoothstep(0.15, 0.85, u);
                    pG = pG * (1.0 - bw) + pB * bw;
                }
                Vec3 N = norm(Ns[k0] * (1.0 - a0) + Ns[k0 + 1] * a0);
                Vec3 B = norm(Bs[k0] * (1.0 - a0) + Bs[k0 + 1] * a0);

                double clumpT = std::pow(smoothstep(0.05, 0.78, u), gd.tipTaperPow);
                double ang = rootAng * (1.0 - clumpT) + tipAng * clumpT;
                double rad = rootDist * (1.0 - clumpT) + tipDist * clumpT;
                Vec3 off = (N * std::cos(ang) + B * std::sin(ang)) * rad;

                if (gd.isSleekScalp && u < 0.48) {
                    Vec3 rn = norm(pG - a.C);
                    double flatW = 1.0 - smoothstep(0.32, 0.48, u);
                    off -= rn * (dot(off, rn) * (0.82 * flatW));
                }

                double mEnv = smoothstep(0.08, 0.38, u);
                double mAng = u * microFreq * 2.0 * PI + microPh;
                off += (N * std::cos(mAng) + B * std::sin(mAng)) * (microAmp * mEnv);
                if (isFly) {
                    double fEnv = smoothstep(0.15, 0.85, u);
                    off += (N * std::cos(flyAng + u * 2.5) + B * std::sin(flyAng + u * 2.5)) * (flyAmp * fEnv);
                }
                st.pts[k] = pG + off;
            }
            if (!gd.isBraidRibbon) {
                Vec3 nr, qr;
                bvh.signedDistance(st.pts[0], nr, &qr);
                if (a.inEarConchaBowl(qr) || a.inOuterEarPinnaOccludingZone(qr, true) ||
                    hairlineSignedDist(qr, nr, a, pixieMode) < -0.002 ||
                    (centerPartGap > 1e-4 && std::abs(qr.x - a.C.x) < centerPartGap * 0.85 && qr.y > a.C.y - 0.085)) {
                    st.pts[0] = gd.pts[0];
                } else {
                    st.pts[0] = qr + nr * 0.00060;
                }
            }
            guardStrandExact(bvh, a, st.pts, gd.isBang ? 0.0026 : 0.0024, 18, pulledBackStyle, fullEarSilhouette);
            res.strands[offsets[gi] + f] = std::move(st);
        }
    }

    #pragma omp parallel for schedule(dynamic, 32)
    for (size_t vi = 0; vi < vellusSamples.size(); ++vi) {
        std::mt19937 vrng(seed + 99991u + uint32_t(vi * 2654435761u));
        res.strands[totalFoll + vi] = buildVellusStrand(bvh, a, vellusSamples[vi], M, pig, vrng, style);
    }
    res.vellusCount = (int)vellusSamples.size();

    auto t2 = std::chrono::steady_clock::now();
    res.followerMs = std::chrono::duration<double, std::milli>(t2 - t1).count();

    std::vector<std::vector<Vec3>> rawPts(res.strands.size());
    std::vector<double> lengths, bends;
    lengths.reserve(res.strands.size());
    for (size_t i = 0; i < res.strands.size(); ++i) {
        rawPts[i] = res.strands[i].pts;
        double L = 0.0;
        for (int k = 0; k < M - 1; ++k) L += len(rawPts[i][k + 1] - rawPts[i][k]);
        lengths.push_back(L);
        if (i % 8 == 0 && res.strands[i].strandMeta >= 0.15f) {
            for (int k = 1; k < M - 1; ++k) {
                Vec3 e0 = norm(rawPts[i][k] - rawPts[i][k - 1]);
                Vec3 e1 = norm(rawPts[i][k + 1] - rawPts[i][k]);
                bends.push_back(std::acos(std::clamp(dot(e0, e1), -1.0, 1.0)) * 180.0 / PI);
            }
        }
    }
    double lMean = std::accumulate(lengths.begin(), lengths.end(), 0.0) / std::max<size_t>(1, lengths.size());
    double lVar = 0.0;
    for (double v : lengths) lVar += (v - lMean) * (v - lMean);
    res.lengthCV = std::sqrt(lVar / std::max<size_t>(1, lengths.size())) / std::max(1e-6, lMean);
    std::sort(bends.begin(), bends.end());
    res.p95BendDeg = bends.empty() ? 0.0 : bends[std::min(bends.size() - 1, size_t(bends.size() * 0.95))];

    auto t3 = std::chrono::steady_clock::now();
    std::vector<std::vector<double>> emptyRest;
    res.audit = auditStrandsExact(bvh, a, rawPts, emptyRest, nullptr, fullEarSilhouette);
    for (int fixPass = 0; fixPass < 5 && (res.audit.vert_pen > 0 || res.audit.seg_cross > 0 || res.audit.ear_pinna_occluding_pts > 0); ++fixPass) {
        #pragma omp parallel for schedule(dynamic, 32)
        for (size_t i = 0; i < res.strands.size(); ++i) {
            bool isV = (res.strands[i].strandMeta < 0.15f);
            guardStrandExact(bvh, a, res.strands[i].pts, 0.0028 + 0.0004 * fixPass, 28, pulledBackStyle, isV ? true : fullEarSilhouette);
            rawPts[i] = res.strands[i].pts;
        }
        res.audit = auditStrandsExact(bvh, a, rawPts, emptyRest, nullptr, fullEarSilhouette);
    }
    auto t4 = std::chrono::steady_clock::now();
    res.guardMs = std::chrono::duration<double, std::milli>(t4 - t3).count();
    return res;
}

static bool writeFBH2(const std::string& path, const std::vector<StrandOut>& strands) {
    if (strands.empty()) return false;
    uint32_t S = (uint32_t)strands.size();
    uint32_t P = (uint32_t)strands[0].pts.size();
    std::ofstream ofs(path, std::ios::binary);
    if (!ofs.is_open()) return false;
    ofs.write("FBH2", 4);
    uint32_t hdr[3] = {2u, S, P};
    ofs.write(reinterpret_cast<const char*>(hdr), sizeof(hdr));
    std::vector<FBH2Vertex48> buf((size_t)S * P);
    #pragma omp parallel for schedule(static)
    for (uint32_t s = 0; s < S; ++s) {
        const auto& st = strands[s];
        for (uint32_t k = 0; k < P; ++k) {
            Vec3 T = (k == 0) ? norm(st.pts[1] - st.pts[0])
                   : (k + 1 == P) ? norm(st.pts[P - 1] - st.pts[P - 2])
                   : norm(st.pts[k + 1] - st.pts[k - 1]);
            FBH2Vertex48 v{};
            v.pos[0] = float(st.pts[k].x); v.pos[1] = float(st.pts[k].y); v.pos[2] = float(st.pts[k].z);
            v.tan[0] = float(T.x); v.tan[1] = float(T.y); v.tan[2] = float(T.z);
            v.col[0] = float(st.baseColor.x); v.col[1] = float(st.baseColor.y); v.col[2] = float(st.baseColor.z);
            v.uParam = float(k) / float(P - 1);
            v.radScale = float(st.radiusScale);
            v.meta = st.strandMeta;
            buf[(size_t)s * P + k] = v;
        }
    }
    ofs.write(reinterpret_cast<const char*>(buf.data()), std::streamsize(buf.size() * sizeof(FBH2Vertex48)));
    return bool(ofs);
}

// ============================================================================
// Coupled 90f Wind + 60f Yaw Animation Audit Using Shared LiveHairSimSession
// ============================================================================
static int runCoupledAnimationSuite(const TriBVH& bvh, const HeadAnatomy& a, const std::string& style,
                                    const PigmentConfig& pig, const std::string& outDir, uint32_t seed,
                                    bool stressMode = false) {
    int pts = (style == "long_curly") ? 32 : 20;
    auto g0 = generateV5Hair7Style(bvh, a, style, pig, 18000, pts, seed);

    LiveHairSimSession sim;
    sim.init(bvh, a, style, g0.strands, 16, 0);
    std::vector<StrandOut> curFrame = g0.strands;
    int N = sim.N, M = sim.M, nG = sim.nG;
    int fallbackCount = 0;

    auto exportAndAuditKey = [&](const std::string& tag, bool writeBin, double physMs, double skinMs,
                                 const std::vector<std::vector<Vec3>>* prevForSwept) {
        std::vector<std::vector<Vec3>> raw(N);
        double tipDispSum = 0.0, spreadVar = 0.0, maxJumpMm = 0.0;
        Vec3 meanTipDelta{0, 0, 0};
        for (int i = 0; i < N; ++i) {
            raw[i] = curFrame[i].pts;
            Vec3 td = raw[i][M - 1] - g0.strands[i].pts[M - 1];
            tipDispSum += len2(td);
            meanTipDelta += td;
            if (prevForSwept) {
                for (int k = 1; k < M; ++k)
                    maxJumpMm = std::max(maxJumpMm, len(raw[i][k] - (*prevForSwept)[i][k]) * 1000.0);
            }
        }
        meanTipDelta = meanTipDelta / std::max(1, N);
        for (int i = 0; i < N; ++i) {
            Vec3 td = raw[i][M - 1] - g0.strands[i].pts[M - 1];
            spreadVar += len2(td - meanTipDelta);
        }
        double tipRmsMm = std::sqrt(tipDispSum / std::max(1, N)) * 1000.0;
        double cohesionStdMm = std::sqrt(spreadVar / std::max(1, N)) * 1000.0;
        auto aud = auditStrandsExact(bvh, a, raw, sim.allRestL, prevForSwept);

        std::string fpath;
        if (writeBin) {
            fpath = outDir + "/" + style + "_" + tag + ".fbh2";
            writeFBH2(fpath, curFrame);
        }
        std::cout << "ANIM_KEY " << style << " " << tag
                  << " phys_ms=" << std::fixed << std::setprecision(2) << physMs
                  << " skin_ms=" << skinMs
                  << " tip_rms_mm=" << tipRmsMm
                  << " cohesion_std_mm=" << cohesionStdMm
                  << " max_jump_mm=" << maxJumpMm
                  << " pen=" << aud.vert_pen
                  << " cross=" << aud.seg_cross
                  << " seg0_cross=" << aud.seg0_cross
                  << " swept_cross=" << aud.swept_cross
                  << " fallbacks=" << fallbackCount
                  << " max_strain_pct=" << std::setprecision(4) << aud.max_strain_pct
                  << " file=" << (writeBin ? fpath : "none") << "\n";
        return aud;
    };

    int totGuidePen90 = 0, totGuideCross90 = 0, totGuideSwept90 = 0;
    int totFollPen90 = 0, totFollCross90 = 0, totFollSwept90 = 0;
    double physSum90 = 0.0, skinSum90 = 0.0, skinLod25Sum = 0.0, maxGuideJump90 = 0.0;
    exportAndAuditKey(stressMode ? "stress_f00_rest" : "f00_rest", !stressMode, 0.0, 0.0, nullptr);

    double wMul = stressMode ? 1.90 : 1.0;
    Vec3 peakWind = ((style == "long_curly") ? Vec3{4.6, 0.4, -2.6} : Vec3{8.0, 0.5, -1.8}) * wMul;
    auto prevGPos = sim.gPos;

    for (int f = 1; f <= 89; ++f) {
        double env = (f <= 25) ? smoothstep(0.0, 25.0, double(f))
                   : (f <= 50) ? 1.0
                   : (1.0 - smoothstep(50.0, 72.0, double(f)));
        prevGPos = sim.gPos;
        double pms = sim.stepGuides(peakWind * env, 0.0, f / 60.0, stressMode);
        physSum90 += pms;
        for (int gi = 0; gi < nG; ++gi)
            for (int k = 1; k < M; ++k)
                maxGuideJump90 = std::max(maxGuideJump90, len(sim.gPos[gi][k] - prevGPos[gi][k]) * 1000.0);

        auto gaud = auditStrandsExact(bvh, a, sim.gPos, sim.gRestL, &prevGPos);
        totGuidePen90 += gaud.vert_pen;
        totGuideCross90 += gaud.seg_cross;
        totGuideSwept90 += gaud.swept_cross;

        double sms = sim.skinFollowers(curFrame, 1, true);
        skinSum90 += sms;
        if (f == 45) {
            double s25 = 0.0;
            for (int r = 0; r < 5; ++r) s25 += sim.skinFollowers(curFrame, 4, false);
            skinLod25Sum = s25 / 5.0;
            sim.skinFollowers(curFrame, 1, false);
        }

        bool isKey = (f == 25 || f == 45 || f == 70 || f == 89);
        if (isKey || (f % 5 == 0)) {
            std::vector<std::vector<Vec3>> raw(N);
            for (int i = 0; i < N; ++i) raw[i] = curFrame[i].pts;
            auto faud = auditStrandsExact(bvh, a, raw, sim.allRestL, &sim.prevFollPts);
            totFollPen90 += faud.vert_pen;
            totFollCross90 += faud.seg_cross;
            totFollSwept90 += faud.swept_cross;
        }
        if (f == 25) exportAndAuditKey(stressMode ? "stress_f25" : "f25_gust_ramp", !stressMode, pms, sms, &sim.prevFollPts);
        else if (f == 45) exportAndAuditKey(stressMode ? "stress_f45_hurricane" : "f45_gust_peak", true, pms, sms, &sim.prevFollPts);
        else if (f == 70) exportAndAuditKey(stressMode ? "stress_f70" : "f70_recover", !stressMode, pms, sms, &sim.prevFollPts);
        else if (f == 89) exportAndAuditKey(stressMode ? "stress_f89_settled" : "f89_settled", !stressMode, pms, sms, &sim.prevFollPts);
    }

    // SEQUENCE 2: 60-Frame Head-Turn Inertia & Settle (or +-45deg Shake in stress mode!)
    sim.resetToRest();
    curFrame = g0.strands;
    int totYawPen = 0, totYawCross = 0, totYawSwept = 0;
    int totYawFollPen = 0, totYawFollCross = 0, totYawFollSwept = 0;
    double yawPhysSum = 0.0, yawSkinSum = 0.0;
    for (int f = 1; f <= 60; ++f) {
        double t = f / 60.0;
        double yawRate = stressMode
            ? ((f <= 42) ? (5.2 * std::sin(2.0 * PI * f / 21.0)) : 0.0)
            : ((f <= 35) ? (2.8 * std::sin(PI * f / 35.0)) : 0.0);
        prevGPos = sim.gPos;
        double pms = sim.stepGuides({0, 0, 0}, yawRate, t, stressMode);
        yawPhysSum += pms;
        auto gaud = auditStrandsExact(bvh, a, sim.gPos, sim.gRestL, &prevGPos);
        totYawPen += gaud.vert_pen;
        totYawCross += gaud.seg_cross;
        totYawSwept += gaud.swept_cross;

        double sms = sim.skinFollowers(curFrame, 1, true);
        yawSkinSum += sms;

        if (f % 10 == 0 || f == 28 || f == 60) {
            std::vector<std::vector<Vec3>> raw(N);
            for (int i = 0; i < N; ++i) raw[i] = curFrame[i].pts;
            auto faud = auditStrandsExact(bvh, a, raw, sim.allRestL, &sim.prevFollPts);
            totYawFollPen += faud.vert_pen;
            totYawFollCross += faud.seg_cross;
            totYawFollSwept += faud.swept_cross;
        }
        if (f == 28) exportAndAuditKey(stressMode ? "stress_shake_peak" : "yaw_peak", true, pms, sms, &sim.prevFollPts);
        else if (f == 60) exportAndAuditKey(stressMode ? "stress_shake_settled" : "yaw_settled", !stressMode, pms, sms, &sim.prevFollPts);
    }

    std::cout << "ANIM_SUMMARY " << style
              << " mode=" << (stressMode ? "stress" : "normal")
              << " bind_ms=" << std::fixed << std::setprecision(2) << sim.bindMs
              << " wind90_avg_phys_ms=" << (physSum90 / 89.0)
              << " wind90_avg_skin_ms=" << (skinSum90 / 89.0)
              << " wind90_lod25_skin_ms=" << skinLod25Sum
              << " wind90_guide_pen=" << totGuidePen90
              << " wind90_guide_cross=" << totGuideCross90
              << " wind90_guide_swept=" << totGuideSwept90
              << " wind90_foll_pen=" << totFollPen90
              << " wind90_foll_cross=" << totFollCross90
              << " wind90_foll_swept=" << totFollSwept90
              << " wind90_max_guide_jump_mm=" << maxGuideJump90
              << " yaw60_avg_phys_ms=" << (yawPhysSum / 60.0)
              << " yaw60_avg_skin_ms=" << (yawSkinSum / 60.0)
              << " yaw60_guide_pen=" << totYawPen
              << " yaw60_guide_cross=" << totYawCross
              << " yaw60_guide_swept=" << totYawSwept
              << " yaw60_foll_pen=" << totYawFollPen
              << " yaw60_foll_cross=" << totYawFollCross
              << " yaw60_foll_swept=" << totYawFollSwept
              << " fallbacks=" << fallbackCount << "\n";
    return 0;
}

} // namespace v5h7
