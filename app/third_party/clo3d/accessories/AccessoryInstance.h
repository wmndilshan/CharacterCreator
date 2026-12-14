#pragma once
// A built accessory (ACCESSORIES_ARCHITECTURE.md, "Definition, instance, assembly"). AccessoryDefinition (AccessoryDefinition.h) is
// the serialisable configuration; an AccessoryAssembly is what a factory builds from it and the measured avatar: bind-space parts,
// their bindings, the fit report and the trackers used to measure attachment. Geometry is in BIND space (the avatar's T-pose, metres,
// +Y up, +Z forward, +X the avatar's left); pose() maps it to the current pose.
#include "AccessoryAttachment.h"
#include "AccessoryGeometry.h"
#include "AccessoryMaterials.h"
#include "AccessoryTypes.h"
#include <string>
#include <vector>

namespace clo3d {

enum class AccessoryBinding : uint8_t { Rigid, Skinned, Simulated };

struct AccessoryPart {
    std::string name;
    AccessoryMaterialSlot material;
    AccessoryBinding binding = AccessoryBinding::Rigid;
    GarmentMesh bind;                     // bind-space geometry
    GarmentMesh posed;
    std::vector<SkinInfluences> skin;     // Skinned: one per vertex
    // Skinned, surface-following (optional, one per vertex): the closest body point (render-vertex triangle + barycentric) and the
    // vertex's offset from it in the fitted state. Posed = that point on the POSED body (which includes pose correctives) + the offset
    // turned by the vertex's blended joint rotation. Plain LBS of the vertex ignores the correctives and was measured to sink a watch
    // strap 3-5 mm into the forearm (ACCESSORIES_MOTION_MATRIX.md).
    struct Follow { std::array<uint32_t, 3> v{0, 0, 0}; Vec3 w{1.0f, 0.0f, 0.0f}; Vec3 offset{0.0f}; };
    std::vector<Follow> follow;
    void bindToSurface(const BodyRegion& region, const GarmentMesh& body, const CharacterRig& rig) {
        skin.clear(); follow.clear();
        for (const Vec3& p : bind.vertices) {
            const BodyContact c = region.closest(p);
            Follow f;
            for (int k = 0; k < 3; ++k) f.v[k] = region.collider().triangleRenderVertex(c.triangle, k);
            f.w = c.barycentric;
            f.offset = p - (body.vertices[f.v[0]] * f.w.x + body.vertices[f.v[1]] * f.w.y + body.vertices[f.v[2]] * f.w.z);
            follow.push_back(f);
            skin.push_back(region.transferWeights(rig, p));
        }
    }
    bool contactsBody = true;            // included in body-clearance measurement
    bool renderable = true;               // false: built and measured but not drawn by default (lenses: the renderer has no transparency)
};

// A named fit measurement taken in the fitted (bind) state.
struct AccessoryFitValue { std::string name; float value = 0.0f; std::string unit; };

struct AccessoryAssembly {
    bool ok = false;
    std::string error;
    AccessoryKind kind = AccessoryKind::None;
    RigidBinding frame;
    std::vector<AccessoryPart> parts;
    std::vector<AccessoryFitValue> fit;
    std::vector<SurfaceTracker> trackers;
    std::vector<int> contactJoints;       // body segments (dominant joint) whose surface this accessory is measured against
    Vec3 contactCentre{0.0f};             // optional runtime contact neighbourhood (bind space); radius 0 = whole segments
    float contactRadius = 0.0f;
    std::vector<std::pair<std::string, Vec3>> bindPoints;   // named construction points (bind space), e.g. lug attachment points
    Vec3 bindPoint(const std::string& name) const { for (auto& [k, v] : bindPoints) if (k == name) return v; return Vec3(0.0f); }
    Mat4 posedFrame{1.0f};

    AccessoryPart* part(const std::string& name) { for (auto& p : parts) if (p.name == name) return &p; return nullptr; }
    const AccessoryPart* part(const std::string& name) const { for (auto& p : parts) if (p.name == name) return &p; return nullptr; }
    float fitValue(const std::string& name, float fallback = 0.0f) const { for (auto& f : fit) if (f.name == name) return f.value; return fallback; }

    // Rigid and Skinned parts from the pose. Simulated parts are written by their own model (left untouched here).
    void pose(const PoseEvaluation& eval, const std::vector<Vec3>* posedBody = nullptr) {
        posedFrame = frame.pose(eval, posedBody);
        for (AccessoryPart& p : parts) {
            if (p.binding == AccessoryBinding::Simulated) continue;
            const size_t n = p.bind.vertices.size();
            p.posed.vertices.resize(n);
            if (p.binding == AccessoryBinding::Rigid)
                for (size_t i = 0; i < n; ++i) p.posed.vertices[i] = Vec3(posedFrame * Vec4(p.bind.vertices[i], 1.0f));
            else if (posedBody && p.follow.size() == n) {
                const std::vector<Vec3>& b = *posedBody;
                for (size_t i = 0; i < n; ++i) {
                    const AccessoryPart::Follow& f = p.follow[i];
                    p.posed.vertices[i] = b[f.v[0]] * f.w.x + b[f.v[1]] * f.w.y + b[f.v[2]] * f.w.z + blendedRotation(eval, p.skin[i]) * f.offset;
                }
            } else
                for (size_t i = 0; i < n; ++i) p.posed.vertices[i] = skinPoint(eval, p.skin[i], p.bind.vertices[i]);
            if (p.posed.indices.size() != p.bind.indices.size()) { p.posed.indices = p.bind.indices; p.posed.uvs = p.bind.uvs; }
            p.posed.computeNormals();
        }
    }

    size_t vertexCount() const { size_t n = 0; for (auto& p : parts) n += p.bind.vertices.size(); return n; }
    size_t triangleCount() const { size_t n = 0; for (auto& p : parts) n += p.bind.indices.size() / 3; return n; }
};

} // namespace clo3d
