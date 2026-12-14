// Phase 20 UI kit: compact icon controls shared by every panel (docs/phase20_ui_design_system.md). Included by
// CharacterCreatorUI.cpp after the Phase 18 widgets. Icons are Lucide glyphs merged into the UI fonts (include/FBIcons.hpp);
// every icon-only control carries an accessible name ("<glyph>##Name"), which is what tooltips, the UI probe and the GUI
// tests use.
//
// Sizes: tool buttons 28 px (shelf / toolbars), 24 px (dense rows: transport, graph tools); 4 px radius; 2 px gaps inside a
// group, 8 px between groups. States: idle = transparent on the panel, hover = raised, active = selection fill + accent icon,
// disabled = muted icon.

namespace ui20 {

constexpr float kTool = 28.0f;    // standard square tool button
constexpr float kDense = 24.0f;   // dense rows

// Tooltip: bold name, optional shortcut (muted, right), optional one-line description.
static void tip(const char* name, const char* shortcut = nullptr, const char* desc = nullptr) {
    if (!ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort | ImGuiHoveredFlags_AllowWhenDisabled)) return;
    ImGui::BeginTooltip();
    ImGui::TextUnformatted(name);
    if (shortcut && *shortcut) {
        ImGui::SameLine(0.0f, 16.0f);
        ImGui::TextColored(kColTextDisabled, "%s", shortcut);
    }
    if (desc && *desc) {
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 22.0f);
        ImGui::TextColored(kColTextMuted, "%s", desc);
        ImGui::PopTextWrapPos();
    }
    ImGui::EndTooltip();
}

static void pushIconStyle(bool active, bool flat) {
    ImGui::PushStyleColor(ImGuiCol_Button, active ? kColAccentSoft : (flat ? ImVec4(0, 0, 0, 0) : kColSurface));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, active ? ImVec4(0.235f, 0.435f, 0.580f, 1.0f) : kColSurfaceHi);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, kColAccentSoft);
    ImGui::PushStyleColor(ImGuiCol_Border, active ? kColAccent : (flat ? ImVec4(0, 0, 0, 0) : kColBorderCol));
    ImGui::PushStyleColor(ImGuiCol_Text, active ? kColAccentHover : kColTextPrimary);
}

// Square icon-only button. name = accessible name (also the tooltip title).
static bool iconButton(const char* icon, const char* name, const char* shortcut = nullptr, const char* desc = nullptr,
                       bool active = false, float size = kTool, bool enabled = true, bool flat = true) {
    char id[160];
    std::snprintf(id, sizeof(id), "%s##%s", icon, name);
    if (!enabled) ImGui::BeginDisabled();
    pushIconStyle(active, flat);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0.5f, 0.5f));
    const bool hit = ImGui::Button(id, ImVec2(size, size));
    if (active) uiProbeSetSelected(true);   // an active toggle reads as selected; plain commands stay role "button"
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(5);
    if (!enabled) ImGui::EndDisabled();
    tip(name, shortcut, desc);
    return hit && enabled;
}

// Icon + short label (infrequent, destructive or unfamiliar actions where an icon alone would be ambiguous).
static bool iconLabelButton(const char* icon, const char* label, const char* shortcut = nullptr, const char* desc = nullptr,
                            bool active = false, ImVec2 size = ImVec2(0.0f, 0.0f), bool enabled = true, bool flat = false) {
    char id[200];
    std::snprintf(id, sizeof(id), "%s %s", icon, label);
    if (!enabled) ImGui::BeginDisabled();
    pushIconStyle(active, flat);
    if (size.y <= 0.0f) size.y = kTool;
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(6.0f, ImGui::GetStyle().FramePadding.y));
    const bool hit = ImGui::Button(id, size);
    if (active) uiProbeSetSelected(true);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(5);
    if (!enabled) ImGui::EndDisabled();
    if (desc || shortcut) {
        const char* h = std::strstr(label, "##");   // "Short##Accessible name": the tooltip names the full action
        tip(h ? h + 2 : label, shortcut, desc);
    }
    return hit && enabled;
}

struct Seg {
    const char* icon;     // may be nullptr (text-only segment)
    const char* label;    // short visible label (nullptr: icon-only, name used for the accessible name)
    const char* name;     // accessible name / tooltip title
    const char* desc;     // tooltip description (optional)
};

// Segmented control: one connected group, one active segment. Returns true when *idx changed.
static bool segmented(const char* id, int* idx, const Seg* segs, int n, float h = kTool, float minW = 0.0f) {
    bool changed = false;
    ImGui::PushID(id);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(1.0f, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(8.0f, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0.5f, 0.5f));
    for (int i = 0; i < n; ++i) {
        if (i) ImGui::SameLine();
        const Seg& s = segs[i];
        const bool active = (*idx == i);
        char lbl[200];
        if (s.icon && s.label) std::snprintf(lbl, sizeof(lbl), "%s %s##%s", s.icon, s.label, s.name);
        else if (s.icon) std::snprintf(lbl, sizeof(lbl), "%s##%s", s.icon, s.name);
        else std::snprintf(lbl, sizeof(lbl), "%s##%s", s.label ? s.label : s.name, s.name);
        ImGui::PushStyleColor(ImGuiCol_Button, active ? kColAccentSoft : kColSurface);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, active ? ImVec4(0.235f, 0.435f, 0.580f, 1.0f) : kColSurfaceHi);
        ImGui::PushStyleColor(ImGuiCol_Border, active ? kColAccent : kColBorderCol);
        ImGui::PushStyleColor(ImGuiCol_Text, active ? kColAccentHover : kColTextPrimary);
        float w = (s.label ? ImGui::CalcTextSize(lbl, nullptr, true).x + 16.0f : h);
        w = minW > 0.0f ? minW : w;   // minW > 0: equal fixed widths (the row fits its panel; long labels are clipped)
        if (ImGui::Button(lbl, ImVec2(w, h)) && *idx != i) { *idx = i; changed = true; }
        uiProbeNote(s.name);   // accessible name (the visible text may be a short form, e.g. "Graph" -> "Graph Editor")
        uiProbeSetSelected(active);
        ImGui::PopStyleColor(4);
        tip(s.name, nullptr, s.desc);
    }
    ImGui::PopStyleVar(3);
    ImGui::PopID();
    return changed;
}

// Thin vertical divider between tool groups on the current line.
static void vsep(float h = kTool) {
    ImGui::SameLine(0.0f, 6.0f);
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::GetWindowDrawList()->AddLine(ImVec2(p.x, p.y + 4.0f), ImVec2(p.x, p.y + h - 4.0f), kU32Border, 1.0f);
    ImGui::Dummy(ImVec2(1.0f, h));
    ImGui::SameLine(0.0f, 6.0f);
}

// Panel section title with an icon (12 px caps-free semibold, muted rule underneath).
static void sectionTitle(const char* icon, const char* title, ImFont* bold) {
    ScopedFont bf(bold);
    ImGui::TextColored(kColTextMuted, "%s", icon);
    ImGui::SameLine(0.0f, 6.0f);
    ImGui::TextUnformatted(title);
    ImVec2 a = ImGui::GetCursorScreenPos();
    ImGui::GetWindowDrawList()->AddLine(ImVec2(a.x, a.y - 2.0f), ImVec2(a.x + ImGui::GetContentRegionAvail().x, a.y - 2.0f), kU32Border);
}

// Compact list row: icon + label, full-width selectable (replaces walls of text buttons for presets/motions).
static bool listRow(const char* icon, const char* label, bool selected, const char* desc = nullptr, float h = 24.0f) {
    char lbl[200];
    std::snprintf(lbl, sizeof(lbl), "%s  %s", icon, label);
    ImGui::PushStyleColor(ImGuiCol_Header, kColAccentSoft);
    ImGui::PushStyleColor(ImGuiCol_HeaderHovered, kColSurfaceHi);
    ImGui::PushStyleVar(ImGuiStyleVar_SelectableTextAlign, ImVec2(0.0f, 0.5f));
    const bool hit = ImGui::Selectable(lbl, selected, 0, ImVec2(0.0f, h));
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(2);
    if (desc) tip(label, nullptr, desc);
    return hit;
}


// ------------------------------------------------------------------ colour controls (Phase 20)
// Approximate rendered colour of a hair fibre from its melanin (absorption: eumelanin / pheomelanin spectra after d'Eon et
// al. 2011, single pass through ~2 fibre diameters) - used for the picker field and swatches, not by the renderer.
static ImVec4 melaninColor(float eu, float pheo, float gray = 0.0f) {
    const float a[3] = {0.419f * eu + 0.187f * pheo, 0.697f * eu + 0.400f * pheo, 1.370f * eu + 1.050f * pheo};
    float c[3];
    for (int k = 0; k < 3; ++k) {
        const float lin = std::exp(-a[k] * 0.55f);
        c[k] = std::pow(std::clamp(lin * (1.0f - gray) + 0.78f * gray, 0.0f, 1.0f), 1.0f / 2.2f);
    }
    return ImVec4(c[0], c[1], c[2], 1.0f);
}

// one property row: label | colour field (swatch + hex). Click: picker popup (SV square + hue bar, hex / RGB inputs,
// original vs new, recent colours). Returns true while the colour changes; *committed on popup close.
static bool colorProperty(const char* label, float* rgb, bool* committed = nullptr) {
    static std::vector<ImVec4> recent;
    bool changed = false;
    ImGui::PushID(label);
    const float avail = ImGui::GetContentRegionAvail().x, h = ImGui::GetFrameHeight();
    const float labelW = std::floor(avail * 0.40f);
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    const char* idSep = std::strstr(label, "##");
    const std::string shown = idSep ? std::string(label, size_t(idSep - label)) : std::string(label);
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(ImVec4(0.78f, 0.80f, 0.84f, 1.0f), "%s", shown.c_str());
    ImGui::SetCursorScreenPos(ImVec2(p0.x + labelW, p0.y));
    const ImVec4 col(rgb[0], rgb[1], rgb[2], 1.0f);
    char hex[16];
    std::snprintf(hex, sizeof(hex), "#%02X%02X%02X", int(std::lround(std::clamp(rgb[0], 0.0f, 1.0f) * 255)), int(std::lround(std::clamp(rgb[1], 0.0f, 1.0f) * 255)),
                  int(std::lround(std::clamp(rgb[2], 0.0f, 1.0f) * 255)));
    const float fw = avail - labelW;
    if (ImGui::InvisibleButton("##field", ImVec2(fw, h))) { ImGui::OpenPopup("##picker"); }
    uiProbeNote(shown.c_str());
    ImDrawList* d = ImGui::GetWindowDrawList();
    const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
    const bool hov = ImGui::IsItemHovered();
    d->AddRectFilled(a, b, kU32InputBg, 3.0f);
    d->AddRectFilled(ImVec2(a.x + 3, a.y + 3), ImVec2(a.x + 3 + 28, b.y - 3), ImGui::GetColorU32(col), 2.0f);
    d->AddText(ImVec2(a.x + 38, a.y + (h - ImGui::GetFontSize()) * 0.5f), kU32TextMuted, hex);
    d->AddRect(a, b, hov ? kU32Accent : kU32Border, 3.0f);
    static float orig[3];
    if (ImGui::IsItemClicked()) { orig[0] = rgb[0]; orig[1] = rgb[1]; orig[2] = rgb[2]; }
    if (ImGui::BeginPopup("##picker")) {
        ImGui::TextUnformatted(shown.c_str());
        if (ImGui::ColorPicker3("##pick", rgb, ImGuiColorEditFlags_PickerHueBar | ImGuiColorEditFlags_DisplayHex | ImGuiColorEditFlags_DisplayRGB |
                                                    ImGuiColorEditFlags_NoSidePreview | ImGuiColorEditFlags_InputRGB))
            changed = true;
        ImGui::ColorButton("##orig", ImVec4(orig[0], orig[1], orig[2], 1), ImGuiColorEditFlags_NoTooltip, ImVec2(60, 20));
        if (ImGui::IsItemClicked()) { rgb[0] = orig[0]; rgb[1] = orig[1]; rgb[2] = orig[2]; changed = true; }
        tip("Original", nullptr, "Click to revert");
        ImGui::SameLine(0, 2);
        ImGui::ColorButton("##new", ImVec4(rgb[0], rgb[1], rgb[2], 1), ImGuiColorEditFlags_NoTooltip, ImVec2(60, 20));
        if (!recent.empty()) {
            ImGui::TextColored(kColTextDisabled, "Recent");
            for (size_t i = 0; i < recent.size(); ++i) {
                if (i) ImGui::SameLine(0, 3);
                ImGui::PushID(int(i));
                if (ImGui::ColorButton("##r", recent[i], ImGuiColorEditFlags_NoTooltip, ImVec2(18, 18))) { rgb[0] = recent[i].x; rgb[1] = recent[i].y; rgb[2] = recent[i].z; changed = true; }
                ImGui::PopID();
            }
        }
        ImGui::EndPopup();
    }
    ImGui::PopID();
    {   // one undo step per edit: commit when the mouse is released
        static bool pend = false;
        if (changed) pend = true;
        if (pend && !ImGui::IsMouseDown(0)) { pend = false; gSliderFieldCommit = true; }
    }
    if (changed && committed) *committed = true;
    if (changed) {
        const ImVec4 c(rgb[0], rgb[1], rgb[2], 1.0f);
        if (recent.empty() || std::abs(recent.front().x - c.x) + std::abs(recent.front().y - c.y) + std::abs(recent.front().z - c.z) > 0.02f) {
            recent.insert(recent.begin(), c);
            if (recent.size() > 8) recent.pop_back();
        }
    }
    return changed;
}

// Hair / brow colour by pigment: label | swatch + "Eu x / Pheo y"; popup = 2D melanin field (x eumelanin, y pheomelanin)
// with the natural shades marked, drag to choose; grey blend slider below. Returns true while it changes.
struct MelaninShade { const char* name; float eu, pheo; };
static bool melaninPicker(const char* label, float* eu, float* pheo, float euMax, float pheoMax, float* gray = nullptr) {
    static const MelaninShade kShades[] = {{"Black", 11.0f, 0.4f}, {"Dark brown", 8.0f, 0.5f}, {"Brown", 5.0f, 0.6f}, {"Light brown", 2.8f, 0.7f},
                                           {"Dark blonde", 1.6f, 0.8f}, {"Blonde", 0.7f, 0.6f}, {"Platinum", 0.25f, 0.15f}, {"Auburn", 4.0f, 2.2f},
                                           {"Copper red", 1.6f, 2.8f}, {"Strawberry", 0.9f, 1.6f}};
    bool changed = false;
    ImGui::PushID(label);
    const float avail = ImGui::GetContentRegionAvail().x, h = ImGui::GetFrameHeight();
    const float labelW = std::floor(avail * 0.40f);
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    const char* idSep = std::strstr(label, "##");
    const std::string shown = idSep ? std::string(label, size_t(idSep - label)) : std::string(label);
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(ImVec4(0.78f, 0.80f, 0.84f, 1.0f), "%s", shown.c_str());
    ImGui::SetCursorScreenPos(ImVec2(p0.x + labelW, p0.y));
    if (ImGui::InvisibleButton("##field", ImVec2(avail - labelW, h))) ImGui::OpenPopup("##mel");
    uiProbeNote(shown.c_str());
    {
        ImDrawList* d = ImGui::GetWindowDrawList();
        const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
        d->AddRectFilled(a, b, kU32InputBg, 3.0f);
        d->AddRectFilled(ImVec2(a.x + 3, a.y + 3), ImVec2(a.x + 31, b.y - 3), ImGui::GetColorU32(melaninColor(*eu, *pheo, gray ? *gray : 0.0f)), 2.0f);
        const char* name = "Custom";
        for (const auto& sh : kShades) if (std::abs(sh.eu - *eu) < 0.35f && std::abs(sh.pheo - *pheo) < 0.25f) name = sh.name;
        char t[64];
        std::snprintf(t, sizeof(t), "%s  (Eu %.1f / Ph %.1f)", name, *eu, *pheo);
        d->PushClipRect(a, b, true);
        d->AddText(ImVec2(a.x + 38, a.y + (h - ImGui::GetFontSize()) * 0.5f), kU32TextMuted, t);
        d->PopClipRect();
        d->AddRect(a, b, ImGui::IsItemHovered() ? kU32Accent : kU32Border, 3.0f);
    }
    if (ImGui::BeginPopup("##mel")) {
        ImGui::TextUnformatted(shown.c_str());
        ImGui::TextColored(kColTextDisabled, "x: eumelanin (dark)   y: pheomelanin (red)");
        const ImVec2 fs(260.0f, 170.0f);
        const ImVec2 o = ImGui::GetCursorScreenPos();
        ImGui::InvisibleButton("##melfield", fs);
        ImDrawList* d = ImGui::GetWindowDrawList();
        const int NX = 40, NY = 26;
        for (int i = 0; i < NX; ++i)
            for (int j = 0; j < NY; ++j) {
                const float e = euMax * (float(i) + 0.5f) / NX, ph = pheoMax * (1.0f - (float(j) + 0.5f) / NY);
                d->AddRectFilled(ImVec2(o.x + fs.x * i / NX, o.y + fs.y * j / NY), ImVec2(o.x + fs.x * (i + 1) / NX + 1, o.y + fs.y * (j + 1) / NY + 1),
                                 ImGui::GetColorU32(melaninColor(e, ph)));
            }
        if (ImGui::IsItemActive()) {
            const ImVec2 m = ImGui::GetIO().MousePos;
            *eu = std::clamp((m.x - o.x) / fs.x, 0.0f, 1.0f) * euMax;
            *pheo = (1.0f - std::clamp((m.y - o.y) / fs.y, 0.0f, 1.0f)) * pheoMax;
            changed = true;
        }
        for (const auto& sh : kShades) {
            const ImVec2 c(o.x + sh.eu / euMax * fs.x, o.y + (1.0f - sh.pheo / pheoMax) * fs.y);
            d->AddCircle(c, 3.0f, IM_COL32(255, 255, 255, 140), 10, 1.0f);
            if (std::abs(ImGui::GetIO().MousePos.x - c.x) < 6 && std::abs(ImGui::GetIO().MousePos.y - c.y) < 6) ImGui::SetTooltip("%s", sh.name);
        }
        const ImVec2 cur(o.x + *eu / euMax * fs.x, o.y + (1.0f - *pheo / pheoMax) * fs.y);
        d->AddCircle(cur, 6.0f, IM_COL32(0, 0, 0, 220), 16, 2.5f);
        d->AddCircle(cur, 6.0f, IM_COL32(255, 255, 255, 255), 16, 1.2f);
        ImGui::TextColored(kColTextDisabled, "Natural shades");
        for (size_t i = 0; i < sizeof(kShades) / sizeof(kShades[0]); ++i) {
            if (i % 5) ImGui::SameLine(0, 3);
            ImGui::PushID(int(i));
            if (ImGui::ColorButton("##sh", melaninColor(kShades[i].eu, kShades[i].pheo), ImGuiColorEditFlags_NoTooltip, ImVec2(48, 16))) {
                *eu = kShades[i].eu; *pheo = kShades[i].pheo; changed = true;
            }
            tip(kShades[i].name);
            ImGui::PopID();
        }
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(6.0f, 2.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_GrabMinSize, 8.0f);
        ImGui::SetNextItemWidth(fs.x - 80.0f);
        if (ImGui::SliderFloat("Eumelanin", eu, 0.0f, euMax, "%.2f")) changed = true;
        ImGui::SetNextItemWidth(fs.x - 80.0f);
        if (ImGui::SliderFloat("Pheomelanin", pheo, 0.0f, pheoMax, "%.2f")) changed = true;
        if (gray) { ImGui::SetNextItemWidth(fs.x - 80.0f); if (ImGui::SliderFloat("Grey", gray, 0.0f, 1.0f, "%.2f")) changed = true; }
        ImGui::PopStyleVar(2);
        ImGui::EndPopup();
    }
    ImGui::PopID();
    {
        static bool pend = false;
        if (changed) pend = true;
        if (pend && !ImGui::IsMouseDown(0)) { pend = false; gSliderFieldCommit = true; }
    }
    return changed;
}

// Compact CC4/Blender-style interactive badge pill with icon, optional short text, and tooltip
static bool badgePill(const char* id, const char* icon, const char* text, const char* tooltip,
                      bool active, ImVec4 accentCol = kColAccent) {
    ImGui::PushID(id);
    const ImVec2 pad(text && *text ? 7.0f : 5.0f, 3.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 10.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, pad);
    ImGui::PushStyleColor(ImGuiCol_Button, active ? ImVec4(accentCol.x, accentCol.y, accentCol.z, 0.22f) : kColSurface);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, active ? ImVec4(accentCol.x, accentCol.y, accentCol.z, 0.34f) : kColSurfaceHi);
    ImGui::PushStyleColor(ImGuiCol_Border, active ? accentCol : kColBorderCol);
    ImGui::PushStyleColor(ImGuiCol_Text, active ? accentCol : kColTextPrimary);
    char lbl[96];
    if (icon && *icon && text && *text) std::snprintf(lbl, sizeof(lbl), "%s %s", icon, text);
    else if (icon && *icon) std::snprintf(lbl, sizeof(lbl), "%s", icon);
    else std::snprintf(lbl, sizeof(lbl), "%s", text ? text : "");
    const bool hit = ImGui::Button(lbl, ImVec2(0.0f, kDense));
    uiProbeSetSelected(active);
    if (text && *text) uiProbeNote(text);
    ImGui::PopStyleColor(4);
    ImGui::PopStyleVar(2);
    if (tooltip && *tooltip && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
        ImGui::BeginTooltip();
        ImGui::PushTextWrapPos(240.0f);
        ImGui::TextUnformatted(tooltip);
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
    ImGui::PopID();
    return hit;
}

// Ultra-compact inline 16x16 icon badge (for Lock / Favorite / Reset / Visible / Delete rows)
static bool miniIconBadge(const char* id, const char* icon, const char* tooltip, bool active, float sz = 16.0f) {
    ImGui::PushID(id);
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    const bool hit = ImGui::InvisibleButton("##mb", ImVec2(sz, sz));
    const bool hov = ImGui::IsItemHovered();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (active || hov) {
        dl->AddRectFilled(p0, ImVec2(p0.x + sz, p0.y + sz),
                          active ? IM_COL32(56, 189, 248, 52) : IM_COL32(72, 82, 98, 120), 4.0f);
    }
    const ImVec2 ts = ImGui::CalcTextSize(icon ? icon : "");
    const ImU32 col = active ? kU32Accent : (hov ? kU32TextPrimary : IM_COL32(138, 146, 160, 210));
    dl->AddText(ImVec2(p0.x + (sz - ts.x) * 0.5f, p0.y + (sz - ts.y) * 0.5f), col, icon ? icon : "");
    if (tooltip && *tooltip && hov) {
        ImGui::SetTooltip("%s", tooltip);
    }
    ImGui::PopID();
    return hit;
}

}  // namespace ui20
