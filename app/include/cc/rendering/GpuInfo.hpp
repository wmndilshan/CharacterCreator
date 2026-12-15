#pragma once
/// @file GpuInfo.hpp
/// Identification of the OpenGL device that actually owns the editor's context.
///
/// On NVIDIA Optimus laptops (e.g. GTX 950M + Intel HD 530) the program exports NvOptimusEnablement (see
/// GpuInfo.cpp) to *request* the discrete GPU, but Windows graphics settings or the NVIDIA control panel can
/// override that. The only proof of which GPU renders is GL_RENDERER read from the live context, so the editor
/// queries it after context creation, logs it, writes it into every capture/benchmark artefact and exposes it over
/// the bridge (studio.gpu).
#include <nlohmann/json.hpp>

#include <string>

namespace cc::rendering {

enum class GpuVendor { Unknown, Nvidia, Amd, Intel, Microsoft, Mesa };

struct GpuInfo {
    std::string vendor;          ///< GL_VENDOR
    std::string renderer;        ///< GL_RENDERER
    std::string version;         ///< GL_VERSION
    std::string glsl;            ///< GL_SHADING_LANGUAGE_VERSION
    int major = 0, minor = 0;    ///< context version actually obtained
    bool coreProfile = false;
    int maxTextureSize = 0;
    int maxSamples = 0;
    int maxUniformBlockSize = 0;
    int maxVertexUniformComponents = 0;
    int maxFragmentUniformComponents = 0;
    int maxTextureImageUnits = 0;
    int maxColorAttachments = 0;
    int numExtensions = 0;
    bool hasTimerQuery = false;            ///< GL_ARB_timer_query (GPU pass timings)
    bool hasNvMemoryInfo = false;          ///< GL_NVX_gpu_memory_info (VRAM figures)
    int vramTotalKiB = 0;                  ///< NVX dedicated video memory (0 when unknown)
    int vramAvailableKiB = 0;              ///< NVX current available (0 when unknown)
    GpuVendor kind = GpuVendor::Unknown;
    bool softwareRenderer = false;         ///< "GDI Generic" / llvmpipe / Microsoft Basic Render Driver
};

/// Query the current context (call on the thread that owns it, after the GL loader is initialised).
GpuInfo queryCurrentContext();

/// Refresh only the NVX memory counters (cheap; for the performance HUD and benchmarks).
void refreshMemory(GpuInfo& info);

nlohmann::json toJson(const GpuInfo& info);
std::string summary(const GpuInfo& info);   ///< one line for the log: "NVIDIA GeForce GTX 950M/PCIe/SSE2 | 4.6.0 ..."

/// Process-wide copy filled once at startup (read-only afterwards).
const GpuInfo& current();
void setCurrent(const GpuInfo& info);

}  // namespace cc::rendering
