#pragma once
// The motions and facial expressions the timeline can use, and how they become strips on it. Built-in motions (procedural and
// captured) are baked once per timeline into a key-reduced clip; every strip of the same motion shares it. The Animation
// panels, the command bridge and the agent all go through these functions.
#include "Timeline.hpp"

#include <glm/glm.hpp>
#include <string>
#include <vector>

namespace fb {

class BodySystem;
struct ExpressionParams;

struct MotionItem {
    std::string name;
    std::string category;            // "Move", "Dance", "Gesture", "Exercise", or the expression library's category
    float duration = 0.0f;           // seconds of one loop
    bool face = false;               // an expression, not a body motion
};
std::vector<MotionItem> motionLibrary(const BodySystem* body);      // body motions, then expressions

// Puts a library item on the timeline at `start` (the next free place on that layer when it is taken; layer < 0: chosen).
// Neighbouring motions overlap by `fade` seconds and cross-fade. Returns the strip, -1 when the name is unknown.
int addLibraryStrip(Timeline& tl, const BodySystem* body, const std::string& name, float start, int layer = -1, float fade = 0.35f,
                    float seconds = 0.0f);
// Bakes what plays live (the active motion, or `seconds` of the motion graph) onto the timeline and stops the live player
int liveToTimeline(Timeline& tl, BodySystem& body, float seconds, float start);
bool liveMotionActive(const BodySystem* body);

// drops keys the remaining ones reproduce within tol (linear segments)
void reduceKeys(TimelineTrack& tr, float tol);

// stick figure: joint positions (root at 0, y up, facing +z) of a library motion or of a clip at a time; for thumbnails
struct StickPose { glm::vec3 p[24]; bool ok = false; };
StickPose stickOfMotion(const BodySystem& body, const std::string& name, double t);
StickPose stickOfClip(const NlaClip& clip, float t);

}  // namespace fb
