#pragma once
// Key-light shadow map fitting: pure math, no GL, so it is unit-tested natively (tests/native/shadow_math_test.cpp).
//
// The key light is directional. Its shadow map is an orthographic projection fitted to a sphere around what the camera
// frames (a face close-up and a full body need very different texel sizes), with the projection's origin snapped to
// whole texels so the shadow edges do not shimmer while the camera orbits.
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>

namespace cc::rendering {

struct ShadowFit {
    glm::mat4 view{1.0f}, proj{1.0f}, viewProj{1.0f};
    float texelWorld = 0.0f;   // metres covered by one shadow-map texel
    float depthRange = 0.0f;   // metres between the near and far plane (light-space depth 0..1 maps onto it)
};

// toLight: unit direction from the scene towards the light (the shaders' uKeyDir). center/radius: the sphere the map
// covers. depthPad: extra depth in front of and behind the sphere, so casters outside the frame (the body below a
// framed face) still shadow it. res: map resolution in texels.
inline ShadowFit fitDirectionalShadow(const glm::vec3& toLight, const glm::vec3& center, float radius, float depthPad, int res) {
    ShadowFit f;
    const glm::vec3 L = glm::normalize(toLight);
    const glm::vec3 up = std::fabs(L.y) > 0.98f ? glm::vec3(0.0f, 0.0f, 1.0f) : glm::vec3(0.0f, 1.0f, 0.0f);
    radius = std::max(radius, 1e-3f);
    res = std::max(res, 1);
    // light basis anchored at the world origin (not at the centre): only then does snapping the centre's light-space
    // xy to whole texels keep the texel grid fixed in the world while the framing moves
    const glm::mat4 basis = glm::lookAt(glm::vec3(0.0f), -L, up);
    f.texelWorld = 2.0f * radius / float(res);
    const glm::vec4 c = basis * glm::vec4(center, 1.0f);
    const float cx = std::round(c.x / f.texelWorld) * f.texelWorld;
    const float cy = std::round(c.y / f.texelWorld) * f.texelWorld;
    // eye on the light side of the sphere: view-space z of the centre = -(radius + depthPad)
    f.view = glm::translate(glm::mat4(1.0f), glm::vec3(-cx, -cy, -c.z - (radius + depthPad))) * basis;
    f.depthRange = 2.0f * (radius + depthPad);
    f.proj = glm::ortho(-radius, radius, -radius, radius, 0.0f, f.depthRange);
    f.viewProj = f.proj * f.view;
    return f;
}

// sphere the shadow map covers for a camera framing: what the camera sees at its target distance, with a margin, so a
// face close-up gets sub-millimetre texels and a full body still fits. Clamped to [0.14 m, 1.30 m].
inline float shadowRadiusForFraming(float camDistance, float fovYDeg, float aspect) {
    const float halfH = camDistance * std::tan(glm::radians(0.5f * fovYDeg));
    const float halfDiag = halfH * std::sqrt(1.0f + std::max(aspect, 0.1f) * std::max(aspect, 0.1f));
    return std::clamp(halfDiag * 1.15f, 0.14f, 1.30f);
}

// shadow map resolution per Render tier (Live, Balanced, High preview, Still capture): explicit, not silent
inline int shadowResolutionForTier(int tier) { return tier <= 0 ? 1024 : (tier >= 3 ? 4096 : 2048); }

}  // namespace cc::rendering
