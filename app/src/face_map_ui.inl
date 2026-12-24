// The muscle map of Edit Facial (Character Creator's "Muscle" page): a clay head with its wire, every muscle a soft patch that
// lights up under the pointer and is pulled with the mouse. Pictures from pipeline/gen_face_map.py (assets/ui/face_map); without
// them the same muscles are drawn as plain patches. The motion itself is moveFaceMuscle (FaceMuscles.hpp).

static GLuint faceMapTex(const std::string& file) {
    static std::map<std::string, GLuint> cache;
    auto it = cache.find(file);
    if (it != cache.end()) return it->second;
    GLuint tex = 0;
    const std::string rel = "ui/face_map/" + file;
    if (cc::assets::exists(rel)) {
        int w = 0, h = 0, n = 0;
        stbi_set_flip_vertically_on_load(false);
        if (unsigned char* px = stbi_load(cc::assets::resolve(rel).string().c_str(), &w, &h, &n, 4)) {
            glGenTextures(1, &tex);
            glBindTexture(GL_TEXTURE_2D, tex);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
            glGenerateMipmap(GL_TEXTURE_2D);
            glBindTexture(GL_TEXTURE_2D, 0);
            stbi_image_free(px);
        }
    }
    return cache[file] = tex;
}

static int faceMapHit(float u, float v) {   // muscle under a point of the picture
    static int w = 0, h = 0;
    static std::vector<unsigned char> idx;
    static bool tried = false;
    if (!tried) {
        tried = true;
        int n = 0;
        stbi_set_flip_vertically_on_load(false);
        if (cc::assets::exists("ui/face_map/zones.png"))
            if (unsigned char* px = stbi_load(cc::assets::resolve("ui/face_map/zones.png").string().c_str(), &w, &h, &n, 1)) { idx.assign(px, px + size_t(w) * size_t(h)); stbi_image_free(px); }
    }
    if (u < 0 || v < 0 || u >= 1 || v >= 1) return -1;
    if (!idx.empty())
        for (int r : {0, 3, 6}) for (int dy = -r; dy <= r; dy += std::max(1, r)) for (int dx = -r; dx <= r; dx += std::max(1, r)) {   // thin patches are forgiving
            const int x = std::clamp(int(u * float(w)) + dx, 0, w - 1), y = std::clamp(int(v * float(h)) + dy, 0, h - 1);
            if (const int z = idx[size_t(y) * size_t(w) + size_t(x)]) return z - 1;
        }
    if (!idx.empty()) return -1;
    for (int i = 0; i < kFaceMuscleCount; ++i) {
        const FaceMuscle& m = kFaceMuscles[i];
        const float a = (u - m.cx) / m.rx, b = (v - m.cy) / m.ry;
        if (a * a + b * b < 1.0f) return i;
    }
    return -1;
}

static void drawMuscleMap(CharacterCreatorContext& ctx, CharacterCreatorUIState& ui, bool& anyCommit) {
    const float w = ImGui::GetContentRegionAvail().x, ih = std::min(w * 560.0f / 480.0f, 330.0f), iw = ih * 480.0f / 560.0f;
    const ImVec2 o = ImGui::GetCursorScreenPos(), a(o.x + (w - iw) * 0.5f, o.y), b(a.x + iw, a.y + ih);
    ImGui::InvisibleButton("##MuscleMapPad", ImVec2(w, ih));
    uiProbeNote("Muscle map");
    const bool hovered = ImGui::IsItemHovered(), active = ImGui::IsItemActive();
    ImDrawList* d = ImGui::GetWindowDrawList();
    d->AddRectFilled(o, ImVec2(o.x + w, o.y + ih), IM_COL32(26, 28, 32, 255), 6.0f);
    const GLuint clay = faceMapTex("clay.png");
    if (clay) d->AddImage((ImTextureID)(intptr_t)clay, a, b);
    const ImVec2 m = ImGui::GetIO().MousePos;
    const int over = hovered && !active ? faceMapHit((m.x - a.x) / iw, (m.y - a.y) / ih) : -1;
    static bool pulling = false;
    if (ImGui::IsItemActivated()) {
        const ImVec2 c = ImGui::GetIO().MouseClickedPos[0];
        const int z = faceMapHit((c.x - a.x) / iw, (c.y - a.y) / ih);
        pulling = z >= 0;
        if (z >= 0) ui.activeMuscleZone = z;
    }
    auto paint = [&](int z, ImU32 col) {
        char f[16];
        std::snprintf(f, sizeof(f), "z%02d.png", z);
        const FaceMuscle& mu = kFaceMuscles[z];
        const GLuint t = clay ? faceMapTex(f) : 0;
        if (t) d->AddImage((ImTextureID)(intptr_t)t, a, b, ImVec2(0, 0), ImVec2(1, 1), col);
        else d->AddEllipseFilled(ImVec2(a.x + mu.cx * iw, a.y + mu.cy * ih), ImVec2(mu.rx * iw, mu.ry * ih), col);
    };
    const int act = ui.activeMuscleZone;
    for (int z = 0; z < kFaceMuscleCount; ++z) {
        const FaceMuscle& mu = kFaceMuscles[z];
        const auto with = [&](int k) { return k >= 0 && k < kFaceMuscleCount && (z == k || (ui.muscleSymmetry && kFaceMuscles[k].mirror == z)); };
        // green: selected; blue: under the pointer; amber: contracted at the moment, as strong as it is
        float use = 0.0f;
        for (const auto& c : faceMuscleControls(*ctx.expr, z, false).own) use = std::max(use, std::abs(*c.value) / std::max(c.hi, 1e-3f));
        if (!clay) paint(z, IM_COL32(120, 128, 140, 70));
        if (use > 0.02f && !with(act)) paint(z, IM_COL32(240, 176, 72, int(40 + 90 * std::min(1.0f, use))));
        if (with(act)) paint(z, active && pulling ? IM_COL32(120, 240, 90, 190) : IM_COL32(110, 214, 84, 145));
        if (with(over) && !with(act)) paint(z, IM_COL32(86, 178, 240, 120));
        uiProbeRect(std::string("muscle:") + mu.name, a.x + mu.cx * iw - 5, a.y + mu.cy * ih - 4, a.x + mu.cx * iw + 5, a.y + mu.cy * ih + 4);
    }
    if (over >= 0) { ImGui::SetMouseCursor(ImGuiMouseCursor_Hand); ImGui::SetTooltip("%s\n%s", kFaceMuscles[over].name, kFaceMuscles[over].motion); }
    if (active && pulling && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0.5f)) {
        const ImVec2 dl = ImGui::GetIO().MouseDelta;
        const float k = 1.0f / 120.0f, sideSign = kFaceMuscles[act].cx < 0.499f ? -1.0f : 1.0f;     // outwards is away from the nose
        moveFaceMuscle(*ctx.expr, act, -dl.y * k, dl.x * k * sideSign, ui.muscleSymmetry);
        if (dl.x != 0.0f || dl.y != 0.0f) ctx.dirtyGeometry = true;
        if (std::hypot(m.x - ImGui::GetIO().MouseClickedPos[0].x, m.y - ImGui::GetIO().MouseClickedPos[0].y) > 2.0f)
            d->AddLine(ImGui::GetIO().MouseClickedPos[0], m, IM_COL32(120, 240, 90, 220), 2.0f);
    }
    if (ImGui::IsItemDeactivated() && pulling) { anyCommit = true; pulling = false; }
    if (ctx.fontSmall) {
        ScopedFont sm(ctx.fontSmall);
        d->AddText(ImVec2(o.x + 7, o.y + 5), kU32TextDisabled, "R");
        d->AddText(ImVec2(o.x + w - 15, o.y + 5), kU32TextDisabled, "L");
    }
}
