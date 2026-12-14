# Automation bridge and AI agent on Windows

The editor's automation bridge carries newline-delimited JSON-RPC 2.0 (`fb-automation/1`) between the running editor
and local clients: the AI agent (`agent/`, TypeScript/LangGraph) and the test suites (`tests/bridge_client.py`). The
protocol and every method (`cmd.catalog`, `cmd.apply`, `cmd.set_channel`, `cmd.timeline`, `cmd.camera`, `garment.*`,
`studio.*`, `photo.*`, `assistant.*`) are identical on Windows and Linux; only the transport differs.

## Transport

| | Linux | Windows |
|---|---|---|
| Endpoint | Unix domain socket `$XDG_RUNTIME_DIR/character-creator/<pid>.sock` | named pipe `\\.\pipe\character-creator-<user-hash>-<pid>` |
| Access control | socket mode 0600 in a 0700 directory, peer uid checked (`SO_PEERCRED`) | DACL granting access to the current user's SID only (`D:P(A;;GA;;;<SID>)`), no administrators or other users |
| Network exposure | none (filesystem socket) | none: `PIPE_REJECT_REMOTE_CLIENTS` refuses SMB clients |
| Name squatting | socket unlinked/recreated in a private dir | `FILE_FLAG_FIRST_PIPE_INSTANCE`: start fails if another process already owns the name |
| Discovery file | `$XDG_RUNTIME_DIR/character-creator/current.json` | `%LOCALAPPDATA%\CharacterCreator\run\current.json` |

`current.json` holds `{"socket": <endpoint>, "pid", "protocol", "out", "platform"}` and no secrets. No TCP port is
opened on either platform.

Implementation: `cc::platform::LocalIpcServer` (`app/include/cc/platform/LocalIpcServer.hpp`) with
`app/src/platform/windows/LocalIpcServer_win32.cpp` (one I/O thread, overlapped `ConnectNamedPipe`/`ReadFile`/
`WriteFile`, `WaitForMultipleObjects`) and `app/src/platform/posix/LocalIpcServer_posix.cpp` (the original poll loop).
`fb::AutomationBridge` (`app/src/AutomationBridge.cpp`) does only the JSON-RPC framing on top and is shared by both.

Threading contract (unchanged): the transport thread frames and queues requests; the editor's main thread (the
OpenGL/ImGui owner) executes them and replies when the action has completed, possibly frames later.

### Clients

- **Node** (`agent/src/bridge/client.ts`): `net.createConnection(path)` opens a Unix socket or a `\\.\pipe\` name
  natively, so only discovery changed (`runtimeDir()`).
- **Python** (`tests/bridge_client.py`): Windows Python has no `AF_UNIX`; the client opens the pipe with overlapped
  I/O through `_winapi` (the primitive `multiprocessing.connection` uses) and keeps real timeouts.
- **Command line**: `.\.venv\Scripts\python.exe tests\bridge_client.py studio.hello`

Request IDs, structured errors (`error.data.fb_code`), per-call timeouts (`timeout_ms`), cancellation
(`studio.cancel`), exclusive sessions (`session.open` / `session.close`) and state versioning
(`version_before` / `version_after` in replies) are protocol features and behave the same on both platforms.

### New methods

| Method | Purpose |
|---|---|
| `studio.quit` | graceful shutdown (Windows has no SIGTERM): same path as the termination signal, so the capture worker drains, GL objects are freed and the endpoint is removed |
| `studio.gpu` | `{gpu: {...}}`: the OpenGL device that owns the editor's context (vendor, renderer, version, limits, NVX VRAM counters) |

`studio.hello` now also reports `platform` and `gpu`.

## Running the agent

```powershell
cd agent
npm ci
npm run build
$env:DEEPSEEK_API_KEY = "..."            # optional; or OPENAI_COMPAT_BASE_URL / _MODEL / _API_KEY
cd ..
.\tools\windows\run_editor.ps1 -Bridge    # or press "Start Assistant" in the editor's AI panel
node agent\dist\src\api\daemon.js        # attaches to the newest running editor via current.json
```

From the AI panel, **Start Assistant** opens the bridge and starts `node agent/dist/src/api/daemon.js` as a detached
process (`cc::platform::spawnDetached`: `CREATE_NEW_PROCESS_GROUP`, breakaway from the editor's job object), with
`FB_BRIDGE_SOCKET` set to the pipe name and its output in `artifacts/bridge/agent.log`. `node` is looked up on `PATH`.

Keys are read from the environment only and are never written to disk or logs.

## Windows-specific agent changes

| Change | Why |
|---|---|
| `agent/src/platform.ts` | module paths via `fileURLToPath` (`URL.pathname` is `/D:/...` on Windows), project venv Python, editor executable lookup, test endpoints |
| `insideRoots()` compares case-insensitively on Windows | `D:\CC` and `d:\cc` are the same folder |
| `FB_PROJECT_ROOTS` is `;`-separated on Windows | `:` is part of drive letters |
| `npm test` lists the unit test files explicitly | `node --test <dir>` does not run `unit_*.js` files on Node 22+ |
| test harness quits the editor with `studio.quit` | `proc.kill("SIGTERM")` is a hard kill on Windows |
