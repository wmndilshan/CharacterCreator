#pragma once
// Outfit builder (phase 12, mixed fitting poses and the settings model phase 13; docs/engineering/
// PHASE_12_IMPLEMENTATION_REPORT.md, PHASE_13_IMPLEMENTATION_REPORT.md).
//
// Builds an outfit document (garmentKind "outfit") into ONE simulated garment through the established layered-outfit
// path (SareeOutfit::buildLayered, school uniform frock + tie): no new solver, no second construction pipeline.
//   1. plan: every visible instance is built by doc::buildGarment (registered generator or pattern path, unchanged)
//      from its component document; the instance placement offset is applied to its pre-fit arrangement. The outfit
//      is fitted in the OUTFIT POSE, the joint-wise union of the garments' fitting poses (OutfitPose.h); a garment
//      whose own pose differs has its arrangement transferred by the body's skinning (reported per garment, needs
//      the avatar: POSE_TRANSFER_NEEDS_BODY). Two poses rotating the same joint differently are FIT_POSE_CONFLICT.
//      Settings are resolved per class (resolveSettings): per triangle, per particle, global (equal or the outfit's),
//      stage, unsupported (OUTFIT_SETTINGS_CONFLICT / OUTFIT_SETTINGS_UNSUPPORTED).
//   2. assemble (layer order, inner first): each inner stage is fitted on its own and marked settled (the saree
//      blouse / petticoat rule), then the next instance is appended with
//        - its own collision layer (SewnGarment::vertexLayer) and a layer pair with every inner instance
//          (ClothCollisionConfig::layerPairs, 6 mm: the saree's blouse/saree value, not tuned here),
//        - its own physical material per triangle (ClothSimSettings::materials; ESTIMATED presets),
//        - its edge names prefixed "<instance>:" so band edges stay unique, and inner band edges re-bound in the
//          combined fit (gravity is off until the seams have closed, so a settled inner garment cannot slide first).
//      Materials (complete, incl. orthotropy and curves) per triangle, grain directions per panel, body friction and
//      seam passes per particle; substeps / iterations are the outfit document's; the fit schedule is the outermost
//      instance's (phase 12 used the outermost instance's friction, substeps and grain for everything).
//   3. the caller fits the result (GarmentSimulation::fit or the desktop's incremental fit) and may measure it
//      (measureOutfit: per instance stretch, seam gap, body penetration, and particles behind an inner layer).
// One visible instance: the garment exactly as its own document builds it (no prefixes, no layering).
#include "GarmentDocument.h"
#include "GarmentSimulation.h"
#include "OutfitPose.h"
#include "../physics/ClothTriangleCollision.h"
#include <chrono>
#include <functional>
#include <unordered_map>

namespace clo3d::outfit {

using Progress = std::function<bool(const char* phase, float fraction)>;   // false = cancel

struct InstancePart {
    std::string instanceId, name, kind, fabricId;
    int layer = 0;                     // document layer value
    uint8_t collisionLayer = 0;        // index in the combined garment (0 = innermost)
    // CharacterCreator: a top tucked into the bottoms. The two do not collide: a waistband presses the cloth flat, and the
    // 12 mm between layers would need more room than a fitted waistband has (the trousers burst when they were tried).
    bool tucked = false, waistband = false;
    size_t vertexBegin = 0, vertexEnd = 0, triangleBegin = 0, triangleEnd = 0;
    uint64_t constructionFingerprint = 0;   // the garment as built (before placement)
    // Panel index range in the combined garment (SewnGarment::vertexPanel) and the panel names, kept so reports can
    // name a location after the per-part geometry has been released (the desktop keeps only the combined garment).
    size_t panelBegin = 0;
    std::vector<std::string> panelNames;
    AvatarGarment garment;             // the instance's own garment (placement applied; arrangement in the outfit pose)
    FitReport stageFit;                // inner stages: the fit that settled it (layer order)
    bool settledBeforeFinalFit = false;
    // Phase 13: the garment's own (preferred) fitting pose and, when it differs from the outfit pose, the transfer of
    // its arrangement into the outfit pose (OutfitPose.h).
    std::string preferredPose = "bind";
    int preferredPoseClip = -1;
    PoseTransfer poseTransfer;
    // Phase 13: the garment's own simulation settings and what the combined simulation uses for it (resolveSettings).
    nlohmann::json settings;
};

// Global (shared-solver) settings of a combined stage, and the per-garment values the combined simulation keeps
// (phase 13, resolveSettings below).
struct OutfitSolverSettings {
    int substeps = 8, iterations = 6;           // the outfit document's simulation settings (quality accurate / interactive)
    bool bodyFrictionSubstepReference = false;  // collider-wide; inert while the body is held still (fits)
    bool anyFrictionDifference = false, anySeamPassDifference = false;
};

struct Plan {
    bool ok = false;
    std::string errorCode, errorMessage;
    int fitPoseClip = -1;              // the outfit pose's registered clip (-1: bind or composite; see pose)
    std::string fitPose = "bind";      // the outfit pose's name
    FitPose pose;                      // the outfit pose (joint-wise union of the garments' fitting poses)
    std::vector<InstancePart> parts;   // visible instances in layer order (inner first; equal layers: document order)
    std::vector<std::string> notes;    // information (what the build does)
    std::vector<std::string> warnings; // a garment behaves differently in the outfit than alone, or a setting is not applied
    OutfitSolverSettings solver;
};

struct Result {
    bool ok = false;
    std::string errorCode, errorMessage;
    AvatarGarment garment;             // combined garment, ready for the final fit
    std::vector<InstancePart> parts;
    int fitPoseClip = -1;
    FitPose pose;
    std::vector<std::string> notes;
    std::vector<std::string> warnings;
    OutfitSolverSettings solver;
    double milliseconds = 0.0;
};

inline std::string poseName(int clip) { return registeredPoseName(clip); }

// The body collider (or a controller) in the plan's outfit pose.
inline void holdOutfitPose(MotionController& m, const FitPose& pose, const CharacterAsset& body) { holdPose(m, pose, body.rig.restJoints); }
inline void poseColliderForOutfit(const CharacterAsset& body, DeformableBodyCollider& collider, const FitPose& pose) {
    if (!pose.composite && pose.clip < 0) return;   // bind pose: the collider is built in it
    MotionController m;
    m.initialize(body.renderMesh, body.rig);
    holdPose(m, pose, body.rig.restJoints);
    GarmentMesh posed;
    m.deformMesh(body.renderMesh, posed);
    collider.update(posed.vertices);
    collider.snapToCurrent();
}

// Rigid placement of a built garment's pre-fit arrangement: yaw about the body's vertical axis (x = 0, z = waist
// centre), then the offset. Identity placement leaves the garment bit-identical.
inline void applyPlacement(AvatarGarment& g, const doc::InstancePlacement& p, const BodyLandmarks& L) {
    if (p.identity()) return;
    const float zc = 0.5f * (L.waistFrontZ + L.waistBackZ);
    const float a = p.yawDeg * 3.14159265358979f / 180.0f, c = std::cos(a), s = std::sin(a);
    for (Vec3& v : g.sewn.placedMesh.vertices) {
        const float x = v.x, z = v.z - zc;
        v = Vec3(c * x + s * z + p.dx, v.y + p.dy, -s * x + c * z + zc + p.dz);
    }
    for (Vec3& n : g.sewn.placedMesh.normals) n = Vec3(c * n.x + s * n.z, n.y, -s * n.x + c * n.z);
}

namespace detail {

inline nlohmann::json settingsJson(const ClothSimSettings& s, const FitSettings& f) {
    return {{"friction", s.friction}, {"thickness_m", s.thickness}, {"substeps", s.substeps}, {"iterations", s.iterations},
            {"post_collision_seam_passes", s.postCollisionSeamPasses}, {"body_friction_substep_reference", s.bodyFrictionSubstepReference},
            {"orthotropic", s.orthotropic}, {"panel_grain_directions", s.panelGrainDirUV.size()}, {"materials", s.materials.size()},
            {"density", s.density}, {"stretch_stiffness", s.stretchStiffness}, {"bending_stiffness", s.bendingStiffness},
            {"internal_collision", s.collision.enabled()}, {"fit_max_steps", f.maxSteps}, {"fit_bind_band_at_start", f.bindBandAtStart},
            {"band_edges", f.bandEdges.size()}};
}

// Settings model of a combined (multi-garment) stage. Every field of a garment's ClothSimSettings / FitSettings is in
// exactly one class:
//   per triangle   density, stretch, bending, orthotropic wale / course / shear / bending, tensile curves and panel grain
//                  directions: kept per garment (ClothSimSettings::materials, panelGrainDirUV concatenated);
//   per particle   body friction (a fabric property: denim 0.1, jersey 0.3) and post-collision seam passes: kept per
//                  garment (ClothSimSettings::particleFriction / particleSeamPasses; empty = the scalar, unchanged);
//   global, equal  body collision offset (the protected 8 mm), air damping, particle radius, analytic bending, floor,
//                  sewn-cluster exclusion: must be equal in every garment (OUTFIT_SETTINGS_CONFLICT otherwise);
//   global, outfit time integration (substeps, iterations): one solver steps all garments together, so they are the
//                  outfit document's own simulation settings (quality accurate = 8 / interactive = 4 substeps), and a
//                  garment whose own value differs is reported;
//   global, collider  body friction reference: one body collider; it only acts while the body moves (inert in a fit,
//                  where the body is held still); for motion the value is used when all garments agree, else the
//                  legacy reference with a warning;
//   stage          fit schedule (steps, seam closing, gravity ramp, band binding at start): each stage is the fit of
//                  the garment added in it (inner stages their own, the final fit the outermost garment's); band edges
//                  of every garment are bound;
//   unsupported    garment-specific body-contact rules (arm-side rule, exterior hull, tethers, triangle contact groups,
//                  kinematic followers, cloth attachments, legacy layerSplit): OUTFIT_SETTINGS_UNSUPPORTED (no outfit
//                  garment kind uses them today).
inline bool resolveSettings(Plan& p, const doc::GarmentDocument& outfit) {
    for (InstancePart& part : p.parts) part.settings = {{"own", settingsJson(part.garment.sim, part.garment.fit)}};
    if (p.parts.size() < 2) {
        p.parts[0].settings["in_outfit"] = "identical: a single visible garment is built and fitted exactly as its own document";
        p.solver.substeps = p.parts[0].garment.sim.substeps;
        p.solver.iterations = p.parts[0].garment.sim.iterations;
        p.solver.bodyFrictionSubstepReference = p.parts[0].garment.sim.bodyFrictionSubstepReference;
        return true;
    }
    const ClothSimSettings& a = p.parts.front().garment.sim;
    for (const InstancePart& part : p.parts) {
        const ClothSimSettings& s = part.garment.sim;
        auto unsupported = [&](const char* what) {
            p.errorCode = "OUTFIT_SETTINGS_UNSUPPORTED";
            p.errorMessage = "garment " + part.instanceId + " ('" + part.name + "') uses " + what +
                             ", a garment-specific body-contact rule that cannot be combined with other garments in one simulation";
            return false;
        };
        if (s.armSideMode != 0) return unsupported("the arm-side rule");
        if (s.bodyExteriorHull) return unsupported("the exterior body hull");
        if (!s.tetherLayers.empty()) return unsupported("long-range tethers");
        // The outfit's own surface-contact setting (one group, every body region, every particle) is merged; other groups are not.
        for (const auto& grp : s.bodyTriangleGroups)
            if (grp.regions.size() != static_cast<size_t>(kSmplJointCount)) return unsupported("triangle body-contact groups");
        if (s.kinematicFollowersInContacts || !part.garment.sewn.clothAttachments.empty()) return unsupported("kinematic cloth attachments");
        if (s.layerSplit != 0) return unsupported("the legacy face layer split");
        auto conflict = [&](const char* field, double x, double y) {
            p.errorCode = "OUTFIT_SETTINGS_CONFLICT";
            char buf[160];
            std::snprintf(buf, sizeof buf, "%s differs (%g in %s, %g in %s)", field, y, part.instanceId.c_str(), x, p.parts.front().instanceId.c_str());
            p.errorMessage = std::string(buf) + "; it is a property of the one shared solver and cannot be set per garment";
            return false;
        };
        if (s.thickness != a.thickness) return conflict("body collision offset", a.thickness, s.thickness);
        if (s.airDamping != a.airDamping) return conflict("air damping", a.airDamping, s.airDamping);
        if (s.particleRadius != a.particleRadius) return conflict("particle radius", a.particleRadius, s.particleRadius);
        if (s.analyticBending != a.analyticBending) return conflict("analytic bending", a.analyticBending, s.analyticBending);
        if (s.floorCollision != a.floorCollision || s.floorY != a.floorY) return conflict("floor collision", a.floorY, s.floorY);
        if (s.excludeSewnClusters != a.excludeSewnClusters) return conflict("sewn-cluster exclusion", a.excludeSewnClusters, s.excludeSewnClusters);
    }
    OutfitSolverSettings& g = p.solver;
    g.substeps = outfit.simulation.substeps;
    g.iterations = outfit.simulation.iterations;
    bool refAgree = true;
    for (const InstancePart& part : p.parts) {
        const ClothSimSettings& s = part.garment.sim;
        refAgree = refAgree && s.bodyFrictionSubstepReference == a.bodyFrictionSubstepReference;
        g.anyFrictionDifference = g.anyFrictionDifference || s.friction != a.friction;
        g.anySeamPassDifference = g.anySeamPassDifference || s.postCollisionSeamPasses != a.postCollisionSeamPasses;
    }
    g.bodyFrictionSubstepReference = refAgree ? a.bodyFrictionSubstepReference : false;
    if (!refAgree)
        p.warnings.push_back("body friction reference: the garments disagree (corrected reference in some, legacy in others); one body collider has one, so the "
                             "legacy reference is used. It has no effect on the fit (the body is held still) and applies to motion only");
    for (InstancePart& part : p.parts) {
        const ClothSimSettings& s = part.garment.sim;
        nlohmann::json in = {{"friction", s.friction}, {"friction_scope", "per particle (this garment's fabric)"},
                             {"post_collision_seam_passes", s.postCollisionSeamPasses}, {"seam_pass_scope", "per particle (this garment's seams)"},
                             {"material_scope", "per triangle (density, stretch, bending, orthotropy, grain)"},
                             {"thickness_m", s.thickness}, {"substeps", g.substeps}, {"iterations", g.iterations},
                             {"integration_scope", "global: the outfit document's simulation settings"},
                             {"body_friction_substep_reference", g.bodyFrictionSubstepReference},
                             {"friction_reference_scope", "global collider; inert while the body is held still (fit)"}};
        if (s.substeps != g.substeps || s.iterations != g.iterations) {
            const std::string w = "garment " + part.instanceId + ": simulated with the outfit's " + std::to_string(g.substeps) + " substeps / " +
                                  std::to_string(g.iterations) + " iterations (alone: " + std::to_string(s.substeps) + " / " + std::to_string(s.iterations) + ")";
            p.warnings.push_back(w);
            in["integration_differs_from_own"] = true;
        }
        if (s.bodyFrictionSubstepReference != g.bodyFrictionSubstepReference) in["friction_reference_differs_from_own"] = true;
        if (!s.collision.layerPairs.empty() || (!s.collision.selfLayers.empty() && !s.collision.weldSeams))   // a document's selfCollision is kept
            p.warnings.push_back("garment " + part.instanceId + ": its internal layer / self collision is replaced by the outfit's layer pairs in combined stages");
        part.settings["in_outfit"] = in;
    }
    return true;
}

}   // namespace detail

// `body` (the avatar asset) is needed only when the garments' fitting poses differ (their arrangements are transferred
// to the outfit pose by the body's skinning, OutfitPose.h); without it such an outfit is refused (POSE_TRANSFER_NEEDS_BODY).
inline Plan plan(const doc::GarmentDocument& outfit, const BodyLandmarks& L, const std::array<Vec3, kSmplJointCount>& aPoseJoints,
                 const CharacterAsset* body = nullptr) {
    Plan p;
    if (outfit.garmentKind != "outfit") { p.errorCode = "NOT_AN_OUTFIT"; p.errorMessage = "the document is not an outfit"; return p; }
    const doc::ValidationResult v = doc::validate(outfit);
    if (!v.valid) { p.errorCode = v.errorCode; p.errorMessage = v.errorMessage; return p; }
    std::vector<const doc::GarmentInstance*> order;
    for (const auto& i : outfit.instances) if (i.visible) order.push_back(&i);
    if (order.empty()) { p.errorCode = "NO_VISIBLE_GARMENTS"; p.errorMessage = "the outfit has no visible garment to build"; return p; }
    std::stable_sort(order.begin(), order.end(), [](const doc::GarmentInstance* a, const doc::GarmentInstance* b) { return a->layer < b->layer; });
    std::vector<int> clips;
    std::vector<std::string> owners;
    for (const doc::GarmentInstance* i : order) {
        InstancePart part;
        part.instanceId = i->instanceId;
        part.name = i->garment.name;
        part.kind = i->garment.garmentKind;
        part.fabricId = i->fabricId;
        part.layer = i->layer;
        part.tucked = part.kind == "setin_tee" && i->garment.setInTeeStyle.tuckedIn;
        part.waistband = part.kind == "jeans" || part.kind == "shorts" || part.kind == "boxer_shorts" || part.kind == "revised_skirt" ||
                         part.kind == "aline_skirt";
        doc::GarmentDocument component = doc::componentDocument(outfit, *i);
        const doc::ValidationResult b = doc::buildGarment(component, L, aPoseJoints, part.garment);
        if (!b.valid) {
            p.errorCode = b.errorCode;
            p.errorMessage = "garment " + i->instanceId + " ('" + i->garment.name + "'): " + b.errorMessage;
            return p;
        }
        part.constructionFingerprint = component.construction.fingerprint;
        for (const auto& pn : part.garment.pattern.panels) part.panelNames.push_back(pn.name);
        part.preferredPoseClip = part.garment.fitPoseClip;
        part.preferredPose = poseName(part.garment.fitPoseClip);
        applyPlacement(part.garment, i->placement, L);
        clips.push_back(part.garment.fitPoseClip);
        owners.push_back(part.instanceId + " ('" + part.name + "')");
        p.parts.push_back(std::move(part));
    }
    const PoseComposition pc = composePoses(clips, owners);
    if (!pc.ok) { p.errorCode = "FIT_POSE_CONFLICT"; p.errorMessage = pc.errorMessage; return p; }
    p.pose = pc.pose;
    p.fitPoseClip = p.pose.composite ? -1 : p.pose.clip;
    p.fitPose = p.pose.name;
    for (InstancePart& part : p.parts) {
        const FitPose own = registeredFitPose(part.preferredPoseClip);
        if (own.name == p.pose.name) continue;   // same pose: the arrangement is the garment's own, untouched
        if (!body) {
            p.errorCode = "POSE_TRANSFER_NEEDS_BODY";
            p.errorMessage = "garment " + part.instanceId + " is arranged in the " + own.name + " pose and the outfit is fitted in the " + p.pose.name +
                             " pose; transferring its arrangement needs the avatar (skinning weights)";
            return p;
        }
        if (!part.garment.sewn.clothAttachments.empty()) {
            p.errorCode = "POSE_TRANSFER_UNSUPPORTED";
            p.errorMessage = "garment " + part.instanceId + " has cloth attachments placed in its own fitting pose; they cannot be transferred to the " +
                             p.pose.name + " pose";
            return p;
        }
        part.poseTransfer = transferArrangement(part.garment, *body, own, p.pose);
        part.garment.fitPoseClip = p.fitPoseClip;
        std::string joints;
        for (const auto& j : part.poseTransfer.joints) joints += (joints.empty() ? "" : ", ") + j;
        char buf[128];
        std::snprintf(buf, sizeof buf, "; %zu of %zu arranged vertices moved more than 1 mm, largest %.1f mm", part.poseTransfer.movedOver1mm,
                      part.poseTransfer.vertices, part.poseTransfer.maxDisplacementMm);
        p.warnings.push_back("garment " + part.instanceId + " ('" + part.name + "') prefers the " + own.name + " pose; it is fitted in the outfit pose " +
                             p.pose.name + " (its arrangement transferred by the body's skinning: " + joints + buf + ")");
    }
    if (p.parts.size() > 1 && p.pose.composite)
        p.notes.push_back("outfit pose " + p.pose.name + ": the union of the garments' fitting-pose joint rotations");
    if (!detail::resolveSettings(p, outfit)) return p;
    p.ok = true;
    return p;
}

// Outfit construction identity: FNV-1a over (instance id, garment construction fingerprint) in build order, plus the
// summed counts. Each garment keeps its own construction fingerprint (the registered ones are unchanged).
inline void recordConstruction(doc::GarmentDocument& outfit, const Plan& p) {
    uint64_t h = 1469598103934665603ull;
    auto mix = [&](const void* d, size_t n) { const auto* b = static_cast<const unsigned char*>(d); for (size_t i = 0; i < n; ++i) { h ^= b[i]; h *= 1099511628211ull; } };
    auto& c = outfit.construction;
    c.panelCount = c.seamCount = c.vertexCount = c.triangleCount = 0;
    c.panelNames.clear();
    for (const InstancePart& part : p.parts) {
        mix(part.instanceId.data(), part.instanceId.size());
        mix(&part.constructionFingerprint, sizeof(part.constructionFingerprint));
        c.panelCount += part.garment.pattern.panels.size();
        c.seamCount += part.garment.sewn.seamsBuilt;
        c.vertexCount += part.garment.sewn.flatMesh.vertices.size();
        c.triangleCount += part.garment.sewn.flatMesh.indices.size() / 3;
        for (const auto& pn : part.garment.pattern.panels) c.panelNames.push_back(part.instanceId + ":" + pn.name);
    }
    c.fingerprint = h;
    c.fingerprintHex = doc::hex64(h);
}

inline nlohmann::json poseTransferToJson(const PoseTransfer& t) {
    if (!t.applied) return {{"applied", false}};
    return {{"applied", true}, {"from", t.from}, {"to", t.to}, {"joints", t.joints}, {"vertices", t.vertices}, {"moved", t.moved},
            {"moved_over_0_1mm", t.movedOver01mm}, {"moved_over_1mm", t.movedOver1mm},
            {"max_displacement_mm", t.maxDisplacementMm}, {"mean_displacement_mm", t.meanDisplacementMm},
            {"method", "body skinning transfer (4 nearest body vertices: displacement + blended skinning rotation)"}};
}

inline nlohmann::json poseToJson(const FitPose& f) {
    nlohmann::json joints = nlohmann::json::array();
    for (int j : f.joints) joints.push_back(kSmplJointNames[j]);
    nlohmann::json src = nlohmann::json::array();
    for (int k : f.sources) src.push_back(registeredPoseName(k));
    return {{"name", f.name}, {"composite", f.composite}, {"rotated_joints", joints}, {"made_of", src}};
}

inline nlohmann::json planToJson(const Plan& p) {
    nlohmann::json parts = nlohmann::json::array();
    for (const auto& part : p.parts)
        parts.push_back({{"instanceId", part.instanceId}, {"name", part.name}, {"garmentKind", part.kind}, {"layer", part.layer},
                         {"constructionFingerprint", doc::hex64(part.constructionFingerprint)}, {"panels", part.panelNames.size()},
                         {"seams", part.garment.sewn.seamsBuilt}, {"vertices", part.garment.sewn.flatMesh.vertices.size()},
                         {"preferredFitPose", part.preferredPose}, {"fitPose", p.fitPose}, {"poseTransfer", poseTransferToJson(part.poseTransfer)},
                         {"settings", part.settings}});
    return {{"fitPose", p.fitPose}, {"outfitPose", poseToJson(p.pose)}, {"garments", parts}, {"notes", p.notes}, {"warnings", p.warnings},
            {"solver", {{"substeps", p.solver.substeps}, {"iterations", p.solver.iterations},
                        {"body_friction_substep_reference", p.solver.bodyFrictionSubstepReference},
                        {"per_particle_friction", p.solver.anyFrictionDifference}, {"per_particle_seam_passes", p.solver.anySeamPassDifference}}}};
}

namespace detail {

inline void prefixEdgeNames(SewnGarment& s, const std::string& prefix) {
    for (auto& [key, name] : s.edgeNames) name = prefix + name;
}

// Appends `g` (with its placed / fitted positions) to `s`; `settledIncoming` marks the appended vertices settled.
inline void append(SewnGarment& s, const SewnGarment& g) {
    const uint32_t base = static_cast<uint32_t>(s.flatMesh.vertices.size());
    size_t panelBase = 0;
    for (uint32_t p : s.vertexPanel) panelBase = std::max<size_t>(panelBase, p + 1);
    s.flatMesh.vertices.insert(s.flatMesh.vertices.end(), g.flatMesh.vertices.begin(), g.flatMesh.vertices.end());
    s.flatMesh.uvs.insert(s.flatMesh.uvs.end(), g.flatMesh.uvs.begin(), g.flatMesh.uvs.end());
    s.placedMesh.vertices.insert(s.placedMesh.vertices.end(), g.placedMesh.vertices.begin(), g.placedMesh.vertices.end());
    s.placedMesh.uvs.insert(s.placedMesh.uvs.end(), g.placedMesh.uvs.begin(), g.placedMesh.uvs.end());
    s.placedMesh.normals.resize(base, Vec3(0.0f));
    for (size_t i = 0; i < g.placedMesh.vertices.size(); ++i) s.placedMesh.normals.push_back(i < g.placedMesh.normals.size() ? g.placedMesh.normals[i] : Vec3(0.0f));
    for (uint32_t p : g.vertexPanel) s.vertexPanel.push_back(static_cast<uint32_t>(panelBase + p));
    for (uint32_t i : g.flatMesh.indices) { s.flatMesh.indices.push_back(base + i); s.placedMesh.indices.push_back(base + i); }
    const uint32_t seamBase = static_cast<uint32_t>(s.seamsBuilt);
    for (const SewingPair& sp : g.sewing) s.sewing.push_back({base + sp.a, base + sp.b, seamBase + sp.seam});
    for (const SewingPair& sp : g.basting) { s.basting.push_back({base + sp.a, base + sp.b, seamBase + sp.seam}); s.bastingGap = g.bastingGap; }
    for (uint32_t v : g.hangers) s.hangers.push_back(base + v);
    s.seamsBuilt += g.seamsBuilt;
    for (const auto& e : g.gathered) s.gathered.push_back({base + e.a, base + e.b, e.length});
    for (const auto& [key, verts] : g.edgeVertices) {
        std::vector<uint32_t> v;
        for (uint32_t i : verts) v.push_back(base + i);
        s.edgeVertices[{panelBase + key.first, key.second}] = v;
    }
    for (const auto& [key, name] : g.edgeNames) s.edgeNames[{panelBase + key.first, key.second}] = name;
    s.settled.resize(base, 0);
    s.settled.insert(s.settled.end(), g.flatMesh.vertices.size(), 0);
    for (const auto& a : g.clothAttachments) {
        SewnGarment::ClothPointAttachment c = a;
        c.particle += base; c.a += base; c.b += base; c.c += base;
        s.clothAttachments.push_back(c);
    }
}

// The complete physical material of a garment's single-material settings (phase 12 copied density, stretch and
// bending only, which dropped orthotropic wale / course / shear / bending and the tensile curves of e.g. boxer briefs).
inline ClothSimSettings::PhysicalMaterial materialOf(const ClothSimSettings& s) {
    ClothSimSettings::PhysicalMaterial m;
    m.density = s.density;
    m.stretchStiffness = s.stretchStiffness;
    m.bendingStiffness = s.bendingStiffness;
    m.stretchWale = s.stretchWale;
    m.stretchCourse = s.stretchCourse;
    m.shearStiffness = s.shearStiffness;
    m.bendingWale = s.bendingWale;
    m.bendingCourse = s.bendingCourse;
    m.orthotropic = s.orthotropic;
    m.waleCurve = s.waleCurve;
    m.courseCurve = s.courseCurve;
    return m;
}

inline void addNote(std::vector<std::string>& notes, const std::string& n) {
    if (std::find(notes.begin(), notes.end(), n) == notes.end()) notes.push_back(n);
}

// Settings of the stage made of parts[0..last] (the model is documented at resolveSettings):
//   last == 0  the innermost garment alone, exactly its own settings (only its band edge names carry the prefix);
//   last >= 1  global settings from the outfit (integration) / the outermost garment (fit schedule), and per garment:
//              materials per triangle, grain directions per panel, friction and seam passes per particle, band edges.
inline void stageSettings(std::vector<InstancePart>& parts, size_t last, AvatarGarment& combined, const OutfitSolverSettings& solver, int fitPoseClip,
                          std::vector<std::string>& notes) {
    const AvatarGarment& outer = parts[last].garment;
    combined.sim = outer.sim;
    combined.fit = outer.fit;
    combined.fitPoseClip = fitPoseClip;
    if (last == 0) {
        combined.sewn.triangleMaterial = outer.sewn.triangleMaterial;
        combined.sewn.vertexLayer = outer.sewn.vertexLayer;
        combined.fit.bandEdges.clear();
        for (const std::string& b : outer.fit.bandEdges) combined.fit.bandEdges.push_back(parts[0].instanceId + ":" + b);
        for (auto* names : {&combined.sim.bandRide.heldEdges, &combined.sim.bandRide.firmEdges}) for (std::string& b : *names) b = parts[0].instanceId + ":" + b;
        return;
    }
    combined.sim.substeps = solver.substeps;
    combined.sim.iterations = solver.iterations;
    combined.sim.bodyFrictionSubstepReference = solver.bodyFrictionSubstepReference;
    combined.sim.collision.selfLayers.clear();
    combined.sim.collision.weldSeams = false;
    combined.sim.collision.layerInnerPoints = false;
    combined.sim.materials.clear();
    combined.sim.panelGrainDirUV.clear();
    combined.sim.particleFriction.clear();
    combined.sim.particleSeamPasses.clear();
    // Seam bending per seam and the kind of body friction per particle: each garment keeps its own.
    combined.sim.seamBendingBySeam.clear();
    combined.sim.particleCoulomb.clear();
    combined.sim.particleWeld.clear();
    combined.sim.weldSeamContact = false;
    combined.sim.bandRide = {};
    combined.sim.frictionAgainstTension = false;
    combined.sim.squeezedHalfway = false;
    combined.sim.crossingGuard = false;
    combined.sim.triangleMembrane = false;
    for (size_t k = 0; k <= last; ++k) {
        combined.sim.crossingGuard = combined.sim.crossingGuard || parts[k].garment.sim.crossingGuard;
        combined.sim.triangleMembrane = combined.sim.triangleMembrane || parts[k].garment.sim.triangleMembrane;
    }
    combined.sim.seamBending = 0.0f;
    combined.sim.coulombFriction = false;
    {
        bool bends = false, coulomb = false, weld = false, ride = false;
        for (size_t k = 0; k <= last; ++k) { bends = bends || parts[k].garment.sim.seamBending > 0.0f; coulomb = coulomb || parts[k].garment.sim.coulombFriction; weld = weld || parts[k].garment.sim.weldSeamContact; ride = ride || parts[k].garment.sim.bandRide.enabled; }
        for (size_t k = 0; k <= last; ++k) {
            const AvatarGarment& g = parts[k].garment;
            if (bends) combined.sim.seamBendingBySeam.insert(combined.sim.seamBendingBySeam.end(), g.sewn.seamsBuilt, g.sim.seamBending);
            if (coulomb) combined.sim.particleCoulomb.insert(combined.sim.particleCoulomb.end(), g.sewn.flatMesh.vertices.size(), g.sim.coulombFriction ? uint8_t{1} : uint8_t{0});
            combined.sim.squeezedHalfway = combined.sim.squeezedHalfway || g.sim.squeezedHalfway;
            combined.sim.frictionAgainstTension = combined.sim.frictionAgainstTension || g.sim.frictionAgainstTension;   // acts on Coulomb particles only
            if (weld) combined.sim.particleWeld.insert(combined.sim.particleWeld.end(), g.sewn.flatMesh.vertices.size(), g.sim.weldSeamContact ? uint8_t{1} : uint8_t{0});
            if (ride) {
                if (g.sim.bandRide.enabled) { const auto rides = std::move(combined.sim.bandRide.particles); combined.sim.bandRide = g.sim.bandRide; combined.sim.bandRide.particles = rides; }
                combined.sim.bandRide.particles.insert(combined.sim.bandRide.particles.end(), g.sewn.flatMesh.vertices.size(), g.sim.bandRide.enabled ? uint8_t{1} : uint8_t{0});
            }
        }
    }
    combined.sewn.triangleMaterial.clear();
    combined.sewn.vertexLayer.clear();
    combined.sim.collision.layerPairs.clear();
    combined.sim.collision.layerInIterations = true;
    combined.sim.collision.queryRadius = std::max(combined.sim.collision.queryRadius, 0.018f);
    combined.sim.collision.detectMargin = std::max(combined.sim.collision.detectMargin, 1.0f);
    combined.sim.layerSplit = 0;
    combined.fit.bandEdges.clear();
    combined.sim.bodyTriangleGroups.clear();
    for (size_t k = 0; k <= last; ++k)
        for (const auto& grp : parts[k].garment.sim.bodyTriangleGroups) {
            if (combined.sim.bodyTriangleGroups.empty()) {
                combined.sim.bodyTriangleGroups.push_back(grp);
                combined.sim.bodyTriangleGroups[0].cloth.assign(parts[last].vertexEnd, 0);
            }
            std::fill(combined.sim.bodyTriangleGroups[0].cloth.begin() + static_cast<std::ptrdiff_t>(parts[k].vertexBegin),
                      combined.sim.bodyTriangleGroups[0].cloth.begin() + static_cast<std::ptrdiff_t>(parts[k].vertexEnd), uint8_t{1});
        }
    bool anyGrain = false, anyLegs = false;
    int maxPasses = 0;
    combined.fit.legSide.clear();
    for (size_t k = 0; k <= last; ++k) if (!parts[k].garment.fit.legSide.empty()) { anyLegs = true; combined.fit.legSideBelowY = parts[k].garment.fit.legSideBelowY; }
    for (size_t k = 0; k <= last; ++k) {
        anyGrain = anyGrain || !parts[k].garment.sim.panelGrainDirUV.empty();
        maxPasses = std::max(maxPasses, parts[k].garment.sim.postCollisionSeamPasses);
    }
    std::vector<std::string> held, firm;
    bool frictionDiffers = false, passesDiffer = false;
    for (size_t k = 0; k <= last; ++k) {
        frictionDiffers = frictionDiffers || parts[k].garment.sim.friction != outer.sim.friction;
        passesDiffer = passesDiffer || parts[k].garment.sim.postCollisionSeamPasses != outer.sim.postCollisionSeamPasses;
    }
    combined.sim.postCollisionSeamPasses = maxPasses;
    for (size_t k = 0; k <= last; ++k) {
        const InstancePart& part = parts[k];
        const AvatarGarment& g = part.garment;
        const uint8_t matBase = static_cast<uint8_t>(combined.sim.materials.size());
        if (!g.sim.materials.empty()) combined.sim.materials.insert(combined.sim.materials.end(), g.sim.materials.begin(), g.sim.materials.end());
        else combined.sim.materials.push_back(materialOf(g.sim));
        const size_t nt = part.triangleEnd - part.triangleBegin;
        for (size_t t = 0; t < nt; ++t) {
            const uint8_t local = t < g.sewn.triangleMaterial.size() ? g.sewn.triangleMaterial[t] : 0;
            combined.sewn.triangleMaterial.push_back(static_cast<uint8_t>(matBase + local));
        }
        const size_t nv = part.vertexEnd - part.vertexBegin;
        if (anyLegs) { combined.fit.legSide.insert(combined.fit.legSide.end(), g.fit.legSide.begin(), g.fit.legSide.end()); combined.fit.legSide.resize(part.vertexEnd, 0); }
        combined.sewn.vertexLayer.insert(combined.sewn.vertexLayer.end(), nv, part.collisionLayer);
        combined.sim.collision.layerInnerPoints = combined.sim.collision.layerInnerPoints || g.sim.collision.layerInnerPoints;
        // A garment built with self-collision keeps it in the outfit, on its own layer.
        if (!g.sim.collision.selfLayers.empty() && g.sim.collision.weldSeams) {
            combined.sim.collision.selfLayers.push_back(part.collisionLayer);
            combined.sim.collision.weldSeams = true;
        }
        // Per particle only where the garments differ (empty = the scalar for every particle: the unchanged path).
        if (frictionDiffers) combined.sim.particleFriction.insert(combined.sim.particleFriction.end(), nv, g.sim.friction);
        if (passesDiffer) combined.sim.particleSeamPasses.insert(combined.sim.particleSeamPasses.end(), nv, static_cast<uint8_t>(g.sim.postCollisionSeamPasses));
        // Grain directions per panel: zero entries leave a panel without grain exactly as an empty list does.
        if (anyGrain) {
            combined.sim.panelGrainDirUV.resize(part.panelBegin, Vec2(0.0f));
            for (size_t pn = 0; pn < part.panelNames.size(); ++pn)
                combined.sim.panelGrainDirUV.push_back(pn < g.sim.panelGrainDirUV.size() ? g.sim.panelGrainDirUV[pn] : Vec2(0.0f));
        }
        for (size_t j = 0; j < k; ++j)
            if (!(parts[j].tucked && part.waistband) && !(part.tucked && parts[j].waistband))
                combined.sim.collision.layerPairs.push_back({parts[j].collisionLayer, part.collisionLayer, 0.012f});
        for (const std::string& b : g.fit.bandEdges) combined.fit.bandEdges.push_back(part.instanceId + ":" + b);
        for (const std::string& b : g.sim.bandRide.heldEdges) held.push_back(part.instanceId + ":" + b);
        for (const std::string& b : g.sim.bandRide.firmEdges) firm.push_back(part.instanceId + ":" + b);
        combined.fit.bandSewnTogether = combined.fit.bandSewnTogether || g.fit.bandSewnTogether;
        combined.fit.bandEvenTension = combined.fit.bandEvenTension || g.fit.bandEvenTension;
    }
    // 6 mm between cloth meshed at 25 mm lets edges cut through each other in a tight bend, the lap of a squat. 9 mm crossed far
    // less (PHASE_19_IMPLEMENTATION_REPORT.md); it goes with the inner points, so earlier outfits keep their spacing.
    if (combined.sim.collision.layerInnerPoints) for (ClothLayerPair& p : combined.sim.collision.layerPairs) p.thickness = 0.009f;
    combined.sim.bandRide.heldEdges = held;
    combined.sim.bandRide.firmEdges = firm;
    if (frictionDiffers) addNote(notes, "body friction kept per garment (per particle: each garment's fabric value)");
    if (passesDiffer) addNote(notes, "post-collision seam passes kept per garment (each garment's own seams)");
}

} // namespace detail

// Assembles the plan into the combined garment. `collider` must be posed in plan.fitPoseClip (the caller's job, as
// for any garment). Inner stages are fitted here (progress phases "fit <id>"); the final fit is the caller's.
inline Result assemble(Plan plan, DeformableBodyCollider& collider, const Progress& progress = {}) {
    Result r;
    const auto t0 = std::chrono::steady_clock::now();
    r.fitPoseClip = plan.fitPoseClip;
    r.pose = plan.pose;
    r.notes = plan.notes;
    r.warnings = plan.warnings;
    r.solver = plan.solver;
    if (!plan.ok) { r.errorCode = plan.errorCode; r.errorMessage = plan.errorMessage; return r; }
    std::vector<InstancePart>& parts = plan.parts;
    if (parts.size() == 1) {
        InstancePart& p = parts[0];
        p.vertexEnd = p.garment.sewn.flatMesh.vertices.size();
        p.triangleEnd = p.garment.sewn.flatMesh.indices.size() / 3;
        r.garment = p.garment;
        r.parts = std::move(parts);
        r.ok = true;
        r.milliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        return r;
    }
    AvatarGarment combined;
    for (size_t k = 0; k < parts.size(); ++k) {
        InstancePart& part = parts[k];
        part.collisionLayer = static_cast<uint8_t>(k);
        SewnGarment s = part.garment.sewn;
        detail::prefixEdgeNames(s, part.instanceId + ":");
        if (k == 0) {
            combined = part.garment;
            combined.sewn = s;
            combined.sewn.settled.assign(s.flatMesh.vertices.size(), 0);
        } else {
            // Fit the stage so far (parts 0..k-1) and settle it.
            detail::stageSettings(parts, k - 1, combined, plan.solver, plan.fitPoseClip, r.notes);
            const std::string phase = "fit " + parts[k - 1].instanceId;
            GarmentSimulation sim;
            if (!sim.setupSewn(combined.sewn, collider, combined.sim)) { r.errorCode = "SETUP_FAILED"; r.errorMessage = phase + ": simulation setup failed"; return r; }
            sim.beginFit(combined.fit);
            while (sim.advanceFit(10)) {
                if (progress && !progress(phase.c_str(), sim.fitProgress())) { r.errorCode = "CANCELLED"; r.errorMessage = "cancelled"; return r; }
            }
            parts[k - 1].stageFit = sim.finishFit();
            if (!parts[k - 1].stageFit.finite) { r.errorCode = "FIT_NOT_FINITE"; r.errorMessage = phase + ": fit not finite"; return r; }
            combined.sewn.placedMesh.vertices = sim.solver().positions;
            combined.sewn.settled.assign(combined.sewn.flatMesh.vertices.size(), 1);
            for (size_t j = 0; j < k; ++j) parts[j].settledBeforeFinalFit = true;
            for (uint32_t pn : combined.sewn.vertexPanel) part.panelBegin = std::max<size_t>(part.panelBegin, pn + 1);   // append()'s panel base
            detail::append(combined.sewn, s);
        }
        part.vertexBegin = combined.sewn.flatMesh.vertices.size() - s.flatMesh.vertices.size();
        part.vertexEnd = combined.sewn.flatMesh.vertices.size();
        part.triangleBegin = combined.sewn.flatMesh.indices.size() / 3 - s.flatMesh.indices.size() / 3;
        part.triangleEnd = combined.sewn.flatMesh.indices.size() / 3;
        if (k == 0) { part.vertexBegin = 0; part.triangleBegin = 0; }
    }
    detail::stageSettings(parts, parts.size() - 1, combined, plan.solver, plan.fitPoseClip, r.notes);
    combined.sewn.name = "Outfit";
    combined.details = GarmentDetails{};   // render-only details are per garment; only designed garments' are carried over
    for (const auto& part : parts) if (part.garment.details.keepInOutfit) combined.details.append(part.garment.details, static_cast<uint32_t>(part.vertexBegin));
    r.garment = std::move(combined);
    r.parts = std::move(parts);
    r.ok = true;
    if (progress) progress("ready", 1.0f);
    r.milliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    return r;
}

// ---- measurement (reporting only; no gate is defined for outfits) ----

struct InstanceMetrics {
    std::string instanceId, name, kind;
    size_t particles = 0, triangles = 0;
    float stretchP95 = 0.0f, stretchMax = 0.0f;
    float maxSeamGap = 0.0f;
    size_t bodyPenetrating = 0;
    float bodyMaxDepth = 0.0f;
    size_t behindInnerLayer = 0;       // particles behind (body side of) a lower layer's surface, within 2 cm of it
    float outwardTriangleFraction = 0.0f;   // triangles whose normal faces away from the body (validity of the above)
};

inline std::vector<InstanceMetrics> measure(const Result& r, const GarmentSimulation& sim, const DeformableBodyCollider& collider) {
    std::vector<InstanceMetrics> out;
    const auto& P = sim.solver().positions;
    const auto& I = r.garment.sewn.flatMesh.indices;
    std::vector<int> owner(P.size(), -1);
    for (size_t k = 0; k < r.parts.size(); ++k)
        for (size_t v = r.parts[k].vertexBegin; v < r.parts[k].vertexEnd && v < P.size(); ++v) owner[v] = static_cast<int>(k);
    for (size_t k = 0; k < r.parts.size(); ++k) {
        const InstancePart& part = r.parts[k];
        InstanceMetrics m;
        m.instanceId = part.instanceId; m.name = part.name; m.kind = part.kind;
        m.particles = part.vertexEnd - part.vertexBegin;
        m.triangles = part.triangleEnd - part.triangleBegin;
        std::vector<float> st;
        for (const auto& c : sim.solver().distanceConstraints) {
            if (c.p1 >= P.size() || owner[c.p1] != static_cast<int>(k)) continue;
            const float e = (glm::length(P[c.p1] - P[c.p2]) - c.restLength) / std::max(c.restLength, 1e-9f);
            st.push_back(std::max(e, 0.0f));
            m.stretchMax = std::max(m.stretchMax, std::max(e, 0.0f));
        }
        if (!st.empty()) {
            const size_t q = static_cast<size_t>(0.95 * (st.size() - 1));
            std::nth_element(st.begin(), st.begin() + q, st.end());
            m.stretchP95 = st[q];
        }
        for (const SewingPair& sp : r.garment.sewn.sewing)
            if (sp.a < P.size() && owner[sp.a] == static_cast<int>(k)) m.maxSeamGap = std::max(m.maxSeamGap, glm::length(P[sp.a] - P[sp.b]));
        for (size_t v = part.vertexBegin; v < part.vertexEnd; ++v) {
            const BodyContact c = collider.closest(P[v]);
            if (c.found && c.signedDistance < 0.0f) { ++m.bodyPenetrating; m.bodyMaxDepth = std::max(m.bodyMaxDepth, -c.signedDistance); }
        }
        size_t outward = 0;
        for (size_t t = part.triangleBegin; t < part.triangleEnd; ++t) {
            const Vec3 a = P[I[3 * t]], b = P[I[3 * t + 1]], c = P[I[3 * t + 2]];
            const Vec3 n = glm::cross(b - a, c - a), ctr = (a + b + c) / 3.0f;
            const BodyContact bc = collider.closest(ctr);
            if (bc.found && glm::dot(n, ctr - bc.point) > 0.0f) ++outward;
        }
        m.outwardTriangleFraction = m.triangles ? static_cast<float>(outward) / m.triangles : 0.0f;
        if (k > 0) {
            // Lower-layer triangles hashed by centroid (3 cm cells); nearest within 2 cm decides the side.
            const float cell = 0.03f;
            auto key = [&](const Vec3& p) { return (int64_t(std::floor(p.x / cell)) * 73856093) ^ (int64_t(std::floor(p.y / cell)) * 19349663) ^ (int64_t(std::floor(p.z / cell)) * 83492791); };
            std::unordered_map<int64_t, std::vector<size_t>> grid;
            for (size_t j = 0; j < k; ++j)
                for (size_t t = r.parts[j].triangleBegin; t < r.parts[j].triangleEnd; ++t)
                    grid[key((P[I[3 * t]] + P[I[3 * t + 1]] + P[I[3 * t + 2]]) / 3.0f)].push_back(t);
            for (size_t v = part.vertexBegin; v < part.vertexEnd; ++v) {
                const Vec3 p = P[v];
                float best = 0.02f;
                float side = 1.0f;
                for (int dx = -1; dx <= 1; ++dx) for (int dy = -1; dy <= 1; ++dy) for (int dz = -1; dz <= 1; ++dz) {
                    const auto it = grid.find(key(p + Vec3(dx * cell, dy * cell, dz * cell)));
                    if (it == grid.end()) continue;
                    for (size_t t : it->second) {
                        const Vec3 a = P[I[3 * t]], b = P[I[3 * t + 1]], c = P[I[3 * t + 2]];
                        const clothcollision::TriPoint cp = clothcollision::closestOnTriangle(p, a, b, c);
                        const float d = glm::length(p - cp.q);
                        if (d >= best) continue;
                        best = d;
                        side = glm::dot(p - cp.q, glm::cross(b - a, c - a));
                    }
                }
                if (side < 0.0f) ++m.behindInnerLayer;
            }
        }
        out.push_back(m);
    }
    return out;
}

inline nlohmann::json metricsToJson(const std::vector<InstanceMetrics>& ms) {
    nlohmann::json a = nlohmann::json::array();
    for (const auto& m : ms)
        a.push_back({{"instanceId", m.instanceId}, {"name", m.name}, {"garmentKind", m.kind}, {"particles", m.particles}, {"triangles", m.triangles},
                     {"stretch_p95", m.stretchP95}, {"stretch_max", m.stretchMax}, {"max_seam_gap_mm", 1000.0 * m.maxSeamGap},
                     {"body_penetrating_particles", m.bodyPenetrating}, {"body_max_depth_mm", 1000.0 * m.bodyMaxDepth},
                     {"particles_behind_inner_layer", m.behindInnerLayer}, {"outward_triangle_fraction", m.outwardTriangleFraction}});
    return a;
}

} // namespace clo3d::outfit
