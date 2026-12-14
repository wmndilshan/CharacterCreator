// AI Assistant panel (dockable column right of the inspector). Included by CharacterCreatorUI.cpp. The panel only
// queues user events for the separate agent process (assistant.poll over the automation bridge) and renders what the agent
// posts back; it never holds model credentials and never calls a model itself.

namespace {
struct PreviewTex { GLuint tex = 0; int w = 0, h = 0; bool failed = false; };
std::unordered_map<std::string, PreviewTex>& previewCache() { static std::unordered_map<std::string, PreviewTex> c; return c; }
// screenshot previews: PNGs written by the bridge (downsampled to <= 480 px wide on load)
const PreviewTex& previewTexture(const std::string& path) {
    auto& c = previewCache();
    auto it = c.find(path);
    if (it != c.end()) return it->second;
    PreviewTex t;
    int w = 0, h = 0, n = 0;
    unsigned char* px = stbi_load(path.c_str(), &w, &h, &n, 4);
    if (!px) { t.failed = true; return c[path] = t; }
    int step = 1;
    while (w / step > 480) ++step;
    const int ow = w / step, oh = h / step;
    std::vector<unsigned char> d(size_t(ow) * oh * 4);
    for (int y = 0; y < oh; ++y)
        for (int x = 0; x < ow; ++x) std::memcpy(&d[(size_t(y) * ow + x) * 4], &px[(size_t(y * step) * w + x * step) * 4], 4);
    stbi_image_free(px);
    glGenTextures(1, &t.tex);
    glBindTexture(GL_TEXTURE_2D, t.tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, ow, oh, 0, GL_RGBA, GL_UNSIGNED_BYTE, d.data());
    t.w = ow; t.h = oh;
    return c[path] = t;
}

// small vector status dot
void statusDot(ImU32 col) {
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float h = ImGui::GetTextLineHeight();
    ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(p.x + 5.0f, p.y + h * 0.5f), 4.0f, col);
    ImGui::Dummy(ImVec2(12.0f, h));
}
}  // namespace

static void drawAssistantPanel(CharacterCreatorContext& ctx, CharacterCreatorUIState& ui, const ViewportMetrics& vm) {
    if (!ui.showAIPanel || vm.aiW <= 0.0f) return;
    AssistantState& as = assistantState();
    const float W = float(std::max(320, ctx.fbWidth));
    const float x0 = W - vm.aiW + 6.0f, w = vm.aiW - 6.0f;
    ImGui::SetNextWindowPos(ImVec2(x0, vm.topH), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(w, vm.panelH), ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(kSp3, kSp2));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, kColPanelBg);
    if (ImGui::Begin("##FBAssistant", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                                                   ImGuiWindowFlags_NoScrollWithMouse)) {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const float innerW = ImGui::GetContentRegionAvail().x;
        // ---------------- header
        {
            ScopedFont bf(ctx.fontBold);
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted("AI Assistant");
        }
        ImGui::SameLine(innerW - 2.0f * 26.0f - 34.0f - 8.0f);
        if (ImGui::Button("+##newconv", ImVec2(26, 0))) {
            as.push({{"type", "new_conversation"}});
            as.messages.clear();
            as.plan.clear();
            as.approvals.clear();
            as.questions.clear();
            as.suggestions.clear();
            as.results.clear();
            as.resultLabels.clear();
        }
        uiProbeNote("New conversation");
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("New conversation");
        ImGui::SameLine(0, 4);
        if (studioTabBtn("Ctx##aictx", as.showContextInspector, ImVec2(34, 0))) as.showContextInspector = !as.showContextInspector;
        uiProbeNote("Context inspector");
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Inspect RAG vector memory & token optimization");
        ImGui::SameLine(0, 4);
        if (studioTabBtn("...##aiset", as.showSettings, ImVec2(26, 0))) as.showSettings = !as.showSettings;
        uiProbeNote("Assistant settings");
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Model and provider settings");
        {
            ScopedFont sf(ctx.fontSmall);
            const ImU32 c = as.agentConnected ? (as.status == "error" ? kU32Error : kU32Good) : kU32TextDisabled;
            statusDot(c);
            ImGui::SameLine(0, 2);
            ImGui::TextColored(kColTextMuted, "%s", as.agentConnected ? (as.provider + (as.model.empty() ? "" : " / " + as.model)).c_str() : "Agent offline");
            if (as.agentConnected && as.contextInfo.is_object() && !as.contextInfo.empty()) {
                const std::string mode = as.contextInfo.value("mode", std::string("Fast"));
                const int retTools = as.contextInfo.value("retrieved_tools", 0);
                const int totTools = as.contextInfo.value("total_tools", 0);
                const int memCnt = as.contextInfo.value("memory_count", 0);
                const int savedTok = as.contextInfo.value("saved_schema_tokens", 0);
                ImGui::TextColored(mode == "Fast" ? kColGood : kColAccent, "%s", mode.c_str());
                ImGui::SameLine(0, 6);
                if (totTools > 0) {
                    ImGui::TextColored(kColTextMuted, "Tools %d/%d", retTools, totTools);
                    ImGui::SameLine(0, 6);
                }
                ImGui::TextColored(kColTextMuted, "Mem %d", memCnt);
                if (savedTok > 0) {
                    ImGui::SameLine(0, 6);
                    ImGui::TextColored(kColGood, "-%d tok", savedTok);
                }
            } else {
                ImGui::TextColored(kColTextDisabled, "%s", as.providerStatus.c_str());
            }
        }
        if (as.showContextInspector) {
            ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.11f, 0.13f, 0.17f, 0.90f));
            if (ImGui::BeginChild("##aictxinsp", ImVec2(0, 0), ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY)) {
                ScopedFont sf(ctx.fontSmall);
                ImGui::TextColored(kColAccent, "Vector RAG & Context Optimization");
                const int ragDocs = as.contextInfo.value("rag_docs", 0);
                const int memCnt = as.contextInfo.value("memory_count", 0);
                const int savedTok = as.contextInfo.value("saved_schema_tokens", 0);
                const int trusted = as.contextInfo.value("trusted_tools", 0);
                ImGui::TextColored(kColTextMuted, "RAG Docs: %d  |  Episodic Memory: %d", ragDocs, memCnt);
                ImGui::TextColored(kColTextMuted, "Saved Schema: ~%d tok  |  Session Trust: %d", savedTok, trusted);
                if (ImGui::Button("Clear Memory##aiclr", ImVec2((innerW - 22.0f) * 0.5f, 0))) as.push({{"type", "clear_memory"}});
                uiProbeNote("Clear memory");
                ImGui::SameLine(0, 4);
                if (ImGui::Button("Reset Trust##airst", ImVec2((innerW - 22.0f) * 0.5f, 0))) as.push({{"type", "reset_trust"}});
                uiProbeNote("Reset trust");
            }
            ImGui::EndChild();
            ImGui::PopStyleColor();
        }
        // model selector (offered by the agent; the agent validates and applies it)
        if (!as.models.empty()) {
            int cur = 0;
            for (size_t i = 0; i < as.models.size(); ++i) if (as.models[i] == as.model || as.models[i] == as.provider + "/" + as.model) cur = int(i);
            ImGui::SetNextItemWidth(innerW);
            if (ImGui::BeginCombo("##aimodel", as.models[size_t(cur)].c_str())) {
                for (size_t i = 0; i < as.models.size(); ++i)
                    if (ImGui::Selectable(as.models[i].c_str(), int(i) == cur)) as.push({{"type", "config"}, {"model", as.models[i]}});
                ImGui::EndCombo();
            }
            uiProbeNote("Model");
        }
        if (as.showSettings) {
            if (ImGui::BeginChild("##aisettings", ImVec2(0, 0), ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY)) {
                ScopedFont sf(ctx.fontSmall);
                ImGui::TextColored(kColTextMuted, "Provider keys are read by the agent process from\nDEEPSEEK_API_KEY / OPENAI_API_KEY. They never\nenter the editor, project files or screenshots.");
                if (ImGui::Button("Test connection")) as.push({{"type", "test_connection"}});
                uiProbeNote("Test connection");
                if (!as.usage.empty()) {
                    ImGui::TextColored(kColTextMuted, "Last task: %s tokens, %s calls, $%s",
                                       as.usage.contains("total_tokens") ? std::to_string(as.usage["total_tokens"].get<long long>()).c_str() : "-",
                                       as.usage.contains("model_calls") ? std::to_string(as.usage["model_calls"].get<long long>()).c_str() : "-",
                                       as.usage.contains("cost_usd") ? as.usage["cost_usd"].dump().c_str() : "-");
                }
            }
            ImGui::EndChild();
        }
        ImGui::Separator();

        // ---------------- execution panel (plan, clarifications, approvals)
        const bool busy = as.status == "thinking" || as.status == "acting" || as.status == "waiting_approval" || as.status == "waiting_input";
        auto submitPrompt = [&](const std::string& promptText) {
            if (promptText.empty() || busy) return;
            as.suggestions.clear();
            as.addMessage("user", promptText);
            as.push({{"type", "user_message"}, {"text", promptText},
                     {"scope", assistantScopeNames()[std::clamp(as.scope, 0, 5)]},
                     {"attach_viewport", as.attachViewport}});
            if (!as.agentConnected) as.addMessage("system", "The agent is not connected; the request is queued until it starts.");
            if (as.agentConnected) as.status = "thinking";
            as.plan.clear();
        };

        if (!as.plan.empty()) {
            ScopedFont sf(ctx.fontSemibold);
            ImGui::TextColored(kColTextMuted, "PLAN");
            ImGui::SameLine();
            ImGui::TextColored(busy ? kColAccent : kColTextDisabled, "%s", as.status.c_str());
            ScopedFont rf(ctx.fontRegular);
            for (size_t i = 0; i < as.plan.size(); ++i) {
                const auto& s = as.plan[i];
                const ImU32 col = s.status == "done" ? kU32Good : s.status == "failed" ? kU32Error : s.status == "active" ? kU32Accent : kU32TextDisabled;
                const ImVec2 p = ImGui::GetCursorScreenPos();
                const float h = ImGui::GetTextLineHeight();
                if (s.status == "done") { dl->AddLine(ImVec2(p.x + 2, p.y + h * 0.55f), ImVec2(p.x + 5, p.y + h * 0.8f), col, 2); dl->AddLine(ImVec2(p.x + 5, p.y + h * 0.8f), ImVec2(p.x + 10, p.y + h * 0.25f), col, 2); }
                else if (s.status == "failed") { dl->AddLine(ImVec2(p.x + 2, p.y + 3), ImVec2(p.x + 9, p.y + h - 3), col, 2); dl->AddLine(ImVec2(p.x + 9, p.y + 3), ImVec2(p.x + 2, p.y + h - 3), col, 2); }
                else dl->AddCircle(ImVec2(p.x + 6, p.y + h * 0.5f), 4.0f, col, 0, s.status == "active" ? 2.5f : 1.2f);
                ImGui::Dummy(ImVec2(14, h));
                ImGui::SameLine(0, 4);
                ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + innerW - 20.0f);
                ImGui::TextColored(s.status == "pending" ? kColTextMuted : kColTextPrimary, "%s", s.text.c_str());
                ImGui::PopTextWrapPos();
            }
        }

        for (auto& q : as.questions) {
            if (q.state != 0) continue;
            ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.14f, 0.45f, 0.65f, 0.14f));
            ImGui::PushStyleColor(ImGuiCol_Border, kColAccent);
            ImGui::BeginChild(("##qcard" + q.id).c_str(), ImVec2(0, 0), ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY);
            {
                ScopedFont bf(ctx.fontSemibold);
                ImGui::TextColored(kColAccent, "Clarification Needed");
            }
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextUnformatted(q.question.c_str());
            if (!q.context.empty()) {
                ScopedFont sf(ctx.fontSmall);
                ImGui::TextColored(kColTextMuted, "%s", q.context.c_str());
            }
            ImGui::PopTextWrapPos();
            for (size_t oi = 0; oi < q.options.size(); ++oi) {
                const std::string& opt = q.options[oi];
                if (ImGui::Button((opt + "##qopt" + q.id + std::to_string(oi)).c_str(), ImVec2(-1.0f, 0.0f))) {
                    q.state = 1; q.answer = opt;
                    as.addMessage("user", opt);
                    as.push({{"type", "question_reply"}, {"id", q.id}, {"answer", opt}});
                    as.status = "thinking";
                }
            }
            ImGui::SetNextItemWidth(std::max(80.0f, innerW - 76.0f));
            const bool enterAns = ImGui::InputTextWithHint(("##qcust" + q.id).c_str(), "Or type reply...", q.customReply, sizeof(q.customReply), ImGuiInputTextFlags_EnterReturnsTrue);
            ImGui::SameLine(0, 4);
            if ((ImGui::Button(("Reply##qrp" + q.id).c_str()) || enterAns) && q.customReply[0] != 0) {
                q.state = 1; q.answer = q.customReply;
                as.addMessage("user", q.answer);
                as.push({{"type", "question_reply"}, {"id", q.id}, {"answer", q.answer}});
                as.status = "thinking";
            }
            uiProbeNote("Question reply");
            ImGui::EndChild();
            ImGui::PopStyleColor(2);
        }

        for (auto& ap : as.approvals) {
            if (ap.state != 0) continue;
            const ImVec4 riskCol = ap.risk == "destructive" ? kColError : kColWarn;
            ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.886f, 0.675f, 0.345f, 0.11f));
            ImGui::PushStyleColor(ImGuiCol_Border, riskCol);
            ImGui::BeginChild(("##appr" + ap.id).c_str(), ImVec2(0, 0), ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY);
            {
                ScopedFont bf(ctx.fontSemibold);
                ImGui::TextColored(riskCol, "[%s] Approval Required", ap.risk.empty() ? "GUARD" : ap.risk.c_str());
            }
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextUnformatted(ap.title.c_str());
            if (!ap.impact.empty()) {
                ScopedFont sf(ctx.fontSmall);
                ImGui::TextColored(kColTextPrimary, "Impact: %s", ap.impact.c_str());
            }
            if (!ap.detail.empty()) {
                ScopedFont sf(ctx.fontSmall);
                ImGui::TextColored(kColTextMuted, "%s", ap.detail.c_str());
            }
            ImGui::PopTextWrapPos();
            if (ImGui::Button(("Approve##" + ap.id).c_str())) {
                ap.state = 1;
                as.push({{"type", "approval"}, {"id", ap.id}, {"approved", true}, {"remember", false}});
                as.status = "acting";
            }
            uiProbeNote("Approve");
            ImGui::SameLine(0, 4);
            if (ImGui::Button(("Trust Session##tr" + ap.id).c_str())) {
                ap.state = 1;
                as.push({{"type", "approval"}, {"id", ap.id}, {"approved", true}, {"remember", true}});
                as.status = "acting";
            }
            uiProbeNote("Trust session");
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Approve now and auto-approve %s for this session", ap.tool.empty() ? "this tool" : ap.tool.c_str());
            ImGui::SameLine(0, 4);
            if (ImGui::Button(("Deny##" + ap.id).c_str())) {
                ap.state = 2;
                as.push({{"type", "approval"}, {"id", ap.id}, {"approved", false}});
                as.status = "acting";
            }
            uiProbeNote("Deny");
            if (!ap.suggestions.empty()) {
                ScopedFont sf(ctx.fontSmall);
                ImGui::TextColored(kColAccent, "Safer alternatives:");
                for (size_t si = 0; si < ap.suggestions.size(); ++si) {
                    const std::string& alt = ap.suggestions[si];
                    if (ImGui::Button((alt + "##apalt" + ap.id + std::to_string(si)).c_str(), ImVec2(-1.0f, 0.0f))) {
                        ap.state = 2;
                        ap.chosenSuggestion = alt;
                        as.addMessage("system", "Switched to safe alternative: " + alt);
                        as.push({{"type", "approval"}, {"id", ap.id}, {"approved", false}, {"suggestion", alt}});
                        as.status = "acting";
                    }
                }
            }
            ImGui::EndChild();
            ImGui::PopStyleColor(2);
        }
        if (busy || !as.plan.empty()) {
            if (busy) { if (ImGui::Button("Stop", ImVec2(70, 0))) as.push({{"type", "stop"}}); uiProbeNote("Stop"); ImGui::SameLine(); }
            if (!busy && !as.plan.empty()) {
                if (ImGui::Button("Retry")) as.push({{"type", "retry"}});
                uiProbeNote("Retry");
                ImGui::SameLine();
                if (ImGui::Button("Undo last task")) as.push({{"type", "undo_task"}});
                uiProbeNote("Undo last task");
            }
            ImGui::Separator();
        }

        // ---------------- current action + usage (Phase 19)
        if (busy) {
            ScopedFont sf(ctx.fontSmall);
            const float t = float(ImGui::GetTime());
            const ImVec2 p = ImGui::GetCursorScreenPos();
            const float h = ImGui::GetTextLineHeight();
            dl->AddCircle(ImVec2(p.x + 6, p.y + h * 0.5f), 4.5f, kU32Border, 16, 2.0f);
            dl->PathArcTo(ImVec2(p.x + 6, p.y + h * 0.5f), 4.5f, t * 6.0f, t * 6.0f + 2.0f, 8);
            dl->PathStroke(kU32Accent, 0, 2.0f);
            ImGui::Dummy(ImVec2(14, h));
            ImGui::SameLine(0, 4);
            const char* waitTxt = as.status == "waiting_input" ? "Waiting for your answer"
                                : (as.status == "waiting_approval" ? "Waiting for your approval" : "Thinking...");
            ImGui::TextColored(kColTextPrimary, "%s", as.currentAction.empty() ? waitTxt : as.currentAction.c_str());
        }
        if (!as.usage.empty() && as.usage.contains("total_tokens")) {
            ScopedFont sf(ctx.fontSmall);
            ImGui::TextColored(kColTextDisabled, "%s  %lld tokens  %lld calls%s", as.actionsDone ? (std::to_string(as.actionsDone) + " actions").c_str() : "",
                               (long long)as.usage.value("total_tokens", 0LL), (long long)as.usage.value("model_calls", 0LL),
                               as.usage.contains("cost_usd") ? ("  $" + std::to_string(as.usage["cost_usd"].get<double>()).substr(0, 7)).c_str() : "");
        }
        // ---------------- conversation
        const float suggH = (!busy && !as.suggestions.empty()) ? 56.0f : 0.0f;
        const float composerH = 114.0f + suggH + (as.results.empty() ? 0.0f : 78.0f) + (as.tasks.empty() ? 0.0f : 26.0f);
        ImGui::BeginChild("##aiconv", ImVec2(0, std::max(48.0f, ImGui::GetContentRegionAvail().y - composerH)), ImGuiChildFlags_None);
        {
            if (as.messages.empty()) {
                ScopedFont sf(ctx.fontSmall);
                ImGui::PushTextWrapPos(0.0f);
                const bool noProvider = as.agentConnected && (as.provider == "none" || as.provider.empty());
                if (!as.agentConnected) {
                    // an offline panel used to be a blank column. Say what the assistant does and start it here.
                    ImGui::Spacing();
                    ImGui::TextColored(kColTextPrimary, "%s  AI character assistant", fbicon::kSparkles);
                    ImGui::TextColored(kColTextMuted, "Describe a change in words; the assistant plans it, shows the steps and "
                                                      "applies them through the editor's typed commands (undoable, approval for big edits).");
                    ImGui::Spacing();
                    static const char* kCan[] = {"Face & expression: shape, smile, age, likeness tweaks",
                                                 "Hair, brows, skin and eyes: style, colour, detail",
                                                 "Wardrobe: patterns, fabrics, fit, layering",
                                                 "Pose, motion and camera; captures and glTF export"};
                    for (const char* c : kCan) ImGui::TextColored(kColTextMuted, "  %s  %s", fbicon::kCheck, c);
                    ImGui::Spacing();
                    const bool starting = as.launchT > 0.0 && fb::AutomationBridge::now() - as.launchT < 25.0;
                    ImGui::PushStyleColor(ImGuiCol_Button, kColAccentSoft);
                    ImGui::PushStyleColor(ImGuiCol_Text, kColAccentHover);
                    ImGui::BeginDisabled(starting);
                    if (ImGui::Button(starting ? "Starting...##Start Assistant" : "Start Assistant##Start Assistant", ImVec2(-1.0f, 30.0f))) {
                        if (as.bridgeSocket.empty()) as.requestBridge = true;
                        as.launchAgentPending = true;
                    }
                    ImGui::EndDisabled();
                    ImGui::PopStyleColor(2);
                    uiProbeNote("Start Assistant");
                    if (!as.launchMsg.empty()) ImGui::TextColored(kColTextDisabled, "%s", as.launchMsg.c_str());
                    if (as.launchT > 0.0 && !starting)
                        ImGui::TextColored(kColWarn, "No connection yet. Log: %s", as.agentLog.c_str());
                    ImGui::TextColored(kColTextDisabled, "The editor works fully without the assistant.");
                } else {
                    ImGui::TextColored(kColTextMuted, "%s", noProvider
                        ? "Connected without an AI model: set DEEPSEEK_API_KEY in the environment that starts the editor, then restart "
                          "the assistant. Quick studio commands below still work."
                        : "Try a quick studio command or describe an edit:");
                }
                ImGui::PopTextWrapPos();
                if (as.agentConnected && !busy) {
                    static const char* kStarters[] = {
                        "Make a warm subtle smile",
                        "Switch to dark brown French Bob",
                        "Enable Soft Portrait lighting",
                        "Play Mandiya Dance in Motion Graph"
                    };
                    for (int si = 0; si < 4; ++si) {
                        if (ImGui::Button((std::string(kStarters[si]) + "##starter" + std::to_string(si)).c_str(), ImVec2(-1.0f, 0.0f))) {
                            submitPrompt(kStarters[si]);
                        }
                    }
                }
            }
            int hiddenActions = 0;
            for (const auto& msg : as.messages) if (msg.role == "action") ++hiddenActions;
            if (hiddenActions) {
                ScopedFont sf(ctx.fontSmall);
                ImGui::Checkbox("##techlog", &as.showTechLog);
                uiProbeNote("Technical log");
                ImGui::SameLine(0, 4);
                ImGui::TextColored(kColTextMuted, "Technical log (%d tool actions)", hiddenActions);
            }
            int msgIdx = 0;
            for (const auto& msg : as.messages) {
                ++msgIdx;
                if (msg.role == "action" && !as.showTechLog && msg.tag != "vision") continue;
                if (msg.role == "action") {
                    ScopedFont sf(ctx.fontSmall);
                    ImGui::PushTextWrapPos(0.0f);
                    ImGui::TextColored(kColTextMuted, "  %s%s%s%s", msg.tag.empty() ? "" : "[", msg.tag.c_str(), msg.tag.empty() ? "" : "] ", msg.text.c_str());
                    ImGui::PopTextWrapPos();
                } else {
                    const bool user = msg.role == "user";
                    const bool err = msg.role == "error";
                    const bool sysMsg = msg.role == "system";
                    const ImVec4 bg = user ? ImVec4(0.16f, 0.30f, 0.42f, 0.24f)
                                    : (err ? ImVec4(0.55f, 0.16f, 0.16f, 0.22f)
                                    : (sysMsg ? ImVec4(0.45f, 0.36f, 0.14f, 0.18f) : ImVec4(0.14f, 0.16f, 0.20f, 0.55f)));
                    const ImVec4 brd = user ? ImVec4(0.28f, 0.58f, 0.78f, 0.55f)
                                     : (err ? kColError : (sysMsg ? kColWarn : ImVec4(0.26f, 0.29f, 0.35f, 0.65f)));
                    ImGui::PushStyleColor(ImGuiCol_ChildBg, bg);
                    ImGui::PushStyleColor(ImGuiCol_Border, brd);
                    ImGui::BeginChild(("##aimsg" + std::to_string(msgIdx)).c_str(), ImVec2(0, 0), ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY);
                    {
                        ScopedFont sf(ctx.fontSmall);
                        ImGui::TextColored(user ? kColAccent : (err ? kColError : (sysMsg ? kColWarn : kColGood)),
                                           "%s", user ? "You" : (err ? "Error" : (sysMsg ? "System" : "Assistant")));
                    }
                    ImGui::PushTextWrapPos(0.0f);
                    ImGui::TextColored(err ? kColError : (sysMsg ? kColWarn : kColTextPrimary), "%s", msg.text.c_str());
                    ImGui::PopTextWrapPos();
                    if (!msg.image.empty()) {
                        const PreviewTex& t = previewTexture(msg.image);
                        if (t.tex) {
                            const float iw = std::min(innerW - 22.0f, float(t.w));
                            ImGui::Image((ImTextureID)(intptr_t)t.tex, ImVec2(iw, iw * t.h / float(std::max(1, t.w))));
                        }
                    }
                    ImGui::EndChild();
                    ImGui::PopStyleColor(2);
                    ImGui::Dummy(ImVec2(1, kSp1));
                }
            }
            if (as.unread) { ImGui::SetScrollHereY(1.0f); as.unread = 0; }
        }
        ImGui::EndChild();

        // ---------------- follow-up quick suggestions
        if (!busy && !as.suggestions.empty()) {
            ScopedFont sf(ctx.fontSmall);
            ImGui::TextColored(kColTextMuted, "Next suggestions:");
            ImGui::BeginChild("##aisugg", ImVec2(0, 32), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar);
            for (size_t si = 0; si < as.suggestions.size(); ++si) {
                const std::string& s = as.suggestions[si];
                if (ImGui::Button((s + "##fup" + std::to_string(si)).c_str())) {
                    submitPrompt(s);
                    break;
                }
                ImGui::SameLine(0, 4);
            }
            ImGui::EndChild();
        }

        // ---------------- results strip (before/after renders, exports)
        if (!as.results.empty()) {
            ImGui::BeginChild("##airesults", ImVec2(0, 68), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar);
            for (size_t ri = 0; ri < as.results.size(); ++ri) {
                const std::string& r = as.results[ri];
                const std::string lab = ri < as.resultLabels.size() ? as.resultLabels[ri] : std::string();
                ImGui::BeginGroup();
                const PreviewTex& t = previewTexture(r);
                if (t.tex) { ImGui::Image((ImTextureID)(intptr_t)t.tex, ImVec2(48.0f * t.w / float(std::max(1, t.h)), 48)); if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", r.c_str()); }
                else { ImGui::Button(fs::path(r).filename().string().c_str(), ImVec2(0, 48)); }
                if (!lab.empty()) { ScopedFont sf(ctx.fontSmall); ImGui::TextColored(lab == "after" ? kColGood : kColTextMuted, "%s", lab.c_str()); }
                ImGui::EndGroup();
                ImGui::SameLine();
            }
            ImGui::EndChild();
        }

        // ---------------- task history (Phase 19)
        if (!as.tasks.empty()) {
            ScopedFont sf(ctx.fontSmall);
            if (ImGui::CollapsingHeader(("History (" + std::to_string(as.tasks.size()) + " tasks)##aihist").c_str())) {
                for (auto it = as.tasks.rbegin(); it != as.tasks.rend(); ++it) {
                    const ImVec4 c = it->status == "done" ? kColGood : (it->status == "cancelled" ? kColWarn : kColError);
                    ImGui::TextColored(c, "%s", it->status.c_str());
                    ImGui::SameLine(0, 6);
                    ImGui::PushTextWrapPos(0.0f);
                    ImGui::TextColored(kColTextPrimary, "%s", it->request.c_str());
                    ImGui::PopTextWrapPos();
                    ImGui::TextColored(kColTextDisabled, "   %d tools (%d failed)  %.0fk tokens  $%.4f  %.0f s", it->toolCalls, it->failedCalls, it->tokens / 1000.0, it->costUsd, it->seconds);
                }
            }
        }
        // ---------------- composer
        ImGui::Separator();
        ImGui::SetNextItemWidth(innerW);
        ImGui::InputTextMultiline("##aicomposer", as.composer, sizeof(as.composer), ImVec2(innerW, 50), ImGuiInputTextFlags_WordWrap);
        const bool enterSend = ImGui::IsItemActive() && ImGui::IsKeyPressed(ImGuiKey_Enter, false) && !ImGui::GetIO().KeyShift;
        uiProbeNote("Assistant message");
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Enter to send, Shift+Enter for new line");
        const bool canSend = as.composer[0] != 0 && !busy;
        ImGui::SetNextItemWidth(104);
        ImGui::Combo("##aiscope", &as.scope, assistantScopeNames(), 6);
        uiProbeNote("Assistant scope");
        ImGui::SameLine(0, 4);
        if (studioTabBtn("Viewport##aiattach", as.attachViewport, ImVec2(70, 0))) as.attachViewport = !as.attachViewport;
        uiProbeNote("Attach viewport");
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Attach a viewport screenshot to the message");
        ImGui::SameLine(0, 4);
        if (!canSend) ImGui::BeginDisabled();
        ImGui::PushStyleColor(ImGuiCol_Button, kColAccent);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, kColAccentHover);
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.06f, 0.07f, 0.09f, 1.0f));
        const bool clickSend = ImGui::Button("Send", ImVec2(std::max(52.0f, ImGui::GetContentRegionAvail().x), 0));
        ImGui::PopStyleColor(3);
        uiProbeNote("Send");
        if (!canSend) ImGui::EndDisabled();
        if (canSend && (clickSend || enterSend)) {
            std::string text = as.composer;
            while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) text.pop_back();
            as.composer[0] = 0;
            submitPrompt(text);
        }
    }
    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
}
