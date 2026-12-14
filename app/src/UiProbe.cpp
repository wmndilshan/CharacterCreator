// UI probe for GUI end-to-end tests. Dear ImGui's test-engine hooks (IMGUI_ENABLE_TEST_ENGINE) report every
// item's id, label and screen rectangle; this records them per frame so the replay harness can click, drag and set
// widgets by their visible label through the real GLFW input path (no direct state pokes).
// the same records also carry the role, enabled state, value/range (ImGuiTestEngineHook_ItemValue, a small
// FaceBuilder addition to the vendored ImGui), parent panel and selection, exposed to the automation bridge.
#include "UiProbe.hpp"

#include "imgui.h"
#include "imgui_internal.h"

#include <algorithm>
#include <cstdarg>
#include <cstring>
#include <map>
#include <unordered_map>

namespace {
struct Rec {
    ImRect bb, full;
    std::string label, window, panel;
    int frame = -1;
    ImGuiItemStatusFlags status = 0;
    bool disabled = false, custom = false, rectOnly = false, selectedSet = false, selected = false;
    bool hasValue = false, numeric = false;
    int valueFrame = -1;
    double v = 0, lo = 0, hi = 0;
    std::string text;
    bool icon = false;          // label starts with a Lucide icon glyph
};
std::unordered_map<ImGuiID, Rec> gItems;
std::unordered_map<std::string, std::vector<ImGuiID>> gByLabel;
int gFrame = 0;
bool gEnabled = false;

// icon glyphs live in the Unicode Private Use Area (Lucide, U+E000-U+F8FF: UTF-8 lead byte 0xEE/0xEF).
bool startsWithIcon(const char* s) {
    const unsigned char c = static_cast<unsigned char>(s ? s[0] : 0);
    return c == 0xEE || c == 0xEF;
}
std::string visible(const char* label, bool* icon = nullptr) {
    if (!label) return {};
    const char* hash = std::strstr(label, "##");
    std::string v = hash ? std::string(label, size_t(hash - label)) : std::string(label);
    if (!startsWithIcon(v.c_str())) return v;
    if (icon) *icon = true;
    // "<icon>##Name" and "<icon> Short##Name" -> "Name" (the accessible name is the id text); "<icon> Label" -> "Label"
    if (hash) {
        const char* s = hash;
        while (*s == '#') ++s;
        if (*s) return s;
    }
    size_t k = 3;
    while (k < v.size() && v[k] == ' ') ++k;
    return k < v.size() ? v.substr(k) : std::string();
}
std::string winName(const ImGuiWindow* w) {
    if (!w) return {};
    std::string n = w->Name;
    if (n.rfind("##", 0) == 0) n = n.substr(2);
    return n;
}
void index(ImGuiID id, Rec& r, const std::string& v) {
    if (r.label == v) return;
    r.label = v;
    auto& ids = gByLabel[v];
    if (std::find(ids.begin(), ids.end(), id) == ids.end()) ids.push_back(id);
}
void placeIn(Rec& r, ImGuiContext* ctx) {
    if (ctx && ctx->CurrentWindow) {
        r.window = winName(ctx->CurrentWindow);
        r.panel = winName(ctx->CurrentWindow->RootWindow);
    }
}
double toDouble(ImGuiDataType t, const void* p) {
    if (!p) return 0.0;
    switch (t) {
        case ImGuiDataType_S8: return *(const ImS8*)p;
        case ImGuiDataType_U8: return *(const ImU8*)p;
        case ImGuiDataType_S16: return *(const ImS16*)p;
        case ImGuiDataType_U16: return *(const ImU16*)p;
        case ImGuiDataType_S32: return *(const ImS32*)p;
        case ImGuiDataType_U32: return *(const ImU32*)p;
        case ImGuiDataType_S64: return double(*(const ImS64*)p);
        case ImGuiDataType_U64: return double(*(const ImU64*)p);
        case ImGuiDataType_Float: return *(const float*)p;
        case ImGuiDataType_Double: return *(const double*)p;
        default: return 0.0;
    }
}
}  // namespace

void ImGuiTestEngineHook_ItemAdd(ImGuiContext* ctx, ImGuiID id, const ImRect& bb, const ImGuiLastItemData* item) {
    Rec& r = gItems[id];
    // only the visible part counts: an item scrolled out of its window's clip rect is not clickable (tests must scroll/search)
    ImRect vis = bb;
    if (ctx && ctx->CurrentWindow) vis.ClipWithFull(ctx->CurrentWindow->ClipRect);
    r.bb = vis;
    r.full = bb;
    // role/value/status are sticky: a clipped (scrolled-out) widget returns before its info/value hooks, and must keep the
    // role it showed when visible; valueFrame tells whether the value is from this frame
    r.frame = gFrame;
    r.disabled = item ? (item->ItemFlags & ImGuiItemFlags_Disabled) != 0 : (ctx && (ctx->CurrentItemFlags & ImGuiItemFlags_Disabled));
    placeIn(r, ctx);
}

void ImGuiTestEngineHook_ItemInfo(ImGuiContext*, ImGuiID id, const char* label, ImGuiItemStatusFlags flags) {
    bool icon = false;
    std::string v = visible(label, &icon);
    if (v.empty() && label && label[0] == '#' && label[1] == '#') {   // hidden label -> its id text ("##dur" -> "dur")
        const char* s = label;
        while (*s == '#') ++s;
        v = s;
    }
    auto it = gItems.find(id);
    if (it == gItems.end()) return;
    it->second.status = flags;
    it->second.icon = icon;
    if (v.empty()) return;
    index(id, it->second, v);
}

void ImGuiTestEngineHook_ItemValue(ImGuiContext*, ImGuiID id, ImGuiDataType t, const void* p, const void* lo, const void* hi, const char* text) {
    auto it = gItems.find(id);
    if (it == gItems.end()) return;
    Rec& r = it->second;
    r.hasValue = true;
    r.valueFrame = gFrame;
    r.numeric = (t < ImGuiDataType_COUNT && t != ImGuiDataType_String && t != ImGuiDataType_Bool && p != nullptr);
    if (r.numeric) { r.v = toDouble(t, p); r.lo = toDouble(t, lo); r.hi = toDouble(t, hi); }
    r.text = text ? std::string(text).substr(0, 256) : std::string();
}

void ImGuiTestEngineHook_Log(ImGuiContext*, const char*, ...) {}

const char* ImGuiTestEngine_FindItemDebugLabel(ImGuiContext*, ImGuiID id) {
    auto it = gItems.find(id);
    return it == gItems.end() ? nullptr : it->second.label.c_str();
}

namespace fb {

void uiProbeEnable(bool on) { gEnabled = on; }
bool uiProbeEnabled() { return gEnabled; }

void uiProbeNewFrame() {
    ++gFrame;
    if (ImGuiContext* g = ImGui::GetCurrentContext()) g->TestEngineHookItems = gEnabled;
}

void uiProbeNote(const std::string& label) {
    if (!gEnabled || label.empty()) return;
    ImGuiContext& g = *ImGui::GetCurrentContext();
    const ImGuiID id = g.LastItemData.ID ? g.LastItemData.ID : ImGui::GetID(label.c_str());
    Rec& r = gItems[id];
    r.full = g.LastItemData.Rect;
    r.bb = r.full;
    if (g.CurrentWindow) r.bb.ClipWithFull(g.CurrentWindow->ClipRect);   // scrolled-out widgets are not clickable
    r.frame = gFrame;
    r.custom = true;
    placeIn(r, &g);
    index(id, r, label);
}

void uiProbeRect(const std::string& label, float x0, float y0, float x1, float y1) {
    if (!gEnabled || label.empty()) return;
    const ImGuiID id = ImHashStr(label.c_str());
    Rec& r = gItems[id];
    r.bb = ImRect(x0, y0, x1, y1);
    r.full = r.bb;
    r.frame = gFrame;
    r.custom = true;
    r.rectOnly = true;   // drawn handle (joint, key, gizmo): no ImGui item behind it
    r.disabled = false;
    if (ImGuiContext* g = ImGui::GetCurrentContext()) placeIn(r, g);
    index(id, r, label);
}

void uiProbeSetSelected(bool selected) {
    if (!gEnabled) return;
    ImGuiContext& g = *ImGui::GetCurrentContext();
    auto it = gItems.find(g.LastItemData.ID);
    if (it == gItems.end()) return;
    it->second.selectedSet = true;
    it->second.selected = selected;
}

bool uiProbeFind(const std::string& label, int nth, float& x0, float& y0, float& x1, float& y1) {
    auto it = gByLabel.find(label);
    if (it == gByLabel.end()) return false;
    int k = 0;
    for (ImGuiID id : it->second) {
        const Rec& r = gItems[id];
        if (r.frame < gFrame - 2 || r.label != label) continue;   // only items submitted in the last frames
        if (r.bb.GetWidth() <= 0.0f || r.bb.GetHeight() <= 0.0f) continue;
        if (k++ == nth) { x0 = r.bb.Min.x; y0 = r.bb.Min.y; x1 = r.bb.Max.x; y1 = r.bb.Max.y; return true; }
    }
    return false;
}

std::vector<std::string> uiProbeVisibleLabels() {
    std::vector<std::string> out;
    for (const auto& kv : gByLabel)
        for (ImGuiID id : kv.second)
            if (gItems[id].frame >= gFrame - 2) { out.push_back(kv.first); break; }
    return out;
}

std::vector<std::string> UiControl::ops() const {
    if (!enabled) return {};
    if (role == "slider") return {"click", "set_value", "drag", "hover", "scroll"};
    if (role == "input") return {"click", "type_text", "hover"};
    if (role == "combo") return {"click", "select_option", "hover"};
    if (role == "handle") return {"click", "drag", "hover"};
    return {"click", "double_click", "hover", "scroll"};
}

static UiControl toControl(ImGuiID id, const Rec& r) {
    UiControl c;
    c.id = id;
    c.label = r.label;
    c.icon = r.icon;
    c.panel = r.panel;
    c.window = r.window;
    c.x0 = r.bb.Min.x; c.y0 = r.bb.Min.y; c.x1 = r.bb.Max.x; c.y1 = r.bb.Max.y;
    c.fx0 = r.full.Min.x; c.fy0 = r.full.Min.y; c.fx1 = r.full.Max.x; c.fy1 = r.full.Max.y;
    c.visible = r.frame >= gFrame - 2;
    const float fullA = r.full.GetWidth() * r.full.GetHeight();
    const float visA = std::max(0.0f, r.bb.GetWidth()) * std::max(0.0f, r.bb.GetHeight());
    c.clipped = fullA > 0.0f && visA < fullA * 0.98f;
    c.enabled = !r.disabled;
    c.selected = r.selectedSet ? r.selected : (r.status & ImGuiItemStatusFlags_Checked) != 0;
    c.hasValue = r.hasValue;
    c.numeric = r.numeric;
    c.value = r.v; c.vmin = r.lo; c.vmax = r.hi;
    c.valueStale = r.hasValue && r.valueFrame < gFrame - 2;
    c.text = r.text;
    if (ImGuiContext* g = ImGui::GetCurrentContext()) { c.focused = g->ActiveId == id || g->NavId == id; c.hovered = g->HoveredId == id; }
    if (r.rectOnly) c.role = "handle";
    else if (r.hasValue && r.numeric) c.role = "slider";
    else if (r.hasValue && (r.status & ImGuiItemStatusFlags_Inputable)) c.role = "input";
    else if (r.hasValue && (r.status & ImGuiItemStatusFlags_Openable)) c.role = "combo";
    else if (r.hasValue) c.role = "combo";
    else if (r.status & ImGuiItemStatusFlags_Openable) c.role = (r.panel.rfind("##Menu", 0) == 0 || r.window.rfind("##Menu", 0) == 0) ? "menu" : "tree";
    else if (r.status & ImGuiItemStatusFlags_Checkable) c.role = "checkbox";
    else if (r.selectedSet) c.role = "tab";
    else if (r.status & ImGuiItemStatusFlags_Checked) c.role = "selectable";
    else if (r.custom) c.role = "custom";
    else c.role = "button";
    return c;
}

std::vector<UiControl> uiProbeControls(bool includeHidden) {
    std::vector<UiControl> out;
    std::map<std::string, int> seen;
    // stable order: top-to-bottom, left-to-right within the visible set
    std::vector<std::pair<ImGuiID, const Rec*>> items;
    for (const auto& kv : gItems)
        if (!kv.second.label.empty() && (includeHidden || kv.second.frame >= gFrame - 2)) items.push_back({kv.first, &kv.second});
    std::sort(items.begin(), items.end(), [](const auto& a, const auto& b) {
        if (std::abs(a.second->full.Min.y - b.second->full.Min.y) > 2.0f) return a.second->full.Min.y < b.second->full.Min.y;
        return a.second->full.Min.x < b.second->full.Min.x;
    });
    for (auto& [id, r] : items) {
        UiControl c = toControl(id, *r);
        if (c.visible && c.x1 > c.x0 && c.y1 > c.y0) c.nth = seen[c.label]++;
        else c.nth = -1;
        out.push_back(std::move(c));
    }
    return out;
}

bool uiProbeById(uint32_t id, UiControl& out) {
    auto it = gItems.find(id);
    if (it == gItems.end() || it->second.label.empty()) return false;
    out = toControl(id, it->second);
    return true;
}

}  // namespace fb
