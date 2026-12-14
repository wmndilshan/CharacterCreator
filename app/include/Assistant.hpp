#pragma once
// state of the native AI Assistant panel. The panel never talks to a model: it queues user events for the
// separate agent process (which pulls them over the automation bridge, method assistant.poll) and shows what the agent
// posts back (assistant.post). API keys never enter this process.
#include <nlohmann/json.hpp>

#include <deque>
#include <string>
#include <vector>

namespace fb {

struct AssistantMessage {
    std::string role;        // user | assistant | action | error | system
    std::string text;
    std::string image;       // optional PNG path (screenshot / render preview)
    std::string tag;         // optional: tool path ("ui_event", "command", "read") or provider id
    double t = 0.0;
};

struct AssistantStep {
    std::string text;
    std::string status;      // pending | active | done | failed | skipped
};

struct AssistantTask {          // saved task history (one row per finished task)
    std::string id, request, status;
    double tokens = 0, costUsd = 0, seconds = 0;
    int toolCalls = 0, failedCalls = 0;
};

struct AssistantApproval {
    std::string id, title, detail;
    int state = 0;           // 0 pending, 1 approved, 2 denied
    std::string tool, risk, impact;
    std::vector<std::string> suggestions;
    std::string chosenSuggestion;
};

struct AssistantQuestion {
    std::string id, question, context;
    std::vector<std::string> options;
    char customReply[512] = {0};
    int state = 0;           // 0 pending, 1 answered
    std::string answer;
};

struct AssistantState {
    bool panelOpen = true;
    bool agentConnected = false;
    int agentConn = 0;
    double lastSeen = 0.0;
    std::string provider = "none";
    std::string model;
    std::vector<std::string> models;          // offered by the agent (provider/model ids)
    std::string providerStatus = "Agent not connected";
    std::string status = "idle";              // idle | thinking | acting | waiting_approval | error
    std::string taskId;
    std::vector<AssistantMessage> messages;
    std::vector<AssistantStep> plan;
    int activeStep = -1;
    std::vector<AssistantApproval> approvals;
    std::vector<AssistantQuestion> questions;
    std::vector<std::string> suggestions;     // contextual follow-up quick-reply chips
    nlohmann::json contextInfo = nlohmann::json::object(); // RAG / token / fast-path telemetry
    bool showContextInspector = false;
    std::vector<std::string> results;         // before/after/export paths reported by the agent
    std::vector<std::string> resultLabels;    // "before" / "after" / "visual check" / ... (parallel to results)
    std::vector<AssistantTask> tasks;         // task history
    std::string currentAction;                // tool running now
    int actionsDone = 0;
    bool showTechLog = false;                 // per-tool messages hidden behind a toggle
    std::string currentRequest;
    nlohmann::json usage = nlohmann::json::object();   // tokens / cost / latency of the current task
    char composer[2048] = {0};
    int scope = 5;                            // 0 Character 1 Scene 2 Hair 3 Wardrobe 4 Animation 5 All
    bool attachViewport = false;
    std::string attachImage;
    bool showSettings = false;
    // in-app agent launch ("Start Assistant"): the panel asks for the bridge, then spawns the agent daemon
    std::string bridgeSocket;                 // set once the automation bridge listens
    std::string agentDir, agentLog;           // <root>/ai-agent, <bridge out>/agent.log
    bool requestBridge = false;               // panel -> main loop: start the bridge now
    bool launchAgentPending = false;          // spawn the daemon as soon as the bridge is up
    double launchT = 0.0;                     // when the daemon was spawned (connect timeout hint)
    std::string launchMsg;
    std::deque<nlohmann::json> outbox;        // events for the agent (assistant.poll)
    int unread = 0;
    void push(const nlohmann::json& ev) { outbox.push_back(ev); if (outbox.size() > 256) outbox.pop_front(); }
    void addMessage(const std::string& role, const std::string& text, const std::string& image = {}, const std::string& tag = {});
};

AssistantState& assistantState();
const char* const* assistantScopeNames();   // 6 entries

}  // namespace fb
