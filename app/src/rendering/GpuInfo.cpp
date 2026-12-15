#include "cc/rendering/GpuInfo.hpp"

#include <GL/glew.h>

#include <algorithm>
#include <cctype>
#include <cstring>

#ifdef _WIN32
#include <windows.h>
// Hybrid-graphics preference (NVIDIA Optimus / AMD PowerXpress). The drivers look these symbols up in the
// *executable's* export table when the process creates its first GL context and, if set, place the context on the
// discrete GPU. They must be exported from the .exe (not a DLL) and must not be stripped, which is why this
// translation unit is compiled directly into the character_creator target.
extern "C" {
__declspec(dllexport) DWORD NvOptimusEnablement = 0x00000001;
__declspec(dllexport) int AmdPowerXpressRequestHighPerformance = 1;
}
#endif

// GL_NVX_gpu_memory_info tokens (not in every glew.h)
#ifndef GL_GPU_MEMORY_INFO_DEDICATED_VIDMEM_NVX
#define GL_GPU_MEMORY_INFO_DEDICATED_VIDMEM_NVX 0x9047
#define GL_GPU_MEMORY_INFO_CURRENT_AVAILABLE_VIDMEM_NVX 0x9049
#endif

namespace cc::rendering {

namespace {

GpuInfo gCurrent;

std::string glString(GLenum e) {
    const GLubyte* s = glGetString(e);
    return s ? reinterpret_cast<const char*>(s) : std::string();
}

int glInt(GLenum e) {
    GLint v = 0;
    glGetIntegerv(e, &v);
    (void)glGetError();   // an enum unknown to this driver must not leave an error for the next check
    return int(v);
}

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return s;
}

}  // namespace

GpuInfo queryCurrentContext() {
    GpuInfo g;
    g.vendor = glString(GL_VENDOR);
    g.renderer = glString(GL_RENDERER);
    g.version = glString(GL_VERSION);
    g.glsl = glString(GL_SHADING_LANGUAGE_VERSION);
    g.major = glInt(GL_MAJOR_VERSION);
    g.minor = glInt(GL_MINOR_VERSION);
    g.coreProfile = (glInt(GL_CONTEXT_PROFILE_MASK) & GL_CONTEXT_CORE_PROFILE_BIT) != 0;
    g.maxTextureSize = glInt(GL_MAX_TEXTURE_SIZE);
    g.maxSamples = glInt(GL_MAX_SAMPLES);
    g.maxUniformBlockSize = glInt(GL_MAX_UNIFORM_BLOCK_SIZE);
    g.maxVertexUniformComponents = glInt(GL_MAX_VERTEX_UNIFORM_COMPONENTS);
    g.maxFragmentUniformComponents = glInt(GL_MAX_FRAGMENT_UNIFORM_COMPONENTS);
    g.maxTextureImageUnits = glInt(GL_MAX_TEXTURE_IMAGE_UNITS);
    g.maxColorAttachments = glInt(GL_MAX_COLOR_ATTACHMENTS);
    g.numExtensions = glInt(GL_NUM_EXTENSIONS);
    for (int i = 0; i < g.numExtensions; ++i) {
        const GLubyte* e = glGetStringi(GL_EXTENSIONS, GLuint(i));
        if (!e) continue;
        const char* s = reinterpret_cast<const char*>(e);
        if (!std::strcmp(s, "GL_ARB_timer_query")) g.hasTimerQuery = true;
        else if (!std::strcmp(s, "GL_NVX_gpu_memory_info")) g.hasNvMemoryInfo = true;
    }
    if (g.major > 3 || (g.major == 3 && g.minor >= 3)) g.hasTimerQuery = true;   // core in 3.3

    const std::string v = lower(g.vendor), r = lower(g.renderer);
    if (v.find("nvidia") != std::string::npos) g.kind = GpuVendor::Nvidia;
    else if (v.find("ati") != std::string::npos || v.find("amd") != std::string::npos) g.kind = GpuVendor::Amd;
    else if (v.find("intel") != std::string::npos) g.kind = GpuVendor::Intel;
    else if (v.find("microsoft") != std::string::npos) g.kind = GpuVendor::Microsoft;
    else if (v.find("mesa") != std::string::npos) g.kind = GpuVendor::Mesa;
    g.softwareRenderer = r.find("gdi generic") != std::string::npos || r.find("llvmpipe") != std::string::npos ||
                         r.find("softpipe") != std::string::npos || r.find("basic render") != std::string::npos;
    refreshMemory(g);
    return g;
}

void refreshMemory(GpuInfo& g) {
    if (!g.hasNvMemoryInfo) return;
    g.vramTotalKiB = glInt(GL_GPU_MEMORY_INFO_DEDICATED_VIDMEM_NVX);
    g.vramAvailableKiB = glInt(GL_GPU_MEMORY_INFO_CURRENT_AVAILABLE_VIDMEM_NVX);
}

nlohmann::json toJson(const GpuInfo& g) {
    static const char* kinds[] = {"unknown", "nvidia", "amd", "intel", "microsoft", "mesa"};
    return {{"vendor", g.vendor},
            {"renderer", g.renderer},
            {"version", g.version},
            {"glsl", g.glsl},
            {"context", std::to_string(g.major) + "." + std::to_string(g.minor) + (g.coreProfile ? " core" : " compat")},
            {"kind", kinds[int(g.kind)]},
            {"software", g.softwareRenderer},
            {"max_texture_size", g.maxTextureSize},
            {"max_samples", g.maxSamples},
            {"max_uniform_block_size", g.maxUniformBlockSize},
            {"max_vertex_uniform_components", g.maxVertexUniformComponents},
            {"max_fragment_uniform_components", g.maxFragmentUniformComponents},
            {"max_texture_image_units", g.maxTextureImageUnits},
            {"max_color_attachments", g.maxColorAttachments},
            {"extensions", g.numExtensions},
            {"timer_query", g.hasTimerQuery},
            {"vram_total_kib", g.vramTotalKiB},
            {"vram_available_kib", g.vramAvailableKiB}};
}

std::string summary(const GpuInfo& g) {
    std::string s = g.renderer + " | " + g.vendor + " | GL " + g.version + " | GLSL " + g.glsl;
    if (g.vramTotalKiB) s += " | VRAM " + std::to_string(g.vramTotalKiB / 1024) + " MiB";
    if (g.softwareRenderer) s += " | SOFTWARE RENDERER";
    return s;
}

const GpuInfo& current() { return gCurrent; }
void setCurrent(const GpuInfo& info) { gCurrent = info; }

}  // namespace cc::rendering
