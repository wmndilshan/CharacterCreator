#pragma once
// Measures of how footwear sits on the foot and the ground (FOOTWEAR_COLLISION_AND_ATTACHMENT.md). Measurement only:
// nothing here moves anything, and the global body collider, its thresholds and the cloth solver are not involved
// (private colliders over the posed meshes are used). Works in any pose: fit checks pass the bind pose; motion validation
// passes every frame.
//
// Shell queries use DeformableBodyCollider as a generic closest-surface structure; its sign is the interpolated vertex
// normal, so results are meaningful near the surface, which is where contact happens. Closed shells are open at the
// collar, which is why only foot vertices below the collar are tested against them.
#include "FootwearFactory.h"

namespace clo3d {

struct FootwearFootMetrics {
    size_t shellVertices = 0;
    size_t shellInsideFoot = 0;     // shell (and strap) vertices under the leg surface
    float shellInsideDepth = 0.0f;  // metres
    FootwearRegion shellInsideRegion = FootwearRegion::Upper;   // region of the deepest such vertex
    Vec3 shellInsideLocal{0.0f};    // that vertex in the foot's measurement frame, from its bind position (where on the product it is)
    size_t footThroughSole = 0;     // foot vertices below the footbed surface or inside the sole
    float footThroughSoleDepth = 0.0f;
    float soleRemaining = 1e9f;     // smallest distance from a foot vertex to the ground side of the sole: below 0 means out through the bottom
    size_t footOutsideShell = 0;    // closed shoes: foot vertices below the collar found outside the upper
    float footOutsideDepth = 0.0f;
    uint32_t footOutsideVertex = 0;  // body vertex of the deepest one (where on the foot)
    float toePostInside = 0.0f;     // depth of the toe post in the fused toes (expected: SMPL has no toe gap)
    float soleMinY = 0.0f;          // lowest posed sole vertex, world
    float footMinY = 0.0f;          // lowest posed foot vertex, world (bare-foot reference)
    float heelSlip = 0.0f;          // change of the heel-to-footbed distance from the bind pose
    float attachmentDisplacement = 0.0f;   // largest change of a tracked offset between footwear and skin
    float soleTiltDeg = 0.0f;       // angle between the rear sole axis and its bind orientation (informational)
};

// Tracks footwear points against the body surface, to separate "follows the foot" from anything else.
struct FootwearAttachmentTracker {
    struct Anchor { uint32_t partIndex, vertex, bodyVertex; float restDistance; };
    std::vector<Anchor> anchors;
    size_t heelBody = 0, heelVertex = 0;

    void setup(const FootwearFootBuild& f, const GarmentMesh& bindBody, const CharacterRig& rig) {
        anchors.clear();
        std::vector<uint32_t> footVerts;
        const FootMeasurements& m = f.measurements;
        // The skin a footwear point is worn on: the foot, and the shin and calf for straps and rings that go up the leg. Anchoring a calf ring to the
        // nearest foot vertex would measure the knee bending, not the ring moving on the calf.
        const int shin = kSmplParents[m.ankleJoint];
        for (uint32_t i = 0; i < bindBody.vertices.size(); ++i) {
            const int s = rig.vertexSegment[i];
            if (s == m.ankleJoint || s == m.footJoint || s == shin) footVerts.push_back(i);
        }
        for (uint32_t pi = 0; pi < f.parts.size(); ++pi) {
            const FootwearPart& p = f.parts[pi];
            if (p.renderOnly()) continue;
            const size_t step = std::max<size_t>(1, p.bind.vertices.size() / 40);
            for (uint32_t v = 0; v < p.bind.vertices.size(); v += static_cast<uint32_t>(step)) {
                float best = 1e9f; uint32_t b = 0;
                for (uint32_t i : footVerts) {
                    const float d = glm::length(bindBody.vertices[i] - p.posed.vertices[v]);   // `bindBody`: the body in the state the footwear was fitted in
                    if (d < best) { best = d; b = i; }
                }
                anchors.push_back({pi, v, b, best});
            }
        }
    }
    float maxDisplacement(const FootwearFootBuild& f, const std::vector<Vec3>& body) const {
        float out = 0.0f;
        for (const Anchor& a : anchors) out = std::max(out, std::abs(glm::length(f.parts[a.partIndex].posed.vertices[a.vertex] - body[a.bodyVertex]) - a.restDistance));
        return out;
    }
};

class FootwearCollision {
public:
    // Reusable per-foot query structures (built once; refit per pose).
    struct FootQuery {
        DeformableBodyCollider leg;           // this leg below the knee (skinned positions pushed each frame)
        DeformableBodyCollider sole;          // footbed + sole walls
        DeformableBodyCollider upper;         // closed upper (shoes)
        std::vector<GarmentMesh> scratch;
        std::vector<uint32_t> foot;
        bool hasUpper = false;
        std::vector<Vec3> soleVerts, upperVerts;
        std::vector<uint32_t> soleIndices, upperIndices;
        std::vector<char> coveredByShell;   // per body vertex; empty: the whole foot
    };

    static void buildQuery(FootQuery& q, const FootwearFootBuild& f, const GarmentMesh& bindBody, const CharacterRig& rig) {
        const FootMeasurements& m = f.measurements;
        std::vector<char> keep(bindBody.indices.size() / 3, 0);
        for (size_t t = 0; t < keep.size(); ++t) {
            bool in = true;
            for (int k = 0; k < 3 && in; ++k) {
                const int s = rig.vertexSegment[bindBody.indices[3 * t + k]];
                in = s == m.kneeJoint || s == m.ankleJoint || s == m.footJoint;
            }
            keep[t] = in;
        }
        q.leg.build(bindBody, keep);
        q.foot = FootMeasurer::footVertexIndices(rig, m);
        if (f.part(FootwearRegion::HeelCounter) && f.part(FootwearRegion::Collar)) {
            // A closed shoe covers the foot below its collar line only: above it (the instep of a low-cut shoe, the heel above a low counter) the foot
            // is open by design. A foot vertex is covered when it is more than 5 mm below the collar line at the collar point nearest to it in plan
            // (bind pose, foot-local). History (2026-11-10): the first version covered, for low-cut shoes only, the foot ahead of the vamp line; that
            // left the heel counters of the pumps and the Mary Jane unchecked, and for every other shoe the only cut was 5 mm below the ankle joint,
            // above a low collar: the loafer's "foot outside" in Moonwalk and Toe stand (10.9 / 9.7 mm) was a vertex 11 mm above its collar.
            const FootMeasurements flat = FootMeasurer::measure(bindBody, rig, f.side);
            q.coveredByShell.assign(bindBody.vertices.size(), 0);
            std::vector<Vec3> collar;
            if (const FootwearPart* c = f.part(FootwearRegion::Collar)) for (const Vec3& p : c->bind.vertices) collar.push_back(flat.frame.toLocal(p));
            for (uint32_t v : q.foot) {
                const Vec3 l = flat.frame.toLocal(bindBody.vertices[v]);
                float best = 1e9f, lineY = -1e9f;
                for (const Vec3& p : collar) {
                    const float d = (p.x - l.x) * (p.x - l.x) + (p.z - l.z) * (p.z - l.z);
                    if (d < best - 1e-8f) { best = d; lineY = p.y; } else if (d < best + 1e-8f) lineY = std::max(lineY, p.y);
                }
                q.coveredByShell[v] = !collar.empty() && l.y < lineY - 0.005f ? 1 : 0;
            }
        }
        GarmentMesh sole = combined(f, [](FootwearRegion r) { return r == FootwearRegion::Footbed; }, false);
        q.sole.build(sole);
        q.soleIndices = sole.indices;
        GarmentMesh up = combined(f, isClosedShell, false);
        q.hasUpper = !up.indices.empty() && f.part(FootwearRegion::HeelCounter) != nullptr;   // a closed shell only (not a slipper vamp)
        if (q.hasUpper) { q.upper.build(up); q.upperIndices = up.indices; }
    }

    static bool isClosedShell(FootwearRegion r) { return r == FootwearRegion::Upper || r == FootwearRegion::ToeCap || r == FootwearRegion::HeelCounter || r == FootwearRegion::Collar; }

    // One foot in the current pose. `body`: skinned avatar vertices; parts must be posed.
    static FootwearFootMetrics measure(FootQuery& q, const FootwearFootBuild& f, const std::vector<Vec3>& body, const CharacterRig& rig, const PoseEvaluation& eval) {
        (void)rig;
        FootwearFootMetrics out;
        q.leg.update(body);
        q.leg.snapToCurrent();
        // Shell and straps against the leg.
        for (const FootwearPart& p : f.parts) {
            if (p.renderOnly() || footwearRegionIsSole(p.region) && p.region != FootwearRegion::Footbed) continue;
            const bool post = p.region == FootwearRegion::ToePost;
            for (size_t k = 0; k < p.posed.vertices.size(); ++k) {
                const BodyContact c = q.leg.closest(p.posed.vertices[k]);
                if (!post) ++out.shellVertices;
                if (!c.found || c.signedDistance >= 0.0f) continue;
                if (post) { out.toePostInside = std::max(out.toePostInside, -c.signedDistance); continue; }
                ++out.shellInsideFoot;
                if (-c.signedDistance > out.shellInsideDepth) {
                    out.shellInsideDepth = -c.signedDistance; out.shellInsideRegion = p.region;
                    out.shellInsideLocal = f.measurements.frame.toLocal(p.bind.vertices[k]);
                }
            }
        }
        // Foot against the footbed: below it means through the sole.
        refit(q.sole, f, [](FootwearRegion r) { return r == FootwearRegion::Footbed; }, q.soleVerts);
        const bool useUpper = q.hasUpper;
        if (useUpper) refit(q.upper, f, isClosedShell, q.upperVerts);
        const FootMeasurements& m = f.measurements;
        out.footMinY = 1e9f;
        for (uint32_t i : q.foot) {
            const Vec3& v = body[i];
            out.footMinY = std::min(out.footMinY, v.y);
            const BodyContact c = q.sole.closest(v);
            if (c.found && c.signedDistance < 0.0f) {
                ++out.footThroughSole;
                out.footThroughSoleDepth = std::max(out.footThroughSoleDepth, -c.signedDistance);
                // Depth into the sole against the sole's own thickness at that point.
                out.soleRemaining = std::min(out.soleRemaining, soleThicknessAt(f) + c.signedDistance);
            }
            if (useUpper) {
                // Below the collar only: above it the leg leaves the shoe through the opening.
                const Vec3 ankle = eval.jointPositions[m.ankleJoint];
                if (glm::dot(v - ankle, Vec3(eval.global[m.ankleJoint][1])) > -0.005f) continue;
                if (!q.coveredByShell.empty() && !q.coveredByShell[i]) continue;   // a low-cut vamp leaves the top of the foot out by design
                const BodyContact u = q.upper.closest(v);
                // The sign is unreliable near the open collar, so a candidate is confirmed by the generalized winding
                // number over shell + footbed (about 1 inside, about 0 outside, in between under the opening).
                if (u.found && u.signedDistance > 0.0f && windingNumber(v, q) < 0.25f) {
                    ++out.footOutsideShell;
                    if (u.signedDistance > out.footOutsideDepth) { out.footOutsideDepth = u.signedDistance; out.footOutsideVertex = i; }
                }
            }
        }
        out.soleMinY = 1e9f;
        for (const FootwearPart& p : f.parts)
            if (footwearRegionIsSole(p.region)) for (const Vec3& v : p.posed.vertices) out.soleMinY = std::min(out.soleMinY, v.y);
        return out;
    }

    // Thickness of the sole under the foot, footbed to ground (bind pose, smallest over the length).
    static float soleThicknessAt(const FootwearFootBuild& f) {
        const FootwearPart* bed = f.part(FootwearRegion::Footbed);
        const FootwearPart* out = f.part(FootwearRegion::Outsole);
        if (!bed || !out) return 0.0f;
        float top = 1e9f, bottom = 1e9f;
        for (const Vec3& v : bed->bind.vertices) top = std::min(top, v.y);
        for (const Vec3& v : out->bind.vertices) bottom = std::min(bottom, v.y);
        return top - bottom;
    }

    // Generalized winding number of point p over the posed shell and footbed (Jacobson et al. 2013): the summed signed
    // solid angles of the triangles over 4 pi.
    static float windingNumber(const Vec3& p, const FootQuery& q) {
        double total = 0.0;
        auto add = [&](const std::vector<Vec3>& v, const std::vector<uint32_t>& idx) {
            for (size_t t = 0; t + 2 < idx.size(); t += 3) {
                const glm::dvec3 a(v[idx[t]] - p), b(v[idx[t + 1]] - p), c(v[idx[t + 2]] - p);
                const double la = glm::length(a), lb = glm::length(b), lc = glm::length(c);
                const double num = glm::dot(a, glm::cross(b, c));
                const double den = la * lb * lc + glm::dot(a, b) * lc + glm::dot(b, c) * la + glm::dot(c, a) * lb;
                total += 2.0 * std::atan2(num, den);
            }
        };
        add(q.upperVerts, q.upperIndices);
        // The footbed's normal faces INTO the shoe, so as a boundary of the interior it counts negatively.
        double upperTotal = total;
        total = 0.0;
        add(q.soleVerts, q.soleIndices);
        return static_cast<float>((upperTotal - total) / (4.0 * 3.14159265358979));
    }

    // Weld by position and count boundary edges: 0 means watertight.
    static size_t boundaryEdges(const GarmentMesh& mesh, float weld = 1e-5f) {
        // A weld by distance, not by rounding alone: two coincident points on either side of a grid line are the same point.
        std::map<std::array<int64_t, 3>, std::vector<uint32_t>> cells;   // cell -> representatives (mesh indices)
        std::vector<uint32_t> weldId(mesh.vertices.size());
        std::vector<uint32_t> repId(mesh.vertices.size(), 0);
        uint32_t nextId = 0;
        for (size_t i = 0; i < mesh.vertices.size(); ++i) {
            const Vec3& p = mesh.vertices[i];
            const std::array<int64_t, 3> key{static_cast<int64_t>(std::llround(p.x / weld)), static_cast<int64_t>(std::llround(p.y / weld)), static_cast<int64_t>(std::llround(p.z / weld))};
            bool found = false;
            for (int64_t dx = -1; dx <= 1 && !found; ++dx)
                for (int64_t dy = -1; dy <= 1 && !found; ++dy)
                    for (int64_t dz = -1; dz <= 1 && !found; ++dz) {
                        const auto it = cells.find({key[0] + dx, key[1] + dy, key[2] + dz});
                        if (it == cells.end()) continue;
                        for (uint32_t r : it->second)
                            if (glm::length(mesh.vertices[r] - p) <= weld) { weldId[i] = repId[r]; found = true; break; }
                    }
            if (!found) {
                weldId[i] = nextId;
                repId[i] = nextId++;
                cells[key].push_back(static_cast<uint32_t>(i));
            }
        }
        std::map<std::pair<uint32_t, uint32_t>, int> edges;
        for (size_t t = 0; t + 2 < mesh.indices.size(); t += 3) {
            const uint32_t a = weldId[mesh.indices[t]], b = weldId[mesh.indices[t + 1]], c = weldId[mesh.indices[t + 2]];
            if (a == b || b == c || c == a) continue;   // collapsed (welded) triangle
            for (auto [u, v] : {std::pair{a, b}, std::pair{b, c}, std::pair{c, a}}) edges[{std::min(u, v), std::max(u, v)}]++;
        }
        size_t open = 0;
        for (auto& [e, n] : edges) if (n % 2 == 1) ++open;
        return open;
    }

    template <typename Pred>
    static GarmentMesh combined(const FootwearFootBuild& f, Pred&& pred, bool posed) {
        GarmentMesh out;
        for (const FootwearPart& p : f.parts) {
            if (!pred(p.region)) continue;
            const GarmentMesh& src = posed ? p.posed : p.bind;
            const uint32_t base = static_cast<uint32_t>(out.vertices.size());
            out.vertices.insert(out.vertices.end(), src.vertices.begin(), src.vertices.end());
            out.uvs.insert(out.uvs.end(), p.bind.uvs.begin(), p.bind.uvs.end());
            for (uint32_t i : src.indices) out.indices.push_back(base + i);
        }
        out.computeNormals();
        return out;
    }

private:
    template <typename Pred>
    static void refit(DeformableBodyCollider& col, const FootwearFootBuild& f, Pred&& pred, std::vector<Vec3>& scratch) {
        scratch.clear();
        for (const FootwearPart& p : f.parts) if (pred(p.region)) scratch.insert(scratch.end(), p.posed.vertices.begin(), p.posed.vertices.end());
        col.update(scratch);
        col.snapToCurrent();
    }
};

} // namespace clo3d
