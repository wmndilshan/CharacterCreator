#include "FBBrowRenderer.hpp"
#include "fbhair/Melanin.hpp"

#include <glm/gtc/type_ptr.hpp>
#include <algorithm>
#include <cmath>
#include <limits>

namespace fb {

namespace {

static constexpr uint32_t kRestartIdx = 0xFFFFFFFFu;
static constexpr int kPtsPerHair = 6;

float hashU32(uint32_t x) {
    x ^= x >> 16; x *= 0x7feb352du;
    x ^= x >> 15; x *= 0x846ca68bu;
    x ^= x >> 16;
    return float(x & 0xffffffu) / float(0x1000000u);
}

float browSpineDy(float u, const FBBrowParams& p) {
    // True anatomical supraorbital arch seated cleanly on brow ridge
    float peakU = std::clamp(p.archPeakPos, 0.40f, 0.85f);
    float archLift = 0.0046f * p.archHeight;
    float t = (u <= peakU) ? (u / peakU) : (1.0f - (u - peakU) / std::max(1.0f - peakU, 0.05f));
    float archCurve = std::sin(std::clamp(t, 0.0f, 1.0f) * 1.5707963f);
    float baseSlope = glm::mix(0.0182f, 0.0156f, u);
    return baseSlope + archLift * archCurve + p.verticalOffsetMm * 0.001f;
}

float browHalfThickM(float u, const FBBrowParams& p) {
    // Full organic body gently feathering out into natural lateral tail (no sharp dark eyeliner tail)
    float wMedial = glm::smoothstep(0.0f, 0.18f, u);
    float wTail = 1.0f - 0.58f * std::pow(std::clamp((u - 0.42f) / 0.58f, 0.0f, 1.0f), 1.30f);
    return 0.0044f * p.thickness * (0.50f + 0.50f * wMedial) * wTail;
}

} // namespace

void FBBrowRenderer::applyPreset(int presetIdx, FBBrowParams& p) {
    p.preset = presetIdx;
    switch (presetIdx) {
        case 1: // Defined High Arch
            p.archHeight = 1.42f; p.archPeakPos = 0.66f; p.thickness = 0.88f; p.innerSlant = 0.78f;
            p.tailLength = 1.06f; p.clumping = 0.48f; p.messiness = 0.14f; p.widthScale = 0.95f;
            break;
        case 2: // Straight
            p.archHeight = 0.42f; p.archPeakPos = 0.60f; p.thickness = 1.05f; p.innerSlant = 0.62f;
            p.tailLength = 0.96f; p.clumping = 0.36f; p.messiness = 0.20f; p.widthScale = 1.0f;
            break;
        case 3: // Full Bushy
            p.archHeight = 1.05f; p.archPeakPos = 0.62f; p.thickness = 1.40f; p.innerSlant = 0.85f;
            p.tailLength = 1.05f; p.clumping = 0.20f; p.messiness = 0.38f; p.widthScale = 1.12f;
            break;
        case 4: // Fine Tapered
            p.archHeight = 1.18f; p.archPeakPos = 0.66f; p.thickness = 0.70f; p.innerSlant = 0.70f;
            p.tailLength = 1.10f; p.clumping = 0.50f; p.messiness = 0.12f; p.widthScale = 0.80f;
            break;
        default: // 0: Natural Arch
            p.archHeight = 1.0f; p.archPeakPos = 0.64f; p.thickness = 1.0f; p.innerSlant = 0.72f;
            p.tailLength = 1.0f; p.clumping = 0.35f; p.messiness = 0.22f; p.widthScale = 1.0f;
            break;
    }
}

bool FBBrowRenderer::init(const std::string& shaderDir, std::string& err) {
    if (!sh_.loadFromFiles(shaderDir + "/fb_brow.vert", shaderDir + "/fb_brow.frag", err)) {
        return false;
    }
    if (!vao_) glGenVertexArrays(1, &vao_);
    if (!vbo_) glGenBuffers(1, &vbo_);
    if (!ebo_) glGenBuffers(1, &ebo_);
    glBindVertexArray(vao_);
    glBindBuffer(GL_ARRAY_BUFFER, vbo_);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ebo_);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), (void*)offsetof(Vertex, pos));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), (void*)offsetof(Vertex, tan));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, sizeof(Vertex), (void*)offsetof(Vertex, data));
    glBindVertexArray(0);
    loaded_ = true;
    return true;
}

void FBBrowRenderer::destroy() {
    if (ebo_) { glDeleteBuffers(1, &ebo_); ebo_ = 0; }
    if (vbo_) { glDeleteBuffers(1, &vbo_); vbo_ = 0; }
    if (vao_) { glDeleteVertexArrays(1, &vao_); vao_ = 0; }
    sh_.destroy();
    loaded_ = false;
    indexCount_ = 0;
}

void FBBrowRenderer::rebuildAndUpload(const FaceMeshData& meshData, const glm::vec3& leftEyeC,
                                      const glm::vec3& rightEyeC, const FBBrowParams& params) {
    if (!loaded_) return;
    browTris_.clear();
    follicles_.clear();

    const size_t nV = meshData.restPositions.size();
    if (nV == 0 || meshData.sourceFaces.empty()) return;

    // Collect supraorbital candidate triangles on Material_Skin in anterior upper mid-face
    const float yMid = 0.5f * (leftEyeC.y + rightEyeC.y);
    const float zMid = 0.5f * (leftEyeC.z + rightEyeC.z);
    for (const auto& sf : meshData.sourceFaces) {
        if (sf.materialName.find("Skin") == std::string::npos && sf.materialName != "default") continue;
        int32_t i0 = sf.corners[0].vIdx, i1 = sf.corners[1].vIdx, i2 = sf.corners[2].vIdx;
        if (i0 < 0 || i1 < 0 || i2 < 0 ||
            size_t(i0) >= nV || size_t(i1) >= nV || size_t(i2) >= nV) continue;
        glm::vec3 c = (meshData.restPositions[i0] + meshData.restPositions[i1] + meshData.restPositions[i2]) * (1.0f / 3.0f);
        if (c.z > zMid + 0.002f && c.y > yMid - 0.002f && c.y < yMid + 0.054f && std::abs(c.x) < 0.070f) {
            browTris_.push_back({uint32_t(i0), uint32_t(i1), uint32_t(i2)});
        }
    }
    if (browTris_.empty()) return;

    const int targetPerSide = std::clamp(int(std::lround(780.0f * std::clamp(params.density, 0.25f, 2.0f))), 120, 1700);
    follicles_.reserve(size_t(targetPerSide) * 2);

    uint32_t rng = 1337042u;
    auto rnd = [&]() { rng = rng * 1664525u + 1013904223u; return hashU32(rng); };

    for (int k = 0; k < targetPerSide; ++k) {
        for (int side = 0; side < 2; ++side) {
            const float sideSign = (side == 0) ? 1.0f : -1.0f; // +X subject left, -X subject right
            const glm::vec3& ec = (side == 0) ? leftEyeC : rightEyeC;
            const float xMedial = 0.0115f;
            const float xLateralMax = xMedial + 0.0385f * std::clamp(params.tailLength, 0.55f, 1.35f);

            // Golden-ratio low-discrepancy interleaving so any half-LOD prefix covers both brows uniformly
            float u = std::fmod(float(k) * 0.61803398875f + rnd() * (1.0f / float(targetPerSide)), 1.0f);
            float v = (rnd() * 2.0f - 1.0f);
            float envV = std::exp(-0.5f * (v * v) / 0.56f);
            if (rnd() > envV * 0.92f + 0.16f) v *= 0.55f;

            float x = sideSign * glm::mix(xMedial, xLateralMax, u);
            float y = ec.y + browSpineDy(u, params) + v * browHalfThickM(u, params);

            // Exact -Z ray / coronal (x, y) barycentric containment on front-facing triangles
            // Avoids Voronoi closest-point clamping onto convex mesh vertices!
            bool foundHit = false;
            float bestZ = -1e9f;
            uint32_t bestTri = 0;
            glm::vec3 bestBary(0.3333f);
            for (uint32_t ti = 0; ti < uint32_t(browTris_.size()); ++ti) {
                const auto& bt = browTris_[ti];
                const glm::vec3& a = meshData.restPositions[bt.v0];
                const glm::vec3& b = meshData.restPositions[bt.v1];
                const glm::vec3& c = meshData.restPositions[bt.v2];
                float det = (b.x - a.x) * (c.y - a.y) - (c.x - a.x) * (b.y - a.y);
                if (det <= 1e-9f) continue;
                float invDet = 1.0f / det;
                float b1 = ((x - a.x) * (c.y - a.y) - (c.x - a.x) * (y - a.y)) * invDet;
                float b2 = ((b.x - a.x) * (y - a.y) - (x - a.x) * (b.y - a.y)) * invDet;
                float b0 = 1.0f - b1 - b2;
                if (b0 >= -1e-4f && b1 >= -1e-4f && b2 >= -1e-4f) {
                    float zHit = b0 * a.z + b1 * b.z + b2 * c.z;
                    if (zHit > bestZ) {
                        bestZ = zHit;
                        bestTri = ti;
                        bestBary = glm::clamp(glm::vec3(b0, b1, b2), glm::vec3(0.0f), glm::vec3(1.0f));
                        float s = bestBary.x + bestBary.y + bestBary.z;
                        if (s > 1e-6f) bestBary /= s;
                        foundHit = true;
                    }
                }
            }

            if (foundHit && bestZ > ec.z + 0.005f) {
                Follicle fl{};
                fl.triIdx = bestTri;
                fl.bary = bestBary;
                fl.sideSign = sideSign;
                fl.archU = u;
                fl.archV = v;
                fl.seed = rnd();
                fl.r0 = rnd();
                fl.r1 = rnd();
                fl.r2 = rnd();
                follicles_.push_back(fl);
            }
        }
    }

    lastMeshVertCount_ = uint32_t(nV);
    lastDensityBuilt_ = params.density;
    lastThicknessBuilt_ = params.thickness;
    lastArchBuilt_ = params.archHeight;
    lastPeakBuilt_ = params.archPeakPos;
    lastTailBuilt_ = params.tailLength;
    lastVertOffBuilt_ = params.verticalOffsetMm;

    updateDeformed(meshData, params);
}

void FBBrowRenderer::updateDeformed(const FaceMeshData& meshData, const FBBrowParams& params) {
    if (!loaded_) return;
    if (follicles_.empty() ||
        lastMeshVertCount_ != uint32_t(meshData.restPositions.size()) ||
        std::abs(lastDensityBuilt_ - params.density) > 1e-3f ||
        std::abs(lastThicknessBuilt_ - params.thickness) > 1e-3f ||
        std::abs(lastArchBuilt_ - params.archHeight) > 1e-3f ||
        std::abs(lastPeakBuilt_ - params.archPeakPos) > 1e-3f ||
        std::abs(lastTailBuilt_ - params.tailLength) > 1e-3f ||
        std::abs(lastVertOffBuilt_ - params.verticalOffsetMm) > 1e-3f) {
        return; // caller invokes rebuildAndUpload when shape/density changes
    }

    const auto& pos = meshData.currentPositions.empty() ? meshData.restPositions : meshData.currentPositions;
    const auto& nrm = meshData.currentNormals;
    const bool hasNrm = (nrm.size() == pos.size());

    const size_t nH = follicles_.size();
    cpuVerts_.resize(nH * kPtsPerHair * 2);
    cpuIndices_.clear();
    cpuIndices_.reserve(nH * (kPtsPerHair * 2 + 1));

    const float lenBaseM = params.hairLengthMm * 0.001f;
    const float wRootM = 0.000105f * params.widthScale;

    for (size_t hi = 0; hi < nH; ++hi) {
        const auto& fl = follicles_[hi];
        const auto& bt = browTris_[fl.triIdx];

        const glm::vec3 root = pos[bt.v0] * fl.bary.x + pos[bt.v1] * fl.bary.y + pos[bt.v2] * fl.bary.z;
        glm::vec3 N = hasNrm
            ? glm::normalize(nrm[bt.v0] * fl.bary.x + nrm[bt.v1] * fl.bary.y + nrm[bt.v2] * fl.bary.z)
            : glm::normalize(glm::cross(pos[bt.v1] - pos[bt.v0], pos[bt.v2] - pos[bt.v0]));
        if (N.z < 0.0f) N = -N;

        // Lateral tangent axis along brow surface toward lateral tail (sideSign * +X)
        glm::vec3 latRaw(fl.sideSign, 0.0f, 0.0f);
        // Arch tangent slope dY/dU scaled dynamically by archHeight
        float peakU = std::clamp(params.archPeakPos, 0.40f, 0.85f);
        float slope = (fl.archU < peakU) ? (0.14f * params.archHeight) : (-0.28f * params.archHeight);
        latRaw.y = slope - 0.08f * fl.archU;
        glm::vec3 T_lat = glm::normalize(latRaw - N * glm::dot(latRaw, N));
        glm::vec3 T_up = glm::normalize(glm::cross(N, T_lat) * fl.sideSign); // points +Y upward on brow surface
        if (T_up.y < 0.0f) T_up = -T_up;

        // Herringbone growth direction:
        //  - Medial head (u < 0.22): fans strongly upward (innerSlant)
        //  - Upper border (v > 0.1): angles down into central ridge (-T_up * (0.28..0.55) + T_lat)
        //  - Lower border (v < -0.1): angles up into central ridge (+T_up * (0.35..0.65) + T_lat)
        //  - Lateral tail (u > 0.72): sweeps along -slope T_lat
        float wMedial = 1.0f - glm::smoothstep(0.02f, 0.28f, fl.archU);
        float upMedial = glm::mix(0.28f, 1.05f, params.innerSlant) * wMedial;
        float herrV = -fl.archV * (0.44f + 0.38f * params.clumping) * (1.0f - 0.70f * wMedial)
                    * (1.0f - 0.52f * glm::smoothstep(0.62f, 1.0f, fl.archU));
        float jitAng = (fl.r0 - 0.5f) * 0.42f * (0.65f + 0.75f * params.messiness);
        glm::vec3 growDir = glm::normalize(T_lat * (0.70f + 0.30f * (1.0f - wMedial))
                                           + T_up * (upMedial + herrV + jitAng));

        // Hair length & softness taper naturally into medial head and lateral tail so skin shows through
        float tailSoft = 1.0f - 0.28f * glm::smoothstep(0.68f, 1.0f, fl.archU);
        float lenEnv = (0.58f + 0.38f * std::sin(fl.archU * 2.5f + 0.22f)) * (0.78f + 0.42f * fl.r1) * tailSoft;
        float lenM = lenBaseM * lenEnv;
        // Positive normal clearance along the full strand so mid-segments never dip below faceted triangles
        float liftAmp = (0.00048f + 0.00028f * fl.r2 * (0.5f + 0.6f * params.messiness));

        uint32_t vBase = uint32_t(hi) * (kPtsPerHair * 2);
        glm::vec3 pts[kPtsPerHair];
        for (int k = 0; k < kPtsPerHair; ++k) {
            float s = float(k) / float(kPtsPerHair - 1);
            glm::vec3 curDir = glm::normalize(growDir + T_up * (-0.18f * s * (1.0f - wMedial)));
            float outN = 0.00052f + liftAmp * 4.0f * s * (1.0f - s);
            glm::vec3 p = root + curDir * (lenM * s) + N * outN;
            pts[k] = p;
        }
        for (int k = 0; k < kPtsPerHair; ++k) {
            float u = float(k) / float(kPtsPerHair - 1);
            glm::vec3 tan = (k + 1 < kPtsPerHair) ? (pts[k + 1] - pts[k]) : (pts[k] - pts[k - 1]);
            float tl = glm::length(tan);
            tan = tl > 1e-7f ? (tan / tl) : growDir;

            float tipTaper = 1.0f - params.taper * std::pow(u, 1.35f);
            float wCur = std::max(0.000018f, wRootM * tipTaper * (0.85f + 0.30f * fl.seed));
            for (int sideV = 0; sideV < 2; ++sideV) {
                Vertex vx{};
                vx.pos = pts[k];
                vx.tan = tan;
                vx.data = glm::vec4(sideV == 0 ? -1.0f : 1.0f, u, fl.seed, wCur);
                cpuVerts_[vBase + k * 2 + sideV] = vx;
                cpuIndices_.push_back(vBase + k * 2 + sideV);
            }
        }
        cpuIndices_.push_back(kRestartIdx);
    }

    indexCount_ = GLsizei(cpuIndices_.size());
    glBindBuffer(GL_ARRAY_BUFFER, vbo_);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(cpuVerts_.size() * sizeof(Vertex)), cpuVerts_.data(), GL_DYNAMIC_DRAW);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ebo_);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, GLsizeiptr(cpuIndices_.size() * sizeof(uint32_t)), cpuIndices_.data(), GL_DYNAMIC_DRAW);
}

void FBBrowRenderer::draw(const glm::mat4& model, const glm::mat4& view, const glm::mat4& proj,
                          const glm::vec3& camPos, const glm::vec2& viewport,
                          const FBBrowLights& lights, const FBBrowParams& params, bool fastLod) {
    if (!loaded_ || !params.enabled || indexCount_ <= 0) return;

    sh_.use();
    glm::mat4 vp = proj * view;
    glm::mat3 normMat = glm::transpose(glm::inverse(glm::mat3(model)));
    float focalY = 0.5f * viewport.y * proj[1][1];

    sh_.setMat4("uModel", model);
    sh_.setMat4("uVP", vp);
    sh_.setMat3("uNormMat", normMat);
    sh_.setVec3("uCamPos", camPos);
    sh_.setVec2("uViewport", viewport);
    sh_.setFloat("uFocalY", focalY);
    sh_.setFloat("uWidthMul", fastLod ? 1.48f : 1.0f);

    sh_.setVec3("uKeyDir", glm::normalize(lights.keyDir));
    sh_.setVec3("uKeyColor", lights.keyColor);
    sh_.setVec3("uFillDir", glm::normalize(lights.fillDir));
    sh_.setVec3("uFillColor", lights.fillColor);
    sh_.setVec3("uRimDir", glm::normalize(lights.rimDir));
    sh_.setVec3("uRimColor", lights.rimColor);
    sh_.setFloat("uAmbient", lights.ambient);
    sh_.setInt("uToneMapLegacy", lights.toneMapLegacy);

    // Melanin absorption per unit diameter + optional manual tint blend
    glm::vec3 sigma = fbh::melaninSigma(params.eumelanin, params.pheomelanin);
    sh_.setVec3("uSigma", sigma);
    sh_.setVec3("uTintColor", params.tintColor);
    sh_.setFloat("uTintMix", params.tintMix);

    glEnable(GL_BLEND);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
    glDisable(GL_CULL_FACE);
    glDepthMask(GL_FALSE);
    glEnable(GL_PRIMITIVE_RESTART);
    glPrimitiveRestartIndex(kRestartIdx);

    const GLsizei drawCount = fastLod
        ? std::min(indexCount_, GLsizei((follicles_.size() * 5) / 12) * (kPtsPerHair * 2 + 1))
        : indexCount_;
    glBindVertexArray(vao_);
    glDrawElements(GL_TRIANGLE_STRIP, drawCount, GL_UNSIGNED_INT, nullptr);
    glBindVertexArray(0);

    glDisable(GL_PRIMITIVE_RESTART);
    glDepthMask(GL_TRUE);
}

} // namespace fb
