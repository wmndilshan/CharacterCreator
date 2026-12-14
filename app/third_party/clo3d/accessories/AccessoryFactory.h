#pragma once
// Builds and runs worn accessories (ACCESSORIES_ARCHITECTURE.md, "Runtime"). A WornAccessory is one built definition on one avatar:
// update() is called once per frame with the current pose evaluation and the skinned body (with pose correctives), after the avatar's
// MotionController has advanced. Rigid and Skinned parts are a pure function of the pose; the necklace is stepped (its state persists).
// Nothing here touches the garment solver, footwear, rendering or the avatar.
#include "AccessoryDefinition.h"
#include <numeric>

namespace clo3d {

struct WornAccessory {
    AccessoryDefinition definition;
    AccessoryAssembly assembly;
    NecklaceChain chain;              // Necklace only
    BodyRegion region;                // contact surface: necklace dynamics, and measurement for every kind
    bool regionValid = false;

    bool ok() const { return assembly.ok; }

    void update(const PoseEvaluation& eval, const std::vector<Vec3>& posedBody, float dt) {
        if (!assembly.ok) return;
        if (definition.kind == AccessoryKind::Necklace) {
            if (regionValid) { region.update(posedBody); chain.step(region, definition.necklace, dt); }
            NecklaceFactory::updateMeshes(assembly, chain, definition.necklace);
            assembly.posedFrame = assembly.frame.pose(eval);
            return;
        }
        assembly.pose(eval, &posedBody);
    }
};

class AccessoryFactory {
public:
    // An outfit, built in fit-priority order (ACCESSORIES_ARCHITECTURE.md, "Layering"): spectacles before the cap, so a cap worn over
    // spectacles can make room for the temples (CapParams temple channel). Each product keeps its own body fit; the only cross-product
    // input is the cap's obstacle set, and its effect is recorded in the cap's fit report (temple_channel_max_extra_ease). Results are
    // returned in the definitions' original order.
    static std::vector<WornAccessory> buildOutfit(const std::vector<AccessoryDefinition>& defs, const GarmentMesh& bind, const CharacterRig& rig) {
        std::vector<WornAccessory> out(defs.size());
        std::vector<size_t> order(defs.size());
        std::iota(order.begin(), order.end(), size_t(0));
        auto priority = [&](size_t i) { return defs[i].kind == AccessoryKind::Cap ? 1 : 0; };
        std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return priority(a) < priority(b); });
        std::vector<Vec3> temples;
        for (size_t i : order) {
            const std::vector<Vec3>* obstacles = defs[i].kind == AccessoryKind::Cap && !temples.empty() ? &temples : nullptr;
            out[i] = build(defs[i], bind, rig, obstacles);
            if (defs[i].kind == AccessoryKind::Spectacles && out[i].ok() && defs[i].visible)
                for (const char* part : {"temples", "hinges", "end_pieces"})
                    if (const AccessoryPart* q = out[i].assembly.part(part)) temples.insert(temples.end(), q->bind.vertices.begin(), q->bind.vertices.end());
        }
        return out;
    }

    static WornAccessory build(const AccessoryDefinition& d, const GarmentMesh& bind, const CharacterRig& rig, const std::vector<Vec3>* obstacles = nullptr) {
        WornAccessory w;
        w.definition = d;
        if (const std::string e = d.validate(); !e.empty()) { w.assembly.error = std::string(accessoryKindKey(d.kind)) + ": " + e; return w; }
        switch (d.kind) {
            case AccessoryKind::Spectacles: w.assembly = SpectaclesFactory::build(d.spectacles, bind, rig, d.primary, d.secondary); break;
            case AccessoryKind::Wristwatch: w.assembly = WristwatchFactory::build(d.watch, d.side, bind, rig, d.primary, d.secondary, d.tertiary); break;
            case AccessoryKind::Ring: w.assembly = RingFactory::build(d.ring, d.side, bind, rig, d.primary, d.secondary); break;
            case AccessoryKind::Necklace: w.assembly = NecklaceFactory::build(d.necklace, bind, rig, w.chain, d.primary, d.secondary); break;
            case AccessoryKind::Cap: w.assembly = CapFactory::build(d.cap, bind, rig, d.primary, d.secondary, obstacles); break;
            case AccessoryKind::Bangle: w.assembly = BangleFactory::build(d.bangle, d.side, bind, rig, d.primary); break;
            default: w.assembly.error = "unknown accessory kind"; return w;
        }
        if (!w.assembly.ok) return w;
        if (!d.placement.identity() && (d.kind == AccessoryKind::Spectacles || d.kind == AccessoryKind::Ring || d.kind == AccessoryKind::Cap || d.kind == AccessoryKind::Bangle)) applyPlacement(w.assembly, d.placement, bind);
        w.regionValid = w.region.build(bind, rig, w.assembly.contactJoints, w.assembly.contactCentre, w.assembly.contactRadius);
        if (w.regionValid) w.region.update(bind.vertices);
        // Fitted state = bind pose.
        PoseEvaluation rest;
        evaluatePose(rig.restJoints, SkeletonPose{}, rest);
        if (d.kind != AccessoryKind::Necklace) w.assembly.pose(rest, &bind.vertices);
        else w.assembly.posedFrame = w.assembly.frame.pose(rest);
        return w;
    }

    static void applyPlacement(AccessoryAssembly& A, const AccessoryPlacement& p, const GarmentMesh& bind) {
        const Vec3 o = A.frame.originBind;
        const Mat4 R = glm::rotate(Mat4(1.0f), glm::radians(p.rotationDeg.z), Vec3(0, 0, 1)) * glm::rotate(Mat4(1.0f), glm::radians(p.rotationDeg.y), Vec3(0, 1, 0)) *
                       glm::rotate(Mat4(1.0f), glm::radians(p.rotationDeg.x), Vec3(1, 0, 0));
        const Mat4 M = glm::translate(Mat4(1.0f), o + p.offset) * R * glm::translate(Mat4(1.0f), -o);
        for (AccessoryPart& q : A.parts) if (q.binding == AccessoryBinding::Rigid) accessory_geometry::transform(q.bind, M);
        for (auto& [name, v] : A.bindPoints) if (name.find("axis") == std::string::npos) v = Vec3(M * Vec4(v, 1.0f));
        // Trackers keep their skin points; their fitted offset is re-taken, so the user's adjustment is the new fitted state, not drift.
        for (SurfaceTracker& t : A.trackers) { t.accessoryBind = Vec3(M * Vec4(t.accessoryBind, 1.0f)); t.offsetBind = t.accessoryBind - t.bodyPoint(bind.vertices); }
        A.fit.push_back({"placement_offset_mm", glm::length(p.offset) * 1000.0f, "mm"});
    }
};

} // namespace clo3d
