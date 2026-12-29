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

/// Run pipeline/<script> with `args` and wait. Returns the exit code (-1: could not start, *err says why;
/// cc::platform::kCancelled when *cancel turned true).
inline int runPipelineScript(const std::string& script, std::vector<std::string> args, const std::string& logName,
                             std::string* err = nullptr, const std::atomic<bool>* cancel = nullptr) {
    const std::filesystem::path root = cc::platform::projectRoot();
    cc::platform::ProcessSpec ps;
    ps.program = cc::platform::pythonExecutable(root);
    ps.args.push_back(cc::platform::toUtf8(root / "pipeline" / script));
    ps.args.insert(ps.args.end(), args.begin(), args.end());
    ps.workingDir = root;
    ps.env = {{"MPLCONFIGDIR", cc::platform::toUtf8(std::filesystem::temp_directory_path())}, {"PYTHONUTF8", "1"}};
    ps.outputLog = artifactsDir("logs") / logName;
    return cc::platform::runProcess(ps, err, cancel);
}

/// video -> MediaPipe pose -> motion graph JSON (pipeline/video_to_motion_graph.py). Returns the graph path or "".
inline std::string importVideoMotionGraph(const std::string& videoPath, std::string* err = nullptr) {
    const std::string out = cc::platform::toUtf8(artifactsDir("motion") / "imported_mp_graph.json");
    const int rc = runPipelineScript("video_to_motion_graph.py", {videoPath, "--out-graph", out}, "video_to_motion.log", err);
    if (rc != 0 && err && err->empty()) *err = "video_to_motion_graph.py failed (artifacts/logs/video_to_motion.log)";
    return rc == 0 ? out : std::string();
}

}  // namespace cc::app
