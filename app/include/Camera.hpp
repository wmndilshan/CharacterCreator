#pragma once

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <string>

namespace fb {

enum class CameraPreset {
    Front = 0,
    LeftProfile,
    RightProfile,
    ThreeQuarter,
    SubmentalNostrils,
    OralCloseUp,
    NoseCloseUp,
    BackView,
    TopDown,
    EyesCloseUp,
    LeftEarCloseUp,
    RightEarCloseUp,
    PhotoFront,
    PhotoLeftProfile,
    PhotoBack,
    EarObliqueLeft,
    EarRearLeft,
    EarObliqueRight,
    NoseProfileRight,
    NoseSubmentalClose,
    PhotoRightProfile,
    FrontLegacyN18
};

class Camera {
public:
    Camera();

    void setPreset(CameraPreset preset);
    void reset() { setPreset(CameraPreset::Front); }
    void setOrbitExact(float yaw, float pitch, float dist, const glm::vec3& tgt, float fovDeg = 34.0f) {
        useExactExtrinsics_ = false;
        fovDeg_ = fovDeg;
        yawDeg_ = yaw;
        pitchDeg_ = pitch;
        distance_ = dist;
        target_ = tgt;
    }

    // N1.4: exact pinhole camera fitted to a photograph (world->eye rotation R, translation t, OpenGL -Z forward).
    // photoAspect > 0 makes projectionMatrix() ignore the window aspect so the render can be pillar-boxed.
    void setPhotoCamera(const glm::mat3& R, const glm::vec3& t, float fovYDeg, float photoAspect, const std::string& label);
    float photoAspect() const { return useExactExtrinsics_ ? photoAspect_ : 0.0f; }

    void orbit(float deltaAzimuthDeg, float deltaElevationDeg);
    void pan(float deltaX, float deltaY);
    void zoom(float factor);

    glm::vec3 position() const;
    glm::vec3 target() const { return target_; }
    glm::mat4 viewMatrix() const;
    glm::mat4 projectionMatrix(float aspectRatio) const;

    const char* presetName() const;
    CameraPreset activePreset() const { return activePreset_; }

    void setFovDeg(float fovDeg) { fovDeg_ = std::clamp(fovDeg, 10.0f, 75.0f); }
    float yawDeg() const { return yawDeg_; }
    float pitchDeg() const { return pitchDeg_; }
    float distance() const { return distance_; }
    float fovDeg() const { return fovDeg_; }

private:
    glm::vec3 target_{0.0f, -0.015f, 0.030f};
    float yawDeg_ = 0.0f;      // 0 = looking from +Z toward -Z
    float pitchDeg_ = 0.0f;    // positive = looking slightly down
    float distance_ = 0.48f;   // meters
    float fovDeg_ = 34.0f;
    bool useExactExtrinsics_ = false;
    glm::mat4 exactView_{1.0f};
    glm::vec3 exactCamPos_{0.0f, 0.0f, 0.5f};
    CameraPreset activePreset_ = CameraPreset::Front;
    float photoAspect_ = 0.0f;
    std::string photoLabel_;
};

} // namespace fb

