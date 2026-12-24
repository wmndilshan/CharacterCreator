// Phase 20 Hair Builder: build a groom from scratch on the parametric fbhair StyleSpec instead of picking templates.
//   - Silhouette editor: profile + front schematic of THIS spec with draggable handles (lengths, fringe, hairline, nape,
//     cut line, part, root volume). Values change live; the strands regenerate when the drag ends.
//   - Gathers: any number of ponytails / buns / braids / scalp braids placed on a top-down head map (drag the anchors).
//   - Picture choices for part, flow and curl type; pictogram sliders for the rest; validation from fbh::validate.
// Included by CharacterCreatorUI.cpp after pictograms.inl. Typed equivalents: hair.set, hair.layout, hair.ties, hair.new.

namespace hair20 {

static const ImU32 kSkin = IM_COL32(120, 126, 136, 255);
static const ImU32 kHair = IM_COL32(176, 132, 82, 255);
static const ImU32 kHairFill = IM_COL32(176, 132, 82, 70);
static const ImU32 kHandle = IM_COL32(240, 170, 70, 255);
static const ImU32 kSel = IM_COL32(75, 157, 215, 255);
static const ImU32 kBg = IM_COL32(24, 27, 32, 255);

using DrawFn = void (*)(ImDrawList*, ImVec2 o, float s);

// picture toggle: a square drawn button with an accessible name (probe) and a tooltip
static bool picButton(const char* name, DrawFn fn, bool selected, float size, const char* desc = nullptr) {
    ImGui::PushID(name);
    const ImVec2 o = ImGui::GetCursorScreenPos();
    const bool hit = ImGui::InvisibleButton("##pic", ImVec2(size, size));
    uiProbeNote(name);
    uiProbeSetSelected(selected);
    const bool hov = ImGui::IsItemHovered();
    ImDrawList* d = ImGui::GetWindowDrawList();
    d->AddRectFilled(o, ImVec2(o.x + size, o.y + size), selected ? IM_COL32(38, 62, 86, 255) : (hov ? IM_COL32(40, 44, 52, 255) : kBg), 4.0f);
    d->AddRect(o, ImVec2(o.x + size, o.y + size), selected ? kSel : IM_COL32(58, 63, 72, 255), 4.0f, 0, selected ? 2.0f : 1.0f);
    fn(d, ImVec2(o.x + size * 0.1f, o.y + size * 0.1f), size * 0.8f);
    if (hov) ui20::tip(name, nullptr, desc);
    ImGui::PopID();
    return hit;
}

// ---- small schematic glyphs (unit box o..o+s) ----
static void headBack(ImDrawList* d, ImVec2 o, float s) { d->AddCircle(ImVec2(o.x + s * 0.5f, o.y + s * 0.36f), s * 0.26f, kSkin, 20, 1.4f); }
static void gPonytail(ImDrawList* d, ImVec2 o, float s) {
    headBack(d, o, s);
    d->AddRectFilled(ImVec2(o.x + s * 0.45f, o.y + s * 0.44f), ImVec2(o.x + s * 0.55f, o.y + s * 0.50f), kHandle, 1.0f);
    d->AddBezierCubic(ImVec2(o.x + s * 0.5f, o.y + s * 0.5f), ImVec2(o.x + s * 0.60f, o.y + s * 0.70f), ImVec2(o.x + s * 0.44f, o.y + s * 0.82f),
                      ImVec2(o.x + s * 0.52f, o.y + s * 0.98f), kHair, s * 0.09f);
}
static void gBun(ImDrawList* d, ImVec2 o, float s) {
    headBack(d, o, s);
    d->AddCircleFilled(ImVec2(o.x + s * 0.5f, o.y + s * 0.20f), s * 0.14f, kHair, 16);
    d->AddCircle(ImVec2(o.x + s * 0.5f, o.y + s * 0.20f), s * 0.07f, IM_COL32(120, 88, 52, 255), 12, 1.2f);
}
static void gBraid(ImDrawList* d, ImVec2 o, float s) {
    headBack(d, o, s);
    for (int i = 0; i < 5; ++i) {
        const float y = o.y + s * (0.52f + i * 0.095f);
        d->AddEllipseFilled(ImVec2(o.x + s * (i % 2 ? 0.47f : 0.53f), y), ImVec2(s * 0.07f, s * 0.05f), kHair, i % 2 ? 0.5f : -0.5f, 10);
    }
}
static void gScalpBraid(ImDrawList* d, ImVec2 o, float s) {
    headBack(d, o, s);
    for (int i = 0; i < 6; ++i) {
        const float y = o.y + s * (0.14f + i * 0.085f);
        d->AddEllipseFilled(ImVec2(o.x + s * (i % 2 ? 0.47f : 0.53f), y), ImVec2(s * 0.06f, s * 0.04f), kHair, i % 2 ? 0.5f : -0.5f, 10);
    }
    d->AddBezierQuadratic(ImVec2(o.x + s * 0.5f, o.y + s * 0.62f), ImVec2(o.x + s * 0.56f, o.y + s * 0.8f), ImVec2(o.x + s * 0.5f, o.y + s * 0.97f), kHair, s * 0.07f);
}
static void topHead(ImDrawList* d, ImVec2 o, float s) {
    const ImVec2 c(o.x + s * 0.5f, o.y + s * 0.52f);
    d->AddEllipse(c, ImVec2(s * 0.34f, s * 0.42f), kSkin, 0.0f, 24, 1.4f);
    d->AddTriangleFilled(ImVec2(c.x - s * 0.06f, o.y + s * 0.11f), ImVec2(c.x + s * 0.06f, o.y + s * 0.11f), ImVec2(c.x, o.y + s * 0.02f), kSkin);
}
static void gPartNone(ImDrawList* d, ImVec2 o, float s) {
    topHead(d, o, s);
    for (int i = -2; i <= 2; ++i) d->AddLine(ImVec2(o.x + s * (0.5f + i * 0.08f), o.y + s * 0.22f), ImVec2(o.x + s * (0.5f + i * 0.1f), o.y + s * 0.5f), kHair, 1.2f);
}
static void gPartCenter(ImDrawList* d, ImVec2 o, float s) {
    topHead(d, o, s);
    d->AddLine(ImVec2(o.x + s * 0.5f, o.y + s * 0.14f), ImVec2(o.x + s * 0.5f, o.y + s * 0.6f), kHandle, 2.0f);
    for (int i = 1; i <= 2; ++i)
        for (int sg : {-1, 1}) d->AddLine(ImVec2(o.x + s * (0.5f + sg * 0.04f * i), o.y + s * 0.25f), ImVec2(o.x + s * (0.5f + sg * 0.13f * i), o.y + s * 0.55f), kHair, 1.2f);
}
static void gPartSide(ImDrawList* d, ImVec2 o, float s) {
    topHead(d, o, s);
    d->AddLine(ImVec2(o.x + s * 0.36f, o.y + s * 0.16f), ImVec2(o.x + s * 0.36f, o.y + s * 0.6f), kHandle, 2.0f);
    for (int i = 1; i <= 4; ++i) d->AddLine(ImVec2(o.x + s * (0.38f + 0.04f * i), o.y + s * 0.22f), ImVec2(o.x + s * (0.42f + 0.1f * i), o.y + s * 0.52f), kHair, 1.2f);
}
static void sideHead(ImDrawList* d, ImVec2 o, float s) {
    d->AddCircle(ImVec2(o.x + s * 0.5f, o.y + s * 0.45f), s * 0.3f, kSkin, 20, 1.4f);
    d->AddTriangleFilled(ImVec2(o.x + s * 0.80f, o.y + s * 0.40f), ImVec2(o.x + s * 0.80f, o.y + s * 0.52f), ImVec2(o.x + s * 0.90f, o.y + s * 0.50f), kSkin);
}
static void gFlowFall(ImDrawList* d, ImVec2 o, float s) {
    sideHead(d, o, s);
    for (int i = 0; i < 4; ++i) {
        const float x = o.x + s * (0.30f + i * 0.13f);
        d->AddBezierQuadratic(ImVec2(x, o.y + s * 0.15f), ImVec2(x - s * 0.08f, o.y + s * 0.3f), ImVec2(x - s * 0.06f, o.y + s * (0.5f + 0.1f * (i < 2))), kHair, 1.4f);
    }
}
static void gFlowBack(ImDrawList* d, ImVec2 o, float s) {
    sideHead(d, o, s);
    for (int i = 0; i < 4; ++i) {
        const float y = o.y + s * (0.18f + i * 0.06f);
        d->AddBezierQuadratic(ImVec2(o.x + s * 0.72f, y), ImVec2(o.x + s * 0.4f, y - s * 0.06f), ImVec2(o.x + s * 0.14f, y + s * 0.25f), kHair, 1.4f);
    }
}
static void gFlowRadial(ImDrawList* d, ImVec2 o, float s) {
    sideHead(d, o, s);
    const ImVec2 c(o.x + s * 0.45f, o.y + s * 0.16f);
    for (int i = 0; i < 7; ++i) {
        const float a = 3.14159f * (0.05f + i * 0.15f);
        d->AddLine(c, ImVec2(c.x + std::cos(a) * s * 0.3f, c.y - std::sin(a) * s * 0.12f + s * 0.04f), kHair, 1.4f);
    }
}
static void curlGlyph(ImDrawList* d, ImVec2 o, float s, float amp, float waves) {
    for (int k = 0; k < 3; ++k) {
        const float x0 = o.x + s * (0.25f + k * 0.25f);
        ImVec2 pts[24];
        for (int i = 0; i < 24; ++i) {
            const float t = i / 23.0f;
            pts[i] = ImVec2(x0 + std::sin(t * waves * 6.2832f) * amp * s, o.y + s * (0.05f + 0.9f * t));
        }
        d->AddPolyline(pts, 24, kHair, 0, 1.6f);
    }
}
static void gStraight(ImDrawList* d, ImVec2 o, float s) { curlGlyph(d, o, s, 0.0f, 0.0f); }
static void gWavy(ImDrawList* d, ImVec2 o, float s) { curlGlyph(d, o, s, 0.06f, 1.6f); }
static void gCurly(ImDrawList* d, ImVec2 o, float s) { curlGlyph(d, o, s, 0.08f, 3.5f); }
static void gCoily(ImDrawList* d, ImVec2 o, float s) { curlGlyph(d, o, s, 0.09f, 7.0f); }
static void gBald(ImDrawList* d, ImVec2 o, float s) { sideHead(d, o, s); }
static void gCrop(ImDrawList* d, ImVec2 o, float s) {
    sideHead(d, o, s);
    d->PathArcTo(ImVec2(o.x + s * 0.5f, o.y + s * 0.45f), s * 0.33f, 3.14159f * 0.95f, 3.14159f * 2.15f, 16);
    d->PathStroke(kHair, 0, s * 0.07f);
}

static bool pSlider(const char*, const char* label, float* v, float mn, float mx, float def, const char* fmt, ImFont* mono) {
    return studioSlider(label, v, mn, mx, def, fmt, nullptr, mono);
}

// ---------------------------------------------------------------------------------------------------------------
// Silhouette editor. Profile (facing right) and front, in centimetres around the head centre; y up.
// Head: radius 9.5, chin at -12 (matches Groom.hpp's chin-relative cut), ear at 0.
// ---------------------------------------------------------------------------------------------------------------
struct Drag { int handle = -1; float startVal = 0.0f, startVal2 = 0.0f; ImVec2 startMouse; };
static Drag gDrag;
static int gSelTie = 0;
static constexpr float kR = 9.5f, kChin = -12.0f;

static float hairThickness(const fbh::StyleSpec& sp) {
    return 0.6f + sp.rootLift * 1.6f + sp.bulk * 1.2f + std::max(0.0f, sp.curlPattern - 1.0f) * 1.1f;
}
// tip height (cm, y up) of loose hair of length L hanging from the crown down the back of the head
static float tipY(float L) {
    const float arc = 3.14159f * kR * 0.5f;           // crown -> back equator
    return L <= arc ? kR * std::cos(L / kR) : -(L - arc);
}
static float cutY(const fbh::StyleSpec& sp, float frontness) {
    return kChin + sp.cutHeightCm - sp.cutFrontDropCm * frontness;
}

// ---- head illustration (vector, drawn in the editor's centimetre grid) ----
// smooth closed / open outline through control points (centripetal-ish Catmull-Rom, 8 samples per span)
static std::vector<ImVec2> smoothPath(const std::vector<ImVec2>& c, bool closed) {
    std::vector<ImVec2> out;
    const int n = int(c.size());
    if (n < 2) return c;
    auto at = [&](int i) { return closed ? c[size_t((i % n + n) % n)] : c[size_t(std::clamp(i, 0, n - 1))]; };
    const int spans = closed ? n : n - 1;
    for (int i = 0; i < spans; ++i) {
        const ImVec2 p0 = at(i - 1), p1 = at(i), p2 = at(i + 1), p3 = at(i + 2);
        for (int k = 0; k < 8; ++k) {
            const float t = k / 8.0f, t2 = t * t, t3 = t2 * t;
            auto cr = [&](float a, float b, float cc, float dd) {
                return 0.5f * ((2.0f * b) + (-a + cc) * t + (2.0f * a - 5.0f * b + 4.0f * cc - dd) * t2 + (-a + 3.0f * b - 3.0f * cc + dd) * t3);
            };
            out.push_back(ImVec2(cr(p0.x, p1.x, p2.x, p3.x), cr(p0.y, p1.y, p2.y, p3.y)));
        }
    }
    if (!closed) out.push_back(c.back());
    return out;
}
// band between two matching point lists (A[i] faces B[i]) filled quad by quad: ImGui's concave-polygon fill
// mis-triangulates long curved outlines (it left diagonal gaps in the caps), a strip of small quads cannot
static void fillStrip(ImDrawList* d, const std::vector<ImVec2>& A, const std::vector<ImVec2>& B, ImU32 fill, ImU32 edge, float w) {
    const size_t n = std::min(A.size(), B.size());
    if (n < 2) return;
    for (size_t i = 0; i + 1 < n; ++i) d->AddQuadFilled(A[i], A[i + 1], B[i + 1], B[i], fill);
    std::vector<ImVec2> o(A.begin(), A.begin() + long(n));
    for (size_t i = n; i-- > 0;) o.push_back(B[i]);
    d->AddPolyline(o.data(), int(o.size()), edge, ImDrawFlags_Closed, w);
}
// points along a polyline, evenly by arc length
static std::vector<ImVec2> resample(const std::vector<ImVec2>& c, int n) {
    std::vector<float> acc{0.0f};
    for (size_t i = 1; i < c.size(); ++i) acc.push_back(acc.back() + std::sqrt((c[i].x - c[i - 1].x) * (c[i].x - c[i - 1].x) + (c[i].y - c[i - 1].y) * (c[i].y - c[i - 1].y)));
    std::vector<ImVec2> out;
    size_t j = 1;
    for (int k = 0; k < n; ++k) {
        const float L = acc.back() * k / float(std::max(1, n - 1));
        while (j + 1 < c.size() && acc[j] < L) ++j;
        const float seg = std::max(1e-6f, acc[j] - acc[j - 1]), u = std::clamp((L - acc[j - 1]) / seg, 0.0f, 1.0f);
        out.push_back(ImVec2(c[j - 1].x + (c[j].x - c[j - 1].x) * u, c[j - 1].y + (c[j].y - c[j - 1].y) * u));
    }
    return out;
}

// Drawing palette. Classic: the outlined head of the shape editor. Flat: the creator's icons, a plain grey head with
// the hair in white; with a focus part only that part is white and the rest of the hair is a dim context shape.
enum { kPartBase = 0, kPartBangs = 1, kPartRear = 2, kPartTop = 3 };
struct Pal { ImU32 head, headLine, ear, detail; bool details; ImU32 fill[4], edge[4], dark; };
static Pal classicPal() {
    Pal p{IM_COL32(64, 69, 79, 255), IM_COL32(128, 134, 145, 255), IM_COL32(74, 80, 91, 255), IM_COL32(104, 110, 121, 255), true, {}, {}, IM_COL32(110, 76, 44, 255)};
    for (int i = 0; i < 4; ++i) { p.fill[i] = IM_COL32(150, 108, 66, 235); p.edge[i] = IM_COL32(196, 150, 98, 255); }
    return p;
}
static Pal flatPal(int focus) {
    Pal p{IM_COL32(100, 108, 115, 255), IM_COL32(100, 108, 115, 255), IM_COL32(88, 96, 103, 255), 0, false, {}, {}, IM_COL32(112, 120, 127, 255)};
    for (int i = 0; i < 4; ++i) {
        const bool on = focus < 0 || focus == i;
        p.fill[i] = on ? IM_COL32(238, 240, 242, 255) : IM_COL32(146, 153, 159, 255);
        p.edge[i] = p.fill[i];
    }
    return p;
}
static Pal gPal = classicPal();

// profile facing right: cranium, forehead, nose, lips, chin, jaw and neck as one filled outline, plus ear and eye
template <class Pf> static void drawHeadProfile(ImDrawList* d, Pf P) {
    const float cpts[][2] = {
        {-3.6f, -22.0f}, {-4.0f, -15.0f}, {-4.6f, -11.0f}, {-7.6f, -7.2f}, {-9.4f, -2.0f}, {-9.3f, 3.2f}, {-7.0f, 7.4f},
        {-2.6f, 9.7f}, {2.4f, 9.8f}, {6.6f, 7.6f}, {8.9f, 3.8f}, {9.7f, 0.6f}, {9.2f, -0.9f}, {10.4f, -2.6f},
        {11.7f, -4.4f}, {10.2f, -5.3f}, {9.7f, -5.6f}, {10.3f, -6.6f}, {9.6f, -7.3f}, {10.0f, -8.1f}, {9.2f, -9.0f},
        {9.7f, -10.6f}, {8.6f, -11.9f}, {6.0f, -12.2f}, {3.6f, -11.8f}, {3.0f, -14.0f}, {3.4f, -22.0f}};
    std::vector<ImVec2> c;
    for (const auto& q : cpts) c.push_back(P(q[0], q[1]));
    std::vector<ImVec2> o = smoothPath(c, false);
    d->AddConcavePolyFilled(o.data(), int(o.size()), gPal.head);
    d->AddPolyline(o.data(), int(o.size()), gPal.headLine, 0, 1.4f);
    // ear (behind the jaw, at ear level) with the helix fold
    std::vector<ImVec2> ear = smoothPath({P(-0.2f, 1.6f), P(-1.9f, 1.2f), P(-2.4f, -1.4f), P(-1.6f, -3.9f), P(-0.4f, -4.2f), P(0.3f, -2.0f), P(0.4f, 0.4f)}, true);
    d->AddConcavePolyFilled(ear.data(), int(ear.size()), gPal.ear);
    d->AddPolyline(ear.data(), int(ear.size()), gPal.details ? gPal.headLine : gPal.ear, ImDrawFlags_Closed, 1.2f);
    if (!gPal.details) return;
    std::vector<ImVec2> fold = smoothPath({P(-0.5f, 0.6f), P(-1.5f, -0.6f), P(-1.2f, -2.6f), P(-0.4f, -3.0f)}, false);
    d->AddPolyline(fold.data(), int(fold.size()), gPal.detail, 0, 1.0f);
    // brow and eye
    std::vector<ImVec2> brow = smoothPath({P(6.6f, 1.6f), P(8.0f, 1.9f), P(9.1f, 1.4f)}, false);
    d->AddPolyline(brow.data(), int(brow.size()), gPal.detail, 0, 1.6f);
    std::vector<ImVec2> eye = smoothPath({P(7.4f, -0.6f), P(8.3f, -0.2f), P(8.7f, -0.9f)}, false);
    d->AddPolyline(eye.data(), int(eye.size()), gPal.detail, 0, 1.3f);
}

// front view: face oval with temples, cheekbones, jaw and chin; ears; neck; subtle brows, eyes, nose and mouth
template <class Pf> static void drawHeadFront(ImDrawList* d, Pf P) {
    // neck first (behind the jaw)
    const ImVec2 neck[] = {P(-4.4f, -9.0f), P(4.4f, -9.0f), P(4.9f, -22.0f), P(-4.9f, -22.0f)};
    d->AddConvexPolyFilled(neck, 4, gPal.head);
    d->AddLine(P(-4.4f, -10.6f), P(-4.9f, -22.0f), gPal.headLine, 1.4f);
    d->AddLine(P(4.4f, -10.6f), P(4.9f, -22.0f), gPal.headLine, 1.4f);
    for (int sg : {-1, 1}) {   // ears behind the face
        const float f = float(sg);
        std::vector<ImVec2> ear = smoothPath({P(f * 7.3f, 1.4f), P(f * 8.7f, 1.6f), P(f * 9.1f, -0.8f), P(f * 8.4f, -3.6f), P(f * 7.2f, -4.0f)}, true);
        d->AddConcavePolyFilled(ear.data(), int(ear.size()), gPal.ear);
        d->AddPolyline(ear.data(), int(ear.size()), gPal.details ? gPal.headLine : gPal.ear, ImDrawFlags_Closed, 1.2f);
    }
    std::vector<ImVec2> c;
    const float half[][2] = {{0.0f, 9.6f}, {4.6f, 8.6f}, {7.3f, 5.2f}, {7.9f, 1.0f}, {7.6f, -2.4f}, {6.9f, -5.6f}, {5.4f, -8.8f}, {2.8f, -11.4f}};
    for (const auto& q : half) c.push_back(P(q[0], q[1]));
    c.push_back(P(0.0f, -12.0f));
    for (int i = 7; i >= 1; --i) c.push_back(P(-half[i][0], half[i][1]));
    std::vector<ImVec2> o = smoothPath(c, true);
    d->AddConcavePolyFilled(o.data(), int(o.size()), gPal.head);
    d->AddPolyline(o.data(), int(o.size()), gPal.headLine, ImDrawFlags_Closed, 1.4f);
    if (!gPal.details) return;
    for (int sg : {-1, 1}) {
        const float f = float(sg);
        std::vector<ImVec2> brow = smoothPath({P(f * 1.3f, 1.5f), P(f * 3.2f, 2.1f), P(f * 5.0f, 1.6f)}, false);
        d->AddPolyline(brow.data(), int(brow.size()), gPal.detail, 0, 1.6f);
        std::vector<ImVec2> eye = smoothPath({P(f * 1.9f, -0.6f), P(f * 3.2f, -0.1f), P(f * 4.5f, -0.6f), P(f * 3.2f, -1.0f)}, true);
        d->AddPolyline(eye.data(), int(eye.size()), gPal.detail, ImDrawFlags_Closed, 1.2f);
    }
    std::vector<ImVec2> nose = smoothPath({P(-0.5f, -1.0f), P(-0.9f, -4.0f), P(-1.4f, -4.9f), P(0.0f, -5.3f), P(1.4f, -4.9f)}, false);
    d->AddPolyline(nose.data(), int(nose.size()), gPal.detail, 0, 1.2f);
    std::vector<ImVec2> mouth = smoothPath({P(-2.2f, -7.4f), P(0.0f, -7.8f), P(2.2f, -7.4f)}, false);
    d->AddPolyline(mouth.data(), int(mouth.size()), gPal.detail, 0, 1.4f);
}

// gathered tail (ponytail / braid) as a tapered strand of hair from a (root) towards b, bending through m
static void drawTail(ImDrawList* d, ImVec2 a, ImVec2 m, ImVec2 b, float w0, bool sel, ImU32 fill = 0, ImU32 edge = 0) {
    std::vector<ImVec2> left, right;
    const int N = 16;
    for (int i = 0; i <= N; ++i) {
        const float t = i / float(N), u = 1.0f - t;
        const ImVec2 p(u * u * a.x + 2 * u * t * m.x + t * t * b.x, u * u * a.y + 2 * u * t * m.y + t * t * b.y);
        ImVec2 tg(2 * u * (m.x - a.x) + 2 * t * (b.x - m.x), 2 * u * (m.y - a.y) + 2 * t * (b.y - m.y));
        const float L = std::max(1e-3f, std::sqrt(tg.x * tg.x + tg.y * tg.y));
        const ImVec2 nrm(-tg.y / L, tg.x / L);
        const float w = 0.5f * w0 * (1.0f - 0.75f * t) * (t < 0.08f ? 0.75f + 3.0f * t : 1.0f);
        left.push_back(ImVec2(p.x + nrm.x * w, p.y + nrm.y * w));
        right.push_back(ImVec2(p.x - nrm.x * w, p.y - nrm.y * w));
    }
    if (fill) { fillStrip(d, left, right, fill, edge, 1.0f); return; }
    fillStrip(d, left, right, IM_COL32(176, 132, 82, 150), sel ? kSel : kHair, sel ? 1.8f : 1.3f);
}

// ---------------------------------------------------------------------------------------------------------------
// Style illustration: any StyleSpec drawn on the vector head, in the editor's centimetre grid. Used for the hair
// cards before they are rendered on the character and for the picture choices of the hair creator, so every
// picture shows what that choice does to the hair (length, sides, fringe, part, hairline, gathers).
// ---------------------------------------------------------------------------------------------------------------

// visible hair thickness over the scalp: a buzz cut is a thin shell, long or curly hair stands off the head
static float shellCm(const fbh::StyleSpec& sp, float lengthCm) {
    return std::min(hairThickness(sp), 0.22f + 0.17f * std::max(0.0f, lengthCm));
}
// profile, facing right
template <class Pf> static void paintStyleProfile(ImDrawList* d, Pf P, float ppc, const fbh::StyleSpec& sp) {
    drawHeadProfile(d, P);
    const float tTop = shellCm(sp, sp.lengthTopCm), tBack = shellCm(sp, std::min(sp.lengthBackCm, sp.lengthSideCm + 4.0f));
    const float aFront = glm::radians(48.0f) + sp.hairlineOffsetMm * 0.1f / kR;
    const float aBack = glm::radians(214.0f) - sp.napeOffsetMm * 0.1f / kR;
    const bool loose = sp.ties.empty();
    std::vector<ImVec2> outer, inner;
    for (int i = 0; i <= 28; ++i) {
        const float u = i / 28.0f, a = aFront + (aBack - aFront) * u;
        const float t = tTop + (tBack - tTop) * std::clamp((u - 0.35f) / 0.65f, 0.0f, 1.0f);
        outer.push_back(P(std::cos(a) * (kR + 0.15f + t), std::sin(a) * (kR + 0.15f + t)));
        inner.push_back(P(std::cos(a) * (kR + 0.1f), std::sin(a) * (kR + 0.1f)));
    }
    float yBack = tipY(sp.lengthBackCm);
    if (sp.cutEnabled) yBack = std::max(yBack, cutY(sp, 0.0f));
    if (loose && yBack < -5.0f) {   // hanging back length past the nape, behind the neck
        const float x = -(kR + tBack * 0.8f + sp.bulk * 1.4f);
        const std::vector<ImVec2> oe = resample({P(-kR - tBack, -2.0f), P(x, -5.0f), P(x + 0.8f, yBack)}, 14);
        const std::vector<ImVec2> ie = resample({P(-kR + 0.4f, -2.0f), P(-7.4f, -7.4f), P(-4.6f, -11.5f), P(-4.1f, yBack + 0.6f)}, 14);
        fillStrip(d, oe, ie, gPal.fill[kPartRear], gPal.edge[kPartRear], 1.2f);
    }
    fillStrip(d, outer, inner, gPal.fill[kPartBase], gPal.edge[kPartBase], 1.2f);
    if (sp.napeOffsetMm > 2.0f || (sp.lengthBackCm < 3.0f && sp.lengthTopCm > sp.lengthBackCm + 2.0f)) {   // short rear: the nape band in the rear colour
        std::vector<ImVec2> o2, i2;
        for (int i = 0; i <= 10; ++i) {
            const float a = glm::radians(150.0f) + (aBack - glm::radians(150.0f)) * i / 10.0f;
            o2.push_back(P(std::cos(a) * (kR + 0.15f + tBack), std::sin(a) * (kR + 0.15f + tBack)));
            i2.push_back(P(std::cos(a) * (kR + 0.1f), std::sin(a) * (kR + 0.1f)));
        }
        fillStrip(d, o2, i2, gPal.fill[kPartRear], gPal.edge[kPartRear], 1.0f);
    }
    if (sp.bangsLengthCm > 0.05f) {   // fringe over the forehead
        const float yb = std::max(std::sin(aFront) * kR - sp.bangsLengthCm * 0.85f, -1.5f);
        const std::vector<ImVec2> oe = resample({P(std::cos(aFront) * (kR + tTop), std::sin(aFront) * (kR + tTop)), P(9.9f, 4.0f), P(9.9f, yb)}, 10);
        const std::vector<ImVec2> ie = resample({P(std::cos(aFront) * kR, std::sin(aFront) * kR), P(8.7f, 3.4f), P(9.2f, yb + 0.5f)}, 10);
        fillStrip(d, oe, ie, gPal.fill[kPartBangs], gPal.edge[kPartBangs], 1.0f);
    }
    for (const auto& tie : sp.ties) {
        const float az = glm::radians(tie.azimuthDeg), el = glm::radians(tie.elevationDeg);
        const float r = kR + tTop;
        const float px = std::cos(az) * std::cos(el) * r, py = std::sin(el) * r;
        if (tie.kind == fbh::TieKind::Bun) {
            const ImVec2 c = P(px * 1.12f, py * 1.08f);
            const float rr = std::max(1.6f, tie.bunRadiusCm * 0.8f) * ppc;
            d->AddCircleFilled(c, rr, gPal.fill[kPartTop], 24);
            d->AddCircle(c, rr, gPal.edge[kPartTop], 24, 1.2f);
            d->AddCircle(c, rr * 0.55f, gPal.dark, 18, 1.2f);
            continue;
        }
        ImVec2 a = P(px, py);
        if (tie.kind == fbh::TieKind::ScalpBraid) {   // woven band along the head from the start to the nape
            const float a0 = std::atan2(std::sin(glm::radians(tie.startElevationDeg)), std::cos(glm::radians(tie.startAzimuthDeg)) * std::cos(glm::radians(tie.startElevationDeg)));
            float a1 = std::atan2(std::sin(el), std::cos(az) * std::cos(el));
            if (a1 < a0) a1 += 6.2832f;
            const int n = 9;
            for (int k = 0; k <= n; ++k) {
                const float a2 = a0 + (a1 - a0) * k / float(n);
                const ImVec2 q = P(std::cos(a2) * (r + 0.2f), std::sin(a2) * (r + 0.2f));
                d->AddEllipseFilled(q, ImVec2(tie.braidWidthCm * 0.32f * ppc, tie.braidWidthCm * 0.2f * ppc), gPal.fill[kPartTop], a2 + (k % 2 ? 0.6f : -0.6f), 10);
            }
            a = P(std::cos(a1) * r, std::sin(a1) * r);
        }
        const float wCm = tie.kind == fbh::TieKind::Ponytail ? 2.4f + tie.tailSpread * 3.0f : std::max(1.4f, tie.braidWidthCm * 0.8f);
        const ImVec2 b = ImVec2(a.x - 1.5f * ppc, a.y + tie.tailLengthCm * 0.8f * ppc);
        drawTail(d, a, ImVec2(a.x - (3.0f + tie.tailSpread * 2.5f) * ppc, a.y + tie.tailLengthCm * 0.25f * ppc), b, wCm * ppc, false, gPal.fill[kPartTop], gPal.edge[kPartTop]);
        if (tie.kind != fbh::TieKind::Ponytail) {   // braid stitches down the tail
            for (int k = 1; k < 7; ++k) {
                const float u = k / 7.0f;
                const ImVec2 q(a.x + (b.x - a.x) * u - (1.0f - u) * u * 2.6f * ppc, a.y + (b.y - a.y) * u);
                d->AddLine(ImVec2(q.x - wCm * 0.32f * ppc * (1.0f - 0.6f * u), q.y - 1.0f), ImVec2(q.x + wCm * 0.32f * ppc * (1.0f - 0.6f * u), q.y + 1.5f), gPal.dark, 1.2f);
            }
        }
        d->AddCircleFilled(a, 2.0f, gPal.dark, 8);
    }
}

// front view
template <class Pf> static void paintStyleFront(ImDrawList* d, Pf P, float ppc, const fbh::StyleSpec& sp) {
    // tails seen beside the head (left / right gathers) go behind the head
    for (const auto& tie : sp.ties) {
        const bool sideTail = tie.region == fbh::TieRegion::Left || tie.region == fbh::TieRegion::Right ||
                              (tie.kind != fbh::TieKind::Bun && tie.kind != fbh::TieKind::ScalpBraid && std::abs(tie.azimuthDeg) < 150.0f);
        if (!sideTail) continue;
        const bool lft = tie.region == fbh::TieRegion::Left || (tie.region != fbh::TieRegion::Right && tie.azimuthDeg > 0.0f);
        const float f = lft ? -1.0f : 1.0f;   // character's left = screen right
        const float yA = std::clamp(std::sin(glm::radians(tie.elevationDeg)) * kR, -6.0f, 6.0f);
        const ImVec2 a = P(-f * 8.6f, yA), b = P(-f * 10.2f, yA - tie.tailLengthCm * 0.75f);
        const float wCm = tie.kind == fbh::TieKind::Ponytail ? 2.2f + tie.tailSpread * 2.6f : std::max(1.4f, tie.braidWidthCm * 0.8f);
        drawTail(d, a, P(-f * 11.5f, yA - tie.tailLengthCm * 0.3f), b, wCm * ppc, false, gPal.fill[kPartTop], gPal.edge[kPartTop]);
    }
    drawHeadFront(d, P);
    const float tTop = shellCm(sp, sp.lengthTopCm), tSide = shellCm(sp, sp.lengthSideCm);
    const bool loose = sp.ties.empty();
    float ySide = kR - sp.lengthSideCm;
    if (sp.cutEnabled) ySide = std::max(ySide, cutY(sp, 0.5f));
    const float partX = sp.part == fbh::PartType::Side ? -sp.partOffset * 6.5f : 0.0f;   // +offset = character's left = screen right
    const float hairlineY = 6.4f - sp.hairlineOffsetMm * 0.12f;
    const float recede = std::max(0.0f, sp.hairlineOffsetMm - 3.0f) * 0.12f;   // receding temples
    {
        // u: 0 = left temple, 0.5 = crown, 1 = right temple. Outer edge on the hair surface, inner edge on the hairline
        // (temples at ear level, the forehead hairline at the top, receding temples pull it up at the corners)
        std::vector<ImVec2> outer, inner;
        const int N = 33;
        for (int i = 0; i < N; ++i) {
            const float u = i / float(N - 1), a = glm::radians(168.0f - 156.0f * u);
            const float side = std::abs(std::cos(a));                       // 1 at the temples, 0 at the crown
            const float t = tTop + (tSide - tTop) * side;
            outer.push_back(P((7.9f + t) * std::cos(a), (kR + 0.15f + t) * std::sin(a)));
            const float yIn = hairlineY + (1.4f - hairlineY) * std::pow(side, 1.6f) + recede * 4.0f * side * (1.0f - side);
            inner.push_back(P(std::cos(a) * 7.5f * std::pow(side, 0.35f), yIn));
        }
        const bool curtain = loose && ySide < 1.0f && sp.lengthSideCm > 6.0f;
        if (curtain) {   // side lengths hanging past the ears, drawn first so the cap edge sits on top
            for (int sg : {-1, 1}) {
                const float f = float(sg);
                const float xo = f * (7.9f + tSide + sp.bulk * 1.4f), xi = f * (sp.tuckBehindEars ? 8.8f : 7.0f);
                const std::vector<ImVec2> oe = resample({P(f * (7.9f + tSide), 2.2f), P(xo, 0.5f * (2.0f + ySide)), P(xo * 0.97f, ySide)}, 12);
                const std::vector<ImVec2> ie = resample({P(f * 7.3f, 2.2f), P(xi, 0.5f * (1.6f + ySide)), P(xi, ySide)}, 12);
                fillStrip(d, oe, ie, gPal.fill[kPartRear], gPal.edge[kPartRear], 1.2f);
            }
        }
        fillStrip(d, outer, inner, gPal.fill[kPartBase], gPal.edge[kPartBase], 1.2f);
    }
    if (sp.part != fbh::PartType::None) d->AddLine(P(partX, kR + tTop), P(partX * 0.9f, hairlineY + 0.6f), gPal.dark, 1.4f);
    if (sp.bangsLengthCm > 0.05f) {   // fringe; a side part sweeps it to one side
        const float bw = std::clamp(sp.bangsWidth, 0.2f, 1.0f) * 6.8f;
        const float yb = std::max(hairlineY - sp.bangsLengthCm * 0.75f, -2.0f);
        // +sweep falls to the character's left (screen right): the fringe is longer on that side
        const float sw = std::abs(sp.bangsSweep) > 0.01f ? -sp.bangsSweep : (sp.part == fbh::PartType::Side ? (sp.partOffset > 0.0f ? 1.0f : -1.0f) : 0.0f);
        const float slope = sw * std::min(3.0f, sp.bangsLengthCm * 0.35f);
        std::vector<ImVec2> f = smoothPath({P(-bw, hairlineY + 0.8f), P(-bw * 1.04f, 0.5f * (hairlineY + yb)), P(-bw * 0.85f, yb - slope),
                                            P(0.0f, yb - 0.3f), P(bw * 0.85f, yb + slope), P(bw * 1.04f, 0.5f * (hairlineY + yb)), P(bw, hairlineY + 0.8f)}, true);
        const ImU32 bc = gPal.fill[kPartBangs];
        d->AddConvexPolyFilled(f.data(), int(f.size()), (bc & 0x00FFFFFFu) | (ImU32(235 - sp.bangsWispy * 70) << 24));
        d->AddPolyline(f.data(), int(f.size()), gPal.edge[kPartBangs], ImDrawFlags_Closed, 1.0f);
        if (sp.bangsWispy > 0.55f)   // see-through fringe: strand gaps
            for (int k = -2; k <= 2; ++k) d->AddLine(P(k * bw * 0.3f, hairlineY + 0.2f), P(k * bw * 0.34f, yb + 0.6f), gPal.head, 1.0f);
    }
    for (const auto& tie : sp.ties) {   // a bun or high gather on top shows above the head
        if (tie.region == fbh::TieRegion::Left || tie.region == fbh::TieRegion::Right) continue;
        if (tie.kind == fbh::TieKind::Bun && tie.elevationDeg > 25.0f) {
            const float rr = std::max(1.6f, tie.bunRadiusCm * 0.8f);
            const ImVec2 c = P(0.0f, kR + tTop + rr * 0.55f);
            d->AddCircleFilled(c, rr * ppc, gPal.fill[kPartTop], 24);
            d->AddCircle(c, rr * ppc, gPal.edge[kPartTop], 24, 1.2f);
        }
    }
}

// a style drawn into a square (o, s): profile when the gathers are at the back, else the front view
static void paintStyleIn(ImDrawList* d, ImVec2 o, float s, const fbh::StyleSpec& sp, int view /* 0 front, 1 profile, -1 auto */, int focus = -1, float zoom = 1.0f) {
    bool profile = view == 1;
    if (view < 0) {
        profile = false;
        for (const auto& t : sp.ties) if (t.region == fbh::TieRegion::All || t.region == fbh::TieRegion::Top) profile = true;
    }
    const float k = zoom * s / (profile ? 34.0f : 30.0f);   // pixels per cm
    const float cx = o.x + s * (profile ? 0.5f + 0.06f / zoom : 0.5f), cy = o.y + s * (zoom > 1.0f ? 0.48f : 0.40f);
    auto P = [&](float x, float y) { return ImVec2(cx + x * k, cy - y * k); };
    d->PushClipRect(o, ImVec2(o.x + s, o.y + s), true);
    gPal = flatPal(focus);
    if (profile) paintStyleProfile(d, P, k, sp); else paintStyleFront(d, P, k, sp);
    gPal = classicPal();
    d->PopClipRect();
}

// returns true when a drag finished (commit)
static bool silhouette(fbh::StyleSpec& sp, float width) {
    const float H = std::clamp(width * 0.62f, 150.0f, 260.0f);
    const ImVec2 o = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##HairSilhouette", ImVec2(width, H));
    const bool canvasActive = ImGui::IsItemActive();
    ImDrawList* d = ImGui::GetWindowDrawList();
    d->AddRectFilled(o, ImVec2(o.x + width, o.y + H), kBg, 4.0f);
    const float ppc = H / 60.0f;                        // +13 .. -47 cm
    const float halfW = width * 0.5f;
    auto P = [&](int view, float x, float y) { return ImVec2(o.x + halfW * (view == 0 ? 0.42f : 1.5f) + x * ppc, o.y + (13.0f - y) * ppc); };
    const float t = hairThickness(sp);
    bool commit = false;

    struct H_ { int id; int view; ImVec2 at; const char* name; };
    std::vector<H_> handles;

    // ---- profile ----
    {
        const ImVec2 c = P(0, 0, 0);
        (void)c;
        drawHeadProfile(d, [&](float x, float y) { return P(0, x, y); });
        // hair cap: hairline angle (front) to nape angle (back)
        const float aFront = 3.14159f * 0.33f - sp.hairlineOffsetMm * 0.1f / kR;         // +raises hairline (less forehead hair)
        const float aBack = 3.14159f * 1.22f - sp.napeOffsetMm * 0.1f / kR;
        std::vector<ImVec2> outer, inner;
        for (int i = 0; i <= 24; ++i) {
            const float a = aFront + (aBack - aFront) * i / 24.0f;
            outer.push_back(P(0, std::cos(a) * (kR + t), std::sin(a) * (kR + t)));
            inner.push_back(P(0, std::cos(a) * kR, std::sin(a) * kR));
        }
        // back fall (loose hair only) from the back of the cap down to the back tip
        float yBack = tipY(sp.lengthBackCm);
        if (sp.cutEnabled) yBack = std::max(yBack, cutY(sp, 0.0f));
        const bool loose = sp.ties.empty();
        if (loose && yBack < -3.0f) {
            const float x = -(kR + t * 0.9f + sp.bulk * 1.5f);
            outer.push_back(P(0, x, -3.0f));
            outer.push_back(P(0, x + 0.6f, yBack));
            outer.push_back(P(0, -kR * 0.4f, yBack));
            outer.push_back(P(0, -kR * 0.35f, -kR * 0.8f));
        }
        std::vector<ImVec2> poly = outer;
        for (int i = int(inner.size()) - 1; i >= 0; --i) poly.push_back(inner[i]);
        d->AddConcavePolyFilled(poly.data(), int(poly.size()), kHairFill);
        d->AddPolyline(outer.data(), int(outer.size()), kHair, 0, 1.8f);
        // top-layer length (layering): shorter top layer tip
        const float yTop = tipY(sp.lengthTopCm);
        d->AddLine(P(0, -kR - t * 0.3f, std::min(yTop, kR * 0.9f)), P(0, -kR + 1.5f, std::min(yTop, kR * 0.9f)), IM_COL32(220, 180, 120, 160), 1.0f);
        // fringe
        if (sp.bangsLengthCm > 0.05f) {
            const ImVec2 a = P(0, std::cos(aFront) * (kR + t * 0.6f), std::sin(aFront) * (kR + t * 0.6f));
            const float yb = std::sin(aFront) * kR - sp.bangsLengthCm;
            d->AddBezierQuadratic(a, P(0, 10.6f, std::sin(aFront) * kR - sp.bangsLengthCm * 0.3f), P(0, 10.0f, yb), kHair, 2.4f);
            handles.push_back({3, 0, P(0, 10.0f, yb), "Fringe length"});
        } else {
            handles.push_back({3, 0, P(0, kR + 2.2f, std::sin(aFront) * kR - 0.5f), "Fringe length"});
        }
        // gathers in profile
        for (size_t i = 0; i < sp.ties.size(); ++i) {
            const auto& tie = sp.ties[i];
            const float az = tie.azimuthDeg * 3.14159f / 180.0f, el = tie.elevationDeg * 3.14159f / 180.0f;
            const float px = std::cos(az) * std::cos(el) * (kR + t), py = std::sin(el) * (kR + t);
            const ImU32 col = int(i) == gSelTie ? kSel : kHair;
            if (tie.kind == fbh::TieKind::Bun) {
                d->AddCircleFilled(P(0, px * 1.1f, py * 1.05f), tie.bunRadiusCm * ppc, kHairFill);
                d->AddCircle(P(0, px * 1.1f, py * 1.05f), tie.bunRadiusCm * ppc, col, 20, 1.6f);
            } else {
                (void)col;
                const ImVec2 a = P(0, px, py);
                const ImVec2 b = P(0, px - 2.0f, py - tie.tailLengthCm);
                // tapered hair, as wide as the gathered bundle (ponytail spreads, braid keeps its width)
                const float wCm = tie.kind == fbh::TieKind::Ponytail ? 2.6f + tie.tailSpread * 3.5f : std::max(1.5f, tie.braidWidthCm);
                drawTail(d, a, P(0, px - 4.0f - tie.tailSpread * 3.0f, py - tie.tailLengthCm * 0.3f), b, wCm * ppc, int(i) == gSelTie);
                d->AddRectFilled(ImVec2(a.x - 3, a.y - 3), ImVec2(a.x + 3, a.y + 3), kHandle);
                if (int(i) == gSelTie) handles.push_back({20, 0, b, "Gather tail length"});
            }
        }
        if (loose) handles.push_back({1, 0, P(0, -kR - t - 1.0f, yBack), "Back length"});
        handles.push_back({0, 0, P(0, -kR + 2.2f, std::min(yTop, kR * 0.9f)), "Top length"});
        handles.push_back({4, 0, inner.front(), "Hairline"});
        handles.push_back({5, 0, inner.back(), "Nape line"});
        handles.push_back({6, 0, P(0, 0.0f, kR + t), "Root volume"});
        if (sp.cutEnabled) {
            d->AddLine(P(0, -13.0f, cutY(sp, 0.0f)), P(0, 12.0f, cutY(sp, 1.0f)), IM_COL32(230, 120, 110, 200), 1.2f);
            handles.push_back({7, 0, P(0, -12.5f, cutY(sp, 0.0f)), "Cut line"});
            handles.push_back({8, 0, P(0, 11.5f, cutY(sp, 1.0f)), "Cut front drop"});
        }
    }
    // ---- front ----
    {
        drawHeadFront(d, [&](float x, float y) { return P(1, x, y); });
        const float partX = sp.part == fbh::PartType::Side ? sp.partOffset * 7.8f : 0.0f;
        float ySide = kR - sp.lengthSideCm;
        if (sp.cutEnabled) ySide = std::max(ySide, cutY(sp, 0.5f));
        const bool loose = sp.ties.empty();
        if (!loose) ySide = std::max(ySide, 3.0f);
        // each half of the hair: a cap that follows the skull from the part down to the temple, with a soft
        // hairline on the forehead; loose hair continues down the side as a curtain (behind the ears if tucked)
        const float rx = 7.9f + t, ry = kR + 0.1f + t;
        const float hairlineY = 6.2f - sp.hairlineOffsetMm * 0.1f;
        for (int sg : {-1, 1}) {
            const float f = float(sg);
            std::vector<ImVec2> outer{P(1, partX, ry)}, inner;
            for (int k = 1; k <= 8; ++k) {
                const float a = glm::radians(90.0f - k * 78.0f / 8.0f);
                outer.push_back(P(1, f * rx * std::cos(a), ry * std::sin(a)));
            }
            const bool curtain = loose && ySide < 1.5f;
            if (curtain) {
                const float xo = f * (rx + sp.bulk * 1.5f), xi = f * (sp.tuckBehindEars ? 8.9f : 6.9f);
                outer.push_back(P(1, xo, 0.5f * (2.0f + ySide)));
                outer.push_back(P(1, xo, ySide));
                inner = {P(1, xi, ySide), P(1, xi, 0.5f * (1.6f + ySide)), P(1, f * 7.2f, 1.6f)};
            } else {
                inner = {P(1, f * 7.3f, 1.6f)};
            }
            for (const ImVec2& q : {P(1, f * 5.8f, 4.4f), P(1, f * 3.0f, hairlineY), P(1, partX, hairlineY + 0.3f)}) inner.push_back(q);
            std::vector<ImVec2> poly = smoothPath(outer, false), in = smoothPath(inner, false);
            poly.insert(poly.end(), in.begin(), in.end());
            d->AddConcavePolyFilled(poly.data(), int(poly.size()), kHairFill);
            d->AddPolyline(poly.data(), int(poly.size()), kHair, ImDrawFlags_Closed, 1.6f);
        }
        if (sp.part != fbh::PartType::None) d->AddLine(P(1, partX, kR + t), P(1, partX, kR - 1.5f), kHandle, 2.0f);
        handles.push_back({9, 1, P(1, partX, kR + t + 0.4f), "Part position"});
        handles.push_back({2, 1, P(1, 7.8f + t, ySide), "Side length"});
        if (sp.bangsLengthCm > 0.05f) {
            const float bw = sp.bangsWidth * 7.0f, yb = 5.2f - sp.bangsLengthCm + 3.0f;
            const ImVec2 q[] = {P(1, -bw, 6.0f), P(1, bw, 6.0f), P(1, bw, yb), P(1, -bw, yb)};
            d->AddConvexPolyFilled(q, 4, IM_COL32(176, 132, 82, int(150 - sp.bangsWispy * 90)));
            handles.push_back({10, 1, P(1, bw, yb), "Fringe width"});
        }
    }

    // ---- handles: draw, probe, drag ----
    const ImVec2 mp = ImGui::GetIO().MousePos;
    // the nearest handle wins (short crops put several handles close together)
    int hot = -1;
    float best = 64.0f;
    for (const auto& h : handles) {
        const float d2 = (mp.x - h.at.x) * (mp.x - h.at.x) + (mp.y - h.at.y) * (mp.y - h.at.y);
        if (d2 < best && gDrag.handle < 0) { best = d2; hot = h.id; }
    }
    for (const auto& h : handles) {
        const bool on = gDrag.handle == h.id || hot == h.id;
        d->AddCircleFilled(h.at, on ? 6.0f : 4.5f, on ? kSel : kHandle, 12);
        d->AddCircle(h.at, on ? 6.0f : 4.5f, IM_COL32(20, 20, 20, 255), 12, 1.0f);
        uiProbeRect(std::string("hairhandle:") + h.name, h.at.x - 6, h.at.y - 6, h.at.x + 6, h.at.y + 6);
    }
    if (hot >= 0 && gDrag.handle < 0) {
        for (const auto& h : handles) if (h.id == hot) ImGui::SetTooltip("%s  (drag)", h.name);
    }
    float* target = nullptr;
    auto valOf = [&](int id) -> float* {
        switch (id) {
            case 0: return &sp.lengthTopCm; case 1: return &sp.lengthBackCm; case 2: return &sp.lengthSideCm; case 3: return &sp.bangsLengthCm;
            case 4: return &sp.hairlineOffsetMm; case 5: return &sp.napeOffsetMm; case 6: return &sp.rootLift; case 7: return &sp.cutHeightCm;
            case 8: return &sp.cutFrontDropCm; case 9: return &sp.partOffset; case 10: return &sp.bangsWidth;
            case 20: return gSelTie < int(sp.ties.size()) ? &sp.ties[gSelTie].tailLengthCm : nullptr;
            default: return nullptr;
        }
    };
    if (canvasActive && ImGui::IsMouseClicked(0) && hot >= 0) {
        gDrag.handle = hot;
        gDrag.startMouse = mp;
        if (float* p = valOf(hot)) gDrag.startVal = *p;
    }
    if (gDrag.handle >= 0 && (target = valOf(gDrag.handle)) != nullptr) {
        const float dx = (mp.x - gDrag.startMouse.x) / ppc, dy = (mp.y - gDrag.startMouse.y) / ppc;   // cm, dy + = down
        float v = gDrag.startVal;
        switch (gDrag.handle) {
            case 0: case 1: v = std::clamp(gDrag.startVal + dy, 3.0f, 65.0f); break;
            case 2: v = std::clamp(gDrag.startVal + dy, 3.0f, 65.0f); break;
            case 3: v = std::clamp(gDrag.startVal + dy, 0.0f, 22.0f); break;
            case 4: v = std::clamp(gDrag.startVal - dy * 10.0f, -12.0f, 12.0f); break;
            case 5: v = std::clamp(gDrag.startVal - dy * 10.0f, -20.0f, 30.0f); break;
            case 6: v = std::clamp(gDrag.startVal - dy * 0.25f, 0.0f, 1.0f); break;
            case 7: v = std::clamp(gDrag.startVal - dy, -6.0f, 40.0f); break;
            case 8: v = std::clamp(gDrag.startVal + dy, -10.0f, 10.0f); break;
            case 9: v = std::clamp(gDrag.startVal + dx / 7.8f, -0.8f, 0.8f); if (sp.part != fbh::PartType::Side) sp.part = fbh::PartType::Side; break;
            case 10: v = std::clamp(gDrag.startVal + dx / 7.0f, 0.2f, 1.0f); break;
            case 20: v = std::clamp(gDrag.startVal + dy, 6.0f, 60.0f); break;
        }
        *target = v;
        if (gDrag.handle == 1 && sp.lengthTopCm > v) sp.lengthTopCm = v;     // top layer can't be longer than the back
        if (!ImGui::IsMouseDown(0)) { gDrag.handle = -1; commit = true; }
    } else if (!ImGui::IsMouseDown(0)) {
        gDrag.handle = -1;
    }
    d->AddText(ImVec2(o.x + 6, o.y + 4), IM_COL32(120, 126, 136, 255), "Side");
    d->AddText(ImVec2(o.x + halfW + 6, o.y + 4), IM_COL32(120, 126, 136, 255), "Front");
    return commit;
}

// ---------------------------------------------------------------------------------------------------------------
// Top-down head map for gathers. Azimuth 0 = face (up), +90 = +x = character's left (screen left when seen from above).
// Elevation 90 = crown (centre), -45 = outer ring (nape / below the ears).
// ---------------------------------------------------------------------------------------------------------------
static ImVec2 mapPos(ImVec2 c, float R, float azDeg, float elDeg) {
    const float r = std::clamp((90.0f - elDeg) / 135.0f, 0.0f, 1.0f) * R;
    const float a = azDeg * 3.14159f / 180.0f;
    return ImVec2(c.x - std::sin(a) * r, c.y - std::cos(a) * r);
}
static void mapInv(ImVec2 c, float R, ImVec2 p, float& azDeg, float& elDeg) {
    const float dx = -(p.x - c.x), dy = -(p.y - c.y);
    const float r = std::min(1.0f, std::sqrt(dx * dx + dy * dy) / R);
    azDeg = std::atan2(dx, dy) * 180.0f / 3.14159f;
    elDeg = 90.0f - r * 135.0f;
}

static int gMapDrag = -1;   // tie index * 2 (+1 = scalp braid start)
static bool headMap(fbh::StyleSpec& sp, float size) {
    const ImVec2 o = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##HairGatherMap", ImVec2(size, size));
    const bool active = ImGui::IsItemActive();
    ImDrawList* d = ImGui::GetWindowDrawList();
    d->AddRectFilled(o, ImVec2(o.x + size, o.y + size), kBg, 4.0f);
    const ImVec2 c(o.x + size * 0.5f, o.y + size * 0.53f);
    const float R = size * 0.42f;
    // region shading
    for (size_t i = 0; i < sp.ties.size(); ++i) {
        const auto& t = sp.ties[i];
        const ImU32 col = int(i) == gSelTie ? IM_COL32(75, 157, 215, 45) : IM_COL32(176, 132, 82, 30);
        if (t.region == fbh::TieRegion::All) d->AddCircleFilled(c, R, col, 40);
        else if (t.region == fbh::TieRegion::Top) d->AddCircleFilled(c, R * 0.45f, col, 30);
        else {
            const float sg = t.region == fbh::TieRegion::Left ? -1.0f : 1.0f;   // left = +x = screen left
            d->PathArcTo(c, R, sg < 0 ? 3.14159f * 0.5f : -3.14159f * 0.5f, sg < 0 ? 3.14159f * 1.5f : 3.14159f * 0.5f, 24);
            d->PathFillConvex(col);
        }
    }
    d->AddCircle(c, R, kSkin, 40, 1.5f);
    d->AddCircle(c, R * (90.0f / 135.0f), IM_COL32(70, 75, 84, 255), 32, 1.0f);   // equator (ear level)
    d->AddTriangleFilled(ImVec2(c.x - 7, c.y - R - 1), ImVec2(c.x + 7, c.y - R - 1), ImVec2(c.x, c.y - R - 11), kSkin);
    d->AddText(ImVec2(c.x - R - 14, c.y - 7), kSkin, "L");
    d->AddText(ImVec2(c.x + R + 5, c.y - 7), kSkin, "R");
    if (sp.part != fbh::PartType::None) {
        const float px = sp.part == fbh::PartType::Side ? -sp.partOffset * R * 0.5f : 0.0f;   // partOffset + = +x side
        d->AddLine(ImVec2(c.x + px, c.y - R * 0.95f), ImVec2(c.x + px, c.y), kHandle, 1.5f);
    }
    const ImVec2 mp = ImGui::GetIO().MousePos;
    int hot = -1;
    for (size_t i = 0; i < sp.ties.size(); ++i) {
        const auto& t = sp.ties[i];
        const ImVec2 a = mapPos(c, R, t.azimuthDeg, t.elevationDeg);
        const bool sel = int(i) == gSelTie;
        if (t.kind == fbh::TieKind::ScalpBraid) {
            const ImVec2 s0 = mapPos(c, R, t.startAzimuthDeg, t.startElevationDeg);
            d->AddLine(s0, a, sel ? kSel : kHair, t.braidWidthCm * 1.6f);
            d->AddCircle(s0, 5.0f, sel ? kSel : kHandle, 12, 2.0f);
            uiProbeRect("tiestart:" + std::to_string(i), s0.x - 6, s0.y - 6, s0.x + 6, s0.y + 6);
            if (std::abs(mp.x - s0.x) < 7 && std::abs(mp.y - s0.y) < 7) hot = int(i) * 2 + 1;
        }
        const float rr = t.kind == fbh::TieKind::Bun ? std::max(6.0f, t.bunRadiusCm * R / 14.0f) : 6.0f;
        d->AddCircleFilled(a, rr, sel ? kSel : kHandle, 16);
        d->AddText(ImVec2(a.x + rr + 2, a.y - 7), IM_COL32(220, 224, 230, 255), std::to_string(i + 1).c_str());
        uiProbeRect("tie:" + std::to_string(i), a.x - rr, a.y - rr, a.x + rr, a.y + rr);
        if (std::abs(mp.x - a.x) < rr + 1 && std::abs(mp.y - a.y) < rr + 1) hot = int(i) * 2;
    }
    bool commit = false;
    if (active && ImGui::IsMouseClicked(0) && hot >= 0) { gMapDrag = hot; gSelTie = hot / 2; }
    if (gMapDrag >= 0 && gMapDrag / 2 < int(sp.ties.size())) {
        auto& t = sp.ties[gMapDrag / 2];
        float az, el;
        mapInv(c, R, mp, az, el);
        el = std::clamp(el, -45.0f, 80.0f);
        if (gMapDrag & 1) { t.startAzimuthDeg = az; t.startElevationDeg = el; } else { t.azimuthDeg = az; t.elevationDeg = el; }
        ImGui::SetTooltip("azimuth %.0f\xc2\xb0  elevation %.0f\xc2\xb0", az, el);
        if (!ImGui::IsMouseDown(0)) { gMapDrag = -1; commit = true; }
    } else if (!ImGui::IsMouseDown(0)) {
        gMapDrag = -1;
    }
    if (hot >= 0 && gMapDrag < 0) ImGui::SetTooltip(hot & 1 ? "Braid start (drag)" : "Gather anchor (drag)");
    return commit;
}

static fbh::TieSpec newTie(fbh::TieKind k, const fbh::StyleSpec& sp) {
    fbh::TieSpec t;
    t.kind = k;
    // pick a free region so the spec stays valid
    bool used[4] = {false, false, false, false};
    for (const auto& x : sp.ties) used[int(x.region)] = true;
    t.region = sp.ties.empty() ? fbh::TieRegion::All : (!used[2] ? fbh::TieRegion::Left : (!used[3] ? fbh::TieRegion::Right : fbh::TieRegion::Top));
    const float side = t.region == fbh::TieRegion::Left ? 1.0f : (t.region == fbh::TieRegion::Right ? -1.0f : 0.0f);
    t.azimuthDeg = side == 0.0f ? 180.0f : side * 120.0f;
    t.elevationDeg = k == fbh::TieKind::Bun ? 15.0f : -10.0f;
    if (k == fbh::TieKind::Bun) { t.bunRadiusCm = 4.5f; t.tailLengthCm = 30.0f; }
    if (k == fbh::TieKind::Braid) { t.braidWidthCm = 3.0f; t.braidPeriodCm = 4.0f; t.tailLengthCm = 26.0f; }
    if (k == fbh::TieKind::ScalpBraid) {
        t.braidWidthCm = side == 0.0f ? 5.0f : 3.4f; t.braidPeriodCm = side == 0.0f ? 7.8f : 5.2f; t.tailLengthCm = 22.0f;
        t.startAzimuthDeg = side * 20.0f; t.startElevationDeg = 54.0f; t.azimuthDeg = side == 0.0f ? 180.0f : side * 150.0f; t.elevationDeg = -32.0f;
    }
    return t;
}

// ---------------------------------------------------------------------------------------------------------------
// Modular hair parts (after the part-based creators: base cut, bangs, rear and top gathers are picked separately and
// combine freely). Every option rewrites only its own fields of the spec, so picking bangs keeps the cut and the
// gathers. The icons are the user's current hair with the option applied, drawn flat, with that part in white.
// ---------------------------------------------------------------------------------------------------------------
using PartFx = void (*)(fbh::StyleSpec&);
struct PartOpt { const char* name; const char* caption; const char* desc; int view; PartFx fx; };

static bool approxEq(float a, float b, float tol) { return std::abs(a - b) <= tol; }

// ---- base: the cut over the top and sides (it also sets a matching back length; Rear refines it) ----
static void baseCut(fbh::StyleSpec& s, float t, float sd, float b, fbh::PartType part, float off, fbh::FlowMode fl, float lift, float layer) {
    s.lengthTopCm = t; s.lengthSideCm = sd; s.lengthBackCm = b;
    s.part = part; if (part == fbh::PartType::Side) s.partOffset = off;
    s.flow = fl; s.rootLift = lift; s.layering = layer;
    s.cutEnabled = false; s.napeOffsetMm = 0.0f;
    if (std::max({t, sd, b}) < 20.0f) s.ties.clear();   // too short to gather
    if (t < 3.0f) s.bangsLengthCm = 0.0f;
    if (fl != fbh::FlowMode::Fall) s.tuckBehindEars = false;
}
using PT = fbh::PartType; using FM = fbh::FlowMode;
static const PartOpt kBase[] = {
    {"Buzz cut", "Buzz", "Clipper short all over", 0, [](fbh::StyleSpec& s) { baseCut(s, 0.9f, 0.7f, 0.7f, PT::None, 0, FM::Fall, 0.2f, 0); }},
    {"Crew cut", "Crew", "Short top brushed back, short sides", 1, [](fbh::StyleSpec& s) { baseCut(s, 3.5f, 1.2f, 1.2f, PT::None, 0, FM::SweptBack, 0.6f, 0); }},
    {"Crop", "Crop", "Short textured top falling forward", 0, [](fbh::StyleSpec& s) { baseCut(s, 5.0f, 1.6f, 1.8f, PT::None, 0, FM::Fall, 0.4f, 0); }},
    {"Short side part", "Side part", "Short, parted on the side", 0, [](fbh::StyleSpec& s) { baseCut(s, 8.0f, 2.5f, 2.6f, PT::Side, 0.5f, FM::Fall, 0.45f, 0); }},
    {"Spiky", "Spiky", "Short top standing up and out", 0, [](fbh::StyleSpec& s) { baseCut(s, 6.0f, 1.5f, 1.6f, PT::None, 0, FM::Radial, 0.85f, 0); }},
    {"Slick back", "Slick back", "Longer top combed straight back", 1, [](fbh::StyleSpec& s) { baseCut(s, 13.0f, 4.0f, 4.5f, PT::None, 0, FM::SweptBack, 0.3f, 0); }},
    {"Bob", "Bob", "Jaw-length, one length", 0, [](fbh::StyleSpec& s) { baseCut(s, 18.0f, 17.0f, 16.0f, PT::None, 0, FM::Fall, 0.3f, 0); }},
    {"Side part medium length", "Side part\nmedium", "Chin to collar length, side part", 0, [](fbh::StyleSpec& s) { baseCut(s, 22.0f, 20.0f, 21.0f, PT::Side, 0.45f, FM::Fall, 0.35f, 0); }},
    {"Layered", "Layered", "Medium length with shorter layers on top", 0, [](fbh::StyleSpec& s) { baseCut(s, 24.0f, 20.0f, 26.0f, PT::None, 0, FM::Fall, 0.45f, 0.7f); }},
    {"Long centre part", "Centre\nlong", "Long hair parted in the middle", 0, [](fbh::StyleSpec& s) { baseCut(s, 40.0f, 38.0f, 42.0f, PT::Center, 0, FM::Fall, 0.3f, 0.2f); }},
    {"Side swept long", "Swept\nlong", "Long hair swept over from a deep side part", 0, [](fbh::StyleSpec& s) { baseCut(s, 40.0f, 38.0f, 42.0f, PT::Side, 0.6f, FM::Fall, 0.35f, 0.2f); }},
    {"Swept back long", "Back\nlong", "Long hair combed back off the face", 1, [](fbh::StyleSpec& s) { baseCut(s, 38.0f, 36.0f, 42.0f, PT::None, 0, FM::SweptBack, 0.3f, 0.2f); }},
};
static bool sameBase(const fbh::StyleSpec& a, const fbh::StyleSpec& b) {
    return a.part == b.part && a.flow == b.flow && (a.part != PT::Side || (a.partOffset > 0) == (b.partOffset > 0)) &&
           approxEq(a.lengthTopCm, b.lengthTopCm, std::max(0.6f, 0.15f * b.lengthTopCm)) && approxEq(a.lengthSideCm, b.lengthSideCm, std::max(0.6f, 0.15f * b.lengthSideCm)) &&
           approxEq(a.layering, b.layering, 0.15f);
}

// ---- bangs ----
static void bangs(fbh::StyleSpec& s, float len, float width, float wispy, float sweep) {
    s.bangsLengthCm = len; s.bangsWidth = width; s.bangsWispy = wispy; s.bangsSweep = sweep;
}
static const PartOpt kBangs[] = {
    {"No bangs", "None", "Forehead clear", 0, [](fbh::StyleSpec& s) { bangs(s, 0.0f, 0.6f, 0.4f, 0.0f); }},
    {"Side bangs R", "Side R", "Fringe swept to the character's right", 0, [](fbh::StyleSpec& s) { bangs(s, 9.0f, 0.62f, 0.35f, -1.0f); }},
    {"Side bangs L", "Side L", "Fringe swept to the character's left", 0, [](fbh::StyleSpec& s) { bangs(s, 9.0f, 0.62f, 0.35f, 1.0f); }},
    {"Long bangs", "Long", "Long curtain fringe parted in the middle", 0, [](fbh::StyleSpec& s) { bangs(s, 15.0f, 0.85f, 0.7f, 0.0f); s.part = PT::Center; }},
    {"Baby bangs", "Baby", "Very short blunt fringe high on the forehead", 0, [](fbh::StyleSpec& s) { bangs(s, 2.5f, 0.72f, 0.2f, 0.0f); }},
    {"Full bangs", "Full", "Heavy fringe to the brows", 0, [](fbh::StyleSpec& s) { bangs(s, 9.0f, 0.85f, 0.25f, 0.0f); if (s.part == PT::Side) s.part = PT::None; }},
    {"Air bangs", "Air", "Thin see-through fringe", 0, [](fbh::StyleSpec& s) { bangs(s, 6.5f, 0.7f, 0.9f, 0.0f); }},
    {"Wispy bangs", "Wispy", "Short, piecey fringe", 0, [](fbh::StyleSpec& s) { bangs(s, 4.0f, 0.6f, 0.7f, 0.0f); }},
};
static bool sameBangs(const fbh::StyleSpec& a, const fbh::StyleSpec& b) {
    if (b.bangsLengthCm < 0.05f) return a.bangsLengthCm < 0.05f;
    return approxEq(a.bangsLengthCm, b.bangsLengthCm, 1.2f) && approxEq(a.bangsWispy, b.bangsWispy, 0.12f) && approxEq(a.bangsSweep, b.bangsSweep, 0.3f) && approxEq(a.bangsWidth, b.bangsWidth, 0.12f);
}

// ---- rear: back length and nape ----
static void rear(fbh::StyleSpec& s, float back, float nape) {
    s.lengthBackCm = back; s.napeOffsetMm = nape; s.cutEnabled = false;
    if (back < 20.0f) { s.ties.erase(std::remove_if(s.ties.begin(), s.ties.end(), [](const fbh::TieSpec& t) { return t.region != fbh::TieRegion::Top; }), s.ties.end()); }
}
static const PartOpt kRear[] = {
    {"Undercut fade", "Undercut\nfade", "Clipped sides and nape under the top", 1, [](fbh::StyleSpec& s) { rear(s, 0.8f, 6.0f); s.lengthSideCm = std::min(s.lengthSideCm, 0.6f); s.tuckBehindEars = false; }},
    {"Tapered", "Tapered", "Back and sides cut shorter than the top", 1, [](fbh::StyleSpec& s) { rear(s, std::clamp(s.lengthTopCm * 0.4f, 1.4f, 6.0f), 0.0f); s.lengthSideCm = std::min(s.lengthSideCm, std::max(1.2f, s.lengthTopCm * 0.35f)); }},
    {"Short back", "Short", "Short at the nape", 1, [](fbh::StyleSpec& s) { rear(s, 6.0f, 0.0f); }},
    {"Collar length", "Collar", "Back reaches the collar", 1, [](fbh::StyleSpec& s) { rear(s, 13.0f, 0.0f); }},
    {"Shoulder length", "Shoulder", "Back reaches the shoulders", 1, [](fbh::StyleSpec& s) { rear(s, 28.0f, 0.0f); }},
    {"Long back", "Long", "Past the shoulders", 1, [](fbh::StyleSpec& s) { rear(s, 44.0f, 0.0f); }},
    {"Very long back", "Very long", "Mid-back length", 1, [](fbh::StyleSpec& s) { rear(s, 60.0f, 0.0f); }},
};
static bool sameRear(const fbh::StyleSpec& a, const fbh::StyleSpec& b) {
    return approxEq(a.lengthBackCm, b.lengthBackCm, std::max(0.6f, 0.12f * b.lengthBackCm)) && approxEq(a.napeOffsetMm, b.napeOffsetMm, 1.5f) &&
           approxEq(a.lengthSideCm, b.lengthSideCm, std::max(0.5f, 0.12f * b.lengthSideCm));
}

// ---- top: gathers ----
static fbh::TieSpec tie(fbh::TieKind k, fbh::TieRegion r, float az, float el) {
    fbh::TieSpec t; t.kind = k; t.region = r; t.azimuthDeg = az; t.elevationDeg = el;
    t.tailLengthCm = 28.0f; t.tailSpread = 0.45f; t.bunRadiusCm = 4.2f; t.braidWidthCm = 2.8f; t.braidPeriodCm = 3.6f;
    return t;
}
// gathers need length: short hair is grown out to a length a tail or bun can hold
static void gatherAll(fbh::StyleSpec& s, std::vector<fbh::TieSpec> ties) {
    s.lengthTopCm = std::max(s.lengthTopCm, 32.0f); s.lengthSideCm = std::max(s.lengthSideCm, 32.0f); s.lengthBackCm = std::max(s.lengthBackCm, 34.0f);
    s.napeOffsetMm = std::min(s.napeOffsetMm, 0.0f); s.cutEnabled = false;
    s.ties = std::move(ties);
    if (s.ties.size() == 2) { s.part = PT::Center; s.flow = FM::Fall; }
    else if (s.ties[0].kind != fbh::TieKind::ScalpBraid || s.ties[0].region == fbh::TieRegion::All) { s.flow = FM::SweptBack; s.bangsLengthCm = std::min(s.bangsLengthCm, 6.0f); }
}
static std::vector<fbh::TieSpec> pair(fbh::TieSpec l) {
    fbh::TieSpec r = l;
    l.region = fbh::TieRegion::Left; r.region = fbh::TieRegion::Right;
    r.azimuthDeg = -l.azimuthDeg; r.startAzimuthDeg = -l.startAzimuthDeg;
    return {l, r};
}
using TK = fbh::TieKind; using TR = fbh::TieRegion;
static const PartOpt kTop[] = {
    {"Loose", "Loose", "No gathers", 1, [](fbh::StyleSpec& s) { s.ties.clear(); }},
    {"Ponytail", "Ponytail", "All hair in one tail at the back of the head", 1, [](fbh::StyleSpec& s) { auto t = tie(TK::Ponytail, TR::All, 180, 8); t.tailLengthCm = 30; t.tailSpread = 0.5f; gatherAll(s, {t}); }},
    {"High ponytail", "High\nponytail", "Tail tied at the crown", 1, [](fbh::StyleSpec& s) { auto t = tie(TK::Ponytail, TR::All, 180, 34); t.tailLengthCm = 30; t.tailSpread = 0.5f; gatherAll(s, {t}); }},
    {"Low ponytail", "Low\nponytail", "Tail tied at the nape", 1, [](fbh::StyleSpec& s) { auto t = tie(TK::Ponytail, TR::All, 180, -22); t.tailLengthCm = 30; t.tailSpread = 0.5f; gatherAll(s, {t}); }},
    {"Side ponytail R", "Side tail\nR", "Low tail over the character's right shoulder", 0, [](fbh::StyleSpec& s) { auto t = tie(TK::Ponytail, TR::All, -110, -12); t.tailLengthCm = 30; gatherAll(s, {t}); }},
    {"Side ponytail L", "Side tail\nL", "Low tail over the character's left shoulder", 0, [](fbh::StyleSpec& s) { auto t = tie(TK::Ponytail, TR::All, 110, -12); t.tailLengthCm = 30; gatherAll(s, {t}); }},
    {"Half up bun", "Half up\nbun", "Top section in a small bun, the rest loose", 1, [](fbh::StyleSpec& s) {
        auto t = tie(TK::Bun, TR::Top, 180, 45); t.bunRadiusCm = 3.0f;
        s.lengthTopCm = std::max(s.lengthTopCm, 24.0f); s.cutEnabled = false; s.ties = {t}; }},
    {"Top knot", "Top knot", "All hair in a small knot on the crown", 1, [](fbh::StyleSpec& s) { auto t = tie(TK::Bun, TR::All, 180, 62); t.bunRadiusCm = 3.2f; gatherAll(s, {t}); }},
    {"High bun", "High bun", "Large bun high on the head", 1, [](fbh::StyleSpec& s) { auto t = tie(TK::Bun, TR::All, 180, 48); t.bunRadiusCm = 4.5f; gatherAll(s, {t}); }},
    {"Low bun", "Low bun", "Bun at the nape", 1, [](fbh::StyleSpec& s) { auto t = tie(TK::Bun, TR::All, 180, 8); t.bunRadiusCm = 4.5f; gatherAll(s, {t}); }},
    {"Space buns", "Space\nbuns", "Two buns high on the head", 0, [](fbh::StyleSpec& s) { auto t = tie(TK::Bun, TR::All, 62, 46); t.bunRadiusCm = 3.2f; gatherAll(s, pair(t)); }},
    {"Double low buns", "Low\nbuns", "Two buns behind the ears", 0, [](fbh::StyleSpec& s) { auto t = tie(TK::Bun, TR::All, 122, -4); t.bunRadiusCm = 3.4f; gatherAll(s, pair(t)); }},
    {"Pigtails", "Pigtails", "Two tails, left and right", 0, [](fbh::StyleSpec& s) { auto t = tie(TK::Ponytail, TR::All, 118, -4); t.tailLengthCm = 24; t.tailSpread = 0.4f; gatherAll(s, pair(t)); }},
    {"Braid", "Braid", "One plait down the back", 1, [](fbh::StyleSpec& s) { auto t = tie(TK::Braid, TR::All, 180, 0); t.braidWidthCm = 3.0f; t.braidPeriodCm = 4.0f; t.tailLengthCm = 26; gatherAll(s, {t}); }},
    {"Two braids", "Two\nbraids", "Two plaits, left and right", 0, [](fbh::StyleSpec& s) { auto t = tie(TK::Braid, TR::All, 120, -6); t.braidWidthCm = 2.6f; t.braidPeriodCm = 3.2f; t.tailLengthCm = 24; gatherAll(s, pair(t)); }},
    {"French braid", "French\nbraid", "Braided close to the scalp from the crown", 1, [](fbh::StyleSpec& s) {
        auto t = tie(TK::ScalpBraid, TR::All, 180, -36); t.startAzimuthDeg = 0; t.startElevationDeg = 56; t.tailLengthCm = 22; t.braidWidthCm = 5.0f; t.braidPeriodCm = 7.8f; gatherAll(s, {t}); }},
    {"Dutch braids", "Dutch\nbraids", "Two raised braids along the scalp", 0, [](fbh::StyleSpec& s) {
        auto t = tie(TK::ScalpBraid, TR::All, 150, -30); t.raised = true; t.startAzimuthDeg = 20; t.startElevationDeg = 52; t.tailLengthCm = 22; t.braidWidthCm = 3.4f; t.braidPeriodCm = 5.2f;
        gatherAll(s, pair(t)); }},
};
static bool sameTop(const fbh::StyleSpec& a, const fbh::StyleSpec& b) {
    if (a.ties.size() != b.ties.size()) return false;
    for (size_t i = 0; i < a.ties.size(); ++i) {
        const auto &x = a.ties[i], &y = b.ties[i];
        if (x.kind != y.kind || x.region != y.region || !approxEq(x.azimuthDeg, y.azimuthDeg, 20.0f) || !approxEq(x.elevationDeg, y.elevationDeg, 9.0f)) return false;
        if (x.kind == TK::Bun && !approxEq(x.bunRadiusCm, y.bunRadiusCm, 0.9f) && x.region == TR::All && std::abs(x.azimuthDeg) > 150.0f && x.elevationDeg > 55.0f) return false;
    }
    return true;
}

static const ImU32 kBoxLine = IM_COL32(84, 92, 99, 255), kCaption = IM_COL32(222, 226, 230, 255);

// one tile: icon over a (two-line) caption
static bool partTile(const PartOpt& o, const fbh::StyleSpec& look, int focus, bool selected, float size, int capLines) {
    ImGui::PushID(o.name);
    const float lh = ImGui::GetTextLineHeight();
    const float capH = lh * float(capLines) + 4.0f;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const bool hit = ImGui::InvisibleButton("##part", ImVec2(size, size + capH));
    uiProbeNote(o.name);
    uiProbeSetSelected(selected);
    const bool hov = ImGui::IsItemHovered();
    ImDrawList* d = ImGui::GetWindowDrawList();
    if (selected || hov) d->AddRectFilled(p, ImVec2(p.x + size, p.y + size + capH), selected ? IM_COL32(40, 66, 94, 255) : IM_COL32(62, 70, 77, 255), 6.0f);
    paintStyleIn(d, ImVec2(p.x + 2.0f, p.y + 2.0f), size - 4.0f, look, o.view, focus, 1.22f);
    if (selected) d->AddRect(p, ImVec2(p.x + size, p.y + size + capH), kSel, 6.0f, 0, 1.6f);
    // centred caption, one or two lines
    d->PushClipRect(p, ImVec2(p.x + size, p.y + size + capH), true);
    const char* c = o.caption;
    float y = p.y + size - 2.0f;
    while (c && *c) {
        const char* e = std::strchr(c, '\n');
        const char* end = e ? e : c + std::strlen(c);
        const ImVec2 ts = ImGui::CalcTextSize(c, end);
        d->AddText(ImVec2(p.x + std::max(1.0f, (size - ts.x) * 0.5f), y), selected ? IM_COL32(160, 208, 245, 255) : kCaption, c, end);
        y += lh;
        c = e ? e + 1 : nullptr;
    }
    d->PopClipRect();
    if (hov) ui20::tip(o.name, nullptr, o.desc);
    ImGui::PopID();
    return hit;
}

// a titled box of part tiles; returns the clicked option or -1
static int partGroup(const char* title, int focus, const fbh::StyleSpec& sp, const PartOpt* opts, int n,
                     bool (*same)(const fbh::StyleSpec&, const fbh::StyleSpec&), float avail, ImFont* bold) {
    ImGui::PushID(title);
    ImDrawList* d = ImGui::GetWindowDrawList();
    // header: the current hair with this part in white, and the part name
    const ImVec2 h = ImGui::GetCursorScreenPos();
    const float hs = 30.0f;
    paintStyleIn(d, h, hs, sp, focus == kPartRear || focus == kPartTop ? 1 : 0, focus, 1.22f);
    ImGui::Dummy(ImVec2(hs, hs));
    ImGui::SameLine(0.0f, 8.0f);
    if (bold) ImGui::PushFont(bold);
    ImGui::SetCursorScreenPos(ImVec2(ImGui::GetCursorScreenPos().x, h.y + (hs - ImGui::GetTextLineHeight()) * 0.5f));
    ImGui::TextUnformatted(title);
    if (bold) ImGui::PopFont();
    ImGui::SetCursorScreenPos(ImVec2(h.x, h.y + hs + 2.0f));

    const float pad = 6.0f, gap = 4.0f;
    const int cols = avail > 330.0f ? 5 : 4;
    const float size = std::floor(std::min(76.0f, (avail - 2.0f * pad - gap * float(cols - 1)) / float(cols)));
    int capLines = 1;
    for (int i = 0; i < n; ++i) if (std::strchr(opts[i].caption, '\n')) capLines = 2;
    const ImVec2 b0 = ImGui::GetCursorScreenPos();
    ImGui::SetCursorScreenPos(ImVec2(b0.x + pad, b0.y + pad));
    int hit = -1;
    for (int i = 0; i < n; ++i) {
        if (i % cols) ImGui::SameLine(0.0f, gap);
        else if (i) ImGui::SetCursorScreenPos(ImVec2(b0.x + pad, ImGui::GetCursorScreenPos().y + gap - ImGui::GetStyle().ItemSpacing.y));
        fbh::StyleSpec look = sp;
        opts[i].fx(look);
        if (partTile(opts[i], look, focus, same(sp, look), size, capLines)) hit = i;
    }
    const float yEnd = ImGui::GetItemRectMax().y + pad;
    d->AddRect(b0, ImVec2(b0.x + avail, yEnd), kBoxLine, 6.0f, 0, 1.0f);
    ImGui::SetCursorScreenPos(ImVec2(b0.x, yEnd + 8.0f));
    ImGui::Dummy(ImVec2(avail, 0.0f));
    ImGui::PopID();
    return hit;
}

// ---------------------------------------------------------------------------------------------------------------
// Facial hair icons: the flat front head with the beard zones of a FBBeardParams in white (translucent for stubble,
// solid and hanging lower for long beards).
// ---------------------------------------------------------------------------------------------------------------
static void paintBeardIcon(ImDrawList* d, ImVec2 o, float s, const fb::FBBeardParams& bp) {
    const float k = s / 26.0f, cx = o.x + s * 0.5f, cy = o.y + s * 0.30f;
    auto P = [&](float x, float y) { return ImVec2(cx + x * k, cy - y * k); };
    d->PushClipRect(o, ImVec2(o.x + s, o.y + s), true);
    gPal = flatPal(-1);
    drawHeadFront(d, P);
    if (bp.enabled) {
        const float L = bp.lengthMm;
        const float alpha = std::clamp(0.32f + L / 8.0f, 0.32f, 1.0f);
        const float drop = std::clamp(L / 10.0f, 0.0f, 3.0f);   // long beards hang below the chin (cm)
        const float band = bp.jawBandMm > 0.01f ? std::clamp(bp.jawBandMm / 30.0f, 0.15f, 1.0f) : 1.0f;
        const float cl = bp.cheekLineMm * 0.1f, nl = bp.neckLineMm * 0.1f;
        auto strip = [&](const std::vector<ImVec2>& topCm, const std::vector<ImVec2>& botCm, float wgt) {
            if (wgt < 0.05f) return;
            std::vector<ImVec2> t, b;
            for (const auto& q : topCm) t.push_back(P(q.x, q.y));
            for (const auto& q : botCm) b.push_back(P(q.x, q.y));
            const ImU32 c = IM_COL32(238, 240, 242, int(255.0f * alpha * std::clamp(wgt, 0.0f, 1.0f)));
            fillStrip(d, resample(t, 12), resample(b, 12), c, c, 1.0f);
        };
        auto lerpPts = [](const std::vector<ImVec2>& a, const std::vector<ImVec2>& b, float t) {
            std::vector<ImVec2> r;
            for (size_t i = 0; i < a.size(); ++i) r.push_back(ImVec2(a[i].x + (b[i].x - a[i].x) * t, a[i].y + (b[i].y - a[i].y) * t));
            return r;
        };
        // neck first (behind the chin)
        strip({{-4.3f, -11.0f}, {0.0f, -12.4f}, {4.3f, -11.0f}}, {{-4.4f, -13.6f + nl}, {0.0f, -15.2f + nl}, {4.4f, -13.6f + nl}}, bp.neck);
        for (int sg : {-1, 1}) {
            const float f = float(sg);
            const std::vector<ImVec2> outer = {{f * 7.7f, -0.8f}, {f * 7.5f, -3.0f}, {f * 6.9f, -5.6f}, {f * 5.4f, -8.8f}, {f * 3.0f, -11.1f - drop}};
            const std::vector<ImVec2> inner = {{f * 6.6f, -0.4f + cl}, {f * 5.0f, -3.4f + cl}, {f * 3.5f, -6.3f + 0.6f * cl}, {f * 3.0f, -8.6f}, {f * 2.6f, -10.4f - 0.6f * drop}};
            strip(outer, lerpPts(outer, inner, band), bp.cheeks);
            strip({{f * 7.9f, 2.4f}, {f * 7.7f, -1.2f}}, {{f * 7.0f, 2.4f}, {f * 6.8f, -0.8f}}, bp.sideburns);
        }
        const std::vector<ImVec2> chinBot = {{-3.4f, -10.3f - 0.8f * drop}, {-1.6f, -11.8f - drop}, {1.6f, -11.8f - drop}, {3.4f, -10.3f - 0.8f * drop}};
        const std::vector<ImVec2> chinTop = {{-3.0f, -7.9f}, {-1.5f, -8.5f}, {1.5f, -8.5f}, {3.0f, -7.9f}};
        strip(lerpPts(chinBot, chinTop, band), chinBot, bp.chin);
        strip({{-2.9f, -7.3f}, {-2.2f, -6.2f}, {0.0f, -5.7f}, {2.2f, -6.2f}, {2.9f, -7.3f}},
              {{-2.6f, -7.5f}, {-2.0f, -7.0f}, {0.0f, -6.7f}, {2.0f, -7.0f}, {2.6f, -7.5f}}, bp.moustache);
    }
    gPal = classicPal();
    d->PopClipRect();
}

static bool beardTile(const char* name, const char* desc, const fb::FBBeardParams& look, bool selected, float size) {
    ImGui::PushID(name);
    const float capH = ImGui::GetTextLineHeight() * 2.0f + 4.0f;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const bool hit = ImGui::InvisibleButton("##beard", ImVec2(size, size + capH));
    uiProbeNote(name);
    uiProbeSetSelected(selected);
    const bool hov = ImGui::IsItemHovered();
    ImDrawList* d = ImGui::GetWindowDrawList();
    if (selected || hov) d->AddRectFilled(p, ImVec2(p.x + size, p.y + size + capH), selected ? IM_COL32(40, 66, 94, 255) : IM_COL32(62, 70, 77, 255), 6.0f);
    paintBeardIcon(d, ImVec2(p.x + 2.0f, p.y + 2.0f), size - 4.0f, look);
    if (selected) d->AddRect(p, ImVec2(p.x + size, p.y + size + capH), kSel, 6.0f, 0, 1.6f);
    // caption: up to two words per line
    d->PushClipRect(p, ImVec2(p.x + size, p.y + size + capH), true);
    std::string cap = name;
    const size_t sp = cap.find(' ');
    const std::string l1 = sp == std::string::npos ? cap : cap.substr(0, sp), l2 = sp == std::string::npos ? std::string() : cap.substr(sp + 1);
    float y = p.y + size - 2.0f;
    for (const std::string& ln : {l1, l2}) {
        if (ln.empty()) continue;
        const ImVec2 ts = ImGui::CalcTextSize(ln.c_str());
        d->AddText(ImVec2(p.x + std::max(1.0f, (size - ts.x) * 0.5f), y), selected ? IM_COL32(160, 208, 245, 255) : kCaption, ln.c_str());
        y += ImGui::GetTextLineHeight();
    }
    d->PopClipRect();
    if (hov) ui20::tip(name, nullptr, desc);
    ImGui::PopID();
    return hit;
}

}  // namespace hair20

// stock hairstyle drawn on a card that has no render of this character yet (CharacterCreatorUI.cpp hair cards)
static void paintHairPresetCard(ImDrawList* d, ImVec2 o, float s, const char* presetId) {
    static std::map<std::string, fbh::StyleSpec> presets;
    if (presets.empty()) for (const auto& p : fbh::builtinPresets()) presets[p.name] = p;
    auto it = presets.find(presetId);
    if (it == presets.end()) return;
    d->AddRectFilled(o, ImVec2(o.x + s, o.y + s), hair20::kBg, 4.0f);
    hair20::paintStyleIn(d, ImVec2(o.x + s * 0.06f, o.y + s * 0.08f), s * 0.88f, it->second, -1);
}

// Full Hair Builder (inspector Hair tab).
static void drawHairBuilder(CharacterCreatorContext& ctx, bool& anyCommit) {
    if (!ctx.studio) return;
    auto& sp = ctx.studio->spec;
    auto& hr = ctx.studio->renderer();
    const float avail = ImGui::GetContentRegionAvail().x;
    bool regen = false, colourEdit = false;
    auto commitIf = [&](bool geom) {
        if (ImGui::IsItemDeactivatedAfterEdit()) { anyCommit = true; regen |= geom; }
    };
    auto named = [&]() { if (sp.name.rfind("custom", 0) != 0) sp.name = "custom_" + sp.name; };

    // ---- start / status row ----
    {
        if (ui20::iconLabelButton(fbicon::kFilePlus, "New groom##Start a new groom from scratch", nullptr,
                                  "Short even crop, no gathers: build the style up from here")) {
            fbh::StyleSpec s;
            s.name = "custom";
            s.lengthTopCm = 6.0f; s.lengthSideCm = 5.0f; s.lengthBackCm = 6.0f;
            s.eumelanin = sp.eumelanin; s.pheomelanin = sp.pheomelanin; s.gray = sp.gray;
            sp = s;
            if (ctx.showHair) *ctx.showHair = true;
            hair20::gSelTie = 0;
            regen = true; anyCommit = true;
        }
        ImGui::SameLine(0.0f, 4.0f);
        const bool bald = ctx.showHair && !*ctx.showHair;
        if (ui20::iconButton(fbicon::kEraser, "Bald (hide hair)", "H", "Show the scalp without hair", bald) && ctx.showHair) *ctx.showHair = !*ctx.showHair;
        ImGui::SameLine(0.0f, 4.0f);
        if (ui20::iconButton(fbicon::kRefreshCw, "Update Hair", nullptr, "Regenerate the strands now")) { regen = true; anyCommit = true; }
        ImGui::SameLine(0.0f, 4.0f);
        if (ui20::iconButton(fbicon::kSave, "Save Hair Part", nullptr, "Save this custom hairstyle into Parts Library to drag onto any head") && gActiveUi) {
            gActiveUi->pendingSavePartKind = "hair";
            std::snprintf(gActiveUi->newPartName, sizeof(gActiveUi->newPartName), "%s", sp.name.empty() ? "Custom Hair" : sp.name.c_str());
            gActiveUi->showSavePartModal = true;
        }
        ImGui::SameLine(0.0f, 8.0f);
        if (ctx.studio->busy()) ImGui::TextColored(kColTextMuted, "Growing strands\xe2\x80\xa6");
        else ImGui::TextColored(kColTextDisabled, "%s", sp.name.c_str());
    }

    // ================= hair creator: modular parts, then shape sliders =================
    const float pb = std::min(46.0f, (avail - 24.0f) / 7.0f);
    auto apply = [&](hair20::PartFx fx) { fx(sp); named(); regen = true; anyCommit = true; };
    {
        int h = hair20::partGroup("BASE", hair20::kPartBase, sp, hair20::kBase, int(std::size(hair20::kBase)), hair20::sameBase, avail, ctx.fontBold);
        if (h >= 0) apply(hair20::kBase[h].fx);
        h = hair20::partGroup("BANGS", hair20::kPartBangs, sp, hair20::kBangs, int(std::size(hair20::kBangs)), hair20::sameBangs, avail, ctx.fontBold);
        if (h >= 0) apply(hair20::kBangs[h].fx);
        h = hair20::partGroup("REAR", hair20::kPartRear, sp, hair20::kRear, int(std::size(hair20::kRear)), hair20::sameRear, avail, ctx.fontBold);
        if (h >= 0) apply(hair20::kRear[h].fx);
        h = hair20::partGroup("TOP", hair20::kPartTop, sp, hair20::kTop, int(std::size(hair20::kTop)), hair20::sameTop, avail, ctx.fontBold);
        if (h >= 0) { hair20::gSelTie = 0; apply(hair20::kTop[h].fx); }
    }

    // ---- shape: morph-style sliders over the picked parts ----
    ui20::sectionTitle(fbicon::kSlidersHorizontal, "Shape", ctx.fontBold);
    {
        if (!sp.photoHair.empty()) {
            hair20::pSlider("hairline", "Match to photo", &sp.photoHairStrength, 0.0f, 1.0f, 1.0f, "%.2f", ctx.fontMono); commitIf(true);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Hairline, lengths, volume and combing direction measured on the photographs.\nThe other sliders change the hair from there; 0 shows the style alone.");
        }
        const float segW = std::floor((avail - 2.0f) / 4.0f);
        int part = sp.part == fbh::PartType::None ? 0 : (sp.part == fbh::PartType::Center ? 2 : (sp.partOffset > 0.0f ? 1 : 3));
        static const ui20::Seg ps[] = {{nullptr, "None", "No part", "No parting"}, {nullptr, "Left", "Part left", "Side part on the character's left"},
                                       {nullptr, "Centre", "Part centre", "Parted in the middle"}, {nullptr, "Right", "Part right", "Side part on the character's right"}};
        ImGui::TextColored(kColTextMuted, "Part");
        if (ui20::segmented("##part", &part, ps, 4, ui20::kTool, segW)) {
            if (part == 0) sp.part = fbh::PartType::None;
            if (part == 2) sp.part = fbh::PartType::Center;
            if (part == 1 || part == 3) { sp.part = fbh::PartType::Side; sp.partOffset = (part == 1 ? 1.0f : -1.0f) * std::max(0.3f, std::abs(sp.partOffset)); }
            named(); regen = true; anyCommit = true;
        }
        int flow = int(sp.flow);
        static const ui20::Seg fs[] = {{nullptr, "Down", "Falls down", "Hair falls naturally from the part"}, {nullptr, "Back", "Combed back", "Combed back from the hairline"},
                                       {nullptr, "Up", "Up and out", "Stands up and out from the crown"}};
        ImGui::TextColored(kColTextMuted, "Direction");
        if (ui20::segmented("##flow", &flow, fs, 3, ui20::kTool, std::floor((avail - 2.0f) / 3.0f))) {
            sp.flow = fbh::FlowMode(flow);
            if (sp.flow == fbh::FlowMode::Radial) sp.rootLift = std::max(sp.rootLift, 0.6f);
            named(); regen = true; anyCommit = true;
        }
        hair20::pSlider("top", "Top length", &sp.lengthTopCm, 0.5f, 65.0f, 30.0f, "%.1f cm", ctx.fontMono); commitIf(true);
        hair20::pSlider("side", "Sides length", &sp.lengthSideCm, 0.5f, 65.0f, 30.0f, "%.1f cm", ctx.fontMono); commitIf(true);
        hair20::pSlider("back", "Back length", &sp.lengthBackCm, 0.5f, 65.0f, 32.0f, "%.1f cm", ctx.fontMono); commitIf(true);
        if (sp.bangsLengthCm > 0.05f) {
            hair20::pSlider("fringe", "Bangs length", &sp.bangsLengthCm, 0.5f, 22.0f, 6.0f, "%.1f cm", ctx.fontMono); commitIf(true);
            hair20::pSlider("fringe", "Bangs sweep (R / L)", &sp.bangsSweep, -1.0f, 1.0f, 0.0f, "%.2f", ctx.fontMono); commitIf(true);
            hair20::pSlider("fringe", "Bangs width", &sp.bangsWidth, 0.2f, 1.0f, 0.6f, "%.2f", ctx.fontMono); commitIf(true);
        }
        hair20::pSlider("hairline", "Hairline height", &sp.hairlineOffsetMm, -6.0f, 14.0f, 0.0f, "%.1f mm", ctx.fontMono); commitIf(true);
        hair20::pSlider("nape", "Nape height", &sp.napeOffsetMm, -4.0f, 12.0f, 0.0f, "%.1f mm", ctx.fontMono); commitIf(true);
        hair20::pSlider("bulk", "Hair width", &sp.bulk, 0.0f, 1.0f, 0.35f, "%.2f", ctx.fontMono); commitIf(true);
        hair20::pSlider("lift", "Top volume", &sp.rootLift, 0.0f, 1.0f, 0.35f, "%.2f", ctx.fontMono); commitIf(true);
        hair20::pSlider("layer", "Layering", &sp.layering, 0.0f, 1.0f, 0.0f, "%.2f", ctx.fontMono); commitIf(true);
        bool tuck = sp.tuckBehindEars;
        if (ImGui::Checkbox("Tuck behind ears", &tuck)) { sp.tuckBehindEars = tuck; regen = true; anyCommit = true; }
    }

    // ---- texture ----
    ui20::sectionTitle(fbicon::kWaves, "Texture", ctx.fontBold);
    {
        struct CB { const char* n; hair20::DrawFn f; float v; } curls[] = {{"Straight (type 1)", hair20::gStraight, 1.0f}, {"Wavy (type 2)", hair20::gWavy, 2.0f},
                                                                          {"Curly (type 3)", hair20::gCurly, 3.0f}, {"Coily (type 4)", hair20::gCoily, 4.0f}};
        for (int i = 0; i < 4; ++i) {
            const bool on = std::abs(sp.curlPattern - curls[i].v) < 0.5f;
            if (hair20::picButton(curls[i].n, curls[i].f, on, pb)) { sp.curlPattern = curls[i].v; named(); regen = true; anyCommit = true; }
            if (i < 3) ImGui::SameLine(0.0f, 3.0f);
        }
        hair20::pSlider("curl", "Wave / Curl", &sp.curlPattern, 0.5f, 4.15f, 1.45f, "%.2f", ctx.fontMono); commitIf(true);
        hair20::pSlider("curl", "Curl size", &sp.curlRadiusScale, 0.4f, 2.0f, 1.0f, "%.2f", ctx.fontMono); commitIf(true);
        hair20::pSlider("clump", "Clumping", &sp.clumping, 0.0f, 1.0f, 0.55f, "%.2f", ctx.fontMono); commitIf(true);
        hair20::pSlider("frizz", "Frizz", &sp.frizz, 0.0f, 1.0f, 0.15f, "%.2f", ctx.fontMono); commitIf(true);
    }

    // ---- gathers: size and height of the picked top part ----
    if (!sp.ties.empty()) {
        ui20::sectionTitle(fbicon::kLayers, "Gathers", ctx.fontBold);
        auto& t0 = sp.ties[0];
        auto mirror = [&]() {
            for (size_t i = 1; i < sp.ties.size(); ++i) {
                auto& t = sp.ties[i];
                t.tailLengthCm = t0.tailLengthCm; t.braidWidthCm = t0.braidWidthCm; t.tailSpread = t0.tailSpread; t.bunRadiusCm = t0.bunRadiusCm;
                if (t.kind == t0.kind && t.region != t0.region) t.elevationDeg = t0.elevationDeg;
            }
        };
        if (t0.kind != fbh::TieKind::ScalpBraid) { hair20::pSlider("height", "Height", &t0.elevationDeg, -40.0f, 70.0f, 10.0f, "%.0f\xc2\xb0", ctx.fontMono); mirror(); commitIf(true); }
        if (t0.kind == fbh::TieKind::Bun) { hair20::pSlider("bulk", "Bun size", &t0.bunRadiusCm, 1.5f, 8.0f, 4.5f, "%.1f cm", ctx.fontMono); mirror(); commitIf(true); }
        else { hair20::pSlider("back", "Tail length", &t0.tailLengthCm, 6.0f, 60.0f, 28.0f, "%.1f cm", ctx.fontMono); mirror(); commitIf(true); }
        if (t0.kind == fbh::TieKind::Ponytail) { hair20::pSlider("bulk", "Tail fullness", &t0.tailSpread, 0.0f, 1.0f, 0.45f, "%.2f", ctx.fontMono); mirror(); commitIf(true); }
        if (t0.kind == fbh::TieKind::Braid || t0.kind == fbh::TieKind::ScalpBraid) { hair20::pSlider("clump", "Braid width", &t0.braidWidthCm, 1.0f, 7.0f, 3.0f, "%.1f cm", ctx.fontMono); mirror(); commitIf(true); }
    }

    // ---- colour ----
    ui20::sectionTitle(fbicon::kPalette, "Colour", ctx.fontBold);
    {
        // Pigment is baked per strand when the groom is generated (fbhair/Groom.hpp), so a committed colour edit regenerates
        // the groom like a shape edit; before, these only changed the spec and the rendered hair kept its old colour.
        if (ui20::melaninPicker("Hair colour", &sp.eumelanin, &sp.pheomelanin, 12.0f, 3.0f, &sp.gray)) colourEdit = true;
        studioSlider("Darkness (Eumelanin)", &sp.eumelanin, 0.2f, 12.0f, 8.0f, "%.2f", nullptr, ctx.fontMono); commitIf(true);
        studioSlider("Warmth (Pheomelanin)", &sp.pheomelanin, 0.0f, 3.0f, 0.30f, "%.2f", nullptr, ctx.fontMono); commitIf(true);
        hair20::pSlider("tips", "Lighter ends", &sp.tipLighten, 0.0f, 0.6f, 0.10f, "%.2f", ctx.fontMono); commitIf(true);
        hair20::pSlider("density", "Strand variation", &sp.pigmentVariation, 0.0f, 0.5f, 0.12f, "%.2f", ctx.fontMono); commitIf(true);
        hair20::pSlider("density", "Highlights", &sp.highlightFraction, 0.0f, 1.0f, 0.0f, "%.2f", ctx.fontMono);   // subject profiles reach 0.92 commitIf(true);
        if (sp.highlightFraction > 0.001f && ui20::melaninPicker("Highlight colour", &sp.highlightEumelanin, &sp.highlightPheomelanin, 12.0f, 6.0f))
            colourEdit = true;
        hair20::pSlider("density", "Grey", &sp.gray, 0.0f, 1.0f, 0.0f, "%.2f", ctx.fontMono); commitIf(true);
        studioSlider("Specular sheen", &hr.specularScale, 0.2f, 2.0f, 1.0f, "%.2f", nullptr, ctx.fontMono);
        studioSlider("Volume shadow", &hr.shadowStrength, 0.2f, 1.6f, 1.0f, "%.2f", nullptr, ctx.fontMono);
        // picker drags request a regeneration per change; requests made while one runs coalesce into one queued rebuild
        // (history is untouched here: the picker reports every drag step, and the studio history records committed edits)
        if (colourEdit) regen = true;
    }

    // ---- facial hair: strands rooted in the skin (FBBeardRenderer), styles weight the beard zones ----
    if (ctx.beard) {
        ui20::sectionTitle(fbicon::kScissors, "Facial hair", ctx.fontBold);
        auto& bd = *ctx.beard;
        ImGui::PushID("facialhair");
        {
            ImDrawList* d = ImGui::GetWindowDrawList();
            const float pad = 6.0f, gap = 4.0f;
            const int cols = avail > 330.0f ? 5 : 4;
            const float size = std::floor(std::min(76.0f, (avail - 2.0f * pad - gap * float(cols - 1)) / float(cols)));
            const ImVec2 b0 = ImGui::GetCursorScreenPos();
            ImGui::SetCursorScreenPos(ImVec2(b0.x + pad, b0.y + pad));
            for (int i = 0; i < fb::FBBeardRenderer::presetCount(); ++i) {
                if (i % cols) ImGui::SameLine(0.0f, gap);
                else if (i) ImGui::SetCursorScreenPos(ImVec2(b0.x + pad, ImGui::GetCursorScreenPos().y + gap - ImGui::GetStyle().ItemSpacing.y));
                fb::FBBeardParams look = bd;
                fb::FBBeardRenderer::applyPreset(i, look);
                const bool sel = bd.enabled ? (bd.preset == i && i > 0) : i == 0;
                if (hair20::beardTile(fb::FBBeardRenderer::presetName(i), fb::FBBeardRenderer::presetDesc(i), look, sel, size)) {
                    fb::FBBeardRenderer::applyPreset(i, bd);
                    anyCommit = true;
                }
            }
            const float yEnd = ImGui::GetItemRectMax().y + pad;
            d->AddRect(b0, ImVec2(b0.x + avail, yEnd), hair20::kBoxLine, 6.0f, 0, 1.0f);
            ImGui::SetCursorScreenPos(ImVec2(b0.x, yEnd + 6.0f));
            ImGui::Dummy(ImVec2(avail, 0.0f));
        }
        if (bd.enabled) {
            const fb::FBBeardParams def;
            for (const auto& f : fb::beardFields()) {
                if (f.ptr == &fb::FBBeardParams::eumelanin || f.ptr == &fb::FBBeardParams::pheomelanin || f.ptr == &fb::FBBeardParams::gray) continue;
                char fmt[24];
                std::snprintf(fmt, sizeof(fmt), "%%.%df%s%s", *f.unit ? 1 : 2, *f.unit ? " " : "", f.unit);
                hair20::pSlider(f.name, f.label, &(bd.*(f.ptr)), f.lo, f.hi, def.*(f.ptr), fmt, ctx.fontMono);
                if (ImGui::IsItemDeactivatedAfterEdit()) anyCommit = true;
            }
            ui20::melaninPicker("Beard colour", &bd.eumelanin, &bd.pheomelanin, 12.0f, 6.0f, &bd.gray);
            hair20::pSlider("gray", "Grey hairs", &bd.gray, 0.0f, 1.0f, 0.0f, "%.2f", ctx.fontMono);
            if (ImGui::IsItemDeactivatedAfterEdit()) anyCommit = true;
            if (ui20::iconLabelButton(fbicon::kPalette, "Match hair colour##beard", nullptr, "Use the head hair's pigment for the beard")) {
                bd.eumelanin = sp.eumelanin; bd.pheomelanin = sp.pheomelanin; bd.gray = std::max(bd.gray, sp.gray);
                anyCommit = true;
            }
        }
        ImGui::PopID();
    }

    // ---- advanced shaping: the original handle editor, every detail slider and free gathers ----
    if (ImGui::CollapsingHeader("Advanced shaping")) {
        ImGui::PushID("advanced");   // its controls repeat some of the creator's names
        ImGui::TextColored(kColTextDisabled, "Drag the handles on the profile and front drawings");
    if (hair20::silhouette(sp, avail)) { named(); regen = true; anyCommit = true; }

    {
        ImGui::TextColored(kColTextDisabled, "Part");
        ImGui::SameLine(avail * 0.5f);
        ImGui::TextColored(kColTextDisabled, "Flow");
        using fbh::PartType; using fbh::FlowMode;
        struct PB { const char* n; hair20::DrawFn f; PartType p; } parts[] = {{"No part", hair20::gPartNone, PartType::None},
            {"Centre part", hair20::gPartCenter, PartType::Center}, {"Side part", hair20::gPartSide, PartType::Side}};
        for (auto& x : parts) {
            if (hair20::picButton(x.n, x.f, sp.part == x.p, pb)) { sp.part = x.p; if (x.p == PartType::Side && std::abs(sp.partOffset) < 0.1f) sp.partOffset = 0.4f; named(); regen = true; anyCommit = true; }
            ImGui::SameLine(0.0f, 3.0f);
        }
        ImGui::SetCursorPosX(avail * 0.5f);
        struct FB { const char* n; hair20::DrawFn f; FlowMode m; const char* d; } flows[] = {
            {"Falls naturally", hair20::gFlowFall, FlowMode::Fall, "Hair falls from the part"},
            {"Swept back", hair20::gFlowBack, FlowMode::SweptBack, "Combed back from the hairline"},
            {"Radial from crown", hair20::gFlowRadial, FlowMode::Radial, "Grows outward from the crown whorl (short and curly styles)"}};
        for (int i = 0; i < 3; ++i) {
            if (hair20::picButton(flows[i].n, flows[i].f, sp.flow == flows[i].m, pb, flows[i].d)) { sp.flow = flows[i].m; named(); regen = true; anyCommit = true; }
            if (i < 2) ImGui::SameLine(0.0f, 3.0f);
        }
        if (sp.part == PartType::Side) {
            hair20::pSlider("side", "Part position", &sp.partOffset, -0.8f, 0.8f, 0.4f, "%.2f", ctx.fontMono);
            commitIf(true);
        }
        bool tuck = sp.tuckBehindEars;
        if (ImGui::Checkbox("Tuck behind ears", &tuck)) { sp.tuckBehindEars = tuck; regen = true; anyCommit = true; }
    }
        ImGui::TextColored(kColTextDisabled, "Detail");
        hair20::pSlider("curl", "Curl irregularity", &sp.curlIrregularity, 0.0f, 1.0f, 0.45f, "%.2f", ctx.fontMono); commitIf(true);
        hair20::pSlider("top", "Straight roots", &sp.curlOnset, 0.0f, 0.8f, 0.0f, "%.2f", ctx.fontMono); commitIf(true);
        hair20::pSlider("clump", "Clumping", &sp.clumping, 0.0f, 1.0f, 0.55f, "%.2f", ctx.fontMono); commitIf(true);
        hair20::pSlider("clump", "Clump size", &sp.clumpSizeMm, 3.0f, 25.0f, 9.0f, "%.1f mm", ctx.fontMono); commitIf(true);
        hair20::pSlider("frizz", "Frizz", &sp.frizz, 0.0f, 0.6f, 0.15f, "%.2f", ctx.fontMono); commitIf(true);
        hair20::pSlider("flyaway", "Flyaways", &sp.flyaways, 0.0f, 0.8f, 0.25f, "%.2f", ctx.fontMono); commitIf(true);
    {
        const ImGuiTreeNodeFlags fl = ImGuiTreeNodeFlags_SpanAvailWidth;
        hair20::pSlider("top", "Top length", &sp.lengthTopCm, 0.5f, 65.0f, 30.0f, "%.1f cm", ctx.fontMono); commitIf(true);
        hair20::pSlider("side", "Side length", &sp.lengthSideCm, 0.5f, 65.0f, 30.0f, "%.1f cm", ctx.fontMono); commitIf(true);
        hair20::pSlider("back", "Back length", &sp.lengthBackCm, 0.5f, 65.0f, 32.0f, "%.1f cm", ctx.fontMono); commitIf(true);
        hair20::pSlider("layer", "Layering", &sp.layering, 0.0f, 1.0f, 0.0f, "%.2f", ctx.fontMono); commitIf(true);
        hair20::pSlider("tips", "Soft ends", &sp.lengthJitter, 0.0f, 0.4f, 0.10f, "%.2f", ctx.fontMono); commitIf(true);
        hair20::pSlider("lift", "Root volume", &sp.rootLift, 0.0f, 1.0f, 0.35f, "%.2f", ctx.fontMono); commitIf(true);
        hair20::pSlider("bulk", "Bulk", &sp.bulk, 0.0f, 1.0f, 0.35f, "%.2f", ctx.fontMono); commitIf(true);
        hair20::pSlider("stiff", "Stiffness", &sp.stiffnessCm, 1.0f, 15.0f, 5.0f, "%.1f cm", ctx.fontMono); commitIf(true);
        hair20::pSlider("density", "Density", &sp.density, 0.3f, 1.6f, 1.0f, "%.2f", ctx.fontMono); commitIf(true);
        if (ImGui::TreeNodeEx("Hairline, fringe & cut", fl)) {
            hair20::pSlider("hairline", "Hairline height", &sp.hairlineOffsetMm, -12.0f, 12.0f, 0.0f, "%.1f mm", ctx.fontMono); commitIf(true);
            hair20::pSlider("nape", "Nape line height", &sp.napeOffsetMm, -20.0f, 30.0f, 0.0f, "%.1f mm", ctx.fontMono); commitIf(true);
            hair20::pSlider("fringe", "Fringe length", &sp.bangsLengthCm, 0.0f, 22.0f, 0.0f, "%.1f cm", ctx.fontMono); commitIf(true);
            hair20::pSlider("fringe", "Fringe width", &sp.bangsWidth, 0.2f, 1.0f, 0.6f, "%.2f", ctx.fontMono); commitIf(true);
            hair20::pSlider("fringe", "Fringe see-through", &sp.bangsWispy, 0.0f, 1.0f, 0.4f, "%.2f", ctx.fontMono); commitIf(true);
            bool cut = sp.cutEnabled;
            if (ImGui::Checkbox("Blunt cut line", &cut)) { sp.cutEnabled = cut; regen = true; anyCommit = true; }
            if (sp.cutEnabled) {
                hair20::pSlider("cut", "Cut above chin", &sp.cutHeightCm, -6.0f, 40.0f, 0.0f, "%.1f cm", ctx.fontMono); commitIf(true);
                hair20::pSlider("cut", "Front drop (A-line)", &sp.cutFrontDropCm, -10.0f, 10.0f, 0.0f, "%.1f cm", ctx.fontMono); commitIf(true);
            }
            ImGui::TreePop();
        }
    }

        ImGui::TextColored(kColTextDisabled, "Gathers (any region and kind)");
    {
        struct KB { const char* n; hair20::DrawFn f; fbh::TieKind k; } kinds[] = {
            {"Add ponytail", hair20::gPonytail, fbh::TieKind::Ponytail}, {"Add bun", hair20::gBun, fbh::TieKind::Bun},
            {"Add braid", hair20::gBraid, fbh::TieKind::Braid}, {"Add scalp braid", hair20::gScalpBraid, fbh::TieKind::ScalpBraid}};
        for (int i = 0; i < 4; ++i) {
            if (hair20::picButton(kinds[i].n, kinds[i].f, false, pb, "Adds a gather in the next free region (whole head, then left / right)") && sp.ties.size() < 3) {
                sp.ties.push_back(hair20::newTie(kinds[i].k, sp));
                if (sp.ties.size() == 2 && sp.ties[0].region == fbh::TieRegion::All) {   // two gathers: split into left / right
                    sp.ties[0].region = fbh::TieRegion::Left;
                    sp.ties[0].azimuthDeg = sp.ties[0].kind == fbh::TieKind::ScalpBraid ? 150.0f : 118.0f;
                    sp.ties[1].region = fbh::TieRegion::Right;
                    sp.ties[1].azimuthDeg = -sp.ties[0].azimuthDeg;
                    if (sp.ties[1].kind == fbh::TieKind::ScalpBraid) sp.ties[1].startAzimuthDeg = -20.0f;
                    if (sp.part == fbh::PartType::None) sp.part = fbh::PartType::Center;
                }
                if (sp.flow == fbh::FlowMode::Fall && sp.ties.size() == 1 && sp.ties[0].region == fbh::TieRegion::All) sp.flow = fbh::FlowMode::SweptBack;
                hair20::gSelTie = int(sp.ties.size()) - 1;
                named(); regen = true; anyCommit = true;
            }
            ImGui::SameLine(0.0f, 3.0f);
        }
        ImGui::NewLine();
        const float mapSz = std::min(avail * 0.48f, 170.0f);
        if (hair20::headMap(sp, mapSz)) { named(); regen = true; anyCommit = true; }
        ImGui::SameLine(0.0f, 8.0f);
        ImGui::BeginGroup();
        int removeAt = -1;
        static const char* kindName[] = {"Ponytail", "Bun", "Braid", "Scalp braid"};
        static const char* regName[] = {"Whole head", "Top half", "Left side", "Right side"};
        for (int i = 0; i < int(sp.ties.size()); ++i) {
            char lbl[64];
            std::snprintf(lbl, sizeof(lbl), "%d  %s \xc2\xb7 %s##tie%d", i + 1, kindName[int(sp.ties[i].kind)], regName[int(sp.ties[i].region)], i);
            if (ui20::listRow(sp.ties[i].kind == fbh::TieKind::Bun ? fbicon::kCircle : fbicon::kWind, lbl, i == hair20::gSelTie)) hair20::gSelTie = i;
        }
        if (sp.ties.empty()) ImGui::TextColored(kColTextDisabled, "Loose hair.\nAdd a gather above,\nthen drag it on the map.");
        else if (ui20::iconButton(fbicon::kTrash2, "Remove gather", "Del", "Remove the selected gather")) removeAt = hair20::gSelTie;
        ImGui::EndGroup();
        if (removeAt >= 0 && removeAt < int(sp.ties.size())) {
            sp.ties.erase(sp.ties.begin() + removeAt);
            if (sp.ties.size() == 1 && sp.ties[0].region != fbh::TieRegion::Top) sp.ties[0].region = fbh::TieRegion::All;
            hair20::gSelTie = std::max(0, std::min(hair20::gSelTie, int(sp.ties.size()) - 1));
            regen = true; anyCommit = true;
        }
        if (hair20::gSelTie < int(sp.ties.size())) {
            auto& t = sp.ties[hair20::gSelTie];
            int k = int(t.kind);
            static const ui20::Seg ks[] = {{nullptr, "Tail", "Ponytail", nullptr}, {nullptr, "Bun", "Bun", nullptr},
                                           {nullptr, "Braid", "Braid", nullptr}, {nullptr, "Scalp", "Scalp braid", nullptr}};
            if (ui20::segmented("##tiekind", &k, ks, 4, ui20::kTool, std::floor((avail - 3.0f) / 4.0f))) { t.kind = fbh::TieKind(k); regen = true; anyCommit = true; }
            int rg = int(t.region);
            static const ui20::Seg rs[] = {{nullptr, "All", "Gathers the whole head", nullptr}, {nullptr, "Top", "Gathers the top half (half-up)", nullptr},
                                           {nullptr, "Left", "Gathers the left side", nullptr}, {nullptr, "Right", "Gathers the right side", nullptr}};
            if (ui20::segmented("##tieregion", &rg, rs, 4, ui20::kTool, std::floor((avail - 3.0f) / 4.0f))) { t.region = fbh::TieRegion(rg); regen = true; anyCommit = true; }
            if (t.kind == fbh::TieKind::ScalpBraid) {
                bool dutch = t.raised;
                if (ImGui::Checkbox("Raised (Dutch) braid", &dutch)) { t.raised = dutch; regen = true; anyCommit = true; }
            }
            hair20::pSlider("back", "Anchor height", &t.elevationDeg, -45.0f, 80.0f, 20.0f, "%.0f\xc2\xb0", ctx.fontMono); commitIf(true);
            hair20::pSlider("side", "Anchor around head", &t.azimuthDeg, -180.0f, 180.0f, 180.0f, "%.0f\xc2\xb0", ctx.fontMono); commitIf(true);
            hair20::pSlider("lift", "Lift off scalp", &t.liftMm, 0.0f, 30.0f, 6.0f, "%.1f mm", ctx.fontMono); commitIf(true);
            if (t.kind == fbh::TieKind::Bun) {
                hair20::pSlider("bulk", "Bun radius", &t.bunRadiusCm, 1.5f, 8.0f, 3.2f, "%.1f cm", ctx.fontMono); commitIf(true);
            } else {
                hair20::pSlider("back", "Tail length", &t.tailLengthCm, 6.0f, 60.0f, 28.0f, "%.1f cm", ctx.fontMono); commitIf(true);
                if (t.kind == fbh::TieKind::Ponytail) { hair20::pSlider("bulk", "Tail spread", &t.tailSpread, 0.0f, 1.0f, 0.35f, "%.2f", ctx.fontMono); commitIf(true); }
            }
            if (t.kind == fbh::TieKind::Braid || t.kind == fbh::TieKind::ScalpBraid) {
                hair20::pSlider("clump", "Braid width", &t.braidWidthCm, 1.0f, 7.0f, 2.6f, "%.1f cm", ctx.fontMono); commitIf(true);
                hair20::pSlider("curl", "Braid weave length", &t.braidPeriodCm, 1.5f, 10.0f, 3.0f, "%.1f cm", ctx.fontMono); commitIf(true);
            }
            hair20::pSlider("density", "Elastic radius", &t.tieRadiusMm, 3.0f, 15.0f, 7.0f, "%.1f mm", ctx.fontMono); commitIf(true);
        }
    }

        ImGui::PopID();
    }

    // ---- dynamics ----
    ui20::sectionTitle(fbicon::kWind, "Wind", ctx.fontBold);
    ImGui::Checkbox("Enable Live Wind", &ctx.studio->physicsOn);
    studioSlider("Wind Strength (m/s)", &ctx.studio->simParams.windSpeed, 0.0f, 8.0f, 0.0f, "%.2f", nullptr, ctx.fontMono);
    studioSlider("Strand Stiffness", &ctx.studio->simParams.stiffnessScale, 0.2f, 2.5f, 1.0f, "%.2f", nullptr, ctx.fontMono);

    // ---- validation ----
    const auto issues = fbh::validate(sp);
    bool fatal = false;
    for (const auto& is : issues) {
        fatal |= is.fatal;
        ImGui::TextColored(is.fatal ? ImVec4(0.95f, 0.45f, 0.40f, 1.0f) : ImVec4(0.95f, 0.75f, 0.35f, 1.0f), "%s %s", is.fatal ? fbicon::kTriangleAlert : fbicon::kInfo, is.message.c_str());
    }
    if (regen && !fatal) ctx.studio->requestRegenerate();
}
