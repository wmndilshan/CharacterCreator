#include "FeatureFields.hpp"
#include "Mesh.hpp"
#include "StudioParams.hpp"
#include "StudioPresets.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>

static int gFails = 0;

static void check(bool ok, const char* name, const std::string& detail = "") {
    if (ok) {
        std::printf("[PASS] %s\n", name);
    } else {
        std::printf("[FAIL] %s%s%s\n", name, detail.empty() ? "" : ": ", detail.c_str());
        ++gFails;
    }
}

static fb::FaceMeshData makeQuadPatch() {
    fb::FaceMeshData m;
    m.restPositions = {
        {0.0f, 0.0f, 0.0f},
        {0.02f, 0.0f, 0.0f},
        {0.02f, 0.02f, 0.0f},
        {0.0f, 0.02f, 0.0f},
    };
    m.currentPositions = m.restPositions;
    fb::SourceFace f0{};
    f0.corners[0].vIdx = 0; f0.corners[1].vIdx = 1; f0.corners[2].vIdx = 2;
    fb::SourceFace f1{};
    f1.corners[0].vIdx = 0; f1.corners[1].vIdx = 2; f1.corners[2].vIdx = 3;
    m.sourceFaces = {f0, f1};
    m.gpuVertices.resize(4);
    m.gpuToSourceVertex = {0, 1, 2, 3};
    return m;
}

static bool nearF(float a, float b, float eps = 1e-4f) {
    return std::isfinite(a) && std::fabs(a - b) <= eps;
}

int main() {
    // 1. Rest pose -> exact 1.0
    {
        auto m = makeQuadPatch();
        m.recomputeNormalsAndSyncGPUVertices();
        bool ok = (m.vertexStrain.size() == 4);
        for (size_t i = 0; i < 4; ++i) {
            ok = ok && nearF(m.vertexStrain[i], 1.0f) && nearF(m.gpuVertices[i].strain, 1.0f);
        }
        check(ok, "rest pose strain == 1.0");
    }

    // 2. Rigid 3D rotation + translation -> exact 1.0 invariance
    {
        auto m = makeQuadPatch();
        glm::mat4 T = glm::translate(glm::mat4(1.0f), glm::vec3(0.35f, -0.12f, 0.8f));
        T = glm::rotate(T, 0.73f, glm::normalize(glm::vec3(1.0f, 2.0f, -0.5f)));
        for (size_t i = 0; i < m.restPositions.size(); ++i) {
            m.currentPositions[i] = glm::vec3(T * glm::vec4(m.restPositions[i], 1.0f));
        }
        m.recomputeNormalsAndSyncGPUVertices();
        bool ok = true;
        for (size_t i = 0; i < 4; ++i) {
            ok = ok && nearF(m.vertexStrain[i], 1.0f, 1e-4f) && nearF(m.gpuVertices[i].strain, 1.0f, 1e-4f);
        }
        check(ok, "rigid transform preserves strain == 1.0");
    }

    // 3. Uniform 0.8x compression -> strain ~ 0.8
    {
        auto m = makeQuadPatch();
        for (size_t i = 0; i < m.restPositions.size(); ++i) m.currentPositions[i] = m.restPositions[i] * 0.8f;
        m.recomputeNormalsAndSyncGPUVertices();
        bool ok = true;
        for (size_t i = 0; i < 4; ++i) ok = ok && nearF(m.vertexStrain[i], 0.8f, 1e-3f);
        check(ok, "0.8x compression -> strain 0.80");
    }

    // 4. Extreme collapse -> clamped at 0.65
    {
        auto m = makeQuadPatch();
        for (size_t i = 0; i < m.restPositions.size(); ++i) m.currentPositions[i] = m.restPositions[i] * 0.1f;
        m.recomputeNormalsAndSyncGPUVertices();
        bool ok = true;
        for (size_t i = 0; i < 4; ++i) ok = ok && nearF(m.vertexStrain[i], 0.65f, 1e-4f);
        check(ok, "extreme compression clamped at 0.65");
    }

    // 5. Uniform 1.25x stretch -> strain ~ 1.25
    {
        auto m = makeQuadPatch();
        for (size_t i = 0; i < m.restPositions.size(); ++i) m.currentPositions[i] = m.restPositions[i] * 1.25f;
        m.recomputeNormalsAndSyncGPUVertices();
        bool ok = true;
        for (size_t i = 0; i < 4; ++i) ok = ok && nearF(m.vertexStrain[i], 1.25f, 1e-3f);
        check(ok, "1.25x stretch -> strain 1.25");
    }

    // 6. Extreme stretch -> clamped at 1.45
    {
        auto m = makeQuadPatch();
        for (size_t i = 0; i < m.restPositions.size(); ++i) m.currentPositions[i] = m.restPositions[i] * 3.0f;
        m.recomputeNormalsAndSyncGPUVertices();
        bool ok = true;
        for (size_t i = 0; i < 4; ++i) ok = ok && nearF(m.vertexStrain[i], 1.45f, 1e-4f);
        check(ok, "extreme stretch clamped at 1.45");
    }

    // 7. Zero-area degenerate triangle -> safe finite 1.0 (no NaN/Inf)
    {
        fb::FaceMeshData m;
        m.restPositions = {{0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f}};
        m.currentPositions = {{0.0f, 0.0f, 0.0f}, {0.01f, 0.0f, 0.0f}, {0.0f, 0.01f, 0.0f}};
        fb::SourceFace f{};
        f.corners[0].vIdx = 0; f.corners[1].vIdx = 1; f.corners[2].vIdx = 2;
        m.sourceFaces = {f};
        m.gpuVertices.resize(3);
        m.gpuToSourceVertex = {0, 1, 2};
        m.recomputeNormalsAndSyncGPUVertices();
        bool ok = true;
        for (size_t i = 0; i < 3; ++i) ok = ok && nearF(m.vertexStrain[i], 1.0f) && nearF(m.gpuVertices[i].strain, 1.0f);
        check(ok, "degenerate zero-area rest triangle stays finite 1.0");
    }

    // 8. All 5 realistic skin finish presets stay strictly within skinFields() bounds
    {
        const auto& fields = fb::skinFields();
        bool ok = (fb::kRealisticSkinFinishes.size() == 5);
        std::string err;
        for (const auto& p : fb::kRealisticSkinFinishes) {
            fb::SkinGradingParams sg;
            fb::applyRealisticSkinFinish(p, sg);
            for (const auto& f : fields) {
                const float val = sg.*(f.ptr);
                if (!std::isfinite(val) || val < f.lo - 1e-5f || val > f.hi + 1e-5f) {
                    ok = false;
                    err = std::string(p.id) + "." + f.name + "=" + std::to_string(val);
                }
            }
        }
        check(ok, "all 5 realistic skin finish presets inside skinFields bounds", err);
    }

    std::printf("%s (%d failures)\n", gFails == 0 ? "ALL PASSED" : "FAILED", gFails);
    return gFails == 0 ? 0 : 1;
}
