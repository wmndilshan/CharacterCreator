#pragma once

#include "../geometry/Math.h"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>
#include <glm/gtc/quaternion.hpp>

namespace clo3d {

struct AnimationTransform {
    Vec3 translation{0.0f};
    glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
    Vec3 scale{1.0f};
};

inline AnimationTransform interpolate(const AnimationTransform& a,
                                      const AnimationTransform& b,
                                      float alpha) {
    const float t = std::clamp(alpha, 0.0f, 1.0f);
    AnimationTransform out;
    out.translation = glm::mix(a.translation, b.translation, t);
    out.rotation = glm::normalize(glm::slerp(a.rotation, b.rotation, t));
    out.scale = glm::mix(a.scale, b.scale, t);
    return out;
}

struct AnimationKeyframe {
    float timeSeconds = 0.0f;
    AnimationTransform value;
};

class AnimationChannel {
public:
    void addKeyframe(float timeSeconds, const AnimationTransform& value) {
        keyframes_.push_back({timeSeconds, value});
        if (keyframes_.size() < 2 || keyframes_[keyframes_.size() - 2].timeSeconds <= timeSeconds) return;
        std::sort(keyframes_.begin(), keyframes_.end(),
                  [](const auto& lhs, const auto& rhs) { return lhs.timeSeconds < rhs.timeSeconds; });
    }

    AnimationTransform evaluate(float timeSeconds) const {
        if (keyframes_.empty()) return {};
        if (timeSeconds <= keyframes_.front().timeSeconds) return keyframes_.front().value;
        if (timeSeconds >= keyframes_.back().timeSeconds) return keyframes_.back().value;
        // First keyframe with time >= timeSeconds (keyframes are kept sorted by addKeyframe).
        const auto it = std::lower_bound(keyframes_.begin(), keyframes_.end(), timeSeconds,
                                         [](const AnimationKeyframe& k, float t) { return k.timeSeconds < t; });
        const auto& b = *it;
        const auto& a = *(it - 1);
        const float span = std::max(b.timeSeconds - a.timeSeconds, 1e-8f);
        return interpolate(a.value, b.value, (timeSeconds - a.timeSeconds) / span);
    }

    const std::vector<AnimationKeyframe>& keyframes() const { return keyframes_; }

private:
    std::vector<AnimationKeyframe> keyframes_;
};

class AnimationClip {
public:
    explicit AnimationClip(float durationSeconds = 0.0f) : durationSeconds_(std::max(0.0f, durationSeconds)) {}

    void setDuration(float durationSeconds) { durationSeconds_ = std::max(0.0f, durationSeconds); }
    float durationSeconds() const { return durationSeconds_; }

    AnimationChannel& channel(size_t jointIndex) {
        if (jointIndex >= channels_.size()) channels_.resize(jointIndex + 1);
        return channels_[jointIndex];
    }

    const AnimationChannel* channel(size_t jointIndex) const {
        return jointIndex < channels_.size() ? &channels_[jointIndex] : nullptr;
    }

    AnimationTransform evaluate(size_t jointIndex, float timeSeconds,
                               const AnimationTransform& fallback = {}) const {
        const AnimationChannel* c = channel(jointIndex);
        return c && !c->keyframes().empty() ? c->evaluate(timeSeconds) : fallback;
    }

private:
    float durationSeconds_ = 0.0f;
    std::vector<AnimationChannel> channels_;
};

class AnimationPlayer {
public:
    void setClip(const AnimationClip* clip) { clip_ = clip; }
    void setPlaying(bool playing) { playing_ = playing; }
    void setLooping(bool looping) { looping_ = looping; }
    void setSpeed(float speed) { speed_ = std::max(0.0f, speed); }
    bool playing() const { return playing_; }
    bool looping() const { return looping_; }
    float speed() const { return speed_; }
    float timeSeconds() const { return timeSeconds_; }

    void seek(float timeSeconds) {
        timeSeconds_ = clip_ ? clampTime(timeSeconds) : std::max(0.0f, timeSeconds);
    }

    void advance(float deltaSeconds) {
        if (!playing_) return;
        timeSeconds_ += std::max(0.0f, deltaSeconds) * speed_;
        if (clip_ && clip_->durationSeconds() > 0.0f) {
            if (looping_) {
                timeSeconds_ = std::fmod(timeSeconds_, clip_->durationSeconds());
            } else if (timeSeconds_ >= clip_->durationSeconds()) {
                timeSeconds_ = clip_->durationSeconds();
                playing_ = false;
            }
        }
    }

private:
    float clampTime(float t) const {
        if (!clip_ || clip_->durationSeconds() <= 0.0f) return std::max(0.0f, t);
        if (looping_) return std::fmod(std::max(0.0f, t), clip_->durationSeconds());
        return std::clamp(t, 0.0f, clip_->durationSeconds());
    }

    const AnimationClip* clip_ = nullptr;
    float timeSeconds_ = 0.0f;
    float speed_ = 1.0f;
    bool playing_ = false;
    bool looping_ = true;
};

} // namespace clo3d
