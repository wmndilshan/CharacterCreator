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

// A video tracked into a motion by pipeline/video_to_clip.py: one folder with take.json, the pose bins and preview frames
// (the video with the tracked skeleton drawn on it). Loading one registers it as the library motion "Video: <name>".
struct VideoTake {
    std::string name, dir, video, bin, rootBin;
    float fps = 30.0f, duration = 0.0f, trackedRatio = 0.0f, previewFps = 15.0f;
    int frames = 0, previewCount = 0;
};
bool readVideoTake(const std::string& takeJson, VideoTake& out, std::string& err);
std::vector<VideoTake> listVideoTakes(const std::string& takesDir);              // newest first
std::string videoTakeMotion(const std::string& takeName);                       // "Video: <name>"
bool loadVideoTake(BodySystem& body, const VideoTake& take, std::string& err);  // registers (or replaces) its motion
std::string videoTakeFrame(const VideoTake& take, float seconds);               // preview jpg nearest that take time, or ""

}  // namespace fb
