#include "cc/rendering/RenderFeatures.hpp"
#include "cc/rendering/GpuInfo.hpp"

#include "body/asset_cache.hpp"
#include "body/skin_assets.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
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

GLuint link(const std::string& vs, const std::string& fs, std::string& err) {
    const GLuint v = vs.empty() ? 0 : compile(GL_VERTEX_SHADER, vs, err), f = fs.empty() ? 0 : compile(GL_FRAGMENT_SHADER, fs, err);
    GLuint p = 0;
    if (v && f) {
        p = glCreateProgram();
        glAttachShader(p, v);
        glAttachShader(p, f);
        glLinkProgram(p);
        GLint ok = 0;
        glGetProgramiv(p, GL_LINK_STATUS, &ok);
        if (!ok) { err = "link failed"; glDeleteProgram(p); p = 0; }
    } else if (err.empty()) err = "shader file missing";
    if (v) glDeleteShader(v);
    if (f) glDeleteShader(f);
    return p;
}

bool allocateScatter(int w, int h) {
    RenderFeatures& F = gFeatures;
    if (F.scatterW == w && F.scatterH == h) return true;
    if (!F.scatterFbo[0]) { glGenFramebuffers(3, F.scatterFbo); glGenTextures(3, F.scatterTex); glGenRenderbuffers(1, &F.scatterDepth); }
    glBindRenderbuffer(GL_RENDERBUFFER, F.scatterDepth);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, w, h);
    bool ok = true;
    for (int i = 0; i < 3; ++i) {
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, F.scatterTex[i]);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, w, h, 0, GL_RGBA, GL_HALF_FLOAT, nullptr);
        const GLint filter = i == 2 ? GL_LINEAR : GL_NEAREST;      // depths must not mix; the result is read at full size
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glBindFramebuffer(GL_FRAMEBUFFER, F.scatterFbo[i]);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, F.scatterTex[i], 0);
        if (i == 0) glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, F.scatterDepth);
        ok = ok && glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    }
    glBindTexture(GL_TEXTURE_2D, 0);
    F.scatterW = ok ? w : 0;
    F.scatterH = ok ? h : 0;
    return ok;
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

    // light spreading under the skin. Its absence is no error: the LUT does the work then
    if (*skinScatterDefines()) {
        std::string e, lit = readText(shaderDir + "/skin_light.frag");
        const std::string inc = "#include \"cc_lighting.glsl\"";
        if (const size_t at = lit.find(inc); at != std::string::npos) lit.replace(at, inc.size(), readText(shaderDir + "/cc_lighting.glsl"));
        F.lightProg = link(readText(shaderDir + "/skin_light.vert"), lit, e);
        F.blurProg = F.lightProg ? link(readText(shaderDir + "/skin_blur.vert"), readText(shaderDir + "/skin_blur.frag"), e) : 0;
        if (!F.blurProg) std::fprintf(stderr, "[skin] no light spreading: %s\n", e.c_str());
        glGenVertexArrays(1, &F.blurVao);
    }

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
    if (F.lightProg) glDeleteProgram(F.lightProg);
    if (F.blurProg) glDeleteProgram(F.blurProg);
    if (F.blurVao) glDeleteVertexArrays(1, &F.blurVao);
    if (F.scatterFbo[0]) { glDeleteFramebuffers(3, F.scatterFbo); glDeleteTextures(3, F.scatterTex); glDeleteRenderbuffers(1, &F.scatterDepth); }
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

const char* skinScatterDefines() {
    // CC_SKIN_SPREAD=1 / =0 forces it. Default: on for NVIDIA / AMD (GTX 950M: no measurable cost, 153.0 vs 152.8 fps),
    // off for Intel (an HD 2000 froze on it) and software renderers
    const char* e = std::getenv("CC_SKIN_SPREAD");
    const auto& g = current();
    const bool on = e && e[0] ? e[0] == '1' : !g.softwareRenderer && (g.kind == GpuVendor::Nvidia || g.kind == GpuVendor::Amd);
    return on ? "#define SKIN_SPREAD\n" : "";
}

void renderSkinScatter(const glm::vec3& toLight, const glm::mat4& view, const glm::mat4& proj, const glm::ivec4& vp,
                       const std::function<void(const std::function<void(const glm::mat4&, bool)>&)>& draw) {
    RenderFeatures& F = gFeatures;
    F.scatterValid = false;
    if (!F.ready || !F.shadowValid || !F.blurProg || !F.skin.scatter || F.skin.model != 1 || vp.z < 16 || vp.w < 16) return;
    GLint prevFbo = 0, prevVp[4] = {0, 0, 0, 0}, prevProg = 0;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &prevFbo);
    glGetIntegerv(GL_VIEWPORT, prevVp);
    glGetIntegerv(GL_CURRENT_PROGRAM, &prevProg);
    const GLboolean scissor = glIsEnabled(GL_SCISSOR_TEST), cull = glIsEnabled(GL_CULL_FACE), blend = glIsEnabled(GL_BLEND);
    const int w = (vp.z + 1) / 2, h = (vp.w + 1) / 2;
    if (allocateScatter(w, h)) {
        glBindFramebuffer(GL_FRAMEBUFFER, F.scatterFbo[0]);
        glViewport(0, 0, w, h);
        glDisable(GL_SCISSOR_TEST);
        glDisable(GL_BLEND);
        glDisable(GL_CULL_FACE);
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_LESS);
        glDepthMask(GL_TRUE);
        glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
        glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        glUseProgram(F.lightProg);
        bindLightingUniforms(F.lightProg);
        const glm::mat4 viewProj = proj * view;
        glUniformMatrix4fv(glGetUniformLocation(F.lightProg, "uViewProj"), 1, GL_FALSE, &viewProj[0][0]);
        const glm::vec3 L = glm::normalize(toLight);
        glUniform3fv(glGetUniformLocation(F.lightProg, "uToLight"), 1, &L[0]);
        const GLint locModel = glGetUniformLocation(F.lightProg, "uModel"), locSkin = glGetUniformLocation(F.lightProg, "uSkin");
        draw([&](const glm::mat4& model, bool skin) {
            glUseProgram(F.lightProg);
            glUniformMatrix4fv(locModel, 1, GL_FALSE, &model[0][0]);
            glUniform1i(locSkin, skin ? 1 : 0);
        });
        glDisable(GL_DEPTH_TEST);
        glUseProgram(F.blurProg);
        glBindVertexArray(F.blurVao);
        const auto kernel = zdskin::scatterKernel(F.skin.scatterWidth);
        auto loc = [&](const char* n) { return glGetUniformLocation(F.blurProg, n); };
        glUniform4fv(loc("uKernel"), 8, kernel.data());
        glUniform2f(loc("uTexel"), 1.0f / float(w), 1.0f / float(h));
        glUniform1i(loc("uSrc"), 0);
        glUniform1i(loc("uLight"), 1);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, F.scatterTex[0]);
        glActiveTexture(GL_TEXTURE0);
        for (int pass = 0; pass < 2; ++pass) {
            glBindFramebuffer(GL_FRAMEBUFFER, F.scatterFbo[pass + 1]);
            glBindTexture(GL_TEXTURE_2D, F.scatterTex[pass]);
            glUniform1f(loc("uFirst"), pass == 0 ? 1.0f : 0.0f);
            glUniform2f(loc("uDir"), pass == 0 ? 0.5f * proj[0][0] : 0.0f, pass == 0 ? 0.0f : 0.5f * proj[1][1]);
            glDrawArrays(GL_TRIANGLES, 0, 3);
        }
        glBindTexture(GL_TEXTURE_2D, 0);
        glBindVertexArray(0);
        glEnable(GL_DEPTH_TEST);
        F.scatterValid = true;
        F.scatterRect = glm::vec4(float(vp.x), float(vp.y), 1.0f / float(vp.z), 1.0f / float(vp.w));
    }
    glBindFramebuffer(GL_FRAMEBUFFER, GLuint(prevFbo));
    glViewport(prevVp[0], prevVp[1], prevVp[2], prevVp[3]);
    if (scissor) glEnable(GL_SCISSOR_TEST);
    if (cull) glEnable(GL_CULL_FACE);
    if (blend) glEnable(GL_BLEND);
    glUseProgram(GLuint(prevProg));
}

void invalidateShadow() {
    gFeatures.shadowValid = false;
    gFeatures.scatterValid = false;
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
    const bool spread = shadowOn && lut && F.scatterValid;
    glUniform1i(loc("uSkinScatterOn"), spread ? 1 : 0);
    if (const GLint l = loc("uSkinScatter"); l >= 0) {
        glUniform1i(l, 7);
        glActiveTexture(GL_TEXTURE7);
        glBindTexture(GL_TEXTURE_2D, spread ? F.scatterTex[2] : 0);
        glActiveTexture(GL_TEXTURE0);
        glUniform4fv(loc("uSkinScatterRect"), 1, &F.scatterRect[0]);
    }
}

}  // namespace cc::rendering
