#!/usr/bin/env python3
"""Run a heavy pipeline step (scan wrap / bake / photo build) under a hard memory cap, on Linux and Windows.

Why: on a machine with little RAM, a step that outgrows memory pushes the whole OS into swap and freezes the desktop
(and the editor that started it). Capped, only the step fails.

    Linux:   delegates to pipeline/safe_run.sh (systemd-run scope: MemoryMax, no swap, nice/ionice). Without
             systemd-run, falls back to RLIMIT_AS, which caps the step's address space.
    Windows: a Job Object with JOB_OBJECT_LIMIT_PROCESS_MEMORY (commit cap per process, children included),
             BELOW_NORMAL priority class and KILL_ON_JOB_CLOSE (the step dies with this wrapper).

Both refuse to start when free memory is below cap + 800 MB (exit 75), and report a step that hit its cap as
exit 137, so callers (photo_to_character.py) handle both platforms the same way.

usage: FB_MEM_MAX=2600M python pipeline/safe_run.py <program> [args...]
"""
from __future__ import annotations

import os
import subprocess
import sys
from pathlib import Path

EXIT_NO_MEMORY = 75
EXIT_CAPPED = 137
HEADROOM_MB = 800


def parse_size(s: str) -> int:
    s = s.strip().upper()
    mult = {"K": 1 << 10, "M": 1 << 20, "G": 1 << 30}.get(s[-1:], 1)
    return int(float(s[:-1] if s[-1:] in "KMG" else s) * mult)


def thread_env() -> dict:
    # the numerical contract's thread count (numerics.py, default 2: keeps the editor and the IDE responsive)
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import numerics
    return numerics.child_env()


def run_windows(cmd: list[str], cap: int) -> int:
    import ctypes
    from ctypes import wintypes as wt

    k32 = ctypes.WinDLL("kernel32", use_last_error=True)

    class MEMORYSTATUSEX(ctypes.Structure):
        _fields_ = [("dwLength", wt.DWORD), ("dwMemoryLoad", wt.DWORD), ("ullTotalPhys", ctypes.c_ulonglong),
                    ("ullAvailPhys", ctypes.c_ulonglong), ("ullTotalPageFile", ctypes.c_ulonglong),
                    ("ullAvailPageFile", ctypes.c_ulonglong), ("ullTotalVirtual", ctypes.c_ulonglong),
                    ("ullAvailVirtual", ctypes.c_ulonglong), ("ullAvailExtendedVirtual", ctypes.c_ulonglong)]

    ms = MEMORYSTATUSEX(dwLength=ctypes.sizeof(MEMORYSTATUSEX))
    k32.GlobalMemoryStatusEx(ctypes.byref(ms))
    avail_mb, need_mb = ms.ullAvailPhys >> 20, cap >> 20
    if avail_mb < need_mb + HEADROOM_MB:
        print(f"[safe_run] only {avail_mb} MB available, need {need_mb} MB + {HEADROOM_MB} MB headroom: "
              "close the app / other jobs first", file=sys.stderr)
        return EXIT_NO_MEMORY

    class BASIC(ctypes.Structure):
        _fields_ = [("PerProcessUserTimeLimit", ctypes.c_longlong), ("PerJobUserTimeLimit", ctypes.c_longlong),
                    ("LimitFlags", wt.DWORD), ("MinimumWorkingSetSize", ctypes.c_size_t),
                    ("MaximumWorkingSetSize", ctypes.c_size_t), ("ActiveProcessLimit", wt.DWORD),
                    ("Affinity", ctypes.c_size_t), ("PriorityClass", wt.DWORD), ("SchedulingClass", wt.DWORD)]

    class IO(ctypes.Structure):
        _fields_ = [(n, ctypes.c_ulonglong) for n in ("r", "w", "o", "rb", "wb", "ob")]

    class EXT(ctypes.Structure):
        _fields_ = [("Basic", BASIC), ("Io", IO), ("ProcessMemoryLimit", ctypes.c_size_t),
                    ("JobMemoryLimit", ctypes.c_size_t), ("PeakProcessMemoryUsed", ctypes.c_size_t),
                    ("PeakJobMemoryUsed", ctypes.c_size_t)]

    JOB_OBJECT_LIMIT_PRIORITY_CLASS = 0x20
    JOB_OBJECT_LIMIT_PROCESS_MEMORY = 0x100
    JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE = 0x2000
    BELOW_NORMAL_PRIORITY_CLASS = 0x4000
    JobObjectExtendedLimitInformation = 9
    CREATE_SUSPENDED = 0x4

    k32.CreateJobObjectW.restype = wt.HANDLE
    job = k32.CreateJobObjectW(None, None)
    if not job:
        raise OSError(ctypes.get_last_error(), "CreateJobObject")
    info = EXT()
    info.Basic.LimitFlags = JOB_OBJECT_LIMIT_PROCESS_MEMORY | JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_PRIORITY_CLASS
    info.Basic.PriorityClass = BELOW_NORMAL_PRIORITY_CLASS
    info.ProcessMemoryLimit = cap
    if not k32.SetInformationJobObject(wt.HANDLE(job), JobObjectExtendedLimitInformation, ctypes.byref(info), ctypes.sizeof(info)):
        raise OSError(ctypes.get_last_error(), "SetInformationJobObject")

    # The job posts JOB_OBJECT_MSG_PROCESS_MEMORY_LIMIT to this port when a process hits the cap: the exact signal
    # (peak commit cannot show it, because the refused allocation was never committed).
    class PORT(ctypes.Structure):
        _fields_ = [("CompletionKey", ctypes.c_void_p), ("CompletionPort", wt.HANDLE)]

    JobObjectAssociateCompletionPortInformation = 7
    JOB_OBJECT_MSG_PROCESS_MEMORY_LIMIT = 9
    k32.CreateIoCompletionPort.restype = wt.HANDLE
    port = k32.CreateIoCompletionPort(wt.HANDLE(-1), None, 0, 1)
    assoc = PORT(None, port)
    k32.SetInformationJobObject(wt.HANDLE(job), JobObjectAssociateCompletionPortInformation, ctypes.byref(assoc), ctypes.sizeof(assoc))

    # Start suspended so the step (and anything it starts) is inside the job before it runs a single instruction.
    p = subprocess.Popen(cmd, env=thread_env(), creationflags=CREATE_SUSPENDED)
    if not k32.AssignProcessToJobObject(wt.HANDLE(job), wt.HANDLE(int(p._handle))):
        p.kill()
        raise OSError(ctypes.get_last_error(), "AssignProcessToJobObject")
    ctypes.WinDLL("ntdll").NtResumeProcess(wt.HANDLE(int(p._handle)))
    rc = p.wait()

    capped = False
    msg, key, ov = wt.DWORD(), ctypes.c_size_t(), ctypes.c_void_p()
    while port and k32.GetQueuedCompletionStatus(wt.HANDLE(port), ctypes.byref(msg), ctypes.byref(key), ctypes.byref(ov), 0):
        capped |= msg.value == JOB_OBJECT_MSG_PROCESS_MEMORY_LIMIT
    if port:
        k32.CloseHandle(wt.HANDLE(port))
    k32.CloseHandle(wt.HANDLE(job))
    # Windows does not kill a process at its commit cap; its allocations fail instead (MemoryError / crash).
    # Report that as the cap, like the Linux OOM kill, so callers see one outcome.
    if rc != 0 and capped:
        print(f"[safe_run] step hit its {cap >> 20} MB memory cap", file=sys.stderr)
        return EXIT_CAPPED
    return rc


def run_posix(cmd: list[str], cap: int) -> int:
    import shutil
    sh = Path(__file__).with_name("safe_run.sh")
    if sh.exists() and shutil.which("systemd-run"):
        return subprocess.run([str(sh), *cmd], check=False).returncode
    import resource  # no systemd: cap the address space (coarser, but still a hard limit)

    def limit():
        resource.setrlimit(resource.RLIMIT_AS, (cap, cap))
        os.nice(15)

    return subprocess.run(cmd, env=thread_env(), preexec_fn=limit, check=False).returncode


def main(argv: list[str]) -> int:
    if not argv:
        print(__doc__, file=sys.stderr)
        return 2
    cap = parse_size(os.environ.get("FB_MEM_MAX", "2600M"))
    import shutil
    prog = shutil.which(argv[0]) or argv[0]  # CreateProcess does not search relative paths with '/'
    argv = [os.path.abspath(prog) if os.path.exists(prog) else prog, *argv[1:]]
    return run_windows(argv, cap) if os.name == "nt" else run_posix(argv, cap)


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
