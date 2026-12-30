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
    std::string name, dir, video, bin, rootBin, solver;
    float fps = 30.0f, duration = 0.0f, trackedRatio = 0.0f, previewFps = 15.0f;
    int frames = 0, previewCount = 0;
    bool hasLandmarks = false;            // landmarks.npz: the take can be solved again without tracking
    // quality measures of the solve (-1: unknown, an older take)
    float reprojPx = -1.0f, skateCmS = -1.0f, cameraTiltDeg = 0.0f, solveS = 0.0f, trackS = 0.0f;
    std::string gravityFrom, tracker;     // where "up" came from (solver estimate or the user's upright edit), tracking model
    float smooth = 1.0f, lock = 1.0f;     // solver settings it was solved with (scales of the defaults)
    float srcHeightM = 0.0f;              // height of the body it was solved on; travel is rescaled to the character's height
    // corrections applied when the motion loads (take.json "correct"); no re-solve needed
    float tiltDeg = 0.0f, rollDeg = 0.0f, travel = 1.0f;
    bool inPlace = false;
    float srcLegFrac = 0.0f;              // leg / (leg + spine) of the solved body; travel follows the character's legs (0: by height)
    // time-range corrections applied by the next re-solve (take.json "edits", pipeline/mocap/edits.py); delete one and
    // solve again to undo it. type: ignore (part: head, left_arm, ..., legs, body), plant / free (part: left, right), hold
    struct Edit { std::string type, part; float start = 0.0f, end = 0.0f; };
    std::vector<Edit> edits;
    std::vector<float> frameFitPx;        // per frame: median px between the solve and the video (-1: not seen)
    std::vector<glm::vec2> contacts[2];   // left, right foot on the ground: [start, end] s
};
bool readVideoTake(const std::string& takeJson, VideoTake& out, std::string& err);
std::vector<VideoTake> listVideoTakes(const std::string& takesDir);              // newest first
std::string videoTakeMotion(const std::string& takeName);                       // "Video: <name>"
bool loadVideoTake(BodySystem& body, const VideoTake& take, std::string& err);  // registers (or replaces) its motion, corrected
bool saveVideoTakeCorrection(const VideoTake& take, std::string& err);          // writes tilt/roll/travel/in place to take.json
bool deleteVideoTake(const VideoTake& take, std::string& err);                  // removes the take folder
std::string videoTakeFrame(const VideoTake& take, float seconds);               // preview jpg nearest that take time, or ""
std::string videoTakeSafeName(const std::string& s);                            // the folder name video_to_clip.py uses

// One tracking or re-solve job at a time, in the background (the editor and the bridge stay responsive). The UI and the
// bridge start it; finishVideoJob, called on the main thread, loads the finished take once.
struct VideoJob {
    int id = 0;                           // 0: no job yet
    bool running = false, ok = false, resolve = false, addAtPlayhead = false, finished = false;
    std::string name, stage, error, takeJson;
    float progress = 0.0f;                // 0..1 of the current stage (tracking, solving)
    double seconds = 0.0;                 // elapsed
};
bool startVideoTrackJob(const std::string& video, const std::string& name, float start, float end, bool addAtPlayhead, std::string& err);
bool startVideoResolveJob(const VideoTake& take, float smooth, float lock, std::string& err);
const VideoJob& pollVideoJob();           // refreshes progress; never blocks
bool cancelVideoJob();                    // kills a running job (it then finishes with stage "cancelled"); false if none
// once per finished job: loads its take into the body and retires timeline clips baked from the old version. Returns true
// (and the take) only the first time it is called for a successful job.
bool finishVideoJob(BodySystem& body, Timeline* tl, VideoTake& out, std::string& err);
// bakes the take's (newly loaded) motion again into the timeline clips made from it: strips already placed update. Returns the count
int rebakeVideoTake(Timeline& tl, const BodySystem& body, const std::string& takeName);

}  // namespace fb
