#pragma once
// Baseball cap: rigid headwear shell (ACCESSORIES_ARCHITECTURE.md, "Cap"; sources in ACCESSORIES_RESEARCH.md).
//
// A structured cap is treated as a RIGID shell (stiffened crown, moulded brim). Soft headwear (beanie) is a different construction
// (Flexible category) and is not built here: it would need the cloth path, and adding fabric simulation to every hat is out of scope.
//
// Fit. The hat band line is where a tape measure runs: a plane through the head above the brow at the front and lower at the back
// (`bandTiltDeg`, front up). The head is sectioned by that plane; the band size is the hull perimeter of the section (hat sizes are head
// circumferences in cm; one fitted size step ~ 1 cm). The crown is the scalp above the band plane, found by ray casts from the band
// section's centre, offset outward by an ease that grows from `bandEase` at the band to `crownEase` at the top: the cap is shaped to
// this head, not a fixed shell placed at a coordinate.
//
// Construction (closed, outward meshes): crown shell (outer and inner surface, fabric thickness, joined at the band edge), six panel
// seams (raised render detail along meridians), top button, sweatband (inside the band edge), brim (curved slab, front, tilted down).
// Binding: rigid, carried by the skin weights at the front band point (head joint).
#include "AccessoryAnchors.h"
#include "AccessoryInstance.h"

namespace clo3d {

struct CapParams {
    float bandHeightAboveBrow = 0.020f;   // front band line above the measured brow
    float bandTiltDeg = 6.0f;             // band plane: front higher than back (12 deg put the back band on neck-weighted skin)
    float bandEase = 0.002f;
    float crownEase = 0.010f;
    float shellThickness = 0.0015f;
    float brimLength = 0.070f;
    float brimHalfAngleDeg = 72.0f;       // brim spans +-this angle around the front
    float brimCurve = 0.018f;             // side drop of the brim edge
    float brimTiltDeg = 8.0f;             // brim pitched down
    float brimThickness = 0.0025f;
    bool button = true;
    // Temple channel: when spectacles are worn under the cap (fit priority: spectacles first), the band and crown get extra ease where
    // the temples pass, up to `templeChannelDepth` and fading to 0 at `templeChannelWidth` from the temple. Inactive without obstacles.
    float templeChannelDepth = 0.008f;
    float templeChannelWidth = 0.016f;
    bool operator==(const CapParams&) const = default;

    std::string validate() const {
        auto in = [](float v, float lo, float hi) { return std::isfinite(v) && v >= lo && v <= hi; };
        if (!in(bandHeightAboveBrow, -0.01f, 0.05f) || !in(bandTiltDeg, -5.0f, 30.0f)) return "band position out of range";
        if (!in(bandEase, 0.0f, 0.01f) || !in(crownEase, 0.0f, 0.04f)) return "ease out of range";
        if (!in(shellThickness, 0.0005f, 0.005f)) return "shell thickness outside 0.5-5 mm";
        if (!in(brimLength, 0.0f, 0.12f) || !in(brimHalfAngleDeg, 30.0f, 90.0f) || !in(brimCurve, 0.0f, 0.05f) || !in(brimTiltDeg, -10.0f, 30.0f)) return "brim out of range";
        if (!in(brimThickness, 0.001f, 0.008f)) return "brim thickness out of range";
        if (!in(templeChannelDepth, 0.0f, 0.015f) || !in(templeChannelWidth, 0.002f, 0.04f)) return "temple channel out of range";
        return {};
    }
};

class CapFactory {
public:
    // Closed band between two row-major grids (rows x cols, each row a closed loop): outer surface, inner surface, and rims joining
    // them at the first and last rows. Winding is consistent; appendOriented fixes the global sign.
    static GarmentMesh closedBand(const std::vector<Vec3>& outer, const std::vector<Vec3>& inner, int rows, int cols) {
        GarmentMesh m;
        m.vertices = outer;
        m.vertices.insert(m.vertices.end(), inner.begin(), inner.end());
        const uint32_t off = static_cast<uint32_t>(outer.size());
        auto o = [&](int r, int c) { return static_cast<uint32_t>(r * cols + (c % cols)); };
        for (int r = 0; r + 1 < rows; ++r)
            for (int c = 0; c < cols; ++c) {
                m.indices.insert(m.indices.end(), {o(r, c), o(r, c + 1), o(r + 1, c + 1), o(r, c), o(r + 1, c + 1), o(r + 1, c)});
                m.indices.insert(m.indices.end(), {off + o(r, c), off + o(r + 1, c + 1), off + o(r, c + 1), off + o(r, c), off + o(r + 1, c), off + o(r + 1, c + 1)});
            }
        const int t = rows - 1;
        for (int c = 0; c < cols; ++c) {
            m.indices.insert(m.indices.end(), {o(0, c + 1), o(0, c), off + o(0, c), o(0, c + 1), off + o(0, c), off + o(0, c + 1)});
            m.indices.insert(m.indices.end(), {o(t, c), o(t, c + 1), off + o(t, c + 1), o(t, c), off + o(t, c + 1), off + o(t, c)});
        }
        m.uvs.assign(m.vertices.size(), Vec2(0.0f));
        return m;
    }

    static AccessoryAssembly build(const CapParams& p, const GarmentMesh& bind, const CharacterRig& rig, const AccessoryMaterialSlot& fabric,
                                   const AccessoryMaterialSlot& accent, const std::vector<Vec3>* obstacles = nullptr) {
        namespace g = accessory_geometry;
        AccessoryAssembly A;
        A.kind = AccessoryKind::Cap;
        if (const std::string e = p.validate(); !e.empty()) { A.error = "cap: " + e; return A; }
        const HeadLandmarks L = HeadLandmarks::measure(bind, rig);
        if (!L.valid) { A.error = "cap: " + L.error; return A; }
        BodyRegion head;
        A.contactJoints = {kHead, kNeck};
        if (!head.build(bind, rig, A.contactJoints)) { A.error = "cap: no head surface"; return A; }
        const std::vector<char> headMask = segmentTriangleMask(bind, rig, {kHead});
        // Band plane through the front band point, normal tilted back (front higher).
        const Vec3 front(L.midX, L.brow.y + p.bandHeightAboveBrow, 0.0f);
        const Vec3 up = glm::normalize(Vec3(0.0f, std::cos(glm::radians(p.bandTiltDeg)), -std::sin(glm::radians(p.bandTiltDeg))));
        const PlaneSection sec = sectionSurface(bind.vertices, bind.indices, Vec3(front.x, front.y, rig.restJoints[kHead].z), up, 0.3f, headMask);
        const SectionLoop* band = nullptr;
        for (const SectionLoop& s : sec.loops) if (!band || s.hullPerimeter > band->hullPerimeter) band = &s;
        if (!band || !band->closed) { A.error = "cap: no closed head section at the band line"; return A; }
        const Vec3 O = band->centroid;
        // Basis in the band plane: forward f (toward +Z), lateral l.
        Vec3 f = Vec3(0, 0, 1) - up * glm::dot(Vec3(0, 0, 1), up);
        f = glm::normalize(f);
        const Vec3 l = glm::cross(up, f);   // +X side (avatar left)
        // Crown grid: rows from the band (phi = 0) to near the top, columns around.
        const int cols = 72, rows = 14;
        auto dirAt = [&](float theta, float phi) { return glm::normalize(std::cos(phi) * (f * std::cos(theta) + l * std::sin(theta)) + up * std::sin(phi)); };
        auto scalp = [&](const Vec3& d) {
            const RayHit h = rayCast(bind.vertices, bind.indices, headMask, O, d);
            return h.hit ? h.point : O + d * 0.1f;
        };
        auto ease = [&](float phi) { return p.bandEase + (p.crownEase - p.bandEase) * std::sin(phi); };
        float channelMax = 0.0f;
        auto channel = [&](const Vec3& s) {
            if (!obstacles || obstacles->empty() || p.templeChannelDepth <= 0.0f) return 0.0f;
            float dmin = 1e9f;
            for (const Vec3& o : *obstacles) dmin = std::min(dmin, glm::length(o - s));
            const float x = std::clamp(1.0f - dmin / p.templeChannelWidth, 0.0f, 1.0f);
            const float e = p.templeChannelDepth * x * x * (3.0f - 2.0f * x);
            channelMax = std::max(channelMax, e);
            return e;
        };
        std::vector<Vec3> outer, inner;
        const float phiMax = glm::radians(84.0f);
        for (int r = 0; r < rows; ++r) {
            const float phi = phiMax * r / (rows - 1);
            for (int c = 0; c < cols; ++c) {
                const float theta = 2.0f * g::kPi * c / cols;
                const Vec3 d = dirAt(theta, phi);
                const Vec3 s = scalp(d);
                const float ch = channel(s);
                outer.push_back(s + d * (ease(phi) + ch + p.shellThickness));
                inner.push_back(s + d * (ease(phi) + ch));
            }
        }
        // Apex: average of the top row, pushed to the ray straight up.
        const Vec3 apexS = scalp(up);
        const Vec3 apexO = apexS + up * (p.crownEase + p.shellThickness), apexI = apexS + up * p.crownEase;
        AccessoryPart crown{"crown"}, seams{"seams"}, button{"button"}, sweat{"sweatband"}, brim{"brim"};
        {
            GarmentMesh m;
            m.vertices = outer;
            m.vertices.insert(m.vertices.end(), inner.begin(), inner.end());
            const uint32_t aO = static_cast<uint32_t>(m.vertices.size()); m.vertices.push_back(apexO);
            const uint32_t aI = static_cast<uint32_t>(m.vertices.size()); m.vertices.push_back(apexI);
            const uint32_t off = static_cast<uint32_t>(outer.size());
            auto o = [&](int r, int c) { return static_cast<uint32_t>(r * cols + (c % cols)); };
            for (int r = 0; r + 1 < rows; ++r)
                for (int c = 0; c < cols; ++c) {
                    m.indices.insert(m.indices.end(), {o(r, c), o(r, c + 1), o(r + 1, c + 1), o(r, c), o(r + 1, c + 1), o(r + 1, c)});
                    m.indices.insert(m.indices.end(), {off + o(r, c), off + o(r + 1, c + 1), off + o(r, c + 1), off + o(r, c), off + o(r + 1, c), off + o(r + 1, c + 1)});
                }
            for (int c = 0; c < cols; ++c) {
                m.indices.insert(m.indices.end(), {aO, o(rows - 1, c), o(rows - 1, c + 1)});
                m.indices.insert(m.indices.end(), {aI, off + o(rows - 1, c + 1), off + o(rows - 1, c)});
                m.indices.insert(m.indices.end(), {o(0, c + 1), o(0, c), off + o(0, c), o(0, c + 1), off + o(0, c), off + o(0, c + 1)});   // band edge
            }
            m.uvs.assign(m.vertices.size(), Vec2(0.0f));
            g::appendOriented(crown.bind, std::move(m));
        }
        // Six panel seams: raised cords along the meridians at 0, 60, ... deg (front seam at 0 is between the two front panels).
        for (int k = 0; k < 6; ++k) {
            const int c = k * cols / 6;
            std::vector<Vec3> path;
            for (int r = 0; r < rows; ++r) path.push_back(outer[r * cols + c] + glm::normalize(outer[r * cols + c] - O) * 0.0003f);
            path.push_back(apexO + up * 0.0003f);
            g::appendOriented(seams.bind, g::sweep(path, g::circleProfile(0.0007f, 6), false, up));
        }
        if (p.button) {
            GarmentMesh b = g::ellipsoid(Vec3(0.0075f, 0.0035f, 0.0075f), 16, 8);
            Mat4 M(1.0f); M[0] = Vec4(l, 0); M[1] = Vec4(up, 0); M[2] = Vec4(f, 0); M[3] = Vec4(apexO + up * 0.0015f, 1);
            g::transform(b, M);
            g::appendOriented(button.bind, std::move(b));
        }
        // Sweatband: a closed band following the scalp from the band line up about 25 mm, between 30 % and 90 % of the band ease off the
        // scalp, i.e. inside the crown's inner surface. (The first version extruded the band-line loop straight up 25 mm; the head
        // narrows above the band line, so that band came out through the crown: visual review, ACCESSORIES_VALIDATION.md section 8.)
        {
            const int srows = 5;
            const float phiS = std::atan(0.025f / 0.09f);
            std::vector<Vec3> so, si;
            for (int r = 0; r < srows; ++r) {
                const float phi = phiS * r / (srows - 1);
                for (int c = 0; c < cols; ++c) {
                    const Vec3 d = dirAt(2.0f * g::kPi * c / cols, phi);
                    const Vec3 s = scalp(d);
                    const float ch = channel(s);
                    so.push_back(s + d * (0.9f * p.bandEase + ch));
                    si.push_back(s + d * (std::max(0.3f * p.bandEase, 0.0003f) + ch));
                }
            }
            g::appendOriented(sweat.bind, closedBand(so, si, srows, cols));
        }
        // Brim: slab from the band edge outward over the front.
        if (p.brimLength > 0.0f) {
            const int nu = 28, nv = 9;
            const float half = glm::radians(p.brimHalfAngleDeg);
            const Vec3 fwd = glm::normalize(f * std::cos(glm::radians(p.brimTiltDeg)) - up * std::sin(glm::radians(p.brimTiltDeg)));
            std::vector<Vec3> top, bot;
            for (int j = 0; j < nu; ++j) {
                const float s = -1.0f + 2.0f * j / (nu - 1);
                const Vec3 d = dirAt(s * half, 0.0f);
                // Root: 1 mm into the crown shell (attached) and raised by the brim thickness, so the brim's underside starts at the band
                // line. Sinking the root 3 mm at band level left the underside 0.04 mm from the forehead (about 1 mm into it in motion).
                const Vec3 edge = scalp(d) + d * (p.bandEase + p.shellThickness - 0.001f) + up * p.brimThickness;
                const float len = p.brimLength * (0.12f + 0.88f * std::sqrt(std::max(0.0f, 1.0f - s * s)));
                for (int i = 0; i < nv; ++i) {
                    const float t = static_cast<float>(i) / (nv - 1);
                    const Vec3 q = edge + fwd * (len * t) - up * (p.brimCurve * s * s * t);
                    top.push_back(q);
                    bot.push_back(q - up * p.brimThickness);
                }
            }
            GarmentMesh m;
            m.vertices = top;
            m.vertices.insert(m.vertices.end(), bot.begin(), bot.end());
            const uint32_t B = static_cast<uint32_t>(top.size());
            auto id = [&](int j, int i) { return static_cast<uint32_t>(j * nv + i); };
            for (int j = 0; j + 1 < nu; ++j)
                for (int i = 0; i + 1 < nv; ++i) {
                    m.indices.insert(m.indices.end(), {id(j, i), id(j, i + 1), id(j + 1, i + 1), id(j, i), id(j + 1, i + 1), id(j + 1, i)});
                    m.indices.insert(m.indices.end(), {B + id(j, i), B + id(j + 1, i + 1), B + id(j, i + 1), B + id(j, i), B + id(j + 1, i), B + id(j + 1, i + 1)});
                }
            // Side walls: the four borders of the grid, each joining top to bottom with the winding opposite to the top grid's border edge.
            // wall(a, b): its top edge runs a -> b; every call passes a border edge the top grid traverses b -> a.
            auto wall = [&](uint32_t a, uint32_t b) { m.indices.insert(m.indices.end(), {a, b, B + b, a, B + b, B + a}); };
            for (int j = 0; j + 1 < nu; ++j) { wall(id(j, 0), id(j + 1, 0)); wall(id(j + 1, nv - 1), id(j, nv - 1)); }
            for (int i = 0; i + 1 < nv; ++i) { wall(id(0, i + 1), id(0, i)); wall(id(nu - 1, i), id(nu - 1, i + 1)); }
            m.uvs.assign(m.vertices.size(), Vec2(0.0f));
            g::appendOriented(brim.bind, std::move(m));
        }
        crown.material = fabric; brim.material = fabric; seams.material = accent; button.material = fabric;
        sweat.material.material = AccessoryMaterialId::CottonTwill; sweat.material.overrideColor = true; sweat.material.color = Vec3(0.75f, 0.72f, 0.66f);
        for (AccessoryPart* q : {&crown, &seams, &button, &sweat, &brim}) if (!q->bind.vertices.empty()) A.parts.push_back(std::move(*q));
        const BodyContact fc = head.closest(scalp(f));
        A.frame.originBind = fc.point;
        A.frame.weights = head.transferWeights(rig, fc.point);
        A.frame.anchorToSurface(head, bind);
        // Supports: the scalp under the band at eight points around it (where a cap grips the head).
        for (int k = 0; k < 8; ++k) A.frame.addSupport(head, bind, inner[k * cols / 8]);
        float wHead = 0.0f;
        for (int k = 0; k < 4; ++k) if (A.frame.weights.joint[k] == kHead) wHead += A.frame.weights.weight[k];
        const float size = band->hullPerimeter;
        A.fit = {{"band_head_circumference", size, "m"}, {"cap_size_cm", std::round(size * 100.0f + 2.0f * g::kPi * (p.bandEase) * 100.0f), "cm"},
                 {"crown_height", glm::dot(apexO - O, up), "m"}, {"front_weight_head", wHead, ""}, {"temple_channel_max_extra_ease", channelMax, "m"}};
        A.trackers.push_back(SurfaceTracker::make(head, bind, outer[0], "band_front"));
        A.trackers.push_back(SurfaceTracker::make(head, bind, outer[cols / 2], "band_back"));
        A.trackers.push_back(SurfaceTracker::make(head, bind, outer[cols / 4], "band_left"));
        A.trackers.push_back(SurfaceTracker::make(head, bind, outer[3 * cols / 4], "band_right"));
        A.ok = true;
        return A;
    }
};

} // namespace clo3d
