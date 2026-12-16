#include "cc/rendering/RenderFeatures.hpp"

#include "body/asset_cache.hpp"
#include "body/skin_assets.hpp"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <vector>

namespace cc::rendering {

namespace {

RenderFeatures gFeatures;

std::string readText(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

GLuint compile(GLenum type, const std::string& src, std::string& err) {
    GLuint s = glCreateShader(type);
    const char* p = src.c_str();
    glShaderSource(s, 1, &p, nullptr);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[2048] = {0};
        glGetShaderInfoLog(s, sizeof(log), nullptr, log);
        err = log;
        glDeleteShader(s);
        return 0;
    }
    return s;
}

uint16_t toHalf(float f) {
    uint32_t x;
    std::memcpy(&x, &f, 4);
    const uint32_t sign = (x >> 16) & 0x8000u;
    int32_t e = int32_t((x >> 23) & 0xffu) - 127 + 15;
    uint32_t m = x & 0x7fffffu;
    if (e <= 0) return uint16_t(sign);
    if (e >= 31) return uint16_t(sign | 0x7c00u);
    return uint16_t(sign | (uint32_t(e) << 10) | (m >> 13));
}

bool allocateShadow(int res) {
    RenderFeatures& F = gFeatures;
    if (F.allocatedRes == res && F.depthTex) return true;
    if (!F.depthTex) glGenTextures(1, &F.depthTex);
    glBindTexture(GL_TEXTURE_2D, F.depthTex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, res, res, 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, nullptr);
    // texture defaults; the sampler objects override filtering and comparison per unit
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, 0);
    if (!F.fbo) glGenFramebuffers(1, &F.fbo);
    GLint prev = 0;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &prev);
    glBindFramebuffer(GL_FRAMEBUFFER, F.fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, F.depthTex, 0);
    glDrawBuffer(GL_NONE);
    glReadBuffer(GL_NONE);
    const bool complete = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    glBindFramebuffer(GL_FRAMEBUFFER, GLuint(prev));
    if (!complete) {
        F.error = "shadow framebuffer incomplete at " + std::to_string(res);
        return false;
    }
    F.allocatedRes = res;
    return true;
}

}  // namespace

RenderFeatures& features() { return gFeatures; }

bool initRenderFeatures(const std::string& shaderDir, const std::string& cacheDir, std::string& err) {
    RenderFeatures& F = gFeatures;
    if (F.ready) return true;
    const std::string vs = readText(shaderDir + "/shadow_depth.vert"), fs = readText(shaderDir + "/shadow_depth.frag");
    if (vs.empty() || fs.empty()) { err = "shadow_depth shaders missing in " + shaderDir; F.error = err; return false; }
    GLuint v = compile(GL_VERTEX_SHADER, vs, err);
    if (!v) { F.error = err; return false; }
    GLuint f = compile(GL_FRAGMENT_SHADER, fs, err);
    if (!f) { glDeleteShader(v); F.error = err; return false; }
    F.depthProg = glCreateProgram();
    glAttachShader(F.depthProg, v);
    glAttachShader(F.depthProg, f);
    glBindAttribLocation(F.depthProg, 0, "aPos");
    glLinkProgram(F.depthProg);
    glDeleteShader(v);
    glDeleteShader(f);
    GLint ok = 0;
    glGetProgramiv(F.depthProg, GL_LINK_STATUS, &ok);
    if (!ok) { err = "shadow_depth link failed"; F.error = err; return false; }
    F.locVP = glGetUniformLocation(F.depthProg, "uLightVP");
    F.locModel = glGetUniformLocation(F.depthProg, "uModel");

    // two samplers on one depth texture: hardware 2x2 PCF comparison, and raw depth for the PCSS blocker search
    glGenSamplers(1, &F.samplerCmp);
    glSamplerParameteri(F.samplerCmp, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glSamplerParameteri(F.samplerCmp, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glSamplerParameteri(F.samplerCmp, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glSamplerParameteri(F.samplerCmp, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glSamplerParameteri(F.samplerCmp, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
    glSamplerParameteri(F.samplerCmp, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
    glGenSamplers(1, &F.samplerRaw);
    glSamplerParameteri(F.samplerRaw, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glSamplerParameteri(F.samplerRaw, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glSamplerParameteri(F.samplerRaw, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glSamplerParameteri(F.samplerRaw, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glSamplerParameteri(F.samplerRaw, GL_TEXTURE_COMPARE_MODE, GL_NONE);

    if (!allocateShadow(F.shadow.resolution)) { err = F.error; return false; }
    glGenQueries(4, F.timer);

    // skin LUT: the same sphere integration and cache entry as BodySystem
    const int lw = 256, lh = 128;
    std::error_code ec;
    if (!cacheDir.empty()) std::filesystem::create_directories(cacheDir, ec);
    const std::vector<float> lut = zdskin::cachedBlob<float>(cacheDir, "preintegrated_lut", zdskin::preintegratedLutKey(lw, lh),
                                                             [&] { return zdskin::buildPreintegratedLUTSphere(lw, lh); });
    std::vector<uint16_t> px(size_t(lw) * lh * 4);
    for (int i = 0; i < lw * lh; ++i) {
        for (int c = 0; c < 3; ++c) px[size_t(i) * 4 + c] = toHalf(lut[size_t(i) * 3 + c]);
        px[size_t(i) * 4 + 3] = toHalf(1.0f);
    }
    glGenTextures(1, &F.skinLut);
    glBindTexture(GL_TEXTURE_2D, F.skinLut);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, lw, lh, 0, GL_RGBA, GL_HALF_FLOAT, px.data());
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, 0);
    F.ready = true;
    return true;
}

void destroyRenderFeatures() {
    RenderFeatures& F = gFeatures;
    if (F.depthTex) glDeleteTextures(1, &F.depthTex);
    if (F.skinLut) glDeleteTextures(1, &F.skinLut);
    if (F.fbo) glDeleteFramebuffers(1, &F.fbo);
    if (F.samplerCmp) glDeleteSamplers(1, &F.samplerCmp);
    if (F.samplerRaw) glDeleteSamplers(1, &F.samplerRaw);
    if (F.depthProg) glDeleteProgram(F.depthProg);
    if (F.timer[0]) glDeleteQueries(4, F.timer);
    F = RenderFeatures{};
}

void pollShadowTimer() {
    RenderFeatures& F = gFeatures;
    for (int i = 0; i < 2; ++i) {
        if (!F.timerPending[i]) continue;
        GLint avail = 0;
        glGetQueryObjectiv(F.timer[2 * i + 1], GL_QUERY_RESULT_AVAILABLE, &avail);
        if (!avail) continue;
        GLuint64 t0 = 0, t1 = 0;
        glGetQueryObjectui64v(F.timer[2 * i], GL_QUERY_RESULT, &t0);
        glGetQueryObjectui64v(F.timer[2 * i + 1], GL_QUERY_RESULT, &t1);
        F.lastShadowGpuMs = t1 > t0 ? double(t1 - t0) * 1e-6 : 0.0;
        F.timerPending[i] = false;
    }
}

void renderShadowPass(const glm::vec3& toLight, const glm::vec3& center, float radius,
                      const std::function<void(const std::function<void(const glm::mat4&)>&)>& drawCasters) {
    RenderFeatures& F = gFeatures;
    F.shadowValid = false;
    if (!F.ready || !F.shadow.enabled) return;
    const int res = std::clamp(F.shadow.resolution, 512, 4096);
    if (!allocateShadow(res)) return;
    const auto t0 = std::chrono::steady_clock::now();
    pollShadowTimer();
    const int ti = F.timerIdx;
    const bool timing = !F.timerPending[ti];
    if (timing) glQueryCounter(F.timer[2 * ti], GL_TIMESTAMP);

    GLint prevFbo = 0, prevVp[4] = {0, 0, 0, 0}, prevProg = 0;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &prevFbo);
    glGetIntegerv(GL_VIEWPORT, prevVp);
    glGetIntegerv(GL_CURRENT_PROGRAM, &prevProg);
    const GLboolean scissor = glIsEnabled(GL_SCISSOR_TEST);
    const GLboolean cull = glIsEnabled(GL_CULL_FACE);
    const GLboolean blend = glIsEnabled(GL_BLEND);

    F.fit = fitDirectionalShadow(toLight, center, radius, 1.2f, res);
    glBindFramebuffer(GL_FRAMEBUFFER, F.fbo);
    glViewport(0, 0, res, res);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);   // FLAME and garment winding are not consistent; both faces cast
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glDepthMask(GL_TRUE);
    glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
    glClear(GL_DEPTH_BUFFER_BIT);
    glEnable(GL_POLYGON_OFFSET_FILL);
    glPolygonOffset(1.5f, 3.0f);   // slope-scaled bias; the receivers add a normal offset of ~1.5 texels
    glUseProgram(F.depthProg);
    glUniformMatrix4fv(F.locVP, 1, GL_FALSE, &F.fit.viewProj[0][0]);
    F.casterDraws = 0;
    drawCasters([&](const glm::mat4& model) {
        glUseProgram(F.depthProg);   // a caster's draw helper may have switched programs
        glUniformMatrix4fv(F.locModel, 1, GL_FALSE, &model[0][0]);
        ++F.casterDraws;
    });
    glDisable(GL_POLYGON_OFFSET_FILL);
    glBindVertexArray(0);

    glBindFramebuffer(GL_FRAMEBUFFER, GLuint(prevFbo));
    glViewport(prevVp[0], prevVp[1], prevVp[2], prevVp[3]);
    if (scissor) glEnable(GL_SCISSOR_TEST);
    if (cull) glEnable(GL_CULL_FACE);
    if (blend) glEnable(GL_BLEND);
    glUseProgram(GLuint(prevProg));
    if (timing) {
        glQueryCounter(F.timer[2 * ti + 1], GL_TIMESTAMP);
        F.timerPending[ti] = true;
        F.timerIdx = 1 - ti;
    }
    F.shadowValid = true;
    ++F.shadowPasses;
    F.lastShadowCpuMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

void invalidateShadow() {
    gFeatures.shadowValid = false;
    if (!gFeatures.ready) return;
    // units 13/14 must not keep the depth samplers: later passes bind ordinary textures there
    glBindSampler(13, 0);
    glBindSampler(14, 0);
}

void bindLightingUniforms(GLuint program) {
    RenderFeatures& F = gFeatures;
    if (program == 0) return;
    auto loc = [&](const char* n) { return glGetUniformLocation(program, n); };
    const bool shadowOn = F.ready && F.shadow.enabled && F.shadowValid;
    glUniform1i(loc("uShadowOn"), shadowOn ? 1 : 0);
    if (shadowOn) {
        glActiveTexture(GL_TEXTURE13);
        glBindTexture(GL_TEXTURE_2D, F.depthTex);
        glBindSampler(13, F.samplerCmp);
        glActiveTexture(GL_TEXTURE14);
        glBindTexture(GL_TEXTURE_2D, F.depthTex);
        glBindSampler(14, F.samplerRaw);
        glActiveTexture(GL_TEXTURE0);
        glUniform1i(loc("uShadowMap"), 13);
        glUniform1i(loc("uShadowDepth"), 14);
        glUniformMatrix4fv(loc("uShadowVP"), 1, GL_FALSE, &F.fit.viewProj[0][0]);
        glUniform1f(loc("uShadowTexel"), F.fit.texelWorld);
        glUniform1f(loc("uShadowDepthRange"), F.fit.depthRange);
        glUniform1f(loc("uShadowLightSize"), F.shadow.lightSize);
        glUniform1f(loc("uShadowStrength"), F.shadow.strength);
        glUniform1f(loc("uShadowMaxPenumbra"), F.shadow.maxPenumbraTexels);
        glUniform1f(loc("uShadowMaxPenumbraMm"), F.shadow.maxPenumbraMm);
        glUniform1f(loc("uShadowRes"), float(F.allocatedRes));
    }
    glUniform1i(loc("uOutputSrgb"), (F.ready && F.colour.exactSrgb) ? 1 : 0);
    glUniform1i(loc("uToneMap"), F.colour.toneMap);
    const bool lut = F.ready && F.skin.model == 1 && F.skinLut;
    glUniform1i(loc("uSkinModel"), lut ? 1 : 0);
    if (lut) {
        glActiveTexture(GL_TEXTURE15);
        glBindTexture(GL_TEXTURE_2D, F.skinLut);
        glBindSampler(15, 0);
        glActiveTexture(GL_TEXTURE0);
        glUniform1i(loc("uSkinLut"), 15);
        glUniform1f(loc("uSkinLutMaxCurv"), zdskin::kLutMaxCurvaturePerMm);
        glUniform1f(loc("uPenumbraScatter"), F.skin.penumbraScatter);
    }
}

}  // namespace cc::rendering
