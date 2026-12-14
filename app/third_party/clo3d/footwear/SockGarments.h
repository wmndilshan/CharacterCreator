#pragma once
// Socks on the existing cloth pipeline (docs/engineering/SOCK_PATTERN_AND_SIMULATION.md):
//   measured leg/foot sections -> pattern (SockPatternGenerator) -> SewnGarmentBuilder -> GarmentSimulation.
//
// Sections. A station is a plane through the leg or foot; rays in that plane march in from outside until they are within
// the clearance of the actual surface, giving a ring on the body. Stations run down the leg (horizontal planes), around the
// heel (a fan of planes through a pivot at the instep crease) and along the foot (planes across it). The ring's front and
// back points split it into a lateral and a medial half. The half rings form a 3D grid that SockPatternGenerator flattens
// into the panel outline, so the pattern is developed from this foot. A foot's heel is doubly curved, so this development
// has a measured residual strain (SockFootBuild::development) rather than being exact.
//
// Rest state. A foot's heel and toe are doubly curved: flattening leaves +-20 % of local strain whatever the panel layout
// (measured: SockFootBuild::development). Real socks avoid this in manufacture: they are circular-knit to shape, with a turned
// heel pocket, so their natural state is not flat. So the panels give the cut outline, mesh, seams and UVs, while the rest
// geometry passed to the solver (SewnGarment::flatMesh) is the knit's shaped form: the section rings scaled toward their
// centres by the ease. GarmentSimulation takes rest lengths and rest dihedral angles from whatever that mesh is, so no solver
// code changes. planarPattern keeps the flat layout.
//
// Elastic fit. With a negative ease the rest form is smaller than the body (a knit is smaller than the foot it covers), and
// the arrangement places it on the rings, so the knit starts stretched and hugs the body by the same XPBD constraints as any
// garment. Nothing displaces particles to fake compression. The cuff is firmer (per-triangle material) and its top edge is
// bound to the body surface like a waistband; everything below it stays free cloth, so heel, toe and instep deform.
//
// Retention (SockRetention below). Particle-against-body collision cannot hold a closed sock on a foot under motion by itself:
// measured on the Walk clip, the toes pierce the cloth between particles and the whole foot leaves the sock within a second,
// because the toes are a thin wedge, and a particle that crosses their medial axis is projected out of the wrong side. A knit in
// tension barely slips, so each particle keeps an anchor on the skin it was fitted over, with a bounded slip radius. The particle
// is free inside that radius (that is the cloth's motion; test_sock_motion measures it), and it may not cross to the far side of
// its own anchor's surface. Installed through the solver's substep hook; no solver or collider code or threshold changes.
//
// Limitations: XPBD distance constraints are isotropic, so a knit's different stretch along courses and wales is not
// represented; rib structure is shading on a firmer band, not simulated ribs; stiffness values are estimates.
#include "../fitting/BodyColliderSetup.h"
#include "../fitting/GarmentDetails.h"
#include "../fitting/GarmentSimulation.h"
#include "../pattern/SockPatternGenerator.h"
#include "FootwearAttachment.h"
#include <map>

namespace clo3d {

struct SockStationRing {
    std::array<std::vector<Vec3>, 2> half;   // [0] the +X half, [1] the -X half; foot-local, front point (index 0) to back point
    std::array<float, 2> arc{0.0f, 0.0f};
    Vec3 pointOn(int h, float t) const {     // t: 0 front .. 1 back, by arc length
        const std::vector<Vec3>& r = half[h];
        const float target = std::clamp(t, 0.0f, 1.0f) * arc[h];
        float s = 0.0f;
        for (size_t k = 1; k < r.size(); ++k) {
            const float d = glm::length(r[k] - r[k - 1]);
            if (s + d >= target) return r[k - 1] + (r[k] - r[k - 1]) * ((target - s) / std::max(d, 1e-7f));
            s += d;
        }
        return r.back();
    }
};

// Anchor of one free particle on the body surface (see the header comment).
struct SockRetentionAnchor { uint32_t particle, triangle; Vec3 barycentric; float radius; };

struct SockRetentionStats { size_t limited = 0; size_t sideCorrected = 0; float maxCorrection = 0.0f; };

class SockRetention {
public:
    // Call after every copyStateFrom / setupSewn (the simulation reinstalls its own hook there). The collider is the one the
    // simulation runs against; triangle ids are shared by every collider built by buildBodyCollider for this body.
    static void install(GarmentSimulation& sim, const DeformableBodyCollider& collider, std::shared_ptr<const std::vector<SockRetentionAnchor>> anchors, float thickness,
                        std::shared_ptr<SockRetentionStats> stats = nullptr) {
        XPBDClothSolver& solver = sim.solver();
        auto base = solver.substepHook;
        solver.substepHook = [base, &solver, &collider, anchors, thickness, stats](int s, int n) {
            if (base) base(s, n);   // sets the collider's interpolation for this substep, collision first
            for (const SockRetentionAnchor& a : *anchors) {
                if (solver.invMass[a.particle] <= 0.0f) continue;
                const Vec3 surface = collider.surfacePoint(a.triangle, a.barycentric);
                const Vec3 normal = collider.surfaceNormal(a.triangle, a.barycentric);
                Vec3& p = solver.positions[a.particle];
                Vec3 d = p - surface;
                const Vec3 before = p;
                const float along = glm::dot(d, normal);
                if (along < thickness) { p += normal * (thickness - along); d = p - surface; if (stats) ++stats->sideCorrected; }
                const float len = glm::length(d);
                if (len > a.radius) { p = surface + d * (a.radius / len); if (stats) ++stats->limited; }
                if (stats) stats->maxCorrection = std::max(stats->maxCorrection, glm::length(p - before));
            }
        };
    }
};

struct SockFootBuild {
    FootMeasurements measurements;
    std::vector<SockStationRing> rings;
    std::array<SockPanelOutline, 2> outline;   // [0] +X half, [1] -X half
    std::array<SockDevelopment, 2> development;
    std::array<std::vector<Vec3>, 2> grid;     // foot-local 3D points of the development, row-major
    std::array<size_t, 2> panelIndex{0, 0};
    float legLength = 0.0f;
};

// Display mesh of one region of one sock: each vertex is a point on an edge of the cloth mesh, so it follows the simulated cloth, while
// region borders are clean lines. Render-only; the physical material regions stay per triangle.
struct SockRenderRegion {
    struct Vertex { uint32_t a, b; float t; };
    std::vector<Vertex> vertices;
    std::vector<uint32_t> indices;
    bool empty() const { return indices.empty(); }
};

struct SockBuild {
    bool ok = false;
    std::string error;
    SockStyle style = SockStyle::None;
    Garment pattern;
    SewnGarment sewn;                          // flatMesh holds the shaped rest state (see the header comment)
    GarmentMesh planarPattern;                 // the flat cut layout (same topology and vertex order)
    FitSettings fit;
    ClothSimSettings sim;
    GarmentDetails details;
    std::array<SockFootBuild, 2> feet;
    // Index lists per foot and region over the cloth mesh (rendered separately).
    std::array<std::array<std::vector<uint32_t>, kSockRegionCount>, 2> regionIndices;
    std::array<std::array<SockRenderRegion, kSockRegionCount>, 2> renderRegions;
    std::vector<SkinInfluences> skin;          // per particle: for placing a fitted sock in another pose and as a reference
    std::array<std::vector<uint32_t>, 2> toeVertices, heelVertices, cuffBelowVertices;
    std::shared_ptr<std::vector<SockRetentionAnchor>> retention;   // computed on the fitted, bind-pose state

    // Slip radii by location (ESTIMATED): tight on the foot where the geometry is thin and tunnelling is the risk, looser on the
    // leg tube where the cloth can move without escaping.
    void computeRetention(const GarmentSimulation& fitted, const DeformableBodyCollider& bindCollider, float footRadius = 0.004f, float legRadius = 0.008f) {
        retention = std::make_shared<std::vector<SockRetentionAnchor>>();
        const auto& P = fitted.solver().positions;
        const auto& w = fitted.solver().invMass;
        std::vector<char> inCuff(P.size(), 0);   // the elastic band grips as tightly as the foot does
        for (const auto& set : cuffBelowVertices) for (uint32_t i : set) inCuff[i] = 1;
        for (uint32_t i = 0; i < P.size(); ++i) {
            if (w[i] <= 0.0f) continue;
            const BodyContact c = bindCollider.closest(P[i]);
            if (!c.found) continue;
            const FootMeasurements& m = feet[sewn.vertexPanel[i] / 2].measurements;
            const float t = footwear_geom::smooth01(m.ankleHeight, m.ankleHeight + 0.04f, m.frame.toLocal(P[i]).y);
            // Measured from where the particle was fitted: cloth spanning a valley or the toe dome rests farther from the skin than the radius itself,
            // and a radius from the surface would pull it back in.
            const float rest = std::max(0.0f, c.signedDistance);
            retention->push_back({i, c.triangle, c.barycentric, rest + (inCuff[i] ? footRadius : footRadius + (legRadius - footRadius) * t)});
        }
    }

    size_t particleCount() const { return sewn.placedMesh.vertices.size(); }
};

class SockGarments {
public:
    // Opening height above the foot's lowest height, by style. Heights follow the measured leg (knee and ankle joints);
    // NoShow has no leg stations: its opening is the first fan plane, slanted from the instep down to the heel.
    static float cuffHeight(SockStyle style, const FootMeasurements& m, const SockFit& fit) {
        const float kneeY = m.kneeLocal.y;
        float h = m.ankleHeight + 0.05f;
        if (style == SockStyle::Ankle) h = m.ankleHeight + 0.052f;
        if (style == SockStyle::Crew) h = m.ankleHeight + 0.42f * (kneeY - m.ankleHeight);
        if (style == SockStyle::KneeHigh) h = kneeY - 0.045f;
        return h + fit.cuffHeightOffset;
    }

    static SockBuild build(SockStyle style, const SockFit& fit, const SockDesign& design, const GarmentMesh& bindBody, const CharacterRig& rig) {
        SockBuild b;
        b.style = style;
        if (style == SockStyle::None) { b.error = "no sock selected"; return b; }
        b.pattern.id = GarmentId{2601};
        b.pattern.name = sockStyleName(style);
        std::vector<PanelArrangement> arrangement;
        std::array<std::shared_ptr<FootSurfaceQuery>, 2> queries;
        for (FootSide side : kFootSides) {
            SockFootBuild& f = b.feet[static_cast<size_t>(side)];
            f.measurements = FootMeasurer::measure(bindBody, rig, side);
            if (!f.measurements.valid) { b.error = std::string(footSideName(side)) + " foot: " + f.measurements.error; return b; }
            auto q = std::make_shared<FootSurfaceQuery>();
            if (!q->build(bindBody, rig, side)) { b.error = "foot surface query could not be built"; return b; }
            queries[static_cast<size_t>(side)] = q;
            buildRings(style, fit, f, *q);
            if (f.rings.size() < 8) { b.error = "too few sections"; return b; }
            const std::vector<float> eases = stationEases(f, fit);
            std::vector<float> scale(eases.size());
            for (size_t k = 0; k < eases.size(); ++k) scale[k] = 1.0f + eases[k];
            for (int h = 0; h < 2; ++h) {
                // Columns from the back edge (0) to the front edge, by arc length along each half ring.
                constexpr int kCols = 9;
                std::vector<std::vector<Vec3>> grid(f.rings.size(), std::vector<Vec3>(kCols));
                f.grid[h].clear();
                for (size_t k = 0; k < f.rings.size(); ++k)
                    for (int c = 0; c < kCols; ++c) {
                        grid[k][c] = f.rings[k].pointOn(h, 1.0f - static_cast<float>(c) / static_cast<float>(kCols - 1));
                        f.grid[h].push_back(grid[k][c]);
                    }
                f.development[h] = SockPatternGenerator::develop(grid, scale);
                f.outline[h] = f.development[h].outline();
                if (!f.outline[h].valid()) { b.error = "pattern outline failed"; return b; }
                if (f.development[h].flippedTriangles != 0) { b.error = "pattern development folded"; return b; }
            }
            f.panelIndex = {b.pattern.panels.size(), b.pattern.panels.size() + 1};
            SockPatternGenerator::appendSock(b.pattern, f.outline[0], f.outline[1], std::string(footSideName(side)) + " sock");
            for (int h = 0; h < 2; ++h) arrangement.push_back(arrangePanel(f, h));
        }
        b.sewn = SewnGarmentBuilder::build(b.pattern, arrangement, fit.spacing);
        b.sewn.name = b.pattern.name;
        if (b.sewn.flatMesh.vertices.empty()) { b.error = "sock mesh is empty"; return b; }
        if (b.sewn.seamsBuilt != b.pattern.seams.size()) { b.error = "not every sock seam could be paired"; return b; }
        if (b.sewn.missingBoundarySegments != 0) { b.error = "sock outline is not fully meshed"; return b; }
        // The arrangement already lies on the body at the clearance: this is a fitted state, not a position to march out of
        // the body (GarmentSimulation's setup clearance of 2 x thickness would inflate the sock).
        b.sewn.settled.assign(b.sewn.placedMesh.vertices.size(), 1);
        classify(b, fit, design);
        buildRenderRegions(b, fit, design);
        configureSimulation(b, fit, design);
        buildDetails(b);           // anchors use the flat layout
        shapeRestState(b, fit);
        // Skin reference per particle: the avatar's weights at the closest leg surface point.
        b.skin.resize(b.sewn.placedMesh.vertices.size());
        for (size_t i = 0; i < b.skin.size(); ++i) {
            const size_t foot = b.sewn.vertexPanel[i] / 2;
            b.skin[i] = FootwearAttachment::skinTransfer(rig, *queries[foot], b.sewn.placedMesh.vertices[i]);
        }
        b.ok = true;
        return b;
    }

private:
    // Outermost surface hit along a ray in a section plane, marching in from outside.
    static Vec3 rayHit(const FootFrame& f, const FootSurfaceQuery& q, const Vec3& origin, const Vec3& dir, float clearance, float rMax = 0.17f) {
        float r = rMax;
        for (; r > 0.0f; r -= 0.0012f) {
            const BodyContact c = q.closest(f.toWorld(origin + dir * r));
            if (c.found && c.signedDistance < clearance) break;
        }
        return origin + dir * std::max(r, 0.002f);
    }

    static SockStationRing ring(const FootFrame& f, const FootSurfaceQuery& q, const Vec3& origin, const Vec3& up, float clearance, int samples = 12) {
        SockStationRing out;
        for (int h = 0; h < 2; ++h) {
            const Vec3 x(h == 0 ? 1.0f : -1.0f, 0.0f, 0.0f);
            for (int s = 0; s <= samples; ++s) {
                const float th = footwear_geom::kPi * static_cast<float>(s) / static_cast<float>(samples);
                out.half[h].push_back(rayHit(f, q, origin, up * std::cos(th) + x * std::sin(th), clearance));
            }
        }
        // The two halves share the front and back points.
        for (int e : {0, samples}) { const Vec3 mid = 0.5f * (out.half[0][e] + out.half[1][e]); out.half[0][e] = mid; out.half[1][e] = mid; }
        return out;
    }
    static void computeArcs(SockStationRing& r) {
        for (int h = 0; h < 2; ++h) {
            r.arc[h] = 0.0f;
            for (size_t k = 1; k < r.half[h].size(); ++k) r.arc[h] += glm::length(r.half[h][k] - r.half[h][k - 1]);
        }
    }

    static void buildRings(SockStyle style, const SockFit& fit, SockFootBuild& s, const FootSurfaceQuery& q) {
        const FootMeasurements& m = s.measurements;
        const FootFrame& f = m.frame;
        const float clearance = fit.clearance + 0.0005f;
        const Vec3 Y(0, 1, 0), Z(0, 0, 1);
        auto legCentre = [&](float y) {
            const float t = std::clamp((y - m.ankleLocal.y) / std::max(0.01f, m.kneeLocal.y - m.ankleLocal.y), 0.0f, 1.0f);
            return m.ankleLocal + (m.kneeLocal - m.ankleLocal) * t;
        };
        // Pivot of the heel fan: at the instep crease, just ahead of the leg's front surface.
        const float pivotY = m.ankleHeight + 0.040f;
        Vec3 c = legCentre(pivotY);
        const Vec3 legFront = rayHit(f, q, Vec3(c.x, pivotY, c.z), Z, clearance);
        Vec3 pivot(c.x, pivotY, legFront.z + 0.035f);   // off the surface, so that the front points of the fan planes spread over shin and instep instead of collapsing to a point at the crease
        // No-show: the opening crosses the foot's top surface low on the instep (58 % of the length) and passes behind the
        // heel 4 cm up, so its plane is a nearly horizontal cut through the ankle.
        float noShowStart = 0.0f;
        if (style == SockStyle::NoShow) {
            const float z = 0.58f * m.length;
            const FootStation st = m.stationAt(z);
            pivot = Vec3(st.centerX(), st.topY + 0.025f, z + 0.02f);   // off the surface, as for the other styles
            noShowStart = std::atan2(pivot.y - 0.040f, pivot.z);
        }
        std::vector<SockStationRing>& rings = s.rings;
        // Leg.
        if (style != SockStyle::NoShow) {
            const float top = cuffHeight(style, m, fit);
            const int n = std::max(2, static_cast<int>(std::ceil((top - pivotY) / 0.014f)));
            for (int k = 0; k < n; ++k) {
                const float y = top + (pivotY - top) * static_cast<float>(k) / static_cast<float>(n);
                const Vec3 o = legCentre(y);
                rings.push_back(ring(f, q, Vec3(o.x, y, o.z), Z, clearance));
            }
        }
        // Heel fan. In-plane direction e(a) = -Z cos a - Y sin a runs from the pivot to the far side of the section.
        const float a0 = noShowStart;
        const int fan = style == SockStyle::NoShow ? 12 : 11;
        for (int k = 0; k <= fan; ++k) {
            const float a = a0 + (footwear_geom::kPi * 0.5f - a0) * static_cast<float>(k) / static_cast<float>(fan);
            const Vec3 e = -Z * std::cos(a) - Y * std::sin(a);
            const Vec3 farPoint = rayHit(f, q, pivot, e, clearance, 0.22f);
            const float depth = glm::length(farPoint - pivot);
            rings.push_back(ring(f, q, pivot + e * (0.5f * depth), -e, clearance));
        }
        // Bridge the relief between the toes: the radius of a ring point is at least the mean of its neighbours (a stretched knit spans a valley).
        auto fillValleys = [](SockStationRing& r, const Vec3& origin) {
            for (int pass = 0; pass < 4; ++pass)
                for (int h = 0; h < 2; ++h) {
                    std::vector<Vec3>& ring = r.half[h];
                    for (size_t i = 1; i + 1 < ring.size(); ++i) {
                        const Vec3 d = ring[i] - origin;
                        const float rad = glm::length(d);
                        const float want = 0.5f * (glm::length(ring[i - 1] - origin) + glm::length(ring[i + 1] - origin));
                        if (rad > 1e-5f && want > rad) ring[i] = origin + d * (want / rad);
                    }
                }
        };
        // Foot: planes across it, denser toward the toe where the section changes fastest.
        // The toe end is a dome: from 3 cm behind the tip the last full ring shrinks on an ellipse toward the centre of the toes, closing just past
        // the tip. Closing on the big toe's tip instead (the seam's own x) pulled the cloth across the lateral toes: the pinch and the skin spots.
        const float domeZ = m.length - 0.030f;
        const float domeCentreX = m.stationAt(domeZ).centerX();
        const float z0 = pivot.z;
        const int nf = 12;
        Vec3 domeOrigin(0.0f);
        for (int k = 1; k <= nf; ++k) {
            const float u = static_cast<float>(k) / static_cast<float>(nf);
            const float z = z0 + (domeZ - z0) * u;
            const FootStation st = m.stationAt(std::min(z, m.length));
            // The seam line moves gradually from the leg's axis to the toes' centre; moving it only in the dome folds the flat panel.
            const float seamX = pivot.x + (domeCentreX - pivot.x) * footwear_geom::smooth01(0.50f * m.length, domeZ, z);
            const Vec3 origin(seamX, 0.5f * (st.topY + st.bottomY), z);
            rings.push_back(ring(f, q, origin, Y, clearance));
            if (z > 0.70f * m.length) fillValleys(rings.back(), origin);
            domeOrigin = origin;
        }
        {
            const SockStationRing base = rings.back();
            const FootStation st = m.stationAt(domeZ);
            const Vec3 tipCentre(st.centerX(), domeOrigin.y, m.length + fit.clearance + 0.007f);
            const Vec3 baseCentre(st.centerX(), domeOrigin.y, domeZ);
            const int nd = 5;
            for (int k = 1; k <= nd; ++k) {
                const float a = 0.5f * footwear_geom::kPi * static_cast<float>(k) / static_cast<float>(nd);
                const float scale = std::max(std::cos(a), 0.30f);   // ends in a small ring (a toe seam a few centimetres long): closing to a point leaves edges too short to carry strain
                const Vec3 centre = baseCentre + (tipCentre - baseCentre) * std::sin(a);
                SockStationRing r = base;
                for (int h = 0; h < 2; ++h) for (Vec3& p : r.half[h]) { const Vec3 d = p - baseCentre; p = centre + Vec3(d.x, d.y, 0.0f) * scale; }
                rings.push_back(std::move(r));
            }
        }
        // Coarse-mesh noise: smooth radially between stations, then restore the clearance.
        for (int pass = 0; pass < 2; ++pass) {
            std::vector<SockStationRing> old = rings;
            for (size_t k = 1; k + 1 < rings.size(); ++k)
                for (int h = 0; h < 2; ++h)
                    for (size_t i = 0; i < rings[k].half[h].size(); ++i)
                        rings[k].half[h][i] = 0.25f * old[k - 1].half[h][i] + 0.5f * old[k].half[h][i] + 0.25f * old[k + 1].half[h][i];
        }
        for (auto& r : rings) {
            for (int h = 0; h < 2; ++h) for (Vec3& p : r.half[h]) {
                const BodyContact hit = q.closest(f.toWorld(p));
                if (hit.found && hit.signedDistance < clearance) p += f.dirToLocal(hit.normal) * (clearance - hit.signedDistance);
            }
            for (int e : {0, static_cast<int>(r.half[0].size()) - 1}) { const Vec3 mid = 0.5f * (r.half[0][e] + r.half[1][e]); r.half[0][e] = mid; r.half[1][e] = mid; }
            computeArcs(r);
        }
    }

    // Distance from the opening along the mean edge per station.
    static std::vector<float> stationDepth(const SockFootBuild& f) {
        std::vector<float> d(f.rings.size(), 0.0f);
        for (size_t k = 1; k < f.rings.size(); ++k) {
            const float fr = glm::length(f.rings[k].half[0].front() - f.rings[k - 1].half[0].front());
            const float bk = glm::length(f.rings[k].half[0].back() - f.rings[k - 1].half[0].back());
            d[k] = d[k - 1] + 0.5f * (fr + bk);
        }
        return d;
    }
    static std::vector<float> stationEases(const SockFootBuild& f, const SockFit& fit) {
        const std::vector<float> d = stationDepth(f);
        std::vector<float> e(d.size());
        for (size_t k = 0; k < d.size(); ++k) e[k] = fit.cuffEase + (fit.ease - fit.cuffEase) * footwear_geom::smooth01(fit.cuffDepth, fit.cuffDepth + 0.02f, d[k]);
        return e;
    }

    // Position of a pattern point in the development: row k, s toward k + 1, column parameter c (fractional).
    static void locate(const SockDevelopment& d, const Vec2& q, int& row, float& s, float& col) {
        float best = -1e9f;
        row = 0; s = 0.0f; col = 0.0f;
        auto bary = [](const Vec2& p, const Vec2& a, const Vec2& b, const Vec2& c, float& l0, float& l1, float& l2) {
            const float den = (b.y - c.y) * (a.x - c.x) + (c.x - b.x) * (a.y - c.y);
            if (std::abs(den) < 1e-12f) { l0 = l1 = l2 = -1e6f; return; }
            l0 = ((b.y - c.y) * (p.x - c.x) + (c.x - b.x) * (p.y - c.y)) / den;
            l1 = ((c.y - a.y) * (p.x - c.x) + (a.x - c.x) * (p.y - c.y)) / den;
            l2 = 1.0f - l0 - l1;
        };
        for (int r = 0; r + 1 < d.rows; ++r)
            for (int c = 0; c + 1 < d.cols; ++c) {
                float a0, a1, a2;
                bary(q, d.at(r, c), d.at(r + 1, c), d.at(r, c + 1), a0, a1, a2);
                float score = std::min({a0, a1, a2});
                if (score > best) { best = score; row = r; s = std::clamp(a1, 0.0f, 1.0f); col = static_cast<float>(c) + std::clamp(a2, 0.0f, 1.0f); }
                bary(q, d.at(r, c + 1), d.at(r + 1, c), d.at(r + 1, c + 1), a0, a1, a2);
                score = std::min({a0, a1, a2});
                if (score > best) { best = score; row = r; s = std::clamp(a1 + a2, 0.0f, 1.0f); col = static_cast<float>(c) + std::clamp(a0 + a2, 0.0f, 1.0f); }
                if (best >= 0.0f) return;
            }
    }

    // Pattern point -> 3D: piecewise linear over the development grid.
    static PanelArrangement arrangePanel(const SockFootBuild& f, int half) {
        PanelArrangement a;
        const SockFootBuild* fp = &f;
        a.mapping = [fp, half](const Vec2& q) {
            const SockDevelopment& d = fp->development[half];
            int r; float s, col;
            locate(d, q, r, s, col);
            const int c0 = std::clamp(static_cast<int>(col), 0, d.cols - 2);
            const float t = col - static_cast<float>(c0);
            const std::vector<Vec3>& G = fp->grid[half];
            auto g = [&](int rr, int cc) { return G[static_cast<size_t>(rr) * d.cols + cc]; };
            const Vec3 p0 = g(r, c0) + (g(r, c0 + 1) - g(r, c0)) * t;
            const Vec3 p1 = g(r + 1, c0) + (g(r + 1, c0 + 1) - g(r + 1, c0)) * t;
            return fp->measurements.frame.toWorld(p0 + (p1 - p0) * s);
        };
        a.outwardHint = [fp](const Vec3& world) {
            // Away from the section's centre line: the nearest station's ring centre.
            const Vec3 l = fp->measurements.frame.toLocal(world);
            float best = 1e9f; Vec3 centre(0.0f);
            for (const SockStationRing& r : fp->rings) {
                const Vec3 c = 0.5f * (r.half[0].front() + r.half[0].back());
                const float d = glm::length(c - l);
                if (d < best) { best = d; centre = c; }
            }
            return fp->measurements.frame.dirToWorld(l - centre);
        };
        return a;
    }

    // Seam partners start exactly together (their flat edges differ by the development's residual), and the rest state is the
    // placed form with each section scaled toward its centre by its ease.
    static void shapeRestState(SockBuild& b, const SockFit& fit) {
        SewnGarment& g = b.sewn;
        b.planarPattern = g.flatMesh;
        std::array<std::vector<float>, 2> eases = {stationEases(b.feet[0], fit), stationEases(b.feet[1], fit)};
        std::vector<Vec3> rest(g.placedMesh.vertices.size());
        for (size_t i = 0; i < rest.size(); ++i) {
            const uint32_t panel = g.vertexPanel[i];
            const SockFootBuild& f = b.feet[panel / 2];
            const SockDevelopment& d = f.development[panel % 2];
            int row; float s, col;
            locate(d, Vec2(b.planarPattern.vertices[i].x, b.planarPattern.vertices[i].y), row, s, col);
            const auto centre = [&](int k) { return 0.5f * (f.rings[k].half[0].front() + f.rings[k].half[0].back()); };
            const Vec3 c = centre(row) + (centre(row + 1) - centre(row)) * s;
            const std::vector<float>& e = eases[panel / 2];
            const float ease = e[row] + (e[row + 1] - e[row]) * s;
            const FootFrame& fr = f.measurements.frame;
            const Vec3 local = fr.toLocal(g.placedMesh.vertices[i]);
            rest[i] = fr.toWorld(c + (local - c) * (1.0f + ease));
        }
        for (int pass = 0; pass < 3; ++pass)
            for (const SewingPair& p : g.sewing) {
                if (p.seam % 3 == 2) continue;   // the toe seam joins the two halves of a ring: it starts open and closes in the fit, as sewing does (snapping it collapses rest edges)
                const Vec3 m = 0.5f * (g.placedMesh.vertices[p.a] + g.placedMesh.vertices[p.b]);
                g.placedMesh.vertices[p.a] = g.placedMesh.vertices[p.b] = m;
                const Vec3 r = 0.5f * (rest[p.a] + rest[p.b]);
                rest[p.a] = rest[p.b] = r;
            }
        g.flatMesh.vertices = rest;
        g.flatMesh.computeNormals();
        g.placedMesh.computeNormals();
    }

    enum Physical : uint8_t { kMain = 0, kCuff = 1, kReinforced = 2 };

    static void classify(SockBuild& b, const SockFit& fit, const SockDesign& design) {
        const SewnGarment& g = b.sewn;
        const auto& I = g.flatMesh.indices;
        const size_t nt = I.size() / 3;
        b.sewn.triangleMaterial.assign(nt, kMain);
        std::array<std::vector<float>, 2> depth = {stationDepth(b.feet[0]), stationDepth(b.feet[1])};
        std::vector<uint8_t> vertexRegion(g.flatMesh.vertices.size(), 0);
        for (size_t t = 0; t < nt; ++t) {
            const uint32_t a = I[3 * t], bb = I[3 * t + 1], c = I[3 * t + 2];
            const uint32_t panel = g.vertexPanel[a];
            const size_t footIdx = panel / 2;
            const int half = static_cast<int>(panel % 2);
            const SockFootBuild& f = b.feet[footIdx];
            const FootMeasurements& m = f.measurements;
            const Vec3 fl = (g.flatMesh.vertices[a] + g.flatMesh.vertices[bb] + g.flatMesh.vertices[c]) / 3.0f;
            int row; float s, col;
            locate(f.development[half], Vec2(fl.x, fl.y), row, s, col);
            const size_t k = static_cast<size_t>(row);
            const float d = depth[footIdx][k] + s * (depth[footIdx][std::min(k + 1, depth[footIdx].size() - 1)] - depth[footIdx][k]);
            const Vec3 local = m.frame.toLocal((g.placedMesh.vertices[a] + g.placedMesh.vertices[bb] + g.placedMesh.vertices[c]) / 3.0f);
            SockRegion region = SockRegion::Main;
            uint8_t phys = kMain;
            if (d < fit.cuffDepth) { region = SockRegion::Cuff; phys = kCuff; }
            else if (local.z > 0.83f * m.length) { region = SockRegion::Toe; phys = kReinforced; }
            else if (local.z < 0.25f * m.length && local.y < m.ankleHeight * 0.85f) { region = SockRegion::Heel; phys = kReinforced; }
            else if (design.stripeCount > 0) {
                const float band = (d - fit.cuffDepth - 0.012f) / 0.014f;
                if (band >= 0.0f && band < 2.0f * design.stripeCount && static_cast<int>(std::floor(band)) % 2 == 0) region = SockRegion::Stripe;
            }
            b.sewn.triangleMaterial[t] = phys;
            auto& list = b.regionIndices[footIdx][static_cast<size_t>(region)];
            list.insert(list.end(), {a, bb, c});
            const uint8_t mark = static_cast<uint8_t>(static_cast<int>(region) + 1);
            for (uint32_t v : {a, bb, c}) vertexRegion[v] = std::max(vertexRegion[v], mark);
        }
        // Tracked vertex sets for the motion metrics; the row below the cuff is a free part of the band.
        for (size_t i = 0; i < vertexRegion.size(); ++i) {
            const size_t foot = g.vertexPanel[i] / 2;
            const uint8_t r = vertexRegion[i];
            if (r == static_cast<uint8_t>(SockRegion::Toe) + 1) b.toeVertices[foot].push_back(static_cast<uint32_t>(i));
            else if (r == static_cast<uint8_t>(SockRegion::Heel) + 1) b.heelVertices[foot].push_back(static_cast<uint32_t>(i));
            else if (r == static_cast<uint8_t>(SockRegion::Cuff) + 1) b.cuffBelowVertices[foot].push_back(static_cast<uint32_t>(i));
        }
    }

    // Per vertex: depth below the opening, and foot-local z and y. A region is a condition on these, so triangles are cut at their levels
    // and then assigned by centroid.
    struct RegionFields { float depth, z, y; };
    static void buildRenderRegions(SockBuild& b, const SockFit& fit, const SockDesign& design) {
        const SewnGarment& g = b.sewn;
        const size_t n = g.flatMesh.vertices.size();
        std::array<std::vector<float>, 2> depths = {stationDepth(b.feet[0]), stationDepth(b.feet[1])};
        std::vector<RegionFields> fields(n);
        for (size_t i = 0; i < n; ++i) {
            const uint32_t panel = g.vertexPanel[i];
            const SockFootBuild& f = b.feet[panel / 2];
            int row; float s, col;
            locate(f.development[panel % 2], Vec2(g.flatMesh.vertices[i].x, g.flatMesh.vertices[i].y), row, s, col);
            const auto& dp = depths[panel / 2];
            const Vec3 l = f.measurements.frame.toLocal(g.placedMesh.vertices[i]);
            fields[i] = {dp[row] + s * (dp[row + 1] - dp[row]), l.z, l.y};
        }
        for (size_t foot = 0; foot < 2; ++foot) {
            const FootMeasurements& m = b.feet[foot].measurements;
            const float toeZ = 0.83f * m.length, heelZ = 0.25f * m.length, heelY = m.ankleHeight * 0.85f;
            struct RV { uint32_t a, b; float t; RegionFields f; };
            std::vector<RV> verts;
            std::map<uint32_t, uint32_t> base;
            auto baseVertex = [&](uint32_t v) {
                const auto it = base.find(v);
                if (it != base.end()) return it->second;
                verts.push_back({v, v, 0.0f, fields[v]});
                return base[v] = static_cast<uint32_t>(verts.size() - 1);
            };
            std::vector<uint32_t> tris;
            for (size_t t = 0; t + 2 < g.flatMesh.indices.size(); t += 3) {
                if (g.vertexPanel[g.flatMesh.indices[t]] / 2 != foot) continue;
                for (int k = 0; k < 3; ++k) tris.push_back(baseVertex(g.flatMesh.indices[t + k]));
            }
            // Cut at every level. A cut vertex lies between two base vertices of the cloth, or between earlier cut vertices, in which case its
            // endpoints are resolved to the original edge (cuts of cuts stay on a straight line of one triangle, close enough for shading).
            auto cutAt = [&](auto value, float level) {
                std::map<std::pair<uint32_t, uint32_t>, uint32_t> cache;
                std::vector<uint32_t> out;
                auto crossing = [&](uint32_t a, uint32_t c) {
                    const std::pair<uint32_t, uint32_t> key{std::min(a, c), std::max(a, c)};
                    const auto it = cache.find(key);
                    if (it != cache.end()) return it->second;
                    const RV va = verts[a], vc = verts[c];
                    const float fa = value(va.f) - level, fc = value(vc.f) - level;
                    const float t = fa / (fa - fc);
                    RV nv;
                    // Express the new point on the original cloth edge of its endpoints where they share one.
                    if (va.a == va.b && vc.a == vc.b) { nv.a = va.a; nv.b = vc.a; nv.t = t; }
                    else if (va.a == va.b) { nv.a = va.a; nv.b = vc.t < 0.5f ? vc.a : vc.b; nv.t = t; }
                    else { nv.a = va.t < 0.5f ? va.a : va.b; nv.b = vc.a == vc.b ? vc.a : (vc.t < 0.5f ? vc.a : vc.b); nv.t = t; }
                    nv.f = {va.f.depth + (vc.f.depth - va.f.depth) * t, va.f.z + (vc.f.z - va.f.z) * t, va.f.y + (vc.f.y - va.f.y) * t};
                    verts.push_back(nv);
                    return cache[key] = static_cast<uint32_t>(verts.size() - 1);
                };
                for (size_t k = 0; k + 2 < tris.size(); k += 3) {
                    const uint32_t id[3] = {tris[k], tris[k + 1], tris[k + 2]};
                    const float f[3] = {value(verts[id[0]].f) - level, value(verts[id[1]].f) - level, value(verts[id[2]].f) - level};
                    const int neg = (f[0] < 0.0f) + (f[1] < 0.0f) + (f[2] < 0.0f);
                    if (neg == 0 || neg == 3) { out.insert(out.end(), id, id + 3); continue; }
                    const bool loneNeg = neg == 1;
                    int r = 0;
                    for (int q = 0; q < 3; ++q) if ((f[q] < 0.0f) == loneNeg) r = q;
                    const uint32_t a = id[r], bb = id[(r + 1) % 3], c = id[(r + 2) % 3];
                    const uint32_t ab = crossing(a, bb), ca = crossing(c, a);
                    out.insert(out.end(), {a, ab, ca, ab, bb, c, ab, c, ca});
                }
                tris.swap(out);
            };
            const auto dep = [](const RegionFields& f) { return f.depth; };
            const auto zf = [](const RegionFields& f) { return f.z; };
            const auto yf = [](const RegionFields& f) { return f.y; };
            cutAt(dep, fit.cuffDepth);
            cutAt(zf, toeZ);
            cutAt(zf, heelZ);
            cutAt(yf, heelY);
            const float bandStart = fit.cuffDepth + 0.012f, bandStep = 0.014f;
            for (int k = 0; k <= 2 * design.stripeCount && design.stripeCount > 0; ++k) cutAt(dep, bandStart + bandStep * static_cast<float>(k));
            auto regionOf = [&](const RegionFields& f) {
                if (f.depth < fit.cuffDepth) return SockRegion::Cuff;
                if (f.z > toeZ) return SockRegion::Toe;
                if (f.z < heelZ && f.y < heelY) return SockRegion::Heel;
                if (design.stripeCount > 0) {
                    const float band = (f.depth - bandStart) / bandStep;
                    if (band >= 0.0f && band < 2.0f * design.stripeCount && static_cast<int>(std::floor(band)) % 2 == 0) return SockRegion::Stripe;
                }
                return SockRegion::Main;
            };
            std::array<std::map<uint32_t, uint32_t>, kSockRegionCount> remap;
            for (size_t k = 0; k + 2 < tris.size(); k += 3) {
                const RV& p = verts[tris[k]]; const RV& q = verts[tris[k + 1]]; const RV& r = verts[tris[k + 2]];
                const RegionFields c{(p.f.depth + q.f.depth + r.f.depth) / 3.0f, (p.f.z + q.f.z + r.f.z) / 3.0f, (p.f.y + q.f.y + r.f.y) / 3.0f};
                const size_t region = static_cast<size_t>(regionOf(c));
                SockRenderRegion& dst = b.renderRegions[foot][region];
                for (int e = 0; e < 3; ++e) {
                    const uint32_t v = tris[k + e];
                    auto it = remap[region].find(v);
                    if (it == remap[region].end()) {
                        it = remap[region].emplace(v, static_cast<uint32_t>(dst.vertices.size())).first;
                        dst.vertices.push_back({verts[v].a, verts[v].b, verts[v].t});
                    }
                    dst.indices.push_back(it->second);
                }
            }
        }
    }

    static void configureSimulation(SockBuild& b, const SockFit& fit, const SockDesign& design) {
        const FootwearPhysicalMaterial& p = FootwearMaterials::get(design.material).physical;
        ClothSimSettings& s = b.sim;
        s.density = p.density;
        s.stretchStiffness = p.stretchStiffness;
        s.bendingStiffness = p.bendingStiffness;
        s.friction = p.friction * fit.frictionScale;
        s.thickness = fit.clearance;
        s.particleRadius = 0.004f;
        s.postCollisionSeamPasses = 0;   // seams start closed; measured: the extra pass raises stretch p95 from 0.13 to 0.23 here
        // The sock's sole is under the foot, below y = 0 of the bare floor: the floor is a ground plane lowered by the
        // footwear (FootwearAssembly::groundY), not a constraint on this cloth.
        s.floorCollision = false;
        // ESTIMATED ratios: firmer elastic band, slightly heavier and firmer reinforced heel and toe.
        s.materials = {
            {p.density, p.stretchStiffness, p.bendingStiffness},
            {p.density * 1.2f, p.stretchStiffness * 2.0f, p.bendingStiffness * 2.5f},
            {p.density * 1.25f, p.stretchStiffness * 1.3f, p.bendingStiffness * 1.5f},
        };
        FitSettings& f = b.fit;
        f.bandEdges = {"Cuff"};
        f.bindBandAtStart = true;
        f.framedBandAttachment = true;
        f.seamClosingSteps = 15;
        f.gravityRampSteps = 15;
        f.maxSteps = 120;
        f.convergedSeamGap = 0.003f;
        f.convergedSpeed = 0.05f;
    }

    // Toe seam line (render-only, follows the cloth).
    static void buildDetails(SockBuild& b) {
        for (size_t foot = 0; foot < 2; ++foot) {
            for (int h = 0; h < 2; ++h) {
                const SockPanelOutline& o = b.feet[foot].outline[h];
                const size_t panel = b.feet[foot].panelIndex[h];
                DetailStroke stroke;
                stroke.material = 1;
                stroke.width = 0.0016f;
                stroke.gap = 0.0f;
                const Vec2 a = o.back.back(), c = o.front.back();
                const Vec2 inward = glm::normalize(o.front[o.front.size() - 3] - o.front.back()) * 0.004f;
                for (int s = 0; s <= 8; ++s) {
                    stroke.points.push_back(GarmentDetails::anchor(b.sewn, panel, a + (c - a) * (static_cast<float>(s) / 8.0f) + inward));
                }
                b.details.strokes.push_back(std::move(stroke));
            }
        }
    }
};

} // namespace clo3d
