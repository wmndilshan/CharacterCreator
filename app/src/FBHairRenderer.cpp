#include <memory>
#include "FBHairRenderer.hpp"
#include "GpuProfiler.hpp"
#include "cc/rendering/RenderFeatures.hpp"

#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <numeric>
#include <unordered_map>
#ifdef _OPENMP
#include <omp.h>
#endif

namespace fb {

namespace {

static constexpr uint32_t kPrimRestart = 0xFFFFFFFFu;

// A full groom close up can keep a small GPU busy for longer than the driver allows one batch to run (i915 then reports a hang
// and resets the context). Several batches draw the same primitives in the same order. A strip piece ends two indices into the
// next one: that is where the next piece's first triangle starts, so none is lost or drawn twice.
static void drawInPieces(GLenum mode, uint32_t count) {
    constexpr uint32_t kPiece = 120000;   // even, so strips keep their winding and lines their pairs
    for (uint32_t i = 0; i < count; i += kPiece) {
        const uint32_t n = std::min(count - i, kPiece + (mode == GL_TRIANGLE_STRIP ? 2u : 0u));
        glDrawElements(mode, GLsizei(n), GL_UNSIGNED_INT, reinterpret_cast<const void*>(uintptr_t(i) * sizeof(uint32_t)));
        if (count > kPiece) glFlush();
    }
}

struct StrandVertex {          // 40 bytes
    float offG[4];             // rest offset in guide frame (xyz), global guide param (w)
    int8_t tanU[4];            // rest tangent in guide frame (snorm xyz), u (snorm, 0..1)
    uint8_t seed[4];           // seed, width (2.5um units), vellus, [bit7: blunt | bits0..6: vertShade]
    uint16_t sigma[4];         // absorption (half float) xyz, highlight weight w
    uint16_t offRest[4];       // rest offset in head space (half float) xyz, |offset| in w
};
static_assert(sizeof(StrandVertex) == 40, "StrandVertex layout");

struct ShellVertex {           // 36 bytes (P10 X80 section shells)
    float offG[4];             // rest offset in guide frame (xyz), global guide param (w)
    int8_t tan[4];             // section tangent in guide frame (snorm xyz), structural shade / 1.2 (w)
    int8_t nrm[4];             // surface normal in guide frame (snorm xyz), place around the section (w, -1..1)
    int8_t nrmRest[4];         // surface normal in head space (snorm xyz), section seed (w)
    uint16_t offRest[4];       // rest offset in head space (half float) xyz, |offset| in w
};
static_assert(sizeof(ShellVertex) == 36, "ShellVertex layout");

uint16_t toHalf(float f) {
    uint32_t x;
    std::memcpy(&x, &f, 4);
    uint32_t sign = (x >> 16) & 0x8000u;
    int32_t e = int32_t((x >> 23) & 0xff) - 127 + 15;
    uint32_t m = x & 0x7fffffu;
    if (e <= 0) return uint16_t(sign);
    if (e >= 31) return uint16_t(sign | 0x7c00u);
    return uint16_t(sign | (uint32_t(e) << 10) | (m >> 13));
}
int8_t snorm8(float v) { return int8_t(std::lround(std::clamp(v, -1.0f, 1.0f) * 127.0f)); }

void setupStrandVAO(GLuint vao, GLuint vbo, GLuint ebo, const std::vector<StrandVertex>& verts, size_t initialEboIndices) {
    glBindVertexArray(vao);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(verts.size() * sizeof(StrandVertex)), verts.data(), GL_STATIC_DRAW);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ebo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, GLsizeiptr(std::max<size_t>(2048, initialEboIndices) * 4), nullptr, GL_STREAM_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, sizeof(StrandVertex), (void*)offsetof(StrandVertex, offG));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 4, GL_BYTE, GL_TRUE, sizeof(StrandVertex), (void*)offsetof(StrandVertex, tanU));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(StrandVertex), (void*)offsetof(StrandVertex, seed));
    glEnableVertexAttribArray(3);
    glVertexAttribPointer(3, 4, GL_HALF_FLOAT, GL_FALSE, sizeof(StrandVertex), (void*)offsetof(StrandVertex, sigma));
    glEnableVertexAttribArray(4);
    glVertexAttribPointer(4, 4, GL_HALF_FLOAT, GL_FALSE, sizeof(StrandVertex), (void*)offsetof(StrandVertex, offRest));
    glBindVertexArray(0);
}

void separableBoxBlur3D(const std::vector<float>& src, std::vector<float>& tmpA, std::vector<float>& tmpB,
                        std::vector<float>& dst, int N, int R, float outScale) {
    const size_t total = size_t(N) * N * N;
    tmpA.resize(total);
    tmpB.resize(total);
    dst.resize(total);
    for (int z = 0; z < N; ++z) {
        for (int y = 0; y < N; ++y) {
            size_t row = (size_t(z) * N + y) * N;
            for (int x = 0; x < N; ++x) {
                int x0 = std::max(0, x - R), x1 = std::min(N - 1, x + R);
                float s = 0.0f;
                for (int xx = x0; xx <= x1; ++xx) s += src[row + xx];
                tmpA[row + x] = s / float(x1 - x0 + 1);
            }
        }
    }
    for (int z = 0; z < N; ++z) {
        for (int y = 0; y < N; ++y) {
            int y0 = std::max(0, y - R), y1 = std::min(N - 1, y + R);
            float inv = 1.0f / float(y1 - y0 + 1);
            size_t baseZ = size_t(z) * N * N;
            for (int x = 0; x < N; ++x) {
                float s = 0.0f;
                for (int yy = y0; yy <= y1; ++yy) s += tmpA[baseZ + size_t(yy) * N + x];
                tmpB[baseZ + size_t(y) * N + x] = s * inv;
            }
        }
    }
    for (int z = 0; z < N; ++z) {
        int z0 = std::max(0, z - R), z1 = std::min(N - 1, z + R);
        float inv = outScale / float(z1 - z0 + 1);
        for (int y = 0; y < N; ++y) {
            for (int x = 0; x < N; ++x) {
                float s = 0.0f;
                size_t yx = size_t(y) * N + x;
                for (int zz = z0; zz <= z1; ++zz) s += tmpB[size_t(zz) * N * N + yx];
                dst[size_t(z) * N * N + yx] = s * inv;
            }
        }
    }
}

} // namespace

void FBHairRenderer::cacheUniformLocations() {
    auto L = [&](GLuint prog, const char* name) { return glGetUniformLocation(prog, name); };
    auto fillStrand = [&](StrandUniformLocs& dst, GLuint sp) {
        dst.uView = L(sp, "uView"); dst.uProj = L(sp, "uProj"); dst.uVP = L(sp, "uVP");
        dst.uCamPos = L(sp, "uCamPos"); dst.uViewport = L(sp, "uViewport"); dst.uFocalY = L(sp, "uFocalY");
        dst.uKeyDir = L(sp, "uKeyDir"); dst.uKeyColor = L(sp, "uKeyColor");
        dst.uFillDir = L(sp, "uFillDir"); dst.uFillColor = L(sp, "uFillColor");
        dst.uRimDir = L(sp, "uRimDir"); dst.uRimColor = L(sp, "uRimColor");
        dst.uAmbient = L(sp, "uAmbient"); dst.uVolMin = L(sp, "uVolMin"); dst.uVolMax = L(sp, "uVolMax"); dst.uVolInvSpan = L(sp, "uVolInvSpan");
        dst.uShadowStrength = L(sp, "uShadowStrength"); dst.uSpecScale = L(sp, "uSpecScale");
        dst.uTilt = L(sp, "uTilt"); dst.uRough = L(sp, "uRough");
        dst.uHiSigma = L(sp, "uHiSigma"); dst.uTipLighten = L(sp, "uTipLighten"); dst.uLightVol = L(sp, "uLightVol");
        dst.uHeadModel = L(sp, "uHeadModel"); dst.uHeadInvModel = L(sp, "uHeadInvModel"); dst.uHeadQ = L(sp, "uHeadQ");
        dst.uHeadUnionMin = L(sp, "uHeadUnionMin"); dst.uHeadUnionMax = L(sp, "uHeadUnionMax"); dst.uHeadUnionInvExt = L(sp, "uHeadUnionInvExt");
        dst.uHeadCtrW = L(sp, "uHeadCtrW"); dst.uVolOutward = L(sp, "uVolOutward");
        dst.uVolScale = L(sp, "uVolScale"); dst.uVolOff = L(sp, "uVolOff");
        dst.uSdfSpan = L(sp, "uSdfSpan"); dst.uSdfBias = L(sp, "uSdfBias");
        dst.uBodyTopY = L(sp, "uBodyTopY"); dst.uBodyCapCount = L(sp, "uBodyCapCount"); dst.uSpineTop = L(sp, "uSpineTop"); dst.uSpineUp = L(sp, "uSpineUp"); dst.uClampCounts = L(sp, "uClampCounts");
        dst.uBodyCapA = L(sp, "uBodyCapA"); dst.uBodyCapB = L(sp, "uBodyCapB");
        dst.uWidthScale = L(sp, "uWidthScale"); dst.uRawWidthScale = L(sp, "uRawWidthScale"); dst.uMinPx = L(sp, "uMinPx");
        dst.uGuides = L(sp, "uGuides"); dst.uHeadSdfVol = L(sp, "uHeadSdfVol");
        dst.uDebugMode = L(sp, "uDebugMode"); dst.uLines = L(sp, "uLines"); dst.uLineWidthPx = L(sp, "uLineWidthPx");
        dst.uSpecCoh = L(sp, "uSpecCoh");
        dst.uEnvSpec = L(sp, "uEnvSpec");
        dst.uEarVol = L(sp, "uEarVol"); dst.uEarMin = L(sp, "uEarMin"); dst.uEarMax = L(sp, "uEarMax"); dst.uEarInvExt = L(sp, "uEarInvExt");
        dst.uEarN = L(sp, "uEarN"); dst.uEarInvN = L(sp, "uEarInvN"); dst.uEarOn = L(sp, "uEarOn"); dst.uHeadCx = L(sp, "uHeadCx"); dst.uSkyH = L(sp, "uSkyH");
        dst.uFibreK = L(sp, "uFibreK"); dst.uLockAlpha = L(sp, "uLockAlpha");
    };
    fillStrand(sLoc_, strandSh_->id());
    fillStrand(sLineLoc_, strandLineSh_->id());
    if (strandLineTfSh_) fillStrand(sLineTfLoc_, strandLineTfSh_->id());
    fillStrand(sLockLoc_, lockSh_->id());
    fillStrand(sShellLoc_, shellSh_->id());

    GLuint cp = scalpSh_->id();
    scLoc_.uView = L(cp, "uView"); scLoc_.uProj = L(cp, "uProj"); scLoc_.uVP = L(cp, "uVP");
    scLoc_.uModel = L(cp, "uModel"); scLoc_.uCamPos = L(cp, "uCamPos");
    scLoc_.uKeyDir = L(cp, "uKeyDir"); scLoc_.uKeyColor = L(cp, "uKeyColor");
    scLoc_.uFillDir = L(cp, "uFillDir"); scLoc_.uFillColor = L(cp, "uFillColor");
    scLoc_.uRimDir = L(cp, "uRimDir"); scLoc_.uRimColor = L(cp, "uRimColor");
    scLoc_.uAmbient = L(cp, "uAmbient"); scLoc_.uVolMin = L(cp, "uVolMin"); scLoc_.uVolMax = L(cp, "uVolMax");
    scLoc_.uShadowStrength = L(cp, "uShadowStrength"); scLoc_.uSpecScale = L(cp, "uSpecScale");
    scLoc_.uTilt = L(cp, "uTilt"); scLoc_.uRough = L(cp, "uRough");
    scLoc_.uSigma = L(cp, "uSigma"); scLoc_.uLightVol = L(cp, "uLightVol");
    scLoc_.uPart = L(cp, "uPart"); scLoc_.uHlInner = L(cp, "uHlInner"); scLoc_.uHlOuter = L(cp, "uHlOuter"); scLoc_.uHlJitter = L(cp, "uHlJitter");
    scLoc_.uColFreq = L(cp, "uColFreq"); scLoc_.uSegFreq = L(cp, "uSegFreq"); scLoc_.uStriate = L(cp, "uStriate");
    scLoc_.uDepthOnly = L(cp, "uDepthOnly");
}

bool FBHairRenderer::init(const std::string& shaderDir, std::string& err) {
    const std::string dbgDef = std::getenv("FBH_DEBUG_VS") ? "#define FBH_DEBUG_ON 1\n" : "";
    strandSh_ = std::make_unique<Shader>();
    strandLineSh_ = std::make_unique<Shader>();
    strandLineTfSh_ = std::make_unique<Shader>();
    scalpSh_ = std::make_unique<Shader>();
    if (!strandSh_->loadFromFiles(shaderDir + "/fbh_strand.vert", shaderDir + "/fbh_strand.frag", err, dbgDef)) { err = "fbh_strand: " + err; return false; }
    if (!strandLineSh_->loadFromFiles(shaderDir + "/fbh_strand_line.vert", shaderDir + "/fbh_strand_line.frag", err, dbgDef)) { err = "fbh_strand_line: " + err; return false; }
    strandLineTfSh_->tfVaryings = {"gl_Position"};   // P11 X97/X107: separate TF program so live q0 line shader keeps compact URB layout
    if (!strandLineTfSh_->loadFromFiles(shaderDir + "/fbh_strand_line.vert", shaderDir + "/fbh_strand_line.frag", err, dbgDef)) { err = "fbh_strand_line_tf: " + err; return false; }
    lockSh_ = std::make_unique<Shader>();
    if (!lockSh_->loadFromFiles(shaderDir + "/fbh_lock.vert", shaderDir + "/fbh_lock.frag", err, dbgDef)) { err = "fbh_lock: " + err; return false; }
    shellSh_ = std::make_unique<Shader>();
    if (!shellSh_->loadFromFiles(shaderDir + "/fbh_shell.vert", shaderDir + "/fbh_shell.frag", err, dbgDef)) { err = "fbh_shell: " + err; return false; }
    if (!scalpSh_->loadFromFiles(shaderDir + "/fbh_scalp.vert", shaderDir + "/fbh_scalp.frag", err)) { err = "fbh_scalp: " + err; return false; }
    volSh_ = std::make_unique<Shader>();
    if (!volSh_->loadFromFiles(shaderDir + "/fbh_hairvol.vert", shaderDir + "/fbh_hairvol.frag", err)) { err = "fbh_hairvol: " + err; return false; }
    cardSh_ = std::make_unique<Shader>();
    if (!cardSh_->loadFromFiles(shaderDir + "/fbh_card.vert", shaderDir + "/fbh_card.frag", err)) { err = "fbh_card: " + err; return false; }
    volCompSh_ = std::make_unique<Shader>();
    if (!volCompSh_->loadFromFiles(shaderDir + "/fbh_hairvol_comp.vert", shaderDir + "/fbh_hairvol_comp.frag", err)) { err = "fbh_hairvol_comp: " + err; return false; }
    glGenVertexArrays(1, &emptyVao_);
    {
        GLuint vp = volSh_->id();
        auto VL = [&](const char* n) { return glGetUniformLocation(vp, n); };
        volLoc_ = {VL("uVP"), VL("uCamPos"), VL("uVolMin"), VL("uVolMax"), VL("uLightVol"), VL("uHeadSdfVol"),
                   VL("uHeadInvModel"), VL("uHeadUnionMin"), VL("uHeadUnionMax"), VL("uVolScale"), VL("uVolOff"),
                   VL("uSdfSpan"), VL("uSdfBias"), VL("uKeyColor"), VL("uFillColor"), VL("uAmbient"), VL("uSigma"),
                   VL("uDensityScale"), VL("uDensityLo"), VL("uLockFreq"), VL("uOpacityMax")};
        const float cv[24] = {0,0,0, 1,0,0, 1,1,0, 0,1,0, 0,0,1, 1,0,1, 1,1,1, 0,1,1};
        const GLuint ci[36] = {0,2,1, 0,3,2, 4,5,6, 4,6,7, 0,1,5, 0,5,4, 3,7,6, 3,6,2, 0,4,7, 0,7,3, 1,2,6, 1,6,5};
        glGenVertexArrays(1, &cubeVao_);
        glGenBuffers(1, &cubeVbo_);
        glGenBuffers(1, &cubeEbo_);
        glBindVertexArray(cubeVao_);
        glBindBuffer(GL_ARRAY_BUFFER, cubeVbo_);
        glBufferData(GL_ARRAY_BUFFER, sizeof(cv), cv, GL_STATIC_DRAW);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, cubeEbo_);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(ci), ci, GL_STATIC_DRAW);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 12, nullptr);
        glBindVertexArray(0);
    }
    cacheUniformLocations();

    glGenTextures(2, volTex_);
    for (int vi = 0; vi < 2; ++vi) {
        glBindTexture(GL_TEXTURE_3D, volTex_[vi]);
        glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
        unsigned char one[4] = {255, 255, 255, 0};
        glTexImage3D(GL_TEXTURE_3D, 0, GL_RGBA8, 1, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, one);
    }

    glGenTextures(1, &headSdfTex_);
    glBindTexture(GL_TEXTURE_3D, headSdfTex_);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
    unsigned char sdfFallback[4] = {128, 255, 128, 255};
    glTexImage3D(GL_TEXTURE_3D, 0, GL_RGBA8, 1, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, sdfFallback);
    glGenTextures(1, &earSdfTex_);
    glBindTexture(GL_TEXTURE_3D, earSdfTex_);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
    glTexImage3D(GL_TEXTURE_3D, 0, GL_RGBA8, 1, 1, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glBindTexture(GL_TEXTURE_3D, 0);
    return true;
}

void FBHairRenderer::setBody(const std::vector<fbh::Capsule>& body) {
    bodyCapCount_ = std::min<int>(int(body.size()), 5);
    float top = -1e9f;
    for (int i = 0; i < bodyCapCount_; ++i) {
        glm::vec3 ab = body[i].b - body[i].a;
        float invAb2 = 1.0f / std::max(1e-8f, glm::dot(ab, ab));
        bodyCapA_[i] = glm::vec4(body[i].a, body[i].r);
        bodyCapB_[i] = glm::vec4(body[i].b, invAb2);
        if (i > 0) top = std::max(top, std::max(body[i].a.y, body[i].b.y) + body[i].r + 0.012f);   // a shoulder that came up
    }
    bodyTopY_ = std::max(restBodyTopY_, top);
}

void FBHairRenderer::uploadHeadSDF(const fbh::HeadModel& head) {
    if (!headSdfTex_ || head.unionVolRgba8.empty()) return;
    headUnionMin_ = head.unionMin;
    headUnionMax_ = head.unionMax;
    headUnionInvExt_ = 1.0f / glm::max(headUnionMax_ - headUnionMin_, glm::vec3(1e-4f));
    restBodyTopY_ = head.meshBottomY + 0.055f;
    setBody(head.body);
    const int N = fbh::HeadModel::kUnionVolN;
    glBindTexture(GL_TEXTURE_3D, headSdfTex_);
    glTexImage3D(GL_TEXTURE_3D, 0, GL_RGBA8, N, N, N, 0, GL_RGBA, GL_UNSIGNED_BYTE, head.unionVolRgba8.data());
    glBindTexture(GL_TEXTURE_3D, 0);
    // P9 X72: both ear volumes in one texture, stacked in z (padded to common dimensions)
    earOn_ = 0.0f;
    headCx_ = head.C.x;
    static const bool noEar = std::getenv("FBH_NO_EAR_CLAMP") != nullptr;
    if (earSdfTex_ && !noEar && head.earVol_[0].valid && head.earVol_[1].valid) {
        glm::ivec3 n = glm::max(head.earVol_[0].n, head.earVol_[1].n);
        std::vector<uint8_t> tex(size_t(n.x) * n.y * n.z * 2 * 4, 0);
        for (int sIdx = 0; sIdx < 2; ++sIdx) {
            const auto& V = head.earVol_[sIdx];
            // resample onto the common grid over the same box: identical texel-centre mapping for both ears
            for (int z = 0; z < n.z; ++z) for (int y = 0; y < n.y; ++y) for (int x = 0; x < n.x; ++x) {
                glm::vec3 q = V.mn + (V.mx - V.mn) * (glm::vec3(float(x), float(y), float(z)) / glm::vec3(n - 1));
                glm::vec4 sv = V.sample(q);
                size_t k = ((size_t(sIdx * n.z + z) * n.y + y) * n.x + x) * 4;
                glm::vec3 g = glm::vec3(sv);
                tex[k + 0] = uint8_t(glm::clamp(g.x * 0.5f + 0.5f, 0.0f, 1.0f) * 255.0f + 0.5f);
                tex[k + 1] = uint8_t(glm::clamp(g.y * 0.5f + 0.5f, 0.0f, 1.0f) * 255.0f + 0.5f);
                tex[k + 2] = uint8_t(glm::clamp(g.z * 0.5f + 0.5f, 0.0f, 1.0f) * 255.0f + 0.5f);
                tex[k + 3] = uint8_t(glm::clamp((sv.w + fbh::HeadModel::kEarTexBias) / fbh::HeadModel::kEarTexSpan, 0.0f, 1.0f) * 255.0f + 0.5f);
            }
            earMin_[sIdx] = V.mn; earMax_[sIdx] = V.mx;
            earInvExt_[sIdx] = 1.0f / glm::max(V.mx - V.mn, glm::vec3(1e-4f));
        }
        earN_ = glm::vec3(n);
        earInvN_ = 1.0f / glm::max(earN_, glm::vec3(1.0f));
        glBindTexture(GL_TEXTURE_3D, earSdfTex_);
        glTexImage3D(GL_TEXTURE_3D, 0, GL_RGBA8, n.x, n.y, n.z * 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, tex.data());
        glBindTexture(GL_TEXTURE_3D, 0);
        earOn_ = 1.0f;
    }
}

// the CPU part of upload() (strand vertices, ribbon/line indices, LOD, per-strand index tables), split out so
// FBHairStudio runs it on the groom-generation worker thread. It reads only the groom and two renderer settings, writes
// only `out`, and touches no GL state; upload() then only moves the arrays into place and issues the GL calls. It removed
// ~200 ms of the ~340 ms frame stall when a new groom landed (profile in docs/phase19_hair_generation.md).
struct HairUploadPrep {
    bool valid = false;
    size_t nPts = 0;
    std::vector<StrandVertex> lineVerts, ribbonVerts, lineVerts2;
    std::vector<uint32_t> ribIdx, lnIdx, lnIdx2, strandIdxStart, strandIdxStart2, lineIdxStart, lineIdxStart2;
    std::vector<float> guideWeight;
    uint32_t lineVertCount = 0;
    float lodPointFraction = 0.0f;
    double ms = 0.0;
};

std::shared_ptr<HairUploadPrep> FBHairRenderer::prepare(const fbh::Groom& g, float lodPointFraction) {
    const auto t0 = std::chrono::steady_clock::now();
    auto sp = std::make_shared<HairUploadPrep>();
    HairUploadPrep& out = *sp;
    const int M = g.M;
    const int nGuides = int(g.guideGroup.size());
    (void)nGuides;
    size_t nPts = g.pos.size();
    size_t nStr = g.strandFirst.size();
    auto& lineVerts = out.lineVerts; lineVerts.assign(nPts, StrandVertex{});
    out.lineVertCount = uint32_t(nPts);

    auto& ribbonVerts = out.ribbonVerts; ribbonVerts.assign(nPts * 2, StrandVertex{});
    auto& ribIdx = out.ribIdx; auto& lnIdx = out.lnIdx; ribIdx.clear(); lnIdx.clear();
    // GL_TRIANGLE_STRIP + kPrimRestart uses 2*K + 1 indices per strand (3x smaller than GL_TRIANGLES!)
    ribIdx.reserve(nPts * 4 + nStr * 2 + 32);
    lnIdx.reserve(nPts * 3 + 32);

    out.strandIdxStart.assign(nStr + 1, 0);
    out.guideWeight.assign(size_t(nGuides) * M, 0.0f);

    for (size_t s = 0; s < nStr; ++s) {
        out.strandIdxStart[s] = uint32_t(ribIdx.size());
        int gi = g.strandGuide[s];
        uint32_t f = g.strandFirst[s], c = g.strandCount[s];
        float wmm = g.strandWidth[s] * 1000.0f;
        uint8_t bluntBit = (s < g.strandBlunt.size() && g.strandBlunt[s]) ? 128u : 0u;
        // P9 X68: woven (braid) and coiled (bun) fibres are bound to a guide by root proximity, not by section: a
        // braid guide is the braid centre line and a bun guide may sit in another coil. Blending their highlight
        // tangent toward it lit every section like one cylinder (rope) or scrambled the coils; they keep their own.
        bool ownTangent = false;
        if (gi >= 0 && size_t(gi) < g.guideGroup.size() && g.guideGroup[gi] >= 2 && size_t(g.guideGroup[gi] - 2) < g.spec.ties.size()) {
            auto kind = g.spec.ties[size_t(g.guideGroup[gi] - 2)].kind;
            ownTangent = kind == fbh::TieKind::Bun || kind == fbh::TieKind::Braid || kind == fbh::TieKind::ScalpBraid;
        }
        const bool ptW = g.ptWidth.size() == nPts;   // manual grooms: per-point width (width ramp)
        for (uint32_t k = 0; k < c; ++k) {
            size_t pi = f + k;
            if (ptW) wmm = g.ptWidth[pi] * 1000.0f;
            float gp = std::clamp(g.gParam[pi], 0.0f, float(M - 1));
            int k0 = std::min(int(gp), M - 2);
            float t = gp - float(k0);
            glm::vec3 G = glm::mix(g.guideRest[size_t(gi) * M + k0], g.guideRest[size_t(gi) * M + k0 + 1], t);
            glm::quat q0 = g.guideRestFrame[size_t(gi) * M + k0], q1 = g.guideRestFrame[size_t(gi) * M + k0 + 1];
            if (glm::dot(q0, q1) < 0) q1 = -q1;
            glm::quat q = glm::normalize(q0 * (1.0f - t) + q1 * t);
            glm::mat3 Rt = glm::transpose(glm::mat3_cast(q));
            glm::vec3 off = Rt * (g.pos[pi] - G);
            glm::vec3 tan = g.pos[std::min<size_t>(pi + 1, f + c - 1)] - g.pos[std::max<size_t>(pi, f + 1) - 1];
            tan = Rt * fbh::safeNorm(tan);
            uint8_t sh7 = (pi < g.vertShade.size()) ? std::clamp<uint8_t>(g.vertShade[pi], 20u, 127u) : 110u;
            StrandVertex v{};
            v.offG[0] = off.x; v.offG[1] = off.y; v.offG[2] = off.z;
            v.offG[3] = float(gi * M) + float(k0) + t;
            v.tanU[0] = snorm8(tan.x); v.tanU[1] = snorm8(tan.y); v.tanU[2] = snorm8(tan.z); v.tanU[3] = snorm8(g.u[pi]);
            v.seed[0] = uint8_t(g.strandSeed[s] * 255.0f);
            v.seed[1] = uint8_t(std::clamp(wmm * 400.0f, 0.0f, 255.0f));
            // vellus 255; own highlight tangent 64 (32 if also an escaped fibre); escaped loose fibre 16 (no interior core)
            const bool loose = s < g.strandLoose.size() && g.strandLoose[s];
            v.seed[2] = g.strandVellus[s] ? 255 : (ownTangent ? (loose ? 32 : 64) : (loose ? 16 : 0));
            v.seed[3] = uint8_t(sh7 | bluntBit);
            v.sigma[0] = toHalf(g.strandSigma[s].x); v.sigma[1] = toHalf(g.strandSigma[s].y);
            v.sigma[2] = toHalf(g.strandSigma[s].z);
            v.sigma[3] = toHalf(s < g.strandHighlight.size() ? g.strandHighlight[s] : 0.0f);
            glm::vec3 offW = g.pos[pi] - G;
            v.offRest[0] = toHalf(offW.x); v.offRest[1] = toHalf(offW.y); v.offRest[2] = toHalf(offW.z);
            v.offRest[3] = toHalf(glm::length(offW));
            lineVerts[pi] = v;
            ribbonVerts[pi * 2]     = v;
            ribbonVerts[pi * 2 + 1] = v;
            ribIdx.push_back(uint32_t(pi * 2));
            ribIdx.push_back(uint32_t(pi * 2 + 1));
            out.guideWeight[size_t(gi) * M + std::min(M - 1, int(std::lround(gp)))] += 1.0f;
        }
        ribIdx.push_back(kPrimRestart);
    }
    out.strandIdxStart[nStr] = uint32_t(ribIdx.size());

    // Curvature-adaptive DP reduced-vertex LOD (pointStride == 2): keeps 86% of points on curly styles so spirals stay circular
    const float keepFrac = (g.spec.curlPattern >= 2.6f) ? std::max(lodPointFraction, 0.86f) : lodPointFraction;
    std::vector<std::vector<int>> lodKeep(nStr);
    #pragma omp parallel for schedule(dynamic, 256)
    for (int s2 = 0; s2 < int(nStr); ++s2) {
        uint32_t f = g.strandFirst[s2], c = g.strandCount[s2];
        std::vector<glm::vec3> poly(g.pos.begin() + f, g.pos.begin() + f + c);
        fbh::simplifyDPBudget(poly, int(std::ceil(float(c) * keepFrac)) + 1, lodKeep[s2]);
    }
    out.strandIdxStart2.assign(nStr + 1, 0);
    for (size_t s2 = 0; s2 < nStr; ++s2) {
        out.strandIdxStart2[s2] = uint32_t(ribIdx.size());
        uint32_t f = g.strandFirst[s2];
        for (int ki : lodKeep[s2]) {
            uint32_t base = (f + uint32_t(ki)) * 2;
            ribIdx.push_back(base);
            ribIdx.push_back(base + 1);
        }
        ribIdx.push_back(kPrimRestart);
    }
    out.strandIdxStart2[nStr] = uint32_t(ribIdx.size());

    // Compact 1-vertex-per-point GL_LINES indices:
    // - pass 0 (pointStride == 1): full groom vertices in lineVbo_ [0..nPts)
    // - pass 1 (pointStride == 2, q0/q1): contiguous kept vertices in lineVbo2_ (eliminates ~50% VF cache-line waste)
    out.lineIdxStart.assign(nStr + 1, 0);
    for (size_t s2 = 0; s2 < nStr; ++s2) {
        out.lineIdxStart[s2] = uint32_t(lnIdx.size());
        uint32_t f = g.strandFirst[s2], c = g.strandCount[s2];
        for (uint32_t k = 1; k < c; ++k) {
            lnIdx.push_back(f + k - 1);
            lnIdx.push_back(f + k);
        }
    }
    out.lineIdxStart[nStr] = uint32_t(lnIdx.size());

    size_t nPts2 = 0;
    for (size_t s2 = 0; s2 < nStr; ++s2) nPts2 += lodKeep[s2].size();
    auto& lineVerts2 = out.lineVerts2; lineVerts2.clear();
    lineVerts2.reserve(nPts2);
    auto& lnIdx2 = out.lnIdx2; lnIdx2.clear();
    lnIdx2.reserve(nPts2 * 2 + 32);
    out.lineIdxStart2.assign(nStr + 1, 0);
    for (size_t s2 = 0; s2 < nStr; ++s2) {
        out.lineIdxStart2[s2] = uint32_t(lnIdx2.size());
        uint32_t f = g.strandFirst[s2];
        const auto& kp = lodKeep[s2];
        uint32_t base2 = uint32_t(lineVerts2.size());
        for (size_t j = 0; j < kp.size(); ++j) lineVerts2.push_back(lineVerts[f + uint32_t(kp[j])]);
        for (size_t j = 1; j < kp.size(); ++j) {
            lnIdx2.push_back(base2 + uint32_t(j - 1));
            lnIdx2.push_back(base2 + uint32_t(j));
        }
    }
    out.lineIdxStart2[nStr] = uint32_t(lnIdx2.size());
    out.nPts = nPts;
    out.lodPointFraction = lodPointFraction;
    out.valid = true;
    out.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    return sp;
}

void FBHairRenderer::upload(const fbh::Groom& g, std::shared_ptr<HairUploadPrep> prep) {
    const auto tUp0 = std::chrono::steady_clock::now();   // Phase 19 profile: CPU build before the first GL call
    // Balanced coverage compensation: 0.64 on curly/coily styles keeps locks lush; 0.48 on straight/tied/wavy avoids wide-line fillrate bloat
    coverageExp_ = (g.spec.curlPattern >= 2.5f) ? 0.64f : 0.48f;
    styleCurl_ = g.spec.curlPattern;
    styleWoven_ = false;
    for (const auto& t : g.spec.ties)
        styleWoven_ = styleWoven_ || t.kind == fbh::TieKind::Bun || t.kind == fbh::TieKind::Braid || t.kind == fbh::TieKind::ScalpBraid;
    styleTied_ = !g.spec.ties.empty();
    if (const char* ce = std::getenv("FBH_COV_EXP")) coverageExp_ = float(std::atof(ce));
    frameHistory_.clear();
    framePeriods_.clear();
    M_ = g.M;
    nGuides_ = int(g.guideGroup.size());
    baseSigma_ = g.baseSigma;
    manualGroom_ = g.manual;
    buildCards(g);
    hiSigma_ = g.hiSigma;
    tipLighten_ = g.tipLighten;
    guideStrandBegin_ = g.guideStrandBegin;
    {
        double acc = 0.0;
        for (float w : g.strandWidth) acc += w;
        meanStrandWidthM_ = g.strandWidth.empty() ? 1.6e-4f : float(acc / double(g.strandWidth.size()));
    }

    // CPU arrays come from prepare(), normally run on the generation worker; built here only when absent/stale
    std::shared_ptr<HairUploadPrep> P = (prep && prep->valid && prep->nPts == g.pos.size() && prep->lodPointFraction == lodPointFraction)
                                            ? prep : prepare(g, lodPointFraction);
    lastPrepOffThread = (P == prep);
    size_t nPts = g.pos.size();
    size_t nStr = g.strandFirst.size();
    auto& lineVerts = P->lineVerts;
    auto& ribbonVerts = P->ribbonVerts;
    auto& lineVerts2 = P->lineVerts2;
    lineVertCount_ = P->lineVertCount;
    strandIdxStart_ = std::move(P->strandIdxStart);
    strandIdxStart2_ = std::move(P->strandIdxStart2);
    lineIdxStart_ = std::move(P->lineIdxStart);
    lineIdxStart2_ = std::move(P->lineIdxStart2);
    guideWeight_ = std::move(P->guideWeight);
    auto& ribIdx = P->ribIdx;
    auto& lnIdx = P->lnIdx;
    auto& lnIdx2 = P->lnIdx2;
    P->valid = false;   // arrays moved out: one-shot
    (void)ribIdx; (void)lnIdx; (void)lnIdx2;


    guideMidPoint_.resize(nGuides_);
    for (int gi = 0; gi < nGuides_; ++gi) guideMidPoint_[gi] = uint32_t(gi * M_ + M_ / 3);

    lastUploadCpuMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tUp0).count();
    if (!vao_) { glGenVertexArrays(1, &vao_); glGenBuffers(1, &vbo_); glGenBuffers(1, &ebo_); }
    if (!lineVao_) { glGenVertexArrays(1, &lineVao_); glGenBuffers(1, &lineVbo_); glGenBuffers(1, &lineEbo_); }
    if (!lineVao2_) { glGenVertexArrays(1, &lineVao2_); glGenBuffers(1, &lineVbo2_); glGenBuffers(2, lineEbo2_); }
    // Right-size initial EBOs instead of pre-allocating 36 MB upfront (dramatically reduces i915 GTT footprint!)
    setupStrandVAO(vao_, vbo_, ebo_, ribbonVerts, std::min<size_t>(262144, strandIdxStart_[nStr]));
    setupStrandVAO(lineVao_, lineVbo_, lineEbo_, lineVerts, 196608);
    setupStrandVAO(lineVao2_, lineVbo2_, lineEbo2_[1], lineVerts2, 196608);
    setupStrandVAO(lineVao2_, lineVbo2_, lineEbo2_[0], lineVerts2, 196608);
    lineEbo2Ping_ = 0;
    const auto tUpVao = std::chrono::steady_clock::now();
    {
        // lock ribbons: a fixed vertex budget (HD 2000 is vertex-bound: X52/X53) filled in hashed strand order, each lock
        // DP-decimated (straight 25 % of points, curls 50 % so ringlets keep ~4 points per turn), indexed triangles
        static const float lbEnv = std::getenv("FBH_LOCK_BUDGET") ? float(std::atof(std::getenv("FBH_LOCK_BUDGET"))) : -1.0f;
        const bool curlLocks = g.spec.curlPattern >= volMinCurl;   // volume styles: cheaper lock layer (X54)
        uint32_t vb = curlLocks ? lockVertexBudgetCurl : lockVertexBudget;
        lockShareStyle_ = curlLocks ? lockLineIdxShareCurl : lockLineIdxShare;
        if (g.spec.name == "twin_pigtails") vb = 5000;   // two hanging tails: fill-heavy (X54)
        else if (g.spec.name == "bob_bangs") vb = 4200;  // P13: trim bangs/helmet overdraw while preserving lock silhouettes
        const size_t vbudget = size_t(lbEnv >= 0.0f ? lbEnv : float(vb));
        const float keep = (g.spec.curlPattern >= 2.6f) ? 0.5f : 0.25f;
        std::vector<std::pair<float, uint32_t>> ord, ordAll;
        ord.reserve(nStr);
        ordAll.reserve(nStr);
        const bool haveScalpSd = !g.scalpPos.empty() && g.scalpPos.size() == g.scalpSd.size();
        const float sdCell = 0.008f;
        auto sdKey = [](const glm::ivec3& c) -> int64_t {
            return (int64_t(c.x) * 73856093LL) ^ (int64_t(c.y) * 19349663LL) ^ (int64_t(c.z) * 83492791LL);
        };
        std::unordered_map<int64_t, std::vector<uint32_t>> sdGrid;
        if (haveScalpSd) {
            for (uint32_t vi = 0; vi < uint32_t(g.scalpPos.size()); ++vi) {
                sdGrid[sdKey(glm::ivec3(glm::floor(g.scalpPos[vi] / sdCell)))].push_back(vi);
            }
        }
        auto queryScalpSd = [&](const glm::vec3& pt, float& outD2) -> float {
            const glm::ivec3 cc = glm::ivec3(glm::floor(pt / sdCell));
            float bestD2 = 1e9f;
            float nearestSd = 1e9f;
            for (int dz = -1; dz <= 1; ++dz) for (int dy = -1; dy <= 1; ++dy) for (int dx = -1; dx <= 1; ++dx) {
                auto it = sdGrid.find(sdKey(cc + glm::ivec3(dx, dy, dz)));
                if (it == sdGrid.end()) continue;
                for (uint32_t vi : it->second) {
                    const glm::vec3 d = g.scalpPos[vi] - pt;
                    const float d2 = glm::dot(d, d);
                    if (d2 < bestD2) { bestD2 = d2; nearestSd = g.scalpSd[vi]; }
                }
            }
            outD2 = bestD2;
            return nearestSd;
        };
        for (size_t s2 = 0; s2 < nStr; ++s2) {
            if (g.strandVellus[s2] || g.strandCount[s2] < 6) continue;
            if (s2 < g.strandFace.size() && g.strandFace[s2]) continue;   // brows / lashes: no wide lock ribbons
            uint32_t h = uint32_t(s2) * 2654435761u; h ^= h >> 15; h *= 2246822519u; h ^= h >> 13;
            std::pair<float, uint32_t> entry{float(h & 0xffffffu), uint32_t(s2)};
            ordAll.push_back(entry);
            if (haveScalpSd) {
                float rootD2 = 1e9f, tipD2 = 1e9f;
                const uint32_t f0 = g.strandFirst[s2];
                const float rootSd = queryScalpSd(g.pos[f0], rootD2);
                const float tipSd = queryScalpSd(g.pos[f0 + g.strandCount[s2] - 1], tipD2);
                // Keep wide background ribbons off the 0..6 mm hairline rim and off bare facial/temple skin.
                if (rootSd < 0.006f || (tipD2 < 0.012f * 0.012f && tipSd < 0.002f)) continue;
            }
            ord.push_back(entry);
        }
        if (ord.empty()) ord.swap(ordAll);
        std::sort(ord.begin(), ord.end());
        std::vector<uint32_t> lk;
        size_t verts = 0;
        lockStrands_ = 0;
        std::vector<int> kp;
        for (const auto& o : ord) {
            if (verts >= vbudget) break;
            uint32_t s2 = o.second, f = g.strandFirst[s2], c = g.strandCount[s2];
            std::vector<glm::vec3> poly(g.pos.begin() + f, g.pos.begin() + f + c);
            fbh::simplifyDPBudget(poly, std::max(4, int(std::ceil(float(c) * keep))), kp,
                                  g.guideGroup[g.strandGuide[s2]] >= 2 ? 0.0012f : 1e9f);   // tails: follow the wave
            for (size_t j = 1; j < kp.size(); ++j) {
                uint32_t a0 = (f + uint32_t(kp[j - 1])) * 2, a1 = (f + uint32_t(kp[j])) * 2;
                lk.push_back(a0); lk.push_back(a0 + 1); lk.push_back(a1);
                lk.push_back(a1); lk.push_back(a0 + 1); lk.push_back(a1 + 1);
            }
            verts += kp.size() * 2;
            lockStrands_++;
        }
        if (!lockVao_) { glGenVertexArrays(1, &lockVao_); glGenBuffers(1, &lockEbo_); }
        glBindVertexArray(lockVao_);
        glBindBuffer(GL_ARRAY_BUFFER, vbo_);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, lockEbo_);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, GLsizeiptr(std::max<size_t>(1, lk.size()) * 4), lk.empty() ? nullptr : lk.data(), GL_STATIC_DRAW);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, sizeof(StrandVertex), (void*)offsetof(StrandVertex, offG));
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 4, GL_BYTE, GL_TRUE, sizeof(StrandVertex), (void*)offsetof(StrandVertex, tanU));
        glEnableVertexAttribArray(2);
        glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(StrandVertex), (void*)offsetof(StrandVertex, seed));
        glEnableVertexAttribArray(3);
        glVertexAttribPointer(3, 4, GL_HALF_FLOAT, GL_FALSE, sizeof(StrandVertex), (void*)offsetof(StrandVertex, sigma));
        glEnableVertexAttribArray(4);
        glVertexAttribPointer(4, 4, GL_HALF_FLOAT, GL_FALSE, sizeof(StrandVertex), (void*)offsetof(StrandVertex, offRest));
        glBindVertexArray(0);
        lockIndexCount_ = uint32_t(lk.size());
    }
    const auto tUpLock = std::chrono::steady_clock::now();
    // ---- P10 X80 section shells: each ring is bound to the guide (and guide parameter) of the nearest render point
    // of its own hair group, so a shell follows the simulated plait or bun exactly like the fibres lying on it
    shellIndexCount_ = 0;
    shellVerts_ = 0;
    shellGuide_.clear();
    shellGParam_.clear();
    if (!g.shellPos.empty() && !g.shellIdx.empty()) {
        constexpr int R = 8;   // fbh::Groomer::kShellRing
        const float cell = 0.006f;
        auto key = [&](const glm::vec3& p) {
            glm::ivec3 c = glm::ivec3(glm::floor(p / cell));
            return (int64_t(c.x) * 73856093LL) ^ (int64_t(c.y) * 19349663LL) ^ (int64_t(c.z) * 83492791LL);
        };
        std::unordered_map<int64_t, std::vector<uint32_t>> grid;
        std::unordered_map<int, std::vector<uint32_t>> byGroup;
        for (size_t s2 = 0; s2 < nStr; ++s2) {
            if (g.strandVellus[s2] || (s2 < g.strandLoose.size() && g.strandLoose[s2])) continue;
            int grp = g.guideGroup[g.strandGuide[s2]];
            if (grp < 2) continue;
            for (uint32_t k = 0; k < g.strandCount[s2]; ++k) {
                uint32_t pi = g.strandFirst[s2] + k;
                grid[key(g.pos[pi]) * 31 + grp].push_back(pi);
                byGroup[grp].push_back(pi);
            }
        }
        std::vector<uint32_t> ptStrand(nPts);
        for (size_t s2 = 0; s2 < nStr; ++s2)
            for (uint32_t k = 0; k < g.strandCount[s2]; ++k) ptStrand[g.strandFirst[s2] + k] = uint32_t(s2);
        std::vector<ShellVertex> sv(g.shellPos.size());
        shellGuide_.assign(g.shellPos.size(), -1);
        shellGParam_.assign(g.shellPos.size(), 0.0f);
        for (size_t r0 = 0; r0 + R <= g.shellPos.size(); r0 += R) {
            glm::vec3 c(0.0f);
            for (int j = 0; j < R; ++j) c += g.shellPos[r0 + j];
            c /= float(R);
            int grp = g.shellGroup[r0];
            uint32_t best = UINT32_MAX; float bd = 1e9f;
            glm::ivec3 cc = glm::ivec3(glm::floor(c / cell));
            for (int dz = -1; dz <= 1; ++dz) for (int dy = -1; dy <= 1; ++dy) for (int dx = -1; dx <= 1; ++dx) {
                glm::vec3 q = (glm::vec3(cc + glm::ivec3(dx, dy, dz)) + 0.5f) * cell;
                auto it = grid.find(key(q) * 31 + grp);
                if (it == grid.end()) continue;
                for (uint32_t pi : it->second) { float d = glm::length(g.pos[pi] - c); if (d < bd) { bd = d; best = pi; } }
            }
            if (best == UINT32_MAX) {
                auto it = byGroup.find(grp);
                if (it == byGroup.end()) continue;
                for (uint32_t pi : it->second) { float d = glm::length(g.pos[pi] - c); if (d < bd) { bd = d; best = pi; } }
            }
            int gi = g.strandGuide[ptStrand[best]];
            float gp = std::clamp(g.gParam[best], 0.0f, float(M_ - 1));
            int k0 = std::min(int(gp), M_ - 2);
            float t = gp - float(k0);
            glm::vec3 G = glm::mix(g.guideRest[size_t(gi) * M_ + k0], g.guideRest[size_t(gi) * M_ + k0 + 1], t);
            glm::quat q0 = g.guideRestFrame[size_t(gi) * M_ + k0], q1 = g.guideRestFrame[size_t(gi) * M_ + k0 + 1];
            if (glm::dot(q0, q1) < 0) q1 = -q1;
            glm::mat3 Rt = glm::transpose(glm::mat3_cast(glm::normalize(q0 * (1.0f - t) + q1 * t)));
            for (int j = 0; j < R; ++j) {
                size_t i = r0 + j;
                glm::vec3 off = Rt * (g.shellPos[i] - G), tn = Rt * g.shellTan[i], nn = Rt * g.shellNrm[i];
                ShellVertex v{};
                v.offG[0] = off.x; v.offG[1] = off.y; v.offG[2] = off.z; v.offG[3] = float(gi * M_) + float(k0) + t;
                v.tan[0] = snorm8(tn.x); v.tan[1] = snorm8(tn.y); v.tan[2] = snorm8(tn.z); v.tan[3] = snorm8(g.shellShade[i] / 1.2f);
                float ac = g.shellAcross[i] - std::floor(g.shellAcross[i]);
                v.nrm[0] = snorm8(nn.x); v.nrm[1] = snorm8(nn.y); v.nrm[2] = snorm8(nn.z); v.nrm[3] = snorm8(ac * 2.0f - 1.0f);
                float seed = fbh::hash11(uint32_t(std::floor(g.shellAcross[i])) * 2654435761u + 17u);
                v.nrmRest[0] = snorm8(g.shellNrm[i].x); v.nrmRest[1] = snorm8(g.shellNrm[i].y); v.nrmRest[2] = snorm8(g.shellNrm[i].z);
                v.nrmRest[3] = snorm8(seed * 2.0f - 1.0f);
                glm::vec3 offW = g.shellPos[i] - G;
                v.offRest[0] = toHalf(offW.x); v.offRest[1] = toHalf(offW.y); v.offRest[2] = toHalf(offW.z);
                v.offRest[3] = toHalf(glm::length(offW));
                sv[i] = v;
                shellGuide_[i] = gi;
                shellGParam_[i] = gp;
            }
        }
        if (!shellVao_) { glGenVertexArrays(1, &shellVao_); glGenBuffers(1, &shellVbo_); glGenBuffers(1, &shellEbo_); }
        glBindVertexArray(shellVao_);
        glBindBuffer(GL_ARRAY_BUFFER, shellVbo_);
        glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(sv.size() * sizeof(ShellVertex)), sv.data(), GL_STATIC_DRAW);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, shellEbo_);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, GLsizeiptr(g.shellIdx.size() * 4), g.shellIdx.data(), GL_STATIC_DRAW);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, sizeof(ShellVertex), (void*)offsetof(ShellVertex, offG));
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 4, GL_BYTE, GL_TRUE, sizeof(ShellVertex), (void*)offsetof(ShellVertex, tan));
        glEnableVertexAttribArray(2);
        glVertexAttribPointer(2, 4, GL_BYTE, GL_TRUE, sizeof(ShellVertex), (void*)offsetof(ShellVertex, nrm));
        glEnableVertexAttribArray(3);
        glVertexAttribPointer(3, 4, GL_BYTE, GL_TRUE, sizeof(ShellVertex), (void*)offsetof(ShellVertex, nrmRest));
        glEnableVertexAttribArray(4);
        glVertexAttribPointer(4, 4, GL_HALF_FLOAT, GL_FALSE, sizeof(ShellVertex), (void*)offsetof(ShellVertex, offRest));
        glBindVertexArray(0);
        shellIndexCount_ = uint32_t(g.shellIdx.size());
        shellVerts_ = uint32_t(sv.size());
    }
    if (std::getenv("FBH_SHELL_LOG")) std::fprintf(stderr, "shells: %zu verts, %u indices | locks: %u strands, %u indices\n", g.shellPos.size(), shellIndexCount_, lockStrands_, lockIndexCount_);
    const auto tUpShell = std::chrono::steady_clock::now();
    auto dms = [](auto a, auto b) { return std::chrono::duration<double, std::milli>(b - a).count(); };
    uploadStageMs[0] = dms(tUp0, tUpVao); uploadStageMs[1] = dms(tUpVao, tUpLock); uploadStageMs[2] = dms(tUpLock, tUpShell);
    cpuRibbonIdx_ = std::move(ribIdx);
    cpuLineIdx_ = std::move(lnIdx);
    cpuLineIdx2_ = std::move(lnIdx2);
    sortCacheValid_ = false;

    // ---- scalp base
    // a = (raw hairline distance m, aux factor); grooms saved before P7 carry only the ramped alpha -> (deep inside, alpha)
    struct SV { float p[3]; float n[3]; float f[3]; float a[2]; };
    const bool hasSd = g.scalpSd.size() == g.scalpPos.size() && g.scalpAux.size() == g.scalpPos.size();
    std::vector<SV> sv(g.scalpPos.size());
    for (size_t i = 0; i < sv.size(); ++i) {
        sv[i] = {{g.scalpPos[i].x, g.scalpPos[i].y, g.scalpPos[i].z},
                 {g.scalpNrm[i].x, g.scalpNrm[i].y, g.scalpNrm[i].z},
                 {g.scalpFlow[i].x, g.scalpFlow[i].y, g.scalpFlow[i].z},
                 {hasSd ? g.scalpSd[i] : 1.0f, hasSd ? g.scalpAux[i] : g.scalpAlpha[i]}};
    }
    if (!scalpVao_) { glGenVertexArrays(1, &scalpVao_); glGenBuffers(1, &scalpVbo_); glGenBuffers(1, &scalpEbo_); }
    glBindVertexArray(scalpVao_);
    glBindBuffer(GL_ARRAY_BUFFER, scalpVbo_);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(sv.size() * sizeof(SV)), sv.data(), GL_STATIC_DRAW);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, scalpEbo_);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, GLsizeiptr(g.scalpIdx.size() * 4), g.scalpIdx.data(), GL_STATIC_DRAW);
    for (int a = 0; a < 3; ++a) {
        glEnableVertexAttribArray(a);
        glVertexAttribPointer(a, 3, GL_FLOAT, GL_FALSE, sizeof(SV), (void*)(size_t(a) * 12));
    }
    glEnableVertexAttribArray(3);
    glVertexAttribPointer(3, 2, GL_FLOAT, GL_FALSE, sizeof(SV), (void*)offsetof(SV, a));
    glBindVertexArray(0);
    scalpIndexCount_ = uint32_t(g.scalpIdx.size());
    {
        // P10 X86: scalp-base triangles whose three vertices lie well inside the fully opaque interior (4 mm beyond
        // full density, past the hairline jitter; ear/style factor 1): the depth prepass draws exactly these, so its
        // edges always fall where the colour pass covers at alpha 1 (a per-fragment opacity test reproduced the
        // colour pass's decision only approximately on inset geometry: a seam at the interior's edge)
        static const float hlIn = std::getenv("FBH_HL_INNER") ? float(std::atof(std::getenv("FBH_HL_INNER"))) : hairlineInnerM;
        std::vector<uint32_t> pre;
        // skin shows along a parting: nothing opaque there
        auto atPart = [&](uint32_t v) { const glm::vec3& p = g.scalpPos[v]; return partLine.z > 0.5f && p.z > partLine.y - 0.012f && std::abs(p.x - partLine.x) < 0.014f; };
        auto inner = [&](uint32_t v) { return hasSd && !atPart(v) && g.scalpSd[v] > hlIn + 0.004f && g.scalpAux[v] >= 0.999f; };
        for (size_t t = 0; t + 2 < g.scalpIdx.size(); t += 3)
            if (inner(g.scalpIdx[t]) && inner(g.scalpIdx[t + 1]) && inner(g.scalpIdx[t + 2]))
                pre.insert(pre.end(), {g.scalpIdx[t], g.scalpIdx[t + 1], g.scalpIdx[t + 2]});
        if (!scalpPreVao_) { glGenVertexArrays(1, &scalpPreVao_); glGenBuffers(1, &scalpPreEbo_); }
        glBindVertexArray(scalpPreVao_);
        glBindBuffer(GL_ARRAY_BUFFER, scalpVbo_);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, scalpPreEbo_);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, GLsizeiptr(std::max<size_t>(1, pre.size()) * 4), pre.empty() ? nullptr : pre.data(), GL_STATIC_DRAW);
        for (int a = 0; a < 3; ++a) {
            glEnableVertexAttribArray(a);
            glVertexAttribPointer(a, 3, GL_FLOAT, GL_FALSE, sizeof(SV), (void*)(size_t(a) * 12));
        }
        glEnableVertexAttribArray(3);
        glVertexAttribPointer(3, 2, GL_FLOAT, GL_FALSE, sizeof(SV), (void*)offsetof(SV, a));
        glBindVertexArray(0);
        scalpPreIndexCount_ = uint32_t(pre.size());
    }

    if (!guideTbo_) { glGenBuffers(1, &guideTbo_); glGenTextures(1, &guideTex_); }
    updateGuides(g.guideRest, g.guideRestFrame, {});
    loaded_ = true;
}

void FBHairRenderer::buildCards(const fbh::Groom& g) {
    // pair each guide with up to 3 neighbours whose roots are close, that belong to the same tie group and
    // whose rest curves stay together along their whole length (no cards across partings or between sections).
    const int M = g.M;
    int nG = int(g.guideGroup.size());
    std::vector<float> verts;
    std::vector<uint32_t> idx;
    cardPairs_ = 0;
    if (nG > 1 && int(g.guideRest.size()) >= nG * M) {
        std::vector<std::pair<int, int>> pairs;
        static const int kEnv = std::getenv("FBH_CARD_K") ? std::atoi(std::getenv("FBH_CARD_K")) : 0;
        // neighbours per guide = card layers (coverage vs fill cost). Chosen per preset from the measured q0 cost on
        // the HD 2000 under desktop contention (P6 X49): the richest K keeping >= ~32 FPS 1%-low. Custom styles: 1.
        // P7/P8: lock ribbons replace the cards (similar coverage, lower cost: X54, X62); 0 = no cards on every preset.
        // Custom styles: cardNeighbours.
        static const std::unordered_map<std::string, int> kPerStyle = {
            {"chignon_bun", 0}, {"french_braid", 0}, {"long_straight_layered", 0}, {"pixie_short", 0},
            {"ponytail_low", 0}, {"bob_bangs", 0}, {"double_dutch_braids", 0}, {"ponytail_high", 0}, {"twin_pigtails", 0}};
        auto itK = kPerStyle.find(g.spec.name);
        const int kStyle = (itK != kPerStyle.end()) ? itK->second : cardNeighbours;
        if (kEnv <= 0 && kStyle <= 0) nG = 0;   // skips the build: cardIndexCount_ stays 0
        if (g.manual && kEnv <= 0) nG = 0;      // manual grooms: lock ribbons only, like every preset
        const int K = std::clamp(kEnv > 0 ? kEnv : kStyle, 1, 3);
        for (int i = 0; i < nG; ++i) {
            const glm::vec3 ri = g.guideRest[size_t(i) * M];
            std::array<std::pair<float, int>, 3> best;
            best.fill({1e9f, -1});
            for (int j = 0; j < nG; ++j) {
                if (j == i || g.guideGroup[j] != g.guideGroup[i]) continue;
                float d = glm::length(g.guideRest[size_t(j) * M] - ri);
                if (d > cardRootMaxM || d >= best[2].first) continue;
                best[2] = {d, j};
                std::sort(best.begin(), best.end());
            }
            for (int bi = 0; bi < K; ++bi) {
                auto& b = best[bi];
                if (b.second < 0) continue;
                int j = b.second;
                float mx = 0.0f;
                for (int k = 0; k < M; ++k)
                    mx = std::max(mx, glm::length(g.guideRest[size_t(i) * M + k] - g.guideRest[size_t(j) * M + k]));
                if (mx > cardCurveMaxM) continue;
                pairs.emplace_back(std::min(i, j), std::max(i, j));
            }
        }
        std::sort(pairs.begin(), pairs.end());
        pairs.erase(std::unique(pairs.begin(), pairs.end()), pairs.end());
        cardPairs_ = pairs.size();
        if (std::getenv("FBH_CARD_LOG")) std::fprintf(stderr, "cards: guides=%d pairs=%zu K=%d\n", nG, pairs.size(), K);
        verts.reserve(pairs.size() * size_t(M) * 8);
        for (const auto& pr : pairs) {
            uint32_t base = uint32_t(verts.size() / 4);
            float seed = float((uint32_t(pr.first) * 2654435761u ^ uint32_t(pr.second) * 40503u) % 1000u) * 0.001f;
            for (int k = 0; k < M; ++k) {
                float u = float(k) / float(M - 1);
                verts.insert(verts.end(), {float(pr.first * M + k), 0.0f, u, seed});
                verts.insert(verts.end(), {float(pr.second * M + k), 1.0f, u, seed});
            }
            for (int k = 0; k < M - 1; ++k) {
                uint32_t a0 = base + uint32_t(2 * k), b0 = a0 + 1, a1 = a0 + 2, b1 = a0 + 3;
                idx.insert(idx.end(), {a0, b0, b1, a0, b1, a1});
            }
        }
    }
    if (!cardVao_) { glGenVertexArrays(1, &cardVao_); glGenBuffers(1, &cardVbo_); glGenBuffers(1, &cardEbo_); }
    glBindVertexArray(cardVao_);
    glBindBuffer(GL_ARRAY_BUFFER, cardVbo_);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(verts.size() * sizeof(float)), verts.empty() ? nullptr : verts.data(), GL_STATIC_DRAW);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, cardEbo_);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, GLsizeiptr(idx.size() * sizeof(uint32_t)), idx.empty() ? nullptr : idx.data(), GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 16, nullptr);
    glBindVertexArray(0);
    cardIndexCount_ = GLsizei(idx.size());
}

void FBHairRenderer::updateGuides(const std::vector<glm::vec3>& pos, const std::vector<glm::quat>& frames,
                                  const std::vector<glm::vec4>& contact) {
    curGuidePos_ = pos;
    bool moved = serialGuidePos_.size() != pos.size();   // 0.05 mm against the last step, so slow drift counts too
    for (size_t i = 0; i < pos.size() && !moved; ++i) {
        const glm::vec3 d = pos[i] - serialGuidePos_[i];
        moved = glm::dot(d, d) > 2.5e-9f;
    }
    if (moved) { serialGuidePos_ = pos; ++contentSerial_; }
    tboStage_.assign(pos.size() * 8 + 8, 0.0f);
    for (size_t i = 0; i < pos.size(); ++i) {
        float* o = &tboStage_[i * 8];
        o[0] = pos[i].x; o[1] = pos[i].y; o[2] = pos[i].z; o[3] = i < contact.size() ? contact[i].w : 0.0f;
        o[4] = frames[i].x; o[5] = frames[i].y; o[6] = frames[i].z; o[7] = frames[i].w;
    }
    glBindBuffer(GL_TEXTURE_BUFFER, guideTbo_);
    const GLsizeiptr tboBytes = GLsizeiptr(tboStage_.size() * 4);
    const GLsizeiptr tboBucket = std::max<GLsizeiptr>(1048576, ((tboBytes + 262143) / 262144) * 262144);
    glBufferData(GL_TEXTURE_BUFFER, tboBucket, nullptr, GL_STREAM_DRAW);
    glBufferSubData(GL_TEXTURE_BUFFER, 0, tboBytes, tboStage_.data());
    glBindTexture(GL_TEXTURE_BUFFER, guideTex_);
    glTexBuffer(GL_TEXTURE_BUFFER, GL_RGBA32F, guideTbo_);
    glBindTexture(GL_TEXTURE_BUFFER, 0);
    glBindBuffer(GL_TEXTURE_BUFFER, 0);
}

void FBHairRenderer::updateLightVolume(const std::vector<glm::vec3>& gp, const glm::vec3& keyDir, const glm::vec3& rimDir) {
    computeLightVolume(gp, keyDir, rimDir);
    uploadLightVolume();
}

void FBHairRenderer::uploadLightVolume() {
    if (volN_ <= 0) return;
    volMin_ = volMinPending_; volMax_ = volMaxPending_;
    uint64_t vh = 1469598103934665603ull;
    for (size_t i = 0; i + 8 <= volBytes_.size(); i += 8) { uint64_t w; std::memcpy(&w, &volBytes_[i], 8); vh = (vh ^ w) * 1099511628211ull; }
    if (vh != serialVolHash_) { serialVolHash_ = vh; ++contentSerial_; }
    const int dst = (volAllocN_[0] == 0) ? 0 : (1 - volPing_);
    glBindTexture(GL_TEXTURE_3D, volTex_[dst]);
    if (volAllocN_[dst] == volN_) {
        glTexSubImage3D(GL_TEXTURE_3D, 0, 0, 0, 0, volN_, volN_, volN_, GL_RGBA, GL_UNSIGNED_BYTE, volBytes_.data());
    } else {
        glTexImage3D(GL_TEXTURE_3D, 0, GL_RGBA8, volN_, volN_, volN_, 0, GL_RGBA, GL_UNSIGNED_BYTE, volBytes_.data());
        volAllocN_[dst] = volN_;
    }
    glBindTexture(GL_TEXTURE_3D, 0);
    volPing_ = dst;
}

void FBHairRenderer::computeLightVolume(const std::vector<glm::vec3>& gp, const glm::vec3& keyDir, const glm::vec3& rimDir) {
    auto t0 = std::chrono::high_resolution_clock::now();
    const int N = 32;
    glm::vec3 mn(1e9f), mx(-1e9f);
    for (const auto& p : gp) { mn = glm::min(mn, p); mx = glm::max(mx, p); }
    mn -= glm::vec3(0.03f); mx += glm::vec3(0.03f);
    volMinPending_ = mn; volMaxPending_ = mx; volN_ = N;
    glm::vec3 ext = mx - mn, cell = ext / float(N - 1);
    density_.assign(size_t(N) * N * N, 0.0f);
    auto at = [&](int x, int y, int z) -> float& { return density_[(size_t(z) * N + y) * N + x]; };
    for (size_t i = 0; i < gp.size(); ++i) {
        float w = guideWeight_.empty() ? 1.0f : guideWeight_[i];
        if (w <= 0.0f) continue;
        glm::vec3 f = (gp[i] - mn) / cell;
        glm::ivec3 b = glm::clamp(glm::ivec3(glm::floor(f)), glm::ivec3(0), glm::ivec3(N - 2));
        glm::vec3 t = glm::clamp(f - glm::vec3(b), 0.0f, 1.0f);
        for (int dz = 0; dz < 2; ++dz) for (int dy = 0; dy < 2; ++dy) for (int dx = 0; dx < 2; ++dx) {
            float ww = (dx ? t.x : 1 - t.x) * (dy ? t.y : 1 - t.y) * (dz ? t.z : 1 - t.z);
            at(b.x + dx, b.y + dy, b.z + dz) += w * ww;
        }
    }
    float invCellVol = 1.0f / std::max(1e-6f, cell.x * cell.y * cell.z * 1e6f);
    for (float& d : density_) d *= invCellVol;

    std::vector<float> sm;
    separableBoxBlur3D(density_, blurTmpA_, blurTmpB_, sm, N, 1, 1.0f);
    density_.swap(sm);

    std::vector<float> occ;
    occ.reserve(4096);
    for (float d : density_) if (d > 0.01f) occ.push_back(d);
    float ref = 1.0f;
    if (!occ.empty()) {
        std::nth_element(occ.begin(), occ.begin() + occ.size() * 9 / 10, occ.end());
        ref = std::max(1e-3f, occ[occ.size() * 9 / 10]);
    }
    const float invRef = 1.0f / ref;
    const float kappa = 2.6f;
    for (float& d : density_) d = std::min(d, 1.4f * ref);

    separableBoxBlur3D(density_, blurTmpA_, blurTmpB_, wide_, N, 2, invRef);

    volBytes_.resize(size_t(N) * N * N * 4);
    glm::vec3 invCell = 1.0f / glm::max(cell, glm::vec3(1e-6f));
    auto nearestD = [&](const glm::vec3& q) {
        glm::ivec3 c = glm::ivec3((q - mn) * invCell + 0.5f);
        if (c.x < 0 || c.y < 0 || c.z < 0 || c.x >= N || c.y >= N || c.z >= N) return -1.0f;
        return density_[(size_t(c.z) * N + c.y) * N + c.x] * invRef;
    };
    float step = glm::length(cell) * 1.05f;
    glm::vec3 kd = glm::normalize(keyDir), rd = glm::normalize(rimDir);
    auto fastExp = [](float z) -> float {
        float zc = std::clamp(z, 0.0f, 16.0f);
        float t = 1.0f + zc * 0.0625f;
        t *= t; t *= t; t *= t; t *= t;
        return 1.0f / t;
    };
    // Voxels are independent (each marches the finished density field and writes its own 4 bytes), so the slices run in
    // parallel; the result is identical to the serial loop. This runs on the render thread whenever the head moves with
    // physics off (body animation), ~2.8 ms serial on the i7-6700HQ.
    #pragma omp parallel for schedule(static)
    for (int z = 0; z < N; ++z) for (int y = 0; y < N; ++y) for (int x = 0; x < N; ++x) {
        size_t i = (size_t(z) * N + y) * N + x;
        // Exact 7x7x7 (R=3 cells ~ 4 cm) support early-out: no hair vertex (+0.8 cell outward + 0.5 trilinear) can ever sample this voxel!
        if (wide_[i] <= 1e-5f) {
            volBytes_[i * 4 + 0] = 255;
            volBytes_[i * 4 + 1] = 255;
            volBytes_[i * 4 + 2] = 255;
            volBytes_[i * 4 + 3] = 0;
            continue;
        }
        glm::vec3 p = mn + glm::vec3(x, y, z) * cell;
        auto march = [&](const glm::vec3& d) {
            float tau = 0.0f;
            glm::vec3 q = p + d * (step * 0.75f);
            for (int s2 = 0; s2 < 30; ++s2) {
                float dd = nearestD(q);
                if (dd < 0.0f || tau > 4.5f) break;
                tau += dd * (kappa * 0.6f);
                q += d * step;
            }
            return fastExp(tau);
        };
        float tk = march(kd), tr = march(rd);
        float ao = fastExp(wide_[i] * 1.6f);
        float dens = glm::clamp(density_[i] * invRef, 0.0f, 1.0f);
        volBytes_[i * 4 + 0] = uint8_t(glm::clamp(tk, 0.0f, 1.0f) * 255.0f);
        volBytes_[i * 4 + 1] = uint8_t(glm::clamp(tr, 0.0f, 1.0f) * 255.0f);
        volBytes_[i * 4 + 2] = uint8_t(glm::clamp(ao, 0.0f, 1.0f) * 255.0f);
        volBytes_[i * 4 + 3] = uint8_t(dens * 255.0f);
    }
    lastStats.volumeMs = std::chrono::duration<double, std::milli>(std::chrono::high_resolution_clock::now() - t0).count();
}

void FBHairRenderer::bindLightVolume(GLuint unit) const {
    glActiveTexture(GL_TEXTURE0 + unit);
    glBindTexture(GL_TEXTURE_3D, volTex_[volPing_]);
    glActiveTexture(GL_TEXTURE0);
}

uint32_t FBHairRenderer::strandsDrawn(int gi, uint32_t count, float f) {
    if (f >= 1.0f) return count;
    uint32_t h = uint32_t(gi) * 2654435761u; h ^= h >> 15; h *= 2246822519u; h ^= h >> 13;
    float dither = float(h & 0xffffu) / 65536.0f;
    return std::clamp(uint32_t(std::floor(float(count) * f + dither)), 1u, count);
}

float FBHairRenderer::effectiveLodFraction(bool activeUseLines) const {
    if (indexBudget == 0) return lodFraction;
    const auto& st = activeUseLines ? (pointStride == 2 ? lineIdxStart2_ : lineIdxStart_)
                                    : (pointStride == 2 ? strandIdxStart2_ : strandIdxStart_);
    if (st.size() < 2 || st.back() <= st.front() || guideStrandBegin_.empty()) return lodFraction;
    auto drawnAt = [&](float f) {
        uint64_t n = 0;
        for (size_t gi = 0; gi + 1 < guideStrandBegin_.size(); ++gi) {
            uint32_t b = guideStrandBegin_[gi], e = guideStrandBegin_[gi + 1];
            if (e <= b) continue;
            n += st[b + strandsDrawn(int(gi), e - b, f)] - st[b];
        }
        return n;
    };
    if (drawnAt(lodFraction) <= indexBudget) return lodFraction;
    float lo = 0.0f, hi = lodFraction;
    for (int it = 0; it < 18; ++it) {
        float mid = 0.5f * (lo + hi);
        if (drawnAt(mid) <= indexBudget) lo = mid; else hi = mid;
    }
    return std::max(lo, 0.02f);
}

void FBHairRenderer::draw(const glm::mat4& view, const glm::mat4& proj, const glm::vec3& camPos, const glm::vec2& viewport,
                          const glm::mat4& headModel, const FBHairLights& L) {
    if (!loaded_) return;
    {   // display mapping (cc_lighting.glsl ccToneMap): every hair program carries uToneMapLegacy. Uniform values persist
        // per program, so one set per frame covers every pass below (and a shader hot-reload is picked up next frame).
        const int legacy = cc::rendering::features().colour.toneMap == 0 ? 1 : 0;
        for (Shader* sh : {strandSh_.get(), strandLineSh_.get(), strandLineTfSh_.get(), lockSh_.get(), scalpSh_.get(),
                           volSh_.get(), shellSh_.get(), volCompSh_.get(), cardSh_.get()}) {
            if (!sh || !sh->id()) continue;
            const GLint loc = glGetUniformLocation(sh->id(), "uToneMapLegacy");
            if (loc < 0) continue;
            glUseProgram(sh->id());
            glUniform1i(loc, legacy);
        }
    }
    auto t0 = std::chrono::high_resolution_clock::now();
    static const int lockEnv = std::getenv("FBH_LOCKS") ? std::atoi(std::getenv("FBH_LOCKS")) : -1;
    static const bool noStrandEnv = std::getenv("FBH_NO_STRANDS") != nullptr;
    const bool locksOn = ((lockEnv >= 0) ? (lockEnv != 0) : drawLocks) && lockIndexCount_ > 0 && !noStrandEnv;
    // P7: lock ribbons are paid for out of the line-index budget (same vertex-bound frontier)
    {
        static const float lsEnv = std::getenv("FBH_LOCK_SHARE") ? float(std::atof(std::getenv("FBH_LOCK_SHARE"))) : -1.0f;
        const uint32_t share = (locksOn && autoBudget) ? uint32_t(lsEnv >= 0.0f ? lsEnv : float(lockShareStyle_)) : 0u;
        if (share != lineShareApplied_) {
            const int64_t d = int64_t(share) - int64_t(lineShareApplied_);
            indexBudget = uint32_t(std::max<int64_t>(1000, int64_t(indexBudget) - d));
            if (pendingBudget_) pendingBudget_ = uint32_t(std::max<int64_t>(1000, int64_t(pendingBudget_) - d));
            lineShareApplied_ = share;
            sortCacheValid_ = false;
        }
    }
    const uint32_t bMin = budgetMin > lineShareApplied_ + 1000u ? budgetMin - lineShareApplied_ : 1000u;
    const uint32_t bMax = budgetMax > lineShareApplied_ + 1000u ? budgetMax - lineShareApplied_ : 1000u;
    if (autoBudget && indexBudget > 0) {
        if (lastDraw_.time_since_epoch().count() != 0) {
            float ms = std::chrono::duration<float, std::milli>(t0 - lastDraw_).count();
            if (ms < 250.0f) { framePeriods_.push_back(ms); frameHistory_.push_back(ms); }
            if (frameHistory_.size() > 120) frameHistory_.pop_front();
        }
        if (framePeriods_.size() >= 20) {
            std::vector<float> h(frameHistory_.begin(), frameHistory_.end());
            size_t k = std::min(h.size() - 1, size_t(float(h.size()) * 0.99f));
            std::nth_element(h.begin(), h.begin() + long(k), h.end());
            float tail = h[k];
            if (pendingBudget_ == 0) pendingBudget_ = indexBudget;
            if (tail > tailTargetMs || tail < tailTargetMs - 3.0f) {
                // grow up to 15% a step while the tail is under half the target (a fast GPU reaches its level in
                // seconds), 3% near it; shrinking is unchanged
                const float up = tail < 0.5f * tailTargetMs ? 1.15f : 1.03f;
                float step = glm::clamp(1.0f + 0.6f * (tailTargetMs - 1.5f - tail) / tail, 0.93f, up);
                pendingBudget_ = std::clamp(uint32_t(float(pendingBudget_) * step), bMin, bMax);
            }
            framePeriods_.clear();
        }
    }
    lastDraw_ = t0;
    glm::mat4 vp = proj * view;
    glm::mat4 headInvModel = glm::inverse(headModel);

    // Camera proximity check: at portrait distance (>=42 cm), compact 1-vertex-per-point Multi-Fiber Sheaf GL_LINES
    // runs at 35-43 FPS with 100% Early-Z; in close-ups (<42 cm, e.g. hairline/bangs/curl macro inspection), automatically
    // upgrade to perspective-exact GL_TRIANGLE_STRIP Multi-Fiber Sheaf Ribbons (unbounded pixel width, zero joint gaps!).
    float pxPerMHead = 1.0f;
    {
        glm::vec3 headC = volMin_ * 0.5f + volMax_ * 0.5f;
        float dist = std::max(0.05f, glm::length(camPos - headC));
        pxPerMHead = 0.5f * viewport.y * proj[1][1] / dist;
    }
    const bool closeUpRibbonUpgrade = useLines && (pxPerMHead * 0.0020f > 5.8f) && (std::getenv("FBH_NO_CLOSEUP_RIBBON") == nullptr);
    const bool activeUseLines = useLines && !closeUpRibbonUpgrade;

    {
        glm::vec3 vd = glm::normalize(glm::mat3(headInvModel) * glm::vec3(glm::inverse(view)[2]));
        bool resortDue = !sortCacheValid_ || (sortClumps && glm::dot(vd, cachedLocalViewDir_) <= resortCos_);
        ++framesSinceBudgetApply_;
        if (autoBudget && pendingBudget_ != 0 && pendingBudget_ != indexBudget && (resortDue || framesSinceBudgetApply_ >= 60)) {
            indexBudget = pendingBudget_;
            framesSinceBudgetApply_ = 0;
        }
        if (!autoBudget) pendingBudget_ = 0;
    }
    if (lodCacheKey_ != glm::ivec4(int(indexBudget), activeUseLines ? 1 : 0, pointStride, int(lodFraction * 1e4f)) || !sortCacheValid_) {
        lodCacheKey_ = glm::ivec4(int(indexBudget), activeUseLines ? 1 : 0, pointStride, int(lodFraction * 1e4f));
        lodCached_ = effectiveLodFraction(activeUseLines);
    }
    const float lodF = lodCached_;
    const float tiltRad = glm::radians(cuticleTiltDeg);

    bindLightVolume(5);
    glEnable(GL_BLEND);
    glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);

    static const bool noScalpEnv = std::getenv("FBH_NO_SCALP") != nullptr;
    if (drawScalpBase && !noScalpEnv && scalpIndexCount_ > 0) {
        scalpSh_->use();
        glUniformMatrix4fv(scLoc_.uView, 1, GL_FALSE, glm::value_ptr(view));
        glUniformMatrix4fv(scLoc_.uProj, 1, GL_FALSE, glm::value_ptr(proj));
        glUniformMatrix4fv(scLoc_.uVP, 1, GL_FALSE, glm::value_ptr(vp));
        glUniformMatrix4fv(scLoc_.uModel, 1, GL_FALSE, glm::value_ptr(headModel));
        glUniform3fv(scLoc_.uCamPos, 1, glm::value_ptr(camPos));
        glUniform3fv(scLoc_.uKeyDir, 1, glm::value_ptr(L.keyDir));
        glUniform3fv(scLoc_.uKeyColor, 1, glm::value_ptr(L.keyColor));
        glUniform3fv(scLoc_.uFillDir, 1, glm::value_ptr(L.fillDir));
        glUniform3fv(scLoc_.uFillColor, 1, glm::value_ptr(L.fillColor));
        glUniform3fv(scLoc_.uRimDir, 1, glm::value_ptr(L.rimDir));
        glUniform3fv(scLoc_.uRimColor, 1, glm::value_ptr(L.rimColor));
        glUniform1f(scLoc_.uAmbient, L.ambient);
        glUniform3fv(scLoc_.uVolMin, 1, glm::value_ptr(volMin_));
        glUniform3fv(scLoc_.uVolMax, 1, glm::value_ptr(volMax_));
        glUniform1f(scLoc_.uShadowStrength, shadowStrength);
        glUniform1f(scLoc_.uSpecScale, specularScale);
        glUniform1f(scLoc_.uTilt, tiltRad);
        glUniform1f(scLoc_.uRough, roughness);
        glUniform3fv(scLoc_.uSigma, 1, glm::value_ptr(baseSigma_));
        glUniform1i(scLoc_.uLightVol, 5);
        {
            auto ef = [](const char* k, float d) { const char* e = std::getenv(k); return e ? float(std::atof(e)) : d; };
            static const float hlIn = ef("FBH_HL_INNER", hairlineInnerM), hlOut = ef("FBH_HL_OUTER", hairlineOuterM),
                               hlJit = ef("FBH_HL_JITTER", hairlineJitterM), colF = ef("FBH_HL_COLF", scalpColFreq),
                               segF = ef("FBH_HL_SEGF", scalpSegFreq), str = ef("FBH_HL_STRIATE", scalpStriate);
            glUniform3fv(scLoc_.uPart, 1, glm::value_ptr(partLine)); glUniform1f(scLoc_.uHlInner, hlIn); glUniform1f(scLoc_.uHlOuter, hlOut); glUniform1f(scLoc_.uHlJitter, hlJit);
            glUniform1f(scLoc_.uColFreq, colF); glUniform1f(scLoc_.uSegFreq, segF); glUniform1f(scLoc_.uStriate, str);
        }
        {   // P11 X104: sky sheen on the base (FBH_SCALP_SHEEN=0: P10 base)
            static const char* se = std::getenv("FBH_SCALP_SHEEN");
            static const float envSpecE = std::getenv("FBH_ENV_SPEC") ? float(std::atof(std::getenv("FBH_ENV_SPEC"))) : -1.0f;
            const bool on = se ? std::atoi(se) != 0 : true;
            glm::vec3 hc = glm::vec3(headModel * glm::vec4(0.5f * (headUnionMin_ + headUnionMax_), 1.0f));
            glm::vec3 vc = camPos - hc;
            vc = glm::length(vc) > 1e-5f ? glm::normalize(vc) : glm::vec3(0.0f, 0.0f, 1.0f);
            glm::vec3 skyH = glm::normalize(vc + glm::vec3(0.0f, 1.0f, 0.0f) + glm::vec3(0.0f, 1e-4f, 0.0f));
            glUniform1f(glGetUniformLocation(scalpSh_->id(), "uEnvSpec"), on ? (envSpecE >= 0.0f ? envSpecE : envSpecular) : 0.0f);
            glUniform3fv(glGetUniformLocation(scalpSh_->id(), "uSkyH"), 1, glm::value_ptr(skyH));
            static const float wE = std::getenv("FBH_SCALP_SHEEN_W") ? float(std::atof(std::getenv("FBH_SCALP_SHEEN_W"))) : -1.0f;
            glUniform1f(glGetUniformLocation(scalpSh_->id(), "uScalpSheen"), wE >= 0.0f ? wE : scalpSheenWeight);
        }
        if (scLoc_.uDepthOnly >= 0) glUniform1i(scLoc_.uDepthOnly, 0);
        // Keep depth writes OFF for blended scalp base & cull backfaces so back-of-skull triangles never shade twice!
        glDepthMask(GL_FALSE);
        glEnable(GL_CULL_FACE);
        glCullFace(GL_BACK);
        glBindVertexArray(scalpVao_);
        glDrawElements(GL_TRIANGLES, GLsizei(scalpIndexCount_), GL_UNSIGNED_INT, nullptr);
        fbprof::mark("hair_scalp");
        glDisable(GL_CULL_FACE);
    }
    scalpPrepassDone_ = false;

    // Phase 3 hair-mass volume: under the strands, fragment-only, rays stop at the skin (head SDF)
    static const int volEnv = std::getenv("FBH_HAIRVOL") ? std::atoi(std::getenv("FBH_HAIRVOL")) : -1;
    const bool volOn = (volEnv >= 0) ? (volEnv != 0) : drawHairVolume;
    // wavy-or-curlier styles only (P3 X37, P5 X43): on sleek/straight styles the 32^3 density (~1 cm cells) is
    // coarser than the silhouette and reads as a dark halo or a blob where hair rests on the shoulders
    const bool volStyleOk = ((styleCurl_ >= volMinCurl && !allTied) || volEnv == 2) && (!manualGroom_ || manualHairVolume || volEnv == 2);
    lastStats.hairVolume = volOn && volStyleOk;
    if (volOn && volStyleOk && volN_ > 0 && volSh_ && (activeUseLines || !hairVolumeLinesOnly)) {
        static const float dsEnv = std::getenv("FBH_HAIRVOL_DENS") ? float(std::atof(std::getenv("FBH_HAIRVOL_DENS"))) : -1.0f;
        static const float loEnv = std::getenv("FBH_HAIRVOL_LO") ? float(std::atof(std::getenv("FBH_HAIRVOL_LO"))) : -1.0f;
        volSh_->use();
        glUniformMatrix4fv(volLoc_.uVP, 1, GL_FALSE, glm::value_ptr(vp));
        glUniform3fv(volLoc_.uCamPos, 1, glm::value_ptr(camPos));
        glUniform3fv(volLoc_.uVolMin, 1, glm::value_ptr(volMin_));
        glUniform3fv(volLoc_.uVolMax, 1, glm::value_ptr(volMax_));
        glUniform1i(volLoc_.uLightVol, 5);
        glUniform1i(volLoc_.uHeadSdfVol, 7);
        glUniformMatrix4fv(volLoc_.uHeadInvModel, 1, GL_FALSE, glm::value_ptr(headInvModel));
        glUniform3fv(volLoc_.uHeadUnionMin, 1, glm::value_ptr(headUnionMin_));
        glUniform3fv(volLoc_.uHeadUnionMax, 1, glm::value_ptr(headUnionMax_));
        glUniform1f(volLoc_.uVolScale, float(fbh::HeadModel::kUnionVolN - 1) / float(fbh::HeadModel::kUnionVolN));
        glUniform1f(volLoc_.uVolOff, 0.5f / float(fbh::HeadModel::kUnionVolN));
        glUniform1f(volLoc_.uSdfSpan, fbh::HeadModel::kSdfTexSpan);
        glUniform1f(volLoc_.uSdfBias, fbh::HeadModel::kSdfTexBias);
        glUniform3fv(volLoc_.uKeyColor, 1, glm::value_ptr(L.keyColor));
        glUniform3fv(volLoc_.uFillColor, 1, glm::value_ptr(L.fillColor));
        glUniform1f(volLoc_.uAmbient, L.ambient);
        glUniform3fv(volLoc_.uSigma, 1, glm::value_ptr(baseSigma_));
        glUniform1f(volLoc_.uDensityScale, dsEnv >= 0.0f ? dsEnv : volDensityScale);
        glUniform1f(volLoc_.uDensityLo, loEnv >= 0.0f ? loEnv : volDensityLo);
        glUniform1f(volLoc_.uLockFreq, volLockFreq);
        glUniform1f(volLoc_.uOpacityMax, volOpacityMax);
        glActiveTexture(GL_TEXTURE7);
        glBindTexture(GL_TEXTURE_3D, headSdfTex_);
        glActiveTexture(GL_TEXTURE0);
        GLboolean depthOn = glIsEnabled(GL_DEPTH_TEST);
        GLint prevFbo = 0, prevVp[4];
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &prevFbo);
        glGetIntegerv(GL_VIEWPORT, prevVp);
        static const int divEnv = std::getenv("FBH_HAIRVOL_DIV") ? std::atoi(std::getenv("FBH_HAIRVOL_DIV")) : 0;
        const int div = std::max(1, divEnv > 0 ? divEnv : volResDivisor);
        const int w = std::max(1, prevVp[2] / div), hgt = std::max(1, prevVp[3] / div);
        if (w != volFboW_ || hgt != volFboH_ || !volFbo_) {
            if (!volFbo_) { glGenFramebuffers(1, &volFbo_); glGenTextures(1, &volColTex_); glGenTextures(1, &volDepthTex_); }
            glBindTexture(GL_TEXTURE_2D, volDepthTex_);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_R32F, w, hgt, 0, GL_RED, GL_FLOAT, nullptr);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glBindTexture(GL_TEXTURE_2D, volColTex_);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, hgt, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glBindFramebuffer(GL_FRAMEBUFFER, volFbo_);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, volColTex_, 0);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_TEXTURE_2D, volDepthTex_, 0);
            const GLenum bufs[2] = {GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1};
            glDrawBuffers(2, bufs);
            volFboW_ = w; volFboH_ = hgt;
        }
        // screen rectangle of the volume box (both passes are scissored to it; the composite into the 4x MSAA
        // target is bandwidth-bound, so empty screen must not be touched)
        glm::vec2 smin(1e9f), smax(-1e9f);
        bool behind = false;
        for (int k = 0; k < 8; ++k) {
            glm::vec3 cpt((k & 1) ? volMax_.x : volMin_.x, (k & 2) ? volMax_.y : volMin_.y, (k & 4) ? volMax_.z : volMin_.z);
            glm::vec4 cl = vp * glm::vec4(cpt, 1.0f);
            if (cl.w <= 1e-4f) { behind = true; break; }
            glm::vec2 nd = glm::vec2(cl) / cl.w;
            smin = glm::min(smin, nd); smax = glm::max(smax, nd);
        }
        if (behind) { smin = glm::vec2(-1.0f); smax = glm::vec2(1.0f); }
        smin = glm::clamp(smin, glm::vec2(-1.0f), glm::vec2(1.0f));
        smax = glm::clamp(smax, glm::vec2(-1.0f), glm::vec2(1.0f));
        auto toPx = [](float n, int size) { return (n * 0.5f + 0.5f) * float(size); };
        const int lx0 = std::max(0, int(std::floor(toPx(smin.x, w))) - 1), ly0 = std::max(0, int(std::floor(toPx(smin.y, hgt))) - 1);
        const int lx1 = std::min(w, int(std::ceil(toPx(smax.x, w))) + 1), ly1 = std::min(hgt, int(std::ceil(toPx(smax.y, hgt))) + 1);
        glBindFramebuffer(GL_FRAMEBUFFER, volFbo_);
        glViewport(0, 0, w, hgt);
        // clear the WHOLE low-res target (tiny): bilinear composite at the scissor edge must never read stale texels
        glDisable(GL_SCISSOR_TEST);
        const GLfloat clr0[4] = {0, 0, 0, 0}, clr1[4] = {1, 1, 1, 1};
        glClearBufferfv(GL_COLOR, 0, clr0);
        glClearBufferfv(GL_COLOR, 1, clr1);   // far: no hair
        glEnable(GL_SCISSOR_TEST);
        glScissor(lx0, ly0, std::max(0, lx1 - lx0), std::max(0, ly1 - ly0));
        glDepthMask(GL_FALSE);
        glDisable(GL_DEPTH_TEST);      // the head occludes through SDF ray termination
        glDisable(GL_BLEND);
        glEnable(GL_CULL_FACE);
        glCullFace(GL_FRONT);          // back faces: correct with the camera inside the box
        glBindVertexArray(cubeVao_);
        glDrawElements(GL_TRIANGLES, 36, GL_UNSIGNED_INT, nullptr);
        fbprof::mark("hair_volume_march");
        glDisable(GL_CULL_FACE);
        glCullFace(GL_BACK);
        // composite (premultiplied) at full resolution (restore BOTH draw & read FBO so glReadPixels reads main buffer)
        glBindFramebuffer(GL_FRAMEBUFFER, GLuint(prevFbo));
        glViewport(prevVp[0], prevVp[1], prevVp[2], prevVp[3]);
        {
            const int fx0 = prevVp[0] + lx0 * div, fy0 = prevVp[1] + ly0 * div;
            glScissor(fx0, fy0, std::max(0, (lx1 - lx0) * div), std::max(0, (ly1 - ly0) * div));
        }
        glEnable(GL_BLEND);
        glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
        // the mass carries its own depth, so the body (and anything else opaque) occludes hair behind it.
        // The march only stops at the head SDF; without this the back hair painted over the chest.
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_LEQUAL);
        glDepthMask(GL_FALSE);
        volCompSh_->use();
        glUniform1i(glGetUniformLocation(volCompSh_->id(), "uVolTex"), 6);
        glUniform1i(glGetUniformLocation(volCompSh_->id(), "uVolDepth"), 8);
        glUniformMatrix4fv(glGetUniformLocation(volCompSh_->id(), "uInvVP"), 1, GL_FALSE, glm::value_ptr(glm::inverse(vp)));
        glUniformMatrix4fv(glGetUniformLocation(volCompSh_->id(), "uHeadInv"), 1, GL_FALSE, glm::value_ptr(headInvModel));   // the curls stay on the head
        glActiveTexture(GL_TEXTURE6);
        glBindTexture(GL_TEXTURE_2D, volColTex_);
        glActiveTexture(GL_TEXTURE8);
        glBindTexture(GL_TEXTURE_2D, volDepthTex_);
        glActiveTexture(GL_TEXTURE0);
        glBindVertexArray(emptyVao_);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glDepthFunc(GL_LESS);
        glDisable(GL_DEPTH_TEST);
        fbprof::mark("hair_volume_composite");
        glDisable(GL_SCISSOR_TEST);
        if (depthOn) glEnable(GL_DEPTH_TEST);
    }

    // Phase 6 hair cards (non-volume styles), under the strands, depth-tested against the head
    static const int cardEnv = std::getenv("FBH_CARDS") ? std::atoi(std::getenv("FBH_CARDS")) : -1;
    static const float cardOpEnv = std::getenv("FBH_CARD_OPACITY") ? float(std::atof(std::getenv("FBH_CARD_OPACITY"))) : -1.0f;
    const bool cardsOn = ((cardEnv >= 0) ? (cardEnv != 0) : drawCards) && (styleCurl_ < volMinCurl || cardEnv == 2) && cardIndexCount_ > 0;
    lastStats.hairCards = cardsOn && cardIndexCount_ > 0;
    if (cardsOn && cardIndexCount_ > 0 && cardSh_) {
        cardSh_->use();
        GLuint cp = cardSh_->id();
        auto CL = [&](const char* n) { return glGetUniformLocation(cp, n); };
        static GLint lc[14] = {-2};
        if (lc[0] == -2) {
            const char* names[14] = {"uGuides", "uVP", "uM", "uCamPos", "uKeyDir", "uKeyColor", "uFillDir", "uFillColor",
                                     "uAmbient", "uSigma", "uLightVol", "uVolMin", "uVolMax", "uShadowStrength"};
            for (int i = 0; i < 14; ++i) lc[i] = CL(names[i]);
        }
        glUniform1i(lc[0], 4);
        glUniformMatrix4fv(lc[1], 1, GL_FALSE, glm::value_ptr(vp));
        glUniform1i(lc[2], M_);
        glUniform3fv(lc[3], 1, glm::value_ptr(camPos));
        glUniform3fv(lc[4], 1, glm::value_ptr(L.keyDir));
        glUniform3fv(lc[5], 1, glm::value_ptr(L.keyColor));
        glUniform3fv(lc[6], 1, glm::value_ptr(L.fillDir));
        glUniform3fv(lc[7], 1, glm::value_ptr(L.fillColor));
        glUniform1f(lc[8], L.ambient);
        glUniform3fv(lc[9], 1, glm::value_ptr(baseSigma_));
        glUniform1i(lc[10], 5);
        glUniform3fv(lc[11], 1, glm::value_ptr(volMin_));
        glUniform3fv(lc[12], 1, glm::value_ptr(volMax_));
        glUniform1f(lc[13], shadowStrength);
        glUniform1f(CL("uOpacity"), cardOpEnv >= 0.0f ? cardOpEnv : cardOpacity);
        glUniform1f(CL("uFibreFreq"), cardFibreFreq);
        static const float specEnv = std::getenv("FBH_CARD_SPEC") ? float(std::atof(std::getenv("FBH_CARD_SPEC"))) : -1.0f;
        glUniform1f(CL("uSpecK"), specEnv >= 0.0f ? specEnv : cardSpecK);
        glActiveTexture(GL_TEXTURE4);
        glBindTexture(GL_TEXTURE_BUFFER, guideTex_);
        glActiveTexture(GL_TEXTURE0);
        glDepthMask(GL_FALSE);
        glEnable(GL_DEPTH_TEST);
        glEnable(GL_BLEND);
        glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
        glDisable(GL_CULL_FACE);
        glBindVertexArray(cardVao_);
        glDrawElements(GL_TRIANGLES, cardIndexCount_, GL_UNSIGNED_INT, nullptr);
        fbprof::mark("hair_cards");
    }

    glm::vec3 vdirWorld = glm::vec3(glm::inverse(view)[2]);
    glm::vec3 localViewDir = glm::normalize(glm::mat3(headInvModel) * vdirWorld);
    bool canReuse = sortCacheValid_ &&
                    (cachedUseLines_ == activeUseLines) &&
                    (cachedPointStride_ == pointStride) &&
                    (cachedSortClumps_ == sortClumps) &&
                    (std::abs(cachedLodFraction_ - lodF) < 1e-5f) &&
                    (!sortClumps || glm::dot(localViewDir, cachedLocalViewDir_) > resortCos_);

    GLuint activeVao = activeUseLines ? (pointStride == 2 ? lineVao2_ : lineVao_) : vao_;
    const bool usePingLineEbo2 = activeUseLines && (pointStride == 2);
    if (!canReuse && usePingLineEbo2) lineEbo2Ping_ = 1 - lineEbo2Ping_;
    GLuint activeEbo = usePingLineEbo2 ? lineEbo2_[lineEbo2Ping_] : (activeUseLines ? lineEbo_ : ebo_);

    glBindVertexArray(activeVao);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, activeEbo);

    if (!canReuse) {
        int nG = nGuides_;
        order_.resize(nG);
        depth_.resize(nG);
        for (int g = 0; g < nG; ++g) {
            order_[g] = g;
            const glm::vec3& p = curGuidePos_[guideMidPoint_[g]];
            depth_[g] = glm::dot(p - camPos, -vdirWorld);
        }
        if (sortClumps) std::sort(order_.begin(), order_.end(), [&](int a, int b) { return depth_[a] > depth_[b]; });

        sortedIdx_.clear();
        sortedIdx_.reserve(size_t(indexBudget > 0 ? indexBudget + 4096u : 262144u));
        uint32_t drawnStr = 0, drawnIdx = 0;
        const auto& starts = activeUseLines ? (pointStride == 2 ? lineIdxStart2_ : lineIdxStart_)
                                            : (pointStride == 2 ? strandIdxStart2_ : strandIdxStart_);
        const auto& srcIdx = activeUseLines ? (pointStride == 2 ? cpuLineIdx2_ : cpuLineIdx_) : cpuRibbonIdx_;
        for (int g : order_) {
            uint32_t b = guideStrandBegin_[g], e = guideStrandBegin_[g + 1];
            if (e <= b) continue;
            uint32_t n = strandsDrawn(g, e - b, lodF);
            uint32_t i0 = starts[b], i1 = starts[b + n];
            sortedIdx_.insert(sortedIdx_.end(), srcIdx.begin() + i0, srcIdx.begin() + i1);
            drawnStr += n;
            drawnIdx += (i1 - i0);
        }
        // Orphan in exact power-of-two/1MB Mesa brw_bufmgr bucket (~1 MB in q0 vs 36 MB in Next8, zero GEM churn!)
        if (!sortedIdx_.empty()) {
            const GLsizeiptr idxBytes = GLsizeiptr(sortedIdx_.size() * 4);
            const GLsizeiptr bucketBytes = activeUseLines
                ? std::max<GLsizeiptr>(1048576, ((idxBytes + 262143) / 262144) * 262144)
                : ((idxBytes + 1048575) / 1048576) * 1048576;
            glBufferData(GL_ELEMENT_ARRAY_BUFFER, bucketBytes, nullptr, GL_STREAM_DRAW);
            glBufferSubData(GL_ELEMENT_ARRAY_BUFFER, 0, idxBytes, sortedIdx_.data());
        }

        cachedLocalViewDir_ = localViewDir;
        cachedLodFraction_ = lodF;
        cachedPointStride_ = pointStride;
        cachedUseLines_ = activeUseLines;
        cachedSortClumps_ = sortClumps;
        cachedDrawnStrands_ = drawnStr;
        cachedDrawnIdx_ = drawnIdx;
        sortCacheValid_ = true;
    }

    lastStats.cpuSortMs = std::chrono::duration<double, std::milli>(std::chrono::high_resolution_clock::now() - t0).count();
    lastStats.drawnStrands = cachedDrawnStrands_;
    lastStats.drawnVertices = cachedDrawnIdx_;
    lastStats.sortReused = canReuse;

    auto setStrandUniforms = [&](const StrandUniformLocs& sL, bool linesPath) {
    if (sL.uView >= 0) glUniformMatrix4fv(sL.uView, 1, GL_FALSE, glm::value_ptr(view));
    if (sL.uProj >= 0) glUniformMatrix4fv(sL.uProj, 1, GL_FALSE, glm::value_ptr(proj));
    glUniformMatrix4fv(sL.uVP, 1, GL_FALSE, glm::value_ptr(vp));
    glUniform3fv(sL.uCamPos, 1, glm::value_ptr(camPos));
    if (sL.uViewport >= 0) glUniform2fv(sL.uViewport, 1, glm::value_ptr(viewport));
    if (sL.uFocalY >= 0) glUniform1f(sL.uFocalY, 0.5f * viewport.y * proj[1][1]);
    glUniform3fv(sL.uKeyDir, 1, glm::value_ptr(L.keyDir));
    glUniform3fv(sL.uKeyColor, 1, glm::value_ptr(L.keyColor));
    glUniform3fv(sL.uFillDir, 1, glm::value_ptr(L.fillDir));
    glUniform3fv(sL.uFillColor, 1, glm::value_ptr(L.fillColor));
    glUniform3fv(sL.uRimDir, 1, glm::value_ptr(L.rimDir));
    glUniform3fv(sL.uRimColor, 1, glm::value_ptr(L.rimColor));
    glUniform1f(sL.uAmbient, L.ambient);
    glUniform3fv(sL.uVolMin, 1, glm::value_ptr(volMin_));
    glUniform3fv(sL.uVolMax, 1, glm::value_ptr(volMax_));
    if (sL.uVolInvSpan >= 0) {
        glm::vec3 vis = 1.0f / glm::max(volMax_ - volMin_, glm::vec3(1e-4f));
        glUniform3fv(sL.uVolInvSpan, 1, glm::value_ptr(vis));
    }
    glUniform1f(sL.uShadowStrength, shadowStrength);
    // line tier (q0): few 1-2 px strands cannot average their per-vertex highlights the way dense ribbons do,
    // so full-strength specular reads as discrete silver wires; scale it for the line path only
    static const float lineSpecEnv = std::getenv("FBH_LINE_SPEC") ? float(std::atof(std::getenv("FBH_LINE_SPEC"))) : -1.0f;
    // P7: coherent highlights (uSpecCoh) no longer read as silver wires on sleek styles, so they get a stronger,
    // banded sheen; curl/volume styles keep the P2 scale (stronger turned the curls silvery: X56)
    const bool sleek = styleCurl_ < volMinCurl;
    const float lineSpec = lineSpecEnv >= 0.0f ? lineSpecEnv : (sleek ? lineSpecScaleSleek : lineSpecScale);
    glUniform1f(sL.uSpecScale, combGloss * specularScale * (linesPath ? lineSpec : 1.0f));
    glUniform1f(sL.uTilt, tiltRad);
    glUniform1f(sL.uRough, roughness);
    glUniform3fv(sL.uHiSigma, 1, glm::value_ptr(hiSigma_));
    glUniform1f(sL.uTipLighten, tipLighten_);
    {
        static const float cohEnv = std::getenv("FBH_SPEC_COH") ? float(std::atof(std::getenv("FBH_SPEC_COH"))) : -1.0f;
        // tight coils: the lock tangent is radial at the silhouette, so a full blend lights the outer coils (X51)
        glUniform1f(sL.uSpecCoh, cohEnv >= 0.0f ? cohEnv : (sleek ? specCoherenceSleek : specCoherence * (styleCurl_ > 3.6f ? 0.5f : 1.0f)));
    }
    {
        static const float envSpecEnv = std::getenv("FBH_ENV_SPEC") ? float(std::atof(std::getenv("FBH_ENV_SPEC"))) : -1.0f;
        glUniform1f(sL.uEnvSpec, envSpecEnv >= 0.0f ? envSpecEnv : envSpecular * combGloss);
    }
    glUniform1i(sL.uLightVol, 5);
    glUniformMatrix4fv(sL.uHeadModel, 1, GL_FALSE, glm::value_ptr(headModel));
    glUniformMatrix4fv(sL.uHeadInvModel, 1, GL_FALSE, glm::value_ptr(headInvModel));
    glUniform3fv(sL.uHeadUnionMin, 1, glm::value_ptr(headUnionMin_));
    glUniform3fv(sL.uHeadUnionMax, 1, glm::value_ptr(headUnionMax_));
    if (sL.uHeadUnionInvExt >= 0) glUniform3fv(sL.uHeadUnionInvExt, 1, glm::value_ptr(headUnionInvExt_));
    glm::vec3 headCtrW = glm::vec3(headModel * glm::vec4(0.5f * (headUnionMin_ + headUnionMax_), 1.0f));
    glUniform3fv(sL.uHeadCtrW, 1, glm::value_ptr(headCtrW));
    glUniform1f(sL.uVolOutward, 0.8f * glm::dot((volMax_ - volMin_) / 31.0f, glm::vec3(1.0f / 3.0f)));
    glUniform1f(sL.uVolScale, float(fbh::HeadModel::kUnionVolN - 1) / float(fbh::HeadModel::kUnionVolN));
    glUniform1f(sL.uVolOff, 0.5f / float(fbh::HeadModel::kUnionVolN));
    glUniform1f(sL.uSdfSpan, fbh::HeadModel::kSdfTexSpan);
    glUniform1f(sL.uSdfBias, fbh::HeadModel::kSdfTexBias);
    glUniform1f(sL.uBodyTopY, bodyTopY_);
    glUniform1i(sL.uBodyCapCount, bodyCapCount_);
    if (sL.uSpineTop >= 0) glUniform4fv(sL.uSpineTop, 1, &spineTop_[0]);
    if (sL.uSpineUp >= 0) glUniform3fv(sL.uSpineUp, 1, &spineUp_[0]);
    if (sL.uClampCounts >= 0) glUniform4i(sL.uClampCounts, 2, 3, 4, 5);
    if (bodyCapCount_ > 0) {
        if (sL.uBodyCapA >= 0) glUniform4fv(sL.uBodyCapA, bodyCapCount_, &bodyCapA_[0].x);
        if (sL.uBodyCapB >= 0) glUniform4fv(sL.uBodyCapB, bodyCapCount_, &bodyCapB_[0].x);
    }
    glm::quat hq = glm::quat_cast(glm::mat3(headModel));
    if (sL.uHeadQ >= 0) glUniform4f(sL.uHeadQ, hq.x, hq.y, hq.z, hq.w);

    static int dbg = std::getenv("FBH_DEBUG_VS") ? std::atoi(std::getenv("FBH_DEBUG_VS")) : 0;
    glUniform1i(sL.uDebugMode, dbg);
    if (sL.uMinPx >= 0) glUniform1f(sL.uMinPx, minPixelWidth);
    glUniform1i(sL.uGuides, 4);
    glUniform1i(sL.uHeadSdfVol, 7);
    glUniform1i(sL.uEarVol, 8);
    glUniform3fv(sL.uEarMin, 2, glm::value_ptr(earMin_[0]));
    glUniform3fv(sL.uEarMax, 2, glm::value_ptr(earMax_[0]));
    if (sL.uEarInvExt >= 0) glUniform3fv(sL.uEarInvExt, 2, glm::value_ptr(earInvExt_[0]));
    if (sL.uEarN >= 0) glUniform3fv(sL.uEarN, 1, glm::value_ptr(earN_));
    if (sL.uEarInvN >= 0) glUniform3fv(sL.uEarInvN, 1, glm::value_ptr(earInvN_));
    glUniform1f(sL.uEarOn, earOn_);
    glUniform1f(sL.uHeadCx, headCx_);
    {
        glm::vec3 hc = glm::vec3(headModel * glm::vec4(0.5f * (headUnionMin_ + headUnionMax_), 1.0f));
        glm::vec3 vc = camPos - hc;
        vc = glm::length(vc) > 1e-5f ? glm::normalize(vc) : glm::vec3(0.0f, 0.0f, 1.0f);
        glm::vec3 skyH = glm::normalize(vc + glm::vec3(0.0f, 1.0f, 0.0f) + glm::vec3(0.0f, 1e-4f, 0.0f));
        glUniform3fv(sL.uSkyH, 1, glm::value_ptr(skyH));
    }
    };
    const float compWidthScale = widthScale / std::pow(std::max(0.02f, lodF), coverageExp_);

    glActiveTexture(GL_TEXTURE4);
    glBindTexture(GL_TEXTURE_BUFFER, guideTex_);
    glActiveTexture(GL_TEXTURE7);
    glBindTexture(GL_TEXTURE_3D, headSdfTex_);
    glActiveTexture(GL_TEXTURE8);
    glBindTexture(GL_TEXTURE_3D, earSdfTex_);
    glActiveTexture(GL_TEXTURE0);

    // P10 X80: opaque section shells of woven bundles and bun sections, before every fibre layer
    {
        static const int shellEnv = std::getenv("FBH_SHELLS") ? std::atoi(std::getenv("FBH_SHELLS")) : -1;
        const bool shellsOn = ((shellEnv >= 0) ? (shellEnv != 0) : drawShells) && shellIndexCount_ > 0 && !noStrandEnv;
        lastStats.hairShells = shellsOn;
        if (shellsOn) {
            shellSh_->use();
            setStrandUniforms(sShellLoc_, false);
            glUniform3fv(glGetUniformLocation(shellSh_->id(), "uSigma"), 1, glm::value_ptr(baseSigma_));
            auto ef = [](const char* k, float d) { const char* e = std::getenv(k); return e ? float(std::atof(e)) : d; };
            static const float stri = ef("FBH_SHELL_STRI", shellStriation), shn = ef("FBH_SHELL_SHEEN", shellSheen), ssp = ef("FBH_SHELL_SPEC", shellSpec);
            glUniform1f(glGetUniformLocation(shellSh_->id(), "uStriate"), stri);
            glUniform1f(glGetUniformLocation(shellSh_->id(), "uShellSheen"), shn);
            glUniform1f(glGetUniformLocation(shellSh_->id(), "uShellSpec"), ssp);
            glDepthMask(GL_TRUE);
            glBindVertexArray(shellVao_);
            glDrawElements(GL_TRIANGLES, GLsizei(shellIndexCount_), GL_UNSIGNED_INT, nullptr);
            fbprof::mark("hair_shells");
            // the strand pass draws with whatever strand VAO is bound (its sorted indices were uploaded into it above)
            glBindVertexArray(activeVao);
        }
    }
    glDepthMask(GL_FALSE);
    lastStats.hairLocks = locksOn;
    lastStats.earClamp = earOn_ > 0.5f;
    {
        // P9 X71: the hair was blended with no occlusion among its own fibres, so a braid's under-sections and back
        // half, a bun's inner turns and far-side hair all showed through the sections on top. The lock ribbons (a few
        // thousand vertices), narrowed and pushed back along the view ray, are drawn first as the opaque, shadowed
        // interior of the hair mass: fibres behind the outer layer fail the depth test, the surface fibres pass. (A
        // depth-only core let the skin show through sparse outer layers, e.g. the bob's lower rear.)
        static const float pushEnv = std::getenv("FBH_LOCK_DEPTH") ? float(std::atof(std::getenv("FBH_LOCK_DEPTH"))) : -1.0f;
        const float push = pushEnv >= 0.0f ? pushEnv : lockCoreDepthPush;
        // P9 X77: woven and coiled styles only. On loose hair the core bought nothing visible over P8 blending but
        // showed through sparse sleek layers up close as dark blotches (bun-style crown at 1536 px)
        // P10 X88: where section shells are drawn they are the occluder; the narrowed lock core added nothing visible
        // over them (and left a dark hole at the bun's centre) for ~3 FPS on these styles
        const bool coreOn = locksOn && push > 0.0f && styleWoven_ && !lastStats.hairShells;
        lastStats.hairLockCore = coreOn;
        if (coreOn) {
            lockSh_->use();
            setStrandUniforms(sLockLoc_, true);
            glUniform1f(sLockLoc_.uWidthScale, widthScale * lockWidthScale);
            glUniform1f(sLockLoc_.uRawWidthScale, widthScale * lockWidthScale);
            glUniform1f(glGetUniformLocation(lockSh_->id(), "uViewPush"), push);
            glUniform1f(glGetUniformLocation(lockSh_->id(), "uSleekLockFade"), 0.0f);
            static const float coreWEnv = std::getenv("FBH_LOCK_COREW") ? float(std::atof(std::getenv("FBH_LOCK_COREW"))) : -1.0f;
            glUniform1f(glGetUniformLocation(lockSh_->id(), "uCoreW"), coreWEnv > 0.0f ? coreWEnv : lockCoreWidth);
            if (sLockLoc_.uLines >= 0) glUniform1i(sLockLoc_.uLines, 0);
            if (sLockLoc_.uFibreK >= 0) glUniform1f(sLockLoc_.uFibreK, 0.0f);
            if (sLockLoc_.uLockAlpha >= 0) glUniform1f(sLockLoc_.uLockAlpha, 1.0f);
            glDepthMask(GL_TRUE);
            glBindVertexArray(lockVao_);
            glDrawElements(GL_TRIANGLES, GLsizei(lockIndexCount_), GL_UNSIGNED_INT, nullptr);
            fbprof::mark("hair_core");
            glDepthMask(GL_FALSE);
            glUniform1f(glGetUniformLocation(lockSh_->id(), "uViewPush"), 0.0f);
        }
    }
    if (locksOn) {
        // under the line strands: the ribbon shader in strip mode, wide (lockWidthScale) and fibre-striated
        auto ef = [](const char* k, float d) { const char* e = std::getenv(k); return e ? float(std::atof(e)) : d; };
        const float lw = ef("FBH_LOCK_W", lockWidthScale), la = ef("FBH_LOCK_A", lockOpacity), lk = ef("FBH_LOCK_FIB", lockFibreK);
        lockSh_->use();
        setStrandUniforms(sLockLoc_, true);   // q0 line specular scale: a lock is many fibres, not one glossy ribbon
        glUniform1f(sLockLoc_.uWidthScale, widthScale * lw);
        glUniform1f(sLockLoc_.uRawWidthScale, widthScale * lw);
        if (sLockLoc_.uLines >= 0) glUniform1i(sLockLoc_.uLines, 0);
        if (sLockLoc_.uLineWidthPx >= 0) glUniform1f(sLockLoc_.uLineWidthPx, 1.0f);
        if (sLockLoc_.uFibreK >= 0) glUniform1f(sLockLoc_.uFibreK, lk);
        if (sLockLoc_.uLockAlpha >= 0) glUniform1f(sLockLoc_.uLockAlpha, la);
        {
            static const float fadeEnv = std::getenv("FBH_SLEEK_LOCK_FADE") ? float(std::atof(std::getenv("FBH_SLEEK_LOCK_FADE"))) : -1.0f;
            glUniform1f(glGetUniformLocation(lockSh_->id(), "uSleekLockFade"), styleTied_ ? (fadeEnv >= 0.0f ? fadeEnv : sleekLockFadeM) : 0.0f);
        }
        glBindVertexArray(lockVao_);
        glDrawElements(GL_TRIANGLES, GLsizei(lockIndexCount_), GL_UNSIGNED_INT, nullptr);
        fbprof::mark("hair_locks");
        glBindVertexArray(activeVao);
    }
    if (tfRequest_ && lineVertCount_ > 0 && strandLineTfSh_) {
        // P11 X97/X107: every groom point through the dedicated TF line program (VBO index = groom point), positions captured
        tfRequest_ = false;
        strandLineTfSh_->use();
        setStrandUniforms(sLineTfLoc_, true);
        if (sLineTfLoc_.uLines >= 0) glUniform1i(sLineTfLoc_.uLines, 1);
        if (sLineTfLoc_.uLineWidthPx >= 0) glUniform1f(sLineTfLoc_.uLineWidthPx, 1.0f);
        glBindVertexArray(lineVao_);
        if (!tfBuf_) glGenBuffers(1, &tfBuf_);
        glBindBuffer(GL_TRANSFORM_FEEDBACK_BUFFER, tfBuf_);
        glBufferData(GL_TRANSFORM_FEEDBACK_BUFFER, GLsizeiptr(lineVertCount_) * 16, nullptr, GL_STREAM_READ);
        glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, tfBuf_);
        glEnable(GL_RASTERIZER_DISCARD);
        glBeginTransformFeedback(GL_POINTS);
        glDrawArrays(GL_POINTS, 0, GLsizei(lineVertCount_));
        glEndTransformFeedback();
        glDisable(GL_RASTERIZER_DISCARD);
        tfClip_.resize(lineVertCount_);
        glGetBufferSubData(GL_TRANSFORM_FEEDBACK_BUFFER, 0, GLsizeiptr(lineVertCount_) * 16, tfClip_.data());
        glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, 0);
        tfVP_ = vp;
        glBindVertexArray(activeVao);
    }
    const StrandUniformLocs& sL = activeUseLines ? sLineLoc_ : sLoc_;
    (activeUseLines ? strandLineSh_ : strandSh_)->use();
    setStrandUniforms(sL, activeUseLines);
    glUniform1f(sL.uWidthScale, compWidthScale);
    glUniform1f(sL.uRawWidthScale, widthScale);
    if (sL.uFibreK >= 0) glUniform1f(sL.uFibreK, 2.85f);
    if (sL.uLockAlpha >= 0) glUniform1f(sL.uLockAlpha, 1.0f);
    if (sL.uLines >= 0) glUniform1i(sL.uLines, activeUseLines ? 1 : 0);
    float lineW = 1.0f;
    if (activeUseLines) {
        if (coverageExp_ > 0.55f) {
            // High-shrinkage ringlets & coils: preserve soft volumetric coil silhouette at portrait distance
            float wPx = meanStrandWidthM_ * compWidthScale * pxPerMHead * 0.78f;
            lineW = std::clamp(wPx, 1.0f, 2.2f);
        } else {
            // Sleek, wavy & tied styles: exact 1.0 px Mesa i965 GIQ hardware fast path (-4.5 ms 4x MSAA fillrate!)
            lineW = 1.0f;
        }
        glLineWidth(lineW);
    }
    if (sL.uLineWidthPx >= 0) glUniform1f(sL.uLineWidthPx, lineW);
    wispActive_ = true;

    if (!noStrandEnv && cachedDrawnIdx_ > 0) {
        if (activeUseLines) {
            drawInPieces(GL_LINES, cachedDrawnIdx_);
            fbprof::mark("hair_lines");
        } else {
            glEnable(GL_PRIMITIVE_RESTART);
            glPrimitiveRestartIndex(kPrimRestart);
            drawInPieces(GL_TRIANGLE_STRIP, cachedDrawnIdx_);
            fbprof::mark("hair_ribbons");
            glDisable(GL_PRIMITIVE_RESTART);
        }
    }
    if (activeUseLines) glLineWidth(1.0f);
    glBindVertexArray(0);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);

    glActiveTexture(GL_TEXTURE7);
    glBindTexture(GL_TEXTURE_3D, 0);
    glActiveTexture(GL_TEXTURE4);
    glBindTexture(GL_TEXTURE_BUFFER, 0);
    glActiveTexture(GL_TEXTURE0);
}

static float kPrepassInset() {
    static const float v = std::getenv("FBH_PREPASS_INSET") ? float(std::atof(std::getenv("FBH_PREPASS_INSET"))) : 0.00035f;
    return v;
}

void FBHairRenderer::drawScalpDepthPrepass(const glm::mat4& view, const glm::mat4& proj, const glm::mat4& headModel) {
    scalpPrepassDone_ = false;
    static const bool noScalpEnv = std::getenv("FBH_NO_SCALP") != nullptr;
    static const int envOn = std::getenv("FBH_SCALP_PREPASS") ? std::atoi(std::getenv("FBH_SCALP_PREPASS")) : -1;
    if (!loaded_ || !drawScalpBase || noScalpEnv || scalpPreIndexCount_ == 0 || !((envOn >= 0) ? envOn != 0 : scalpDepthPrepass)) return;
    glm::mat4 vp = proj * view;
    scalpSh_->use();
    // the same program and vertex inputs as the colour pass (identical positions); the fragment stage keeps only
    // the fully opaque interior (density and ear/style factor 1, see fbh_scalp.frag uDepthOnly)
    glUniformMatrix4fv(scLoc_.uView, 1, GL_FALSE, glm::value_ptr(view));
    glUniformMatrix4fv(scLoc_.uProj, 1, GL_FALSE, glm::value_ptr(proj));
    glUniformMatrix4fv(scLoc_.uVP, 1, GL_FALSE, glm::value_ptr(vp));
    glUniformMatrix4fv(scLoc_.uModel, 1, GL_FALSE, glm::value_ptr(headModel));
    {
        auto ef = [](const char* k, float d) { const char* e = std::getenv(k); return e ? float(std::atof(e)) : d; };
        static const float hlIn = ef("FBH_HL_INNER", hairlineInnerM), hlOut = ef("FBH_HL_OUTER", hairlineOuterM),
                           hlJit = ef("FBH_HL_JITTER", hairlineJitterM);
        glUniform3fv(scLoc_.uPart, 1, glm::value_ptr(partLine)); glUniform1f(scLoc_.uHlInner, hlIn); glUniform1f(scLoc_.uHlOuter, hlOut); glUniform1f(scLoc_.uHlJitter, hlJit);
    }
    if (scLoc_.uDepthOnly >= 0) glUniform1i(scLoc_.uDepthOnly, 1);
    // inset to the skin itself (the base sits 0.35 mm out, hair roots 0.4 mm): anything behind it was already behind
    // the head, so no visible fibre is rejected; z-fighting with the head only drops head fragments the base covers
    glUniform1f(glGetUniformLocation(scalpSh_->id(), "uInset"), kPrepassInset());
    glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glEnable(GL_CULL_FACE);
    glCullFace(GL_BACK);
    glBindVertexArray(scalpPreVao_);
    glDrawElements(GL_TRIANGLES, GLsizei(scalpPreIndexCount_), GL_UNSIGNED_INT, nullptr);
    glBindVertexArray(0);
    glDisable(GL_CULL_FACE);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    if (scLoc_.uDepthOnly >= 0) glUniform1i(scLoc_.uDepthOnly, 0);
    glUniform1f(glGetUniformLocation(scalpSh_->id(), "uInset"), 0.0f);
    scalpPrepassDone_ = true;
}

void FBHairRenderer::destroy() {
    if (vao_) { glDeleteVertexArrays(1, &vao_); glDeleteBuffers(1, &vbo_); glDeleteBuffers(1, &ebo_); vao_ = vbo_ = ebo_ = 0; }
    if (tfBuf_) { glDeleteBuffers(1, &tfBuf_); tfBuf_ = 0; }
    if (lineVao2_) { glDeleteVertexArrays(1, &lineVao2_); glDeleteBuffers(1, &lineVbo2_); glDeleteBuffers(2, lineEbo2_); lineVao2_ = lineVbo2_ = lineEbo2_[0] = lineEbo2_[1] = 0; }
    if (lineVao_) { glDeleteVertexArrays(1, &lineVao_); glDeleteBuffers(1, &lineVbo_); glDeleteBuffers(1, &lineEbo_); lineVao_ = lineVbo_ = lineEbo_ = 0; }
    if (shellVao_) { glDeleteVertexArrays(1, &shellVao_); glDeleteBuffers(1, &shellVbo_); glDeleteBuffers(1, &shellEbo_); shellVao_ = shellVbo_ = shellEbo_ = 0; }
    if (lockVao_) { glDeleteVertexArrays(1, &lockVao_); glDeleteBuffers(1, &lockEbo_); lockVao_ = lockEbo_ = 0; }
    if (scalpPreVao_) { glDeleteVertexArrays(1, &scalpPreVao_); glDeleteBuffers(1, &scalpPreEbo_); scalpPreVao_ = scalpPreEbo_ = 0; }
    if (scalpVao_) { glDeleteVertexArrays(1, &scalpVao_); glDeleteBuffers(1, &scalpVbo_); glDeleteBuffers(1, &scalpEbo_); scalpVao_ = scalpVbo_ = scalpEbo_ = 0; }
    if (guideTbo_) { glDeleteBuffers(1, &guideTbo_); glDeleteTextures(1, &guideTex_); guideTbo_ = guideTex_ = 0; }
    if (volTex_[0] || volTex_[1]) { glDeleteTextures(2, volTex_); volTex_[0] = volTex_[1] = 0; volAllocN_[0] = volAllocN_[1] = 0; }
    if (headSdfTex_) { glDeleteTextures(1, &headSdfTex_); headSdfTex_ = 0; }
    if (earSdfTex_) { glDeleteTextures(1, &earSdfTex_); earSdfTex_ = 0; }
    strandSh_.reset();
    strandLineSh_.reset();
    strandLineTfSh_.reset();
    lockSh_.reset();
    scalpSh_.reset();
    loaded_ = false;
    sortCacheValid_ = false;
}

} // namespace fb
