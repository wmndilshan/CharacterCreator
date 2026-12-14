#pragma once
// Necklace: a simulated linked chain (ACCESSORIES_ARCHITECTURE.md, "Necklace"; sources in ACCESSORIES_RESEARCH.md).
//
// Representation (Linked category). The chain is a CLOSED loop of particles, one per link joint, joined by inextensible distance
// constraints; the optional pendant is one more particle hung from the front-most link by its bail. Nothing is pinned: the loop is held
// only by contact with the neck, trapezius and chest, so it slides and swings with the body. Two representations were compared
// (ACCESSORIES_ARCHITECTURE.md): (1) a procedural curve following a controlled drape path, which cannot respond to motion, and (2) this
// particle chain. (2) is used. A full rigid-link (6-DOF per link) simulation is not built: the links of a fine chain are much shorter
// than the radius of curvature of its drape, so a point chain with exact length constraints keeps the same shape; links are drawn as
// instanced tori oriented along consecutive particles (alternating 90 deg, as in a cable chain).
//
// Dynamics: position-based (Mueller et al. 2007) with sub-steps; Gauss-Seidel distance projection alternating sweep direction; body
// contact by closest-point push-out against the deforming body (DeformableBodyCollider, interpolated per sub-step) with a tangential
// friction factor on contact. Constants are ESTIMATED (chosen for stability, not measured from a real chain); the chain's mass and
// stiffness are not physically calibrated.
//
// Fit: the loop starts as a horizontal ellipse of the chain's length around the neck, above the neck base, and settles under gravity on
// the bind-pose body for `settleSeconds`. The settled state is the fitted state.
#include "AccessoryAnchors.h"
#include "AccessoryInstance.h"

namespace clo3d {

enum class NecklaceStyle : uint8_t { Chain = 0, Beaded };
inline const char* necklaceStyleKey(NecklaceStyle s) { return s == NecklaceStyle::Beaded ? "beaded" : "chain"; }
inline NecklaceStyle necklaceStyleFromKey(const std::string& k) { return k == "beaded" ? NecklaceStyle::Beaded : NecklaceStyle::Chain; }

struct NecklaceParams {
    NecklaceStyle style = NecklaceStyle::Chain;
    float length = 0.457f;          // 18 in, "princess" (length charts: 17-19 in)
    float linkPitch = 0.006f;       // centre-to-centre spacing of the simulated joints
    float wireRadius = 0.0006f;     // chain wire (beads: bead radius = 2.5x)
    float clearance = 0.0008f;
    bool pendant = true;
    float pendantSize = 0.014f;
    float bailLength = 0.006f;
    float settleSeconds = 2.0f;
    int substeps = 16;              // measured: 8 sub-steps let the chain tunnel 17 mm into the neck in the jump clip, 16 about 6.5 mm
    int iterations = 80;            // Gauss-Seidel sweeps per sub-step; link strain falls with iterations (13.6 % at 12, 1.5 % at 100, walk)
    float damping = 0.02f;          // velocity fraction removed per sub-step
    float friction = 0.4f;          // tangential velocity fraction removed on contact
    // Contact neighbourhood: body triangles within this distance of the Neck joint (bind space) form the chain's collider; 0 = the whole
    // neck/torso segments. Smaller collider = cheaper refit per sub-step. test_accessory_motion measures the chain's closest approach
    // to this boundary and its penetration against the FULL region.
    float contactRadius = 0.22f;
    bool operator==(const NecklaceParams&) const = default;

    std::string validate() const {
        auto in = [](float v, float lo, float hi) { return std::isfinite(v) && v >= lo && v <= hi; };
        if (!in(length, 0.38f, 0.90f)) return "length outside 38-90 cm";
        if (!in(linkPitch, 0.003f, 0.015f)) return "link pitch outside 3-15 mm";
        if (!in(wireRadius, 0.0002f, 0.0025f) || wireRadius * (style == NecklaceStyle::Beaded ? 5.0f : 2.0f) > linkPitch) return "wire radius out of range for the pitch";
        if (!in(clearance, 0.0f, 0.004f)) return "clearance out of range";
        if (!in(pendantSize, 0.004f, 0.04f) || !in(bailLength, 0.002f, 0.02f)) return "pendant size out of range";
        if (!in(settleSeconds, 0.2f, 10.0f) || substeps < 1 || substeps > 64 || iterations < 1 || iterations > 100) return "solver settings out of range";
        if (!in(damping, 0.0f, 0.5f) || !in(friction, 0.0f, 1.0f)) return "damping or friction out of range";
        if (!(contactRadius == 0.0f || in(contactRadius, 0.12f, 0.6f))) return "contact radius outside 120-600 mm";
        return {};
    }
};

struct NecklaceChain {
    std::vector<Vec3> x, prev;      // particles: [0, n) chain loop, [n] pendant (if any)
    size_t links = 0;
    float rest = 0.0f;              // link spacing
    float pendantRest = 0.0f;
    size_t bailLink = 0;
    bool hasPendant = false;
    float radius = 0.0f;            // contact radius of a link
    float pendantRadius = 0.0f;

    struct StepStats { float minClearance = 1e9f; size_t contacts = 0; };

    // One frame of dt seconds against `body` (whose update() for this frame has already been called).
    StepStats step(BodyRegion& body, const NecklaceParams& p, float dt) {
        StepStats st;
        const int S = p.substeps;
        const float h = dt / S;
        const Vec3 gravity(0.0f, -9.81f, 0.0f);
        const size_t n = x.size();
        for (int s = 0; s < S; ++s) {
            body.setInterpolation(static_cast<float>(s + 1) / S);
            std::vector<Vec3> start = x;
            for (size_t i = 0; i < n; ++i) {
                const Vec3 v = (x[i] - prev[i]) * (1.0f - p.damping);
                prev[i] = x[i];
                x[i] += v + gravity * h * h;
            }
            // Contact, then the length constraints LAST (one body query per particle per sub-step). Ending on contact let push-outs
            // to opposite surfaces (chin and chest, both sides of the neck) tear links apart (measured: strain 10-330 %); ending on the
            // constraints keeps links whole, and any remaining contact error shows up as measured penetration instead.
            collide(body, p, start, st, s + 1 == S);
            for (int it = 0; it < p.iterations; ++it) {
                const bool forward = (it & 1) == 0;
                for (size_t k = 0; k < links; ++k) {
                    const size_t i = forward ? k : links - 1 - k, j = (i + 1) % links;
                    project(x[i], x[j], rest, 0.5f, 0.5f);
                }
                if (hasPendant) project(x[bailLink], x[links], pendantRest, 0.1f, 0.9f);   // heavier pendant, lighter link
            }
        }
        return st;
    }

    static void project(Vec3& a, Vec3& b, float rest, float wa, float wb) {
        const Vec3 d = b - a;
        const float L = glm::length(d);
        if (L < 1e-9f) return;
        const Vec3 corr = d * ((L - rest) / L);
        a += corr * wa;
        b -= corr * wb;
    }

    void collide(BodyRegion& body, const NecklaceParams& p, const std::vector<Vec3>& start, StepStats& st, bool record) {
        for (size_t i = 0; i < x.size(); ++i) {
            const float r = (hasPendant && i == links ? pendantRadius : radius) + p.clearance;
            const BodyContact c = body.closest(x[i]);
            if (!c.found) continue;
            if (record) st.minClearance = std::min(st.minClearance, c.signedDistance - (r - p.clearance));
            if (c.signedDistance >= r) continue;
            const Vec3 nrm = glm::normalize(c.normal);
            x[i] += nrm * (r - c.signedDistance);
            // Friction: remove part of the tangential motion this sub-step.
            const Vec3 moved = x[i] - start[i];
            const Vec3 tangential = moved - nrm * glm::dot(moved, nrm);
            x[i] -= tangential * p.friction;
            if (record) st.contacts++;
        }
    }

    float chainStrain() const {
        float m = 0.0f;
        for (size_t i = 0; i < links; ++i) m = std::max(m, std::abs(glm::length(x[(i + 1) % links] - x[i]) - rest) / rest);
        return m;
    }
    float bailStrain() const { return hasPendant ? std::abs(glm::length(x[links] - x[bailLink]) - pendantRest) / pendantRest : 0.0f; }
    float maxStrain() const { return std::max(chainStrain(), bailStrain()); }
    bool finite() const { for (const Vec3& q : x) if (!std::isfinite(q.x) || !std::isfinite(q.y) || !std::isfinite(q.z)) return false; return true; }
};

class NecklaceFactory {
public:
    // Neck, head and torso only. The upper arms (L/R_Shoulder segments) are excluded: a neck chain does not rest on them, and leaving the
    // T-pose they sweep through the chain, trapping links on the wrong side of a thin limb (measured: link strain up to 520 %).
    static std::vector<int> contactJoints() { return {kNeck, kHead, kSpine3, kSpine2, kLeftCollar, kRightCollar}; }

    // Builds the chain, settles it on the bind pose and returns the assembly (parts filled by updateMeshes()).
    static AccessoryAssembly build(const NecklaceParams& p, const GarmentMesh& bind, const CharacterRig& rig, NecklaceChain& chain,
                                   const AccessoryMaterialSlot& metal, const AccessoryMaterialSlot& pendantMat) {
        AccessoryAssembly A;
        A.kind = AccessoryKind::Necklace;
        if (const std::string e = p.validate(); !e.empty()) { A.error = "necklace: " + e; return A; }
        BodyRegion body;
        A.contactJoints = contactJoints();
        A.contactCentre = rig.restJoints[kNeck];
        A.contactRadius = p.contactRadius;
        if (!body.build(bind, rig, A.contactJoints, A.contactCentre, A.contactRadius)) { A.error = "necklace: no neck surface"; return A; }
        const Vec3 neck = rig.restJoints[kNeck];
        // Start: horizontal ellipse of the chain's length, 4 cm above the Neck joint, centred on the neck section there.
        const float y0 = neck.y + 0.04f;
        const PlaneSection sec = sectionSurface(bind.vertices, bind.indices, Vec3(0.0f, y0, neck.z), Vec3(0, 1, 0), 0.15f, segmentTriangleMask(bind, rig, {kNeck, kHead}));
        const SectionLoop* loop = nearestLoop(sec, Vec3(0.0f, y0, neck.z));
        if (!loop) { A.error = "necklace: no neck section"; return A; }
        const Vec3 c = loop->centroid;
        chain = NecklaceChain{};
        chain.links = static_cast<size_t>(std::round(p.length / p.linkPitch));
        chain.rest = p.length / static_cast<float>(chain.links);
        chain.radius = p.style == NecklaceStyle::Beaded ? 2.5f * p.wireRadius : 2.0f * p.wireRadius;
        const float R = p.length / (2.0f * accessory_geometry::kPi);
        for (size_t i = 0; i < chain.links; ++i) {
            const float a = 2.0f * accessory_geometry::kPi * i / chain.links;   // i = 0 at the front (+Z)
            chain.x.push_back(c + Vec3(R * std::sin(a), 0.0f, R * std::cos(a)));
        }
        if (p.pendant) {
            chain.hasPendant = true;
            chain.bailLink = 0;
            chain.pendantRest = p.bailLength + 0.5f * p.pendantSize;
            chain.pendantRadius = 0.25f * p.pendantSize;
            chain.x.push_back(chain.x[0] + Vec3(0.0f, -chain.pendantRest, 0.0f));
        }
        chain.prev = chain.x;
        body.update(bind.vertices);
        const float dt = 1.0f / 60.0f;
        NecklaceChain::StepStats st;
        for (int f = 0; f < static_cast<int>(p.settleSeconds / dt); ++f) st = chain.step(body, p, dt);
        chain.prev = chain.x;   // at rest
        // Measurements of the settled (fitted) state.
        float lowY = 1e9f, frontZ = -1e9f;
        for (size_t i = 0; i < chain.links; ++i) { lowY = std::min(lowY, chain.x[i].y); frontZ = std::max(frontZ, chain.x[i].z); }
        A.fit = {{"links", static_cast<float>(chain.links), ""}, {"link_spacing", chain.rest, "m"}, {"settled_strain", chain.maxStrain(), ""},
                 {"settled_min_clearance", st.minClearance, "m"}, {"drop_below_neck_joint", neck.y - lowY, "m"}, {"front_z", frontZ, "m"},
                 {"settled_contacts", static_cast<float>(st.contacts), ""}};
        if (!chain.finite()) { A.error = "necklace: settling diverged"; return A; }
        A.parts.push_back(AccessoryPart{"chain"});
        A.parts.back().binding = AccessoryBinding::Simulated;
        A.parts.back().material = metal;
        if (chain.hasPendant) {
            A.parts.push_back(AccessoryPart{"pendant"});
            A.parts.back().binding = AccessoryBinding::Simulated;
            A.parts.back().material = pendantMat;
        }
        updateMeshes(A, chain, p);
        for (AccessoryPart& q : A.parts) q.bind = q.posed;
        // The rigid frame is unused by a simulated part; it carries the neck's weights for anything attached later.
        A.frame.originBind = c;
        A.frame.weights = body.transferWeights(rig, c);
        A.ok = true;
        return A;
    }

    // Link and pendant meshes from the particle state (render geometry; the contact model is the particles).
    static void updateMeshes(AccessoryAssembly& A, const NecklaceChain& chain, const NecklaceParams& p) {
        namespace g = accessory_geometry;
        AccessoryPart* links = A.part("chain");
        if (!links) return;
        GarmentMesh& m = links->posed;
        m = GarmentMesh{};
        const size_t n = chain.links;
        GarmentMesh link_;
        {
            if (p.style == NecklaceStyle::Beaded) link_ = g::ellipsoid(Vec3(2.5f * p.wireRadius), 10, 6);
            else {
                // Oval link: long axis along the chain, overlapping its neighbours by the wire diameter.
                const float a = 0.5f * p.linkPitch + 1.5f * p.wireRadius, b = 0.5f * a;
                std::vector<Vec3> path;
                for (const Vec2& q : g::superellipse(b, a, 2.0f, 14)) path.push_back(Vec3(q.x, 0.0f, q.y));   // in the xz plane, long axis z
                link_ = g::sweep(path, g::circleProfile(p.wireRadius, 6), true, Vec3(0, 1, 0), true);
            }
        }
        for (size_t i = 0; i < n; ++i) {
            const Vec3 a = chain.x[i], b = chain.x[(i + 1) % n];
            const Vec3 z = glm::normalize(b - a + Vec3(1e-9f));
            Vec3 ref = std::abs(z.y) < 0.9f ? Vec3(0, 1, 0) : Vec3(1, 0, 0);
            Vec3 x = glm::normalize(glm::cross(ref, z));
            Vec3 y = glm::cross(z, x);
            if (i & 1) { const Vec3 t = x; x = y; y = -t; }   // alternate link planes: a 90 deg turn (a swap would mirror the link)
            const Vec3 mid = 0.5f * (a + b);
            const uint32_t base = static_cast<uint32_t>(m.vertices.size());
            for (const Vec3& v : link_.vertices) m.vertices.push_back(mid + x * v.x + y * v.y + z * v.z);
            m.uvs.insert(m.uvs.end(), link_.uvs.begin(), link_.uvs.end());
            for (uint32_t k : link_.indices) m.indices.push_back(base + k);
        }
        m.computeNormals();
        if (AccessoryPart* pend = A.part("pendant"); pend && chain.hasPendant) {
            // Teardrop-like pendant: flattened ellipsoid hanging along bail -> pendant, facing forward (+Z turned to the hang plane).
            const Vec3 top = chain.x[chain.bailLink], c = chain.x[chain.links];
            const Vec3 down = glm::normalize(c - top + Vec3(0, -1e-9f, 0));
            Vec3 fwd = Vec3(0, 0, 1) - down * glm::dot(Vec3(0, 0, 1), down);
            fwd = glm::length(fwd) > 1e-4f ? glm::normalize(fwd) : Vec3(1, 0, 0);
            const Vec3 side = glm::cross(down, fwd);
            GarmentMesh e = g::ellipsoid(Vec3(0.35f * p.pendantSize, 0.5f * p.pendantSize, 0.12f * p.pendantSize), 14, 10);
            GarmentMesh bail = g::sweep({top, glm::mix(top, c, 0.5f), c - down * (0.45f * p.pendantSize)}, g::circleProfile(p.wireRadius, 6), false, fwd);
            for (Vec3& v : e.vertices) v = c + side * v.x - down * v.y + fwd * v.z;
            pend->posed = GarmentMesh{};
            g::appendOriented(pend->posed, std::move(e));
            g::appendOriented(pend->posed, std::move(bail));
            pend->posed.computeNormals();
        }
    }
};

} // namespace clo3d
