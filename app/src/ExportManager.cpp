#include "ExportManager.hpp"
#include "MeshLoader.hpp"

#include "nlohmann/json.hpp"

#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <map>

namespace fs = std::filesystem;

namespace fb {

ExportReport ExportManager::exportCurrentAssembly(
    const FaceMeshData& mesh,
    const NoseParams& noseParams,
    const ExpressionParams& exprParams,
    const std::string& outputDir,
    const std::string& baseName,
    bool verifyReload) {

    auto t0 = std::chrono::high_resolution_clock::now();
    ExportReport rep;

    try {
        fs::create_directories(outputDir);
    } catch (const std::exception& e) {
        rep.message = std::string("Failed to create export dir: ") + e.what();
        return rep;
    }

    fs::path outDir(outputDir);
    fs::path objPath = outDir / (baseName + ".obj");
    fs::path mtlPath = outDir / (baseName + ".mtl");
    fs::path metaPath = outDir / (baseName + "_metadata.json");
    rep.objPath = objPath.string();
    rep.mtlPath = mtlPath.string();
    rep.metadataPath = metaPath.string();

    // 1) Write MTL and copy albedo texture(s) into outputDir for clean self-contained reload
    {
        std::ofstream mfs(mtlPath);
        if (!mfs.is_open()) {
            rep.message = "Failed to open MTL output: " + mtlPath.string();
            return rep;
        }
        mfs << "# FaceBuilder Phase N1.1 Exported Materials\n";
        for (const auto& grp : mesh.drawGroups) {
            auto it = mesh.materials.find(grp.materialName);
            MaterialProps props;
            if (it != mesh.materials.end()) props = it->second;
            else props.name = grp.materialName;

            // Convert linear Kd back to sRGB for standard OBJ/MTL interoperability
            glm::vec3 kdSrgb(
                std::pow(std::clamp(props.baseColor.r, 0.0f, 1.0f), 1.0f / 2.2f),
                std::pow(std::clamp(props.baseColor.g, 0.0f, 1.0f), 1.0f / 2.2f),
                std::pow(std::clamp(props.baseColor.b, 0.0f, 1.0f), 1.0f / 2.2f));

            mfs << "\nnewmtl " << grp.materialName << "\n";
            mfs << std::fixed << std::setprecision(5)
                << "Kd " << kdSrgb.r << " " << kdSrgb.g << " " << kdSrgb.b << "\n"
                << "Ks " << props.specular.r << " " << props.specular.g << " " << props.specular.b << "\n"
                << "Ns " << std::clamp((1.0f - props.roughness) * 180.0f, 4.0f, 200.0f) << "\n";

            if (props.useTexture && !props.diffuseTexPath.empty() && fs::exists(props.diffuseTexPath)) {
                std::string safeMat = grp.materialName;
                for (char& ch : safeMat) {
                    if (!std::isalnum(static_cast<unsigned char>(ch))) ch = '_';
                }
                std::string texName = baseName + "_" + safeMat + ".png";
                fs::path dstTex = outDir / texName;
                std::error_code ec;
                if (fs::weakly_canonical(props.diffuseTexPath, ec) != fs::weakly_canonical(dstTex, ec)) {
                    fs::remove(dstTex, ec);   // MinGW libstdc++: overwrite_existing fails with "File exists"
                    fs::copy_file(props.diffuseTexPath, dstTex, ec);
                }
                if (rep.texturePath.empty()) rep.texturePath = dstTex.string();
                mfs << "map_Kd " << texName << "\n";
            }
        }
    }

    // 2) Write pose-accurate OBJ matching currentPositions & currentNormals
    {
        std::ofstream ofs(objPath);
        if (!ofs.is_open()) {
            rep.message = "Failed to open OBJ output: " + objPath.string();
            return rep;
        }
        ofs << "# FaceBuilder Phase N1.1 Native Export\n";
        ofs << "mtllib " << baseName << ".mtl\n";
        ofs << std::fixed << std::setprecision(7);

        for (const auto& p : mesh.currentPositions) {
            ofs << "v " << p.x << " " << p.y << " " << p.z << "\n";
        }
        for (const auto& uv : mesh.texCoords) {
            ofs << "vt " << uv.x << " " << uv.y << "\n";
        }
        for (const auto& n : mesh.currentNormals) {
            ofs << "vn " << n.x << " " << n.y << " " << n.z << "\n";
        }

        std::string lastMat;
        bool hasTex = !mesh.texCoords.empty();
        bool hasNorm = mesh.currentNormals.size() == mesh.currentPositions.size();

        for (const auto& f : mesh.sourceFaces) {
            if (f.materialName != lastMat) {
                lastMat = f.materialName;
                ofs << "usemtl " << lastMat << "\n";
            }
            ofs << "f";
            for (int k = 0; k < 3; ++k) {
                int v1 = f.corners[k].vIdx + 1;
                int vt1 = f.corners[k].vtIdx + 1;
                ofs << " " << v1;
                if (hasTex && f.corners[k].vtIdx >= 0) {
                    if (hasNorm) ofs << "/" << vt1 << "/" << v1;
                    else ofs << "/" << vt1;
                } else if (hasNorm) {
                    ofs << "//" << v1;
                }
            }
            ofs << "\n";
        }
    }

    // 3) Compute bounding box & write export metadata JSON
    glm::vec3 bmin(1e9f), bmax(-1e9f);
    for (const auto& p : mesh.currentPositions) {
        bmin = glm::min(bmin, p);
        bmax = glm::max(bmax, p);
    }

    nlohmann::json meta;
    meta["vertex_count"] = mesh.currentPositions.size();
    meta["face_count"] = mesh.sourceFaces.size();
    meta["uv_count"] = mesh.texCoords.size();
    meta["normal_count"] = mesh.currentNormals.size();
    meta["bbox_min_m"] = {bmin.x, bmin.y, bmin.z};
    meta["bbox_max_m"] = {bmax.x, bmax.y, bmax.z};
    meta["nose_params"] = {
        {"bridge_height_mm", noseParams.bridgeHeightMm},
        {"bridge_width_mm", noseParams.bridgeWidthMm},
        {"dorsum_curvature_mm", noseParams.dorsumCurvatureMm},
        {"tip_projection_mm", noseParams.tipProjectionMm},
        {"tip_rotation_deg", noseParams.tipRotationDeg},
        {"tip_width_mm", noseParams.tipWidthMm},
        {"alar_width_mm", noseParams.alarWidthMm},
        {"alar_flare_mm", noseParams.alarFlareMm},
        {"nostril_width_mm", noseParams.nostrilWidthMm},
        {"nostril_orientation_deg", noseParams.nostrilOrientationDeg},
        {"columella_projection_mm", noseParams.columellaProjectionMm},
        {"nostril_depth_offset_mm", noseParams.nostrilDepthOffsetMm}
    };
    meta["expression_params"] = {
        {"preset", static_cast<int>(exprParams.preset)},
        {"smile_weight", exprParams.smileWeight},
        {"open_smile_weight", exprParams.openSmileWeight},
        {"lip_purse_weight", exprParams.lipPurseWeight},
        {"speech_weight", exprParams.speechWeight},
        {"jaw_angle_deg", exprParams.jawAngleDeg},
        {"eye_yaw_deg", exprParams.eyeYawDeg},
        {"eye_pitch_deg", exprParams.eyePitchDeg},
        {"eyelid_blink", exprParams.eyelidBlink},
        {"identity_blend", exprParams.identityBlend}, {"photo_flame_weight", exprParams.photoFlameWeight},
        {"au_AU12_L", exprParams.au[0]}, {"au_AU12_R", exprParams.au[1]}, {"au_AU6_L", exprParams.au[2]},
        {"au_AU6_R", exprParams.au[3]}, {"au_AU10", exprParams.au[4]}, {"au_AU25", exprParams.au[5]},
        {"smile_macro", exprParams.useSmileMacro}, {"smile_intensity", exprParams.smileIntensity},
        {"smile_asymmetry", exprParams.asymmetry}
    };

    {
        std::ofstream jfs(metaPath);
        if (jfs.is_open()) {
            jfs << meta.dump(2) << "\n";
        }
    }

    rep.exportedVertices = mesh.currentPositions.size();
    rep.exportedFaces = mesh.sourceFaces.size();
    rep.exportedUVs = mesh.texCoords.size();
    rep.exportedNormals = mesh.currentNormals.size();

    if (verifyReload) {
        FaceMeshData reloaded;
        std::string err;
        if (MeshLoader::loadOBJ(objPath.string(), reloaded, err) &&
            reloaded.restPositions.size() == mesh.currentPositions.size() &&
            reloaded.sourceFaces.size() == mesh.sourceFaces.size()) {
            double maxErrMm = 0.0;
            for (size_t i = 0; i < mesh.currentPositions.size(); ++i) {
                double d = static_cast<double>(glm::length(reloaded.restPositions[i] - mesh.currentPositions[i])) * 1000.0;
                if (d > maxErrMm) maxErrMm = d;
            }
            rep.reloadVerified = (maxErrMm < 0.01);
            rep.reloadMaxVertexErrorMm = maxErrMm;
        } else {
            rep.reloadVerified = false;
            rep.message = "Reload verification failed: " + err;
        }
    }

    auto t1 = std::chrono::high_resolution_clock::now();
    rep.exportTimeMs = std::chrono::duration<double, std::milli>(t1 - t0).count();
    rep.success = true;
    if (rep.message.empty()) {
        rep.message = "Exported OBJ/MTL/JSON cleanly";
    }
    return rep;
}

} // namespace fb

