#include "Camera.hpp"

#include <algorithm>
#include <cmath>

namespace fb {

Camera::Camera() {
    setPreset(CameraPreset::Front);
}

void Camera::setPhotoCamera(const glm::mat3& R, const glm::vec3& t, float fovYDeg, float photoAspect, const std::string& label) {
    glm::mat4 V(1.0f);
    for (int c = 0; c < 3; ++c) {
        V[c][0] = R[c][0];
        V[c][1] = R[c][1];
        V[c][2] = R[c][2];
    }
    V[3][0] = t.x;
    V[3][1] = t.y;
    V[3][2] = t.z;
    exactView_ = V;
    exactCamPos_ = -(glm::transpose(R) * t);
    useExactExtrinsics_ = true;
    photoAspect_ = photoAspect;
    photoLabel_ = label;
    target_ = glm::vec3(0.0f, -0.015f, 0.025f);
    glm::vec3 off = exactCamPos_ - target_;
    distance_ = std::max(glm::length(off), 0.10f);
    pitchDeg_ = glm::degrees(std::asin(std::clamp(off.y / distance_, -0.99f, 0.99f)));
    yawDeg_ = glm::degrees(std::atan2(off.x, off.z));
    fovDeg_ = fovYDeg;
}

void Camera::setPreset(CameraPreset preset) {
    activePreset_ = preset;
    useExactExtrinsics_ = false;
    photoAspect_ = 0.0f;
    photoLabel_.clear();
    auto applyContract = [&](float cYawDeg, float cPitchDeg, float cRollDeg, const glm::vec3& cT, float fovDeg) {
        float y = glm::radians(cYawDeg);
        float p = glm::radians(cPitchDeg);
        float r = glm::radians(cRollDeg);
        glm::mat3 R = glm::mat3(
            glm::rotate(glm::mat4(1.0f), r, glm::vec3(0.0f, 0.0f, 1.0f)) *
            glm::rotate(glm::mat4(1.0f), p, glm::vec3(1.0f, 0.0f, 0.0f)) *
            glm::rotate(glm::mat4(1.0f), y, glm::vec3(0.0f, 1.0f, 0.0f)));
        glm::mat4 V(1.0f);
        for (int c = 0; c < 3; ++c) {
            V[c][0] = R[c][0];
            V[c][1] = R[c][1];
            V[c][2] = R[c][2];
        }
        V[3][0] = cT.x;
        V[3][1] = cT.y;
        V[3][2] = -cT.z;
        exactView_ = V;
        exactCamPos_ = -(glm::transpose(R) * glm::vec3(cT.x, cT.y, -cT.z));
        useExactExtrinsics_ = true;
        target_ = glm::vec3(0.0f, -0.015f, 0.025f);
        glm::vec3 off = exactCamPos_ - target_;
        distance_ = std::max(glm::length(off), 0.10f);
        pitchDeg_ = glm::degrees(std::asin(std::clamp(off.y / distance_, -0.99f, 0.99f)));
        yawDeg_ = glm::degrees(std::atan2(off.x, off.z));
        fovDeg_ = fovDeg;
    };
    switch (preset) {
        case CameraPreset::Front:
            target_ = glm::vec3(0.0f, -0.012f, 0.030f);
            yawDeg_ = 0.0f;
            pitchDeg_ = 8.5f;
            distance_ = 1.15f;
            fovDeg_ = 16.5f;
            break;
        case CameraPreset::FrontLegacyN18:
            target_ = glm::vec3(0.0f, -0.015f, 0.030f);
            yawDeg_ = 0.0f;
            pitchDeg_ = 3.0f;
            distance_ = 0.48f;
            fovDeg_ = 34.0f;
            break;
        case CameraPreset::LeftProfile:
            target_ = glm::vec3(0.0f, -0.012f, 0.032f);
            yawDeg_ = 88.0f;
            pitchDeg_ = 2.0f;
            distance_ = 0.45f;
            fovDeg_ = 32.0f;
            break;
        case CameraPreset::RightProfile:
            target_ = glm::vec3(0.0f, -0.012f, 0.032f);
            yawDeg_ = -88.0f;
            pitchDeg_ = 2.0f;
            distance_ = 0.45f;
            fovDeg_ = 32.0f;
            break;
        case CameraPreset::ThreeQuarter:
            target_ = glm::vec3(0.0f, -0.014f, 0.035f);
            yawDeg_ = -36.0f;
            pitchDeg_ = 6.0f;
            distance_ = 0.43f;
            fovDeg_ = 32.0f;
            break;
        case CameraPreset::SubmentalNostrils:
            // Worm's-eye basal view looking directly up at columella, alar rims & nostril vestibules
            target_ = glm::vec3(0.0f, -0.014f, 0.064f);
            yawDeg_ = 0.0f;
            pitchDeg_ = -62.0f;
            distance_ = 0.16f;
            fovDeg_ = 28.0f;
            break;
        case CameraPreset::OralCloseUp:
            target_ = glm::vec3(0.0f, -0.044f, 0.056f);
            yawDeg_ = 16.0f;
            pitchDeg_ = 2.0f;
            distance_ = 0.21f;
            fovDeg_ = 28.0f;
            break;
        case CameraPreset::NoseCloseUp:
            target_ = glm::vec3(0.0f, -0.006f, 0.064f);
            yawDeg_ = -28.0f;
            pitchDeg_ = -8.0f;
            distance_ = 0.17f;
            fovDeg_ = 28.0f;
            break;
        case CameraPreset::BackView:
            target_ = glm::vec3(0.0f, -0.035f, -0.030f);
            yawDeg_ = 180.0f;
            pitchDeg_ = 4.0f;
            distance_ = 0.58f;
            fovDeg_ = 34.0f;
            break;
        case CameraPreset::TopDown:
            target_ = glm::vec3(0.0f, 0.010f, -0.005f);
            yawDeg_ = 0.0f;
            pitchDeg_ = 82.0f;
            distance_ = 0.56f;
            fovDeg_ = 34.0f;
            break;
        case CameraPreset::EyesCloseUp:
            target_ = glm::vec3(0.0f, 0.022f, 0.044f);
            yawDeg_ = 0.0f;
            pitchDeg_ = 2.0f;
            distance_ = 0.19f;
            fovDeg_ = 28.0f;
            break;
        case CameraPreset::LeftEarCloseUp:
            target_ = glm::vec3(0.066f, -0.012f, -0.004f);
            yawDeg_ = 76.0f;
            pitchDeg_ = 0.0f;
            distance_ = 0.21f;
            fovDeg_ = 28.0f;
            break;
        case CameraPreset::RightEarCloseUp:
            target_ = glm::vec3(-0.066f, -0.012f, -0.004f);
            yawDeg_ = -76.0f;
            pitchDeg_ = 0.0f;
            distance_ = 0.21f;
            fovDeg_ = 28.0f;
            break;
        case CameraPreset::PhotoFront: {
            glm::mat3 R(
                0.99968669f, 0.01840837f, -0.01696022f,
                -0.01492107f, 0.98230613f, 0.18668699f,
                0.02009673f, -0.18637543f, 0.98227304f);
            setPhotoCamera(R, glm::vec3(0.00142569f, 0.03601273f, -1.41354325f),
                           14.32473048f, 1536.0f / 2752.0f, "Photo Front (N1.9 1536x2752)");
            activePreset_ = CameraPreset::PhotoFront;
            break;
        }
        case CameraPreset::PhotoLeftProfile: {
            glm::mat3 R(
                -0.13685895f, -0.05069643f, 0.98929242f,
                -0.07634676f, 0.99625880f, 0.04049160f,
                -0.98764406f, -0.06998764f, -0.14021745f);
            setPhotoCamera(R, glm::vec3(-0.04507637f, 0.03775410f, -2.27595402f),
                           14.32473048f, 1536.0f / 2752.0f, "Photo Left Profile (N1.9 1536x2752)");
            activePreset_ = CameraPreset::PhotoLeftProfile;
            break;
        }
        case CameraPreset::PhotoRightProfile: {
            glm::mat3 R(
                -0.06035261f, 0.03786851f, -0.99745854f,
                0.08988705f, 0.99542635f, 0.03235262f,
                0.99412166f, -0.08770604f, -0.06348047f);
            setPhotoCamera(R, glm::vec3(0.05213064f, 0.02424287f, -2.15697562f),
                           14.32473048f, 1536.0f / 2752.0f, "Photo Right Profile (N1.9 1536x2752)");
            activePreset_ = CameraPreset::PhotoRightProfile;
            break;
        }
        case CameraPreset::PhotoBack: {
            glm::mat3 R(
                -0.99850097f, 0.04922232f, -0.02393710f,
                0.05087961f, 0.99592801f, -0.07442223f,
                0.02017639f, -0.07552858f, -0.99693949f);
            setPhotoCamera(R, glm::vec3(0.00332503f, 0.01694827f, -1.69549405f),
                           14.32473048f, 1536.0f / 2752.0f, "Photo Back (N1.9 1536x2752)");
            activePreset_ = CameraPreset::PhotoBack;
            break;
        }
        case CameraPreset::EarObliqueLeft:
            target_ = glm::vec3(0.068f, -0.012f, -0.002f);
            yawDeg_ = 38.0f;
            pitchDeg_ = 4.0f;
            distance_ = 0.22f;
            fovDeg_ = 28.0f;
            break;
        case CameraPreset::EarRearLeft:
            target_ = glm::vec3(0.068f, -0.012f, -0.008f);
            yawDeg_ = 148.0f;
            pitchDeg_ = 2.0f;
            distance_ = 0.22f;
            fovDeg_ = 28.0f;
            break;
        case CameraPreset::EarObliqueRight:
            target_ = glm::vec3(-0.068f, -0.012f, -0.002f);
            yawDeg_ = -38.0f;
            pitchDeg_ = 4.0f;
            distance_ = 0.22f;
            fovDeg_ = 28.0f;
            break;
        case CameraPreset::NoseProfileRight:
            target_ = glm::vec3(0.0f, 0.004f, 0.062f);
            yawDeg_ = -88.0f;
            pitchDeg_ = 1.0f;
            distance_ = 0.16f;
            fovDeg_ = 26.0f;
            break;
        case CameraPreset::NoseSubmentalClose:
            target_ = glm::vec3(0.0f, -0.008f, 0.062f);
            yawDeg_ = 0.0f;
            pitchDeg_ = -62.0f;
            distance_ = 0.14f;
            fovDeg_ = 28.0f;
            break;
    }
}

void Camera::orbit(float deltaAzimuthDeg, float deltaElevationDeg) {
    useExactExtrinsics_ = false;
    yawDeg_ += deltaAzimuthDeg;
    pitchDeg_ = std::clamp(pitchDeg_ + deltaElevationDeg, -85.0f, 85.0f);
}

void Camera::pan(float deltaX, float deltaY) {
    useExactExtrinsics_ = false;
    glm::vec3 pos = position();
    glm::vec3 forward = glm::normalize(target_ - pos);
    glm::vec3 right = glm::normalize(glm::cross(forward, glm::vec3(0.0f, 1.0f, 0.0f)));
    glm::vec3 up = glm::normalize(glm::cross(right, forward));
    float scale = distance_ * 0.0014f;
    target_ += (-right * deltaX + up * deltaY) * scale;
}

void Camera::zoom(float factor) {
    useExactExtrinsics_ = false;
    distance_ = std::clamp(distance_ * factor, 0.07f, 9.0f);   // full body // launch view sits at ~1.6 m (narrow photo FOV): allow pulling back
}

glm::vec3 Camera::position() const {
    if (useExactExtrinsics_) return exactCamPos_;
    float yaw = glm::radians(yawDeg_);
    float pitch = glm::radians(pitchDeg_);
    float cosP = std::cos(pitch);
    glm::vec3 offset(
        distance_ * cosP * std::sin(yaw),
        distance_ * std::sin(pitch),
        distance_ * cosP * std::cos(yaw));
    return target_ + offset;
}

glm::mat4 Camera::viewMatrix() const {
    if (useExactExtrinsics_) return exactView_;
    return glm::lookAt(position(), target_, glm::vec3(0.0f, 1.0f, 0.0f));
}

glm::mat4 Camera::projectionMatrix(float aspectRatio) const {
    float aspect = aspectRatio > 0.05f ? aspectRatio : 1.0f;
    if (useExactExtrinsics_ && photoAspect_ > 0.0f) aspect = photoAspect_;
    return glm::perspective(glm::radians(fovDeg_), aspect, 0.01f, 30.0f);   // full-body framing sits at ~3.5 m
}

const char* Camera::presetName() const {
    if (useExactExtrinsics_ && !photoLabel_.empty()) return photoLabel_.c_str();
    switch (activePreset_) {
        case CameraPreset::Front: return "Front";
        case CameraPreset::LeftProfile: return "Left Profile";
        case CameraPreset::RightProfile: return "Right Profile";
        case CameraPreset::ThreeQuarter: return "3/4 View";
        case CameraPreset::SubmentalNostrils: return "Submental / Nostrils";
        case CameraPreset::OralCloseUp: return "Oral Close-Up";
        case CameraPreset::NoseCloseUp: return "Nose Close-Up";
        case CameraPreset::BackView: return "Back / Ponytail";
        case CameraPreset::TopDown: return "Top-Down Crown";
        case CameraPreset::EyesCloseUp: return "Eyes Close-Up";
        case CameraPreset::LeftEarCloseUp: return "Left Ear Close-Up";
        case CameraPreset::RightEarCloseUp: return "Right Ear Close-Up";
        case CameraPreset::PhotoFront: return "Photo Front (N1.9)";
        case CameraPreset::PhotoLeftProfile: return "Photo L Prof (N1.9)";
        case CameraPreset::PhotoRightProfile: return "Photo R Prof (N1.9)";
        case CameraPreset::PhotoBack: return "Photo Back (N1.9)";
        case CameraPreset::FrontLegacyN18: return "Front Legacy (0.48m)";
        case CameraPreset::EarObliqueLeft: return "Left Ear Oblique";
        case CameraPreset::EarRearLeft: return "Left Ear Rear";
        case CameraPreset::EarObliqueRight: return "Right Ear Oblique";
        case CameraPreset::NoseProfileRight: return "Nose Profile Right Close";
        case CameraPreset::NoseSubmentalClose: return "Nose Submental Close";
    }
    return "Custom";
}

} // namespace fb

