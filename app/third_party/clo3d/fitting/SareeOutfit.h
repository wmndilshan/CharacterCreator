#pragma once
// Saree outfit: saree blouse + continuous saree, simulated together (SAREE_DRAPING_ARCHITECTURE.md).
//
// Workflow (SareeOutfit::build):
//   1. build the saree blouse from its pattern and fit it alone in the A-pose (seams closed, settled on the body);
//   2. initialise the saree drape around the body (SareeDrapeInitializer) with the pallu over the fitted blouse;
//   3. merge both into ONE SewnGarment / GarmentSimulation: blouse vertices first (their fitted positions, flagged
//      `settled` so setup does not move them), then the saree grid. Blouse-saree contact is therefore handled by the
//      solver's own particle self-collision (same mechanism as cloth-cloth contact within a garment); the body
//      collider is unchanged;
//   4. settle: GarmentSimulation::fit binds the tuck rows (and the pallu pin) to the body at the start, ramps gravity
//      in and lets the drape settle; then normal dynamic simulation.
// One solver means one set of material parameters for the whole outfit: the saree fabric preset (the blouse is
// built from the same silk-like preset by default).
//
// Layered engine (OutfitEngine::Layered, the default since outfit format version 2; PETTICOAT_AND_SAREE_TUCK.md,
// SAREE_LAYER_COLLISION.md, PER_GARMENT_MATERIALS.md):
//   * layers body / blouse (0) / petticoat (1) / saree (2): the petticoat is a sewn garment fitted alone like the
//     blouse; its waistband top is bound to the body (framed attachment, no binding move);
//   * the saree tuck is attached to the petticoat cloth (point-triangle XPBD attachments, two-way: the petticoat
//     carries the saree) or, for comparison, to the body with framed attachments (TuckAnchor::Body); the pallu pin is
//     attached to the blouse at the shoulder. No attachment filter is needed: nothing is moved when attached;
//   * collision matrix (ClothCollisionConfig): blouse -> saree and petticoat -> saree triangle layer collision (edges
//     and vertices included, continuous crossing test), saree vertex-triangle + edge-edge self-collision;
//     blouse / petticoat off (they do not overlap); every layer against the body as before;
//   * per-triangle materials: blouse, petticoat, saree body, saree border (and optionally the pallu) each with
//     their own fabric preset.
// Legacy engine (version 1 files): the original single-material build with the face-only layer test.
//
// OutfitDefinition is the reproducible design configuration (JSON); transient simulation state is not serialised.
#include "DrapedTextile.h"
#include "PetticoatGarments.h"
#include "SareeBlouseGarments.h"
#include "SareeDrape.h"
#include "../rendering/SareeDesign.h"
#include <fstream>
#include <nlohmann/json.hpp>

namespace clo3d {

enum class OutfitEngine { Legacy = 0, Layered = 1 };
enum class TuckAnchor { Petticoat = 0, Body = 1 };

struct OutfitDefinition {
    std::string name = "Saree outfit";
    SareeBlouseConfig blouse;
    SareeDrapeConfiguration drape;
    SareeDesign design;
    FabricPresetId fabric = FabricPresetId::SilkLike;          // saree body
    bool includeSaree = true;   // false: blouse only
    // Layered engine (format version 2).
    OutfitEngine engine = OutfitEngine::Layered;
    bool includePetticoat = true;
    PetticoatConfig petticoat;
    TuckAnchor tuckAnchor = TuckAnchor::Petticoat;
    FabricPresetId blouseFabric = FabricPresetId::SilkLike;
    FabricPresetId borderFabric = FabricPresetId::ZariBorder;  // saree border bands (long edges)
    FabricPresetId palluFabric = FabricPresetId::SilkLike;     // saree pallu region
    // Triangle self-collision of the saree / accessory (vertex-triangle, interleaved with the constraint iterations).
    // Off by default: measured to raise the saree stretch and the saree-under-blouse count (Nivi Spin: stretch p95
    // 20.8% -> 28.7%, under-blouse 81 -> 133; CONTINUOUS_CLOTH_SELF_COLLISION.md). Layer collision stays on.
    bool sareeSelfCollision = false;
    float tuckCompliance = 0.0f;                                // saree-petticoat attachment compliance (m/N); 0 = hard
    TextileKind accessory = TextileKind::None;                  // optional dupatta / shawl (layer 3)
    // Pallu pin target. Body (default): framed attachment to the skin at the shoulder (as format version 1). Blouse:
    // kinematic attachment to the nearest blouse triangle - measured worse: the nearest triangles at the shoulder
    // include the sleeve cap, which swings with the arm (Nivi Spin: pallu 0.37 m from the shoulder).
    TuckAnchor pinAnchor = TuckAnchor::Body;
};

struct OutfitBuild {
    AvatarGarment garment;            // combined (pattern = blouse pattern; sewn = blouse + petticoat + saree)
    size_t blouseVertices = 0, petticoatVertices = 0, sareeVertices = 0;
    SareeDrapeResult drape;           // saree vertex indices are offset by sareeBase() in `garment`
    FitReport blouseFit, petticoatFit;
    GarmentDetails attachmentMarkers; // render-only markers on tuck / pin vertices
    size_t clothAttachments = 0;      // saree -> petticoat / blouse attachments (layered engine)
    size_t accessoryVertices = 0;     // dupatta / shawl, after the saree
    DrapedTextileResult accessory;
    std::string error;
    bool ok() const { return error.empty(); }
    size_t sareeBase() const { return blouseVertices + petticoatVertices; }
    uint32_t sareeVertex(uint32_t local) const { return static_cast<uint32_t>(sareeBase()) + local; }
    size_t accessoryBase() const { return sareeBase() + sareeVertices; }
    uint8_t layerOf(size_t v) const { return v < blouseVertices ? 0 : (v < sareeBase() ? 1 : (v < accessoryBase() ? 2 : 3)); }
};

class SareeOutfit {
public:
    static constexpr uint64_t kAccessoryPin = 9101;
    static constexpr uint64_t kSareeHem = 9001, kSareeTop = 9002, kSareeInnerEnd = 9003, kSareePalluEnd = 9004, kSareeTuck = 9005, kSareePin = 9006;

    // `collider` posed in the A-pose (MotionController::kAPoseClip); `poseJoints` the joints of that pose.
    // Optional progress / cancellation (async desktop build): progress(phase, fraction) returns false to cancel.
    using Progress = std::function<bool(const char*, float)>;

    static OutfitBuild build(const BodyLandmarks& L, const std::array<Vec3, kSmplJointCount>& poseJoints, DeformableBodyCollider& collider,
                             const OutfitDefinition& def, const Progress& progress = {}) {
        if (def.engine == OutfitEngine::Layered) return buildLayered(L, poseJoints, collider, def, progress);
        OutfitBuild out;
        // 1. blouse, fitted alone.
        AvatarGarment blouse = SareeBlouseGarments::build(L, poseJoints, def.blouse);
        FabricPresets::apply(FabricPresets::get(def.fabric), blouse.sim);
        {
            GarmentSimulation sim;
            if (!sim.setupSewn(blouse.sewn, collider, blouse.sim)) { out.error = "blouse setup failed"; return out; }
            out.blouseFit = sim.fit(blouse.fit);
            if (!out.blouseFit.finite) { out.error = "blouse fit not finite"; return out; }
            blouse.sewn.placedMesh.vertices = sim.solver().positions;
        }
        out.garment = blouse;
        out.blouseVertices = blouse.sewn.flatMesh.vertices.size();
        out.garment.sewn.settled.assign(out.blouseVertices, 1);
        if (!def.includeSaree) return out;

        // 2. saree drape.
        out.drape = SareeDrapeInitializer::initialize(def.drape, L, collider);
        if (!out.drape.ok()) { out.error = out.drape.error; return out; }
        // Attachments only where binding preserves the drape: GarmentSimulation binds a vertex at the closest body point
        // plus an offset along that point's normal, which moves a vertex whose closest point lies on a mesh edge or
        // vertex (shoulder top, stacked layers). Such vertices (measured: up to 9.6 cm moves, 1100% frozen strain at the
        // pin) stay free; the rest of the tuck / pin set holds the drape.
        {
            const float thickness = blouse.sim.thickness, maxOffset = 0.20f;
            auto keep = [&](std::vector<uint32_t>& set) {
                std::vector<uint32_t> kept;
                for (uint32_t v : set) {
                    const Vec3 p = out.drape.placed[v];
                    const BodyContact c = collider.closest(p);
                    if (!c.found) continue;
                    const Vec3 bound = c.point + c.normal * std::clamp(c.signedDistance, thickness, maxOffset);
                    if (glm::length(bound - p) < 0.003f) kept.push_back(v);
                }
                set = std::move(kept);
            };
            keep(out.drape.tuck);
            keep(out.drape.pin);
            if (out.drape.tuck.empty()) { out.error = "no tuck vertex can be attached without moving it"; return out; }
        }
        // 3. merge.
        appendSaree(out.garment.sewn, out.drape);
        out.sareeVertices = out.drape.panel.flat.vertices.size();
        // 4. settle settings.
        FitSettings& fs = out.garment.fit;
        fs = FitSettings{};
        fs.bandEdges = {"Saree Tuck"};
        if (def.drape.pallu.pin) fs.bandEdges.push_back("Saree Pallu Pin");
        fs.bindBandAtStart = true;
        fs.bandMaxOffset = 0.20f;       // pleat layers sit up to ~12 cm out at the tuck
        fs.seamClosingSteps = 1;        // blouse seams are already closed
        fs.gravityRampSteps = 60;
        fs.maxSteps = 300;
        out.garment.sim.particleRadius = 0.004f;   // >= 2 r layer spacing in the drape (SareeDrapeConfiguration)
        // Explicit blouse collision surface for the saree: saree particles stay outside the blouse triangles
        // (particle self-collision alone let the pallu sink through the 2.5 cm blouse mesh during settling).
        out.garment.sim.layerSplit = static_cast<uint32_t>(out.blouseVertices);
        out.garment.sim.layerThickness = 0.006f;
        // Markers.
        for (size_t k = 0; k < out.drape.tuck.size(); k += 3) out.attachmentMarkers.addVertexDisc(out.sareeVertex(out.drape.tuck[k]), 0.006f, 0.003f, 2);
        for (size_t k = 0; k < out.drape.pin.size(); k += 4) out.attachmentMarkers.addVertexDisc(out.sareeVertex(out.drape.pin[k]), 0.008f, 0.004f, 2);
        return out;
    }

    // ---- layered engine ----
    static constexpr float kParticleRadius = 0.0028f;
    static constexpr int kSareeIterations = 12;
    static bool fitAlone(AvatarGarment& g, DeformableBodyCollider& collider, FitReport& report, const char* phase, const Progress& progress,
                         std::string& error) {
        GarmentSimulation sim;
        if (!sim.setupSewn(g.sewn, collider, g.sim)) { error = std::string(phase) + ": setup failed"; return false; }
        sim.beginFit(g.fit);
        while (sim.advanceFit(10)) {
            if (progress && !progress(phase, sim.fitProgress())) { error = "cancelled"; return false; }
        }
        report = sim.finishFit();
        if (!report.finite) { error = std::string(phase) + ": fit not finite"; return false; }
        g.sewn.placedMesh.vertices = sim.solver().positions;
        // Band attachments made during the fit are re-created by the outfit fit (bindBandAtStart, framed).
        return true;
    }

    // Appends garment `g` (fitted positions) to `s` with a vertex offset; edges / sewing / settled carried over.
    static void appendGarment(SewnGarment& s, const SewnGarment& g) {
        const uint32_t base = static_cast<uint32_t>(s.flatMesh.vertices.size());
        size_t panelBase = 0;
        for (uint32_t p : s.vertexPanel) panelBase = std::max<size_t>(panelBase, p + 1);
        s.flatMesh.vertices.insert(s.flatMesh.vertices.end(), g.flatMesh.vertices.begin(), g.flatMesh.vertices.end());
        s.flatMesh.uvs.insert(s.flatMesh.uvs.end(), g.flatMesh.uvs.begin(), g.flatMesh.uvs.end());
        s.placedMesh.vertices.insert(s.placedMesh.vertices.end(), g.placedMesh.vertices.begin(), g.placedMesh.vertices.end());
        s.placedMesh.uvs.insert(s.placedMesh.uvs.end(), g.placedMesh.uvs.begin(), g.placedMesh.uvs.end());
        s.placedMesh.normals.resize(base, Vec3(0.0f));
        s.placedMesh.normals.insert(s.placedMesh.normals.end(), g.placedMesh.vertices.size(), Vec3(0.0f));
        for (uint32_t p : g.vertexPanel) s.vertexPanel.push_back(static_cast<uint32_t>(panelBase + p));
        for (uint32_t i : g.flatMesh.indices) { s.flatMesh.indices.push_back(base + i); s.placedMesh.indices.push_back(base + i); }
        const uint32_t seamBase = static_cast<uint32_t>(s.seamsBuilt);
        for (const SewingPair& sp : g.sewing) s.sewing.push_back({base + sp.a, base + sp.b, seamBase + sp.seam});
        s.seamsBuilt += g.seamsBuilt;
        for (const auto& [key, verts] : g.edgeVertices) {
            std::vector<uint32_t> v;
            for (uint32_t i : verts) v.push_back(base + i);
            s.edgeVertices[{panelBase + key.first, key.second}] = v;
        }
        for (const auto& [key, name] : g.edgeNames) s.edgeNames[{panelBase + key.first, key.second}] = name;
        s.settled.resize(base, 0);
        s.settled.insert(s.settled.end(), g.flatMesh.vertices.size(), 1);
    }

    // Closest triangle of the vertex range [lo, hi) to p (face region preferred) as a point attachment.
    // maxAbsX: only triangles whose centroid lies within |x| < maxAbsX (e.g. the bodice inside the shoulder joints,
    // excluding sleeves and armholes); infinite = any triangle of the range.
    static bool attachToCloth(const SewnGarment& s, size_t lo, size_t hi, uint32_t particle, float compliance, SewnGarment::ClothPointAttachment& out,
                              float maxAbsX = 1e30f) {
        const auto& P = s.placedMesh.vertices;
        const auto& I = s.flatMesh.indices;
        const Vec3 p = P[particle];
        float best = 1e9f;
        bool found = false;
        for (size_t t = 0; t + 2 < I.size(); t += 3) {
            const uint32_t a = I[t], b = I[t + 1], c = I[t + 2];
            if (a < lo || a >= hi) continue;
            if (std::abs(P[a].x + P[b].x + P[c].x) / 3.0f >= maxAbsX) continue;
            const clothcollision::TriPoint cp = clothcollision::closestOnTriangle(p, P[a], P[b], P[c]);
            // Tangential residual (0 for a face-region closest point) is what attaching would move the particle.
            Vec3 n = glm::cross(P[b] - P[a], P[c] - P[a]);
            const float nl = glm::length(n);
            if (nl < 1e-12f) continue;
            n /= nl;
            const float off = glm::dot(p - cp.q, n);
            const float tangential = glm::length((p - cp.q) - n * off);
            const float score = std::abs(off) + 10.0f * tangential;
            if (score >= best) continue;
            best = score;
            out = {particle, a, b, c, cp.bary, off, compliance};
            found = true;
        }
        return found;
    }

    static OutfitBuild buildLayered(const BodyLandmarks& L, const std::array<Vec3, kSmplJointCount>& poseJoints, DeformableBodyCollider& collider,
                                    const OutfitDefinition& def, const Progress& progress) {
        OutfitBuild out;
        // 1. blouse, fitted alone (its own fabric).
        AvatarGarment blouse = SareeBlouseGarments::build(L, poseJoints, def.blouse);
        FabricPresets::apply(FabricPresets::get(def.blouseFabric), blouse.sim);
        if (!fitAlone(blouse, collider, out.blouseFit, "blouse fit", progress, out.error)) return out;
        out.garment = blouse;
        out.blouseVertices = blouse.sewn.flatMesh.vertices.size();
        out.garment.sewn.settled.assign(out.blouseVertices, 1);
        out.garment.sewn.vertexLayer.assign(out.blouseVertices, 0);
        std::vector<ClothSimSettings::PhysicalMaterial> materials = {FabricPresets::physical(FabricPresets::get(def.blouseFabric))};
        out.garment.sewn.triangleMaterial.assign(out.garment.sewn.flatMesh.indices.size() / 3, 0);
        if (!def.includeSaree && def.accessory == TextileKind::None) return out;
        FitSettings& fs = out.garment.fit;
        fs = FitSettings{};
        fs.bindBandAtStart = true;
        fs.framedBandAttachment = true;
        fs.seamClosingSteps = 1;
        fs.gravityRampSteps = 60;
        fs.maxSteps = 300;
        ClothSimSettings& sim = out.garment.sim;
        sim.collision = ClothCollisionConfig{};
        if (def.includeSaree && !addSaree(L, collider, def, progress, out, materials)) return out;
        if (def.accessory != TextileKind::None && !addAccessory(poseJoints, collider, def, out, materials)) return out;
        // Simulation settings: saree (or accessory) fabric for the global parameters, per-triangle materials,
        // collision matrix (self-collision configuration measured on the Nivi settle, GENERALIZED_DRAPING_VALIDATION.md:
        // vertex-triangle contacts solved inside the constraint iterations keep the stretch lowest; edge-edge
        // proximity and the crossing response add contacts between resting layers that the post-iteration projection
        // leaves stretched).
        FabricPresets::apply(FabricPresets::get(def.includeSaree ? def.fabric : DrapedTextileDefinition::of(def.accessory).preset), sim);
        sim.materials = materials;
        sim.particleRadius = kParticleRadius;   // particle spacing 5.6 mm < textile layer spacing (triangle collision holds the layers)
        // 12 constraint iterations per substep for outfits with a saree (the global default stays 6). Measured on the
        // full Accurate matrix (CONTACT_SOLVER_CONVERGENCE.md, PHASE_FINAL_VALIDATION.md): the saree stretch failures
        // are iteration-limited (fabric hanging from the tuck under inertial load); 6 -> 12 iterations: cases within
        // every limit 4/16 -> 8/16, saree-stretch exceedances 9 -> 4, tuck and blouse-gap exceedances 3 -> 0; cost
        // +25-33% step time.
        if (def.includeSaree) sim.iterations = kSareeIterations;
        sim.layerSplit = 0;
        sim.collision.selfThickness = 0.003f;
        sim.collision.restExclusion = 0.02f;
        sim.collision.queryRadius = 0.016f;
        sim.collision.selfInIterations = true;
        sim.collision.detectMargin = 0.0f;
        sim.collision.edgeEdge = false;
        sim.collision.crossingResponse = false;
        sim.bodyFrictionSubstepReference = false;  // stays off (one simulation: blouse, petticoat, saree, accessory): Nivi 4 and Kandyan 1 new failures (GARMENT_BODY_FRICTION_ROLLOUT.md)
        out.clothAttachments = out.garment.sewn.clothAttachments.size();
        if (progress) progress("ready", 1.0f);
        return out;
    }

    static bool addAccessory(const std::array<Vec3, kSmplJointCount>& J, DeformableBodyCollider& collider, const OutfitDefinition& def,
                             OutfitBuild& out, std::vector<ClothSimSettings::PhysicalMaterial>& materials) {
        const DrapedTextileDefinition td = DrapedTextileDefinition::of(def.accessory);
        out.accessory = DrapedTextileInitializer::initialize(td, J, collider);
        if (!out.accessory.ok()) { out.error = out.accessory.error; return false; }
        SewnGarment& s = out.garment.sewn;
        const size_t base = s.flatMesh.vertices.size();
        const GarmentMesh& f = out.accessory.panel.flat;
        size_t panelIndex = 0;
        for (uint32_t p : s.vertexPanel) panelIndex = std::max<size_t>(panelIndex, p + 1);
        for (size_t i = 0; i < f.vertices.size(); ++i) {
            s.flatMesh.vertices.push_back(f.vertices[i]);
            s.flatMesh.uvs.push_back(f.uvs[i]);
            s.placedMesh.vertices.push_back(out.accessory.placed[i]);
            s.placedMesh.uvs.push_back(f.uvs[i]);
            s.vertexPanel.push_back(static_cast<uint32_t>(panelIndex));
        }
        s.settled.resize(s.flatMesh.vertices.size(), 0);
        s.placedMesh.normals.resize(base, Vec3(0.0f));
        for (const Vec3& n : out.accessory.marchDirection) s.placedMesh.normals.push_back(n);
        for (uint32_t i : f.indices) { s.flatMesh.indices.push_back(static_cast<uint32_t>(base + i)); s.placedMesh.indices.push_back(static_cast<uint32_t>(base + i)); }
        out.accessoryVertices = f.vertices.size();
        s.vertexLayer.resize(s.flatMesh.vertices.size(), 3);
        const uint8_t mat = static_cast<uint8_t>(materials.size());
        materials.push_back(FabricPresets::physical(FabricPresets::get(td.preset)));
        s.triangleMaterial.resize(s.flatMesh.indices.size() / 3, mat);
        for (size_t a = 0; a < td.attachments.size(); ++a) {
            if (td.attachments[a].target == TextileAttachmentRegion::Target::Body) {
                // Framed body attachment, bound at the start of the settle (FitSettings::bandEdges).
                std::vector<uint32_t> verts;
                for (uint32_t v : out.accessory.attachmentVertices[a]) verts.push_back(static_cast<uint32_t>(base + v));
                const std::string name = "Accessory " + td.attachments[a].name;
                s.edgeVertices[{panelIndex, kAccessoryPin + a}] = verts;
                s.edgeNames[{panelIndex, kAccessoryPin + a}] = name;
                out.garment.fit.bandEdges.push_back(name);
                continue;
            }
            for (uint32_t v : out.accessory.attachmentVertices[a]) {
                SewnGarment::ClothPointAttachment att;
                if (attachToCloth(s, 0, out.blouseVertices, static_cast<uint32_t>(base + v), 0.0f, att)) s.clothAttachments.push_back(att);
            }
        }
        out.garment.sim.collision.layerPairs.push_back({0, 3, 0.006f});
        if (out.sareeVertices) out.garment.sim.collision.layerPairs.push_back({2, 3, 0.006f});
        if (def.sareeSelfCollision) out.garment.sim.collision.selfLayers.push_back(3);
        return true;
    }

    static bool addSaree(const BodyLandmarks& L, DeformableBodyCollider& collider, const OutfitDefinition& def, const Progress& progress,
                         OutfitBuild& out, std::vector<ClothSimSettings::PhysicalMaterial>& materials) {
        // 2. saree drape.
        if (progress && !progress("saree drape", 0.0f)) { out.error = "cancelled"; return false; }
        // The tuck rows are dynamic (attached to the petticoat), so their layers must not be closer than the particle
        // self-collision spacing (2 x 2.8 mm): closer layers are pushed apart by it and pulled back by the attachment
        // every substep (measured: 60 m/s particles during the settle).
        SareeDrapeConfiguration dc = def.drape;
        dc.tuckLayerSpacing = std::max(dc.tuckLayerSpacing, 2.2f * kParticleRadius);
        dc.layerSpacing = std::max(dc.layerSpacing, 2.2f * kParticleRadius);
        out.drape = SareeDrapeInitializer::initialize(dc, L, collider);
        if (!out.drape.ok()) { out.error = out.drape.error; return false; }

        // 3. petticoat, fitted alone, under the saree.
        const bool petticoat = def.includePetticoat;
        if (petticoat) {
            AvatarGarment pc = PetticoatGarments::build(L, out.drape.tuckY, out.drape.hemY, def.petticoat, 0.03f);
            if (!fitAlone(pc, collider, out.petticoatFit, "petticoat fit", progress, out.error)) return false;
            appendGarment(out.garment.sewn, pc.sewn);
            out.petticoatVertices = pc.sewn.flatMesh.vertices.size();
            out.garment.sewn.vertexLayer.resize(out.blouseVertices + out.petticoatVertices, 1);
            materials.push_back(FabricPresets::physical(FabricPresets::get(def.petticoat.fabric)));
            out.garment.sewn.triangleMaterial.resize(out.garment.sewn.flatMesh.indices.size() / 3, 1);
        }
        if (progress && !progress("saree setup", 0.0f)) { out.error = "cancelled"; return false; }

        // 4. saree.
        const size_t base = out.sareeBase();
        appendSaree(out.garment.sewn, out.drape);
        out.sareeVertices = out.drape.panel.flat.vertices.size();
        out.garment.sewn.vertexLayer.resize(base + out.sareeVertices, 2);
        const uint8_t mBody = static_cast<uint8_t>(materials.size());
        materials.push_back(FabricPresets::physical(FabricPresets::get(def.fabric)));
        materials.push_back(FabricPresets::physical(FabricPresets::get(def.borderFabric)));
        materials.push_back(FabricPresets::physical(FabricPresets::get(def.palluFabric)));
        {
            const auto& I = out.garment.sewn.flatMesh.indices;
            const auto& UV = out.garment.sewn.flatMesh.uvs;
            const float W = def.drape.fabric.width, bw = def.design.borderWidth;
            const float palluStart = std::max(0.0f, def.drape.fabric.length - def.drape.fabric.palluLength);
            auto& tm = out.garment.sewn.triangleMaterial;
            tm.resize(I.size() / 3, mBody);
            for (size_t t = 0; t < I.size() / 3; ++t) {
                if (I[3 * t] < base) continue;
                const Vec2 c = (UV[I[3 * t]] + UV[I[3 * t + 1]] + UV[I[3 * t + 2]]) / 3.0f;
                const bool border = c.y < bw || c.y > W - bw;
                tm[t] = static_cast<uint8_t>(border ? mBody + 1 : (c.x > palluStart ? mBody + 2 : mBody));
            }
        }
        // 5. attachments: tuck -> petticoat (or body), pin -> blouse.
        FitSettings& fs = out.garment.fit;
        if (petticoat) fs.bandEdges.push_back("Waistband Top");
        if (petticoat && def.tuckAnchor == TuckAnchor::Petticoat && def.drape.tuck.anchorToPetticoat) {
            for (uint32_t v : out.drape.tuck) {
                SewnGarment::ClothPointAttachment a;
                if (attachToCloth(out.garment.sewn, out.blouseVertices, base, out.sareeVertex(v), def.tuckCompliance, a))
                    out.garment.sewn.clothAttachments.push_back(a);
            }
        } else {
            fs.bandEdges.push_back("Saree Tuck");
        }
        if (def.drape.pallu.pin && def.pinAnchor == TuckAnchor::Petticoat) {
            // Pinned to the blouse BODICE shoulder (triangles inside the shoulder joints, 2 cm margin): the nearest
            // triangles otherwise include the sleeve cap, which follows the arm (measured: pallu 0.37 m off the
            // shoulder in Nivi Spin). The pin then moves with the blouse instead of the skin, so the blouse cannot rise
            // past a kinematic pinned band (UNDER_BLOUSE_CLASSIFICATION_ANALYSIS.md).
            const float bodice = std::abs(L.leftShoulder.x) - 0.02f;
            for (uint32_t v : out.drape.pin) {
                SewnGarment::ClothPointAttachment a;
                if (attachToCloth(out.garment.sewn, 0, out.blouseVertices, out.sareeVertex(v), 0.0f, a, bodice)) out.garment.sewn.clothAttachments.push_back(a);
            }
        } else if (def.drape.pallu.pin) {
            fs.bandEdges.push_back("Saree Pallu Pin");
        }
        // 6. collision matrix entries of the saree (blouse -> saree, petticoat -> saree, saree self).
        ClothSimSettings& sim = out.garment.sim;
        sim.collision.layerPairs.push_back({0, 2, 0.008f});
        if (petticoat) sim.collision.layerPairs.push_back({1, 2, 0.010f});
        if (def.sareeSelfCollision) sim.collision.selfLayers.push_back(2);
        // Markers.
        for (size_t k = 0; k < out.drape.tuck.size(); k += 3) out.attachmentMarkers.addVertexDisc(out.sareeVertex(out.drape.tuck[k]), 0.006f, 0.003f, 2);
        for (size_t k = 0; k < out.drape.pin.size(); k += 4) out.attachmentMarkers.addVertexDisc(out.sareeVertex(out.drape.pin[k]), 0.008f, 0.004f, 2);
        return true;
    }

    static void appendSaree(SewnGarment& s, const SareeDrapeResult& d) {
        const uint32_t base = static_cast<uint32_t>(s.flatMesh.vertices.size());
        size_t panelIndex = 0;
        for (uint32_t p : s.vertexPanel) panelIndex = std::max<size_t>(panelIndex, p + 1);
        const GarmentMesh& f = d.panel.flat;
        for (size_t i = 0; i < f.vertices.size(); ++i) {
            s.flatMesh.vertices.push_back(f.vertices[i]);
            s.flatMesh.uvs.push_back(f.uvs[i]);
            s.placedMesh.vertices.push_back(d.placed[i]);
            s.placedMesh.uvs.push_back(f.uvs[i]);
            s.vertexPanel.push_back(static_cast<uint32_t>(panelIndex));
            s.settled.push_back(0);
        }
        // Normals: the setup marches along placedMesh.normals; blouse entries are unused (settled).
        s.placedMesh.normals.resize(base, Vec3(0.0f));
        for (const Vec3& n : d.marchDirection) s.placedMesh.normals.push_back(n);
        for (uint32_t i : f.indices) { s.flatMesh.indices.push_back(base + i); s.placedMesh.indices.push_back(base + i); }
        auto setEdge = [&](uint64_t id, const char* name, const std::vector<uint32_t>& local) {
            std::vector<uint32_t> v;
            for (uint32_t i : local) v.push_back(base + i);
            s.edgeVertices[{panelIndex, id}] = v;
            s.edgeNames[{panelIndex, id}] = name;
        };
        const SareeFabricPanel& p = d.panel;
        std::vector<uint32_t> hem, top, inner, end;
        for (size_t c = 0; c < p.columns(); ++c) { hem.push_back(p.index(c, 0)); top.push_back(p.index(c, p.rows() - 1)); }
        for (size_t r = 0; r < p.rows(); ++r) { inner.push_back(p.index(0, r)); end.push_back(p.index(p.columns() - 1, r)); }
        setEdge(kSareeHem, "Saree Hem", hem);
        setEdge(kSareeTop, "Saree Top", top);
        setEdge(kSareeInnerEnd, "Saree Inner End", inner);
        setEdge(kSareePalluEnd, "Saree Pallu End", end);
        setEdge(kSareeTuck, "Saree Tuck", d.tuck);
        setEdge(kSareePin, "Saree Pallu Pin", d.pin);
    }

    // ---- serialisation (design configuration only) ----
    static nlohmann::json toJson(const OutfitDefinition& d) {
        using nlohmann::json;
        auto v3 = [](const Vec3& v) { return json::array({v.x, v.y, v.z}); };
        const SareeBlouseConfig& b = d.blouse;
        const SareeDrapeConfiguration& r = d.drape;
        const SareeDesign& g = d.design;
        json j;
        j["format"] = "clo3d.saree_outfit";
        j["version"] = 2;
        j["name"] = d.name;
        j["fabric_preset"] = static_cast<int>(d.fabric);
        j["include_saree"] = d.includeSaree;
        j["blouse"] = {{"style", static_cast<int>(b.style)}, {"closure", static_cast<int>(b.closure)}, {"front_neck", static_cast<int>(b.frontNeck)},
                       {"back_neck", static_cast<int>(b.backNeck)}, {"fit", static_cast<int>(b.fit)}, {"chest_ease", b.chestEase},
                       {"waist_ease", b.waistEase}, {"shoulder_width_delta", b.shoulderWidthDelta}, {"length_below_waist", b.lengthBelowWaist},
                       {"sleeve_length", b.sleeveLength}, {"sleeve_ease", b.sleeveEase}, {"front_neck_depth", b.frontNeckDepth},
                       {"back_neck_depth", b.backNeckDepth}, {"hooks", b.hooks}};
        j["saree"] = {{"style", static_cast<int>(r.style)}, {"length", r.fabric.length}, {"width", r.fabric.width},
                      {"pallu_length", r.fabric.palluLength}, {"spacing", r.fabric.spacing},
                      {"pleats", {{"count", r.pleats.count}, {"width", r.pleats.width}, {"fan_spread", r.pleats.fanSpread},
                                  {"direction", r.pleats.direction}, {"offset_x", r.pleats.offsetX}}},
                      {"tuck", {{"height_offset", r.tuck.heightOffset}, {"rows", r.tuck.rows}, {"tuck_outer_wrap", r.tuck.tuckOuterWrap}}},
                      {"pallu", {{"shoulder", r.pallu.shoulder}, {"folds", r.pallu.folds}, {"pin", r.pallu.pin}, {"hang_front", r.pallu.hangFront}}},
                      {"clearance", r.clearance}, {"layer_spacing", r.layerSpacing}, {"tuck_layer_spacing", r.tuckLayerSpacing},
                      {"pallu_clearance", r.palluClearance}, {"frill_depth", r.frillDepth}, {"gather", r.gather}, {"hem_clearance", r.hemClearance}};
        j["design"] = {{"family", static_cast<int>(g.family)}, {"body_color", v3(g.bodyColor)}, {"secondary_color", v3(g.secondaryColor)},
                       {"border_color", v3(g.borderColor)}, {"pallu_color", v3(g.palluColor)}, {"zari_color", v3(g.zariColor)},
                       {"border_width", g.borderWidth}, {"inner_border_width", g.innerBorderWidth}, {"inner_border_gap", g.innerBorderGap},
                       {"pallu_end_border", g.palluEndBorder}, {"motif_scale", g.motifScale}, {"motif_spacing", g.motifSpacing},
                       {"zari", g.zari}, {"pallu_design", static_cast<int>(g.pallu)}, {"symmetry", static_cast<int>(g.symmetry)}, {"seed", g.seed}};
        j["saree"]["pleats"]["type"] = static_cast<int>(r.pleats.type);
        j["saree"]["pleats"]["depth_ratio"] = r.pleats.depthRatio;
        j["saree"]["tuck"]["hold_fold_rows"] = r.tuck.holdFoldRows;
        j["saree"]["tuck"]["anchor_to_petticoat"] = r.tuck.anchorToPetticoat;
        j["saree"]["pallu_over_wrap"] = r.palluOverWrap;
        const PetticoatConfig& pc = d.petticoat;
        j["layered"] = {{"engine", static_cast<int>(d.engine)}, {"include_petticoat", d.includePetticoat}, {"accessory", static_cast<int>(d.accessory)},
                        {"tuck_anchor", static_cast<int>(d.tuckAnchor)}, {"pin_anchor", static_cast<int>(d.pinAnchor)}, {"self_collision", d.sareeSelfCollision}, {"tuck_compliance", d.tuckCompliance},
                        {"petticoat", {{"clearance", pc.clearance}, {"ease", pc.ease}, {"band_height", pc.bandHeight}, {"band_above_tuck", pc.bandAboveTuck},
                                       {"hem_above_saree_hem", pc.hemAboveSareeHem}, {"fabric", static_cast<int>(pc.fabric)}}},
                        {"materials", {{"blouse", static_cast<int>(d.blouseFabric)}, {"border", static_cast<int>(d.borderFabric)},
                                       {"pallu", static_cast<int>(d.palluFabric)}}}};
        return j;
    }

    static bool fromJson(const nlohmann::json& j, OutfitDefinition& d, std::string& error) {
        try {
            if (j.value("format", std::string()) != "clo3d.saree_outfit") { error = "not a clo3d saree outfit file"; return false; }
            auto v3 = [](const nlohmann::json& a) { return Vec3(a.at(0).get<float>(), a.at(1).get<float>(), a.at(2).get<float>()); };
            OutfitDefinition o;
            o.name = j.value("name", o.name);
            o.fabric = static_cast<FabricPresetId>(j.at("fabric_preset").get<int>());
            o.includeSaree = j.value("include_saree", true);
            const auto& b = j.at("blouse");
            o.blouse.style = static_cast<SareeBlouseStyle>(b.at("style").get<int>());
            o.blouse.closure = static_cast<BlouseClosure>(b.at("closure").get<int>());
            o.blouse.frontNeck = static_cast<FrontNeckline>(b.at("front_neck").get<int>());
            o.blouse.backNeck = static_cast<BackNeckline>(b.at("back_neck").get<int>());
            o.blouse.fit = static_cast<BlouseFit>(b.at("fit").get<int>());
            o.blouse.chestEase = b.at("chest_ease"); o.blouse.waistEase = b.at("waist_ease");
            o.blouse.shoulderWidthDelta = b.at("shoulder_width_delta"); o.blouse.lengthBelowWaist = b.at("length_below_waist");
            o.blouse.sleeveLength = b.at("sleeve_length"); o.blouse.sleeveEase = b.at("sleeve_ease");
            o.blouse.frontNeckDepth = b.at("front_neck_depth"); o.blouse.backNeckDepth = b.at("back_neck_depth"); o.blouse.hooks = b.at("hooks");
            const auto& s = j.at("saree");
            SareeDrapeConfiguration& r = o.drape;
            r.style = static_cast<SareeDrapeStyle>(s.at("style").get<int>());
            r.fabric.length = s.at("length"); r.fabric.width = s.at("width"); r.fabric.palluLength = s.at("pallu_length"); r.fabric.spacing = s.at("spacing");
            r.pleats.count = s.at("pleats").at("count"); r.pleats.width = s.at("pleats").at("width");
            r.pleats.fanSpread = s.at("pleats").at("fan_spread"); r.pleats.direction = s.at("pleats").at("direction"); r.pleats.offsetX = s.at("pleats").at("offset_x");
            r.tuck.heightOffset = s.at("tuck").at("height_offset"); r.tuck.rows = s.at("tuck").at("rows"); r.tuck.tuckOuterWrap = s.at("tuck").at("tuck_outer_wrap");
            r.pallu.shoulder = s.at("pallu").at("shoulder"); r.pallu.folds = s.at("pallu").at("folds"); r.pallu.pin = s.at("pallu").at("pin");
            r.pallu.hangFront = s.at("pallu").at("hang_front");
            r.clearance = s.at("clearance"); r.layerSpacing = s.at("layer_spacing"); r.tuckLayerSpacing = s.at("tuck_layer_spacing");
            r.palluClearance = s.at("pallu_clearance"); r.frillDepth = s.at("frill_depth"); r.gather = s.at("gather"); r.hemClearance = s.at("hem_clearance");
            const auto& g = j.at("design");
            SareeDesign& e = o.design;
            e.family = static_cast<SareePatternFamily>(g.at("family").get<int>());
            e.bodyColor = v3(g.at("body_color")); e.secondaryColor = v3(g.at("secondary_color")); e.borderColor = v3(g.at("border_color"));
            e.palluColor = v3(g.at("pallu_color")); e.zariColor = v3(g.at("zari_color"));
            e.borderWidth = g.at("border_width"); e.innerBorderWidth = g.at("inner_border_width"); e.innerBorderGap = g.at("inner_border_gap");
            e.palluEndBorder = g.at("pallu_end_border"); e.motifScale = g.at("motif_scale"); e.motifSpacing = g.at("motif_spacing");
            e.zari = g.at("zari"); e.pallu = static_cast<SareePalluDesign>(g.at("pallu_design").get<int>());
            e.symmetry = static_cast<MotifSymmetry>(g.at("symmetry").get<int>()); e.seed = g.at("seed");
            const int version = j.value("version", 1);
            if (version < 2 || !j.contains("layered")) {
                // Format version 1: the original single-material outfit (reproduces earlier results).
                o.engine = OutfitEngine::Legacy;
                o.includePetticoat = false;
                r.tuck.holdFoldRows = false;
                r.palluOverWrap = 0.0f;
                o.blouseFabric = o.borderFabric = o.palluFabric = o.fabric;
            } else {
                const auto& ly = j.at("layered");
                r.pleats.type = static_cast<drape::PleatType>(s.at("pleats").value("type", 0));
                r.pleats.depthRatio = s.at("pleats").value("depth_ratio", 1.0f);
                r.tuck.holdFoldRows = s.at("tuck").value("hold_fold_rows", true);
                r.tuck.anchorToPetticoat = s.at("tuck").value("anchor_to_petticoat", r.style != SareeDrapeStyle::Kandyan);
                r.palluOverWrap = s.value("pallu_over_wrap", r.palluOverWrap);
                o.engine = static_cast<OutfitEngine>(ly.at("engine").get<int>());
                o.includePetticoat = ly.at("include_petticoat");
                o.accessory = static_cast<TextileKind>(ly.value("accessory", 0));
                o.tuckAnchor = static_cast<TuckAnchor>(ly.at("tuck_anchor").get<int>());
                o.pinAnchor = static_cast<TuckAnchor>(ly.value("pin_anchor", 1));
                o.sareeSelfCollision = ly.at("self_collision");
                o.tuckCompliance = ly.at("tuck_compliance");
                const auto& pc = ly.at("petticoat");
                o.petticoat.clearance = pc.at("clearance"); o.petticoat.ease = pc.at("ease"); o.petticoat.bandHeight = pc.at("band_height");
                o.petticoat.bandAboveTuck = pc.at("band_above_tuck"); o.petticoat.hemAboveSareeHem = pc.at("hem_above_saree_hem");
                o.petticoat.fabric = static_cast<FabricPresetId>(pc.at("fabric").get<int>());
                const auto& m = ly.at("materials");
                o.blouseFabric = static_cast<FabricPresetId>(m.at("blouse").get<int>());
                o.borderFabric = static_cast<FabricPresetId>(m.at("border").get<int>());
                o.palluFabric = static_cast<FabricPresetId>(m.at("pallu").get<int>());
            }
            d = o;
            syncDesign(d);
            return true;
        } catch (const std::exception& ex) {
            error = std::string("invalid outfit file: ") + ex.what();
            return false;
        }
    }
    // The design's fabric layout follows the saree definition.
    static void syncDesign(OutfitDefinition& d) {
        d.design.length = d.drape.fabric.length;
        d.design.width = d.drape.fabric.width;
        d.design.palluStart = std::max(0.0f, d.drape.fabric.length - d.drape.fabric.palluLength);
    }
    static bool save(const OutfitDefinition& d, const std::string& path, std::string& error) {
        std::ofstream f(path);
        if (!f) { error = "cannot write " + path; return false; }
        f << toJson(d).dump(2);
        return static_cast<bool>(f);
    }
    static bool load(const std::string& path, OutfitDefinition& d, std::string& error) {
        std::ifstream f(path);
        if (!f) { error = "cannot open " + path; return false; }
        try { return fromJson(nlohmann::json::parse(f), d, error); }
        catch (const std::exception& ex) { error = std::string("parse error: ") + ex.what(); return false; }
    }
};

} // namespace clo3d
