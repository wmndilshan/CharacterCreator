#pragma once
// FaceBuilder Final Production — guide simulation + exact GPU-equivalent rendered-strand skinning.
//
// Improvements over Hair Recovery:
//  * Dynamic elastic secondary motion for coiled buns (pinned to tie base, high damped spring)
//  * Coherent braid-tail aerodynamics & twist-free parallel transport (no tail unravelling/fuzzing)
//  * Per-lock aerodynamic drag variation + cranial leeward wake (natural lock separation in 9 m/s gale)
//  * Anterior facial keep-out shield (prevents gale-blown strands from slicing across eyes/nose/mouth)
//  * Vertex + segment-midpoint continuous SDF collision + 64^3 union-volume rendered-vertex clamp
//  * 2-thread worker cap option to eliminate 4-core CPU contention with the OpenGL main loop

#include "Groom.hpp"

#include <chrono>

namespace fbh {

struct SimParams {
    glm::vec3 gravity{0.0f, -9.81f, 0.0f};
    float damping = 1.65f;          // 1/s air damping
    float dftlDamping = 0.86f;
    float stiffnessScale = 1.0f;
    float bendScale = 1.0f;
    float friction = 0.25f;         // hair-hair velocity smoothing (coherent locks)
    glm::vec3 windDir{1.0f, 0.0f, 0.0f};
    float windSpeed = 0.0f;         // m/s
    float gustiness = 0.5f;
    float turbulence = 0.26f;
    float drag = 1.65f;             // 1/s, air drag on the hair's own velocity
    float windLoad = 0.15f;         // 1/m, quadratic bulk wind load: a = windLoad*|v_rel|*v_rel (4 m/s -> 2.4 m/s^2)
    float windLinear = 0.0f;        // 1 = previous linear wind model (drag * wind), kept for A/B only
    float pendulum = 1.0f;          // gravity-equivalent restoring stiffness of hanging lengths (0 = old behaviour)
    float gravityCompensation = 1.0f;
    int substeps = 1;
    bool collide = true;
    float collisionRadius = 0.0022f;
    int workerThreads = 0;          // 0 = OpenMP default, >0 = capped worker threads (e.g. 2 in live GL loop)
};

struct SimStats {
    double ms = 0.0;
    float maxStretch = 0.0f;       // relative segment length error after the step
    float maxStretchAbsM = 0.0f;   // absolute segment length error (metres, measured in double from the stored floats)
    float maxStretchExcess = 0.0f; // relative error in excess of the float32 representation floor of the segment
    int penetrations = 0;          // dynamic guide points inside head/body after the step
    float maxSpeed = 0.0f;
};

class HairSim {
public:
    void init(const Groom& g, const HeadModel* head) {
        H = head;
        headDeformed = (head != nullptr) ? head->isDeformed : false;
        M = g.M;
        nG = int(g.guideGroup.size());
        rest = g.guideRest;
        restFrame = g.guideRestFrame;
        group = g.guideGroup;
        pinned = g.guidePinned;
        stiff = g.guideStiff;
        localStiff = g.guideLocalStiff;
        isBraid.assign(nG, 0);
        lockDrag.assign(nG, 1.0f);
        for (int gi = 0; gi < nG; ++gi) {
            int grp = group[gi];
            if (grp >= 2 && size_t(grp - 2) < g.spec.ties.size()) {
                auto k = g.spec.ties[grp - 2].kind;
                if (k == TieKind::Braid || k == TieKind::ScalpBraid) isBraid[gi] = 1;
            }
            lockDrag[gi] = isBraid[gi] ? 1.0f : (0.72f + 0.56f * hash11(uint32_t(gi) * 7919u + 13u));
        }
        segLen.assign(size_t(nG) * M, 0.0f);
        for (int gi = 0; gi < nG; ++gi)
            for (int k = 1; k < M; ++k) segLen[idx(gi, k)] = glm::length(rest[idx(gi, k)] - rest[idx(gi, k - 1)]);
        x = rest;
        v.assign(x.size(), glm::vec3(0.0f));
        frames = restFrame;
        contact.assign(x.size(), glm::vec4(0.0f, 1.0f, 0.0f, 1.0f));
        lastM = glm::mat4(1.0f);
    }

    void reset(const glm::mat4& headM) {
        for (size_t i = 0; i < x.size(); ++i) x[i] = glm::vec3(headM * glm::vec4(rest[i], 1.0f));
        std::fill(v.begin(), v.end(), glm::vec3(0.0f));
        for (int gi = 0; gi < nG; ++gi) {
            int pin = std::min(pinned[gi], M);
            for (int k = 0; k < M; ++k) {
                contact[idx(gi, k)].w = (!headDeformed && k + 1 < pin) ? 1.0f : 0.0f;
            }
        }
        lastM = headM;
        computeFrames(headM);
    }

    // Kinematic pose for the manual-groom live preview: guide nodes at `headSpacePos` (nG * M, head space), at rest,
    // frames re-derived against the bound rest curves, so the GPU skinning carries every render strand along.
    bool poseTo(const std::vector<glm::vec3>& headSpacePos, const glm::mat4& headM) {
        if (headSpacePos.size() != x.size()) return false;
        for (size_t i = 0; i < x.size(); ++i) x[i] = glm::vec3(headM * glm::vec4(headSpacePos[i], 1.0f));
        std::fill(v.begin(), v.end(), glm::vec3(0.0f));
        lastM = headM;
        computeFrames(headM);
        return true;
    }

    void step(float dt, const glm::mat4& headM, const SimParams& P, float time) {
        auto t0 = std::chrono::high_resolution_clock::now();
        dt = glm::clamp(dt, 1e-4f, 1.0f / 30.0f);
        int ns = std::max(1, P.substeps);
        if (P.windSpeed > 6.0f && ns < 2) ns = 2; // extra substep in gale wind for rock-solid smoothness
        float h = dt / float(ns);
        glm::mat4 Mi = glm::inverse(headM);
        for (int s = 0; s < ns; ++s) {
            float a = float(s + 1) / float(ns);
            glm::mat4 Ms = interpolate(lastM, headM, a);
            glm::mat4 Msi = glm::inverse(Ms);
            float tt = time + h * float(s);
            substep(h, Ms, Msi, P, tt);
        }
        if (P.friction > 0.0f) hairFriction(P.friction);
        lastM = headM;
        computeFrames(headM, P.workerThreads);
        if ((++stepCount % 8) != 1 && !alwaysAudit) {
            stats.ms = std::chrono::duration<double, std::milli>(std::chrono::high_resolution_clock::now() - t0).count();
            return;
        }
        float ms = 0.0f, vmax = 0.0f, msAbs = 0.0f, msEx = 0.0f;
        int pen = 0;
        int nAuditThreads = P.workerThreads > 0 ? P.workerThreads : 4;
        (void)nAuditThreads;
        #ifdef _OPENMP
        #pragma omp parallel for reduction(+:pen) reduction(max:ms, vmax, msAbs, msEx) schedule(static) num_threads(nAuditThreads) if(nG > 64 && nAuditThreads > 1)
        #endif
        for (int gi = 0; gi < nG; ++gi) {
            for (int k = 1; k < M; ++k) {
                size_t i = idx(gi, k);
                float L = segLen[i];
                if (k >= pinned[gi] && L > 1e-4f) {
                    ms = std::max(ms, std::abs(glm::length(x[i] - x[i - 1]) - L) / L);
                    // exact length of the stored geometry, and the float32 floor: each endpoint coordinate is rounded
                    // to half an ULP of its magnitude, so |len - L| can reach sqrt(3) ULP(max|coord|) without any drift
                    double dx = double(x[i].x) - x[i - 1].x, dy = double(x[i].y) - x[i - 1].y, dz = double(x[i].z) - x[i - 1].z;
                    double dl = std::abs(std::sqrt(dx * dx + dy * dy + dz * dz) - double(L));
                    float mag = std::max({std::abs(x[i].x), std::abs(x[i].y), std::abs(x[i].z), std::abs(x[i - 1].x), std::abs(x[i - 1].y), std::abs(x[i - 1].z)});
                    double ulp = double(std::nextafter(mag, 2.0f * mag + 1.0f) - mag);
                    double floorM = 1.7320508 * ulp + double(L) * 1.2e-7; // + the float rounding of L itself
                    msAbs = std::max(msAbs, float(dl));
                    msEx = std::max(msEx, float(std::max(0.0, dl - floorM) / L));
                }
                vmax = std::max(vmax, glm::length(v[i]));
                if (k >= pinned[gi] && P.collide) {
                    glm::vec3 q(Mi * glm::vec4(x[i], 1.0f));
                    if (H->sdf(q) < -0.0005f) pen++;
                }
            }
        }
        stats.maxStretch = ms;
        stats.maxStretchAbsM = msAbs;
        stats.maxStretchExcess = msEx;
        stats.penetrations = pen;
        stats.maxSpeed = vmax;
        stats.ms = std::chrono::duration<double, std::milli>(std::chrono::high_resolution_clock::now() - t0).count();
    }

    const std::vector<glm::vec3>& positions() const { return x; }
    const std::vector<glm::quat>& outFrames() const { return frames; }
    const std::vector<glm::vec4>& outContact() const { return contact; }
    SimStats stats;
    bool alwaysAudit = false;
    bool headDeformed = false;

private:
    long stepCount = 0;
    const HeadModel* H = nullptr;
    int M = 24, nG = 0;
    std::vector<glm::vec3> rest, x, v;
    std::vector<glm::quat> restFrame, frames;
    std::vector<glm::vec4> contact;
    std::vector<int> group, pinned;
    std::vector<uint8_t> isBraid;
    std::vector<float> stiff, localStiff, segLen, lockDrag;
    glm::mat4 lastM{1.0f};
    std::vector<glm::vec3> gridV;
    std::vector<float> gridW;

    size_t idx(int g, int k) const { return size_t(g) * M + k; }

    static glm::mat4 interpolate(const glm::mat4& A, const glm::mat4& B, float t) {
        glm::quat qa = glm::normalize(glm::quat_cast(glm::mat3(A)));
        glm::quat qb = glm::normalize(glm::quat_cast(glm::mat3(B)));
        if (glm::dot(qa, qb) < 0.0f) qb = -qb;
        glm::quat q = glm::normalize(glm::slerp(qa, qb, t));
        glm::mat4 R = glm::mat4_cast(q);
        R[3] = glm::mix(A[3], B[3], t);
        return R;
    }

    // Wind with gusts, multi-scale turbulence, per-lock drag heterogeneity, and cranial leeward wake
    // so gale wind moves in organic locks rather than a flat uniform sheet.
    glm::vec3 windAtGuide(int gi, const glm::vec3& samplePos, const glm::vec3& headCenterW,
                          float t, const SimParams& P) const {
        if (P.windSpeed <= 0.0f) return glm::vec3(0.0f);
        glm::vec3 wd = glm::normalize(P.windDir + glm::vec3(1e-7f, 0.0f, 0.0f));
        float gust = 1.0f + P.gustiness * (0.55f * std::sin(t * 1.35f) + 0.45f * std::sin(t * 3.6f + 1.1f));
        // Coherent turbulence for braid groups; lock-varied turbulence for loose hair
        glm::vec3 noiseCoord = isBraid[gi]
            ? (headCenterW * 4.0f + glm::vec3(float(group[gi]) * 3.1f + t * 1.1f, t * 0.7f, -t * 0.9f))
            : (samplePos * 7.5f + glm::vec3(t * 1.3f, t * 0.85f + float(gi % 37) * 0.2f, -t * 1.05f));
        glm::vec3 turb = vnoise3(noiseCoord) * 2.2f;
        // Leeward cranial wake: hair sheltered behind the skull sees softer eddy wind + slight upward lift
        float lee = glm::dot(samplePos - headCenterW, wd);
        float wake = 0.52f + 0.48f * glm::smoothstep(0.06f, -0.06f, lee);
        glm::vec3 lift(0.0f, 0.08f * P.windSpeed * (1.0f - wake), 0.0f);
        return (wd * P.windSpeed * gust * wake + turb * P.windSpeed * P.turbulence + lift) * lockDrag[gi];
    }

    void substep(float h, const glm::mat4& Ms, const glm::mat4& Msi, const SimParams& P, float t) {
        glm::mat3 R(Ms);
        glm::vec3 headCW = glm::vec3(Ms * glm::vec4(H->C, 1.0f));
        int nThreads = P.workerThreads > 0 ? P.workerThreads : 4;
        (void)nThreads;
        #ifdef _OPENMP
        #pragma omp parallel for schedule(static) num_threads(nThreads) if(nThreads > 1)
        #endif
        for (int gi = 0; gi < nG; ++gi) {
            int pin = std::min(pinned[gi], M);
            glm::vec3 p[64];
            glm::vec3 d[64];
            for (int k = 0; k < pin; ++k) {
                size_t i = idx(gi, k);
                glm::vec3 nx(Ms * glm::vec4(rest[i], 1.0f));
                v[i] = (nx - x[i]) / h;
                x[i] = nx;
                p[k] = nx;
                contact[i].w = (!headDeformed && k + 1 < pin) ? 1.0f : 0.0f; // rigid rest-cleared scalp segments skip redundant GPU 3D-SDF clamp
            }
            if (pin >= M) continue;
            float gs = glm::clamp(stiff[gi] * P.stiffnessScale, 0.0f, 1.0f);
            glm::vec3 wSample = isBraid[gi] ? x[idx(gi, pin)] : x[idx(gi, 0)];
            glm::vec3 wB = windAtGuide(gi, wSample, headCW, t, P);
            float wPh = t * 6.0f + (isBraid[gi] ? float(group[gi]) * 1.93f : float(gi) * 0.37f);
            float ls = glm::clamp(localStiff[gi] * P.bendScale, 0.0f, 1.0f);
            glm::vec3 vRoot = v[idx(gi, std::max(0, pin - 1))];
            float kG = gs * 260.0f, kL = ls * 540.0f;
            float cG = 2.0f * 0.82f * std::sqrt(kG + kL);
            for (int k = pin; k < M; ++k) {
                size_t i = idx(gi, k);
                glm::vec3 tan = glm::normalize(x[i] - x[i - 1] + glm::vec3(1e-9f));
                // Air: linear drag on the hair's own velocity, plus a quadratic (bulk, porous) wind load on the
                // relative velocity. The old linear wind term (drag * wind) gave 6.6 m/s^2 at 4 m/s against only
                // the weak styling spring, so loose lengths streamed ~0.3-0.6 m (hair blown across the face).
                glm::vec3 wv = wB * (1.0f + 0.25f * std::sin(wPh - float(k) * 0.45f));
                glm::vec3 vperp = v[i] - tan * glm::dot(v[i], tan);
                glm::vec3 relW = wv - v[i];
                relW -= tan * glm::dot(relW, tan);
                glm::vec3 acc = (P.gravity - R * P.gravity * P.gravityCompensation) - vperp * P.drag
                              + relW * (glm::length(relW) * P.windLoad) + (wv - tan * glm::dot(wv, tan)) * (P.drag * P.windLinear);
                float fall = 1.0f - 0.75f * float(k - pin) / float(std::max(1, M - 1 - pin));
                glm::vec3 tg(Ms * glm::vec4(rest[i], 1.0f));
                acc += (tg - x[i]) * (kG * fall);
                // Gravity is cancelled so the groom is an exact rest equilibrium; a hanging strand is still held by
                // gravity against sideways loads like a pendulum (restoring g*d/s at arc length s from its pinned
                // root), so that restoring stiffness is kept: zero at rest, ~atan(a/g) deflection under a load a.
                if (P.gravityCompensation > 0.0f) {
                    float sFromPin = std::max(0.03f, segLen[i] * float(k - pin + 1));
                    glm::vec3 d = tg - x[i];
                    glm::vec3 gdir = glm::normalize(P.gravity);
                    d -= gdir * glm::dot(d, gdir);
                    acc += d * (glm::length(P.gravity) * P.gravityCompensation * P.pendulum / sFromPin);
                }
                if (k >= 2) {
                    glm::vec3 r0 = R * (rest[i - 1] - rest[i - 2]);
                    glm::vec3 c0 = x[i - 1] - x[i - 2];
                    glm::vec3 seg = rotationBetween(r0, c0) * (R * (rest[i] - rest[i - 1]));
                    acc += (x[i - 1] + seg - x[i]) * kL;
                }
                acc -= (v[i] - vRoot) * (cG * (0.4f + 0.6f * fall));
                v[i] += acc * h;
                v[i] *= std::max(0.0f, 1.0f - P.damping * h);
                p[k] = x[i] + v[i] * h;
            }
            bool touching[64] = {false};
            float nodeSd[64];
            for (int k = 0; k < M; ++k) nodeSd[k] = 0.0f;
            const bool checkFaceShield = (group[gi] != 1); // non-bang hair never slices across eyes/nose/mouth
            auto collide = [&](int k) {
                glm::vec3 q(Msi * glm::vec4(p[k], 1.0f));
                glm::vec3 g;
                float sd = H->sdf(q, g);
                nodeSd[k] = sd;
                contact[idx(gi, k)] = glm::vec4(R * g, std::max(sd, P.collisionRadius));
                if (sd < P.collisionRadius) {
                    if (sd < -0.003f) {
                        glm::vec3 q0(Msi * glm::vec4(x[idx(gi, k)], 1.0f));
                        glm::vec3 g0;
                        float sd0 = H->sdf(q0, g0);
                        if (sd0 > sd) {
                            glm::vec3 dq = q - q0;
                            q = q0 + (dq - g0 * std::min(0.0f, glm::dot(dq, g0)));
                            sd = H->sdf(q, g);
                        }
                    }
                    if (sd < P.collisionRadius) q += g * (P.collisionRadius - sd);
                    touching[k] = true;
                }
                // Anterior facial keep-out shield (eyes/nose/mouth) during wind or turns
                if (checkFaceShield) {
                    glm::vec3 fg;
                    float fsd = H->faceShieldSdf(q, fg);
                    if (fsd < 0.002f) {
                        float sx = (rest[idx(gi, 0)].x >= H->C.x) ? 1.0f : -1.0f;
                        glm::vec3 slide = safeNorm(fg + glm::vec3(sx * 0.50f, 0.05f, -0.20f), fg);
                        q += slide * (0.002f - fsd);
                        touching[k] = true;
                    }
                }
                if (H->nearEarVolume(q, 0.001f)) {
                    glm::vec3 qPrev(Msi * glm::vec4(p[std::max(0, k - 1)], 1.0f));
                    if (H->clampEar(q, qPrev)) touching[k] = true;
                }
                if (H->clampEarBowl(q, 0.0025f)) touching[k] = true;
                if (touching[k]) p[k] = glm::vec3(Ms * glm::vec4(q, 1.0f));
            };
            for (int k = pin; k < M; ++k) d[k] = glm::vec3(0.0f);
            const float nearThresh = P.collisionRadius + 0.012f;
            for (int it = 0; it < 2; ++it) {
                if (P.collide) {
                    for (int k = pin; k < M; ++k) {
                        if (it == 0 || nodeSd[k] < nearThresh) collide(k);
                    }
                }
                for (int k = pin; k < M; ++k) {
                    size_t i = idx(gi, k);
                    glm::vec3 dir = p[k] - p[k - 1];
                    float l = glm::length(dir);
                    glm::vec3 np = p[k - 1] + (l > 1e-9f ? dir / l : glm::vec3(0, -1, 0)) * segLen[i];
                    d[k] += np - p[k];
                    p[k] = np;
                }
            }
            if (P.collide) {
                // Post-DFTL spherical-arc surface + midpoint projection (gated to near-surface nodes <14mm so free-air locks skip 4x SDF lookups!)
                for (int k = pin; k < M; ++k) {
                    size_t i = idx(gi, k);
                    const glm::vec3 qPk(Msi * glm::vec4(p[k], 1.0f));
                    if (nodeSd[k] < nearThresh || nodeSd[k - 1] < nearThresh ||
                        H->nearEarVolume(qPk, 0.004f) || H->onAuricle(qPk, 0.004f)) {
                        for (int arc = 0; arc < 2; ++arc) {
                            collide(k);
                            glm::vec3 qPrev(Msi * glm::vec4(p[k - 1], 1.0f));
                            glm::vec3 qCur(Msi * glm::vec4(p[k], 1.0f));
                            glm::vec3 gm;
                            glm::vec3 qMid = 0.5f * (qPrev + qCur);
                            float sdm = H->sdf(qMid, gm);
                            float midClr = P.collisionRadius * ((k >= M - 4) ? 0.92f : 0.85f);
                            if (sdm < midClr) {
                                qCur += gm * ((midClr - sdm) * 1.38f);
                                p[k] = glm::vec3(Ms * glm::vec4(qCur, 1.0f));
                                touching[k] = true;
                            }
                            if (H->nearEarVolume(qMid, 0.001f)) {
                                glm::vec3 qMid0 = qMid;
                                if (H->clampEar(qMid, qPrev)) {
                                    qCur += (qMid - qMid0) * 1.25f;
                                    p[k] = glm::vec3(Ms * glm::vec4(qCur, 1.0f));
                                    touching[k] = true;
                                }
                            }
                            {
                                glm::vec3 qMid0 = qMid;
                                if (H->clampEarBowl(qMid, 0.0020f)) {
                                    qCur += (qMid - qMid0) * 1.25f;
                                    p[k] = glm::vec3(Ms * glm::vec4(qCur, 1.0f));
                                    touching[k] = true;
                                }
                            }
                            glm::vec3 dir = p[k] - p[k - 1];
                            float l = glm::length(dir);
                            p[k] = p[k - 1] + (l > 1e-9f ? dir / l : glm::vec3(0, -1, 0)) * segLen[i];
                        }
                    } else {
                        glm::vec3 dir = p[k] - p[k - 1];
                        float l = glm::length(dir);
                        p[k] = p[k - 1] + (l > 1e-9f ? dir / l : glm::vec3(0, -1, 0)) * segLen[i];
                    }
                }
            }
            for (int k = pin; k < M; ++k) {
                size_t i = idx(gi, k);
                glm::vec3 nv = (p[k] - x[i]) / h;
                if (k + 1 < M) nv -= P.dftlDamping * d[k + 1] / h;
                if (touching[k]) nv *= 0.70f;
                float sp = glm::length(nv);
                if (sp > 6.0f) nv *= 6.0f / sp;
                v[i] = nv;
                x[i] = p[k];
            }
        }
    }

    static glm::quat rotationBetween(const glm::vec3& a, const glm::vec3& b) {
        glm::vec3 an = glm::normalize(a + glm::vec3(1e-12f)), bn = glm::normalize(b + glm::vec3(1e-12f));
        float c = glm::dot(an, bn);
        if (c > 0.99999f) return glm::quat(1, 0, 0, 0);
        if (c < -0.9999f) {
            glm::vec3 ax = glm::normalize(glm::cross(an, std::abs(an.x) < 0.9f ? glm::vec3(1, 0, 0) : glm::vec3(0, 1, 0)));
            return glm::angleAxis(3.14159265f, ax);
        }
        glm::vec3 ax = glm::cross(an, bn);
        float s = std::sqrt((1.0f + c) * 2.0f);
        return glm::quat(s * 0.5f, ax.x / s, ax.y / s, ax.z / s);
    }

    void hairFriction(float k) {
        const int N = 20;
        glm::vec3 mn(1e9f), mx(-1e9f);
        for (const auto& p : x) { mn = glm::min(mn, p); mx = glm::max(mx, p); }
        glm::vec3 cell = (mx - mn + glm::vec3(1e-3f)) / float(N);
        gridV.assign(size_t(N) * N * N, glm::vec3(0.0f));
        gridW.assign(size_t(N) * N * N, 0.0f);
        auto cellIdx = [&](const glm::vec3& p) {
            glm::ivec3 c = glm::clamp(glm::ivec3((p - mn) / cell), glm::ivec3(0), glm::ivec3(N - 1));
            return (size_t(c.z) * N + c.y) * N + c.x;
        };
        for (size_t i = 0; i < x.size(); ++i) { size_t c = cellIdx(x[i]); gridV[c] += v[i]; gridW[c] += 1.0f; }
        for (size_t c = 0; c < gridV.size(); ++c) if (gridW[c] > 0) gridV[c] /= gridW[c];
        for (int gi = 0; gi < nG; ++gi)
            for (int kk = std::max(1, pinned[gi]); kk < M; ++kk) {
                size_t i = idx(gi, kk);
                v[i] = glm::mix(v[i], gridV[cellIdx(x[i])], k);
            }
    }

    void computeFrames(const glm::mat4& headM, int workerThreads = 0) {
        glm::quat hq = glm::quat_cast(glm::mat3(headM));
        glm::mat4 Mi = H ? glm::inverse(headM) : glm::mat4(1.0f);
        int nThreads = workerThreads > 0 ? workerThreads : 4;
        (void)nThreads;
        #ifdef _OPENMP
        #pragma omp parallel for schedule(static) num_threads(nThreads) if(nThreads > 1)
        #endif
        for (int gi = 0; gi < nG; ++gi) {
            if (H) {
                for (int k = pinned[gi]; k < M; ++k) {
                    glm::vec3 g;
                    glm::vec3 qn(Mi * glm::vec4(x[idx(gi, k)], 1.0f));
                    contact[idx(gi, k)].w = H->sdf(qn, g);
                    // P9 X72: nodes near an auricle always enter the rendered-fibre clamp (the coarse clearance
                    // cannot see the plate); the ear clamp then runs inside it, GPU and CPU replica alike
                    if (H->nearEarVolume(qn, 0.030f)) contact[idx(gi, k)].w = std::min(contact[idx(gi, k)].w, 0.0f);
                }
            }
            for (int k = 0; k < M; ++k) {
                // pinned (scalp-attached) nodes turn with the head only: a frame derived from the moving free
                // segment swung near-root strand offsets (up to ~9 mm) into the scalp under strong wind
                if (k < pinned[gi]) { frames[idx(gi, k)] = glm::normalize(hq * restFrame[idx(gi, k)]); continue; }
                int a = std::max(0, k - 1), b = std::min(M - 1, k + 1);
                glm::vec3 rt = hq * (rest[idx(gi, b)] - rest[idx(gi, a)]);
                glm::vec3 ct = x[idx(gi, b)] - x[idx(gi, a)];
                glm::quat D = rotationBetween(rt, ct);
                frames[idx(gi, k)] = glm::normalize(D * hq * restFrame[idx(gi, k)]);
            }
        }
    }
};

// Exact CPU replica of the GPU rendered-vertex skinning + 64^3 Head+Body Union SDF surface clamp
// (matches `fbh_strand.vert` bit-for-bit up to FP16 texture precision).
// P10 diagnostic: which clamp branches the last evaluated point took (bit mask), see FBH_CLAMP_TRACE
inline thread_local int gClampTrace = 0;
inline thread_local float gClampGateSlack = 0.0f;
inline thread_local glm::vec4 gClampDbg(0.0f);   // |offset|, node clearance a, node clearance a+1, |point - P0|   // P11: (|offset| + 6 mm) - guide clearance; > 0 = clamp entered
// P11 X97: exact CPU replica of fbhUnionClamp (app/shaders/fbh_clamp.glsl): keep the two identical. The union
// volume is sampled from the same RGBA8 texels with the same texel-centre trilinear mapping as the GPU.
inline float sampleUnionRgba8(const HeadModel& H, const glm::vec3& q, glm::vec3& nrm) {
    const int N = HeadModel::kUnionVolN;
    glm::vec3 gf = glm::clamp((q - H.unionMin) / (H.unionMax - H.unionMin), glm::vec3(0.0f), glm::vec3(1.0f)) * float(N - 1);
    glm::ivec3 b = glm::clamp(glm::ivec3(gf), glm::ivec3(0), glm::ivec3(N - 2));
    glm::vec3 f = gf - glm::vec3(b);
    auto at = [&](int dx, int dy, int dz) -> glm::vec4 {
        const uint8_t* p8 = &H.unionVolRgba8[(((size_t(b.z + dz) * N + (b.y + dy)) * N + (b.x + dx)) * 4)];
        return glm::vec4(float(p8[0]), float(p8[1]), float(p8[2]), float(p8[3])) * (1.0f / 255.0f);
    };
    glm::vec4 raw = glm::mix(glm::mix(glm::mix(at(0, 0, 0), at(1, 0, 0), f.x), glm::mix(at(0, 1, 0), at(1, 1, 0), f.x), f.y),
                             glm::mix(glm::mix(at(0, 0, 1), at(1, 0, 1), f.x), glm::mix(at(0, 1, 1), at(1, 1, 1), f.x), f.y), f.z);
    nrm = glm::vec3(raw) * 2.0f - 1.0f;
    return raw.w * HeadModel::kSdfTexSpan - HeadModel::kSdfTexBias;
}

inline bool clampRenderedPointHead(const HeadModel& H, glm::vec3& qh, const glm::vec3& gh) {
    const float margin = 0.0018f;
    bool moved = false;
    if (qh.y < H.meshBottomY + 0.065f) {
        for (int pass = 0; pass < 3; ++pass) {   // simultaneous (Jacobi) capsule projection, as the shader
            glm::vec3 push(0.0f);
            for (size_t ci = 0; ci < H.body.size() && ci < 5; ++ci) {
                const auto& c = H.body[ci];
                glm::vec3 ab = c.b - c.a;
                float invAb2 = 1.0f / std::max(1e-8f, glm::dot(ab, ab));
                float tc = glm::clamp(glm::dot(qh - c.a, ab) * invAb2, 0.0f, 1.0f);
                glm::vec3 dc = qh - (c.a + ab * tc);
                float rm = c.r + margin;
                float d2 = glm::dot(dc, dc);
                if (d2 < rm * rm) {
                    float lc = std::sqrt(d2);
                    float cd = lc - c.r;
                    glm::vec3 cn = lc > 1e-6f ? dc / lc : glm::vec3(0.0f, 1.0f, 0.0f);
                    if ((ci == 1 || ci == 2) && cn.y < 0.15f) cn = glm::normalize(glm::vec3(cn.x, std::max(0.25f, std::abs(cn.y)), cn.z) + glm::vec3(0.0f, 1e-5f, 0.0f));
                    push += cn * (margin - cd);
                }
            }
            if (glm::dot(push, push) == 0.0f) break;
            qh += push;
            moved = true;
        }
        auto capsMin = [&](const glm::vec3& q) {
            float best = 1e9f;
            for (size_t ci = 0; ci < H.body.size() && ci < 5; ++ci) { glm::vec3 n; best = std::min(best, H.body[ci].dist(q, n)); }
            return best;
        };
        const float cg = (moved && capsMin(qh) < -0.0005f) ? capsMin(gh) : 0.0f;
        if (cg > 0.0002f) {   // guide-anchored escape, as the shader
            gClampTrace |= 16;
            const float need = std::min(margin, 0.5f * cg);
            float lo = 0.0f, hi = 1.0f;
            for (int it = 0; it < 5; ++it) {
                float mid = 0.5f * (lo + hi);
                if (capsMin(glm::mix(gh, qh, mid)) > need) lo = mid; else hi = mid;
            }
            qh = glm::mix(gh, qh, lo);
        }
    }
    if (H.unionVolRgba8.empty()) return moved;
    glm::vec3 invExt = 1.0f / glm::max(H.unionMax - H.unionMin, glm::vec3(1e-4f));
    glm::vec3 uvw = (qh - H.unionMin) * invExt;
    if (uvw.x <= 0.0f || uvw.y <= 0.0f || uvw.z <= 0.0f || uvw.x >= 1.0f || uvw.y >= 1.0f || uvw.z >= 1.0f) return moved;
    glm::vec3 n0;
    float sd = sampleUnionRgba8(H, qh, n0);
    if (sd >= margin - 0.0002f) return moved;   // hysteresis: points the capsule pass left on the margin stay put
    gClampTrace |= 2;
    glm::vec3 hc = 0.5f * (H.unionMin + H.unionMax);
    glm::vec3 rad = glm::normalize(glm::vec3(qh.x - hc.x, std::max(0.0f, qh.y - hc.y) * 0.35f, qh.z - hc.z + 0.012f) + glm::vec3(0.0f, 1e-5f, 0.0f));
    float nl = glm::length(n0);
    glm::vec3 nrm = nl > 0.35f ? n0 / nl : rad;
    glm::vec3 q1 = qh + nrm * (margin - sd);
    glm::vec3 n1;
    float sd1 = sampleUnionRgba8(H, q1, n1);
    if (sd1 < margin && sd1 > sd) {
        float nl1 = glm::length(n1);
        glm::vec3 nrm1 = nl1 > 0.35f ? n1 / nl1 : nrm;
        if (glm::dot(nrm, nrm1) < 0.2f) {
            glm::vec3 bis = glm::normalize(nrm + nrm1 + rad * 0.25f);
            glm::vec3 qb = 0.5f * (qh + q1) + bis * (margin - std::min(sd, sd1) + 0.0015f);
            glm::vec3 nb;
            float sdb = sampleUnionRgba8(H, qb, nb);
            if (sdb > sd1) {
                q1 = qb; sd1 = sdb;
                float nlb = glm::length(nb);
                if (sd1 < margin && nlb > 0.35f) {
                    q1 += (nb / nlb) * (margin - sd1);
                    sd1 = sampleUnionRgba8(H, q1, n1);
                }
            }
        } else {
            q1 += nrm1 * (margin - sd1);
            sd1 = sampleUnionRgba8(H, q1, n1);
        }
    }
    if (sd1 < sd - 0.0001f) {   // the projection went strictly deeper
        gClampTrace |= 8;
        q1 = qh + rad * (margin - sd + 0.003f);
        sd1 = sampleUnionRgba8(H, q1, n1);
    }
    if (sd1 < 0.0006f) {
        glm::vec3 ga = gh;
        glm::vec3 ng;
        float sg = sampleUnionRgba8(H, ga, ng);
        if (sg < margin) {
            float nlg = glm::length(ng);
            ga += (nlg > 0.35f ? ng / nlg : rad) * (margin + 0.0010f - sg);
            sg = sampleUnionRgba8(H, ga, ng);
        }
        const glm::vec3 dga = ga - q1;
        if (sg > 0.0004f && glm::dot(dga, dga) < 0.032f * 0.032f) {
            gClampTrace |= 4;
            const float need = std::min(margin, 0.85f * sg);
            float lo = 0.0f, hi = 1.0f;
            for (int it = 0; it < 5; ++it) {
                float mid = 0.5f * (lo + hi);
                if (sampleUnionRgba8(H, glm::mix(ga, q1, mid), ng) > need) lo = mid; else hi = mid;
            }
            q1 = glm::mix(ga, q1, lo);
        } else {
            q1 += rad * (margin - sd1 + 0.001f);
        }
    }
    qh = q1;
    if (qh.y < H.meshBottomY + 0.065f) {
        glm::vec3 push(0.0f);
        for (size_t ci = 0; ci < H.body.size() && ci < 5; ++ci) {
            const auto& c = H.body[ci];
            glm::vec3 ab = c.b - c.a;
            float invAb2 = 1.0f / std::max(1e-8f, glm::dot(ab, ab));
            float tc = glm::clamp(glm::dot(qh - c.a, ab) * invAb2, 0.0f, 1.0f);
            glm::vec3 dc = qh - (c.a + ab * tc);
            float rm = c.r + margin;
            float d2 = glm::dot(dc, dc);
            if (d2 < rm * rm) {
                float lc = std::sqrt(d2);
                float cd = lc - c.r;
                glm::vec3 cn = lc > 1e-6f ? dc / lc : glm::vec3(0.0f, 1.0f, 0.0f);
                if ((ci == 1 || ci == 2) && cn.y < 0.15f) cn = glm::normalize(glm::vec3(cn.x, std::max(0.25f, std::abs(cn.y)), cn.z) + glm::vec3(0.0f, 1e-5f, 0.0f));
                push += cn * (margin - cd);
            }
        }
        if (glm::dot(push, push) > 0.0f) {
            glm::vec3 qp = qh + push;
            if (sampleUnionRgba8(H, qp, n1) > sd1) qh = qp;
        }
    }
    return true;
}

inline glm::vec3 evalRenderedStrandPointWorld(
    const Groom& g, const HeadModel& H, const HairSim& sim, const glm::mat4& headM,
    const glm::mat4& headInvM, const glm::quat& headQ, int gi, size_t pi) {
    const auto& P = sim.positions();
    const auto& F = sim.outFrames();
    float gp = std::clamp(g.gParam[pi], 0.0f, float(g.M - 1));
    int k0 = std::min(int(gp), g.M - 2);
    float t = gp - float(k0);
    size_t a = size_t(gi) * g.M + k0;
    glm::vec3 G0 = glm::mix(g.guideRest[a], g.guideRest[a + 1], t);
    glm::quat r0 = g.guideRestFrame[a], r1 = g.guideRestFrame[a + 1];
    if (glm::dot(r0, r1) < 0) r1 = -r1;
    glm::vec3 offW = g.pos[pi] - G0;
    glm::vec3 off = glm::transpose(glm::mat3_cast(glm::normalize(r0 * (1.0f - t) + r1 * t))) * offW;
    glm::quat q0 = F[a], q1 = F[a + 1];
    if (glm::dot(q0, q1) < 0) q1 = -q1;
    float wRot = glm::clamp(1.0f - (glm::length(offW) - 0.004f) / 0.016f, 0.15f, 1.0f);
    glm::vec3 offFull = glm::mat3_cast(glm::normalize(q0 * (1.0f - t) + q1 * t)) * off;
    glm::vec3 P0 = glm::mix(P[a], P[a + 1], t);
    glm::vec3 pw = P0 + glm::mix(headQ * offW, offFull, wRot);

    // same clearance gate as the vertex shader: strands of guide nodes far from the head skip the clamp
    const auto& Cn = sim.outContact();
    float nodeClr = (t > 1e-4f) ? std::min(Cn[a].w, Cn[a + 1].w) : Cn[a].w;
    // P11 X97: the interactive line shader's gate and the shared clamp (app/shaders/fbh_clamp.glsl), then the
    // ear-local clamp, in the same order as every hair vertex shader
    gClampTrace = 0;
    gClampGateSlack = glm::length(offW) + 0.006f - nodeClr;
    gClampDbg = glm::vec4(glm::length(offW), Cn[a].w, Cn[a + 1].w, glm::length(pw - P0));
    if (g.u[pi] >= 0.015f && nodeClr < glm::length(offW) + 0.006f) {
        gClampTrace |= 1;
        glm::vec3 qh(headInvM * glm::vec4(pw, 1.0f));
        const glm::vec3 gh(headInvM * glm::vec4(P0, 1.0f));
        bool moved = clampRenderedPointHead(H, qh, gh);
        if (H.clampEar(qh, gh)) moved = true;
        if (moved) pw = glm::vec3(headM * glm::vec4(qh, 1.0f));
    }
    return pw;
}

inline void settleGroom(Groom& g, const HeadModel& head, int steps = 90) {
    if (g.guideGroup.empty()) return;
    HairSim sim;
    sim.init(g, &head);
    sim.reset(glm::mat4(1.0f));
    SimParams P;
    P.damping = 6.0f;
    P.substeps = 1;
    for (int i = 0; i < steps; ++i) sim.step(1.0f / 45.0f, glm::mat4(1.0f), P, 0.0f);
    const auto& x = sim.positions();
    int M = g.M;
    for (size_t gi = 0; gi < g.guideGroup.size(); ++gi) {
        std::vector<glm::vec3> rs(x.begin() + long(gi * M), x.begin() + long((gi + 1) * M));
        std::vector<glm::mat3> F;
        transportFrames(rs, safeNorm(rs[1] - rs[0]) == glm::vec3(0) ? glm::vec3(0, 1, 0) : g.guideRestFrame[gi * M] * glm::vec3(0, 1, 0), F);
        for (int k = 0; k < M; ++k) {
            g.guideRest[gi * M + k] = rs[k];
            g.guideRestFrame[gi * M + k] = glm::quat_cast(F[k]);
        }
    }
}

// Groom whose guide rest is the simulator's own static equilibrium: relaxed for a short silent settle so turning
// physics on does not pop (bun/braid guides jumped 30-75 mm on the first step). Render strands keep their groom
// positions; their guide-frame offsets are derived from the settled guides at upload.
inline Groom generateSettledGroom(const HeadModel& head, const StyleSpec& spec, const GroomSettings& gs, int steps = 60) {
    Groom g = generateGroom(head, spec, gs);
    if (!g.guideGroup.empty()) settleGroom(g, head, steps);
    return g;
}

} // namespace fbh
