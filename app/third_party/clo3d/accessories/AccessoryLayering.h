#pragma once
// Accessory-to-accessory clearance (ACCESSORIES_ARCHITECTURE.md, "Layering"). Measurement only: nothing here moves or deforms an
// accessory. Resolution is done by the products' own parameterised fit (e.g. CapParams::templeChannel), so every geometry change is a
// recorded parameter, not a silent deformation.
//
// Method. Every accessory part is a closed, consistently oriented mesh (AccessoryGeometry validation), so the exact signed distance with
// angle-weighted pseudo-normals (TriangleMeshDistance, Baerentzen & Aanaes 2005) gives a reliable inside test. For each pair of worn
// accessories and each pair of their parts whose bounding boxes come within `nearDistance`, the vertices of one part are queried against
// the other, in both directions. Limitation: two surfaces that cross with no vertex of either inside the other (thin edge-on-edge
// crossings) are not detected; tessellation is fine enough here that a crossing deeper than about one edge length always puts vertices
// inside (edge lengths reported by the geometry tests).
#include "AccessoryFactory.h"
#include "../geometry/TriangleMeshDistance.h"

namespace clo3d {

struct LayerContact {
    std::string accessoryA, partA, accessoryB, partB;
    float depth = 0.0f;           // deepest vertex of A inside B (or B inside A), metres
    size_t vertices = 0;          // penetrating vertices (both directions)
};

struct LayeringReport {
    float minDistance = 1e9f;     // closest approach between different accessories within nearDistance (negative: penetrating)
    float maxDepth = 0.0f;
    std::vector<LayerContact> contacts;   // part pairs with at least one penetrating vertex
    size_t partPairsTested = 0, queries = 0;
    bool clear() const { return contacts.empty(); }
};

class AccessoryLayering {
public:
    static std::string label(const WornAccessory& w) {
        std::string s = accessoryKindKey(w.definition.kind);
        if (w.definition.kind == AccessoryKind::Wristwatch || w.definition.kind == AccessoryKind::Ring || w.definition.kind == AccessoryKind::Bangle) s += std::string("_") + accessorySideKey(w.definition.side);
        return s;
    }

    // Per-frame use: distance structures of Rigid parts are built once in bind space; queries are mapped into the target part's bind
    // frame by the inverse of its accessory's rigid transform (exact for a rigid part). Skinned and simulated parts are rebuilt per call,
    // and only when bounding boxes come within nearDistance.
    class Monitor {
    public:
        LayeringReport measure(const std::vector<const WornAccessory*>& worn, float nearDistance = 0.01f) {
            LayeringReport r;
            for (size_t a = 0; a < worn.size(); ++a)
                for (size_t b = a + 1; b < worn.size(); ++b)
                    for (size_t ia = 0; ia < worn[a]->assembly.parts.size(); ++ia)
                        for (size_t ib = 0; ib < worn[b]->assembly.parts.size(); ++ib) {
                            const AccessoryPart& pa = worn[a]->assembly.parts[ia];
                            const AccessoryPart& pb = worn[b]->assembly.parts[ib];
                            const GarmentMesh& ma = mesh(pa);
                            const GarmentMesh& mb = mesh(pb);
                            if (ma.indices.empty() || mb.indices.empty()) continue;
                            Vec3 la, ha, lb, hb;
                            bounds(ma, la, ha); bounds(mb, lb, hb);
                            if (!overlap(la - nearDistance, ha + nearDistance, lb, hb)) continue;
                            r.partPairsTested++;
                            LayerContact c{label(*worn[a]), pa.name, label(*worn[b]), pb.name};
                            query(*worn[a], pa, a * 1000 + ia, *worn[b], pb, b * 1000 + ib, lb - nearDistance, hb + nearDistance, nearDistance, c, r);
                            query(*worn[b], pb, b * 1000 + ib, *worn[a], pa, a * 1000 + ia, la - nearDistance, ha + nearDistance, nearDistance, c, r);
                            if (c.vertices > 0) r.contacts.push_back(c);
                        }
            return r;
        }
    private:
        void query(const WornAccessory&, const AccessoryPart& q, size_t, const WornAccessory& tw, const AccessoryPart& target, size_t key,
                   const Vec3& lo, const Vec3& hi, float nearDistance, LayerContact& c, LayeringReport& r) {
            const bool rigid = target.binding == AccessoryBinding::Rigid;
            TriangleMeshDistance local;
            const TriangleMeshDistance* d = &local;
            Mat4 toTarget(1.0f);
            if (rigid) {
                auto it = cache_.find(key);
                if (it == cache_.end()) { it = cache_.emplace(key, TriangleMeshDistance()).first; it->second.build(target.bind.vertices, target.bind.indices); }
                d = &it->second;
                toTarget = glm::inverse(tw.assembly.posedFrame);
            } else if (!local.build(mesh(target).vertices, mesh(target).indices)) return;
            for (const Vec3& v : mesh(q).vertices) {
                if (v.x < lo.x || v.y < lo.y || v.z < lo.z || v.x > hi.x || v.y > hi.y || v.z > hi.z) continue;
                const MeshDistanceQuery h = d->query(rigid ? Vec3(toTarget * Vec4(v, 1.0f)) : v, nearDistance);
                r.queries++;
                if (!h.found) continue;
                const float sd = h.hasSign ? static_cast<float>(h.signedDistance) : static_cast<float>(h.distance);
                r.minDistance = std::min(r.minDistance, sd);
                if (sd < 0.0f) { c.vertices++; c.depth = std::max(c.depth, -sd); r.maxDepth = std::max(r.maxDepth, -sd); }
            }
        }
        std::map<size_t, TriangleMeshDistance> cache_;
    };

    // An outfit with layering resolution (fit priority, ACCESSORIES_ARCHITECTURE.md "Layering"):
    //   1. AccessoryFactory::buildOutfit: spectacles before the cap (cap temple channel from the spectacles' temples);
    //   2. a bangle on the same wrist as a watch closer than `minFitClearance` (3 mm: a margin for relative motion; clearing only at fit
    //      still touched by up to 1.70 mm in motion, measured) moves toward the hand in 1 mm steps (at most
    //      `maxBangleShift`) until clear. The shift is a product offset (BangleParams::wristOffset), recorded in the bangle's fit report
    //      ("layering_shift_toward_hand"); the bangle's geometry is otherwise unchanged. If no shift clears it, the bangle keeps its
    //      requested position and the conflict is reported ("layering_unresolved" = 1): nothing is hidden.
    static std::vector<WornAccessory> buildOutfit(const std::vector<AccessoryDefinition>& defs, const GarmentMesh& bind, const CharacterRig& rig,
                                                  float maxBangleShift = 0.010f, float minFitClearance = 0.003f) {
        std::vector<WornAccessory> out = AccessoryFactory::buildOutfit(defs, bind, rig);
        for (size_t b = 0; b < out.size(); ++b) {
            if (defs[b].kind != AccessoryKind::Bangle || !out[b].ok()) continue;
            for (size_t w = 0; w < out.size(); ++w) {
                if (defs[w].kind != AccessoryKind::Wristwatch || defs[w].side != defs[b].side || !out[w].ok()) continue;
                auto enough = [&](const LayeringReport& r) { return r.clear() && r.minDistance >= minFitClearance; };
                if (enough(measure({&out[w], &out[b]}))) continue;
                bool resolved = false;
                for (float shift = 0.001f; shift <= maxBangleShift + 1e-6f; shift += 0.001f) {
                    AccessoryDefinition moved = defs[b];
                    moved.bangle.wristOffset = defs[b].bangle.wristOffset - shift;
                    if (!moved.validate().empty()) break;
                    WornAccessory candidate = AccessoryFactory::build(moved, bind, rig);
                    if (!candidate.ok() || !enough(measure({&out[w], &candidate}))) continue;
                    candidate.assembly.fit.push_back({"layering_shift_toward_hand", shift, "m"});
                    out[b] = std::move(candidate);
                    resolved = true;
                    break;
                }
                if (!resolved) out[b].assembly.fit.push_back({"layering_unresolved", 1.0f, ""});
            }
        }
        return out;
    }

    static LayeringReport measure(const std::vector<const WornAccessory*>& worn, float nearDistance = 0.01f) {
        LayeringReport r;
        for (size_t a = 0; a < worn.size(); ++a)
            for (size_t b = a + 1; b < worn.size(); ++b)
                for (const AccessoryPart& pa : worn[a]->assembly.parts)
                    for (const AccessoryPart& pb : worn[b]->assembly.parts) {
                        const GarmentMesh& ma = mesh(pa);
                        const GarmentMesh& mb = mesh(pb);
                        if (ma.indices.empty() || mb.indices.empty()) continue;
                        Vec3 la, ha, lb, hb;
                        bounds(ma, la, ha); bounds(mb, lb, hb);
                        if (!overlap(la - nearDistance, ha + nearDistance, lb, hb)) continue;
                        r.partPairsTested++;
                        LayerContact c{label(*worn[a]), pa.name, label(*worn[b]), pb.name};
                        probe(ma, mb, lb - nearDistance, hb + nearDistance, nearDistance, c, r);
                        probe(mb, ma, la - nearDistance, ha + nearDistance, nearDistance, c, r);
                        if (c.vertices > 0) r.contacts.push_back(c);
                    }
        return r;
    }

private:
    static const GarmentMesh& mesh(const AccessoryPart& p) { return p.posed.vertices.empty() ? p.bind : p.posed; }
    static void bounds(const GarmentMesh& m, Vec3& lo, Vec3& hi) {
        lo = Vec3(1e9f); hi = Vec3(-1e9f);
        for (const Vec3& v : m.vertices) { lo = glm::min(lo, v); hi = glm::max(hi, v); }
    }
    static bool overlap(const Vec3& la, const Vec3& ha, const Vec3& lb, const Vec3& hb) {
        return la.x <= hb.x && lb.x <= ha.x && la.y <= hb.y && lb.y <= ha.y && la.z <= hb.z && lb.z <= ha.z;
    }
    // Vertices of `q` inside the box, against the closed surface `target`.
    static void probe(const GarmentMesh& q, const GarmentMesh& target, const Vec3& lo, const Vec3& hi, float nearDistance, LayerContact& c, LayeringReport& r) {
        TriangleMeshDistance d;
        if (!d.build(target.vertices, target.indices)) return;
        for (const Vec3& v : q.vertices) {
            if (v.x < lo.x || v.y < lo.y || v.z < lo.z || v.x > hi.x || v.y > hi.y || v.z > hi.z) continue;
            const MeshDistanceQuery h = d.query(v, nearDistance);
            r.queries++;
            if (!h.found) continue;
            const float sd = h.hasSign ? static_cast<float>(h.signedDistance) : static_cast<float>(h.distance);
            r.minDistance = std::min(r.minDistance, sd);
            if (sd < 0.0f) { c.vertices++; c.depth = std::max(c.depth, -sd); r.maxDepth = std::max(r.maxDepth, -sd); }
        }
    }
};

} // namespace clo3d
