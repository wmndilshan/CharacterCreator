#pragma once
// Scene-wide lighting features shared by every character material (head, eyes, body skin, garments, accessories):
//  * a key-light shadow map (directional, PCSS soft shadows: penumbra = blocker distance x light size), and
//  * the physical skin diffusion model: the pre-integrated sphere LUT (Penner & Borshukov 2011) built from the
//    d'Eon & Luebke six-Gaussian skin profile, used by the face and the body alike.
// OpenGL 3.3 core only: depth texture + two sampler objects (compare / raw depth), no compute, no SSBO.
//
// Shaders read it through app/shaders/cc_lighting.glsl. Setting shadow.enabled = false and skin.model = 0 makes every
// shader multiply by exactly 1.0 and skip the LUT branch: that is the pre-feature (baseline) image.
#include <GL/glew.h>
#include <glm/glm.hpp>

#include <functional>
#include <string>

#include "cc/rendering/ShadowMath.hpp"

namespace cc::rendering {

struct ShadowSettings {
    bool enabled = true;
    int resolution = 2048;       // texels per side
    float lightSize = 0.10f;     // tan of the key light's angular half-size (a ~0.3 m softbox at 1.5 m)
    float strength = 1.0f;       // 1 = physically full occlusion of the key light
    float maxPenumbraMm = 3.0f;      // widest penumbra radius in world space, so close-ups and wide shots soften alike
    float maxPenumbraTexels = 64.0f; // kernel ceiling: the 16-tap filter undersamples beyond this
};

struct SkinSettings {
    int model = 1;               // 0 = legacy wrap diffuse + terminator tint, 1 = pre-integrated diffusion LUT
    float penumbraScatter = 1.0f;// red light diffusing into the shadow penumbra (0 = grey penumbra)
    bool scatter = true;         // the key light spreads through the skin on screen (renderSkinScatter), where it was compiled in
    float scatterWidth = 1.0f;   // times the measured skin profile
};

struct ColourSettings {
    bool exactSrgb = true;       // exact sRGB OETF in every character shader (false = each shader's legacy curve)
    // 1 = calibrated: the ACES curve applied to a hue-preserving norm of the colour (skin keeps its chroma and hue);
    // 0 = legacy per-channel ACES (the red channel of skin sits in the curve's shoulder: chroma loss, hue shift to yellow)
    int toneMap = 1;
};

struct RenderFeatures {
    ShadowSettings shadow;
    SkinSettings skin;
    ColourSettings colour;

    // per frame (valid only between a shadow pass and the end of drawScene)
    bool shadowValid = false;
    ShadowFit fit;
    int casterDraws = 0;
    double lastShadowCpuMs = 0.0;
    double lastShadowGpuMs = 0.0;
    uint64_t shadowPasses = 0;

    // GL objects
    GLuint fbo = 0, depthTex = 0, samplerCmp = 0, samplerRaw = 0, depthProg = 0, skinLut = 0;
    GLint locVP = -1, locModel = -1;
    GLuint scatterFbo[3] = {0, 0, 0}, scatterTex[3] = {0, 0, 0}, scatterDepth = 0, lightProg = 0, blurProg = 0, blurVao = 0;
    int scatterW = 0, scatterH = 0;
    bool scatterValid = false;        // from renderSkinScatter to the end of drawScene
    glm::vec4 scatterRect{0.0f};      // viewport origin, 1 / viewport size
    int allocatedRes = 0;
    GLuint timer[4] = {0, 0, 0, 0};   // two frame slots x (start, end) timestamps: GL_TIME_ELAPSED cannot nest
                                      // inside drawScene's own head/hair timing query
    int timerIdx = 0;
    bool timerPending[2] = {false, false};
    bool ready = false;
    std::string error;
};

RenderFeatures& features();

// shaderDir: app/shaders (shadow_depth.vert/frag). cacheDir: <cache>/body, where the skin LUT blob is shared with
// BodySystem (same key, so it is integrated once).
bool initRenderFeatures(const std::string& shaderDir, const std::string& cacheDir, std::string& err);
void destroyRenderFeatures();

// Shadow pass. drawCasters receives a setModel callback: call it with each caster's model matrix, then issue that
// caster's draw (its VAO must have the position in attribute 0). Restores the caller's framebuffer and viewport.
void renderShadowPass(const glm::vec3& toLight, const glm::vec3& center, float radius,
                      const std::function<void(const std::function<void(const glm::mat4&)>&)>& drawCasters);
// For the skin shaders. CC_SKIN_SPREAD=1 at start compiles the spreading in; without it they are what they were before.
// shortcut: opt-in, because a PC with an HD 2000 froze on the first frame that used it; make it the default once it ran on that GPU
const char* skinScatterDefines();
// The key light on the skin at half resolution, spread in two passes; the skin shaders then read light and shadow from it instead
// of computing the soft shadow per full-size sample. Needs the frame's shadow map. draw receives setModel(matrix, isSkin); the VAOs
// have position and normal in attributes 0 and 1.
void renderSkinScatter(const glm::vec3& toLight, const glm::mat4& view, const glm::mat4& proj, const glm::ivec4& viewport,
                       const std::function<void(const std::function<void(const glm::mat4&, bool)>&)>& draw);
void invalidateShadow();   // end of frame / passes without a shadow map

// Binds the uniforms of cc_lighting.glsl on the program currently in use. Texture units: shadow 13 (compare) and
// 14 (raw depth), skin LUT 15 (FBHairRenderer uses 8).
void bindLightingUniforms(GLuint program);

// reads back last frame's GPU timer (non-blocking)
void pollShadowTimer();

}  // namespace cc::rendering
