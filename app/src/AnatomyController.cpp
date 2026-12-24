#include "AnatomyController.hpp"
#include "cc/perf/CpuProfiler.hpp"

#include "nlohmann/json.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <cmath>
#include <fstream>
#include <map>
#include <unordered_map>

namespace fb {

namespace {

float smoothFalloff(float dist, float radius) {
    if (radius <= 1e-6f || dist >= radius) return 0.0f;
    float t = dist / radius;
    float w = 1.0f - t * t;
    return w * w;
}

float mapSafeWeight(float w, float wLin, float wMax) {
    if (w <= 0.0f) return 0.0f;
    if (w <= wLin) return w;
    float span = std::max(wMax - wLin, 1e-6f);
    return wLin + span * std::tanh((w - wLin) / span);
}

float cornealBulge(const glm::vec3& rel, float bulgeM, const glm::vec3& gazeDir) {
    float dn = glm::length(rel);
    if (dn <= 1e-12f) return 0.0f;
    float dz = std::clamp(glm::dot(rel / dn, gazeDir), -1.0f, 1.0f);
    float theta = std::acos(dz);
    constexpr float kConeRad = 29.0f * (3.14159265359f / 180.0f);
    float ct = std::clamp(1.0f - theta / kConeRad, 0.0f, 1.0f);
    return bulgeM * (ct * ct * (3.0f - 2.0f * ct));
}

float gaussian1D(float d, float sigma) {
    float x = d / std::max(sigma, 1e-6f);
    return std::exp(-0.5f * x * x);
}

glm::vec3 rotateAroundAxisPoint(const glm::vec3& p, const glm::vec3& pivot, const glm::vec3& axis, float rad) {
    glm::vec3 v = p - pivot;
    float c = std::cos(rad);
    float s = std::sin(rad);
    glm::vec3 k = glm::normalize(axis);
    return pivot + v * c + glm::cross(k, v) * s + k * (glm::dot(k, v) * (1.0f - c));
}


// Identity/sculpt stage cache (base identity + variants + parametric basis + head sculpt + mesh sculpt + teeth).
// Those stages depend only on the inputs compared below; per-frame expression, blink, gaze and jaw changes re-run the
// later stages from the cached result, which is byte-identical to recomputing it. Loaders bump gRigDataEpoch.
std::atomic<uint64_t> gRigDataEpoch{1};

// sameSculpt() compares contiguous float runs; these pin the layout it relies on. A new field breaks one of them.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
static_assert(offsetof(HeadSculptParams, useParametricBase) == offsetof(HeadSculptParams, philtrumDepthMm) + sizeof(float), "update sameSculpt");
static_assert(offsetof(HeadSculptParams, genderBlend) == offsetof(HeadSculptParams, useParametricBase) + sizeof(float), "update sameSculpt");
static_assert(offsetof(HeadSculptParams, shapePC) == offsetof(HeadSculptParams, weightFactor) + sizeof(float), "update sameSculpt");
static_assert(offsetof(HeadSculptParams, meshIdx) == (offsetof(HeadSculptParams, teethLowerProtrusionMm) + sizeof(float) + alignof(std::vector<uint32_t>) - 1)
                                                     / alignof(std::vector<uint32_t>) * alignof(std::vector<uint32_t>), "update sameSculpt");
static_assert(offsetof(HeadSculptParams, meshDelta) == offsetof(HeadSculptParams, meshIdx) + sizeof(std::vector<uint32_t>), "update sameSculpt");
static_assert(offsetof(HeadSculptParams, philtrumDepthMm) == 28 * sizeof(float), "HeadSculptParams changed: update sameSculpt");
static_assert(offsetof(HeadSculptParams, weightFactor) == offsetof(HeadSculptParams, genderBlend) + 2 * sizeof(float), "update sameSculpt");
static_assert(offsetof(HeadSculptParams, teethSizePct) == offsetof(HeadSculptParams, shapePC) + 24 * sizeof(float), "update sameSculpt");
static_assert(offsetof(HeadSculptParams, teethLowerProtrusionMm) == offsetof(HeadSculptParams, teethSizePct) + 4 * sizeof(float), "update sameSculpt");
static_assert(offsetof(HeadSculptParams, featurePresetW) == offsetof(HeadSculptParams, meshDelta) + sizeof(std::vector<glm::vec3>), "update sameSculpt");
static_assert(sizeof(HeadSculptParams) == offsetof(HeadSculptParams, featurePresetW) + 16 * sizeof(float), "HeadSculptParams changed: update sameSculpt");
#pragma GCC diagnostic pop

bool sameSculpt(const HeadSculptParams& a, const HeadSculptParams& b) {
    // Field groups compared by value (no padding bytes). Adding a field to HeadSculptParams changes its size and trips
    // the static_assert in evaluate(): extend this comparison then.
    const auto floatsEqual = [](const float* x, const float* y, size_t n) { return std::memcmp(x, y, n * sizeof(float)) == 0; };
    return floatsEqual(&a.headWidthMm, &b.headWidthMm, 29) && a.useParametricBase == b.useParametricBase &&
           floatsEqual(&a.genderBlend, &b.genderBlend, 3) && floatsEqual(a.shapePC, b.shapePC, 24) &&
           floatsEqual(&a.teethSizePct, &b.teethSizePct, 5) && a.meshIdx == b.meshIdx &&
           a.meshDelta.size() == b.meshDelta.size() &&
           (a.meshDelta.empty() || std::memcmp(a.meshDelta.data(), b.meshDelta.data(), a.meshDelta.size() * sizeof(glm::vec3)) == 0) &&
           floatsEqual(a.featurePresetW, b.featurePresetW, 16);
}

struct SculptStageCache {
    bool valid = false;
    const void* owner = nullptr;
    const void* mesh = nullptr;
    uint64_t epoch = 0;
    std::array<const void*, 6> memberData{};
    int variants[5]{};
    float identityBlend = 0.0f;
    HeadSculptParams sc;
    std::vector<glm::vec3> rest;
    std::vector<float> subunits;
    std::vector<glm::vec3> out;
    glm::vec3 leftEye{0.0f}, rightEye{0.0f};
};
SculptStageCache gSculptCache;   // evaluate() runs on the main thread (it already writes the mutable eye centres)

template <class V> bool sameVec(const std::vector<V>& a, const std::vector<V>& b) {
    return a.size() == b.size() && (a.empty() || std::memcmp(a.data(), b.data(), a.size() * sizeof(V)) == 0);
}
} // namespace

bool AnatomyController::loadRigData(const std::string& jsonPath, const FaceMeshData& meshData, std::string& outError) {
    ++gRigDataEpoch;   // invalidates the identity/sculpt stage cache
    std::ifstream ifs(jsonPath);
    if (!ifs.is_open()) {
        outError = "Cannot open rig JSON: " + jsonPath;
        return false;
    }

    nlohmann::json j;
    try {
        ifs >> j;
    } catch (const std::exception& e) {
        outError = std::string("Rig JSON parse error: ") + e.what();
        return false;
    }

    const size_t nVerts = meshData.restPositions.size();
    jawRotationWeights_.assign(nVerts, 0.0f);
    vestibuleDepthWeights_.assign(nVerts, 0.0f);
    nasalProtectionMask_.assign(nVerts, 0.0f);

    auto readVec3 = [](const nlohmann::json& arr, glm::vec3& out) {
        if (arr.is_array() && arr.size() == 3) {
            out = glm::vec3(arr[0].get<float>(), arr[1].get<float>(), arr[2].get<float>());
        }
    };

    if (j.contains("landmarks")) {
        const auto& lm = j["landmarks"];
        if (lm.contains("nasion")) readVec3(lm["nasion"], nasionRef_);
        if (lm.contains("dorsum")) readVec3(lm["dorsum"], dorsumRef_);
        if (lm.contains("pronasale")) readVec3(lm["pronasale"], pronasaleRef_);
        if (lm.contains("subnasale")) readVec3(lm["subnasale"], subnasaleRef_);
        if (lm.contains("alar_left")) readVec3(lm["alar_left"], alarLeftRef_);
        if (lm.contains("alar_right")) readVec3(lm["alar_right"], alarRightRef_);
        if (lm.contains("left_nostril_center")) readVec3(lm["left_nostril_center"], leftNostrilCenter_);
        if (lm.contains("right_nostril_center")) readVec3(lm["right_nostril_center"], rightNostrilCenter_);
        if (lm.contains("condyle_center")) readVec3(lm["condyle_center"], condyleCenter_);
    }

    auto loadFloatArray = [&](const char* key, std::vector<float>& dst) {
        if (j.contains(key) && j[key].is_array()) {
            auto vals = j[key].get<std::vector<float>>();
            if (vals.size() == nVerts) {
                dst = std::move(vals);
            }
        }
    };

    loadFloatArray("jaw_rotation_weights", jawRotationWeights_);
    loadFloatArray("vestibule_depth_weights", vestibuleDepthWeights_);
    loadFloatArray("nasal_protection_mask", nasalProtectionMask_);
    upperLidBlinkWeights_.assign(nVerts, 0.0f);
    loadFloatArray("upper_lid_blink_weights", upperLidBlinkWeights_);

    hasEyeRig_ = false;
    eyeLeftRange_[0] = eyeLeftRange_[1] = 0;
    eyeRightRange_[0] = eyeRightRange_[1] = 0;
    lashLeftRange_[0] = lashLeftRange_[1] = 0;
    lashRightRange_[0] = lashRightRange_[1] = 0;
    if (j.contains("eye_rig") && j["eye_rig"].is_object()) {
        const auto& er = j["eye_rig"];
        if (er.contains("left")) {
            if (er["left"].contains("center")) readVec3(er["left"]["center"], leftEyeCenter_);
            if (er["left"].contains("radius_m")) leftEyeRadiusM_ = er["left"]["radius_m"].get<float>();
            if (er["left"].contains("vert_range") && er["left"]["vert_range"].size() == 2) {
                eyeLeftRange_[0] = er["left"]["vert_range"][0].get<int>();
                eyeLeftRange_[1] = er["left"]["vert_range"][1].get<int>();
            }
        }
        if (er.contains("right")) {
            if (er["right"].contains("center")) readVec3(er["right"]["center"], rightEyeCenter_);
            if (er["right"].contains("radius_m")) rightEyeRadiusM_ = er["right"]["radius_m"].get<float>();
            if (er["right"].contains("vert_range") && er["right"]["vert_range"].size() == 2) {
                eyeRightRange_[0] = er["right"]["vert_range"][0].get<int>();
                eyeRightRange_[1] = er["right"]["vert_range"][1].get<int>();
            }
        }
        if (er.contains("eyelashes")) {
            const auto& el = er["eyelashes"];
            if (el.contains("left") && el["left"].size() == 2) {
                lashLeftRange_[0] = el["left"][0].get<int>();
                lashLeftRange_[1] = el["left"][1].get<int>();
            }
            if (el.contains("right") && el["right"].size() == 2) {
                lashRightRange_[0] = el["right"][0].get<int>();
                lashRightRange_[1] = el["right"][1].get<int>();
            }
        }
        if (er.contains("blink_drop_y_m")) blinkDropYM_ = er["blink_drop_y_m"].get<float>();
        if (er.contains("blink_forward_z_m")) blinkForwardZM_ = er["blink_forward_z_m"].get<float>();
        if (er.contains("blink_arc_deg")) blinkArcDeg_ = er["blink_arc_deg"].get<float>();
        if (er.contains("corneal_bulge_m")) cornealBulgeM_ = er["corneal_bulge_m"].get<float>();
        hasEyeRig_ = (eyeLeftRange_[1] > eyeLeftRange_[0]) && (eyeRightRange_[1] > eyeRightRange_[0]);
    }

    auto loadDelta = [&](const char* name, RigDeltaField& field) {
        field.name = name;
        field.deltaPositions.assign(nVerts, glm::vec3(0.0f));
        if (j.contains("expression_deltas") && j["expression_deltas"].contains(name)) {
            const auto& arr = j["expression_deltas"][name];
            if (arr.is_array() && arr.size() == nVerts) {
                for (size_t i = 0; i < nVerts; ++i) {
                    const auto& row = arr[i];
                    if (row.is_array() && row.size() == 3) {
                        field.deltaPositions[i] = glm::vec3(
                            row[0].get<float>(), row[1].get<float>(), row[2].get<float>());
                    }
                }
            }
        }
    };

    loadDelta("closed_smile", closedSmileDelta_);
    loadDelta("open_smile", openSmileDelta_);
    loadDelta("lip_purse", lipPurseDelta_);
    loadDelta("speech_pose", speechDelta_);
    loadDelta("photo_flame", photoFlameDelta_);
    hasPhotoFlame_ = false;
    photoLipOffsets_.clear();
    photoFlameBlink_ = 0.0f;
    photoFlameBlinkL_ = 0.0f;
    photoFlameBlinkR_ = 0.0f;
    photoFlameYawDeg_ = 0.0f;
    photoFlamePitchDeg_ = 0.0f;
    if (j.contains("photo_flame_expression") && j["photo_flame_expression"].is_object()) {
        const auto& pe = j["photo_flame_expression"];
        const auto it = pe.find("vertex_delta");
        if (it != pe.end() && it->is_array() && it->size() == nVerts) {
            std::vector<glm::vec3> delta(nVerts, glm::vec3(0.0f));
            bool valid = true;
            for (size_t i = 0; i < nVerts; ++i) {
                const auto& row = (*it)[i];
                if (!row.is_array() || row.size() != 3 || !row[0].is_number() || !row[1].is_number() || !row[2].is_number()) {
                    valid = false;
                    break;
                }
                delta[i] = glm::vec3(row[0].get<float>(), row[1].get<float>(), row[2].get<float>());
                if (!std::isfinite(delta[i].x) || !std::isfinite(delta[i].y) || !std::isfinite(delta[i].z) ||
                    glm::length(delta[i]) > 0.10f) {
                    valid = false;
                    break;
                }
            }
            if (valid) {
                photoFlameDelta_.deltaPositions = std::move(delta);
                hasPhotoFlame_ = true;
            }
        }
        // Optional sparse [vertex, dx, dy, dz] in metres, in ascending vertex order.
        // Reject the entire correction if any entry is invalid.
        const auto lips = pe.find("lip_closure");
        if (hasPhotoFlame_ && lips != pe.end() && lips->is_array()) {
            for (const auto& row : *lips) {
                if (!row.is_array() || row.size() != 4 || !row[0].is_number_unsigned() ||
                    !row[1].is_number() || !row[2].is_number() || !row[3].is_number()) {
                    photoLipOffsets_.clear();
                    break;
                }
                const auto index = row[0].get<uint64_t>();
                const glm::vec3 offset(row[1].get<float>(), row[2].get<float>(), row[3].get<float>());
                if (index >= nVerts || (!photoLipOffsets_.empty() && index <= photoLipOffsets_.back().vertex) ||
                    !(glm::length(offset) <= 0.002f)) {
                    photoLipOffsets_.clear();
                    break;
                }
                photoLipOffsets_.push_back({static_cast<size_t>(index), offset});
            }
        }
        photoFlameBlink_ = std::clamp(pe.value("blink", 0.0f), 0.0f, 1.0f);
        if (pe.contains("blink_left") || pe.contains("blink_right")) {
            photoFlameBlink_ = 0.0f;
            photoFlameBlinkL_ = std::clamp(pe.value("blink_left", 0.0f), 0.0f, 1.0f);
            photoFlameBlinkR_ = std::clamp(pe.value("blink_right", 0.0f), 0.0f, 1.0f);
        }
        photoFlameYawDeg_ = std::clamp(pe.value("gaze_yaw_deg", 0.0f), -26.0f, 26.0f);
        photoFlamePitchDeg_ = std::clamp(pe.value("gaze_pitch_deg", 0.0f), -16.0f, 16.0f);
    }

    // Ensure nasal protection mask has fallback coverage if not present in JSON
    float maxMask = 0.0f;
    for (float m : nasalProtectionMask_) maxMask = std::max(maxMask, m);
    if (maxMask < 1e-4f) {
        for (size_t i = 0; i < nVerts; ++i) {
            if (i < meshData.headVertexCount || meshData.vertexSubunitIds[i] == 6.0f) {
                const glm::vec3& p = meshData.restPositions[i];
                if (p.z > 0.042f && p.y > -0.029f && p.y < 0.036f && std::abs(p.x) < 0.023f) {
                    float rx = std::abs(p.x) / 0.023f;
                    float ry = (p.y - 0.003f) / 0.033f;
                    float rz = std::max(0.0f, (0.042f - p.z) / 0.015f);
                    float d = std::sqrt(rx * rx + ry * ry + rz * rz);
                    nasalProtectionMask_[i] = smoothFalloff(d, 1.0f);
                }
            }
        }
    }

    // ---- N1.4 optional research blocks ----
    leftEyeCenterEff_ = leftEyeCenter_;
    rightEyeCenterEff_ = rightEyeCenter_;
    hasIdentityDelta_ = false;
    identityDelta_.clear();
    identityConfidence_.clear();
    identityMaxDeltaMm_ = 0.0f;
    if (j.contains("n14_identity") && j["n14_identity"].is_object()) {
        const auto& id = j["n14_identity"];
        if (id.contains("vertex_delta") && id["vertex_delta"].is_array() && id["vertex_delta"].size() == nVerts) {
            identityDelta_.assign(nVerts, glm::vec3(0.0f));
            for (size_t i = 0; i < nVerts; ++i) {
                const auto& row = id["vertex_delta"][i];
                identityDelta_[i] = glm::vec3(row[0].get<float>(), row[1].get<float>(), row[2].get<float>());
                identityMaxDeltaMm_ = std::max(identityMaxDeltaMm_, glm::length(identityDelta_[i]) * 1000.0f);
            }
            hasIdentityDelta_ = true;
        }
        if (id.contains("left_eye_center_delta")) readVec3(id["left_eye_center_delta"], leftEyeDelta_);
        if (id.contains("right_eye_center_delta")) readVec3(id["right_eye_center_delta"], rightEyeDelta_);
        if (id.contains("condyle_delta")) readVec3(id["condyle_delta"], condyleDelta_);
        if (id.contains("vertex_confidence") && id["vertex_confidence"].is_array() && id["vertex_confidence"].size() == nVerts) {
            identityConfidence_ = id["vertex_confidence"].get<std::vector<float>>();
        }
    }
    hasPhotoExpr_ = false;
    if (j.contains("n14_photo_expression") && j["n14_photo_expression"].is_object()) {
        const auto& pe = j["n14_photo_expression"];
        photoSmile_ = pe.value("smile", 0.0f);
        photoOpenSmile_ = pe.value("open_smile", 0.0f);
        photoJawDeg_ = pe.value("jaw_deg", 0.0f);
        photoBlink_ = pe.value("blink", 0.0f);
        hasPhotoExpr_ = true;
    }
    // ---- N1.5 AU components, lid zone, macro, photo expression, calibration status ----
    hasAU_ = false;
    static const char* kAU[6] = {"AU12_L", "AU12_R", "AU6_L", "AU6_R", "AU10", "AU25"};
    if (j.contains("n15_expression_components") && j["n15_expression_components"].contains("deltas")) {
        const auto& dj = j["n15_expression_components"]["deltas"];
        bool all = true;
        for (int k = 0; k < 6; ++k) {
            auDelta_[k].assign(nVerts, glm::vec3(0.0f));
            if (!dj.contains(kAU[k]) || dj[kAU[k]].size() != nVerts) { all = false; continue; }
            const auto& arr = dj[kAU[k]];
            for (size_t i = 0; i < nVerts; ++i) {
                auDelta_[k][i] = glm::vec3(arr[i][0].get<float>(), arr[i][1].get<float>(), arr[i][2].get<float>());
            }
        }
        hasAU_ = all;
    }
    lidZone_.assign(nVerts, 0.0f);
    if (j.contains("n15_lid_zone") && j["n15_lid_zone"].size() == nVerts) lidZone_ = j["n15_lid_zone"].get<std::vector<float>>();
    if (j.contains("n15_macro")) {
        const auto& m = j["n15_macro"];
        if (m.contains("per_unit")) {
            const auto& pu = m["per_unit"];
            macroPerUnit_[0] = pu.value("AU12", 1.33f);
            macroPerUnit_[1] = pu.value("AU6", 0.25f);
            macroPerUnit_[2] = pu.value("AU10", 0.0f);
            macroPerUnit_[3] = pu.value("AU25", 0.0f);
            macroPerUnit_[4] = pu.value("jaw_deg", 0.0f);
        }
        if (m.contains("validated_envelope")) {
            validatedSmileMax_ = m["validated_envelope"].value("smile_intensity_max", 1.0f);
            validatedAUMax_ = m["validated_envelope"].value("AU_max", 1.5f);
        }
    }
    hasPhotoExprN15_ = false;
    if (j.contains("n15_photo_expression")) {
        const auto& pe = j["n15_photo_expression"];
        for (int k = 0; k < 6; ++k) photoAU_[k] = pe.value(kAU[k], 0.0f);
        photoJawN15_ = pe.value("jaw_deg", 0.0f);
        photoBlinkN15_ = pe.value("blink", 0.0f);
        hasPhotoExprN15_ = true;
    }
    hasPhotoExprN19_ = false;
    if (j.contains("n19_photo_expression") && j["n19_photo_expression"].is_object()) {
        const auto& pe19 = j["n19_photo_expression"];
        for (int k = 0; k < 6; ++k) photoAUN19_[k] = pe19.value(kAU[k], 0.0f);
        photoClosedSmileN19_ = pe19.value("closed_smile", 0.0f);
        photoOpenSmileN19_ = pe19.value("open_smile", 0.0f);
        photoJawN19_ = pe19.value("jaw_deg", 0.0f);
        photoBlinkN19_ = pe19.value("blink", 0.0f);
        hasPhotoExprN19_ = true;
    }
    if (j.contains("n15_calibration_status")) {
        calibState_ = j["n15_calibration_status"].value("state", std::string("UNKNOWN"));
        calibMessage_ = j["n15_calibration_status"].value("message", std::string());
    }

    // ---- N1.6 Certified Safety Envelope ----
    hasEnvelope_ = false;
    const float defWLin[6] = {1.35f, 1.35f, 1.20f, 1.20f, 1.00f, 1.35f};
    const float defWMax[6] = {1.68f, 1.68f, 1.55f, 1.55f, 1.35f, 1.70f};
    for (int k = 0; k < 6; ++k) {
        envWLin_[k] = defWLin[k];
        envWMax_[k] = defWMax[k];
    }
    jointBudgetL2_ = 3.05f;
    if (j.contains("n16_safety_envelope") && j["n16_safety_envelope"].is_object()) {
        const auto& env = j["n16_safety_envelope"];
        for (int k = 0; k < 6; ++k) {
            if (env.contains(kAU[k]) && env[kAU[k]].is_object()) {
                envWLin_[k] = env[kAU[k]].value("w_lin", defWLin[k]);
                envWMax_[k] = env[kAU[k]].value("w_max", defWMax[k]);
            }
        }
        jointBudgetL2_ = env.value("joint_budget_l2", 3.05f);
        hasEnvelope_ = true;
    }

    // ---- N1.6 Orbital Socket Guard + Lash Anchors ----
    hasN16OrbitalRig_ = false;
    n17RigidLashBlink_ = j.value("n17_rigid_lash_blink", false);
    if (j.contains("eyelid_blink") && j["eyelid_blink"].is_object()) {
        if (j["eyelid_blink"].value("n17_rigid_lash_blink", false)) n17RigidLashBlink_ = true;
    }
    if (j.contains("phase_version") && j["phase_version"].is_string() &&
        (j["phase_version"].get<std::string>() == "N1.7" ||
         j["phase_version"].get<std::string>() == "N1.8" ||
         j["phase_version"].get<std::string>() == "N1.9" ||
         j["phase_version"].get<std::string>() == "N1.10" ||
         j["phase_version"].get<std::string>() == "C3.0")) {
        n17RigidLashBlink_ = true;
    }
    for (int s = 0; s < 2; ++s) {
        lowerRimVerts_[s].clear();
        upperPeakVerts_[s].clear();
        orbitalGuardVerts_[s].clear();
        orbitalGuardExtra_[s].clear();
    }
    allGuardExtra_.assign(nVerts, 0.00034f);
    lashAnchors_.clear();
    if (j.contains("n16_orbital_rig") && j["n16_orbital_rig"].is_object()) {
        const auto& orb = j["n16_orbital_rig"];
        const char* sNames[2] = {"left", "right"};
        std::vector<uint8_t> isBr(nVerts, 0), isIn(nVerts, 0);
        if (orb.contains("br_all") && orb["br_all"].is_array()) {
            for (const auto& x : orb["br_all"]) {
                int vi = x.get<int>();
                if (vi >= 0 && static_cast<size_t>(vi) < nVerts) isBr[static_cast<size_t>(vi)] = 1;
            }
        }
        if (orb.contains("inner_pocket") && orb["inner_pocket"].is_array()) {
            for (const auto& x : orb["inner_pocket"]) {
                int vi = x.get<int>();
                if (vi >= 0 && static_cast<size_t>(vi) < nVerts) isIn[static_cast<size_t>(vi)] = 1;
            }
        }
        for (int s = 0; s < 2; ++s) {
            if (orb.contains(sNames[s]) && orb[sNames[s]].is_object()) {
                const auto& sd = orb[sNames[s]];
                if (sd.contains("lower_rim_verts")) lowerRimVerts_[s] = sd["lower_rim_verts"].get<std::vector<int>>();
                if (sd.contains("upper_peak_verts")) upperPeakVerts_[s] = sd["upper_peak_verts"].get<std::vector<int>>();
            }
            if (orb.contains("orbital_guard") && orb["orbital_guard"].contains(sNames[s])) {
                orbitalGuardVerts_[s] = orb["orbital_guard"][sNames[s]].get<std::vector<int>>();
                orbitalGuardExtra_[s].resize(orbitalGuardVerts_[s].size());
                for (size_t idx = 0; idx < orbitalGuardVerts_[s].size(); ++idx) {
                    int vi = orbitalGuardVerts_[s][idx];
                    float defExt = (vi >= 0 && static_cast<size_t>(vi) < nVerts)
                        ? (isBr[vi] ? 0.00205f : (isIn[vi] ? 0.00050f : 0.00034f))
                        : 0.00034f;
                    float val = defExt;
                    if (orb.contains("orbital_guard_extra") && orb["orbital_guard_extra"].is_object()) {
                        std::string key = std::to_string(vi);
                        if (orb["orbital_guard_extra"].contains(key)) {
                            val = orb["orbital_guard_extra"][key].get<float>();
                        }
                    }
                    orbitalGuardExtra_[s][idx] = val;
                    if (vi >= 0 && static_cast<size_t>(vi) < nVerts) allGuardExtra_[static_cast<size_t>(vi)] = val;
                }
            }
        }
        if (orb.contains("lash_anchors") && orb["lash_anchors"].is_object()) {
            for (auto it = orb["lash_anchors"].begin(); it != orb["lash_anchors"].end(); ++it) {
                const auto& arr = it.value();
                if (arr.is_array() && arr.size() >= 3) {
                    LashAnchor la;
                    la.base = std::stoi(it.key());
                    la.anchorV = arr[0].get<int>();
                    la.side = (arr[1].get<std::string>() == "right") ? 1 : 0;
                    la.restDr = arr[2].get<float>();
                    lashAnchors_.push_back(la);
                }
            }
        }
        hasN16OrbitalRig_ = true;
    }

    lmOverlay_ = LandmarkOverlay{};
    if (j.contains("n14_landmark_overlay") && j["n14_landmark_overlay"].is_object()) {
        const auto& lo = j["n14_landmark_overlay"];
        if (lo.contains("tri") && lo.contains("bary") && lo.contains("observed_px") && lo.contains("weight")) {
            for (const auto& t : lo["tri"]) lmOverlay_.tri.emplace_back(t[0].get<int>(), t[1].get<int>(), t[2].get<int>());
            for (const auto& b : lo["bary"]) lmOverlay_.bary.emplace_back(b[0].get<float>(), b[1].get<float>(), b[2].get<float>());
            for (const auto& p : lo["observed_px"]) lmOverlay_.observedPx.emplace_back(p[0].get<float>(), p[1].get<float>());
            lmOverlay_.weight = lo["weight"].get<std::vector<float>>();
            if (lo.contains("image_size")) {
                lmOverlay_.imageSize = glm::vec2(lo["image_size"][0].get<float>(), lo["image_size"][1].get<float>());
            }
        }
    }

    hasAutoEarBounds_ = false;
    {
        const size_t headCount = std::min<size_t>(meshData.headVertexCount > 0 ? meshData.headVertexCount : 5023, nVerts);
        float maxAbsX = 0.0f;
        for (size_t i = 0; i < headCount; ++i) {
            maxAbsX = std::max(maxAbsX, std::abs(meshData.restPositions[i].x));
        }
        const float eyeMidY = hasEyeRig_ ? 0.5f * (leftEyeCenter_.y + rightEyeCenter_.y) : 0.015f;
        float eMinX = 1e9f, eMinY = 1e9f, eMaxY = -1e9f, eMinZ = 1e9f, eMaxZ = -1e9f;
        int eCount = 0;
        for (size_t i = 0; i < headCount; ++i) {
            const glm::vec3& p = meshData.restPositions[i];
            float ax = std::abs(p.x);
            if (ax > maxAbsX * 0.865f && p.y > eyeMidY - 0.068f && p.y < eyeMidY + 0.025f) {
                eMinX = std::min(eMinX, ax);
                eMinY = std::min(eMinY, p.y);
                eMaxY = std::max(eMaxY, p.y);
                eMinZ = std::min(eMinZ, p.z);
                eMaxZ = std::max(eMaxZ, p.z);
                eCount++;
            }
        }
        if (eCount >= 12 && maxAbsX > 0.070f) {
            hasAutoEarBounds_ = true;
            earRootX_ = std::clamp(eMinX - 0.002f, maxAbsX - 0.020f, maxAbsX - 0.010f);
            earBotY_ = eMinY;
            earTopY_ = eMaxY;
            earBackZ_ = eMinZ;
            earFrontZ_ = eMaxZ;
            earCenterY_ = 0.5f * (eMinY + eMaxY);
            earCenterZ_ = 0.5f * (eMinZ + eMaxZ);
        }
    }

    loaded_ = true;
    return true;
}

void AnatomyController::fillResearchScalar(FaceMeshData& meshData, int mode) const {
    fillResearchScalar(meshData, mode, 0, 0, 0, 0);
}

void AnatomyController::fillResearchScalar(FaceMeshData& meshData, int mode, int earVar, int noseVar, int eyeVar, int faceVar) const {
    const size_t n = meshData.restPositions.size();
    meshData.vertexResearch.assign(n, 0.0f);
    if (mode == 1 && identityDelta_.size() == n) {
        for (size_t i = 0; i < n; ++i) meshData.vertexResearch[i] = glm::length(identityDelta_[i]) * 1000.0f;
    } else if (mode == 2 && identityConfidence_.size() == n) {
        meshData.vertexResearch = identityConfidence_;
    } else if (mode == 3 && meshData.currentPositions.size() == n) {
        for (size_t i = 0; i < n; ++i) {
            meshData.vertexResearch[i] = glm::length(meshData.currentPositions[i] - meshData.restPositions[i]) * 1000.0f;
        }
    } else if ((mode == 4 || mode == 7) && meshData.currentPositions.size() == n) {
        // Mode 4 (RenderMode 17) / Mode 7 (RenderMode 21): G7 Per-vertex max incident engineering edge strain |L - L0| / L0
        for (const auto& f : meshData.sourceFaces) {
            const int v[3] = {f.corners[0].vIdx, f.corners[1].vIdx, f.corners[2].vIdx};
            for (int e = 0; e < 3; ++e) {
                int a = v[e], b = v[(e + 1) % 3];
                if (a < 0 || b < 0 || static_cast<size_t>(a) >= n || static_cast<size_t>(b) >= n) continue;
                float l0 = glm::length(meshData.restPositions[a] - meshData.restPositions[b]);
                if (l0 < 1e-6f) continue;
                float l1 = glm::length(meshData.currentPositions[a] - meshData.currentPositions[b]);
                float strain = std::abs(l1 - l0) / l0;
                meshData.vertexResearch[a] = std::max(meshData.vertexResearch[a], strain);
                meshData.vertexResearch[b] = std::max(meshData.vertexResearch[b], strain);
            }
        }
    } else if (mode == 8 && !earSubunitIds_.empty()) {
        const size_t cnt = std::min(earSubunitIds_.size(), n);
        for (size_t i = 0; i < cnt; ++i) meshData.vertexResearch[i] = earSubunitIds_[i];
    } else if (mode == 9) {
        // RenderMode 23: Ear lateral protrusion relief relative to cranial lateral plane (|x| - 65 mm)
        const size_t cnt = std::min(earSubunitIds_.size(), n);
        for (size_t i = 0; i < cnt; ++i) {
            if (earSubunitIds_[i] > 0.5f && i < meshData.currentPositions.size()) {
                meshData.vertexResearch[i] = std::clamp((std::abs(meshData.currentPositions[i].x) - 0.065f) * 1000.0f, 0.0f, 25.0f);
            }
        }
    } else if (mode == 10 && !noseSubunitIds_.empty()) {
        const size_t cnt = std::min(noseSubunitIds_.size(), n);
        for (size_t i = 0; i < cnt; ++i) meshData.vertexResearch[i] = noseSubunitIds_[i];
    } else if (mode == 11) {
        // RenderMode 25: Candidate delta displacement magnitude relative to N1.7 baseline (mm)
        if (earVar >= 0 && static_cast<size_t>(earVar) < earVariants_.size()) {
            const auto& ed = earVariants_[static_cast<size_t>(earVar)];
            for (size_t k = 0; k < ed.indices.size(); ++k) {
                uint32_t vi = ed.indices[k];
                if (vi < n) meshData.vertexResearch[vi] = std::max(meshData.vertexResearch[vi], glm::length(ed.deltas[k]) * 1000.0f);
            }
        }
        if (noseVar >= 0 && static_cast<size_t>(noseVar) < noseVariants_.size()) {
            const auto& nd = noseVariants_[static_cast<size_t>(noseVar)];
            for (size_t k = 0; k < nd.indices.size(); ++k) {
                uint32_t vi = nd.indices[k];
                if (vi < n) meshData.vertexResearch[vi] = std::max(meshData.vertexResearch[vi], glm::length(nd.deltas[k]) * 1000.0f);
            }
        }
        if (eyeVar >= 0 && static_cast<size_t>(eyeVar) < eyeVariants_.size()) {
            const auto& yd = eyeVariants_[static_cast<size_t>(eyeVar)];
            for (size_t k = 0; k < yd.indices.size(); ++k) {
                uint32_t vi = yd.indices[k];
                if (vi < n) meshData.vertexResearch[vi] = std::max(meshData.vertexResearch[vi], glm::length(yd.deltas[k]) * 1000.0f);
            }
        }
        if (faceVar >= 0 && static_cast<size_t>(faceVar) < faceVariants_.size()) {
            const auto& fd = faceVariants_[static_cast<size_t>(faceVar)];
            for (size_t k = 0; k < fd.indices.size(); ++k) {
                uint32_t vi = fd.indices[k];
                if (vi < n) meshData.vertexResearch[vi] = std::max(meshData.vertexResearch[vi], glm::length(fd.deltas[k]) * 1000.0f);
            }
        }
    } else if (mode == 5) {
        // Mode 5 (RenderMode 18): Short-Edge Inspection Overlay (highlights rest edges L0 < 0.50 mm)
        std::vector<float> minEdgeMm(n, 10.0f);
        for (const auto& f : meshData.sourceFaces) {
            const int v[3] = {f.corners[0].vIdx, f.corners[1].vIdx, f.corners[2].vIdx};
            for (int e = 0; e < 3; ++e) {
                int a = v[e], b = v[(e + 1) % 3];
                if (a < 0 || b < 0 || static_cast<size_t>(a) >= n || static_cast<size_t>(b) >= n) continue;
                float l0Mm = glm::length(meshData.restPositions[a] - meshData.restPositions[b]) * 1000.0f;
                minEdgeMm[a] = std::min(minEdgeMm[a], l0Mm);
                minEdgeMm[b] = std::min(minEdgeMm[b], l0Mm);
            }
        }
        for (size_t i = 0; i < n; ++i) {
            meshData.vertexResearch[i] = std::clamp(1.0f - minEdgeMm[i] / 0.50f, 0.0f, 1.0f);
        }
    } else if (mode == 6 && meshData.currentPositions.size() == n) {
        // Mode 6 (RenderMode 19): Collision / Safety Clearance Overlay
        for (size_t i = 0; i < n; ++i) {
            float guardVal = (i < allGuardExtra_.size() && allGuardExtra_[i] > 0.00035f) ? 0.85f : 0.0f;
            float lidVal = (i < upperLidBlinkWeights_.size()) ? upperLidBlinkWeights_[i] * 0.70f : 0.0f;
            float jawVal = (i < jawRotationWeights_.size()) ? jawRotationWeights_[i] * 0.65f : 0.0f;
            meshData.vertexResearch[i] = std::clamp(std::max({guardVal, lidVal, jawVal}), 0.0f, 1.0f);
        }
    }
}

EnvelopeStatus AnatomyController::computeEnvelopeStatus(const ExpressionParams& p) const {
    EnvelopeStatus st;
    st.jointBudgetL2 = jointBudgetL2_;
    ExpressionParams src = p;
    if (src.useSmileMacro) applySmileMacro(src);
    float rawSq = 0.0f, effSq = 0.0f;
    bool clamped = false;
    for (int k = 0; k < 6; ++k) {
        float w = src.au[k];
        rawSq += w * w;
        float m = mapSafeWeight(w, envWLin_[k], envWMax_[k]);
        if (std::abs(m - w) > 1e-6f) clamped = true;
        st.effectiveAU[k] = m;
        effSq += m * m;
    }
    if (effSq > jointBudgetL2_ * jointBudgetL2_) {
        float scale = jointBudgetL2_ / std::sqrt(effSq);
        effSq = 0.0f;
        for (int k = 0; k < 6; ++k) {
            st.effectiveAU[k] *= scale;
            effSq += st.effectiveAU[k] * st.effectiveAU[k];
        }
        clamped = true;
    }
    st.rawL2 = std::sqrt(rawSq);
    st.effectiveL2 = std::sqrt(effSq);
    st.active = clamped;
    return st;
}

void AnatomyController::applyPreset(ExpressionPreset preset, ExpressionParams& params) const {
    params.preset = preset;
    params.smileWeight = 0.0f;
    params.openSmileWeight = 0.0f;
    params.lipPurseWeight = 0.0f;
    params.speechWeight = 0.0f;
    params.jawAngleDeg = 0.0f;
    for (float& a : params.au) a = 0.0f;   // N1.5: presets never inherit AU weights from the previous state
    for (float& f : params.facs) f = 0.0f;
    params.useSmileMacro = false;
    params.smileIntensity = 0.0f;
    params.browRaise = 0.0f;
    params.browAsym = 0.0f;
    params.squintWeight = 0.0f;
    params.eyelidBlink = 0.0f;
    params.eyelidBlinkL = 0.0f;
    params.eyelidBlinkR = 0.0f;
    params.eyeYawDeg = 0.0f;
    params.eyePitchDeg = 0.0f;
    params.jawShiftX = 0.0f;
    params.jawForward = 0.0f;
    params.photoFlameWeight = 0.0f;

    switch (preset) {
        case ExpressionPreset::Neutral:
            break;
        case ExpressionPreset::ClosedSmile:
            params.smileWeight = 1.0f;
            break;
        case ExpressionPreset::OpenSmile:
            params.openSmileWeight = 1.0f;
            params.jawAngleDeg = 8.5f;
            params.squintWeight = 0.18f;
            break;
        case ExpressionPreset::MouthOpen:
            params.jawAngleDeg = 16.0f;
            break;
        case ExpressionPreset::LipPurse:
            params.lipPurseWeight = 1.0f;
            params.jawAngleDeg = 2.0f;
            break;
        case ExpressionPreset::SpeechPose:
            params.speechWeight = 1.0f;
            params.jawAngleDeg = 12.0f;
            break;
        case ExpressionPreset::PhotoSmileMatch:
            params.smileWeight = 0.58f;
            params.openSmileWeight = 0.03f;
            params.jawAngleDeg = 0.50f;
            break;
        case ExpressionPreset::PhotoMatchN14:
            if (hasPhotoExpr_) {
                params.smileWeight = photoSmile_;
                params.openSmileWeight = photoOpenSmile_;
                params.jawAngleDeg = photoJawDeg_;
                params.eyelidBlink = photoBlink_;
            } else {
                params.smileWeight = 0.58f;
                params.openSmileWeight = 0.03f;
                params.jawAngleDeg = 0.50f;
            }
            break;
        case ExpressionPreset::PhotoMatchN15:
            for (int k = 0; k < 6; ++k) params.au[k] = photoAU_[k];
            params.jawAngleDeg = photoJawN15_;
            params.eyelidBlink = photoBlinkN15_;
            params.useSmileMacro = false;
            break;
        case ExpressionPreset::PhotoMatchN19:
            if (hasPhotoExprN19_) {
                for (int k = 0; k < 6; ++k) params.au[k] = photoAUN19_[k];
                params.smileWeight = photoClosedSmileN19_;
                params.openSmileWeight = photoOpenSmileN19_;
                params.jawAngleDeg = photoJawN19_;
                params.eyelidBlink = photoBlinkN19_;
            } else {
                for (int k = 0; k < 6; ++k) params.au[k] = photoAU_[k];
                params.jawAngleDeg = photoJawN15_;
                params.eyelidBlink = photoBlinkN15_;
            }
            params.useSmileMacro = false;
            break;
        case ExpressionPreset::Custom:
            break;
        case ExpressionPreset::Surprise:
            params.browRaise = 0.85f;
            params.jawAngleDeg = 11.5f;
            params.facs[10] = 0.85f;
            params.facs[11] = 0.70f;
            params.facs[13] = 0.80f;
            params.facs[0] = 0.0f;
            params.facs[6] = 0.55f;
            break;
        case ExpressionPreset::BrowFurrow:
            params.browRaise = -0.95f;
            params.squintWeight = 0.42f;
            params.facs[12] = 0.85f;
            break;
        case ExpressionPreset::Squint:
            params.squintWeight = 0.85f;
            params.browRaise = -0.18f;
            params.au[2] = 0.32f;
            params.au[3] = 0.32f;
            params.facs[14] = 0.70f;
            break;
        case ExpressionPreset::Sad:
            params.browRaise = 0.25f;
            params.eyelidBlink = 0.18f;
            params.facs[10] = 0.85f;
            params.facs[4] = 0.80f;
            params.facs[18] = 0.45f;
            break;
        case ExpressionPreset::Angry:
            params.browRaise = -0.95f;
            params.squintWeight = 0.45f;
            params.facs[12] = 0.90f;
            params.facs[15] = 0.55f;
            params.facs[17] = 0.65f;
            params.facs[7] = 0.25f;
            params.facs[18] = 0.40f;
            break;
        case ExpressionPreset::Disgust:
            params.browRaise = -0.45f;
            params.squintWeight = 0.55f;
            params.facs[15] = 0.95f;
            params.facs[7] = 0.70f;
            params.facs[19] = 0.65f;
            params.facs[4] = 0.35f;
            break;
        case ExpressionPreset::Fear:
            params.browRaise = 0.75f;
            params.jawAngleDeg = 8.5f;
            params.facs[10] = 0.85f;
            params.facs[13] = 0.85f;
            params.facs[9] = 0.75f;
            params.facs[8] = 0.40f;
            break;
        case ExpressionPreset::Skeptical:
            params.browRaise = 0.25f;
            params.browAsym = 0.90f;
            params.eyelidBlinkR = 0.28f;
            params.facs[11] = 0.50f;
            params.facs[12] = 0.30f;
            params.facs[19] = 0.35f;
            break;
        case ExpressionPreset::Wink:
            params.eyelidBlinkL = 0.96f;
            params.squintWeight = 0.25f;
            params.smileWeight = 0.35f;
            params.facs[2] = 0.55f;
            break;
        case ExpressionPreset::Kiss:
            params.lipPurseWeight = 0.85f;
            params.jawAngleDeg = 1.5f;
            params.facs[5] = 0.95f;
            params.facs[6] = 0.35f;
            break;
        case ExpressionPreset::Thinking:
            params.browRaise = -0.20f;
            params.browAsym = -0.55f;
            params.jawShiftX = 0.35f;
            params.eyeYawDeg = 14.0f;
            params.eyePitchDeg = 6.0f;
            params.facs[17] = 0.45f;
            params.facs[5] = 0.25f;
            break;
        case ExpressionPreset::PhotoMatchFLAME:
            if (hasPhotoFlame_) {
                params.photoFlameWeight = 1.0f;
                params.eyelidBlink = photoFlameBlink_;
                params.eyelidBlinkL = photoFlameBlinkL_;
                params.eyelidBlinkR = photoFlameBlinkR_;
                params.eyeYawDeg = photoFlameYawDeg_;
                params.eyePitchDeg = photoFlamePitchDeg_;
            } else {
                for (int k = 0; k < 6; ++k) params.au[k] = photoAU_[k];
                params.jawAngleDeg = photoJawN15_;
                params.eyelidBlink = photoBlinkN15_;
            }
            break;
    }
}

void AnatomyController::applyViseme(int visemeIdx, float strength, ExpressionParams& params) const {
    const float s = std::clamp(strength, 0.0f, 1.5f);
    params.preset = ExpressionPreset::Custom;
    params.photoFlameWeight = 0.0f;
    params.smileWeight = 0.0f;
    params.openSmileWeight = 0.0f;
    params.lipPurseWeight = 0.0f;
    params.speechWeight = 0.0f;
    params.jawAngleDeg = 0.0f;
    params.jawShiftX = 0.0f;
    params.jawForward = 0.0f;
    params.useSmileMacro = false;
    params.smileIntensity = 0.0f;
    for (float& a : params.au) a = 0.0f;
    for (int k = 0; k < 10; ++k) params.facs[k] = 0.0f;
    params.facs[17] = 0.0f;
    params.facs[18] = 0.0f;

    switch (visemeIdx) {
        case 0: // AA
            params.jawAngleDeg = 15.5f * s;
            params.facs[0] = 0.85f * s;
            params.facs[7] = 0.22f * s;
            params.facs[8] = 0.45f * s;
            break;
        case 1: // EE
            params.jawAngleDeg = 3.5f * s;
            params.facs[1] = 0.70f * s;
            params.facs[9] = 0.80f * s;
            params.facs[2] = 0.28f * s;
            params.facs[3] = 0.28f * s;
            break;
        case 2: // IH
            params.jawAngleDeg = 6.8f * s;
            params.facs[1] = 0.35f * s;
            params.facs[9] = 0.42f * s;
            params.facs[7] = 0.18f * s;
            break;
        case 3: // OH
            params.jawAngleDeg = 11.0f * s;
            params.facs[6] = 0.85f * s;
            params.facs[5] = 0.45f * s;
            params.facs[0] = 0.48f * s;
            break;
        case 4: // OO
            params.jawAngleDeg = 4.5f * s;
            params.facs[5] = 0.95f * s;
            params.facs[6] = 0.55f * s;
            break;
        case 5: // FV
            params.jawAngleDeg = 2.0f * s;
            params.facs[7] = 0.35f * s;
            params.facs[17] = 0.65f * s;
            params.facs[18] = 0.35f * s;
            break;
        case 6: // MBP
            params.jawAngleDeg = 0.0f;
            params.facs[17] = 0.95f * s;
            params.facs[18] = 0.25f * s;
            break;
        case 7: // SH
            params.jawAngleDeg = 5.0f * s;
            params.facs[6] = 0.65f * s;
            params.facs[1] = 0.20f * s;
            params.facs[7] = 0.30f * s;
            params.facs[8] = 0.25f * s;
            break;
        default:
            break;
    }
}

bool AnatomyController::loadParametricBasis(const std::string& binPath, std::string& outError) {
    ++gRigDataEpoch;   // invalidates the identity/sculpt stage cache
    std::ifstream ifs(binPath, std::ios::binary);
    if (!ifs.is_open()) {
        outError = "Cannot open parametric basis: " + binPath;
        return false;
    }
    char magic[4] = {};
    uint32_t ver = 0, nVerts = 0, nShape = 0, nFacs = 0;
    ifs.read(magic, 4);
    ifs.read(reinterpret_cast<char*>(&ver), sizeof(uint32_t));
    ifs.read(reinterpret_cast<char*>(&nVerts), sizeof(uint32_t));
    ifs.read(reinterpret_cast<char*>(&nShape), sizeof(uint32_t));
    ifs.read(reinterpret_cast<char*>(&nFacs), sizeof(uint32_t));
    if (!ifs || std::string(magic, 4) != "FBSB" || ver != 1 || nVerts == 0 || nShape > 64 || nFacs > 64) {
        outError = "Invalid FBSB parametric basis header in: " + binPath;
        return false;
    }
    auto readVecArray = [&](std::vector<glm::vec3>& dst) -> bool {
        dst.resize(nVerts);
        ifs.read(reinterpret_cast<char*>(dst.data()), static_cast<std::streamsize>(nVerts) * sizeof(glm::vec3));
        return static_cast<bool>(ifs);
    };
    if (!readVecArray(basisNeutral_) || !readVecArray(basisMaleDelta_) || !readVecArray(basisFemaleDelta_)) {
        outError = "Truncated FBSB base vectors in: " + binPath;
        return false;
    }
    basisShape_.resize(nShape);
    for (uint32_t k = 0; k < nShape; ++k) {
        if (!readVecArray(basisShape_[k])) {
            outError = "Truncated FBSB shape basis in: " + binPath;
            return false;
        }
    }
    basisFacs_.resize(nFacs);
    for (uint32_t k = 0; k < nFacs; ++k) {
        if (!readVecArray(basisFacs_[k])) {
            outError = "Truncated FBSB FACS basis in: " + binPath;
            return false;
        }
    }
    basisNumVerts_ = nVerts;
    basisNumShape_ = nShape;
    basisNumFacs_ = nFacs;
    hasParametricBasis_ = true;
    return true;
}

void AnatomyController::applySmileMacro(ExpressionParams& p) const {
    const float S = std::max(0.0f, p.smileIntensity);
    const float a = std::clamp(p.asymmetry, -1.0f, 1.0f);
    const float l = 1.0f + a, r = 1.0f - a;
    p.au[0] = S * macroPerUnit_[0] * p.cornerPull * l;
    p.au[1] = S * macroPerUnit_[0] * p.cornerPull * r;
    p.au[2] = S * macroPerUnit_[1] * p.cheekRaise * l;
    p.au[3] = S * macroPerUnit_[1] * p.cheekRaise * r;
    p.au[4] = S * (macroPerUnit_[2] + p.upperLipRaise);
    p.au[5] = S * (macroPerUnit_[3] + p.lipsPart);
}

bool AnatomyController::outsideValidatedEnvelope(const ExpressionParams& p) const {
    if (p.useSmileMacro && p.smileIntensity > validatedSmileMax_ + 1e-4f) return true;
    for (int k = 0; k < 6; ++k) {
        if (p.au[k] > validatedAUMax_ + 1e-4f) return true;
    }
    return false;
}

bool AnatomyController::loadVariantsJSON(const std::string& jsonPath, const FaceMeshData& meshData, std::string& outError) {
    ++gRigDataEpoch;   // invalidates the identity/sculpt stage cache
    std::ifstream ifs(jsonPath);
    if (!ifs.is_open()) {
        outError = "Cannot open variants JSON: " + jsonPath;
        return false;
    }
    nlohmann::json j;
    try {
        ifs >> j;
    } catch (const std::exception& e) {
        outError = std::string("Variants JSON parse error: ") + e.what();
        return false;
    }
    const size_t nVerts = meshData.restPositions.size();
    auto parseList = [&](const char* key, std::vector<SparseDelta>& dst, const std::vector<std::string>& names) {
        dst.clear();
        dst.resize(names.size());
        if (!j.contains(key) || !j[key].is_object()) return;
        const auto& obj = j[key];
        for (size_t i = 0; i < names.size(); ++i) {
            if (!obj.contains(names[i]) || !obj[names[i]].is_object()) continue;
            const auto& ent = obj[names[i]];
            if (!ent.contains("indices") || !ent.contains("deltas")) continue;
            const auto& idxs = ent["indices"];
            const auto& dts = ent["deltas"];
            const size_t m = std::min(idxs.size(), dts.size());
            dst[i].indices.reserve(m);
            dst[i].deltas.reserve(m);
            for (size_t k = 0; k < m; ++k) {
                uint32_t vi = idxs[k].get<uint32_t>();
                if (vi < nVerts) {
                    dst[i].indices.push_back(vi);
                    dst[i].deltas.emplace_back(dts[k][0].get<float>(), dts[k][1].get<float>(), dts[k][2].get<float>());
                }
            }
        }
    };
    parseList("ear_candidates", earVariants_, {"E0", "E1", "E2", "E3", "E4", "E5", "E6"});
    parseList("nose_candidates", noseVariants_, {"N0", "N1", "N2", "N3", "N4", "N5", "N6", "N7", "N8"});
    parseList("eye_candidates", eyeVariants_, {"Eye0", "Eye19", "Eye110"});
    parseList("face_candidates", faceVariants_, {"Face0", "Face19"});
    parseList("hair_candidates", hairVariants_, {"Hair0", "Hair110"});
    if (j.contains("ear_subunit_ids") && j["ear_subunit_ids"].is_array() && j["ear_subunit_ids"].size() == nVerts) {
        earSubunitIds_ = j["ear_subunit_ids"].get<std::vector<float>>();
    }
    if (j.contains("nose_subunit_ids") && j["nose_subunit_ids"].is_array() && j["nose_subunit_ids"].size() == nVerts) {
        noseSubunitIds_ = j["nose_subunit_ids"].get<std::vector<float>>();
    }
    hasVariants_ = !earVariants_.empty() || !noseVariants_.empty();
    return hasVariants_;
}

bool AnatomyController::loadDentalCandidatesJSON(const std::string& jsonPath, const FaceMeshData& meshData, std::string& outError) {
    ++gRigDataEpoch;   // invalidates the identity/sculpt stage cache
    std::ifstream ifs(jsonPath);
    if (!ifs.is_open()) {
        outError = "Cannot open dental candidates JSON: " + jsonPath;
        return false;
    }
    nlohmann::json j;
    try {
        ifs >> j;
    } catch (const std::exception& e) {
        outError = std::string("Dental candidates JSON parse error: ") + e.what();
        return false;
    }
    if (!j.contains("candidates") || !j["candidates"].is_object()) {
        outError = "Dental candidates JSON missing 'candidates' object";
        return false;
    }

    // Determine exact invariant non-dental base boundaries on meshData
    baseNonDentalFaceCount_ = 0;
    uint32_t maxNonDentalV = 0;
    int32_t maxNonDentalVt = -1;
    for (size_t fi = 0; fi < meshData.sourceFaces.size(); ++fi) {
        const auto& sf = meshData.sourceFaces[fi];
        if (sf.materialName == "Material_TeethEnamel" || sf.materialName == "Material_Gingiva") break;
        ++baseNonDentalFaceCount_;
        for (int k = 0; k < 3; ++k) {
            if (sf.corners[k].vIdx >= 0) {
                maxNonDentalV = std::max<uint32_t>(maxNonDentalV, static_cast<uint32_t>(sf.corners[k].vIdx));
            }
            if (sf.corners[k].vtIdx > maxNonDentalVt) {
                maxNonDentalVt = sf.corners[k].vtIdx;
            }
        }
    }
    baseNonDentalVertCount_ = static_cast<size_t>(maxNonDentalV) + 1;
    baseNonDentalTexCoordCount_ = static_cast<size_t>(maxNonDentalVt + 1);

    dentalCandidates_.clear();
    const std::vector<std::string> names = {"D0", "D1", "D2", "D3", "D4", "D5"};
    const auto& cobj = j["candidates"];
    for (const auto& cname : names) {
        if (!cobj.contains(cname)) continue;
        const auto& ent = cobj[cname];
        DentalCandidate dc;
        dc.name = cname;
        dc.shaderDentalMode = ent.value("shader_dental_mode", 0);

        const auto& t = ent["teeth"];
        for (const auto& p : t["positions"]) dc.teethPos.emplace_back(p[0].get<float>(), p[1].get<float>(), p[2].get<float>());
        for (const auto& uv : t["uvs"]) dc.teethUv.emplace_back(uv[0].get<float>(), uv[1].get<float>());
        for (const auto& f : t["faces"]) dc.teethFaces.emplace_back(f[0].get<int>(), f[1].get<int>(), f[2].get<int>());
        dc.teethJw = t["jaw_weights"].get<std::vector<float>>();

        const auto& g = ent["gingiva"];
        for (const auto& p : g["positions"]) dc.gingivaPos.emplace_back(p[0].get<float>(), p[1].get<float>(), p[2].get<float>());
        for (const auto& uv : g["uvs"]) dc.gingivaUv.emplace_back(uv[0].get<float>(), uv[1].get<float>());
        for (const auto& f : g["faces"]) dc.gingivaFaces.emplace_back(f[0].get<int>(), f[1].get<int>(), f[2].get<int>());
        dc.gingivaJw = g["jaw_weights"].get<std::vector<float>>();

        if (ent.contains("inner_cheeks_deltas")) {
            const auto& icd = ent["inner_cheeks_deltas"];
            if (icd.contains("indices") && icd.contains("deltas")) {
                const auto& idxs = icd["indices"];
                const auto& dts = icd["deltas"];
                for (size_t k = 0; k < std::min(idxs.size(), dts.size()); ++k) {
                    uint32_t vi = idxs[k].get<uint32_t>();
                    if (vi < baseNonDentalVertCount_) {
                        dc.innerCheeksDelta.indices.push_back(vi);
                        dc.innerCheeksDelta.deltas.emplace_back(dts[k][0].get<float>(), dts[k][1].get<float>(), dts[k][2].get<float>());
                    }
                }
            }
        }
        dentalCandidates_.push_back(std::move(dc));
    }

    // Store true unmodified InnerCheeks baseline positions by removing D5's baked delta if present
    baseIcVerts_.clear();
    baseIcZeroPos_.clear();
    if (!dentalCandidates_.empty()) {
        const auto& dlast = dentalCandidates_.back();
        for (size_t k = 0; k < dlast.innerCheeksDelta.indices.size(); ++k) {
            uint32_t vi = dlast.innerCheeksDelta.indices[k];
            baseIcVerts_.push_back(vi);
            baseIcZeroPos_.push_back(meshData.restPositions[vi] - dlast.innerCheeksDelta.deltas[k]);
        }
    }
    activeDentalIdx_ = static_cast<int>(dentalCandidates_.size()) - 1;
    return !dentalCandidates_.empty();
}

bool AnatomyController::applyDentalCandidate(int dentalIdx, FaceMeshData& meshData, GPUMesh* gpuMesh) {
    ++gRigDataEpoch;   // invalidates the identity/sculpt stage cache
    if (dentalCandidates_.empty() || baseNonDentalVertCount_ == 0) return false;
    int idx = std::clamp(dentalIdx, 0, static_cast<int>(dentalCandidates_.size()) - 1);
    const auto& dc = dentalCandidates_[static_cast<size_t>(idx)];
    activeDentalIdx_ = idx;

    // 1. Reset InnerCheeks rest positions to clean zero-corridor baseline, then apply candidate delta
    for (size_t k = 0; k < baseIcVerts_.size(); ++k) {
        meshData.restPositions[baseIcVerts_[k]] = baseIcZeroPos_[k];
    }
    for (size_t k = 0; k < dc.innerCheeksDelta.indices.size(); ++k) {
        meshData.restPositions[dc.innerCheeksDelta.indices[k]] += dc.innerCheeksDelta.deltas[k];
    }

    // 2. Replace TeethEnamel & Gingiva vertices, UVs, faces, jawWeights & subunitIds cleanly
    const size_t tOff = baseNonDentalVertCount_;
    const size_t gOff = tOff + dc.teethPos.size();
    const size_t newN = gOff + dc.gingivaPos.size();
    const size_t tUvOff = baseNonDentalTexCoordCount_;
    const size_t gUvOff = tUvOff + dc.teethUv.size();

    meshData.restPositions.resize(tOff);
    meshData.restPositions.insert(meshData.restPositions.end(), dc.teethPos.begin(), dc.teethPos.end());
    meshData.restPositions.insert(meshData.restPositions.end(), dc.gingivaPos.begin(), dc.gingivaPos.end());
    meshData.currentPositions = meshData.restPositions;

    meshData.texCoords.resize(tUvOff);
    meshData.texCoords.insert(meshData.texCoords.end(), dc.teethUv.begin(), dc.teethUv.end());
    meshData.texCoords.insert(meshData.texCoords.end(), dc.gingivaUv.begin(), dc.gingivaUv.end());

    meshData.vertexSubunitIds.resize(tOff, 0.0f);
    meshData.vertexSubunitIds.insert(meshData.vertexSubunitIds.end(), dc.teethPos.size(), 8.0f);
    meshData.vertexSubunitIds.insert(meshData.vertexSubunitIds.end(), dc.gingivaPos.size(), 9.0f);
    meshData.vertexResearch.resize(newN, 0.0f);

    auto resizeRigVec = [&](std::vector<glm::vec3>& vec) { vec.resize(newN, glm::vec3(0.0f)); };
    auto resizeRigFloat = [&](std::vector<float>& vec) { vec.resize(newN, 0.0f); };
    resizeRigVec(closedSmileDelta_.deltaPositions);
    resizeRigVec(openSmileDelta_.deltaPositions);
    resizeRigVec(lipPurseDelta_.deltaPositions);
    resizeRigVec(speechDelta_.deltaPositions);
    resizeRigVec(photoFlameDelta_.deltaPositions);
    for (int k = 0; k < 6; ++k) resizeRigVec(auDelta_[k]);
    resizeRigFloat(upperLidBlinkWeights_);
    resizeRigFloat(vestibuleDepthWeights_);
    resizeRigFloat(nasalProtectionMask_);
    resizeRigFloat(lidZone_);

    jawRotationWeights_.resize(tOff, 0.0f);
    jawRotationWeights_.insert(jawRotationWeights_.end(), dc.teethJw.begin(), dc.teethJw.end());
    jawRotationWeights_.insert(jawRotationWeights_.end(), dc.gingivaJw.begin(), dc.gingivaJw.end());

    meshData.sourceFaces.resize(baseNonDentalFaceCount_);
    for (const auto& f : dc.teethFaces) {
        SourceFace sf;
        sf.materialName = "Material_TeethEnamel";
        for (int k = 0; k < 3; ++k) {
            sf.corners[k].vIdx = static_cast<int32_t>(tOff + f[k]);
            sf.corners[k].vtIdx = static_cast<int32_t>(tUvOff + f[k]);
            sf.corners[k].vnIdx = -1;
        }
        meshData.sourceFaces.push_back(sf);
    }
    for (const auto& f : dc.gingivaFaces) {
        SourceFace sf;
        sf.materialName = "Material_Gingiva";
        for (int k = 0; k < 3; ++k) {
            sf.corners[k].vIdx = static_cast<int32_t>(gOff + f[k]);
            sf.corners[k].vtIdx = static_cast<int32_t>(gUvOff + f[k]);
            sf.corners[k].vnIdx = -1;
        }
        meshData.sourceFaces.push_back(sf);
    }

    // 3. Rebuild GPU vertex/index buffers & drawGroups identically to MeshLoader
    meshData.gpuVertices.clear();
    meshData.gpuIndices.clear();
    meshData.gpuToSourceVertex.clear();
    meshData.drawGroups.clear();

    std::vector<std::string> matOrder;
    std::unordered_map<std::string, std::vector<size_t>> facesByMat;
    for (size_t fi = 0; fi < meshData.sourceFaces.size(); ++fi) {
        const std::string& m = meshData.sourceFaces[fi].materialName;
        if (facesByMat.find(m) == facesByMat.end()) matOrder.push_back(m);
        facesByMat[m].push_back(fi);
    }

    std::map<std::pair<int32_t, int32_t>, uint32_t> pairToGpu;
    for (const std::string& matName : matOrder) {
        MaterialDrawGroup grp;
        grp.materialName = matName;
        grp.indexOffset = static_cast<uint32_t>(meshData.gpuIndices.size());
        for (size_t fi : facesByMat[matName]) {
            const SourceFace& sf = meshData.sourceFaces[fi];
            for (int k = 0; k < 3; ++k) {
                int32_t vi = sf.corners[k].vIdx;
                int32_t vti = sf.corners[k].vtIdx;
                auto key = std::make_pair(vi, vti);
                auto it = pairToGpu.find(key);
                uint32_t gpuIdx = 0;
                if (it != pairToGpu.end()) {
                    gpuIdx = it->second;
                } else {
                    gpuIdx = static_cast<uint32_t>(meshData.gpuVertices.size());
                    pairToGpu[key] = gpuIdx;
                    RenderVertex rv{};
                    rv.pos = meshData.currentPositions[static_cast<size_t>(vi)];
                    rv.normal = glm::vec3(0.0f, 0.0f, 1.0f);
                    rv.texCoord = (vti >= 0 && static_cast<size_t>(vti) < meshData.texCoords.size())
                                      ? meshData.texCoords[static_cast<size_t>(vti)]
                                      : glm::vec2(0.0f);
                    rv.subunitId = meshData.vertexSubunitIds[static_cast<size_t>(vi)];
                    meshData.gpuVertices.push_back(rv);
                    meshData.gpuToSourceVertex.push_back(static_cast<uint32_t>(vi));
                }
                meshData.gpuIndices.push_back(gpuIdx);
            }
        }
        grp.indexCount = static_cast<uint32_t>(meshData.gpuIndices.size()) - grp.indexOffset;
        meshData.drawGroups.push_back(grp);
    }

    meshData.recomputeNormalsAndSyncGPUVertices();
    if (gpuMesh && gpuMesh->isUploaded()) {
        gpuMesh->upload(meshData);
    }
    return true;
}

bool AnatomyController::loadN17FallbackRig(const std::string& n17RigPath, const FaceMeshData& meshData) {
    ++gRigDataEpoch;   // invalidates the identity/sculpt stage cache
    std::ifstream ifs(n17RigPath);
    if (!ifs.is_open()) return false;
    nlohmann::json j;
    try { ifs >> j; } catch (...) { return false; }
    const size_t nVerts = meshData.restPositions.size();
    if (j.contains("jaw_rotation_weights") && j["jaw_rotation_weights"].is_array() && j["jaw_rotation_weights"].size() == nVerts) {
        n17JawWeights_ = j["jaw_rotation_weights"].get<std::vector<float>>();
    }
    if (j.contains("upper_lid_blink_weights") && j["upper_lid_blink_weights"].is_array() && j["upper_lid_blink_weights"].size() == nVerts) {
        n17UpperLidWeights_ = j["upper_lid_blink_weights"].get<std::vector<float>>();
    } else if (j.contains("upper_lid_weights") && j["upper_lid_weights"].is_array() && j["upper_lid_weights"].size() == nVerts) {
        n17UpperLidWeights_ = j["upper_lid_weights"].get<std::vector<float>>();
    } else if (j.contains("eye_rig") && j["eye_rig"].contains("upper_lid_weights") && j["eye_rig"]["upper_lid_weights"].size() == nVerts) {
        n17UpperLidWeights_ = j["eye_rig"]["upper_lid_weights"].get<std::vector<float>>();
    }
    if (j.contains("expression_deltas") && j["expression_deltas"].contains("speech_pose")) {
        const auto& sd = j["expression_deltas"]["speech_pose"];
        if (sd.is_array() && sd.size() == nVerts) {
            n17SpeechDelta_.name = "speech_pose_n17";
            n17SpeechDelta_.deltaPositions.resize(nVerts);
            for (size_t i = 0; i < nVerts; ++i) {
                n17SpeechDelta_.deltaPositions[i] = glm::vec3(sd[i][0].get<float>(), sd[i][1].get<float>(), sd[i][2].get<float>());
            }
        }
    }
    if (j.contains("n15_expression_components") && j["n15_expression_components"].contains("deltas")) {
        const auto& dd = j["n15_expression_components"]["deltas"];
        const char* keys[6] = {"AU12_L", "AU12_R", "AU6_L", "AU6_R", "AU10", "AU25"};
        for (int k = 0; k < 6; ++k) {
            if (dd.contains(keys[k]) && dd[keys[k]].is_array() && dd[keys[k]].size() == nVerts) {
                n17AuDelta_[k].resize(nVerts);
                for (size_t i = 0; i < nVerts; ++i) {
                    n17AuDelta_[k][i] = glm::vec3(dd[keys[k]][i][0].get<float>(), dd[keys[k]][i][1].get<float>(), dd[keys[k]][i][2].get<float>());
                }
            }
        }
    }
    return !n17JawWeights_.empty();
}

void AnatomyController::evaluate(FaceMeshData& meshData, const NoseParams& nose, const ExpressionParams& expr) const {
    lastEvaluatedExpr_ = expr;
    const size_t nVerts = meshData.restPositions.size();
    if (nVerts == 0) return;
    // CPU stages (cc::perf; main thread only). The per-vertex passes below are OpenMP-parallel: each writes only its own
    // vertex from constant inputs, so the result is identical to the serial evaluation.
    static const int kPsBase = cc::perf::stageId("face.rig.base_identity");
    static const int kPsSculpt = cc::perf::stageId("face.rig.sculpt");
    static const int kPsExpr = cc::perf::stageId("face.rig.expression_jaw");
    static const int kPsNose = cc::perf::stageId("face.rig.nose");
    static const int kPsLids = cc::perf::stageId("face.rig.brow_lids_gaze");
    static const int kPsNormals = cc::perf::stageId("face.rig.normals_gpu_sync");
    cc::perf::Lap perfLap;

    // identity/sculpt stage cache: identical inputs -> reuse the cached positions and eye centres (see gSculptCache)
    const std::array<const void*, 6> memberData{identityDelta_.data(), basisNeutral_.data(), basisShape_.data(),
                                                earVariants_.data(), noseVariants_.data(), faceVariants_.data()};
    const int variants[5] = {expr.earVariant, expr.noseVariant, expr.eyeVariant, expr.faceVariant, expr.hairVariant};
    SculptStageCache& cache = gSculptCache;
    static const bool kCacheOff = std::getenv("FB_NO_SCULPT_CACHE") != nullptr;   // A/B check: recompute every evaluation
    const bool cacheHit = !kCacheOff && cache.valid && cache.owner == this && cache.mesh == &meshData && cache.epoch == gRigDataEpoch.load() &&
                          cache.memberData == memberData && std::memcmp(cache.variants, variants, sizeof variants) == 0 &&
                          std::memcmp(&cache.identityBlend, &expr.identityBlend, sizeof(float)) == 0 &&
                          sameSculpt(cache.sc, expr.sculpt) && cache.out.size() == nVerts &&
                          sameVec(cache.rest, meshData.restPositions) && sameVec(cache.subunits, meshData.vertexSubunitIds);
    if (cacheHit) meshData.currentPositions = cache.out;
    else meshData.currentPositions = meshData.restPositions;

    // N1.8/N1.9 sparse Ear (E0..E6), Nose (N0..N7), Eye (Eye0..Eye19) & Face (Face0..Face19) rest geometry variants
    if (!cacheHit && expr.earVariant > 0 && static_cast<size_t>(expr.earVariant) < earVariants_.size()) {
        const auto& ed = earVariants_[static_cast<size_t>(expr.earVariant)];
        for (size_t k = 0; k < ed.indices.size(); ++k) {
            meshData.currentPositions[ed.indices[k]] += ed.deltas[k];
        }
    }
    if (!cacheHit && expr.noseVariant > 0 && static_cast<size_t>(expr.noseVariant) < noseVariants_.size()) {
        const auto& nd = noseVariants_[static_cast<size_t>(expr.noseVariant)];
        for (size_t k = 0; k < nd.indices.size(); ++k) {
            meshData.currentPositions[nd.indices[k]] += nd.deltas[k];
        }
    }
    if (!cacheHit && expr.eyeVariant > 0 && static_cast<size_t>(expr.eyeVariant) < eyeVariants_.size()) {
        const auto& yd = eyeVariants_[static_cast<size_t>(expr.eyeVariant)];
        for (size_t k = 0; k < yd.indices.size(); ++k) {
            meshData.currentPositions[yd.indices[k]] += yd.deltas[k];
        }
    }
    if (!cacheHit && expr.faceVariant > 0 && static_cast<size_t>(expr.faceVariant) < faceVariants_.size()) {
        const auto& fd = faceVariants_[static_cast<size_t>(expr.faceVariant)];
        for (size_t k = 0; k < fd.indices.size(); ++k) {
            meshData.currentPositions[fd.indices[k]] += fd.deltas[k];
        }
    }
    if (!cacheHit && expr.hairVariant > 0 && static_cast<size_t>(expr.hairVariant) < hairVariants_.size()) {
        const auto& hd = hairVariants_[static_cast<size_t>(expr.hairVariant)];
        for (size_t k = 0; k < hd.indices.size(); ++k) {
            meshData.currentPositions[hd.indices[k]] += hd.deltas[k];
        }
    }

    const bool useN18Rig = expr.useN18RigWeights || n17JawWeights_.empty();
    const std::vector<float>& activeJawWeights = useN18Rig ? jawRotationWeights_ : n17JawWeights_;
    const std::vector<float>& activeUpperLidWeights =
        (useN18Rig || n17UpperLidWeights_.empty()) ? upperLidBlinkWeights_ : n17UpperLidWeights_;
    const RigDeltaField& activeSpeechDelta =
        (useN18Rig || n17SpeechDelta_.deltaPositions.size() != nVerts) ? speechDelta_ : n17SpeechDelta_;

    // 0) N1.4 identity A/B: the OBJ stores the refined identity; (1 - blend) * delta walks back to N1.3.
    const float idBack = hasIdentityDelta_ ? (1.0f - std::clamp(expr.identityBlend, 0.0f, 1.0f)) : 0.0f;
    if (!cacheHit && idBack > 1e-6f && identityDelta_.size() == nVerts) {
        #pragma omp parallel for schedule(static)
        for (size_t i = 0; i < nVerts; ++i) {
            meshData.currentPositions[i] -= identityDelta_[i] * idBack;
        }
    }
    leftEyeCenterEff_ = leftEyeCenter_ - leftEyeDelta_ * idBack;
    rightEyeCenterEff_ = rightEyeCenter_ - rightEyeDelta_ * idBack;
    const glm::vec3 condyleEff = condyleCenter_ - condyleDelta_ * idBack;

    // 0.25) Generalized Parametric Human Identity Construction (FLAME 2020 26805-v basis)
    const HeadSculptParams& sc = expr.sculpt;
    if (!cacheHit && sc.useParametricBase && hasParametricBasis_ && basisNumVerts_ == nVerts) {
        meshData.currentPositions = basisNeutral_;
        const float gb = std::clamp(sc.genderBlend, -1.0f, 1.0f);
        if (gb < -1e-4f) {
            const float mw = -gb;
            #pragma omp parallel for schedule(static)
            for (size_t i = 0; i < nVerts; ++i) meshData.currentPositions[i] += basisMaleDelta_[i] * mw;
        } else if (gb > 1e-4f) {
            const float fw = gb;
            #pragma omp parallel for schedule(static)
            for (size_t i = 0; i < nVerts; ++i) meshData.currentPositions[i] += basisFemaleDelta_[i] * fw;
        }
        const uint32_t nS = std::min<uint32_t>(24u, basisNumShape_);
        for (uint32_t k = 0; k < nS; ++k) {
            const float w = std::clamp(sc.shapePC[k], -3.0f, 3.0f);
            if (std::abs(w) <= 1e-4f) continue;
            const auto& d = basisShape_[k];
            #pragma omp parallel for schedule(static)
            for (size_t i = 0; i < nVerts; ++i) meshData.currentPositions[i] += d[i] * w;
        }
        // Intuitive macro sliders (Age & Facial Weight mapped cleanly onto low-order FLAME PCs)
        const float age = std::clamp(sc.ageFactor, -0.5f, 1.0f);
        if (std::abs(age) > 1e-4f && basisNumShape_ > 5u) {
            #pragma omp parallel for schedule(static)
            for (size_t i = 0; i < nVerts; ++i) {
                meshData.currentPositions[i] += basisShape_[2][i] * (0.35f * age) + basisShape_[5][i] * (0.25f * age);
            }
        }
        const float wt = std::clamp(sc.weightFactor, -1.0f, 1.0f);
        if (std::abs(wt) > 1e-4f && basisNumShape_ > 3u) {
            #pragma omp parallel for schedule(static)
            for (size_t i = 0; i < nVerts; ++i) {
                meshData.currentPositions[i] += basisShape_[1][i] * (0.75f * wt) - basisShape_[3][i] * (0.25f * wt);
            }
        }
        auto centroidOf = [&](const int rng[2], const glm::vec3& fallback) -> glm::vec3 {
            int s = std::max(0, rng[0]);
            int e = std::min(static_cast<int>(nVerts), rng[1]);
            if (e <= s) return fallback;
            glm::vec3 sum(0.0f);
            for (int vi = s; vi < e; ++vi) sum += meshData.currentPositions[static_cast<size_t>(vi)];
            return sum / static_cast<float>(e - s);
        };
        leftEyeCenterEff_ = centroidOf(eyeLeftRange_, leftEyeCenterEff_);
        rightEyeCenterEff_ = centroidOf(eyeRightRange_, rightEyeCenterEff_);
    }

    perfLap.lap(kPsBase);
    // 0.5) Universal Character Creator Head, Jaw, Ear, Eye/Orbital & Mouth Sculpting
    const bool hasHeadSculpt =
        std::abs(sc.headWidthMm) > 1e-4f || std::abs(sc.craniumHeightMm) > 1e-4f ||
        std::abs(sc.templeWidthMm) > 1e-4f || std::abs(sc.cheekboneProminenceMm) > 1e-4f ||
        std::abs(sc.cheekFullnessMm) > 1e-4f || std::abs(sc.jawWidthMm) > 1e-4f ||
        std::abs(sc.jawlineDefinition) > 1e-4f || std::abs(sc.chinProjectionMm) > 1e-4f ||
        std::abs(sc.chinHeightMm) > 1e-4f || std::abs(sc.chinWidthMm) > 1e-4f ||
        std::abs(sc.earProtrusionDeg) > 1e-4f || std::abs(sc.earSizePct) > 1e-4f ||
        std::abs(sc.earVerticalMm) > 1e-4f || std::abs(sc.earTiltDeg) > 1e-4f ||
        std::abs(sc.earLobeSizePct) > 1e-4f || std::abs(sc.earHelixFlareMm) > 1e-4f ||
        std::abs(sc.earCartilageRelief) > 1e-4f ||
        std::abs(sc.eyeSizePct) > 1e-4f || std::abs(sc.eyeDepthMm) > 1e-4f ||
        std::abs(sc.canthalTiltDeg) > 1e-4f || std::abs(sc.interpupillaryMm) > 1e-4f ||
        std::abs(sc.upperLidFoldMm) > 1e-4f || std::abs(sc.tearTroughSmooth) > 1e-4f ||
        std::abs(sc.mouthWidthMm) > 1e-4f || std::abs(sc.upperLipVolume) > 1e-4f ||
        std::abs(sc.lowerLipVolume) > 1e-4f || std::abs(sc.cupidsBow) > 1e-4f ||
        std::abs(sc.lipCornerLiftMm) > 1e-4f || std::abs(sc.philtrumDepthMm) > 1e-4f;

    if (!cacheHit && hasHeadSculpt) {
        const float earProtRad = glm::radians(sc.earProtrusionDeg);
        const float earTiltRad = glm::radians(sc.earTiltDeg);
        const float earScale = 1.0f + sc.earSizePct * 0.01f;
        const float lobeScale = sc.earLobeSizePct * 0.01f;
        const float eyeScale = 1.0f + sc.eyeSizePct * 0.01f;
        const float canthalRad = glm::radians(sc.canthalTiltDeg);
        const float ipdHalfM = sc.interpupillaryMm * 0.0005f;
        const float eyeDepthM = sc.eyeDepthMm * 0.001f;

        // Classify non-skin internal components quickly from vertex index / subunit
        const bool hasSub = (meshData.vertexSubunitIds.size() == nVerts);
        #pragma omp parallel for schedule(static)
        for (size_t i = 0; i < nVerts; ++i) {
            const int vi = static_cast<int>(i);
            const bool isLeftEye = (vi >= eyeLeftRange_[0] && vi < eyeLeftRange_[1]);
            const bool isRightEye = (vi >= eyeRightRange_[0] && vi < eyeRightRange_[1]);
            const bool isLeftLash = (vi >= lashLeftRange_[0] && vi < lashLeftRange_[1]);
            const bool isRightLash = (vi >= lashRightRange_[0] && vi < lashRightRange_[1]);
            const float sid = hasSub ? meshData.vertexSubunitIds[i] : 0.0f;
            const bool isOral = (sid >= 7.5f && sid <= 11.5f); // 8=Teeth,9=Gingiva,10=Tongue,11=OralCavity

            glm::vec3& p = meshData.currentPositions[i];
            if (isLeftEye || isRightEye) {
                const glm::vec3 ec = isLeftEye ? leftEyeCenterEff_ : rightEyeCenterEff_;
                const float sSign = isLeftEye ? 1.0f : -1.0f;
                glm::vec3 rel = (p - ec) * eyeScale;
                if (std::abs(canthalRad) > 1e-5f) {
                    rel = rotateAroundAxisPoint(rel, glm::vec3(0.0f), glm::vec3(0.0f, 0.0f, 1.0f), sSign * canthalRad);
                }
                p = ec + rel + glm::vec3(sSign * ipdHalfM, 0.0f, eyeDepthM);
                continue;
            }
            if (isOral) {
                continue; // teeth/gingiva remain distortion-free (mouth edits affect lips/corners only)
            }

            const glm::vec3 r = p;
            const float ax = std::abs(r.x);
            const float sx = (r.x >= 0.0f) ? 1.0f : -1.0f;

            // --- Head & Jaw sculpting (masked away from eyeballs/lashes/deep ear) ---
            float earExclude = 1.0f - smoothFalloff(std::max(0.0f, ax - 0.058f), 0.012f);
            float wHead = std::clamp((r.y + 0.105f) / 0.14f, 0.0f, 1.0f) * smoothFalloff(std::max(0.0f, r.z + 0.08f) * 0.25f, 1.0f);
            if (!isLeftLash && !isRightLash) {
                p.x += sx * (sc.headWidthMm * 0.001f) * smoothFalloff(std::max(0.0f, 0.055f - ax) * 0.0f + std::max(0.0f, -r.y - 0.06f), 0.05f)
                     * std::clamp(ax / 0.045f, 0.0f, 1.0f) * earExclude;
                p.y += (sc.craniumHeightMm * 0.001f) * std::clamp((r.y - 0.025f) / 0.085f, 0.0f, 1.0f) * wHead;
                float wTemple = gaussian1D(r.y - 0.040f, 0.024f) * gaussian1D(r.z - 0.015f, 0.032f) * std::clamp((ax - 0.030f) / 0.028f, 0.0f, 1.0f);
                p.x += sx * (sc.templeWidthMm * 0.001f) * wTemple;

                float wMal = gaussian1D(r.y - 0.004f, 0.018f) * gaussian1D(r.z - 0.036f, 0.024f) * gaussian1D(ax - 0.044f, 0.018f);
                p.z += (sc.cheekboneProminenceMm * 0.0008f) * wMal;
                p.x += sx * (sc.cheekboneProminenceMm * 0.0007f) * wMal;

                float wCheek = gaussian1D(r.y + 0.024f, 0.022f) * gaussian1D(r.z - 0.032f, 0.025f) * gaussian1D(ax - 0.040f, 0.018f);
                p.z += (sc.cheekFullnessMm * 0.0007f) * wCheek;
                p.x += sx * (sc.cheekFullnessMm * 0.0008f) * wCheek;

                float wJaw = gaussian1D(r.y + 0.058f, 0.022f) * std::clamp((ax - 0.022f) / 0.028f, 0.0f, 1.0f)
                           * smoothFalloff(std::max(0.0f, -0.02f - r.z), 0.04f);
                p.x += sx * (sc.jawWidthMm * 0.001f) * wJaw;

                // Jawline definition sharpens inferior mandibular border relative to submental neck
                float wJawLine = gaussian1D(r.y + 0.068f, 0.014f) * smoothFalloff(std::max(0.0f, r.z + 0.015f) * 0.0f + std::max(0.0f, -0.01f - r.z), 0.04f)
                               * smoothFalloff(std::max(0.0f, ax - 0.062f), 0.015f);
                p.z += (sc.jawlineDefinition * 0.0022f) * wJawLine * smoothFalloff(ax, 0.065f);
                p.y -= (sc.jawlineDefinition * 0.0016f) * wJawLine;

                float wChin = gaussian1D(ax, 0.022f) * gaussian1D(r.y + 0.074f, 0.016f) * std::clamp((r.z - 0.020f) / 0.030f, 0.0f, 1.0f);
                p.z += (sc.chinProjectionMm * 0.001f) * wChin;
                p.y -= (sc.chinHeightMm * 0.001f) * wChin;
                p.x += sx * (sc.chinWidthMm * 0.0008f) * wChin * std::clamp(ax / 0.012f, 0.0f, 1.0f);
            }

            // --- Eyes & Orbital ---
            {
                const glm::vec3 ec = (r.x >= 0.0f) ? leftEyeCenterEff_ : rightEyeCenterEff_;
                const float sSign = (r.x >= 0.0f) ? 1.0f : -1.0f;
                glm::vec3 dE = r - ec;
                float rDist = glm::length(dE);
                float wOrb = (isLeftLash || isRightLash) ? 1.0f : smoothFalloff(std::max(0.0f, rDist - 0.013f), 0.018f);
                if (wOrb > 1e-5f) {
                    if (std::abs(sc.eyeSizePct) > 1e-4f) {
                        float scaleW = (isLeftLash || isRightLash) ? 1.0f : smoothFalloff(std::max(0.0f, rDist - 0.012f), 0.013f);
                        p += (dE * (eyeScale - 1.0f)) * scaleW;
                    }
                    if (std::abs(canthalRad) > 1e-5f) {
                        glm::vec3 rotP = rotateAroundAxisPoint(p, ec, glm::vec3(0.0f, 0.0f, 1.0f), sSign * canthalRad * wOrb);
                        p = rotP;
                    }
                    p.x += sSign * ipdHalfM * wOrb;
                    p.z += eyeDepthM * wOrb;
                }
                // Upper lid fold & tear trough
                if (!isLeftLash && !isRightLash) {
                    float wUpper = gaussian1D(r.y - (ec.y + 0.007f), 0.0055f) * gaussian1D(std::abs(r.x - ec.x), 0.014f)
                                 * std::clamp((r.z - ec.z) / 0.014f, 0.0f, 1.0f);
                    p.y -= (sc.upperLidFoldMm * 0.0009f) * wUpper;
                    p.z += (sc.upperLidFoldMm * 0.0005f) * wUpper;

                    float wTear = gaussian1D(r.y - (ec.y - 0.010f), 0.0055f) * gaussian1D(std::abs(r.x - ec.x), 0.013f)
                                * std::clamp((r.z - (ec.z + 0.004f)) / 0.012f, 0.0f, 1.0f);
                    p.z += (sc.tearTroughSmooth * 0.0014f) * wTear;
                }
            }

            // --- Mouth & Lips (skin surface only, z > 0.036, |x| < 0.042, y in [-0.068, -0.020]) ---
            if (!isLeftLash && !isRightLash && r.z > 0.034f && r.y > -0.072f && r.y < -0.016f && ax < 0.044f) {
                float mouthBaseY = subnasaleRef_.y - 0.022f; // ~ -0.0445
                float wMouth = gaussian1D(r.y - mouthBaseY, 0.016f) * gaussian1D(ax, 0.026f);
                p.x += sx * (sc.mouthWidthMm * 0.001f) * wMouth * std::clamp(ax / 0.016f, 0.0f, 1.0f);

                float wUpperLip = gaussian1D(r.y - (mouthBaseY + 0.0055f), 0.0048f) * gaussian1D(ax, 0.018f);
                p.z += (sc.upperLipVolume * 0.0020f) * wUpperLip;
                p.y += (sc.upperLipVolume * 0.0010f) * wUpperLip;

                float wLowerLip = gaussian1D(r.y - (mouthBaseY - 0.0070f), 0.0055f) * gaussian1D(ax, 0.017f);
                p.z += (sc.lowerLipVolume * 0.0024f) * wLowerLip;
                p.y -= (sc.lowerLipVolume * 0.0012f) * wLowerLip;

                // Cupid's bow peaks (+y at |x|~4.5mm, -y at x=0)
                float peakBow = gaussian1D(ax - 0.0048f, 0.0032f) - 0.65f * gaussian1D(ax, 0.0028f);
                p.y += (sc.cupidsBow * 0.0014f) * peakBow * gaussian1D(r.y - (mouthBaseY + 0.007f), 0.0035f);

                // Mouth corner lift
                float wCorner = gaussian1D(ax - 0.022f, 0.0075f) * gaussian1D(r.y - mouthBaseY, 0.0085f);
                p.y += (sc.lipCornerLiftMm * 0.001f) * wCorner;

                // Philtrum depth
                float wPhiltrum = gaussian1D(ax, 0.0042f) * gaussian1D(r.y - (mouthBaseY + 0.012f), 0.0055f);
                p.z -= (sc.philtrumDepthMm * 0.001f) * wPhiltrum;
            }

            // --- Anatomical Ears (Works cleanly across OHP, Carbon3, ER3, and N1.10 head meshes) ---
            const float eRootX = hasAutoEarBounds_ ? earRootX_ : 0.058f;
            const float eBotY = hasAutoEarBounds_ ? earBotY_ : -0.036f;
            const float eTopY = hasAutoEarBounds_ ? earTopY_ : 0.032f;
            const float eFrontZ = hasAutoEarBounds_ ? earFrontZ_ : 0.012f;
            const float eBackZ = hasAutoEarBounds_ ? earBackZ_ : -0.052f;
            const float eCtrY = hasAutoEarBounds_ ? earCenterY_ : -0.005f;
            const float eCtrZ = hasAutoEarBounds_ ? earCenterZ_ : -0.010f;
            if (!isLeftLash && !isRightLash && ax > (eRootX - 0.003f) &&
                r.y > (eBotY - 0.008f) && r.y < (eTopY + 0.007f) &&
                r.z > (eBackZ - 0.008f) && r.z < (eFrontZ + 0.009f)) {
                float earBlend = std::clamp((ax - (eRootX - 0.002f)) / 0.009f, 0.0f, 1.0f)
                               * smoothFalloff(std::max(0.0f, (eBotY - 0.001f) - r.y), 0.007f)
                               * smoothFalloff(std::max(0.0f, r.y - (eTopY - 0.001f)), 0.006f)
                               * smoothFalloff(std::max(0.0f, r.z - (eFrontZ + 0.001f)), 0.008f);
                if (earBlend > 1e-5f) {
                    const glm::vec3 pivot(sx * eRootX, eCtrY, eFrontZ - 0.002f);
                    glm::vec3 q = p - pivot;
                    // Ear scale around ear attachment center
                    q *= glm::mix(1.0f, earScale, earBlend);
                    // Lobe size
                    if (std::abs(lobeScale) > 1e-4f) {
                        float wLobe = std::clamp((-q.y - 0.006f) / 0.018f, 0.0f, 1.0f) * earBlend;
                        q.y -= lobeScale * 0.009f * wLobe;
                        q.x += sx * lobeScale * 0.002f * wLobe;
                    }
                    // Cartilage Relief: sharpens concha concavity, antihelix ridge, scapha groove & helix curl
                    if (sc.earCartilageRelief > 1e-4f && r.z < eFrontZ) {
                        const glm::vec2 meatus(eCtrZ + 0.004f, eCtrY - 0.001f); // (z, y)
                        const glm::vec2 zy(r.z - meatus.x, r.y - meatus.y);
                        float rEar = std::hypot(zy.x * 1.15f, zy.y * 0.80f);
                        float postMask = std::clamp((0.004f - zy.x) / 0.014f, 0.0f, 1.0f);
                        float concha = std::exp(-((rEar - 0.0055f) / 0.0048f) * ((rEar - 0.0055f) / 0.0048f));
                        float antihelix = std::exp(-((rEar - 0.0135f) / 0.0032f) * ((rEar - 0.0135f) / 0.0032f)) * postMask;
                        float scapha = std::exp(-((rEar - 0.0178f) / 0.0025f) * ((rEar - 0.0178f) / 0.0025f)) * postMask;
                        float helix = std::exp(-((rEar - 0.0220f) / 0.0035f) * ((rEar - 0.0220f) / 0.0035f));
                        float dispLat = (-0.0018f * concha + 0.0014f * antihelix - 0.0009f * scapha + 0.0016f * helix)
                                      * sc.earCartilageRelief * earBlend;
                        q.x += sx * dispLat;
                        q.z += 0.35f * (-0.0010f * scapha + 0.0012f * helix) * sc.earCartilageRelief * earBlend;
                    }
                    // Helix superior flare
                    if (std::abs(sc.earHelixFlareMm) > 1e-4f) {
                        float wHelix = std::clamp((q.y + 0.002f) / 0.020f, 0.0f, 1.0f) * std::clamp((-q.z + 0.002f) / 0.020f, 0.0f, 1.0f);
                        q.x += sx * (sc.earHelixFlareMm * 0.001f) * wHelix * earBlend;
                    }
                    // Ear Protrusion (Y-axis hinge rotation around tragus/mastoid sulcus: negative = pin closer to head!)
                    if (std::abs(earProtRad) > 1e-5f) {
                        q = rotateAroundAxisPoint(q, glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f), -sx * earProtRad * earBlend);
                    }
                    // Ear Tilt (X-axis sagittal tilt)
                    if (std::abs(earTiltRad) > 1e-5f) {
                        q = rotateAroundAxisPoint(q, glm::vec3(0.0f), glm::vec3(1.0f, 0.0f, 0.0f), earTiltRad * earBlend);
                    }
                    p = pivot + q + glm::vec3(0.0f, (sc.earVerticalMm * 0.001f) * earBlend, 0.0f);
                }
            }
        }
        leftEyeCenterEff_ += glm::vec3(ipdHalfM, 0.0f, eyeDepthM);
        rightEyeCenterEff_ += glm::vec3(-ipdHalfM, 0.0f, eyeDepthM);
    }

    const glm::vec3& leftEyeC = leftEyeCenterEff_;
    const glm::vec3& rightEyeC = rightEyeCenterEff_;

    // 0.75) Phase 20 direct mesh sculpt layer (sparse per-vertex offsets from the Face Mesh editor)
    if (!cacheHit && sc.meshIdx.size() == sc.meshDelta.size()) {
        for (size_t k = 0; k < sc.meshIdx.size(); ++k) {
            const uint32_t vi = sc.meshIdx[k];
            if (vi < nVerts) meshData.currentPositions[vi] += sc.meshDelta[k];
        }
    }

    // 0.8) Phase 20 teeth geometry (subunit 8 = enamel, 9 = gingiva). Arches split at the occlusal plane (median tooth
    // height); size scales each arch about its centre, length stretches the incisal edges away from the gum line, arch width
    // scales laterally, protrusion moves the arch forward. Gums take the arch width / protrusion so teeth stay seated.
    if (!cacheHit && (std::abs(sc.teethSizePct) + std::abs(sc.teethLengthPct) + std::abs(sc.teethArchWidthMm) + std::abs(sc.teethUpperProtrusionMm) +
         std::abs(sc.teethLowerProtrusionMm)) > 1e-4f && meshData.vertexSubunitIds.size() == nVerts) {
        std::vector<uint32_t> teeth, gums;
        for (size_t i = 0; i < nVerts; ++i) {
            const int id = int(meshData.vertexSubunitIds[i] + 0.5f);
            if (id == 8) teeth.push_back(uint32_t(i)); else if (id == 9) gums.push_back(uint32_t(i));
        }
        if (!teeth.empty()) {
            std::vector<float> ys;
            for (uint32_t v : teeth) ys.push_back(meshData.currentPositions[v].y);
            std::nth_element(ys.begin(), ys.begin() + long(ys.size() / 2), ys.end());
            const float yOcc = ys[ys.size() / 2];
            for (int arch = 0; arch < 2; ++arch) {   // 0 upper, 1 lower
                glm::vec3 c(0.0f), lo(1e9f), hi(-1e9f);
                int n = 0;
                for (uint32_t v : teeth) {
                    const glm::vec3& p = meshData.currentPositions[v];
                    if ((p.y >= yOcc) != (arch == 0)) continue;
                    c += p; lo = glm::min(lo, p); hi = glm::max(hi, p); ++n;
                }
                if (!n) continue;
                c /= float(n);
                const float halfW = std::max(0.005f, 0.5f * (hi.x - lo.x));
                const float sx = 1.0f + sc.teethArchWidthMm * 0.001f / (2.0f * halfW);
                const float ss = 1.0f + sc.teethSizePct * 0.01f;
                const float gumY = arch == 0 ? hi.y : lo.y;   // gum side of the arch
                const float sl = 1.0f + sc.teethLengthPct * 0.01f;
                const float dz = (arch == 0 ? sc.teethUpperProtrusionMm : sc.teethLowerProtrusionMm) * 0.001f;
                for (uint32_t v : teeth) {
                    glm::vec3& p = meshData.currentPositions[v];
                    if ((p.y >= yOcc) != (arch == 0)) continue;
                    glm::vec3 q = c + (p - c) * ss;                  // size
                    q.y = gumY + (q.y - gumY) * sl;                  // incisal length from the gum line
                    q.x = c.x + (q.x - c.x) * sx;                    // arch width
                    q.z += dz;                                       // protrusion
                    p = q;
                }
                for (uint32_t v : gums) {
                    glm::vec3& p = meshData.currentPositions[v];
                    if ((p.y >= yOcc) != (arch == 0)) continue;
                    p.x = c.x + (p.x - c.x) * sx;
                    p.z += dz;
                }
            }
        }
    }

    if (cacheHit) {
        leftEyeCenterEff_ = cache.leftEye;
        rightEyeCenterEff_ = cache.rightEye;
    } else {
        cache.valid = true;
        cache.owner = this;
        cache.mesh = &meshData;
        cache.epoch = gRigDataEpoch.load();
        cache.memberData = memberData;
        std::memcpy(cache.variants, variants, sizeof variants);
        cache.identityBlend = expr.identityBlend;
        cache.sc = expr.sculpt;
        cache.rest = meshData.restPositions;
        cache.subunits = meshData.vertexSubunitIds;
        cache.out = meshData.currentPositions;
        cache.leftEye = leftEyeCenterEff_;
        cache.rightEye = rightEyeCenterEff_;
    }
    perfLap.lap(kPsSculpt);
    const float photoFlameWeight = expr.preset == ExpressionPreset::PhotoMatchFLAME ? std::clamp(expr.photoFlameWeight, 0.0f, 1.0f) : 0.0f;
    if (hasPhotoFlame_ && photoFlameWeight > 0.0f && photoFlameDelta_.deltaPositions.size() == nVerts) {
        #pragma omp parallel for schedule(static)
        for (size_t i = 0; i < nVerts; ++i) meshData.currentPositions[i] += photoFlameDelta_.deltaPositions[i] * photoFlameWeight;
        // Early in the blend the lips may still be in contact. Use the same
        // late ramp checked by the photo fitter, releasing it for jaw opening.
        const float closure = glm::smoothstep(0.8f, 1.0f, photoFlameWeight)
                            * (1.0f - glm::smoothstep(0.0f, 4.0f, expr.jawAngleDeg));
        if (closure > 0.0f) {
            for (const auto& lip : photoLipOffsets_)
                if (lip.vertex < nVerts) meshData.currentPositions[lip.vertex] += lip.delta * closure;
        }
    }
    // 1) Apply expression blendshape deltas (purely oral/midface; masked below forehead hairline)
    const float eyeMidYMask = 0.5f * (leftEyeC.y + rightEyeC.y);
    auto addDelta = [&](const RigDeltaField& field, float weight) {
        if (std::abs(weight) < 1e-6f || field.deltaPositions.size() != nVerts) return;
        #pragma omp parallel for schedule(static)
        for (size_t i = 0; i < nVerts; ++i) {
            float foreheadMask = smoothFalloff(std::max(0.0f, meshData.restPositions[i].y - (eyeMidYMask + 0.022f)), 0.018f);
            if (foreheadMask > 1e-5f) {
                meshData.currentPositions[i] += field.deltaPositions[i] * (weight * foreheadMask);
            }
        }
    };

    // N1.5/N1.6 AU components with Certified C^1 Safety Envelope (AU6 lower-lid safe without blink attenuation)
    if (hasAU_) {
        ExpressionParams e = expr;
        if (e.useSmileMacro) applySmileMacro(e);
        if (hasEnvelope_ && e.useSafetyEnvelope) {
            EnvelopeStatus es = computeEnvelopeStatus(e);
            for (int k = 0; k < 6; ++k) e.au[k] = es.effectiveAU[k];
        }
        for (int k = 0; k < 6; ++k) {
            const float w = e.au[k];
            const auto& auVec = (!useN18Rig && n17AuDelta_[k].size() == nVerts) ? n17AuDelta_[k] : auDelta_[k];
            if (std::abs(w) < 1e-8f || auVec.size() != nVerts) continue;
            #pragma omp parallel for schedule(static)
            for (size_t i = 0; i < nVerts; ++i) {
                meshData.currentPositions[i] += auVec[i] * w;
            }
        }
    }

    addDelta(closedSmileDelta_, expr.smileWeight);
    addDelta(openSmileDelta_, expr.openSmileWeight);
    addDelta(lipPurseDelta_, expr.lipPurseWeight);
    addDelta(activeSpeechDelta, expr.speechWeight);

    // 1.5) Generalized 20-channel FLAME FACS delta evaluation scaled by expressiveness
    if (hasParametricBasis_ && basisNumVerts_ == nVerts) {
        const float eff = std::clamp(expr.expressiveness, 0.0f, 1.5f);
        const uint32_t nF = std::min<uint32_t>(20u, basisNumFacs_);
        for (uint32_t k = 0; k < nF; ++k) {
            const float w = expr.facs[k] * eff;
            if (std::abs(w) <= 1e-5f) continue;
            const auto& d = basisFacs_[k];
            #pragma omp parallel for schedule(static)
            for (size_t i = 0; i < nVerts; ++i) meshData.currentPositions[i] += d[i] * w;
        }
    }

    // 2) Continuous mandibular jaw rotation around TMJ condyle hinge (+X axis rotates chin down/back: positive angle opens mouth)
    const float jawTotalDeg = expr.jawAngleDeg + (expr.useSmileMacro ? std::max(0.0f, expr.smileIntensity) * (macroPerUnit_[4] + expr.jawParticipation) : 0.0f);
    if (std::abs(jawTotalDeg) > 1e-4f || std::abs(expr.jawShiftX) > 1e-4f || std::abs(expr.jawForward) > 1e-4f) {
        float maxAngle = glm::radians(jawTotalDeg);
        const glm::vec3 jawTrans(expr.jawShiftX * 0.008f, 0.0f, expr.jawForward * 0.008f);
        #pragma omp parallel for schedule(static)
        for (size_t i = 0; i < nVerts; ++i) {
            float w = (i < activeJawWeights.size()) ? activeJawWeights[i] : 0.0f;
            if (w <= 1e-5f) continue;
            if (std::abs(maxAngle) > 1e-5f) {
                meshData.currentPositions[i] = rotateAroundAxisPoint(
                    meshData.currentPositions[i],
                    condyleEff,
                    glm::vec3(1.0f, 0.0f, 0.0f),
                    maxAngle * w);
            }
            meshData.currentPositions[i] += jawTrans * w;
        }
    }

    perfLap.lap(kPsExpr);
    // 3) Localized anatomical nasal editing (strictly gated by nasal protection mask!)
    const float bridgeHeightM = nose.bridgeHeightMm * 0.001f;
    const float bridgeWidthM = nose.bridgeWidthMm * 0.001f;
    const float dorsumCurvM = nose.dorsumCurvatureMm * 0.001f;
    const float tipProjM = nose.tipProjectionMm * 0.001f;
    const float tipRotRad = glm::radians(nose.tipRotationDeg);
    const float tipWidthM = nose.tipWidthMm * 0.001f;
    const float alarWidthM = nose.alarWidthMm * 0.001f;
    const float alarFlareM = nose.alarFlareMm * 0.001f;
    const float nostrilWidthM = nose.nostrilWidthMm * 0.001f;
    const float nostrilOrientRad = glm::radians(nose.nostrilOrientationDeg);
    const float columellaProjM = nose.columellaProjectionMm * 0.001f;
    const float nostrilDepthM = nose.nostrilDepthOffsetMm * 0.001f;

    const glm::vec3 vestAxis = glm::normalize(glm::vec3(0.0f, std::sin(glm::radians(58.0f)), -std::cos(glm::radians(58.0f))));

    float maxNonNasalDriftM = 0.0f;

    // Locate live pronasale peak on currentPositions so shifted/parametric heads get full 1:1 nasal response
    glm::vec3 liveTip = pronasaleRef_;
    float bestTipZ = -1e9f;
    for (size_t i = 0; i < nVerts; ++i) {
        const float m = (i < nasalProtectionMask_.size()) ? nasalProtectionMask_[i] : 0.0f;
        if (m < 0.25f) continue;
        const float wV = (i < vestibuleDepthWeights_.size()) ? vestibuleDepthWeights_[i] : 0.0f;
        if (wV > 0.25f) continue;
        const glm::vec3& q = meshData.currentPositions[i];
        if (std::abs(q.x) < 0.008f && q.y > -0.045f && q.y < 0.035f && q.z > bestTipZ) {
            bestTipZ = q.z;
            liveTip = q;
        }
    }
    const glm::vec3 refShift = (bestTipZ > -1e8f) ? (liveTip - pronasaleRef_) : glm::vec3(0.0f);
    const glm::vec3 nasionCur = nasionRef_ + refShift;
    const glm::vec3 dorsumCur = dorsumRef_ + refShift;
    const glm::vec3 pronasaleCur = pronasaleRef_ + refShift;
    const glm::vec3 subnasaleCur = subnasaleRef_ + refShift;
    const glm::vec3 alarLeftCur = alarLeftRef_ + refShift;
    const glm::vec3 alarRightCur = alarRightRef_ + refShift;
    const glm::vec3 leftNostrilCur = leftNostrilCenter_ + refShift;
    const glm::vec3 rightNostrilCur = rightNostrilCenter_ + refShift;

    #pragma omp parallel for schedule(static) reduction(max : maxNonNasalDriftM)
    for (size_t i = 0; i < nVerts; ++i) {
        const glm::vec3& pRest = meshData.restPositions[i];
        const glm::vec3 pBeforeNose = meshData.currentPositions[i];
        float mask = 0.0f;
        if (i < nasalProtectionMask_.size()) {
            mask = nasalProtectionMask_[i];
        } else {
            // Emergency geometric fallback if rig not loaded
            if (pBeforeNose.z > 0.044f && pBeforeNose.y > -0.028f && pBeforeNose.y < 0.035f && std::abs(pBeforeNose.x) < 0.022f) {
                float d = glm::length((pBeforeNose - pronasaleCur) / glm::vec3(0.022f, 0.034f, 0.028f));
                mask = smoothFalloff(d, 1.0f);
            }
        }

        if (mask <= 1e-5f) {
            continue;
        }

        glm::vec3 p = pBeforeNose;
        glm::vec3 delta(0.0f);

        // Region weights relative to live anatomical landmarks (in meters)
        float wBridge = gaussian1D(pBeforeNose.y - (nasionCur.y * 0.65f + dorsumCur.y * 0.35f), 0.011f)
                      * gaussian1D(pBeforeNose.x, 0.011f)
                      * smoothFalloff(std::max(0.0f, 0.056f - pBeforeNose.z + refShift.z), 0.020f);

        float wDorsumMid = gaussian1D(pBeforeNose.y - dorsumCur.y, 0.0085f)
                         * gaussian1D(pBeforeNose.x, 0.009f);

        float wTip = smoothFalloff(glm::length((pBeforeNose - pronasaleCur) / glm::vec3(0.013f, 0.012f, 0.016f)), 1.0f);

        float wAlaL = smoothFalloff(glm::length((pBeforeNose - alarLeftCur) / glm::vec3(0.010f, 0.009f, 0.013f)), 1.0f);
        float wAlaR = smoothFalloff(glm::length((pBeforeNose - alarRightCur) / glm::vec3(0.010f, 0.009f, 0.013f)), 1.0f);
        float wAlarBoth = std::max(wAlaL, wAlaR);

        float wColumella = gaussian1D(pBeforeNose.x, 0.0045f)
                         * gaussian1D(pBeforeNose.y - (subnasaleCur.y + 0.006f), 0.0065f)
                         * smoothFalloff(std::abs(pBeforeNose.z - (0.066f + refShift.z)), 0.014f);

        // Vestibule weight suppresses external-surface stretching inside deep nostril sleeves where appropriate
        float wVest = (i < vestibuleDepthWeights_.size()) ? vestibuleDepthWeights_[i] : 0.0f;
        float extWeight = std::clamp(1.0f - 0.75f * wVest, 0.15f, 1.0f);
        float effMask = (mask >= 0.05f) ? std::clamp(std::max(mask, wTip * (1.0f - wVest)), 0.0f, 1.0f) : mask;

        // 1 & 2: Bridge height & width
        delta.z += bridgeHeightM * wBridge;
        float signX = (pBeforeNose.x > 0.0005f) ? 1.0f : ((pBeforeNose.x < -0.0005f) ? -1.0f : 0.0f);
        delta.x += signX * bridgeWidthM * 0.5f * gaussian1D(pBeforeNose.y - dorsumCur.y, 0.013f)
                 * gaussian1D(std::abs(pBeforeNose.x) - 0.006f, 0.006f);

        // 3: Dorsum curvature (hump/scoop)
        delta.z += dorsumCurvM * wDorsumMid;
        delta.y += dorsumCurvM * 0.15f * wDorsumMid;

        // 4 & 6: Tip projection & tip width
        delta.z += tipProjM * wTip * extWeight;
        delta.x += signX * tipWidthM * 0.5f * wTip * gaussian1D(std::abs(pBeforeNose.x) - 0.0045f, 0.005f);

        // 7 & 8: Alar width & alar flare
        delta.x += signX * alarWidthM * 0.5f * (wAlarBoth + 0.35f * wVest * (std::abs(pBeforeNose.x) > 0.003f ? 1.0f : 0.0f));
        delta.x += signX * alarFlareM * 0.7f * wAlarBoth;
        delta.y += alarFlareM * 0.25f * wAlarBoth;
        delta.z += alarFlareM * 0.20f * wAlarBoth;

        // 9 & 10: Nostril width & nostril orientation (localized per side around nostril centers)
        float dLeftN = glm::length((pBeforeNose - leftNostrilCur) / glm::vec3(0.009f, 0.009f, 0.016f));
        float dRightN = glm::length((pBeforeNose - rightNostrilCur) / glm::vec3(0.009f, 0.009f, 0.016f));
        float wLeftN = smoothFalloff(dLeftN, 1.0f);
        float wRightN = smoothFalloff(dRightN, 1.0f);

        if (wLeftN > 1e-4f || wRightN > 1e-4f) {
            bool isLeft = (pBeforeNose.x >= 0.0f);
            const glm::vec3& cN = isLeft ? leftNostrilCur : rightNostrilCur;
            float wN = isLeft ? wLeftN : wRightN;
            glm::vec3 rel = pBeforeNose - cN;

            // Nostril width scales local X offset around nostril center (capped softly at columella midline)
            float midFade = std::clamp(std::abs(pBeforeNose.x) / 0.0025f, 0.0f, 1.0f);
            delta.x += (rel.x >= 0.0f ? 1.0f : -1.0f) * nostrilWidthM * 0.45f * wN * midFade;

            // Nostril orientation rotates in XZ/XY nostril plane
            if (std::abs(nostrilOrientRad) > 1e-4f) {
                float angle = (isLeft ? 1.0f : -1.0f) * nostrilOrientRad * wN * midFade;
                glm::vec3 rotP = rotateAroundAxisPoint(p + delta, cN, glm::vec3(0.0f, 1.0f, 0.0f), angle);
                delta += (rotP - (p + delta));
            }
        }

        // 11: Columella projection
        delta.y -= columellaProjM * 0.65f * wColumella;
        delta.z += columellaProjM * 0.75f * wColumella;

        // 12: Nostril vestibule depth offset (moves deep interior rings along vestibule airway axis)
        if (wVest > 1e-4f && std::abs(nostrilDepthM) > 1e-6f) {
            delta += vestAxis * (nostrilDepthM * wVest);
        }

        // Apply linear nasal translation deltas weighted by protection mask
        glm::vec3 pNew = p + delta * effMask;

        // 5: Tip rotation (pitch around subnasale pivot along +X axis)
        if (std::abs(tipRotRad) > 1e-4f) {
            float wRot = std::clamp(wTip + 0.45f * wColumella, 0.0f, 1.0f) * effMask * extWeight;
            if (wRot > 1e-4f) {
                pNew = rotateAroundAxisPoint(pNew, subnasaleCur, glm::vec3(1.0f, 0.0f, 0.0f), -tipRotRad * wRot);
            }
        }
        (void)pRest;

        meshData.currentPositions[i] = pNew;
        // N1.4: N1.3 never updated this value (it always displayed 0). Report the largest nasal-slider
        // displacement on the low-mask fringe (mask < 0.05), i.e. how far edits leak towards protected skin.
        if (mask < 0.05f) {
            maxNonNasalDriftM = std::max(maxNonNasalDriftM, glm::length(pNew - pBeforeNose));
        }
    }

    perfLap.lap(kPsNose);
    // 3.5) Anatomically localized Brow Raise/Furrow (AU1+2+4) & Orbicularis Squint (AU7)
    if (std::abs(expr.browRaise) > 1e-4f || std::abs(expr.browAsym) > 1e-4f || std::abs(expr.squintWeight) > 1e-4f) {
        const size_t headCount = std::min<size_t>(meshData.headVertexCount > 0 ? meshData.headVertexCount : 5023, nVerts);
        const float bBase = std::clamp(expr.browRaise, -1.0f, 1.0f);
        const float bAsym = std::clamp(expr.browAsym, -1.0f, 1.0f);
        const float bSideL = std::clamp(bBase + bAsym * 0.65f, -1.0f, 1.0f);
        const float bSideR = std::clamp(bBase - bAsym * 0.65f, -1.0f, 1.0f);
        const float sq = std::clamp(expr.squintWeight, 0.0f, 1.0f);

        #pragma omp parallel for schedule(static)
        for (size_t i = 0; i < headCount; ++i) {
            glm::vec3& p = meshData.currentPositions[i];
            const glm::vec3& ec = (p.x >= 0.0f) ? leftEyeC : rightEyeC;
            const float dxEye = p.x - ec.x;
            const float dyEye = p.y - ec.y;
            const float dzEye = p.z - ec.z;
            if (dzEye < -0.025f) continue;

            const float wFrontZ = smoothFalloff(std::max(0.0f, (ec.z - 0.008f) - p.z), 0.018f);
            const float lrWeight = 0.5f + 0.5f * std::tanh(p.x / 0.008f);
            const float bSide = bSideR * (1.0f - lrWeight) + bSideL * lrWeight;

            if (std::abs(bSide) > 1e-4f) {
                const float wBrowY = gaussian1D(dyEye - 0.024f, 0.016f);
                const float wBrowX = smoothFalloff(std::max(0.0f, std::abs(p.x) - 0.044f), 0.016f);
                const float wArch = 0.68f + 0.32f * gaussian1D(std::abs(dxEye) - 0.006f, 0.014f);
                const float wBrow = wBrowY * wBrowX * wFrontZ * wArch;
                if (bSide > 0.0f) {
                    p.y += bSide * 0.0056f * wBrow;
                    p.z += bSide * 0.0007f * gaussian1D(dyEye - 0.021f, 0.010f) * wBrowX * wFrontZ;
                } else {
                    const float fur = -bSide;
                    const float sx = (p.x >= 0.0f) ? 1.0f : -1.0f;
                    const float wMedial = gaussian1D(std::abs(p.x) - 0.014f, 0.014f) * gaussian1D(dyEye - 0.019f, 0.013f) * wFrontZ;
                    p.y -= fur * 0.0046f * wBrow;
                    p.x -= sx * fur * 0.0032f * wMedial * std::clamp(std::abs(p.x) / 0.004f, 0.0f, 1.0f);
                    p.z += fur * 0.0014f * gaussian1D(std::abs(p.x), 0.010f) * gaussian1D(dyEye - 0.017f, 0.009f) * wFrontZ;
                }
            }

            if (sq > 1e-4f) {
                const float dxSym = std::abs(p.x) - std::abs(ec.x);
                const float wOrbX = gaussian1D(dxSym, 0.020f);
                const float wLowLid = gaussian1D(dyEye + 0.0075f, 0.0065f) * wOrbX * wFrontZ;
                const float wCanthus = gaussian1D(std::abs(dxSym) - 0.014f, 0.008f) * gaussian1D(dyEye, 0.008f) * wFrontZ;
                p.y += sq * 0.0025f * wLowLid;
                p.z += sq * 0.0007f * wLowLid;
                p.x -= ((p.x >= 0.0f) ? 1.0f : -1.0f) * sq * 0.0010f * wCanthus;
            }
        }
    }

    // 4) N1.6 Gaze-Aware Orbital Socket Envelope Guard + Lower-Lid-Aware Safe Blink + Gaze
    float yrGaze = glm::radians(std::clamp(expr.eyeYawDeg, -28.0f, 28.0f));
    float prGaze = glm::radians(std::clamp(expr.eyePitchDeg, -20.0f, 20.0f));
    glm::vec3 gazeDir(std::sin(yrGaze) * std::cos(prGaze), std::sin(prGaze), std::cos(yrGaze) * std::cos(prGaze));

    if (hasN16OrbitalRig_ && hasEyeRig_) {
        const glm::vec3 cArr[2] = {leftEyeC, rightEyeC};
        const float rArr[2] = {leftEyeRadiusM_, rightEyeRadiusM_};
        for (int s = 0; s < 2; ++s) {
            for (size_t idx = 0; idx < orbitalGuardVerts_[s].size(); ++idx) {
                int vi = orbitalGuardVerts_[s][idx];
                if (vi < 0 || static_cast<size_t>(vi) >= nVerts) continue;
                glm::vec3 rel = meshData.currentPositions[vi] - cArr[s];
                float dist = glm::length(rel);
                if (dist <= 1e-6f) continue;
                float mr = rArr[s] + cornealBulge(rel, cornealBulgeM_, gazeDir) + orbitalGuardExtra_[s][idx];
                if (dist < mr) {
                    meshData.currentPositions[vi] = cArr[s] + (rel / dist) * mr;
                }
            }
        }
    }

    const float restDrape = 0.095f * (1.0f - std::clamp(expr.browRaise, 0.0f, 1.0f));
    const float au5Lift = 0.075f * std::max(0.0f, expr.browRaise - 0.35f);
    const float blinkRawL = std::max(std::clamp(expr.eyelidBlink, 0.0f, 1.0f), std::clamp(expr.eyelidBlinkL, 0.0f, 1.0f));
    const float blinkRawR = std::max(std::clamp(expr.eyelidBlink, 0.0f, 1.0f), std::clamp(expr.eyelidBlinkR, 0.0f, 1.0f));
    const float blinkSide[2] = {
        std::clamp(restDrape + blinkRawL * (1.0f - restDrape) + 0.16f * std::clamp(expr.squintWeight, 0.0f, 1.0f) - au5Lift, -0.10f, 1.0f),
        std::clamp(restDrape + blinkRawR * (1.0f - restDrape) + 0.16f * std::clamp(expr.squintWeight, 0.0f, 1.0f) - au5Lift, -0.10f, 1.0f)
    };
    const float absBlink = std::max(std::abs(blinkSide[0]), std::abs(blinkSide[1]));
    if (absBlink > 1e-6f && activeUpperLidWeights.size() == nVerts) {
        if (hasN16OrbitalRig_ && hasEyeRig_ && blinkArcDeg_ > 1e-3f) {
            float maxRad = glm::radians(blinkArcDeg_);
            const glm::vec3 cArr[2] = {leftEyeC, rightEyeC};
            const float rArr[2] = {leftEyeRadiusM_, rightEyeRadiusM_};
            float eyeMaxRad[2] = {maxRad, maxRad};
            for (int s = 0; s < 2; ++s) {
                if (blinkSide[s] > 0.0f && !lowerRimVerts_[s].empty() && !upperPeakVerts_[s].empty()) {
                    std::vector<std::pair<float, float>> pts;
                    pts.reserve(lowerRimVerts_[s].size());
                    for (int lv : lowerRimVerts_[s]) {
                        if (lv >= 0 && static_cast<size_t>(lv) < nVerts) {
                            pts.emplace_back(meshData.currentPositions[lv].x, meshData.currentPositions[lv].y);
                        }
                    }
                    std::sort(pts.begin(), pts.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
                    auto interpYLow = [&](float x) -> float {
                        if (x <= pts.front().first) return pts.front().second;
                        if (x >= pts.back().first) return pts.back().second;
                        for (size_t k = 1; k < pts.size(); ++k) {
                            if (x <= pts[k].first) {
                                float denom = std::max(pts[k].first - pts[k - 1].first, 1e-9f);
                                float t = (x - pts[k - 1].first) / denom;
                                return pts[k - 1].second * (1.0f - t) + pts[k].second * t;
                            }
                        }
                        return pts.back().second;
                    };
                    float cap = maxRad;
                    for (int vu : upperPeakVerts_[s]) {
                        if (vu < 0 || static_cast<size_t>(vu) >= nVerts) continue;
                        float wu = activeUpperLidWeights[vu];
                        if (wu < 0.5f) continue;
                        glm::vec3 p = meshData.currentPositions[vu] - cArr[s];
                        float ryz = std::hypot(p.y, p.z);
                        if (ryz < 1e-5f) continue;
                        float yLow = interpYLow(meshData.currentPositions[vu].x);
                        float yStop = yLow + 0.00035f;
                        float thetaCur = std::atan2(p.y, p.z);
                        float thetaStop = std::asin(std::clamp((yStop - cArr[s].y) / ryz, -0.98f, 0.98f));
                        float avail = std::max(0.0f, thetaCur - thetaStop) / wu;
                        cap = std::min(cap, avail);
                    }
                    eyeMaxRad[s] = cap;
                }
            }

            const size_t headCount = std::min<size_t>(meshData.headVertexCount > 0 ? meshData.headVertexCount : 5023, nVerts);
            #pragma omp parallel for schedule(static)
            for (size_t i = 0; i < headCount; ++i) {
                float w = activeUpperLidWeights[i];
                if (w <= 1e-5f) continue;
                int s = (meshData.currentPositions[i].x >= 0.0f) ? 0 : 1;
                const float bS = blinkSide[s];
                const float posBS = std::max(0.0f, bS);
                float ang = eyeMaxRad[s] * w * bS;
                glm::vec3 p = meshData.currentPositions[i] - cArr[s];
                float ca = std::cos(ang), sa = std::sin(ang);
                glm::vec3 pRot = cArr[s] + glm::vec3(p.x, p.y * ca - p.z * sa, p.y * sa + p.z * ca);
                glm::vec3 rel = pRot - cArr[s];
                float dist = glm::length(rel);
                if (dist > 1e-6f) {
                    glm::vec3 d = rel / dist;
                    float bulge = cornealBulge(rel, cornealBulgeM_, gazeDir);
                    float baseClr = allGuardExtra_[i];
                    float minR = rArr[s] + bulge + (baseClr + 0.00058f * posBS * w);
                    if (dist < minR) pRot = cArr[s] + d * minR;
                }
                meshData.currentPositions[i] = pRot;
            }

            const bool useRigidLash = expr.n17RigidLashBlink && n17RigidLashBlink_;
            for (const auto& la : lashAnchors_) {
                if (la.anchorV < 0 || static_cast<size_t>(la.anchorV) >= nVerts) continue;
                int s = la.side;
                const float bS = blinkSide[s];
                const float posBS = std::max(0.0f, bS);
                float rampB = std::min(1.0f, std::abs(bS) * 4.0f);
                float w = activeUpperLidWeights[la.anchorV];
                float ang = eyeMaxRad[s] * w * bS;
                float ca = std::cos(ang), sa = std::sin(ang);
                float rAnchor = glm::length(meshData.currentPositions[la.anchorV] - cArr[s]);
                glm::vec3 rootShift(0.0f);
                if (useRigidLash) {
                    int vi0 = la.base;
                    if (vi0 >= 0 && static_cast<size_t>(vi0) < nVerts) {
                        glm::vec3 p0 = meshData.currentPositions[vi0] - cArr[s];
                        glm::vec3 pRot0 = cArr[s] + glm::vec3(p0.x, p0.y * ca - p0.z * sa, p0.y * sa + p0.z * ca);
                        glm::vec3 rel0 = pRot0 - cArr[s];
                        float dist0 = glm::length(rel0);
                        if (dist0 > 1e-6f) {
                            glm::vec3 d0 = rel0 / dist0;
                            float bulge0 = cornealBulge(rel0, cornealBulgeM_, gazeDir);
                            float minR0 = std::max(
                                rArr[s] + bulge0 + (0.00080f + 0.00050f * posBS * w) * rampB,
                                rAnchor + la.restDr + std::max(0.0f, 0.00025f - la.restDr) * rampB + 0.00022f * posBS);
                            if (dist0 < minR0) {
                                float rTarget0 = dist0 + (minR0 - dist0) * rampB;
                                float rYz0 = std::hypot(rel0.y, rel0.z);
                                glm::vec3 pTarget0;
                                if (rYz0 > 1e-6f && rTarget0 > std::abs(rel0.x) + 1e-4f) {
                                    float yzScale0 = std::sqrt(std::max(0.0f, rTarget0 * rTarget0 - rel0.x * rel0.x)) / rYz0;
                                    pTarget0 = cArr[s] + glm::vec3(rel0.x, rel0.y * yzScale0, rel0.z * yzScale0);
                                } else {
                                    pTarget0 = cArr[s] + d0 * rTarget0;
                                }
                                rootShift = pTarget0 - pRot0;
                            }
                        }
                    }
                }
                for (int k = 0; k < 7; ++k) {
                    int vi = la.base + k;
                    if (vi < 0 || static_cast<size_t>(vi) >= nVerts) break;
                    glm::vec3 p = meshData.currentPositions[vi] - cArr[s];
                    glm::vec3 pRot = cArr[s] + glm::vec3(p.x, p.y * ca - p.z * sa, p.y * sa + p.z * ca);
                    if (useRigidLash) {
                        meshData.currentPositions[vi] = pRot + rootShift;
                        continue;
                    }
                    glm::vec3 rel = pRot - cArr[s];
                    float dist = glm::length(rel);
                    if (dist > 1e-6f) {
                        glm::vec3 d = rel / dist;
                        float bulge = cornealBulge(rel, cornealBulgeM_, gazeDir);
                        float minR = std::max(
                            rArr[s] + bulge + (0.00080f + 0.00050f * posBS * w) * rampB,
                            rAnchor + la.restDr + std::max(0.0f, 0.00025f - la.restDr) * rampB + 0.00022f * posBS * (1.0f - static_cast<float>(k) / 6.0f));
                        if (dist < minR) {
                            float rTarget = dist + (minR - dist) * rampB;
                            float rYz = std::hypot(rel.y, rel.z);
                            if (rYz > 1e-6f && rTarget > std::abs(rel.x) + 1e-4f) {
                                float yzScale = std::sqrt(std::max(0.0f, rTarget * rTarget - rel.x * rel.x)) / rYz;
                                pRot = cArr[s] + glm::vec3(rel.x, rel.y * yzScale, rel.z * yzScale);
                            } else {
                                pRot = cArr[s] + d * rTarget;
                            }
                        }
                    }
                    meshData.currentPositions[vi] = pRot;
                }
            }
        } else if (blinkArcDeg_ > 1e-3f) {
            constexpr float kPi = 3.14159265359f;
            float maxRad = glm::radians(blinkArcDeg_);
            float coneRad = 29.0f * (kPi / 180.0f);
            #pragma omp parallel for schedule(static)
            for (size_t i = 0; i < nVerts; ++i) {
                float w = activeUpperLidWeights[i];
                if (w <= 1e-5f) continue;
                bool isLash = (static_cast<int>(i) >= lashLeftRange_[0] && static_cast<int>(i) < lashLeftRange_[1]) ||
                              (static_cast<int>(i) >= lashRightRange_[0] && static_cast<int>(i) < lashRightRange_[1]);
                if (i >= 5023 && !isLash) continue;
                int s = (meshData.currentPositions[i].x >= 0.0f) ? 0 : 1;
                const float bS = blinkSide[s];
                const glm::vec3& eyeC = (s == 0) ? leftEyeC : rightEyeC;
                float eyeR = (s == 0) ? leftEyeRadiusM_ : rightEyeRadiusM_;
                glm::vec3 pRot = rotateAroundAxisPoint(
                    meshData.currentPositions[i], eyeC, glm::vec3(1.0f, 0.0f, 0.0f), maxRad * w * bS);
                glm::vec3 rel = pRot - eyeC;
                float dist = glm::length(rel);
                if (dist > 1e-6f) {
                    glm::vec3 d = rel / dist;
                    float theta = std::acos(std::clamp(d.z, -1.0f, 1.0f));
                    float ct = std::clamp(1.0f - theta / coneRad, 0.0f, 1.0f);
                    float bulge = cornealBulgeM_ * (ct * ct * (3.0f - 2.0f * ct));
                    float clr = isLash ? (0.00025f + 0.00060f * bS * w)
                                       : (0.00036f + 0.00046f * bS * w);
                    float minR = eyeR + bulge + clr;
                    if (dist < minR) {
                        pRot = eyeC + d * minR;
                    }
                }
                meshData.currentPositions[i] = pRot;
            }
        } else {
            #pragma omp parallel for schedule(static)
            for (size_t i = 0; i < nVerts; ++i) {
                float w = activeUpperLidWeights[i];
                if (w <= 1e-5f) continue;
                int s = (meshData.currentPositions[i].x >= 0.0f) ? 0 : 1;
                const float bS = blinkSide[s];
                meshData.currentPositions[i].y += blinkDropYM_ * w * bS;
                meshData.currentPositions[i].z += blinkForwardZM_ * w * bS;
            }
        }
    }

    // 5) Independent 3D Eye_L / Eye_R gaze rotation around orbital centers
    if (hasEyeRig_ && (std::abs(expr.eyeYawDeg) > 1e-4f || std::abs(expr.eyePitchDeg) > 1e-4f)) {
        float yawRad = glm::radians(std::clamp(expr.eyeYawDeg, -28.0f, 28.0f));
        float pitchRad = -glm::radians(std::clamp(expr.eyePitchDeg, -20.0f, 20.0f));
        auto rotateEyeRange = [&](int vStart, int vEnd, const glm::vec3& center) {
            int s = std::max(0, vStart);
            int e = std::min(static_cast<int>(nVerts), vEnd);
            for (int vi = s; vi < e; ++vi) {
                glm::vec3 p = meshData.currentPositions[static_cast<size_t>(vi)];
                if (std::abs(pitchRad) > 1e-5f) {
                    p = rotateAroundAxisPoint(p, center, glm::vec3(1.0f, 0.0f, 0.0f), pitchRad);
                }
                if (std::abs(yawRad) > 1e-5f) {
                    p = rotateAroundAxisPoint(p, center, glm::vec3(0.0f, 1.0f, 0.0f), yawRad);
                }
                meshData.currentPositions[static_cast<size_t>(vi)] = p;
            }
        };
        rotateEyeRange(eyeLeftRange_[0], eyeLeftRange_[1], leftEyeC);
        rotateEyeRange(eyeRightRange_[0], eyeRightRange_[1], rightEyeC);
    }

    lastMaxNonNasalDriftMm_ = maxNonNasalDriftM * 1000.0f;
    perfLap.lap(kPsLids);
    meshData.recomputeNormalsAndSyncGPUVertices();
    perfLap.lap(kPsNormals);
}

} // namespace fb

