#pragma once
/// @file PipelineRunner.hpp
/// Running the Python pipeline (pipeline/*.py) from the editor.
///
/// Scripts run with the project's virtual-environment interpreter (cc::platform::pythonExecutable), from the
/// repository root, with an argument vector (no shell) and their output appended to a log under artifacts/logs/.
/// Writable results go under artifacts/, never into the asset folders: those are verified against
/// MANIFEST.sha256 and may be a read-only, shared checkout.
#include "cc/platform/Platform.hpp"
#include "cc/platform/ProjectPaths.hpp"

#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

namespace cc::app {

/// <project>/artifacts/<sub>, created on demand.
inline std::filesystem::path artifactsDir(const std::string& sub) {
    std::filesystem::path d = cc::platform::projectRoot() / "artifacts" / sub;
    std::error_code ec;
    std::filesystem::create_directories(d, ec);
    return d;
}

/// Run pipeline/<script> with `args` and wait. Returns the exit code (-1: could not start; *err says why).
inline int runPipelineScript(const std::string& script, std::vector<std::string> args, const std::string& logName,
                             std::string* err = nullptr) {
    const std::filesystem::path root = cc::platform::projectRoot();
    cc::platform::ProcessSpec ps;
    ps.program = cc::platform::pythonExecutable(root);
    ps.args.push_back(cc::platform::toUtf8(root / "pipeline" / script));
    ps.args.insert(ps.args.end(), args.begin(), args.end());
    ps.workingDir = root;
    ps.env = {{"MPLCONFIGDIR", cc::platform::toUtf8(std::filesystem::temp_directory_path())}, {"PYTHONUTF8", "1"}};
    ps.outputLog = artifactsDir("logs") / logName;
    return cc::platform::runProcess(ps, err);
}

/// video -> MediaPipe pose -> motion graph JSON (pipeline/video_to_motion_graph.py). Returns the graph path or "".
inline std::string importVideoMotionGraph(const std::string& videoPath, std::string* err = nullptr) {
    const std::string out = cc::platform::toUtf8(artifactsDir("motion") / "imported_mp_graph.json");
    const int rc = runPipelineScript("video_to_motion_graph.py", {videoPath, "--out-graph", out}, "video_to_motion.log", err);
    if (rc != 0 && err && err->empty()) *err = "video_to_motion_graph.py failed (artifacts/logs/video_to_motion.log)";
    return rc == 0 ? out : std::string();
}

/// video (trimmed to [start, end] seconds; end 0 = to the end) -> tracked take folder (pipeline/video_to_clip.py).
/// Returns <artifacts>/motion/takes/<name>/take.json, or "" (*err says why).
inline std::string trackVideoTake(const std::string& videoPath, const std::string& name, float start, float end,
                                  std::string* err = nullptr) {
    std::vector<std::string> args{videoPath, "--out-dir", cc::platform::toUtf8(artifactsDir("motion/takes"))};
    if (!name.empty()) { args.push_back("--name"); args.push_back(name); }
    args.push_back("--start"); args.push_back(std::to_string(start));
    args.push_back("--end"); args.push_back(std::to_string(end));
    const int rc = runPipelineScript("video_to_clip.py", args, "video_to_clip.log", err);
    if (rc != 0) {
        if (err && err->empty())
            *err = rc == 3 ? "no person was tracked in the video" : "video tracking failed (artifacts/logs/video_to_clip.log)";
        return {};
    }
    // the script names the folder from --name (or the video's file name) the same way: find the newest take.json
    std::filesystem::path best;
    std::filesystem::file_time_type bt{};
    std::error_code ec;
    for (const auto& e : std::filesystem::directory_iterator(artifactsDir("motion/takes"), ec)) {
        const auto tj = e.path() / "take.json";
        if (std::filesystem::exists(tj, ec) && (best.empty() || std::filesystem::last_write_time(tj, ec) > bt)) {
            best = tj;
            bt = std::filesystem::last_write_time(tj, ec);
        }
    }
    if (best.empty() && err) *err = "video_to_clip.py wrote no take.json";
    return best.empty() ? std::string() : cc::platform::toUtf8(best);
}

}  // namespace cc::app
