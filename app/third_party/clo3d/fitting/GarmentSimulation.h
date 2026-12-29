#pragma once
// Garment fitting and body-driven cloth simulation on the CPU XPBD solver.
//
// Fitting pipeline (sewn garments):
//   1. setupSewn(): XPBD constraints from the FLAT pattern mesh (rest lengths / flat bending from the pattern),
//      particle positions from the 3D arrangement; initial body penetration resolved by projecting arranged
//      vertices outside the collision proxy; one zero-rest-length sewing constraint per seam vertex pair.
//   2. fit(): gravity + collision + progressively closing seams (sewing rest distance ramps from the initial gap to
//      zero) with fitting damping, until the seams are closed and the cloth is at rest (or maxSteps). Optional
//      "band" edges (e.g. an elastic waistband) are drawn onto the body surface during fitting and then bound to it.
//   3. step(): animated simulation. The caller updates the DeformableBodyCollider with the new skinned body first;
//      inside every XPBD substep the proxy is interpolated between the previous and current pose, surface-bound
//      particles are moved with the body, and free particles are projected outside the body with friction.
// Legacy shell garments (setupPinned) bind their pinned particles to the body surface instead of sewing.
//
// Nothing here changes XPBD equations or solver defaults; damping applied by this class is explicit per-garment
// configuration (fitDamping during fitting, airDamping during simulation).
#include "../garment/SewnGarmentBuilder.h"
#include "../physics/XPBDClothSolver.h"
#include "../physics/ClothTriangleCollision.h"
#include "../physics/ClothCrossingGuard.h"
#include "../scene/DeformableBodyCollider.h"
#include "BodyClothTriangleContact.h"
#include <chrono>
#include <unordered_map>
#include <string>
#include <map>
#include <numeric>
#include <set>
#include <vector>

namespace clo3d {

struct ClothSimSettings {
    float density = 0.16f;          // kg/m^2 (light cotton jersey)
    float stretchStiffness = 1500.0f; // N/m
    float bendingStiffness = 4e-6f; // N*m
    float thickness = 0.008f;       // collision offset from the body surface, metres
    float friction = 0.3f;          // fraction of tangential slip removed per substep in contact
    float particleRadius = 0.006f;  // self-collision radius
    float airDamping = 0.01f;       // fraction of velocity removed per simulated frame
    int substeps = 4;
    int iterations = 6;
    bool analyticBending = true;    // closed-form bending gradient (same constraint as the solver default)
    bool floorCollision = true;     // ground plane y = floorY
    bool excludeSewnClusters = true; // treat every particle of a multi-panel seam junction as adjacent (self-collision)
    // Seams that bend like cloth (phase 18, opt-in; 0 = off: sewn points only, so that a seam is a free hinge). A pressed
    // seam is continuous cloth with its allowances behind it: each pair of triangles that meet at a seam gets the bending
    // constraint of an inner edge, with this multiple of the fabrics' bending stiffness, once the seams are closed.
    float seamBending = 0.0f;
    std::vector<float> seamBendingBySeam;   // outfits: one entry per seam (SewingPair::seam); empty = seamBending for every seam
    // Body friction as Coulomb friction with `friction` as the coefficient (phase 18, opt-in; false: `friction` is the
    // fraction of slip removed per substep, whatever the contact pressure). DeformableBodyCollider::ProjectionCache::coulomb.
    bool coulombFriction = false;
    // With coulombFriction: friction holds a point only up to its coefficient times the real normal force, against the real
    // pull of the cloth (phase 19, opt-in; DeformableBodyCollider::ProjectionCache::pull). contactPressure bounds the force of
    // a contact that is not the cloth's own tension, e.g. cloth between thigh and calf: an ESTIMATE.
    bool frictionAgainstTension = false;
    // Cloth squeezed between two parts of the body rests halfway (phase 19, opt-in; DeformableBodyCollider::ProjectionCache::halfway).
    bool squeezedHalfway = false;
    float contactPressure = 2000.0f;   // Pa
    std::vector<uint8_t> particleCoulomb;   // outfits: per particle, as particleFriction; empty = coulombFriction for all
    // Sewn points are one point of cloth for the body contact and its friction (phase 19, opt-in): each closed stitch (every
    // point sewn to one another) is brought to its common centre of mass before contact, pushed and held once, as a whole.
    // Pushed and held separately the two sides drift apart, and postCollisionSeamPasses, which pulls them together again
    // after the friction, puts a tension into the cloth that nothing balances (PHASE_19_IMPLEMENTATION_REPORT.md).
    bool weldSeamContact = false;
    std::vector<uint8_t> particleWeld;   // outfits: per particle; empty = weldSeamContact for all
    // A held waist that rides on the body (phase 19, opt-in; needs FitSettings::bandEvenTension). Off, every point of a band
    // stays on the skin where it was bound. On, the band can drop and tilt as one ring once the garment is fitted.
    struct BandRide {
        bool enabled = false;
        float grip = 5.0f;       // N per metre of band before it slides: an ESTIMATE (an easy waistband: 0.35 kPa on 3.5 cm of band, friction 0.4)
        float hoop = 30.0f;      // N at twice its length, the resistance of a band to being widened: an ESTIMATE (soft elastic, 0.3 N for each percent)
        float firmHoop = 200.0f; // the same for `firmEdges`: an ESTIMATE (doubled or faced cloth, 2 N for each percent)
        float friction = 0.4f;   // of the band on the skin, for the extra grip of a band that is stretched round the body: an ESTIMATE
        float maxDrop = 0.08f;   // m, how far down the places of the band are prepared
        float speed = 0.1f;      // m/s, how fast it slides when the pull is twice the grip (dry friction made smooth: a numerical choice)
        std::vector<uint8_t> particles;   // outfits: per particle; empty = every band rides
        std::vector<std::string> firmEdges;   // band edges of doubled or faced cloth: they do not draw in, so their ease is used up before they tighten
        std::vector<std::string> heldEdges;   // band edges that stay where they were fitted (the top edge of a strapless garment: boned or taped)
    } bandRide;
    int postCollisionSeamPasses = 0; // extra sewing re-solve + re-projection passes per substep (0 = off)
    // When true, the body re-projection after each post-collision seam pass applies body friction (against the substep
    // start positions, as the main projection does). Off by default: the original re-projection is frictionless, so the
    // tangential part of every seam/collision correction slides freely (tests/diagnostic_fit_jitter.cpp).
    bool seamReprojectFriction = false;
    // Per-particle values for multi-garment outfits (OutfitBuilder.h, phase 13). Both empty by default: the scalars
    // above apply to every particle and the arithmetic is exactly the single-garment path. When set (one entry per
    // particle): body friction of each particle (its garment's fabric), and the number of post-collision seam passes
    // each sewing pair takes part in (by its first particle; postCollisionSeamPasses is then the largest).
    std::vector<float> particleFriction;
    std::vector<uint8_t> particleSeamPasses;
    // Layered garments (saree over blouse): vertices [0, layerSplit) form the inner layer, the rest the outer layer.
    // Every substep, after body projection, outer particles closer than layerThickness to (or behind) an inner-layer
    // triangle within layerQueryRadius are pushed out along that triangle's outward normal. 0 = off (default).
    uint32_t layerSplit = 0;
    float layerThickness = 0.006f;
    float layerQueryRadius = 0.02f;
    float floorY = 0.0f;
    // Multi-layer outfits (all off by default): triangle-based layer and self-collision (ClothTriangleCollision.h)
    // over SewnGarment::vertexLayer; when enabled it replaces the face-only layerSplit test above.
    ClothCollisionConfig collision;
    // Cloth cannot pass through cloth (phase 20, opt-in; ClothCrossingGuard.h): after everything else in a substep, the motion of
    // close pairs is shortened where they would cross. Acts between the layers of `collision` and within its selfLayers, once the
    // garment is fitted: while it is sewn, pieces still have to pass each other.
    bool crossingGuard = false;
    // Stretch and shear per triangle along the threads (phase 20, opt-in; XPBDMembrane.h) instead of along the mesh edges. The
    // shear stiffness of an orthotropic material is then what the cloth has: the springs give a quarter of it. A material with
    // one stiffness and no shear value gets kUnstatedShear of it, what its springs give. Not with nonlinear tensile curves.
    bool triangleMembrane = false;
    static constexpr float kUnstatedShear = 0.25f;
    // Directional orthotropic knit properties (course / wale)
    bool orthotropic = false;
    float stretchWale = 1500.0f;    // N/m (longitudinal / wale / warp)
    float stretchCourse = 1500.0f;  // N/m (transverse / course / weft)
    float shearStiffness = 250.0f;  // N/m
    float bendingWale = 4e-6f;      // N*m (resisting wale bending)
    float bendingCourse = 4e-6f;    // N*m (resisting course bending)
    FabricTensileCurve waleCurve;   // Optional nonlinear wale tensile curve
    FabricTensileCurve courseCurve; // Optional nonlinear course tensile curve
    Vec2 defaultGrainDirUV = Vec2(0.0f, 1.0f);
    std::vector<Vec2> panelGrainDirUV; // Optional per-panel grain direction vectors
    // Per-triangle physical materials: SewnGarment::triangleMaterial indexes this list (empty = the single material
    // above for every triangle). Masses come from each triangle's density, edge stiffness from the tributary
    // triangles' stiffness x area, bending from the mean of the two hinge triangles.
    struct PhysicalMaterial {
        float density = 0.16f, stretchStiffness = 1500.0f, bendingStiffness = 4e-6f;
        float stretchWale = 1500.0f, stretchCourse = 1500.0f, shearStiffness = 250.0f;
        float bendingWale = 4e-6f, bendingCourse = 4e-6f;
        bool orthotropic = false;
        FabricTensileCurve waleCurve;
        FabricTensileCurve courseCurve;
    };
    std::vector<PhysicalMaterial> materials;
    // Long-range attachments (opt-in; empty = off): every free particle of these layers is tethered to the attached
    // particle of the same panel nearest in the flat pattern, with max length = that flat distance x (1 + tetherSlack).
    // Built when the fit binds the attachments (GarmentSimulation::beginFit). PHYSICS_RELIABILITY_FINAL_REPORT.md.
    std::vector<uint8_t> tetherLayers;
    float tetherSlack = 0.05f;
    // Arm-side rule for cloth hanging between the arms and the torso (DeformableBodyCollider::ArmSideRule; 0 = off, the
    // default: every other garment is unaffected). armSideTrunk flags the particles it applies to.
    int armSideMode = 0;
    float armSideMinFacing = 0.0f;
    float armSideMaxPush = 1.0f;
    std::vector<uint8_t> armSideTrunk;
    // Winding-number exterior hull on the body collider (DeformableBodyCollider::setExteriorHull; false = the label-based
    // overlap mask, the default for every garment that does not ask).
    bool bodyExteriorHull = false;
    bool bodyExteriorBehindTarget = true;   // diagnostic switch (DeformableBodyCollider::setBehindTarget)
    // Friction measured against the body's motion over each substep, including the first of a frame
    // (DeformableBodyCollider::setSubstepFrictionReference; false = legacy, the default).
    bool bodyFrictionSubstepReference = false;
    // Triangle-level body/cloth contacts (BodyClothTriangleContact.h; none by default). Each group: the body regions
    // (DeformableBodyCollider::setVertexRegions values, the SMPL segments) against the cloth triangles whose three
    // particles are flagged in `cloth`. Contacts are predictive: found once per substep, re-solved after every constraint
    // iteration, and fully solved at the end of the substep.
    struct BodyTriangleContactGroup {
        bool enabled = false;
        std::vector<int8_t> regions;
        std::vector<uint8_t> cloth;
        float thickness = 0.003f;   // clearance kept between body features and the cloth surface
        float maxStep = 0.0f;       // > 0: largest displacement of one particle per application
        float minBodyClearance = 0.0f;   // > 0: only body vertices with this clearance to the rest of the body (BodyClothTriangleContact)
        int passes = 4;             // full-solve passes at the end of a substep
        // maxStep in the kinematic-follower pass (kinematicFollowersInContacts); < 0: maxStep. Followers are re-placed from
        // their cloth frame every substep, so a per-application cap there only limits how deep a follower may stay in the
        // body (measured: the knot capped at 4 x 2 mm per substep left the neck 9.4 mm through it in Interactive Spin).
        float followerMaxStep = -1.0f;
    };
    std::vector<BodyTriangleContactGroup> bodyTriangleGroups;
    // Kinematic cloth followers (SewnGarment::clothAttachments, e.g. a tie knot on a frock) take part in body contact:
    // each substep, after the follower is placed from its cloth frame, it is projected out of the body and included in
    // the triangle-contact groups' final solve, as a body-pushed point (it is re-placed from the frame every substep, so
    // nothing accumulates). false: followers ignore the body (the default; SCHOOL_UNIFORM_TIE_REMAINING_FAILURES.md).
    bool kinematicFollowersInContacts = false;
};

struct FitSettings {
    int maxSteps = 420;
    int seamClosingSteps = 120;
    int gravityRampSteps = 60;
    float dt = 1.0f / 60.0f;
    float fitDamping = 0.15f;
    float convergedSeamGap = 0.004f;   // metres
    float convergedSpeed = 0.08f;      // m/s
    std::vector<std::string> bandEdges; // edge names drawn onto and bound to the body (elastic bands)
    float bandStrength = 0.3f;
    // Bind the band edges where they are placed before sewing starts instead of once the seams have closed. Used by
    // trousers: their arranged waistband is held at the waist while the legs and crotch are sewn up to it (a loose
    // waistband on the smooth body otherwise slides down onto the hips during sewing). Off by default.
    bool bindBandAtStart = false;
    // While the garment is fitted, the cloth of each trouser leg stays on its own side of the body's middle, as legs are put into
    // trousers one each (phase 19, opt-in). Per particle: 1 (x > 0), -1 (x < 0) or 0; it acts below legSideBelowY. Without it the
    // two legs can be drawn through each other between the thighs while the seams close, and self-collision keeps what it finds.
    std::vector<int8_t> legSide;
    float legSideBelowY = 0.0f;
    // Largest offset from the body at which a band vertex is bound (it is moved to the body if farther). 3 cm for
    // garment waistbands; the saree tuck binds stacked pleat layers that sit farther out.
    float bandMaxOffset = 0.03f;
    // Bind band vertices exactly where they are: the offset from the closest body point is kept as a vector in the
    // surface's local frame (no binding move; the default binds at the closest point plus a normal offset).
    bool framedBandAttachment = false;
    // Bind band vertices that are sewn to each other at one common point (each on its own nearest point otherwise, which
    // can leave a gap at the top of a seam). Off by default.
    bool bandSewnTogether = false;
    // A closed band slides round the body until its tension is even: before it is bound its points are spread along the
    // body's outline in proportion to the pattern, and a band longer than the body stands off evenly. Off: every point is
    // bound where it happens to lie (a band then is tight in front while its spare length stands out at the sides).
    bool bandEvenTension = false;
    // Phase 19, opt-in: straightening the garment on the body, as a person does after putting it on. Until `heldSteps`
    // before the last step body friction is this fraction of its value, so that friction does not lock in the pull of the
    // sewing; the rest of the fit has the full friction. 1 = off.
    float adjustFriction = 1.0f;
    int heldSteps = 120;
};

// Stretch statistics over distance constraints (max / 95th percentile / mean of positive strain) plus the largest
// compressive strain.
struct StrainStats { float max = 0.0f; float p95 = 0.0f; float mean = 0.0f; float maxCompression = 0.0f; };

struct FitReport {
    bool finite = true;
    bool converged = false;
    int steps = 0;
    size_t initialPenetrationsResolved = 0;
    size_t sewingPairs = 0;
    size_t attachments = 0;
    float maxSeamGap = 0.0f;
    float meanSeamGap = 0.0f;
    float maxSpeed = 0.0f;
    StrainStats strain;
    PenetrationStats penetration;
    double milliseconds = 0.0;
};

struct ClothFrameMetrics {
    bool finite = true;
    double stepMilliseconds = 0.0;
    ProjectionStats projection;     // accumulated over substeps
    PenetrationStats penetration;   // only when measured
    StrainStats strain;
    float maxSeamGap = 0.0f;
    float maxSpeed = 0.0f;
    float maxAttachmentError = 0.0f;
};

class GarmentSimulation {
public:
    GarmentSimulation() = default;
    // The solver's substep hook captures `this`; copying would leave the copy calling into the original.
    GarmentSimulation(const GarmentSimulation&) = delete;
    GarmentSimulation& operator=(const GarmentSimulation&) = delete;

    struct Attachment { uint32_t particle; uint32_t triangle; Vec3 barycentric; float offset; Vec3 local{0.0f}; bool framed = false; };

    // Copies a fitted garment's state (solver, attachments, garment) so several scenarios can start from one fit.
    // The copy simulates against `collider` and gets its own substep hook.
    void copyStateFrom(const GarmentSimulation& other, DeformableBodyCollider& collider) {
        reset();
        solver_ = other.solver_;
        collider_ = &collider;
        settings_ = other.settings_;
        garment_ = other.garment_;
        renderMesh_ = other.renderMesh_;
        layerTris_.clear();
        collision_ = other.collision_;
        guard_ = other.guard_;
        guardStats_ = {};
        clothFollow_ = other.clothFollow_;
        collisionStats_ = {};
        attachments_ = other.attachments_;
        ride_ = other.ride_;
        seamInitialGap_ = other.seamInitialGap_;
        seamHinges_ = other.seamHinges_;
        bastingBegin_ = other.bastingBegin_;   // CharacterCreator: a copied state can still cut its tacking thread
        initialPenetrationsResolved_ = other.initialPenetrationsResolved_;
        clusterPairsAdded_ = other.clusterPairsAdded_;
        sewn_ = other.sewn_;
        installHook();
    }

    bool setupSewn(const SewnGarment& garment, DeformableBodyCollider& collider, const ClothSimSettings& settings) {
        reset();
        if (garment.flatMesh.vertices.empty() || garment.placedMesh.vertices.size() != garment.flatMesh.vertices.size()) return false;
        collider_ = &collider;
        settings_ = settings;
        garment_ = garment;
        layerTris_.clear();
        if (settings.orthotropic) {
            XPBDClothSolver::OrthotropicMaterialInput mat;
            mat.density_kg_m2 = settings.density;
            mat.stretch_warp_N_m = settings.stretchWale;
            mat.stretch_weft_N_m = settings.stretchCourse;
            mat.shear_stiffness_N_m = (settings.shearStiffness > 0.0f) ? settings.shearStiffness :
                0.5f * (settings.stretchWale + settings.stretchCourse);
            mat.bending_warp_Nm = settings.bendingWale;
            mat.bending_weft_Nm = settings.bendingCourse;
            mat.warpCurve = settings.waleCurve;
            mat.weftCurve = settings.courseCurve;
            solver_.initFromOrthotropicPhysicalProperties(garment.flatMesh, mat, settings.defaultGrainDirUV);
        } else {
            solver_.initFromPhysicalProperties(garment.flatMesh, settings.density, settings.stretchStiffness, settings.bendingStiffness);
        }
        applyPanelGrains(garment);
        applyTriangleMaterials(garment);
        if (settings.triangleMembrane) buildMembranes(garment);
        configureSolver();
        solver_.positions = garment.placedMesh.vertices;
        solver_.prevPositions = solver_.positions;
        // Particles attached to another cloth layer keep their placed position: the attachment defines it, and the
        // march below would move them before the attachment records its offset (measured: 1 of 172 Nivi tuck vertices
        // moved 10 mm; test_layered_outfit). No-op for garments without cloth attachments.
        if (!garment.clothAttachments.empty()) {
            garment_.settled.resize(garment_.placedMesh.vertices.size(), 0);
            for (const auto& a : garment.clothAttachments) garment_.settled[a.particle] = 1;
        }
        initialPenetrationsResolved_ = resolveInitialPenetration(&garment.placedMesh.normals);
        for (const auto& pair : garment.sewing) solver_.addSewingConstraint(pair.a, pair.b);
        for (const auto& e : garment.gathered) {   // drawn up along the stitch line: a shorter rest length there, the same cloth below it
            const auto it = std::find_if(solver_.distanceConstraints.begin(), solver_.distanceConstraints.end(),
                                         [&](const auto& c) { return (c.p1 == e.a && c.p2 == e.b) || (c.p1 == e.b && c.p2 == e.a); });
            if (it == solver_.distanceConstraints.end() || !(e.length > 1e-5f)) continue;
            const float ratio = e.length / it->restLength;
            it->compliance *= ratio * ratio;
            it->restLength = e.length;
        }
        if (settings.seamBending > 0.0f || !settings.seamBendingBySeam.empty()) addSeamBending(garment);
        if (settings.excludeSewnClusters) excludeSewnClustersFromSelfCollision(garment);
        clothFollow_.clear();
        for (const auto& a : garment.clothAttachments) {
            if (a.kinematic) {
                SewnGarment::ClothPointAttachment k = a;
                Vec3 T, B, N;
                clothFrame(k, T, B, N);
                const Vec3 d = solver_.positions[a.particle] - (a.bary.x * solver_.positions[a.a] + a.bary.y * solver_.positions[a.b] + a.bary.z * solver_.positions[a.c]);
                k.local = Vec3(glm::dot(d, T), glm::dot(d, B), glm::dot(d, N));
                solver_.invMass[a.particle] = 0.0f;
                clothFollow_.push_back(k);
            } else {
                solver_.attachmentConstraints.push_back({a.particle, a.a, a.b, a.c, a.bary, a.offset, a.compliance, 0.0f});
            }
            for (uint32_t t : {a.a, a.b, a.c}) solver_.structurallyAdjacent.insert(XPBDClothSolver::pairKey(a.particle, t));
        }
        if (settings.collision.enabled()) {
            std::vector<uint8_t> layer = garment.vertexLayer;
            layer.resize(solver_.positions.size(), 0);
            std::vector<Vec3> outward(solver_.positions.size(), Vec3(0, 0, 1));
            for (size_t i = 0; i < outward.size(); ++i) { const BodyContact c = collider.closest(solver_.positions[i]); if (c.found) outward[i] = c.normal; }
            collision_.setup(garment.flatMesh.indices, garment.flatMesh.vertices, garment.vertexPanel, layer, solver_.positions, outward, settings.collision);
            std::vector<uint8_t> exempt(solver_.positions.size(), 0);
            for (const auto& c : garment.clothAttachments) exempt[c.particle] = 1;
            collision_.setLayerExempt(exempt);
            if (settings.collision.weldSeams) {
                std::vector<uint32_t> root(solver_.positions.size());
                for (uint32_t i = 0; i < root.size(); ++i) root[i] = i;
                auto find = [&](uint32_t x) { while (root[x] != x) x = root[x] = root[root[x]]; return x; };
                for (const auto& p : garment.sewing) root[find(p.a)] = find(p.b);
                for (uint32_t i = 0; i < root.size(); ++i) root[i] = find(i);
                collision_.setWeld(std::move(root));
            }
            collisionExemptAtSetup_ = collision_.exemptCurrentContacts(solver_.positions);
        }
        setCrossingGuard(settings.crossingGuard);
        seamInitialGap_.clear();
        for (const auto& c : solver_.sewingConstraints) seamInitialGap_.push_back(c.restDistance);
        renderMesh_ = garment.placedMesh;
        sewn_ = true;
        installHook();
        return true;
    }

    // Shell garment: particles above pinAboveY are bound to the body surface at their current offset.
    bool setupPinned(const GarmentMesh& shell, DeformableBodyCollider& collider, const ClothSimSettings& settings, float pinAboveY) {
        reset();
        if (shell.vertices.empty()) return false;
        collider_ = &collider;
        settings_ = settings;
        solver_.initFromMesh(shell);
        configureSolver();
        solver_.pinVerticesAbove(pinAboveY);
        for (uint32_t i = 0; i < solver_.positions.size(); ++i) {
            if (solver_.invMass[i] > 0.0f) continue;
            const BodyContact c = collider.closest(solver_.positions[i]);
            if (c.found) attachments_.push_back({i, c.triangle, c.barycentric, c.signedDistance});
        }
        initialPenetrationsResolved_ = resolveInitialPenetration();
        renderMesh_ = shell;
        installHook();
        return true;
    }

    FitReport fit(const FitSettings& fs) {
        beginFit(fs);
        while (advanceFit(fs.maxSteps)) {}
        return finishFit();
    }

    // The same body in another object (moved or copied after the simulation was set up). Nothing else changes: everything here
    // reaches the body through this pointer.
    void rebindCollider(DeformableBodyCollider& collider) { collider_ = &collider; }

    // Incremental fitting for interactive use: beginFit(), then advanceFit(n) each frame until it returns false,
    // then finishFit() for the report.
    void beginFit(const FitSettings& fs) {
        fitSettings_ = fs;
        fitReport_ = FitReport{};
        fitBand_.clear();
        if (!collider_) return;
        if (sewn_) for (const auto& name : fs.bandEdges) { auto v = garment_.verticesOfEdgeNamed(name); fitBand_.insert(fitBand_.end(), v.begin(), v.end()); }
        collider_->snapToCurrent();
        bandMaxOffset_ = fs.bandMaxOffset;
        framedBand_ = fs.framedBandAttachment;
        bandSewnTogether_ = fs.bandSewnTogether;
        bandEven_ = fs.bandEvenTension;
        if (fs.bindBandAtStart) { bindBand(fitBand_); fitBand_.clear(); }
        buildTethers();
        fitGravity_ = solver_.gravity;
        addBasting();
        hang(true);
        fitStep_ = 0;
        fitMilliseconds_ = 0.0;
        fitting_ = true;
    }

    bool fitActive() const { return fitting_; }
    float fitProgress() const { return fitSettings_.maxSteps > 0 ? static_cast<float>(fitStep_) / fitSettings_.maxSteps : 1.0f; }
    int fitStepsDone() const { return fitStep_; }

    // Runs up to maxSteps fitting steps; returns true while fitting should continue.
    bool advanceFit(int maxSteps) {
        if (!fitting_) return false;
        const FitSettings& fs = fitSettings_;
        FitReport& r = fitReport_;
        const auto start = std::chrono::steady_clock::now();
        bool more = true;
        for (int n = 0; n < maxSteps && more; ++n) {
            const int step = fitStep_;
            if (step >= fs.maxSteps) { more = false; break; }
            const float progress = fs.seamClosingSteps > 0 ? std::min(1.0f, static_cast<float>(step + 1) / fs.seamClosingSteps) : 1.0f;
            // Sew without gravity (open panels would slide off the body), then ramp gravity in once closed.
            const float gravityRamp = fs.gravityRampSteps > 0
                ? std::clamp(static_cast<float>(step + 1 - fs.seamClosingSteps) / fs.gravityRampSteps, 0.0f, 1.0f) : 1.0f;
            solver_.gravity = fitGravity_ * gravityRamp;
            for (size_t k = 0; k < solver_.sewingConstraints.size(); ++k)
                solver_.sewingConstraints[k].restDistance = seamInitialGap_[k] * (1.0f - progress);
            for (size_t k = bastingBegin_; k < solver_.sewingConstraints.size(); ++k)
                solver_.sewingConstraints[k].restDistance = std::max(solver_.sewingConstraints[k].restDistance, garment_.bastingGap);
            bandTargets_ = fitBand_;
            bandPull_ = fs.bandStrength * progress;
            lastDt_ = fs.dt;
            solver_.step(fs.dt);
            for (auto& v : solver_.velocities) v *= (1.0f - fs.fitDamping);
            fitStep_ = step + 1;
            r.steps = fitStep_;
            if (!allFinite()) { r.finite = false; more = false; break; }
            // Seams closed, gravity still off: bind band edges (elastic waistbands) to the body where they lie, so
            // the garment cannot slide down when gravity is applied.
            if (fitStep_ == std::max(fs.seamClosingSteps, 1)) enableSeamBending();
            if (fitStep_ == std::max(fs.seamClosingSteps, 1)) { bindBand(fitBand_); bandTargets_.clear(); fitBand_.clear(); }
            if (fitStep_ == fs.seamClosingSteps + fs.gravityRampSteps) { cutBasting(); hang(false); }
            if (progress >= 1.0f && fitStep_ >= fs.seamClosingSteps + fs.gravityRampSteps) {
                for (auto& v : solver_.velocities) v *= 0.96f;
            }
            std::vector<float> spds;
            spds.reserve(solver_.velocities.size());
            float speed = 0.0f;
            for (auto& v : solver_.velocities) {
                const float s = glm::length(v);
                spds.push_back(s);
                speed = std::max(speed, s);
            }
            float p98Speed = speed;
            if (!spds.empty()) {
                const size_t k98 = size_t(0.98 * double(spds.size() - 1));
                std::nth_element(spds.begin(), spds.begin() + ptrdiff_t(k98), spds.end());
                p98Speed = spds[k98];
            }
            r.maxSpeed = speed;
            // a front that was just cut free needs time to hang before the fit may count as settled
            const int hangSteps = garment_.basting.empty() ? 0 : 90;
            if (progress >= 1.0f && fitStep_ >= fs.seamClosingSteps + fs.gravityRampSteps + hangSteps &&
                maxSeamGap() < fs.convergedSeamGap && p98Speed < fs.convergedSpeed) {
                r.converged = true;
                more = false;
            }
            if (fitStep_ >= fs.maxSteps) more = false;
        }
        fitMilliseconds_ += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        syncRenderMesh();
        return more;
    }

    FitReport finishFit() {
        FitReport r = fitReport_;
        if (!collider_) return r;
        fitting_ = false;
        cutBasting();   // only if fitting stopped early
        hang(false);
        solver_.gravity = fitGravity_;
        bandTargets_.clear();
        enableSeamBending();
        bindBand(fitBand_);   // only if fitting stopped before the seams closed
        fitBand_.clear();
        for (auto& v : solver_.velocities) v = Vec3(0.0f);
        r.milliseconds = fitMilliseconds_;
        r.initialPenetrationsResolved = initialPenetrationsResolved_;
        r.sewingPairs = solver_.sewingConstraints.size();
        r.attachments = attachments_.size();
        seamGapStats(r.maxSeamGap, r.meanSeamGap);
        r.strain = strain();
        r.penetration = collider_->measure(solver_.positions, 0.0f, &solver_.invMass);
        r.finite = r.finite && allFinite();
        syncRenderMesh();
        return r;
    }

    // One simulated frame. The collider must already hold the body pose for the END of this frame (update()).
    ClothFrameMetrics step(float dt, bool measure = false) {
        ClothFrameMetrics m;
        if (!collider_) return m;
        frameProjection_ = {};
        triContactFrame_ = {};
        const auto start = std::chrono::steady_clock::now();
        lastDt_ = dt;
        solver_.step(dt);
        for (auto& v : solver_.velocities) v *= (1.0f - settings_.airDamping);
        m.stepMilliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        m.projection = frameProjection_;
        m.finite = allFinite();
        if (measure) {
            m.penetration = collider_->measure(solver_.positions, 0.0f, &solver_.invMass);
            m.strain = strain();
            m.maxSeamGap = maxSeamGap();
            for (auto& v : solver_.velocities) m.maxSpeed = std::max(m.maxSpeed, glm::length(v));
            for (const auto& a : attachments_) {
                const Vec3 target = attachmentTarget(a);
                m.maxAttachmentError = std::max(m.maxAttachmentError, glm::length(solver_.positions[a.particle] - target));
            }
        }
        syncRenderMesh();
        return m;
    }

    StrainStats strain() const {
        // Edge strain e = (length - rest) / rest. Stretch statistics use max(e, 0): compression is buckling, which
        // cloth does freely (folds), and is reported separately.
        StrainStats s;
        std::vector<float> stretch;
        stretch.reserve(solver_.distanceConstraints.size());
        double sum = 0.0;
        for (const auto& c : solver_.distanceConstraints) {
            const float e = (glm::length(solver_.positions[c.p1] - solver_.positions[c.p2]) - c.restLength) / std::max(c.restLength, 1e-9f);
            const float st = std::max(e, 0.0f);
            stretch.push_back(st); sum += st;
            s.max = std::max(s.max, st);
            s.maxCompression = std::max(s.maxCompression, -e);
        }
        if (stretch.empty()) return s;
        s.mean = static_cast<float>(sum / stretch.size());
        const size_t k = static_cast<size_t>(0.95 * (stretch.size() - 1));
        std::nth_element(stretch.begin(), stretch.begin() + k, stretch.end());
        s.p95 = stretch[k];
        return s;
    }

    float maxSeamGap() const { float mx = 0.0f, mean = 0.0f; seamGapStats(mx, mean); return mx; }

    // Largest gap per seam (index = SewingPair::seam) and the sewing pair where it occurs.
    struct SeamGap { float gap = 0.0f; int pair = -1; };
    std::vector<SeamGap> seamGaps() const {
        std::vector<SeamGap> out(garment_.seamsBuilt);
        for (size_t k = 0; k < garment_.sewing.size() && k < solver_.sewingConstraints.size(); ++k) {
            const auto& c = solver_.sewingConstraints[k];
            const float g = glm::length(solver_.positions[c.p1] - solver_.positions[c.p2]);
            const uint32_t s = garment_.sewing[k].seam;
            if (s < out.size() && g > out[s].gap) out[s] = {g, static_cast<int>(k)};
        }
        return out;
    }

    // Optional timing of the substep hook phases (milliseconds, accumulated). Instrumentation only.
    struct HookProfile {
        double bodyInterpolation = 0, attachments = 0, projection = 0, seamPass = 0, floor = 0;
        void reset() { *this = HookProfile{}; }
    };
    bool profileEnabled = false;
    HookProfile profile;
    void setProfiling(bool enabled) { profileEnabled = enabled; solver_.profileEnabled = enabled; }

    // Live quality change (substeps per frame); takes effect on the next step.
    void setSubsteps(int substeps) { settings_.substeps = std::max(1, substeps); solver_.substeps = settings_.substeps; }
    const XPBDClothSolver& solver() const { return solver_; }
    XPBDClothSolver& solver() { return solver_; }
    const GarmentMesh& renderMesh() const { return renderMesh_; }
    const std::vector<Attachment>& attachments() const { return attachments_; }
    const SewnGarment& garment() const { return garment_; }
    bool sewn() const { return sewn_; }
    const ClothSimSettings& settings() const { return settings_; }
    // Triangle collision counters accumulated since the last reset (ClothSimSettings::collision).
    const ClothCollisionStats& collisionStats() const { return collisionStats_; }
    void resetCollisionStats() { collisionStats_ = {}; }
    // ClothSimSettings::crossingGuard, also for a garment that is already fitted. Needs cloth collision (`collision`).
    void setCrossingGuard(bool on) {
        settings_.crossingGuard = on;
        guard_ = ClothCrossingGuard();
        if (!on || !settings_.collision.enabled()) return;
        std::vector<uint8_t> layer = garment_.vertexLayer;
        layer.resize(solver_.positions.size(), 0);
        std::vector<uint32_t> root(solver_.positions.size());
        std::iota(root.begin(), root.end(), 0u);
        auto find = [&](uint32_t x) { while (root[x] != x) x = root[x] = root[root[x]]; return x; };
        for (const auto& p : garment_.sewing) root[find(p.a)] = find(p.b);
        for (uint32_t i = 0; i < root.size(); ++i) root[i] = find(i);
        guard_.setup(garment_.flatMesh.indices, layer, settings_.collision.selfLayers, std::move(root));
    }
    const ClothCrossingGuard& crossingGuard() const { return guard_; }
    const ClothCrossingGuardStats& crossingGuardStats() const { return guardStats_; }   // summed since the last reset
    void resetCrossingGuardStats() { guardStats_ = {}; }
    size_t collisionExemptAtSetup() const { return collisionExemptAtSetup_; }
    size_t collisionExemptPairs() const { return collision_.exemptPairs(); }

    // Local frame of a cloth triangle (tangent = first edge, normal = face normal).
    void clothFrame(const SewnGarment::ClothPointAttachment& k, Vec3& T, Vec3& B, Vec3& N) const {
        const Vec3 pa = solver_.positions[k.a], pb = solver_.positions[k.b], pc = solver_.positions[k.c];
        N = glm::cross(pb - pa, pc - pa);
        const float nl = glm::length(N);
        N = nl > 1e-20f ? N / nl : Vec3(0, 1, 0);
        T = pb - pa;
        T -= N * glm::dot(T, N);
        const float tl = glm::length(T);
        T = tl > 1e-20f ? T / tl : Vec3(1, 0, 0);
        B = glm::cross(N, T);
    }
    size_t kinematicClothAttachments() const { return clothFollow_.size(); }
    // Body projection totals of the last step (read-only, for diagnostics).
    const ProjectionStats& lastFrameProjection() const { return frameProjection_; }
    // Triangle-level body/cloth contacts of the last step (ClothSimSettings::bodyTriangleGroups).
    const BodyClothTriangleContactStats& lastFrameTriangleContacts() const { return triContactFrame_; }

    Vec3 attachmentTarget(const Attachment& a) const {
        if (!a.framed) return collider_->surfacePoint(a.triangle, a.barycentric) + collider_->surfaceNormal(a.triangle, a.barycentric) * a.offset;
        Vec3 T, B, N;
        collider_->surfaceFrame(a.triangle, a.barycentric, T, B, N);
        return collider_->surfacePoint(a.triangle, a.barycentric) + T * a.local.x + B * a.local.y + N * a.local.z;
    }

private:
    void reset() {
        solver_ = XPBDClothSolver();
        attachments_.clear();
        ride_.clear();
        pressure_.clear();
        clothFollow_.clear();
        collision_ = ClothTriangleCollision();
        guard_ = ClothCrossingGuard();
        guardStats_ = {};
        seamInitialGap_.clear();
        bastingBegin_ = SIZE_MAX;
        seamHinges_.clear();
        bandTargets_.clear();
        garment_ = SewnGarment();
        projectionCache_ = {};
        followerMask_.clear();
        followerW_.clear();
        sewn_ = false;
        fitting_ = false;
    }

    void configureSolver() {
        solver_.substeps = settings_.substeps;
        solver_.iterationsPerSubstep = settings_.iterations;
        solver_.particleRadius = settings_.particleRadius;
        solver_.analyticBendingGradient = settings_.analyticBending;
        if (!settings_.waleCurve.empty() || !settings_.courseCurve.empty()) {
            solver_.setNonlinearTensileCurves(settings_.waleCurve, settings_.courseCurve);
        }
    }

    // ClothSimSettings::weldSeamContact: the points of each stitch, a point that carries the contact first.
    void buildStitches() {
        stitches_.clear();
        const bool some = !settings_.particleWeld.empty();
        if (!settings_.weldSeamContact && !some) return;
        std::vector<uint32_t> root(solver_.positions.size());
        std::iota(root.begin(), root.end(), 0u);
        auto find = [&](uint32_t v) { while (root[v] != v) v = root[v] = root[root[v]]; return v; };
        for (const auto& c : solver_.sewingConstraints) if (!some || settings_.particleWeld[c.p1]) root[find(c.p1)] = find(c.p2);
        std::map<uint32_t, std::vector<uint32_t>> groups;
        for (uint32_t i = 0; i < root.size(); ++i) groups[find(i)].push_back(i);
        for (auto& [r, g] : groups) if (g.size() > 1) stitches_.push_back(std::move(g));
    }
    // While the garment is sewn a stitch is closed once its points have come within 4 mm; it is pulled together as before until then.
    void gatherStitches() {
        closedStitches_.clear();
        for (const auto& g : stitches_) {
            Vec3 x(0.0f), before(0.0f), held(0.0f), heldBefore(0.0f);
            float mass = 0.0f;
            int pins = 0;
            for (uint32_t i : g) {
                const float w = solver_.invMass[i];
                if (w <= 0.0f) { held += solver_.positions[i]; heldBefore += solver_.prevPositions[i]; ++pins; continue; }
                x += solver_.positions[i] / w; before += solver_.prevPositions[i] / w; mass += 1.0f / w;
            }
            if (pins > 0) { x = held / static_cast<float>(pins); before = heldBefore / static_cast<float>(pins); }
            else { x /= mass; before /= mass; }
            bool closed = true;
            if (fitting_) for (uint32_t i : g) closed = closed && glm::length(solver_.positions[i] - x) < 0.004f;
            if (!closed) continue;
            for (uint32_t i : g) if (solver_.invMass[i] > 0.0f || pins > 0) { solver_.positions[i] = x; solver_.prevPositions[i] = before; }
            closedStitches_.push_back(&g);
        }
    }

    // ClothSimSettings::frictionAgainstTension: the elastic force on every particle, of a stitch the sum over its points.
    void gatherPull(float h) {
        const size_t count = solver_.positions.size();
        pull_.assign(count, Vec3(0.0f));
        inertia_.resize(count);
        if (pressure_.size() != count) {
            pressure_.assign(count, 0.0f);
            const auto& I = garment_.flatMesh.indices;
            const auto& V = garment_.flatMesh.vertices;
            for (size_t t = 0; t + 2 < I.size(); t += 3) {
                const float a = 0.5f * glm::length(glm::cross(V[I[t + 1]] - V[I[t]], V[I[t + 2]] - V[I[t]]));
                for (int k = 0; k < 3; ++k) pressure_[I[t + k]] += a / 3.0f * settings_.contactPressure;
            }
        }
        for (size_t i = 0; i < count; ++i) inertia_[i] = solver_.invMass[i] > 0.0f ? 1.0f / (solver_.invMass[i] * h * h) : 0.0f;
        for (const auto& m : solver_.membranes) membrane::addForce(m, solver_.positions, pull_, true);
        for (size_t k = 0; k < solver_.distanceConstraints.size(); ++k) {
            const auto& c = solver_.distanceConstraints[k];
            if (!solver_.membranes.empty() && !solver_.springActive[k]) continue;
            const Vec3 d = solver_.positions[c.p2] - solver_.positions[c.p1];
            const float l = glm::length(d);
            if (l <= c.restLength || l < 1e-6f) continue;   // slack cloth does not push
            const Vec3 f = d * ((l - c.restLength) / (std::max(c.compliance, 1e-7f) * l));
            pull_[c.p1] += f;
            pull_[c.p2] -= f;
        }
        stitchPressure_ = pressure_;
        for (const auto* g : closedStitches_) {
            Vec3 f(0.0f);
            float m = 0.0f, p = 0.0f;
            for (uint32_t i : *g) { f += pull_[i]; m += inertia_[i]; p += pressure_[i]; }
            for (uint32_t i : *g) { pull_[i] = f; inertia_[i] = m; stitchPressure_[i] = p; }
        }
        projectionCache_.pull = &pull_;
        projectionCache_.inertia = &inertia_;
        projectionCache_.pressure = &stitchPressure_;
    }

    void installHook() {
        buildStitches();
        armSide_.mode = settings_.armSideMode;
        armSide_.minFacing = settings_.armSideMinFacing;
        armSide_.maxPush = settings_.armSideMaxPush;
        armSide_.trunk = settings_.armSideTrunk;
        if (collider_ && settings_.bodyExteriorHull && !collider_->exteriorHull()) collider_->setExteriorHull(true);
        if (collider_ && settings_.bodyExteriorHull) collider_->setBehindTarget(settings_.bodyExteriorBehindTarget);
        if (collider_ && settings_.bodyFrictionSubstepReference) collider_->setSubstepFrictionReference(true);
        triContacts_.clear();
        triFollowerStep_.clear();
        for (const auto& grp : settings_.bodyTriangleGroups) {
            if (!collider_ || !grp.enabled) continue;
            const auto selected = [&](uint32_t v) { return std::find(grp.regions.begin(), grp.regions.end(), collider_->vertexRegion(v)) != grp.regions.end(); };
            std::vector<uint32_t> bodyVerts, bodyTris, clothTris;
            for (uint32_t v = 0; v < collider_->vertexCount(); ++v) if (selected(v)) bodyVerts.push_back(v);
            for (uint32_t t = 0; t < collider_->triangleCount(); ++t) {
                bool in = true;
                for (int k = 0; k < 3; ++k) in = in && selected(collider_->triangleVertex(t, k));
                if (in) for (int k = 0; k < 3; ++k) bodyTris.push_back(collider_->triangleVertex(t, k));
            }
            const auto& I = garment_.flatMesh.indices;
            const auto& f = grp.cloth;
            for (size_t t = 0; t + 2 < I.size(); t += 3)
                if (I[t] < f.size() && I[t + 1] < f.size() && I[t + 2] < f.size() && f[I[t]] && f[I[t + 1]] && f[I[t + 2]])
                    for (int k = 0; k < 3; ++k) clothTris.push_back(I[t + k]);
            BodyClothTriangleContact c;
            c.thickness = grp.thickness;
            c.maxStep = grp.maxStep;
            c.minBodyClearance = grp.minBodyClearance;
            c.passes = grp.passes;
            c.configure(bodyVerts, bodyTris, clothTris);
            if (c.configured()) {
                triContacts_.push_back(std::move(c));
                triFollowerStep_.push_back(grp.followerMaxStep < 0.0f ? grp.maxStep : grp.followerMaxStep);
            }
        }
        if (armSide_.mode != 0 && collider_) collider_->enableArmSideQueries(armSide_.mode == 4 ? armSide_.minFacing : -0.6f);
        solver_.contactDetectHook = nullptr;
        solver_.contactSolveHook = nullptr;
        solver_.contactSolveFirst = settings_.collision.contactBeforeStretch;
        if (collision_.contactsInIterations()) {
            solver_.contactDetectHook = [this](int, int n) {
                contactSubstep_ = n > 0 ? lastDt_ / static_cast<float>(n) : 0.0f;
                collisionStats_.add(collision_.detectSelfContacts(solver_.positions, solver_.prevPositions, solver_.invMass));
            };
            solver_.contactSolveHook = [this]() {
                collision_.solveSelfContacts(solver_.positions, solver_.invMass, &solver_.prevPositions, contactSubstep_);
            };
        }
        // Triangle-level arm/cloth contacts are predictive: after prediction the body is placed at the end-of-substep
        // pose and candidates within kTriContactMargin are found; they are re-solved after every constraint iteration
        // (so stretch cannot drag cloth through a finger between collision passes), and a full solve ends the substep.
        if (!triContacts_.empty()) {
            auto prevDetect = solver_.contactDetectHook;
            auto prevSolve = solver_.contactSolveHook;
            solver_.contactDetectHook = [this, prevDetect](int s, int n) {
                collider_->setInterpolation(static_cast<float>(s + 1) / static_cast<float>(n));
                interpolatedSubstep_ = s;
                for (auto& c : triContacts_) c.detect(*collider_, solver_.positions, kTriContactMargin);
                if (prevDetect) prevDetect(s, n);
            };
            solver_.contactSolveHook = [this, prevSolve]() {
                if (prevSolve) prevSolve();
                for (auto& c : triContacts_) {
                    const BodyClothTriangleContactStats ts = c.iterate(*collider_, solver_.positions, solver_.invMass);
                    triContactFrame_.vertexFace += ts.vertexFace;
                    triContactFrame_.edgeEdge += ts.edgeEdge;
                    triContactFrame_.maxCorrection = std::max(triContactFrame_.maxCorrection, ts.maxCorrection);
                }
            };
        }
        solver_.substepHook = [this](int s, int n) {
            using Clock = std::chrono::steady_clock;
            auto mark = Clock::now();
            auto lap = [&](double& bucket) {
                if (!profileEnabled) return;
                const auto now = Clock::now();
                bucket += std::chrono::duration<double, std::milli>(now - mark).count();
                mark = now;
            };
            const bool guarding = guard_.ready() && !fitting_;
            if (guarding) {
                guardStart_ = solver_.prevPositions;   // where the substep began: the steps below move prevPositions too
                if (s == 0) guard_.findTangles(guardStart_);
            }
            // Placed once per substep: by the contact detection hook when triangle contacts are on, else here.
            if (interpolatedSubstep_ != s) collider_->setInterpolation(static_cast<float>(s + 1) / static_cast<float>(n));
            interpolatedSubstep_ = -1;
            lap(profile.bodyInterpolation);
            for (const auto& a : attachments_) {
                const Vec3 p = attachmentTarget(a);
                solver_.positions[a.particle] = p;
                solver_.prevPositions[a.particle] = p;
            }
            if (!ride_.empty()) rideBands(n > 0 ? lastDt_ / static_cast<float>(n) : 0.0f);
            for (const auto& k : clothFollow_) {
                Vec3 T, B, N;
                clothFrame(k, T, B, N);
                const Vec3 p = k.bary.x * solver_.positions[k.a] + k.bary.y * solver_.positions[k.b] + k.bary.z * solver_.positions[k.c] +
                               T * k.local.x + B * k.local.y + N * k.local.z;
                solver_.positions[k.particle] = p;
                solver_.prevPositions[k.particle] = p;
            }
            if (fitting_ && bandPull_ > 0.0f) {
                for (uint32_t v : bandTargets_) {
                    const BodyContact c = collider_->closest(solver_.positions[v]);
                    if (!c.found) continue;
                    const Vec3 target = c.point + c.normal * settings_.thickness;
                    solver_.positions[v] += (target - solver_.positions[v]) * (bandPull_ / static_cast<float>(n));
                }
            }
            lap(profile.attachments);
            gatherStitches();
            projectionCache_.only = nullptr;
            projectionCache_.halfway = settings_.squeezedHalfway;
            projectionCache_.coulomb = settings_.coulombFriction;
            projectionCache_.coulombPer = settings_.particleCoulomb.size() == solver_.positions.size() ? &settings_.particleCoulomb : nullptr;
            projectionCache_.friction = settings_.particleFriction.size() == solver_.positions.size() ? &settings_.particleFriction : nullptr;
            projectionCache_.pull = nullptr;
            if (settings_.frictionAgainstTension && n > 0 && lastDt_ > 0.0f) gatherPull(lastDt_ / static_cast<float>(n));
            const float adjust = fitting_ && fitStep_ < fitSettings_.maxSteps - fitSettings_.heldSteps ? fitSettings_.adjustFriction : 1.0f;
            if (adjust != 1.0f && projectionCache_.friction) {
                adjustedFriction_ = settings_.particleFriction;
                for (float& f : adjustedFriction_) f *= adjust;
                projectionCache_.friction = &adjustedFriction_;
            }
            ProjectionStats ps = collider_->project(solver_.positions, solver_.invMass, settings_.thickness,
                                                    &solver_.prevPositions, adjust != 1.0f ? settings_.friction * adjust : settings_.friction, &projectionCache_, armSide_.mode != 0 ? &armSide_ : nullptr);
            projectionCache_.friction = nullptr;
            projectionCache_.pull = nullptr;
            for (const auto& g : closedStitches_) for (uint32_t i : *g) { solver_.positions[i] = solver_.positions[g->front()]; solver_.prevPositions[i] = solver_.prevPositions[g->front()]; }
            lap(profile.projection);
            // Optional seam/collision alternation: re-solve sewing after projection, then project again, so pairs
            // separated by the projection are pulled back together where the geometry allows.
            // The re-projection only visits particles that the previous projection moved or that the sewing solve can
            // move (sewing endpoints): every other particle is unchanged and was already >= thickness outside the
            // same query surface, so projecting it again is exactly a no-op.
            const float h = n > 0 ? lastDt_ / static_cast<float>(n) : 0.0f;
            const std::vector<uint8_t>* seamPasses = settings_.particleSeamPasses.size() == solver_.positions.size() ? &settings_.particleSeamPasses : nullptr;
            for (int pass = 0; pass < settings_.postCollisionSeamPasses && h > 0.0f; ++pass) {
                reprojectMask_.assign(projectionCache_.corrected.begin(), projectionCache_.corrected.end());
                reprojectMask_.resize(solver_.positions.size(), 0);
                if (seamPasses)
                    for (size_t i = 0; i < reprojectMask_.size(); ++i) if ((*seamPasses)[i] <= pass) reprojectMask_[i] = 0;
                for (auto& c : solver_.sewingConstraints) {
                    if (seamPasses && (*seamPasses)[c.p1] <= pass) continue;   // per garment: this pair's garment asked for fewer passes
                    c.lambda = 0.0f;
                    const Vec3 p1Before = solver_.positions[c.p1];
                    const Vec3 p2Before = solver_.positions[c.p2];
                    XPBDConstraintSolver::solveSewing(c, solver_.positions, solver_.invMass, h);
                    if (solver_.positions[c.p1] != p1Before) reprojectMask_[c.p1] = 1;
                    if (solver_.positions[c.p2] != p2Before) reprojectMask_[c.p2] = 1;
                }
                projectionCache_.only = &reprojectMask_;
                const bool fr = settings_.seamReprojectFriction;
                projectionCache_.friction = fr && settings_.particleFriction.size() == solver_.positions.size() ? &settings_.particleFriction : nullptr;
                const ProjectionStats again = collider_->project(solver_.positions, solver_.invMass, settings_.thickness, fr ? &solver_.prevPositions : nullptr,
                                                                 fr ? settings_.friction : 0.0f, &projectionCache_, armSide_.mode != 0 ? &armSide_ : nullptr);
                projectionCache_.friction = nullptr;
                projectionCache_.only = nullptr;
                ps.corrected += again.corrected;
                ps.sumCorrection += again.sumCorrection;
                ps.maxCorrection = std::max(ps.maxCorrection, again.maxCorrection);
            }
            lap(profile.seamPass);
            // Triangle-level arm/cloth contacts, then the particles they moved are projected against the body again
            // (a push away from a hand must not end inside the thigh).
            if (!triContacts_.empty()) {
                triReproject_.assign(solver_.positions.size(), 0);
                bool movedAny = false;
                for (auto& c : triContacts_) {
                    const BodyClothTriangleContactStats ts = c.solve(*collider_, solver_.positions, solver_.invMass);
                    triContactFrame_.vertexFace += ts.vertexFace;
                    triContactFrame_.edgeEdge += ts.edgeEdge;
                    triContactFrame_.particlesMoved += ts.particlesMoved;
                    triContactFrame_.maxCorrection = std::max(triContactFrame_.maxCorrection, ts.maxCorrection);
                    const auto& moved = c.lastMoved();
                    for (size_t i = 0; i < moved.size() && i < triReproject_.size(); ++i) if (moved[i]) { triReproject_[i] = 1; movedAny = true; }
                }
                if (movedAny) {
                    projectionCache_.only = &triReproject_;
                    collider_->project(solver_.positions, solver_.invMass, settings_.thickness, nullptr, 0.0f, &projectionCache_, armSide_.mode != 0 ? &armSide_ : nullptr);
                    projectionCache_.only = nullptr;
                }
            }
            if (settings_.kinematicFollowersInContacts && !clothFollow_.empty()) {
                // Followers have invMass 0 in the solver; here they are moved like free particles (weight 1).
                if (followerMask_.size() != solver_.positions.size()) {
                    followerMask_.assign(solver_.positions.size(), 0);
                    followerW_ = solver_.invMass;
                    for (const auto& k : clothFollow_) { followerMask_[k.particle] = 1; followerW_[k.particle] = 1.0f; }
                }
                projectionCache_.only = &followerMask_;
                const ProjectionStats fs = collider_->project(solver_.positions, followerW_, settings_.thickness, nullptr, 0.0f, &projectionCache_, nullptr);
                projectionCache_.only = nullptr;
                ps.corrected += fs.corrected;
                for (size_t ci = 0; ci < triContacts_.size(); ++ci) {
                    BodyClothTriangleContact& c = triContacts_[ci];
                    const float step = c.maxStep;
                    c.maxStep = ci < triFollowerStep_.size() ? triFollowerStep_[ci] : step;
                    const BodyClothTriangleContactStats ts = c.solve(*collider_, solver_.positions, followerW_);
                    c.maxStep = step;
                    triContactFrame_.vertexFace += ts.vertexFace;
                    triContactFrame_.edgeEdge += ts.edgeEdge;
                    triContactFrame_.maxCorrection = std::max(triContactFrame_.maxCorrection, ts.maxCorrection);
                }
                for (const auto& k : clothFollow_) solver_.prevPositions[k.particle] = solver_.positions[k.particle];
            }
            if (collision_.ready()) {
                const bool again = settings_.collision.weldSeams;
                if (again) { beforeContact_ = solver_.positions; beforeContactPrev_ = solver_.prevPositions; }
                collisionStats_.add(collision_.solve(solver_.positions, solver_.prevPositions, solver_.invMass, h));
                if (again) {   // a push away from a fold must not end inside the body; where it would, sewn points keep their place together
                    contactReproject_.assign(solver_.positions.size(), 0);
                    bool moved = false;
                    for (size_t i = 0; i < beforeContact_.size(); ++i) if (solver_.positions[i] != beforeContact_[i]) { contactReproject_[i] = 1; moved = true; }
                    if (moved) {
                        pushed_ = solver_.positions;
                        projectionCache_.only = &contactReproject_;
                        collider_->project(solver_.positions, solver_.invMass, settings_.thickness, nullptr, 0.0f, &projectionCache_, armSide_.mode != 0 ? &armSide_ : nullptr);
                        projectionCache_.only = nullptr;
                        for (const auto& g : collision_.weldGroups()) {
                            bool blocked = false;
                            for (uint32_t i : g) blocked = blocked || solver_.positions[i] != pushed_[i];
                            if (blocked) for (uint32_t i : g) { solver_.positions[i] = beforeContact_[i]; solver_.prevPositions[i] = beforeContactPrev_[i]; }
                        }
                    }
                }
            }
            else if (settings_.layerSplit > 0) layerCollide(h);
            if (fitting_ && fitSettings_.legSide.size() == solver_.positions.size())
                for (size_t i = 0; i < solver_.positions.size(); ++i) {
                    const float side = fitSettings_.legSide[i];
                    Vec3& p = solver_.positions[i];
                    if (side == 0.0f || solver_.invMass[i] <= 0.0f || p.y > fitSettings_.legSideBelowY || p.x * side >= kLegApart) continue;
                    p.x = solver_.prevPositions[i].x = side * kLegApart;
                }
            if (settings_.floorCollision) {
                for (size_t i = 0; i < solver_.positions.size(); ++i)
                    if (solver_.invMass[i] > 0.0f && solver_.positions[i].y < settings_.floorY + settings_.thickness)
                        solver_.positions[i].y = settings_.floorY + settings_.thickness;
            }
            if (guarding) {
                const float least = kGuardDepth * settings_.thickness;
                guardStats_.add(guard_.apply(guardStart_, solver_.positions, solver_.prevPositions, solver_.invMass, [&](size_t i, const Vec3& x) {
                    const BodyContact c = collider_->closest(x);
                    return c.found && c.signedDistance < least;
                }));
            }
            frameProjection_.corrected += ps.corrected;
            frameProjection_.sideKept += ps.sideKept;
            frameProjection_.creaseIterations += ps.creaseIterations;
            frameProjection_.sumFriction += ps.sumFriction;
            frameProjection_.sumCorrection += ps.sumCorrection;
            frameProjection_.maxCorrection = std::max(frameProjection_.maxCorrection, ps.maxCorrection);
            lap(profile.floor);
        };
    }

    // Layer collision (ClothSimSettings::layerSplit): outer particles against the inner layer's triangles.
    static Vec3 closestOnTriangle(const Vec3& p, const Vec3& a, const Vec3& b, const Vec3& c) {
        const Vec3 ab = b - a, ac = c - a, ap = p - a;
        const float d1 = glm::dot(ab, ap), d2 = glm::dot(ac, ap);
        if (d1 <= 0.0f && d2 <= 0.0f) return a;
        const Vec3 bp = p - b;
        const float d3 = glm::dot(ab, bp), d4 = glm::dot(ac, bp);
        if (d3 >= 0.0f && d4 <= d3) return b;
        const float vc = d1 * d4 - d3 * d2;
        if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f) return a + ab * (d1 / (d1 - d3));
        const Vec3 cp = p - c;
        const float d5 = glm::dot(ab, cp), d6 = glm::dot(ac, cp);
        if (d6 >= 0.0f && d5 <= d6) return c;
        const float vb = d5 * d2 - d1 * d6;
        if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f) return a + ac * (d2 / (d2 - d6));
        const float va = d3 * d6 - d5 * d4;
        if (va <= 0.0f && (d4 - d3) >= 0.0f && (d5 - d6) >= 0.0f) return b + (c - b) * ((d4 - d3) / ((d4 - d3) + (d5 - d6)));
        const float denom = 1.0f / (va + vb + vc);
        return a + ab * (vb * denom) + ac * (vc * denom);
    }
    void layerCollide(float h) {
        const uint32_t split = std::min<uint32_t>(settings_.layerSplit, static_cast<uint32_t>(solver_.positions.size()));
        if (layerTris_.empty()) {
            const auto& I = garment_.flatMesh.indices;
            for (size_t t = 0; t + 2 < I.size(); t += 3)
                if (I[t] < split && I[t + 1] < split && I[t + 2] < split) layerTris_.push_back({I[t], I[t + 1], I[t + 2]});
        }
        const float cellSize = 0.05f, r = settings_.layerQueryRadius, th = settings_.layerThickness;
        auto key = [](int64_t x, int64_t y, int64_t z) { return (x * 73856093) ^ (y * 19349663) ^ (z * 83492791); };
        auto cell = [cellSize](float v) { return static_cast<int64_t>(std::floor(v / cellSize)); };
        layerGrid_.clear();
        const auto& P = solver_.positions;
        for (uint32_t t = 0; t < layerTris_.size(); ++t) {
            const auto& tr = layerTris_[t];
            Vec3 lo = glm::min(glm::min(P[tr[0]], P[tr[1]]), P[tr[2]]) - Vec3(r), hi = glm::max(glm::max(P[tr[0]], P[tr[1]]), P[tr[2]]) + Vec3(r);
            for (int64_t x = cell(lo.x); x <= cell(hi.x); ++x)
                for (int64_t y = cell(lo.y); y <= cell(hi.y); ++y)
                    for (int64_t z = cell(lo.z); z <= cell(hi.z); ++z) layerGrid_[key(x, y, z)].push_back(t);
        }
        for (uint32_t i = split; i < P.size(); ++i) {
            if (solver_.invMass[i] <= 0.0f) continue;
            Vec3& p = solver_.positions[i];
            const auto it = layerGrid_.find(key(cell(p.x), cell(p.y), cell(p.z)));
            if (it == layerGrid_.end()) continue;
            float best = r;
            Vec3 bestQ(0.0f), bestN(0.0f);
            for (uint32_t t : it->second) {
                const auto& tr = layerTris_[t];
                const Vec3 a = P[tr[0]], b = P[tr[1]], c = P[tr[2]];
                Vec3 n = glm::cross(b - a, c - a);
                const float len = glm::length(n);
                if (len < 1e-12f) continue;
                n /= len;
                const Vec3 q = closestOnTriangle(p, a, b, c);
                const float dist = glm::length(p - q);
                if (dist >= best) continue;
                const float d = glm::dot(p - q, n);
                if (d >= th || d < -0.75f * r) continue;   // already outside the layer, or far behind it
                // Face contacts only: q must be the orthogonal projection of p (closest point inside the triangle).
                // An edge/vertex closest point (layer boundary: neckline, hem, sleeve edge) would push the particle
                // sideways onto the layer every substep.
                if (glm::length((p - q) - n * d) > 1e-4f) continue;
                best = dist; bestQ = q; bestN = n;
            }
            if (best < r && h > 0.0f) {
                // Inelastic contact: the particle is moved onto the layer surface and its velocity keeps the tangential
                // part and any outward normal part, losing only the inward normal part. (Letting the push become
                // velocity injected up to ~10 m/s; keeping the whole previous velocity let gravity accumulate an
                // inward velocity against the layer: both measured as jitter.)
                const Vec3 target = bestQ + bestN * th;
                Vec3 v = (p - solver_.prevPositions[i]) / h;
                const float vn = glm::dot(v, bestN);
                if (vn < 0.0f) v -= bestN * vn;
                p = target;
                solver_.prevPositions[i] = target - v * h;
            }
        }
    }

    // Seam junctions where several panels meet (e.g. armpit: front, back and two sleeve corners) form clusters of
    // particles sewn to one point. addSewingConstraint marks only the directly sewn pairs as structurally adjacent, so
    // self-collision kept the cluster's non-adjacent members (cycle diagonals) >= 2 * particleRadius apart, opening
    // the junction (measured 16 mm on the set-in sleeve tee). Every pair within a sewn cluster is marked adjacent.
    // Returns the number of pairs added.
    size_t excludeSewnClustersFromSelfCollision(const SewnGarment& garment) {
        std::vector<uint32_t> parent(solver_.positions.size());
        for (uint32_t i = 0; i < parent.size(); ++i) parent[i] = i;
        auto find = [&](uint32_t x) { while (parent[x] != x) x = parent[x] = parent[parent[x]]; return x; };
        for (const auto& p : garment.sewing) parent[find(p.a)] = find(p.b);
        std::map<uint32_t, std::vector<uint32_t>> clusters;
        for (const auto& p : garment.sewing) { clusters[find(p.a)].push_back(p.a); clusters[find(p.a)].push_back(p.b); }
        size_t added = 0;
        for (auto& [root, members] : clusters) {
            std::sort(members.begin(), members.end());
            members.erase(std::unique(members.begin(), members.end()), members.end());
            if (members.size() < 3) continue;
            for (size_t i = 0; i < members.size(); ++i)
                for (size_t j = i + 1; j < members.size(); ++j)
                    if (solver_.structurallyAdjacent.insert(XPBDClothSolver::pairKey(members[i], members[j])).second) ++added;
        }
        clusterPairsAdded_ = added;
        return added;
    }

    // ClothSimSettings::seamBending. Consecutive sewn pairs (a0, b0), (a1, b1) of a seam are one stitch line: the triangle on
    // each side of it, taken together, bend about it. Both sides' edges carry half of the stiffness.
    void addSeamBending(const SewnGarment& g) {
        const auto& I = g.flatMesh.indices;
        const auto& V = g.flatMesh.vertices;
        std::map<uint64_t, std::vector<size_t>> edgeTris;
        for (size_t t = 0; t + 2 < I.size(); t += 3)
            for (int k = 0; k < 3; ++k) edgeTris[XPBDClothSolver::pairKey(I[t + k], I[t + (k + 1) % 3])].push_back(t / 3);
        auto outer = [&](uint32_t a, uint32_t b, uint32_t& opposite, size_t& tri) {   // the one triangle of a boundary edge
            const auto it = edgeTris.find(XPBDClothSolver::pairKey(a, b));
            if (it == edgeTris.end() || it->second.size() != 1) return false;
            tri = it->second[0];
            for (int k = 0; k < 3; ++k) if (I[3 * tri + k] != a && I[3 * tri + k] != b) opposite = I[3 * tri + k];
            return true;
        };
        auto stiffness = [&](size_t tri) {
            if (settings_.materials.empty() || g.triangleMaterial.size() != I.size() / 3) return settings_.bendingStiffness;
            return settings_.materials[std::min<size_t>(g.triangleMaterial[tri], settings_.materials.size() - 1)].bendingStiffness;
        };
        for (size_t k = 0; k + 1 < g.sewing.size(); ++k) {
            const SewingPair &p = g.sewing[k], &q = g.sewing[k + 1];
            if (p.seam != q.seam) continue;
            uint32_t oa = 0, ob = 0;
            size_t ta = 0, tb = 0;
            if (!outer(p.a, q.a, oa, ta) || !outer(p.b, q.b, ob, tb) || ta == tb) continue;
            const float factor = p.seam < settings_.seamBendingBySeam.size() ? settings_.seamBendingBySeam[p.seam] : settings_.seamBending;
            const float B = factor * 0.5f * (stiffness(ta) + stiffness(tb));
            auto altitude = [&](uint32_t a, uint32_t b, uint32_t o) {
                return glm::length(glm::cross(V[b] - V[a], V[o] - V[a])) / std::max(glm::length(V[b] - V[a]), 1e-9f);
            };
            const float width = altitude(p.a, q.a, oa) + altitude(p.b, q.b, ob);
            for (const auto& [a, b] : {std::pair<uint32_t, uint32_t>{p.a, q.a}, std::pair<uint32_t, uint32_t>{p.b, q.b}}) {
                const float length = glm::length(V[b] - V[a]);
                if (!(B > 0.0f) || length < 1e-6f) continue;
                seamHinges_.push_back({solver_.bendingConstraints.size(), width / (B * length)});   // half of B each
                solver_.bendingConstraints.push_back({a, b, oa, ob, 0.0f, 1e12f, 0.0f});            // free until the seams are closed
            }
        }
    }
    void enableSeamBending() { for (const auto& h : seamHinges_) solver_.bendingConstraints[h.first].compliance = h.second; }

public:
    // Angle across every stitch line (radians, 0 = flat, pi = folded back on itself), each stitch counted once. Measured
    // from the geometry, with or without seamBending.
    std::vector<float> seamAngles() const {
        std::vector<float> out;
        const auto& I = garment_.flatMesh.indices;
        std::map<uint64_t, uint32_t> opposite;
        std::map<uint64_t, int> uses;
        for (size_t t = 0; t + 2 < I.size(); t += 3)
            for (int k = 0; k < 3; ++k) { const uint64_t e = XPBDClothSolver::pairKey(I[t + k], I[t + (k + 1) % 3]); opposite[e] = I[t + (k + 2) % 3]; ++uses[e]; }
        const auto& X = solver_.positions;
        for (size_t k = 0; k + 1 < garment_.sewing.size(); ++k) {
            const SewingPair &p = garment_.sewing[k], &q = garment_.sewing[k + 1];
            const uint64_t ea = XPBDClothSolver::pairKey(p.a, q.a), eb = XPBDClothSolver::pairKey(p.b, q.b);
            if (p.seam != q.seam || !uses.count(ea) || !uses.count(eb) || uses[ea] != 1 || uses[eb] != 1) continue;
            out.push_back(std::fabs(XPBDConstraintSolver::dihedralAngle(X[p.a], X[q.a], X[opposite[ea]], X[opposite[eb]])));
        }
        return out;
    }
    size_t seamHingeCount() const { return seamHinges_.size(); }
    size_t clusterSelfCollisionExclusions() const { return clusterPairsAdded_; }

private:
    static std::vector<Vec2> convexOutline(std::vector<Vec2> p) {   // counter-clockwise
        std::sort(p.begin(), p.end(), [](const Vec2& a, const Vec2& b) { return a.x < b.x || (a.x == b.x && a.y < b.y); });
        auto left = [](const Vec2& o, const Vec2& a, const Vec2& b) { return (a.x - o.x) * (b.y - o.y) - (a.y - o.y) * (b.x - o.x) > 1e-12f; };
        std::vector<Vec2> h;
        for (int side = 0; side < 2; ++side) {
            const size_t start = h.size();
            for (const Vec2& q : p) { while (h.size() >= start + 2 && !left(h[h.size() - 2], h.back(), q)) h.pop_back(); h.push_back(q); }
            h.pop_back();
            std::reverse(p.begin(), p.end());
        }
        return h;
    }
    // Lays the points of a closed band (their pattern lengths `at`, `total` all round) along the body's convex outline at their height.
    void spreadRound(std::vector<Vec3>& x, const std::vector<float>& at, float total) const {
        const size_t n = x.size();
        for (int pass = 0; pass < 3; ++pass) {
            // The body's outline as a taut band follows it: convex, bridging the hollows, at an even distance.
            std::vector<Vec2> pts(n);
            for (size_t k = 0; k < n; ++k) { const BodyContact c = collider_->closest(x[k]); pts[k] = c.found ? Vec2(c.point.x, c.point.z) : Vec2(x[k].x, x[k].z); }
            std::vector<Vec2> hull = convexOutline(pts);
            float around = 0.0f;
            for (size_t k = 0; k < hull.size(); ++k) around += glm::length(hull[(k + 1) % hull.size()] - hull[k]);
            if (hull.size() < 3 || around < 0.2f) break;
            const float off = std::clamp((total - around) / 6.2831853f, settings_.thickness, bandMaxOffset_);
            std::vector<Vec2> path;
            for (size_t k = 0; k < hull.size(); ++k) {
                const Vec2 before = hull[k] - hull[(k + hull.size() - 1) % hull.size()], after = hull[(k + 1) % hull.size()] - hull[k];
                const float a0 = std::atan2(-before.x, before.y);   // outward normal of a counter-clockwise outline
                float turn = std::atan2(-after.x, after.y) - a0;
                while (turn < 0.0f) turn += 6.2831853f;
                const int parts = 1 + static_cast<int>(turn / 0.1f);
                for (int q = 0; q <= parts; ++q) { const float a = a0 + turn * static_cast<float>(q) / static_cast<float>(parts); path.push_back(hull[k] + off * Vec2(std::cos(a), std::sin(a))); }
            }
            const size_t m = path.size();
            std::vector<float> s(m + 1, 0.0f);
            for (size_t k = 0; k < m; ++k) s[k + 1] = s[k] + glm::length(path[(k + 1) % m] - path[k]);
            const float length = s[m];
            auto place = [&](const Vec2& p) {   // position along the path nearest to p
                float best = 1e30f, where = 0.0f;
                for (size_t k = 0; k < m; ++k) {
                    const Vec2 e = path[(k + 1) % m] - path[k];
                    const float ee = glm::dot(e, e), u = ee > 1e-16f ? std::clamp(glm::dot(p - path[k], e) / ee, 0.0f, 1.0f) : 0.0f;
                    const Vec2 q = path[k] + e * u - p;
                    if (glm::dot(q, q) < best) { best = glm::dot(q, q); where = s[k] + u * std::sqrt(ee); }
                }
                return where;
            };
            // The band keeps its place on average (the centre front stays in front); it may run either way round.
            std::vector<float> lies(n);
            for (size_t k = 0; k < n; ++k) lies[k] = place(Vec2(x[k].x, x[k].z));
            float way = 0.0f, sx = 0.0f, sy = 0.0f;
            for (size_t k = 0; k < n; ++k) way += std::remainder(lies[(k + 1) % n] - lies[k], length);
            const float sign = way >= 0.0f ? 1.0f : -1.0f, toAngle = 6.2831853f / length;
            for (size_t k = 0; k < n; ++k) { const float a = toAngle * (lies[k] - sign * length * at[k] / total); sx += std::cos(a); sy += std::sin(a); }
            const float shift = std::atan2(sy, sx) / toAngle;
            for (size_t k = 0; k < n; ++k) {
                float want = std::fmod(shift + sign * length * at[k] / total + 2.0f * length, length);
                const size_t j = std::min<size_t>(m - 1, static_cast<size_t>(std::upper_bound(s.begin(), s.end(), want) - s.begin()) - 1);
                const float u = s[j + 1] > s[j] ? (want - s[j]) / (s[j + 1] - s[j]) : 0.0f;
                const Vec2 p = path[j] + (path[(j + 1) % m] - path[j]) * u;
                x[k] = Vec3(p.x, x[k].y, p.y);
            }
        }
    }
    // ClothSimSettings::bandRide: the places the points of a band have when it lies lower on the body, one centimetre apart.
    struct RideBand {
        std::vector<std::vector<uint32_t>> points;       // the particles (sewn ones together) of each point of the band, in order
        std::vector<std::array<float, 3>> shape;         // 1, cos, sin of the point's way round: the band drops and tilts, it does not wave
        std::vector<float> length;                       // pattern length of band each point stands for, m
        std::vector<std::vector<Attachment>> levels;     // [level][point], bound to the skin like every held point
        std::vector<std::vector<uint32_t>> pulls;        // the distance constraints of each point
        bool firm = false;                               // BandRide::firmEdges
        std::array<float, 3> state{{0.0f, 0.0f, 0.0f}};  // m round the body now, m before it is stretched, N of tension
        float girth = 0.0f;                              // m, round the band where it was fitted
        std::array<float, 3> drop{{0.0f, 0.0f, 0.0f}};   // m, amplitudes of `shape`
        std::array<float, 3> pull{{0.0f, 0.0f, 0.0f}};   // N, down the body, averaged over kRideAverage
    };
    Attachment bindingAt(uint32_t particle, const Vec3& x, bool& ok) const {
        const BodyContact c = collider_->closest(x);
        ok = c.found;
        if (!c.found) return {};
        Vec3 T, B, N;
        collider_->surfaceFrame(c.triangle, c.barycentric, T, B, N);
        const Vec3 at = c.signedDistance < settings_.thickness ? c.point + c.normal * settings_.thickness : x;
        const Vec3 d = at - collider_->surfacePoint(c.triangle, c.barycentric);
        return {particle, c.triangle, c.barycentric, 0.0f, Vec3(glm::dot(d, T), glm::dot(d, B), glm::dot(d, N)), true};
    }
    template <class Find>
    void addRide(const std::vector<uint32_t>& loop, Find& find, const std::vector<Vec3>& x, const std::vector<float>& at, float total, bool firm) {
        RideBand r;
        r.firm = firm;
        const size_t n = loop.size();
        std::map<uint32_t, size_t> index;
        for (size_t k = 0; k < n; ++k) {
            index[loop[k]] = k;
            const float a = 6.2831853f * at[k] / total;
            r.shape.push_back({{1.0f, std::cos(a), std::sin(a)}});
            r.length.push_back((k + 1 < n ? at[k + 1] : total) - at[k]);
        }
        r.points.resize(n);
        r.pulls.resize(n);
        std::vector<int> pointOf(solver_.positions.size(), -1);
        for (uint32_t v : fitBand_) { const auto it = index.find(find(v)); if (it != index.end() && pointOf[v] < 0) { pointOf[v] = static_cast<int>(it->second); r.points[it->second].push_back(v); } }
        const auto& C = solver_.distanceConstraints;
        for (uint32_t c = 0; c < C.size(); ++c) for (uint32_t v : {C[c].p1, C[c].p2}) if (pointOf[v] >= 0) r.pulls[pointOf[v]].push_back(c);
        const int levels = 1 + static_cast<int>(std::lround(settings_.bandRide.maxDrop / kRideStep));
        std::vector<Vec3> y = x;
        for (int l = 0; l < levels; ++l) {
            if (l > 0) { for (Vec3& q : y) q.y -= kRideStep; spreadRound(y, at, total); }
            std::vector<Attachment> row;
            for (size_t k = 0; k < n; ++k) { bool ok = true; row.push_back(bindingAt(r.points[k].empty() ? 0 : r.points[k].front(), y[k], ok)); if (!ok) return; }
            r.levels.push_back(std::move(row));
        }
        if (r.levels.size() < 2) return;
        r.girth = bodyRound(r, [](size_t) { return 0.0f; });
        ride_.push_back(std::move(r));
    }
    // Round the body at the places of a band, one contact offset off the skin (as patterns are cut), m.
    template <class Drop>
    float bodyRound(const RideBand& r, Drop&& drop) const {
        const size_t n = r.points.size();
        auto skin = [&](const Attachment& a) {
            Vec3 T, B, N;
            collider_->surfaceFrame(a.triangle, a.barycentric, T, B, N);
            return collider_->surfacePoint(a.triangle, a.barycentric) + N * settings_.thickness;
        };
        std::vector<Vec3> p(n);
        for (size_t k = 0; k < n; ++k) {
            const float f = std::clamp(drop(k) / kRideStep, 0.0f, static_cast<float>(r.levels.size() - 1));
            const size_t l = std::min(static_cast<size_t>(f), r.levels.size() - 2);
            p[k] = glm::mix(skin(r.levels[l][k]), skin(r.levels[l + 1][k]), f - static_cast<float>(l));
        }
        float sum = 0.0f;
        for (size_t k = 0; k < n; ++k) sum += glm::length(p[(k + 1) % n] - p[k]);
        return sum;
    }
    // One substep of the held bands that ride: the cloth below pulls a band down the body, the band's own stretch round the
    // wider body pulls it back, and it moves only while the pull exceeds its grip on the skin (dry friction).
    void rideBands(float h) {
        const auto& C = solver_.distanceConstraints;
        for (RideBand& r : ride_) {
            const size_t n = r.points.size();
            const float top = static_cast<float>(r.levels.size() - 1);
            auto place = [&](size_t k, float drop, Vec3& down) {
                const float f = std::clamp(drop / kRideStep, 0.0f, top);
                const size_t l = std::min(static_cast<size_t>(f), r.levels.size() - 2);
                const Vec3 a = attachmentTarget(r.levels[l][k]), b = attachmentTarget(r.levels[l + 1][k]);
                down = (b - a) / kRideStep;
                return a + (b - a) * (f - static_cast<float>(l));
            };
            auto dropAt = [&](size_t k) { return std::clamp(r.drop[0] * r.shape[k][0] + r.drop[1] * r.shape[k][1] + r.drop[2] * r.shape[k][2], 0.0f, settings_.bandRide.maxDrop); };
            if (!fitting_ && h > 0.0f) {
                std::array<float, 3> pull{{0.0f, 0.0f, 0.0f}}, grip{{0.0f, 0.0f, 0.0f}};
                // The band as a ring: lower down the body is wider, the ring stretches, pushes itself back up, and presses
                // harder on the skin (a tension T round a full turn holds friction * 2 pi * T).
                std::vector<Vec3> at(n), round(n);
                float girth = 0.0f, fitted = 0.0f, cut = 0.0f;
                for (size_t k = 0; k < n; ++k) { Vec3 d; at[k] = place(k, dropAt(k), d); cut += r.length[k]; }
                for (size_t k = 0; k < n; ++k) {
                    round[k] = at[(k + 1) % n] - at[k];
                    const float l = glm::length(round[k]);
                    if (l > 1e-6f) round[k] /= l;
                }
                // Its tension comes from the body under it: a band with ease stands off the skin until the body fills it.
                girth = bodyRound(r, [&](size_t k) { return dropAt(k); });
                fitted = r.firm ? std::max(cut, r.girth) : r.girth;   // both 8 mm off the skin: patterns are cut with that allowance
                const float ring = (r.firm ? settings_.bandRide.firmHoop : settings_.bandRide.hoop) * std::max(girth / fitted - 1.0f, 0.0f);
                r.state = {{girth, fitted, ring}};
                const float hold = settings_.bandRide.grip + settings_.bandRide.friction * 6.2831853f * ring / girth;
                for (size_t k = 0; k < n; ++k) {
                    Vec3 down;
                    place(k, dropAt(k), down);
                    float f = ring * glm::dot(round[k] - round[(k + n - 1) % n], down);
                    for (uint32_t c : r.pulls[k]) {
                        const bool first = std::find(r.points[k].begin(), r.points[k].end(), C[c].p1) != r.points[k].end();
                        const Vec3 d = solver_.positions[first ? C[c].p2 : C[c].p1] - solver_.positions[first ? C[c].p1 : C[c].p2];
                        const float length = glm::length(d);
                        if (length < 1e-6f) continue;
                        // The force the solver really applied this substep (its multiplier): the stretch of a spring times its
                        // stiffness is far more than that while the cloth is moving. Between two held points there is none:
                        // there the ring above counts.
                        const float along = glm::dot(d, down) / length;
                        const bool held = solver_.invMass[C[c].p1] <= 0.0f && solver_.invMass[C[c].p2] <= 0.0f;
                        const float tension = -C[c].lambda / (h * h);
                        if (held || tension <= 0.0f) continue;   // slack cloth does not push
                        f += tension * along;
                    }
                    for (int m = 0; m < 3; ++m) {
                        pull[m] += r.shape[k][m] * f;
                        grip[m] += std::fabs(r.shape[k][m]) * r.length[k] * hold;
                    }
                }
                const float share = std::min(h / kRideAverage, 1.0f);
                for (int m = 0; m < 3; ++m) {
                    pull[m] = r.pull[m] += share * (pull[m] - r.pull[m]);
                    const float over = std::fabs(pull[m]) - grip[m];
                    if (over <= 0.0f) continue;
                    // Slides faster the more the pull exceeds the grip. The stiffness of the band itself must not slow it
                    // down: the cloth that pulls gives with it.
                    const float move = std::min(settings_.bandRide.speed * over / std::max(grip[m], 1e-6f), kRideFastest) * h;
                    r.drop[m] = std::clamp(r.drop[m] + (pull[m] > 0.0f ? move : -move), m == 0 ? 0.0f : -settings_.bandRide.maxDrop, settings_.bandRide.maxDrop);
                }
            }
            for (size_t k = 0; k < n; ++k) {
                Vec3 down;
                const Vec3 p = place(k, dropAt(k), down);
                for (uint32_t v : r.points[k]) solver_.positions[v] = solver_.prevPositions[v] = p;
            }
        }
    }
    // FitSettings::bandEvenTension: spreads each closed band along the body's outline by pattern length.
    void evenBand() {
        std::vector<uint32_t> root(solver_.positions.size());
        std::iota(root.begin(), root.end(), 0u);
        auto find = [&](uint32_t v) { while (root[v] != v) v = root[v] = root[root[v]]; return v; };
        std::vector<std::vector<uint32_t>> lines;
        std::vector<uint8_t> in(root.size(), 0);
        std::set<uint32_t> fixed, firm;   // points of bands that do not ride, and of firm ones
        for (const auto& [key, name] : garment_.edgeNames) {
            if (std::find(fitSettings_.bandEdges.begin(), fitSettings_.bandEdges.end(), name) == fitSettings_.bandEdges.end()) continue;
            const auto it = garment_.edgeVertices.find(key);
            if (it == garment_.edgeVertices.end() || it->second.size() < 2) continue;
            lines.push_back(it->second);
            const auto& held = settings_.bandRide.heldEdges;
            if (std::find(held.begin(), held.end(), name) != held.end()) fixed.insert(it->second.begin(), it->second.end());
            const auto& made = settings_.bandRide.firmEdges;
            if (std::find(made.begin(), made.end(), name) != made.end()) firm.insert(it->second.begin(), it->second.end());
            for (uint32_t v : it->second) in[v] = 1;
        }
        for (const auto& s : solver_.sewingConstraints) if (in[s.p1] && in[s.p2]) root[find(s.p1)] = find(s.p2);
        struct Link { uint32_t to; float length; };
        std::map<uint32_t, std::vector<Link>> links;
        for (const auto& l : lines)
            for (size_t k = 1; k < l.size(); ++k) {
                const uint32_t a = find(l[k - 1]), b = find(l[k]);
                const float d = glm::length(garment_.flatMesh.vertices[l[k]] - garment_.flatMesh.vertices[l[k - 1]]);
                if (a != b) { links[a].push_back({b, d}); links[b].push_back({a, d}); }
            }
        std::set<uint32_t> done;
        std::vector<Vec3> moved(root.size());
        for (const auto& [first, unused] : links) {
            if (done.count(first)) continue;
            std::vector<uint32_t> loop;       // points of the band in order, and the pattern length up to each
            std::vector<float> at;
            uint32_t v = first, from = UINT32_MAX;
            float total = 0.0f;
            bool closed = true;
            do {
                done.insert(v);
                const auto& L = links[v];
                if (L.size() != 2) { closed = false; break; }   // open or branching: left as it lies
                loop.push_back(v);
                at.push_back(total);
                const Link next = L[0].to != from ? L[0] : L[1];
                total += next.length;
                from = v;
                v = next.to;
            } while (v != first && loop.size() <= root.size());
            const size_t n = loop.size();
            if (!closed || n < 8) continue;
            std::vector<Vec3> x(n);
            for (size_t k = 0; k < n; ++k) x[k] = solver_.positions[loop[k]];
            // A taut band has a smooth height all round: kinks left by the sewing are averaged over 5 cm each way. What the
            // band climbs is taken off the length it has left to go round.
            std::vector<float> cut(n);
            for (size_t k = 0; k < n; ++k) cut[k] = (k + 1 < n ? at[k + 1] : total) - at[k];
            for (int pass = 0; pass < 3; ++pass) {
                std::vector<float> y(n);
                for (size_t k = 0; k < n; ++k) {
                    float sum = x[k].y, weight = 1.0f, up = 0.0f, down = 0.0f;
                    for (size_t j = 1; j < n / 2; ++j) {
                        up += cut[(k + j - 1) % n];
                        down += cut[(k + n - j) % n];
                        if (up > 0.05f && down > 0.05f) break;
                        if (up <= 0.05f) { sum += x[(k + j) % n].y; weight += 1.0f; }
                        if (down <= 0.05f) { sum += x[(k + n - j) % n].y; weight += 1.0f; }
                    }
                    y[k] = sum / weight;
                }
                for (size_t k = 0; k < n; ++k) x[k].y = y[k];
            }
            total = 0.0f;
            for (size_t k = 0; k < n; ++k) {
                const float climb = x[(k + 1) % n].y - x[k].y;
                at[k] = total;
                total += std::sqrt(std::max(cut[k] * cut[k] - climb * climb, 0.25f * cut[k] * cut[k]));
            }
            spreadRound(x, at, total);
            if (settings_.bandRide.enabled && (settings_.bandRide.particles.empty() || settings_.bandRide.particles[loop.front()]) &&
                std::none_of(fixed.begin(), fixed.end(), [&](uint32_t i) { return std::find(loop.begin(), loop.end(), find(i)) != loop.end(); }))
                addRide(loop, find, x, at, total, std::any_of(firm.begin(), firm.end(), [&](uint32_t i) { return std::find(loop.begin(), loop.end(), find(i)) != loop.end(); }));
            for (size_t k = 0; k < n; ++k) moved[loop[k]] = x[k];
            for (const auto& l : lines) for (uint32_t i : l) if (solver_.invMass[i] > 0.0f && std::find(loop.begin(), loop.end(), find(i)) != loop.end()) solver_.positions[i] = moved[find(i)];
        }
    }

    void bindBand(const std::vector<uint32_t>& band) {
        if (bandSewnTogether_ && !band.empty()) {   // sewn band vertices start from one point, so they are bound at one point
            std::vector<uint8_t> in(solver_.positions.size(), 0);
            for (uint32_t v : band) in[v] = 1;
            for (int pass = 0; pass < 4; ++pass)
                for (const auto& s : solver_.sewingConstraints)
                    if (in[s.p1] && in[s.p2] && solver_.invMass[s.p1] > 0.0f && solver_.invMass[s.p2] > 0.0f)
                        solver_.positions[s.p1] = solver_.positions[s.p2] = 0.5f * (solver_.positions[s.p1] + solver_.positions[s.p2]);
        }
        if (bandEven_ && !band.empty()) evenBand();
        for (uint32_t v : band) {
            if (solver_.invMass[v] <= 0.0f) continue;
            const BodyContact c = collider_->closest(solver_.positions[v]);
            if (!c.found) continue;
            if (framedBand_ || bandEven_) {   // exactly where it lies: moved to its own nearest point again, the tension would be uneven again
                Vec3 T, B, N;
                collider_->surfaceFrame(c.triangle, c.barycentric, T, B, N);
                if (bandEven_ && c.signedDistance < settings_.thickness) solver_.positions[v] = c.point + c.normal * settings_.thickness;   // never in the body
                const Vec3 d = solver_.positions[v] - collider_->surfacePoint(c.triangle, c.barycentric);
                solver_.invMass[v] = 0.0f;
                solver_.velocities[v] = Vec3(0.0f);
                attachments_.push_back({v, c.triangle, c.barycentric, 0.0f, Vec3(glm::dot(d, T), glm::dot(d, B), glm::dot(d, N)), true});
                continue;
            }
            const float offset = std::clamp(c.signedDistance, settings_.thickness, bandMaxOffset_);
            solver_.invMass[v] = 0.0f;
            solver_.velocities[v] = Vec3(0.0f);
            solver_.positions[v] = c.point + c.normal * offset;
            attachments_.push_back({v, c.triangle, c.barycentric, offset});
        }
    }

    // Long-range attachments (ClothSimSettings::tetherLayers): anchors are the particles attached at this point.
    void buildTethers() {
        solver_.tethers.clear();
        if (settings_.tetherLayers.empty() || !sewn_) return;
        const auto& F = garment_.flatMesh.vertices;
        const size_t n = solver_.positions.size();
        auto inLayer = [&](size_t i) {
            const uint8_t l = i < garment_.vertexLayer.size() ? garment_.vertexLayer[i] : 0;
            return std::find(settings_.tetherLayers.begin(), settings_.tetherLayers.end(), l) != settings_.tetherLayers.end();
        };
        std::vector<uint32_t> anchors;
        for (uint32_t i = 0; i < n; ++i) if (solver_.invMass[i] <= 0.0f && inLayer(i)) anchors.push_back(i);
        if (anchors.empty()) return;
        for (uint32_t i = 0; i < n; ++i) {
            if (solver_.invMass[i] <= 0.0f || !inLayer(i)) continue;
            float best = 1e30f; uint32_t a = 0;
            for (uint32_t k : anchors) {
                if (garment_.vertexPanel[k] != garment_.vertexPanel[i]) continue;
                const float d = glm::length(F[k] - F[i]);
                if (d < best) { best = d; a = k; }
            }
            if (best < 1e29f) solver_.tethers.push_back({i, a, best * (1.0f + settings_.tetherSlack)});
        }
    }
public:
    // How far each riding band has dropped, m: mean, and the largest at any of its points.
    std::vector<std::pair<float, float>> bandDrops() const {
        std::vector<std::pair<float, float>> out;
        for (const RideBand& r : ride_) {
            float sum = 0.0f, most = 0.0f;
            for (const auto& q : r.shape) { const float d = std::clamp(r.drop[0] + r.drop[1] * q[1] + r.drop[2] * q[2], 0.0f, settings_.bandRide.maxDrop); sum += d; most = std::max(most, d); }
            out.push_back({sum / static_cast<float>(r.shape.size()), most});
        }
        return out;
    }
    std::vector<std::array<float, 3>> bandPulls() const { std::vector<std::array<float, 3>> out; for (const RideBand& r : ride_) out.push_back(r.pull); return out; }
    // Each riding band: its length round the body now, the length it has before it is stretched (m), and its tension (N).
    std::vector<std::array<float, 3>> bandTension() const { std::vector<std::array<float, 3>> out; for (const RideBand& r : ride_) out.push_back(r.state); return out; }
    size_t tetherCount() const { return solver_.tethers.size(); }
private:

    bool edgeGrainAngles(const SewnGarment& g, const XPBDDistanceConstraintData& c, bool requireSamePanel,
                         float& cosWale, float& sinWale) const {
        const auto& V = g.flatMesh.vertices;
        const auto& UV = g.flatMesh.uvs;
        if (c.p1 >= V.size() || c.p2 >= V.size()) return false;

        Vec2 grainWale = settings_.defaultGrainDirUV;
        if (requireSamePanel) {
            if (settings_.panelGrainDirUV.empty() || g.vertexPanel.empty()) return false;
            if (c.p1 >= g.vertexPanel.size() || c.p2 >= g.vertexPanel.size()) return false;
            const uint32_t p1 = g.vertexPanel[c.p1];
            const uint32_t p2 = g.vertexPanel[c.p2];
            if (p1 != p2 || p1 >= settings_.panelGrainDirUV.size()) return false;
            grainWale = settings_.panelGrainDirUV[p1];
        } else if (!settings_.panelGrainDirUV.empty() && c.p1 < g.vertexPanel.size()) {
            const uint32_t p1 = g.vertexPanel[c.p1];
            if (p1 < settings_.panelGrainDirUV.size() && glm::length(settings_.panelGrainDirUV[p1]) >= 1e-6f) {
                grainWale = settings_.panelGrainDirUV[p1];
            }
        }
        if (glm::length(grainWale) < 1e-6f) return false;
        grainWale = glm::normalize(grainWale);
        const Vec2 grainCourse(-grainWale.y, grainWale.x);

        Vec2 edgeDirUV(0.0f);
        if (UV.size() == V.size()) {
            edgeDirUV = UV[c.p2] - UV[c.p1];
        }
        if (glm::length(edgeDirUV) < 1e-7f) {
            edgeDirUV = Vec2(V[c.p2].x - V[c.p1].x, V[c.p2].z - V[c.p1].z);
        }
        if (glm::length(edgeDirUV) <= 1e-7f) return false;
        edgeDirUV = glm::normalize(edgeDirUV);

        cosWale = std::fabs(glm::dot(edgeDirUV, grainWale));
        sinWale = std::fabs(glm::dot(edgeDirUV, grainCourse));
        return true;
    }

    // Per-triangle materials (ClothSimSettings::materials): re-derives masses, edge compliances and bending compliances
    // from the material of each triangle. No-op without materials, so single-material garments are unchanged.
    void applyTriangleMaterials(const SewnGarment& g) {
        const auto& M = settings_.materials;
        const auto& I = g.flatMesh.indices;
        const size_t nt = I.size() / 3;
        if (M.empty() || g.triangleMaterial.size() != nt) return;
        const auto& V = g.flatMesh.vertices;
        auto mat = [&](size_t t) -> const ClothSimSettings::PhysicalMaterial& { return M[std::min<size_t>(g.triangleMaterial[t], M.size() - 1)]; };
        std::vector<float> mass(V.size(), 0.0f), area(nt, 0.0f);
        std::map<uint64_t, std::vector<size_t>> edgeTris;
        for (size_t t = 0; t < nt; ++t) {
            const uint32_t a = I[3 * t], b = I[3 * t + 1], c = I[3 * t + 2];
            area[t] = 0.5f * glm::length(glm::cross(V[b] - V[a], V[c] - V[a]));
            for (uint32_t v : {a, b, c}) mass[v] += mat(t).density * area[t] / 3.0f;
            edgeTris[XPBDClothSolver::pairKey(a, b)].push_back(t);
            edgeTris[XPBDClothSolver::pairKey(b, c)].push_back(t);
            edgeTris[XPBDClothSolver::pairKey(c, a)].push_back(t);
        }
        for (size_t i = 0; i < V.size(); ++i) solver_.invMass[i] = 1.0f / std::max(mass[i], 1e-6f);
        for (auto& c : solver_.distanceConstraints) {
            const auto it = edgeTris.find(XPBDClothSolver::pairKey(c.p1, c.p2));
            if (it == edgeTris.end()) continue;
            float cosWale = 0.70710678f, sinWale = 0.70710678f;
            if (!edgeGrainAngles(g, c, false, cosWale, sinWale)) {
                if (c.orientation == ConstraintOrientation::WARP) { cosWale = 1.0f; sinWale = 0.0f; }
                else if (c.orientation == ConstraintOrientation::WEFT) { cosWale = 0.0f; sinWale = 1.0f; }
            }
            float ka = 0.0f;
            float kwA = 0.0f, kfA = 0.0f, ksA = 0.0f, areaSum = 0.0f;
            bool allowNonlinear = false;
            for (size_t t : it->second) {
                const auto& m = mat(t);
                if (m.orthotropic || !m.waleCurve.empty() || !m.courseCurve.empty()) {
                    allowNonlinear = true;
                }
                areaSum += area[t];
                if (m.orthotropic) {
                    const float kShear = (m.shearStiffness > 0.0f) ? m.shearStiffness :
                        0.5f * (m.stretchWale + m.stretchCourse);
                    const float stretchK = blendOrthotropicStretchStiffness(
                        cosWale, sinWale, m.stretchWale, m.stretchCourse, kShear);
                    ka += stretchK * area[t];
                    kwA += m.stretchWale * area[t];
                    kfA += m.stretchCourse * area[t];
                    ksA += kShear * area[t];
                } else {
                    ka += m.stretchStiffness * area[t];
                    kwA += m.stretchStiffness * area[t];
                    kfA += m.stretchStiffness * area[t];
                    ksA += m.stretchStiffness * area[t];
                }
            }
            c.allowNonlinearCurve = allowNonlinear;
            c.cosWarp = cosWale;
            c.sinWarp = sinWale;
            if (areaSum > 1e-12f) {
                c.linearWarpK = kwA / areaSum;
                c.linearWeftK = kfA / areaSum;
                c.linearShearK = ksA / areaSum;
            }
            if (ka > 1e-12f) c.compliance = c.restLength * c.restLength / ka;
        }
        for (auto& c : solver_.bendingConstraints) {
            const auto it = edgeTris.find(XPBDClothSolver::pairKey(c.p1, c.p2));
            if (it == edgeTris.end() || it->second.empty()) continue;
            float b = 0.0f;
            for (size_t t : it->second) {
                const auto& m = mat(t);
                if (m.orthotropic) {
                    b += (c.p3 != c.p4) ? 0.5f * (m.bendingWale + m.bendingCourse) : m.bendingWale;
                } else {
                    b += m.bendingStiffness;
                }
            }
            b /= static_cast<float>(it->second.size());
            // initFromPhysicalProperties used settings_.bendingStiffness: compliance scales with 1 / B.
            if (b > 0.0f) c.compliance *= settings_.bendingStiffness / b;
        }
    }

    // ClothSimSettings::triangleMembrane. Triangles at a gathered stitch line keep their springs: their edge there is shorter than
    // the cloth it is cut from, which one flat triangle cannot say.
    void buildMembranes(const SewnGarment& g) {
        solver_.membranes.clear();
        solver_.springActive.clear();
        const auto& V = g.flatMesh.vertices;
        const auto& I = g.flatMesh.indices;
        if (!settings_.waleCurve.empty() || !settings_.courseCurve.empty()) return;
        for (const auto& m : settings_.materials) if (!m.waleCurve.empty() || !m.courseCurve.empty()) return;
        std::set<uint64_t> gathered, springs;
        for (const auto& e : g.gathered) gathered.insert(XPBDClothSolver::pairKey(e.a, e.b));
        std::vector<XPBDMembraneData> made;
        for (size_t t = 0; 3 * t + 2 < I.size(); ++t) {
            const std::array<uint32_t, 3> v{I[3 * t], I[3 * t + 1], I[3 * t + 2]};
            Vec2 grain = settings_.defaultGrainDirUV;
            const uint32_t panel = v[0] < g.vertexPanel.size() ? g.vertexPanel[v[0]] : 0;
            if (panel < settings_.panelGrainDirUV.size() && glm::length(settings_.panelGrainDirUV[panel]) >= 1e-6f) grain = settings_.panelGrainDirUV[panel];
            float warp = settings_.stretchStiffness, weft = warp, shear = ClothSimSettings::kUnstatedShear * warp;
            const auto stated = [&](const auto& m) {
                if (m.orthotropic) { warp = m.stretchWale; weft = m.stretchCourse; shear = m.shearStiffness > 0.0f ? m.shearStiffness : ClothSimSettings::kUnstatedShear * 0.5f * (warp + weft); }
                else { warp = weft = m.stretchStiffness; shear = ClothSimSettings::kUnstatedShear * warp; }
            };
            if (settings_.materials.empty()) stated(settings_);
            else stated(settings_.materials[std::min<size_t>(t < g.triangleMaterial.size() ? g.triangleMaterial[t] : 0, settings_.materials.size() - 1)]);
            bool drawn = false;
            for (int k = 0; k < 3; ++k) drawn = drawn || gathered.count(XPBDClothSolver::pairKey(v[k], v[(k + 1) % 3]));
            XPBDMembraneData m;
            if (!drawn && membrane::make(v, {Vec2(V[v[0]]), Vec2(V[v[1]]), Vec2(V[v[2]])}, grain, warp, weft, shear, m)) made.push_back(m);
            else for (int k = 0; k < 3; ++k) springs.insert(XPBDClothSolver::pairKey(v[k], v[(k + 1) % 3]));
        }
        if (made.empty()) return;
        solver_.membranes = std::move(made);
        solver_.springActive.reserve(solver_.distanceConstraints.size());
        for (const auto& c : solver_.distanceConstraints) solver_.springActive.push_back(springs.count(XPBDClothSolver::pairKey(c.p1, c.p2)) ? 1 : 0);
    }

    // Maps local panel grainlines onto edge constraint orientations and updates linear orthotropic blend compliance.
    void applyPanelGrains(const SewnGarment& g) {
        if (settings_.panelGrainDirUV.empty() || g.vertexPanel.empty()) return;

        for (auto& c : solver_.distanceConstraints) {
            float cosWale = 0.0f, sinWale = 0.0f;
            if (!edgeGrainAngles(g, c, true, cosWale, sinWale)) continue;

            if (cosWale >= 0.92388f) {
                c.orientation = ConstraintOrientation::WARP; // wale
            } else if (sinWale >= 0.92388f) {
                c.orientation = ConstraintOrientation::WEFT; // course
            } else {
                c.orientation = ConstraintOrientation::SHEAR;
            }

            if (settings_.materials.empty() && settings_.orthotropic) {
                const float kShear = (settings_.shearStiffness > 0.0f) ? settings_.shearStiffness :
                    0.5f * (settings_.stretchWale + settings_.stretchCourse);
                const float stretchK = blendOrthotropicStretchStiffness(
                    cosWale, sinWale, settings_.stretchWale, settings_.stretchCourse, kShear);
                c.cosWarp = cosWale;
                c.sinWarp = sinWale;
                c.linearWarpK = settings_.stretchWale;
                c.linearWeftK = settings_.stretchCourse;
                c.linearShearK = kShear;
                if (stretchK > 0.0f && c.tributaryArea > 1e-9f) {
                    c.compliance = (c.restLength * c.restLength) / (stretchK * c.tributaryArea);
                }
            }
        }
    }

    // Arranged vertices inside (or too close to) the body are marched along the garment's own outward normal until
    // they are clear. Projecting to the nearest body surface instead can push a vertex out of the wrong side of a
    // thin part (e.g. into the gap between the thighs).
    size_t resolveInitialPenetration(const std::vector<Vec3>* outward = nullptr) {
        size_t resolved = 0;
        const float clearance = 2.0f * settings_.thickness;
        for (size_t i = 0; i < solver_.positions.size(); ++i) {
            if (solver_.invMass[i] <= 0.0f) continue;
            if (i < garment_.settled.size() && garment_.settled[i]) continue;   // already fitted (outfit layers)
            BodyContact c = collider_->closest(solver_.positions[i]);
            if (!c.found || c.signedDistance >= clearance) continue;
            Vec3 dir = outward && i < outward->size() ? (*outward)[i] : c.normal;
            if (glm::length(dir) < 1e-6f) dir = c.normal;
            dir = glm::normalize(dir);
            Vec3 p = solver_.positions[i];
            for (int k = 0; k < 40 && (!c.found || c.signedDistance < clearance); ++k) {
                p += dir * 0.01f;
                c = collider_->closest(p);
            }
            solver_.positions[i] = p;
            solver_.prevPositions[i] = p;
            ++resolved;
        }
        return resolved;
    }

    // Tacking thread (SewnGarment::basting): temporary sewing constraints behind the real ones, so cutting is a resize.
    // Garments already fitted in an earlier stage are left alone.
    void addBasting() {
        cutBasting();
        if (!sewn_ || garment_.basting.empty()) return;
        bastingBegin_ = solver_.sewingConstraints.size();
        for (const SewingPair& p : garment_.basting) {
            if (p.a < garment_.settled.size() && garment_.settled[p.a]) continue;
            solver_.addSewingConstraint(p.a, p.b);
            seamInitialGap_.push_back(solver_.sewingConstraints.back().restDistance);
        }
    }
    // Holds SewnGarment::hangers exactly where they lie. Vertices already held are skipped.
    void hang(bool settledOnly) {
        std::vector<uint32_t> v;
        for (uint32_t h : garment_.hangers) if (!settledOnly || (h < garment_.settled.size() && garment_.settled[h])) v.push_back(h);
        const bool framed = framedBand_;
        framedBand_ = true;
        if (!v.empty()) bindBand(v);
        framedBand_ = framed;
    }
    void cutBasting() {
        if (bastingBegin_ == SIZE_MAX) return;
        solver_.sewingConstraints.resize(bastingBegin_);
        seamInitialGap_.resize(bastingBegin_);
        solver_.resetWarmStart();
        bastingBegin_ = SIZE_MAX;
    }

    void seamGapStats(float& mx, float& mean) const {
        mx = 0.0f; mean = 0.0f;
        for (const auto& c : solver_.sewingConstraints) {
            const float g = glm::length(solver_.positions[c.p1] - solver_.positions[c.p2]);
            mx = std::max(mx, g); mean += g;
        }
        if (!solver_.sewingConstraints.empty()) mean /= static_cast<float>(solver_.sewingConstraints.size());
    }

    bool allFinite() const {
        for (const auto& p : solver_.positions) if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) return false;
        return true;
    }

    void syncRenderMesh() {
        renderMesh_.vertices = solver_.positions;
        renderMesh_.computeNormals();
    }

    XPBDClothSolver solver_;
    DeformableBodyCollider* collider_ = nullptr;
    DeformableBodyCollider::ArmSideRule armSide_;
    std::vector<BodyClothTriangleContact> triContacts_;   // one per enabled ClothSimSettings::bodyTriangleGroups entry
    int interpolatedSubstep_ = -1;                       // substep whose body pose the detection hook already set
    static constexpr float kTriContactMargin = 0.005f;   // predictive search margin (about a hand's motion per substep)
    BodyClothTriangleContactStats triContactFrame_;
    std::vector<char> triReproject_, contactReproject_;
    std::vector<Vec3> beforeContact_, beforeContactPrev_, pushed_;
    std::vector<char> followerMask_;   // kinematicFollowersInContacts: the follower particles
    std::vector<float> triFollowerStep_;   // per triContacts_ entry: maxStep in the follower pass
    std::vector<float> followerW_;     // invMass with followers at 1 (contact weights)
    ClothSimSettings settings_;
    SewnGarment garment_;
    GarmentMesh renderMesh_;
    std::vector<Attachment> attachments_;
    bool bandSewnTogether_ = false;
    bool bandEven_ = false;
    std::vector<float> seamInitialGap_;
    size_t bastingBegin_ = SIZE_MAX;
    std::vector<std::pair<size_t, float>> seamHinges_;   // bending constraint index, compliance once the seams are closed
    std::vector<uint32_t> bandTargets_;
    float bandPull_ = 0.0f;
    float bandMaxOffset_ = 0.03f;
    bool framedBand_ = false;
    float contactSubstep_ = 0.0f;
    std::vector<SewnGarment::ClothPointAttachment> clothFollow_;   // kinematic cloth attachments
    ClothTriangleCollision collision_;
    ClothCollisionStats collisionStats_;
    ClothCrossingGuard guard_;
    ClothCrossingGuardStats guardStats_;
    std::vector<Vec3> guardStart_;
    // Of the body offset: cloth nearer to the skin than this is not held back by other cloth. Of -0.25, 0.5 and 0.8, measured on
    // three outfits (CLOTH_CROSSING_GUARD.md), 0.5 left the fewest crossings.
    static constexpr float kGuardDepth = 0.5f;
    size_t collisionExemptAtSetup_ = 0;
    std::vector<std::array<uint32_t, 3>> layerTris_;
    std::unordered_map<int64_t, std::vector<uint32_t>> layerGrid_;
    FitSettings fitSettings_;
    FitReport fitReport_;
    std::vector<uint32_t> fitBand_;
    std::vector<RideBand> ride_;
    std::vector<Vec3> pull_;
    std::vector<float> inertia_, pressure_, stitchPressure_;
    static constexpr float kRideStep = 0.01f;
    static constexpr float kLegApart = 0.002f;       // m, half of what lies between the cloth of the two legs
    static constexpr float kRideAverage = 0.05f;   // s
    static constexpr float kRideFastest = 0.5f;    // m/s
    std::vector<float> adjustedFriction_;
    std::vector<std::vector<uint32_t>> stitches_;
    std::vector<const std::vector<uint32_t>*> closedStitches_;
    Vec3 fitGravity_{0.0f, -9.81f, 0.0f};
    int fitStep_ = 0;
    double fitMilliseconds_ = 0.0;
    ProjectionStats frameProjection_;
    size_t initialPenetrationsResolved_ = 0;
    size_t clusterPairsAdded_ = 0;
    DeformableBodyCollider::ProjectionCache projectionCache_;   // warm-start / restriction (performance only)
    std::vector<char> reprojectMask_;
    float lastDt_ = 1.0f / 60.0f;
    bool sewn_ = false;
    bool fitting_ = false;
};

} // namespace clo3d
