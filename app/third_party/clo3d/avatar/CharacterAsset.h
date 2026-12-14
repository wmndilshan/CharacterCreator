#pragma once
// Loads a human avatar OBJ into the separated character representation used by the desktop app:
// render mesh (+ authored UVs), SMPL-24 rig with skin weights, collision-triangle selection and body landmarks.
#include "../geometry/ObjImporter.h"
#include "BodyLandmarks.h"
#include <string>

namespace clo3d {

struct CharacterAsset {
    bool ok = false;
    std::string error;
    std::string name;
    GarmentMesh renderMesh;        // bind pose
    CharacterRig rig;
    BodyLandmarks landmarks;
    MeshTopologyReport topology;
    size_t groupCount = 0;
    bool hasAuthoredUVs = false;

    static CharacterAsset loadObj(const std::string& path, double unitScale, UpAxis up, const std::string& name) {
        CharacterAsset a;
        a.name = name;
        const auto imported = importObjFile(path, ObjImportOptions{unitScale, up, 0.0, true});
        if (!imported.ok) { a.error = imported.error; return a; }
        a.renderMesh = imported.mesh;
        a.topology = imported.report;
        a.groupCount = imported.groupNames.size();
        a.hasAuthoredUVs = imported.vertexTexcoords.size() == a.renderMesh.vertices.size();
        if (a.hasAuthoredUVs) {
            a.renderMesh.uvs = imported.vertexTexcoords;
        } else {
            a.renderMesh.uvs.assign(a.renderMesh.vertices.size(), Vec2(0.0f));
            for (size_t i = 0; i < a.renderMesh.vertices.size(); ++i) a.renderMesh.uvs[i] = Vec2(a.renderMesh.vertices[i].x, a.renderMesh.vertices[i].y);
        }
        a.rig = CharacterRigBuilder::fromSegmentedMesh(a.renderMesh, imported.groupNames, imported.triangleGroup);
        if (!a.rig.valid()) a.rig = CharacterRigBuilder::fromBoundingBox(a.renderMesh);
        a.landmarks = BodyLandmarks::measure(a.renderMesh, a.rig);
        a.ok = true;
        return a;
    }
};

} // namespace clo3d
