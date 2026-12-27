# SPDX-License-Identifier: GPL-3.0-or-later
"""Observe the native supervisor. No message or reply data crosses this API."""
from contextlib import contextmanager, ExitStack
import os
from pathlib import Path
import queue
import re
import struct
import subprocess
import sys
import tempfile
import threading
import time


def server_for(host):
    return host.with_name("win64sim-server" + host.suffix)


def running(pid):
    if os.name == "nt":
        import ctypes as ct
        from ctypes import wintypes as wt

        kernel = ct.WinDLL("kernel32", use_last_error=True)
        kernel.OpenProcess.argtypes = [wt.DWORD, wt.BOOL, wt.DWORD]
        kernel.OpenProcess.restype = wt.HANDLE
        kernel.WaitForSingleObject.argtypes = [wt.HANDLE, wt.DWORD]
        kernel.WaitForSingleObject.restype = wt.DWORD
        kernel.CloseHandle.argtypes = [wt.HANDLE]
        handle = kernel.OpenProcess(0x00100000, False, pid)  # SYNCHRONIZE only
        if not handle:
            if ct.get_last_error() == 87:  # PID already released
                return False
            raise ct.WinError(ct.get_last_error())
        try:
            result = kernel.WaitForSingleObject(handle, 0)
            if result not in (0, 258):
                raise ct.WinError(ct.get_last_error())
            return result == 258
        finally:
            kernel.CloseHandle(handle)
    if sys.platform == "darwin":
        # macOS has no /proc. A signal of zero only checks for the PID.
        try:
            os.kill(pid, 0)
        except ProcessLookupError:
            return False
        return True
    try:
        # A terminated Linux orphan may be waiting for init to reap it.
        state = Path(f"/proc/{pid}/stat").read_text().rsplit(")", 1)[1].split()[0]
        return state not in ("Z", "X")
    except (FileNotFoundError, ProcessLookupError):
        # Linux can reap the process before stat opens (ENOENT) or
        # between open and read (ESRCH). Other errors must propagate.
        return False


class Prefix:
    def __init__(self, process, page):
        self.process, self.page = process, page
        self.events = []
        self.pids = []
        self.lines = queue.Queue()
        self.reader = threading.Thread(target=self.read_events, daemon=True)
        self.reader.start()

    def read_events(self):
        for line in self.process.stdout:
            self.lines.put(line.strip())
        self.lines.put(None)

    def record(self, line):
        if line.startswith("start "):
            slot = len(self.pids)
            match = re.fullmatch(rf"start {slot} ([1-9]\d*) 0", line)
            if not match:
                raise AssertionError(f"unexpected startup event {line!r}")
            self.pids.append(int(match.group(1)))
        self.events.append(line)

    def take(self, timeout=12):
        try:
            line = self.lines.get(timeout=timeout)
        except queue.Empty as e:
            raise AssertionError(f"timeout waiting for event after {self.events!r}") from e
        if line is None:
            self.process.wait(timeout=5)
            raise AssertionError(f"early exit after {self.events!r}, {self.process.stderr.read()!r}")
        self.record(line)
        return line

    def wait_for(self, *events):
        deadline = time.monotonic() + 12
        while not set(events).issubset(self.events):
            self.take(max(0, deadline - time.monotonic()))

    def command(self, text, *, newline=None):
        if newline is None:
            # Exercise the platform's native text stream (CRLF on Windows).
            self.process.stdin.write(text + "\n")
        else:
            self.process.stdin.buffer.write(text.encode("ascii") + newline)
        self.process.stdin.flush()

    def assert_stopped(self):
        deadline = time.monotonic() + 5
        for pid in self.pids:
            while running(pid):
                if time.monotonic() >= deadline:
                    raise AssertionError(f"guest host {pid} outlived its supervisor")
                time.sleep(0.02)

    def finish(self, exits, calls, page, notifications=0, fault=None):
        status = self.process.wait(timeout=15)
        self.reader.join(timeout=5)
        if self.reader.is_alive():
            raise AssertionError("supervisor event stream still open")
        while True:
            line = self.lines.get_nowait()
            if line is None:
                break
            self.record(line)
        self.assert_stopped()
        if len(self.pids) != len(exits):
            raise AssertionError((self.events, exits))
        trace = self.process.stderr.read()
        observed = sorted(line for line in self.events if line.startswith("exit "))
        slots = exits if isinstance(exits, dict) else dict(enumerate(exits))
        expected = sorted(f"exit {i} {code} {rpc}" for i, (code, rpc) in slots.items())
        if status != int(any(code for code, _ in slots.values())) or observed != expected:
            raise AssertionError((status, self.events, trace, expected))
        if self.events[-2:-1] != ["mappings=0 backings=0"]:
            raise AssertionError(self.events)
        if self.events[-1] != f"tasks=0 ports=0 names=0 queued=0 notifications={notifications}":
            raise AssertionError(self.events)
        stats = []
        if fault is not None and trace.splitlines() != [f"arm64jit: {fault}"]:
            raise AssertionError(trace)
        for line in trace.splitlines() if fault is None else ():
            m = re.fullmatch(r"arm64jit: blocks=[1-9]\d* code_bytes=[1-9]\d* interpreted=0 syscalls=(\d+)", line)
            if not m:
                raise AssertionError(trace)
            stats.append(int(m.group(1)))
        if sorted(stats) != sorted(calls):
            raise AssertionError((trace, calls))
        words = struct.unpack_from("<4I", self.page.read_bytes())
        if words != page:
            raise AssertionError((words, page, self.events))
        report = f"guest syscalls {sorted(stats)}" if fault is None else fault
        print(f"exits {observed}, {report}, page {words}, {self.events[-2]}, {self.events[-1]}", flush=True)

    def close(self):
        if self.process.poll() is None:
            self.process.kill()
        self.process.wait(timeout=5)
        self.assert_stopped()
        self.reader.join(timeout=5)


@contextmanager
def prefix(host, guests, seed, *images, control=False, bootstrap=False, domain=False):
    with ExitStack() as stack:
        root = Path(stack.enter_context(tempfile.TemporaryDirectory(prefix="win64sim test ")))
        page = root / "shared page"
        page.write_bytes(struct.pack("<I", seed) + bytes(16384 - 4))
        cmd = [server_for(host)]
        if control:
            cmd.append("--control")
        if bootstrap:
            cmd.append("--bootstrap")
        if domain:
            cmd.append("--domain")
        cmd.extend([page, host, *(guests / f"{image}.macho" for image in images)])
        process = stack.enter_context(subprocess.Popen(
            cmd, stdin=subprocess.PIPE if control else subprocess.DEVNULL, stdout=subprocess.PIPE,
            stderr=subprocess.PIPE, text=True, encoding="ascii", errors="replace", close_fds=True))
        group = Prefix(process, page)
        stack.callback(group.close)
        # In domain mode further starts depend on the manager's handshake
        # and queue readiness. Record them when observed, including restarts.
        for i in range(1 if domain else len(images)):
            if not group.take().startswith(f"start {i} "):
                raise AssertionError(f"unexpected startup sequence {group.events!r}")
        yield group


# Device jobs have fixed task slots so their audit identity is independent
# of startup order. A second generation may leave gaps in the numeric IDs.
class DevicePrefix(Prefix):
    def __init__(self, process, page):
        self.by_slot = {}
        super().__init__(process, page)

    def record(self, line):
        if line.startswith("start "):
            match = re.fullmatch(r"start ([0-5]) ([1-9]\d*) 0", line)
            if not match:
                raise AssertionError(line)
            slot, pid = map(int, match.groups())
            if slot in self.by_slot:
                raise AssertionError(line)
            self.by_slot[slot] = pid
            self.pids.append(pid)
        self.events.append(line)


@contextmanager
def device_prefix(host, guests, seed):
    with ExitStack() as stack:
        root = Path(stack.enter_context(tempfile.TemporaryDirectory(prefix="win64sim device ")))
        page = root / "service.page"
        page.write_bytes(struct.pack("<I", seed) + bytes(16384 - 4))
        process = stack.enter_context(subprocess.Popen(
            [server_for(host), "--control", "--device", root, host, guests], stdin=subprocess.PIPE,
            stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, encoding="ascii",
            errors="replace", close_fds=True))
        group = DevicePrefix(process, page)
        stack.callback(group.close)
        if not group.take().startswith("start 0 "):
            raise AssertionError(group.events)
        yield group
