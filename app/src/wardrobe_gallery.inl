// Wardrobe gallery: ready-to-wear outfits and single garments as picture cards, the way character creators present
// clothing (Character Creator's content gallery, Daz Studio's wardrobe, VRoid's clothing presets): category tabs,
// a drawn picture of each garment in its colour, a "Wearing" mark, click to wear, or drag a card onto the character
// in the 3D viewport. Every card runs garment engine commands (the same ones the bridge and the agent use).
// Included by CharacterCreatorUI.cpp after pattern_ui.inl.

namespace wardrobe {

using garment19::st;

enum Cat { All, Outfits, Tops, Bottoms, Dresses, Traditional, Underwear, CatCount };
static const char* kCatNames[CatCount] = {"All", "Outfits", "Tops", "Bottoms", "Dresses", "Traditional", "Underwear"};

struct Card {
    const char* name;
    const char* note;                 // second line
    Cat cat;
    std::vector<std::string> styles;  // outfit: every style replaces the outfit; garment: one style, replaces its slot
    nlohmann::json design;            // composer design (style "pattern") instead of styles
    const char* icon;                 // pictogram: tee, blouse, jeans, shorts, skirt, aline, dress, uniform, saree, briefs, trousers
    const char* icon2;                // second pictogram (outfits: the bottom)
    ImU32 col, col2;
    bool outfit;
};

static const std::vector<Card>& cards() {
    static const std::vector<Card> k = {
        {"Tee + Jeans", "casual, 2 pieces", Outfits, {"jeans", "fitted_tee"}, nullptr, "tee", "jeans", IM_COL32(70, 120, 210, 255), IM_COL32(48, 66, 110, 255), true},
        {"Blouse + Skirt", "office, 2 pieces", Outfits, {"revised_skirt", "blouse"}, nullptr, "blouse", "skirt", IM_COL32(236, 236, 240, 255), IM_COL32(60, 64, 78, 255), true},
        {"Tee + Shorts", "summer, 2 pieces", Outfits, {"shorts", "fitted_tee"}, nullptr, "tee", "shorts", IM_COL32(220, 120, 70, 255), IM_COL32(170, 150, 110, 255), true},
        {"School Uniform", "shirt, skirt, tie", Outfits, {"school_uniform"}, nullptr, "uniform", nullptr, IM_COL32(240, 242, 246, 255), IM_COL32(40, 60, 110, 255), true},
        {"Saree (Nivi)", "draped, with blouse", Traditional, {"saree_nivi"}, nullptr, "saree", nullptr, IM_COL32(190, 40, 70, 255), IM_COL32(230, 180, 60, 255), true},
        {"Saree (Kandyan)", "Kandyan drape", Traditional, {"saree_kandyan"}, nullptr, "saree", nullptr, IM_COL32(240, 236, 226, 255), IM_COL32(200, 160, 60, 255), true},
        {"Tee", "grown-on sleeves", Tops, {"fitted_tee"}, nullptr, "tee", nullptr, IM_COL32(70, 120, 210, 255), 0, false},
        {"Set-in Tee", "set-in sleeves", Tops, {"setin_tee"}, nullptr, "tee", nullptr, IM_COL32(90, 160, 120, 255), 0, false},
        {"Blouse", "collar, buttons", Tops, {"blouse"}, nullptr, "blouse", nullptr, IM_COL32(236, 236, 240, 255), 0, false},
        {"Jeans", "denim, full length", Bottoms, {"jeans"}, nullptr, "jeans", nullptr, IM_COL32(48, 66, 110, 255), 0, false},
        {"Shorts", "above the knee", Bottoms, {"shorts"}, nullptr, "shorts", nullptr, IM_COL32(170, 150, 110, 255), 0, false},
        {"Flared Skirt", "circle-cut flare", Bottoms, {"revised_skirt"}, nullptr, "skirt", nullptr, IM_COL32(60, 64, 78, 255), 0, false},
        {"A-line Skirt", "A-line", Bottoms, {"aline_skirt"}, nullptr, "aline", nullptr, IM_COL32(150, 70, 90, 255), 0, false},
        {"Slim Trousers", "designed, slim leg", Bottoms, {}, {{"type", "trousers"}, {"leg_shape", "slim"}}, "trousers", nullptr, IM_COL32(70, 70, 76, 255), 0, false},
        {"Gathered Skirt", "designed, on a band", Bottoms, {}, {{"type", "skirt"}, {"gather", 1.3}, {"waist_finish", "band"}}, "skirt", nullptr, IM_COL32(120, 150, 200, 255), 0, false},
        {"Day Dress", "designed, short sleeves", Dresses, {}, {{"type", "dress"}, {"neckline", "scoop"}, {"sleeve_left", "short"}, {"sleeve_right", "short"}},
         "dress", nullptr, IM_COL32(40, 130, 120, 255), 0, false},
        {"V-neck Dress", "designed, elbow sleeves, zip", Dresses, {}, {{"type", "dress"}, {"neckline", "v"}, {"sleeve_left", "elbow"}, {"sleeve_right", "elbow"},
         {"closure", "zip_back"}}, "dress", nullptr, IM_COL32(150, 50, 70, 255), 0, false},
        {"Briefs", "underwear", Underwear, {"briefs"}, nullptr, "briefs", nullptr, IM_COL32(220, 220, 228, 255), 0, false},
        {"Boxer Briefs", "underwear", Underwear, {"boxer_briefs"}, nullptr, "briefs", nullptr, IM_COL32(60, 60, 70, 255), 0, false},
    };
    return k;
}

// slot of a garment kind: a single garment replaces what is worn in its slot (a dress replaces top and bottom)
static int slotOf(const std::string& kind) {
    if (kind == "fitted_tee" || kind == "setin_tee" || kind == "blouse" || kind == "saree_blouse") return 1;
    if (kind == "jeans" || kind == "shorts" || kind == "revised_skirt" || kind == "aline_skirt") return 2;
    if (kind == "briefs" || kind == "boxer_briefs" || kind == "boxer_shorts") return 0;
    if (kind == "school_uniform" || kind == "saree_nivi" || kind == "saree_kandyan") return 3;
    return -1;
}
static int cardSlot(const Card& c) {
    if (!c.design.is_null()) {
        const std::string t = c.design.value("type", std::string());
        return t == "dress" || t == "jumpsuit" ? 3 : t == "top" ? 1 : 2;
    }
    return slotOf(c.styles.empty() ? std::string() : c.styles[0]);
}

// ---- pictograms (unit box, y down) ----
static void poly(ImDrawList* dl, ImVec2 o, ImVec2 sz, std::initializer_list<ImVec2> pts, ImU32 fill) {
    std::vector<ImVec2> p;
    for (const ImVec2& q : pts) p.push_back(ImVec2(o.x + q.x * sz.x, o.y + q.y * sz.y));
    dl->AddConcavePolyFilled(p.data(), int(p.size()), fill);
    dl->AddPolyline(p.data(), int(p.size()), IM_COL32(0, 0, 0, 90), ImDrawFlags_Closed, 1.2f);
}
static ImU32 shade(ImU32 c, float f) {
    const int r = int(((c >> IM_COL32_R_SHIFT) & 0xFF) * f), g = int(((c >> IM_COL32_G_SHIFT) & 0xFF) * f), b = int(((c >> IM_COL32_B_SHIFT) & 0xFF) * f);
    return IM_COL32(std::min(r, 255), std::min(g, 255), std::min(b, 255), 255);
}
static void drawIcon(ImDrawList* dl, ImVec2 o, ImVec2 sz, const std::string& k, ImU32 c, ImU32 c2) {
    auto P = [&](float x, float y) { return ImVec2(o.x + x * sz.x, o.y + y * sz.y); };
    const ImU32 line = shade(c, 0.62f);
    if (k == "tee" || k == "blouse") {
        poly(dl, o, sz, {{0.33f, 0.10f}, {0.42f, 0.10f}, {0.50f, 0.17f}, {0.58f, 0.10f}, {0.67f, 0.10f}, {0.93f, 0.30f}, {0.83f, 0.43f}, {0.72f, 0.36f},
                         {0.72f, 0.90f}, {0.28f, 0.90f}, {0.28f, 0.36f}, {0.17f, 0.43f}, {0.07f, 0.30f}}, c);
        if (k == "blouse") {
            poly(dl, o, sz, {{0.42f, 0.10f}, {0.50f, 0.24f}, {0.58f, 0.10f}, {0.53f, 0.08f}, {0.50f, 0.14f}, {0.47f, 0.08f}}, shade(c, 0.85f));
            for (float y : {0.34f, 0.48f, 0.62f, 0.76f}) dl->AddCircleFilled(P(0.5f, y), std::max(1.5f, sz.x * 0.018f), line);
            dl->AddLine(P(0.5f, 0.24f), P(0.5f, 0.90f), line, 1.0f);
        } else dl->AddBezierQuadratic(P(0.42f, 0.10f), P(0.50f, 0.22f), P(0.58f, 0.10f), line, 1.4f);
    } else if (k == "jeans" || k == "trousers") {
        poly(dl, o, sz, {{0.30f, 0.08f}, {0.70f, 0.08f}, {0.75f, 0.92f}, {0.55f, 0.92f}, {0.50f, 0.36f}, {0.45f, 0.92f}, {0.25f, 0.92f}}, c);
        dl->AddLine(P(0.30f, 0.15f), P(0.70f, 0.15f), line, 1.4f);
        if (k == "jeans") { dl->AddLine(P(0.50f, 0.15f), P(0.50f, 0.34f), line, 1.0f); dl->AddBezierQuadratic(P(0.34f, 0.18f), P(0.38f, 0.26f), P(0.44f, 0.18f), line, 1.0f); }
    } else if (k == "shorts") {
        poly(dl, o, sz, {{0.28f, 0.20f}, {0.72f, 0.20f}, {0.79f, 0.66f}, {0.55f, 0.66f}, {0.50f, 0.44f}, {0.45f, 0.66f}, {0.21f, 0.66f}}, c);
        dl->AddLine(P(0.28f, 0.27f), P(0.72f, 0.27f), line, 1.4f);
    } else if (k == "skirt" || k == "aline") {
        const float w = k == "skirt" ? 0.36f : 0.26f;
        poly(dl, o, sz, {{0.36f, 0.14f}, {0.64f, 0.14f}, {0.50f + w, 0.86f}, {0.50f - w, 0.86f}}, c);
        dl->AddLine(P(0.36f, 0.21f), P(0.64f, 0.21f), line, 1.4f);
        if (k == "skirt") for (float x : {0.40f, 0.50f, 0.60f}) dl->AddLine(P(x, 0.24f), P(0.50f + (x - 0.50f) * 2.6f, 0.84f), line, 1.0f);
    } else if (k == "dress") {
        poly(dl, o, sz, {{0.38f, 0.06f}, {0.45f, 0.06f}, {0.50f, 0.14f}, {0.55f, 0.06f}, {0.62f, 0.06f}, {0.74f, 0.16f}, {0.68f, 0.26f}, {0.63f, 0.22f},
                         {0.62f, 0.42f}, {0.84f, 0.94f}, {0.16f, 0.94f}, {0.38f, 0.42f}, {0.37f, 0.22f}, {0.32f, 0.26f}, {0.26f, 0.16f}}, c);
        dl->AddLine(P(0.38f, 0.42f), P(0.62f, 0.42f), line, 1.4f);
        for (float x : {0.44f, 0.56f}) dl->AddLine(P(x, 0.45f), P(0.50f + (x - 0.50f) * 3.0f, 0.92f), line, 1.0f);
    } else if (k == "uniform") {
        drawIcon(dl, ImVec2(o.x, o.y), ImVec2(sz.x, sz.y * 0.58f), "blouse", c, 0);
        drawIcon(dl, ImVec2(o.x, o.y + sz.y * 0.42f), ImVec2(sz.x, sz.y * 0.58f), "skirt", c2, 0);
        poly(dl, o, sz, {{0.47f, 0.12f}, {0.53f, 0.12f}, {0.55f, 0.36f}, {0.50f, 0.42f}, {0.45f, 0.36f}}, IM_COL32(180, 40, 50, 255));
    } else if (k == "saree") {
        poly(dl, o, sz, {{0.38f, 0.10f}, {0.62f, 0.10f}, {0.68f, 0.94f}, {0.32f, 0.94f}}, c);
        poly(dl, o, sz, {{0.32f, 0.86f}, {0.68f, 0.86f}, {0.68f, 0.94f}, {0.32f, 0.94f}}, c2);   // border
        poly(dl, o, sz, {{0.36f, 0.08f}, {0.46f, 0.06f}, {0.86f, 0.52f}, {0.80f, 0.60f}}, shade(c, 0.85f));   // pallu over the shoulder
        dl->AddLine(P(0.46f, 0.06f), P(0.86f, 0.52f), c2, std::max(2.0f, sz.x * 0.03f));
    } else if (k == "briefs") {
        poly(dl, o, sz, {{0.22f, 0.34f}, {0.78f, 0.34f}, {0.74f, 0.50f}, {0.56f, 0.70f}, {0.44f, 0.70f}, {0.26f, 0.50f}}, c);
        dl->AddLine(P(0.22f, 0.40f), P(0.78f, 0.40f), line, 1.4f);
    }
}
static void drawCardPicture(ImDrawList* dl, ImVec2 o, ImVec2 sz, const Card& c) {
    if (c.icon2) {   // outfit of two: top above, bottom below, slightly overlapping like a flat lay
        drawIcon(dl, ImVec2(o.x + sz.x * 0.04f, o.y + sz.y * 0.36f), ImVec2(sz.x * 0.92f, sz.y * 0.64f), c.icon2, c.col2, 0);
        drawIcon(dl, ImVec2(o.x + sz.x * 0.06f, o.y), ImVec2(sz.x * 0.88f, sz.y * 0.58f), c.icon, c.col, 0);
    } else drawIcon(dl, o, sz, c.icon, c.col, c.col2);
}

// ---- wearing ----
static bool isWorn(const Card& c) {
    const nlohmann::json& o = st().outfit;
    if (!o.is_object() || !o.contains("garments")) return false;
    if (!c.design.is_null()) {
        for (const auto& g : o["garments"]) if (g.value("visible", true) && g.value("name", std::string()) == c.name) return true;
        return false;
    }
    for (const std::string& k : c.styles) {
        bool found = false;
        for (const auto& g : o["garments"]) if (g.value("visible", true) && g.value("garmentKind", std::string()) == k) found = true;
        if (!found) return false;
    }
    return true;
}

static void wear(CharacterCreatorContext& ctx, const Card& c) {
    GarmentEngine& e = *ctx.garments;
    garment19::StudioState& s = st();
    if (c.outfit) { garment19::swapOutfit(e, ctx.body, c.styles); s.msg = std::string("Wearing ") + c.name + ": fitting"; return; }
    // a single garment replaces what is worn in its slot; a dress replaces the top and the bottom
    const int slot = cardSlot(c);
    nlohmann::json batch = nlohmann::json::array();
    if (s.outfit.is_object() && s.outfit.contains("garments"))
        for (const auto& g : s.outfit["garments"]) {
            int gs = slotOf(g.value("garmentKind", std::string()));
            for (const Card& other : cards())   // a designed garment worn from this gallery has the card's name
                if (gs < 0 && !other.design.is_null() && g.value("name", std::string()) == other.name) gs = cardSlot(other);
            if (gs == slot || (slot == 3 && (gs == 1 || gs == 2)) || ((slot == 1 || slot == 2) && gs == 3))
                batch.push_back({{"op", "remove_garment"}, {"instance", g.value("instanceId", std::string())}});
        }
    nlohmann::json add = {{"op", "add_garment"}};
    if (!c.design.is_null()) { add["style"] = "pattern"; add["design"] = c.design; add["name"] = c.name; }
    else add["style"] = c.styles[0];
    batch.push_back(add);
    const nlohmann::json r = e.commands(batch);
    s.msgErr = !r.value("ok", false);
    s.msg = s.msgErr ? r.value("error", std::string()) : std::string("Wearing ") + c.name + ": fitting";
    if (s.msgErr) return;
    if (ctx.body) { ctx.body->enabled = true; ctx.body->look.apparel = 2; ctx.body->markGarmentsDirty(); }
    s.sel.clear();
    s.viewFor.clear();
    garment19::refresh(e);
    pattern20NotifyGarmentChanged();
}

static int gCat = Outfits;   // a short first row: the ready-to-wear outfits
static int gDragCard = -1;

static void drawGallery(CharacterCreatorContext& ctx, bool& anyCommit) {
    if (!ctx.garments) return;
    garment19::refresh(*ctx.garments);
    // category chips
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(4.0f, 4.0f));
    float lineW = 0.0f;
    const float avail = ImGui::GetContentRegionAvail().x;
    for (int i = 0; i < CatCount; ++i) {
        const float w = ImGui::CalcTextSize(kCatNames[i]).x + 18.0f;
        if (i > 0 && lineW + w < avail) ImGui::SameLine();
        else if (i > 0) lineW = 0.0f;
        lineW += w + 4.0f;
        if (studioTabBtn((std::string(kCatNames[i]) + "##wcat").c_str(), gCat == i, ImVec2(w, 22.0f))) gCat = i;
    }
    ImGui::PopStyleVar();
    // cards
    const auto& all = cards();
    const float W = ImGui::GetContentRegionAvail().x;
    const int cols = W > 420.0f ? 4 : W > 240.0f ? 3 : 2;
    const float gap = 6.0f, cw = std::floor((W - gap * (cols - 1)) / cols), pic = cw * 0.86f, ch = pic + 32.0f;
    const std::string fitState = ctx.garments->status().value("state", std::string());
    int col = 0;
    for (size_t i = 0; i < all.size(); ++i) {
        const Card& c = all[i];
        if (gCat != All && c.cat != gCat) continue;
        if (col > 0) ImGui::SameLine(0.0f, gap);
        ImGui::PushID(int(i));
        const ImVec2 o = ImGui::GetCursorScreenPos();
        const bool pressed = ImGui::InvisibleButton(c.name, ImVec2(cw, ch));
        uiProbeNote(std::string("Wear ") + c.name);
        const bool hov = ImGui::IsItemHovered(), worn = isWorn(c);
        if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID)) {
            const int idx = int(i);
            ImGui::SetDragDropPayload("CC_WEAR", &idx, sizeof idx);
            gDragCard = idx;
            ImGui::Text("Wear %s", c.name);
            ImGui::TextColored(kColTextMuted, "drop onto the character");
            ImGui::EndDragDropSource();
        }
        if (pressed) { wear(ctx, c); anyCommit = true; }
        if (hov) ImGui::SetTooltip("%s\n%s\nClick to wear, or drag onto the character.", c.name, c.note);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->AddRectFilled(o, ImVec2(o.x + cw, o.y + ch), hov ? IM_COL32(44, 50, 62, 255) : IM_COL32(32, 36, 45, 255), 8.0f);
        dl->AddRectFilledMultiColor(ImVec2(o.x + 1, o.y + 1), ImVec2(o.x + cw - 1, o.y + pic), IM_COL32(58, 64, 78, 255), IM_COL32(58, 64, 78, 255),
                                    IM_COL32(36, 40, 50, 255), IM_COL32(36, 40, 50, 255));
        dl->AddRect(o, ImVec2(o.x + cw, o.y + ch), worn ? IM_COL32(74, 150, 240, 255) : (hov ? IM_COL32(90, 100, 120, 255) : IM_COL32(52, 58, 70, 255)), 8.0f, 0,
                    worn ? 2.0f : 1.0f);
        const float pad = cw * 0.12f;
        drawCardPicture(dl, ImVec2(o.x + pad, o.y + pad * 0.7f), ImVec2(cw - 2 * pad, pic - pad * 1.2f), c);
        dl->PushClipRect(ImVec2(o.x + 2, o.y), ImVec2(o.x + cw - 2, o.y + ch), true);
        const ImVec2 ns = ImGui::CalcTextSize(c.name);
        dl->AddText(ImVec2(o.x + std::max(4.0f, (cw - ns.x) * 0.5f), o.y + pic + 2.0f), kU32TextPrimary, c.name);
        const ImVec2 ts = ImGui::CalcTextSize(c.note);
        dl->AddText(ImVec2(o.x + std::max(4.0f, (cw - ts.x) * 0.5f), o.y + pic + 16.0f), IM_COL32(140, 150, 168, 255), c.note);
        dl->PopClipRect();
        if (worn) {
            const char* wl = fitState == "fitting" ? "Fitting" : "Wearing";
            const ImVec2 ws = ImGui::CalcTextSize(wl);
            dl->AddRectFilled(ImVec2(o.x + 5, o.y + 5), ImVec2(o.x + 13 + ws.x, o.y + 9 + ws.y), IM_COL32(74, 150, 240, 235), 9.0f);
            dl->AddText(ImVec2(o.x + 9, o.y + 7), IM_COL32(255, 255, 255, 255), wl);
        }
        ImGui::PopID();
        col = (col + 1) % cols;
    }
    if (col != 0) ImGui::NewLine();
    if (!ImGui::GetDragDropPayload()) gDragCard = -1;
}

// While a card is dragged: the 3D viewport becomes a drop zone ("Drop to wear").
static void drawDropTarget(CharacterCreatorContext& ctx, const ViewportMetrics& vm) {
    const ImGuiPayload* pl = ImGui::GetDragDropPayload();
    if (!ctx.garments || !pl || !pl->IsDataType("CC_WEAR")) return;
    const ImVec2 p0(float(vm.vx), vm.topH), sz(float(vm.vw), float(vm.vh));
    ImGui::SetNextWindowPos(p0);
    ImGui::SetNextWindowSize(sz);
    ImGui::SetNextWindowBgAlpha(0.0f);
    ImGui::Begin("##wardrobe_drop", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                                                 ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoNav);
    ImGui::SetCursorPos(ImVec2(0, 0));
    ImGui::InvisibleButton("##drop", sz);
    const bool over = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(ImVec2(p0.x + 12, p0.y + 12), ImVec2(p0.x + sz.x - 12, p0.y + sz.y - 12), over ? IM_COL32(74, 150, 240, 40) : IM_COL32(74, 150, 240, 18), 14.0f);
    dl->AddRect(ImVec2(p0.x + 12, p0.y + 12), ImVec2(p0.x + sz.x - 12, p0.y + sz.y - 12), IM_COL32(74, 150, 240, over ? 230 : 120), 14.0f, 0, over ? 3.0f : 2.0f);
    const int idx = *static_cast<const int*>(pl->Data);
    const auto& all = cards();
    const std::string msg = (idx >= 0 && idx < int(all.size())) ? std::string("Drop to wear ") + all[size_t(idx)].name : std::string("Drop to wear");
    const ImVec2 ms = ImGui::CalcTextSize(msg.c_str());
    const ImVec2 mc(p0.x + sz.x * 0.5f, p0.y + 44.0f);
    dl->AddRectFilled(ImVec2(mc.x - ms.x * 0.5f - 14, mc.y - 14), ImVec2(mc.x + ms.x * 0.5f + 14, mc.y + 14), IM_COL32(20, 24, 32, 235), 14.0f);
    dl->AddText(ImVec2(mc.x - ms.x * 0.5f, mc.y - ms.y * 0.5f), IM_COL32(230, 238, 250, 255), msg.c_str());
    if (ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* d = ImGui::AcceptDragDropPayload("CC_WEAR")) {
            const int i = *static_cast<const int*>(d->Data);
            if (i >= 0 && i < int(all.size())) wear(ctx, all[size_t(i)]);
        }
        ImGui::EndDragDropTarget();
    }
    ImGui::End();
}

}  // namespace wardrobe
