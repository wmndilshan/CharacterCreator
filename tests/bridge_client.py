#!/usr/bin/env python3
"""minimal client for the FaceBuilder automation bridge (fb-automation/1, newline-delimited JSON-RPC 2.0 over the
editor's local endpoint: a Unix domain socket on Linux, a named pipe on Windows). Used by the native bridge tests; the
AI agent has its own TypeScript client (agent/src/bridge).

    python3 tests/bridge_client.py studio.hello
    python3 tests/bridge_client.py studio.get_ui_tree '{"panel": "Assistant"}'
"""
import json
import os
import socket
import sys
import time


def runtime_dir():
    """Where the editor writes current.json (cc::platform::runtimeDir)."""
    if os.name == "nt":
        return os.path.join(os.environ["LOCALAPPDATA"], "CharacterCreator", "run")
    rt = os.environ.get("XDG_RUNTIME_DIR")
    return os.path.join(rt, "character-creator") if rt else f"/tmp/character-creator-{os.getuid()}"


def discover():
    if os.environ.get("FB_BRIDGE_SOCKET"):
        return os.environ["FB_BRIDGE_SOCKET"]
    with open(os.path.join(runtime_dir(), "current.json"), encoding="utf-8") as f:
        return json.load(f)["socket"]


class _PipeStream:
    """Duplex named-pipe client with socket-like sendall/recv and real timeouts (overlapped I/O via _winapi,
    the primitive multiprocessing.connection uses for its Windows pipes)."""

    def __init__(self, path, timeout):
        import _winapi
        self._w = _winapi
        self.timeout = timeout
        t0 = time.time()
        while True:
            try:
                self.h = _winapi.CreateFile(path, _winapi.GENERIC_READ | _winapi.GENERIC_WRITE, 0, _winapi.NULL,
                                            _winapi.OPEN_EXISTING, _winapi.FILE_FLAG_OVERLAPPED, _winapi.NULL)
                break
            except OSError as e:
                if getattr(e, "winerror", None) != 231 or time.time() - t0 > timeout:  # 231 = ERROR_PIPE_BUSY
                    raise
                _winapi.WaitNamedPipe(path, 1000)

    def settimeout(self, t):
        self.timeout = t

    def _wait(self, ov):
        ms = 0xFFFFFFFF if self.timeout is None else int(self.timeout * 1000)
        if self._w.WaitForMultipleObjects([ov.event], False, ms) == self._w.WAIT_TIMEOUT:
            ov.cancel()
            raise TimeoutError("bridge pipe timed out")

    def sendall(self, data):
        ov, err = self._w.WriteFile(self.h, data, overlapped=True)
        if err == self._w.ERROR_IO_PENDING:
            self._wait(ov)
        ov.GetOverlappedResult(True)

    def recv(self, n):
        try:
            ov, err = self._w.ReadFile(self.h, n, overlapped=True)
            if err == self._w.ERROR_IO_PENDING:
                self._wait(ov)
            ov.GetOverlappedResult(True)
            return bytes(ov.getbuffer())
        except BrokenPipeError:
            return b""
        except OSError as e:
            if getattr(e, "winerror", None) in (109, 232):  # ERROR_BROKEN_PIPE, ERROR_NO_DATA
                return b""
            raise

    def close(self):
        if self.h:
            self._w.CloseHandle(self.h)
            self.h = None


def _connect(path, timeout):
    if os.name == "nt" or path.startswith("\\\\.\\pipe\\"):
        return _PipeStream(path, timeout)
    s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    s.settimeout(timeout)
    s.connect(path)
    return s


class BridgeError(Exception):
    def __init__(self, err):
        self.err = err
        self.code = (err.get("data") or {}).get("fb_code", "ERROR")
        super().__init__(f"{self.code}: {err.get('message')}")


class Bridge:
    def __init__(self, path=None, timeout=120.0):
        self.path = path or discover()
        self.s = _connect(self.path, timeout)
        self.buf = b""
        self.next = 1
        self.notes = []

    def call(self, method, params=None, **kw):
        rid = self.next
        self.next += 1
        p = dict(params or {})
        p.update(kw)
        self.s.sendall((json.dumps({"jsonrpc": "2.0", "id": rid, "method": method, "params": p}) + "\n").encode())
        while True:
            while b"\n" not in self.buf:
                chunk = self.s.recv(1 << 16)
                if not chunk:
                    raise ConnectionError("bridge closed")
                self.buf += chunk
            line, self.buf = self.buf.split(b"\n", 1)
            msg = json.loads(line)
            if msg.get("id") != rid:
                self.notes.append(msg)
                continue
            if "error" in msg:
                raise BridgeError(msg["error"])
            return msg["result"]

    def close(self):
        self.s.close()


def wait_for_socket(timeout=180.0, pid=None):
    t0 = time.time()
    while time.time() - t0 < timeout:
        try:
            p = discover()
            if pid is None or p.endswith(f"/{pid}.sock") or p.endswith(f"-{pid}"):
                b = Bridge(p)
                b.call("studio.hello")
                return b
        except Exception:
            pass
        time.sleep(0.5)
    raise TimeoutError("bridge did not come up")


if __name__ == "__main__":
    b = Bridge()
    print(json.dumps(b.call(sys.argv[1], json.loads(sys.argv[2]) if len(sys.argv) > 2 else {}), indent=1))
