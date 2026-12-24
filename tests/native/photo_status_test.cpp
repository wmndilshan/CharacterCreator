// photo dialog result text (app/include/photo_status.hpp): structured and legacy profile results, long and multiple
// reasons, front-only builds, bridge-started builds, refusals and malformed metadata.
// Build target: photo_status_test (app/CMakeLists.txt). One line per check, exit 1 on failure.
#include "photo_status.hpp"

#include <cstdio>
#include <string>

using nlohmann::json;
using cc::describePhotoResult;
using cc::PhotoInputs;

static int gFail = 0, gPass = 0;
static void check(const char* name, bool ok, const std::string& got = "") {
    std::printf("%s %s%s%s\n", ok ? "ok  " : "FAIL", name, ok ? "" : "  got: ", ok ? "" : got.c_str());
    (ok ? gPass : gFail)++;
}
static bool has(const std::vector<std::string>& v, const std::string& s) {
    for (const auto& x : v) if (x == s) return true;
    return false;
}
static std::string join(const std::vector<std::string>& v) {
    std::string o;
    for (const auto& x : v) o += "[" + x + "]";
    return o;
}

int main() {
    // 1. the live phase-5 build's metadata (summary only, before profile_status existed)
    const std::string wsum = "Side profiles - left: used; right: left out (profile not explained by any camera (residual 1.378 x face height > 0.3))";
    json wm = {{"ok", true}, {"profile_summary", wsum},
               {"photo_views", {{"views", {{"front", {{"source", "/data/scans/washington_plaster/front.png"}}},
                                           {"left", {{"source", "/data/scans/washington_plaster/left.png"}}},
                                           {"right", {{"source", "/data/scans/washington_plaster/right.png"}}}}}}}};
    auto r = describePhotoResult(wm, PhotoInputs{"", "", "", "agent"});
    check("legacy: headline names both decisions", r.headline == "3D Human built from photo - left used, right left out", r.headline);
    check("legacy: left used", has(r.detail, "Left profile: used"), join(r.detail));
    check("legacy: right left out", has(r.detail, "Right profile: left out"), join(r.detail));
    check("legacy: full reason kept", has(r.detail, "    Reason: profile not explained by any camera (residual 1.378 x face height > 0.3)"), join(r.detail));
    check("legacy: geometry source", has(r.detail, "Geometry: front photo + left profile"), join(r.detail));
    check("legacy: inputs from metadata, started by bridge", has(r.detail, "Inputs (started by the assistant / bridge):") &&
          has(r.detail, "    left: left.png") && has(r.detail, "    right: right.png") && has(r.detail, "    front: front.png"), join(r.detail));
    check("legacy: copy text holds the raw summary and full paths", r.fullText.find(wsum) != std::string::npos &&
          r.fullText.find("/data/scans/washington_plaster/right.png") != std::string::npos);
    check("legacy: flags", r.ok && r.hasProfiles && r.profileDropped);

    // 2. structured status with a measured value: short reason + residual against its limit
    json sm = {{"ok", true}, {"profile_status", {{"schema", "cc_profile_status_v1"}, {"views", json::array({
        {{"side", "left"}, {"status", "used"}, {"step", ""}, {"reason", ""}, {"value", nullptr}, {"limit", nullptr}, {"path", "/p/l.png"}},
        {{"side", "right"}, {"status", "left_out"}, {"step", "camera_check"},
         {"reason", "profile not explained by any camera (residual 1.378 x face height > 0.3)"}, {"value", 1.3778}, {"limit", 0.3}, {"path", "/p/r.png"}}})}}}};
    r = describePhotoResult(sm, PhotoInputs{"/p/f.png", "", "", "dialog"});
    check("structured: short reason", has(r.detail, "    Reason: profile not explained by any camera"), join(r.detail));
    check("structured: residual vs allowed", has(r.detail, "    Residual 1.378 x face height (allowed 0.30)"), join(r.detail));
    check("structured: inputs from profile_status paths", has(r.detail, "    left: l.png") && has(r.detail, "    right: r.png"), join(r.detail));
    check("structured: dialog-started build has no source tag", has(r.detail, "Inputs:"), join(r.detail));

    // 3. candidate rejected with several reasons: the fallback head is reported as front-only
    json cm = {{"ok", true}, {"profile_status", {{"views", json::array({
        {{"side", "left"}, {"status", "not_used"}, {"step", "fit_check"},
         {"reason", "front landmark RMS 15.49 -> 17.04 px; face moved 11.28 mm (> 4.0)"}}})}}}};
    r = describePhotoResult(cm, PhotoInputs{});
    check("multi-reason: both reasons", has(r.detail, "    Reason: front landmark RMS 15.49 -> 17.04 px; face moved 11.28 mm (> 4.0)"), join(r.detail));
    check("multi-reason: not used wording", has(r.detail, "Left profile: not used (the profile fit was rejected)"), join(r.detail));
    check("multi-reason: geometry is front only", has(r.detail, "Geometry: front photo only (no side profile was used)"), join(r.detail));

    // 4. legacy summary whose reason itself contains "; " splits only at top level
    json lm = {{"ok", true}, {"profile_summary", "Side profiles - left: not used (front landmark RMS 1 -> 2 px; face moved 5.00 mm (> 4.0)); right: used"}};
    r = describePhotoResult(lm, PhotoInputs{});
    check("legacy nested ';': two sides", has(r.detail, "Left profile: not used (the profile fit was rejected)") && has(r.detail, "Right profile: used"), join(r.detail));
    check("legacy nested ';': reason intact", has(r.detail, "    Reason: front landmark RMS 1 -> 2 px; face moved 5.00 mm (> 4.0)"), join(r.detail));

    // 5. front-only build from the dialog: unchanged, no details box
    r = describePhotoResult(json{{"ok", true}}, PhotoInputs{"/p/f.png", "", "", "dialog"});
    check("front-only: plain headline", r.headline == "3D Human built from photo", r.headline);
    check("front-only: no details", r.detail.empty(), join(r.detail));
    check("front-only: flags", r.ok && !r.hasProfiles && !r.profileDropped);

    // 6. front-only build started by the bridge: the inputs are shown, tagged with their source
    r = describePhotoResult(json{{"ok", true}}, PhotoInputs{"/p/f.png", "", "", "agent"});
    check("loaded front-only: no details", describePhotoResult(json{{"ok", true}}, PhotoInputs{"/p/f.png", "", "", "loaded"}).detail.empty());
    check("agent front-only: inputs shown", has(r.detail, "Inputs (started by the assistant / bridge):") && has(r.detail, "    front: f.png"), join(r.detail));

    // 7. refusals: short in the headline, long in the details
    r = describePhotoResult(json{{"ok", false}, {"error", "No face detected"}}, PhotoInputs{});
    check("short error in headline", r.headline == "No face detected" && r.detail.empty(), r.headline);
    const std::string longErr = "The front photo is a side profile (estimated yaw -80 deg), not a front portrait: put it in the left profile slot and add a frontal photo.";
    r = describePhotoResult(json{{"ok", false}, {"error", longErr}}, PhotoInputs{});
    check("long error: short headline", r.headline == "Photo not built - see details", r.headline);
    check("long error: full text in details", has(r.detail, longErr), join(r.detail));

    // 8. malformed metadata never throws and degrades to less detail
    r = describePhotoResult(json{{"ok", true}, {"profile_status", "broken"}, {"profile_summary", 7}}, PhotoInputs{});
    check("malformed: plain success", r.ok && r.headline == "3D Human built from photo" && !r.hasProfiles, r.headline);
    r = describePhotoResult(json{{"ok", true}, {"profile_status", {{"views", json::array({1, "x", {{"side", "left"}}, {{"side", "right"}, {"status", "left_out"}, {"value", "1.3"}, {"limit", 0.3}}})}}}}, PhotoInputs{});
    check("malformed views: valid entry kept, no residual line for a non-number", has(r.detail, "Right profile: left out") && r.detail.size() >= 2 &&
          r.detail[1].find("Residual") == std::string::npos, join(r.detail));
    r = describePhotoResult(json::array({1, 2}), PhotoInputs{});
    check("non-object meta: failure headline", !r.ok && r.headline == "Photo reconstruction failed", r.headline);
    r = describePhotoResult(json(nullptr), PhotoInputs{});
    check("null meta: failure headline", !r.ok && !r.headline.empty(), r.headline);
    r = describePhotoResult(json{{"ok", true}, {"photo_views", "x"}}, PhotoInputs{"", "", "", "loaded"});
    check("malformed photo_views: no inputs, no throw", r.ok, r.headline);

    // 9. gate off and right-only (mirror of the left case)
    r = describePhotoResult(json{{"ok", true}, {"profile_summary", "Side profiles - right: used (quality gate off)"}}, PhotoInputs{});
    check("gate off wording", has(r.detail, "Right profile: used (quality gate off)") && !r.profileDropped, join(r.detail));
    check("right-only geometry", has(r.detail, "Geometry: front photo + right profile"), join(r.detail));
    r = describePhotoResult(json{{"ok", true}, {"profile_summary", "Side profiles - left: used; right: used"}}, PhotoInputs{});
    check("both used: plural geometry", has(r.detail, "Geometry: front photo + left + right profiles"), join(r.detail));

    // 10. a three-quarter photo in a side slot (phase 12): an extra view, not a dropped profile
    json em = {{"ok", true}, {"profile_status", {{"views", json::array({
        {{"side", "left"}, {"status", "extra_view"}, {"step", "pose_check"}, {"reason", "The left photo is a three-quarter view"}}})}}}};
    r = describePhotoResult(em, PhotoInputs{});
    check("extra view: headline", r.headline == "3D Human built from photo - left used as extra view", r.headline);
    check("extra view: detail, geometry, not dropped", has(r.detail, "Left photo: used as an extra view of the face (it is not a side profile)") &&
          has(r.detail, "Geometry: front photo + left extra view") && !r.profileDropped, join(r.detail));
    em["profile_status"]["views"].push_back({{"side", "right"}, {"status", "used"}});
    r = describePhotoResult(em, PhotoInputs{});
    check("extra view + profile: both named", has(r.detail, "Geometry: front photo + right profile + left extra view"), join(r.detail));

    // 10b. phase 13: the face was measured from the photos' skin detail, or why it was not
    r = describePhotoResult(json{{"ok", true}, {"photo_stereo", {{"accepted", true}, {"photos", {"front", "aux1", "aux2"}}}}}, PhotoInputs{});
    check("stereo used", has(r.detail, "Face shape: measured from 3 photos"), join(r.detail));
    r = describePhotoResult(json{{"ok", true}, {"photo_stereo", {{"accepted", false}, {"reason", "needs a half-turned photo from each side"}}}}, PhotoInputs{});
    check("stereo not used: reason", has(r.detail, "Face shape: estimated, not measured (needs a half-turned photo from each side)"), join(r.detail));
    r = describePhotoResult(json{{"ok", true}, {"photo_stereo", {{"accepted", false}, {"reason", "one photo"}}}}, PhotoInputs{});
    check("one photo: nothing to say", join(r.detail).find("Face shape") == std::string::npos, join(r.detail));

    // 11. a photo of someone else, refused by the identity estimate
    json im = {{"ok", true}, {"identity_prior", {{"auto", {{"warnings", json::array({"The left photo does not look like the person in the front photo.", 3})}}}}}};
    r = describePhotoResult(im, PhotoInputs{});
    check("identity warning shown, non-text ignored", has(r.detail, "Warning: The left photo does not look like the person in the front photo."), join(r.detail));
    r = describePhotoResult(json{{"ok", true}, {"identity_prior", {{"auto", "x"}}}}, PhotoInputs{});
    check("malformed identity_prior: no throw", r.ok, r.headline);

    std::printf("{\"pass\": %d, \"fail\": %d}\n", gPass, gFail);
    return gFail ? 1 : 0;
}
