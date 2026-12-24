#include "CharacterCreatorUI.hpp"
#include "fbhair/Melanin.hpp"
#include "WearablesEngine.hpp"
#include "body/skin_spectral.hpp"
#include "UiProbe.hpp"
#include "Assistant.hpp"
#include "AutomationBridge.hpp"
#include "nlohmann/json.hpp"
#include "StudioPresets.hpp"
#include "FBIcons.hpp"
#include "FeatureFields.hpp"
#include "FBHairStudio.hpp"
#include "GroomOps.hpp"
#include "cc/app/PipelineRunner.hpp"
#include "cc/assets/AssetResolver.hpp"
#include "cc/platform/Platform.hpp"
#include "cc/platform/ProjectPaths.hpp"
#include "cc/rendering/RenderFeatures.hpp"

#include "imgui.h"
#include "imgui_internal.h"   // ImRect (animation editors)
#include "stb_image.h"
#include <GL/glew.h>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <future>
#include <cstdlib>
#include <set>
#include <fstream>
#include <functional>
#include <map>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

namespace fb {

namespace {

namespace fs = std::filesystem;

// ---------------------------------------------------------------------------
// Phase 20 design system tokens (docs/phase20_ui_design_system.md). Names kept from Studio 12 so every panel picks
// them up.
//   app bg #17191D  panel #23262C  raised #2D3138  input #1B1E23  border #383D46
//   text #E8EBF0 / secondary #A7ADB8 / muted #747C89  accent #4B9DD7 (hover #6FB2E2)  selection #315D7E
//   positive #48B98C  warning #E0AD60  error #DE6B75
// ---------------------------------------------------------------------------
constexpr ImVec4 kColBaseBg       = {0.075f, 0.082f, 0.098f, 1.00f}; // #131519 application background
constexpr ImVec4 kColPanelBg      = {0.114f, 0.125f, 0.149f, 1.00f}; // #1D2026 panel
constexpr ImVec4 kColSurface      = {0.145f, 0.161f, 0.196f, 1.00f}; // #252932 raised surface
constexpr ImVec4 kColSurfaceHi    = {0.184f, 0.204f, 0.247f, 1.00f}; // #2F343F raised + hover
constexpr ImVec4 kColInputBg      = {0.082f, 0.090f, 0.110f, 1.00f}; // #15171C input
constexpr ImVec4 kColBorderCol    = {0.208f, 0.227f, 0.271f, 1.00f}; // #353A45
constexpr ImVec4 kColAccent       = {0.227f, 0.608f, 1.000f, 1.00f}; // #3A9BFF Adobe/Autodesk Studio Blue
constexpr ImVec4 kColAccentHover  = {0.392f, 0.706f, 1.000f, 1.00f}; // #64B4FF
constexpr ImVec4 kColAccentSoft   = {0.137f, 0.278f, 0.431f, 1.00f}; // #23476E selection
constexpr ImVec4 kColTextPrimary  = {0.918f, 0.929f, 0.949f, 1.00f}; // #EAEDF2
constexpr ImVec4 kColTextMuted    = {0.655f, 0.682f, 0.729f, 1.00f}; // #A7AEBA secondary
constexpr ImVec4 kColTextDisabled = {0.455f, 0.486f, 0.537f, 1.00f}; // #747C89 muted
constexpr ImVec4 kColGood         = {0.282f, 0.725f, 0.549f, 1.00f}; // #48B98C
constexpr ImVec4 kColWarn         = {0.878f, 0.678f, 0.376f, 1.00f}; // #E0AD60
constexpr ImVec4 kColError        = {0.871f, 0.420f, 0.459f, 1.00f}; // #DE6B75

constexpr ImU32 kU32PanelBg      = IM_COL32(29, 32, 38, 255);
constexpr ImU32 kU32Surface      = IM_COL32(37, 41, 50, 255);
constexpr ImU32 kU32SurfaceHov   = IM_COL32(47, 52, 63, 255);
constexpr ImU32 kU32SurfaceSel   = IM_COL32(35, 71, 110, 255);
constexpr ImU32 kU32Border       = IM_COL32(53, 58, 69, 255);
constexpr ImU32 kU32Accent       = IM_COL32(58, 155, 255, 255);
constexpr ImU32 kU32AccentDim    = IM_COL32(58, 155, 255, 96);
constexpr ImU32 kU32TextPrimary  = IM_COL32(234, 237, 242, 255);
constexpr ImU32 kU32TextMuted    = IM_COL32(167, 174, 186, 255);
constexpr ImU32 kU32TextDisabled = IM_COL32(116, 124, 137, 255);
constexpr ImU32 kU32Good         = IM_COL32(72, 185, 140, 255);
constexpr ImU32 kU32Warn         = IM_COL32(224, 173, 96, 255);
constexpr ImU32 kU32Error        = IM_COL32(222, 107, 117, 255);
constexpr ImU32 kU32BaseBg       = IM_COL32(19, 21, 25, 255);
constexpr ImU32 kU32InputBg      = IM_COL32(21, 23, 28, 255);
// spacing scale 4/8/12/16/24
constexpr float kSp1 = 4.0f, kSp2 = 8.0f, kSp3 = 12.0f, kSp4 = 16.0f, kSp6 = 24.0f;

inline float clamp01(float v) { return std::clamp(v, 0.0f, 1.0f); }

struct ScopedFont {
    bool pushed = false;
    explicit ScopedFont(ImFont* f) {
        if (f) {
            ImGui::PushFont(f);
            pushed = true;
        }
    }
    ~ScopedFont() {
        if (pushed) ImGui::PopFont();
    }
};

static bool containsCI(const char* hay, const char* needle) {
    if (!needle || !*needle) return true;
    if (!hay) return false;
    size_t nlen = std::strlen(needle);
    size_t hlen = std::strlen(hay);
    if (nlen > hlen) return false;
    for (size_t i = 0; i <= hlen - nlen; ++i) {
        bool ok = true;
        for (size_t j = 0; j < nlen; ++j) {
            if (std::tolower(static_cast<unsigned char>(hay[i + j])) !=
                std::tolower(static_cast<unsigned char>(needle[j]))) {
                ok = false;
                break;
            }
        }
        if (ok) return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
// Shared Viewport & Dock Layout Math (Single Source of Truth)
// ---------------------------------------------------------------------------
struct ViewportMetrics {
    float scale = 1.0f;
    float menuH = 34.0f;       // menu/tool bar row; topH = menuH + workspace strip
    float topH = 44.0f;
    float leftW = 256.0f;
    float rightW = 316.0f;
    float aiW = 0.0f;          // AI Assistant column (between the inspector and the window edge)
    float patternW = 0.0f;     // docked CLO3D-style 2D Pattern Window split column
    float botBarH = 38.0f;
    float perfH = 0.0f;
    float totalBotH = 38.0f;
    float panelH = 600.0f;
    int vx = 0, vy = 0, vw = 800, vh = 600;
};

static const char* garmentLabel(const std::string& n);   // used by the Wardrobe menu (defined in studio_ui.inl)
// per-workspace panel layout persistence (defined in studio_ui.inl)
static void saveLayout(CharacterCreatorUIState& ui);
static void loadLayout(CharacterCreatorUIState& ui, int workspace);
static bool pattern20DockedOpen();
static float pattern20SplitRatio();

// Phase 18 responsive docks: on windows narrower than 1500 px the docked AI panel squeezed the viewport to ~370 px (found by
// the GUI test: the viewport pill disappeared), so while the AI panel is open there the Content library is collapsed unless
// the user pinned it open (Window > Content Library).
static bool leftDockVisible(const CharacterCreatorUIState& ui, int fbWidth) {
    if (!ui.showLeftDock) return false;
    return !((ui.showAIPanel || pattern20DockedOpen()) && fbWidth < 1500 && !ui.leftPinned);
}

ViewportMetrics computeViewportMetrics(int fbWidth, int fbHeight, const CharacterCreatorUIState& ui) {
    ViewportMetrics m;
    float W = float(std::max(320, fbWidth));
    float H = float(std::max(240, fbHeight));
    m.scale = std::clamp(ui.uiScale, 0.75f, 2.5f);
    float sUi = std::min(m.scale, 1.45f);

    m.menuH = std::round(34.0f * sUi);
    m.topH = m.menuH + std::round(28.0f * sUi);
    m.botBarH = ui.showAnimDock ? std::clamp(std::round(std::max(236.0f * std::min(m.scale, 1.35f), H * 0.34f)), 150.0f, std::floor(H * 0.40f))
              : (ui.showTimelineBar ? std::round(36.0f * std::min(m.scale, 1.35f)) : 0.0f);
    m.perfH = ui.showPerfDrawer ? std::min(std::round(128.0f * std::min(m.scale, 1.30f)), std::floor(H * 0.22f)) : 0.0f;
    m.totalBotH = m.botBarH + m.perfH;

    m.leftW = leftDockVisible(ui, fbWidth)
        ? (ui.leftWUser > 0.0f ? std::clamp(ui.leftWUser, 180.0f, std::floor(W * 0.36f))
                               : std::clamp(std::round(256.0f * m.scale), 192.0f, std::floor(W * 0.215f)))
        : 0.0f;
    m.rightW = ui.showRightDock
        ? (ui.rightWUser > 0.0f ? std::clamp(ui.rightWUser, 220.0f, std::floor(W * 0.40f))
                                : std::clamp(std::round(316.0f * m.scale), 228.0f, std::floor(W * 0.255f)))
        : 0.0f;
    if (ui.showAnimDock && ui.animHUser > 0.0f) {   // user-resized animation dock
        m.botBarH = std::clamp(ui.animHUser, 120.0f, std::floor(H * 0.55f));
        m.totalBotH = m.botBarH + m.perfH;
    }

    m.aiW = ui.showAIPanel
        ? (ui.aiWUser > 0.0f ? std::clamp(ui.aiWUser, 260.0f, std::floor(W * 0.38f))
                             : std::clamp(std::round(330.0f * m.scale), 260.0f, std::floor(W * 0.27f)))
        : 0.0f;
    m.panelH = std::max(120.0f, H - m.topH - m.totalBotH);
    const int centerW = std::max(64, fbWidth - int(std::lround(m.leftW + m.rightW + m.aiW)));
    if (pattern20DockedOpen() && centerW >= 600) {
        m.patternW = std::clamp(std::round(float(centerW) * 0.60f), 472.0f, std::max(472.0f, float(centerW) - 340.0f));
    } else {
        m.patternW = 0.0f;
    }
    m.vx = int(std::lround(m.leftW));
    m.vy = int(std::lround(m.totalBotH));
    m.vw = std::max(64, centerW - int(std::lround(m.patternW)));
    m.vh = std::max(64, fbHeight - int(std::lround(m.topH + m.totalBotH)));
    return m;
}

// ---------------------------------------------------------------------------
// Lazy Cached Real FBO PNG Thumbnail Loader
// ---------------------------------------------------------------------------
struct ThumbCache {
    std::string loadedDir;
    std::string loadedSig;
    std::unordered_map<std::string, GLuint> textures;

    static std::string readDirSignature(const std::string& baseDir) {
        fs::path metaPath = fs::path(baseDir) / "thumbs_meta.json";
        std::error_code ec;
        if (fs::exists(metaPath, ec)) {
            std::ifstream mf(metaPath);
            std::string txt((std::istreambuf_iterator<char>(mf)), std::istreambuf_iterator<char>());
            return txt;
        }
        return "v0";
    }

    GLuint loadRel(const std::string& baseDir, const std::string& relPath) {
        if (baseDir.empty() || relPath.empty()) return 0;
        if (loadedDir != baseDir) {
            destroyAll();
            loadedDir = baseDir;
            loadedSig = readDirSignature(baseDir);
        }
        auto it = textures.find(relPath);
        if (it != textures.end()) return it->second;

        fs::path full = fs::path(baseDir) / relPath;
        GLuint tex = 0;
        if (fs::exists(full)) {
            int w = 0, h = 0, ch = 0;
            stbi_set_flip_vertically_on_load(false);
            unsigned char* data = stbi_load(full.string().c_str(), &w, &h, &ch, 4);
            if (data && w > 0 && h > 0) {
                glGenTextures(1, &tex);
                glBindTexture(GL_TEXTURE_2D, tex);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
                glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
                glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, data);
                glBindTexture(GL_TEXTURE_2D, 0);
            }
            if (data) stbi_image_free(data);
        }
        textures[relPath] = tex; // Cache 0 too so missing paths are only stat'd once
        return tex;
    }

    void invalidate() {
        destroyAll();
    }

    void destroyAll() {
        for (auto& kv : textures) {
            if (kv.second != 0) glDeleteTextures(1, &kv.second);
        }
        textures.clear();
        loadedDir.clear();
        loadedSig.clear();
    }
};

static ThumbCache gThumbCache;

// ---------------------------------------------------------------------------
// 64-Level Undo/Redo + Non-Destructive Before/After Snapshot Stack
// ---------------------------------------------------------------------------
struct StudioSnapshot {
    NoseParams nose;
    ExpressionParams expr;
    SkinGradingParams skin;
    EyeGradingParams eye;
    LipDentalParams lip;
    FBBrowParams brow;
    int lightPreset = 0;
    float keyAz = 0.0f, keyEl = 0.0f, keyI = 1.0f, fillI = 0.4f, rimI = 0.3f, amb = 0.1f, rigYaw = 0.0f;
    glm::vec3 keyTint{1.0f}, fillTint{1.0f};
    bool hasSpec = false;
    std::string styleName;
    float specEu = 8.0f, specPheo = 0.3f, specTip = 0.1f, specVar = 0.12f, specGray = 0.0f;
    float specTop = 30.0f, specSide = 30.0f, specBack = 32.0f, specLift = 0.35f, specCurl = 1.0f;
    float specClump = 0.55f, specFrizz = 0.15f, specBangs = 0.0f, specPartOff = 0.0f;
    std::string bodyJson, timelineJson;   // body shape/pose/outfit/accessories and keyframes are undoable too
    // the whole hair StyleSpec (region fields, taper, volumes, curl, ties ...): the named fields above predate the
    // region model and do not cover it, so undo restores the spec from this JSON when it is present
    std::string specJson;
    bool hasBeard = false;
    FBBeardParams beard;                  // facial hair is undoable (density, length, zones, photo coverage ...)
};

static bool beardEqual(const FBBeardParams& a, const FBBeardParams& b) {
    if (a.enabled != b.enabled || a.preset != b.preset) return false;
    for (const auto& f : beardFields())
        if (std::abs(a.*(f.ptr) - b.*(f.ptr)) > 1e-4f) return false;
    return true;
}

static bool snapshotsEqual(const StudioSnapshot& a, const StudioSnapshot& b) {
    if (a.bodyJson != b.bodyJson || a.timelineJson != b.timelineJson) return false;
    if (a.specJson != b.specJson) return false;
    if (a.hasBeard != b.hasBeard || (a.hasBeard && !beardEqual(a.beard, b.beard))) return false;
    auto feq = [](float x, float y) { return (std::isnan(x) && std::isnan(y)) || std::abs(x - y) <= 1e-4f; };
    auto veq = [&](const glm::vec3& u, const glm::vec3& v) { return feq(u.x, v.x) && feq(u.y, v.y) && feq(u.z, v.z); };
    const auto& na = a.nose; const auto& nb = b.nose;
    if (!feq(na.bridgeHeightMm, nb.bridgeHeightMm) || !feq(na.bridgeWidthMm, nb.bridgeWidthMm) ||
        !feq(na.dorsumCurvatureMm, nb.dorsumCurvatureMm) || !feq(na.tipProjectionMm, nb.tipProjectionMm) ||
        !feq(na.tipRotationDeg, nb.tipRotationDeg) || !feq(na.tipWidthMm, nb.tipWidthMm) ||
        !feq(na.alarWidthMm, nb.alarWidthMm) || !feq(na.alarFlareMm, nb.alarFlareMm) ||
        !feq(na.nostrilWidthMm, nb.nostrilWidthMm) || !feq(na.nostrilOrientationDeg, nb.nostrilOrientationDeg) ||
        !feq(na.columellaProjectionMm, nb.columellaProjectionMm) || !feq(na.nostrilDepthOffsetMm, nb.nostrilDepthOffsetMm)) return false;

    const auto& sa = a.expr.sculpt; const auto& sb = b.expr.sculpt;
    if (!feq(sa.headWidthMm, sb.headWidthMm) || !feq(sa.craniumHeightMm, sb.craniumHeightMm) ||
        !feq(sa.templeWidthMm, sb.templeWidthMm) || !feq(sa.cheekboneProminenceMm, sb.cheekboneProminenceMm) ||
        !feq(sa.cheekFullnessMm, sb.cheekFullnessMm) || !feq(sa.jawWidthMm, sb.jawWidthMm) ||
        !feq(sa.jawlineDefinition, sb.jawlineDefinition) || !feq(sa.chinProjectionMm, sb.chinProjectionMm) ||
        !feq(sa.chinHeightMm, sb.chinHeightMm) || !feq(sa.chinWidthMm, sb.chinWidthMm) ||
        !feq(sa.earProtrusionDeg, sb.earProtrusionDeg) || !feq(sa.earSizePct, sb.earSizePct) ||
        !feq(sa.earVerticalMm, sb.earVerticalMm) || !feq(sa.earTiltDeg, sb.earTiltDeg) ||
        !feq(sa.earLobeSizePct, sb.earLobeSizePct) || !feq(sa.earHelixFlareMm, sb.earHelixFlareMm) ||
        !feq(sa.earCartilageRelief, sb.earCartilageRelief) || !feq(sa.eyeSizePct, sb.eyeSizePct) ||
        !feq(sa.eyeDepthMm, sb.eyeDepthMm) || !feq(sa.canthalTiltDeg, sb.canthalTiltDeg) ||
        !feq(sa.interpupillaryMm, sb.interpupillaryMm) || !feq(sa.upperLidFoldMm, sb.upperLidFoldMm) ||
        !feq(sa.tearTroughSmooth, sb.tearTroughSmooth) || !feq(sa.mouthWidthMm, sb.mouthWidthMm) ||
        !feq(sa.upperLipVolume, sb.upperLipVolume) || !feq(sa.lowerLipVolume, sb.lowerLipVolume) ||
        !feq(sa.cupidsBow, sb.cupidsBow) || !feq(sa.lipCornerLiftMm, sb.lipCornerLiftMm) ||
        !feq(sa.philtrumDepthMm, sb.philtrumDepthMm) ||
        sa.useParametricBase != sb.useParametricBase || !feq(sa.genderBlend, sb.genderBlend) ||
        !feq(sa.ageFactor, sb.ageFactor) || !feq(sa.weightFactor, sb.weightFactor)) return false;
    for (int k = 0; k < 24; ++k) {
        if (!feq(sa.shapePC[k], sb.shapePC[k])) return false;
    }
    for (int k = 0; k < 16; ++k) {
        if (!feq(sa.featurePresetW[k], sb.featurePresetW[k])) return false;
    }
    if (!feq(sa.teethSizePct, sb.teethSizePct) || !feq(sa.teethLengthPct, sb.teethLengthPct) || !feq(sa.teethArchWidthMm, sb.teethArchWidthMm) ||
        !feq(sa.teethUpperProtrusionMm, sb.teethUpperProtrusionMm) || !feq(sa.teethLowerProtrusionMm, sb.teethLowerProtrusionMm)) return false;
    // Phase 20 mesh sculpt layer: exact (a stroke is one undo step)
    if (sa.meshIdx != sb.meshIdx || sa.meshDelta.size() != sb.meshDelta.size() ||
        (!sa.meshDelta.empty() && std::memcmp(sa.meshDelta.data(), sb.meshDelta.data(), sa.meshDelta.size() * sizeof(glm::vec3)) != 0)) return false;

    if (a.expr.preset != b.expr.preset || !feq(a.expr.smileWeight, b.expr.smileWeight) ||
        !feq(a.expr.openSmileWeight, b.expr.openSmileWeight) || !feq(a.expr.lipPurseWeight, b.expr.lipPurseWeight) ||
        !feq(a.expr.speechWeight, b.expr.speechWeight) || !feq(a.expr.jawAngleDeg, b.expr.jawAngleDeg) ||
        !feq(a.expr.eyeYawDeg, b.expr.eyeYawDeg) || !feq(a.expr.eyePitchDeg, b.expr.eyePitchDeg) ||
        !feq(a.expr.eyelidBlink, b.expr.eyelidBlink) || !feq(a.expr.eyelidBlinkL, b.expr.eyelidBlinkL) ||
        !feq(a.expr.eyelidBlinkR, b.expr.eyelidBlinkR) || !feq(a.expr.jawShiftX, b.expr.jawShiftX) ||
        !feq(a.expr.jawForward, b.expr.jawForward) || !feq(a.expr.expressiveness, b.expr.expressiveness) ||
        !feq(a.expr.browRaise, b.expr.browRaise) ||
        !feq(a.expr.browAsym, b.expr.browAsym) || !feq(a.expr.squintWeight, b.expr.squintWeight) ||
        a.expr.useSafetyEnvelope != b.expr.useSafetyEnvelope) return false;
    for (int k = 0; k < 6; ++k) {
        if (!feq(a.expr.au[k], b.expr.au[k])) return false;
    }
    for (int k = 0; k < 20; ++k) {
        if (!feq(a.expr.facs[k], b.expr.facs[k])) return false;
    }

    const auto& ka = a.skin; const auto& kb = b.skin;
    if (ka.skinAtlasPreset != kb.skinAtlasPreset || !feq(ka.melaninShift, kb.melaninShift) ||
        !feq(ka.hemoglobinWarmth, kb.hemoglobinWarmth) || !feq(ka.undertoneShift, kb.undertoneShift) ||
        !feq(ka.contrast, kb.contrast) || !feq(ka.brightness, kb.brightness) ||
        !feq(ka.shadowLift, kb.shadowLift) || !feq(ka.roughnessScale, kb.roughnessScale) ||
        !feq(ka.oiliness, kb.oiliness) || !feq(ka.poreStrength, kb.poreStrength) ||
        !feq(ka.poreScale, kb.poreScale) || !feq(ka.specScale, kb.specScale) ||
        !feq(ka.freckleContrast, kb.freckleContrast) || !feq(ka.sssStrength, kb.sssStrength) ||
        !feq(ka.underEyeConcealer, kb.underEyeConcealer) || !feq(ka.blushStrength, kb.blushStrength) ||
        !veq(ka.blushColor, kb.blushColor) || !feq(ka.noseRedness, kb.noseRedness) ||
        !feq(ka.earToneMatch, kb.earToneMatch) || !feq(ka.earTranslucency, kb.earTranslucency) ||
        !feq(ka.earCavityAO, kb.earCavityAO)) return false;

    const auto& ea = a.eye; const auto& eb = b.eye;
    if (!veq(ea.irisTint, eb.irisTint) || !feq(ea.irisBrightness, eb.irisBrightness) ||
        !feq(ea.irisScale, eb.irisScale) || !feq(ea.limbusDarkness, eb.limbusDarkness) ||
        !feq(ea.corneaWetness, eb.corneaWetness) || !feq(ea.scleraBrightness, eb.scleraBrightness) ||
        !feq(ea.scleraWarmth, eb.scleraWarmth) || !feq(ea.pupilScale, eb.pupilScale) ||
        !feq(ea.refractionStrength, eb.refractionStrength) || !feq(ea.lashDarkness, eb.lashDarkness)) return false;

    const auto& la = a.lip; const auto& lb = b.lip;
    if (!veq(la.lipTintColor, lb.lipTintColor) || !feq(la.lipTintStrength, lb.lipTintStrength) ||
        !feq(la.lipRoughness, lb.lipRoughness) || !feq(la.lipCreaseDepth, lb.lipCreaseDepth) ||
        !feq(la.lipWetline, lb.lipWetline) || !feq(la.teethWhiteness, lb.teethWhiteness) ||
        !feq(la.teethGloss, lb.teethGloss) || !feq(la.gumPinkness, lb.gumPinkness)) return false;

    const auto& ba = a.brow; const auto& bb = b.brow;
    if (ba.enabled != bb.enabled || ba.preset != bb.preset || !feq(ba.density, bb.density) ||
        !feq(ba.thickness, bb.thickness) || !feq(ba.archHeight, bb.archHeight) ||
        !feq(ba.archPeakPos, bb.archPeakPos) || !feq(ba.innerSlant, bb.innerSlant) ||
        !feq(ba.tailLength, bb.tailLength) || !feq(ba.hairLengthMm, bb.hairLengthMm) ||
        !feq(ba.widthScale, bb.widthScale) || !feq(ba.taper, bb.taper) ||
        !feq(ba.clumping, bb.clumping) || !feq(ba.messiness, bb.messiness) ||
        !feq(ba.verticalOffsetMm, bb.verticalOffsetMm) || !feq(ba.eumelanin, bb.eumelanin) ||
        !feq(ba.pheomelanin, bb.pheomelanin)) return false;

    if (a.lightPreset != b.lightPreset || !feq(a.keyAz, b.keyAz) || !feq(a.keyEl, b.keyEl) ||
        !feq(a.keyI, b.keyI) || !feq(a.fillI, b.fillI) || !feq(a.rimI, b.rimI) || !feq(a.amb, b.amb) ||
        !veq(a.keyTint, b.keyTint) || !veq(a.fillTint, b.fillTint) || !feq(a.rigYaw, b.rigYaw)) return false;
    if (a.hasSpec != b.hasSpec || a.styleName != b.styleName || !feq(a.specEu, b.specEu) ||
        !feq(a.specPheo, b.specPheo) || !feq(a.specTip, b.specTip) || !feq(a.specVar, b.specVar) ||
        !feq(a.specGray, b.specGray) || !feq(a.specTop, b.specTop) || !feq(a.specSide, b.specSide) ||
        !feq(a.specBack, b.specBack) || !feq(a.specLift, b.specLift) || !feq(a.specCurl, b.specCurl) ||
        !feq(a.specClump, b.specClump) || !feq(a.specFrizz, b.specFrizz) ||
        !feq(a.specBangs, b.specBangs) || !feq(a.specPartOff, b.specPartOff)) return false;
    return true;
}

static StudioSnapshot captureSnapshot(const CharacterCreatorContext& ctx) {
    StudioSnapshot s;
    if (ctx.body && ctx.body->ready()) ctx.body->toJson(s.bodyJson);
    if (ctx.timeline) s.timelineJson = ctx.timeline->toJson();
    if (ctx.nose) s.nose = *ctx.nose;
    if (ctx.expr) s.expr = *ctx.expr;
    if (ctx.skin) s.skin = *ctx.skin;
    if (ctx.eye)  s.eye  = *ctx.eye;
    if (ctx.lipDental) s.lip = *ctx.lipDental;
    if (ctx.brow) s.brow = *ctx.brow;
    if (ctx.lightPresetIdx) s.lightPreset = *ctx.lightPresetIdx;
    if (ctx.keyAzDeg) s.keyAz = *ctx.keyAzDeg;
    if (ctx.keyElDeg) s.keyEl = *ctx.keyElDeg;
    if (ctx.keyIntensity) s.keyI = *ctx.keyIntensity;
    if (ctx.fillIntensity) s.fillI = *ctx.fillIntensity;
    if (ctx.rimIntensity) s.rimI = *ctx.rimIntensity;
    if (ctx.ambientStrength) s.amb = *ctx.ambientStrength;
    if (ctx.keyTint) s.keyTint = *ctx.keyTint;
    if (ctx.fillTint) s.fillTint = *ctx.fillTint;
    if (ctx.rigYawDeg) s.rigYaw = *ctx.rigYawDeg;
    if (ctx.studio) {
        s.hasSpec = true;
        const auto& sp = ctx.studio->spec;
        s.styleName = sp.name;
        s.specEu = sp.eumelanin;
        s.specPheo = sp.pheomelanin;
        s.specTip = sp.tipLighten;
        s.specVar = sp.pigmentVariation;
        s.specGray = sp.gray;
        s.specTop = sp.lengthTopCm;
        s.specSide = sp.lengthSideCm;
        s.specBack = sp.lengthBackCm;
        s.specLift = sp.rootLift;
        s.specCurl = sp.curlPattern;
        s.specClump = sp.clumping;
        s.specFrizz = sp.frizz;
        s.specBangs = sp.bangsLengthCm;
        s.specPartOff = sp.partOffset;
        s.specJson = nlohmann::json(sp).dump();
    }
    if (ctx.beard) { s.hasBeard = true; s.beard = *ctx.beard; }
    return s;
}

static void applySnapshot(const StudioSnapshot& s, CharacterCreatorContext& ctx, CharacterCreatorActions& act) {
    if (ctx.body && ctx.body->ready() && !s.bodyJson.empty()) {
        std::string cur;
        ctx.body->toJson(cur);
        if (cur != s.bodyJson) ctx.body->fromJson(s.bodyJson);
    }
    if (ctx.timeline && !s.timelineJson.empty()) ctx.timeline->fromJson(s.timelineJson);
    bool atlasChanged = (ctx.skin && ctx.skin->skinAtlasPreset != s.skin.skinAtlasPreset);
    if (ctx.nose) *ctx.nose = s.nose;
    if (ctx.expr) *ctx.expr = s.expr;
    if (ctx.skin) *ctx.skin = s.skin;
    if (ctx.eye)  *ctx.eye  = s.eye;
    if (ctx.lipDental) *ctx.lipDental = s.lip;
    if (ctx.brow) *ctx.brow = s.brow;
    if (ctx.lightPresetIdx && *ctx.lightPresetIdx != s.lightPreset && act.applyLightingPreset) {
        act.applyLightingPreset(s.lightPreset);
    }
    if (ctx.keyAzDeg) *ctx.keyAzDeg = s.keyAz;
    if (ctx.keyElDeg) *ctx.keyElDeg = s.keyEl;
    if (ctx.keyIntensity) *ctx.keyIntensity = s.keyI;
    if (ctx.fillIntensity) *ctx.fillIntensity = s.fillI;
    if (ctx.rimIntensity) *ctx.rimIntensity = s.rimI;
    if (ctx.ambientStrength) *ctx.ambientStrength = s.amb;
    if (ctx.keyTint) *ctx.keyTint = s.keyTint;
    if (ctx.fillTint) *ctx.fillTint = s.fillTint;
    if (ctx.rigYawDeg) *ctx.rigYawDeg = s.rigYaw;
    if (atlasChanged && act.applySkinAtlasPreset) act.applySkinAtlasPreset(s.skin.skinAtlasPreset);
    if (s.hasSpec && ctx.studio) {
        bool styleChanged = (ctx.studio->spec.name != s.styleName);
        if (styleChanged && !s.styleName.empty()) {
            ctx.studio->applyPreset(s.styleName);
        }
        auto& sp = ctx.studio->spec;
        bool groomChanged = styleChanged ||
            std::abs(sp.lengthTopCm - s.specTop) > 1e-3f ||
            std::abs(sp.lengthSideCm - s.specSide) > 1e-3f ||
            std::abs(sp.lengthBackCm - s.specBack) > 1e-3f ||
            std::abs(sp.rootLift - s.specLift) > 1e-3f ||
            std::abs(sp.curlPattern - s.specCurl) > 1e-3f ||
            std::abs(sp.clumping - s.specClump) > 1e-3f ||
            std::abs(sp.frizz - s.specFrizz) > 1e-3f ||
            std::abs(sp.bangsLengthCm - s.specBangs) > 1e-3f ||
            std::abs(sp.partOffset - s.specPartOff) > 1e-3f;
        sp.eumelanin = s.specEu;
        sp.pheomelanin = s.specPheo;
        sp.tipLighten = s.specTip;
        sp.pigmentVariation = s.specVar;
        sp.gray = s.specGray;
        sp.lengthTopCm = s.specTop;
        sp.lengthSideCm = s.specSide;
        sp.lengthBackCm = s.specBack;
        sp.rootLift = s.specLift;
        sp.curlPattern = s.specCurl;
        sp.clumping = s.specClump;
        sp.frizz = s.specFrizz;
        sp.bangsLengthCm = s.specBangs;
        sp.partOffset = s.specPartOff;
        if (!s.specJson.empty()) {
            // full spec (region fields included). Colour-only differences do not regenerate the groom.
            nlohmann::json cur = sp, tgt = nlohmann::json::parse(s.specJson, nullptr, false);
            if (!tgt.is_discarded()) {
                for (const char* k : {"eumelanin", "pheomelanin", "tipLighten", "pigmentVariation", "gray"}) { cur.erase(k); }
                nlohmann::json tgtShape = tgt;
                for (const char* k : {"eumelanin", "pheomelanin", "tipLighten", "pigmentVariation", "gray"}) { tgtShape.erase(k); }
                if (cur != tgtShape) groomChanged = true;
                tgt.get_to(sp);
            }
        }
        if (groomChanged) {
            ctx.studio->requestRegenerate();
        }
    }
    if (s.hasBeard && ctx.beard) *ctx.beard = s.beard;   // the beard renderer resyncs on a parameter change
    ctx.dirtyGeometry = true;
    ctx.dirtyBrows = true;
}

struct StudioHistory {
    static constexpr size_t kMaxDepth = 64;
    bool initialized = false;
    bool comparing = false;
    bool symFacs = true;
    std::string activeSubjectId;
    StudioSnapshot baseline;
    StudioSnapshot workingBeforeCompare;
    std::vector<StudioSnapshot> stack;
    size_t cursor = 0; // points at current committed snapshot
    uint64_t version = 0;   // bumped on every committed change / undo / redo / reset (automation state version)

    void resetBaseline(const CharacterCreatorContext& ctx) {
        StudioSnapshot s = captureSnapshot(ctx);
        baseline = s;
        workingBeforeCompare = s;
        stack.clear();
        stack.push_back(s);
        cursor = 0;
        comparing = false;
        initialized = true;
        ++version;
        activeSubjectId = (ctx.studio && ctx.studio->subject()) ? ctx.studio->subject()->id : "";
    }

    void pushIfChanged(const CharacterCreatorContext& ctx) {
        if (!initialized || comparing) return;
        StudioSnapshot cur = captureSnapshot(ctx);
        if (cursor < stack.size() && snapshotsEqual(cur, stack[cursor])) return;
        if (cursor + 1 < stack.size()) stack.resize(cursor + 1);
        stack.push_back(cur);
        if (stack.size() > kMaxDepth) {
            stack.erase(stack.begin());
        }
        cursor = stack.size() - 1;
        ++version;
    }

    bool canUndo() const { return initialized && !comparing && cursor > 0; }
    bool canRedo() const { return initialized && !comparing && (cursor + 1 < stack.size()); }
    bool isDirty(const CharacterCreatorContext& ctx) const {
        if (!initialized) return false;
        return !snapshotsEqual(comparing ? workingBeforeCompare : captureSnapshot(ctx), baseline);
    }

    void undo(CharacterCreatorContext& ctx, CharacterCreatorActions& act) {
        if (!canUndo()) return;
        --cursor;
        applySnapshot(stack[cursor], ctx, act);
        ++version;
    }

    void redo(CharacterCreatorContext& ctx, CharacterCreatorActions& act) {
        if (!canRedo()) return;
        ++cursor;
        applySnapshot(stack[cursor], ctx, act);
        ++version;
    }

    void setCompare(bool wantCompare, CharacterCreatorContext& ctx, CharacterCreatorActions& act) {
        if (!initialized || wantCompare == comparing) return;
        if (wantCompare) {
            pushIfChanged(ctx);
            workingBeforeCompare = captureSnapshot(ctx);
            applySnapshot(baseline, ctx, act);
            comparing = true;
        } else {
            applySnapshot(workingBeforeCompare, ctx, act);
            comparing = false;
        }
    }
};

static StudioHistory gHistory;

// ---------------------------------------------------------------------------
// Modern Widget Helpers
// ---------------------------------------------------------------------------
// while the inspector search is active, a section header is only drawn once one of its items matches (the
// first matching slider flushes it), so a search shows the matches instead of every empty section heading.
static bool gInspSearching = false;
static std::string gPendingHeader;
static ImFont* gPendingHeaderFont = nullptr;
static bool drawSectionHeaderNow(const char* title, ImFont* boldFont);
static void flushPendingHeader() {
    if (gPendingHeader.empty()) return;
    const std::string t = gPendingHeader;
    gPendingHeader.clear();
    drawSectionHeaderNow(t.c_str(), gPendingHeaderFont);
}
// Non-slider inspector items (checkboxes, colour pickers) use this: hidden unless they match the active search.
static bool searchShows(const char* label, const char* filter) {
    if (!filter || !*filter) return true;
    if (!containsCI(label, filter)) return false;
    flushPendingHeader();
    return true;
}
static bool studioSectionHeader(const char* title, ImFont* boldFont) {
    if (gInspSearching) { gPendingHeader = title; gPendingHeaderFont = boldFont; return true; }
    return drawSectionHeaderNow(title, boldFont);
}
static bool drawSectionHeaderNow(const char* title, ImFont* boldFont) {
    ImGui::Spacing();
    ScopedFont sf(boldFont);
    ImVec2 p = ImGui::GetCursorScreenPos();
    float w = ImGui::GetContentRegionAvail().x;
    float bh = std::max(21.0f, ImGui::GetFontSize() + 7.0f);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p, ImVec2(p.x + w, p.y + bh), IM_COL32(34, 38, 46, 255), 3.0f);
    dl->AddRectFilled(ImVec2(p.x, p.y + 3.0f), ImVec2(p.x + 2.5f, p.y + bh - 3.0f), kU32Accent, 1.0f);
    dl->AddRect(p, ImVec2(p.x + w, p.y + bh), IM_COL32(48, 53, 64, 200), 3.0f);
    const ImVec2 ts = ImGui::CalcTextSize(title);
    dl->AddText(ImVec2(p.x + 9.0f, p.y + (bh - ts.y) * 0.5f), kU32TextPrimary, title);
    ImGui::Dummy(ImVec2(w, bh + 2.0f));
    return true;
}

// Phase 20 property slider (one row, DCC style):  Label ............ [ thin track  o ]  [ 0.00 ]
//   track: 3 px rail, accent fill from 0 (bipolar ranges) or from the minimum, 10 px thumb, tick at the default value
//   value field: drag to scrub (Shift: fine), Ctrl+click / double-click to type; double-click the label to reset
// The slider is submitted LAST so callers' IsItemDeactivatedAfterEdit() still sees a finished drag; an edit in the value
// field sets gSliderFieldCommit, which drawCharacterCreatorUI turns into one undo step at the end of the frame.
static bool gSliderFieldCommit = false;
static CharacterCreatorUIState* gActiveUi = nullptr;
static bool gFilterMorphSliders = false;
static std::string gDragCardPayload;
static std::string gDragCardHint;

static bool sliderMiniBadge(const char* id, const char* icon, const char* tooltip, bool active, float sz = 14.0f) {
    ImGui::PushID(id);
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    const bool hit = ImGui::InvisibleButton("##smb", ImVec2(sz, sz));
    const bool hov = ImGui::IsItemHovered();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (active || hov) {
        dl->AddRectFilled(p0, ImVec2(p0.x + sz, p0.y + sz),
                          active ? IM_COL32(56, 189, 248, 52) : IM_COL32(72, 82, 98, 120), 4.0f);
    }
    const ImVec2 ts = ImGui::CalcTextSize(icon ? icon : "");
    const ImU32 col = active ? kU32Accent : (hov ? kU32TextPrimary : IM_COL32(138, 146, 160, 210));
    dl->AddText(ImVec2(p0.x + (sz - ts.x) * 0.5f, p0.y + (sz - ts.y) * 0.5f), col, icon ? icon : "");
    if (tooltip && *tooltip && hov) ImGui::SetTooltip("%s", tooltip);
    ImGui::PopID();
    return hit;
}

static bool studioSlider(const char* label, float* v, float mn, float mx, float defVal,
                         const char* fmt = "%.2f", const char* filter = nullptr, ImFont* monoFont = nullptr) {
    if (filter && *filter && !containsCI(label, filter)) return false;
    const bool nonDefault = std::abs(*v - defVal) > std::max(1e-3f, (mx - mn) * 0.004f);
    if (gFilterMorphSliders && gActiveUi && !(filter && *filter)) {
        if (gActiveUi->morphFilterMode == 1 && !nonDefault) return false;
        if (gActiveUi->morphFilterMode == 2 && !gActiveUi->favoriteFields.count(label)) return false;
    }
    flushPendingHeader();
    ImGui::PushID(label);
    const bool locked = (gActiveUi && gActiveUi->lockedFields.count(label) > 0);
    const bool isFav = (gActiveUi && gActiveUi->favoriteFields.count(label) > 0);
    const float avail = std::max(80.0f, ImGui::GetContentRegionAvail().x);
    const float h = ImGui::GetFrameHeight();
    const float row1H = 16.0f;
    const bool showBadges = (gActiveUi != nullptr && avail >= 165.0f);
    const float badgeW = showBadges ? 46.0f : 0.0f;
    const float labelW = std::max(40.0f, avail - badgeW - 4.0f);
    const float numW = std::clamp(avail * 0.25f, 48.0f, 64.0f);
    const float trackW = std::max(36.0f, avail - numW - 6.0f);
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    const float y2 = p0.y + row1H + 1.0f;
    ImDrawList* d = ImGui::GetWindowDrawList();
    bool changed = false;
    const float prevVal = *v;

    // Row 1: full untruncated label on left + inline Lock/Favorite/Reset mini-badges on right
    ImGui::InvisibleButton("##lbl", ImVec2(labelW, row1H));
    const bool lblHover = ImGui::IsItemHovered();
    if (!locked && lblHover && ImGui::IsMouseDoubleClicked(0)) { *v = defVal; changed = true; gSliderFieldCommit = true; }
    {
        const ImVec2 ts = ImGui::CalcTextSize(label);
        const ImU32 col = locked ? IM_COL32(165, 148, 110, 225)
                        : (nonDefault ? kU32Accent : (lblHover ? kU32TextPrimary : IM_COL32(204, 210, 220, 255)));
        d->PushClipRect(p0, ImVec2(p0.x + labelW - 2.0f, p0.y + row1H), true);
        d->AddText(ImVec2(p0.x + (nonDefault ? 6.0f : 0.0f), p0.y + (row1H - ts.y) * 0.5f), col, label);
        d->PopClipRect();
        if (nonDefault) d->AddCircleFilled(ImVec2(p0.x + 2.0f, p0.y + row1H * 0.5f), 2.0f, kU32Accent, 10);
        if (lblHover && (ts.x > labelW - 6.0f || nonDefault || locked)) {
            char dv[32];
            std::snprintf(dv, sizeof(dv), fmt, defVal);
            ImGui::SetTooltip("%s%s\nDefault %s  (double-click to reset)", label, locked ? " [LOCKED]" : "", dv);
        }
    }

    if (showBadges) {
        const float bx0 = p0.x + avail - 45.0f;
        const float by0 = p0.y + (row1H - 14.0f) * 0.5f;
        ImGui::SetCursorScreenPos(ImVec2(bx0, by0));
        if (sliderMiniBadge("lk", locked ? fbicon::kLock : fbicon::kLockOpen,
                            locked ? "Unlock parameter (allow presets/drops to modify)" : "Lock parameter against presets & part fitting",
                            locked, 14.0f)) {
            if (locked) gActiveUi->lockedFields.erase(label);
            else gActiveUi->lockedFields.insert(label);
        }
        ImGui::SetCursorScreenPos(ImVec2(bx0 + 15.0f, by0));
        if (sliderMiniBadge("fv", fbicon::kPin, isFav ? "Remove from Favorites" : "Pin to Favorites", isFav, 14.0f)) {
            if (isFav) gActiveUi->favoriteFields.erase(label);
            else gActiveUi->favoriteFields.insert(label);
        }
        ImGui::SetCursorScreenPos(ImVec2(bx0 + 30.0f, by0));
        if (sliderMiniBadge("rs", fbicon::kRotateCcw, "Reset parameter to default", nonDefault, 14.0f) && !locked) {
            *v = defVal; changed = true; gSliderFieldCommit = true;
        }
    }

    // Row 2: value field on right + full-width interactive slider submitted LAST for IsItemDeactivatedAfterEdit()
    char valBuf[32];
    std::snprintf(valBuf, sizeof(valBuf), fmt, *v);
    ImGui::SetCursorScreenPos(ImVec2(p0.x + avail - numW, y2));
    if (locked) ImGui::BeginDisabled(true);
    {
        ScopedFont mf(monoFont);
        ImGui::PushStyleColor(ImGuiCol_FrameBg, kColInputBg);
        ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, kColSurface);
        ImGui::PushStyleColor(ImGuiCol_Text, nonDefault ? kColAccentHover : kColTextPrimary);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(4.0f, (h - ImGui::GetFontSize()) * 0.5f));
        ImGui::SetNextItemWidth(numW);
        const float speed = (mx - mn) / (ImGui::GetIO().KeyShift ? 2000.0f : 300.0f);
        if (ImGui::DragFloat("##val", v, speed, mn, mx, fmt, ImGuiSliderFlags_AlwaysClamp)) changed = true;
        if (ImGui::IsItemDeactivatedAfterEdit()) gSliderFieldCommit = true;
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) ImGui::SetTooltip("Drag to scrub (Shift: fine), Ctrl+click to type");
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(3);
    }

    ImGui::SetCursorScreenPos(ImVec2(p0.x, y2));
    ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_SliderGrab, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_SliderGrabActive, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0, 0, 0, 0));
    ImGui::SetNextItemWidth(trackW);
    if (ImGui::SliderFloat("##s", v, mn, mx, "", ImGuiSliderFlags_AlwaysClamp)) changed = true;
    uiProbeNote(label);   // GUI tests address sliders by their visible label
    const bool hov = ImGui::IsItemHovered(), act = ImGui::IsItemActive();
    ImGui::PopStyleColor(6);
    if (locked) {
        ImGui::EndDisabled();
        if (changed) { *v = prevVal; changed = false; }
    }
    {
        const float x0 = p0.x + 5.0f, x1 = p0.x + trackW - 6.0f, cy = y2 + h * 0.5f;
        auto xOf = [&](float val) { return x0 + (std::clamp(val, mn, mx) - mn) / std::max(1e-9f, mx - mn) * (x1 - x0); };
        d->AddRectFilled(ImVec2(x0, cy - 2.6f), ImVec2(x1, cy + 2.6f), IM_COL32(20, 23, 29, 255), 3.0f);
        d->AddRect(ImVec2(x0, cy - 2.6f), ImVec2(x1, cy + 2.6f), IM_COL32(52, 58, 70, 215), 3.0f);
        const float base = (mn < 0.0f && mx > 0.0f) ? 0.0f : mn;
        const float xa = xOf(base), xb = xOf(*v);
        d->AddRectFilled(ImVec2(std::min(xa, xb), cy - 2.0f), ImVec2(std::max(xa, xb), cy + 2.0f),
                         locked ? IM_COL32(140, 125, 90, 170) : ((hov || act) ? kU32Accent : IM_COL32(58, 155, 255, 210)), 2.0f);
        const float xd = xOf(defVal);
        d->AddLine(ImVec2(xd, cy - 4.5f), ImVec2(xd, cy + 4.5f), IM_COL32(124, 132, 148, 185), 1.0f);
        const float r = act ? 6.5f : (hov ? 6.0f : 5.2f);
        d->AddCircleFilled(ImVec2(xb, cy), r, locked ? IM_COL32(170, 175, 182, 230) : IM_COL32(236, 240, 246, 255), 16);
        d->AddCircle(ImVec2(xb, cy), r, (hov || act) ? kU32Accent : IM_COL32(20, 23, 29, 220), 16, 1.6f);
    }
    if (!locked && hov && ImGui::IsMouseDoubleClicked(0)) { *v = defVal; changed = true; }
    ImGui::PopID();
    return changed;
}

static bool studioTabBtn(const char* label, bool active, ImVec2 sz, ImFont* font = nullptr) {
    ScopedFont sf(active ? font : nullptr);
    ImGui::PushStyleColor(ImGuiCol_Button, active ? kColAccentSoft : kColSurface);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, active ? ImVec4(0.220f, 0.741f, 0.973f, 0.30f) : kColSurfaceHi);
    ImGui::PushStyleColor(ImGuiCol_Border, active ? kColAccent : kColBorderCol);
    ImGui::PushStyleColor(ImGuiCol_Text, active ? kColAccent : kColTextPrimary);
    bool hit = ImGui::Button(label, sz);
    uiProbeSetSelected(active);   // tab/toggle state for the automation bridge
    ImGui::PopStyleColor(4);
    return hit;
}

// set right before drawing a card: paints its picture while it has no texture (a drawing of the item instead of the
// first letters of its name); consumed and cleared by studioAssetCard
static std::function<void(ImDrawList*, ImVec2, float)> gCardPainter;
static void paintIconCard(ImDrawList* d, ImVec2 o, float s, const char* name);   // hair_ui.inl

static bool studioAssetCard(int id, GLuint tex, const char* title, const char* subtitle,
                            bool selected, float cardW, glm::vec3 fallbackTint = glm::vec3(0.24f, 0.28f, 0.36f)) {
    ImGui::PushID(id);
    struct ClearPainter { ~ClearPainter() { gCardPainter = nullptr; } } clearPainter;
    const float pad = 5.0f;
    const float imgSz = std::max(44.0f, cardW - 2.0f * pad);
    const float footerH = 26.0f;
    const float cardH = pad + imgSz + footerH;
    ImVec2 p = ImGui::GetCursorScreenPos();
    bool clicked = ImGui::InvisibleButton("##card", ImVec2(cardW, cardH));
    if (title) uiProbeNote(title);   // asset cards addressable by title in GUI tests
    bool hovered = ImGui::IsItemHovered();

    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImU32 bg = selected ? kU32SurfaceSel : (hovered ? kU32SurfaceHov : kU32Surface);
    ImU32 rim = selected ? kU32Accent : (hovered ? IM_COL32(92, 110, 140, 255) : kU32Border);
    dl->AddRectFilled(p, ImVec2(p.x + cardW, p.y + cardH), bg, 6.0f);

    ImVec2 imgMin(p.x + pad, p.y + pad);
    ImVec2 imgMax(p.x + pad + imgSz, p.y + pad + imgSz);
    if (tex != 0) {
        dl->AddImageRounded(reinterpret_cast<void*>(static_cast<uintptr_t>(tex)),
                            imgMin, imgMax, ImVec2(0, 0), ImVec2(1, 1),
                            IM_COL32(255, 255, 255, 255), 4.0f);
    } else if (gCardPainter) {
        gCardPainter(dl, imgMin, imgSz);
    } else {
        ImU32 fc = IM_COL32(int(fallbackTint.x * 255), int(fallbackTint.y * 255), int(fallbackTint.z * 255), 255);
        dl->AddRectFilled(imgMin, imgMax, fc, 4.0f);
        char mono[4] = {};
        std::snprintf(mono, sizeof(mono), "%.2s", title);
        ImVec2 ts = ImGui::CalcTextSize(mono);
        dl->AddText(ImVec2(imgMin.x + (imgSz - ts.x) * 0.5f, imgMin.y + (imgSz - ts.y) * 0.5f),
                    IM_COL32(240, 244, 248, 220), mono);
    }
    dl->AddRect(p, ImVec2(p.x + cardW, p.y + cardH), rim, 6.0f, 0, selected ? 2.0f : 1.0f);

    ImVec2 textMin(p.x + 4.0f, p.y + pad + imgSz + 4.0f);
    ImVec2 textMax(p.x + cardW - 4.0f, p.y + cardH - 3.0f);
    dl->PushClipRect(textMin, textMax, true);
    ImVec2 ts = ImGui::CalcTextSize(title);
    const float tk = std::clamp((cardW - 8.0f) / std::max(1.0f, ts.x), 0.8f, 1.0f);   // long names shrink a little before they clip
    const float tx = p.x + std::max(4.0f, (cardW - ts.x * tk) * 0.5f);
    dl->AddText(ImGui::GetFont(), ImGui::GetFontSize() * tk, ImVec2(tx, textMin.y + ts.y * (1.0f - tk) * 0.5f), selected ? kU32Accent : kU32TextPrimary, title);
    dl->PopClipRect();

    if (!gDragCardPayload.empty() && ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID)) {
        ImGui::SetDragDropPayload("FB_PART_ASSET", gDragCardPayload.c_str(), gDragCardPayload.size() + 1);
        ImGui::Text("%s Drop onto %s", fbicon::kWandSparkles, gDragCardHint.empty() ? "3D Character" : gDragCardHint.c_str());
        ImGui::EndDragDropSource();
    }
    gDragCardPayload.clear();
    gDragCardHint.clear();
    if (hovered && subtitle && *subtitle) {
        ImGui::SetTooltip("%s\n%s", title, subtitle);
    }
    ImGui::PopID();
    return clicked;
}

#include "ui_kit.inl"
namespace photo20 { bool isOpen(); void toggle(); }   // Photo Workspace (photo_workspace_ui.inl)

// preview card backed by the character-specific PreviewService. fallback = legacy thumbnail (shown, badged, while
// no render exists). extraSlots: more views shown large in the hover detail (e.g. hair front / side / rear).
static GLuint previewTexOf(CharacterCreatorContext& ctx, const std::string& slot, bool queue, bool* stale, int prio = 2) {
    bool st = false;
    const GLuint t = ctx.preview ? GLuint(ctx.preview(slot, &st, prio, queue)) : 0;
    if (stale) *stale = st || t == 0;
    return t;
}
static bool previewCard(CharacterCreatorContext& ctx, int id, const std::string& slot, GLuint fallback, const char* title, const char* subtitle,
                        bool selected, float cardW, bool queue, const std::vector<std::string>& extraSlots = {}, const char* badge = nullptr,
                        bool pendingBadge = true) {
    bool stale = false;
    GLuint tex = previewTexOf(ctx, slot, queue, &stale);
    const bool rendered = tex != 0;
    if (!tex) tex = fallback;
    const bool hit = studioAssetCard(id, tex, title, nullptr, selected, cardW);
    const ImVec2 r0 = ImGui::GetItemRectMin(), r1 = ImGui::GetItemRectMax();
    ImDrawList* d = ImGui::GetWindowDrawList();
    if (stale && (rendered || pendingBadge)) {   // render pending or outdated: small loader badge in the corner
        d->AddCircleFilled(ImVec2(r1.x - 13.0f, r0.y + 13.0f), 9.0f, IM_COL32(23, 25, 29, 220));
        d->AddText(ImVec2(r1.x - 19.0f, r0.y + 5.0f), rendered ? kU32Warn : kU32TextMuted, fbicon::kLoader);
    }
    if (badge && *badge) {
        const ImVec2 ts = ImGui::CalcTextSize(badge);
        d->AddRectFilled(ImVec2(r0.x + 6.0f, r0.y + 6.0f), ImVec2(r0.x + 12.0f + ts.x, r0.y + 8.0f + ts.y), IM_COL32(49, 93, 126, 235), 3.0f);
        d->AddText(ImVec2(r0.x + 9.0f, r0.y + 7.0f), kU32TextPrimary, badge);
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal) && (rendered || !extraSlots.empty())) {
        ImGui::BeginTooltip();
        ImGui::TextUnformatted(title);
        if (subtitle && *subtitle) ImGui::TextColored(kColTextMuted, "%s", subtitle);
        if (rendered) ImGui::Image((ImTextureID)(intptr_t)tex, ImVec2(224, 224));
        bool first = true;
        for (const auto& es : extraSlots) {
            bool est = false;
            const GLuint et = previewTexOf(ctx, es, false, &est);
            if (!et) continue;
            if (!first) ImGui::SameLine(0.0f, 4.0f);
            ImGui::Image((ImTextureID)(intptr_t)et, ImVec2(110, 110));
            first = false;
        }
        if (stale) ImGui::TextColored(kColTextDisabled, rendered ? "Updating for the current character..." : "Not rendered yet");
        ImGui::EndTooltip();
    }
    return hit;
}

static void setStudioToast(CharacterCreatorUIState& ui, const char* msg, float sec = 2.4f) {
    if (!msg) return;
    std::snprintf(ui.toastText, sizeof(ui.toastText), "%s", msg);
    ui.toastTimer = sec;
}

// ---------------------------------------------------------------------------
// Catalog Tables (generalized artist-facing labels; no raw internal IDs)
// ---------------------------------------------------------------------------
struct HairCatalogItem {
    const char* id;
    const char* label;
    int category; // 1=Short, 2=Medium, 3=Long, 4=Updo
};
static constexpr std::array<HairCatalogItem, 22> kHairCatalog{{
    {"buzz_cut",              "Buzz Cut",          1},
    {"crew_cut",              "Crew Cut",          1},
    {"textured_crop",         "Textured Crop",     1},
    {"side_part",             "Side Part",         1},
    {"slick_back",            "Slick Back",        1},
    {"undercut",              "Undercut",          1},
    {"curly_top",             "Curly Top",         1},
    {"medium_flow",           "Mid-Length Flow",   2},
    {"man_bun",               "Man Bun",           4},
    {"bob_bangs",             "French Bob",        2},
    {"ponytail_low",          "Low Ponytail",      3},
    {"wavy_shoulder",         "Wavy Lob",          2},
    {"long_curly",            "Long Curls",        3},
    {"long_straight_layered", "Layered Long",      3},
    {"half_up_waves",         "Half-Up Waves",     3},
    {"ponytail_high",         "High Ponytail",     4},
    {"chignon_bun",           "Classic Chignon",   4},
    {"french_braid",          "French Braid",      4},
    {"double_dutch_braids",   "Twin Braids",       4},
    {"twin_pigtails",         "Twin Tails",        3},
    {"pixie_short",           "Tapered Pixie",     1},
    {"short_afro",            "Natural Afro",      1},
}};

struct HairColorSwatch {
    const char* name;
    ImVec4 uiColor;
    float eu;
    float pheo;
    float tip;
    float gray;
};
static constexpr std::array<HairColorSwatch, 8> kHairSwatches{{
    {"Jet Black",    {0.08f, 0.08f, 0.09f, 1.0f}, 9.5f, 0.15f, 0.04f, 0.00f},
    {"Espresso",     {0.18f, 0.12f, 0.09f, 1.0f}, 6.8f, 0.40f, 0.06f, 0.00f},
    {"Chestnut",     {0.34f, 0.20f, 0.13f, 1.0f}, 4.5f, 0.65f, 0.10f, 0.00f},
    {"Auburn",       {0.48f, 0.17f, 0.10f, 1.0f}, 3.6f, 1.65f, 0.12f, 0.00f},
    {"Copper",       {0.64f, 0.26f, 0.11f, 1.0f}, 2.4f, 2.20f, 0.14f, 0.00f},
    {"Honey Blonde", {0.72f, 0.56f, 0.30f, 1.0f}, 1.4f, 0.55f, 0.16f, 0.00f},
    {"Ash Blonde",   {0.68f, 0.63f, 0.52f, 1.0f}, 1.2f, 0.18f, 0.10f, 0.08f},
    {"Silver",       {0.72f, 0.74f, 0.77f, 1.0f}, 0.8f, 0.08f, 0.05f, 0.88f},
}};

struct EyePresetDef {
    const char* label;
    const char* thumb;
    glm::vec3 tint;
    float bright;
    float limbus;
    float warm;
};
static constexpr std::array<EyePresetDef, 6> kEyePresets{{
    {"Natural Hazel", "eyes/eye_0.png", {1.00f, 1.00f, 1.00f}, 0.80f, 1.22f,  0.05f},
    {"Warm Chestnut", "eyes/eye_1.png", {0.94f, 0.78f, 0.58f}, 0.82f, 1.20f,  0.05f},
    {"Deep Espresso", "eyes/eye_2.png", {0.68f, 0.55f, 0.42f}, 0.76f, 1.30f,  0.04f},
    {"Amber Gold",    "eyes/eye_3.png", {1.22f, 0.96f, 0.46f}, 0.94f, 1.15f,  0.05f},
    {"Ocean Blue",    "eyes/eye_4.png", {0.62f, 0.88f, 1.32f}, 0.92f, 1.12f, -0.02f},
    {"Emerald Jade",  "eyes/eye_5.png", {0.66f, 1.14f, 0.72f}, 0.92f, 1.14f,  0.00f},
}};

struct SkinPresetDef {
    const char* label;
    const char* thumb;
    int atlasPreset;
    float melanin;
    float warmth;
    float undertone;
    float oiliness;
};
static constexpr std::array<SkinPresetDef, 6> kSkinPresets{{
    {"Natural Matte",  "skin/skin_0.png", 0,  0.00f, 0.02f,  0.00f, 0.14f},
    {"Porcelain Fair", "skin/skin_0.png", 0, -0.20f, 0.01f, -0.03f, 0.12f},
    {"Rosy Fair",      "skin/skin_0.png", 0, -0.12f, 0.06f, -0.04f, 0.14f},
    {"Warm Ivory",     "skin/skin_0.png", 0, -0.05f, 0.04f,  0.04f, 0.15f},
    {"Golden Olive",   "skin/skin_0.png", 0,  0.14f, 0.04f,  0.12f, 0.16f},
    {"Deep Bronze",    "skin/skin_0.png", 0,  0.30f, 0.08f,  0.06f, 0.18f},
}};

static constexpr std::array<const char*, 5> kBrowNames{{
    "Natural Arch", "High Arch", "Straight", "Full Natural", "Soft Tapered"
}};

static constexpr std::array<const char*, 7> kLightNames{{
    "Studio Key", "Soft Portrait", "Dramatic Rim", "Editorial Cool",
    "Golden Hour", "Beauty Softbox", "Neutral Daylight"
}};

struct ExprPresetItem {
    ExpressionPreset preset;
    const char* label;
    const char* thumb;
};
static constexpr std::array<ExprPresetItem, 14> kExprCards{{
    {ExpressionPreset::Neutral,     "Neutral",    "expressions/neutral.png"},
    {ExpressionPreset::ClosedSmile, "Soft Smile", "expressions/closed_smile.png"},
    {ExpressionPreset::OpenSmile,   "Open Smile", "expressions/open_smile.png"},
    {ExpressionPreset::Surprise,    "Surprise",   "expressions/surprise.png"},
    {ExpressionPreset::Angry,       "Angry",      ""},
    {ExpressionPreset::Sad,         "Sad",        ""},
    {ExpressionPreset::Disgust,     "Disgust",    ""},
    {ExpressionPreset::Fear,        "Fear",       ""},
    {ExpressionPreset::Skeptical,   "Skeptical",  ""},
    {ExpressionPreset::Squint,      "Squint",     "expressions/squint.png"},
    {ExpressionPreset::Wink,        "Wink",       ""},
    {ExpressionPreset::Kiss,        "Kiss",       "expressions/lip_purse.png"},
    {ExpressionPreset::Thinking,    "Thinking",   ""},
    {ExpressionPreset::BrowFurrow,  "Brow Furrow","expressions/furrow.png"},
}};

static const char* baseDisplayName(const std::string& id, bool& visibleInGallery) {
    visibleInGallery = true;
    if (id == "face5") return "Female Base 01";
    if (id == "girl")  return "Female Base 02";
    if (id == "face5_f52" || id == "girl_n110" || id == "face5_er3" || id == "girl_er3") {
        visibleInGallery = false;
        return id.c_str();
    }
    if (id.rfind("unregistered-", 0) == 0) return "Custom Head Mesh";
    return id.c_str();
}

static void setStudioCameraView(CharacterCreatorContext& ctx, int idx) {
    if (!ctx.camera) return;
    glm::vec3 c = ctx.studio ? ctx.studio->head().C : glm::vec3(0.0f, 0.04f, -0.05f);
    switch (idx) {
    case 0: ctx.camera->setOrbitExact(-20.0f, 4.0f, 0.72f, c + glm::vec3(0.0f, -0.036f, 0.010f), 26.5f); break;
    case 1: ctx.camera->setPreset(CameraPreset::Front); break;
    case 2: ctx.camera->setPreset(CameraPreset::LeftProfile); break;
    case 3: ctx.camera->setPreset(CameraPreset::RightProfile); break;
    case 4: ctx.camera->setPreset(CameraPreset::BackView); break;
    case 5: ctx.camera->setPreset(CameraPreset::EyesCloseUp); break;
    case 6: ctx.camera->setPreset(CameraPreset::LeftEarCloseUp); break;
    default: break;
    }
}

static void drawHDFaceControlBoard(CharacterCreatorContext& ctx, CharacterCreatorActions& act,
                                   CharacterCreatorUIState& ui, bool compactMode, bool& anyCommit) {
    if (!ctx.expr) return;
    auto& ex = *ctx.expr;
    const float availW = ImGui::GetContentRegionAvail().x;
    const float boardW = std::max(240.0f, availW);
    const float boardH = compactMode ? 286.0f : 352.0f;
    ImVec2 p0 = ImGui::GetCursorScreenPos();
    const float cx = p0.x + boardW * 0.5f;
    const float cy = p0.y + boardH * 0.48f;
    const float sc = std::min(boardW / 320.0f, boardH / 320.0f);
    auto P = [&](float dx, float dy) -> ImVec2 {
        return ImVec2(cx + dx * sc, cy + dy * sc);
    };

    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p0, ImVec2(p0.x + boardW, p0.y + boardH), IM_COL32(16, 20, 28, 255), 6.0f);
    dl->AddRect(p0, ImVec2(p0.x + boardW, p0.y + boardH), kU32Border, 6.0f);

    // Subtle anatomical head wireframe behind control rails
    ImVec2 headOutline[] = {
        P(0, -138), P(58, -124), P(88, -76), P(90, -10), P(80, 56),
        P(48, 108), P(0, 128), P(-48, 108), P(-80, 56), P(-90, -10), P(-88, -76), P(-58, -124)
    };
    dl->AddPolyline(headOutline, 12, IM_COL32(95, 112, 140, 165), ImDrawFlags_Closed, 1.5f);
    dl->AddBezierCubic(P(-90, -18), P(-108, -28), P(-108, 26), P(-86, 24), IM_COL32(82, 98, 125, 130), 1.2f);
    dl->AddBezierCubic(P(90, -18),  P(108, -28),  P(108, 26),  P(86, 24),  IM_COL32(82, 98, 125, 130), 1.2f);
    dl->AddEllipse(P(-36, -32), ImVec2(22 * sc, 11 * sc), IM_COL32(85, 102, 130, 120));
    dl->AddEllipse(P(36, -32),  ImVec2(22 * sc, 11 * sc), IM_COL32(85, 102, 130, 120));
    dl->AddLine(P(0, -32), P(0, 16), IM_COL32(85, 102, 130, 110), 1.0f);
    dl->AddLine(P(-28, 56), P(28, 56), IM_COL32(95, 112, 140, 135), 1.2f);
    dl->AddLine(P(-32, 116), P(-26, 152), IM_COL32(75, 90, 116, 110), 1.1f);
    dl->AddLine(P(32, 116),  P(26, 152),  IM_COL32(75, 90, 116, 110), 1.1f);

    // Helper: 1D vertical rail gizmo (drag up/down -> val in [vmin, vmax])
    auto rail1D = [&](const char* id, float dx, float dy, float lenPx, const char* tip,
                      float& val, float vmin, float vmax, float* symPartner = nullptr) {
        ImVec2 c = P(dx, dy);
        float halfH = lenPx * sc * 0.5f;
        float norm = (vmax > vmin) ? std::clamp((val - vmin) / (vmax - vmin), 0.0f, 1.0f) : 0.5f;
        float knobY = (c.y + halfH) - norm * (2.0f * halfH);
        bool activeDot = std::abs(val) > 0.02f;

        ImVec2 hitMin(c.x - 9.0f * sc, c.y - halfH - 4.0f);
        ImVec2 hitMax(c.x + 9.0f * sc, c.y + halfH + 4.0f);
        ImGui::SetCursorScreenPos(hitMin);
        ImGui::InvisibleButton(id, ImVec2(hitMax.x - hitMin.x, hitMax.y - hitMin.y));
        bool hov = ImGui::IsItemHovered();
        bool actv = ImGui::IsItemActive();

        if (hov && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
            val = std::clamp(0.0f, vmin, vmax);
            if (symPartner) *symPartner = val;
            ctx.dirtyGeometry = true;
            anyCommit = true;
        } else if (actv && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0.5f)) {
            float dyDrag = -ImGui::GetIO().MouseDelta.y;
            val = std::clamp(val + (dyDrag / std::max(12.0f, 2.0f * halfH)) * (vmax - vmin), vmin, vmax);
            if (symPartner && ui.muscleSymmetry) *symPartner = val;
            ex.preset = ExpressionPreset::Custom;
            ctx.dirtyGeometry = true;
        }
        if (ImGui::IsItemDeactivatedAfterEdit()) anyCommit = true;
        if (hov) ImGui::SetTooltip("%s: %.2f (double-click to zero)", tip, val);

        ImU32 railCol = (hov || actv) ? IM_COL32(160, 185, 220, 210) : IM_COL32(95, 112, 138, 165);
        dl->AddLine(ImVec2(c.x, c.y - halfH), ImVec2(c.x, c.y + halfH), railCol, 1.5f);
        ImU32 dotCol = (actv || activeDot) ? IM_COL32(56, 189, 248, 255) : IM_COL32(225, 232, 240, 235);
        dl->AddCircleFilled(ImVec2(c.x, knobY), (hov || actv) ? 5.2f : 4.0f, dotCol);
    };

    // Helper: 2D XY box joystick gizmo
    auto box2D = [&](const char* id, float dx, float dy, float boxPx, const char* tip,
                     float& vx, float vxMin, float vxMax, float& vy, float vyMin, float vyMax) {
        ImVec2 c = P(dx, dy);
        float h = boxPx * sc * 0.5f;
        ImVec2 r0(c.x - h, c.y - h), r1(c.x + h, c.y + h);
        ImGui::SetCursorScreenPos(r0);
        ImGui::InvisibleButton(id, ImVec2(2.0f * h, 2.0f * h));
        bool hov = ImGui::IsItemHovered();
        bool actv = ImGui::IsItemActive();

        if (hov && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
            vx = std::clamp(0.0f, vxMin, vxMax);
            vy = std::clamp(0.0f, vyMin, vyMax);
            ctx.dirtyGeometry = true;
            anyCommit = true;
        } else if (actv && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0.5f)) {
            ImVec2 d = ImGui::GetIO().MouseDelta;
            vx = std::clamp(vx + (d.x / std::max(14.0f, 2.0f * h)) * (vxMax - vxMin), vxMin, vxMax);
            vy = std::clamp(vy - (d.y / std::max(14.0f, 2.0f * h)) * (vyMax - vyMin), vyMin, vyMax);
            ex.preset = ExpressionPreset::Custom;
            ctx.dirtyGeometry = true;
        }
        if (ImGui::IsItemDeactivatedAfterEdit()) anyCommit = true;
        if (hov) ImGui::SetTooltip("%s (X=%.2f, Y=%.2f)", tip, vx, vy);

        bool nonzero = std::abs(vx) > 0.02f || std::abs(vy) > 0.02f;
        dl->AddRectFilled(r0, r1, IM_COL32(22, 28, 38, 220), 3.0f);
        dl->AddRect(r0, r1, (hov || actv || nonzero) ? IM_COL32(56, 189, 248, 230) : IM_COL32(105, 122, 150, 175), 3.0f);
        dl->AddLine(ImVec2(c.x - h, c.y), ImVec2(c.x + h, c.y), IM_COL32(70, 82, 105, 110), 1.0f);
        dl->AddLine(ImVec2(c.x, c.y - h), ImVec2(c.x, c.y + h), IM_COL32(70, 82, 105, 110), 1.0f);

        float nx = (vxMax > vxMin) ? std::clamp((vx - vxMin) / (vxMax - vxMin), 0.0f, 1.0f) : 0.5f;
        float ny = (vyMax > vyMin) ? std::clamp((vy - vyMin) / (vyMax - vyMin), 0.0f, 1.0f) : 0.5f;
        ImVec2 kp(r0.x + nx * (2.0f * h), r1.y - ny * (2.0f * h));
        dl->AddCircleFilled(kp, 4.2f, nonzero ? IM_COL32(56, 189, 248, 255) : IM_COL32(225, 232, 240, 235));
    };

    // Place anatomical controls on wireframe head (Left/Right mirrored layout + bottom lip boxes)
    float dummyYaw = ctx.headControlYaw ? *ctx.headControlYaw : 0.0f;
    float dummyPitch = ctx.headControlPitch ? *ctx.headControlPitch : 0.0f;
    box2D("##hdHead", -118.0f, -110.0f, 32.0f, "Head Tilt Yaw / Pitch",
          dummyYaw, -22.0f, 22.0f, dummyPitch, -16.0f, 16.0f);
    if (ctx.headControlYaw) *ctx.headControlYaw = dummyYaw;
    if (ctx.headControlPitch) *ctx.headControlPitch = dummyPitch;
    dl->AddText(ImVec2(P(-132, -138).x, P(-132, -138).y), IM_COL32(148, 163, 184, 210), "Head");

    // Brows (Inner, Center, Outer L/R)
    rail1D("##hdBrIn", 0.0f, -86.0f, 28.0f, "Inner Brow Up (AU1)", ex.facs[10], 0.0f, 1.2f);
    rail1D("##hdBrL", -44.0f, -78.0f, 30.0f, "Brow Raise / Furrow L", ex.browRaise, -1.0f, 1.0f);
    rail1D("##hdBrR",  44.0f, -78.0f, 30.0f, "Brow Asym R", ex.browAsym, -1.0f, 1.0f);
    rail1D("##hdBrOutL", -68.0f, -66.0f, 26.0f, "Outer Brow Lift (AU2)", ex.facs[11], 0.0f, 1.2f);
    rail1D("##hdBrOutR",  68.0f, -66.0f, 26.0f, "Brow Lowerer (AU4)", ex.facs[12], 0.0f, 1.2f);

    // Eyes (Gaze XY + Left/Right Eyelid Blink + Eye Widen/Squint)
    box2D("##hdGaze", 0.0f, -34.0f, 26.0f, "Eye Gaze XY",
          ex.eyeYawDeg, -24.0f, 24.0f, ex.eyePitchDeg, -16.0f, 16.0f);
    rail1D("##hdLidL", -56.0f, -32.0f, 26.0f, "Left Eyelid Blink", ex.eyelidBlinkL, 0.0f, 1.0f,
           ui.muscleSymmetry ? &ex.eyelidBlinkR : nullptr);
    rail1D("##hdLidR",  56.0f, -32.0f, 26.0f, "Right Eyelid Blink", ex.eyelidBlinkR, 0.0f, 1.0f,
           ui.muscleSymmetry ? &ex.eyelidBlinkL : nullptr);
    rail1D("##hdEyeWide", -36.0f, -32.0f, 24.0f, "Eye Widen (AU5)", ex.facs[13], 0.0f, 1.2f);
    rail1D("##hdSquint",   36.0f, -32.0f, 24.0f, "Lid Squint (AU7)", ex.squintWeight, 0.0f, 1.0f);

    // Cheeks & Nose Wrinkle
    rail1D("##hdChkL", -66.0f, 4.0f, 26.0f, "Cheek Raise L (AU6)", ex.au[2], 0.0f, 1.5f,
           ui.muscleSymmetry ? &ex.au[3] : nullptr);
    rail1D("##hdChkR",  66.0f, 4.0f, 26.0f, "Cheek Raise R (AU6)", ex.au[3], 0.0f, 1.5f,
           ui.muscleSymmetry ? &ex.au[2] : nullptr);
    rail1D("##hdNose", 0.0f, 2.0f, 26.0f, "Nose Wrinkle (AU9)", ex.facs[15], 0.0f, 1.2f);
    rail1D("##hdSneer", 22.0f, 10.0f, 24.0f, "Upper Lip Sneer", ex.facs[19], 0.0f, 1.2f);

    // Mouth Corners, Upper/Lower Lips, Jaw XY, Bottom Purse/Press Boxes
    rail1D("##hdSmL", -54.0f, 46.0f, 30.0f, "Smile Pull L (AU12L)", ex.facs[2], 0.0f, 1.2f,
           ui.muscleSymmetry ? &ex.facs[3] : nullptr);
    rail1D("##hdSmR",  54.0f, 46.0f, 30.0f, "Smile Pull R (AU12R)", ex.facs[3], 0.0f, 1.2f,
           ui.muscleSymmetry ? &ex.facs[2] : nullptr);
    rail1D("##hdUpLip", 0.0f, 34.0f, 24.0f, "Upper Lip Raise (AU10)", ex.facs[7], 0.0f, 1.2f);
    rail1D("##hdDnLip", 0.0f, 74.0f, 24.0f, "Lower Lip Down (AU16)", ex.facs[8], 0.0f, 1.2f);
    rail1D("##hdFrown", -32.0f, 68.0f, 24.0f, "Mouth Frown (AU15)", ex.facs[4], 0.0f, 1.2f);
    rail1D("##hdWide",   32.0f, 68.0f, 24.0f, "Mouth Wide (AU20)", ex.facs[1], 0.0f, 1.2f);

    float invJaw = -ex.jawAngleDeg;
    box2D("##hdJaw", 0.0f, 104.0f, 28.0f, "Jaw Shift X / Open Down",
          ex.jawShiftX, -1.0f, 1.0f, invJaw, -24.0f, 0.0f);
    ex.jawAngleDeg = -invJaw;

    box2D("##hdPurse", -114.0f, 92.0f, 28.0f, "Lip Purse (X) / Funnel (Y)",
          ex.facs[5], 0.0f, 1.2f, ex.facs[6], 0.0f, 1.2f);
    dl->AddText(ImVec2(P(-132, 110).x, P(-132, 110).y), IM_COL32(148, 163, 184, 210), "Purse/Funnel");

    box2D("##hdPress", 114.0f, 92.0f, 28.0f, "Lip Press (X) / Chin Raise (Y)",
          ex.facs[17], 0.0f, 1.2f, ex.facs[18], 0.0f, 1.2f);
    dl->AddText(ImVec2(P(86, 110).x, P(86, 110).y), IM_COL32(148, 163, 184, 210), "Press/Chin");

    ImGui::SetCursorScreenPos(ImVec2(p0.x, p0.y + boardH + 6.0f));
    ImGui::Dummy(ImVec2(1.0f, 1.0f));

    // Bottom quick Viseme strip + Reset to Zero
    static constexpr const char* kQVNames[9] = {"None", "AA", "EE", "IH", "OH", "OO", "FV", "MBP", "SH"};
    float vw = std::floor((boardW - 12.0f) / 5.0f);
    for (int vi = 0; vi < 9; ++vi) {
        if (vi % 5 != 0) ImGui::SameLine(0.0f, 3.0f);
        bool sel = (vi == 0 && ui.activeViseme < 0 && ex.preset == ExpressionPreset::Neutral) || (ui.activeViseme == vi - 1);
        ImGui::PushID(960 + vi);
        if (studioTabBtn(kQVNames[vi], sel, ImVec2(vw, 22.0f), ctx.fontSemibold)) {
            if (vi == 0) {
                ui.activeViseme = -1;
                if (act.applyExpressionPreset) act.applyExpressionPreset(ExpressionPreset::Neutral);
            } else {
                ui.activeViseme = vi - 1;
                if (act.applyViseme) act.applyViseme(vi - 1, ui.visemeStrength);
            }
            anyCommit = true;
        }
        ImGui::PopID();
    }
    ImGui::SameLine(0.0f, 3.0f);
    if (ImGui::Button("Reset##hdZ", ImVec2(vw, 22.0f))) {
        ui.activeViseme = -1;
        if (ctx.headControlYaw) *ctx.headControlYaw = 0.0f;
        if (ctx.headControlPitch) *ctx.headControlPitch = 0.0f;
        if (act.applyExpressionPreset) act.applyExpressionPreset(ExpressionPreset::Neutral);
        anyCommit = true;
    }
}

// ---------------------------------------------------------------------------
// Direct 3D Face-Region Interactive Handles (viewport overlay, non-blocking)
// ---------------------------------------------------------------------------
static void drawDirectFaceHandles(CharacterCreatorContext& ctx, CharacterCreatorActions& act,
                                  CharacterCreatorUIState& ui, const ViewportMetrics& vm) {
    if (!ui.showFaceHandles || !ctx.camera || !ctx.controller || !ctx.expr || !ctx.nose) return;
    if (vm.vw < 120 || vm.vh < 120) return;

    float aspect = float(vm.vw) / float(vm.vh);
    glm::mat4 mvp = ctx.camera->projectionMatrix(aspect) * ctx.camera->viewMatrix() * ctx.headModel;
    auto projPt = [&](const glm::vec3& localP, ImVec2& out) -> bool {
        glm::vec4 clip = mvp * glm::vec4(localP, 1.0f);
        if (clip.w <= 1e-4f) return false;
        glm::vec3 ndc = glm::vec3(clip) / clip.w;
        if (ndc.x < -0.92f || ndc.x > 0.92f || ndc.y < -0.92f || ndc.y > 0.92f) return false;
        out.x = float(vm.vx) + (ndc.x * 0.5f + 0.5f) * float(vm.vw);
        out.y = float(ctx.fbHeight) - (float(vm.vy) + (ndc.y * 0.5f + 0.5f) * float(vm.vh));
        return true;
    };

    glm::vec3 le = ctx.controller->leftEyeCenter();
    glm::vec3 re = ctx.controller->rightEyeCenter();
    glm::vec3 ec = 0.5f * (le + re);
    float ipd = std::max(0.04f, glm::length(le - re));

    struct Anchor { int id; glm::vec3 pos; const char* name; const char* hint; };
    std::array<Anchor, 14> anchors{{
        {0,  ec + glm::vec3(0.0f,         ipd * 0.62f,  0.032f), "Forehead",   "Drag X: Cranium Width | Y: Cranium Height"},
        {1,  le + glm::vec3(0.0f,         ipd * 0.28f,  0.022f), "Brow L",     "Drag vertical: Brow Arch & Height"},
        {2,  re + glm::vec3(0.0f,         ipd * 0.28f,  0.022f), "Brow R",     "Drag vertical: Brow Arch & Height"},
        {3,  le + glm::vec3( ipd * 0.12f,-ipd * 0.09f,  0.020f), "Eye L",      "Drag X: Eye Size | Y: Upper Lid Fold"},
        {4,  re + glm::vec3(-ipd * 0.12f,-ipd * 0.09f,  0.020f), "Eye R",      "Drag X: Eye Size | Y: Upper Lid Fold"},
        {5,  ec + glm::vec3(0.0f,        -ipd * 0.14f,  0.035f), "Nose Bridge","Drag X: Bridge Width | Y: Bridge Height"},
        {6,  ec + glm::vec3(0.0f,        -ipd * 0.42f,  0.044f), "Nose Tip",   "Drag X: Tip Width | Y: Tip Projection"},
        {7,  ec + glm::vec3(-ipd * 0.20f,-ipd * 0.44f,  0.030f), "Nose Wing",  "Drag X: Alar Width | Y: Nostril Width"},
        {8,  le + glm::vec3( ipd * 0.24f,-ipd * 0.42f,  0.008f), "Cheek L",    "Drag X: Cheekbone | Y: Fullness"},
        {9,  re + glm::vec3(-ipd * 0.24f,-ipd * 0.42f,  0.008f), "Cheek R",    "Drag X: Cheekbone | Y: Fullness"},
        {10, ec + glm::vec3(0.0f,        -ipd * 0.72f,  0.035f), "Upper Lip",  "Drag X: Cupid's Bow | Y: Upper Lip Vol"},
        {11, ec + glm::vec3(-ipd * 0.34f,-ipd * 0.84f,  0.028f), "Mouth Corner","Drag X: Mouth Width | Y: Corner Lift"},
        {12, re + glm::vec3(-ipd * 0.85f,-ipd * 0.12f, -0.062f), "Ear",        "Drag X: Ear Pin/Flare | Y: Ear Size"},
        {13, ec + glm::vec3(0.0f,        -ipd * 1.24f,  0.026f), "Chin & Jaw", "Drag X: Jaw Width | Y: Chin Height"},
    }};

    const float hitSz = 24.0f * std::min(vm.scale, 1.3f);
    for (const auto& a : anchors) {
        ImVec2 sc;
        if (!projPt(a.pos, sc)) continue;
        // Keep away from dock edges
        if (sc.x < float(vm.vx) + hitSz || sc.x > float(vm.vx + vm.vw) - hitSz) continue;
        if (sc.y < (ctx.fbHeight - float(vm.vy + vm.vh)) + hitSz || sc.y > (ctx.fbHeight - float(vm.vy)) - hitSz) continue;

        char wname[32];
        std::snprintf(wname, sizeof(wname), "##FHandle_%d", a.id);
        ImGui::SetNextWindowPos(ImVec2(sc.x - hitSz * 0.5f, sc.y - hitSz * 0.5f), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(hitSz, hitSz), ImGuiCond_Always);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, ImVec2(10, 10));
        if (ImGui::Begin(wname, nullptr,
                         ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground |
                         ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                         ImGuiWindowFlags_NoNavFocus | ImGuiWindowFlags_NoScrollbar)) {
            ImGui::InvisibleButton("##h", ImVec2(hitSz, hitSz));
            bool hov = ImGui::IsItemHovered();
            bool actv = ImGui::IsItemActive();

            ImDrawList* dl = ImGui::GetWindowDrawList();
            ImVec2 c(sc.x, sc.y);
            if (ui.showControlAreas) {
                dl->AddCircle(c, hitSz * 0.56f, IM_COL32(56, 189, 248, (hov || actv) ? 165 : 95), 24, 1.15f);
            }
            float r = (hov || actv) ? 6.5f : 4.5f;
            dl->AddCircleFilled(c, r + 1.5f, IM_COL32(12, 15, 22, 175));
            dl->AddCircle(c, r, (hov || actv) ? kU32Accent : IM_COL32(229, 231, 235, 195), 20, (hov || actv) ? 2.0f : 1.3f);
            dl->AddCircleFilled(c, 2.0f, (hov || actv) ? kU32Accent : IM_COL32(229, 231, 235, 220));

            if (hov || actv) {
                dl->AddText(ImVec2(c.x + r + 5.0f, c.y - 7.0f), kU32TextPrimary, a.name);
                if (!actv) ImGui::SetTooltip("%s\n%s", a.name, a.hint);
            }

            if (actv && ImGui::IsMouseDragging(0, 1.0f)) {
                ImVec2 d = ImGui::GetIO().MouseDelta;
                float dx = d.x * 0.012f;
                float dy = d.y * 0.012f;
                auto& sc2 = ctx.expr->sculpt;
                switch (a.id) {
                case 0: // Forehead
                    sc2.headWidthMm = std::clamp(sc2.headWidthMm + dx * 12.0f, -12.0f, 12.0f);
                    sc2.craniumHeightMm = std::clamp(sc2.craniumHeightMm - dy * 12.0f, -12.0f, 12.0f);
                    ctx.dirtyGeometry = true;
                    break;
                case 1: // Brow L
                case 2: // Brow R
                    if (ctx.brow) {
                        ctx.brow->archHeight = std::clamp(ctx.brow->archHeight - dy * 1.4f, -1.0f, 2.0f);
                        ctx.brow->verticalOffsetMm = std::clamp(ctx.brow->verticalOffsetMm - dy * 3.5f, -4.0f, 4.0f);
                        ctx.dirtyBrows = true;
                    }
                    break;
                case 3: // Eye L
                case 4: // Eye R
                    sc2.eyeSizePct = std::clamp(sc2.eyeSizePct + dx * 18.0f, -15.0f, 15.0f);
                    sc2.upperLidFoldMm = std::clamp(sc2.upperLidFoldMm - dy * 3.0f, -3.5f, 3.5f);
                    ctx.dirtyGeometry = true;
                    break;
                case 5: // Nose Bridge
                    ctx.nose->bridgeWidthMm = std::clamp(ctx.nose->bridgeWidthMm + dx * 6.0f, -5.0f, 5.0f);
                    ctx.nose->bridgeHeightMm = std::clamp(ctx.nose->bridgeHeightMm - dy * 6.0f, -6.0f, 6.0f);
                    ctx.dirtyGeometry = true;
                    break;
                case 6: // Nose Tip
                    ctx.nose->tipWidthMm = std::clamp(ctx.nose->tipWidthMm + dx * 5.0f, -4.0f, 4.0f);
                    ctx.nose->tipProjectionMm = std::clamp(ctx.nose->tipProjectionMm - dy * 6.0f, -6.0f, 6.0f);
                    ctx.dirtyGeometry = true;
                    break;
                case 7: // Nose Wing
                    ctx.nose->alarWidthMm = std::clamp(ctx.nose->alarWidthMm - dx * 6.0f, -5.0f, 5.0f);
                    ctx.nose->nostrilWidthMm = std::clamp(ctx.nose->nostrilWidthMm - dy * 4.0f, -3.5f, 3.5f);
                    ctx.dirtyGeometry = true;
                    break;
                case 8: // Cheek L
                case 9: // Cheek R
                    sc2.cheekboneProminenceMm = std::clamp(sc2.cheekboneProminenceMm + dx * (a.id == 8 ? 8.0f : -8.0f), -8.0f, 10.0f);
                    sc2.cheekFullnessMm = std::clamp(sc2.cheekFullnessMm - dy * 8.0f, -8.0f, 10.0f);
                    ctx.dirtyGeometry = true;
                    break;
                case 10: // Upper Lip
                    sc2.cupidsBow = std::clamp(sc2.cupidsBow + dx * 1.4f, -1.0f, 1.0f);
                    sc2.upperLipVolume = std::clamp(sc2.upperLipVolume - dy * 1.6f, -1.0f, 1.5f);
                    ctx.dirtyGeometry = true;
                    break;
                case 11: // Mouth Corner
                    sc2.mouthWidthMm = std::clamp(sc2.mouthWidthMm - dx * 8.0f, -7.0f, 7.0f);
                    sc2.lipCornerLiftMm = std::clamp(sc2.lipCornerLiftMm - dy * 5.0f, -4.0f, 4.0f);
                    ctx.dirtyGeometry = true;
                    break;
                case 12: // Ear
                    sc2.earProtrusionDeg = std::clamp(sc2.earProtrusionDeg + dx * 16.0f, -18.0f, 20.0f);
                    sc2.earSizePct = std::clamp(sc2.earSizePct - dy * 20.0f, -25.0f, 25.0f);
                    ctx.dirtyGeometry = true;
                    break;
                case 13: // Chin & Jaw
                    sc2.jawWidthMm = std::clamp(sc2.jawWidthMm + dx * 10.0f, -10.0f, 10.0f);
                    sc2.chinHeightMm = std::clamp(sc2.chinHeightMm - dy * 10.0f, -10.0f, 10.0f);
                    ctx.dirtyGeometry = true;
                    break;
                }
            }
            if (ImGui::IsItemDeactivatedAfterEdit()) {
                gHistory.pushIfChanged(ctx);
            }
            (void)act;
        }
        ImGui::End();
        ImGui::PopStyleVar(2);
    }
}

// ---------------------------------------------------------------------------
// Clean Helpers for Right-Click Viewport Context Menu & Subtle Randomize
// ---------------------------------------------------------------------------
static void applySubtleRandomize(CharacterCreatorContext& ctx) {
    static uint32_t rng = 0x51F09A3Bu;
    auto rnd = [&]() {
        rng = rng * 1664525u + 1013904223u;
        return (float((rng >> 8) & 0xFFFF) / 32767.5f) - 1.0f; // [-1, 1]
    };
    if (ctx.expr && ctx.nose) {
        auto& sc = ctx.expr->sculpt;
        sc.headWidthMm           = std::clamp(sc.headWidthMm + rnd() * 1.8f, -12.0f, 12.0f);
        sc.cheekboneProminenceMm = std::clamp(sc.cheekboneProminenceMm + rnd() * 1.6f, -8.0f, 10.0f);
        sc.jawWidthMm            = std::clamp(sc.jawWidthMm + rnd() * 1.8f, -10.0f, 10.0f);
        sc.chinProjectionMm      = std::clamp(sc.chinProjectionMm + rnd() * 1.5f, -10.0f, 10.0f);
        sc.eyeSizePct            = std::clamp(sc.eyeSizePct + rnd() * 2.5f, -15.0f, 15.0f);
        sc.upperLidFoldMm        = std::clamp(sc.upperLidFoldMm + rnd() * 0.45f, -3.5f, 3.5f);
        sc.mouthWidthMm          = std::clamp(sc.mouthWidthMm + rnd() * 1.4f, -7.0f, 7.0f);
        ctx.nose->bridgeHeightMm = std::clamp(ctx.nose->bridgeHeightMm + rnd() * 1.0f, -6.0f, 6.0f);
        ctx.nose->tipProjectionMm = std::clamp(ctx.nose->tipProjectionMm + rnd() * 1.1f, -6.0f, 6.0f);
        ctx.nose->alarWidthMm    = std::clamp(ctx.nose->alarWidthMm + rnd() * 0.9f, -5.0f, 5.0f);
        ctx.dirtyGeometry = true;
    }
    if (ctx.skin) {
        ctx.skin->melaninShift = std::clamp(ctx.skin->melaninShift + rnd() * 0.06f, -0.5f, 0.5f);
        ctx.skin->hemoglobinWarmth = std::clamp(ctx.skin->hemoglobinWarmth + rnd() * 0.03f, -0.5f, 0.5f);
    }
}

// ---------------------------------------------------------------------------
// Zone 1: Clean Commercial Desktop Top Bar (File / Edit / View / Character / Window)
// ---------------------------------------------------------------------------
static void drawTopBar(CharacterCreatorContext& ctx, CharacterCreatorActions& act,
                       CharacterCreatorUIState& ui, const ViewportMetrics& vm) {
    const float W = float(std::max(320, ctx.fbWidth));
    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(W, vm.menuH), ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f, 5.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, kColBaseBg);

    if (ImGui::Begin("##FBTopBar", nullptr,
                     ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                     ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollbar)) {
        const float btnH = std::max(22.0f, vm.menuH - 10.0f);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->AddLine(ImVec2(0.0f, vm.menuH - 1.0f), ImVec2(W, vm.menuH - 1.0f), kU32Border, 1.0f);

        // Brand + Subtle Dirty Marker
        {
            ScopedFont bf(ctx.fontBold);
            ImGui::AlignTextToFramePadding();
            ImGui::TextColored(kColTextPrimary, "Character");
            ImGui::SameLine(0.0f, 5.0f);
            ImGui::TextColored(kColAccent, "Creator");
            if (gHistory.isDirty(ctx)) {
                ImGui::SameLine(0.0f, 3.0f);
                ImGui::TextColored(kColWarn, "*");
            }
        }
        ImGui::SameLine(0.0f, 16.0f);

        auto menuBtn = [&](const char* lbl, const char* popId) {
            bool isOpen = ImGui::IsPopupOpen(popId);
            ImGui::PushStyleColor(ImGuiCol_Button, isOpen ? kColSurfaceHi : ImVec4(0, 0, 0, 0));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, kColSurfaceHi);
            ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0, 0, 0, 0));
            ImGui::PushStyleColor(ImGuiCol_Text, isOpen ? kColAccent : kColTextPrimary);
            bool hit = ImGui::Button(lbl, ImVec2(0.0f, btnH));
            ImGui::PopStyleColor(4);
            if (hit) ImGui::OpenPopup(popId);
            // drop the menu down below its button (it opened at the cursor and covered the neighbouring menu buttons)
            ImGui::SetNextWindowPos(ImVec2(ImGui::GetItemRectMin().x, ImGui::GetItemRectMax().y + 2.0f), ImGuiCond_Appearing);
            return isOpen;
        };

        menuBtn("File", "##MenuFile");
        if (ImGui::BeginPopup("##MenuFile")) {
            if (ImGui::MenuItem("New / Reset Character")) {
                ui.compareOriginal = false;
                if (act.resetAll) act.resetAll();
                gHistory.pushIfChanged(ctx);
                setStudioToast(ui, "Character reset");
            }
            if (ImGui::MenuItem("Open Character...")) {
                ui.showSaveLoadModal = true;
            }
            if (ImGui::BeginMenu("Export glTF (.glb)")) {
                if (ImGui::MenuItem("Garments + accessories (redistributable)") && act.exportGlb) act.exportGlb(0);
                if (ImGui::MenuItem("Full character + rig + animation (research licence)") && act.exportGlb) act.exportGlb(1);
                ImGui::EndMenu();
            }
            if (ImGui::MenuItem("Save Character", "Ctrl+S")) {
                gHistory.setCompare(false, ctx, act);
                ui.compareOriginal = false;
                if (ctx.dirtyGeometry && act.syncCollider) act.syncCollider();
                if (act.saveBundle) act.saveBundle();
                setStudioToast(ui, "Character saved");
            }
            ImGui::Separator();
            if (ImGui::MenuItem("Import Head Mesh (.obj)...")) {
                ui.showImportHeadModal = true;
            }
            if (ImGui::MenuItem("Import Skin Texture...")) {
                ui.showImportSkinModal = true;
            }
            ImGui::Separator();
            if (ImGui::MenuItem("Export Mesh (.obj)") && act.exportObj) {
                act.exportObj();
                setStudioToast(ui, "Mesh exported");
            }
            if (ImGui::MenuItem("Capture Viewport Image") && act.saveScreenshot) {
                act.saveScreenshot();
                setStudioToast(ui, "Viewport image captured");
            }
            ImGui::EndPopup();
        }

        ImGui::SameLine(0.0f, 2.0f);
        menuBtn("Edit", "##MenuEdit");
        if (ImGui::BeginPopup("##MenuEdit")) {
            if (ImGui::MenuItem("Undo", "Ctrl+Z", false, gHistory.canUndo())) gHistory.undo(ctx, act);
            if (ImGui::MenuItem("Redo", "Ctrl+Y", false, gHistory.canRedo())) gHistory.redo(ctx, act);
            if (ImGui::MenuItem("Before / After Compare", nullptr, ui.compareOriginal)) {
                ui.compareOriginal = !ui.compareOriginal;
                gHistory.setCompare(ui.compareOriginal, ctx, act);
            }
            ImGui::Separator();
            if (ImGui::MenuItem("Reset Sculpt Morphs")) {
                if (ctx.expr) ctx.expr->sculpt = HeadSculptParams{};
                if (ctx.nose) *ctx.nose = NoseParams{};
                ctx.dirtyGeometry = true;
                gHistory.pushIfChanged(ctx);
                setStudioToast(ui, "Morphs reset");
            }
            if (ImGui::MenuItem("Reset Expression")) {
                if (act.applyExpressionPreset) act.applyExpressionPreset(ExpressionPreset::Neutral);
                gHistory.pushIfChanged(ctx);
            }
            if (ImGui::MenuItem("Reset Hair") && ctx.studio) {
                ctx.studio->applyPreset("ponytail_low");
                ctx.studio->requestRegenerate();
                gHistory.pushIfChanged(ctx);
            }
            ImGui::EndPopup();
        }

        ImGui::SameLine(0.0f, 2.0f);
        menuBtn("Character", "##MenuCharacter");
        if (ImGui::BeginPopup("##MenuCharacter")) {
            if (ImGui::MenuItem("New Human from Scratch")) {
                ui.compareOriginal = false;
                if (act.startFromScratch) act.startFromScratch(0);
                gHistory.resetBaseline(ctx);
                setStudioToast(ui, "New parametric human created");
            }
            if (ImGui::MenuItem("Generate Random Human")) {
                ui.compareOriginal = false;
                if (act.randomizeHuman) act.randomizeHuman();
                gHistory.pushIfChanged(ctx);
                setStudioToast(ui, "Random human generated");
            }
            ImGui::Separator();
            if (ImGui::MenuItem("ActorMIXER Blending Wheel...", nullptr, ui.showActorMixer)) {
                ui.showActorMixer = !ui.showActorMixer;
            }
            if (ImGui::MenuItem("HD Face Control Board...", nullptr, ui.showHDFaceControl)) {
                ui.showHDFaceControl = !ui.showHDFaceControl;
            }
            if (ImGui::MenuItem("Load Neutral Parametric Base")) {
                ui.compareOriginal = false;
                if (act.startFromScratch) act.startFromScratch(0);
                gHistory.resetBaseline(ctx);
                setStudioToast(ui, "Neutral base loaded");
            }
            ImGui::Separator();
            if (ImGui::MenuItem("Build from Photo (Headshot)...")) {
                ui.showPhotoModal = true;
            }
            if (ImGui::MenuItem("Refine Face (68-Pt Photo Editor)...", nullptr, ui.showRefineFace)) {
                ui.showRefineFace = !ui.showRefineFace;
            }
            if (ImGui::MenuItem("Import Head Mesh (.obj)...")) {
                ui.showImportHeadModal = true;
            }
            ImGui::EndPopup();
        }

        ImGui::SameLine(0.0f, 2.0f);
        menuBtn("Sculpt", "##MenuSculpt");
        if (ImGui::BeginPopup("##MenuSculpt")) {
            ImGui::MenuItem("Direct 3D Sculpt Handles", nullptr, &ui.showFaceHandles);
            if (ImGui::MenuItem("Refine Face (68-Pt Photo Editor)...", nullptr, ui.showRefineFace)) ui.showRefineFace = !ui.showRefineFace;
            if (ImGui::MenuItem("HD Face Control Board...", nullptr, ui.showHDFaceControl)) ui.showHDFaceControl = !ui.showHDFaceControl;
            if (ImGui::MenuItem("ActorMIXER Blending Wheel...", nullptr, ui.showActorMixer)) ui.showActorMixer = !ui.showActorMixer;
            ImGui::Separator();
            if (ImGui::MenuItem("Reset Sculpt Morphs")) {
                if (ctx.expr) ctx.expr->sculpt = HeadSculptParams{};
                if (ctx.nose) *ctx.nose = NoseParams{};
                ctx.dirtyGeometry = true;
                gHistory.pushIfChanged(ctx);
                setStudioToast(ui, "Morphs reset");
            }
            ImGui::MenuItem("Symmetry Lock (FACS & Morphs)", nullptr, &gHistory.symFacs);
            if (ImGui::MenuItem("Subtle Randomize")) {
                applySubtleRandomize(ctx);
                gHistory.pushIfChanged(ctx);
                setStudioToast(ui, "Applied subtle facial variation");
            }
            if (act.regenerateThumbs && ImGui::MenuItem("Refresh Asset Thumbnails")) {
                act.regenerateThumbs();
                gThumbCache.invalidate();
                setStudioToast(ui, "Thumbnails refreshed");
            }
            ImGui::EndPopup();
        }

        ImGui::SameLine(0.0f, 2.0f);
        menuBtn("Hair", "##MenuHair");
        if (ImGui::BeginPopup("##MenuHair")) {   // Phase 18
            if (ImGui::MenuItem("Hair Workspace")) ui.pendingWorkspace = 3;
            if (ctx.studio && ImGui::BeginMenu("Hairstyle")) {
                static const char* kStyles[13][2] = {{"Natural Afro", "short_afro"}, {"Tapered Pixie", "pixie_short"}, {"French Bob", "bob_bangs"},
                    {"Wavy Lob", "wavy_shoulder"}, {"Half-Up Waves", "half_up_waves"}, {"Layered Long", "long_straight_layered"}, {"Long Curls", "long_curly"},
                    {"Low Ponytail", "ponytail_low"}, {"Twin Tails", "twin_pigtails"}, {"Classic Chignon", "chignon_bun"}, {"French Braid", "french_braid"},
                    {"High Ponytail", "ponytail_high"}, {"Twin Braids", "double_dutch_braids"}};
                for (auto& s : kStyles)
                    if (ImGui::MenuItem(s[0], nullptr, ctx.studio->spec.name == s[1])) { ctx.studio->applyPreset(s[1]); ctx.studio->requestRegenerate(); gHistory.pushIfChanged(ctx); }
                ImGui::EndMenu();
            }
            if (ctx.studio && ImGui::MenuItem("Live Wind", nullptr, ctx.studio->simParams.windSpeed > 0.01f))
                ctx.studio->simParams.windSpeed = ctx.studio->simParams.windSpeed > 0.01f ? 0.0f : 3.0f;
            if (ctx.studio && ImGui::MenuItem("Regenerate Groom")) ctx.studio->requestRegenerate();
            if (ImGui::MenuItem("Reset Hair") && ctx.studio) { ctx.studio->applyPreset("ponytail_low"); ctx.studio->requestRegenerate(); gHistory.pushIfChanged(ctx); }
            ImGui::EndPopup();
        }

        ImGui::SameLine(0.0f, 2.0f);
        menuBtn("Wardrobe", "##MenuWardrobe");
        if (ImGui::BeginPopup("##MenuWardrobe")) {
            if (ImGui::MenuItem("Wardrobe Workspace")) ui.pendingWorkspace = 4;
            if (ctx.body) {
                ImGui::Separator();
                for (auto& g : ctx.body->garments())
                    if (ImGui::MenuItem(garmentLabel(g.name), nullptr, g.visible)) { g.visible = !g.visible; if (!ctx.body->enabled) ctx.body->enabled = true; ctx.body->markGarmentsDirty(); gHistory.pushIfChanged(ctx); }
                ImGui::Separator();
                bool dyn = ctx.body->clothDynamics;
                if (ImGui::MenuItem("Dynamic Cloth (PBD)", nullptr, dyn)) { ctx.body->clothDynamics = !dyn; ctx.body->markGarmentsDirty(); }
            }
            ImGui::EndPopup();
        }

        ImGui::SameLine(0.0f, 2.0f);
        menuBtn("Rig", "##MenuRig");
        if (ImGui::BeginPopup("##MenuRig")) {
            if (ImGui::MenuItem("Rigging Workspace")) ui.pendingWorkspace = 6;
            ImGui::MenuItem("Skeleton Overlay", nullptr, &ui.showSkeleton);
            ImGui::MenuItem("IK on Hands & Feet", nullptr, &ui.ikMode);
            ImGui::Separator();
            static const char* kTools[4] = {"Select", "Move (root)", "Rotate (joint)", "Scale"};
            static const char* kKeys[4] = {"Q", "W", "E", "R"};
            for (int t = 0; t < 4; ++t) if (ImGui::MenuItem(kTools[t], kKeys[t], ui.tool == t, t != 3)) { ui.tool = t; if (t) ui.showSkeleton = true; }
            ImGui::MenuItem("Local Axes", nullptr, &ui.gizmoLocal);
            ImGui::MenuItem("Snap (15 deg / 1 cm)", nullptr, &ui.gizmoSnap);
            ImGui::Separator();
            const bool wv = ui.weightVizJoint >= 0;
            if (ImGui::MenuItem("Weight Heat Map (selected joint)", nullptr, wv, ui.selJoint >= 0 || wv)) ui.weightVizJoint = wv ? -1 : ui.selJoint;
            ImGui::EndPopup();
        }

        ImGui::SameLine(0.0f, 2.0f);
        menuBtn("Animation", "##MenuAnimation");
        if (ImGui::BeginPopup("##MenuAnimation")) {
            if (ImGui::MenuItem("Animation Workspace")) ui.pendingWorkspace = 7;
            static const char* kEd[5] = {"Timeline", "Dope Sheet", "Graph Editor", "NLA Editor", "Motion Graph"};
            for (int e = 0; e < 5; ++e) if (ImGui::MenuItem(kEd[e], nullptr, ui.showAnimDock && ui.animEditor == e)) { ui.showAnimDock = true; ui.animEditor = e; }
            ImGui::Separator();
            if (ctx.timeline) {
                if (ImGui::MenuItem(ctx.timeline->playing ? "Pause" : "Play", "Space")) ctx.timeline->playing = !ctx.timeline->playing;
                ImGui::MenuItem("Auto-key", nullptr, &ui.autoKey);
                if (ImGui::MenuItem("Push Down Action to NLA")) {
                    if (ctx.timeline->pushDownAction("Clip " + std::to_string(ctx.timeline->clips.size() + 1)) >= 0) gHistory.pushIfChanged(ctx);
                }
            }
            ImGui::EndPopup();
        }

        ImGui::SameLine(0.0f, 2.0f);
        menuBtn("Render", "##MenuRender");
        if (ImGui::BeginPopup("##MenuRender")) {
            if (ImGui::BeginMenu("Camera Angle")) {
                if (ImGui::MenuItem("Portrait 3/4", "1")) setStudioCameraView(ctx, 0);
                if (ImGui::MenuItem("Front",        "2")) setStudioCameraView(ctx, 1);
                if (ImGui::MenuItem("Left Profile", "3")) setStudioCameraView(ctx, 2);
                if (ImGui::MenuItem("Right Profile","4")) setStudioCameraView(ctx, 3);
                if (ImGui::MenuItem("Back View",    "5")) setStudioCameraView(ctx, 4);
                if (ImGui::MenuItem("Eyes Close-Up","6")) setStudioCameraView(ctx, 5);
                if (ImGui::MenuItem("Ears Close-Up"))     setStudioCameraView(ctx, 6);
                ImGui::EndMenu();
            }
            if (ImGui::BeginMenu("Studio Backdrop")) {
                static const char* kBgs[4] = {"Dark Slate", "Warm Portrait", "Neutral Studio", "Minimal Dark"};
                for (int b = 0; b < 4; ++b) {
                    if (ImGui::MenuItem(kBgs[b], nullptr, ui.backdropMode == b)) ui.backdropMode = b;
                }
                ImGui::EndMenu();
            }
            if (ImGui::BeginMenu("Lighting")) {
                for (int li = 0; li < int(kLightNames.size()); ++li) {
                    bool sel = ctx.lightPresetIdx && (*ctx.lightPresetIdx == li);
                    if (ImGui::MenuItem(kLightNames[li], nullptr, sel) && act.applyLightingPreset) {
                        act.applyLightingPreset(li);
                        gHistory.pushIfChanged(ctx);
                    }
                }
                ImGui::EndMenu();
            }
            if (ctx.studio && ImGui::BeginMenu("Render Quality")) {
                int q = ctx.studio->quality();
                if (ImGui::MenuItem("Realtime", nullptr, q == 0)) ctx.studio->setQuality(0);
                if (ImGui::MenuItem("High",     nullptr, q == 1)) ctx.studio->setQuality(1);
                if (ImGui::MenuItem("Ultra",    nullptr, q == 2)) ctx.studio->setQuality(2);
                ImGui::Separator();
                ImGui::MenuItem("Adaptive Viewport Scale (85%)", nullptr, &ui.adaptivePerf);
                ImGui::MenuItem("VSync", nullptr, &ui.vsyncEnabled);
                ImGui::EndMenu();
            }
            ImGui::Separator();
            if (act.captureStill && ImGui::MenuItem("Capture Still (PNG)")) act.captureStill();
            if (act.saveScreenshot && ImGui::MenuItem("Capture Viewport Image")) { act.saveScreenshot(); setStudioToast(ui, "Viewport image captured"); }
            if (ImGui::MenuItem("Rendering Workspace")) ui.pendingWorkspace = 8;
            ImGui::EndPopup();
        }

        ImGui::SameLine(0.0f, 2.0f);
        menuBtn("Window", "##MenuWindow");
        if (ImGui::BeginPopup("##MenuWindow")) {
            {
                bool lib = leftDockVisible(ui, ctx.fbWidth);
                if (ImGui::MenuItem("Content Library", nullptr, lib)) { ui.showLeftDock = !lib; ui.leftPinned = !lib; }
            }
            ImGui::MenuItem("Inspector",       nullptr, &ui.showRightDock);
            ImGui::MenuItem("AI Assistant",    nullptr, &ui.showAIPanel);
            ImGui::MenuItem("Animation Editors", nullptr, &ui.showAnimDock);
            ImGui::MenuItem("Animation Bar",   nullptr, &ui.showTimelineBar);
            ImGui::MenuItem("Performance Overlay", nullptr, &ui.showPerfDrawer);
            ImGui::Separator();
            bool focusMode = (!ui.showLeftDock && !ui.showRightDock);
            if (ImGui::MenuItem("Viewport Focus Mode", "Tab", focusMode)) {
                bool showDocks = focusMode;
                ui.showLeftDock = showDocks;
                ui.showRightDock = showDocks;
            }
            ImGui::Separator();
            ImGui::MenuItem("ActorMIXER Window", nullptr, &ui.showActorMixer);
            ImGui::MenuItem("HD Face Control Window", nullptr, &ui.showHDFaceControl);
            ImGui::MenuItem("Refine Face (68-Pt Photo)", nullptr, &ui.showRefineFace);
            ImGui::Separator();
            if (ImGui::MenuItem("Save Workspace Layout")) { saveLayout(ui); setStudioToast(ui, "Layout saved for this workspace"); }
            if (ImGui::MenuItem("Reset Workspace Layout")) { ui.leftWUser = ui.rightWUser = ui.animHUser = ui.aiWUser = -1.0f; saveLayout(ui); }
            ImGui::EndPopup();
        }

        ImGui::SameLine(0.0f, 2.0f);
        menuBtn("Help", "##MenuHelp");
        if (ImGui::BeginPopup("##MenuHelp")) {
            if (ImGui::MenuItem("Keyboard Shortcuts")) ui.showShortcuts = true;
            if (ImGui::MenuItem("Licences & Asset Terms")) ui.showLicences = true;
            ImGui::Separator();
            ImGui::TextColored(kColTextMuted, "Character Creator");
            ImGui::EndPopup();
        }

        // right-aligned icon groups  [undo redo] | [save capture] | [compare quality] | [Cmd] [AI]
        static const char* kQual[3] = {"Realtime", "High", "Ultra"};
        const int q = ctx.studio ? std::clamp(ctx.studio->quality(), 0, 2) : 0;
        const float ib = std::min(btnH, ui20::kTool);
        const float cmdW = ImGui::CalcTextSize(fbicon::kSearch).x + ImGui::CalcTextSize(" Cmd").x + 14.0f;
        const float aiW = ImGui::CalcTextSize(fbicon::kSparkles).x + ImGui::CalcTextSize("  Assistant").x + 18.0f;
        const float rightClusterW = ib * 6.0f + 2.0f * 5.0f + 13.0f * 3.0f + ImGui::CalcTextSize("Realtime").x + 34.0f + cmdW + 6.0f + aiW;
        const float rx = W - rightClusterW - 10.0f;
        if (rx > ImGui::GetItemRectMax().x + 12.0f) {
            ImGui::SameLine(rx);
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(2.0f, 0.0f));
            if (ui20::iconButton(fbicon::kUndo2, "Undo", "Ctrl+Z", nullptr, false, ib, gHistory.canUndo())) gHistory.undo(ctx, act);
            ImGui::SameLine();
            if (ui20::iconButton(fbicon::kRedo2, "Redo", "Ctrl+Shift+Z", nullptr, false, ib, gHistory.canRedo())) gHistory.redo(ctx, act);
            ui20::vsep(ib);
            if (ui20::iconButton(fbicon::kSave, "Save Character", "Ctrl+S", "Save the character bundle (head, look, body, garments, animation)", false, ib,
                                 bool(act.saveBundle))) act.saveBundle();
            ImGui::SameLine();
            if (ui20::iconButton(fbicon::kCamera, "Capture Still", "F12", "Save a full-resolution still of the viewport", false, ib,
                                 bool(act.captureStill) || bool(act.saveScreenshot))) {
                if (act.captureStill) act.captureStill(); else act.saveScreenshot();
            }
            ui20::vsep(ib);
            const bool cmp = ui.compareOriginal;
            if (ui20::iconButton(fbicon::kBlend, "Compare", "C", "A/B: show the original character while held on", cmp, ib)) {
                ui.compareOriginal = !ui.compareOriginal;
                gHistory.setCompare(ui.compareOriginal, ctx, act);
            }
            if (ctx.studio) {
                ImGui::SameLine();
                char ql[64];
                std::snprintf(ql, sizeof(ql), "%s %s##Viewport Quality", fbicon::kGauge, kQual[q]);
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
                ImGui::PushStyleColor(ImGuiCol_Text, kColTextMuted);
                if (ImGui::Button(ql, ImVec2(0.0f, ib))) ImGui::OpenPopup("##QualityMenu");
                ImGui::PopStyleColor(2);
                ui20::tip("Viewport Quality", nullptr, "Realtime / High / Ultra shading tiers");
                if (ImGui::BeginPopup("##QualityMenu")) {
                    for (int i = 0; i < 3; ++i)
                        if (ImGui::MenuItem(kQual[i], nullptr, q == i)) ctx.studio->setQuality(i);
                    ImGui::EndPopup();
                }
            }
            ui20::vsep(ib);
            {
                char cl[48];
                std::snprintf(cl, sizeof(cl), "%s Cmd##Command Palette", fbicon::kSearch);
                ImGui::PushStyleColor(ImGuiCol_Button, ui.showCommandPalette ? kColAccentSoft : kColSurface);
                ImGui::PushStyleColor(ImGuiCol_Text, ui.showCommandPalette ? kColAccentHover : kColTextMuted);
                if (ImGui::Button(cl, ImVec2(cmdW, ib))) { ui.showCommandPalette = !ui.showCommandPalette; ui.commandSearch[0] = '\0'; }
                ImGui::PopStyleColor(2);
                ui20::tip("Quick Command Palette", "Ctrl+K", "Search actions, presets, cameras, and panels");
            }
            ImGui::SameLine(0.0f, 6.0f);
            char ail[64];
            std::snprintf(ail, sizeof(ail), "%s  Assistant##AI Assistant", fbicon::kSparkles);
            ImGui::PushStyleColor(ImGuiCol_Button, ui.showAIPanel ? kColAccentSoft : kColSurface);
            ImGui::PushStyleColor(ImGuiCol_Text, ui.showAIPanel ? kColAccentHover : kColTextPrimary);
            if (ImGui::Button(ail, ImVec2(aiW, ib))) ui.showAIPanel = !ui.showAIPanel;
            uiProbeSetSelected(ui.showAIPanel);
            ImGui::PopStyleColor(2);
            ui20::tip("AI Assistant", "Ctrl+Space", "Plan and apply character edits through Character Creator's typed commands");
            ImGui::PopStyleVar();
        }
    }
    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
}

// ---------------------------------------------------------------------------
// Zone 2: Left Content Library (Base, Hair, Eyes, Brows, Skin, Lights)
// ---------------------------------------------------------------------------
static void drawLeftAssetBrowser(CharacterCreatorContext& ctx, CharacterCreatorActions& act,
                                 CharacterCreatorUIState& ui, const ViewportMetrics& vm) {
    if (!leftDockVisible(ui, ctx.fbWidth)) return;
    ImGui::SetNextWindowPos(ImVec2(0.0f, vm.topH), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(vm.leftW, vm.panelH), ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f, 8.0f));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, kColPanelBg);

    if (ImGui::Begin("##FBContentDock", nullptr,
                     ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                     ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollbar)) {
        const float innerW = vm.leftW - 20.0f;
        if (ui.leftTab < 0 || ui.leftTab > 6) ui.leftTab = 1;
        // one icon tab row; the active category is named in the panel title
        static const ui20::Seg kTabs[7] = {
            {fbicon::kFilePlus, nullptr, "Create", "New human, photo build, archetypes and reference scans"},
            {fbicon::kWind, nullptr, "Hair", "Hairstyle library (click or drag onto character)"},
            {fbicon::kEye, nullptr, "Eyes", "Iris and sclera presets (click or drag onto character)"},
            {fbicon::kDroplets, nullptr, "Skin", "Skin material & SkinGen presets"},
            {fbicon::kSpline, nullptr, "Brows", "Eyebrow shapes (click or drag onto character)"},
            {fbicon::kSun, nullptr, "Lights", "Lighting rigs"},
            {fbicon::kLayers, nullptr, "Parts", "Custom saved parts library — drag onto viewport to apply"}};
        {
            const ImVec2 hp = ImGui::GetCursorScreenPos();
            ImDrawList* dl = ImGui::GetWindowDrawList();
            dl->AddRectFilled(ImVec2(hp.x - 4.0f, hp.y - 2.0f), ImVec2(hp.x + innerW + 4.0f, hp.y + 22.0f), IM_COL32(36, 40, 49, 255), 4.0f);
            dl->AddLine(ImVec2(hp.x - 4.0f, hp.y + 22.0f), ImVec2(hp.x + innerW + 4.0f, hp.y + 22.0f), kU32Border, 1.0f);
            ScopedFont bf(ctx.fontBold);
            ImGui::AlignTextToFramePadding();
            ImGui::TextColored(kColTextMuted, "CONTENT");
            ImGui::SameLine(0.0f, 6.0f);
            ImGui::TextColored(kColTextPrimary, "%s", kTabs[ui.leftTab].name);
        }
        {
            const float segW = std::floor((innerW - 6.0f) / 7.0f);
            ui20::segmented("##ContentTabs", &ui.leftTab, kTabs, 7, ui20::kTool, segW);
        }
        float tabH = ImGui::GetFrameHeight();

        ImGui::Spacing();
        ImGui::SetNextItemWidth(innerW - ui20::kDense - 4.0f);
        {
            char hint[64];
            std::snprintf(hint, sizeof(hint), "%s  Search %s", fbicon::kSearch, kTabs[ui.leftTab].name);
            ImGui::InputTextWithHint("##aSearch", hint, ui.contentSearch, sizeof(ui.contentSearch));
        }
        ImGui::SameLine(0.0f, 4.0f);
        if (ui20::iconButton(fbicon::kX, "Clear search", nullptr, nullptr, false, ImGui::GetFrameHeight())) ui.contentSearch[0] = '\0';

        // Hair category pills (All / Short / Medium / Long / Updo)
        if (ui.leftTab == 1) {
            ImGui::Spacing();
            static constexpr const char* kHCats[5] = {"All", "Short", "Med", "Long", "Updo"};
            float cw = std::floor((innerW - 12.0f) / 5.0f);
            for (int c = 0; c < 5; ++c) {
                if (c > 0) ImGui::SameLine(0.0f, 3.0f);
                if (studioTabBtn(kHCats[c], ui.hairCategory == c, ImVec2(cw, tabH * 0.88f), ctx.fontSemibold))
                    ui.hairCategory = c;
            }
        }
        ImGui::Spacing();

        const bool showFooterCard = ((ui.leftTab == 1 && ctx.studio != nullptr) || ui.leftTab == 3);
        const float footerH = (ui.leftTab == 1 && ctx.studio != nullptr)
            ? std::round(108.0f * std::min(vm.scale, 1.25f))
            : (showFooterCard ? std::round(38.0f * std::min(vm.scale, 1.25f)) : 0.0f);
        const float gridH = std::max(90.0f, vm.panelH - (ImGui::GetCursorPosY() + footerH + 10.0f));

        ImGui::PushStyleColor(ImGuiCol_ChildBg, kColBaseBg);
        if (ImGui::BeginChild("##FBAssetGrid", ImVec2(innerW, gridH), true)) {
            float avail = ImGui::GetContentRegionAvail().x;
            int cols = 2;
            float cardW = std::floor((avail - float(cols - 1) * 6.0f) / float(cols));
            int colIdx = 0;
            auto nextSlot = [&]() {
                if (colIdx > 0) ImGui::SameLine(0.0f, 6.0f);
                colIdx = (colIdx + 1) % cols;
            };

            if (ui.leftTab == 6) {
                // Scratch-Built Custom Parts Library with Drag-and-Drop onto FLAME / SMPL
                static const char* kPKinds[11] = {"All", "hair", "eye", "ear", "eyebrows", "nose", "lips", "teeth", "skin", "body", "garment"};
                static const char* kPLabels[11] = {"All", "Hair", "Eyes", "Ears", "Brows", "Nose", "Lips", "Teeth", "Skin", "Body", "Cloth"};
                ui.partFilterKind = std::clamp(ui.partFilterKind, 0, 10);
                if (ui20::badgePill("cpSaveCur", fbicon::kSave, "Save Part", "Save currently edited head/skin/hair/body feature into Custom Parts", false)) {
                    ui.pendingSavePartKind = ui.partFilterKind > 0 ? kPKinds[ui.partFilterKind] : "hair";
                    std::snprintf(ui.newPartName, sizeof(ui.newPartName), "Custom %s", ui.pendingSavePartKind.c_str());
                    ui.showSavePartModal = true;
                }
                ImGui::SameLine(0.0f, 4.0f);
                ImGui::SetNextItemWidth(std::max(72.0f, avail - 88.0f));
                if (ImGui::BeginCombo("##pKindFlt", kPLabels[ui.partFilterKind], ImGuiComboFlags_HeightLargest)) {
                    for (int k = 0; k < 11; ++k)
                        if (ImGui::Selectable(kPLabels[k], ui.partFilterKind == k)) ui.partFilterKind = k;
                    ImGui::EndCombo();
                }
                ImGui::Spacing();
                if (ctx.partLibrary) {
                    const auto& allP = ctx.partLibrary->assets();
                    int shown = 0;
                    std::string toDeleteId;
                    auto iconForKind = [](const std::string& k) -> const char* {
                        if (k == "hair") return fbicon::kWind;
                        if (k == "eye") return fbicon::kEye;
                        if (k == "ear") return fbicon::kEar;
                        if (k == "eyebrows") return fbicon::kSpline;
                        if (k == "skin") return fbicon::kDroplets;
                        if (k == "body") return fbicon::kPersonStanding;
                        if (k == "garment") return fbicon::kShirt;
                        if (k == "lips" || k == "teeth") return fbicon::kSmile;
                        return fbicon::kScanFace;
                    };
                    for (size_t i = 0; i < allP.size(); ++i) {
                        const auto& a = allP[i];
                        if (ui.partFilterKind > 0 && a.kind != kPKinds[ui.partFilterKind]) continue;
                        if (*ui.contentSearch && !containsCI(a.name.c_str(), ui.contentSearch) && !containsCI(a.kind.c_str(), ui.contentSearch)) continue;
                        nextSlot();
                        shown++;
                        ImGui::PushID(900 + int(i));
                        const float cardH = std::round(cardW * 0.94f);
                        const ImVec2 p0 = ImGui::GetCursorScreenPos();
                        const ImVec2 p1(p0.x + cardW, p0.y + cardH);
                        const bool clicked = ImGui::InvisibleButton("##partCard", ImVec2(cardW, cardH));
                        uiProbeNote(a.name.c_str());
                        const bool hov = ImGui::IsItemHovered();
                        if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID)) {
                            const std::string pay = std::string("asset:") + a.id;
                            ImGui::SetDragDropPayload("FB_PART_ASSET", pay.c_str(), pay.size() + 1);
                            ImGui::Text("%s Apply '%s'", fbicon::kWandSparkles, a.name.c_str());
                            ImGui::EndDragDropSource();
                        }
                        ImDrawList* dl = ImGui::GetWindowDrawList();
                        dl->AddRectFilledMultiColor(p0, p1,
                            hov ? IM_COL32(42, 49, 62, 255) : IM_COL32(31, 35, 44, 255),
                            hov ? IM_COL32(42, 49, 62, 255) : IM_COL32(31, 35, 44, 255),
                            IM_COL32(20, 23, 29, 255), IM_COL32(20, 23, 29, 255));
                        dl->AddRect(p0, p1, hov ? kU32Accent : kU32Border, 6.0f, 0, hov ? 1.5f : 1.0f);

                        // Centered circular swatch orb + crisp category icon (no rig-jargon pills)
                        const float orbR = std::clamp(cardW * 0.24f, 19.0f, 26.0f);
                        const ImVec2 orbC(p0.x + cardW * 0.5f, p0.y + cardH * 0.38f);
                        const ImU32 swCol = IM_COL32(int(std::clamp(a.swatch.r, 0.0f, 1.0f) * 255),
                                                     int(std::clamp(a.swatch.g, 0.0f, 1.0f) * 255),
                                                     int(std::clamp(a.swatch.b, 0.0f, 1.0f) * 255), 255);
                        dl->AddCircleFilled(orbC, orbR + 2.5f, IM_COL32(16, 19, 24, 235), 28);
                        dl->AddCircleFilled(orbC, orbR, swCol, 28);
                        dl->AddCircle(orbC, orbR, hov ? kU32Accent : IM_COL32(230, 236, 246, 160), 28, 1.4f);
                        const float lum = 0.2126f * a.swatch.r + 0.7152f * a.swatch.g + 0.0722f * a.swatch.b;
                        const ImU32 icoCol = (lum > 0.52f) ? IM_COL32(18, 22, 28, 240) : IM_COL32(244, 247, 252, 245);
                        const char* ico = iconForKind(a.kind);
                        const ImVec2 its = ImGui::CalcTextSize(ico);
                        dl->AddText(ImVec2(orbC.x - its.x * 0.5f, orbC.y - its.y * 0.5f), icoCol, ico);

                        // Bottom title (width-aware ellipsis) + clean capitalized kind label
                        const float txY = p1.y - 30.0f;
                        const float maxTw = cardW - 12.0f;
                        std::string dispName = a.name;
                        if (ImGui::CalcTextSize(dispName.c_str()).x > maxTw) {
                            while (dispName.size() > 3 && ImGui::CalcTextSize((dispName + "...").c_str()).x > maxTw)
                                dispName.pop_back();
                            dispName += "...";
                        }
                        std::string dispKind = a.kind;
                        if (!dispKind.empty()) dispKind[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(dispKind[0])));
                        dl->PushClipRect(ImVec2(p0.x + 4.0f, txY), ImVec2(p1.x - 4.0f, p1.y - 3.0f), true);
                        const ImVec2 nts = ImGui::CalcTextSize(dispName.c_str());
                        dl->AddText(ImVec2(p0.x + (cardW - nts.x) * 0.5f, txY), hov ? kU32Accent : kU32TextPrimary, dispName.c_str());
                        {
                            ScopedFont sf(ctx.fontSmall);
                            const ImVec2 kts = ImGui::CalcTextSize(dispKind.c_str());
                            dl->AddText(ImVec2(p0.x + (cardW - kts.x) * 0.5f, txY + 14.0f), kU32TextMuted, dispKind.c_str());
                        }
                        dl->PopClipRect();

                        // Hover delete badge in top-right corner
                        const ImVec2 delMin(p1.x - 20.0f, p0.y + 4.0f);
                        const ImVec2 delMax(p1.x - 4.0f, p0.y + 20.0f);
                        const ImVec2 mp = ImGui::GetIO().MousePos;
                        const bool delHov = (mp.x >= delMin.x && mp.x <= delMax.x && mp.y >= delMin.y && mp.y <= delMax.y);
                        if (hov || delHov) {
                            dl->AddRectFilled(delMin, delMax, delHov ? IM_COL32(190, 58, 66, 235) : IM_COL32(28, 32, 40, 210), 4.0f);
                            const ImVec2 dts = ImGui::CalcTextSize(fbicon::kTrash2);
                            dl->AddText(ImVec2(delMin.x + (16.0f - dts.x) * 0.5f, delMin.y + (16.0f - dts.y) * 0.5f),
                                        delHov ? IM_COL32(255, 255, 255, 255) : kU32TextMuted, fbicon::kTrash2);
                        }
                        if (hov && !delHov) {
                            ImGui::SetTooltip("%s (%s)\nClick or drag onto 3D viewport to apply",
                                              a.name.c_str(), dispKind.c_str());
                        } else if (delHov) {
                            ImGui::SetTooltip("Delete saved part '%s'", a.name.c_str());
                        }
                        if (clicked) {
                            if (delHov) {
                                toDeleteId = a.id;
                            } else {
                                bool fitOk = act.fitCustomPartAsset ? act.fitCustomPartAsset(a)
                                                                    : fb::applyAndFitCustomPart(a, ctx, act, &ui.lockedFields);
                                if (fitOk) {
                                    gHistory.pushIfChanged(ctx);
                                    setStudioToast(ui, (std::string("Applied ") + a.name).c_str());
                                }
                            }
                        }
                        ImGui::PopID();
                    }
                    if (!toDeleteId.empty()) {
                        ctx.partLibrary->removeAsset(toDeleteId);
                        setStudioToast(ui, "Deleted custom part");
                    }
                    if (shown == 0) {
                        ImGui::TextColored(kColTextMuted, "No saved parts in this filter yet.\nUse Save Part or build from scratch.");
                    }
                }
            } else if (ui.leftTab == 0) {
                studioSectionHeader("Create Human", ctx.fontBold);
                {   // three compact actions (were full-width text buttons)
                    const float w3 = std::floor((avail - 8.0f) / 3.0f);
                    if (ui20::iconLabelButton(fbicon::kFilePlus, "New##New From Scratch", "Ctrl+N", "New parametric human from neutral base",
                                              ctx.expr && ctx.expr->sculpt.useParametricBase, ImVec2(w3, 0.0f))) {
                        ui.compareOriginal = false;
                        if (act.startFromScratch) act.startFromScratch(0);
                        ui.rightTab = 1;
                        ui.morphTreeNode = 8;
                        gHistory.resetBaseline(ctx);
                        setStudioToast(ui, "Parametric neutral human created");
                    }
                    ImGui::SameLine(0.0f, 4.0f);
                    if (ui20::iconLabelButton(fbicon::kImage, "Photo##From Photo...", nullptr, "Build a head from a portrait photo", ui.showPhotoModal, ImVec2(w3, 0.0f)))
                        ui.showPhotoModal = true;
                    ImGui::SameLine(0.0f, 4.0f);
                    if (ui20::iconLabelButton(fbicon::kSparkle, "Random##Randomize", nullptr, "Random plausible human", false, ImVec2(w3, 0.0f))) {
                        ui.compareOriginal = false;
                        if (act.randomizeHuman) act.randomizeHuman();
                        ui.rightTab = 1;
                        ui.morphTreeNode = 8;
                        gHistory.pushIfChanged(ctx);
                        setStudioToast(ui, "Random human generated");
                    }
                }

                // Headshot Photo Studio Card + Direct 3D Viewport Sculpt Controls
                ImGui::Spacing();
                studioSectionHeader("Headshot & Direct 3D Sculpt", ctx.fontBold);
                if (ui.refinePhotoTex != 0 && ui.refineImgW > 0 && ui.refineImgH > 0) {
                    float thumbH = 74.0f;
                    float thumbW = std::min(avail * 0.44f, thumbH * (float(ui.refineImgW) / float(ui.refineImgH)));
                    ImGui::Image((ImTextureID)(intptr_t)ui.refinePhotoTex, ImVec2(thumbW, thumbH), ImVec2(0, 1), ImVec2(1, 0));
                    ImGui::SameLine(0.0f, 8.0f);
                    ImGui::BeginGroup();
                    ImGui::TextColored(kColTextPrimary, "Photo Ready");
                    ImGui::TextColored(kColTextMuted, "%dx%d", ui.refineImgW, ui.refineImgH);
                    if (studioTabBtn("Refine Face...", ui.showRefineFace, ImVec2(avail - thumbW - 8.0f, 24.0f), ctx.fontSemibold)) {
                        ui.showRefineFace = !ui.showRefineFace;
                    }
                    ImGui::EndGroup();
                } else {
                    if (ui20::iconLabelButton(fbicon::kScanFace, "Photo views##Open Photo Workspace", nullptr,
                                              "Front / left / right / back photos: alignment points beside a reference head, segmentation, build",
                                              photo20::isOpen(), ImVec2(avail, 0.0f))) {
                        photo20::toggle();
                    }
                }
                if (ui20::iconLabelButton(fbicon::kBrush, "Sculpt mesh##Activate Direct 3D Sculpt", "B",
                                          "Select and sculpt the real head mesh in the viewport", ui.meshEdit, ImVec2(avail, 0.0f))) {
                    ui.meshEdit = !ui.meshEdit;
                    ui.rightTab = 1;
                }

                if (ctx.expr) {
                    ImGui::Spacing();
                    studioSectionHeader("Core Anatomy", ctx.fontBold);
                    auto& sc = ctx.expr->sculpt;
                    auto ensureParametric = [&]() {
                        if (!sc.useParametricBase && act.startFromScratch) {
                            act.startFromScratch(-1); // switch onto neutral parametric base preserving current sliders
                        }
                        sc.useParametricBase = true;
                        ctx.dirtyGeometry = true;
                    };
                    if (studioSlider("Gender", &sc.genderBlend, -1.0f, 1.0f, 0.0f, "%.2f", nullptr, ctx.fontMono)) {
                        ensureParametric();
                    }
                    if (ImGui::IsItemDeactivatedAfterEdit()) gHistory.pushIfChanged(ctx);
                    if (studioSlider("Age", &sc.ageFactor, -0.5f, 1.0f, 0.0f, "%.2f", nullptr, ctx.fontMono)) {
                        ensureParametric();
                    }
                    if (ImGui::IsItemDeactivatedAfterEdit()) gHistory.pushIfChanged(ctx);
                    if (studioSlider("Facial Weight", &sc.weightFactor, -1.0f, 1.0f, 0.0f, "%.2f", nullptr, ctx.fontMono)) {
                        ensureParametric();
                    }
                    if (ImGui::IsItemDeactivatedAfterEdit()) gHistory.pushIfChanged(ctx);
                }

                ImGui::Spacing();
                studioSectionHeader("Parametric Archetypes", ctx.fontBold);
                struct ArchInfo { const char* name; const char* tag; };
                static constexpr ArchInfo kArches[8] = {
                    {"Neutral Base",  "50/50"},
                    {"Feminine",      "F"},
                    {"Masculine",     "M"},
                    {"East Asian",    "EA"},
                    {"South Asian",   "SA"},
                    {"African",       "AF"},
                    {"Nordic",        "ND"},
                    {"Mediterranean", "MD"},
                };
                for (int ai = 0; ai < 8; ++ai) {
                    if (*ui.contentSearch && !containsCI(kArches[ai].name, ui.contentSearch)) continue;
                    nextSlot();
                    ImGui::PushID(500 + ai);
                    ImGui::PushStyleColor(ImGuiCol_Button, kU32Surface);
                    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, kU32SurfaceHov);
                    ImGui::PushStyleColor(ImGuiCol_ButtonActive, kU32SurfaceSel);
                    ImVec2 p0 = ImGui::GetCursorScreenPos();
                    bool hit = ImGui::Button("##archBtn", ImVec2(cardW, 44.0f));
                    ImDrawList* dl = ImGui::GetWindowDrawList();
                    dl->AddRect(p0, ImVec2(p0.x + cardW, p0.y + 44.0f), kU32Border, 4.0f);
                    {
                        ScopedFont sf(ctx.fontSemibold);
                        dl->AddText(ImVec2(p0.x + 8.0f, p0.y + 6.0f), IM_COL32(229, 231, 235, 255), kArches[ai].name);
                    }
                    dl->AddText(ImVec2(p0.x + 8.0f, p0.y + 24.0f), IM_COL32(56, 189, 248, 220), kArches[ai].tag);
                    ImGui::PopStyleColor(3);
                    ImGui::PopID();
                    if (hit) {
                        ui.compareOriginal = false;
                        if (act.startFromScratch) act.startFromScratch(ai);
                        ui.rightTab = 1;
                        ui.morphTreeNode = 8;
                        gHistory.resetBaseline(ctx);
                        setStudioToast(ui, (std::string("Created ") + kArches[ai].name).c_str());
                    }
                }

                if (ctx.studio && ImGui::CollapsingHeader("Reference Scans & OBJ")) {
                    colIdx = 0;
                    const auto& reg = ctx.studio->registry();
                    const char* curId = ctx.studio->subject() ? ctx.studio->subject()->id.c_str() : "";
                    for (size_t i = 0; i < reg.size(); ++i) {
                        bool visible = true;
                        const char* disp = baseDisplayName(reg[i].id, visible);
                        if (!visible) continue;
                        if (*ui.contentSearch && !containsCI(disp, ui.contentSearch)) continue;
                        nextSlot();
                        GLuint tex = gThumbCache.loadRel(ui.thumbsDir, std::string("subjects/") + reg[i].id + ".png");
                        if (studioAssetCard(100 + int(i), tex, disp, nullptr, reg[i].id == curId, cardW)) {
                            ui.compareOriginal = false;
                            if (act.switchSubject) act.switchSubject(int(i));
                            ui.activeSubjectIdx = int(i);
                            gHistory.resetBaseline(ctx);
                            setStudioToast(ui, disp);
                        }
                    }
                    ImGui::Spacing();
                    if (ImGui::Button("+ Import Head Mesh (.obj)...", ImVec2(avail, 26.0f))) {
                        ui.showImportHeadModal = true;
                    }
                }
            } else if (ui.leftTab == 1) {
                {   // hairstyle previews are rendered on this character (each style regenerates the groom once)
                    const float bw = ImGui::GetContentRegionAvail().x;
                    if (ctx.previewHairBatch) {
                        ImGui::TextColored(kColAccent, "%s  Rendering %s  (%d left)", fbicon::kLoader, ctx.previewHairStyle.c_str(), ctx.previewPending);
                        if (ui20::iconLabelButton(fbicon::kX, "Cancel previews", nullptr, "Stop; your hairstyle is restored", false, ImVec2(bw, 0.0f)) && ctx.cancelPreviews)
                            ctx.cancelPreviews();
                    } else if (ui20::iconLabelButton(fbicon::kRefreshCw, "Render style previews", nullptr,
                                                     "Render every hairstyle on this character (front, side, rear); cached on disk", false, ImVec2(bw, 0.0f)) &&
                               ctx.renderHairPreviews) {
                        std::vector<std::string> ids;
                        for (const auto& h : kHairCatalog) ids.push_back(h.id);
                        ctx.renderHairPreviews(ids);
                    }
                    if (!ctx.previewHairBatch) {   // cards without a picture of this character show a plain tile
                        bool any = false, st = false;
                        for (const auto& h : kHairCatalog)
                            if ((ui.hairCategory == 0 || h.category == ui.hairCategory) && !previewTexOf(ctx, std::string("hair/") + h.id + "/primary", false, &st)) { any = true; break; }
                        if (any) {
                            ImGui::PushStyleColor(ImGuiCol_Text, kColTextDisabled);
                            ImGui::TextWrapped("Render to see the styles on this character");
                            ImGui::PopStyleColor();
                        }
                    }
                }
                for (size_t i = 0; i < kHairCatalog.size(); ++i) {
                    const auto& h = kHairCatalog[i];
                    if (ui.hairCategory != 0 && h.category != ui.hairCategory) continue;
                    if (*ui.contentSearch && !containsCI(h.label, ui.contentSearch)) continue;
                    nextSlot();
                    gDragCardPayload = std::string("builtin:hair:") + h.id;
                    gDragCardHint = std::string("Apply to Character (") + h.label + ")";
                    // no stock thumbnail: those were rendered on a scanned subject, not on this character
                    bool sel = ctx.studio && (ctx.studio->spec.name == h.id);
                    const std::string hs = std::string("hair/") + h.id + "/";
                    gCardPainter = [hid = h.id](ImDrawList* d, ImVec2 o, float s) { paintIconCard(d, o, s, hid); };
                    if (previewCard(ctx, 200 + int(i), hs + "primary", 0, h.label, "Rendered on this character (front / side / rear below)", sel, cardW,
                                    false, {hs + "front", hs + "side", hs + "rear"}, nullptr, ctx.previewHairBatch)) {
                        ui.compareOriginal = false;
                        if (ctx.studio && ctx.studio->applyPreset(h.id)) {
                            ctx.studio->requestRegenerate();
                            gHistory.pushIfChanged(ctx);
                        } else if (act.applyHairSpec) {
                            fbh::StyleSpec sp;
                            sp.name = h.id;
                            act.applyHairSpec(sp);
                            gHistory.pushIfChanged(ctx);
                        }
                    }
                }
            } else if (ui.leftTab == 2) {
                for (size_t i = 0; i < kHDEyePresets.size(); ++i) {
                    const auto& ep = kHDEyePresets[i];
                    if (*ui.contentSearch && !containsCI(ep.label, ui.contentSearch)) continue;
                    nextSlot();
                    gDragCardPayload = std::string("builtin:eye:") + std::to_string(i);
                    gDragCardHint = std::string("Apply to Character (") + ep.label + ")";
                    GLuint tex = gThumbCache.loadRel(ui.thumbsDir, ep.thumb);
                    if (studioAssetCard(300 + int(i), tex, ep.label, "Click or drag onto 3D viewport to fit", ui.activeEyePreset == int(i), cardW, ep.tint * 0.45f)) {
                        ui.activeEyePreset = int(i);
                        if (ctx.eye) {
                            ctx.eye->irisTint = ep.tint;
                            ctx.eye->irisBrightness = ep.bright;
                            ctx.eye->limbusDarkness = ep.limbus;
                            ctx.eye->scleraWarmth = ep.warm;
                            ctx.eye->pupilScale = ep.pupilScale;
                            ctx.eye->corneaWetness = ep.wetness;
                            gHistory.pushIfChanged(ctx);
                        }
                    }
                }
            } else if (ui.leftTab == 3) {
                for (size_t i = 0; i < kSkinPresets.size(); ++i) {
                    const auto& sp = kSkinPresets[i];
                    if (*ui.contentSearch && !containsCI(sp.label, ui.contentSearch)) continue;
                    nextSlot();
                    gDragCardPayload = std::string("builtin:skin:") + std::to_string(i);
                    gDragCardHint = std::string("Apply to Character (") + sp.label + ")";
                    GLuint tex = gThumbCache.loadRel(ui.thumbsDir, sp.thumb);
                    bool sel = ctx.skin && (ctx.skin->skinAtlasPreset == sp.atlasPreset) &&
                               std::abs(ctx.skin->melaninShift - sp.melanin) < 0.03f &&
                               std::abs(ctx.skin->undertoneShift - sp.undertone) < 0.03f;
                    if (studioAssetCard(400 + int(i), tex, sp.label, "Click or drag onto 3D viewport to fit", sel, cardW, {0.55f, 0.40f, 0.34f})) {
                        if (ctx.skinBuilder) ctx.skinBuilder->useProceduralBase = false;
                        if (act.applySkinAtlasPreset) act.applySkinAtlasPreset(sp.atlasPreset);
                        if (ctx.skin) {
                            ctx.skin->melaninShift = sp.melanin;
                            ctx.skin->hemoglobinWarmth = sp.warmth;
                            ctx.skin->undertoneShift = sp.undertone;
                            ctx.skin->oiliness = sp.oiliness;
                        }
                        gHistory.pushIfChanged(ctx);
                    }
                }
            } else if (ui.leftTab == 4) {
                for (size_t i = 0; i < kBrowNames.size(); ++i) {
                    if (*ui.contentSearch && !containsCI(kBrowNames[i], ui.contentSearch)) continue;
                    nextSlot();
                    gDragCardPayload = std::string("builtin:brow:") + std::to_string(i);
                    gDragCardHint = std::string("Apply to Character (") + kBrowNames[i] + ")";
                    gCardPainter = [i](ImDrawList* d, ImVec2 o, float s) { paintIconCard(d, o, s, ("brow_" + std::to_string(i)).c_str()); };
                    bool sel = ctx.brow && (ctx.brow->preset == int(i));
                    if (studioAssetCard(500 + int(i), 0, kBrowNames[i], "Click or drag onto 3D viewport to fit", sel, cardW)) {
                        if (ctx.brow) {
                            ctx.brow->enabled = true;
                            ctx.brow->preset = int(i);
                            ctx.dirtyBrows = true;
                            gHistory.pushIfChanged(ctx);
                        }
                    }
                }
            } else {
                for (size_t i = 0; i < kLightNames.size(); ++i) {
                    if (*ui.contentSearch && !containsCI(kLightNames[i], ui.contentSearch)) continue;
                    nextSlot();
                    char rpath[64];
                    std::snprintf(rpath, sizeof(rpath), "lighting/L%zu.png", i);
                    GLuint tex = gThumbCache.loadRel(ui.thumbsDir, rpath);
                    bool sel = ctx.lightPresetIdx && (*ctx.lightPresetIdx == int(i));
                    if (studioAssetCard(600 + int(i), tex, kLightNames[i], nullptr, sel, cardW)) {
                        if (act.applyLightingPreset) act.applyLightingPreset(int(i));
                        gHistory.pushIfChanged(ctx);
                    }
                }
            }
        }
        ImGui::EndChild();
        ImGui::PopStyleColor();

        if (ui.leftTab == 1 && ctx.studio != nullptr) {
            ImGui::Spacing();
            ImGui::PushStyleColor(ImGuiCol_ChildBg, kColSurface);
            if (ImGui::BeginChild("##HairQuickColor", ImVec2(innerW, footerH - 6.0f), true)) {
                auto& sp = ctx.studio->spec;   // pigment picker (was a row of swatch boxes)
                ui20::melaninPicker("Hair colour", &sp.eumelanin, &sp.pheomelanin, 12.0f, 3.0f, &sp.gray);
                ImGui::Spacing();
                if (ui20::iconLabelButton(fbicon::kSlidersHorizontal, "Hair designer##Customize Hair Designer...", nullptr,
                                          "Full groom controls: length, layering, curl, density, colour", ui.rightTab == 4, ImVec2(-1.0f, 0.0f))) {
                    ui.rightTab = 4;
                    ui.showRightDock = true;
                }
            }
            ImGui::EndChild();
            ImGui::PopStyleColor();
        } else if (ui.leftTab == 3) {
            ImGui::Spacing();
            if (ui20::iconLabelButton(fbicon::kImport, "Import skin texture##+ Import Skin Texture...", nullptr, nullptr, false, ImVec2(innerW, 0.0f))) {
                ui.showImportSkinModal = true;
            }
        }
    }
    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
}

// ---------------------------------------------------------------------------
// Zone 4: Right Modify Inspector (Sculpt, Skin, Eyes, Generalized Hair Designer, Pose)
// ---------------------------------------------------------------------------
#include "body_creator_ui.inl"
#include "tools_ui.inl"
#include "pictograms.inl"
#include "skin_ui.inl"
#include "hair_ui.inl"
#include "photo_workspace_ui.inl"
#include "mesh_editor_ui.inl"
#include "groom_ui.inl"
#include "feature_editor_ui.inl"
#include "navigation_ui.inl"
#include "garment_ui.inl"
#include "pattern_ui.inl"
#include "studio_ui.inl"
#include "animation_ui.inl"
#include "assistant_ui.inl"

static void drawRightInspector(CharacterCreatorContext& ctx, CharacterCreatorActions& act,
                               CharacterCreatorUIState& ui, const ViewportMetrics& vm) {
    if (!ui.showRightDock) return;
    const float W = float(std::max(320, ctx.fbWidth));
    ImGui::SetNextWindowPos(ImVec2(W - vm.aiW - vm.rightW, vm.topH), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(vm.rightW, vm.panelH), ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f, 8.0f));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, kColPanelBg);

    if (ImGui::Begin("##FBModifyDock", nullptr,
                     ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                     ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollbar)) {
        const float innerW = vm.rightW - 20.0f;
        // one row of icon tabs (property-editor style); the active tab is named in the panel title
        struct RTab { int id; const char* icon; const char* lbl; const char* desc; };
        static const RTab kRTabs[10] = {
            {1, fbicon::kScanFace, "Sculpt", "Head and face shape: morphs, regions and direct mesh sculpt"},
            {2, fbicon::kDroplets, "Skin", "Skin material, tone and detail"},
            {3, fbicon::kEye, "Eyes", "Iris, sclera, gaze and eyelids"},
            {4, fbicon::kWind, "Hair", "Groom, colour and dynamics"},
            {5, fbicon::kSmile, "Facial", "Expressions, FACS action units and visemes"},
            {6, fbicon::kPersonStanding, "Body", "Body shape and measurements"},
            {7, fbicon::kBone, "Pose", "Poses, motions, IK and joints"},
            {9, fbicon::kShirt, "Wardrobe", "Garment Studio and accessories"},
            {8, fbicon::kListTree, "Scene", "Scene hierarchy and lights"},
            {10, fbicon::kAperture, "Render", "Render quality and stills"}};
        int activeIdx = 0;
        for (int i = 0; i < 10; ++i)
            if (ui.rightTab == kRTabs[i].id) activeIdx = i;
        {
            const ImVec2 hp = ImGui::GetCursorScreenPos();
            ImDrawList* dl = ImGui::GetWindowDrawList();
            dl->AddRectFilled(ImVec2(hp.x - 4.0f, hp.y - 2.0f), ImVec2(hp.x + innerW + 4.0f, hp.y + 22.0f), IM_COL32(36, 40, 49, 255), 4.0f);
            dl->AddLine(ImVec2(hp.x - 4.0f, hp.y + 22.0f), ImVec2(hp.x + innerW + 4.0f, hp.y + 22.0f), kU32Border, 1.0f);
            ScopedFont bf(ctx.fontBold);
            ImGui::AlignTextToFramePadding();
            ImGui::TextColored(kColTextMuted, "MODIFY");
            ImGui::SameLine(0.0f, 6.0f);
            ImGui::TextColored(kColTextPrimary, "%s", kRTabs[activeIdx].lbl);
        }
        {
            const float tw = std::floor((innerW - 9.0f) / 10.0f);
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(1.0f, 0.0f));
            for (int i = 0; i < 10; ++i) {
                if (i) ImGui::SameLine();
                const bool actv = (i == activeIdx);
                char lbl[64];
                std::snprintf(lbl, sizeof(lbl), "%s##%s", kRTabs[i].icon, kRTabs[i].lbl);
                ImGui::PushStyleColor(ImGuiCol_Button, actv ? kColAccentSoft : kColSurface);
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, actv ? kColAccentSoft : kColSurfaceHi);
                ImGui::PushStyleColor(ImGuiCol_Border, actv ? kColAccent : kColBorderCol);
                ImGui::PushStyleColor(ImGuiCol_Text, actv ? kColAccentHover : kColTextMuted);
                if (ImGui::Button(lbl, ImVec2(tw, ui20::kTool))) ui.rightTab = kRTabs[i].id;
                uiProbeSetSelected(actv);
                ImGui::PopStyleColor(4);
                ui20::tip(kRTabs[i].lbl, nullptr, kRTabs[i].desc);
            }
            ImGui::PopStyleVar();
        }
        float rTabH = ImGui::GetFrameHeight();
        ImGui::Spacing();

        char* activeFilter = (ui.rightTab == 5) ? ui.facFilter : ui.sculptFilter;
        size_t filterSz = (ui.rightTab == 5) ? sizeof(ui.facFilter) : sizeof(ui.sculptFilter);
        const bool regionCombo = (ui.rightTab == 0 || ui.rightTab == 1) && ui.featureLegacyList;   // features replace the region filter
        const float comboW = regionCombo ? std::floor(innerW * 0.36f) : 0.0f;
        ImGui::SetNextItemWidth(innerW - ImGui::GetFrameHeight() - 4.0f - (regionCombo ? comboW + 4.0f : 0.0f));
        {
            char hint[80];
            std::snprintf(hint, sizeof(hint), "%s  %s", fbicon::kSearch, ui.rightTab == 5 ? "Search expressions, FACS" : "Search parameters");
            ImGui::InputTextWithHint("##iSearch", hint, activeFilter, filterSz);
        }
        uiProbeNote("Inspector search");
        if (regionCombo) {
            // region filter (was a 3x3 wall of chips): All / Presets / Identity / Head / Eyes / Nose / Ears / Jaw / Lips
            struct MNode { int id; const char* lbl; };
            static constexpr MNode kNodes[9] = {
                {0, "All"}, {9, "Presets"}, {8, "Identity"}, {1, "Head"},
                {3, "Eyes"}, {6, "Nose"}, {4, "Ears"}, {5, "Jaw"}, {7, "Lips"}
            };
            int cur = 0;
            for (int n = 0; n < 9; ++n) if (ui.morphTreeNode == kNodes[n].id) cur = n;
            ImGui::SameLine(0.0f, 4.0f);
            ImGui::SetNextItemWidth(comboW);
            if (ImGui::BeginCombo("##Region", kNodes[cur].lbl, ImGuiComboFlags_HeightLargest)) {
                for (int n = 0; n < 9; ++n)
                    if (ImGui::Selectable(kNodes[n].lbl, n == cur)) ui.morphTreeNode = kNodes[n].id;
                ImGui::EndCombo();
            }
            ui20::tip("Region", nullptr, "Show the morphs of one facial region");
        }
        ImGui::SameLine(0.0f, 4.0f);
        if (ui20::iconButton(fbicon::kX, "Clear inspector search", nullptr, nullptr, false, rTabH)) activeFilter[0] = '\0';
        ImGui::Spacing();

        const float footerH = 34.0f;
        const float scrollH = std::max(100.0f, vm.panelH - (ImGui::GetCursorPosY() + footerH + 8.0f));
        const char* flt = activeFilter;
        const bool searching = (*flt != '\0');
        bool anyCommit = false;

        auto trackSlider = [&](const char* lbl, float* v, float mn, float mx, float defVal, const char* fmt, bool& dirtyFlag) {
            if (studioSlider(lbl, v, mn, mx, defVal, fmt, flt, ctx.fontMono)) {
                dirtyFlag = true;
            }
            if (ImGui::IsItemDeactivatedAfterEdit()) anyCommit = true;
        };

        ImGui::PushStyleColor(ImGuiCol_ChildBg, kColBaseBg);
        gInspSearching = searching;
        gPendingHeader.clear();
        if (ImGui::BeginChild("##FBInspScroll", ImVec2(innerW, scrollH), true)) {
            if (ui.rightTab == 0 || ui.rightTab == 1 || searching) {
                if (!searching) drawFeatureEditor(ctx, act, ui, anyCommit);   // manual editing of every feature
                drawMeshEditPanel(ctx, act, ui, flt);   // real mesh selection + sculpt
                auto showNode = [&](int node) {   // the flat list: search results, or the legacy view on request
                    return searching || (ui.featureLegacyList && (ui.morphTreeNode == 0 || ui.morphTreeNode == node));
                };
                if (ctx.expr && ctx.nose) {
                    auto& sc = ctx.expr->sculpt;
                    if (showNode(9)) {   // presets now live in the Feature Editor; this block serves search / legacy
                        // Phase 20 morph browser: preview cards rendered on this character (PreviewService), anatomical
                        // categories, one focused inspector for the selected preset (strength, before/after, its region's
                        // detailed parameters below). Weights live in the character state (setFeatureMorphWeight), shared with
                        // the typed command face.morph_preset.
                        studioSectionHeader("Shape Presets", ctx.fontBold);
                        static const char* kCats[7] = {"Nose", "Eyes", "Cheek", "Jaw", "Mouth", "Ear", "Head"};
                        static int morphCat = 0;
                        static int morphSel = -1;
                        if (!searching) {
                            ui20::Seg segs[7];
                            static const char* kCatNames[7] = {"Nose shapes", "Eye shapes", "Cheek shapes", "Jaw shapes", "Mouth shapes", "Ear shapes", "Head shapes"};
                            for (int c = 0; c < 7; ++c) segs[c] = {nullptr, kCats[c], kCatNames[c], nullptr};
                            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(5.0f, 0.0f));
                            const float sw = std::floor((ImGui::GetContentRegionAvail().x - 6.0f) / 7.0f);
                            ui20::segmented("##MorphCats", &morphCat, segs, 7, ui20::kDense, sw);
                            ImGui::PopStyleVar();
                        }
                        const float av = ImGui::GetContentRegionAvail().x;
                        const float cw = std::floor((av - 5.0f) / 2.0f);
                        int col = 0;
                        for (int fi = 0; fi < int(kFeatureMorphPresets.size()); ++fi) {
                            const auto& fp = kFeatureMorphPresets[size_t(fi)];
                            if (searching ? !containsCI(fp.name, flt) : (std::string(fp.category) != kCats[morphCat])) continue;
                            if (col++ % 2) ImGui::SameLine(0.0f, 5.0f);
                            const float w = featureMorphWeight(fi, *ctx.expr);
                            char badge[16] = {};
                            if (w > 0.001f) std::snprintf(badge, sizeof(badge), "%s %.0f%%", fbicon::kCheck, w * 100.0f);
                            if (previewCard(ctx, 600 + fi, std::string("morph/") + fp.name, 0, fp.name, "Preview: this character with the preset at 100%",
                                            morphSel == fi, cw, true, {std::string("morph_base/") + fp.name}, badge)) {
                                morphSel = fi;
                                setFeatureMorphWeight(fi, w > 0.001f ? 0.0f : 1.0f, *ctx.expr, *ctx.nose);   // click toggles
                                ctx.dirtyGeometry = true;
                                anyCommit = true;
                            }
                        }
                        if (morphSel >= 0 && !searching && std::string(kFeatureMorphPresets[size_t(morphSel)].category) == kCats[morphCat]) {
                            const auto& fp = kFeatureMorphPresets[size_t(morphSel)];
                            ImGui::Spacing();
                            ImGui::TextColored(kColTextMuted, "%s  %s", fbicon::kSlidersHorizontal, fp.name);
                            float w = featureMorphWeight(morphSel, *ctx.expr);
                            if (studioSlider("Strength", &w, 0.0f, 1.5f, 0.0f, "%.2f", nullptr, ctx.fontMono)) {
                                setFeatureMorphWeight(morphSel, w, *ctx.expr, *ctx.nose);
                                ctx.dirtyGeometry = true;
                            }
                            if (ImGui::IsItemDeactivatedAfterEdit()) anyCommit = true;
                            bool st0 = false, st1 = false;
                            const GLuint tb = previewTexOf(ctx, std::string("morph_base/") + fp.name, true, &st0);
                            const GLuint ta = previewTexOf(ctx, std::string("morph/") + fp.name, true, &st1);
                            if (tb && ta) {
                                const float iw = std::floor((ImGui::GetContentRegionAvail().x - 4.0f) / 2.0f);
                                ImGui::Image((ImTextureID)(intptr_t)tb, ImVec2(iw, iw));
                                ImGui::SameLine(0.0f, 4.0f);
                                ImGui::Image((ImTextureID)(intptr_t)ta, ImVec2(iw, iw));
                                ImGui::TextColored(kColTextDisabled, "Before  /  with %s", fp.name);
                            }
                            ui.morphTreeNode = (morphCat == 0) ? 6 : morphCat == 1 ? 3 : morphCat == 3 ? 5 : morphCat == 4 ? 7 : morphCat == 5 ? 4 : 1;
                        }
                        if (!searching) {
                            if (ui20::iconLabelButton(fbicon::kRotateCcw, "Clear presets", nullptr, "Remove every shape preset (undoable)", false, ImVec2(-1.0f, 0.0f))) {
                                for (int fi = 0; fi < int(kFeatureMorphPresets.size()); ++fi) setFeatureMorphWeight(fi, 0.0f, *ctx.expr, *ctx.nose);
                                ctx.dirtyGeometry = true;
                                anyCommit = true;
                            }
                        }
                    }
                    if (showNode(8)) {
                        studioSectionHeader("Parametric Human Identity", ctx.fontBold);
                        if (!sc.useParametricBase && !searching) {
                            if (studioTabBtn("Switch to Parametric Base", false, ImVec2(-1.0f, 24.0f), ctx.fontSemibold)) {
                                if (act.startFromScratch) act.startFromScratch(-1);
                                sc.useParametricBase = true;
                                ctx.dirtyGeometry = true;
                                anyCommit = true;
                            }
                        }
                        auto trackParamSlider = [&](const char* lbl, float* v, float mn, float mx, float defVal, const char* fmt) {
                            if (studioSlider(lbl, v, mn, mx, defVal, fmt, flt, ctx.fontMono)) {
                                if (!sc.useParametricBase && act.startFromScratch) act.startFromScratch(-1);
                                sc.useParametricBase = true;
                                ctx.dirtyGeometry = true;
                            }
                            if (ImGui::IsItemDeactivatedAfterEdit()) anyCommit = true;
                        };
                        trackParamSlider("Gender (-Male / +Female)", &sc.genderBlend, -1.0f, 1.0f, 0.0f, "%.2f");
                        trackParamSlider("Age", &sc.ageFactor, -0.5f, 1.0f, 0.0f, "%.2f");
                        trackParamSlider("Weight (-Lean / +Full)", &sc.weightFactor, -1.0f, 1.0f, 0.0f, "%.2f");
                        static constexpr const char* kPcNames[12] = {
                            "Face Width / Oval (PC1)",
                            "Cranium Volume / Height (PC2)",
                            "Facial Taper / Chin (PC3)",
                            "Cheekbone Breadth (PC4)",
                            "Midface Depth / Nose (PC5)",
                            "Jaw Width / Angle (PC6)",
                            "Brow Ridge / Orbital (PC7)",
                            "Zygomatic Height (PC8)",
                            "Upper Face Proportion (PC9)",
                            "Nasal Bridge Balance (PC10)",
                            "Temple Contour (PC11)",
                            "Chin Projection / Mass (PC12)"
                        };
                        for (int k = 0; k < 12; ++k) {
                            trackParamSlider(kPcNames[k], &sc.shapePC[k], -2.8f, 2.8f, 0.0f, "%.2f");
                        }
                        if (!searching && act.syncCollider) {
                            ImGui::Spacing();
                            if (ImGui::Button("Sync Hair Collider", ImVec2(-1.0f, 24.0f))) {
                                act.syncCollider();
                                setStudioToast(ui, "Hair collider synced to sculpted head");
                            }
                        }
                        if (!searching) {
                            ImGui::Spacing();
                            studioSectionHeader("Character Studio Controls", ctx.fontBold);
                            bool corrOn = ctx.expr->useSafetyEnvelope;
                            if (searchShows("Corrective Expressions", flt) && ImGui::Checkbox("Corrective Expressions", &corrOn)) {
                                ctx.expr->useSafetyEnvelope = corrOn;
                                ctx.expr->n17RigidLashBlink = corrOn;
                                ctx.dirtyGeometry = true;
                                anyCommit = true;
                            }
                            static constexpr const char* kBlinkModes[4] = {"None", "Natural (4s)", "Frequent (2.5s)", "Slow (6s)"};
                            int bm = ctx.autoBlinkMode ? *ctx.autoBlinkMode : ui.autoBlinkMode;
                            ImGui::SetNextItemWidth(-1.0f);
                            if (ImGui::Combo("Auto-Blink##cb", &bm, kBlinkModes, 4)) {
                                ui.autoBlinkMode = bm;
                                if (ctx.autoBlinkMode) *ctx.autoBlinkMode = bm;
                            }
                            if (ImGui::Button("Load Studio Neutral Base", ImVec2(-1.0f, 24.0f))) {
                                ui.compareOriginal = false;
                                if (act.startFromScratch) act.startFromScratch(0);
                                gHistory.resetBaseline(ctx);
                                setStudioToast(ui, "Loaded neutral parametric base");
                            }
                            float bw2 = std::floor((ImGui::GetContentRegionAvail().x - 5.0f) * 0.5f);
                            if (studioTabBtn("ActorMIXER", ui.showActorMixer, ImVec2(bw2, 24.0f), ctx.fontSemibold)) {
                                ui.showActorMixer = !ui.showActorMixer;
                            }
                            ImGui::SameLine(0.0f, 5.0f);
                            if (studioTabBtn("HD Face Rig", ui.showHDFaceControl, ImVec2(bw2, 24.0f), ctx.fontSemibold)) {
                                ui.showHDFaceControl = !ui.showHDFaceControl;
                            }
                        }
                    }
                    if (showNode(1)) {
                        studioSectionHeader("Cranium & Cheekbones", ctx.fontBold);
                        trackSlider("Head Width (mm)", &sc.headWidthMm, -12.0f, 12.0f, 0.0f, "%.1f", ctx.dirtyGeometry);
                        trackSlider("Cranium Height (mm)", &sc.craniumHeightMm, -12.0f, 12.0f, 0.0f, "%.1f", ctx.dirtyGeometry);
                        trackSlider("Temple Width (mm)", &sc.templeWidthMm, -8.0f, 8.0f, 0.0f, "%.1f", ctx.dirtyGeometry);
                        trackSlider("Cheekbone Prominence (mm)", &sc.cheekboneProminenceMm, -8.0f, 10.0f, 0.0f, "%.1f", ctx.dirtyGeometry);
                        trackSlider("Cheek Fullness (mm)", &sc.cheekFullnessMm, -8.0f, 10.0f, 0.0f, "%.1f", ctx.dirtyGeometry);
                    }
                    if (showNode(3)) {
                        studioSectionHeader("Orbital Socket & Eyelids", ctx.fontBold);
                        trackSlider("Eye Size (%)", &sc.eyeSizePct, -15.0f, 15.0f, 0.0f, "%.0f", ctx.dirtyGeometry);
                        trackSlider("Eye Depth (mm)", &sc.eyeDepthMm, -5.0f, 5.0f, 0.0f, "%.1f", ctx.dirtyGeometry);
                        trackSlider("Canthal Tilt (deg)", &sc.canthalTiltDeg, -10.0f, 10.0f, 0.0f, "%.1f", ctx.dirtyGeometry);
                        trackSlider("Interpupillary (mm)", &sc.interpupillaryMm, -6.0f, 6.0f, 0.0f, "%.1f", ctx.dirtyGeometry);
                        trackSlider("Upper Lid Hood (mm)", &sc.upperLidFoldMm, -3.5f, 3.5f, 0.0f, "%.2f", ctx.dirtyGeometry);
                        trackSlider("Tear Trough Smooth", &sc.tearTroughSmooth, 0.0f, 1.0f, 0.0f, "%.2f", ctx.dirtyGeometry);
                    }
                    if (showNode(6)) {
                        studioSectionHeader("Nasal Anatomy", ctx.fontBold);
                        trackSlider("Bridge Height (mm)", &ctx.nose->bridgeHeightMm, -6.0f, 6.0f, 0.0f, "%.2f", ctx.dirtyGeometry);
                        trackSlider("Bridge Width (mm)", &ctx.nose->bridgeWidthMm, -5.0f, 5.0f, 0.0f, "%.2f", ctx.dirtyGeometry);
                        trackSlider("Dorsum Curve (mm)", &ctx.nose->dorsumCurvatureMm, -4.0f, 4.0f, 0.0f, "%.2f", ctx.dirtyGeometry);
                        trackSlider("Tip Projection (mm)", &ctx.nose->tipProjectionMm, -6.0f, 6.0f, 0.0f, "%.2f", ctx.dirtyGeometry);
                        trackSlider("Tip Rotation (deg)", &ctx.nose->tipRotationDeg, -14.0f, 14.0f, 0.0f, "%.1f", ctx.dirtyGeometry);
                        trackSlider("Tip Width (mm)", &ctx.nose->tipWidthMm, -4.0f, 4.0f, 0.0f, "%.2f", ctx.dirtyGeometry);
                        trackSlider("Alar Width (mm)", &ctx.nose->alarWidthMm, -5.0f, 5.0f, 0.0f, "%.2f", ctx.dirtyGeometry);
                        trackSlider("Nostril Width (mm)", &ctx.nose->nostrilWidthMm, -3.5f, 3.5f, 0.0f, "%.2f", ctx.dirtyGeometry);
                        trackSlider("Columella Drop (mm)", &ctx.nose->columellaProjectionMm, -3.0f, 3.0f, 0.0f, "%.2f", ctx.dirtyGeometry);
                    }
                    if (showNode(4)) {
                        studioSectionHeader("Auricular Anatomy", ctx.fontBold);
                        trackSlider("Ear Pin / Flare (deg)", &sc.earProtrusionDeg, -18.0f, 20.0f, -4.5f, "%.1f", ctx.dirtyGeometry);
                        trackSlider("Ear Size (%)", &sc.earSizePct, -25.0f, 25.0f, 0.0f, "%.0f", ctx.dirtyGeometry);
                        trackSlider("Ear Vertical (mm)", &sc.earVerticalMm, -8.0f, 8.0f, 0.0f, "%.1f", ctx.dirtyGeometry);
                        trackSlider("Ear Tilt (deg)", &sc.earTiltDeg, -15.0f, 15.0f, 0.0f, "%.1f", ctx.dirtyGeometry);
                        trackSlider("Earlobe Size (%)", &sc.earLobeSizePct, -30.0f, 40.0f, 0.0f, "%.0f", ctx.dirtyGeometry);
                        trackSlider("Helix Flare (mm)", &sc.earHelixFlareMm, -4.0f, 5.0f, 0.0f, "%.1f", ctx.dirtyGeometry);
                        trackSlider("Cartilage Relief", &sc.earCartilageRelief, 0.0f, 1.5f, 0.55f, "%.2f", ctx.dirtyGeometry);
                    }
                    if (showNode(5)) {
                        studioSectionHeader("Jawline & Chin", ctx.fontBold);
                        trackSlider("Jaw Width (mm)", &sc.jawWidthMm, -10.0f, 10.0f, 0.0f, "%.1f", ctx.dirtyGeometry);
                        trackSlider("Jawline Definition", &sc.jawlineDefinition, -1.0f, 1.0f, 0.0f, "%.2f", ctx.dirtyGeometry);
                        trackSlider("Chin Projection (mm)", &sc.chinProjectionMm, -10.0f, 10.0f, 0.0f, "%.1f", ctx.dirtyGeometry);
                        trackSlider("Chin Height (mm)", &sc.chinHeightMm, -10.0f, 10.0f, 0.0f, "%.1f", ctx.dirtyGeometry);
                        trackSlider("Chin Width (mm)", &sc.chinWidthMm, -8.0f, 8.0f, 0.0f, "%.1f", ctx.dirtyGeometry);
                    }
                    if (showNode(7)) {
                        studioSectionHeader("Lips & Philtrum", ctx.fontBold);
                        trackSlider("Mouth Width (mm)", &sc.mouthWidthMm, -7.0f, 7.0f, 0.0f, "%.1f", ctx.dirtyGeometry);
                        trackSlider("Upper Lip Volume", &sc.upperLipVolume, -1.0f, 1.5f, 0.0f, "%.2f", ctx.dirtyGeometry);
                        trackSlider("Lower Lip Volume", &sc.lowerLipVolume, -1.0f, 1.5f, 0.0f, "%.2f", ctx.dirtyGeometry);
                        trackSlider("Cupid's Bow", &sc.cupidsBow, -1.0f, 1.0f, 0.0f, "%.2f", ctx.dirtyGeometry);
                        trackSlider("Corner Lift (mm)", &sc.lipCornerLiftMm, -4.0f, 4.0f, 0.0f, "%.1f", ctx.dirtyGeometry);
                        trackSlider("Philtrum Depth (mm)", &sc.philtrumDepthMm, -3.0f, 3.0f, 0.0f, "%.1f", ctx.dirtyGeometry);
                    }
                }
            }

            if (ui.rightTab == 5 || searching) {
                if (ctx.expr) {
                    if (!searching) {
                        studioSectionHeader("Edit Facial Studio", ctx.fontBold);
                        trackSlider("Expressiveness", &ctx.expr->expressiveness, 0.0f, 1.5f, 1.0f, "%.2f", ctx.dirtyGeometry);
                        if (searchShows("Mirror Symmetry", flt)) ImGui::Checkbox("Mirror Symmetry", &ui.muscleSymmetry);
                        gHistory.symFacs = ui.muscleSymmetry;
                        ImGui::SameLine();
                        if (ImGui::Button("Zero All", ImVec2(-1.0f, 22.0f))) {
                            if (act.applyExpressionPreset) act.applyExpressionPreset(ExpressionPreset::Neutral);
                            ui.activeViseme = -1;
                            gHistory.pushIfChanged(ctx);
                            setStudioToast(ui, "Facial expression zeroed");
                        }
                        ImGui::Spacing();
                        static constexpr const char* kEFSub[5] = {"Muscle", "Board", "Expr", "Viseme", "FACS"};
                        float sw5 = std::floor((ImGui::GetContentRegionAvail().x - 12.0f) * 0.20f);
                        for (int s = 0; s < 5; ++s) {
                            if (s > 0) ImGui::SameLine(0.0f, 3.0f);
                            if (studioTabBtn(kEFSub[s], ui.editFacialSubTab == s, ImVec2(sw5, 24.0f), ctx.fontSemibold)) {
                                ui.editFacialSubTab = s;
                            }
                        }
                        ImGui::Spacing();
                    }

                    // --- Sub-tab 0: Interactive Anatomical Muscle Map ---
                    if (!searching && ui.editFacialSubTab == 0) {
                        const float mapW = ImGui::GetContentRegionAvail().x;
                        const float mapH = 216.0f;
                        ImVec2 mp0 = ImGui::GetCursorScreenPos();
                        ImGui::InvisibleButton("##MuscleMapPad", ImVec2(mapW, mapH));
                        ImDrawList* dl = ImGui::GetWindowDrawList();
                        const float cx = mp0.x + mapW * 0.5f;
                        const float cy = mp0.y + mapH * 0.5f;
                        const float scM = std::min(mapW / 240.0f, mapH / 220.0f);
                        auto P = [&](float dx, float dy) -> ImVec2 {
                            return ImVec2(cx + dx * scM, cy + dy * scM);
                        };

                        // Clean dark slate backdrop + stylized head contour
                        dl->AddRectFilled(mp0, ImVec2(mp0.x + mapW, mp0.y + mapH), IM_COL32(15, 19, 27, 255), 6.0f);
                        dl->AddRect(mp0, ImVec2(mp0.x + mapW, mp0.y + mapH), kU32Border, 6.0f);
                        // Cranium / face silhouette
                        ImVec2 headPoly[] = {
                            P(0, -96), P(44, -88), P(66, -54), P(68, -6), P(60, 44),
                            P(38, 82), P(0, 96), P(-38, 82), P(-60, 44), P(-68, -6), P(-66, -54), P(-44, -88)
                        };
                        dl->AddConvexPolyFilled(headPoly, 12, IM_COL32(34, 41, 56, 255));
                        dl->AddPolyline(headPoly, 12, IM_COL32(72, 86, 112, 220), ImDrawFlags_Closed, 1.5f);
                        // Ears + nose + mouth guide lines
                        dl->AddRect(P(-77, -22), P(-66, 18), IM_COL32(72, 86, 112, 180), 4.0f);
                        dl->AddRect(P(66, -22),  P(77, 18),  IM_COL32(72, 86, 112, 180), 4.0f);
                        dl->AddLine(P(0, -34), P(0, 14), IM_COL32(90, 108, 138, 120), 1.0f);
                        dl->AddLine(P(-28, 42), P(28, 42), IM_COL32(110, 130, 165, 150), 1.2f);

                        struct MZone { int id; int mirror; float x0, y0, x1, y1; const char* name; };
                        // 13 clickable muscle regions covering 11 anatomical groups (with L/R mirror pairs)
                        static constexpr MZone kZones[13] = {
                            {0,  0, -24, -68,  24, -50, "Inner Brow"},
                            {1,  2, -56, -64, -24, -46, "Outer Brow (L)"},
                            {2,  1,  24, -64,  56, -46, "Outer Brow (R)"},
                            {3,  4, -52, -40, -16, -20, "Upper Lid & Eye (L)"},
                            {4,  3,  16, -40,  52, -20, "Upper Lid & Eye (R)"},
                            {5,  6, -58, -14, -24,  18, "Cheek & Squint (L)"},
                            {6,  5,  24, -14,  58,  18, "Cheek & Squint (R)"},
                            {7,  7, -14, -20,  14,  18, "Nose Scrunch"},
                            {8,  8, -22,  24,  22,  38, "Upper Lip"},
                            {9, 10, -48,  30, -22,  52, "Mouth Corner (L)"},
                            {10, 9,  22,  30,  48,  52, "Mouth Corner (R)"},
                            {11,11, -22,  46,  22,  66, "Lower Lip & Chin"},
                            {12,12, -32,  68,  32,  90, "Jaw & Mandible"}
                        };

                        const ImVec2 mouse = ImGui::GetIO().MousePos;
                        const bool mapHovered = ImGui::IsItemHovered();
                        int hoveredZone = -1;
                        for (const auto& z : kZones) {
                            ImVec2 r0 = P(z.x0, z.y0);
                            ImVec2 r1 = P(z.x1, z.y1);
                            if (mapHovered && mouse.x >= r0.x && mouse.x <= r1.x && mouse.y >= r0.y && mouse.y <= r1.y) {
                                hoveredZone = z.id;
                            }
                        }
                        if (mapHovered && hoveredZone >= 0 && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                            ui.activeMuscleZone = hoveredZone;
                        }
                        const int activeZ = ui.activeMuscleZone;
                        const int mirrorZ = (activeZ >= 0 && activeZ < 13) ? kZones[activeZ].mirror : activeZ;
                        for (const auto& z : kZones) {
                            ImVec2 r0 = P(z.x0, z.y0);
                            ImVec2 r1 = P(z.x1, z.y1);
                            bool isAct = (z.id == activeZ) || (ui.muscleSymmetry && z.id == mirrorZ);
                            bool isHov = (z.id == hoveredZone);
                            ImU32 fill = isAct ? IM_COL32(56, 189, 248, 88) : (isHov ? IM_COL32(56, 189, 248, 42) : IM_COL32(60, 74, 98, 45));
                            ImU32 stroke = isAct ? IM_COL32(56, 189, 248, 255) : (isHov ? IM_COL32(148, 197, 238, 200) : IM_COL32(82, 96, 122, 160));
                            dl->AddRectFilled(r0, r1, fill, 4.0f);
                            dl->AddRect(r0, r1, stroke, 4.0f, 0, isAct ? 1.8f : 1.0f);
                        }

                        // Real-time interactive muscle drag directly on the face diagram
                        if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0.5f)) {
                            ImVec2 d = ImGui::GetIO().MouseDelta;
                            const float dx = d.x * 0.008f;
                            const float dy = -d.y * 0.008f; // upward drag is +
                            auto& ex = *ctx.expr;
                            ex.preset = ExpressionPreset::Custom;
                            switch (activeZ) {
                            case 0: // Inner Brow
                                ex.browRaise = std::clamp(ex.browRaise + dy, -1.0f, 1.0f);
                                ex.facs[10] = std::clamp(ex.facs[10] + dy, 0.0f, 1.2f);
                                ex.facs[12] = std::clamp(ex.facs[12] - dy, 0.0f, 1.2f);
                                break;
                            case 1: // Outer Brow L
                            case 2: // Outer Brow R
                                if (ui.muscleSymmetry) {
                                    ex.browRaise = std::clamp(ex.browRaise + dy, -1.0f, 1.0f);
                                    ex.facs[11] = std::clamp(ex.facs[11] + dy, 0.0f, 1.2f);
                                    ex.facs[12] = std::clamp(ex.facs[12] - dy, 0.0f, 1.2f);
                                } else {
                                    float sgn = (activeZ == 1) ? 1.0f : -1.0f;
                                    ex.browAsym = std::clamp(ex.browAsym + dy * sgn, -1.0f, 1.0f);
                                }
                                break;
                            case 3: // Eye L
                            case 4: // Eye R
                                if (ui.muscleSymmetry) {
                                    ex.eyelidBlink = std::clamp(ex.eyelidBlink - dy, 0.0f, 1.0f);
                                    ex.facs[13] = std::clamp(ex.facs[13] + dy, 0.0f, 1.2f);
                                } else if (activeZ == 3) {
                                    ex.eyelidBlinkL = std::clamp(ex.eyelidBlinkL - dy, 0.0f, 1.0f);
                                } else {
                                    ex.eyelidBlinkR = std::clamp(ex.eyelidBlinkR - dy, 0.0f, 1.0f);
                                }
                                break;
                            case 5: // Cheek L
                            case 6: // Cheek R
                                if (ui.muscleSymmetry) {
                                    ex.au[2] = std::clamp(ex.au[2] + dy, 0.0f, 1.5f);
                                    ex.au[3] = ex.au[2];
                                    ex.squintWeight = std::clamp(ex.squintWeight + dy * 0.7f, 0.0f, 1.0f);
                                    ex.facs[16] = std::clamp(ex.facs[16] + dx, 0.0f, 1.2f);
                                } else {
                                    int idx = (activeZ == 5) ? 2 : 3;
                                    ex.au[idx] = std::clamp(ex.au[idx] + dy, 0.0f, 1.5f);
                                    ex.facs[16] = std::clamp(ex.facs[16] + std::abs(dx), 0.0f, 1.2f);
                                }
                                break;
                            case 7: // Nose
                                ex.facs[15] = std::clamp(ex.facs[15] + dy, 0.0f, 1.2f);
                                ex.facs[19] = std::clamp(ex.facs[19] + std::abs(dx) * 0.6f, 0.0f, 1.2f);
                                break;
                            case 8: // Upper Lip
                                ex.facs[7] = std::clamp(ex.facs[7] + dy, 0.0f, 1.2f);
                                ex.au[4] = std::clamp(ex.au[4] + dy * 0.7f, 0.0f, 1.5f);
                                ex.facs[5] = std::clamp(ex.facs[5] - dx, 0.0f, 1.2f);
                                break;
                            case 9: // Mouth Corner L
                            case 10: // Mouth Corner R
                                if (ui.muscleSymmetry) {
                                    ex.au[0] = std::clamp(ex.au[0] + dy, 0.0f, 1.5f);
                                    ex.au[1] = ex.au[0];
                                    ex.facs[2] = std::clamp(ex.facs[2] + dy, 0.0f, 1.2f);
                                    ex.facs[3] = ex.facs[2];
                                    ex.facs[4] = std::clamp(ex.facs[4] - dy, 0.0f, 1.2f);
                                    ex.facs[9] = std::clamp(ex.facs[9] + dx, 0.0f, 1.2f);
                                    ex.facs[5] = std::clamp(ex.facs[5] - dx, 0.0f, 1.2f);
                                } else if (activeZ == 9) {
                                    ex.au[0] = std::clamp(ex.au[0] + dy, 0.0f, 1.5f);
                                    ex.facs[2] = std::clamp(ex.facs[2] + dy, 0.0f, 1.2f);
                                } else {
                                    ex.au[1] = std::clamp(ex.au[1] + dy, 0.0f, 1.5f);
                                    ex.facs[3] = std::clamp(ex.facs[3] + dy, 0.0f, 1.2f);
                                }
                                break;
                            case 11: // Lower Lip & Chin
                                ex.facs[8] = std::clamp(ex.facs[8] - dy, 0.0f, 1.2f);
                                ex.facs[18] = std::clamp(ex.facs[18] + dy, 0.0f, 1.2f);
                                ex.lipPurseWeight = std::clamp(ex.lipPurseWeight - dx, 0.0f, 1.0f);
                                break;
                            case 12: // Jaw & Mandible
                                ex.jawAngleDeg = std::clamp(ex.jawAngleDeg - dy * 18.0f, 0.0f, 24.0f);
                                ex.facs[0] = std::clamp(ex.facs[0] - dy, 0.0f, 1.2f);
                                ex.jawShiftX = std::clamp(ex.jawShiftX + dx, -1.0f, 1.0f);
                                break;
                            default: break;
                            }
                            ctx.dirtyGeometry = true;
                        }
                        if (ImGui::IsItemDeactivatedAfterEdit()) anyCommit = true;

                        ImGui::TextColored(kColAccent, "Active Muscle: %s",
                                           (activeZ >= 0 && activeZ < 13) ? kZones[activeZ].name : "None");
                        ImGui::TextWrapped("Drag a muscle region to sculpt expression.");
                        ImGui::Spacing();
                        studioSectionHeader("Ocular Gaze & Quick Jaw", ctx.fontBold);
                        trackSlider("Gaze Horizontal (deg)", &ctx.expr->eyeYawDeg, -24.0f, 24.0f, 0.0f, "%.1f", ctx.dirtyGeometry);
                        trackSlider("Gaze Vertical (deg)", &ctx.expr->eyePitchDeg, -16.0f, 16.0f, 0.0f, "%.1f", ctx.dirtyGeometry);
                        trackSlider("Eyelid Blink (Both)", &ctx.expr->eyelidBlink, 0.0f, 1.0f, 0.0f, "%.2f", ctx.dirtyGeometry);
                        trackSlider("Jaw Open (deg)", &ctx.expr->jawAngleDeg, 0.0f, 24.0f, 0.0f, "%.1f", ctx.dirtyGeometry);
                    }

                    // --- Sub-tab 1: Embedded HD Face Control Rig Board ---
                    if (!searching && ui.editFacialSubTab == 1) {
                        studioSectionHeader("HD Face Control Board", ctx.fontBold);
                        drawHDFaceControlBoard(ctx, act, ui, true, anyCommit);
                        if (ImGui::Button("Pop Out Floating Board...", ImVec2(-1.0f, 24.0f))) {
                            ui.showHDFaceControl = true;
                        }
                    }

                    // --- Sub-tab 2: Categorized Expression Library (6 categories x 6 variations) ---
                    if (!searching && ui.editFacialSubTab == 2) {
                        studioSectionHeader("Expression Style Library", ctx.fontBold);
                        ImGui::SetNextItemWidth(-1.0f);
                        ImGui::Combo("##ExprCat", &ui.exprCategory, kExprStyleCategories.data(), int(kExprStyleCategories.size()));
                        ImGui::Spacing();

                        float av = ImGui::GetContentRegionAvail().x;
                        int cols = 2;
                        float cw = std::floor((av - float(cols - 1) * 5.0f) / float(cols));
                        int colPos = 0;
                        for (int i = 0; i < int(kExprStyleLibrary.size()); ++i) {
                            const auto& es = kExprStyleLibrary[size_t(i)];
                            if (es.category != ui.exprCategory) continue;
                            if (colPos % cols != 0) ImGui::SameLine(0.0f, 5.0f);
                            colPos++;
                            bool sel = (ui.activeExprStyle == i);   // rendered on this character; no stock thumbnail of a scanned subject
                            if (previewCard(ctx, 800 + i, std::string("expr/") + es.label, 0, es.label, "This character, actual rig deformation", sel, cw, true)) {
                                applyExprStyle(i, *ctx.expr);
                                ui.activeExprStyle = i;
                                ui.activeViseme = -1;
                                ctx.dirtyGeometry = true;
                                gHistory.pushIfChanged(ctx);
                            }
                        }
                    }

                    // --- Sub-tab 3: Lip-Sync Visemes & Jaw / Ocular ---
                    if (!searching && ui.editFacialSubTab == 3) {
                        studioSectionHeader("Speech & Lip-Sync Visemes", ctx.fontBold);
                        bool dummy = false;
                        trackSlider("Viseme Strength", &ui.visemeStrength, 0.1f, 1.5f, 0.85f, "%.2f", dummy);
                        static constexpr const char* kVisNames[8] = {
                            "AA (ah)", "EE (ee)", "IH (ih)", "OH (oh)",
                            "OO (oo)", "FV (f/v)", "MBP (m/b/p)", "SH (sh)"
                        };
                        float vw = std::floor((ImGui::GetContentRegionAvail().x - 5.0f) * 0.5f);
                        for (int v = 0; v < 8; ++v) {
                            if (v % 2 != 0) ImGui::SameLine(0.0f, 5.0f);
                            if (studioTabBtn(kVisNames[v], ui.activeViseme == v, ImVec2(vw, 28.0f), ctx.fontSemibold)) {
                                ui.activeViseme = v;
                                if (act.applyViseme) act.applyViseme(v, ui.visemeStrength);
                                gHistory.pushIfChanged(ctx);
                            }
                        }
                        ImGui::Spacing();
                        studioSectionHeader("Jaw & Independent Blink", ctx.fontBold);
                        trackSlider("Jaw Open (deg)", &ctx.expr->jawAngleDeg, 0.0f, 24.0f, 0.0f, "%.1f", ctx.dirtyGeometry);
                        trackSlider("Jaw Shift L/R", &ctx.expr->jawShiftX, -1.0f, 1.0f, 0.0f, "%.2f", ctx.dirtyGeometry);
                        trackSlider("Jaw Forward", &ctx.expr->jawForward, -1.0f, 1.0f, 0.0f, "%.2f", ctx.dirtyGeometry);
                        trackSlider("Left Blink (Wink)", &ctx.expr->eyelidBlinkL, 0.0f, 1.0f, 0.0f, "%.2f", ctx.dirtyGeometry);
                        trackSlider("Right Blink (Wink)", &ctx.expr->eyelidBlinkR, 0.0f, 1.0f, 0.0f, "%.2f", ctx.dirtyGeometry);
                    }

                    // --- Sub-tab 4 (or search): All 20 FLAME FACS + Fine Action Units ---
                    if (ui.editFacialSubTab == 4 || searching) {
                        studioSectionHeader("Brows, Gaze & Lids", ctx.fontBold);
                        trackSlider("Brow Raise (AU1+2)", &ctx.expr->browRaise, -1.0f, 1.0f, 0.0f, "%.2f", ctx.dirtyGeometry);
                        trackSlider("Brow Asymmetry", &ctx.expr->browAsym, -1.0f, 1.0f, 0.0f, "%.2f", ctx.dirtyGeometry);
                        trackSlider("Lid Squint (AU7)", &ctx.expr->squintWeight, 0.0f, 1.0f, 0.0f, "%.2f", ctx.dirtyGeometry);
                        trackSlider("Blink Both (AU43)", &ctx.expr->eyelidBlink, 0.0f, 1.0f, 0.0f, "%.2f", ctx.dirtyGeometry);
                        trackSlider("Blink Left", &ctx.expr->eyelidBlinkL, 0.0f, 1.0f, 0.0f, "%.2f", ctx.dirtyGeometry);
                        trackSlider("Blink Right", &ctx.expr->eyelidBlinkR, 0.0f, 1.0f, 0.0f, "%.2f", ctx.dirtyGeometry);
                        trackSlider("Gaze Yaw (deg)", &ctx.expr->eyeYawDeg, -24.0f, 24.0f, 0.0f, "%.1f", ctx.dirtyGeometry);
                        trackSlider("Gaze Pitch (deg)", &ctx.expr->eyePitchDeg, -16.0f, 16.0f, 0.0f, "%.1f", ctx.dirtyGeometry);

                        studioSectionHeader("Facial Expressions (FACS)", ctx.fontBold);
                        static constexpr const char* kFacsLabels[20] = {
                            "Jaw Drop (AU26)", "Mouth Wide (AU20)", "Smile Left (AU12L)", "Smile Right (AU12R)",
                            "Mouth Frown (AU15)", "Lip Pucker (AU18)", "Lip Funnel (AU22)", "Upper Lip Up (AU10)",
                            "Lower Lip Down (AU16)", "Mouth Stretch (AU27)", "Inner Brow Up (AU1)", "Outer Brow Up (AU2)",
                            "Brow Lowerer (AU4)", "Eye Widen (AU5)", "Lid Squint (AU7)", "Nose Wrinkle (AU9)",
                            "Cheek Puff (AU34)", "Lip Press (AU24)", "Chin Raise (AU17)", "Upper Lip Sneer"
                        };
                        for (int k = 0; k < 20; ++k) {
                            float prev = ctx.expr->facs[k];
                            trackSlider(kFacsLabels[k], &ctx.expr->facs[k], 0.0f, 1.2f, 0.0f, "%.2f", ctx.dirtyGeometry);
                            if (ui.muscleSymmetry && (k == 2 || k == 3) && std::abs(ctx.expr->facs[k] - prev) > 1e-4f) {
                                ctx.expr->facs[k == 2 ? 3 : 2] = ctx.expr->facs[k];
                            }
                        }

                        studioSectionHeader("Rig AU Smile & Jaw", ctx.fontBold);
                        trackSlider("Closed Smile", &ctx.expr->smileWeight, 0.0f, 1.0f, 0.0f, "%.2f", ctx.dirtyGeometry);
                        trackSlider("Open Smile", &ctx.expr->openSmileWeight, 0.0f, 1.0f, 0.0f, "%.2f", ctx.dirtyGeometry);
                        trackSlider("Lip Purse", &ctx.expr->lipPurseWeight, 0.0f, 1.0f, 0.0f, "%.2f", ctx.dirtyGeometry);
                        trackSlider("Jaw Open (deg)", &ctx.expr->jawAngleDeg, 0.0f, 24.0f, 0.0f, "%.1f", ctx.dirtyGeometry);
                        trackSlider("Jaw Shift X", &ctx.expr->jawShiftX, -1.0f, 1.0f, 0.0f, "%.2f", ctx.dirtyGeometry);
                        trackSlider("Jaw Forward Z", &ctx.expr->jawForward, -1.0f, 1.0f, 0.0f, "%.2f", ctx.dirtyGeometry);
                    }
                }
            }

            if (ui.rightTab == 2 || searching) {
                drawSkinGenTab(ctx, act, ui, flt, anyCommit);
            }

            if (ui.rightTab == 3 || searching) {
                if (ctx.eye) {
                    auto& eg = *ctx.eye;
                    bool dummy = false;
                    studioSectionHeader("Ocular Material & Cornea", ctx.fontBold);
                    if (searchShows("Iris Tint", flt)) ui20::colorProperty("Iris tint", &eg.irisTint.r);
                    trackSlider("Iris Brightness", &eg.irisBrightness, 0.5f, 1.6f, 0.80f, "%.2f", dummy);
                    trackSlider("Iris Radius Scale", &eg.irisScale, 0.8f, 1.25f, 1.0f, "%.2f", dummy);
                    trackSlider("Pupil Scale", &eg.pupilScale, 0.65f, 1.4f, 1.0f, "%.2f", dummy);
                    trackSlider("Limbal Ring", &eg.limbusDarkness, 0.0f, 2.0f, 1.22f, "%.2f", dummy);
                    trackSlider("Cornea Wetness", &eg.corneaWetness, 0.2f, 2.0f, 0.95f, "%.2f", dummy);
                    trackSlider("Sclera Brightness", &eg.scleraBrightness, 0.7f, 1.3f, 0.94f, "%.2f", dummy);
                    trackSlider("Eyelash Darkness", &eg.lashDarkness, 0.3f, 1.5f, 1.0f, "%.2f", dummy);
                }
                if (!searching) drawEyeGenControls(ctx, act, ui, anyCommit);
                if (ctx.brow) {
                    auto& br = *ctx.brow;
                    studioSectionHeader("Eyebrow Groom", ctx.fontBold);
                    if (searchShows("Enable 3D Eyebrow Strands", flt) && ImGui::Checkbox("Enable 3D Eyebrow Strands", &br.enabled)) {
                        ctx.dirtyBrows = true;
                        anyCommit = true;
                    }
                    trackSlider("Brow Density", &br.density, 0.25f, 2.0f, 1.35f, "%.2f", ctx.dirtyBrows);
                    trackSlider("Band Thickness", &br.thickness, 0.4f, 1.8f, 0.96f, "%.2f", ctx.dirtyBrows);
                    trackSlider("Arch Lift", &br.archHeight, 0.2f, 2.0f, 0.96f, "%.2f", ctx.dirtyBrows);
                    trackSlider("Vertical Offset (mm)", &br.verticalOffsetMm, -4.0f, 4.0f, 0.0f, "%.2f", ctx.dirtyBrows);
                    trackSlider("Fiber Length (mm)", &br.hairLengthMm, 3.0f, 11.0f, 5.4f, "%.1f", ctx.dirtyBrows);
                    trackSlider("Fiber Width", &br.widthScale, 0.4f, 2.2f, 0.80f, "%.2f", ctx.dirtyBrows);
                    trackSlider("Brow Eumelanin", &br.eumelanin, 0.5f, 12.0f, 6.8f, "%.1f", ctx.dirtyBrows);
                    trackSlider("Brow Pheomelanin", &br.pheomelanin, 0.0f, 1.5f, 0.45f, "%.2f", ctx.dirtyBrows);
                    trackSlider("Organic Disorder", &br.messiness, 0.0f, 1.0f, 0.30f, "%.2f", ctx.dirtyBrows);
                }
            }

            if (ctx.body && ctx.body->ready() && (ui.rightTab == 6 || searching)) {
                drawBodyShapeTab(ctx, act, ui, flt, anyCommit);
            }
            if (ctx.body && ctx.body->ready() && (ui.rightTab == 7 || searching)) {
                drawBodyPoseTab(ctx, act, ui, flt, anyCommit);
            }
            if (ctx.body && ctx.body->ready() && (ui.rightTab == 9 || searching)) drawWardrobeTab(ctx, act, ui, flt, anyCommit);
            if (ui.rightTab == 8 && !searching) drawSceneTab(ctx, act, ui, anyCommit);
            if (ui.rightTab == 10 && !searching) drawRenderTab(ctx, act, ui, anyCommit);
            if (ui.rightTab == 4 && !searching) {
                if (drawHairModeSwitch(ctx)) drawGroomPanel(ctx, anyCommit);   // XGen-style guide groom
                else drawHairBuilder(ctx, anyCommit);                           // build a groom from scratch
            }
            if (searching) {
                if (ctx.studio) {
                    auto& sp = ctx.studio->spec;
                    auto& hr = ctx.studio->renderer();
                    bool dummy = false;
                    bool gDirty = false;
                    float inspAvail = ImGui::GetContentRegionAvail().x;

                    studioSectionHeader("Hair Color & Shading", ctx.fontBold);
                    if (!searching && ui20::melaninPicker("Hair colour", &sp.eumelanin, &sp.pheomelanin, 12.0f, 3.0f, &sp.gray)) (void)inspAvail;
                    trackSlider("Darkness (Eumelanin)", &sp.eumelanin, 0.2f, 12.0f, 8.0f, "%.2f", dummy);
                    trackSlider("Warmth / Auburn", &sp.pheomelanin, 0.0f, 3.0f, 0.30f, "%.2f", dummy);
                    trackSlider("Ombre Tip Lighten", &sp.tipLighten, 0.0f, 0.6f, 0.08f, "%.2f", dummy);
                    trackSlider("Strand Variation", &sp.pigmentVariation, 0.0f, 0.5f, 0.12f, "%.2f", dummy);
                    trackSlider("Silver / Gray Blend", &sp.gray, 0.0f, 1.0f, 0.0f, "%.2f", dummy);
                    trackSlider("Specular Sheen", &hr.specularScale, 0.2f, 2.0f, 1.0f, "%.2f", dummy);
                    trackSlider("Volume Shadow", &hr.shadowStrength, 0.2f, 1.6f, 1.0f, "%.2f", dummy);

                    studioSectionHeader("Cut & Silhouette", ctx.fontBold);
                    trackSlider("Crown Length (cm)", &sp.lengthTopCm, 4.0f, 65.0f, 32.0f, "%.1f", gDirty);
                    trackSlider("Side Length (cm)", &sp.lengthSideCm, 3.0f, 65.0f, 32.0f, "%.1f", gDirty);
                    trackSlider("Back Length (cm)", &sp.lengthBackCm, 4.0f, 65.0f, 36.0f, "%.1f", gDirty);
                    trackSlider("Layering", &sp.layering, 0.0f, 1.0f, 0.20f, "%.2f", gDirty);
                    trackSlider("Fringe Length (cm)", &sp.bangsLengthCm, 0.0f, 22.0f, 0.0f, "%.1f", gDirty);
                    trackSlider("Fringe Width", &sp.bangsWidth, 0.2f, 1.0f, 0.6f, "%.2f", gDirty);
                    trackSlider("Fringe Softness", &sp.bangsWispy, 0.0f, 1.0f, 0.35f, "%.2f", gDirty);
                    trackSlider("Hairline Height (mm)", &sp.hairlineOffsetMm, -12.0f, 12.0f, 0.0f, "%.1f", gDirty);
                    if (searchShows("Tuck Behind Ears", flt) && ImGui::Checkbox("Tuck Behind Ears", &sp.tuckBehindEars)) anyCommit = true;

                    // Segmented Parting buttons (hidden while searching: they have no searchable label)
                    if (!searching) {
                        ImGui::Spacing();
                        ImGui::TextColored(kColTextMuted, "Parting");
                        float pw = std::floor((inspAvail - 6.0f) / 3.0f);
                        if (studioTabBtn("None##pt", sp.part == fbh::PartType::None, ImVec2(pw, rTabH * 0.9f), ctx.fontSemibold))
                            sp.part = fbh::PartType::None;
                        ImGui::SameLine(0.0f, 3.0f);
                        if (studioTabBtn("Center##pt", sp.part == fbh::PartType::Center, ImVec2(pw, rTabH * 0.9f), ctx.fontSemibold))
                            sp.part = fbh::PartType::Center;
                        ImGui::SameLine(0.0f, 3.0f);
                        if (studioTabBtn("Side##pt", sp.part == fbh::PartType::Side, ImVec2(pw, rTabH * 0.9f), ctx.fontSemibold))
                            sp.part = fbh::PartType::Side;
                    }
                    if (sp.part == fbh::PartType::Side) {
                        trackSlider("Part Position", &sp.partOffset, -0.8f, 0.8f, 0.4f, "%.2f", gDirty);
                    }
                    trackSlider("Root Volume", &sp.rootLift, 0.0f, 1.0f, 0.30f, "%.2f", gDirty);
                    trackSlider("Body Bulk", &sp.bulk, 0.0f, 1.0f, 0.30f, "%.2f", gDirty);

                    studioSectionHeader("Texture & Wave", ctx.fontBold);
                    trackSlider("Wave / Curl", &sp.curlPattern, 0.5f, 4.15f, 1.45f, "%.2f", gDirty);
                    trackSlider("Curl Irregularity", &sp.curlIrregularity, 0.0f, 1.0f, 0.45f, "%.2f", gDirty);
                    trackSlider("Lock Clumping", &sp.clumping, 0.0f, 1.0f, 0.55f, "%.2f", gDirty);
                    trackSlider("Natural Flyaways", &sp.flyaways, 0.0f, 0.8f, 0.14f, "%.2f", gDirty);
                    trackSlider("Frizz", &sp.frizz, 0.0f, 0.6f, 0.10f, "%.2f", gDirty);

                    studioSectionHeader("Styling & Ties", ctx.fontBold);
                    const bool isLoose = sp.ties.empty();
                    const bool isLowTie = (sp.ties.size() == 1 && sp.ties[0].kind == fbh::TieKind::Ponytail &&
                                           sp.ties[0].region == fbh::TieRegion::All && sp.ties[0].elevationDeg < 5.0f);
                    const bool isHighTie = (sp.ties.size() == 1 && sp.ties[0].kind == fbh::TieKind::Ponytail &&
                                            sp.ties[0].region == fbh::TieRegion::All && sp.ties[0].elevationDeg >= 5.0f);
                    const bool isHalfUp = (sp.ties.size() == 1 && sp.ties[0].region == fbh::TieRegion::Top);
                    const bool isTwin = (sp.ties.size() == 2 && sp.ties[0].kind == fbh::TieKind::Ponytail);
                    const bool isBun = (sp.ties.size() == 1 && sp.ties[0].kind == fbh::TieKind::Bun);
                    const bool isFrBraid = (sp.ties.size() == 1 && sp.ties[0].kind == fbh::TieKind::ScalpBraid);
                    const bool isTwinBraid = (sp.ties.size() == 2 && sp.ties[0].kind == fbh::TieKind::ScalpBraid);

                    if (!searching) {
                        float bw4 = std::floor((inspAvail - 9.0f) * 0.25f);
                        float bh = rTabH * 0.90f;
                        if (studioTabBtn("Loose",    isLoose,    ImVec2(bw4, bh), ctx.fontSemibold)) {
                            sp.name = "custom_loose"; sp.ties.clear(); sp.flow = fbh::FlowMode::Fall;
                        }
                        ImGui::SameLine(0.0f, 3.0f);
                        if (studioTabBtn("Low Tie",  isLowTie,   ImVec2(bw4, bh), ctx.fontSemibold)) {
                            sp.name = "custom_low_tie"; sp.flow = fbh::FlowMode::SweptBack;
                            fbh::TieSpec t; t.kind = fbh::TieKind::Ponytail; t.region = fbh::TieRegion::All;
                            t.azimuthDeg = 180.0f; t.elevationDeg = -22.0f; t.tailLengthCm = 28.0f; t.tailSpread = 0.55f;
                            sp.ties = {t};
                        }
                        ImGui::SameLine(0.0f, 3.0f);
                        if (studioTabBtn("High Tie", isHighTie,  ImVec2(bw4, bh), ctx.fontSemibold)) {
                            sp.name = "custom_high_tie"; sp.flow = fbh::FlowMode::SweptBack;
                            fbh::TieSpec t; t.kind = fbh::TieKind::Ponytail; t.region = fbh::TieRegion::All;
                            t.azimuthDeg = 180.0f; t.elevationDeg = 30.0f; t.tailLengthCm = 28.0f; t.tailSpread = 0.44f;
                            sp.ties = {t};
                        }
                        ImGui::SameLine(0.0f, 3.0f);
                        if (studioTabBtn("Half-Up",  isHalfUp,   ImVec2(bw4, bh), ctx.fontSemibold)) {
                            sp.name = "custom_half_up"; sp.flow = fbh::FlowMode::Fall;
                            fbh::TieSpec t; t.kind = fbh::TieKind::Ponytail; t.region = fbh::TieRegion::Top;
                            t.azimuthDeg = 180.0f; t.elevationDeg = 12.0f; t.tailLengthCm = 24.0f; t.tailSpread = 0.52f;
                            sp.ties = {t};
                        }
                        if (studioTabBtn("Twin Ties", isTwin,    ImVec2(bw4, bh), ctx.fontSemibold)) {
                            sp.name = "custom_twin_ties"; sp.part = fbh::PartType::Center; sp.flow = fbh::FlowMode::Fall;
                            fbh::TieSpec l; l.kind = fbh::TieKind::Ponytail; l.region = fbh::TieRegion::Left;
                            l.azimuthDeg = 118.0f; l.elevationDeg = -4.0f; l.tailLengthCm = 24.0f; l.tailSpread = 0.42f;
                            fbh::TieSpec r = l; r.region = fbh::TieRegion::Right; r.azimuthDeg = -118.0f;
                            sp.ties = {l, r};
                        }
                        ImGui::SameLine(0.0f, 3.0f);
                        if (studioTabBtn("Chignon",   isBun,     ImVec2(bw4, bh), ctx.fontSemibold)) {
                            sp.name = "custom_chignon"; sp.flow = fbh::FlowMode::SweptBack;
                            fbh::TieSpec t; t.kind = fbh::TieKind::Bun; t.region = fbh::TieRegion::All;
                            t.azimuthDeg = 180.0f; t.elevationDeg = 12.0f; t.bunRadiusCm = 5.6f; t.tailLengthCm = 32.0f;
                            sp.ties = {t};
                        }
                        ImGui::SameLine(0.0f, 3.0f);
                        if (studioTabBtn("Fr Braid",  isFrBraid, ImVec2(bw4, bh), ctx.fontSemibold)) {
                            sp.name = "custom_french_braid"; sp.flow = fbh::FlowMode::SweptBack;
                            fbh::TieSpec t; t.kind = fbh::TieKind::ScalpBraid; t.region = fbh::TieRegion::All; t.raised = false;
                            t.startAzimuthDeg = 0.0f; t.startElevationDeg = 56.0f; t.azimuthDeg = 180.0f; t.elevationDeg = -36.0f;
                            t.tailLengthCm = 22.0f; t.braidWidthCm = 5.0f; t.braidPeriodCm = 7.8f;
                            sp.ties = {t};
                        }
                        ImGui::SameLine(0.0f, 3.0f);
                        if (studioTabBtn("2x Braid",  isTwinBraid, ImVec2(bw4, bh), ctx.fontSemibold)) {
                            sp.name = "custom_twin_braids"; sp.part = fbh::PartType::Center; sp.flow = fbh::FlowMode::Fall;
                            fbh::TieSpec l; l.kind = fbh::TieKind::ScalpBraid; l.region = fbh::TieRegion::Left; l.raised = true;
                            l.startAzimuthDeg = 20.0f; l.startElevationDeg = 52.0f; l.azimuthDeg = 150.0f; l.elevationDeg = -30.0f;
                            l.tailLengthCm = 22.0f; l.braidWidthCm = 3.4f; l.braidPeriodCm = 5.2f;
                            fbh::TieSpec r = l; r.region = fbh::TieRegion::Right; r.startAzimuthDeg = -20.0f; r.azimuthDeg = -150.0f;
                            sp.ties = {l, r};
                        }
                    }

                    if (!sp.ties.empty()) {
                        ImGui::Spacing();
                        auto& t0 = sp.ties[0];
                        if (t0.kind == fbh::TieKind::Bun) {
                            if (studioSlider("Bun Radius (cm)", &t0.bunRadiusCm, 2.5f, 8.0f, 5.6f, "%.1f", flt, ctx.fontMono)) {
                                gDirty = true;
                            }
                        } else {
                            if (studioSlider("Tail Length (cm)", &t0.tailLengthCm, 8.0f, 50.0f, 28.0f, "%.1f", flt, ctx.fontMono)) {
                                if (sp.ties.size() == 2) sp.ties[1].tailLengthCm = t0.tailLengthCm;
                                gDirty = true;
                            }
                            if (t0.kind == fbh::TieKind::Ponytail && sp.ties.size() == 1) {
                                if (studioSlider("Tie Elevation (deg)", &t0.elevationDeg, -38.0f, 50.0f, -15.0f, "%.0f", flt, ctx.fontMono)) {
                                    gDirty = true;
                                }
                            }
                        }
                    }

                    ImGui::Spacing();
                    if (studioTabBtn("Update Hair", true, ImVec2(-1.0f, 28.0f), ctx.fontSemibold)) {
                        ctx.studio->requestRegenerate();
                        anyCommit = true;
                    }
                    (void)gDirty;

                    studioSectionHeader("Wind Simulation", ctx.fontBold);
                    if (searchShows("Enable Live Wind", flt)) ImGui::Checkbox("Enable Live Wind", &ctx.studio->physicsOn);
                    trackSlider("Wind Strength (m/s)", &ctx.studio->simParams.windSpeed, 0.0f, 8.0f, 0.0f, "%.2f", dummy);
                    trackSlider("Stiffness", &ctx.studio->simParams.stiffnessScale, 0.2f, 2.5f, 1.0f, "%.2f", dummy);
                }
            }
        }
        ImGui::EndChild();
        gInspSearching = false;
        gPendingHeader.clear();
        ImGui::PopStyleColor();

        if (anyCommit) {
            if (ctx.dirtyGeometry && act.syncCollider) act.syncCollider();
            gHistory.pushIfChanged(ctx);
        }

        // Clean Inspector Footer
        ImGui::Spacing();
        float fw = (innerW - 6.0f) * 0.5f;
        if (ImGui::Button("Save Character", ImVec2(fw, 26.0f))) {
            gHistory.setCompare(false, ctx, act);
            ui.compareOriginal = false;
            if (ctx.dirtyGeometry && act.syncCollider) act.syncCollider();
            if (act.saveBundle) act.saveBundle();
            setStudioToast(ui, "Character saved");
        }
        ImGui::SameLine(0.0f, 6.0f);
        if (ImGui::Button("Reset All", ImVec2(fw, 26.0f)) && act.resetAll) {
            ui.compareOriginal = false;
            act.resetAll();
            gHistory.pushIfChanged(ctx);
            setStudioToast(ui, "Character reset");
        }
    }
    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
}

// ---------------------------------------------------------------------------
// Zone 5: Optional Animation Transport & Performance Overlay (both OFF by default)
// ---------------------------------------------------------------------------
static void drawBottomTimelineAndPerf(CharacterCreatorContext& ctx, CharacterCreatorUIState& ui, const ViewportMetrics& vm) {
    if ((!ui.showTimelineBar && !ui.showPerfDrawer) || ui.showAnimDock) return;
    const float W = float(std::max(320, ctx.fbWidth));
    const float H = float(std::max(240, ctx.fbHeight));
    const float yTop = H - vm.totalBotH;

    ImGui::SetNextWindowPos(ImVec2(0.0f, yTop), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(W, vm.totalBotH), ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.0f, 5.0f));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, kColBaseBg);

    if (ImGui::Begin("##FBBottomDock", nullptr,
                     ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                     ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollbar)) {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->AddLine(ImVec2(0.0f, yTop), ImVec2(W, yTop), kU32Border, 1.0f);

        if (ui.showPerfDrawer) {
            ScopedFont mf(ctx.fontMono);
            const float boxH = vm.perfH - 10.0f;
            const float cw = (W - 36.0f) / 3.0f;
            ImGui::PushStyleColor(ImGuiCol_ChildBg, kColPanelBg);

            if (ImGui::BeginChild("##PerfC1", ImVec2(cw, boxH), true)) {
                ImGui::TextColored(kColAccent, "FRAME PACING");
                ImGui::Text("Mean FPS:    %6.1f fps", ctx.meanFps > 0.1 ? ctx.meanFps : ctx.smoothFps);
                ImGui::Text("Median p50:  %6.1f fps", ctx.p50Fps > 0.1 ? ctx.p50Fps : ctx.smoothFps);
                ImGui::Text("1%% Low FPS:  %6.1f fps", ctx.fps1PctLow);
                ImGui::Checkbox("VSync", &ui.vsyncEnabled);
                ImGui::SameLine(0.0f, 8.0f);
                ImGui::Checkbox("Adaptive 85%", &ui.adaptivePerf);
            }
            ImGui::EndChild();
            ImGui::SameLine(0.0f, 6.0f);

            if (ImGui::BeginChild("##PerfC2", ImVec2(cw, boxH), true)) {
                ImGui::TextColored(kColAccent, "STAGE TIMINGS");
                ImGui::Text("CPU Submit:  %6.2f ms", ctx.cpuSubmitMs);
                ImGui::Text("ImGui UI:    %6.2f ms", ctx.uiMs);
                ImGui::Text("GPU Head:    %6.2f ms", ctx.gpuHeadMs);
                ImGui::Text("GPU Hair:    %6.2f ms", ctx.gpuHairMs);
            }
            ImGui::EndChild();
            ImGui::SameLine(0.0f, 6.0f);

            if (ImGui::BeginChild("##PerfC3", ImVec2(cw, boxH), true)) {
                ImGui::TextColored(kColAccent, "SCENE");
                ImGui::Text("Peak RSS:    %6.1f MiB", ctx.peakRssMiB);
                ImGui::Text("Head Mesh:   %zu V / %zu F", ctx.meshVerts, ctx.meshFaces);
                ImGui::Text("Viewport:    %dx%d (%dx)", vm.vw, vm.vh, ctx.msaaSamples);
                ImGui::TextColored(kColTextMuted, "%s", ctx.glRenderer ? ctx.glRenderer : "OpenGL 3.3");
            }
            ImGui::EndChild();
            ImGui::PopStyleColor();
        }

        if (ui.showTimelineBar && ctx.body && ctx.body->enabled && ctx.body->motion.active()) {
            // the transport drives the body motion clip (hair dynamics follow the carried head)
            MotionPlayer& mp = ctx.body->motion;
            if (ImGui::Button(mp.playing ? "Pause" : "Play", ImVec2(58.0f, 24.0f))) {
                mp.playing = !mp.playing;
                if (ctx.studio && mp.playing) ctx.studio->physicsOn = true;
            }
            ImGui::SameLine(0.0f, 4.0f);
            if (ImGui::Button("Stop", ImVec2(48.0f, 24.0f))) { mp.playing = false; mp.t = 0.0; ctx.body->markPoseDirty(); }
            ImGui::SameLine(0.0f, 10.0f);
            ImGui::TextColored(kColAccent, "%s", mp.clips()[size_t(mp.clip)].name.c_str());
            ImGui::SameLine(0.0f, 10.0f);
            ImGui::SetNextItemWidth(86.0f);
            ImGui::SliderFloat("##tSpeed", &mp.speed, 0.1f, 2.5f, "%.2fx");
            ImGui::SameLine(0.0f, 12.0f);
            const auto cs = ctx.body->clothStats();
            const float statW = 190.0f;
            float scrubW = std::max(80.0f, W - ImGui::GetCursorPosX() - statW - 24.0f);
            {
                ScopedFont mf(ctx.fontMono);
                ImGui::SetNextItemWidth(scrubW);
                float tt = float(mp.t);
                if (ImGui::SliderFloat("##tScrubBody", &tt, 0.0f, std::max(0.01f, mp.duration()), "%.2f s")) { mp.t = tt; ctx.body->markPoseDirty(); }
                ImGui::SameLine(0.0f, 12.0f);
                const float fpsShown = float(ctx.meanFps > 0.1 ? ctx.meanFps : ctx.smoothFps);
                ImGui::TextColored(kColTextMuted, "%.0f fps | cloth %.1fms", fpsShown, cs.stepMs);
            }
        } else if (ui.showTimelineBar) {
            if (ImGui::Button(ui.timelinePlaying ? "Pause" : "Play", ImVec2(58.0f, 24.0f))) {
                ui.timelinePlaying = !ui.timelinePlaying;
                if (ctx.studio) {
                    ctx.studio->physicsOn = ui.timelinePlaying;
                    if (ui.timelinePlaying && ctx.studio->anim.mode == 0) ctx.studio->anim.mode = 1;
                }
            }
            ImGui::SameLine(0.0f, 4.0f);
            if (ImGui::Button("Stop", ImVec2(48.0f, 24.0f))) {
                ui.timelinePlaying = false;
                ui.timelineFrame = 0.0f;
                if (ctx.studio) {
                    ctx.studio->physicsOn = false;
                    ctx.studio->anim.mode = 0;
                    ctx.studio->resetPose();
                }
            }
            if (ctx.studio) {
                ImGui::SameLine(0.0f, 10.0f);
                ImGui::Checkbox("Wind", &ctx.studio->physicsOn);
                ImGui::SameLine(0.0f, 6.0f);
                ImGui::SetNextItemWidth(100.0f);
                ImGui::SliderFloat("##tWind", &ctx.studio->simParams.windSpeed, 0.0f, 6.0f, "%.1f m/s");
            }
            ImGui::SameLine(0.0f, 12.0f);
            const float statW = 140.0f;
            float scrubW = std::max(80.0f, W - ImGui::GetCursorPosX() - statW - 24.0f);
            if (scrubW >= 80.0f) {
                ScopedFont mf(ctx.fontMono);
                ImGui::SetNextItemWidth(scrubW);
                ImGui::SliderFloat("##tScrub", &ui.timelineFrame, 0.0f, 240.0f, "Frame %.0f / 240");
                ImGui::SameLine(0.0f, 12.0f);
                const float fpsShown = float(ctx.meanFps > 0.1 ? ctx.meanFps : ctx.smoothFps);
                ImGui::TextColored(kColTextMuted, "%.0f fps | %.0fM", fpsShown, ctx.peakRssMiB);
            }
        }
    }
    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
}

// ---------------------------------------------------------------------------
// Clean Viewport Overlays, Context Menu & File Dialog Modals
// ---------------------------------------------------------------------------
static void drawViewportHudOverlays(CharacterCreatorContext& ctx, CharacterCreatorActions& act,
                                    CharacterCreatorUIState& ui, const ViewportMetrics& vm) {
    // Drag-and-Drop custom/built-in part target onto the 3D Viewport (only active while dragging a part)
    if (const ImGuiPayload* activePl = ImGui::GetDragDropPayload()) {
        if (activePl->IsDataType("FB_PART_ASSET") && vm.vw > 64 && vm.vh > 64) {
            ImGui::SetNextWindowPos(ImVec2(float(vm.vx), vm.topH), ImGuiCond_Always);
            ImGui::SetNextWindowSize(ImVec2(float(vm.vw), float(vm.vh)), ImGuiCond_Always);
            ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.08f, 0.16f, 0.24f, 0.14f));
            ImGui::PushStyleColor(ImGuiCol_Border, kColAccent);
            if (ImGui::Begin("##FBDropOverlay", nullptr,
                             ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings |
                             ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav)) {
                ImGui::InvisibleButton("##vpdrop", ImVec2(float(vm.vw - 16), float(vm.vh - 16)));
                if (ImGui::BeginDragDropTarget()) {
                    if (const ImGuiPayload* drop = ImGui::AcceptDragDropPayload("FB_PART_ASSET")) {
                        const std::string payload(static_cast<const char*>(drop->Data));
                        if (payload.rfind("asset:", 0) == 0 && ctx.partLibrary) {
                            const std::string aid = payload.substr(6);
                            if (const CustomPartAsset* a = ctx.partLibrary->find(aid)) {
                                bool ok = act.fitCustomPartAsset ? act.fitCustomPartAsset(*a)
                                                                 : applyAndFitCustomPart(*a, ctx, act, &ui.lockedFields);
                                if (ok) {
                                    gHistory.pushIfChanged(ctx);
                                    setStudioToast(ui, (std::string("Applied ") + a->name).c_str());
                                }
                            }
                        } else if (payload.rfind("builtin:hair:", 0) == 0 && ctx.studio) {
                            const std::string hid = payload.substr(13);
                            if (ctx.studio->applyPreset(hid)) {
                                ctx.studio->requestRegenerate();
                                gHistory.pushIfChanged(ctx);
                                setStudioToast(ui, (std::string("Applied hair: ") + hid).c_str());
                            }
                        } else if (payload.rfind("builtin:eye:", 0) == 0 && ctx.eye) {
                            const int idx = std::atoi(payload.substr(12).c_str());
                            if (idx >= 0 && idx < int(kHDEyePresets.size())) {
                                const auto& ep = kHDEyePresets[size_t(idx)];
                                ui.activeEyePreset = idx;
                                ctx.eye->irisTint = ep.tint; ctx.eye->irisBrightness = ep.bright;
                                ctx.eye->limbusDarkness = ep.limbus; ctx.eye->scleraWarmth = ep.warm;
                                ctx.eye->pupilScale = ep.pupilScale; ctx.eye->corneaWetness = ep.wetness;
                                gHistory.pushIfChanged(ctx);
                                setStudioToast(ui, (std::string("Applied eyes: ") + ep.label).c_str());
                            }
                        } else if (payload.rfind("builtin:skin:", 0) == 0 && ctx.skin) {
                            const int idx = std::atoi(payload.substr(13).c_str());
                            if (idx >= 0 && idx < int(kSkinPresets.size())) {
                                const auto& sp = kSkinPresets[size_t(idx)];
                                if (ctx.skinBuilder) ctx.skinBuilder->useProceduralBase = false;
                                if (act.applySkinAtlasPreset) act.applySkinAtlasPreset(sp.atlasPreset);
                                ctx.skin->melaninShift = sp.melanin; ctx.skin->hemoglobinWarmth = sp.warmth;
                                ctx.skin->undertoneShift = sp.undertone; ctx.skin->oiliness = sp.oiliness;
                                gHistory.pushIfChanged(ctx);
                                setStudioToast(ui, (std::string("Applied skin: ") + sp.label).c_str());
                            }
                        } else if (payload.rfind("builtin:brow:", 0) == 0 && ctx.brow) {
                            const int idx = std::atoi(payload.substr(13).c_str());
                            if (idx >= 0 && idx < int(kBrowNames.size())) {
                                ctx.brow->enabled = true; ctx.brow->preset = idx; ctx.dirtyBrows = true;
                                gHistory.pushIfChanged(ctx);
                                setStudioToast(ui, (std::string("Applied brows: ") + kBrowNames[size_t(idx)]).c_str());
                            }
                        }
                    }
                    ImGui::EndDragDropTarget();
                }
                ImDrawList* dl = ImGui::GetWindowDrawList();
                const char* dmsg = "Drop onto 3D Character to Apply";
                const ImVec2 ts = ImGui::CalcTextSize(dmsg);
                const float bx = float(vm.vx) + (float(vm.vw) - ts.x - 24.0f) * 0.5f;
                const float by = vm.topH + 46.0f;
                dl->AddRectFilled(ImVec2(bx, by), ImVec2(bx + ts.x + 24.0f, by + 26.0f), IM_COL32(16, 28, 42, 235), 13.0f);
                dl->AddRect(ImVec2(bx, by), ImVec2(bx + ts.x + 24.0f, by + 26.0f), kU32Accent, 13.0f, 0, 1.5f);
                dl->AddText(ImVec2(bx + 12.0f, by + 5.0f), kU32Accent, dmsg);
            }
            ImGui::End();
            ImGui::PopStyleColor(2);
        }
    }

    // Minimal right-click context menu on the 3D Viewport
    ImGuiIO& io = ImGui::GetIO();
    const float vpTop = vm.topH;
    const float vpBot = float(ctx.fbHeight) - vm.totalBotH;
    const bool inViewport = (io.MousePos.x >= float(vm.vx) && io.MousePos.x <= float(vm.vx + vm.vw) &&
                             io.MousePos.y >= vpTop && io.MousePos.y <= vpBot);
    if (inViewport && !io.WantCaptureMouse && ImGui::IsMouseReleased(1)) {
        ImGui::OpenPopup("##ViewportCtxMenu");
    }
    if (ImGui::BeginPopup("##ViewportCtxMenu")) {
        if (ImGui::BeginMenu("Camera Angle")) {
            if (ImGui::MenuItem("Portrait 3/4")) setStudioCameraView(ctx, 0);
            if (ImGui::MenuItem("Front"))        setStudioCameraView(ctx, 1);
            if (ImGui::MenuItem("Left Profile")) setStudioCameraView(ctx, 2);
            if (ImGui::MenuItem("Right Profile"))setStudioCameraView(ctx, 3);
            if (ImGui::MenuItem("Back View"))    setStudioCameraView(ctx, 4);
            if (ImGui::MenuItem("Eyes Close-Up"))setStudioCameraView(ctx, 5);
            if (ImGui::MenuItem("Ears Close-Up"))setStudioCameraView(ctx, 6);
            if (ctx.body && ctx.body->ready() && act.setBodyCamera) {
                ImGui::Separator();
                if (ImGui::MenuItem("Full Body"))       act.setBodyCamera(0);
                if (ImGui::MenuItem("Upper Body"))      act.setBodyCamera(1);
                if (ImGui::MenuItem("Body Back"))       act.setBodyCamera(2);
                if (ImGui::MenuItem("Body 3/4"))        act.setBodyCamera(4);
            }
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Lighting")) {
            for (int li = 0; li < int(kLightNames.size()); ++li) {
                bool sel = ctx.lightPresetIdx && (*ctx.lightPresetIdx == li);
                if (ImGui::MenuItem(kLightNames[li], nullptr, sel) && act.applyLightingPreset) {
                    act.applyLightingPreset(li);
                    gHistory.pushIfChanged(ctx);
                }
            }
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Backdrop")) {
            static const char* kBgs[4] = {"Dark Slate", "Warm Portrait", "Neutral Studio", "Minimal Dark"};
            for (int b = 0; b < 4; ++b) {
                if (ImGui::MenuItem(kBgs[b], nullptr, ui.backdropMode == b)) ui.backdropMode = b;
            }
            ImGui::EndMenu();
        }
        ImGui::Separator();
        bool focusMode = (!ui.showLeftDock && !ui.showRightDock);
        if (ImGui::MenuItem(focusMode ? "Show Studio Panels" : "Viewport Focus Mode", "Tab")) {
            ui.showLeftDock = focusMode;
            ui.showRightDock = focusMode;
        }
        ImGui::EndPopup();
    }

    // Autodesk/CC4 Studio Viewport Quick-Display & Cloth HUD Strip (right of #FBBodyPill, clear of #FBViewGizmo)
    if (vm.vw >= 680 && ctx.body && ctx.body->ready()) {
        ImGui::SetNextWindowPos(ImVec2(float(vm.vx) + 234.0f, vm.topH + 10.0f), ImGuiCond_Always);
        ImGui::SetNextWindowBgAlpha(0.84f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 8.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(7.0f, 4.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(4.0f, 0.0f));
        if (ImGui::Begin("##FBViewportHudStrip", nullptr,
                         ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                         ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav)) {
            static const char* kDisp[3] = {"Lit", "Clay", "Wire"};
            for (int m = 0; m < 3; ++m) {
                if (m) ImGui::SameLine(0.0f, 2.0f);
                if (studioTabBtn(kDisp[m], ui.displayMode == m, ImVec2(36.0f, 22.0f), ctx.fontSemibold)) ui.displayMode = m;
            }
            ImGui::SameLine(0.0f, 5.0f);
            if (studioTabBtn("Seams##vhSeams", ctx.body->show3DSeams, ImVec2(48.0f, 22.0f), ctx.fontSemibold))
                ctx.body->show3DSeams = !ctx.body->show3DSeams;
            ImGui::SameLine(0.0f, 2.0f);
            if (studioTabBtn("Rig##vhRig", ui.showSkeleton, ImVec2(34.0f, 22.0f), ctx.fontSemibold))
                ui.showSkeleton = !ui.showSkeleton;
            if (ctx.body->enabled && ctx.body->clothDynamics) {
                ImGui::SameLine(0.0f, 2.0f);
                if (studioTabBtn(ctx.body->clothPlaying ? "Cloth On##vhCloth" : "Cloth Paused##vhCloth",
                                 ctx.body->clothPlaying, ImVec2(ctx.body->clothPlaying ? 58.0f : 76.0f, 22.0f), ctx.fontSemibold))
                    ctx.body->clothPlaying = !ctx.body->clothPlaying;
            }
            if (vm.vw >= 760) {
                ImGui::SameLine(0.0f, 6.0f);
                ScopedFont mf(ctx.fontMono);
                const float fpsShown = float(ctx.meanFps > 0.1 ? ctx.meanFps : ctx.smoothFps);
                ImGui::TextColored(kColTextMuted, "%.0f fps", fpsShown);
            }
        }
        ImGui::End();
        ImGui::PopStyleVar(3);
    }

    // Subtle Baseline Compare pill
    if (ui.compareOriginal) {
        const char* msg = "ORIGINAL BASELINE PREVIEW";
        float tw = ImGui::CalcTextSize(msg).x + 24.0f;
        ImGui::SetNextWindowPos(ImVec2(float(vm.vx) + (float(vm.vw) - tw) * 0.5f, vm.topH + 10.0f), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(tw, 28.0f), ImGuiCond_Always);
        ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.09f, 0.12f, 0.17f, 0.90f));
        ImGui::PushStyleColor(ImGuiCol_Border, kColAccent);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 14.0f);
        if (ImGui::Begin("##FBCmpPill", nullptr,
                         ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs |
                         ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing)) {
            ImGui::TextColored(kColAccent, "%s", msg);
        }
        ImGui::End();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(2);
    }

    // Subtle Artist Toast ONLY while regenerating hair or briefly on File actions (ZERO debug counts)
    const char* banner = nullptr;
    if (ctx.studio && ctx.studio->busy()) {
        banner = "Updating hair...";
    } else if (ui.toastTimer > 0.0f && ui.toastText[0] != '\0') {
        banner = ui.toastText;
    }
    if (banner && vm.vw > 240) {
        float yPos = float(ctx.fbHeight) - vm.totalBotH - 38.0f;
        float tw = std::min(float(vm.vw - 24), ImGui::CalcTextSize(banner).x + 24.0f);
        ImGui::SetNextWindowPos(ImVec2(float(vm.vx) + (float(vm.vw) - tw) * 0.5f, yPos), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(tw, 26.0f), ImGuiCond_Always);
        ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.07f, 0.09f, 0.12f, 0.86f));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 13.0f);
        if (ImGui::Begin("##FBArtistToast", nullptr,
                         ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs |
                         ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing)) {
            ImGui::TextColored(kColTextPrimary, "%s", banner);
        }
        ImGui::End();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor();
    }
}

static void drawStudioModals(CharacterCreatorContext& ctx, CharacterCreatorActions& act, CharacterCreatorUIState& ui) {
    ImVec2 center(float(ctx.fbWidth) * 0.5f, float(ctx.fbHeight) * 0.5f);

    if (ui.showCommandPalette) {
        ImGui::SetNextWindowPos(ImVec2(center.x, float(ctx.fbHeight) * 0.24f), ImGuiCond_Always, ImVec2(0.5f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(560.0f, 400.0f), ImGuiCond_Always);
        ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.095f, 0.106f, 0.129f, 0.98f));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 8.0f);
        if (ImGui::Begin("Command Palette (Ctrl+K)##FBCommandPalette", &ui.showCommandPalette,
                         ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse)) {
            if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
            ImGui::SetNextItemWidth(-1.0f);
            ImGui::InputTextWithHint("##cmdSearch", "Type a command, workspace, outfit, motion, or camera...", ui.commandSearch, sizeof(ui.commandSearch));
            ImGui::Separator();
            ImGui::BeginChild("##cmdList", ImVec2(-1.0f, -26.0f), false);
            // keyboard-driven palette (Up / Down / Enter), category chips instead of "[Tag]" text
            static int cmdSel = 0;
            static std::string cmdPrevSearch;
            if (cmdPrevSearch != ui.commandSearch) { cmdSel = 0; cmdPrevSearch = ui.commandSearch; }
            if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) ++cmdSel;
            if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) cmdSel = std::max(0, cmdSel - 1);
            const bool cmdEnter = ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter);
            int cmdIdx = 0;
            auto cmdItem = [&](const char* name, const char* tag, auto&& fn) {
                if (ui.commandSearch[0] && !containsCI(name, ui.commandSearch) && !containsCI(tag, ui.commandSearch)) return;
                const bool sel = cmdIdx++ == cmdSel;
                const ImVec2 p0 = ImGui::GetCursorScreenPos();
                const float rowW = ImGui::GetContentRegionAvail().x;
                const bool hit = ImGui::Selectable((std::string("##cmd_") + name).c_str(), sel, 0, ImVec2(rowW, 22.0f));
                if (sel) ImGui::SetScrollHereY(0.5f);
                ImDrawList* dl = ImGui::GetWindowDrawList();
                dl->AddText(ImVec2(p0.x + 8.0f, p0.y + 3.0f), ImGui::GetColorU32(kColTextPrimary), name);
                const ImVec2 ts = ImGui::CalcTextSize(tag);
                const ImVec2 c0(p0.x + rowW - ts.x - 18.0f, p0.y + 3.0f), c1(p0.x + rowW - 6.0f, p0.y + 19.0f);
                dl->AddRectFilled(c0, c1, ImGui::GetColorU32(kColAccentSoft), 8.0f);
                dl->AddText(ImVec2(c0.x + 6.0f, p0.y + 3.0f), ImGui::GetColorU32(kColAccentHover), tag);
                if (hit || (sel && cmdEnter)) {
                    fn();
                    ui.showCommandPalette = false;
                }
            };
            cmdItem("Photo to Character: build a head from 1-4 photos", "Photo", [&]() { if (!photo20::isOpen()) photo20::toggle(); });
            cmdItem("AI Assistant: open / start", "AI", [&]() { ui.showAIPanel = true; });
            cmdItem("Save Character", "File", [&]() { if (act.saveBundle) act.saveBundle(); });
            cmdItem("Capture Still (viewport)", "Render", [&]() { if (act.captureStill) act.captureStill(); else if (act.saveScreenshot) act.saveScreenshot(); });
            cmdItem("Open 2D Pattern Window", "Wardrobe", [&]() { pattern20W().open = true; ui.pendingWorkspace = 4; });
            cmdItem("Workspace: Wardrobe (Cloth & Patterns)", "Workspace", [&]() { ui.pendingWorkspace = 4; });
            cmdItem("Workspace: Character Sculpt", "Workspace", [&]() { ui.pendingWorkspace = 0; });
            cmdItem("Workspace: Hair & Physics", "Workspace", [&]() { ui.pendingWorkspace = 2; });
            cmdItem("Workspace: Rig & Pose", "Workspace", [&]() { ui.pendingWorkspace = 6; });
            cmdItem("Workspace: Animation", "Workspace", [&]() { ui.pendingWorkspace = 7; });
            if (ctx.body) {
                cmdItem("Toggle 3D Seam Highlighting", "Cloth", [&]() { ctx.body->show3DSeams = !ctx.body->show3DSeams; });
                cmdItem("Outfit: Blouse + Pleated Skirt", "Outfit", [&]() { ctx.body->applyOutfitPreset(1); });
                cmdItem("Outfit: Tee + Jeans", "Outfit", [&]() { ctx.body->applyOutfitPreset(2); });
                cmdItem("Outfit: School Uniform", "Outfit", [&]() { ctx.body->applyOutfitPreset(3); });
                cmdItem("Outfit: Tee + Shorts", "Outfit", [&]() { ctx.body->applyOutfitPreset(4); });
                cmdItem("Reset Cloth Drape", "Cloth", [&]() { ctx.body->resetClothDrape(); });
                cmdItem("Motion: Mandiya Dance (Play)", "Motion", [&]() {
                    for (size_t ci = 0; ci < ctx.body->motion.clips().size(); ++ci) {
                        if (ctx.body->motion.clips()[ci].name.find("Mandiya") != std::string::npos) {
                            ctx.body->motion.setClip(int(ci));
                            ctx.body->motion.playing = true;
                            break;
                        }
                    }
                });
                cmdItem("Motion: Still Pose (Stop)", "Motion", [&]() { ctx.body->motion.setClip(0); ctx.body->motion.playing = false; });
            }
            cmdItem("Display: Shaded Lit", "Viewport", [&]() { ui.displayMode = 0; });
            cmdItem("Display: Studio Clay", "Viewport", [&]() { ui.displayMode = 1; });
            cmdItem("Display: Wireframe", "Viewport", [&]() { ui.displayMode = 2; });
            cmdItem("Camera: Portrait 3/4", "Camera", [&]() { setStudioCameraView(ctx, 0); });
            cmdItem("Camera: Front", "Camera", [&]() { setStudioCameraView(ctx, 1); });
            cmdItem("Camera: Full Body", "Camera", [&]() { if (act.setBodyCamera) act.setBodyCamera(0); });
            cmdItem("Toggle Viewport Focus Mode (Tab)", "View", [&]() {
                bool showDocks = (!ui.showLeftDock && !ui.showRightDock);
                ui.showLeftDock = showDocks; ui.showRightDock = showDocks;
            });
            if (cmdSel >= cmdIdx) cmdSel = std::max(0, cmdIdx - 1);
            if (cmdIdx == 0) ImGui::TextColored(kColTextDisabled, "No matching command. Press Enter on an empty search to see all.");
            ImGui::EndChild();
            ImGui::TextColored(kColTextMuted, "Up/Down to choose   |   Enter to run   |   Esc to close");
            if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) ui.showCommandPalette = false;
        }
        ImGui::End();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor();
    }

    if (ui.showImportHeadModal) {
        ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSize(ImVec2(480.0f, 144.0f), ImGuiCond_Appearing);
        if (ImGui::Begin("Import Head Mesh (.obj)", &ui.showImportHeadModal, ImGuiWindowFlags_NoCollapse)) {
            ImGui::TextColored(kColTextMuted, "Path to Wavefront OBJ human head mesh (metre scale):");
            ImGui::SetNextItemWidth(-86.0f);
            ImGui::InputText("##objP", ui.customHeadPath, sizeof(ui.customHeadPath));
            ImGui::SameLine();
            if (ImGui::Button("Browse...##brObj", ImVec2(78.0f, 0.0f))) {
                ui.fileBrowserTarget = 3;
                ui.fileBrowserImagesOnly = false;
                if (ui.fileBrowserDir.empty()) ui.fileBrowserDir = fs::current_path().string();
                ui.showFileBrowser = true;
            }
            ImGui::Spacing();
            if (studioTabBtn("Import Head", true, ImVec2(120.0f, 26.0f), ctx.fontSemibold)) {
                if (act.importCustomHead && act.importCustomHead(ui.customHeadPath)) {
                    ui.showImportHeadModal = false;
                    gHistory.resetBaseline(ctx);
                    setStudioToast(ui, "Custom head mesh loaded");
                } else {
                    setStudioToast(ui, "Failed to load OBJ mesh");
                }
            }
            ImGui::SameLine();
            if (ImGui::Button("Cancel", ImVec2(90.0f, 26.0f))) ui.showImportHeadModal = false;
        }
        ImGui::End();
    }

    if (ui.showImportSkinModal) {
        ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSize(ImVec2(480.0f, 144.0f), ImGuiCond_Appearing);
        if (ImGui::Begin("Import Skin Texture", &ui.showImportSkinModal, ImGuiWindowFlags_NoCollapse)) {
            ImGui::TextColored(kColTextMuted, "Path to 2D skin albedo map (.png / .jpg):");
            ImGui::SetNextItemWidth(-86.0f);
            ImGui::InputText("##skP", ui.customSkinPath, sizeof(ui.customSkinPath));
            ImGui::SameLine();
            if (ImGui::Button("Browse...##brSk", ImVec2(78.0f, 0.0f))) {
                ui.fileBrowserTarget = 4;
                ui.fileBrowserImagesOnly = true;
                if (ui.fileBrowserDir.empty()) ui.fileBrowserDir = fs::current_path().string();
                ui.showFileBrowser = true;
            }
            ImGui::Spacing();
            if (studioTabBtn("Apply Texture", true, ImVec2(120.0f, 26.0f), ctx.fontSemibold)) {
                if (act.loadCustomSkinPath) act.loadCustomSkinPath(ui.customSkinPath);
                ui.showImportSkinModal = false;
                gHistory.pushIfChanged(ctx);
                setStudioToast(ui, "Skin texture applied");
            }
            ImGui::SameLine();
            if (ImGui::Button("Cancel", ImVec2(90.0f, 26.0f))) ui.showImportSkinModal = false;
        }
        ImGui::End();
    }

    if (ui.showPhotoModal) {
        ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        // height 0 = fit the content (the old fixed 286 px hid the status line and the Generate button); re-fit for a
        // couple of frames whenever a build result changes the content (ImGui measures content one frame late)
        if (ui.photoModalRefit > 0) {
            ImGui::SetNextWindowSize(ImVec2(std::max(530.0f, ui.photoDialogLayout.win[2]), 0.0f), ImGuiCond_Always);
            --ui.photoModalRefit;
        } else {
            ImGui::SetNextWindowSize(ImVec2(530.0f, 0.0f), ImGuiCond_Appearing);
        }
        ui.photoDialogLayout.drawn = false;
        if (ImGui::Begin("Build Human from Photo (Headshot)", &ui.showPhotoModal, ImGuiWindowFlags_NoCollapse)) {
            ImGui::TextColored(kColAccent, "Generate neutral 3D character mesh + de-lighted skin from real photo(s)");
            ImGui::TextColored(kColTextMuted, "Tip: You can also drag and drop a portrait image onto the 3D viewport.");
            ImGui::Spacing();

            auto pathRow = [&](const char* lbl, char* buf, size_t cap, int target) {
                ImGui::TextColored(kColTextPrimary, "%s", lbl);
                ImGui::SetNextItemWidth(-90.0f);
                ImGui::PushID(target);
                ImGui::InputText("##phPath", buf, cap);
                ImGui::SameLine();
                if (ImGui::Button("Browse...", ImVec2(82.0f, 0.0f))) {
                    ui.fileBrowserTarget = target;
                    ui.fileBrowserImagesOnly = true;
                    if (ui.fileBrowserDir.empty()) {
                        fs::path testDir = fs::current_path() / "test";
                        ui.fileBrowserDir = fs::exists(testDir) ? testDir.string() : fs::current_path().string();
                    }
                    ui.showFileBrowser = true;
                }
                ImGui::PopID();
            };

            pathRow("Front Portrait (Required):", ui.photoFrontPath, sizeof(ui.photoFrontPath), 0);
            pathRow("Left Side (Optional):", ui.photoLeftPath, sizeof(ui.photoLeftPath), 1);
            pathRow("Right Side (Optional):", ui.photoRightPath, sizeof(ui.photoRightPath), 2);
            pathRow("Back of the Head (Optional):", ui.photoBackPath, sizeof(ui.photoBackPath), 5);
            ImGui::PushStyleColor(ImGuiCol_Text, kColTextMuted);
            ImGui::TextWrapped("Best likeness: the face turned halfway (about 45\xC2\xB0) in both side photos, one to each side, with the same "
                               "expression, light and camera as the front. The face shape can then be measured from the skin itself. Full profiles also help: with them and a photo from behind, the hair and the ears are measured from all sides.");
            ImGui::PopStyleColor();
            ImGui::Spacing();

            ImGui::TextColored(kColTextPrimary, "Gender Prior:");
            ImGui::SameLine();
            ImGui::RadioButton("Auto",   &ui.photoGenderMode, 0); ImGui::SameLine();
            ImGui::RadioButton("Female", &ui.photoGenderMode, 1); ImGui::SameLine();
            ImGui::RadioButton("Male",   &ui.photoGenderMode, 2);
            ImGui::Spacing();

            auto& lay = ui.photoDialogLayout;
            auto rect = [](float* r) {
                const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
                r[0] = a.x; r[1] = a.y; r[2] = b.x - a.x; r[3] = b.y - a.y;
            };
            lay.headline[0] = lay.headline[1] = lay.headline[2] = lay.headline[3] = 0.0f;
            lay.detail[0] = lay.detail[1] = lay.detail[2] = lay.detail[3] = 0.0f;
            lay.detailScrollMaxY = lay.detailContentH = 0.0f;
            lay.detailLines = 0;
            if (!ui.photoStatusMsg.empty()) {   // headline: one short sentence; the reasons go in the details box
                ImGui::PushStyleColor(ImGuiCol_Text, (ui.photoBusy || ui.photoStatusError) ? kColWarn : kColGood);
                ImGui::TextWrapped("%s", ui.photoStatusMsg.c_str());
                ImGui::PopStyleColor();
                rect(lay.headline);
            }
            if (!ui.photoBusy && !ui.photoStatusDetail.empty()) {
                // compact details box: wrapped lines, at most ~6 lines tall, scrolls beyond that; never clipped sideways
                const ImGuiStyle& st = ImGui::GetStyle();
                const float wrapW = ImGui::GetContentRegionAvail().x - 2.0f * st.WindowPadding.x - st.ScrollbarSize;
                float contentH = 0.0f;
                for (const auto& line : ui.photoStatusDetail)
                    contentH += ImGui::CalcTextSize(line.c_str(), nullptr, false, wrapW).y + st.ItemSpacing.y;
                // up to ~10 lines (a typical two-profile result fits whole), never more than 35 % of the editor height
                const float maxH = std::min(ImGui::GetTextLineHeightWithSpacing() * 10.5f + 2.0f * st.WindowPadding.y,
                                            ImGui::GetMainViewport()->Size.y * 0.35f);
                const float boxH = std::min(contentH + 2.0f * st.WindowPadding.y, maxH);
                ImGui::BeginChild("##photoStatusDetail", ImVec2(0.0f, boxH), ImGuiChildFlags_Borders);
                ImGui::PushTextWrapPos(0.0f);
                for (const auto& line : ui.photoStatusDetail) {
                    const bool head = !line.empty() && line[0] != ' ';
                    if (head) ImGui::TextUnformatted(line.c_str());
                    else ImGui::TextColored(kColTextMuted, "%s", line.c_str());
                }
                ImGui::PopTextWrapPos();
                lay.detailScrollMaxY = ImGui::GetScrollMaxY();
                lay.detailContentH = contentH;
                lay.detailLines = int(ui.photoStatusDetail.size());
                ImGui::EndChild();
                rect(lay.detail);
                if (ImGui::SmallButton("Copy details")) {
                    ImGui::SetClipboardText(ui.photoStatusFull.c_str());
                    setStudioToast(ui, "Photo build details copied");
                }
                ImGui::Spacing();
            }
            if (ui.photoBusy) ImGui::BeginDisabled();
            const bool genClicked = studioTabBtn(ui.photoBusy ? "Reconstructing 3D Human..." : "Generate 3D Human", true, ImVec2(180.0f, 28.0f), ctx.fontSemibold);
            rect(lay.generate);
            if (genClicked) {
                if (act.launchPhotoTo3D && ui.photoFrontPath[0] != '\0') {
                    act.launchPhotoTo3D(ui.photoFrontPath, ui.photoLeftPath, ui.photoRightPath, ui.photoGenderMode);
                } else {
                    setStudioToast(ui, "Please select a front portrait image first");
                }
            }
            if (ui.photoBusy) ImGui::EndDisabled();
            ImGui::SameLine();
            if (studioTabBtn("Refine Face (68-Pt)...", ui.showRefineFace, ImVec2(165.0f, 28.0f), ctx.fontSemibold)) {
                if (ui.hasRefineLandmarks) {
                    ui.showRefineFace = true;
                } else if (act.detectPhotoLandmarks && ui.photoFrontPath[0] != '\0') {
                    act.detectPhotoLandmarks(ui.photoFrontPath);
                } else {
                    setStudioToast(ui, "Please select a front portrait image first");
                }
            }
            ImGui::SameLine();
            if (ImGui::Button("Close", ImVec2(78.0f, 28.0f))) ui.showPhotoModal = false;
            const ImVec2 wp = ImGui::GetWindowPos(), ws = ImGui::GetWindowSize();
            lay.win[0] = wp.x; lay.win[1] = wp.y; lay.win[2] = ws.x; lay.win[3] = ws.y;
            lay.winScrollMaxY = ImGui::GetScrollMaxY();
            lay.drawn = true;
        }
        ImGui::End();
    }

    if (ui.showFileBrowser) {
        ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSize(ImVec2(540.0f, 380.0f), ImGuiCond_Appearing);
        if (ImGui::Begin(ui.fileBrowserImagesOnly ? "Select Image File" : "Select Mesh (.obj) File",
                         &ui.showFileBrowser, ImGuiWindowFlags_NoCollapse)) {
            if (ui.fileBrowserDir.empty()) ui.fileBrowserDir = fs::current_path().string();
            if (ImGui::Button("Up ..")) {
                fs::path p(ui.fileBrowserDir);
                if (p.has_parent_path()) ui.fileBrowserDir = p.parent_path().string();
            }
            ImGui::SameLine();
            if (ImGui::Button("Project")) ui.fileBrowserDir = fs::current_path().string();
            ImGui::SameLine();
            if (ImGui::Button("Samples (test/)")) {
                fs::path td = fs::current_path() / "test";
                if (fs::exists(td)) ui.fileBrowserDir = td.string();
            }
            ImGui::SameLine();
#ifdef _WIN32
            if (const char* hm = std::getenv("USERPROFILE")) {
#else
            if (const char* hm = std::getenv("HOME")) {
#endif
                if (ImGui::Button("Home")) ui.fileBrowserDir = hm;
            }
            ImGui::TextColored(kColTextMuted, "%s", ui.fileBrowserDir.c_str());

            auto assignTarget = [&](const std::string& pStr) {
                char* dst = nullptr;
                size_t cap = 0;
                if (ui.fileBrowserTarget == 0) { dst = ui.photoFrontPath; cap = sizeof(ui.photoFrontPath); }
                else if (ui.fileBrowserTarget == 1) { dst = ui.photoLeftPath; cap = sizeof(ui.photoLeftPath); }
                else if (ui.fileBrowserTarget == 2) { dst = ui.photoRightPath; cap = sizeof(ui.photoRightPath); }
                else if (ui.fileBrowserTarget == 3) { dst = ui.customHeadPath; cap = sizeof(ui.customHeadPath); }
                else if (ui.fileBrowserTarget == 4) { dst = ui.customSkinPath; cap = sizeof(ui.customSkinPath); }
                else if (ui.fileBrowserTarget == 5) { dst = ui.photoBackPath; cap = sizeof(ui.photoBackPath); }
                if (dst && cap > 0) std::snprintf(dst, cap, "%s", pStr.c_str());
                ui.showFileBrowser = false;
            };

            ImGui::BeginChild("##FBFileList", ImVec2(-1.0f, -34.0f), true);
            std::vector<fs::path> dirs, files;
            std::error_code ec;
            for (const auto& entry : fs::directory_iterator(ui.fileBrowserDir, fs::directory_options::skip_permission_denied, ec)) {
                std::string fn = entry.path().filename().string();
                if (!fn.empty() && fn[0] == '.') continue;
                if (entry.is_directory(ec)) dirs.push_back(entry.path());
                else if (entry.is_regular_file(ec)) {
                    std::string ext = entry.path().extension().string();
                    for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                    bool match = ui.fileBrowserImagesOnly
                        ? (ext == ".jpg" || ext == ".jpeg" || ext == ".png" || ext == ".bmp")
                        : (ext == ".obj");
                    if (match) files.push_back(entry.path());
                }
            }
            std::sort(dirs.begin(), dirs.end());
            std::sort(files.begin(), files.end());
            for (const auto& d : dirs) {
                std::string lbl = "[DIR] " + d.filename().string();
                if (ImGui::Selectable(lbl.c_str(), false, ImGuiSelectableFlags_AllowDoubleClick)) {
                    ui.fileBrowserDir = d.string();
                }
            }
            for (const auto& f : files) {
                std::string lbl = "  " + f.filename().string();
                if (ImGui::Selectable(lbl.c_str(), false, ImGuiSelectableFlags_AllowDoubleClick)) {
                    assignTarget(f.string());
                }
            }
            ImGui::EndChild();
            if (ImGui::Button("Cancel", ImVec2(90.0f, 24.0f))) ui.showFileBrowser = false;
        }
        ImGui::End();
    }

    if (ui.showSaveLoadModal) {
        ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSize(ImVec2(430.0f, 136.0f), ImGuiCond_Appearing);
        if (ImGui::Begin("Character Bundle", &ui.showSaveLoadModal, ImGuiWindowFlags_NoCollapse)) {
            ImGui::TextColored(kColTextMuted, "Character project directory:");
            ImGui::SetNextItemWidth(-1.0f);
            ImGui::InputText("##bP", ui.bundleDir, sizeof(ui.bundleDir));
            uiProbeNote("Bundle directory");
            ImGui::Spacing();
            if (studioTabBtn("Open", true, ImVec2(96.0f, 26.0f), ctx.fontSemibold) && act.loadBundle) {
                act.loadBundle();
                gHistory.resetBaseline(ctx);
                ui.showSaveLoadModal = false;
                setStudioToast(ui, "Character loaded");
            }
            ImGui::SameLine();
            if (ImGui::Button("Save", ImVec2(96.0f, 26.0f)) && act.saveBundle) {
                gHistory.setCompare(false, ctx, act);
                ui.compareOriginal = false;
                if (ctx.dirtyGeometry && act.syncCollider) act.syncCollider();
                act.saveBundle();
                ui.showSaveLoadModal = false;
                setStudioToast(ui, "Character saved");
            }
            ImGui::SameLine();
            if (ImGui::Button("Cancel", ImVec2(90.0f, 26.0f))) ui.showSaveLoadModal = false;
        }
        ImGui::End();
    }

    if (ui.showSavePartModal) {
        ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSize(ImVec2(400.0f, 168.0f), ImGuiCond_Appearing);
        if (ImGui::Begin("Save Custom Part Asset", &ui.showSavePartModal, ImGuiWindowFlags_NoCollapse)) {
            static const char* kKinds[11] = {"hair", "eye", "ear", "eyebrows", "nose", "lips", "teeth", "skin", "body", "garment", "head"};
            int ki = 0;
            for (int i = 0; i < 11; ++i) if (ui.pendingSavePartKind == kKinds[i]) ki = i;
            ImGui::TextColored(kColTextMuted, "Target rig: %s", targetModelForKind(kKinds[ki]).c_str());
            ImGui::SetNextItemWidth(-1.0f);
            if (ImGui::Combo("Part Kind", &ki, kKinds, 11)) ui.pendingSavePartKind = kKinds[ki];
            ImGui::SetNextItemWidth(-1.0f);
            ImGui::InputTextWithHint("##partName", "Asset name (e.g. Studio Emerald Eye)", ui.newPartName, sizeof(ui.newPartName));
            ImGui::Spacing();
            if (studioTabBtn("Save to Library", true, ImVec2(140.0f, 26.0f), ctx.fontSemibold)) {
                if (ctx.partLibrary) {
                    const std::string nm = *ui.newPartName ? std::string(ui.newPartName) : (std::string("Custom ") + kKinds[ki]);
                    CustomPartAsset asset = captureCustomPartAsset(kKinds[ki], nm, ctx);
                    if (ctx.partLibrary->saveAsset(asset)) {
                        setStudioToast(ui, (std::string("Saved part: ") + asset.name).c_str());
                        ui.showSavePartModal = false;
                    } else {
                        setStudioToast(ui, "Failed to save custom part");
                    }
                }
            }
            ImGui::SameLine();
            if (ImGui::Button("Cancel", ImVec2(90.0f, 26.0f))) ui.showSavePartModal = false;
        }
        ImGui::End();
    }

    // --- Floating HD Face Control Panel (iClone 8 / CC5 Style Interactive 2D Board) ---
    if (ui.showHDFaceControl && ctx.expr) {
        const ViewportMetrics vmH = computeViewportMetrics(ctx.fbWidth, ctx.fbHeight, ui);
        float panelW = std::min(430.0f, std::max(330.0f, float(vmH.vw) * 0.56f));
        float panelH = std::min(510.0f, float(vmH.panelH) - 16.0f);
        ImGui::SetNextWindowPos(ImVec2(float(vmH.vx + vmH.vw) - panelW - 8.0f, vmH.topH + 8.0f), ImGuiCond_Appearing);
        ImGui::SetNextWindowSize(ImVec2(panelW, panelH), ImGuiCond_Appearing);
        if (ImGui::Begin("HD Face Control", &ui.showHDFaceControl, ImGuiWindowFlags_NoCollapse)) {
            bool boardCommit = false;
            if (studioSlider("Expressiveness", &ctx.expr->expressiveness, 0.0f, 1.5f, 1.0f, "%.2f", nullptr, ctx.fontMono)) {
                ctx.dirtyGeometry = true;
            }
            if (ImGui::IsItemDeactivatedAfterEdit()) boardCommit = true;
            ImGui::Checkbox("Mirror Symmetry", &ui.muscleSymmetry);
            drawHDFaceControlBoard(ctx, act, ui, false, boardCommit);
            if (boardCommit) gHistory.pushIfChanged(ctx);
        }
        ImGui::End();
    }

    // --- Floating ActorMIXER Panel (CC5 6-Slot Radial Head & Feature Blender) ---
    if (ui.showActorMixer && ctx.expr && ctx.nose) {
        const ViewportMetrics vmM = computeViewportMetrics(ctx.fbWidth, ctx.fbHeight, ui);
        float mixW = std::min(395.0f, std::max(320.0f, float(vmM.vw) * 0.52f));
        float mixH = std::min(550.0f, float(vmM.panelH) - 16.0f);
        ImGui::SetNextWindowPos(ImVec2(float(vmM.vx) + 8.0f, vmM.topH + 8.0f), ImGuiCond_Appearing);
        ImGui::SetNextWindowSize(ImVec2(mixW, mixH), ImGuiCond_Appearing);
        if (ImGui::Begin("ActorMIXER Studio", &ui.showActorMixer, ImGuiWindowFlags_NoCollapse)) {
            static constexpr const char* kMaskLabels[7] = {"Full", "Skull", "Eyes", "Nose", "Mouth", "Ears", "Cheek"};
            float aw = ImGui::GetContentRegionAvail().x;
            float mw = std::floor((aw - 18.0f) / 7.0f);
            for (int m = 0; m < 7; ++m) {
                if (m > 0) ImGui::SameLine(0.0f, 3.0f);
                if (studioTabBtn(kMaskLabels[m], ui.mixerFeatureMask == m, ImVec2(mw, 22.0f), ctx.fontSemibold)) {
                    ui.mixerFeatureMask = m;
                }
            }

            ImGui::Spacing();
            static constexpr const char* kWheelNames[3] = {"Universal", "Male", "Female"};
            ImGui::SetNextItemWidth(116.0f);
            if (ImGui::Combo("Wheel##mxW", &ui.mixerWheelPreset, kWheelNames, 3)) {
                const auto& pk = kMixerWheelPacks[size_t(std::clamp(ui.mixerWheelPreset, 0, 2))];
                for (int i = 0; i < 6; ++i) ui.mixerSlots[i] = pk[size_t(i)];
            }
            ImGui::SameLine();
            ImGui::Checkbox("Skin##mxSk", &ui.mixerBlendSkin);
            ImGui::SameLine();
            if (ImGui::Button("Rand##mxRn")) {
                float ang = float(ctx.frameCount % 360) * 0.0174533f;
                float rad = 0.35f + 0.55f * std::abs(std::sin(float(ctx.frameCount) * 0.37f));
                ui.mixerX = std::cos(ang) * rad;
                ui.mixerY = std::sin(ang) * rad;
                if (!ctx.expr->sculpt.useParametricBase && act.startFromScratch) act.startFromScratch(-1);
                applyMixerBlend(ui.mixerSlots, ui.mixerX, ui.mixerY, ui.mixerFeatureMask, ui.mixerBlendSkin,
                                *ctx.expr, *ctx.nose, ctx.skin);
                ctx.dirtyGeometry = true;
                gHistory.pushIfChanged(ctx);
            }
            ImGui::SameLine();
            if (ImGui::Button("Reset##mxRs")) {
                ui.mixerX = 0.0f;
                ui.mixerY = 0.0f;
                if (!ctx.expr->sculpt.useParametricBase && act.startFromScratch) act.startFromScratch(-1);
                applyMixerBlend(ui.mixerSlots, 0.0f, 0.0f, ui.mixerFeatureMask, ui.mixerBlendSkin,
                                *ctx.expr, *ctx.nose, ctx.skin);
                ctx.dirtyGeometry = true;
                gHistory.pushIfChanged(ctx);
            }

            // Interactive Radial Blending Wheel
            const float wheelSize = std::min(aw, ImGui::GetContentRegionAvail().y - 34.0f);
            ImVec2 wp0 = ImGui::GetCursorScreenPos();
            ImVec2 wc(wp0.x + aw * 0.5f, wp0.y + wheelSize * 0.5f);
            const float ringR = std::max(72.0f, wheelSize * 0.34f);

            ImDrawList* dl = ImGui::GetWindowDrawList();
            dl->AddRectFilled(wp0, ImVec2(wp0.x + aw, wp0.y + wheelSize), IM_COL32(14, 17, 23, 255), 6.0f);
            dl->AddRect(wp0, ImVec2(wp0.x + aw, wp0.y + wheelSize), kU32Border, 6.0f);
            dl->AddCircle(wc, ringR, IM_COL32(82, 96, 122, 170), 48, 1.5f);
            dl->AddCircle(wc, ringR * 0.58f, IM_COL32(62, 74, 96, 110), 40, 1.0f);

            float weights[6]{};
            computeMixerWeights(ui.mixerX, ui.mixerY, weights);
            constexpr float kPi = 3.14159265359f;

            // Draw spokes & 6 clickable outer clay head nodes
            const float nodeR = std::max(24.0f, std::min(34.0f, ringR * 0.28f));
            for (int i = 0; i < 6; ++i) {
                float ang = float(i) * (kPi / 3.0f) - kPi * 0.5f;
                ImVec2 np(wc.x + std::cos(ang) * ringR, wc.y + std::sin(ang) * ringR);
                dl->AddLine(wc, np, IM_COL32(95, 112, 140, 130), 1.3f);

                int archIdx = std::clamp(ui.mixerSlots[i], 0, int(kMixerArchetypes.size()) - 1);
                const auto& arch = kMixerArchetypes[size_t(archIdx)];
                GLuint tId = gThumbCache.loadRel(ui.thumbsDir, arch.thumb);

                ImVec2 nr0(np.x - nodeR, np.y - nodeR), nr1(np.x + nodeR, np.y + nodeR);
                if (tId != 0) {
                    dl->AddImageRounded((ImTextureID)(intptr_t)tId, nr0, nr1, ImVec2(0, 0), ImVec2(1, 1),
                                        IM_COL32_WHITE, nodeR);
                } else {
                    dl->AddCircleFilled(np, nodeR, kU32Surface, 32);
                }
                bool dom = (weights[i] > 0.24f);
                dl->AddCircle(np, nodeR, dom ? IM_COL32(56, 189, 248, 255) : IM_COL32(130, 145, 170, 210), 32, dom ? 2.2f : 1.3f);

                // Weight & short name pill under node
                char nbuf[32];
                std::snprintf(nbuf, sizeof(nbuf), "%s %.0f%%", arch.name, weights[i] * 100.0f);
                float tw = ImGui::CalcTextSize(nbuf).x;
                dl->AddText(ImVec2(np.x - tw * 0.5f, np.y + nodeR + 2.0f),
                            dom ? IM_COL32(229, 231, 235, 255) : IM_COL32(148, 163, 184, 215), nbuf);

                ImGui::SetCursorScreenPos(nr0);
                ImGui::PushID(1200 + i);
                if (ImGui::InvisibleButton("##mxSlot", ImVec2(nodeR * 2.0f, nodeR * 2.0f))) {
                    // Clicking an outer head circle pulls mix toward it (Shift+Click cycles slot archetype)
                    if (ImGui::GetIO().KeyShift) {
                        ui.mixerSlots[i] = (ui.mixerSlots[i] + 1) % int(kMixerArchetypes.size());
                    } else {
                        ui.mixerX = std::cos(ang) * 0.88f;
                        ui.mixerY = std::sin(ang) * 0.88f;
                        if (!ctx.expr->sculpt.useParametricBase && act.startFromScratch) act.startFromScratch(-1);
                        applyMixerBlend(ui.mixerSlots, ui.mixerX, ui.mixerY, ui.mixerFeatureMask, ui.mixerBlendSkin,
                                        *ctx.expr, *ctx.nose, ctx.skin);
                        ctx.dirtyGeometry = true;
                        gHistory.pushIfChanged(ctx);
                    }
                }
                if (ImGui::IsItemHovered()) {
                    ImGui::SetTooltip("%s (%.0f%%) - Click to blend toward, Shift+Click to change slot", arch.name, weights[i] * 100.0f);
                }
                ImGui::PopID();
            }

            // Center draggable mixing puck
            const float puckRadius = ringR * 0.72f;
            ImGui::SetCursorScreenPos(ImVec2(wc.x - puckRadius, wc.y - puckRadius));
            ImGui::InvisibleButton("##mxPad", ImVec2(puckRadius * 2.0f, puckRadius * 2.0f));
            if (ImGui::IsItemActive() && (ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0.2f) || ImGui::IsMouseClicked(ImGuiMouseButton_Left))) {
                ImVec2 mp = ImGui::GetIO().MousePos;
                float nx = (mp.x - wc.x) / ringR;
                float ny = (mp.y - wc.y) / ringR;
                float len = std::hypot(nx, ny);
                if (len > 1.0f) { nx /= len; ny /= len; }
                ui.mixerX = nx;
                ui.mixerY = ny;
                if (!ctx.expr->sculpt.useParametricBase && act.startFromScratch) act.startFromScratch(-1);
                applyMixerBlend(ui.mixerSlots, ui.mixerX, ui.mixerY, ui.mixerFeatureMask, ui.mixerBlendSkin,
                                *ctx.expr, *ctx.nose, ctx.skin);
                ctx.dirtyGeometry = true;
            }
            if (ImGui::IsItemDeactivatedAfterEdit()) {
                if (act.syncCollider) act.syncCollider();
                gHistory.pushIfChanged(ctx);
            }

            // Neutral base icon ring + active cyan puck dot
            dl->AddCircleFilled(wc, 16.0f, IM_COL32(33, 39, 51, 225), 24);
            dl->AddCircle(wc, 16.0f, IM_COL32(95, 112, 140, 200), 24, 1.2f);
            ImVec2 puckPos(wc.x + ui.mixerX * ringR, wc.y + ui.mixerY * ringR);
            dl->AddLine(wc, puckPos, IM_COL32(56, 189, 248, 190), 2.0f);
            dl->AddCircleFilled(puckPos, 7.5f, IM_COL32(56, 189, 248, 255), 20);
            dl->AddCircle(puckPos, 9.5f, IM_COL32(255, 255, 255, 200), 20, 1.2f);

            ImGui::SetCursorScreenPos(ImVec2(wp0.x, wp0.y + wheelSize + 4.0f));
            ImGui::TextColored(kColTextMuted, "Drag puck to mix heads (%s). Shift+Click node to swap.", kMaskLabels[ui.mixerFeatureMask]);
        }
        ImGui::End();
    }

    drawPhotoWorkspace(ctx, act, ui);   // multi-view photo alignment / segmentation
    drawPatternWindow(ctx, computeViewportMetrics(ctx.fbWidth, ctx.fbHeight, ui)); // CLO-style 2D Pattern Window

    // --- Floating Refine Face Window (Headshot 2/3 Style 68-Point Landmark Refiner) ---
    if (ui.showRefineFace) {
        const ViewportMetrics vmR = computeViewportMetrics(ctx.fbWidth, ctx.fbHeight, ui);
        float rfW = std::min(510.0f, std::max(380.0f, float(vmR.vw) * 0.66f));
        float rfH = std::min(585.0f, float(vmR.panelH) - 12.0f);
        ImGui::SetNextWindowPos(ImVec2(float(vmR.vx) + 12.0f, vmR.topH + 6.0f), ImGuiCond_Appearing);
        ImGui::SetNextWindowSize(ImVec2(rfW, rfH), ImGuiCond_Appearing);
        if (ImGui::Begin("Refine Face", &ui.showRefineFace, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoScrollbar)) {
            const float availW = ImGui::GetContentRegionAvail().x;
            static constexpr const char* kPartNames[5] = {"All", "Contour", "Eyes", "Nose", "Mouth"};
            ImGui::TextColored(kColTextMuted, "Part:");
            ImGui::SameLine();
            for (int p = 0; p < 5; ++p) {
                if (p > 0) ImGui::SameLine(0.0f, 3.0f);
                if (studioTabBtn(kPartNames[p], ui.refinePart == p, ImVec2(54.0f, 22.0f), ctx.fontSemibold)) {
                    ui.refinePart = p;
                    ui.refineZoom = 1.0f;
                    ui.refinePanX = 0.0f;
                    ui.refinePanY = 0.0f;
                }
            }
            ImGui::SameLine(0.0f, 8.0f);
            ImGui::Checkbox("Sym", &ui.refineSymmetry);

            // Compact Toolbar: Zoom, Mirror L<->R, Reset, Point Size, Opacity
            if (ImGui::Button("-##rfZm", ImVec2(24.0f, 20.0f))) ui.refineZoom = std::max(0.5f, ui.refineZoom * 0.85f);
            ImGui::SameLine(0.0f, 3.0f);
            if (ImGui::Button("+##rfZp", ImVec2(24.0f, 20.0f))) ui.refineZoom = std::min(4.0f, ui.refineZoom * 1.18f);
            ImGui::SameLine(0.0f, 3.0f);
            if (ImGui::Button("Fit##rfFit", ImVec2(34.0f, 20.0f))) {
                ui.refineZoom = 1.0f; ui.refinePanX = 0.0f; ui.refinePanY = 0.0f;
            }
            ImGui::SameLine(0.0f, 6.0f);
            auto mirrorLR = [&](bool leftToRight) {
                if (!ui.hasRefineLandmarks) return;
                float midX = 0.5f * (ui.refineLmk[27][0] + ui.refineLmk[33][0]);
                for (int i = 0; i < 68; ++i) {
                    int m = kIbug68Info[size_t(i)].mirrorIdx;
                    if (m == i) continue;
                    bool isLeftPt = (ui.refineLmk[i][0] > midX);
                    if ((leftToRight && isLeftPt) || (!leftToRight && !isLeftPt)) {
                        ui.refineLmk[m][0] = 2.0f * midX - ui.refineLmk[i][0];
                        ui.refineLmk[m][1] = ui.refineLmk[i][1];
                    }
                }
            };
            if (ImGui::Button("L->R##rfLR", ImVec2(40.0f, 20.0f))) mirrorLR(true);
            ImGui::SameLine(0.0f, 3.0f);
            if (ImGui::Button("R->L##rfRL", ImVec2(40.0f, 20.0f))) mirrorLR(false);
            ImGui::SameLine(0.0f, 6.0f);
            if (ImGui::Button("Reset##rfRs", ImVec2(46.0f, 20.0f))) {
                for (int i = 0; i < 68; ++i) {
                    ui.refineLmk[i][0] = ui.refineLmkOrig[i][0];
                    ui.refineLmk[i][1] = ui.refineLmkOrig[i][1];
                }
            }
            ImGui::SameLine(0.0f, 8.0f);
            ImGui::SetNextItemWidth(74.0f);
            ImGui::SliderFloat("##rfSz", &ui.refinePointSize, 3.0f, 9.0f, "Size %.0f");
            ImGui::SameLine(0.0f, 6.0f);
            ImGui::SetNextItemWidth(74.0f);
            ImGui::SliderFloat("##rfOp", &ui.refineOpacity, 0.2f, 1.0f, "Opac %.1f");

            const char* ptDesc = (ui.refineActivePt >= 0 && ui.refineActivePt < 68)
                ? kIbug68Info[size_t(ui.refineActivePt)].desc
                : "Drag any green point on the face photo to adjust landmark fit";
            ImGui::TextColored(kColAccent, "(i) %s", ptDesc);

            // Photo Canvas
            const float footerBtnH = 56.0f;
            const float canvasH = std::max(210.0f, ImGui::GetContentRegionAvail().y - footerBtnH - 6.0f);
            ImVec2 cp0 = ImGui::GetCursorScreenPos();
            ImVec2 cp1(cp0.x + availW, cp0.y + canvasH);
            ImGui::InvisibleButton("##rfCanvas", ImVec2(availW, canvasH));
            bool cHov = ImGui::IsItemHovered();
            ImDrawList* dl = ImGui::GetWindowDrawList();
            dl->PushClipRect(cp0, cp1, true);
            dl->AddRectFilled(cp0, cp1, IM_COL32(14, 17, 23, 255));

            if (ui.hasRefineLandmarks && ui.refineImgW > 0 && ui.refineImgH > 0) {
                // Zoom via mouse wheel & pan via right mouse button drag
                if (cHov) {
                    float wh = ImGui::GetIO().MouseWheel;
                    if (std::abs(wh) > 1e-3f) {
                        ui.refineZoom = std::clamp(ui.refineZoom * (wh > 0 ? 1.12f : 0.89f), 0.5f, 5.0f);
                    }
                    if (ImGui::IsMouseDragging(ImGuiMouseButton_Right, 0.5f)) {
                        ImVec2 d = ImGui::GetIO().MouseDelta;
                        ui.refinePanX += d.x;
                        ui.refinePanY += d.y;
                    }
                }

                // Determine bounding box in image pixels for active part
                float minX = 1e9f, minY = 1e9f, maxX = -1e9f, maxY = -1e9f;
                int matched = 0;
                for (int i = 0; i < 68; ++i) {
                    if (ui.refinePart == 0 || kIbug68Info[size_t(i)].part == ui.refinePart) {
                        minX = std::min(minX, ui.refineLmk[i][0]);
                        minY = std::min(minY, ui.refineLmk[i][1]);
                        maxX = std::max(maxX, ui.refineLmk[i][0]);
                        maxY = std::max(maxY, ui.refineLmk[i][1]);
                        matched++;
                    }
                }
                if (matched == 0) { minX = 0; minY = 0; maxX = float(ui.refineImgW); maxY = float(ui.refineImgH); }
                float bw = std::max(40.0f, maxX - minX);
                float bh = std::max(40.0f, maxY - minY);
                float pad = (ui.refinePart == 0) ? 0.34f : 0.52f;
                minX -= bw * pad; maxX += bw * pad;
                minY -= bh * pad; maxY += bh * pad;
                float fitScale = std::min(availW / (maxX - minX), canvasH / (maxY - minY)) * ui.refineZoom;
                float imgMidX = 0.5f * (minX + maxX);
                float imgMidY = 0.5f * (minY + maxY);
                float canMidX = 0.5f * (cp0.x + cp1.x) + ui.refinePanX;
                float canMidY = 0.5f * (cp0.y + cp1.y) + ui.refinePanY;
                auto toScreen = [&](float ix, float iy) -> ImVec2 {
                    return ImVec2(canMidX + (ix - imgMidX) * fitScale, canMidY + (iy - imgMidY) * fitScale);
                };
                auto toImage = [&](ImVec2 sp) -> ImVec2 {
                    return ImVec2(imgMidX + (sp.x - canMidX) / fitScale, imgMidY + (sp.y - canMidY) / fitScale);
                };

                if (ui.refinePhotoTex != 0) {
                    ImVec2 im0 = toScreen(0.0f, 0.0f);
                    ImVec2 im1 = toScreen(float(ui.refineImgW), float(ui.refineImgH));
                    dl->AddImage((ImTextureID)(intptr_t)ui.refinePhotoTex, im0, im1, ImVec2(0, 1), ImVec2(1, 0));
                }

                // Draw green landmark contour chains
                const int alphaL = int(std::round(ui.refineOpacity * 245.0f));
                const ImU32 lineCol = IM_COL32(72, 232, 92, alphaL);
                auto drawChain = [&](const int* ids, int n, bool closed) {
                    if (n < 2) return;
                    for (int k = 0; k < (closed ? n : n - 1); ++k) {
                        int a = ids[k];
                        int b = ids[(k + 1) % n];
                        dl->AddLine(toScreen(ui.refineLmk[a][0], ui.refineLmk[a][1]),
                                    toScreen(ui.refineLmk[b][0], ui.refineLmk[b][1]), lineCol, 1.7f);
                    }
                };
                static const int cJaw[17]  = {0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16};
                static const int cBrR[5]   = {17,18,19,20,21};
                static const int cBrL[5]   = {22,23,24,25,26};
                static const int cNsB[4]   = {27,28,29,30};
                static const int cNsW[6]   = {29,31,32,33,34,35};
                static const int cEyeR[6]  = {36,37,38,39,40,41};
                static const int cEyeL[6]  = {42,43,44,45,46,47};
                static const int cLipO[12] = {48,49,50,51,52,53,54,55,56,57,58,59};
                static const int cLipI[8]  = {60,61,62,63,64,65,66,67};
                drawChain(cJaw, 17, false);
                drawChain(cBrR, 5, false); drawChain(cBrL, 5, false);
                drawChain(cNsB, 4, false); drawChain(cNsW, 6, false);
                dl->AddLine(toScreen(ui.refineLmk[29][0], ui.refineLmk[29][1]),
                            toScreen(ui.refineLmk[35][0], ui.refineLmk[35][1]), lineCol, 1.4f);
                drawChain(cEyeR, 6, true); drawChain(cEyeL, 6, true);
                drawChain(cLipO, 12, true); drawChain(cLipI, 8, true);

                // Interaction: pick & drag nearest landmark point
                const ImVec2 mouse = ImGui::GetIO().MousePos;
                int hoverPt = -1;
                float bestDist = 14.0f;
                for (int i = 0; i < 68; ++i) {
                    if (ui.refinePart != 0 && kIbug68Info[size_t(i)].part != ui.refinePart) continue;
                    ImVec2 sp = toScreen(ui.refineLmk[i][0], ui.refineLmk[i][1]);
                    float d = std::hypot(sp.x - mouse.x, sp.y - mouse.y);
                    if (d < bestDist) { bestDist = d; hoverPt = i; }
                }
                if (cHov && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && hoverPt >= 0) {
                    ui.refineActivePt = hoverPt;
                }
                if (ui.refineActivePt >= 0 && ui.refineActivePt < 68 && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                    if (ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0.2f)) {
                        ImVec2 np = toImage(mouse);
                        float oldX = ui.refineLmk[ui.refineActivePt][0];
                        float oldY = ui.refineLmk[ui.refineActivePt][1];
                        float nx = std::clamp(np.x, 0.0f, float(ui.refineImgW));
                        float ny = std::clamp(np.y, 0.0f, float(ui.refineImgH));
                        float ddx = nx - oldX, ddy = ny - oldY;
                        ui.refineLmk[ui.refineActivePt][0] = nx;
                        ui.refineLmk[ui.refineActivePt][1] = ny;
                        if (ui.refineSymmetry) {
                            int mir = kIbug68Info[size_t(ui.refineActivePt)].mirrorIdx;
                            if (mir != ui.refineActivePt && mir >= 0 && mir < 68) {
                                ui.refineLmk[mir][0] = std::clamp(ui.refineLmk[mir][0] - ddx, 0.0f, float(ui.refineImgW));
                                ui.refineLmk[mir][1] = std::clamp(ui.refineLmk[mir][1] + ddy, 0.0f, float(ui.refineImgH));
                            }
                        }
                    }
                }

                // Draw points (green squares + active blue/cyan ring)
                for (int i = 0; i < 68; ++i) {
                    ImVec2 sp = toScreen(ui.refineLmk[i][0], ui.refineLmk[i][1]);
                    bool isAct = (i == ui.refineActivePt || i == hoverPt);
                    float r = ui.refinePointSize * (isAct ? 0.95f : 0.65f);
                    if (isAct) {
                        dl->AddCircle(sp, r + 4.5f, IM_COL32(56, 189, 248, 255), 20, 2.0f);
                        dl->AddCircleFilled(sp, r, IM_COL32(56, 189, 248, 255));
                    } else {
                        dl->AddRectFilled(ImVec2(sp.x - r, sp.y - r), ImVec2(sp.x + r, sp.y + r),
                                          IM_COL32(120, 245, 130, alphaL));
                    }
                }

                // Mini Reference Wireframe Inset in top-left corner (Headshot-style guide)
                const float insetW = 104.0f, insetH = 104.0f;
                ImVec2 in0(cp0.x + 8.0f, cp0.y + 8.0f), in1(in0.x + insetW, in0.y + insetH);
                dl->AddRectFilled(in0, in1, IM_COL32(22, 27, 36, 232), 4.0f);
                dl->AddRect(in0, in1, IM_COL32(95, 112, 140, 220), 4.0f);
                dl->PushClipRect(in0, in1, true);
                float fMinX = 1e9f, fMinY = 1e9f, fMaxX = -1e9f, fMaxY = -1e9f;
                for (int i = 0; i < 68; ++i) {
                    fMinX = std::min(fMinX, ui.refineLmk[i][0]);
                    fMinY = std::min(fMinY, ui.refineLmk[i][1]);
                    fMaxX = std::max(fMaxX, ui.refineLmk[i][0]);
                    fMaxY = std::max(fMaxY, ui.refineLmk[i][1]);
                }
                float fW = std::max(20.0f, fMaxX - fMinX);
                float fH = std::max(20.0f, fMaxY - fMinY);
                fMinX -= fW * 0.14f; fMaxX += fW * 0.14f;
                fMinY -= fH * 0.14f; fMaxY += fH * 0.14f;
                float inScale = std::min((insetW - 14.0f) / (fMaxX - fMinX), (insetH - 24.0f) / (fMaxY - fMinY));
                float inMidX = 0.5f * (fMinX + fMaxX), inMidY = 0.5f * (fMinY + fMaxY);
                float inDstX = in0.x + insetW * 0.5f, inDstY = in0.y + 18.0f + (insetH - 24.0f) * 0.5f;
                auto inPt = [&](int idx) -> ImVec2 {
                    return ImVec2(inDstX + (ui.refineLmk[idx][0] - inMidX) * inScale,
                                  inDstY + (ui.refineLmk[idx][1] - inMidY) * inScale);
                };
                auto drawInChain = [&](const int* ids, int n, bool closed, ImU32 col, float th) {
                    for (int k = 0; k < (closed ? n : n - 1); ++k) {
                        dl->AddLine(inPt(ids[k]), inPt(ids[(k + 1) % n]), col, th);
                    }
                };
                const ImU32 mutWire = IM_COL32(130, 152, 175, 130);
                const ImU32 actWire = IM_COL32(230, 224, 96, 210);
                drawInChain(cJaw, 17, false, (ui.refinePart == 0 || ui.refinePart == 1) ? actWire : mutWire, 1.0f);
                drawInChain(cBrR, 5, false, (ui.refinePart == 0 || ui.refinePart == 2) ? actWire : mutWire, 1.0f);
                drawInChain(cBrL, 5, false, (ui.refinePart == 0 || ui.refinePart == 2) ? actWire : mutWire, 1.0f);
                drawInChain(cEyeR, 6, true, (ui.refinePart == 0 || ui.refinePart == 2) ? actWire : mutWire, 1.0f);
                drawInChain(cEyeL, 6, true, (ui.refinePart == 0 || ui.refinePart == 2) ? actWire : mutWire, 1.0f);
                drawInChain(cNsB, 4, false, (ui.refinePart == 0 || ui.refinePart == 3) ? actWire : mutWire, 1.2f);
                drawInChain(cNsW, 6, false, (ui.refinePart == 0 || ui.refinePart == 3) ? actWire : mutWire, 1.2f);
                drawInChain(cLipO, 12, true, (ui.refinePart == 0 || ui.refinePart == 4) ? actWire : mutWire, 1.0f);
                for (int i = 0; i < 68; ++i) {
                    if (ui.refinePart != 0 && kIbug68Info[size_t(i)].part != ui.refinePart) continue;
                    ImVec2 q = inPt(i);
                    bool sel = (i == ui.refineActivePt || i == hoverPt);
                    dl->AddCircleFilled(q, sel ? 3.2f : 1.7f, sel ? IM_COL32(56, 189, 248, 255) : IM_COL32(235, 228, 96, 235));
                }
                dl->PopClipRect();
                dl->AddText(ImVec2(in0.x + 6.0f, in0.y + 3.0f), kU32TextPrimary, kPartNames[ui.refinePart]);
            } else {
                ImVec2 msgPos(cp0.x + 24.0f, cp0.y + 24.0f);
                dl->AddText(msgPos, IM_COL32(148, 163, 184, 230), "No photo landmarks loaded. Use Build from Photo or drag an image.");
            }
            dl->PopClipRect();

            // Bottom Action Bar: Preview Current Part | Apply Current Part | Preview All | Apply All
            ImGui::Spacing();
            auto previewRefinedDeltas = [&](int partFilter) {
                if (!ui.hasRefineLandmarks || !ctx.nose || !ctx.expr) return;
                float iod = std::max(20.0f, std::hypot(ui.refineLmkOrig[45][0] - ui.refineLmkOrig[36][0],
                                                       ui.refineLmkOrig[45][1] - ui.refineLmkOrig[36][1]));
                // Immediate geometric preview on 3D head
                if (partFilter == 0 || partFilter == 3) {
                    float wNew = std::abs(ui.refineLmk[35][0] - ui.refineLmk[31][0]);
                    float wOld = std::abs(ui.refineLmkOrig[35][0] - ui.refineLmkOrig[31][0]);
                    ctx.nose->alarWidthMm = std::clamp(ctx.nose->alarWidthMm + ((wNew - wOld) / iod) * 95.0f, -5.0f, 5.0f);
                    float yTipD = (ui.refineLmk[30][1] - ui.refineLmkOrig[30][1]) / iod;
                    ctx.nose->tipRotationDeg = std::clamp(ctx.nose->tipRotationDeg - yTipD * 120.0f, -14.0f, 14.0f);
                }
                if (partFilter == 0 || partFilter == 1) {
                    float jNew = std::abs(ui.refineLmk[12][0] - ui.refineLmk[4][0]);
                    float jOld = std::abs(ui.refineLmkOrig[12][0] - ui.refineLmkOrig[4][0]);
                    ctx.expr->sculpt.jawWidthMm = std::clamp(ctx.expr->sculpt.jawWidthMm + ((jNew - jOld) / iod) * 95.0f, -10.0f, 10.0f);
                    float cD = (ui.refineLmk[8][1] - ui.refineLmkOrig[8][1]) / iod;
                    ctx.expr->sculpt.chinHeightMm = std::clamp(ctx.expr->sculpt.chinHeightMm + cD * 95.0f, -10.0f, 10.0f);
                }
                if (partFilter == 0 || partFilter == 4) {
                    float mNew = std::abs(ui.refineLmk[54][0] - ui.refineLmk[48][0]);
                    float mOld = std::abs(ui.refineLmkOrig[54][0] - ui.refineLmkOrig[48][0]);
                    ctx.expr->sculpt.mouthWidthMm = std::clamp(ctx.expr->sculpt.mouthWidthMm + ((mNew - mOld) / iod) * 95.0f, -7.0f, 7.0f);
                }
                ctx.dirtyGeometry = true;
                setStudioToast(ui, "Previewing landmark refinement on 3D mesh");
            };
            auto applyFullLandmarkRefit = [&]() {
                if (!ui.hasRefineLandmarks || !act.launchPhotoTo3DWithLandmarks || ui.photoFrontPath[0] == '\0') return;
                std::string jsonP = "artifacts/photo_builds/refined_landmarks_68.json";
                std::FILE* fp = std::fopen(jsonP.c_str(), "wb");
                if (fp) {
                    std::fprintf(fp, "{\"landmarks_68_px\": [\n");
                    for (int i = 0; i < 68; ++i) {
                        std::fprintf(fp, "  [%.3f, %.3f]%s\n", ui.refineLmk[i][0], ui.refineLmk[i][1], (i < 67 ? "," : ""));
                    }
                    std::fprintf(fp, "]}\n");
                    std::fclose(fp);
                    act.launchPhotoTo3DWithLandmarks(ui.photoFrontPath, ui.photoLeftPath, ui.photoRightPath, ui.photoGenderMode, jsonP);
                    setStudioToast(ui, "Refitting 3D head & UV skin to refined landmarks...");
                }
            };

            float bw = std::floor((availW - 6.0f) * 0.5f);
            if (ImGui::Button("Preview Current Part", ImVec2(bw, 24.0f))) previewRefinedDeltas(ui.refinePart);
            ImGui::SameLine(0.0f, 6.0f);
            if (studioTabBtn("Apply Current Part", false, ImVec2(bw, 24.0f), ctx.fontSemibold)) applyFullLandmarkRefit();
            if (ImGui::Button("Preview All", ImVec2(bw, 24.0f))) previewRefinedDeltas(0);
            ImGui::SameLine(0.0f, 6.0f);
            if (studioTabBtn(ui.photoBusy ? "Fitting 3D Mesh..." : "Apply All & Refit 3D", true, ImVec2(bw, 24.0f), ctx.fontSemibold)) {
                applyFullLandmarkRefit();
            }
        }
        ImGui::End();
    }
}

} // namespace

// AI Assistant panel state (see Assistant.hpp)
AssistantState& assistantState() { static AssistantState s; return s; }
const char* const* assistantScopeNames() {
    static const char* n[6] = {"Character", "Scene", "Hair", "Wardrobe", "Animation", "All"};
    return n;
}
void AssistantState::addMessage(const std::string& role, const std::string& text, const std::string& image, const std::string& tag) {
    messages.push_back({role, text, image, tag, ImGui::GetTime()});
    if (messages.size() > 400) messages.erase(messages.begin());
    ++unread;
}


// ---------------------------------------------------------------------------
// Public Interface
// ---------------------------------------------------------------------------
void applyCharacterCreatorTheme() {
    // Phase 18 design system: 4 px radius on controls, 6 px on popups/cards, 8/12 px padding, 1 px borders, 10 px scrollbars
    ImGuiStyle& s = ImGui::GetStyle();
    s.WindowRounding    = 0.0f;
    s.ChildRounding     = 6.0f;
    s.FrameRounding     = 5.0f;
    s.PopupRounding     = 6.0f;
    s.GrabRounding      = 4.0f;
    s.ScrollbarRounding = 5.0f;
    s.TabRounding       = 4.0f;
    s.WindowPadding     = ImVec2(kSp2, kSp2);
    s.FramePadding      = ImVec2(kSp2, 5.0f);
    s.ItemSpacing       = ImVec2(kSp2, 6.0f);
    s.ItemInnerSpacing  = ImVec2(6.0f, kSp1);
    s.IndentSpacing     = kSp3;
    s.WindowBorderSize  = 1.0f;
    s.ChildBorderSize   = 1.0f;
    s.FrameBorderSize   = 1.0f;
    s.PopupBorderSize   = 1.0f;
    s.ScrollbarSize     = 10.0f;
    s.GrabMinSize       = 10.0f;
    s.SeparatorTextBorderSize = 1.0f;

    ImVec4* c = s.Colors;
    c[ImGuiCol_Text]                 = kColTextPrimary;
    c[ImGuiCol_TextDisabled]         = kColTextDisabled;
    c[ImGuiCol_WindowBg]             = kColPanelBg;
    c[ImGuiCol_ChildBg]              = kColBaseBg;
    c[ImGuiCol_PopupBg]              = {0.137f, 0.149f, 0.173f, 0.99f};
    c[ImGuiCol_Border]               = kColBorderCol;
    c[ImGuiCol_FrameBg]              = kColInputBg;
    c[ImGuiCol_FrameBgHovered]       = {0.133f, 0.145f, 0.169f, 1.0f};
    c[ImGuiCol_FrameBgActive]        = kColAccentSoft;
    c[ImGuiCol_TitleBg]              = kColBaseBg;
    c[ImGuiCol_TitleBgActive]        = kColPanelBg;
    c[ImGuiCol_MenuBarBg]            = kColBaseBg;
    c[ImGuiCol_SliderGrab]           = kColAccent;
    c[ImGuiCol_SliderGrabActive]     = kColAccentHover;
    c[ImGuiCol_Button]               = kColSurface;
    c[ImGuiCol_ButtonHovered]        = kColSurfaceHi;
    c[ImGuiCol_ButtonActive]         = kColAccentSoft;
    c[ImGuiCol_CheckMark]            = kColAccent;
    c[ImGuiCol_Header]               = kColAccentSoft;
    c[ImGuiCol_HeaderHovered]        = kColSurfaceHi;
    c[ImGuiCol_HeaderActive]         = kColAccentSoft;
    c[ImGuiCol_Separator]            = kColBorderCol;
    c[ImGuiCol_ScrollbarBg]          = kColBaseBg;
    c[ImGuiCol_ScrollbarGrab]        = {0.247f, 0.267f, 0.302f, 1.00f};
    c[ImGuiCol_ScrollbarGrabHovered] = {0.322f, 0.345f, 0.388f, 1.00f};
    c[ImGuiCol_ScrollbarGrabActive]  = kColAccent;
    c[ImGuiCol_Tab]                  = kColSurface;
    c[ImGuiCol_TabHovered]           = kColSurfaceHi;
    c[ImGuiCol_TabSelected]          = kColAccentSoft;
    c[ImGuiCol_TextSelectedBg]       = {0.282f, 0.663f, 0.902f, 0.35f};
    c[ImGuiCol_NavCursor]            = kColAccent;
    c[ImGuiCol_PlotLines]            = kColAccent;
    c[ImGuiCol_PlotHistogram]        = kColAccent;
}

static void drawClothToolsViewport(CharacterCreatorContext& ctx, const ViewportMetrics& vm) {
    if (!ctx.body || !ctx.body->enabled || ctx.body->clothToolMode <= 0 || !ctx.camera || !ctx.body->clothDynamics) return;
    BodySystem& body = *ctx.body;
    static float sGrabNdcZ = 0.0f;
    ImGuiIO& io = ImGui::GetIO();
    const float aspect = float(vm.vw) / float(std::max(1, vm.vh));
    const glm::mat4 vp = ctx.camera->projectionMatrix(aspect) * ctx.camera->viewMatrix();
    const float top = float(ctx.fbHeight) - float(vm.vy) - float(vm.vh);
    auto projectScreen = [&](const glm::vec3& w, ImVec2& out) -> bool {
        glm::vec4 c = vp * glm::vec4(w, 1.0f);
        if (c.w <= 1e-4f) return false;
        glm::vec3 ndc = glm::vec3(c) / c.w;
        out.x = float(vm.vx) + (ndc.x * 0.5f + 0.5f) * float(vm.vw);
        out.y = top + (0.5f - ndc.y * 0.5f) * float(vm.vh);
        return true;
    };
    auto worldRay = [&](glm::vec3& ro, glm::vec3& rd) -> bool {
        const ImVec2 mp = io.MousePos;
        const float nx = (mp.x - float(vm.vx)) / float(std::max(1, vm.vw)) * 2.0f - 1.0f;
        const float ny = 1.0f - (mp.y - top) / float(std::max(1, vm.vh)) * 2.0f;
        if (nx < -1.0f || nx > 1.0f || ny < -1.0f || ny > 1.0f) return false;
        const glm::mat4 inv = glm::inverse(vp);
        glm::vec4 a = inv * glm::vec4(nx, ny, -1.0f, 1.0f), b = inv * glm::vec4(nx, ny, 1.0f, 1.0f);
        a /= a.w; b /= b.w;
        ro = glm::vec3(a);
        rd = glm::normalize(glm::vec3(b - a));
        return true;
    };
    const bool overUi = ImGui::IsWindowHovered(ImGuiHoveredFlags_AnyWindow);
    const bool orbitMod = io.KeyAlt;
    glm::vec3 ro, rd, hit;
    int hg = -1, hv = -1;
    const bool inVp = worldRay(ro, rd);
    const bool hoveredHit = (inVp && !overUi && !orbitMod) && body.pickClothVertex(ro, rd, hg, hv, hit);
    if ((hoveredHit || body.clothGrabActive) && !orbitMod) ImGui::SetNextFrameWantCaptureMouse(true);

    if (body.clothToolMode == 1) { // Grab / Tug
        if (!body.clothGrabActive && hoveredHit && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            body.clothGrabActive = true;
            body.clothGrabGarment = hg;
            body.clothGrabVert = hv;
            body.clothGrabTarget = hit;
            glm::vec4 c = vp * glm::vec4(hit, 1.0f);
            sGrabNdcZ = (c.w > 1e-4f) ? (c.z / c.w) : 0.0f;
        } else if (body.clothGrabActive && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            const float nx = (io.MousePos.x - float(vm.vx)) / float(std::max(1, vm.vw)) * 2.0f - 1.0f;
            const float ny = 1.0f - (io.MousePos.y - top) / float(std::max(1, vm.vh)) * 2.0f;
            glm::vec4 wp = glm::inverse(vp) * glm::vec4(nx, ny, sGrabNdcZ, 1.0f);
            if (std::abs(wp.w) > 1e-5f) body.clothGrabTarget = glm::vec3(wp) / wp.w;
        } else if (body.clothGrabActive) {
            body.clothGrabActive = false;
        }
    } else if (body.clothToolMode == 2) { // Pin / Unpin
        if (hoveredHit && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) body.toggleClothPin(hg, hv);
    }

    ImDrawList* dl = ImGui::GetForegroundDrawList();
    dl->PushClipRect(ImVec2(float(vm.vx), top), ImVec2(float(vm.vx + vm.vw), top + float(vm.vh)), true);
    if (hoveredHit) {
        ImVec2 hp;
        if (projectScreen(hit, hp)) dl->AddCircle(hp, 8.0f, body.clothToolMode == 1 ? IM_COL32(72, 209, 255, 220) : IM_COL32(255, 195, 65, 220), 20, 2.0f);
    }
    if (body.clothGrabActive && body.clothGrabGarment >= 0 && body.clothGrabGarment < int(body.garments().size())) {
        const BodyGarment& g = body.garments()[size_t(body.clothGrabGarment)];
        if (body.clothGrabVert >= 0 && body.clothGrabVert < int(g.simPos.size())) {
            ImVec2 p0, p1;
            if (projectScreen(g.simPos[size_t(body.clothGrabVert)], p0) && projectScreen(body.clothGrabTarget, p1)) {
                dl->AddLine(p0, p1, IM_COL32(72, 209, 255, 240), 2.2f);
                dl->AddCircleFilled(p0, 4.5f, IM_COL32(72, 209, 255, 255));
                dl->AddCircle(p1, 6.0f, IM_COL32(255, 255, 255, 230), 16, 1.8f);
            }
        }
    }
    for (const BodyGarment& g : body.garments()) {
        if (!g.visible || !g.dynamic) continue;
        const auto& P = g.simPos.size() == g.target.size() ? g.simPos : g.target;
        for (size_t i = 0; i < g.userPinned.size() && i < P.size(); ++i) {
            if (!g.userPinned[i]) continue;
            ImVec2 sp;
            if (projectScreen(P[i], sp)) {
                dl->AddCircleFilled(sp, 4.5f, IM_COL32(255, 190, 45, 245));
                dl->AddCircle(sp, 6.0f, IM_COL32(20, 20, 24, 220), 12, 1.4f);
            }
        }
    }
    dl->PopClipRect();

    // Esc exits 3D cloth grab/pin tool cleanly; show active status pill at top-center of viewport
    if (!io.WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
        body.clothToolMode = 0;
        body.clothGrabActive = false;
        return;
    }
    ImGui::SetNextWindowPos(ImVec2(float(vm.vx) + float(vm.vw) * 0.5f, top + 46.0f), ImGuiCond_Always, ImVec2(0.5f, 0.0f));
    ImGui::SetNextWindowBgAlpha(0.92f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 6.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8.0f, 4.0f));
    if (ImGui::Begin("##FBClothToolBar", nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                     ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav)) {
        ImGui::TextColored(kColAccent, "%s  %s", body.clothToolMode == 1 ? fbicon::kHandMetal : fbicon::kPin,
                           body.clothToolMode == 1 ? "3D Cloth Grab: drag garment in viewport"
                                                   : "3D Cloth Pin: click garment vertex to pin/unpin");
        ImGui::SameLine(0.0f, 8.0f);
        if (ImGui::SmallButton("Clear Pins")) body.clearClothPins();
        ImGui::SameLine(0.0f, 4.0f);
        if (ImGui::SmallButton("Exit (Esc)")) { body.clothToolMode = 0; body.clothGrabActive = false; }
    }
    ImGui::End();
    ImGui::PopStyleVar(2);
}

void computeCharacterCreatorViewport(int fbWidth, int fbHeight, const CharacterCreatorUIState& ui,
                                     int& vx, int& vy, int& vw, int& vh) {
    ViewportMetrics vm = computeViewportMetrics(fbWidth, fbHeight, ui);
    vx = vm.vx;
    vy = vm.vy;
    vw = vm.vw;
    vh = vm.vh;
}

int studioHistoryDepth() { return int(gHistory.stack.size()); }
int studioHistoryCursor() { return int(gHistory.cursor); }
uint64_t studioHistoryVersion() { return gHistory.version; }
void studioHistoryPush(const CharacterCreatorContext& ctx) { gHistory.pushIfChanged(ctx); }
void studioHistoryUndo(CharacterCreatorContext& ctx, CharacterCreatorActions& act) { gHistory.undo(ctx, act); }
void studioHistoryRedo(CharacterCreatorContext& ctx, CharacterCreatorActions& act) { gHistory.redo(ctx, act); }
bool studioCanUndo() { return gHistory.canUndo(); }
bool studioCanRedo() { return gHistory.canRedo(); }

CustomPartAsset captureCustomPartAsset(const std::string& kind, const std::string& name, const CharacterCreatorContext& ctx) {
    CustomPartAsset a;
    a.kind = isValidPartKind(kind) ? kind : "head";
    a.name = name.empty() ? ("Custom " + a.kind) : name;
    a.targetModel = targetModelForKind(a.kind);
    a.fromScratch = true;
    a.swatch = (a.kind == "nose" || a.kind == "ear" || a.kind == "head") ? glm::vec3(0.76f, 0.58f, 0.48f)
             : (a.kind == "garment" ? glm::vec3(0.32f, 0.48f, 0.66f) : glm::vec3(0.68f, 0.54f, 0.44f));

    nlohmann::json fields = nlohmann::json::object();
    auto groupMatches = [&](const char* g) {
        if (a.kind == "head") return std::strcmp(g, "head") == 0 || std::strcmp(g, "cheeks") == 0 || std::strcmp(g, "jaw") == 0;
        if (a.kind == "eye") return std::strcmp(g, "eyes") == 0;
        if (a.kind == "ear") return std::strcmp(g, "ears") == 0;
        if (a.kind == "eyebrows") return std::strcmp(g, "brows") == 0;
        if (a.kind == "nose") return std::strcmp(g, "nose") == 0;
        if (a.kind == "lips") return std::strcmp(g, "mouth") == 0;
        if (a.kind == "teeth") return std::strcmp(g, "teeth") == 0;
        return false;
    };
    if (ctx.expr && ctx.nose) {
        for (const auto& f : featureFields()) {
            if (!groupMatches(f.group)) continue;
            if (const float* p = featurePtr(ctx.expr->sculpt, *ctx.nose, f.name)) fields[f.name] = *p;
        }
    }
    a.params["fields"] = fields;

    if (a.kind == "eye") {
        if (ctx.eye) {
            const auto& eg = *ctx.eye;
            a.swatch = eg.irisTint;
            a.params["eye_grade"] = {
                {"irisTint", {eg.irisTint.r, eg.irisTint.g, eg.irisTint.b}},
                {"irisScale", eg.irisScale}, {"pupilScale", eg.pupilScale}, {"irisBrightness", eg.irisBrightness},
                {"limbusDarkness", eg.limbusDarkness}, {"scleraBrightness", eg.scleraBrightness},
                {"scleraWarmth", eg.scleraWarmth}, {"corneaWetness", eg.corneaWetness},
                {"refractionStrength", eg.refractionStrength}
            };
        }
        if (ctx.eyeBuilder) {
            const auto& eb = *ctx.eyeBuilder;
            a.swatch = eb.irisBaseColor;
            a.params["eye_builder"] = {
                {"useProceduralEye", eb.useProceduralEye},
                {"irisBaseColor", {eb.irisBaseColor.r, eb.irisBaseColor.g, eb.irisBaseColor.b}},
                {"irisOuterColor", {eb.irisOuterColor.r, eb.irisOuterColor.g, eb.irisOuterColor.b}},
                {"collaretteColor", {eb.collaretteColor.r, eb.collaretteColor.g, eb.collaretteColor.b}},
                {"scleraColor", {eb.scleraColor.r, eb.scleraColor.g, eb.scleraColor.b}},
                {"cryptDepth", eb.cryptDepth}, {"fibreDensity", eb.fibreDensity},
                {"limbalWidth", eb.limbalWidth}, {"limbalDarkness", eb.limbalDarkness},
                {"pupilRadius", eb.pupilRadius}, {"scleraVeins", eb.scleraVeins}, {"seed", eb.seed}
            };
        }
    } else if (a.kind == "skin") {
        if (ctx.skin) {
            const auto& sg = *ctx.skin;
            a.params["skin_grade"] = nlohmann::json{
                {"skinAtlasPreset", sg.skinAtlasPreset}, {"melaninShift", sg.melaninShift},
                {"hemoglobinWarmth", sg.hemoglobinWarmth}, {"undertoneShift", sg.undertoneShift},
                {"contrast", sg.contrast}, {"roughnessScale", sg.roughnessScale}, {"specScale", sg.specScale},
                {"oiliness", sg.oiliness}, {"poreStrength", sg.poreStrength}, {"sssStrength", sg.sssStrength},
                {"earToneMatch", sg.earToneMatch}, {"earCavityAO", sg.earCavityAO}
            };
        }
        if (ctx.skinBuilder) {
            const auto& sb = *ctx.skinBuilder;
            a.swatch = sb.baseTone;
            nlohmann::json lays = nlohmann::json::array();
            for (const auto& ly : sb.layers) {
                lays.push_back({{"id", ly.id}, {"name", ly.name}, {"kind", ly.kind}, {"visible", ly.visible},
                                {"locked", ly.locked}, {"opacity", ly.opacity}, {"scale", ly.scale},
                                {"seed", ly.seed}, {"color", {ly.color.r, ly.color.g, ly.color.b}}});
            }
            a.params["skin_builder"] = {
                {"useProceduralBase", sb.useProceduralBase}, {"syncBodySkin", sb.syncBodySkin},
                {"baseTone", {sb.baseTone.r, sb.baseTone.g, sb.baseTone.b}}, {"layers", lays}
            };
        }
    } else if (a.kind == "eyebrows" && ctx.brow) {
        nlohmann::json bvals = nlohmann::json::object();
        for (const auto& b : browFields()) bvals[b.name] = ctx.brow->*(b.ptr);
        bvals["enabled"] = ctx.brow->enabled;
        a.params["brow"] = bvals;
        a.swatch = glm::vec3(0.24f, 0.18f, 0.14f);
    } else if ((a.kind == "lips" || a.kind == "teeth") && ctx.lipDental) {
        const auto& ld = *ctx.lipDental;
        a.swatch = (a.kind == "lips") ? ld.lipTintColor : glm::vec3(0.92f, 0.90f, 0.86f);
        a.params["lip_dental"] = {
            {"lipTintColor", {ld.lipTintColor.r, ld.lipTintColor.g, ld.lipTintColor.b}},
            {"lipTintStrength", ld.lipTintStrength}, {"lipRoughness", ld.lipRoughness},
            {"lipCreaseDepth", ld.lipCreaseDepth}, {"lipWetline", ld.lipWetline},
            {"teethWhiteness", ld.teethWhiteness}, {"teethGloss", ld.teethGloss}, {"gumPinkness", ld.gumPinkness}
        };
    } else if (a.kind == "hair" && ctx.studio) {
        a.params["spec"] = ctx.studio->spec;
        const ImVec4 hc = ui20::melaninColor(ctx.studio->spec.eumelanin, ctx.studio->spec.pheomelanin, ctx.studio->spec.gray);
        a.swatch = glm::vec3(hc.x, hc.y, hc.z);
    } else if (a.kind == "body" && ctx.body) {
        std::string bjson;
        ctx.body->toJson(bjson);
        a.params["body_json"] = bjson;
        a.swatch = glm::vec3(0.72f, 0.56f, 0.46f);
    }
    return a;
}

bool applyAndFitCustomPart(const CustomPartAsset& asset, CharacterCreatorContext& ctx, CharacterCreatorActions& act,
                           const std::set<std::string>* locked) {
    if (!isValidPartKind(asset.kind)) return false;
    const auto& p = asset.params;
    auto isLocked = [&](const std::string& lbl) { return locked && locked->count(lbl) > 0; };

    if (p.contains("fields") && p["fields"].is_object() && ctx.expr && ctx.nose) {
        for (const auto& [k, val] : p["fields"].items()) {
            if (!val.is_number()) continue;
            const FeatureField* ff = featureField(k);
            if (ff && isLocked(ff->label)) continue;
            if (float* ptr = featurePtr(ctx.expr->sculpt, *ctx.nose, k)) {
                *ptr = val.get<float>();
            }
        }
        ctx.dirtyGeometry = true;
    }

    if (asset.kind == "eye") {
        if (p.contains("eye_grade") && p["eye_grade"].is_object() && ctx.eye) {
            const auto& g = p["eye_grade"];
            auto& eg = *ctx.eye;
            if (g.contains("irisTint") && g["irisTint"].size() == 3)
                eg.irisTint = {g["irisTint"][0].get<float>(), g["irisTint"][1].get<float>(), g["irisTint"][2].get<float>()};
            if (!isLocked("Iris size")) eg.irisScale = g.value("irisScale", eg.irisScale);
            if (!isLocked("Pupil size")) eg.pupilScale = g.value("pupilScale", eg.pupilScale);
            if (!isLocked("Iris brightness")) eg.irisBrightness = g.value("irisBrightness", eg.irisBrightness);
            if (!isLocked("Limbal ring")) eg.limbusDarkness = g.value("limbusDarkness", eg.limbusDarkness);
            if (!isLocked("Sclera brightness")) eg.scleraBrightness = g.value("scleraBrightness", eg.scleraBrightness);
            eg.scleraWarmth = g.value("scleraWarmth", eg.scleraWarmth);
            if (!isLocked("Cornea wetness")) eg.corneaWetness = g.value("corneaWetness", eg.corneaWetness);
            eg.refractionStrength = g.value("refractionStrength", eg.refractionStrength);
        }
        if (p.contains("eye_builder") && p["eye_builder"].is_object() && ctx.eyeBuilder) {
            const auto& e = p["eye_builder"];
            auto& eb = *ctx.eyeBuilder;
            auto rdV3 = [](const nlohmann::json& jv, glm::vec3 d) {
                return (jv.is_array() && jv.size() == 3) ? glm::vec3(jv[0].get<float>(), jv[1].get<float>(), jv[2].get<float>()) : d;
            };
            eb.useProceduralEye = e.value("useProceduralEye", true);
            if (e.contains("irisBaseColor")) eb.irisBaseColor = rdV3(e["irisBaseColor"], eb.irisBaseColor);
            if (e.contains("irisOuterColor")) eb.irisOuterColor = rdV3(e["irisOuterColor"], eb.irisOuterColor);
            if (e.contains("collaretteColor")) eb.collaretteColor = rdV3(e["collaretteColor"], eb.collaretteColor);
            if (e.contains("scleraColor")) eb.scleraColor = rdV3(e["scleraColor"], eb.scleraColor);
            eb.cryptDepth = e.value("cryptDepth", eb.cryptDepth);
            eb.fibreDensity = e.value("fibreDensity", eb.fibreDensity);
            eb.limbalWidth = e.value("limbalWidth", eb.limbalWidth);
            eb.limbalDarkness = e.value("limbalDarkness", eb.limbalDarkness);
            eb.pupilRadius = e.value("pupilRadius", eb.pupilRadius);
            eb.scleraVeins = e.value("scleraVeins", eb.scleraVeins);
            eb.seed = e.value("seed", eb.seed);
            eb.dirty = true;
            if (act.bakeProceduralEye) act.bakeProceduralEye();
        }
    } else if (asset.kind == "skin") {
        if (p.contains("skin_grade") && p["skin_grade"].is_object() && ctx.skin) {
            const auto& g = p["skin_grade"];
            auto& sg = *ctx.skin;
            sg.melaninShift = g.value("melaninShift", sg.melaninShift);
            sg.hemoglobinWarmth = g.value("hemoglobinWarmth", sg.hemoglobinWarmth);
            sg.undertoneShift = g.value("undertoneShift", sg.undertoneShift);
            sg.contrast = g.value("contrast", sg.contrast);
            sg.roughnessScale = g.value("roughnessScale", sg.roughnessScale);
            sg.specScale = g.value("specScale", sg.specScale);
            sg.oiliness = g.value("oiliness", sg.oiliness);
            sg.poreStrength = g.value("poreStrength", sg.poreStrength);
            sg.sssStrength = g.value("sssStrength", sg.sssStrength);
            sg.earToneMatch = g.value("earToneMatch", sg.earToneMatch);
            sg.earCavityAO = g.value("earCavityAO", sg.earCavityAO);
        }
        if (p.contains("skin_builder") && p["skin_builder"].is_object() && ctx.skinBuilder) {
            const auto& sbJ = p["skin_builder"];
            auto& sb = *ctx.skinBuilder;
            sb.useProceduralBase = sbJ.value("useProceduralBase", true);
            sb.syncBodySkin = sbJ.value("syncBodySkin", true);
            if (sbJ.contains("baseTone") && sbJ["baseTone"].is_array() && sbJ["baseTone"].size() == 3) {
                sb.baseTone = {sbJ["baseTone"][0].get<float>(), sbJ["baseTone"][1].get<float>(), sbJ["baseTone"][2].get<float>()};
            }
            if (sbJ.contains("layers") && sbJ["layers"].is_array()) {
                sb.layers.clear();
                for (const auto& lj : sbJ["layers"]) {
                    SkinLayer ly;
                    ly.id = lj.value("id", std::string("layer"));
                    ly.name = lj.value("name", ly.id);
                    ly.kind = lj.value("kind", std::string("pores"));
                    ly.visible = lj.value("visible", true);
                    ly.locked = lj.value("locked", false);
                    ly.opacity = lj.value("opacity", 0.5f);
                    ly.scale = lj.value("scale", 1.0f);
                    ly.seed = lj.value("seed", 17);
                    if (lj.contains("color") && lj["color"].is_array() && lj["color"].size() == 3) {
                        ly.color = {lj["color"][0].get<float>(), lj["color"][1].get<float>(), lj["color"][2].get<float>()};
                    }
                    sb.layers.push_back(std::move(ly));
                }
            }
            sb.dirty = true;
            if (act.bakeProceduralSkin) act.bakeProceduralSkin();
            if (act.bodyChanged) act.bodyChanged();
        }
    } else if (asset.kind == "eyebrows" && p.contains("brow") && p["brow"].is_object() && ctx.brow) {
        const auto& bj = p["brow"];
        for (const auto& b : browFields()) {
            if (isLocked(b.label)) continue;
            if (bj.contains(b.name) && bj[b.name].is_number()) ctx.brow->*(b.ptr) = bj[b.name].get<float>();
        }
        ctx.brow->enabled = bj.value("enabled", ctx.brow->enabled);
        ctx.dirtyBrows = true;
    } else if ((asset.kind == "lips" || asset.kind == "teeth") && p.contains("lip_dental") && p["lip_dental"].is_object() && ctx.lipDental) {
        const auto& l = p["lip_dental"];
        auto& ld = *ctx.lipDental;
        if (l.contains("lipTintColor") && l["lipTintColor"].is_array() && l["lipTintColor"].size() == 3)
            ld.lipTintColor = {l["lipTintColor"][0].get<float>(), l["lipTintColor"][1].get<float>(), l["lipTintColor"][2].get<float>()};
        ld.lipTintStrength = l.value("lipTintStrength", ld.lipTintStrength);
        ld.lipRoughness = l.value("lipRoughness", ld.lipRoughness);
        ld.lipCreaseDepth = l.value("lipCreaseDepth", ld.lipCreaseDepth);
        ld.lipWetline = l.value("lipWetline", ld.lipWetline);
        ld.teethWhiteness = l.value("teethWhiteness", ld.teethWhiteness);
        ld.teethGloss = l.value("teethGloss", ld.teethGloss);
        ld.gumPinkness = l.value("gumPinkness", ld.gumPinkness);
    } else if (asset.kind == "hair" && p.contains("spec") && p["spec"].is_object() && ctx.studio) {
        // Fit hair onto current FLAME head via requestRegenerate + auto collider sync
        ctx.studio->spec = p["spec"].get<fbh::StyleSpec>();
        ctx.studio->requestRegenerate();
    } else if (asset.kind == "body" && p.contains("body_json") && p["body_json"].is_string() && ctx.body) {
        ctx.body->enabled = true;
        ctx.body->fromJson(p["body_json"].get<std::string>());
        ctx.body->markShapeDirty();
        ctx.body->markPoseDirty();
        if (act.bodyChanged) act.bodyChanged();
    }

    if (act.syncCollider) act.syncCollider();
    ctx.dirtyGeometry = true;
    return true;
}

void destroyCharacterCreatorUI() {
    gThumbCache.destroyAll();
    gHistory.initialized = false;
    gHistory.stack.clear();
}

static void drawCharacterCreatorUIImpl(CharacterCreatorContext& ctx, CharacterCreatorActions& act, CharacterCreatorUIState& ui);
void drawCharacterCreatorUI(CharacterCreatorContext& ctx, CharacterCreatorActions& act, CharacterCreatorUIState& ui) {
    drawCharacterCreatorUIImpl(ctx, act, ui);
    if (gSliderFieldCommit) { gSliderFieldCommit = false; gHistory.pushIfChanged(ctx); }   // Phase 20 slider value-field edits
}
static void drawCharacterCreatorUIImpl(CharacterCreatorContext& ctx, CharacterCreatorActions& act, CharacterCreatorUIState& ui) {
    gActiveUi = &ui;
    gFilterMorphSliders = false;
    std::string curSubj = (ctx.studio && ctx.studio->subject()) ? ctx.studio->subject()->id : "";
    if (!gHistory.initialized || ctx.frameCount <= 1 || (!curSubj.empty() && gHistory.activeSubjectId != curSubj)) {
        gHistory.resetBaseline(ctx);
    }

    ImGuiIO& io = ImGui::GetIO();
    if (ui.toastTimer > 0.0f) {
        ui.toastTimer = std::max(0.0f, ui.toastTimer - io.DeltaTime);
    }

    // Keyboard shortcuts (Ctrl+Z / Ctrl+Y / Ctrl+S / Tab focus / 1..6 camera)
    if (!io.WantTextInput) {
        if (io.KeyCtrl) {
            if (ImGui::IsKeyPressed(ImGuiKey_Z, false)) {
                if (io.KeyShift) gHistory.redo(ctx, act);
                else gHistory.undo(ctx, act);
            } else if (ImGui::IsKeyPressed(ImGuiKey_Y, false)) {
                gHistory.redo(ctx, act);
            } else if (ImGui::IsKeyPressed(ImGuiKey_K, false)) {
                ui.showCommandPalette = !ui.showCommandPalette;
                ui.commandSearch[0] = '\0';
            } else if (ImGui::IsKeyPressed(ImGuiKey_S, false)) {
                gHistory.setCompare(false, ctx, act);
                ui.compareOriginal = false;
                if (ctx.dirtyGeometry && act.syncCollider) act.syncCollider();
                if (act.saveBundle) act.saveBundle();
                setStudioToast(ui, "Character saved");
            }
        } else {
            if (ImGui::IsKeyPressed(ImGuiKey_Tab, false)) {
                bool showDocks = (!ui.showLeftDock && !ui.showRightDock);
                ui.showLeftDock = showDocks;
                ui.showRightDock = showDocks;
            } else if (ImGui::IsKeyPressed(ImGuiKey_1, false)) setStudioCameraView(ctx, 0);
            else if (ImGui::IsKeyPressed(ImGuiKey_2, false)) setStudioCameraView(ctx, 1);
            else if (ImGui::IsKeyPressed(ImGuiKey_3, false)) setStudioCameraView(ctx, 2);
            else if (ImGui::IsKeyPressed(ImGuiKey_4, false)) setStudioCameraView(ctx, 3);
            else if (ImGui::IsKeyPressed(ImGuiKey_5, false)) setStudioCameraView(ctx, 4);
            else if (ImGui::IsKeyPressed(ImGuiKey_6, false)) setStudioCameraView(ctx, 5);
        }
    }

    // the AI column starts collapsed on windows narrower than 1500 px (it would collapse the Content library);
    // the top-bar "AI Assistant" button / tool strip opens it. FB_AI_PANEL=1 forces it open at start.
    if (ctx.frameCount <= 1 && ctx.fbWidth < 1500 && !(std::getenv("FB_AI_PANEL") && std::string(std::getenv("FB_AI_PANEL")) == "1")) ui.showAIPanel = false;
    // Esc closes open menus/popups (keyboard navigation is off, so ImGui itself ignores Esc on popups)
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) && ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)) ImGui::ClosePopupsExceptModals();
    ScopedFont regF(ctx.fontRegular);
    ViewportMetrics vm = computeViewportMetrics(ctx.fbWidth, ctx.fbHeight, ui);

    if (ui.pendingWorkspace >= 0) { applyWorkspace(ctx, act, ui, ui.pendingWorkspace); ui.pendingWorkspace = -1; vm = computeViewportMetrics(ctx.fbWidth, ctx.fbHeight, ui); }
    drawDirectFaceHandles(ctx, act, ui, vm);
    drawViewportHudOverlays(ctx, act, ui, vm);
    drawBodyHudPill(ctx, act, ui, vm);
    drawTransformGizmos(ctx, ui, vm);   // before the rig overlay (it must not start a joint drag on a gizmo handle)
    drawRigOverlay(ctx, act, ui, vm);
    drawMeshEditViewport(ctx, act, ui, vm);   // Phase 20
    drawGroomViewport(ctx, ui, vm);           // manual groom guides / brushes
    if (!ui.meshEdit) drawClothToolsViewport(ctx, vm);
    drawViewportNav(ctx, act, ui, vm);
    if (ui.rightTab == 0 || ui.rightTab == 1) drawFeatureHandles(ctx, ui, vm);
    drawPanelSplitters(ctx, ui, vm);
    drawWorkspaceStrip(ctx, act, ui, vm);
    drawAnimationDock(ctx, act, ui, vm);
    drawTopBar(ctx, act, ui, vm);
    drawLeftAssetBrowser(ctx, act, ui, vm);
    drawRightInspector(ctx, act, ui, vm);
    drawBottomTimelineAndPerf(ctx, ui, vm);
    drawToolStrip(ctx, act, ui, vm);
    drawAssistantPanel(ctx, ui, vm);
    drawHelpWindows(ui);
    drawStudioModals(ctx, act, ui);
    gActiveUi = nullptr;
    gFilterMorphSliders = false;
}

} // namespace fb
