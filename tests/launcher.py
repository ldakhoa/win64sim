# SPDX-License-Identifier: GPL-3.0-or-later
"""Run the public CLI as a different process for each command."""
from contextlib import contextmanager
import json
import os
from pathlib import Path
import subprocess
import tempfile

APP = "org.win64sim.counter"


class Launcher:
    def __init__(self, execution, root):
        self.host = execution.host.with_name("win64sim" + execution.host.suffix)
        self.guests = execution.guests
        self.home = root
        self.env = dict(os.environ, WIN64SIM_HOME=str(root), WIN64SIM_GUESTS=str(self.guests))
        self.created = set()

    def run(self, *args, error=None):
        p = subprocess.run([self.host, *args], env=self.env, capture_output=True, timeout=30, text=True)
        if error is not None:
            if p.returncode != 74 or p.stdout or not p.stderr.startswith("win64sim: ") or error not in p.stderr:
                raise AssertionError((args, p.returncode, p.stdout, p.stderr, error))
            return None
        if p.returncode or p.stderr:
            raise AssertionError((args, p.returncode, p.stdout, p.stderr))
        return p.stdout.strip()

    def create(self, name, *flags):
        path = Path(self.run("device", "create", *flags, name))
        if not path.is_absolute() or path.parent.parent != self.home / ".win64sim":
            raise AssertionError(path)
        self.created.add(path)
        return path

    def phones(self):
        inventory = json.loads(self.run("device", "list", "--json"))
        if inventory["schema"] != 1:
            raise AssertionError(inventory)
        return inventory["phones"]

    def bundle(self, version):
        return self.guests / "Bundles" / str(version) / "Counter.app"

    def phone(self, device, *args, error=None):
        text = self.run("--phone", device, *args, error=error)
        if text is not None:
            data = json.loads(text)
            if data["schema"] != 1 or device.name != "device-a64-" + data["phone"].lower():
                raise AssertionError(data)
            return data

    def delete(self, path):
        self.run("device", "delete", path, "--stop")
        if path.exists() or path.parent.exists():
            raise AssertionError("device not removed")
        self.created.discard(path)


@contextmanager
def launcher(execution):
    with tempfile.TemporaryDirectory(prefix="Win64Sim CLI ") as tmp:
        cli = Launcher(execution, Path(tmp).resolve())
        try:
            yield cli
        finally:
            failures = []
            for path in list(cli.created):
                try:
                    cli.delete(path)
                except Exception as e:
                    failures.append(str(e))
            if failures:
                raise AssertionError(failures)


class Booking:
    """One local pipe owner. Route only using the exact generation and absolute path."""
    def __init__(self, cli, slot, seconds=90):
        self.cli = cli
        self.process = subprocess.Popen([cli.host, "lease", "fixture", slot, str(seconds)],
                                        env=cli.env, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                        stderr=subprocess.PIPE)
        self.closed = False

    def ready(self):
        # Bound the handshake even if a broken launcher never writes a line.
        import threading
        timer = threading.Timer(30, self.process.kill)
        timer.start()
        try:
            line = self.process.stdout.readline()
        finally:
            timer.cancel()
            timer.join()
        if not line:
            out, error = self.process.communicate(timeout=10)
            self.closed = True
            raise AssertionError((self.process.returncode, out, error))
        self.ticket = t = json.loads(line)
        self.path = Path(t["path"])
        self.generation = t["generation"]
        if ((t["schema"], t["event"], t["platform"], t["iosHome"], t["iosFleet"]) !=
                (1, "ready", "fixture", False, False) or not self.generation or
                not self.path.is_absolute() or t["id"] != self.path.name or
                self.path.parent.parent != self.cli.home / ".win64sim"):
            raise AssertionError("invalid fixture ticket")
        self.args = ["--lease", self.generation, "--phone", self.path]
        return self

    def call(self, *args, error=None):
        reply = self.cli.run(*self.args, *args, error=error)
        if error is None:
            result = json.loads(reply)
            if result["phone"] != self.ticket["name"] or result["schema"] != 1:
                raise AssertionError("wrong device in response")
            return result

    def image(self, name):
        reply = subprocess.run([self.cli.host, *self.args, "screenshot", "-"], env=self.cli.env,
                               capture_output=True, timeout=20, check=True)
        if reply.stderr:
            raise AssertionError(reply.stderr)
        target = self.cli.home / name
        target.write_bytes(reply.stdout)
        return decode_png(target)

    def end(self, reason="disconnected", error=None):
        if reason == "expired":
            self.process.wait(timeout=15)  # leave stdin open
        out, stderr = self.process.communicate(timeout=25)
        self.closed = True
        if error is not None:
            if self.process.returncode != 74 or error.encode() not in stderr or out:
                raise AssertionError((self.process.returncode, out, stderr))
            return
        if self.process.returncode or stderr or json.loads(out) != {
            "schema": 1, "event": "released", "generation": self.generation, "reason": reason,
        }:
            raise AssertionError((self.process.returncode, out, stderr))
        if self.path.exists() or self.path.parent.exists() or self.slot.exists():
            raise AssertionError("lease root or reservation still exists")

    @property
    def slot(self):
        return self.path.parent.parent / ("hold-" + self.ticket["name"])

    def __enter__(self):
        try:
            return self.ready()
        except Exception:
            if not self.closed:
                self.process.communicate(timeout=20)
            raise

    def __exit__(self, *exc):
        if not self.closed:
            self.end()


def refused_booking(cli, slot, expected):
    pending = Booking(cli, slot)
    try:
        pending.process.wait(timeout=20)
    except subprocess.TimeoutExpired:
        pending.process.communicate(timeout=20)
        raise AssertionError("duplicate lease admitted")
    pending.end(error=expected)


def decode_png(path):
    """Read the fixture PNG without sharing the writer's CRC or zlib code."""
    import struct
    import zlib
    png = path.read_bytes()
    if png[:8] != b"\x89PNG\r\n\x1a\n":
        raise AssertionError("bad PNG signature")
    chunks = []
    pos = 8
    while pos < len(png):
        size = struct.unpack_from(">I", png, pos)[0]
        key = png[pos+4:pos+8]
        payload = png[pos+8:pos+8+size]
        crc = struct.unpack_from(">I", png, pos+8+size)[0]
        if zlib.crc32(key + payload) != crc:
            raise AssertionError("bad PNG checksum")
        chunks.append((key, payload))
        pos += 12 + size
    if [k for k, _ in chunks] != [b"IHDR", b"IDAT", b"IEND"] or chunks[-1][1]:
        raise AssertionError("unexpected PNG chunks")
    if struct.unpack(">IIBBBBB", chunks[0][1]) != (320, 560, 8, 6, 0, 0, 0):
        raise AssertionError("unexpected PNG header")
    raw = zlib.decompress(chunks[1][1])
    if len(raw) != 1281 * 560 or any(raw[::1281]):
        raise AssertionError("unexpected PNG scanlines")
    rgba = b"".join(raw[row+1:row+1281] for row in range(0, len(raw), 1281))
    if rgba[3::4] != b"\xff" * (320 * 560):
        raise AssertionError("uninitialized alpha")
    return rgba


def observed_digit(rgba):
    # Sample each of the seven segments in the rightmost LCD position.
    points = [(240, 155), (265, 170), (265, 206), (240, 227),
              (229, 206), (229, 170), (240, 191)]
    mask = 0
    for i, (x, y) in enumerate(points):
        offset = 4 * (320 * y + x)
        color = rgba[offset:offset+4]
        if color == b"\xda\xff\x88\xff":
            mask |= 1 << i
        elif color != b"\x23\x44\x3b\xff":
            raise AssertionError((x, y, color))
    return [63, 6, 91, 79, 102, 109, 125, 7, 127, 111].index(mask)


def display(cli, d, target):
    import struct
    state = cli.phone(d, "screenshot", target)
    rgba = decode_png(target)
    data = (d / "frame.ring").read_bytes()
    header = struct.unpack_from("<4s7IQI", data)
    sig, version, slots, size, width, height, stride, pad, sequence, index = header
    if (sig, version, slots, size, width, height, stride, pad) != (b"SFBR", 3, 3, 716800, 320, 560, 1280, 0):
        raise AssertionError(header)
    if len(data) != 4096 + slots * size or index != sequence % 3 or state["sequence"] != sequence:
        raise AssertionError((state, header))
    meta = struct.unpack_from("<QQ4I", data, 64 + 32 * index)
    if meta != (sequence, meta[1], width, height, stride, 0) or not meta[1]:
        raise AssertionError(meta)
    if struct.unpack_from("<Q", data, 264)[0] != state["pid"]:
        raise AssertionError("wrong producer")
    start = 4096 + index * size
    bgra = data[start:start+size]
    for target_channel, source in enumerate([2, 1, 0, 3]):
        if rgba[target_channel::4] != bgra[source::4]:
            raise AssertionError("PNG differs from ring pixels")
    return rgba


def home_reply(rgba):
    """Decode the eight hex digits from the actual PNG, independently of AX."""
    shapes = [
        (14, 17, 19, 21, 25, 17, 14), (4, 12, 4, 4, 4, 4, 14), (14, 17, 1, 2, 4, 8, 31),
        (30, 1, 1, 14, 1, 1, 30), (2, 6, 10, 18, 31, 2, 2), (31, 16, 16, 30, 1, 1, 30),
        (14, 16, 16, 30, 17, 17, 14), (31, 1, 2, 4, 8, 8, 8), (14, 17, 17, 14, 17, 17, 14),
        (14, 17, 17, 15, 1, 1, 14), (14, 17, 17, 31, 17, 17, 17), (30, 17, 17, 30, 17, 17, 30),
        (15, 16, 16, 16, 16, 16, 15), (30, 17, 17, 17, 17, 17, 30), (31, 16, 16, 30, 16, 16, 31),
        (31, 16, 16, 30, 16, 16, 16),
    ]
    digits = ""
    for i in range(8):
        rows = []
        for y in range(358, 379, 3):
            n = 0
            for x in range(128 + 19*i, 143 + 19*i, 3):
                pos = (y * 320 + x) * 4
                color = rgba[pos:pos+4]
                if color not in (b"\x21\x24\x25\xff", b"\xee\xec\xdf\xff"):
                    raise AssertionError((x, y, color))
                n = 2 * n + (color[0] == 0x21)
            rows.append(n)
        digits += format(shapes.index(tuple(rows)), "X")
    return digits


def viewer_status(cli, d, proc, sequence):
    import time
    deadline = time.monotonic() + 12
    last = None
    while time.monotonic() < deadline:
        if proc.poll() is not None:
            raise AssertionError((proc.returncode, proc.communicate()))
        try:
            status = cli.phone(d, "view", "status", "--json")
            if status["process"] != proc.pid:
                raise AssertionError("wrong window owner")
            if status["sequence"] == sequence:
                return status
            last = status
        except AssertionError as error:
            if "viewer unavailable" not in str(error):
                raise
            last = str(error)
        time.sleep(0.03)
    raise AssertionError(last)


def post_to_viewer(status, proc, message, point=0, key=None):
    """Address only the owned HWND, with no desktop input or focus changes."""
    import ctypes as ct
    from ctypes import wintypes as wt
    ui = ct.WinDLL("user32", use_last_error=True)
    owner = ui.GetWindowThreadProcessId
    owner.argtypes = [wt.HWND, ct.POINTER(wt.DWORD)]
    owner.restype = wt.DWORD
    ui.IsWindowVisible.argtypes = [wt.HWND]
    post = ui.PostMessageW
    post.argtypes = [wt.HWND, wt.UINT, wt.WPARAM, wt.LPARAM]
    post.restype = wt.BOOL
    pid = wt.DWORD()
    hwnd = status["window"]
    if (not owner(hwnd, ct.byref(pid)) or pid.value != proc.pid or proc.poll() is not None
            or ui.IsWindowVisible(hwnd)):
        raise AssertionError("test requires its own hidden Win32 viewer")
    if not post(hwnd, message, int(message == 0x201) if key is None else key, point):
        raise ct.WinError(ct.get_last_error())


@contextmanager
def viewer(cli, d):
    proc = subprocess.Popen([cli.host, "--phone", d, "view", "--hidden"],
                            env=cli.env, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    try:
        status = viewer_status(cli, d, proc, 1)
        yield proc, status
        post_to_viewer(status, proc, 0x10)
        output = proc.communicate(timeout=10)
        if proc.returncode or output != (b"", b""):
            raise AssertionError((proc.returncode, output))
    finally:
        if proc.poll() is None:
            proc.terminate()
        proc.communicate(timeout=5)


def verify_idle(execution):
    """Cross the old 30 second transport deadline on two live devices."""
    import time
    from prefix import running
    with launcher(execution) as cli:
        quiet = cli.create("Standby")
        busy = cli.create("Foreground")
        manager = cli.phone(quiet, "start")
        cli.phone(busy, "start")
        cli.phone(busy, "install", cli.bundle(1))
        app = cli.phone(busy, "launch", APP)
        time.sleep(32)
        for device, state in [(quiet, manager), (busy, app)]:
            observed = cli.phone(device, "status", "--json")
            if observed != state or not running(state["manager"]):
                raise AssertionError((state, observed))
        if not running(app["pid"]) or cli.phone(busy, "tap", "109,343")["sequence"] != 2:
            raise AssertionError("app failed to resume")
        if observed_digit(display(cli, busy, cli.home / "awake.png")) != 1:
            raise AssertionError("incorrect frame after standby")
        print("Idle manager and app resumed after 32 seconds", flush=True)


if __name__ == "__main__":
    import sys
    from types import SimpleNamespace
    verify_idle(SimpleNamespace(host=Path(sys.argv[1]).resolve(), guests=Path(sys.argv[2]).resolve()))
