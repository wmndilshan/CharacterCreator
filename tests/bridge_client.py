#!/usr/bin/env python3
"""minimal client for the FaceBuilder automation bridge (fb-automation/1, newline-delimited JSON-RPC 2.0 over a
Unix domain socket). Used by the native bridge tests; the AI agent has its own TypeScript client (ai-agent/src/bridge).

    python3 tests/bridge_client.py studio.hello
    python3 tests/bridge_client.py studio.get_ui_tree '{"panel": "Assistant"}'
"""
import json
import os
import socket
import sys
import time


def discover():
    rt = os.environ.get("XDG_RUNTIME_DIR")
    d = os.path.join(rt, "character-creator") if rt else f"/tmp/character-creator-{os.getuid()}"
    with open(os.path.join(d, "current.json")) as f:
        return json.load(f)["socket"]


class BridgeError(Exception):
    def __init__(self, err):
        self.err = err
        self.code = (err.get("data") or {}).get("fb_code", "ERROR")
        super().__init__(f"{self.code}: {err.get('message')}")


class Bridge:
    def __init__(self, path=None, timeout=120.0):
        self.path = path or discover()
        self.s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.s.settimeout(timeout)
        self.s.connect(self.path)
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
            if os.path.exists(p) and (pid is None or p.endswith(f"/{pid}.sock")):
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
