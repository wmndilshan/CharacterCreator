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

static void writeRig(const fs::path& path, bool oversized = false, bool asymmetric = false, const char* closure = nullptr) {
    std::ofstream out(path);
    const float amount = oversized ? 0.101f : 0.004f;
    out << R"({"eye_rig": {},"photo_flame_expression": {
        "schema":"cc_photo_flame_expression_v1","space":"studio_head_metres",)";
    if (closure) out << "\"lip_closure\":" << closure << ",";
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

    // Closure is additive once, late in PhotoMatch, and released on jaw open.
    writeRig(rigPath, false, false, "[[1,0,0.001,0]]");
    fb::AnatomyController lips;
    CHECK(lips.loadRigData(rigPath.string(), mesh, error));
    lips.applyPreset(fb::ExpressionPreset::PhotoMatchFLAME, expr);
    for (float weight : {0.5f, 0.8f, 0.9f, 1.0f}) {
        expr.photoFlameWeight = weight;
        lips.evaluate(mesh, nose, expr);
        const float rise = weight <= 0.8f ? 0.0f : (weight < 1.0f ? 0.0005f : 0.001f);
        CHECK(nearVec(mesh.currentPositions[1], {0.01f + 0.004f * weight, 0.02f + rise, 0.03f}));
    }
    expr.jawAngleDeg = 12.0f;
    lips.evaluate(mesh, nose, expr);
    CHECK(nearVec(mesh.currentPositions[1], {0.014f, 0.02f, 0.03f}));
    lips.applyPreset(fb::ExpressionPreset::Neutral, expr);
    lips.evaluate(mesh, nose, expr);
    CHECK(nearVec(mesh.currentPositions[1], mesh.restPositions[1]));
    for (const char* invalid : {"[[1,0,0.001,0],[1,0,0.001,0]]", "[[1,0,0.003,0]]", "[[2,0,0.001,0]]"}) {
        writeRig(rigPath, false, false, invalid);
        CHECK(lips.loadRigData(rigPath.string(), mesh, error));
        lips.applyPreset(fb::ExpressionPreset::PhotoMatchFLAME, expr);
        lips.evaluate(mesh, nose, expr);
        CHECK(nearVec(mesh.currentPositions[1], {0.014f, 0.02f, 0.03f}));
    }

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
