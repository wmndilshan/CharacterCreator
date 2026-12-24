#pragma once
// keyframe animation timeline. A track is a float channel identified by a stable id ("body.j16.z",
// "face.smile", ...); channels are bound to live character state by the editor (see TimelineChannels in the UI), so
// keys always drive the real rig/expression parameters. Interpolation per key: linear, smooth (Catmull-Rom Hermite,
// clamped tangents at the ends) or step.
// Bezier keys with editable handles (F-curves), easing modes, and an NLA layer: clips (stored actions) placed as
// strips with offset, speed, repeats, influence, blend in/out and replace/add blending. The NLA is evaluated under the
// active action (the keyed tracks), as in Blender: a channel keyed in the action overrides the strips.
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace fb {

enum class KeyInterp : int { Linear = 0, Smooth = 1, Step = 2, Bezier = 3, EaseIn = 4, EaseOut = 5, EaseInOut = 6 };
constexpr int kKeyInterpCount = 7;
const char* keyInterpName(KeyInterp k);

struct TimelineKey {
    float t = 0.0f;
    float v = 0.0f;
    KeyInterp interp = KeyInterp::Smooth;   // interpolation of the segment that starts at this key
    // Phase 18 Bezier handles, offsets from the key (left: lt <= 0, right: rt >= 0). handleMode 0 = auto (computed from
    // the neighbours, like Smooth), 1 = free (edited in the Graph Editor), 2 = aligned (editing one side mirrors the other)
    float lt = 0.0f, lv = 0.0f, rt = 0.0f, rv = 0.0f;
    int handleMode = 0;
    bool selected = false;                  // dope sheet / graph editor selection (not serialized)
};

struct TimelineTrack {
    std::string id;
    std::vector<TimelineKey> keys;   // sorted by t
    bool muted = false;              // channel visibility/mute in the editors (muted tracks are not applied)
    float evaluate(float t) const;
    int keyAt(float t, float eps) const;            // index of a key within eps of t, -1 if none
    void setKey(float t, float v, KeyInterp interp, float eps);
    bool removeKeyAt(float t, float eps);
    void sortKeys();
    void autoHandles();                             // recompute auto (handleMode 0) handles
    void handlesOf(size_t i, float& lt, float& lv, float& rt, float& rv) const;   // effective handles
};

struct TimelineChannel {
    std::string id;
    std::string label;
    std::string group;               // "Body", "Face", "Gaze", ...
    float lo = -1.0f, hi = 1.0f;     // display range in the curve editor
    std::function<float()> get;
    std::function<void(float)> set;
    std::string unit;                // "deg", "m" or "" (normalised weight); graph axes never mix units
};
// unit of a channel id (same rule as buildCharacterChannels): joint / jaw / gaze angles in degrees, root in metres
const char* channelUnit(const std::string& id);

// Phase 18 NLA
struct NlaClip {
    std::string name;
    float length = 1.0f;             // seconds (last key time, at least one frame)
    std::vector<TimelineTrack> tracks;
    std::string source;              // library item it was made from ("motion:Walk ...", "expression:..."): reused, not baked twice
};

struct NlaStrip {
    std::string name;
    int clip = 0;
    int layer = 0;                   // evaluated bottom (0) to top
    float start = 0.0f;              // seconds on the scene timeline
    float clipIn = 0.0f;             // trimmed part of the clip that plays, in clip seconds
    float clipOut = -1.0f;           // < 0: the clip's end
    float speed = 1.0f;              // playback rate (>0)
    int repeats = 1;
    float influence = 1.0f;
    float blendIn = 0.0f, blendOut = 0.0f;   // seconds of linear fade
    int blend = 0;                   // 0 replace, 1 add
    bool muted = false;
    bool selected = false;
    float out(const std::vector<NlaClip>& clips) const;    // resolved clipOut
    float cycle(const std::vector<NlaClip>& clips) const;  // seconds of one repeat on the scene timeline
    float end(const std::vector<NlaClip>& clips) const;
};

class Timeline {
public:
    std::vector<TimelineTrack> tracks;
    float duration = 4.0f;           // seconds
    float fps = 30.0f;
    float time = 0.0f;
    float speed = 1.0f;
    bool playing = false;
    bool loop = true;
    float rangeStart = 0.0f;         // Phase 18 playback range (preview range) within [0, duration]
    float rangeEnd = -1.0f;          // < 0: duration
    KeyInterp defaultInterp = KeyInterp::Smooth;
    std::vector<NlaClip> clips;      // Phase 18
    std::vector<NlaStrip> strips;
    bool nlaEnabled = true;
    // body joints whose x/y/z action tracks share key times interpolate their ORIENTATION (quaternion slerp along
    // the shortest arc). The slerp parameter of a segment is the normalised progress of its dominant-axis curve, so easing,
    // Bezier handles and step keys keep shaping the timing. false = independent Euler curves (Phase 15-19 behaviour).
    bool quatJoints = true;

    TimelineTrack* find(const std::string& id);
    const TimelineTrack* find(const std::string& id) const;
    TimelineTrack& getOrAdd(const std::string& id);
    bool hasKeys() const;
    bool hasAnimation() const { return hasKeys() || (nlaEnabled && !strips.empty()); }
    // Key the given channels at the current time. onlyChanged: skip channels whose value equals their current curve
    // (or is ~0 when the channel has no track yet) so "Key All" does not litter static channels.
    int keyChannels(const std::vector<TimelineChannel>& ch, bool onlyChanged);
    int deleteKeysAt(float t);
    // Drive every bound channel that has a track or NLA strips. Returns the number of channels written.
    // A channel that stops being animated (its strip or last key was removed) returns to the value it had before.
    int apply(const std::vector<TimelineChannel>& ch);
    bool drivesChannels() const { return !rest_.empty(); }    // apply() still has values to hand back
    void forgetRest() { rest_.clear(); }                      // another character was loaded: its values are the new rest
    bool evaluateChannel(const std::string& id, float t, float& out) const;   // action over NLA; false if not animated
    // orientation-interpolated joint (body.jN.*) Euler degrees at t; false when the joint is not quaternion-keyed
    bool evaluateJointQuat(int joint, float t, float outDeg[3]) const;
    bool advance(double dt);         // true when time moved
    float snap(float t) const;       // to the frame grid
    float playEnd() const { return rangeEnd < 0.0f ? duration : std::min(rangeEnd, duration); }
    std::vector<float> keyTimes() const;

    // NLA
    int pushDownAction(const std::string& name);    // stores the action as a clip + strip at 0 on a new top layer
    int addStrip(int clip, float start, int layer);
    int stripAt(int layer, float t) const;
    // seconds over which strip i fades in: its own blend, or the overlap with an earlier strip of its layer (cross-fade)
    float fadeIn(size_t i) const;
    // clip time and weight of strip i at scene time t; false outside the strip
    bool stripTime(size_t i, float t, float& local, float& weight) const;
    int splitStrip(int strip, float t);             // cuts at t; index of the right part, -1 when t is not inside
    int duplicateStrip(int strip);                  // copy placed behind the original
    void removeStrip(int strip);                    // library clips nothing uses any more go with it
    bool unpackStrip(int strip);                    // the strip's motion becomes editable keys of the action
    int freeLayer(float a, float b, float overlap, bool face) const;   // lowest layer of that kind with room for [a, b]
    bool faceClip(int clip) const;                  // the clip moves no body channel

    std::string toJson() const;
    bool fromJson(const std::string& text);

private:
    bool evaluateNla(const std::string& id, float t, float& out) const;
    std::map<std::string, float> rest_;             // values the driven channels had before the timeline moved them
};

}  // namespace fb

namespace fb {
struct ExpressionParams;
class BodySystem;
// Channels of the character: body joints (24 x 3 Euler degrees + root height), facial expression, gaze. Getters/setters
// write the live ExpressionParams / BodySystem pose, so the timeline drives the real rig.
std::vector<TimelineChannel> buildCharacterChannels(ExpressionParams* expr, BodySystem* body);
}  // namespace fb
