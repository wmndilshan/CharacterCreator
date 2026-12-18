#include "AnatomyController.hpp"

#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>

namespace fs = std::filesystem;

static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::cerr << "FAIL line " << __LINE__ << ": " #c "\n"; ++failures; } } while (0)

static bool nearVec(const glm::vec3& a, const glm::vec3& b, float eps = 1e-6f) {
    return glm::length(a - b) < eps;
}

static void writeRig(const fs::path& path, bool oversized = false, bool asymmetric = false) {
    std::ofstream out(path);
    const float amount = oversized ? 0.101f : 0.004f;
    out << R"({"eye_rig": {},"photo_flame_expression": {
        "schema":"cc_photo_flame_expression_v1","space":"studio_head_metres",)";
    if (asymmetric) out << R"("blink":0.3,"blink_left":0.2,"blink_right":0.4,)";
    else out << R"("blink":0.25,)";
    out << R"("gaze_yaw_deg":4.0,"gaze_pitch_deg":-3.0,
        "vertex_delta":[[0.001,0.002,0.003],[)" << amount << R"(,0.0,0.0]]}})";
}

int main() {
    const fs::path root = fs::temp_directory_path() / "cc_photo_expression_test";
    fs::create_directories(root);
    const fs::path rigPath = root / "rig.json";
    writeRig(rigPath);

    fb::FaceMeshData mesh;
    mesh.restPositions = {{0.0f, 0.0f, 0.0f}, {0.01f, 0.02f, 0.03f}};
    mesh.currentPositions = mesh.restPositions;
    mesh.vertexSubunitIds = {0.0f, 0.0f};
    mesh.headVertexCount = 2;

    fb::AnatomyController controller;
    std::string error;
    CHECK(controller.loadRigData(rigPath.string(), mesh, error));
    CHECK(controller.hasPhotoFlameExpression());

    fb::NoseParams nose;
    fb::ExpressionParams expr;
    controller.applyPreset(fb::ExpressionPreset::Neutral, expr);
    controller.evaluate(mesh, nose, expr);
    CHECK(expr.photoFlameWeight == 0.0f);
    CHECK(nearVec(mesh.currentPositions[0], mesh.restPositions[0]));
    CHECK(nearVec(mesh.currentPositions[1], mesh.restPositions[1]));

    controller.applyPreset(fb::ExpressionPreset::PhotoMatchFLAME, expr);
    CHECK(expr.photoFlameWeight == 1.0f);
    CHECK(std::abs(expr.eyelidBlink - 0.25f) < 1e-6f);
    CHECK(std::abs(expr.eyeYawDeg - 4.0f) < 1e-6f);
    CHECK(std::abs(expr.eyePitchDeg + 3.0f) < 1e-6f);
    controller.evaluate(mesh, nose, expr);
    CHECK(nearVec(mesh.currentPositions[0], {0.001f, 0.002f, 0.003f}));
    CHECK(nearVec(mesh.currentPositions[1], {0.014f, 0.02f, 0.03f}));

    expr.photoFlameWeight = 0.5f;
    controller.evaluate(mesh, nose, expr);
    CHECK(nearVec(mesh.currentPositions[1], {0.012f, 0.02f, 0.03f}));

    writeRig(rigPath, false, true);
    fb::AnatomyController asymmetric;
    CHECK(asymmetric.loadRigData(rigPath.string(), mesh, error));
    asymmetric.applyPreset(fb::ExpressionPreset::PhotoMatchFLAME, expr);
    CHECK(std::abs(expr.eyelidBlink) < 1e-6f);
    CHECK(std::abs(expr.eyelidBlinkL - 0.2f) < 1e-6f);
    CHECK(std::abs(expr.eyelidBlinkR - 0.4f) < 1e-6f);
    expr.eyelidBlink = 0.75f;
    asymmetric.applyPreset(fb::ExpressionPreset::Neutral, expr);
    CHECK(std::abs(expr.eyelidBlink) < 1e-6f);
    CHECK(std::abs(expr.eyelidBlinkL) < 1e-6f);
    CHECK(std::abs(expr.eyelidBlinkR) < 1e-6f);
    CHECK(std::abs(expr.eyeYawDeg) < 1e-6f);
    CHECK(std::abs(expr.eyePitchDeg) < 1e-6f);
    asymmetric.evaluate(mesh, nose, expr);
    CHECK(nearVec(mesh.currentPositions[0], mesh.restPositions[0]));
    CHECK(nearVec(mesh.currentPositions[1], mesh.restPositions[1]));

    controller.applyPreset(fb::ExpressionPreset::ClosedSmile, expr);
    controller.evaluate(mesh, nose, expr);
    CHECK(nearVec(mesh.currentPositions[0], mesh.restPositions[0]));
    CHECK(nearVec(mesh.currentPositions[1], mesh.restPositions[1]));

    writeRig(rigPath, true);
    fb::AnatomyController invalid;
    CHECK(invalid.loadRigData(rigPath.string(), mesh, error));
    CHECK(!invalid.hasPhotoFlameExpression());
    invalid.applyPreset(fb::ExpressionPreset::PhotoMatchFLAME, expr);
    invalid.evaluate(mesh, nose, expr);
    CHECK(expr.photoFlameWeight == 0.0f);

    fs::remove_all(root);
    if (failures == 0) std::cout << "photo_expression_test: OK\n";
    return failures == 0 ? 0 : 1;
}
