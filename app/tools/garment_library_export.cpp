// export CLO3D Atelier garments (../../clo3d, read-only) for the full-body creator.
// Each garment is built from its real pattern pieces by clo3d's factories, sewn and fitted with clo3d's CPU XPBD solver
// on the same SMPL neutral body in the garment's own fit pose, then written with the posed body it was fitted on, so
// the creator can bind it to the body surface (BodySystem garment binding) and carry it through shape, pose and motion.
//
// Output (little-endian), one .fbgarm per garment:
//   u32 magic 'FBGM', u32 version 1, u32 nv, u32 nt, u32 nb (6890)
//   f32 color_srgb[3], roughness, sheen, weaveStrength, weaveScaleMm; i32 weave
//   f32 pos[nv*3] (fit pose), f32 uv[nv*2] (pattern metres), u32 idx[nt*3], f32 body[nb*3] (fit pose)
//   u32 nameLen, char name[nameLen]
// Build: see scripts/build_garment_library.sh
#include "avatar/SmplAsset.h"
#include "fitting/AvatarGarments.h"
#include "fitting/BlouseGarments.h"
#include "fitting/BodyColliderSetup.h"
#include "fitting/BriefsGarments.h"
#include "fitting/FabricPresets.h"
#include "fitting/GarmentSimulation.h"
#include "fitting/SchoolUniformGarments.h"
#include "fitting/TrouserGarments.h"
#include "avatar/ProceduralClips.h"

#include <chrono>
#include <cstdio>
#include <cstring>
#include <algorithm>
#include <functional>
#include <string>
#include <vector>

using namespace clo3d;

namespace {

struct Spec {
    const char* id;
    std::function<AvatarGarment(const BodyLandmarks&, const std::array<Vec3, kSmplJointCount>&)> make;
};

const FabricPreset* presetFor(const ClothSimSettings& s) {
    for (const FabricPreset& p : FabricPresets::all())
        if (p.density == s.density && p.stretchStiffness == s.stretchStiffness) return &p;
    return nullptr;
}

template <class T> void put(FILE* f, const T& v) { std::fwrite(&v, sizeof(T), 1, f); }

}  // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "usage: %s <clo3d data dir> <out dir> [garment ...]\n", argv[0]);
        return 2;
    }
    const std::string dataDir = argv[1], outDir = argv[2];
    std::vector<std::string> only;
    bool extended = true, settle = true, seamFriction = true;
    for (int i = 3; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--no-extended") extended = false;
        else if (a == "--no-settle") settle = false;
        else if (a == "--no-seam-friction") seamFriction = false;
        else only.push_back(a);
    }
    const CharacterAsset body = SmplAsset::load(dataDir + "/avatars/smpl");
    if (!body.ok) { std::fprintf(stderr, "SMPL load failed: %s\n", body.error.c_str()); return 3; }
    if (body.renderMesh.vertices.size() != 6890) { std::fprintf(stderr, "unexpected body vertex count %zu\n", body.renderMesh.vertices.size()); return 3; }
    const BodyLandmarks& L = body.landmarks;
    MotionController aPose;
    aPose.initialize(body.renderMesh, body.rig);
    aPose.holdClipPose(MotionController::kAPoseClip);
    const auto J = aPose.evaluation().jointPositions;

    const std::vector<Spec> specs = {
        {"tee", [](const BodyLandmarks& l, const auto& j) { return AvatarGarments::setInSleeveTee(l, j); }},
        {"blouse", [](const BodyLandmarks& l, const auto& j) { return BlouseGarments::blouse(l, j); }},
        {"jeans", [](const BodyLandmarks& l, const auto&) { return TrouserGarments::jeans(l); }},
        {"denim_shorts", [](const BodyLandmarks& l, const auto&) { return TrouserGarments::shorts(l); }},
        {"boxer_shorts", [](const BodyLandmarks& l, const auto&) { return TrouserGarments::boxerShorts(l); }},
        {"briefs", [](const BodyLandmarks& l, const auto&) { return BriefsGarments::briefs(l); }},
        {"circle_skirt", [](const BodyLandmarks& l, const auto&) { return AvatarGarments::circleSkirt(l); }},
        {"school_uniform", [](const BodyLandmarks& l, const auto& j) { return SchoolUniformGarments::build(l, j); }},
    };
    int failures = 0;
    for (const Spec& sp : specs) {
        if (!only.empty() && std::find(only.begin(), only.end(), sp.id) == only.end()) continue;
        auto t0 = std::chrono::steady_clock::now();
        AvatarGarment g = sp.make(L, J);
        // Phase 16 (clo3d branch facebuilder/phase16-fit-convergence): friction in the post-collision seam re-projection.
        // Measured in clo3d tests/test_seam_reproject_friction.cpp: tee p95 speed at the end of the fit 0.035 -> 0.018 m/s,
        // seam gap and penetration unchanged. Only garments with postCollisionSeamPasses > 0 are affected.
        g.sim.seamReprojectFriction = seamFriction;
        DeformableBodyCollider collider;
        if (!buildBodyCollider(collider, body, true)) { std::fprintf(stderr, "%s: collider failed\n", sp.id); ++failures; continue; }
        MotionController m;
        m.initialize(body.renderMesh, body.rig);
        if (g.fitPoseClip >= 0) m.holdClipPose(g.fitPoseClip);
        GarmentMesh posedBody;
        m.deformMesh(body.renderMesh, posedBody);
        if (g.fitPoseClip >= 0) { collider.update(posedBody.vertices); collider.snapToCurrent(); }
        // Phase 15 fit diagnostics. clo3d declares convergence when every seam gap < convergedSeamGap AND the maximum
        // particle speed < convergedSpeed (0.08 m/s); hitting maxSteps without both is budget exhaustion, not success.
        // Run 1: clo3d's own settings (420 steps). Run 2: the same garment with an extended budget (1500 steps, exporter-only
        // setting; clo3d defaults untouched) to separate "still settling" from "oscillating / infeasible".
        struct Trace { int step; float maxSpeed, p95Speed, seamGapMm; };
        auto runFit = [&](GarmentSimulation& s, FitSettings fs, std::vector<Trace>& tr) {
            s.beginFit(fs);
            bool more = true;
            while (more) {
                more = s.advanceFit(30);
                const auto& vel = s.solver().velocities;
                std::vector<float> sp(vel.size());
                for (size_t i = 0; i < vel.size(); ++i) sp[i] = glm::length(vel[i]);
                std::sort(sp.begin(), sp.end());
                const float mx = sp.empty() ? 0.0f : sp.back(), p95 = sp.empty() ? 0.0f : sp[size_t(0.95 * double(sp.size() - 1))];
                const float gmax = s.maxSeamGap();
                tr.push_back({s.fitStepsDone(), mx, p95, gmax * 1000.0f});
            }
            return s.finishFit();
        };
        std::vector<Trace> trDefault, trExt;
        GarmentSimulation simD;
        if (!simD.setupSewn(g.sewn, collider, g.sim)) { std::fprintf(stderr, "%s: setupSewn failed\n", sp.id); ++failures; continue; }
        const FitReport fitD = runFit(simD, g.fit, trDefault);
        // the collider must be re-posed (the first run moved nothing on it, but stay explicit)
        if (g.fitPoseClip >= 0) { collider.update(posedBody.vertices); collider.snapToCurrent(); }
        FitSettings ext = g.fit;
        ext.maxSteps = extended ? 1500 : g.fit.maxSteps;
        GarmentSimulation sim;
        if (!sim.setupSewn(g.sewn, collider, g.sim)) { std::fprintf(stderr, "%s: setupSewn (ext) failed\n", sp.id); ++failures; continue; }
        const FitReport fit = runFit(sim, ext, trExt);
        // settle into the creator's relaxed pose. The fit pose (A-pose arms 45 deg / trouser legs 14 deg apart)
        // differs from the pose the creator shows; binding the A-pose drape and lowering the arms by skinning left fabric
        // standing above the shoulders ("pointed shoulders"). Instead the collider is animated from the fit pose to the
        // relaxed pose (arms 77 deg down, elbows 12 deg, hips 3 deg) over 2 s while clo3d's own cloth solver steps, then 1 s
        // of settling; the garment is exported with the relaxed body it settled on.
        struct SettleStats { int frames = 0; float maxSpeed = 0, p95Speed = 0; size_t penetrating = 0, particles = 0; float seamGapMm = 0; bool finite = true; } stl;
        // fit-pose geometry is kept (same particle order) so the creator can decide sleeve-vs-torso membership in the fit pose
        const std::vector<Vec3> fitPosKeep = sim.solver().positions;
        const std::vector<Vec3> fitBodyKeep = posedBody.vertices;
        if (settle) {
            using namespace clo3d;
            const SkeletonPose from = g.fitPoseClip == MotionController::kAPoseClip ? ProceduralClipLibrary::aPose()
                                    : g.fitPoseClip == MotionController::kTrouserFitClip ? ProceduralClipLibrary::trouserFitPose() : SkeletonPose{};
            auto rad = [](float d) { return d * 3.14159265f / 180.0f; };
            SkeletonPose to;
            to.local[kLeftShoulder] = glm::angleAxis(rad(-77.0f), Vec3(0, 0, 1));
            to.local[kRightShoulder] = glm::angleAxis(rad(77.0f), Vec3(0, 0, 1));
            to.local[kLeftElbow] = glm::angleAxis(rad(-12.0f), Vec3(0, 1, 0));
            to.local[kRightElbow] = glm::angleAxis(rad(12.0f), Vec3(0, 1, 0));
            to.local[kLeftHip] = glm::angleAxis(rad(3.0f), Vec3(0, 0, 1));
            to.local[kRightHip] = glm::angleAxis(rad(-3.0f), Vec3(0, 0, 1));
            const float T = 2.0f;
            NamedClip clip{"settle", ProceduralClipLibrary::bake(body.rig.restJoints, T, 30.0f, [&](float t) {
                float u = std::clamp(t / 1.6f, 0.0f, 1.0f);
                u = u * u * (3.0f - 2.0f * u);
                return blendPoses(from, to, u);
            }, false), false};
            MotionController m2;
            m2.initialize(body.renderMesh, body.rig);
            const int ci = m2.addClip(clip);
            m2.holdClipPose(ci);
            GarmentMesh posed2;
            const float dt = 1.0f / 60.0f;
            for (int f = 0; f < int(3.0f / dt); ++f) {
                m2.seek(std::min(float(f + 1) * dt, T));
                m2.deformMesh(body.renderMesh, posed2);
                collider.update(posed2.vertices);
                const ClothFrameMetrics fm = sim.step(dt, false);
                stl.finite = stl.finite && fm.finite;
                ++stl.frames;
            }
            const auto& vel = sim.solver().velocities;
            std::vector<float> spd(vel.size());
            for (size_t i = 0; i < vel.size(); ++i) spd[i] = glm::length(vel[i]);
            std::sort(spd.begin(), spd.end());
            stl.maxSpeed = spd.empty() ? 0 : spd.back();
            stl.p95Speed = spd.empty() ? 0 : spd[size_t(0.95 * double(spd.size() - 1))];
            const PenetrationStats pen = collider.measure(sim.solver().positions, 0.0f, &sim.solver().invMass);
            stl.penetrating = pen.penetrating;
            stl.particles = pen.particles;
            stl.seamGapMm = sim.maxSeamGap() * 1000.0f;
            posedBody = posed2;   // the garment is bound against the body it settled on
            std::printf("SETTLE garment=%s frames=%d finite=%d max_speed=%.3f p95_speed=%.3f penetrating=%zu/%zu seam_gap_max_mm=%.2f\n", sp.id,
                        stl.frames, stl.finite, stl.maxSpeed, stl.p95Speed, stl.penetrating, stl.particles, stl.seamGapMm);
        }
        auto classify = [&](const FitReport& r, const std::vector<Trace>& tr) -> std::string {
            if (!r.finite) return "NON_FINITE";
            if (r.converged) return "CONVERGED";
            if (tr.size() >= 4) {
                const float late = tr.back().maxSpeed, earlier = tr[tr.size() - 4].maxSpeed;
                if (late < 0.7f * earlier) return "BUDGET_EXHAUSTED_STILL_SETTLING";
                if (tr.back().p95Speed < g.fit.convergedSpeed) return "BUDGET_EXHAUSTED_LOCAL_JITTER (p95 below threshold, max above)";
                return "BUDGET_EXHAUSTED_NOT_SETTLING";
            }
            return "BUDGET_EXHAUSTED";
        };
        const std::string stD = classify(fitD, trDefault), stE = classify(fit, trExt);
        {
            const std::string dp = outDir + "/" + sp.id + ".fitdiag.json";
            if (FILE* df = std::fopen(dp.c_str(), "w")) {
                auto dumpTrace = [&](const std::vector<Trace>& tr) {
                    std::string o = "[";
                    for (size_t k = 0; k < tr.size(); ++k) {
                        char b[160];
                        std::snprintf(b, sizeof(b), "%s{\"step\":%d,\"max_speed\":%.4f,\"p95_speed\":%.4f,\"seam_gap_mm\":%.3f}",
                                      k ? "," : "", tr[k].step, tr[k].maxSpeed, tr[k].p95Speed, tr[k].seamGapMm);
                        o += b;
                    }
                    return o + "]";
                };
                auto rep = [&](const FitReport& r, const std::string& st, const std::vector<Trace>& tr) {
                    char b[512];
                    std::snprintf(b, sizeof(b), "{\"status\":\"%s\",\"converged\":%s,\"steps\":%d,\"final_max_speed\":%.4f,"
                                  "\"seam_gap_max_mm\":%.3f,\"stretch_p95\":%.4f,\"stretch_max\":%.4f,\"penetrating\":%zu,\"particles\":%zu,"
                                  "\"ms\":%.0f,\"trace\":", st.c_str(), r.converged ? "true" : "false", r.steps, r.maxSpeed,
                                  r.maxSeamGap * 1000.0f, r.strain.p95, r.strain.max, r.penetration.penetrating, r.penetration.particles,
                                  r.milliseconds);
                    return std::string(b) + dumpTrace(tr) + "}";
                };
                std::fprintf(df, "{\"garment\":\"%s\",\"criteria\":{\"seam_gap_m\":%.4f,\"speed_mps\":%.3f},\"default_420\":%s,\"extended_1500\":%s}\n",
                             sp.id, g.fit.convergedSeamGap, g.fit.convergedSpeed, rep(fitD, stD, trDefault).c_str(), rep(fit, stE, trExt).c_str());
                std::fclose(df);
            }
        }
        const auto& P = sim.solver().positions;
        const GarmentMesh& flat = g.sewn.flatMesh;
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        std::printf("METRIC export garment=%s default=%s(steps %d, v %.3f) extended=%s(steps %d, v %.3f) verts=%zu seam_gap_max_mm=%.2f "
                    "stretch_p95=%.4f penetrating=%zu/%zu ms=%.0f\n",
                    sp.id, stD.c_str(), fitD.steps, fitD.maxSpeed, stE.c_str(), fit.steps, fit.maxSpeed, P.size(), fit.maxSeamGap * 1000.0f,
                    fit.strain.p95, fit.penetration.penetrating, fit.penetration.particles, ms);
        if (!fit.finite || P.size() != flat.vertices.size()) { ++failures; continue; }
        const std::string path = outDir + "/" + sp.id + ".fbgarm";
        FILE* f = std::fopen(path.c_str(), "wb");
        if (!f) { std::fprintf(stderr, "cannot write %s\n", path.c_str()); ++failures; continue; }
        const FabricPreset* fp = presetFor(g.sim);
        const FabricPreset def{};
        const FabricPreset& fab = fp ? *fp : def;
        put(f, uint32_t(0x4D474246)); put(f, uint32_t(1));
        put(f, uint32_t(P.size())); put(f, uint32_t(flat.indices.size() / 3)); put(f, uint32_t(posedBody.vertices.size()));
        put(f, fab.baseColor.x); put(f, fab.baseColor.y); put(f, fab.baseColor.z);
        put(f, fab.roughness); put(f, fab.sheen); put(f, fab.weaveStrength); put(f, fab.weaveScaleMm); put(f, int32_t(fab.weave));
        for (const Vec3& p : P) { put(f, p.x); put(f, p.y); put(f, p.z); }
        for (size_t i = 0; i < P.size(); ++i) {
            const Vec3& q = flat.vertices[i];   // pattern-space rest geometry (z = 0), metres
            put(f, q.x); put(f, q.y);
        }
        for (uint32_t i : flat.indices) put(f, i);
        for (const Vec3& p : posedBody.vertices) { put(f, p.x); put(f, p.y); put(f, p.z); }
        const std::string name = sp.id;
        put(f, uint32_t(name.size()));
        std::fwrite(name.data(), 1, name.size(), f);
        // v1 trailer (Phase 16): 'FIT2' + fit-pose particles + fit-pose body (older readers stop before it)
        put(f, uint32_t(0x32544946));
        put(f, uint32_t(settle ? 1 : 0));
        for (const Vec3& p : fitPosKeep) { put(f, p.x); put(f, p.y); put(f, p.z); }
        for (const Vec3& p : fitBodyKeep) { put(f, p.x); put(f, p.y); put(f, p.z); }
        std::fclose(f);
        std::printf("wrote %s (fabric: %s)\n", path.c_str(), fab.name);
    }
    return failures == 0 ? 0 : 1;
}
