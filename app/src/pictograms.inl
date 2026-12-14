// Phase 20 parameter badges (Character Creator style). Every Feature Editor slider shows a round badge: a generic shaded
// head (front or profile) with the region the parameter changes in the accent colour and a white direction arrow.
// pic20::forField / framingOf also name the camera framing for optional engine renders ("field/<framing>/<parameter>").
// Included by CharacterCreatorUI.cpp after ui_kit.inl.

namespace pic20 {

enum class View { Front, Profile };
enum class Part { None, Head, Cranium, Temple, Brow, Eye, EyeOuter, Lid, Nose, NoseBridge, NoseTip, NoseWing, Nostril, Cheek, Mouth, UpperLip,
                  LowerLip, MouthCorner, Philtrum, Teeth, Jaw, Chin, Ear, EarLobe };
struct Spec { View view; Part part; };

static bool forField(const std::string& f, Spec& out) {
    using V = View; using P = Part;
    static const std::map<std::string, Spec> M = {
        {"headWidthMm", {V::Front, P::Head}}, {"craniumHeightMm", {V::Profile, P::Cranium}}, {"templeWidthMm", {V::Front, P::Temple}},
        {"cheekboneProminenceMm", {V::Front, P::Cheek}}, {"cheekFullnessMm", {V::Front, P::Cheek}}, {"jawWidthMm", {V::Front, P::Jaw}},
        {"jawlineDefinition", {V::Profile, P::Jaw}}, {"chinProjectionMm", {V::Profile, P::Chin}}, {"chinHeightMm", {V::Profile, P::Chin}},
        {"chinWidthMm", {V::Front, P::Chin}}, {"earProtrusionDeg", {V::Front, P::Ear}}, {"earSizePct", {V::Profile, P::Ear}},
        {"earVerticalMm", {V::Profile, P::Ear}}, {"earTiltDeg", {V::Profile, P::Ear}}, {"earLobeSizePct", {V::Profile, P::EarLobe}},
        {"earHelixFlareMm", {V::Front, P::Ear}}, {"earCartilageRelief", {V::Profile, P::Ear}},
        {"eyeSizePct", {V::Front, P::Eye}}, {"eyeDepthMm", {V::Profile, P::Eye}}, {"canthalTiltDeg", {V::Front, P::EyeOuter}},
        {"interpupillaryMm", {V::Front, P::Eye}}, {"upperLidFoldMm", {V::Front, P::Lid}}, {"tearTroughSmooth", {V::Front, P::Eye}},
        {"mouthWidthMm", {V::Front, P::MouthCorner}}, {"upperLipVolume", {V::Profile, P::UpperLip}}, {"lowerLipVolume", {V::Profile, P::LowerLip}},
        {"cupidsBow", {V::Front, P::UpperLip}}, {"lipCornerLiftMm", {V::Front, P::MouthCorner}}, {"philtrumDepthMm", {V::Profile, P::Philtrum}},
        {"teeth.sizePct", {V::Front, P::Teeth}}, {"teeth.lengthPct", {V::Front, P::Teeth}}, {"teeth.archWidthMm", {V::Front, P::Teeth}},
        {"teeth.upperProtrusionMm", {V::Profile, P::UpperLip}}, {"teeth.lowerProtrusionMm", {V::Profile, P::LowerLip}},
        {"nose.bridgeHeightMm", {V::Profile, P::NoseBridge}}, {"nose.bridgeWidthMm", {V::Front, P::NoseBridge}},
        {"nose.dorsumCurvatureMm", {V::Profile, P::NoseBridge}}, {"nose.tipProjectionMm", {V::Profile, P::NoseTip}},
        {"nose.tipRotationDeg", {V::Profile, P::NoseTip}}, {"nose.tipWidthMm", {V::Front, P::NoseTip}},
        {"nose.alarWidthMm", {V::Front, P::NoseWing}}, {"nose.alarFlareMm", {V::Front, P::NoseWing}},
        {"nose.nostrilWidthMm", {V::Front, P::Nostril}}, {"nose.nostrilOrientationDeg", {V::Profile, P::Nostril}},
        {"nose.columellaProjectionMm", {V::Profile, P::Nostril}},
        {"genderBlend", {V::Front, P::Head}}, {"ageFactor", {V::Front, P::Head}}, {"weightFactor", {V::Front, P::Cheek}}};
    auto it = M.find(f);
    if (it == M.end()) {
        if (f.rfind("brow.", 0) == 0) { out = {V::Front, P::Brow}; return true; }
        return false;
    }
    out = it->second;
    return true;
}

// camera framing name understood by main.cpp's faceFraming()
static const char* framingOf(const Spec& s) {
    using P = Part;
    if (s.view == View::Profile) {
        switch (s.part) {
            case P::Nose: case P::NoseBridge: case P::NoseTip: case P::Nostril: return "NoseProfile";
            case P::UpperLip: case P::LowerLip: case P::Philtrum: case P::Mouth: return "MouthProfile";
            case P::Chin: return "ChinProfile";
            case P::Eye: case P::Lid: return "EyeProfile";
            case P::Ear: case P::EarLobe: return "Ear";
            default: return "Profile";
        }
    }
    switch (s.part) {
        case P::Brow: return "Brow";
        case P::Eye: case P::Lid: case P::EyeOuter: return "Eyes";
        case P::Nose: case P::NoseBridge: case P::NoseTip: case P::NoseWing: case P::Nostril: return "Nose";
        case P::Cheek: return "Cheek";
        case P::Mouth: case P::UpperLip: case P::LowerLip: case P::MouthCorner: case P::Philtrum: return "Mouth";
        case P::Teeth: return "Teeth";
        case P::Jaw: case P::Chin: return "JawFront";
        case P::Ear: case P::EarLobe: return "Ear";
        default: return "Front";
    }
}

// Circular CC4-style morph badge with crisp border; quiet placeholder while queued
static void thumb(GLuint tex, float size, bool hot) {
    const ImVec2 o = ImGui::GetCursorScreenPos();
    ImDrawList* d = ImGui::GetWindowDrawList();
    const ImVec2 e(o.x + size, o.y + size);
    const ImVec2 c(o.x + size * 0.5f, o.y + size * 0.5f);
    const float rad = size * 0.5f;
    if (tex) {
        d->AddImageRounded((ImTextureID)(intptr_t)tex, o, e, ImVec2(0, 1), ImVec2(1, 0), IM_COL32_WHITE, rad);
    } else {
        d->AddCircleFilled(c, rad, IM_COL32(36, 40, 48, 255), 24);
        const float t = float(ImGui::GetTime());
        for (int i = 0; i < 3; ++i) {   // three-dot "rendering" indicator
            const float a = 0.35f + 0.65f * (0.5f + 0.5f * std::sin(t * 4.0f - i * 0.9f));
            d->AddCircleFilled(ImVec2(o.x + size * (0.35f + i * 0.15f), c.y), 1.6f, IM_COL32(150, 158, 170, int(255 * a)), 8);
        }
    }
    d->AddCircle(c, rad, hot ? kU32Accent : IM_COL32(72, 80, 94, 240), 24, hot ? 1.6f : 1.0f);
    ImGui::Dummy(ImVec2(size, size));
}

}  // namespace pic20

// Parameter badge textures (assets/ui/param_icons/<field>.png, generated by pipeline/gen_param_icons.py): a generic shaded
// head with the changed region in the accent colour and a direction arrow - the same picture for every character.
static GLuint paramIcon(const std::string& field) {
    static std::map<std::string, GLuint> cache;
    static std::string dir;
    if (dir.empty()) {
        std::error_code ec;
        const fs::path exe = fs::read_symlink("/proc/self/exe", ec);   // <project>/app/build/bin/character-creator
        for (fs::path p = exe.parent_path(); !p.empty() && p != p.parent_path(); p = p.parent_path())
            if (fs::exists(p / "assets/ui/param_icons")) { dir = (p / "assets/ui/param_icons").string(); break; }
        if (dir.empty()) dir = "-";
    }
    auto it = cache.find(field);
    if (it != cache.end()) return it->second;
    GLuint tex = 0;
    int w = 0, h = 0, ch = 0;
    stbi_set_flip_vertically_on_load(false);
    if (unsigned char* px = stbi_load((dir + "/" + field + ".png").c_str(), &w, &h, &ch, 4)) {
        glGenTextures(1, &tex);
        glBindTexture(GL_TEXTURE_2D, tex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
        glBindTexture(GL_TEXTURE_2D, 0);
        stbi_image_free(px);
    }
    cache[field] = tex;
    return tex;
}

// Slider row with circular CC4-style parameter badge (hover: full 128px clay badge).
static bool picSlider(CharacterCreatorContext& ctx, const char* field, const char* label, float* v, float mn, float mx, float defVal, const char* fmt) {
    const GLuint tex = paramIcon(field);
    if (!tex) return studioSlider(label, v, mn, mx, defVal, fmt, nullptr, ctx.fontMono);
    const float h = ImGui::GetFrameHeight();
    const float ts = std::round(std::max(34.0f, h * 1.65f));
    const float rad = ts * 0.5f;
    const float y0 = ImGui::GetCursorPosY();
    ImGui::PushID(field);
    const ImVec2 o = ImGui::GetCursorScreenPos();
    const ImVec2 e(o.x + ts, o.y + ts);
    const ImVec2 c(o.x + rad, o.y + rad);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddImageRounded((ImTextureID)(intptr_t)tex, o, e, ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, rad);
    dl->AddCircle(c, rad, IM_COL32(72, 80, 96, 230), 24, 1.1f);
    ImGui::Dummy(ImVec2(ts, ts));
    uiProbeRect(std::string("fieldthumb:") + field, o.x, o.y, e.x, e.y);
    if (ImGui::IsItemHovered()) {
        ImGui::BeginTooltip();
        ImGui::TextUnformatted(label);
        const ImVec2 q = ImGui::GetCursorScreenPos();
        ImGui::GetWindowDrawList()->AddImageRounded((ImTextureID)(intptr_t)tex, q, ImVec2(q.x + 128, q.y + 128),
                                                    ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, 64.0f);
        ImGui::GetWindowDrawList()->AddCircle(ImVec2(q.x + 64, q.y + 64), 64.0f, kU32Accent, 32, 1.4f);
        ImGui::Dummy(ImVec2(128, 128));
        ImGui::TextColored(kColTextMuted, "Accent: affected region. Arrow: + direction");
        ImGui::EndTooltip();
    }
    ImGui::PopID();
    ImGui::SameLine(0.0f, 8.0f);
    ImGui::SetCursorPosY(y0);
    ImGui::BeginGroup();
    const bool ch = studioSlider(label, v, mn, mx, defVal, fmt, nullptr, ctx.fontMono);
    ImGui::EndGroup();
    ImGui::SetCursorPosY(std::max(ImGui::GetCursorPosY(), y0 + ts + 3.0f));
    return ch;
}
