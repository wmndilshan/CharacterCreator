#include "MeshLoader.hpp"

#include "nlohmann/json.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <map>
#include <unordered_set>
#include <sstream>

namespace fs = std::filesystem;

namespace fb {

namespace {

std::string trim(const std::string& s) {
    size_t b = 0;
    while (b < s.size() && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    size_t e = s.size();
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    return s.substr(b, e - b);
}

FaceCorner parseCornerToken(const std::string& tok, int32_t numV, int32_t numVt, int32_t numVn) {
    FaceCorner c{};
    size_t s1 = tok.find('/');
    if (s1 == std::string::npos) {
        int32_t idx = std::stoi(tok);
        c.vIdx = idx > 0 ? idx - 1 : numV + idx;
        return c;
    }
    std::string p1 = tok.substr(0, s1);
    c.vIdx = std::stoi(p1);
    c.vIdx = c.vIdx > 0 ? c.vIdx - 1 : numV + c.vIdx;

    size_t s2 = tok.find('/', s1 + 1);
    if (s2 == std::string::npos) {
        std::string p2 = tok.substr(s1 + 1);
        if (!p2.empty()) {
            int32_t idx = std::stoi(p2);
            c.vtIdx = idx > 0 ? idx - 1 : numVt + idx;
        }
        return c;
    }

    std::string p2 = tok.substr(s1 + 1, s2 - s1 - 1);
    std::string p3 = tok.substr(s2 + 1);
    if (!p2.empty()) {
        int32_t idx = std::stoi(p2);
        c.vtIdx = idx > 0 ? idx - 1 : numVt + idx;
    }
    if (!p3.empty()) {
        int32_t idx = std::stoi(p3);
        c.vnIdx = idx > 0 ? idx - 1 : numVn + idx;
    }
    return c;
}

float defaultSubunitForMaterial(const std::string& matName) {
    std::string lower = matName;
    for (char& ch : lower) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    if (lower.find("eyeleft") != std::string::npos || lower.find("eyeright") != std::string::npos || lower.find("eye_l") != std::string::npos || lower.find("eye_r") != std::string::npos) return 12.0f;
    if (lower.find("hairtie") != std::string::npos) return 13.0f;
    if (lower.find("eyelash") != std::string::npos) return 14.0f;
    if (lower.find("vestibule") != std::string::npos || lower.find("nostril") != std::string::npos) return 6.0f;
    if (lower.find("teeth") != std::string::npos) return 8.0f;
    if (lower.find("gingiva") != std::string::npos) return 9.0f;
    if (lower.find("tongue") != std::string::npos) return 10.0f;
    if (lower.find("oral") != std::string::npos || lower.find("cavity") != std::string::npos || lower.find("palate") != std::string::npos) return 11.0f;
    if (lower.find("lip") != std::string::npos) return 7.0f;
    return 0.0f;
}

void applySemanticMaterialTuning(MaterialProps& mat) {
    std::string lower = mat.name;
    for (char& ch : lower) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));

    if (lower.find("teeth") != std::string::npos) {
        mat.roughness = 0.24f;
        mat.specularStrength = 1.10f;
        mat.ao = 0.82f;
        mat.wrapSSS = 0.06f;
        mat.useTexture = false;
    } else if (lower.find("gingiva") != std::string::npos) {
        mat.roughness = 0.30f;
        mat.specularStrength = 0.90f;
        mat.ao = 0.72f;
        mat.wrapSSS = 0.28f;
        mat.useTexture = false;
    } else if (lower.find("tongue") != std::string::npos) {
        mat.roughness = 0.36f;
        mat.specularStrength = 0.75f;
        mat.ao = 0.68f;
        mat.wrapSSS = 0.30f;
        mat.useTexture = false;
    } else if (lower.find("innerlip") != std::string::npos) {
        mat.roughness = 0.38f;
        mat.specularStrength = 0.55f;
        mat.ao = 0.85f;
        mat.wrapSSS = 0.35f;
        mat.useTexture = false;
    } else if (lower.find("oral") != std::string::npos || lower.find("cavity") != std::string::npos || lower.find("palate") != std::string::npos || lower.find("cheek") != std::string::npos) {
        mat.roughness = 0.68f;
        mat.specularStrength = 0.22f;
        mat.ao = 0.38f;
        mat.wrapSSS = 0.12f;
        mat.useTexture = false;
    } else if (lower.find("eyeleft") != std::string::npos || lower.find("eyeright") != std::string::npos || lower.find("eye_l") != std::string::npos || lower.find("eye_r") != std::string::npos) {
        mat.roughness = 0.05f;
        mat.specularStrength = 1.35f;
        mat.ao = 1.0f;
        mat.wrapSSS = 0.14f;
        if (!mat.diffuseTexPath.empty()) mat.useTexture = true;
    } else if (lower.find("hairtie") != std::string::npos) {
        mat.roughness = 0.56f;
        mat.specularStrength = 0.35f;
        mat.ao = 0.90f;
        mat.wrapSSS = 0.02f;
        mat.useTexture = false;
    } else if (lower.find("eyelash") != std::string::npos) {
        mat.roughness = 0.38f;
        mat.specularStrength = 0.24f;
        mat.ao = 0.72f;
        mat.wrapSSS = 0.0f;
        mat.useTexture = false;
    } else if (lower.find("vestibule") != std::string::npos) {
        mat.roughness = 0.85f;
        mat.specularStrength = 0.12f;
        mat.ao = 0.30f;
        mat.wrapSSS = 0.05f;
    } else {
        // Facial skin / head (skin_integration_contract prior ~0.444 -> tuned with micro-pore normal)
        mat.roughness = 0.48f;
        mat.specularStrength = 0.52f;
        mat.wrapSSS = 0.28f;
        if (!mat.diffuseTexPath.empty()) {
            mat.useTexture = true;
        }
    }
}

} // namespace

bool MeshLoader::loadMTL(const std::string& mtlPath, std::unordered_map<std::string, MaterialProps>& materials, std::string& outError) {
    std::ifstream ifs(mtlPath);
    if (!ifs.is_open()) {
        outError = "Cannot open MTL file: " + mtlPath;
        return false;
    }

    fs::path mtlDir = fs::path(mtlPath).parent_path();
    MaterialProps* current = nullptr;
    std::string line;

    while (std::getline(ifs, line)) {
        line = trim(line);
        if (line.empty() || line[0] == '#') continue;

        std::istringstream iss(line);
        std::string key;
        iss >> key;

        if (key == "newmtl") {
            std::string name;
            iss >> name;
            MaterialProps props;
            props.name = name;
            materials[name] = props;
            current = &materials[name];
        } else if (current) {
            if (key == "Kd") {
                float r = 0.8f, g = 0.6f, b = 0.5f;
                iss >> r >> g >> b;
                // Convert sRGB Kd to linear RGB roughly for physically plausible PBR
                current->baseColor = glm::vec3(std::pow(std::max(r, 0.0f), 2.2f),
                                               std::pow(std::max(g, 0.0f), 2.2f),
                                               std::pow(std::max(b, 0.0f), 2.2f));
            } else if (key == "Ks") {
                float r = 0.15f, g = 0.15f, b = 0.15f;
                iss >> r >> g >> b;
                current->specular = glm::vec3(r, g, b);
            } else if (key == "Ns") {
                float ns = 20.0f;
                iss >> ns;
                float r = std::clamp(1.0f - std::sqrt(std::clamp(ns / 200.0f, 0.0f, 1.0f)), 0.15f, 0.90f);
                current->roughness = r;
            } else if (key == "map_Pr" || key == "map_Ks") {
                std::string rest, tok, last;
                std::getline(iss, rest);
                std::istringstream ts(rest);
                while (ts >> tok) last = tok;
                if (!last.empty()) {
                    fs::path tp(last);
                    if (tp.is_relative()) tp = mtlDir / tp;
                    (key == "map_Pr" ? current->roughTexPath : current->specTexPath) = fs::weakly_canonical(tp).string();
                }
            } else if (key == "map_Bump" || key == "map_bump" || key == "bump" || key == "norm") {
                std::string rest, tok, last;
                std::getline(iss, rest);
                std::istringstream ts(rest);
                while (ts >> tok) last = tok;          // options (-bm 1.0) precede the file name
                if (!last.empty()) {
                    fs::path tp(last);
                    if (tp.is_relative()) tp = mtlDir / tp;
                    current->normalTexPath = fs::weakly_canonical(tp).string();
                }
            } else if (key == "map_Kd") {
                std::string texRel;
                std::getline(iss, texRel);
                texRel = trim(texRel);
                if (!texRel.empty()) {
                    fs::path tp(texRel);
                    if (tp.is_relative()) {
                        tp = mtlDir / tp;
                    }
                    current->diffuseTexPath = fs::weakly_canonical(tp).string();
                    current->useTexture = true;
                }
            }
        }
    }

    for (auto& kv : materials) {
        applySemanticMaterialTuning(kv.second);
    }
    return true;
}

bool MeshLoader::loadOBJ(const std::string& objPath, FaceMeshData& outData, std::string& outError) {
    std::ifstream ifs(objPath);
    if (!ifs.is_open()) {
        outError = "Cannot open OBJ file: " + objPath;
        return false;
    }

    outData = FaceMeshData{};
    fs::path objDir = fs::path(objPath).parent_path();

    std::vector<glm::vec3> positions;
    std::vector<glm::vec2> texCoords;
    std::vector<glm::vec3> rawNormals;
    std::vector<SourceFace> faces;
    std::string activeMaterial = "default";

    MaterialProps defaultMat;
    defaultMat.name = "default";
    outData.materials["default"] = defaultMat;

    std::string line;
    while (std::getline(ifs, line)) {
        line = trim(line);
        if (line.empty() || line[0] == '#') continue;

        std::istringstream iss(line);
        std::string key;
        iss >> key;

        if (key == "mtllib") {
            std::string mtlRel;
            std::getline(iss, mtlRel);
            mtlRel = trim(mtlRel);
            if (!mtlRel.empty()) {
                outData.mtlFileNames.push_back(mtlRel);
                fs::path mp = fs::path(mtlRel).is_relative() ? (objDir / mtlRel) : fs::path(mtlRel);
                std::string mtlErr;
                if (fs::exists(mp)) {
                    loadMTL(mp.string(), outData.materials, mtlErr);
                }
            }
        } else if (key == "usemtl") {
            std::string matName;
            iss >> matName;
            if (!matName.empty()) {
                activeMaterial = matName;
                if (outData.materials.find(activeMaterial) == outData.materials.end()) {
                    MaterialProps mp;
                    mp.name = activeMaterial;
                    applySemanticMaterialTuning(mp);
                    outData.materials[activeMaterial] = mp;
                }
            }
        } else if (key == "v") {
            float x = 0, y = 0, z = 0;
            iss >> x >> y >> z;
            positions.emplace_back(x, y, z);
        } else if (key == "vt") {
            float u = 0, v = 0;
            iss >> u >> v;
            texCoords.emplace_back(u, v);
        } else if (key == "vn") {
            float nx = 0, ny = 0, nz = 0;
            iss >> nx >> ny >> nz;
            rawNormals.emplace_back(nx, ny, nz);
        } else if (key == "f") {
            std::vector<FaceCorner> corners;
            std::string tok;
            while (iss >> tok) {
                corners.push_back(parseCornerToken(
                    tok,
                    static_cast<int32_t>(positions.size()),
                    static_cast<int32_t>(texCoords.size()),
                    static_cast<int32_t>(rawNormals.size())));
            }
            if (corners.size() >= 3) {
                for (size_t k = 1; k + 1 < corners.size(); ++k) {
                    SourceFace sf;
                    sf.corners[0] = corners[0];
                    sf.corners[1] = corners[k];
                    sf.corners[2] = corners[k + 1];
                    sf.materialName = activeMaterial;
                    faces.push_back(sf);
                }
            }
        }
    }

    if (positions.empty() || faces.empty()) {
        outError = "OBJ contains no valid geometry: " + objPath;
        return false;
    }

    outData.restPositions = positions;
    outData.currentPositions = positions;
    outData.texCoords = texCoords;
    outData.sourceFaces = std::move(faces);
    outData.vertexSubunitIds.assign(positions.size(), 0.0f);

    // Nasal vestibule: each sleeve is open at its deep end (the airway), so a view up the nostril saw through the
    // head into the void (hard black holes). The deep loop is closed by a fan over its own vertices (no new
    // vertices, so rig deformation and the skin hash are unchanged), and every vestibule vertex gets its
    // normalised depth along the nostril axis (0 = entrance shared with the skin, 1 = deep end) for shading.
    std::unordered_map<int32_t, float> vestDepth;
    {
        std::unordered_map<uint64_t, int> edgeCount;
        std::unordered_map<uint64_t, std::pair<int32_t, int32_t>> edgeDir;
        std::unordered_set<int32_t> skinV;
        auto ek = [](int32_t a, int32_t b) { if (a > b) std::swap(a, b); return (uint64_t(uint32_t(a)) << 32) | uint32_t(b); };
        int32_t vestVt = -1;
        for (const auto& f : outData.sourceFaces) {
            if (f.materialName.find("Skin") != std::string::npos) for (const auto& c : f.corners) skinV.insert(c.vIdx);
            if (f.materialName.find("Vestibule") == std::string::npos) continue;
            vestVt = f.corners[0].vtIdx;
            for (int k = 0; k < 3; ++k) {
                int32_t a0 = f.corners[k].vIdx, b0 = f.corners[(k + 1) % 3].vIdx;
                edgeCount[ek(a0, b0)]++;
                edgeDir[ek(a0, b0)] = {a0, b0};
            }
        }
        std::unordered_map<int32_t, int32_t> next; // boundary half-edges, face winding order
        for (const auto& kv : edgeCount) if (kv.second == 1) next[edgeDir[kv.first].first] = edgeDir[kv.first].second;
        std::unordered_set<int32_t> used;
        std::vector<std::vector<int32_t>> entrance, deep;
        for (const auto& kv : next) {
            if (used.count(kv.first)) continue;
            std::vector<int32_t> loop;
            int32_t v = kv.first;
            while (!used.count(v) && next.count(v)) { used.insert(v); loop.push_back(v); v = next[v]; }
            if (loop.size() < 3) continue;
            int shared = 0;
            for (int32_t q : loop) shared += skinV.count(q) ? 1 : 0;
            (shared * 2 > int(loop.size()) ? entrance : deep).push_back(loop);
        }
        auto centroid = [&](const std::vector<int32_t>& l) { glm::vec3 c(0); for (int32_t q : l) c += positions[size_t(q)]; return c / float(l.size()); };
        for (const auto& dl : deep) {
            glm::vec3 I = centroid(dl);
            const std::vector<int32_t>* best = nullptr; float bd = 1e9f;
            for (const auto& el : entrance) { float d = glm::length(centroid(el) - I); if (d < bd) { bd = d; best = &el; } }
            if (!best || bd > 0.04f) continue;
            glm::vec3 E = centroid(*best), ax = (I - E) / std::max(1e-6f, glm::length(I - E));
            float L = glm::length(I - E);
            // fan cap; the boundary runs opposite to the sleeve's own winding, so reversing it makes the cap
            // face back toward the entrance like the sleeve's inward-facing walls
            for (size_t k = 1; k + 1 < dl.size(); ++k) {
                SourceFace cf;
                cf.corners[0].vIdx = dl[0]; cf.corners[1].vIdx = dl[k + 1]; cf.corners[2].vIdx = dl[k];
                for (auto& c : cf.corners) c.vtIdx = vestVt;
                cf.materialName = "Material_NasalVestibule";
                glm::vec3 n = glm::cross(positions[size_t(cf.corners[1].vIdx)] - positions[size_t(cf.corners[0].vIdx)],
                                         positions[size_t(cf.corners[2].vIdx)] - positions[size_t(cf.corners[0].vIdx)]);
                if (glm::dot(n, -ax) < 0.0f) std::swap(cf.corners[1], cf.corners[2]);
                outData.sourceFaces.push_back(cf);
            }
            for (const auto& f : outData.sourceFaces) {
                if (f.materialName.find("Vestibule") == std::string::npos) continue;
                for (const auto& c : f.corners) {
                    const glm::vec3& p = positions[size_t(c.vIdx)];
                    if (glm::length(p - E) > 1.6f * L + 0.004f) continue;
                    vestDepth[c.vIdx] = std::clamp(glm::dot(p - E, ax) / std::max(1e-5f, L), 0.0f, 1.0f);
                }
            }
        }
    }

    // Assign default subunit IDs by material face assignment (overridden if rig metadata JSON loads)
    for (const auto& sf : outData.sourceFaces) {
        float sid = defaultSubunitForMaterial(sf.materialName);
        if (sid > 0.0f) {
            for (int k = 0; k < 3; ++k) {
                int32_t vi = sf.corners[k].vIdx;
                if (vi >= 0 && static_cast<size_t>(vi) < outData.vertexSubunitIds.size()) {
                    outData.vertexSubunitIds[static_cast<size_t>(vi)] = sid;
                }
            }
        }
    }

    // Group faces by material to build compact draw groups while deduplicating (vIdx, vtIdx) vertices
    std::vector<std::string> materialOrder;
    std::unordered_map<std::string, std::vector<size_t>> facesByMat;
    for (size_t fi = 0; fi < outData.sourceFaces.size(); ++fi) {
        const std::string& m = outData.sourceFaces[fi].materialName;
        if (facesByMat.find(m) == facesByMat.end()) {
            materialOrder.push_back(m);
        }
        facesByMat[m].push_back(fi);
    }

    std::map<std::pair<int32_t, int32_t>, uint32_t> pairToGpu;
    for (const std::string& matName : materialOrder) {
        MaterialDrawGroup grp;
        grp.materialName = matName;
        grp.indexOffset = static_cast<uint32_t>(outData.gpuIndices.size());

        for (size_t fi : facesByMat[matName]) {
            const SourceFace& sf = outData.sourceFaces[fi];
            for (int k = 0; k < 3; ++k) {
                int32_t vi = sf.corners[k].vIdx;
                int32_t vti = sf.corners[k].vtIdx;
                auto key = std::make_pair(vi, vti);
                auto it = pairToGpu.find(key);
                uint32_t gpuIdx = 0;
                if (it != pairToGpu.end()) {
                    gpuIdx = it->second;
                } else {
                    gpuIdx = static_cast<uint32_t>(outData.gpuVertices.size());
                    pairToGpu[key] = gpuIdx;

                    RenderVertex rv{};
                    rv.pos = (vi >= 0 && static_cast<size_t>(vi) < outData.currentPositions.size())
                                 ? outData.currentPositions[static_cast<size_t>(vi)]
                                 : glm::vec3(0.0f);
                    rv.normal = glm::vec3(0.0f, 0.0f, 1.0f);
                    rv.texCoord = (vti >= 0 && static_cast<size_t>(vti) < outData.texCoords.size())
                                      ? outData.texCoords[static_cast<size_t>(vti)]
                                      : glm::vec2(0.0f, 0.0f);
                    if (matName.find("Vestibule") != std::string::npos) { // (depth, 1) consumed by the vestibule shading
                        auto dv = vestDepth.find(vi);
                        rv.texCoord = glm::vec2(dv != vestDepth.end() ? dv->second : 0.5f, 1.0f);
                    }
                    rv.subunitId = (vi >= 0 && static_cast<size_t>(vi) < outData.vertexSubunitIds.size())
                                       ? outData.vertexSubunitIds[static_cast<size_t>(vi)]
                                       : 0.0f;

                    outData.gpuVertices.push_back(rv);
                    outData.gpuToSourceVertex.push_back(static_cast<uint32_t>(vi >= 0 ? vi : 0));
                }
                outData.gpuIndices.push_back(gpuIdx);
            }
        }

        grp.indexCount = static_cast<uint32_t>(outData.gpuIndices.size()) - grp.indexOffset;
        outData.drawGroups.push_back(grp);
    }

    outData.recomputeNormalsAndSyncGPUVertices();
    return true;
}

bool MeshLoader::loadRigMetadataJSON(const std::string& jsonPath, FaceMeshData& data, std::string& outError) {
    std::ifstream ifs(jsonPath);
    if (!ifs.is_open()) {
        outError = "Cannot open metadata JSON: " + jsonPath;
        return false;
    }

    nlohmann::json j;
    try {
        ifs >> j;
    } catch (const std::exception& e) {
        outError = std::string("JSON parse error: ") + e.what();
        return false;
    }

    if (j.contains("head_vertex_count")) {
        data.headVertexCount = j["head_vertex_count"].get<uint32_t>();
    }
    if (j.contains("vertex_sets") && j["vertex_sets"].is_object()) {
        for (auto it = j["vertex_sets"].begin(); it != j["vertex_sets"].end(); ++it) {
            if (it.value().is_array()) {
                data.vertexSets[it.key()] = it.value().get<std::vector<uint32_t>>();
            }
        }
    }
    if (j.contains("subunit_ids") && j["subunit_ids"].is_array()) {
        auto sids = j["subunit_ids"].get<std::vector<float>>();
        if (sids.size() == data.vertexSubunitIds.size()) {
            data.vertexSubunitIds = std::move(sids);
            data.recomputeNormalsAndSyncGPUVertices();
        }
    }
    return true;
}

} // namespace fb

