# Character Creator AI agent

A LangGraph agent that edits the running Character Creator through the editor's local automation bridge. It uses typed
commands (`cmd.apply`, `garment.*`, `photo.*`, …), not simulated clicks. The editor works fully without the agent.

## Run

The easiest way: open the **Assistant** panel in the editor and press **Start Assistant**. The editor starts its bridge
and launches this agent itself. Its log goes to `artifacts/bridge/agent.log`.

Manually:

```bash
cd agent
npm ci && npm run build
export DEEPSEEK_API_KEY=...        # optional; keep keys in the environment, never in files
npm start                          # attaches to the newest running editor (bridge started with --bridge)
```

Without a provider key the agent still attaches, and the panel explains how to configure a model.

- **One-shot:** `node dist/src/api/cli.js "Give her shoulder-length curly hair" --scope Hair --approve no`
- **Connection test:** `node dist/src/api/cli.js --test-connection`. This makes an authenticated `GET /models` plus
  one forced tool call.

## Tests

| Command | What it does |
|---|---|
| `npm test` | unit tests (schemas, agent graph) |
| `node dist/tests/e2e_agent.js [A..J]` | real editor; deterministic **scripted planner (not an AI)** |
| `node dist/tests/live_deepseek.js` | real DeepSeek session; needs the key |
| `node dist/tests/benchmark.js` | 8-task live-model benchmark with independent checks |

## Configuration (environment)

| Variable(s) | Purpose |
|---|---|
| `DEEPSEEK_API_KEY`, `DEEPSEEK_BASE_URL`, `DEEPSEEK_MODEL`, `DEEPSEEK_THINKING` | DeepSeek provider |
| `OPENAI_COMPAT_BASE_URL`, `OPENAI_COMPAT_MODEL`, `OPENAI_COMPAT_API_KEY`, `OPENAI_COMPAT_IMAGES` | any OpenAI-compatible or local model |
| `VISION_MODEL` | image-capable model for `vision.inspect` |
| `IMAGE_API_KEY` / `OPENAI_API_KEY`, `IMAGE_BASE_URL`, `IMAGE_MODEL` | reference-image generation |
| `FB_AGENT_MAX_MODEL_CALLS`, `FB_AGENT_MAX_TOOL_CALLS`, `FB_AGENT_MAX_TOKENS`, `FB_AGENT_MAX_COST_USD`, `FB_AGENT_MAX_WALL_MS` | budgets |
| `FB_BRIDGE_SOCKET` | connect to a specific editor socket |
| `FB_AGENT_OUT` | state directory (default `artifacts/agent`) |
| `FB_PROJECT_ROOTS` | extra approved project directories (colon-separated) |

## Safety

- **Approval:** destructive tools need the user's approval in the panel. These include `photo.build_character`,
  `project.load` and morph resets.
- **Budgets:** every task has model, tool-call, token, cost and time budgets.
- **Keys:** keys are read from the environment only and are redacted from every message.
- **Local photos:** photo tools pass local file paths to the editor. Photos are never uploaded.
