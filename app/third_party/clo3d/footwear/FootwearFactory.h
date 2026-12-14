#pragma once
// Builds rigid and hybrid footwear for a definition and the measured feet (RIGID_FOOTWEAR_CONSTRUCTION.md).
//
// Each foot is built from ITS OWN measurements (the SMPL template is slightly asymmetric: heel and ankle differ by up to
// 7 mm), in its own foot-local frame, so left and right share code and materials but not coordinates, and no mesh is
// mirrored (winding stays outward on both feet). Both soles rest on one common ground plane; the lower-standing foot gets
// the thickness difference added to its sole.
//
// Ground: a sole has thickness and the body's foot rests at y = 0, so the ground plane of a shod avatar lies below y = 0
// (FootwearAssembly::groundY). The avatar, the skeleton and the collision thresholds are not moved; the viewport draws the
// floor at groundY while footwear is worn.
#include "FootwearAttachment.h"
#include <functional>

namespace clo3d {

// One strap of a strap system: its vertex and index ranges in the Strap part, for per-strap measures.
struct FootwearStrapRange { const char* name = ""; uint32_t firstVertex = 0, vertexCount = 0, firstIndex = 0, indexCount = 0; };

struct FootwearFootBuild {
    FootSide side = FootSide::Left;
    FootMeasurements measurements;
    std::vector<FootwearPart> parts;
    std::vector<FootwearStrapRange> straps;
    float heelSeatY = 0.0f, forefootTopY = 0.0f;   // world, as built: the heel's actual height is heelSeatY - groundY
    float closedFromFraction = 0.0f;   // > 0: a low-cut shoe; FootwearCollision measures coverage against its collar line (the vamp line, as a fraction of the foot)
    float soleOutlineZStart = 0.0f, soleOutlineZEnd = 0.0f;   // foot-local
    FootwearPart* part(FootwearRegion r) { for (auto& p : parts) if (p.region == r) return &p; return nullptr; }
    const FootwearPart* part(FootwearRegion r) const { for (const auto& p : parts) if (p.region == r) return &p; return nullptr; }
};

struct FootwearAssembly {
    bool ok = false;
    std::string error;
    FootwearKind kind = FootwearKind::None;
    float groundY = 0.0f;     // world height of the ground plane under the soles
    FootwearPoseAdaptation adaptation;   // heeled products: the foot posture they are built for
    std::array<FootwearFootBuild, 2> feet;
    FootwearFootBuild& foot(FootSide s) { return feet[static_cast<size_t>(s)]; }
    const FootwearFootBuild& foot(FootSide s) const { return feet[static_cast<size_t>(s)]; }
    void pose(const PoseEvaluation& eval) { for (auto& f : feet) for (auto& p : f.parts) FootwearAttachment::pose(eval, p); }
    // With the pose correctives of the avatar (rig.poseDirs), as the skinned body has them.
    void pose(const PoseEvaluation& eval, const SkeletonPose& skeleton, const CharacterRig& rig) {
        if (!rig.hasPoseCorrectives()) { pose(eval); return; }
        std::array<float, kSmplPoseFeatureCount> features{};
        poseCorrectiveFeatures(skeleton, features);
        if (field_.delta.size() != rig.skin.size()) {
            std::vector<std::vector<FootwearPart::CorrectiveSource>*> sources;
            for (auto& f : feet) for (auto& p : f.parts) sources.push_back(&p.corrective);
            field_.bind(sources, rig.skin.size());
        }
        field_.evaluate(rig.poseDirs.data(), rig.skin.size(), features.data());
        for (auto& f : feet) for (auto& p : f.parts) FootwearAttachment::pose(eval, p, &field_);
    }
    FootwearAttachment::CorrectiveField field_;
    size_t vertexCount() const { size_t n = 0; for (const auto& f : feet) for (const auto& p : f.parts) n += p.bind.vertices.size(); return n; }
};

class FootwearFactory {
public:
    static FootwearAssembly build(const FootwearDefinition& def, const GarmentMesh& bindBody, const CharacterRig& rig) {
        FootwearAssembly a;
        a.kind = def.kind;
        if (def.kind == FootwearKind::None) { a.ok = true; return a; }
        // A heeled product is built around the foot in its raised posture. Everything below works on that posed body exactly as on the flat one.
        GarmentMesh posedBody;
        PoseEvaluation adaptedEval;
        std::vector<Vec3> correctiveDelta;
        const GarmentMesh* buildBody = &bindBody;
        const std::array<Vec3, kSmplJointCount>* joints = nullptr;
        if (footwearIsHeeled(def.kind)) {
            a.adaptation = solveAdaptation(def, bindBody, rig);
            evaluatePose(rig.restJoints, a.adaptation.compose(SkeletonPose{}), adaptedEval);
            posedBody = posedVertices(a.adaptation, bindBody, rig, adaptedEval, correctiveDelta);
            buildBody = &posedBody;
            joints = &adaptedEval.jointPositions;
        }
        for (FootSide s : kFootSides) {
            FootwearFootBuild& f = a.foot(s);
            f.side = s;
            f.measurements = FootMeasurer::measure(*buildBody, rig, s, 41, joints);
            if (!f.measurements.valid) { a.error = std::string(footSideName(s)) + " foot: " + f.measurements.error; return a; }
        }
        // Common ground: the lower of the two required sole bottoms.
        a.groundY = 1e9f;
        for (FootSide s : kFootSides) {
            const FootwearFit& fit = def.fitFor(s);
            const float under = footwearIsHeeled(def.kind) ? def.heel.forefootThickness + def.heel.platformHeight : fit.soleThickness;
            a.groundY = std::min(a.groundY, a.foot(s).measurements.groundWorldY - fit.footbedClearance - under + fit.positionOffset.y);
        }
        for (FootSide s : kFootSides) {
            FootSurfaceQuery q;
            if (!q.build(*buildBody, rig, s)) { a.error = "foot surface query could not be built"; return a; }
            buildFoot(def, a.foot(s), a.groundY, *buildBody, rig, q, footwearIsHeeled(def.kind) ? &adaptedEval : nullptr, correctiveDelta);
        }
        a.ok = true;
        return a;
    }

    // The ankle angle that gives each foot the heel's rise, by bisection on the actual skinned foot with pose correctives.
    static FootwearPoseAdaptation solveAdaptation(const FootwearDefinition& def, const GarmentMesh& bindBody, const CharacterRig& rig) {
        FootwearPoseAdaptation out;
        out.active = true;
        const float target = def.heel.heelHeight - def.heel.platformHeight - def.heel.forefootThickness;
        for (FootSide s : kFootSides) {
            const size_t i = static_cast<size_t>(s);
            const FootMeasurements m = FootMeasurer::measure(bindBody, rig, s);
            const std::vector<uint32_t> foot = FootMeasurer::footVertexIndices(rig, m);
            std::vector<float> zOf(foot.size());
            for (size_t k = 0; k < foot.size(); ++k) zOf[k] = m.frame.toLocal(bindBody.vertices[foot[k]]).z;
            auto rise = [&](float angle) {
                FootwearPoseAdaptation t;
                t.active = true;
                t.angle[i] = angle;
                PoseEvaluation e;
                evaluatePose(rig.restJoints, t.compose(SkeletonPose{}), e);
                std::vector<Vec3> delta;
                const GarmentMesh posed = posedVertices(t, bindBody, rig, e, delta);
                float heel = 1e9f, fore = 1e9f;
                for (size_t k = 0; k < foot.size(); ++k) {
                    const float y = posed.vertices[foot[k]].y;
                    if (zOf[k] < 0.2f * m.length) heel = std::min(heel, y);
                    if (zOf[k] > 0.62f * m.length) fore = std::min(fore, y);
                }
                return heel - fore;
            };
            float lo = 0.0f, hi = glm::radians(55.0f);
            for (int it = 0; it < 12; ++it) {
                const float mid = 0.5f * (lo + hi);
                if (rise(mid) < target) lo = mid; else hi = mid;
            }
            out.angle[i] = 0.5f * (lo + hi);
        }
        return out;
    }

    // The skinned body in an adapted pose, with pose correctives. `delta`: the corrective displacement per vertex in bind space.
    static GarmentMesh posedVertices(const FootwearPoseAdaptation& adaptation, const GarmentMesh& bindBody, const CharacterRig& rig, const PoseEvaluation& e, std::vector<Vec3>& delta) {
        GarmentMesh out = bindBody;
        std::vector<Vec3> corrected = bindBody.vertices;
        if (rig.hasPoseCorrectives()) {
            std::array<float, kSmplPoseFeatureCount> features{};
            poseCorrectiveFeatures(adaptation.compose(SkeletonPose{}), features);
            applyPoseCorrectives(bindBody.vertices, rig.poseDirs, features, corrected);
        }
        delta.resize(corrected.size());
        for (size_t v = 0; v < corrected.size(); ++v) {
            delta[v] = corrected[v] - bindBody.vertices[v];
            out.vertices[v] = skinPoint(e, rig.skin[v], corrected[v]);
        }
        out.computeNormals();
        return out;
    }

    // A control point on the sole rim at longitudinal position z, on the +1 (lateral) or -1 (medial) side.
    static Vec3 rimPoint(const footwear_geom::SoleOutline& o, const FootMeasurements& m, const FootwearFit& fit, float z, float sideSign, float inset = 0.003f, float below = 0.001f) {
        float lo, hi;
        o.extent(z, lo, hi);
        const bool plusX = sideSign * m.frame.lateralSign() > 0.0f;
        return Vec3(plusX ? hi - inset : lo + inset, footwear_geom::footbedHeight(m, fit, z) - below, z);
    }

private:
    using RM = footwear_geom::RegionMeshes;
    using LM = footwear_geom::LocalMesh;

    static void buildFoot(const FootwearDefinition& def, FootwearFootBuild& f, float groundWorld, const GarmentMesh& bindBody, const CharacterRig& rig, const FootSurfaceQuery& q,
                          const PoseEvaluation* adaptedEval, const std::vector<Vec3>& correctiveDelta) {
        using namespace footwear_geom;
        const FootMeasurements& m = f.measurements;
        const FootwearFit& fit = def.fitFor(f.side);
        const SoleOutline outline = SoleOutline::fromFoot(m, fit);
        f.soleOutlineZStart = outline.zStart;
        f.soleOutlineZEnd = outline.zEnd;
        RM meshes;
        SoleSpec spec;
        spec.groundY = groundWorld - m.frame.origin.y;
        spec.tread = def.design.treadGrooves;
        spec.heelBevelDeg = def.design.heelBevelDeg;
        spec.toeSpring = def.design.toeSpring;
        if (def.kind == FootwearKind::SchoolShoe || def.kind == FootwearKind::CasualShoe) spec.archRecess = 0.003f;
        if (def.kind == FootwearKind::Sneaker) { spec.treadDepth = 0.0025f; spec.midsoleFraction = 0.70f; }
        if (def.kind == FootwearKind::FlipFlop) { spec.midsoleFraction = 0.5f; spec.treadDepth = 0.001f; }
        if (def.kind == FootwearKind::Loafer || def.kind == FootwearKind::MaryJane) spec.archRecess = 0.003f;
        if (footwearIsHeeled(def.kind)) configureHeeledSole(def, f, spec);
        buildSole(outline, m, fit, spec, meshes);
        if (footwearIsHeeled(def.kind)) buildHeelStructure(def, f, spec, meshes);
        switch (def.kind) {
            case FootwearKind::FlipFlop: buildFlipFlop(def, f, outline, q, meshes); break;
            case FootwearKind::HouseSlipper: buildSlipper(def, f, outline, q, meshes); break;
            case FootwearKind::Sandal: buildSandal(def, f, outline, q, meshes); break;
            case FootwearKind::SchoolShoe: case FootwearKind::CasualShoe: case FootwearKind::Sneaker: case FootwearKind::Loafer:
            case FootwearKind::StilettoPump: case FootwearKind::BlockHeelPump: case FootwearKind::WedgeHeel: case FootwearKind::PlatformHeel:
                buildShoe(def, f, outline, q, meshes, bindBody, rig); break;
            case FootwearKind::MaryJane: {
                buildShoe(def, f, outline, q, meshes, bindBody, rig);
                FootwearDefinition strap = def;
                strap.straps.forefootStraps = 0; strap.straps.heelStrap = false;
                buildMaryJaneStrap(def, f, outline, q, meshes);
                break;
            }
            case FootwearKind::RomanSandal: case FootwearKind::GladiatorSandal: case FootwearKind::RomanAnkleSandal: case FootwearKind::GladiatorCalfSandal: case FootwearKind::AnkleStrapHeel:
                buildStrapSystem(def, f, outline, q, meshes); break;
            case FootwearKind::None: break;
        }
        // The collar binding is a closed tube around the opening: its vertices may be pushed individually.
        for (FootwearRegion worn : {FootwearRegion::Collar}) {
            for (Vec3& v : meshes[worn].v) {
                for (int pass = 0; pass < 3; ++pass) {
                    const BodyContact c = q.closest(m.frame.toWorld(v));
                    if (!c.found || c.signedDistance >= 0.0008f) break;
                    v += m.frame.dirToLocal(c.normal) * (0.0008f - c.signedDistance);
                }
            }
        }
        for (int r = 0; r < kFootwearRegionCount; ++r) {
            const FootwearRegion region = static_cast<FootwearRegion>(r);
            const LM& lm = meshes[region];
            if (lm.empty()) continue;
            FootwearPart p;
            p.region = region;
            p.bind.vertices.resize(lm.v.size());
            p.skin.resize(lm.v.size());
            std::vector<Vec3> worldBuilt(lm.v.size());
            const float shoeCollarBand = m.ankleHeight - 0.03f;
            for (size_t i = 0; i < lm.v.size(); ++i) {
                const Vec3 local = lm.v[i] + fit.positionOffset;
                worldBuilt[i] = m.frame.toWorld(local);
                const SkinInfluences rigidSeg = FootwearAttachment::segmented(m, lm.v[i].z);
                switch (region) {
                    case FootwearRegion::Strap: case FootwearRegion::Collar: case FootwearRegion::Tongue:
                        p.skin[i] = FootwearAttachment::skinTransfer(rig, q, m.frame.toWorld(lm.v[i]));
                        break;
                    case FootwearRegion::ToePost:
                        p.skin[i] = rigidSeg;
                        break;
                    case FootwearRegion::Upper: case FootwearRegion::HeelCounter: case FootwearRegion::Lace: case FootwearRegion::Stitch: case FootwearRegion::Buckle: case FootwearRegion::ToeCap: {
                        // Rigid low on the shell; the top of a hybrid upper blends into the skin so the collar can flex.
                        const float t = smooth01(shoeCollarBand, shoeCollarBand + 0.025f, lm.v[i].y);
                        p.skin[i] = t > 0.0f ? FootwearAttachment::mix(rigidSeg, FootwearAttachment::skinTransfer(rig, q, m.frame.toWorld(lm.v[i])), t) : rigidSeg;
                        break;
                    }
                    default:
                        p.skin[i] = rigidSeg;
                        break;
                }
            }
            // Worn surfaces carry the body's pose corrective; the solid sole does not.
            if (region != FootwearRegion::Outsole && region != FootwearRegion::Midsole && region != FootwearRegion::ToePost && region != FootwearRegion::Heel &&
                region != FootwearRegion::HeelTip && region != FootwearRegion::Platform) {
                p.corrective.resize(lm.v.size());
                const DeformableBodyCollider& col = q.collider();
                for (size_t i = 0; i < lm.v.size(); ++i) {
                    const BodyContact c = q.closest(m.frame.toWorld(lm.v[i]));
                    p.corrective[i] = {{col.triangleRenderVertex(c.triangle, 0), col.triangleRenderVertex(c.triangle, 1), col.triangleRenderVertex(c.triangle, 2)}, c.barycentric};
                }
            }
            // Stored in bind space. A flat product was built there. A heeled one was built in the adapted pose, so each vertex is taken back through
            // its own skinning and corrective: under that pose it reproduces exactly what was built.
            for (size_t i = 0; i < lm.v.size(); ++i) {
                if (!adaptedEval) { p.bind.vertices[i] = worldBuilt[i]; continue; }
                Mat4 M(0.0f);
                for (int k = 0; k < 4; ++k) if (p.skin[i].weight[k] > 0.0f) M += p.skin[i].weight[k] * adaptedEval->skinning[p.skin[i].joint[k]];
                Vec3 bindPoint = Vec3(glm::inverse(M) * Vec4(worldBuilt[i], 1.0f));
                if (!p.corrective.empty()) {
                    const FootwearPart::CorrectiveSource& c = p.corrective[i];
                    bindPoint -= correctiveDelta[c.v[0]] * c.w.x + correctiveDelta[c.v[1]] * c.w.y + correctiveDelta[c.v[2]] * c.w.z;
                }
                p.bind.vertices[i] = bindPoint;
            }
            p.bind.uvs = lm.uv;
            p.bind.indices = lm.i;
            p.bind.computeNormals();
            p.posed = p.bind;
            f.parts.push_back(std::move(p));
        }
    }

    // Strap from a lateral rim point over the foot to a medial rim point (both passed as control polyline).
    static footwear_geom::HugResult strapOver(const std::vector<Vec3>& control, const FootMeasurements& m, const FootwearFit& fit, const FootSurfaceQuery& q, int samples = 40, float clearance = 0.003f) {
        (void)fit;
        return footwear_geom::hugPath(control, samples, clearance, m.frame, q);
    }
    // Raised midpoint above the foot section between two plan points.
    static Vec3 aboveFoot(const FootMeasurements& m, const Vec3& a, const Vec3& b, float t, float lift = 0.012f) {
        const Vec3 p = a + (b - a) * t;
        return Vec3(p.x, m.stationAt(p.z).topY + lift, p.z);
    }

    static void buildFlipFlop(const FootwearDefinition& def, const FootwearFootBuild& f, const footwear_geom::SoleOutline& o, const FootSurfaceQuery& q, RM& meshes) {
        using namespace footwear_geom;
        const FootMeasurements& m = f.measurements;
        const FootwearFit& fit = def.fitFor(f.side);
        const Vec3 base(m.toePostLocal.x, footbedHeight(m, fit, m.toePostLocal.z) - 0.002f, m.toePostLocal.z);
        const float topY = m.stationAt(base.z).topY + 0.0045f;
        const Vec3 top(base.x, topY, base.z);
        // SMPL has no toe gap: the post necessarily passes through the fused toe surface (exempt from penetration
        // measures and reported separately in test_footwear_motion).
        addTube(meshes[FootwearRegion::ToePost], {base, base + (top - base) * 0.5f, top}, {0.0048f, 0.0034f, 0.0034f}, 10);
        addTube(meshes[FootwearRegion::ToePost], {top - Vec3(0, 0.002f, 0), top + Vec3(0, 0.002f, 0)}, {0.0060f, 0.0052f}, 10);
        for (float side : {1.0f, -1.0f}) {
            const float anchorZ = side > 0.0f ? 0.52f * m.length : 0.46f * m.length;
            const Vec3 anchor = rimPoint(o, m, fit, anchorZ, side);
            const std::vector<Vec3> control = {top, aboveFoot(m, top, anchor, 0.35f, 0.008f), aboveFoot(m, top, anchor, 0.7f, 0.006f), anchor};
            const HugResult h = hugPath(control, 36, 0.0025f, m.frame, q, 0.12f);
            addStrap(meshes[FootwearRegion::Strap], h.path, h.normal, 0.012f, 0.0028f, &m.frame, &q);
        }
    }

    static void buildSlipper(const FootwearDefinition& def, const FootwearFootBuild& f, const footwear_geom::SoleOutline& o, const FootSurfaceQuery& q, RM& meshes) {
        using namespace footwear_geom;
        const FootMeasurements& m = f.measurements;
        const FootwearFit& fit = def.fitFor(f.side);
        const int rows = 30, cols = 26;
        SurfaceGrid g;
        g.init(rows, cols);
        const float z0 = 0.47f * m.length, z1 = o.zEnd - 0.0015f;
        for (int r = 0; r < rows; ++r) {
            const float u = static_cast<float>(r) / static_cast<float>(rows - 1);
            const float z = z0 + (z1 - z0) * std::sin(u * kPi * 0.5f);
            float lo, hi;
            o.extent(z, lo, hi);
            lo += 0.0015f; hi -= 0.0015f;
            const FootStation st = m.stationAt(std::min(z, m.length));
            const float base = footbedHeight(m, fit, z) - 0.001f;
            const float beyond = std::clamp((z - m.length) / std::max(1e-4f, z1 - m.length), 0.0f, 1.0f);
            const float top = base + (st.topY + fit.instepClearance + 0.004f - base) * std::sqrt(std::max(0.0f, 1.0f - beyond * beyond));
            for (int c = 0; c < cols; ++c) {
                const float a = kPi * static_cast<float>(c) / static_cast<float>(cols - 1);
                const float cx = 0.5f * (lo + hi), hw = 0.5f * (hi - lo);
                g.at(r, c) = Vec3(cx + hw * std::cos(a), base + (top - base) * std::pow(std::max(0.0f, std::sin(a)), 0.65f), z);
            }
        }
        g.clearFoot(fit.instepClearance, m.frame, q, [&](int r, int c) { return c == 0 || c == cols - 1 || r == rows - 1; }, false);
        LM& up = meshes[FootwearRegion::Upper];
        const uint32_t b = static_cast<uint32_t>(up.v.size());
        std::vector<float> arc(static_cast<size_t>(rows) * cols, 0.0f);
        for (int r = 0; r < rows; ++r) {
            float s = 0.0f;
            for (int c = 0; c < cols; ++c) {
                if (c > 0) s += glm::length(g.at(r, c) - g.at(r, c - 1));
                up.add(g.at(r, c), Vec2(s, g.at(r, c).z));
            }
        }
        auto id = [&](int r, int c) { return b + static_cast<uint32_t>(r * cols + c); };
        for (int r = 0; r + 1 < rows; ++r) for (int c = 0; c + 1 < cols; ++c) { up.tri(id(r, c), id(r, c + 1), id(r + 1, c)); up.tri(id(r, c + 1), id(r + 1, c + 1), id(r + 1, c)); }
        // Rolled binding along the mouth of the vamp.
        std::vector<Vec3> mouth; std::vector<float> rad;
        for (int c = 0; c < cols; ++c) { mouth.push_back(g.at(0, c)); rad.push_back(0.0035f); }
        addTube(meshes[FootwearRegion::Collar], mouth, rad, 8);
        if (def.design.stitching) {
            std::vector<Vec3> line, normal;
            for (int c = 0; c < cols; ++c) {
                line.push_back(g.at(2, c));
                const Vec3 n = glm::cross(g.at(3, c) - g.at(1, c), g.at(2, std::min(c + 1, cols - 1)) - g.at(2, std::max(c - 1, 0)));
                normal.push_back(glm::length(n) > 1e-9f ? glm::normalize(-n) : Vec3(0, 1, 0));
            }
            addStitches(meshes[FootwearRegion::Stitch], line, normal, 0.0012f, 0.004f, 0.002f, 0.0008f);
        }
    }

    static void buildSandal(const FootwearDefinition& def, const FootwearFootBuild& f, const footwear_geom::SoleOutline& o, const FootSurfaceQuery& q, RM& meshes) {
        using namespace footwear_geom;
        const FootMeasurements& m = f.measurements;
        const FootwearFit& fit = def.fitFor(f.side);
        const float w = def.design.strapWidth, t = def.design.strapThickness;
        LM& strap = meshes[FootwearRegion::Strap];
        auto across = [&](float z, float width) {
            const Vec3 lat = rimPoint(o, m, fit, z, 1.0f), med = rimPoint(o, m, fit, z, -1.0f);
            const std::vector<Vec3> control = {lat, aboveFoot(m, lat, med, 0.25f), aboveFoot(m, lat, med, 0.5f), aboveFoot(m, lat, med, 0.75f), med};
            HugResult h = hugPath(control, 40, 0.003f, m.frame, q);
            addStrap(strap, h.path, h.normal, width, t, &m.frame, &q);
            return h;
        };
        across(0.70f * m.length, w * 1.25f);              // forefoot strap
        const HugResult instep = across(0.50f * m.length, w);   // adjustable instep strap
        // Toe strap: a loop around the medial part of the fused toe surface (SMPL has no separate big toe).
        {
            const float z = 0.84f * m.length;
            const FootStation s = m.stationAt(z);
            const float medialX = m.frame.lateralSign() > 0.0f ? s.minX : s.maxX, toward = m.frame.lateralSign();
            const Vec3 med = rimPoint(o, m, fit, z, -1.0f);
            const Vec3 in(medialX + toward * 0.42f * s.width(), footbedHeight(m, fit, z) - 0.001f, z);
            const HugResult h = hugPath({med, aboveFoot(m, med, in, 0.5f, 0.008f), in}, 24, 0.0025f, m.frame, q, 0.12f);
            addStrap(strap, h.path, h.normal, 0.010f, t, &m.frame, &q);
        }
        if (def.design.heelStrap) {
            const float zA = 0.26f * m.length;
            const Vec3 lat = rimPoint(o, m, fit, zA, 1.0f), med = rimPoint(o, m, fit, zA, -1.0f);
            const float hy = 0.052f;
            const float cx = m.stationAt(0.1f * m.length).centerX();
            const float mid = 0.5f * (lat.x + med.x);
            const float hw = 0.5f * std::abs(lat.x - med.x) + 0.004f;
            const float lateralX = lat.x > med.x ? 1.0f : -1.0f;
            const std::vector<Vec3> control = {
                lat, Vec3(mid + lateralX * hw, hy * 0.7f, 0.17f * m.length), Vec3(mid + lateralX * hw, hy, 0.07f * m.length),
                Vec3(cx, hy, -0.006f),
                Vec3(mid - lateralX * hw, hy, 0.07f * m.length), Vec3(mid - lateralX * hw, hy * 0.7f, 0.17f * m.length), med};
            const HugResult h = hugPath(control, 56, 0.003f, m.frame, q, 0.2f);
            addStrap(strap, h.path, h.normal, w * 0.85f, t, &m.frame, &q);
        }
        if (def.design.buckle) {
            // Buckle on the lateral side of the instep strap (render-only hardware).
            const size_t k = instep.path.size() / 4;
            const Vec3 tg = glm::normalize(instep.path[k + 1] - instep.path[k - 1]);
            const Vec3 n = instep.normal[k];
            const Vec3 sd = glm::normalize(glm::cross(tg, n));
            addFrame(meshes[FootwearRegion::Buckle], instep.path[k] + n * t, tg * 0.008f, sd * (0.5f * w + 0.001f), n, 0.0011f, 0.002f);
            addBox(meshes[FootwearRegion::Buckle], instep.path[k] + n * (t + 0.0018f), tg * 0.008f, sd * 0.0007f, n * 0.0006f);
        }
        if (def.design.stitching) {
            // A stitched line around the footbed, 5 mm in from the edge.
            std::vector<Vec3> line, normal;
            for (int r = 2; r + 2 < o.rows(); ++r) { line.push_back(Vec3(o.maxX[r] - 0.005f, footbedHeight(m, fit, o.z[r]) + 0.0003f, o.z[r])); normal.push_back(Vec3(0, 1, 0)); }
            for (int r = o.rows() - 3; r >= 2; --r) { line.push_back(Vec3(o.minX[r] + 0.005f, footbedHeight(m, fit, o.z[r]) + 0.0003f, o.z[r])); normal.push_back(Vec3(0, 1, 0)); }
            addStitches(meshes[FootwearRegion::Stitch], line, normal, 0.0012f, 0.004f, 0.002f, 0.0003f);
        }
    }

    // The sole of a heeled product: forefoot on the ground, the shank rising from it to the seat. Footbed (the top) follows the posed foot as ever.
    static void configureHeeledSole(const FootwearDefinition& def, const FootwearFootBuild& f, footwear_geom::SoleSpec& spec) {
        using namespace footwear_geom;
        const FootMeasurements& m = f.measurements;
        const FootwearFit fit = def.fitFor(f.side);
        const float g = spec.groundY, shank = def.heel.shankThickness;
        const float contactZ = m.ballLocal.z - 0.025f, blend = 0.035f, L = m.length;
        const float toe = def.design.toeSpring;
        const float spring0 = m.ballLocal.z + 0.03f;
        const bool wedge = def.kind == FootwearKind::WedgeHeel;
        const float undercut = def.heel.wedgeUndercut;
        const float bevel = std::tan(glm::radians(def.design.heelBevelDeg));
        spec.tread = false;
        spec.midsoleFraction = wedge || def.kind == FootwearKind::PlatformHeel ? 0.85f : 0.5f;
        spec.bottomProfile = [=, &m](float z) {
            const float top = footbedHeight(m, fit, z);
            float y = g;
            if (z > spring0) y += toe * std::pow(std::clamp((z - spring0) / std::max(1e-4f, L + fit.toeClearance - spring0), 0.0f, 1.0f), 2.0f);
            if (wedge) {
                const float arch = smooth01(0.22f * L, 0.34f * L, z) * (1.0f - smooth01(0.50f * L, 0.62f * L, z));
                y += undercut * 0.35f * std::max(0.0f, top - g) * arch;
                if (z < 0.12f * L) y += bevel * (0.12f * L - z) * smooth01(0.0f, 0.012f, 0.12f * L - z);
            } else {
                const float rear = smooth01(contactZ - blend, contactZ, z);   // 1 on the forefoot
                y = (top - shank) + (y - (top - shank)) * rear;
            }
            return std::min(y, top - 0.002f);
        };
    }

    // The heel: a separate solid column under the seat, with its own tip. A wedge has none (its sole is the structure). Platform and wedge soles take
    // the Platform region for their tall wall.
    static void buildHeelStructure(const FootwearDefinition& def, FootwearFootBuild& f, const footwear_geom::SoleSpec& spec, RM& meshes) {
        using namespace footwear_geom;
        const FootMeasurements& m = f.measurements;
        const FootwearFit fit = def.fitFor(f.side);
        if (def.kind == FootwearKind::WedgeHeel || def.kind == FootwearKind::PlatformHeel) std::swap(meshes[FootwearRegion::Midsole], meshes[FootwearRegion::Platform]);
        const float seatZ = 0.115f * m.length;
        f.heelSeatY = m.frame.origin.y + footbedHeight(m, fit, seatZ);
        f.forefootTopY = m.frame.origin.y + footbedHeight(m, fit, 0.75f * m.length);
        if (def.kind == FootwearKind::WedgeHeel) return;
        const FootStation st = m.stationAt(seatZ);
        HeelColumnSpec h;
        h.topCentre = Vec3(st.centerX(), spec.bottomProfile(seatZ) + 0.003f, seatZ);
        h.groundY = spec.groundY;
        h.topWidth = std::min(def.heel.topWidth, st.width() + 2.0f * fit.soleEdgeMargin - 0.004f);
        h.tipWidth = def.heel.tipWidth;
        h.tipHeight = def.heel.tipHeight;
        h.boxiness = def.heel.boxiness;
        h.rake = def.heel.boxiness > 0.5f ? 0.004f : 0.012f;
        h.taperPower = def.heel.boxiness > 0.5f ? 1.0f : 2.2f;
        addHeelColumn(meshes[FootwearRegion::Heel], meshes[FootwearRegion::HeelTip], h);
    }

    // A named strap appended to the Strap region, with its range recorded for per-strap measures.
    static void addNamedStrap(FootwearFootBuild& f, RM& meshes, const char* name, const footwear_geom::HugResult& h, float width, float thickness, const FootSurfaceQuery& q, float clearance = 0.0018f) {
        footwear_geom::LocalMesh& g = meshes[FootwearRegion::Strap];
        FootwearStrapRange r;
        r.name = name;
        r.firstVertex = static_cast<uint32_t>(g.v.size());
        r.firstIndex = static_cast<uint32_t>(g.i.size());
        const std::string n = name;
        footwear_geom::addStrap(g, h.path, h.normal, width, thickness, &f.measurements.frame, &q, clearance, n != "ankle_ring" && n != "calf_ring");
        r.vertexCount = static_cast<uint32_t>(g.v.size()) - r.firstVertex;
        r.indexCount = static_cast<uint32_t>(g.i.size()) - r.firstIndex;
        f.straps.push_back(r);
    }

    static void buildMaryJaneStrap(const FootwearDefinition& def, FootwearFootBuild& f, const footwear_geom::SoleOutline& o, const FootSurfaceQuery& q, RM& meshes) {
        using namespace footwear_geom;
        const FootMeasurements& m = f.measurements;
        const FootwearFit& fit = def.fitFor(f.side);
        const float z = 0.50f * m.length;
        const Vec3 lat = rimPoint(o, m, fit, z, 1.0f, 0.004f, -0.01f), med = rimPoint(o, m, fit, z, -1.0f, 0.004f, -0.01f);
        const HugResult h = hugPath({lat, aboveFoot(m, lat, med, 0.25f), aboveFoot(m, lat, med, 0.5f), aboveFoot(m, lat, med, 0.75f), med}, 36, std::max(fit.instepClearance, 0.0035f) + 0.003f, m.frame, q);
        addNamedStrap(f, meshes, "instep", h, 0.014f, 0.0028f, q, 0.003f);
        if (def.design.buckle) {
            const size_t k = h.path.size() / 5;
            const Vec3 tg = glm::normalize(h.path[k + 1] - h.path[k - 1]), n = h.normal[k], sd = glm::normalize(glm::cross(tg, n));
            addFrame(meshes[FootwearRegion::Buckle], h.path[k] + n * 0.0028f, tg * 0.007f, sd * 0.008f, n, 0.001f, 0.002f);
        }
    }

    // Roman, gladiator and ankle-strap systems: deliberate paths over the actual foot and leg, each its own strap, carried by the skin per vertex (so
    // straps bend with the leg and foot rather than moving as rigid blocks) with sections that stay clear of the surface. A strap crossing another
    // lies on it: the upper one is built one strap thickness further out.
    static void buildStrapSystem(const FootwearDefinition& def, FootwearFootBuild& f, const footwear_geom::SoleOutline& o, const FootSurfaceQuery& q, RM& meshes) {
        using namespace footwear_geom;
        const FootMeasurements& m = f.measurements;
        const FootwearFit& fit = def.fitFor(f.side);
        const StrapDesign& s = def.straps;
        const float w = s.width, t = s.thickness;
        const float base = 0.0026f;
        auto across = [&](const char* name, float zLat, float zMed, float width, float clearance, footwear_geom::StrapLayer layer = {}) {
            const int samples = 44;
            const Vec3 lat = rimPoint(o, m, fit, zLat, 1.0f), med = rimPoint(o, m, fit, zMed, -1.0f);
            const HugResult h = dropPath(lat, med, samples, clearance, m.frame, q, layer);
            // The path carries the clearance; the section only has to stay out of the skin at its edges.
            addNamedStrap(f, meshes, name, h, width, t, q, 0.0014f);
            return h;
        };
        for (int i = 0; i < s.forefootStraps; ++i) {
            const float z = (0.72f * m.length) - static_cast<float>(i) * s.forefootSpacing;
            across("forefoot", z, z, w, base);
        }
        // Each pair is an X: its two straps meet in the middle at an angle and leave the rim a strap width and more apart, so they touch only where they cross, and the pairs stay clear of each other.
        // The span of an X is what the spacing leaves after the strap width and a margin.
        const float crossZ = 0.72f * m.length - static_cast<float>(s.forefootStraps) * s.forefootSpacing - 0.002f;
        const float span = std::max(s.crossSpacing - w - 0.004f, w + 0.002f);
        for (int i = 0; i < s.crossPairs; ++i) {
            const float z = crossZ - static_cast<float>(i) * s.crossSpacing;
            // Crossed straps belong on the instep: behind it they would climb the shin. The count is a maximum.
            const float middle = z - 0.5f * span;
            if (z - span < 0.28f * m.length) break;
            if (surfaceHeightAt(m.stationAt(middle).centerX(), middle, footbedHeight(m, fit, middle), base, m.frame, q) > 1.15f * m.ankleHeight) break;
            const HugResult under = across("cross_under", z, z - span, w, base);
            across("cross_over", z - span, z, w, base + t + 0.0010f, footwear_geom::StrapLayer{&under.path, 1.15f * w, t + 0.0015f});
        }
        if (s.toeLoop) {
            const float z = 0.84f * m.length;
            const FootStation st = m.stationAt(z);
            const float medialX = m.frame.lateralSign() > 0.0f ? st.minX : st.maxX, toward = m.frame.lateralSign();
            const Vec3 med = rimPoint(o, m, fit, z, -1.0f);
            const Vec3 in(medialX + toward * 0.42f * st.width(), footbedHeight(m, fit, z) - 0.001f, z);
            addNamedStrap(f, meshes, "toe_loop", hugPath({med, aboveFoot(m, med, in, 0.5f, 0.008f), in}, 24, 0.0025f, m.frame, q, 0.12f), 0.008f, t, q);
        }
        // Leg rings: from rays in a horizontal plane stopped at the clearance from the actual leg.
        auto legCentre = [&](float y) {
            const float u = std::clamp((y - m.ankleLocal.y) / std::max(0.01f, m.kneeLocal.y - m.ankleLocal.y), 0.0f, 1.0f);
            return m.ankleLocal + (m.kneeLocal - m.ankleLocal) * u;
        };
        auto ringAt = [&](float y, float clearance) {
            HugResult h;
            const Vec3 c = legCentre(y);
            const int n = 30;
            for (int k = 0; k <= n; ++k) {
                const float a = 2.0f * kPi * static_cast<float>(k % n) / static_cast<float>(n);
                const Vec3 d(std::sin(a), 0.0f, std::cos(a));
                float r = 0.14f;
                for (; r > 0.01f; r -= 0.001f) {
                    const BodyContact hit = q.closest(m.frame.toWorld(Vec3(c.x, y, c.z) + d * r));
                    if (hit.found && hit.signedDistance < clearance) break;
                }
                h.path.push_back(Vec3(c.x, y, c.z) + d * r);
                h.normal.push_back(d);
            }
            for (int pass = 0; pass < 3; ++pass) {
                std::vector<Vec3> old = h.path;
                for (int k = 0; k < n; ++k) h.path[k] = 0.25f * old[(k + n - 1) % n] + 0.5f * old[k] + 0.25f * old[(k + 1) % n];
                h.path[n] = h.path[0];
            }
            return h;
        };
        std::vector<HugResult> rings;
        std::vector<float> ringY;
        const float firstY = m.ankleHeight + 0.032f;
        const int wraps = s.ankleWraps + s.calfWraps;
        for (int i = 0; i < wraps; ++i) {
            // Rings on the calf sit a quarter wider apart than those at the ankle.
            const int ankleSteps = std::min(i, std::max(s.ankleWraps - 1, 0)), calfSteps = i - ankleSteps;
            const float y = firstY + s.wrapSpacing * (static_cast<float>(ankleSteps) + 1.25f * static_cast<float>(calfSteps));
            if (y > m.kneeLocal.y - 0.07f) break;
            HugResult ring = ringAt(y, base);
            addNamedStrap(f, meshes, i < s.ankleWraps ? "ankle_ring" : "calf_ring", ring, w * 0.95f, t, q, base - 0.0006f);
            rings.push_back(std::move(ring));
            ringY.push_back(y);
        }
        const float over = base + t + 0.0008f;
        // Stays tie the rings to the sole: without them a ring is not attached to the sandal. Each ends on top of the ring it holds and passes over the heel strap.
        if (!rings.empty()) {
            const float zA = 0.27f * m.length;
            for (float side : {1.0f, -1.0f}) {
                const Vec3 rim = rimPoint(o, m, fit, zA, side);
                const HugResult& first = rings.front();
                const bool plusX = side * m.frame.lateralSign() > 0.0f;
                const int k = plusX ? 7 : 22;
                const Vec3 top = first.path[k] + first.normal[k] * (t + 0.0028f);
                const HugResult h = hugPath({rim, rim + (top - rim) * 0.5f, top}, 26, over, m.frame, q, 0.08f);
                addNamedStrap(f, meshes, "side_stay", h, w * 0.75f, t, q, over - 0.0006f);
            }
        }
        if (s.heelStrap) {
            const float zA = 0.26f * m.length;
            const Vec3 lat = rimPoint(o, m, fit, zA, 1.0f), med = rimPoint(o, m, fit, zA, -1.0f);
            const float hy = m.ankleHeight * 0.72f;
            const float cx = m.stationAt(0.1f * m.length).centerX(), mid = 0.5f * (lat.x + med.x), hw = 0.5f * std::abs(lat.x - med.x) + 0.004f;
            const float lateralX = lat.x > med.x ? 1.0f : -1.0f;
            const HugResult h = hugPath({lat, Vec3(mid + lateralX * hw, hy * 0.7f, 0.17f * m.length), Vec3(mid + lateralX * hw, hy, 0.07f * m.length), Vec3(cx, hy, -0.006f),
                                         Vec3(mid - lateralX * hw, hy, 0.07f * m.length), Vec3(mid - lateralX * hw, hy * 0.7f, 0.17f * m.length), med}, 56, base, m.frame, q, 0.2f);
            addNamedStrap(f, meshes, "heel", h, w, t, q, base - 0.0006f);
            // No ring to carry the buckle: it sits on the heel strap, on the outside of the foot.
            if (s.buckle && rings.empty()) {
                const int k = 12;
                const Vec3 tg = glm::normalize(h.path[k + 1] - h.path[k - 1]), n = h.normal[k], sd = glm::normalize(glm::cross(tg, n));
                addFrame(meshes[FootwearRegion::Buckle], h.path[k] + n * (t + 0.0003f), tg * 0.007f, sd * (0.5f * w + 0.0012f), n, 0.001f, 0.002f);
                addBox(meshes[FootwearRegion::Buckle], h.path[k] + n * (t + 0.002f), tg * 0.007f, sd * 0.0006f, n * 0.0005f);
            }
        }
        if (s.backStay && !rings.empty()) {
            const Vec3 start = rimPoint(o, m, fit, 0.02f * m.length, 1.0f);
            const Vec3 back(m.stationAt(0.02f * m.length).centerX(), footbedHeight(m, fit, 0.02f * m.length), 0.0f);
            std::vector<Vec3> control = {back};
            (void)start;
            for (const HugResult& r : rings) control.push_back(r.path[15] + r.normal[15] * (t + 0.001f));
            // On the skin at the strap clearance, lifted over each ring it crosses: a ring's outer face is its thickness out, and the stay keeps 1 mm
            // above it within a ring width of the ring's height at the back. It used to be held 9 mm off everywhere (measured 9.4-12.7 mm on the
            // ankle-strap heel, 9.8-16.2 mm on the ankle-high Roman: the loop behind the heel stood off it).
            std::vector<float> ringBackY;
            for (const HugResult& r : rings) ringBackY.push_back(r.path[15].y);
            const float reach = 0.95f * w;
            const auto clearanceAt = [&](const Vec3& p) {
                float lift = 0.0f;
                for (float y : ringBackY) lift = std::max(lift, 1.0f - smooth01(0.6f * reach, 1.6f * reach, std::abs(p.y - y)));
                return base + (t + 0.0010f) * lift;
            };
            const HugResult h = hugPathVarying(control, 18 + static_cast<int>(rings.size()) * 14, clearanceAt, m.frame, q, 0.06f);
            addNamedStrap(f, meshes, "back_stay", h, w * 0.8f, t, q, base - 0.0006f);
        }
        if (s.frontLacing) {
            for (size_t i = 0; i + 1 < rings.size(); ++i) {
                for (int d : {0, 1}) {
                    const int ka = d == 0 ? 3 : 27, kb = d == 0 ? 27 : 3;
                    const float c = over + 0.0048f + (d == 0 ? 0.0f : t + 0.0010f);
                    // On top of the rings at both ends, and the second lace on top of the first where they cross.
                    const float lay = t + 0.0042f + (d == 0 ? 0.0f : t + 0.0010f);
                    const Vec3 a = rings[i].path[ka] + rings[i].normal[ka] * lay, b = rings[i + 1].path[kb] + rings[i + 1].normal[kb] * lay;
                    const HugResult h = hugPath({a, 0.5f * (a + b), b}, 18, c, m.frame, q, 0.05f);
                    addNamedStrap(f, meshes, "front_lacing", h, w * 0.6f, t * 0.8f, q, c - 0.0006f);
                }
            }
        }
        if (s.buckle && !rings.empty()) {
            const HugResult& r = rings.front();
            const int k = m.frame.lateralSign() > 0.0f ? 8 : 23;
            const Vec3 tg = glm::normalize(r.path[k + 1] - r.path[k - 1]), n = r.normal[k], sd = glm::normalize(glm::cross(tg, n));
            addFrame(meshes[FootwearRegion::Buckle], r.path[k] + n * (t + 0.0003f), tg * 0.007f, sd * (0.5f * w + 0.0012f), n, 0.001f, 0.002f);
            addBox(meshes[FootwearRegion::Buckle], r.path[k] + n * (t + 0.002f), tg * 0.007f, sd * 0.0006f, n * 0.0005f);
        }
        if (def.design.stitching) {
            std::vector<Vec3> line, normal;
            for (int r = 2; r + 2 < o.rows(); ++r) { line.push_back(Vec3(o.maxX[r] - 0.005f, footbedHeight(m, fit, o.z[r]) + 0.0003f, o.z[r])); normal.push_back(Vec3(0, 1, 0)); }
            for (int r = o.rows() - 3; r >= 2; --r) { line.push_back(Vec3(o.minX[r] + 0.005f, footbedHeight(m, fit, o.z[r]) + 0.0003f, o.z[r])); normal.push_back(Vec3(0, 1, 0)); }
            addStitches(meshes[FootwearRegion::Stitch], line, normal, 0.0012f, 0.004f, 0.002f, 0.0003f);
        }
    }

    // Closed shoe. The upper is an annulus between the sole rim (row 0) and the collar loop (last row): real topology of
    // a shoe opening, not a capped surface. Collar loop from rays in the collar plane, stopped at the ankle clearance.
    static void buildShoe(const FootwearDefinition& def, FootwearFootBuild& f, const footwear_geom::SoleOutline& o, const FootSurfaceQuery& q, RM& meshes, const GarmentMesh& bindBody, const CharacterRig& rig) {
        using namespace footwear_geom;
        const FootMeasurements& m = f.measurements;
        const FootwearFit& fit = def.fitFor(f.side);
        const int P = 84, V = 18;
        float collarLift = -0.002f;
        if (def.kind == FootwearKind::Sneaker) collarLift = 0.006f;
        if (def.kind == FootwearKind::CasualShoe) collarLift = -0.006f;
        if (def.kind == FootwearKind::Loafer || def.kind == FootwearKind::MaryJane) collarLift = -0.012f;
        const bool heeled = footwearIsHeeled(def.kind);
        const bool lowVamp = heeled || def.kind == FootwearKind::MaryJane;
        if (heeled) collarLift = -0.020f;
        const float collarY = m.ankleHeight + collarLift;
        const float vampFrontZ = (def.kind == FootwearKind::MaryJane ? 0.60f : def.heel.vampFront) * m.length;
        if (lowVamp) f.closedFromFraction = (def.kind == FootwearKind::MaryJane ? 0.60f : def.heel.vampFront) + 0.06f;

        // Rim polyline around the outline, arc-length resampled: heel centre, +x side, toe, -x side.
        std::vector<Vec2> rim;
        for (int r = 0; r < o.rows(); ++r) rim.push_back(Vec2(o.maxX[r] - 0.0015f, o.z[r]));
        for (int r = o.rows() - 2; r >= 1; --r) rim.push_back(Vec2(o.minX[r] + 0.0015f, o.z[r]));
        std::vector<float> rs(rim.size() + 1, 0.0f);
        for (size_t k = 0; k < rim.size(); ++k) rs[k + 1] = rs[k] + glm::length(rim[(k + 1) % rim.size()] - rim[k]);
        auto rimAt = [&](float s) {
            s = std::fmod(s, rs.back());
            size_t k = static_cast<size_t>(std::upper_bound(rs.begin(), rs.end(), s) - rs.begin());
            k = std::clamp<size_t>(k, 1, rim.size());
            const float t = (s - rs[k - 1]) / std::max(1e-6f, rs[k] - rs[k - 1]);
            return rim[k - 1] + (rim[k % rim.size()] - rim[k - 1]) * t;
        };

        // Opening centre: the middle of the leg section at the collar height.
        float back = 1e9f, front = -1e9f, lo = 1e9f, hi = -1e9f;
        const Vec2 axisGuess(m.ankleLocal.x, m.ankleLocal.z);
        for (int a = 0; a < 16; ++a) {
            const float psi = 2.0f * kPi * static_cast<float>(a) / 16.0f;
            const Vec2 d(std::sin(psi), std::cos(psi));
            float rho = 0.16f;
            for (; rho > 0.0f; rho -= 0.002f) {
                const BodyContact c = q.closest(m.frame.toWorld(Vec3(axisGuess.x + d.x * rho, collarY, axisGuess.y + d.y * rho)));
                if (c.found && c.signedDistance < fit.ankleClearance) break;
            }
            const Vec2 h = axisGuess + d * rho;
            back = std::min(back, h.y); front = std::max(front, h.y); lo = std::min(lo, h.x); hi = std::max(hi, h.x);
        }
        const Vec2 center(0.5f * (lo + hi), 0.5f * (back + front));
        auto rayRadius = [&](float psi) {
            const Vec2 d(std::sin(psi), std::cos(psi));
            float rho = 0.16f;
            for (; rho > 0.0f; rho -= 0.0015f) {
                const BodyContact c = q.closest(m.frame.toWorld(Vec3(center.x + d.x * rho, collarY, center.y + d.y * rho)));
                if (c.found && c.signedDistance < fit.ankleClearance) break;
            }
            return rho;
        };
        // Collar loop: measured radius per angle, smoothed circularly (the leg's mesh is coarse).
        const int NA = 48;
        std::vector<float> radius(NA);
        for (int a = 0; a < NA; ++a) radius[a] = rayRadius(2.0f * kPi * static_cast<float>(a) / NA);
        for (int pass = 0; pass < 4; ++pass) {
            std::vector<float> old = radius;
            for (int a = 0; a < NA; ++a) radius[a] = 0.25f * old[(a + NA - 1) % NA] + 0.5f * old[a] + 0.25f * old[(a + 1) % NA];
        }
        // A low-cut vamp: the opening reaches forward over the foot, down to the vamp line. The front of the collar then follows the foot's top.
        if (lowVamp) {
            for (int a = 0; a < NA; ++a) {
                const float psi = 2.0f * kPi * static_cast<float>(a) / NA;
                const float cs = std::cos(psi);
                if (cs <= 0.0f) continue;
                const float reach = (vampFrontZ - center.y) / std::max(cs, 0.35f);
                radius[a] = std::max(radius[a], radius[a] + (reach - radius[a]) * cs * cs * cs);
            }
        }
        auto radiusAt = [&](float psi) {
            float u = psi / (2.0f * kPi); u -= std::floor(u);
            const float x = u * NA; const int a = static_cast<int>(x) % NA;
            const float t = x - std::floor(x);
            return radius[a] + (radius[(a + 1) % NA] - radius[a]) * t;
        };

        const float clearance = std::max(fit.instepClearance, 0.0035f);
        SurfaceGrid g;
        g.init(V + 1, P);
        // Collar height per column. Over a low vamp the collar lies on the foot rather than in a horizontal plane, and passes from the quarter's
        // height onto the foot gradually: a switch at the opening's centre left a 28-35 mm step on each side (test_footwear_collar_continuity).
        // The blend runs from 60 mm behind the centre to 30 mm ahead of it, so the vamp line ahead of that is unchanged. Where the opening's
        // reach changes, neighbouring columns' collar points bunch in plan and their heights differ: the heights are smoothed along the loop.
        std::vector<float> collarHeight(P);
        for (int c = 0; c < P; ++c) {
            const Vec2 R = rimAt(rs.back() * static_cast<float>(c) / P);
            const float psi = std::atan2(R.x - center.x, R.y - center.y);
            const Vec2 C = center + Vec2(std::sin(psi), std::cos(psi)) * radiusAt(psi);
            const float frontness = std::clamp(std::cos(psi), 0.0f, 1.0f);
            const float backness = std::clamp(-std::cos(psi), 0.0f, 1.0f);
            float yc = collarY + 0.010f * backness * backness - 0.004f * (1.0f - frontness) * (1.0f - backness);
            if (lowVamp && C.y > center.y - 0.060f) {
                const FootStation at = m.stationAt(std::clamp(C.y, 0.0f, m.length));
                const float half = std::max(1e-4f, 0.5f * at.width()), t = std::min(std::abs(C.x - at.centerX()) / half, 1.0f);
                const float onFoot = at.bottomY + (at.topY - at.bottomY) * std::sqrt(std::max(0.0f, 1.0f - t * t)) + clearance + 0.001f;
                const float w = smooth01(center.y - 0.060f, center.y + 0.030f, C.y);
                yc = yc + (std::min(yc, onFoot) - yc) * w;
            }
            collarHeight[c] = yc;
        }
        if (lowVamp) {
            for (int pass = 0; pass < 6; ++pass) {
                const std::vector<float> old = collarHeight;
                for (int c = 0; c < P; ++c) collarHeight[c] = 0.25f * old[(c + P - 1) % P] + 0.5f * old[c] + 0.25f * old[(c + 1) % P];
            }
        }
        for (int c = 0; c < P; ++c) {
            const Vec2 R = rimAt(rs.back() * static_cast<float>(c) / P);
            const float yRim = footbedHeight(m, fit, R.y) - 0.001f;
            const float psi = std::atan2(R.x - center.x, R.y - center.y);
            const float rho = radiusAt(psi);
            const Vec2 C = center + Vec2(std::sin(psi), std::cos(psi)) * rho;
            const float frontness = std::clamp(std::cos(psi), 0.0f, 1.0f);
            const float yc = collarHeight[c];
            const float e = 0.70f + 0.90f * frontness * frontness;
            for (int r = 0; r <= V; ++r) {
                const float v = static_cast<float>(r) / static_cast<float>(V);
                const float s = std::pow(v, 1.0f + 0.5f * (1.0f - frontness));
                const Vec2 plan = R + (C - R) * s;
                float y = yRim + (yc - yRim) * std::pow(std::sin(v * kPi * 0.5f), e);
                // Ahead of the opening the surface starts above the measured foot (an elliptical section between the
                // station's extents). Starting inside a thin region would send the closest-surface push out through
                // the underside of the toes.
                if (r > 0 && plan.y > center.y) {
                    const FootStation st = m.stationAt(std::min(plan.y, m.length));
                    const float halfW = std::max(1e-4f, 0.5f * st.width()), t = std::min(std::abs(plan.x - st.centerX()) / halfW, 1.0f);
                    const float beyond = std::clamp((plan.y - m.length) / std::max(1e-4f, fit.toeClearance), 0.0f, 1.0f);
                    const float top = st.bottomY + (st.topY - st.bottomY) * std::sqrt(std::max(0.0f, 1.0f - t * t)) * std::sqrt(std::max(0.0f, 1.0f - beyond * beyond));
                    const float wall = smooth01(0.0f, 0.22f, v);   // the rim itself stays on the sole
                    y = std::max(y, yRim + (top + clearance + 0.002f - yRim) * wall);
                }
                g.at(r, c) = Vec3(plan.x, y, plan.y);
            }
        }
        g.clearFoot(clearance, m.frame, q, [](int r, int) { return r == 0; }, true, 8);
        // The rim stays on the sole's height but moves in plan if the foot's coarse surface reaches it.
        for (int c = 0; c < P; ++c) {
            const BodyContact h = q.closest(m.frame.toWorld(g.at(0, c)));
            if (!h.found || h.signedDistance >= clearance) continue;
            Vec3 out = m.frame.dirToLocal(h.normal); out.y = 0.0f;
            if (glm::length(out) > 1e-4f) g.at(0, c) += glm::normalize(out) * (clearance - h.signedDistance);
        }

        // Reverse check: the vertices of a coarse foot can still reach a facet of the shell between its vertices. Foot
        // vertices ahead of the opening that lie outside (or within 1.5 mm of) the shell push the facet they reach.
        {
            const float openFront = center.y + radiusAt(0.0f);
            for (int pass = 0; pass < 3; ++pass) {
                GarmentMesh shell;
                shell.vertices.reserve(g.p.size());
                for (const Vec3& v : g.p) shell.vertices.push_back(m.frame.toWorld(v));
                for (int r = 0; r < V; ++r)
                    for (int c = 0; c < P; ++c) {
                        const uint32_t a = static_cast<uint32_t>(r * P + c), b = static_cast<uint32_t>((r + 1) * P + c), e = static_cast<uint32_t>(r * P + (c + 1) % P), h = static_cast<uint32_t>((r + 1) * P + (c + 1) % P);
                        shell.indices.insert(shell.indices.end(), {a, b, e, e, b, h});
                    }
                shell.computeNormals();
                DeformableBodyCollider col;
                if (!col.build(shell)) break;
                std::vector<Vec3> moved = g.p;
                for (uint32_t i : FootMeasurer::footVertexIndices(rig, m)) {
                    const Vec3 local = m.frame.toLocal(bindBody.vertices[i]);
                    if (local.z < openFront) continue;
                    const BodyContact c = col.closest(bindBody.vertices[i]);
                    if (!c.found || c.signedDistance < -0.0015f || c.signedDistance > 0.03f) continue;
                    const int quad = static_cast<int>(c.triangle) / 2, qr = quad / P, qc = quad % P;
                    const Vec3 push = m.frame.dirToLocal(c.normal) * (c.signedDistance + 0.0015f);
                    for (int dr : {0, 1}) for (int dc : {0, 1}) {
                        const int rr = qr + dr, cc = (qc + dc) % P;
                        if (rr > 0) moved[static_cast<size_t>(rr) * P + cc] += push;
                    }
                }
                g.p = moved;
            }
        }
        // Regions: the last rows are the collar; a toe cap and a heel counter are cut from the rest along their own curves.
        const float capStart = 0.80f * m.length + static_cast<float>(fit.sizeDelta) * (2.0f / 300.0f);
        auto capField = [&](const Vec3& p) {
            const float across = (p.x - m.stationAt(std::min(p.z, m.length)).centerX()) / 0.05f;
            return (capStart + 0.012f * across * across) - p.z;   // negative: inside the cap
        };
        auto heelField = [&](const Vec3& p) { return p.z - (0.20f * m.length - 0.010f * std::min(1.0f, p.y / m.ankleHeight)); };   // negative: inside the counter
        LM shell;
        std::vector<float> rowDist(static_cast<size_t>(V + 1) * P, 0.0f);
        for (int c = 0; c < P; ++c) for (int r = 1; r <= V; ++r) rowDist[static_cast<size_t>(r) * P + c] = rowDist[static_cast<size_t>(r - 1) * P + c] + glm::length(g.at(r, c) - g.at(r - 1, c));
        for (int r = 0; r <= V; ++r) for (int c = 0; c < P; ++c) shell.add(g.at(r, c), Vec2(rs.back() * static_cast<float>(c) / P, rowDist[static_cast<size_t>(r) * P + c]));
        auto gid = [&](int r, int c) { return static_cast<uint32_t>(r * P + c); };
        std::vector<uint32_t> body, collar;
        for (int r = 0; r < V; ++r)
            for (int c = 0; c < P; ++c) {
                const int d = (c + 1) % P;
                auto& dst = r >= V - 1 ? collar : body;
                dst.insert(dst.end(), {gid(r, c), gid(r + 1, c), gid(r, d), gid(r, d), gid(r + 1, c), gid(r + 1, d)});
            }
        std::vector<uint32_t> capTris, rest, counterTris, upperTris;
        if (def.design.toeCap) splitByField(shell, body, capField, capTris, rest); else rest = body;
        splitByField(shell, rest, heelField, counterTris, upperTris);
        auto emit = [&](FootwearRegion rg, const std::vector<uint32_t>& tris) {
            std::map<uint32_t, uint32_t> remap;
            LM& lm = meshes[rg];
            for (uint32_t v : tris) {
                auto it = remap.find(v);
                if (it == remap.end()) it = remap.emplace(v, lm.add(shell.v[v], shell.uv[v])).first;
                lm.i.push_back(it->second);
            }
        };
        emit(FootwearRegion::ToeCap, capTris);
        emit(FootwearRegion::HeelCounter, counterTris);
        emit(FootwearRegion::Upper, upperTris);
        emit(FootwearRegion::Collar, collar);
        // Rolled collar binding.
        {
            std::vector<Vec3> ring; std::vector<float> rad;
            for (int c = 0; c <= P; ++c) { ring.push_back(g.at(V, c % P)); rad.push_back(0.0042f); }
            addTube(meshes[FootwearRegion::Collar], ring, rad, 8);
        }
        // Outward normal of the grid.
        auto gridNormal = [&](int r, int c) {
            const int rp = std::min(r + 1, V), rm = std::max(r - 1, 0);
            const Vec3 n = glm::cross(g.at(rp, c) - g.at(rm, c), g.at(r, (c + 1) % P) - g.at(r, (c + P - 1) % P));
            return glm::length(n) > 1e-9f ? glm::normalize(n) : Vec3(0, 1, 0);
        };
        // Front of the opening and the top of the vamp ahead of it.
        const float psiFront = 0.0f;
        const float openingFrontZ = center.y + radiusAt(psiFront);
        auto upperY = [&](float x, float z) {
            float best = 1e9f, y = 0.0f;
            for (const Vec3& p : g.p) {
                const float d = (p.x - x) * (p.x - x) + (p.z - z) * (p.z - z);
                if (d < best && p.y > 0.015f) { best = d; y = p.y; }
            }
            return y;
        };
        // Tongue: a curved flap under the vamp, along the instep, rising a little out of the opening, with a rounded top edge. A surface wrapped
        // across the instep, not a rectangular section (which read as a block). Only laced shoes have one.
        if (def.design.laceRows > 0) {
            const float xc = m.stationAt(openingFrontZ).centerX();
            const int rowsT = 12, colsT = 9;
            SurfaceGrid t;
            t.init(rowsT, colsT);
            const float halfWidth = 0.024f;
            const float tongueClear = std::max(0.0015f, 0.5f * clearance);
            for (int r = 0; r < rowsT; ++r) {
                const float u = static_cast<float>(r) / static_cast<float>(rowsT - 1);
                const float roundTop = u > 0.8f ? 0.55f + 0.45f * std::sqrt(std::max(0.0f, 1.0f - std::pow((u - 0.8f) / 0.2f, 2.0f))) : 1.0f;   // a blunt rounded edge, not a point
                const Vec3 c(xc + (center.x - xc) * u * 0.5f, collarY - 0.010f + 0.022f * u, openingFrontZ + 0.020f - 0.030f * u);
                const FootStation st = m.stationAt(c.z);
                for (int k = 0; k < colsT; ++k) {
                    const float v = 2.0f * static_cast<float>(k) / static_cast<float>(colsT - 1) - 1.0f;
                    // Arched over the instep: the edges sit lower than the centre, starting clear of the foot.
                    t.at(r, k) = Vec3(c.x + v * halfWidth * roundTop, std::max(c.y, st.topY + tongueClear) - 0.012f * v * v, c.z);
                }
            }
            t.clearFoot(tongueClear, m.frame, q, [](int, int) { return false; }, false, 6);
            LM& tg = meshes[FootwearRegion::Tongue];
            const uint32_t base = static_cast<uint32_t>(tg.v.size());
            for (int r = 0; r < rowsT; ++r) for (int k = 0; k < colsT; ++k) tg.add(t.at(r, k), Vec2(t.at(r, k).x, t.at(r, k).y));
            auto tid = [&](int r, int k) { return base + static_cast<uint32_t>(r * colsT + k); };
            for (int r = 0; r + 1 < rowsT; ++r) for (int k = 0; k + 1 < colsT; ++k) { tg.tri(tid(r, k), tid(r, k + 1), tid(r + 1, k)); tg.tri(tid(r, k + 1), tid(r + 1, k + 1), tid(r + 1, k)); }
        }
        // Laces and eyelets (render-only), on the vamp ahead of the opening.
        const int rows = std::max(def.design.laceRows, 0);
        if (rows > 0) {
            const float zA = openingFrontZ + 0.004f, zB = openingFrontZ + 0.062f;
            std::array<std::vector<Vec3>, 2> eye;
            for (int i = 0; i < rows; ++i) {
                const float t = rows > 1 ? static_cast<float>(i) / static_cast<float>(rows - 1) : 0.0f;
                const float z = zA + (zB - zA) * t;
                const float cx = m.stationAt(z).centerX();
                const float half = 0.021f - 0.006f * t;
                for (int s = 0; s < 2; ++s) {
                    const float x = cx + (s == 0 ? half : -half);
                    eye[s].push_back(Vec3(x, upperY(x, z) + 0.0012f, z));
                    addTube(meshes[FootwearRegion::Buckle], {eye[s].back() - Vec3(0, 0.0006f, 0), eye[s].back() + Vec3(0, 0.0008f, 0)}, {0.0030f, 0.0030f}, 10);
                }
            }
            auto lace = [&](const Vec3& a, const Vec3& b) {
                const Vec3 mid = 0.5f * (a + b) + Vec3(0, 0.0025f, 0);
                addTube(meshes[FootwearRegion::Lace], {a, 0.5f * (a + mid) + Vec3(0, 0.0006f, 0), mid, 0.5f * (b + mid) + Vec3(0, 0.0006f, 0), b}, {0.0017f}, 6);
            };
            for (int i = 0; i < rows; ++i) {
                lace(eye[0][i], eye[1][i]);
                if (i + 1 < rows) { lace(eye[0][i], eye[1][i + 1]); lace(eye[1][i], eye[0][i + 1]); }
            }
        }
        if (def.design.stitching) {
            auto stitchRow = [&](int r) {
                std::vector<Vec3> line, normal;
                for (int c = 0; c <= P; ++c) { line.push_back(g.at(r, c % P)); normal.push_back(gridNormal(r, c % P)); }
                addStitches(meshes[FootwearRegion::Stitch], line, normal, 0.0013f, 0.0045f, 0.0022f, 0.0009f);
            };
            stitchRow(1);
            stitchRow(V - 2);
        }
    }
};

} // namespace clo3d
