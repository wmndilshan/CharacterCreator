#pragma once
// What the face does by itself on top of the pose that is being edited: eyes that move and blink on their own or follow the
// pointer, and the smile / laugh / teeth previews. It is laid over the pose for one evaluation and taken off again, so the
// saved pose, the timeline and undo never see it.
#include "AnatomyController.hpp"
#include "StudioParams.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace fb {

enum class EyeMotionMode { Off = 0, Idle = 1, Pointer = 2 };
enum class MouthPreview { None = 0, Inspect = 1, Smile = 2, Laugh = 3 };

struct EyeLive {
    float yaw = 0.0f, pitch = 0.0f;      // degrees added to the authored gaze
    float blink = 0.0f, squeeze = 0.0f;  // [0, 1] lid closing, and the lower lid that rises with it
};

// How eyes behave when nobody steers them. They jump (a jump takes 30 to 80 ms, longer for a wider one), rest for one to
// three seconds, glance away briefly, make tiny corrections while resting, and blink every few seconds, often with a jump.
class EyeMotion {
public:
    explicit EyeMotion(uint32_t seed = 20261u) : rng_(seed ? seed : 1u) {}

    // target: where the pointer is, as degrees relative to the authored gaze (Pointer mode only)
    const EyeLive& step(EyeMotionMode mode, float targetYaw, float targetPitch, float dt, bool blinks = true) {
        dt = std::clamp(dt, 0.0f, 0.1f);
        if (mode != mode_) {
            mode_ = mode;
            hold_ = 0.6f;
            away_ = false;
            startJump(0.0f, 0.0f);
            nextBlink_ = between(1.0f, 3.0f);
        }
        if (mode == EyeMotionMode::Off) {
            out_ = EyeLive{};
            yaw_ = pitch_ = 0.0f;
            jumpT_ = jumpLen_ = 0.0f;
            blinkT_ = -1.0f;
            return out_;
        }
        if (mode == EyeMotionMode::Pointer) follow(targetYaw, targetPitch, dt);
        else idle(dt);
        micro(dt);
        blink(blinks, dt);
        out_.yaw = yaw_ + microYaw_;
        out_.pitch = pitch_ + microPitch_;
        return out_;
    }

    static float jumpSeconds(float deg) { return 0.021f + 0.0022f * std::max(deg, 0.0f) + 0.012f; }   // main sequence of saccades

private:
    float rnd() {   // xorshift: the same seed gives the same eyes on every machine
        rng_ ^= rng_ << 13; rng_ ^= rng_ >> 17; rng_ ^= rng_ << 5;
        return float(rng_ & 0xffffffu) / float(0x1000000u);
    }
    float between(float a, float b) { return a + (b - a) * rnd(); }
    void startJump(float y, float p) {
        fromY_ = yaw_; fromP_ = pitch_; toY_ = y; toP_ = p;
        const float d = std::hypot(y - yaw_, p - pitch_);
        jumpLen_ = d < 0.05f ? 0.0f : jumpSeconds(d);
        jumpT_ = 0.0f;
        if (d > 9.0f && blinkT_ < 0.0f && rnd() < 0.35f) nextBlink_ = 0.0f;   // wide jumps tend to take a blink with them
    }
    bool jumping(float dt) {
        if (jumpLen_ <= 0.0f) return false;
        jumpT_ += dt;
        const float t = std::min(jumpT_ / jumpLen_, 1.0f), s = t * t * (3.0f - 2.0f * t);
        yaw_ = fromY_ + (toY_ - fromY_) * s;
        pitch_ = fromP_ + (toP_ - fromP_) * s;
        if (t >= 1.0f) jumpLen_ = 0.0f;
        return true;
    }
    void idle(float dt) {
        if (jumping(dt)) return;
        hold_ -= dt;
        if (hold_ > 0.0f) return;
        away_ = !away_;
        if (away_) {
            const float side = rnd() < 0.5f ? -1.0f : 1.0f;
            startJump(side * between(3.2f, 9.5f), between(-3.4f, 2.0f));
            hold_ = between(0.45f, 1.25f);
        } else {
            startJump(between(-0.7f, 0.7f), between(-0.5f, 0.5f));
            hold_ = between(1.1f, 2.9f);
        }
    }
    void follow(float ty, float tp, float dt) {
        const float d = std::hypot(ty - yaw_, tp - pitch_);
        if (jumping(dt)) return;
        if (d > 3.0f) { startJump(ty, tp); return; }
        const float k = 1.0f - std::exp(-14.0f * dt);
        yaw_ += (ty - yaw_) * k;
        pitch_ += (tp - pitch_) * k;
    }
    void micro(float dt) {
        const float k = std::exp(-2.6f * dt);
        microYaw_ *= k; microPitch_ *= k;
        nextMicro_ -= dt;
        if (nextMicro_ <= 0.0f) {
            microYaw_ += between(-0.38f, 0.38f);
            microPitch_ += between(-0.22f, 0.22f);
            nextMicro_ = between(0.27f, 1.0f);
        }
    }
    void blink(bool on, float dt) {
        if (blinkT_ < 0.0f) {
            out_.blink = out_.squeeze = 0.0f;
            nextBlink_ -= dt;
            if (!on || nextBlink_ > 0.0f) return;
            blinkT_ = 0.0f;
            depth_ = rnd() < 0.13f ? between(0.55f, 0.8f) : 1.0f;   // some blinks stay partial
        }
        blinkT_ += dt;
        // shut fast, a moment closed, open slower
        const float down = 0.085f, held = 0.035f, up = 0.21f;
        float c;
        if (blinkT_ < down) { const float t = blinkT_ / down; c = t * t * (3.0f - 2.0f * t); }
        else if (blinkT_ < down + held) c = 1.0f;
        else { const float t = std::min((blinkT_ - down - held) / up, 1.0f); c = (1.0f - t) * (1.0f - t) * (1.0f + 0.6f * t); }
        out_.blink = depth_ * c;
        out_.squeeze = 0.16f * out_.blink;
        if (blinkT_ >= down + held + up) {
            blinkT_ = -1.0f;
            out_.blink = out_.squeeze = 0.0f;
            nextBlink_ = rnd() < 0.11f ? 0.12f : between(1.7f, 6.0f);   // now and then a double blink
        }
    }

    uint32_t rng_;
    EyeMotionMode mode_ = EyeMotionMode::Off;
    EyeLive out_;
    float yaw_ = 0.0f, pitch_ = 0.0f, fromY_ = 0.0f, fromP_ = 0.0f, toY_ = 0.0f, toP_ = 0.0f, jumpT_ = 0.0f, jumpLen_ = 0.0f;
    float hold_ = 0.0f, microYaw_ = 0.0f, microPitch_ = 0.0f, nextMicro_ = 0.4f;
    float blinkT_ = -1.0f, nextBlink_ = 1.5f, depth_ = 1.0f;
    bool away_ = false;
};

// The way this person smiles, as face controls. amount 1 = a full smile; laugh opens the jaw and lifts the cheeks more.
inline void addSmile(ExpressionParams& e, const SmileStyle& s, float amount, bool laugh) {
    const float a = std::clamp(amount, 0.0f, 1.2f);
    auto up = [](float& v, float x) { v = std::clamp(v + x, 0.0f, 1.2f); };
    const float corner = a * (0.72f + 0.34f * s.cornerLift + (laugh ? 0.12f : 0.0f));
    const float skew = 0.38f * s.asymmetry;
    up(e.facs[2], corner * (1.0f + skew));                                     // corner up, left / right
    up(e.facs[3], corner * (1.0f - skew));
    up(e.facs[1], a * (0.22f + 0.42f * s.width));                              // wider
    up(e.facs[9], a * std::max(0.0f, 0.08f + 0.22f * s.width));
    up(e.facs[7], a * std::max(0.0f, 0.16f + 0.62f * s.gumExposure + (laugh ? 0.10f : 0.0f)));   // upper lip up: teeth, then gums
    up(e.facs[8], a * std::max(0.0f, 0.10f + 0.62f * s.lowerTeeth + (laugh ? 0.14f : 0.0f)));    // lower lip down
    const float cheek = a * std::max(0.0f, 0.34f + 0.6f * s.cheekLift + (laugh ? 0.2f : 0.0f));
    e.au[2] = std::clamp(e.au[2] + cheek * (1.0f + 0.5f * skew), 0.0f, 1.5f);
    e.au[3] = std::clamp(e.au[3] + cheek * (1.0f - 0.5f * skew), 0.0f, 1.5f);
    e.rigx[kRxThickUp] = std::clamp(e.rigx[kRxThickUp] - 0.7f * a * s.lipThinning, -1.0f, 1.0f);
    e.rigx[kRxThickLow] = std::clamp(e.rigx[kRxThickLow] - 0.55f * a * s.lipThinning, -1.0f, 1.0f);
    e.jawAngleDeg = std::clamp(e.jawAngleDeg + a * (laugh ? 11.0f : 3.0f) * (1.0f + s.jawOpen), 0.0f, 24.0f);
}

struct LivePose {
    EyeLive eyes;
    MouthPreview mouth = MouthPreview::None;
    SmileStyle smile;
    float inspectJawDeg = 15.0f;

    bool any() const {
        return mouth != MouthPreview::None || eyes.yaw != 0.0f || eyes.pitch != 0.0f || eyes.blink != 0.0f || eyes.squeeze != 0.0f;
    }
    void apply(ExpressionParams& e) const {
        e.eyeYawDeg = std::clamp(e.eyeYawDeg + eyes.yaw, -26.0f, 26.0f);
        e.eyePitchDeg = std::clamp(e.eyePitchDeg + eyes.pitch, -16.0f, 16.0f);
        e.eyelidBlinkL = std::max(e.eyelidBlinkL, eyes.blink);
        e.eyelidBlinkR = std::max(e.eyelidBlinkR, eyes.blink);
        e.rigx[kRxLowLidL] = std::clamp(e.rigx[kRxLowLidL] + eyes.squeeze, -0.6f, 1.0f);
        e.rigx[kRxLowLidR] = std::clamp(e.rigx[kRxLowLidR] + eyes.squeeze, -0.6f, 1.0f);
        if (mouth == MouthPreview::Smile || mouth == MouthPreview::Laugh) addSmile(e, smile, 1.0f, mouth == MouthPreview::Laugh);
        if (mouth == MouthPreview::Inspect) {   // the lips out of the way, both rows of teeth in view
            e.jawAngleDeg = std::max(e.jawAngleDeg, inspectJawDeg);
            e.facs[7] = std::max(e.facs[7], 0.95f);
            e.facs[8] = std::max(e.facs[8], 2.0f);
            e.facs[1] = std::max(e.facs[1], 0.55f);
        }
    }
};

// Lays the live pose over the parameters for as long as it exists.
class LivePoseScope {
public:
    LivePoseScope(ExpressionParams& e, const LivePose& p) : e_(e), on_(p.any()) {
        if (!on_) return;
        yaw_ = e.eyeYawDeg; pitch_ = e.eyePitchDeg; bl_ = e.eyelidBlinkL; br_ = e.eyelidBlinkR; jaw_ = e.jawAngleDeg;
        std::copy(e.facs, e.facs + 20, facs_);
        std::copy(e.au, e.au + 6, au_);
        std::copy(e.rigx, e.rigx + kRxCount, rigx_);
        p.apply(e);
    }
    ~LivePoseScope() {
        if (!on_) return;
        e_.eyeYawDeg = yaw_; e_.eyePitchDeg = pitch_; e_.eyelidBlinkL = bl_; e_.eyelidBlinkR = br_; e_.jawAngleDeg = jaw_;
        std::copy(facs_, facs_ + 20, e_.facs);
        std::copy(au_, au_ + 6, e_.au);
        std::copy(rigx_, rigx_ + kRxCount, e_.rigx);
    }
    LivePoseScope(const LivePoseScope&) = delete;
    LivePoseScope& operator=(const LivePoseScope&) = delete;

private:
    ExpressionParams& e_;
    bool on_;
    float yaw_ = 0, pitch_ = 0, bl_ = 0, br_ = 0, jaw_ = 0, facs_[20], au_[6], rigx_[kRxCount];
};

}  // namespace fb
