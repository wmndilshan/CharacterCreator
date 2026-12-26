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
#include "TorsoSurface.hpp"

#include <chrono>

namespace fbh {

struct SimParams {
    glm::vec3 gravity{0.0f, -9.81f, 0.0f};
    float damping = 1.65f;          // 1/s damping of the motion relative to the head
    float gravityScale = 1.0f;      // 1 = the groom hangs as combed; more pulls it down, less lets it float
    float cohesion = 0.35f;         // 0..1: how much neighbouring guides move as one lock instead of each on its own
    float inertia = 0.70f;          // share of the head's own acceleration a hair feels (packed hair drags its neighbours along)
    float swing = 1.0f;             // 1 = natural; lower is held closer to the head, higher swings further and longer
    float stiffnessScale = 1.0f;
    float bendScale = 1.0f;
    float friction = 0.25f;         // sliding friction on skin and body
    glm::vec3 windDir{1.0f, 0.0f, 0.0f};
    float windSpeed = 0.0f;         // m/s
    float gustiness = 0.5f;
    float turbulence = 0.26f;
    float drag = 1.65f;             // 1/s, air drag on the hair's own velocity
    float windLoad = 0.15f;         // 1/m, quadratic bulk wind load: a = windLoad*|v_rel|*v_rel (4 m/s -> 2.4 m/s^2)
    float windLinear = 0.0f;        // 1 = previous linear wind model (drag * wind), kept for A/B only
    float pendulum = 1.0f;          // gravity-equivalent restoring stiffness of hanging lengths (0 = old behaviour)
    float gravityCompensation = 1.0f;
    int substeps = 1;               // per 1/42 s of simulated time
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
    float maxSpeed = 0.0f;         // of the hair relative to the head it sits on, m/s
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
        buildNeighbours();
        // A hand-combed or photographed groom may lie closer to the skin, the ear or the face than the solver would let
        // hair fall. Near its combed place each point may stay as close as it was combed, so the groom rests as it was made.
        const float full = SimParams().collisionRadius;
        combed.assign(x.size(), glm::vec2(full));
        combedIn.assign(x.size(), 0);
        if (H)
            for (int gi = 0; gi < nG; ++gi)
                for (int k = std::max(1, pinned[gi]); k < M; ++k) {
                    const size_t i = idx(gi, k);
                    glm::vec3 n, q = rest[i];
                    combed[i] = {std::min(full, H->sdf(q, n) - 1e-4f), std::min(full, H->sdf(0.5f * (q + rest[i - 1]), n) - 1e-4f)};
                    if (group[gi] != 1 && H->faceShieldSdf(q, n) < 0.0021f) combedIn[i] |= 1;
                    glm::vec3 e = q, m = 0.5f * (q + rest[i - 1]);
                    if ((H->nearEarVolume(q, 0.001f) && H->clampEar(e, rest[i - 1])) || H->clampEarBowl(e, 0.0026f)) combedIn[i] |= 2;
                    if ((H->nearEarVolume(m, 0.001f) && H->clampEar(m, rest[i - 1])) || H->clampEarBowl(m, 0.0021f)) combedIn[i] |= 4;
                }
    }

    void reset(const glm::mat4& headM) {
        for (size_t i = 0; i < x.size(); ++i) x[i] = glm::vec3(headM * glm::vec4(rest[i], 1.0f));
        std::fill(v.begin(), v.end(), glm::vec3(0.0f));
        headV.clear();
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
        // the head was placed somewhere else (a loaded pose, a jump on the timeline): the hair arrives with it
        const glm::vec3 cA(lastM * glm::vec4(H->C, 1.0f)), cB(headM * glm::vec4(H->C, 1.0f));
        const float turn = glm::dot(glm::vec3(lastM[1]), glm::vec3(headM[1])), yawTurn = glm::dot(glm::vec3(lastM[2]), glm::vec3(headM[2]));
        if (glm::length(cA - cB) > 0.35f || turn < 0.0f || yawTurn < 0.0f) { reset(headM); return; }
        // real time down to 10 frames a second, in steps of about 1/42 s (a slow frame used to slow the hair down)
        dt = glm::clamp(dt, 1e-4f, 1.0f / 10.0f);
        int ns = std::clamp(int(std::ceil(dt * 42.0f - 0.20f)), 1, 3) * std::max(1, P.substeps);   // never more than 3: a slow step made the next one slower
        float h = dt / float(ns);
        glm::mat4 Mi = glm::inverse(headM);
        feelHead(dt, headM, P);
        glm::mat4 Mp = lastM;
        for (int s = 0; s < ns; ++s) {
            float a = float(s + 1) / float(ns);
            glm::mat4 Ms = interpolate(lastM, headM, a);
            substep(h, Mp, Ms, glm::inverse(Ms), P, time + h * float(s));
            Mp = Ms;
        }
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
                vmax = std::max(vmax, glm::length(vRel[i]));
                if (k >= pinned[gi] && P.collide) {
                    glm::vec3 q(Mi * glm::vec4(x[i], 1.0f));
                    if (bodySdf(q) < -0.0005f) pen++;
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

    // Where the torso is, as seen from the head: rest head space -> head space now (identity = as at rest). Call between
    // steps. Returns the posed shoulder and torso capsules for the shaders.
    const std::vector<Capsule>& setBody(const glm::mat4& torsoInHead, float clothing = 0.0f) {
        surface.place(torsoInHead);
        if (!H) { posedBody.clear(); return posedBody; }
        posedBody = H->body;
        for (size_t i = 1; i < posedBody.size(); ++i) posedBody[i].r += clothing;
        posedTop = -1e9f;
        for (auto& c : posedBody) { c.a = glm::vec3(torsoInHead * glm::vec4(c.a, 1.0f)); c.b = glm::vec3(torsoInHead * glm::vec4(c.b, 1.0f)); posedTop = std::max(posedTop, std::max(c.a.y, c.b.y) + c.r); }
        return posedBody;
    }
    void clearBody() { posedBody.clear(); surface.on = false; }
    TorsoSurface surface;             // the real skin and clothes, when the caller fills it (between steps)
    glm::vec3 torsoTop() const { return H ? glm::vec3(H->C.x, H->meshBottomY + 0.045f, H->C.z - 0.010f) : glm::vec3(0.0f); }
    bool reachesTorso() const {       // hair that ends above the shoulders never asks
        for (const auto& r : rest) if (r.y < torsoTop().y + 0.03f) return true;
        return false;
    }
    const std::vector<glm::vec3>& positions() const { return x; }
    // The same guides on a head whose surface changed (an expression, a slider): the motion goes on instead of starting again
    void setHead(const HeadModel* head) { H = head; headDeformed = head != nullptr && head->isDeformed; }
    // A push for trying out the motion: tips get all of it, roots nothing.
    void push(const glm::vec3& velocity) {
        for (int gi = 0; gi < nG; ++gi)
            for (int k = pinned[gi]; k < M; ++k) v[idx(gi, k)] += velocity * (float(k - pinned[gi] + 1) / float(M - pinned[gi]));
    }
    // share of the free points that move against the head faster than `speed` (m/s)
    float movingShare(float speed = 0.02f) const {
        size_t n = 0, all = 0;
        for (int gi = 0; gi < nG; ++gi)
            for (int k = pinned[gi]; k < M; ++k) { ++all; n += glm::dot(vRel[idx(gi, k)], vRel[idx(gi, k)]) > speed * speed; }
        return all ? float(n) / float(all) : 0.0f;
    }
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
    static constexpr int kNb = 6;
    std::vector<int> nb;                    // nG * kNb nearest guides of the same group that run the same way, -1 = none
    std::vector<glm::vec3> moved;           // head space move of the last step, and per guide how far the next may go
    std::vector<float> calm;
    std::vector<glm::vec3> headV, push_;    // velocity of the head at each point in the last step, and what the hair feels of its change
    std::vector<glm::vec3> disp, vRel;      // head space displacement from rest; world velocity relative to the head

    size_t idx(int g, int k) const { return size_t(g) * M + k; }
    std::vector<glm::vec2> combed;    // clearance each point (x) and the middle of the segment before it (y) was combed with
    std::vector<uint8_t> combedIn;    // combed over the face (1), on the ear (2), segment middle on the ear (4)
    float posedTop = 1e9f;            // highest point of posedBody
    std::vector<Capsule> posedBody;   // empty: the torso moves with the head
    float bodySdf(const glm::vec3& q, glm::vec3& g) const {
        float d = H->sdf(q, g, posedBody.empty() ? nullptr : &posedBody, posedTop);
        if (surface.on) { glm::vec3 n; const float s = surface.dist(q, n); if (s < d) { d = s; g = n; } }
        return d;
    }
    float bodySdf(const glm::vec3& q) const { glm::vec3 g; return bodySdf(q, g); }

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

    // The head carries the hair: every point takes over the change of the head's velocity, and feels a share of it as a
    // push the other way. That push levels off near gravity, so running and jumping swing the hair and do not throw it
    // over the head.
    void feelHead(float dt, const glm::mat4& headM, const SimParams& P) {
        const float share = glm::clamp(P.inertia * std::sqrt(glm::clamp(P.swing, 0.05f, 3.0f)), 0.0f, 1.0f), most = 7.5f;
        const bool fresh = headV.size() != x.size();
        if (fresh) { headV.assign(x.size(), glm::vec3(0.0f)); push_.assign(x.size(), glm::vec3(0.0f)); }
        for (size_t i = 0; i < x.size(); ++i) {
            const glm::vec3 now = (glm::vec3(headM * glm::vec4(rest[i], 1.0f)) - glm::vec3(lastM * glm::vec4(rest[i], 1.0f))) / dt;
            const glm::vec3 dv = fresh ? glm::vec3(0.0f) : now - headV[i];
            headV[i] = now;
            v[i] += dv;
            const glm::vec3 a = dv * (share / dt);
            push_[i] = glm::mix(push_[i], -a / (1.0f + glm::length(a) / most), 0.6f);   // uneven frame times are not felt as knocks
        }
    }

    void buildNeighbours() {
        nb.assign(size_t(nG) * kNb, -1);
        disp.assign(x.size(), glm::vec3(0.0f));
        vRel.assign(x.size(), glm::vec3(0.0f));
        moved.assign(x.size(), glm::vec3(0.0f));
        calm.assign(size_t(nG), 1.0f);
        #ifdef _OPENMP
        #pragma omp parallel for schedule(static) num_threads(2)
        #endif
        for (int gi = 0; gi < nG; ++gi) {
            float bd[kNb];
            for (float& d : bd) d = 0.040f;
            for (int gj = 0; gj < nG; ++gj) {
                if (gj == gi || group[gj] != group[gi]) continue;
                const float dr = glm::length(rest[idx(gi, 0)] - rest[idx(gj, 0)]);
                if (dr > 0.045f) continue;
                const float d = (dr + glm::length(rest[idx(gi, M / 2)] - rest[idx(gj, M / 2)]) + glm::length(rest[idx(gi, M - 1)] - rest[idx(gj, M - 1)])) / 3.0f;
                if (d >= bd[kNb - 1]) continue;
                int k = kNb - 1;
                for (; k > 0 && bd[k - 1] > d; --k) { bd[k] = bd[k - 1]; nb[size_t(gi) * kNb + k] = nb[size_t(gi) * kNb + k - 1]; }
                bd[k] = d; nb[size_t(gi) * kNb + k] = gj;
            }
        }
    }

    // Position based strand step. Each guide keeps its combed shape by three springs of different reach (whole strand
    // toward its place on the head, each bend toward its combed bend, gravity on the hanging length), exact segment
    // lengths, and contact with head, ears and body. Neighbouring guides share part of their motion: hair moves in
    // locks and sheets. (Before, every guide was on its own and stretched parts were restored from the root down only;
    // a quick head turn folded the guides at each node and the hair broke up into a ball of bristles.)
    void substep(float h, const glm::mat4& Mprev, const glm::mat4& Ms, const glm::mat4& Msi, const SimParams& P, float t) {
        glm::mat3 R(Ms);
        const glm::mat3 Rt = glm::transpose(R);
        const glm::mat3 Rpi = glm::transpose(glm::mat3(Mprev));
        glm::vec3 headCW = glm::vec3(Ms * glm::vec4(H->C, 1.0f));
        int nThreads = P.workerThreads > 0 ? P.workerThreads : 4;
        (void)nThreads;
        #ifdef _OPENMP
        #pragma omp parallel for schedule(static) num_threads(nThreads) if(nThreads > 1)
        #endif
        for (int i = 0; i < int(x.size()); ++i) {
            const glm::vec3 tp(Mprev * glm::vec4(rest[i], 1.0f)), tn(Ms * glm::vec4(rest[i], 1.0f));
            disp[i] = Rpi * (x[i] - tp);
            vRel[i] = v[i] - (tn - tp) / h;
        }
        const float share = glm::clamp(P.cohesion, 0.0f, 1.0f), swing = glm::clamp(P.swing, 0.05f, 3.0f);
        #ifdef _OPENMP
        #pragma omp parallel for schedule(static) num_threads(nThreads) if(nThreads > 1)
        #endif
        for (int gi = 0; gi < nG; ++gi) {
            int pin = std::min(pinned[gi], M);
            glm::vec3 p[64], carried[64];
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
            const float kG = gs * 260.0f / swing;
            const float cG = 2.0f * 0.34f * std::sqrt(kG) + P.damping / swing;
            const float loose = float(std::max(1, M - 1 - pin));
            for (int k = pin; k < M; ++k) {
                size_t i = idx(gi, k);
                glm::vec3 tan = glm::normalize(x[i] - x[i - 1] + glm::vec3(1e-9f));
                const glm::vec3 vH = v[i] - vRel[i];                    // velocity of the head at this point
                glm::vec3 vr = vRel[i], dAvg = disp[i];
                int n = 0;
                glm::vec3 sv(0.0f), sd(0.0f);
                for (int q = 0; q < kNb; ++q) {
                    const int gj = nb[size_t(gi) * kNb + q];
                    if (gj < 0) break;
                    sv += vRel[idx(gj, k)]; sd += disp[idx(gj, k)]; ++n;
                }
                if (n) { vr = glm::mix(vr, sv / float(n), share); dAvg = sd / float(n); }
                // Air: drag on the hair's motion through still air is part of the damping; wind adds a quadratic (bulk,
                // porous) load on the relative velocity.
                glm::vec3 wv = wB * (1.0f + 0.25f * std::sin(wPh - float(k) * 0.45f));
                glm::vec3 vNow = vH + vr;
                glm::vec3 relW = wv - vNow;
                relW -= tan * glm::dot(relW, tan);
                glm::vec3 acc = (P.gravity * P.gravityScale - R * P.gravity * P.gravityCompensation) - (vNow - tan * glm::dot(vNow, tan)) * P.drag
                              + relW * (glm::length(relW) * P.windLoad) + (wv - tan * glm::dot(wv, tan)) * (P.drag * P.windLinear);
                acc += push_[i];
                const float a = float(k - pin) / loose;
                const float fall = 1.0f - 0.75f * a;
                const glm::vec3 tg(Ms * glm::vec4(rest[i], 1.0f));
                const glm::vec3 off = tg - x[i] - vH * h;               // from where the head carries this point to its combed place
                acc += off * (kG * fall);
                // Gravity is cancelled so the groom is an exact rest equilibrium; a hanging strand is still held by
                // gravity against sideways loads like a pendulum (restoring g*d/s at arc length s from its pinned
                // root), so that restoring stiffness is kept: zero at rest, ~atan(a/g) deflection under a load a.
                if (P.gravityCompensation > 0.0f) {
                    float sFromPin = std::max(0.03f, segLen[i] * float(k - pin + 1));
                    glm::vec3 d = off;
                    glm::vec3 gdir = glm::normalize(P.gravity);
                    d -= gdir * glm::dot(d, gdir);
                    acc += d * (glm::length(P.gravity) * P.gravityCompensation * P.pendulum / sFromPin);
                }
                vr = (vr + acc * h) / (1.0f + cG * h);
                carried[k] = x[i] + vH * h;
                p[k] = carried[k] + vr * h + R * ((dAvg - disp[i]) * (0.30f * share));
            }
            bool touching[64] = {false};
            // nodeSd: distance to the surface when last asked, at askedAt. A point that moved less than that since is still
            // outside, so most later passes need not ask again.
            float nodeSd[64];
            glm::vec3 askedAt[64];
            for (int k = 0; k < M; ++k) { nodeSd[k] = 0.0f; askedAt[k] = p[k]; }
            auto atLeast = [&](int k) { return nodeSd[k] - glm::length(p[k] - askedAt[k]) - 0.001f; };
            const bool checkFaceShield = (group[gi] != 1); // non-bang hair never slices across eyes/nose/mouth
            auto collide = [&](int k) {
                glm::vec3 q(Msi * glm::vec4(p[k], 1.0f));
                const size_t ci = idx(gi, k);
                const bool home = combed[ci].x < P.collisionRadius || combedIn[ci] ? glm::length(q - rest[ci]) < 0.006f : false;
                glm::vec3 g;
                float sd = atLeast(k);
                if (sd < P.collisionRadius) {
                    sd = bodySdf(q, g);
                    nodeSd[k] = sd;
                    askedAt[k] = p[k];
                    contact[idx(gi, k)] = glm::vec4(R * g, std::max(sd, P.collisionRadius));
                }
                float want = P.collisionRadius;
                if (home && sd < want) { glm::vec3 n; if (!surface.on || surface.dist(q, n) > want) want = std::min(want, combed[ci].x); }
                if (sd < want) {
                    if (sd < -0.003f) {
                        glm::vec3 q0(Msi * glm::vec4(x[idx(gi, k)], 1.0f));
                        glm::vec3 g0;
                        float sd0 = bodySdf(q0, g0);
                        if (sd0 > sd) {
                            glm::vec3 dq = q - q0;
                            q = q0 + (dq - g0 * std::min(0.0f, glm::dot(dq, g0)));
                            sd = bodySdf(q, g);
                        }
                    }
                    if (sd < want) q += g * (want - sd);
                    touching[k] = true;
                }
                // Anterior facial keep-out shield (eyes/nose/mouth) during wind or turns
                if (checkFaceShield && !(home && (combedIn[ci] & 1))) {
                    glm::vec3 fg;
                    float fsd = H->faceShieldSdf(q, fg);
                    if (fsd < 0.002f) {
                        float sx = (rest[idx(gi, 0)].x >= H->C.x) ? 1.0f : -1.0f;
                        glm::vec3 slide = safeNorm(fg + glm::vec3(sx * 0.50f, 0.05f, -0.20f), fg);
                        q += slide * (0.002f - fsd);
                        touching[k] = true;
                    }
                }
                const bool earHome = home && (combedIn[ci] & 2);
                if (!earHome && H->nearEarVolume(q, 0.001f)) {
                    glm::vec3 qPrev(Msi * glm::vec4(p[std::max(0, k - 1)], 1.0f));
                    if (H->clampEar(q, qPrev)) touching[k] = true;
                }
                if (!earHome && H->clampEarBowl(q, 0.0025f)) touching[k] = true;
                if (touching[k]) p[k] = glm::vec3(Ms * glm::vec4(q, 1.0f));
            };
            // combed bends and segment lengths, both ends of a segment sharing each correction
            {
                const float s = 0.55f * ls * std::min(1.5f, P.stiffnessScale + 0.5f);
                for (int it = 0; it < 3; ++it) {
                    glm::quat Q = glm::quat_cast(R);
                    for (int k = pin; k < M; ++k) {
                        size_t i = idx(gi, k);
                        if (k >= 2) {
                            const glm::vec3 e0 = Q * (rest[i - 1] - rest[i - 2]);
                            Q = rotationBetween(e0, p[k - 1] - p[k - 2]) * Q;
                            glm::vec3 c = (p[k - 1] + Q * (rest[i] - rest[i - 1]) - p[k]) * s;
                            if (k - 1 >= pin) { p[k] += c * 0.5f; p[k - 1] -= c * 0.5f; } else p[k] += c;
                        }
                        glm::vec3 e = p[k] - p[k - 1];
                        const float l = glm::length(e);
                        if (l > 1e-9f) {
                            const glm::vec3 c = e * ((segLen[i] - l) / l);
                            if (k - 1 >= pin) { p[k] += c * 0.5f; p[k - 1] -= c * 0.5f; } else p[k] += c;
                        }
                    }
                }
            }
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
                    p[k] = p[k - 1] + (l > 1e-9f ? dir / l : glm::vec3(0, -1, 0)) * segLen[i];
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
                            if (arc && !touching[k]) break;
                            collide(k);
                            glm::vec3 qPrev(Msi * glm::vec4(p[k - 1], 1.0f));
                            glm::vec3 qCur(Msi * glm::vec4(p[k], 1.0f));
                            glm::vec3 gm;
                            glm::vec3 qMid = 0.5f * (qPrev + qCur);
                            float midClr = P.collisionRadius * ((k >= M - 4) ? 0.92f : 0.85f);
                            float sdm = 0.5f * (atLeast(k) + (k > pin ? atLeast(k - 1) : 0.0f) - segLen[i]);   // no more than this away
                            if (sdm < midClr) sdm = bodySdf(qMid, gm);
                            const bool homeMid = (combed[i].y < midClr || (combedIn[i] & 4)) && glm::length(qCur - rest[i]) < 0.006f;
                            if (homeMid) { glm::vec3 n; if (!surface.on || surface.dist(qMid, n) > midClr) midClr = std::min(midClr, combed[i].y); }
                            if (sdm < midClr) {
                                qCur += gm * ((midClr - sdm) * 1.38f);
                                p[k] = glm::vec3(Ms * glm::vec4(qCur, 1.0f));
                                touching[k] = true;
                            }
                            const bool earMid = homeMid && (combedIn[i] & 4);
                            if (!earMid && H->nearEarVolume(qMid, 0.001f)) {
                                glm::vec3 qMid0 = qMid;
                                if (H->clampEar(qMid, qPrev)) {
                                    qCur += (qMid - qMid0) * 1.25f;
                                    p[k] = glm::vec3(Ms * glm::vec4(qCur, 1.0f));
                                    touching[k] = true;
                                }
                            }
                            {
                                glm::vec3 qMid0 = qMid;
                                if (!earMid && H->clampEarBowl(qMid, 0.0020f)) {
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
            // A guide caught between contacts that push different ways (ear, face, scalp) jumped 2-5 cm to and fro on every
            // step. A step that goes back on the last one only goes part of the way, so it comes to rest between them.
            {
                float back = 0.0f, a2 = 0.0f, b2 = 0.0f;
                bool contactHere = false;
                for (int k = pin; k < M; ++k) {
                    const glm::vec3 m = Rt * (p[k] - carried[k]), l = moved[idx(gi, k)];
                    back += glm::dot(m, l); a2 += glm::dot(m, m); b2 += glm::dot(l, l);
                    contactHere |= touching[k];
                }
                calm[gi] = contactHere && back < -0.3f * std::sqrt(a2 * b2) ? std::max(0.05f, calm[gi] * 0.5f) : std::min(1.0f, calm[gi] * 1.05f);
                if (calm[gi] < 0.999f)
                    for (int k = pin; k < M; ++k) {
                        const glm::vec3 e = glm::mix(carried[k], p[k], calm[gi]) - p[k - 1];
                        const float l = glm::length(e);
                        p[k] = p[k - 1] + (l > 1e-9f ? e / l : glm::vec3(0, -1, 0)) * segLen[idx(gi, k)];
                    }
                for (int k = pin; k < M; ++k) moved[idx(gi, k)] = Rt * (p[k] - carried[k]);
            }
            for (int k = pin; k < M; ++k) {
                size_t i = idx(gi, k);
                const glm::vec3 vH = v[i] - vRel[i];
                glm::vec3 nr = (p[k] - x[i]) / h - vH;
                if (touching[k]) nr *= 1.0f - glm::clamp(P.friction * 1.2f, 0.0f, 0.95f);
                float sp = glm::length(nr);
                if (sp > 6.0f) nr *= 6.0f / sp;
                v[i] = vH + nr;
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
                    contact[idx(gi, k)].w = bodySdf(qn, g);
                    // P9 X72: nodes near an auricle always enter the rendered-fibre clamp (the coarse clearance
                    // cannot see the plate); the ear clamp then runs inside it, GPU and CPU replica alike
                    if (H->nearEarVolume(qn, 0.030f)) contact[idx(gi, k)].w = std::min(contact[idx(gi, k)].w, 0.0f);
                }
            }
            glm::quat D[64];
            for (int k = 0; k < M; ++k) {
                // pinned (scalp-attached) nodes turn with the head only: a frame derived from the moving free
                // segment swung near-root strand offsets (up to ~9 mm) into the scalp under strong wind
                if (k < pinned[gi]) { frames[idx(gi, k)] = glm::normalize(hq * restFrame[idx(gi, k)]); continue; }
                int a = std::max(0, k - 1), b = std::min(M - 1, k + 1);
                glm::vec3 rt = hq * (rest[idx(gi, b)] - rest[idx(gi, a)]);
                glm::vec3 ct = x[idx(gi, b)] - x[idx(gi, a)];
                D[k] = rotationBetween(rt, ct);
            }
            // the turn of the strands around the guide changes gently along it (each node on its own twisted them apart)
            for (int k = 0; k < std::min(M, pinned[gi]); ++k) D[k] = glm::quat(1, 0, 0, 0);
            for (int it = 0; it < 2; ++it) {
                glm::quat prev = D[0];
                for (int k = std::max(1, pinned[gi]); k < M; ++k) {
                    const glm::quat c = D[k], nx = D[std::min(M - 1, k + 1)];
                    auto same = [&](const glm::quat& q) { return glm::dot(q, c) < 0.0f ? -q : q; };
                    D[k] = glm::normalize(same(prev) * 0.25f + c * 0.5f + same(nx) * 0.25f);
                    prev = c;
                }
            }
            for (int k = pinned[gi]; k < M; ++k) frames[idx(gi, k)] = glm::normalize(D[k] * hq * restFrame[idx(gi, k)]);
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
