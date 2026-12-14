#pragma once
// widget probe for GUI end-to-end tests (see src/UiProbe.cpp).
// structured control registry for the automation bridge (role, value, range, enabled, panel, stable id).
#include <cstdint>
#include <string>
#include <vector>

namespace fb {
void uiProbeEnable(bool on);
bool uiProbeEnabled();
void uiProbeNewFrame();                                  // call right after ImGui::NewFrame()
void uiProbeNote(const std::string& label);              // register the last item under a visible label (custom widgets)
void uiProbeRect(const std::string& label, float x0, float y0, float x1, float y1);   // non-ImGui handles (joints, keys)
void uiProbeSetSelected(bool selected);                  // selection/active state of the last item (custom tabs)
bool uiProbeFind(const std::string& label, int nth, float& x0, float& y0, float& x1, float& y1);   // screen rect (pixels)
std::vector<std::string> uiProbeVisibleLabels();

// ---- Phase 18 ----
struct UiControl {
    uint32_t id = 0;            // ImGui id: hash of the window/id stack, stable across frames and runs for the same UI path
    std::string label;          // visible label (text before "##"; icon glyph stripped, icon-only -> "##" name)
    bool icon = false;          // the control shows a Lucide icon
    std::string role;           // button | toggle | checkbox | slider | input | combo | tree | menu | tab | selectable | handle
    std::string panel;          // root window (e.g. "FBRightDock"), "##" stripped
    std::string window;         // innermost window/child name
    float x0 = 0, y0 = 0, x1 = 0, y1 = 0;   // visible (clipped) screen rect in framebuffer pixels
    float fx0 = 0, fy0 = 0, fx1 = 0, fy1 = 0;   // unclipped rect
    bool visible = false;       // submitted in the last frames
    bool clipped = false;       // partly or fully scrolled/clipped out
    bool enabled = true;
    bool selected = false;      // checked / selected / active tab
    bool focused = false;       // keyboard/active focus
    bool hovered = false;
    bool hasValue = false;
    bool numeric = false;
    bool valueStale = false;    // value last reported while visible (the control is clipped now)
    double value = 0, vmin = 0, vmax = 0;
    std::string text;           // displayed value text (slider format, input buffer, combo preview)
    int nth = 0;                // index among visible controls with the same label (duplicate disambiguation)
    std::vector<std::string> ops() const;   // operations the bridge supports on this control
};
std::vector<UiControl> uiProbeControls(bool includeHidden = false);
bool uiProbeById(uint32_t id, UiControl& out);
}  // namespace fb
