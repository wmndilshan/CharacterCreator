// Facial hair section of the Hair tab and the beard brush in the viewport. Included by CharacterCreatorUI.cpp after
// groom_ui.inl's helpers (mesh20::mouseRay, groom20::toScreen). Typed equivalent: face.beard.

namespace beard21 {

struct State {
    int tool = -1;                  // BeardPaint::Mode, -1 = brush off
    float radiusMm = 9.0f, strength = 0.6f;
    bool symmetry = true;
    bool painting = false;
    double lastBuild = 0.0;
    std::shared_ptr<BeardPaint> live;   // the stroke in progress
    char name[41] = "My beard";
    std::string msg;
    bool msgErr = false;
};
static State& st() { static State s; return s; }
static std::filesystem::path dir() { return cc::platform::projectRoot() / "cache" / "beards"; }

struct ToolDef { const char* icon; const char* label; const char* tip; };
static const ToolDef kTools[] = {{fbicon::kPlus, "Grow", "Paint hair where the style has none"},
                                 {fbicon::kEraser, "Shave", "Remove hair: cut a line, a parting or a fade"},
                                 {fbicon::kMoveVertical, "Longer", "Let the hair under the brush grow longer"},
                                 {fbicon::kScissors, "Shorter", "Trim the hair under the brush"},
                                 {fbicon::kRotateCcw, "Restore", "Back to the style under the brush"}};

static void panel(CharacterCreatorContext& ctx, FBBeardParams& bd, float avail, bool& anyCommit) {
    State& S = st();
    // ---- brush
    ImGui::TextColored(kColTextDisabled, "Brush on the face");
    const float w = std::floor((avail - 4.0f * 4.0f) / 5.0f);
    for (int i = 0; i < 5; ++i) {
        if (i) ImGui::SameLine(0.0f, 4.0f);
        const std::string id = std::string(kTools[i].icon) + "##beardbrush" + kTools[i].label;
        const bool on = S.tool == i;
        if (on) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        if (ImGui::Button(id.c_str(), ImVec2(w, 30.0f))) S.tool = on ? -1 : i;
        if (on) ImGui::PopStyleColor();
        uiProbeNote((std::string("Beard brush ") + kTools[i].label).c_str());
        uiProbeSetSelected(on);
        if (ImGui::IsItemHovered()) ui20::tip(kTools[i].label, nullptr, kTools[i].tip);
    }
    if (S.tool >= 0) {
        if (!bd.enabled) bd.enabled = true;
        ImGui::PushStyleColor(ImGuiCol_Text, kColTextMuted);
        ImGui::TextWrapped("%s: drag on the face. Alt orbits, [ ] sizes the brush.", kTools[S.tool].label);
        ImGui::PopStyleColor();
        hair20::pSlider("width", "Brush size", &S.radiusMm, 2.0f, 30.0f, 9.0f, "%.0f mm", ctx.fontMono);
        hair20::pSlider("density", "Brush strength", &S.strength, 0.05f, 1.0f, 0.6f, "%.2f", ctx.fontMono);
        ImGui::Checkbox("Both sides", &S.symmetry);
        if (bd.paint && !bd.paint->empty()) {
            ImGui::SameLine();
            if (ImGui::Button("Clear brush edits")) { bd.paint.reset(); anyCommit = true; }
        }
    }
    // ---- own styles
    ImGui::TextColored(kColTextDisabled, "My beards");
    ImGui::SetNextItemWidth(avail - 74.0f);
    ImGui::InputText("##BeardName", S.name, sizeof(S.name));
    uiProbeNote("Beard style name");
    ImGui::SameLine(0.0f, 4.0f);
    ImGui::BeginDisabled(!bd.enabled);
    if (ImGui::Button("Save##beardstyle", ImVec2(70.0f, 0.0f))) {
        std::string err;
        S.msgErr = !beardlib::save(dir(), S.name, bd, err);
        S.msg = S.msgErr ? err : "Saved " + beardlib::cleanName(S.name);
    }
    uiProbeNote("Save beard style");
    ImGui::EndDisabled();
    static std::vector<std::string> names;
    static double listed = -10.0;
    if (ImGui::GetTime() - listed > 1.0) { names = beardlib::list(dir()); listed = ImGui::GetTime(); }
    for (const std::string& n : names) {
        ImGui::PushID(n.c_str());
        if (ImGui::Button(n.c_str(), ImVec2(avail - 34.0f, 0.0f))) {
            std::string err;
            S.msgErr = !beardlib::load(dir(), n, bd, err);
            S.msg = S.msgErr ? err : "";
            anyCommit = true;
        }
        ImGui::SameLine(0.0f, 4.0f);
        if (ImGui::Button((std::string(fbicon::kTrash2) + "##del").c_str(), ImVec2(30.0f, 0.0f))) { beardlib::remove(dir(), n); listed = -10.0; }
        uiProbeNote(("Delete beard " + n).c_str());
        ImGui::PopID();
    }
    if (!S.msg.empty()) ImGui::TextColored(S.msgErr ? kColError : kColTextDisabled, "%s", S.msg.c_str());
    ImGui::Spacing();
}

}  // namespace beard21

static void drawBeardViewport(CharacterCreatorContext& ctx, CharacterCreatorUIState& ui, const ViewportMetrics& vm) {
    using namespace beard21;
    State& S = st();
    if (S.tool < 0) return;
    if (ui.rightTab != 4 || ui.meshEdit || !ctx.beard || !ctx.meshData || !ctx.camera) { S.tool = -1; return; }
    ImGuiIO& io = ImGui::GetIO();
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) && !S.painting) { S.tool = -1; return; }
    if (!io.WantTextInput) {
        if (ImGui::IsKeyPressed(ImGuiKey_LeftBracket)) S.radiusMm = std::max(2.0f, S.radiusMm / 1.15f);
        if (ImGui::IsKeyPressed(ImGuiKey_RightBracket)) S.radiusMm = std::min(30.0f, S.radiusMm * 1.15f);
    }
    const bool overUi = ImGui::IsWindowHovered(ImGuiHoveredFlags_AnyWindow) || gGizmoHot;
    glm::vec3 ro, rd, p, n, rest;
    const bool hit = (!overUi || S.painting) && !io.KeyAlt && mesh20::mouseRay(ctx, vm, ro, rd) && beardSurfaceHit(*ctx.meshData, ro, rd, p, n, rest);
    if (hit) {
        ImGui::SetNextFrameWantCaptureMouse(true);
        const glm::mat4 mvp = ctx.camera->projectionMatrix(float(vm.vw) / float(std::max(1, vm.vh))) * ctx.camera->viewMatrix() * ctx.headModel;
        const glm::vec3 t = glm::normalize(std::abs(n.y) < 0.9f ? glm::cross(n, glm::vec3(0, 1, 0)) : glm::cross(n, glm::vec3(1, 0, 0))), b = glm::cross(n, t);
        ImVec2 ring[48];
        for (int i = 0; i < 48; ++i) {
            const float a = float(i) / 48.0f * 6.2831853f;
            ring[i] = groom20::toScreen(mvp, vm, ctx.fbHeight, p + (t * std::cos(a) + b * std::sin(a)) * S.radiusMm * 0.001f);
        }
        static const ImU32 kCol[] = {IM_COL32(120, 220, 140, 255), IM_COL32(240, 110, 90, 255), IM_COL32(110, 180, 250, 255), IM_COL32(250, 190, 80, 255), IM_COL32(230, 230, 230, 255)};
        ImGui::GetForegroundDrawList()->AddPolyline(ring, 48, kCol[S.tool], ImDrawFlags_Closed, 1.8f);
    }
    if (hit && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        if (!S.painting) {   // a stroke edits its own copy: undo steps keep the one before it
            S.painting = true;
            S.live = ctx.beard->paint ? std::make_shared<BeardPaint>(*ctx.beard->paint) : std::make_shared<BeardPaint>();
        }
        const float k = std::min(1.0f, S.strength * std::min(0.1f, io.DeltaTime) * 9.0f);
        S.live->dab(rest, S.radiusMm * 0.001f, k, BeardPaint::Mode(S.tool));
        if (S.symmetry && std::abs(rest.x) > 0.001f) S.live->dab(glm::vec3(-rest.x, rest.y, rest.z), S.radiusMm * 0.001f, k, BeardPaint::Mode(S.tool));
        if (ImGui::GetTime() - S.lastBuild > 0.25) { S.live->touch(); S.lastBuild = ImGui::GetTime(); }   // re-grow while painting, not on every frame
        ctx.beard->paint = S.live;
        ctx.beard->enabled = true;
    } else if (S.painting && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        S.painting = false;
        S.live->touch();
        S.live.reset();
        gHistory.pushIfChanged(ctx);
    }
}
