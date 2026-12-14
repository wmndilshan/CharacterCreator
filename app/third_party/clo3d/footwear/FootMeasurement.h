#pragma once
// Foot frame and foot measurements from the actual avatar geometry (FOOT_MEASUREMENT_AND_FITTING.md).
//
// WHAT THE AVATAR ACTUALLY PROVIDES (SMPL neutral, verified): two foot joints per side, Ankle (7/8) and Foot (10/11,
// at the ball). There are NO toe joints and no separate toe geometry: the toes are shallow relief on one surface, with no gap
// between them. About 250 vertices per foot, mean edge 1.7 cm. So toe positions, arch shape and fine contours below that scale are not
// measurable; the values marked APPROXIMATION below are derived from section geometry by documented rules, and none
// of this is an anatomical or podiatric measurement. It holds for the template body only.
//
// FOOT-LOCAL FRAME (one per foot, right-handed, identical handedness on both feet):
//   +X transverse (the character's LEFT, as in the engine), +Y vertical (up), +Z longitudinal (heel to toe);
//   origin: rearmost point of the heel, on the foot's lowest height, centred on the heel in X.
// Lateral means away from the body's mid-plane: +X on the left foot, -X on the right foot (lateralSign()).
#include "../avatar/CharacterRig.h"
#include "../avatar/BodyLandmarks.h"
#include "../scene/DeformableBodyCollider.h"
#include "FootwearTypes.h"
#include <vector>

namespace clo3d {

struct FootFrame {
    FootSide side = FootSide::Left;
    Vec3 origin{0.0f};
    Vec3 axisX{1.0f, 0.0f, 0.0f}, axisY{0.0f, 1.0f, 0.0f}, axisZ{0.0f, 0.0f, 1.0f};
    float lateralSign() const { return side == FootSide::Left ? 1.0f : -1.0f; }
    Vec3 toWorld(const Vec3& q) const { return origin + axisX * q.x + axisY * q.y + axisZ * q.z; }
    Vec3 toLocal(const Vec3& p) const { const Vec3 d = p - origin; return Vec3(glm::dot(d, axisX), glm::dot(d, axisY), glm::dot(d, axisZ)); }
    Vec3 dirToWorld(const Vec3& d) const { return axisX * d.x + axisY * d.y + axisZ * d.z; }
    Vec3 dirToLocal(const Vec3& d) const { return Vec3(glm::dot(d, axisX), glm::dot(d, axisY), glm::dot(d, axisZ)); }
};

// Cross-section of the foot at one longitudinal station (exact triangle / plane intersection), in foot-local metres.
struct FootStation {
    float z = 0.0f;
    float minX = 0.0f, maxX = 0.0f;   // transverse extent
    float bottomY = 0.0f, topY = 0.0f;
    float girth = 0.0f;               // convex-hull perimeter: what a tape around the section reads
    bool valid = false;
    float width() const { return maxX - minX; }
    float centerX() const { return 0.5f * (minX + maxX); }
};

struct FootMeasurements {
    bool valid = false;
    std::string error;
    FootSide side = FootSide::Left;
    FootFrame frame;
    int ankleJoint = kLeftAnkle, footJoint = kLeftFoot, kneeJoint = kLeftKnee;
    Vec3 ankleLocal{0.0f}, ballLocal{0.0f}, kneeLocal{0.0f};   // joint positions, foot-local
    float groundWorldY = 0.0f;   // lowest foot vertex, world
    float length = 0.0f;         // heel to toe tip along Z
    float maxWidth = 0.0f;
    float ballWidth = 0.0f;      // section width at the Foot joint
    float heelWidth = 0.0f;      // section width at 15 % of the length (APPROXIMATION of the heel seat)
    float instepHeight = 0.0f;   // section top at 55 % of the length (APPROXIMATION of the instep station)
    float instepGirth = 0.0f;
    float ankleHeight = 0.0f;    // Ankle joint above the foot's lowest height
    float ankleCircumference = 0.0f;   // smallest hull girth in the leg between 3 and 15 cm above the Ankle joint
    float ankleCircumferenceY = 0.0f;  // foot-local height of that section
    float calfCircumference = 0.0f;    // largest hull girth between the ankle section and 5 cm below the knee joint
    // APPROXIMATION: SMPL's toes are relief with no gap between them. Toe post = 80 % of the length, one third of the section width in from
    // the medial edge, on the footbed. This is a rule, not a located anatomical landmark.
    Vec3 toePostLocal{0.0f};
    Vec3 heelBackLocal{0.0f}, toeTipLocal{0.0f};
    std::vector<FootStation> stations;
    size_t footVertexCount = 0;
    // Share of the Foot joint (against Ankle) in the avatar's own skin weights, per station, non-decreasing toward the toe. SMPL
    // blends over about 20 cm, nearly the whole foot. Only the far ends are clamped: below a share of 0.03 the sole is exactly rigid on
    // the Ankle joint (the heel seat) and above 0.93 exactly rigid on the Foot joint (the toe). Between them it keeps the skin's own
    // profile: a stiffer sole leaves the heel vertices, which carry a small Foot share, sinking through it when the ball joint turns
    // (measured 11.8 mm at 60 degrees with the rigid heel ending at a share of 0.1).
    std::vector<float> foreWeight;
    float foreWeightAt(float z) const {
        if (foreWeight.empty()) return z > ballLocal.z ? 1.0f : 0.0f;
        if (z <= stations.front().z) return foreWeight.front();
        if (z >= stations.back().z) return foreWeight.back();
        const float f = (z - stations.front().z) / std::max(1e-6f, stations.back().z - stations.front().z) * static_cast<float>(stations.size() - 1);
        const size_t i = std::min(static_cast<size_t>(f), stations.size() - 2);
        return foreWeight[i] + (foreWeight[i + 1] - foreWeight[i]) * (f - static_cast<float>(i));
    }

    // Linear interpolation over the stations (clamped).
    FootStation stationAt(float z) const {
        if (stations.empty()) return {};
        if (z <= stations.front().z) return stations.front();
        if (z >= stations.back().z) return stations.back();
        const float f = (z - stations.front().z) / std::max(1e-6f, stations.back().z - stations.front().z) * static_cast<float>(stations.size() - 1);
        const size_t i = std::min(static_cast<size_t>(f), stations.size() - 2);
        const float t = f - static_cast<float>(i);
        const FootStation& a = stations[i]; const FootStation& b = stations[i + 1];
        FootStation s;
        s.z = z; s.valid = a.valid && b.valid;
        s.minX = a.minX + (b.minX - a.minX) * t; s.maxX = a.maxX + (b.maxX - a.maxX) * t;
        s.bottomY = a.bottomY + (b.bottomY - a.bottomY) * t; s.topY = a.topY + (b.topY - a.topY) * t;
        s.girth = a.girth + (b.girth - a.girth) * t;
        return s;
    }
};

// Surface query against one leg below the knee (bind pose). A private collider keeps footwear construction independent
// of the live simulation collider and of the other leg.
class FootSurfaceQuery {
public:
    bool build(const GarmentMesh& bind, const CharacterRig& rig, FootSide side) {
        const bool left = side == FootSide::Left;
        std::vector<char> keep(bind.indices.size() / 3, 0);
        for (size_t t = 0; t < keep.size(); ++t) {
            bool in = true;
            for (int k = 0; k < 3 && in; ++k) {
                const int s = rig.vertexSegment[bind.indices[3 * t + k]];
                in = left ? (s == kLeftKnee || s == kLeftAnkle || s == kLeftFoot) : (s == kRightKnee || s == kRightAnkle || s == kRightFoot);
            }
            keep[t] = in ? 1 : 0;
        }
        return collider_.build(bind, keep);
    }
    bool valid() const { return collider_.valid(); }
    BodyContact closest(const Vec3& worldPoint) const { return collider_.closest(worldPoint); }
    const DeformableBodyCollider& collider() const { return collider_; }
private:
    DeformableBodyCollider collider_;
};

class FootMeasurer {
public:
    // `joints` overrides the rest joints when `bind` is a posed body (the foot posed for a heel).
    static FootMeasurements measure(const GarmentMesh& bind, const CharacterRig& rig, FootSide side, int stationCount = 41, const std::array<Vec3, kSmplJointCount>* joints = nullptr) {
        FootMeasurements m;
        m.side = side;
        if (!rig.valid() || rig.vertexSegment.size() != bind.vertices.size()) { m.error = "rig has no per-vertex segments"; return m; }
        const bool left = side == FootSide::Left;
        m.ankleJoint = left ? kLeftAnkle : kRightAnkle;
        m.footJoint = left ? kLeftFoot : kRightFoot;
        m.kneeJoint = left ? kLeftKnee : kRightKnee;
        // Foot surface: vertices whose dominant skin influence is the Ankle or Foot joint of this side.
        std::vector<uint32_t> foot;
        for (uint32_t i = 0; i < bind.vertices.size(); ++i) {
            const int s = rig.vertexSegment[i];
            if (s == m.ankleJoint || s == m.footJoint) foot.push_back(i);
        }
        m.footVertexCount = foot.size();
        if (foot.size() < 20) { m.error = "too few foot vertices"; return m; }
        float minY = 1e9f, minZ = 1e9f, maxZ = -1e9f;
        for (uint32_t i : foot) { const Vec3& p = bind.vertices[i]; minY = std::min(minY, p.y); minZ = std::min(minZ, p.z); maxZ = std::max(maxZ, p.z); }
        // Heel and toe references: the mean of the vertices within 1 cm of the extreme ends.
        Vec3 heel(0.0f), toe(0.0f); int nh = 0, nt = 0;
        for (uint32_t i : foot) {
            const Vec3& p = bind.vertices[i];
            if (p.z < minZ + 0.01f) { heel += p; ++nh; }
            if (p.z > maxZ - 0.01f) { toe += p; ++nt; }
        }
        heel /= static_cast<float>(std::max(nh, 1)); toe /= static_cast<float>(std::max(nt, 1));
        FootFrame f;
        f.side = side;
        Vec3 forward = toe - heel; forward.y = 0.0f;
        f.axisZ = glm::normalize(forward);
        f.axisY = Vec3(0.0f, 1.0f, 0.0f);
        f.axisX = glm::normalize(glm::cross(f.axisY, f.axisZ));
        // Rearmost and foremost extents along the measured axis.
        float z0 = 1e9f, z1 = -1e9f;
        for (uint32_t i : foot) { const float z = glm::dot(bind.vertices[i] - heel, f.axisZ); z0 = std::min(z0, z); z1 = std::max(z1, z); }
        f.origin = heel + f.axisZ * z0;
        f.origin.y = minY;
        m.frame = f;
        m.groundWorldY = minY;
        m.length = z1 - z0;
        const std::array<Vec3, kSmplJointCount>& J = joints ? *joints : rig.restJoints;
        m.ankleLocal = f.toLocal(J[m.ankleJoint]);
        m.ballLocal = f.toLocal(J[m.footJoint]);
        m.kneeLocal = f.toLocal(J[m.kneeJoint]);
        m.ankleHeight = m.ankleLocal.y;
        m.heelBackLocal = Vec3(0.0f);

        // Stations: exact plane sections of the foot-segment triangles.
        m.stations.resize(stationCount);
        for (int k = 0; k < stationCount; ++k) {
            FootStation& s = m.stations[k];
            s.z = m.length * (0.01f + 0.98f * static_cast<float>(k) / static_cast<float>(stationCount - 1));
            std::vector<Vec2> pts;
            forEachSectionPoint(bind, rig, m, f, Vec3(0, 0, 1), s.z, [&](const Vec3& q) { pts.push_back(Vec2(q.x, q.y)); }, /*footOnly=*/true);
            if (pts.empty()) continue;
            s.minX = s.bottomY = 1e9f; s.maxX = s.topY = -1e9f;
            for (const Vec2& q : pts) { s.minX = std::min(s.minX, q.x); s.maxX = std::max(s.maxX, q.x); s.bottomY = std::min(s.bottomY, q.y); s.topY = std::max(s.topY, q.y); }
            s.girth = convexHullPerimeter(pts);
            s.valid = true;
        }
        fillInvalidStations(m);
        // Skin-weight profile across the ball: a Gaussian-weighted mean over the foot's vertices at each station.
        m.foreWeight.assign(m.stations.size(), 0.0f);
        for (size_t k = 0; k < m.stations.size(); ++k) {
            double sum = 0.0, total = 0.0;
            for (uint32_t i : foot) {
                const float dz = f.toLocal(bind.vertices[i]).z - m.stations[k].z;
                const double g = std::exp(-0.5 * dz * dz / (0.006 * 0.006));
                if (g < 1e-4) continue;
                float fore = 0.0f, rear = 0.0f;
                for (int a = 0; a < 4; ++a) {
                    if (rig.skin[i].joint[a] == m.footJoint) fore += rig.skin[i].weight[a];
                    if (rig.skin[i].joint[a] == m.ankleJoint) rear += rig.skin[i].weight[a];
                }
                if (fore + rear <= 0.0f) continue;
                sum += g * fore / (fore + rear);
                total += g;
            }
            m.foreWeight[k] = total > 0.0 ? static_cast<float>(sum / total) : (k > 0 ? m.foreWeight[k - 1] : 0.0f);
        }
        for (size_t k = 1; k < m.foreWeight.size(); ++k) m.foreWeight[k] = std::max(m.foreWeight[k], m.foreWeight[k - 1]);
        for (float& w : m.foreWeight) w = std::clamp((w - 0.03f) / 0.90f, 0.0f, 1.0f);
        for (const FootStation& s : m.stations) m.maxWidth = std::max(m.maxWidth, s.width());
        m.ballWidth = m.stationAt(m.ballLocal.z).width();
        m.heelWidth = m.stationAt(0.15f * m.length).width();
        const FootStation inst = m.stationAt(0.55f * m.length);
        m.instepHeight = inst.topY;
        m.instepGirth = inst.girth;
        // Leg girths: horizontal sections of the shin segment.
        m.ankleCircumference = 1e9f;
        for (float y = m.ankleHeight + 0.03f; y <= m.ankleHeight + 0.15f; y += 0.005f) {
            const float g = legGirth(bind, rig, m, y);
            if (g > 0.0f && g < m.ankleCircumference) { m.ankleCircumference = g; m.ankleCircumferenceY = y; }
        }
        if (m.ankleCircumference > 1e8f) m.ankleCircumference = 0.0f;
        for (float y = m.ankleCircumferenceY; y <= m.kneeLocal.y - 0.05f; y += 0.01f) m.calfCircumference = std::max(m.calfCircumference, legGirth(bind, rig, m, y));
        const FootStation tp = m.stationAt(0.80f * m.length);
        const float medial = left ? tp.minX : tp.maxX, inward = left ? 1.0f : -1.0f;
        m.toePostLocal = Vec3(medial + inward * tp.width() / 3.0f, tp.bottomY, 0.80f * m.length);
        const FootStation tip = m.stationAt(m.length);
        m.toeTipLocal = Vec3(tip.centerX(), tip.bottomY, m.length);
        m.valid = m.length > 0.05f && m.maxWidth > 0.02f;
        if (!m.valid) m.error = "implausible foot extents";
        return m;
    }

    static std::vector<uint32_t> footVertexIndices(const CharacterRig& rig, const FootMeasurements& m) {
        std::vector<uint32_t> out;
        for (uint32_t i = 0; i < rig.vertexSegment.size(); ++i) {
            const int s = rig.vertexSegment[i];
            if (s == m.ankleJoint || s == m.footJoint) out.push_back(i);
        }
        return out;
    }

    // Hull girth of the leg (Knee, Ankle segments of this side) in the horizontal plane at foot-local height y.
    static float legGirth(const GarmentMesh& bind, const CharacterRig& rig, const FootMeasurements& m, float y) {
        std::vector<Vec2> pts;
        forEachSectionPoint(bind, rig, m, m.frame, Vec3(0, 1, 0), y, [&](const Vec3& q) { pts.push_back(Vec2(q.x, q.z)); }, /*footOnly=*/false);
        return convexHullPerimeter(pts);
    }

private:
    template <typename F>
    static void forEachSectionPoint(const GarmentMesh& bind, const CharacterRig& rig, const FootMeasurements& m, const FootFrame& f,
                                    const Vec3& localNormal, float offset, F&& emit, bool footOnly) {
        for (size_t t = 0; t + 2 < bind.indices.size(); t += 3) {
            const uint32_t id[3] = {bind.indices[t], bind.indices[t + 1], bind.indices[t + 2]};
            bool ok = true;
            for (uint32_t v : id) {
                const int s = rig.vertexSegment[v];
                ok = ok && (s == m.ankleJoint || s == m.footJoint || (!footOnly && s == m.kneeJoint));
            }
            if (!ok) continue;
            for (int k = 0; k < 3; ++k) {
                const Vec3 a = f.toLocal(bind.vertices[id[k]]), b = f.toLocal(bind.vertices[id[(k + 1) % 3]]);
                const float da = glm::dot(a, localNormal) - offset, db = glm::dot(b, localNormal) - offset;
                if (da * db > 0.0f || da == db) continue;
                emit(a + (b - a) * (da / (da - db)));
            }
        }
    }
    static void fillInvalidStations(FootMeasurements& m) {
        for (size_t k = 0; k < m.stations.size(); ++k) {
            if (m.stations[k].valid) continue;
            size_t j = k;
            while (j < m.stations.size() && !m.stations[j].valid) ++j;
            const size_t src = j < m.stations.size() ? j : (k > 0 ? k - 1 : k);
            const float z = m.stations[k].z;
            m.stations[k] = m.stations[src];
            m.stations[k].z = z;
        }
    }
};

} // namespace clo3d
