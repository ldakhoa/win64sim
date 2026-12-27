# SPDX-License-Identifier: GPL-3.0-or-later
"""Black-box checks for native arm64host and its ARM64 guest ABI."""
import argparse
from contextlib import ExitStack, contextmanager
import hashlib
import json
from pathlib import Path
import platform
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest

from launcher import Booking, refused_booking
from launcher import APP, display, home_reply, launcher, observed_digit, post_to_viewer, viewer, viewer_status
from prefix import device_prefix, prefix, running, server_for


DYNAMIC_FILES = {"usr/lib/dyld_sim", "linked.macho", "readonly.macho", "dynjob.macho",
                 "libcalc.dylib", "libleaf.dylib", "alternate/libleaf.dylib"}
STARTUP_FILES = {"startup.macho", "startjob.macho", "early.macho", "Modules/libtop.dylib",
                 "Modules/Parts/libmiddle.dylib", "Shared/libmiddle.dylib", "Shared/libbase.dylib",
                 "alternate/libbase.dylib", "Optional/liboption.dylib"}
KERNEL = "usr/lib/system/libsystem_kernel.dylib"
RUNTIME_FILES = {"runtime.macho", "runtimejob.macho", "guestvm.macho", "vmreadonly.macho",
                 "vmreleased.macho", "inforeadonly.macho", "badthunk.macho", KERNEL, "alternate/dyld_sim",
                 "Runtime/full/usr/lib/dyld_sim", "Runtime/gap/usr/lib/dyld_sim",
                 "Runtime/full/console.macho", "Runtime/full/libleaf.dylib", "Runtime/full/libcalc.dylib",
                 "Runtime/full/launch.macho", "Runtime/full/home.macho", "Runtime/full/echo.macho",
                 "Runtime/full/scale.macho", "Runtime/full/" + KERNEL}


PTHREAD = "usr/lib/system/libsystem_pthread.dylib"
PLATFORM = "usr/lib/system/libsystem_platform.dylib"
THREAD_FILES = {"identity.macho", "tsdreadonly.macho", "keysite.macho", "badmove.macho",
                "badfill.macho", "concurrent.macho", "threadrpc.macho", "threadfault.macho",
                PLATFORM, PTHREAD}


CACHE = "System/Library/Caches/com.apple.dyld/dyld_sim_shared_cache_arm64"
ALT_CACHE = "alternate/dyld_sim_shared_cache_arm64"
BUNDLE_FILES = {f"Bundles/{v}/Counter.app/{f}" for v in (1, 2) for f in ("Info.plist", "Counter")}
CACHE_FILES = {"Cached/" + CACHE, "Cached/usr/lib/dyld_sim", "Cached/cachemain.macho", ALT_CACHE}


EXPECTED_GUESTS = {"hello.macho", "abi.macho", "loop.macho", "unknown.macho",
                   "sender.macho", "receiver.macho", "weighted.macho", "rights.macho",
                   "request.macho", "responder.macho", "park.macho", "pressure.macho",
                   "mapping.macho", "combined.macho", "malformed.macho", "fault.macho",
                   "consumer.macho", "service.macho", "manager.macho", "job.macho",
                   "lookup.macho", "notify.macho", "devicemanager.macho", "deviceclient.macho",
                   "echojob.macho", "scalejob.macho"}
EXPECTED_GUESTS |= DYNAMIC_FILES | STARTUP_FILES | RUNTIME_FILES | THREAD_FILES | CACHE_FILES | BUNDLE_FILES


@contextmanager
def cache_tree(guests):
    with tempfile.TemporaryDirectory(prefix="win64sim cache ") as temp:
        root = Path(temp)
        for name in [CACHE, "usr/lib/dyld_sim", "cachemain.macho"]:
            path = root / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes((guests / "Cached" / name).read_bytes())
        yield root / "cachemain.macho", root / CACHE


@contextmanager
def thread_tree(guests):
    with tempfile.TemporaryDirectory(prefix="win64sim threads ") as temp:
        root = Path(temp)
        for name in [KERNEL, PLATFORM, PTHREAD, "identity.macho", "usr/lib/dyld_sim"]:
            path = root / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes((guests / name).read_bytes())
        yield root


def commands(data):
    pos = 32
    for _ in range(struct.unpack_from("<I", data, 16)[0]):
        op, size = struct.unpack_from("<II", data, pos)
        yield op, pos
        pos += size


def command(data, wanted):
    for op, pos in commands(data):
        if op == wanted:
            return pos
    raise AssertionError(f"expected Mach-O command {wanted:#x}")


def section(data, name):
    for op, pos in commands(data):
        if op == 0x19:
            for i in range(field(data, pos + 64)):
                sec = pos + 72 + i * 80
                if data[sec:sec + 16].rstrip(b"\0") == name:
                    return sec
    raise AssertionError(f"expected Mach-O section {name!r}")


def imports(data):
    chains = field(data, command(data, 0x80000034) + 8)
    table = chains + field(data, chains + 8)
    strings = chains + field(data, chains + 12)
    for pos in range(table, table + 4 * field(data, chains + 16), 4):
        name = strings + (field(data, pos) >> 9)
        yield data[name:data.index(0, name)], pos


def set_runpath(data, index, name):
    command_pos = [p for op, p in commands(data) if op == 0x8000001c][index]
    pos = command_pos + field(data, command_pos + 8)
    size = command_pos + field(data, command_pos + 4) - pos
    if len(name) >= size:
        raise AssertionError("runpath will not fit")
    return patched(data, pos, name, f"<{size}s")


def field(data, pos):
    return struct.unpack_from("<I", data, pos)[0]


def patched(data, pos, value, fmt="<I"):
    result = bytearray(data)
    struct.pack_into(fmt, result, pos, value)
    return result


@contextmanager
def dynamic_tree(guests, *, startup=False):
    # Never edit an input in the verified artifact.
    with tempfile.TemporaryDirectory(prefix="win64sim dylib ") as temp:
        root = Path(temp)
        files = (STARTUP_FILES | {"usr/lib/dyld_sim"} if startup else
                 {"linked.macho", "usr/lib/dyld_sim", "libcalc.dylib", "libleaf.dylib"})
        for name in files:
            path = root / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes((guests / name).read_bytes())
        yield root


@contextmanager
def runtime_tree(guests):
    with dynamic_tree(guests) as root:
        for name in [KERNEL, "runtime.macho", "guestvm.macho"]:
            path = root / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes((guests / name).read_bytes())
        yield root


def windows_native_machine():
    # Emulated programs can report x64 even when the OS is ARM64.
    import ctypes as ct
    from ctypes import wintypes as wt

    kernel = ct.WinDLL("kernel32", use_last_error=True)
    kernel.GetCurrentProcess.restype = wt.HANDLE
    query = kernel.IsWow64Process2
    query.argtypes = [wt.HANDLE, ct.POINTER(wt.USHORT), ct.POINTER(wt.USHORT)]
    query.restype = wt.BOOL
    process, native = wt.USHORT(), wt.USHORT()
    if not query(kernel.GetCurrentProcess(), ct.byref(process), ct.byref(native)):
        raise ct.WinError(ct.get_last_error())
    return native.value


class Execution(unittest.TestCase):
    def invoke(self, image, status, output=b""):
        p = subprocess.run([self.host, image], timeout=10, capture_output=True)
        self.assertEqual(p.returncode, status, (image.name, p.stdout, p.stderr))
        self.assertEqual(p.stdout, output)
        return p.stderr.decode("ascii").strip()

    def translated(self, image, status, output, calls):
        trace = self.invoke(self.guests / image, status, output)
        self.assertRegex(trace, rf"^arm64jit: blocks=[1-9]\d* code_bytes=[1-9]\d* interpreted=0 syscalls={calls}$")
        print(f"{image}: {trace}, stdout={output!r}, exit={status}", flush=True)

    def test_host_architecture(self):
        if self.windows_on_arm:
            self.assertEqual(sys.platform, "win32", "--windows-on-arm requires Windows")
        else:
            self.assertIn(platform.machine().lower(), ["amd64", "x86_64"],
                          "Expected native x64. On Windows on Arm use --windows-on-arm.")
        if sys.platform == "win32":
            # The OS target changes. All host binaries must always be x64 PE.
            if self.windows_on_arm:
                self.assertEqual(windows_native_machine(), 0xaa64, "Expected Windows on Arm")
            else:
                self.assertEqual(windows_native_machine(), 0x8664, "Expected native Windows x64")
            for binary in [self.host, server_for(self.host), self.host.parent / "libarm64jit.dll",
                           self.host.parent / "win64sim.exe"]:
                data = binary.read_bytes()
                self.assertEqual(data[:2], b"MZ")
                off, = struct.unpack_from("<I", data, 60)
                self.assertEqual(data[off:off+6], b"PE\0\0\x64\x86")
                self.assertNotIn(b"msys-2.0.dll", data.lower())
        else:
            self.assertEqual(sys.platform, "linux")
            for binary in [self.host, server_for(self.host), self.host.parent / "libarm64jit.so"]:
                data = binary.read_bytes()
                self.assertEqual(data[:5], b"\x7fELF\x02")
                self.assertEqual(data[18:20], b"\x3e\x00")
        if self.windows_on_arm:
            print("Windows ARM64 with emulated x64 host and JIT", flush=True)
        else:
            print(f"native {platform.system()} {platform.machine()}", flush=True)

    def test_hello(self):
        self.translated("hello.macho", 23, b"Win64Sim ARM64 OK\n", 2)

    def test_compiled_c(self):
        self.translated("weighted.macho", 42, b"", 0)

    def test_errors_and_return_stub(self):
        self.translated("abi.macho", 0, b"", 3)

    def test_unknown_trap(self):
        self.assertEqual(self.invoke(self.guests / "unknown.macho", 70), "arm64jit: unsupported SVC")

    def test_bounded_execution(self):
        self.assertRegex(self.invoke(self.guests / "loop.macho", 70),
                         r"^arm64jit: guest tick limit at pc=0x1[0-9a-f]{8} syscalls=0$")

    def test_mach_roundtrip(self):
        with prefix(self.host, self.guests, 23, "sender", "receiver") as pair:
            pair.finish([(0, 6), (0, 5)], [3, 2], (23, 28, 35, 0))

    def test_mach_rights_and_timeouts(self):
        with prefix(self.host, self.guests, 419, "rights") as group:
            group.finish([(0, 31)], [31], (419, 0x303, 0, 0))

    def test_full_pool_preserves_send_once_notification(self):
        with prefix(self.host, self.guests, 71, "pressure") as group:
            group.finish([(0, 316)], [313], (71, 255, 71, 0), notifications=1)

    def test_memory_entry_reshare(self):
        with prefix(self.host, self.guests, 105, "mapping") as group:
            group.finish([(0, 40)], [37], (105, 108, 118, 111))

    def test_combined_map_and_physical_copy(self):
        with prefix(self.host, self.guests, 51, "combined") as group:
            group.finish([(0, 15)], [12], (51, 60, 64, 0))

    def test_invalid_descriptors_preserve_rights(self):
        with prefix(self.host, self.guests, 36, "malformed") as group:
            # Four invalid guest spans or descriptors fail before RPC.
            group.finish([(0, 11)], [12], (36, 0x30000, 0, 0))

    def test_memory_access_faults(self):
        for seed, access, calls in [(1, "read", 6), (2, "write", 8), (3, "write", 5)]:
            with self.subTest(seed=seed), prefix(self.host, self.guests, seed, "fault") as group:
                group.finish([(70, calls)], [], (seed, 0, 0, 0),
                             fault=f"guest {access} outside mapped data")

    def test_bootstrap_memory_transfer(self):
        with prefix(self.host, self.guests, 105, "service", "consumer", bootstrap=True) as group:
            group.finish([(0, 19), (0, 21)], [16, 18], (105, 115, 150, 128))

    def test_queued_entry_survives_owner_exit(self):
        # Keep two namespaces with identical guest addresses and names live.
        # The first importer cannot dequeue until its exporter is gone.
        with prefix(self.host, self.guests, 65577, "service", "consumer",
                    control=True, bootstrap=True) as a, \
             prefix(self.host, self.guests, 213, "service", "consumer", bootstrap=True) as b:
            a.wait_for("wait 0 259 9", "wait 1 771 19")
            a.command("stop 1")
            a.wait_for("exit 1 137 19")
            b.finish([(0, 19), (0, 21)], [16, 18], (213, 223, 258, 236))
            a.command("interrupt 0")
            a.finish([(0, 18), (137, 19)], [15], (65577, 65587, 65622, 0))

    def assert_domain(self, group, jobs):
        events = group.events
        self.assertEqual(events.count("simhost 708 808"), 1)
        starts = [i for i, line in enumerate(events) if line.startswith("start ")]
        self.assertEqual(len(starts), jobs + 2)
        self.assertLess(starts[0], events.index("simhost 708 808"))
        self.assertLess(events.index("simhost 708 808"), starts[1])
        if jobs == 2:
            first_exit = next(i for i, line in enumerate(events) if line.startswith("exit 2 "))
            self.assertLess(starts[2], first_exit)
            self.assertLess(first_exit, starts[3])
        self.assertTrue(events[-3].startswith("exit 0 0 "))

    def test_notification_requests_and_cancellation(self):
        with prefix(self.host, self.guests, 45, "notify") as group:
            group.finish([(0, 28)], [26], (45, 71, 72, 65), notifications=4)

    def test_lookup_does_not_launch_job(self):
        with prefix(self.host, self.guests, 131125, "manager", "lookup", "job", domain=True) as group:
            group.finish([(0, 34), (0, 18)], [31, 15], (131125, 0, 0, 0), notifications=1)
            self.assert_domain(group, 0)

    def test_service_restart_keeps_queued_request(self):
        with prefix(self.host, self.guests, 53, "manager", "lookup", "job", domain=True) as group:
            group.finish([(0, 66), (0, 37), (0, 17), (0, 17)], [63, 34, 14, 14],
                         (53, 2, 66, 95), notifications=5)
            self.assert_domain(group, 2)

    def test_service_crash_isolated_from_other_domain(self):
        images = ("manager", "lookup", "job")
        with prefix(self.host, self.guests, 65579, *images, domain=True, control=True) as a, \
             prefix(self.host, self.guests, 65589, *images, domain=True, control=True) as b:
            for group in (a, b):
                # The job waits for a release and its client waits for a dead
                # name. Their second request is already in the service queue.
                group.wait_for("wait 2 1795 16", "wait 1 2051 26")
                self.assertEqual(len(group.pids), 3)
            self.assertTrue(set(a.pids).isdisjoint(b.pids))
            a.process.kill()
            self.assertNotEqual(a.process.wait(timeout=5), 0)
            a.assert_stopped()
            self.assertIsNone(b.process.poll())
            self.assertTrue(all(running(pid) for pid in b.pids))
            b.command("stop 2")
            b.finish([(0, 66), (0, 36), (137, 16), (0, 17)], [63, 33, 14],
                     (65589, 2, 65602, 65631), notifications=5)
            self.assert_domain(b, 2)

    def test_wrong_simhost_handshake(self):
        # The old two-task fixture sends its own lookup (700), not 708.
        with prefix(self.host, self.guests, 1, "consumer", "lookup", "job", domain=True) as group:
            self.assertEqual(group.process.wait(timeout=8), 74)
            group.reader.join(timeout=3)
            self.assertIsNone(group.lines.get_nowait())
            self.assertEqual(group.process.stderr.read().strip(),
                             "win64sim-server: invalid simhost service-port request")
            group.assert_stopped()

    def test_receive_interruption(self):
        with prefix(self.host, self.guests, 67, "sender", "park", control=True) as group:
            group.wait_for("wait 0 259 5", "wait 1 771 4")
            group.command("stop 1")
            group.wait_for("exit 1 137 4")
            group.command("interrupt 0")
            group.finish([(94, 6), (137, 4)], [4], (67, 72, 0, 0))

    def test_control_line_endings(self):
        for newline in (b"\r\n", b"\n"):
            with self.subTest(newline=newline), \
                 prefix(self.host, self.guests, 91, "park", control=True) as group:
                group.wait_for("wait 0 771 4")
                group.command("interrupt 0", newline=newline)
                group.finish([(0, 5)], [2], (91, 0, 0, 0))

    def test_peer_loss_is_isolated(self):
        with prefix(self.host, self.guests, 57, "request", "responder", control=True) as a, \
             prefix(self.host, self.guests, 103, "request", "responder", control=True) as b:
            for group in (a, b):
                # Both tasks are in a deferred Mach receive. The second has
                # checked the type of the transferred send-once right.
                group.wait_for("wait 0 771 4", "wait 1 259 6")
            a.command("stop 1")
            a.finish([(0, 9), (137, 6)], [6], (57, 66, 0, 71), notifications=1)
            self.assertIsNone(b.process.poll())
            self.assertTrue(all(running(pid) for pid in b.pids))
            b.command("interrupt 1")
            b.finish([(0, 5), (0, 10)], [2, 7], (103, 112, 125, 501))
        print("unused send-once notification and independent reply passed", flush=True)

    def test_server_loss_reaps_both_hosts(self):
        with prefix(self.host, self.guests, 81, "request", "responder", control=True) as group:
            group.wait_for("wait 0 771 4", "wait 1 259 6")
            self.assertTrue(all(running(pid) for pid in group.pids))
            group.process.kill()
            self.assertNotEqual(group.process.wait(timeout=5), 0)
            group.assert_stopped()

    def test_supervised_reports_are_complete(self):
        # One translator returns normally, the other fails in the guest.
        # Both complete checkout. Exit order is deliberately unconstrained.
        with tempfile.TemporaryDirectory() as root:
            page = Path(root) / "shared page"
            page.write_bytes(bytes(16384))
            p = subprocess.run([server_for(self.host), page, self.host,
                                self.guests / "weighted.macho", self.guests / "unknown.macho"],
                               capture_output=True, text=True, timeout=10)
            self.assertEqual(p.returncode, 1, (p.stdout, p.stderr))
            lines = p.stderr.splitlines()
            self.assertEqual(len(lines), 2, p.stderr)
            self.assertIn("arm64jit: unsupported SVC", lines)
            self.assertTrue(any(re.fullmatch(
                r"arm64jit: blocks=[1-9]\d* code_bytes=[1-9]\d* interpreted=0 syscalls=0",
                line) for line in lines), p.stderr)
            self.assertIn("exit 0 42 3", p.stdout.splitlines())
            self.assertIn("exit 1 70 3", p.stdout.splitlines())
            self.assertTrue(p.stdout.endswith("tasks=0 ports=0 names=0 queued=0 notifications=0\n"))

    def test_bad_shared_page_is_rejected_before_spawn(self):
        with tempfile.TemporaryDirectory() as root:
            page = Path(root) / "undersized"
            page.write_bytes(bytes(16383))
            p = subprocess.run([server_for(self.host), page, self.host, self.guests / "sender.macho"],
                               capture_output=True, timeout=5)
            self.assertEqual(p.returncode, 74)
            self.assertEqual(p.stdout, b"")
            self.assertIn(b"invalid shared page", p.stderr)

    def test_missing_mach_endpoint(self):
        self.assertEqual(self.invoke(self.guests / "receiver.macho", 70),
                         "arm64jit: missing Mach endpoint")

    def test_missing_shared_page(self):
        # A normal invocation cannot access the fixture's inherited shared page.
        self.assertEqual(self.invoke(self.guests / "sender.macho", 70),
                         "arm64jit: guest read outside mapped data")

    def assert_linked(self, image, status):
        trace = self.invoke(image, status, b"Win64Sim dylib OK\n")
        m = re.fullmatch(r"arm64jit: dyld_sim blocks=([1-9]\d*) libraries=2 segments=6\n"
                         r"arm64jit: blocks=([1-9]\d*) code_bytes=[1-9]\d* interpreted=0 syscalls=1",
                         trace.replace("\r\n", "\n"))
        self.assertIsNotNone(m, trace)
        self.assertGreater(int(m[2]), int(m[1]), "main must run after guest prepare")
        print(f"linked.macho: {trace.splitlines()[0]}, exit={status}", flush=True)

    def test_guest_dynamic_linking(self):
        self.assert_linked(self.guests / "linked.macho", 42)

    def test_library_replacement(self):
        with dynamic_tree(self.guests) as root:
            image = root / "linked.macho"
            original = image.read_bytes()
            self.assert_linked(image, 42)
            (root / "libleaf.dylib").write_bytes((self.guests / "alternate/libleaf.dylib").read_bytes())
            self.assert_linked(image, 55)
            self.assertEqual(image.read_bytes(), original)

    def test_data_const_sealed_before_main(self):
        trace = self.invoke(self.guests / "readonly.macho", 70).splitlines()
        self.assertEqual(len(trace), 2, trace)
        self.assertRegex(trace[0], r"^arm64jit: dyld_sim blocks=[1-9]\d* libraries=1 segments=3$")
        self.assertEqual(trace[1], "arm64jit: guest write outside mapped data")

    def test_dynamic_job_restart(self):
        with prefix(self.host, self.guests, 73, "manager", "lookup", "dynjob", domain=True) as group:
            group.finish([(0, 66), (0, 37), (0, 17), (0, 17)], [63, 34, 14, 14],
                         (73, 2, 86, 115), notifications=5)
            self.assert_domain(group, 2)

    def test_dynamic_job_loss(self):
        with prefix(self.host, self.guests, 65607, "manager", "lookup", "dynjob",
                    domain=True, control=True) as group:
            group.wait_for("wait 2 1795 16", "wait 1 2051 26")
            group.command("stop 2")
            group.finish([(0, 66), (0, 36), (137, 16), (0, 17)], [63, 33, 14],
                         (65607, 2, 65620, 65649), notifications=5)
            self.assert_domain(group, 2)

    def test_linker_bootstrap_errors(self):
        with dynamic_tree(self.guests) as root:
            image = root / "linked.macho"
            dyld = root / "usr/lib/dyld_sim"
            data = dyld.read_bytes()
            dyld.unlink()
            self.assertEqual(self.invoke(image, 65), "arm64host: cannot open dyld_sim")
            thread = command(data, 5)
            pc = thread + 16 + 32 * 8
            for altered, why in [
                (image.read_bytes(), "expected MH_DYLINKER"),
                (patched(data, thread + 8, 1), "expected ARM_THREAD_STATE64"),
                (patched(data, pc, 0, "<Q"), "entry outside __text"),
            ]:
                with self.subTest(error=why):
                    dyld.write_bytes(altered)
                    self.assertEqual(self.invoke(image, 65), "arm64host: " + why)

    def test_guest_dependency_errors(self):
        with dynamic_tree(self.guests) as root:
            image = root / "linked.macho"
            lib = root / "libleaf.dylib"
            original = lib.read_bytes()
            lib.unlink()
            self.assertEqual(self.invoke(image, 70), "arm64jit: dyld_sim: missing dependency")
            lib.write_bytes(image.read_bytes())
            self.assertEqual(self.invoke(image, 70), "arm64jit: dyld_sim: expected MH_DYLIB")
            lib.write_bytes(original.replace(b"libleaf.dylib", b"libfake.dylib"))
            self.assertEqual(self.invoke(image, 70), "arm64jit: dyld_sim: wrong install name")
            lib.write_bytes(original)
            data = image.read_bytes()
            pos = command(data, 0xc)
            name = pos + field(data, pos + 8)
            image.write_bytes(patched(data, name, ord("/"), "<B"))
            self.assertEqual(self.invoke(image, 70), "arm64jit: dyld_sim: unsupported install name")
            image.write_bytes(patched(data, pos + 8, field(data, pos + 4)))
            self.assertEqual(self.invoke(image, 65), "arm64host: bad load command string")
            image.write_bytes(data)
            calc = root / "libcalc.dylib"
            calc.write_bytes(calc.read_bytes().replace(b"libleaf.dylib", b"libcalc.dylib"))
            self.assertEqual(self.invoke(image, 70), "arm64jit: dyld_sim: dependency cycle")

    def test_guest_chains_and_exports(self):
        with dynamic_tree(self.guests) as root:
            image = root / "linked.macho"
            blob = image.read_bytes()
            fixup = command(blob, 0x80000034)
            base = field(blob, fixup + 8)
            image.write_bytes(patched(blob, fixup + 12, len(blob)))
            self.assertEqual(self.invoke(image, 65), "arm64host: bad linkedit range")
            starts = base + field(blob, base + 4)
            imports = base + field(blob, base + 8)
            names = base + field(blob, base + 12)
            symbol = blob.index(b"_calculate\0", names, base + field(blob, fixup + 12))
            records = range(imports, imports + 4 * field(blob, base + 16), 4)
            calc = next(at for at in records if names + (field(blob, at) >> 9) == symbol)
            pos = next(field(blob, starts + 4 + i*4) for i in range(field(blob, starts))
                       if field(blob, starts + 4 + i*4))
            chain = starts + pos
            page = field(blob, chain + 8)
            for data, why in [
                (patched(blob, base + 20, 3), "unsupported chained fixups"),
                (patched(blob, base + 12, len(blob)), "bad fixup tables"),
                (patched(blob, starts, 0), "bad segment count"),
                (patched(blob, chain + 6, 1, "<H"), "bad chain starts"),
                (patched(blob, chain + 22, 0x3ffc, "<H"), "bad fixup location"),
                (patched(blob, page, 0xfffffe), "bad import index"),
                (patched(blob, imports, 0), "bad library ordinal"),
                # _calculate exists only in libcalc. A flat lookup would
                # silently resolve this incorrect but in-range ordinal.
                (patched(blob, calc, 2, "<B"), "unresolved import"),
                (patched(blob, imports, 0xfffffe01), "bad symbol offset"),
                (patched(blob, symbol, ord("X"), "<B"), "unresolved import"),
            ]:
                with self.subTest(error=why):
                    image.write_bytes(data)
                    self.assertEqual(self.invoke(image, 70), "arm64jit: dyld_sim: " + why)
            image.write_bytes(blob)
            lib = root / "libleaf.dylib"
            leaf = lib.read_bytes()
            trie = field(leaf, command(leaf, 0x80000033) + 8)
            lib.write_bytes(patched(leaf, trie, 0xffffffffffffffff, "<Q"))
            self.assertEqual(self.invoke(image, 70), "arm64jit: dyld_sim: unresolved import")
            start_table = field(leaf, command(leaf, 0x80000034) + 8)
            starts = start_table + field(leaf, start_table + 4)
            segment = starts + field(leaf, starts + 8)
            slot = field(leaf, segment + 8) + struct.unpack_from("<H", leaf, segment + 22)[0]
            lib.write_bytes(patched(leaf, slot, 0xffffffff, "<Q"))
            self.assertEqual(self.invoke(image, 70), "arm64jit: dyld_sim: bad rebase target")
            print("bad tables, ordinals, chain, import, trie and rebase rejected", flush=True)

    def assert_startup(self, root, status=30, *, option=True):
        order = b"12354" if option else b"1234"
        libs, segments = (4, 15) if option else (3, 11)
        trace = self.invoke(root / "startup.macho", status, b"init " + order + b"\nmain\n")
        match = re.fullmatch(r"arm64jit: dyld_sim blocks=([1-9]\d*) "
                             rf"libraries={libs} segments={segments}\n"
                             r"arm64jit: blocks=([1-9]\d*) code_bytes=[1-9]\d* interpreted=0 syscalls=2",
                             trace.replace("\r\n", "\n"))
        self.assertIsNotNone(match, trace)
        self.assertGreater(int(match[2]), int(match[1]), "main must execute after initializers")
        print(f"startup.macho: {trace.splitlines()[0]}, order={order.decode()}, exit={status}", flush=True)

    def test_startup_order_and_abi(self):
        # The base is reached from three libraries and the executable.
        # Duplicate initialization or a wrong ProgramVars layout changes the result.
        self.assert_startup(self.guests)

    def test_runpath_precedence(self):
        with dynamic_tree(self.guests, startup=True) as root:
            self.assert_startup(root)
            (root / "Modules/Parts/libmiddle.dylib").unlink()
            self.assert_startup(root, 40)
            (root / "Shared/libmiddle.dylib").unlink()
            self.assertEqual(self.invoke(root / "startup.macho", 70),
                             "arm64jit: dyld_sim: missing dependency")

    def test_loader_relative_parent(self):
        with dynamic_tree(self.guests, startup=True) as root:
            top = root / "Modules/libtop.dylib"
            # The first LC_RPATH now resolves from Modules to its sibling.
            (root / "Lib").mkdir()
            (root / "Lib/libmiddle.dylib").write_bytes((root / "Shared/libmiddle.dylib").read_bytes())
            top.write_bytes(set_runpath(top.read_bytes(), 0, b"@loader_path/../Lib"))
            self.assert_startup(root, 40)

    def test_runpath_after_dependencies(self):
        with dynamic_tree(self.guests, startup=True) as root:
            image = root / "startup.macho"
            blob = image.read_bytes()
            ordered = [(op, blob[p:p + field(blob, p + 4)]) for op, p in commands(blob)]
            end = 32 + field(blob, 20)
            body = b"".join(cmd for op, cmd in sorted(ordered, key=lambda entry: entry[0] == 0x8000001c))
            self.assertEqual(len(body), end - 32)
            image.write_bytes(blob[:32] + body + blob[end:])
            self.assert_startup(root)

    def test_runpath_errors(self):
        with dynamic_tree(self.guests, startup=True) as root:
            image = root / "startup.macho"
            blob = image.read_bytes()
            pos = command(blob, 0x8000001c)
            image.write_bytes(patched(blob, pos + 8, field(blob, pos + 4)))
            self.assertEqual(self.invoke(image, 65), "arm64host: bad load command string")
            for path in [b"@executable_path/../bad", b"/usr/lib", b"@rpath/nested", b"C:\\Shared"]:
                with self.subTest(path=path):
                    image.write_bytes(set_runpath(blob, 0, path))
                    self.assertEqual(self.invoke(image, 70), "arm64jit: dyld_sim: unsupported rpath")
            image.write_bytes(blob)
            # A broken preferred file must not select the working fallback.
            (root / "Modules/Parts/libmiddle.dylib").write_bytes(blob)
            self.assertEqual(self.invoke(image, 70), "arm64jit: dyld_sim: expected MH_DYLIB")

    def test_weak_library_and_symbols(self):
        with dynamic_tree(self.guests, startup=True) as root:
            image = root / "startup.macho"
            original = image.read_bytes()
            base = root / "Shared/libbase.dylib"
            current = base.read_bytes()
            base.write_bytes((root / "alternate/libbase.dylib").read_bytes())
            self.assert_startup(root, 23)
            (root / "Optional/liboption.dylib").unlink()
            self.assert_startup(root, 10, option=False)
            base.write_bytes(current)
            self.assert_startup(root, 17, option=False)
            self.assertEqual(image.read_bytes(), original)

    def test_missing_weak_ordinal(self):
        with dynamic_tree(self.guests, startup=True) as root:
            (root / "Optional/liboption.dylib").unlink()
            image = root / "startup.macho"
            data = bytearray(image.read_bytes())
            # Move the optional load first and renumber its imports. Missing
            # weak edges must not shift ordinals of later strong dependencies.
            first, weak = command(data, 0xc), command(data, 0x80000018)
            end = weak + field(data, weak + 4)
            data[first:end] = data[weak:end] + data[first:weak]
            for _, pos in imports(data):
                data[pos] = {1: 2, 2: 3, 3: 1}[data[pos]]
            image.write_bytes(data)
            self.assert_startup(root, 17, option=False)

    def test_weak_failures(self):
        with dynamic_tree(self.guests, startup=True) as root:
            image = root / "startup.macho"
            blob = image.read_bytes()
            option = root / "Optional/liboption.dylib"
            lib = option.read_bytes()
            option.write_bytes(blob)
            self.assertEqual(self.invoke(image, 70), "arm64jit: dyld_sim: expected MH_DYLIB")
            trie = field(lib, command(lib, 0x80000033) + 8)
            option.write_bytes(patched(lib, trie, 0xffffffffffffffff, "<Q"))
            self.assertEqual(self.invoke(image, 70), "arm64jit: dyld_sim: unresolved import")
            option.unlink()
            image.write_bytes(patched(blob, command(blob, 0x80000018), 0xc))
            self.assertEqual(self.invoke(image, 70), "arm64jit: dyld_sim: missing dependency")
            for name in [b"_optional_value", b"_enhancement", b"_extra_data"]:
                with self.subTest(symbol=name):
                    (root / "Shared/libbase.dylib").write_bytes(
                        (root / "alternate/libbase.dylib").read_bytes())
                    pos = dict(imports(blob))[name]
                    self.assertTrue(field(blob, pos) & 0x100)
                    image.write_bytes(patched(blob, pos, field(blob, pos) & ~0x100))
                    self.assertEqual(self.invoke(image, 70), "arm64jit: dyld_sim: unresolved import")

    def test_initializer_metadata(self):
        with dynamic_tree(self.guests, startup=True) as root:
            image = root / "startup.macho"
            blob = image.read_bytes()
            sec = section(blob, b"__init_offsets")
            self.assertEqual(field(blob, sec + 64) & 255, 0x16)
            image.write_bytes(patched(blob, sec + 40, 1, "<Q"))
            self.assertEqual(self.invoke(image, 65), "arm64host: bad initializer section")
            start = field(blob, sec + 48)
            for target in [0, field(blob, start) + 1, 0xffffffff]:
                with self.subTest(target=target):
                    image.write_bytes(patched(blob, start, target))
                    self.assertEqual(self.invoke(image, 70), "arm64jit: dyld_sim: bad initializer target")
            image.write_bytes(blob)
            top = root / "Modules/libtop.dylib"
            lib = top.read_bytes()
            sec = section(lib, b"__mod_init_func")
            self.assertEqual(field(lib, sec + 64) & 255, 9)
            slot = field(lib, sec + 48)
            pointer, = struct.unpack_from("<Q", lib, slot)
            # An in-range rebase to data is still not an initializer.
            top.write_bytes(patched(lib, slot, (pointer & ~0xfffffffff) | 0x4000, "<Q"))
            self.assertEqual(self.invoke(image, 70), "arm64jit: dyld_sim: bad initializer target")

    def test_zero_fill_layout(self):
        with dynamic_tree(self.guests, startup=True) as root:
            image = root / "startup.macho"
            blob = image.read_bytes()
            segments = {blob[p+8:p+24].rstrip(b"\0"): p for op, p in commands(blob) if op == 0x19}
            data, link = segments[b"__DATA"], segments[b"__LINKEDIT"]
            self.assertEqual(field(blob, data + 48), 0)
            self.assertEqual(field(blob, data + 40), field(blob, link + 40))
            for invalid in [patched(blob, link + 24, struct.unpack_from("<Q", blob, data + 24)[0], "<Q"),
                            patched(blob, link + 40, field(blob, segments[b"__DATA_CONST"] + 40), "<Q")]:
                image.write_bytes(invalid)
                self.assertEqual(self.invoke(image, 65), "arm64host: unsupported segment layout")

    def test_data_const_sealed_before_initializers(self):
        self.assertEqual(self.invoke(self.guests / "early.macho", 70),
                         "arm64jit: guest write outside mapped data")

    def test_startup_job_restart(self):
        with prefix(self.host, self.guests, 83, "manager", "lookup", "startjob", domain=True) as group:
            group.finish([(0, 66), (0, 37), (0, 17), (0, 17)], [63, 34, 14, 14],
                         (83, 2, 96, 125), notifications=5)
            self.assert_domain(group, 2)

    def test_startup_job_loss(self):
        with prefix(self.host, self.guests, 65619, "manager", "lookup", "startjob",
                    domain=True, control=True) as group:
            group.wait_for("wait 2 1795 16", "wait 1 2051 26")
            group.command("stop 2")
            group.finish([(0, 66), (0, 36), (137, 16), (0, 17)], [63, 33, 14],
                         (65619, 2, 65632, 65661), notifications=5)
            self.assert_domain(group, 2)

    def assert_runtime(self, root, *, vm=False):
        name, status = ("guestvm.macho", 31) if vm else ("runtime.macho", 42)
        output = b"" if vm else b"images=4 timebase=125/3 vm=ok\n"
        trace = self.invoke(root / name, status, output)
        libraries, segments, calls = (1, 2, 0) if vm else (3, 8, 1)
        match = re.fullmatch(r"arm64jit: dyld_sim blocks=([1-9]\d*) "
                             rf"libraries={libraries} segments={segments}\n"
                             r"arm64jit: blocks=([1-9]\d*) code_bytes=[1-9]\d* "
                             rf"interpreted=0 syscalls={calls}", trace.replace("\r\n", "\n"))
        self.assertIsNotNone(match, trace)
        self.assertGreater(int(match[2]), int(match[1]))
        print(f"{name}: {trace.splitlines()[0]}, stdout={output!r}, exit={status}", flush=True)

    def test_kernel_image_info_and_clock(self):
        self.assert_runtime(self.guests)

    def test_private_vm_calls(self):
        self.assert_runtime(self.guests, vm=True)

    def test_v18_helper_calls(self):
        # The alternate entry checks the helper table before and after
        # the same prepare. App imports still resolve through the guest trie.
        with runtime_tree(self.guests) as root:
            (root / "usr/lib/dyld_sim").write_bytes((self.guests / "alternate/dyld_sim").read_bytes())
            self.assert_runtime(root)
            self.assert_runtime(root, vm=True)

    def test_private_vm_access_faults(self):
        for name, why in [("vmreadonly", "write"), ("vmreleased", "read"), ("inforeadonly", "write")]:
            with self.subTest(name=name):
                trace = self.invoke(self.guests / (name + ".macho"), 70).splitlines()
                self.assertEqual(len(trace), 2, trace)
                self.assertRegex(trace[0], r"^arm64jit: dyld_sim blocks=[1-9]\d* libraries=1 segments=2$")
                self.assertEqual(trace[1], f"arm64jit: guest {why} outside mapped data")

    def test_kernel_call_site(self):
        trace = self.invoke(self.guests / "badthunk.macho", 70).splitlines()
        self.assertEqual(len(trace), 2, trace)
        self.assertRegex(trace[0], r"^arm64jit: dyld_sim blocks=[1-9]\d* libraries=1 segments=2$")
        self.assertEqual(trace[1], "arm64jit: unsupported SVC")

    def test_kernel_install_name(self):
        with runtime_tree(self.guests) as root:
            app = root / "runtime.macho"
            kernel = root / KERNEL
            library = kernel.read_bytes()
            kernel.unlink()
            self.assertEqual(self.invoke(app, 70), "arm64jit: dyld_sim: missing dependency")
            kernel.write_bytes(library)
            app_data = app.read_bytes()
            absolute = ("/" + KERNEL).encode() + b"\0"
            app.write_bytes(app_data.replace(absolute, b"/usr/lib/other.dylib".ljust(len(absolute), b"\0")))
            self.assertEqual(self.invoke(app, 70), "arm64jit: dyld_sim: unsupported install name")
            # A normal application dylib with identical instructions and a
            # matching ID is still not the system thunk image.
            local = b"@loader_path/libcopy.dylib".ljust(len(absolute), b"\0")
            (root / "libcopy.dylib").write_bytes(library.replace(absolute, local))
            app.write_bytes(app_data.replace(absolute, local))
            self.assertEqual(self.invoke(app, 70), "arm64jit: unsupported SVC")

    def test_kernel_thunk_layout(self):
        with runtime_tree(self.guests) as root:
            kernel = root / KERNEL
            data = kernel.read_bytes()
            text = section(data, b"__text")
            start = field(data, text + 48)
            slots = [5, 6, 14, 15, 16, 22, 23, 24, 28, 29, 48, 60]
            self.assertEqual(field(data, text + 40), len(slots) * 8)
            for i, index in enumerate(slots):
                self.assertEqual(struct.unpack_from("<II", data, start + 8*i),
                                 (0xd4000001 | ((0x100 + index) << 5), 0xd65f03c0))
            for at in [start, start + 4, start + (len(slots) - 1) * 8]:
                with self.subTest(offset=at):
                    kernel.write_bytes(patched(data, at, 0xd503201f))
                    self.assertEqual(self.invoke(root / "runtime.macho", 70),
                                     "arm64jit: dyld_sim: invalid libsystem_kernel thunks")

    def test_kernel_export_binding(self):
        with runtime_tree(self.guests) as root:
            # Resolving by the host function name would hide a broken import.
            app = root / "runtime.macho"
            data = app.read_bytes()
            pos = dict(imports(data))[b"_task_info"]
            self.assertEqual(field(data, pos) & 255, 1)
            app.write_bytes(patched(data, pos, 2, "<B"))
            self.assertEqual(self.invoke(app, 70), "arm64jit: dyld_sim: unresolved import")

    def test_runtime_job_restart(self):
        with prefix(self.host, self.guests, 93, "manager", "lookup", "runtimejob", domain=True) as group:
            # Four additional RPCs per job. Two self references are acquired
            # and released, one through an actual guest XNU trap.
            group.finish([(0, 66), (0, 37), (0, 21), (0, 21)], [63, 34, 15, 15],
                         (93, 2, 106, 135), notifications=5)
            self.assert_domain(group, 2)

    def test_runtime_job_loss(self):
        with prefix(self.host, self.guests, 65629, "manager", "lookup", "runtimejob",
                    domain=True, control=True) as group:
            group.wait_for("wait 2 1795 20", "wait 1 2051 26")
            group.command("stop 2")
            group.finish([(0, 66), (0, 36), (137, 20), (0, 21)], [63, 33, 15],
                         (65629, 2, 65642, 65671), notifications=5)
            self.assert_domain(group, 2)

    def test_main_thread_data(self):
        out = b"main=1 tsd=ok keys=32 platform=ok\n"
        for index in range(2):
            with self.subTest(process=index):
                trace = self.invoke(self.guests / "identity.macho", 43, out)
                self.assertRegex(trace, r"^arm64jit: dyld_sim blocks=[1-9]\d* libraries=3 segments=6\r?\n"
                                        r"arm64jit: blocks=[1-9]\d* code_bytes=[1-9]\d* interpreted=0 syscalls=1$")
                print(f"identity.macho: fresh process {index}, stdout={out!r}, exit=43", flush=True)

    def test_thread_memory_faults(self):
        for name, why in [("tsdreadonly", "guest write outside mapped data"),
                          ("keysite", "unsupported SVC"),
                          ("badmove", "invalid platform memory range"),
                          ("badfill", "invalid platform memory range")]:
            with self.subTest(name=name):
                lines = self.invoke(self.guests / (name + ".macho"), 70).splitlines()
                self.assertEqual(len(lines), 2)
                self.assertRegex(lines[0], r"^arm64jit: dyld_sim blocks=[1-9]\d* libraries=3 segments=6$")
                self.assertEqual(lines[1], f"arm64jit: {why}")

    def test_thread_library_identity(self):
        for path in (PLATFORM, PTHREAD):
            with self.subTest(library=path), thread_tree(self.guests) as root:
                lib = root / path
                original = lib.read_bytes()
                lib.unlink()
                self.assertEqual(self.invoke(root / "identity.macho", 70),
                                 "arm64jit: dyld_sim: missing dependency")
                other = ("/" + path).encode("ascii") + b"\0"
                local = b"@loader_path/libcopy.dylib".ljust(len(other), b"\0")
                copied = original.replace(other, local)
                (root / "libcopy.dylib").write_bytes(copied)
                image = root / "identity.macho"
                image.write_bytes(image.read_bytes().replace(other, local))
                self.assertEqual(self.invoke(image, 70).splitlines()[-1], "arm64jit: unsupported SVC")

    def test_thread_stub_layout(self):
        for path, count, base in [(PLATFORM, 3, 0x201), (PTHREAD, 12, 0x301)]:
            with self.subTest(library=path), thread_tree(self.guests) as root:
                lib = root / path
                original = lib.read_bytes()
                start = field(original, section(original, b"__text") + 48)
                for i in range(count):
                    pos = start + i * 8
                    self.assertEqual(struct.unpack_from("<II", original, pos),
                                     (0xd4000001 | ((base + i) << 5), 0xd65f03c0))
                    for at in (pos, pos + 4):
                        lib.write_bytes(patched(original, at, 0xd503201f))
                        self.assertEqual(self.invoke(root / "identity.macho", 70),
                                         f"arm64jit: dyld_sim: invalid {lib.stem} thunks")

    def test_guest_key_instructions(self):
        lib = (self.guests / PTHREAD).read_bytes()
        start = field(lib, section(lib, b"__text") + 48)
        size = field(lib, section(lib, b"__text") + 40)
        fast = lib[start + 12 * 8:start + size]
        words = [n for n, in struct.iter_unpack("<I", fast)]
        self.assertEqual(words.count(0xd53bd068), 4)  # mrs x8, tpidrro_el0
        self.assertTrue(all(x & 0xffe0001f != 0xd4000001 for x in words))
        with thread_tree(self.guests) as root:
            # Breaking the main-thread predicate must change the guest exit.
            off = start + 12 * 8 + 12
            self.assertEqual(field(lib, off), 0xd53bd068)
            (root / PTHREAD).write_bytes(patched(lib, off, 0xd2800008))  # mov x8, #0
            trace = self.invoke(root / "identity.macho", 70)
            self.assertEqual(trace, "arm64jit: guest read outside mapped data")

    def test_two_guest_threads(self):
        out = b"threads=2 counter=256 exclusive=256 destructors=4 errno=ok\n"
        for i in range(8):
            with self.subTest(run=i):
                trace = self.invoke(self.guests / "concurrent.macho", 44, out)
                self.assertRegex(trace, r"^arm64jit: dyld_sim blocks=[1-9]\d* libraries=3 segments=6\r?\n"
                                        r"arm64jit: blocks=[1-9]\d* code_bytes=[1-9]\d* interpreted=0 syscalls=1$")
        print(f"concurrent.macho: runs=8 stdout={out!r}, exit=44", flush=True)

    def test_worker_failure_is_terminal(self):
        lines = self.invoke(self.guests / "threadfault.macho", 70).splitlines()
        self.assertEqual(len(lines), 2)
        self.assertRegex(lines[0], r"^arm64jit: dyld_sim blocks=[1-9]\d* libraries=3 segments=6$")
        self.assertEqual(lines[1], "arm64jit: worker: guest write outside mapped data")

    def test_two_lanes_and_worker_reuse(self):
        with prefix(self.host, self.guests, 53, "threadrpc", control=True) as group:
            group.wait_for("wait 0 259 6", "workerwait 0 771 4")
            self.assertEqual(len(group.pids), 1)
            group.command("interrupt 0")
            group.finish([(0, 18)], [9], (53, 1, 54, 55))

    def test_thread_exit_during_receive(self):
        with prefix(self.host, self.guests, 0, "threadrpc", control=True) as group:
            group.wait_for("wait 0 259 6", "workerwait 0 771 4")
            group.command("interrupt 0")
            group.finish([(0, 12)], [6], (0, 1, 0, 0))

    def test_two_lanes_terminated(self):
        with prefix(self.host, self.guests, 71, "threadrpc", control=True) as group:
            group.wait_for("wait 0 259 6", "workerwait 0 771 4")
            group.command("stop 0")
            group.finish([(137, 10)], [], (71, 0, 0, 0))

    def test_two_lanes_lose_server(self):
        with prefix(self.host, self.guests, 71, "threadrpc", control=True) as group:
            group.wait_for("wait 0 259 6", "workerwait 0 771 4")
            self.assertTrue(running(group.pids[0]))
            group.process.kill()
            self.assertNotEqual(group.process.wait(timeout=5), 0)
            group.assert_stopped()

    def test_cache_reexport_switch(self):
        out = b"cache constructor\nimages=7 system=3 cached=3\n"
        with cache_tree(self.guests) as (exe, cache):
            original = exe.read_bytes()
            a = cache.read_bytes()
            b = (self.guests / ALT_CACHE).read_bytes()
            self.assertEqual(len(a), len(b))
            differences = [(x, y) for x, y in zip(a, b) if x != y]
            self.assertEqual(differences, [(1, 2)])
            self.assertFalse(list(exe.parent.rglob("*.dylib")))
            for contents, status in [(a, 52), (b, 71), (a, 52)]:
                cache.write_bytes(contents)
                self.assertEqual(exe.read_bytes(), original)
                trace = self.invoke(exe, status, out)
                self.assertRegex(trace, r"^arm64jit: dyld_sim blocks=[1-9]\d* libraries=6 segments=13\r?\n"
                                        r"arm64jit: blocks=[1-9]\d* code_bytes=[1-9]\d* interpreted=0 syscalls=2$")
                print(f"cachemain.macho: images=7, re-export result={status}", flush=True)

    def test_cache_precedes_loose_images(self):
        with cache_tree(self.guests) as (exe, cache):
            before = cache.read_bytes()
            for name in ("libroute.dylib", "libfirst.dylib", "libsecond.dylib", KERNEL, PLATFORM, PTHREAD):
                loose = exe.parent / name
                loose.parent.mkdir(exist_ok=True, parents=True)
                loose.write_bytes(b"unusable loose file")
            self.invoke(exe, 52, b"cache constructor\nimages=7 system=3 cached=3\n")
            self.assertEqual(cache.read_bytes(), before)
            cache.unlink()
            self.assertEqual(self.invoke(exe, 70), "arm64jit: dyld_sim: truncated Mach-O")

    def test_cache_mapping_validation(self):
        with cache_tree(self.guests) as (exe, cache):
            data = cache.read_bytes()
            maps, count = struct.unpack_from("<II", data, 16)
            images = field(data, 0x1c0)
            self.assertEqual(count, 6)
            self.assertEqual(data[:16], b"Win64SimCache001")
            for bad in [data[:128], data[:-1], data + bytes(16384),
                        patched(data, 0, 0), patched(data, 16, 0xfffffffc),
                        patched(data, 20, 64), patched(data, 0x1c4, 1),
                        patched(data, maps + 8, 0xffffffff), patched(data, maps + 24, 7),
                        patched(data, maps + 32 + 16, 16384), patched(data, images, 3),
                        patched(data, images + 24, 16384), patched(data, images + 32 + 24, 0)]:
                cache.write_bytes(bad)
                self.assertEqual(self.invoke(exe, 65), "arm64host: invalid fixture cache")
            cache.unlink()
            self.assertEqual(self.invoke(exe, 70), "arm64jit: dyld_sim: missing dependency")

    def test_cache_strong_import_and_ordinals(self):
        with cache_tree(self.guests) as (exe, cache):
            data = cache.read_bytes()
            alt = (self.guests / ALT_CACHE).read_bytes()
            ordinal, = [i for i, (a, b) in enumerate(zip(data, alt)) if a != b]
            self.assertEqual(data[ordinal-1:ordinal+2], b"\x08\x01\x00")
            for pos, bad in [(ordinal, 0), (ordinal, 3), (ordinal-1, 9), (ordinal+1, 65)]:
                cache.write_bytes(data[:pos] + bytes([bad]) + data[pos+1:])
                self.assertEqual(self.invoke(exe, 70), "arm64jit: dyld_sim: unresolved import")
            original = exe.read_bytes()
            cache.write_bytes(data)
            self.assertIn(b"_value\0", original)
            exe.write_bytes(original.replace(b"_value\0", b"_bogus\0"))
            self.assertEqual(self.invoke(exe, 70), "arm64jit: dyld_sim: unresolved import")

    def test_cache_generates_three_stub_libraries(self):
        with cache_tree(self.guests) as (exe, cache):
            data = cache.read_bytes()
            maps = field(data, 16)
            for i, (path, count) in enumerate([(KERNEL, 12), (PLATFORM, 3), (PTHREAD, 12)], 3):
                base = field(data, maps + i * 32 + 16)
                lib = (self.guests / path).read_bytes()
                off = field(lib, section(lib, b"__text") + 48)
                for index in range(count):
                    self.assertEqual(struct.unpack_from("<II", data, base + off + index * 8),
                                     (0xd4200000, 0xd65f03c0))
                # Neither a forged native entry nor a renamed export can be
                # used to synthesize a host callback.
                trie = command(lib, 0x80000033)
                start = base + field(lib, trie + 8)
                edge = data.index(b"_", start, start + field(lib, trie + 12))
                for bad in [patched(data, base + off, 0xd4000001),
                            data[:edge] + b"X" + data[edge+1:]]:
                    cache.write_bytes(bad)
                    self.assertEqual(self.invoke(exe, 65), "arm64host: invalid fixture cache")

    def finish_device(self, group, seed, crashed=False):
        first = (seed >> 18) & 1
        sec = 1 - first
        x = 3 * seed if first else seed + 13
        y = x + 13 if first else 3 * x
        z = 3 * y if first else y + 13
        exits = {0: (0, 53), 1: (0, 17 if crashed else 18),
                 2 + first: (137, 10) if crashed else (0, 11), 2 + sec: (0, 10),
                 4 + first: (0, 10)}
        calls = [50, 14 if crashed else 15, 7, 7]
        if not crashed:
            calls.append(8)
        group.finish(exits, calls, (seed, 3, x, z), notifications=4)
        self.assertEqual(struct.unpack_from("<I", group.page.read_bytes(), 16)[0], y)
        self.assertEqual(group.events.count("simhost 708 808"), 1)
        self.assertEqual([line for line in group.events if line.startswith("demand ")],
                         [f"demand {first} {2 + first} 0", f"demand {sec} {2 + sec} 0",
                          f"demand {first} {4 + first} 1"])
        first_exit = next(i for i, line in enumerate(group.events) if line.startswith(f"exit {2 + first} "))
        self.assertLess(group.events.index(f"demand {sec} {2 + sec} 0"), first_exit)
        self.assertLess(first_exit, group.events.index(f"demand {first} {4 + first} 1"))

    def test_device_service_order(self):
        for seed in (37, 0x40000 + 37):
            with self.subTest(seed=seed), device_prefix(self.host, self.guests, seed) as group:
                self.finish_device(group, seed)

    def test_device_lookup_starts_no_job(self):
        seed = 0x20000 + 43
        with device_prefix(self.host, self.guests, seed) as group:
            group.finish([(0, 32), (0, 13)], [29, 10], (seed, 0, 0, 0), notifications=1)
            self.assertFalse(any(line.startswith("demand ") for line in group.events))

    def test_device_service_failure_and_recovery(self):
        for seed in (0x10000 + 29, 0x50000 + 29):
            with self.subTest(seed=seed), device_prefix(self.host, self.guests, seed) as group:
                slot = 2 + ((seed >> 18) & 1)
                group.wait_for(f"wait {slot} 771 10", "wait 1 771 16")
                group.command(f"stop {slot}")
                self.finish_device(group, seed, crashed=True)

    def test_disjoint_device_shutdown(self):
        left, right = 0x10000 + 53, 0x50000 + 83
        with device_prefix(self.host, self.guests, left) as a, \
             device_prefix(self.host, self.guests, right) as b:
            for group, slot in [(a, 2), (b, 3)]:
                group.wait_for(f"wait {slot} 771 10", "wait 1 771 16", f"exit {5 - slot} 0 10")
            self.assertTrue(set(a.pids).isdisjoint(b.pids))
            self.assertNotEqual(a.page.parent, b.page.parent)
            duplicate = subprocess.run([server_for(self.host), "--device", a.page.parent,
                                        self.host, self.guests], timeout=5, capture_output=True)
            self.assertEqual(duplicate.returncode, 74)
            self.assertEqual(duplicate.stdout, b"")
            a.command("shutdown")
            self.assertEqual(a.process.wait(timeout=10), 0)
            a.wait_for("mappings=0 backings=0", "tasks=0 ports=0 names=0 queued=0 notifications=2")
            a.assert_stopped()
            self.assertIsNone(b.process.poll())
            self.assertTrue(all(running(b.by_slot[slot]) for slot in [0, 1, 3]))
            b.command("stop 3")
            self.finish_device(b, right, crashed=True)

    def test_device_root_validation(self):
        with tempfile.TemporaryDirectory(prefix="win64sim device ") as temp:
            root = Path(temp)
            command = [server_for(self.host), "--device", root, self.host, self.guests]
            for size in (None, 0, 16383, 16385):
                if size is not None:
                    (root / "service.page").write_bytes(bytes(size))
                result = subprocess.run(command, capture_output=True, timeout=5)
                self.assertEqual(result.returncode, 74)
                self.assertEqual(result.stdout, b"")
            (root / "service.page").write_bytes(bytes(16384))
            result = subprocess.run(command[:-1] + [root], capture_output=True, timeout=5)
            self.assertEqual(result.returncode, 74)
            self.assertIn(b"missing device program", result.stderr)


    def test_cli_concurrent_start(self):
        with launcher(self) as cli:
            d = cli.create("Exclusive")
            with ExitStack() as stack:
                start = [stack.enter_context(subprocess.Popen(
                    [cli.host, "--phone", d, "start"], env=cli.env, stdout=subprocess.PIPE,
                    stderr=subprocess.PIPE, text=True)) for _ in range(2)]
                replies = [p.communicate(timeout=30) for p in start]
            codes = [p.returncode for p in start]
            self.assertEqual(sorted(codes), [0, 74], replies)
            self.assertIn("already started", replies[codes.index(74)][1])
            winner = json.loads(replies[codes.index(0)][0])
            self.assertEqual(cli.phone(d, "status", "--json"), winner)
            self.assertTrue(running(winner["manager"]))
            cli.delete(d)
            self.assertFalse(running(winner["manager"]))

    def test_cli_inventory_and_readiness(self):
        with launcher(self) as cli:
            self.assertEqual(cli.phones(), [])
            d = cli.create("Run-12", "--model", "Counter", "--os", "fixture")
            self.assertEqual(d.name, "device-a64-run-12")
            self.assertEqual(cli.phones(), [{
                "id": d.name, "name": "Run-12", "path": str(d), "kind": "fixture", "model": "Counter",
                "os": "Win64Sim fixture", "state": "off", "hung": False, "paused": False,
                "responsive": False, "home": False, "iosHome": False,
            }])
            cli.run("device", "create", "run-12", error="already exists")
            cli.run("device", "create", "--os", "18.0", "iPhone", error="only --os fixture")
            cli.run("device", "create", "../escape", error="device name")
            cli.phone(d, "launch", APP, error="device is off")
            cli.phone(d, "wait", "home", "150", error="iOS home unavailable")
            start = cli.phone(d, "start")
            self.assertTrue(running(start["manager"]))
            self.assertEqual((start["platform"], start["pid"], start["iosHome"]), ("fixture", 0, False))
            self.assertEqual(cli.phones()[0]["state"], "running")
            cli.phone(d, "wait", "home", "150", error="iOS home unavailable")
            cli.phone(d, "start", error="already started")
            cli.run("device", "delete", d, error="stop the device")
            self.assertEqual(cli.phone(d, "status", "--json"), start)
            stopped = cli.phone(d, "stop")
            self.assertEqual(stopped["manager"], 0)
            self.assertFalse(running(start["manager"]))
            self.assertFalse(cli.phones()[0]["responsive"])
            cli.delete(d)
            self.assertEqual(cli.phones(), [])

    def test_inventory_input_lifecycle(self):
        with launcher(self) as cli:
            def states():
                data = json.loads(cli.run("device", "list", "--json"))
                self.assertEqual(data["schema"], 1)
                self.assertIsNone(data["limits"])
                result = {}
                for d in data["phones"]:
                    self.assertEqual(d["kind"], "fixture")
                    self.assertIs(d["home"], False)
                    self.assertIs(d["iosHome"], False)
                    self.assertNotIn(d["name"], result)
                    if "input" in d:
                        self.assertIsInstance(d["input"], str)
                    result[d["name"]] = d.get("input")
                return result

            d = cli.create("Waiting")
            self.assertEqual(states(), {"Waiting": None})
            cli.phone(d, "start")
            unavailable = "none: no foreground guest"
            self.assertEqual(states(), {"Waiting": unavailable})
            with Booking(cli, "other") as b:
                ring = b.path / "frame.ring"
                original = ring.read_bytes()[:4096]
                self.assertEqual(states(), {"Waiting": unavailable, "lease-other": "ready"})
                cli.phone(d, "install", cli.bundle(1))
                cli.phone(d, "launch", APP)
                self.assertEqual(states(), {"Waiting": "ready", "lease-other": "ready"})
                cli.phone(d, "terminate", APP)
                self.assertEqual(states(), {"Waiting": unavailable, "lease-other": "ready"})
                # Inventory must not signal capture demand or consume the other frame.
                self.assertEqual(ring.read_bytes()[:4096], original)
            cli.phone(d, "stop")
            self.assertEqual(states(), {"Waiting": None})

    def test_cli_two_versions(self):
        with launcher(self) as cli:
            devices = [cli.create("West"), cli.create("East")]
            states = []
            for version, d in enumerate(devices, 1):
                start = cli.phone(d, "start")
                expected = {APP: {"CFBundleDisplayName": "Counter", "CFBundleName": "Counter",
                                  "CFBundleShortVersionString": str(version),
                                  "CFBundleVersion": str(version), "ApplicationType": "User"}}
                self.assertEqual(cli.phone(d, "install", cli.bundle(version))["apps"], expected)
                self.assertEqual(cli.phone(d, "listapps", "--json")["apps"], expected)
                data = cli.phone(d, "launch", APP)
                self.assertEqual((data["version"], data["manager"], data["boot"], data["requests"]),
                                 (version, start["manager"], start["boot"], 9))
                self.assertTrue(data["proof"] and running(data["pid"]))
                states.append(data)
            self.assertNotEqual(states[0]["boot"], states[1]["boot"])
            self.assertEqual(len({s[k] for s in states for k in ("manager", "pid")}), 4)
            left, right = devices
            cli.phone(left, "terminate", "org.unknown", error="unsupported")
            self.assertEqual(cli.phone(left, "status", "--json"), states[0])
            end = cli.phone(left, "terminate", APP)
            self.assertEqual((end["pid"], end["cleanExits"]), (0, 1))
            self.assertFalse(running(states[0]["pid"]))
            self.assertFalse(running(states[0]["manager"]))
            self.assertEqual(cli.phone(left, "uninstall", APP)["apps"], {})
            cli.phone(left, "launch", APP, error="not installed")
            cli.delete(left)
            self.assertEqual(cli.phone(right, "status", "--json"), states[1])
            self.assertTrue(running(states[1]["pid"]))
            self.assertEqual(cli.phones()[0]["path"], str(right))
            cli.delete(right)
            self.assertFalse(running(states[1]["pid"]))
            self.assertFalse(running(states[1]["manager"]))

    def test_cli_relaunch(self):
        with launcher(self) as cli:
            d = cli.create("Cold")
            cli.phone(d, "start")
            cli.phone(d, "install", cli.bundle(2))
            cli.phone(d, "install", cli.bundle(1), error="existing app")
            first = cli.phone(d, "launch", APP)
            cli.phone(d, "launch", APP, error="already running")
            cli.phone(d, "uninstall", APP, error="terminate")
            self.assertEqual(cli.phone(d, "status", "--json"), first)
            second = cli.phone(d, "launch", "--terminate-running-process", APP)
            self.assertFalse(running(first["pid"]))
            self.assertTrue(running(second["pid"]))
            self.assertEqual((second["version"], second["cleanExits"]), (2, 1))
            self.assertNotEqual(second["proof"], first["proof"])
            self.assertEqual(cli.phone(d, "stop")["cleanExits"], 2)
            self.assertFalse(running(second["pid"]))
            cli.phone(d, "start")
            third = cli.phone(d, "launch", APP)
            self.assertNotEqual(second["boot"], third["boot"])
            self.assertEqual((third["version"], third["cleanExits"]), (2, 0))
            cli.phone(d, "terminate", APP)
            cli.phone(d, "terminate", APP, error="not running")
            cli.phone(d, "uninstall", APP)
            cli.phone(d, "uninstall", APP, error="not installed")

    def test_cli_stale_identity(self):
        with launcher(self) as cli:
            old = cli.create("Reused")
            cli.delete(old)
            new = cli.create("Reused")
            self.assertNotEqual(old, new)
            cli.phone(old, "start", error="stale")
            cli.run("device", "delete", old, "--stop", error="stale")
            cli.phone(new.name, "start", error="stale")
            cli.phone(new / ".." / new.name, "start", error="stale")
            # A byte-for-byte copy cannot inherit the original directory ID.
            hold = new.with_name("held")
            new.rename(hold)
            try:
                shutil.copytree(hold, new)
                cli.run("device", "delete", new, "--stop", error="stale device identity")
                self.assertTrue((new / "identity").is_file())
            finally:
                if new.exists():
                    shutil.rmtree(new)
                hold.rename(new)
            stranger = new / "not-ours"
            stranger.write_text("keep")
            try:
                cli.run("device", "delete", new, error="unexpected file")
                self.assertEqual(stranger.read_text(), "keep")
            finally:
                stranger.unlink()
            self.assertEqual(cli.phones()[0]["path"], str(new))
            cli.delete(new)

    def test_cli_bundle_validation(self):
        with launcher(self) as cli:
            d = cli.create("Validation")
            start = cli.phone(d, "start")
            fake = cli.home / "Not Counter.app"
            shutil.copytree(cli.bundle(1), fake)
            for name in ("Info.plist", "Counter"):
                target = fake / name
                good = target.read_bytes()
                target.write_bytes((cli.bundle(2) / name).read_bytes())
                cli.phone(d, "install", fake, error="unsupported fixture")
                target.write_bytes(good)
                self.assertEqual(cli.phone(d, "listapps", "--json")["apps"], {})
            (fake / "unrelated").write_text("data")
            cli.phone(d, "install", fake, error="unexpected file")
            self.assertEqual(cli.phone(d, "status", "--json"), start)
            cli.phone(d, "install", cli.bundle(1))
            target = d / "Counter.app" / "Counter"
            good = target.read_bytes()
            try:
                target.write_bytes(b"tampered")
                cli.phone(d, "launch", APP, error="unsupported fixture")
                self.assertEqual(cli.phone(d, "status", "--json"), start)
            finally:
                target.write_bytes(good)
            self.assertEqual(cli.phone(d, "launch", APP)["version"], 1)

    def counter(self, cli, name, version=1):
        d = cli.create(name)
        cli.phone(d, "start")
        cli.phone(d, "install", cli.bundle(version))
        state = cli.phone(d, "launch", APP)
        self.assertEqual(state["sequence"], 1)
        return d

    def observe_counter(self, cli, d, count, sequence, label):
        snap = cli.phone(d, "snapshot", "--json")
        self.assertEqual((snap["front"], snap["screen"], snap["platform"], snap["rot"]),
                         ([APP], [320, 560], "fixture", 0))
        self.assertEqual(snap["sequence"], sequence)
        elements = {e["id"]: e for e in snap["elements"]}
        self.assertEqual(elements["count"]["value"], str(count))
        self.assertEqual(elements["increment"]["role"], "button")
        self.assertTrue(elements["increment"]["enabled"])
        self.assertEqual(elements["reset"]["label"], "Reset")
        rgba = display(cli, d, cli.home / (label + ".png"))
        self.assertEqual(observed_digit(rgba), count % 10)
        return rgba

    def test_screen_guest_and_accessibility(self):
        with launcher(self) as cli:
            d = self.counter(cli, "Display")
            self.assertEqual(cli.phones()[0]["input"], "ready")
            initial = self.observe_counter(cli, d, 0, 1, "zero")
            snap = cli.phone(d, "snapshot", "--json")
            x, y, w, h = next(e["frame"] for e in snap["elements"] if e["id"] == "increment")
            touch = f"{x + w/2},{y + h/2}"
            after = cli.phone(d, "tap", touch, "--after", "none")
            self.assertEqual(after["requests"], 10)
            changed = self.observe_counter(cli, d, 1, 2, "one")
            self.assertNotEqual(initial, changed)
            cli.phone(d, "tap", "0,0")
            self.assertEqual(changed, self.observe_counter(cli, d, 1, 3, "outside"))
            cli.phone(d, "tap", "250,340")
            self.assertEqual(initial, self.observe_counter(cli, d, 0, 4, "reset"))

    def test_screen_wrap_and_isolation(self):
        with launcher(self) as cli:
            left = self.counter(cli, "L")
            right = self.counter(cli, "R", 2)
            expected = self.observe_counter(cli, right, 0, 1, "unmoved")
            for i in range(1, 17):
                cli.phone(left, "tap", "105.9,339.1")
                self.observe_counter(cli, left, i, i+1, f"frame{i}")
            self.assertEqual(expected, self.observe_counter(cli, right, 0, 1, "other"))
            cli.delete(left)
            self.assertEqual(expected, self.observe_counter(cli, right, 0, 1, "still"))

    def test_screen_errors_and_stale_output(self):
        with launcher(self) as cli:
            d = cli.create("Unavailable")
            cli.phone(d, "start")
            target = cli.home / "new.png"
            cli.phone(d, "screenshot", target, error="frame unavailable")
            cli.phone(d, "snapshot", "--json", error="frame unavailable")
            cli.phone(d, "tap", "0,0", error="input unavailable")
            self.assertFalse(target.exists())
            cli.phone(d, "install", cli.bundle(1))
            cli.phone(d, "launch", APP)
            for point in ["", "100", "320,22", "10,560", "-1,4", "nan,5", "2,inf", "2,3,4", "x,3"]:
                cli.phone(d, "tap", point, error="invalid point")
            self.observe_counter(cli, d, 0, 1, "valid")
            target.write_bytes(b"keep")
            cli.phone(d, "screenshot", target, error="new screenshot path")
            self.assertEqual(target.read_bytes(), b"keep")
            cli.phone(d, "terminate", APP)
            cli.phone(d, "snapshot", "--json", error="frame unavailable")
            cli.phone(d, "screenshot", cli.home / "late.png", error="frame unavailable")
            self.assertFalse((cli.home / "late.png").exists())
            self.assertEqual(struct.unpack_from("<Q", (d / "frame.ring").read_bytes(), 32)[0], 0)

    def test_screen_torn_frame(self):
        with launcher(self) as cli:
            d = self.counter(cli, "Invalid")
            ring = d / "frame.ring"
            original = ring.read_bytes()
            for pos, replacement, why in [
                    (0, 0, "invalid frame header"), (12, 0xffffffff, "invalid frame header"),
                    (32, 0, "frame unavailable"), (40, 4, "frame unavailable"),
                    (96, 0, "incomplete frame"), (120, 1234, "incomplete frame"),
                    (264, 0, "frame unavailable")]:
                with self.subTest(pos=pos):
                    try:
                        with ring.open("r+b") as f:
                            f.seek(pos)
                            f.write(struct.pack("<I", replacement))
                        self.assertEqual(cli.phones()[0]["input"], "down: frame unavailable")
                        cli.phone(d, "screenshot", cli.home / "bad.png", error=why)
                        self.assertFalse((cli.home / "bad.png").exists())
                    finally:
                        with ring.open("r+b") as f:
                            f.seek(pos)
                            f.write(original[pos:pos+4])
            self.assertEqual(cli.phones()[0]["input"], "ready")
            self.observe_counter(cli, d, 0, 1, "restored")

    def test_screen_win32_viewers(self):
        with launcher(self) as cli:
            a = self.counter(cli, "Amber", 2)
            cli.phone(a, "view", "status", "--json", error="viewer unavailable")
            if sys.platform != "win32":
                cli.phone(a, "view", "--hidden", error="Win32 viewer unavailable")
                return
            b = self.counter(cli, "Orange")
            with viewer(cli, a) as (left, amber), viewer(cli, b) as (right, orange):
                self.assertNotEqual(amber["window"], orange["window"])
                self.assertEqual((amber["sample"], orange["sample"]), (0x44baf9, 0x3a69ff))
                self.assertEqual(amber["top"], 0x88ffda)
                cli.phone(a, "view", "--hidden", error="already connected")
                for message in (0x201, 0x202):
                    post_to_viewer(amber, left, message, (345 << 16) | 111)
                self.assertEqual(viewer_status(cli, a, left, 2)["top"], 0x3b4423)
                self.assertEqual(viewer_status(cli, b, right, 1), orange)
                self.observe_counter(cli, a, 1, 2, "amber")
                self.observe_counter(cli, b, 0, 1, "orange")
            cli.phone(a, "view", "status", "--json", error="viewer unavailable")
            cli.phone(b, "view", "status", "--json", error="viewer unavailable")
            self.observe_counter(cli, a, 1, 2, "detached")
            print("Two Win32 displays, native mouse event, GDI pixels and detach verified", flush=True)

    def test_runtime_inventory(self):
        with launcher(self) as cli:
            info = json.loads(cli.run("runtime", "inspect", "--json"))
            self.assertEqual((info["schema"], info["platform"], info["arch"], info["abi"]),
                             (1, "fixture", "arm64", 18))
            for flag in ("iosRuntime", "iosHome", "uikit", "iosFleet"):
                self.assertIs(info[flag], False)
            helpers = info["helpers"]
            self.assertEqual([s["slot"] for s in helpers], list(range(1, 68)))
            self.assertEqual(len({s["name"] for s in helpers}), 67)
            self.assertEqual(info["available"], 31)
            self.assertEqual([s["slot"] for s in helpers if s["available"]],
                             [1, 2, 3, 4, 5, 6, 7, 8, 9, 12, 13, 14, 15, 16, 22, 23, 24, 25,
                              26, 27, 28, 29, 37, 48, 54, 55, 59, 60, 61, 66, 67])
            self.assertEqual(helpers[63], {"slot": 64, "name": "getattrlist", "available": False})
            cli.run("runtime", "start", "ios", error="iOS runtime disabled")
            self.assertEqual(cli.phones(), [])

    def test_runtime_self_rebase(self):
        root = self.guests / "Runtime" / "full"
        self.assertEqual((root / "console.macho").read_bytes(), (self.guests / "runtime.macho").read_bytes())
        dyld = (root / "usr/lib/dyld_sim").read_bytes()
        self.assertEqual((field(dyld, 12), field(dyld, command(dyld, 5) + 8)), (7, 6))
        trace = self.invoke(root / "console.macho", 42, b"images=4 timebase=125/3 vm=ok\n").splitlines()
        self.assertEqual(len(trace), 2)
        self.assertRegex(trace[0], r"^arm64jit: dyld_sim blocks=[1-9]\d* libraries=3 segments=8$")
        self.assertRegex(trace[1], r"^arm64jit: blocks=[1-9]\d* code_bytes=[1-9]\d* interpreted=0 syscalls=1$")
        print("v18 self-rebase, 31 helpers present, four images, console exit 42", flush=True)

    def test_runtime_rebased_cache(self):
        with cache_tree(self.guests) as (app, _):
            linker = self.guests / "Runtime/full/usr/lib/dyld_sim"
            (app.parent / "usr/lib/dyld_sim").write_bytes(linker.read_bytes())
            trace = self.invoke(app, 52, b"cache constructor\nimages=7 system=3 cached=3\n").splitlines()
            self.assertRegex(trace[0], r"^arm64jit: dyld_sim blocks=[1-9]\d* libraries=6 segments=13$")
            self.assertIn("interpreted=0", trace[-1])

    def test_runtime_first_gap(self):
        with cache_tree(self.guests) as (app, _):
            dyld = self.guests / "Runtime/gap/usr/lib/dyld_sim"
            (app.parent / "usr/lib/dyld_sim").write_bytes(dyld.read_bytes())
            self.assertEqual(self.invoke(app, 70), "arm64jit: dyld_sim: missing v18 slot 64 getattrlist")
            print("Deliberate fixture gap at slot 64 before constructors", flush=True)

    def test_runtime_bad_self_fixups(self):
        original = (self.guests / "Runtime/full/usr/lib/dyld_sim").read_bytes()
        base = field(original, command(original, 0x80000034) + 8)
        start = base + field(original, base + 4)
        self.assertEqual(field(original, start), 4)
        cases = [(base + 16, 1, "<I", "self imports unsupported"),
                 (start, 0, "<I", "bad segment count"),
                 (start + 4, 24, "<I", "bad fixup segment")]
        for n in (1, 2):
            seg = start + field(original, start + 4 + 4*n)
            self.assertEqual(field(original, seg + 8), 16384*n)
            pos = 16384*n + struct.unpack_from("<H", original, seg + 22)[0]
            cases.extend([(seg + 6, 0, "<H", "bad chain starts"),
                          (seg + 22, 0xffff, "<H", "self rebase missing"),
                          (pos, 0x100002, "<Q", "bad rebase target")])
        with cache_tree(self.guests) as (app, _):
            for pos, value, fmt, why in cases:
                with self.subTest(why=why, offset=pos):
                    (app.parent / "usr/lib/dyld_sim").write_bytes(patched(original, pos, value, fmt))
                    self.assertEqual(self.invoke(app, 70), "arm64jit: dyld_sim: " + why)

    def test_runtime_cache_boundary(self):
        with cache_tree(self.guests) as (exe, cache):
            # Only a public format marker followed by zeroes. Never copy
            # or distribute an external runtime for this negative check.
            for length in (16, 16384, 17 * 1024 * 1024):
                with cache.open("wb") as f:
                    f.write(b"dyld_v1   arm64\0")
                    f.truncate(length)
                self.assertEqual(self.invoke(exe, 65), "arm64host: unsupported dyld_v1 shared cache")

    def check_home(self, cli, d, state, name):
        self.assertTrue(state["fixtureHome"] and not state["iosHome"])
        self.assertEqual(state["pid"], state["homePid"])
        self.assertEqual(state["proof"], (state["challenge"] + 13) * 3)
        pids = {state["manager"], state["pid"], *state["services"]}
        self.assertEqual(len(pids), 4)
        self.assertTrue(all(pid and running(pid) for pid in pids))
        ax = cli.phone(d, "snapshot", "--json")
        self.assertEqual((ax["front"], ax["sequence"]), (["org.win64sim.home"], state["sequence"]))
        code = f'{state["proof"]:08X}'
        self.assertEqual([(e["id"], e["value"]) for e in ax["elements"]],
                         [("echo", "Ready"), ("scale", "Ready"), ("reply", code), ("refresh", "")])
        self.assertEqual(home_reply(display(cli, d, cli.home / name)), code)
        return pids

    def test_fixture_cold_boot(self):
        with launcher(self) as cli:
            d = cli.create("Cold", "--model", "FixturePhone", "--os", "fixture")
            self.assertEqual(cli.phones()[0]["model"], "FixturePhone")
            apps = cli.phone(d, "listapps", "--json")["apps"]
            self.assertEqual(apps["org.win64sim.home"]["ApplicationType"], "System")
            boots = set()
            for n in range(2):
                start = cli.phone(d, "start")
                boots.add(start["boot"])
                pids = self.check_home(cli, d, start, f"start-{n}.png")
                self.assertEqual(start["sequence"], 1)
                cli.phone(d, "wait", "home", "150", error="iOS home unavailable")
                live = cli.phone(d, "wait", "fixture")
                self.assertEqual(self.check_home(cli, d, live, f"live-{n}.png"), pids)
                self.assertNotEqual(live["proof"], start["proof"])
                self.assertEqual(live["sequence"], 2)
                self.assertGreater(live["requests"], start["requests"])
                stopped = cli.phone(d, "stop")
                self.assertEqual((stopped["pid"], stopped["services"], stopped["cleanExits"]), (0, [0, 0], 1))
                self.assertFalse(any(running(pid) for pid in pids))
                cli.phone(d, "wait", "fixture", error="device is off")
            self.assertEqual(len(boots), 2)
            print("Two cold boots, fresh AX and decoded replies, clean service returns", flush=True)

    def test_fixture_live_services(self):
        with launcher(self) as cli:
            d = cli.create("Alive", "--model", "FixturePhone")
            start = cli.phone(d, "start")
            before = cli.phone(d, "tap", "35,101")
            self.assertEqual(before["proof"], start["proof"])
            for _ in range(16):
                live = cli.phone(d, "tap", "160,466")
                self.assertEqual(live["sequence"], before["sequence"] + 1)
                self.assertNotEqual(live["proof"], before["proof"])
                self.assertEqual(live["services"], start["services"])
                self.assertGreater(live["requests"], before["requests"])
                before = live
            self.check_home(cli, d, live, "result.png")
            cli.phone(d, "terminate", APP, error="app is not running")

    def test_fixture_independent_domains(self):
        with launcher(self) as cli:
            a, b = [cli.create(n, "--model", "FixturePhone") for n in ("One", "Two")]
            left, right = [cli.phone(d, "start") for d in (a, b)]
            pids = self.check_home(cli, a, left, "one.png")
            other = self.check_home(cli, b, right, "two.png")
            self.assertFalse(pids & other)
            cli.delete(a)
            self.assertFalse(any(running(pid) for pid in pids))
            self.assertEqual(cli.phone(b, "status", "--json"), right)
            self.assertEqual(self.check_home(cli, b, cli.phone(b, "wait", "fixture"), "still.png"), other)

    def test_fixture_demand_failure(self):
        with launcher(self) as cli:
            # Start the working device before switching to a private copy
            # missing the job needed for the second round trip.
            good, broken = [cli.create(n, "--model", "FixturePhone") for n in ("Good", "Broken")]
            start = cli.phone(good, "start")
            path = cli.home / "isolated"
            root = Path("Runtime/full")
            shutil.copytree(self.guests / root, path / root)
            (path / root / "scale.macho").unlink()
            cli.env["WIN64SIM_GUESTS"] = str(path)
            cli.phone(broken, "start", error="missing guest program")
            self.assertEqual(cli.phone(good, "status", "--json"), start)
            cli.phone(broken, "wait", "fixture", error="device is off")
            cli.env["WIN64SIM_GUESTS"] = str(self.guests)
            self.check_home(cli, broken, cli.phone(broken, "start"), "recovered.png")
            self.check_home(cli, good, cli.phone(good, "wait", "fixture"), "other.png")

    def test_fixture_rejects_runtime_gap(self):
        with launcher(self) as cli:
            d = cli.create("Gap", "--model", "FixturePhone")
            path = cli.home / "private"
            root = Path("Runtime/full")
            shutil.copytree(self.guests / root, path / root)
            shutil.copyfile(self.guests / "Runtime/gap/usr/lib/dyld_sim", path / root / "usr/lib/dyld_sim")
            cli.env["WIN64SIM_GUESTS"] = str(path)
            cli.phone(d, "start", error="guest slot 0 exited 70")
            cli.phone(d, "wait", "fixture", error="device is off")
            self.assertFalse(cli.phones()[0]["responsive"])

    def test_fixture_window_refresh(self):
        with launcher(self) as cli:
            d = cli.create("Panel", "--model", "FixturePhone")
            start = cli.phone(d, "start")
            if sys.platform != "win32":
                cli.phone(d, "view", "--hidden", error="Win32 viewer unavailable")
                return
            with viewer(cli, d) as (proc, status):
                self.assertEqual(status["sample"], 0xdfecee)
                for message in (0x201, 0x202):
                    post_to_viewer(status, proc, message, (457 << 16) | 130)
                painted = viewer_status(cli, d, proc, 2)
                self.assertEqual(painted["window"], status["window"])
                live = cli.phone(d, "status", "--json")
                self.assertNotEqual(live["proof"], start["proof"])
                self.check_home(cli, d, live, "painted.png")

    def test_fixture_model_selection(self):
        with launcher(self) as cli:
            cli.run("device", "create", "--model", "iPhone", "Bad", error="FixturePhone")
            d = cli.create("Simple")
            start = cli.phone(d, "start")
            cli.phone(d, "wait", "fixture", error="fixture home unavailable")
            self.assertEqual(cli.phone(d, "status", "--json"), start)
            other = cli.create("Full", "--model", "FixturePhone")
            path = other / "identity"
            original = path.read_bytes()
            try:
                path.write_bytes(original + b"extra\n")
                cli.phone(other, "start", error="stale device identity")
            finally:
                path.write_bytes(original)

    def open_counter(self, cli, name, version=1):
        d = cli.create(name, "--model", "FixturePhone")
        cli.phone(d, "start")
        ready = cli.phone(d, "wait", "fixture")
        apps = cli.phone(d, "install", cli.bundle(version))["apps"]
        self.assertEqual(set(apps), {"org.win64sim.home", APP})
        self.assertEqual(apps[APP]["ApplicationType"], "User")
        state = cli.phone(d, "launch", APP)
        self.assertFalse(state["fixtureHome"])
        self.assertEqual((state["boot"], state["homePid"], state["services"], state["manager"]),
                         (ready["boot"], ready["pid"], ready["services"], ready["manager"]))
        self.assertEqual(state["version"], version)
        self.assertEqual(state["sequence"], ready["sequence"] + 1)
        self.assertTrue(running(state["pid"]))
        return d, state

    def check_title(self, cli, d, text, focused):
        snap = cli.phone(d, "snapshot", "--json")
        self.assertEqual(snap["front"], [APP])
        field = next(e for e in snap["elements"] if e["id"] == "title")
        self.assertEqual((field["role"], field["label"], field["value"], field["focused"]),
                         ("textfield", "Label", text, focused))
        return snap["sequence"]

    def test_app_round_trip(self):
        with launcher(self) as cli:
            d, state = self.open_counter(cli, "Round", 2)
            initial = self.observe_counter(cli, d, 0, 3, "installed")
            self.assertEqual(self.check_title(cli, d, "", False), 3)
            cli.phone(d, "wait", "fixture", error="fixture home unavailable")
            cli.phone(d, "tap", "92,347", "--after", "none")
            cli.phone(d, "tap", "123,476", "--after", "none")
            self.assertEqual(self.check_title(cli, d, "", True), 5)
            focus = self.observe_counter(cli, d, 1, 5, "focus")
            cli.phone(d, "type", "AB", "--after", "none")
            cli.phone(d, "type", " 42")
            self.assertEqual(self.check_title(cli, d, "AB 42", True), 7)
            typed = self.observe_counter(cli, d, 1, 7, "typed")
            self.assertNotEqual(typed, focus)
            self.assertNotEqual(typed, initial)
            # Sample every dot of the five rendered glyphs, including the space.
            masks = [(14, 17, 17, 31, 17, 17, 17), (30, 17, 17, 30, 17, 17, 30),
                     (0, 0, 0, 0, 0, 0, 0), (2, 6, 10, 18, 31, 2, 2), (14, 17, 1, 2, 4, 8, 31)]
            for i, rows in enumerate(masks):
                for j, bits in enumerate(rows):
                    for bit in range(5):
                        pixel = 4 * ((469 + 2*j) * 320 + 42 + 12*i + 2*bit)
                        color = b"\xda\xff\x88" if bits & (16 >> bit) else b"\x18\x34\x2f"
                        self.assertEqual(typed[pixel:pixel+3], color)
            cli.phone(d, "uninstall", APP, error="terminate the app first")
            home = cli.phone(d, "terminate", APP)
            self.assertFalse(running(state["pid"]))
            self.assertEqual((home["manager"], home["pid"], home["services"], home["cleanExits"]),
                             (state["manager"], state["homePid"], state["services"], 1))
            self.check_home(cli, d, home, "back.png")
            new = cli.phone(d, "launch", APP)
            self.assertEqual(self.check_title(cli, d, "AB 42", False), new["sequence"])
            self.observe_counter(cli, d, 1, new["sequence"], "reopened")
            cli.phone(d, "terminate", APP)
            remaining = cli.phone(d, "uninstall", APP)["apps"]
            self.assertEqual(set(remaining), {"org.win64sim.home"})
            self.assertFalse((d / "Counter.app").exists() or (d / "Counter.data").exists())
            cli.phone(d, "launch", APP, error="app not installed")
            print("App label AB 42 verified in all 175 glyph bits, AX, relaunch and uninstall", flush=True)

    def test_app_input_guards(self):
        with launcher(self) as cli:
            d, app = self.open_counter(cli, "Focus")
            cli.phone(d, "type", "NO", error="text input unavailable")
            self.assertEqual(cli.phone(d, "status", "--json"), app)
            focused = cli.phone(d, "tap", "80,470")
            for bad in ("", "0"*16, "bad!", "not\nvalid", "-option", "a\tb"):
                cli.phone(d, "type", bad, error="text input unavailable")
            self.assertEqual(cli.phone(d, "status", "--json"), focused)
            text = "Test 1234567890"
            full = cli.phone(d, "type", text)
            cli.phone(d, "type", "X", error="text input unavailable")
            self.assertEqual(self.check_title(cli, d, text, True), full["sequence"])
            cli.phone(d, "tap", "271,458")
            self.check_title(cli, d, "", True)
            cli.phone(d, "tap", "134,322")
            cli.phone(d, "type", "X", error="text input unavailable")
            self.check_title(cli, d, "", False)
            cli.phone(d, "terminate", APP)
            cli.phone(d, "type", "Y", error="text input unavailable")

    def test_app_cold_state_and_reinstall(self):
        with launcher(self) as cli:
            d, app = self.open_counter(cli, "Document")
            cli.phone(d, "tap", "90,470")
            cli.phone(d, "type", "Saved")
            state = cli.phone(d, "stop")
            self.assertEqual(state["cleanExits"], 2)
            self.assertFalse(any(running(pid) for pid in [app["manager"], app["homePid"], app["pid"],
                                                          *app["services"]]))
            self.assertNotEqual(cli.phone(d, "start")["boot"], app["boot"])
            cli.phone(d, "launch", APP)
            self.check_title(cli, d, "Saved", False)
            cli.phone(d, "terminate", APP)
            cli.phone(d, "uninstall", APP)
            cli.phone(d, "install", cli.bundle(2))
            self.assertEqual(cli.phone(d, "launch", APP)["version"], 2)
            self.check_title(cli, d, "", False)

    def test_app_repeated_launch(self):
        with launcher(self) as cli:
            d, last = self.open_counter(cli, "Again")
            for i in range(8):
                cli.phone(d, "launch", APP, error="already running")
                new = cli.phone(d, "launch", "--terminate-running-process", APP)
                self.assertEqual((new["boot"], new["manager"], new["homePid"], new["services"]),
                                 (last["boot"], last["manager"], last["homePid"], last["services"]))
                self.assertEqual((new["sequence"], new["cleanExits"]), (last["sequence"] + 2, i + 1))
                self.assertNotEqual(new["proof"], last["proof"])
                if last["pid"] != new["pid"]:
                    self.assertFalse(running(last["pid"]))
                last = new

    def test_app_bad_document(self):
        with launcher(self) as cli:
            d, _ = self.open_counter(cli, "Damaged")
            home = cli.phone(d, "terminate", APP)
            file = d / "Counter.data"
            good = file.read_bytes()
            try:
                for corrupt in (b"x", bytes(4) + b"A"*16, bytes(4) + b"A\0B" + bytes(13),
                                (10000).to_bytes(4, "little") + bytes(16)):
                    file.write_bytes(corrupt)
                    cli.phone(d, "launch", APP, error="invalid Counter data")
                    self.assertEqual(cli.phone(d, "status", "--json"), home)
            finally:
                file.write_bytes(good)

    def test_app_device_isolation(self):
        with launcher(self) as cli:
            left, _ = self.open_counter(cli, "North")
            right, other = self.open_counter(cli, "South", 2)
            cli.phone(left, "tap", "120,457")
            cli.phone(left, "type", "West")
            self.check_title(cli, left, "West", True)
            self.assertEqual(cli.phone(right, "status", "--json"), other)
            self.check_title(cli, right, "", False)
            cli.delete(left)
            self.assertEqual(cli.phone(right, "status", "--json"), other)

    def test_app_window_text(self):
        with launcher(self) as cli:
            d = cli.create("Input", "--model", "FixturePhone")
            cli.phone(d, "start")
            if sys.platform != "win32":
                cli.phone(d, "view", "--hidden", error="Win32 viewer unavailable")
                return
            with viewer(cli, d) as (proc, start):
                cli.phone(d, "install", cli.bundle(1))
                first = cli.phone(d, "launch", APP)
                window = viewer_status(cli, d, proc, first["sequence"])
                self.assertEqual(window["window"], start["window"])
                for message in (0x201, 0x202):
                    post_to_viewer(window, proc, message, (473 << 16) | 108)
                viewer_status(cli, d, proc, 3)
                for ch in "W64":
                    post_to_viewer(window, proc, 0x102, key=ord(ch))
                self.assertEqual(viewer_status(cli, d, proc, 6)["window"], start["window"])
                self.assertEqual(self.check_title(cli, d, "W64", True), 6)
                returned = cli.phone(d, "terminate", APP)
                self.assertEqual(viewer_status(cli, d, proc, returned["sequence"])["sample"], 0xdfecee)

    def check_booking(self, booking):
        state = booking.call("status", "--json")
        ax = booking.call("snapshot", "--json")
        self.assertEqual(state["sequence"], booking.ticket["sequence"])
        self.assertEqual(ax["front"], ["org.win64sim.home"])
        self.assertEqual(ax["sequence"], state["sequence"])
        self.assertEqual(set(booking.call("listapps", "--json")["apps"]), {"org.win64sim.home"})
        code = home_reply(booking.image(booking.ticket["name"] + ".png"))
        self.assertEqual(code, f'{state["proof"]:08X}')
        self.assertEqual(code, ax["elements"][2]["value"])
        pids = {state["pid"], state["manager"], *state["services"]}
        self.assertEqual(len(pids), 4)
        self.assertTrue(all(running(pid) for pid in pids))
        return pids

    def test_lease_two_live_devices(self):
        with launcher(self) as cli, Booking(cli, "north") as a, Booking(cli, "south") as b:
            left = self.check_booking(a)
            right = self.check_booking(b)
            self.assertFalse(left & right)
            self.assertNotEqual(a.generation, b.generation)
            self.assertNotEqual(a.path.parent, b.path.parent)
            self.assertEqual(len(cli.phones()), 2)
            for first, second in [(a, b), (b, a)]:
                cli.run("--lease", first.generation, "--phone", second.path,
                        "tap", "100,320", error="stale fixture lease")
            for n, item in enumerate((a, b), 1):
                item.call("install", str(n))
                launched = item.call("launch", APP)
                self.assertEqual(launched["version"], n)
                item.call("tap", "120,475", "--after", "none")
                item.call("type", "RUN " + str(n), "--after", "none")
            a.call("tap", "93,331")
            self.assertEqual(observed_digit(a.image("one.png")), 1)
            self.assertEqual(observed_digit(b.image("two.png")), 0)
            for n, item in enumerate((a, b), 1):
                snap = item.call("snapshot", "--json")
                self.assertEqual(snap["elements"][3]["value"], "RUN " + str(n))
            a.end()
            self.assertFalse(any(running(pid) for pid in left))
            self.assertTrue(all(running(pid) for pid in right))
            self.assertEqual([p["id"] for p in cli.phones()], [b.ticket["id"]])
            b.call("terminate", APP)
            b.call("uninstall", APP)
            self.assertTrue(b.call("wait", "fixture")["fixtureHome"])
            b.end()
            self.assertEqual(cli.phones(), [])
            print("Two independent fixture leases, scoped input and complete teardown", flush=True)

    def test_lease_reuse_after_disconnect(self):
        with launcher(self) as cli:
            with Booking(cli, "repeat") as old:
                refused_booking(cli, "repeat", "slot occupied")
                old.call("install", "2")
                old.call("launch", APP)
            with Booking(cli, "repeat") as new:
                self.assertEqual(old.ticket["id"], new.ticket["id"])
                self.assertNotEqual(old.generation, new.generation)
                self.assertNotEqual(old.path, new.path)
                old.call("status", "--json", error="stale device path")
                cli.run("--lease", old.generation, "--phone", new.path,
                        "install", "2", error="stale fixture lease")
                self.check_booking(new)

    def test_lease_expires_with_unread_capture(self):
        with launcher(self) as cli, Booking(cli, "deadline", 3) as item:
            pids = self.check_booking(item)
            capture = subprocess.Popen([cli.host, *item.args, "screenshot", "-"], env=cli.env,
                                       stdout=subprocess.PIPE, stderr=subprocess.PIPE)
            try:
                self.assertEqual(capture.stdout.read(8), b"\x89PNG\r\n\x1a\n")
                item.end(reason="expired")
                self.assertEqual(cli.phones(), [])
                self.assertFalse(any(running(pid) for pid in pids))
            finally:
                capture.communicate(timeout=10)
            self.assertEqual(capture.returncode, 0)

    def test_lease_refuses_unscoped_commands(self):
        with launcher(self) as cli, Booking(cli, "limited") as item:
            d = cli.create("Regular")
            cli.phone(d, "start")
            cli.run("--lease", item.generation, "--phone", d, "stop", error="stale fixture lease")
            for cmd in [("start",), ("stop",), ("view", "--hidden"), ("snapshot", "--json")]:
                cli.phone(item.path, *cmd, error="lease owns")
            cli.run("device", "delete", item.path, "--stop", error="lease owns")
            item.call("stop", error="lease controls")
            item.call("wait", "home", "150", error="iOS home unavailable")
            item.call("install", cli.bundle(1), error="fixture version")
            target = cli.home / "unrequested.png"
            item.call("screenshot", target, error="require stdout")
            self.assertFalse(target.exists())
            self.check_booking(item)
            self.assertEqual(cli.phone(d, "status", "--json")["pid"], 0)

    def test_lease_quarantines_incomplete_delete(self):
        with launcher(self) as cli, Booking(cli, "dirty") as item:
            pids = self.check_booking(item)
            sentinel = item.path / "keep.txt"
            sentinel.write_text("preserve")
            item.end(error="slot quarantined")
            self.assertFalse(any(running(pid) for pid in pids))
            self.assertEqual(sentinel.read_text(), "preserve")
            self.assertTrue(item.slot.is_dir())
            item.call("status", "--json", error="stale fixture lease")
            refused_booking(cli, "dirty", "slot occupied")
            # A missing device alone cannot clear an uncertain reservation.
            item.path.parent.rename(cli.home / "evidence")
            refused_booking(cli, "dirty", "slot reserved")
            self.assertTrue(item.slot.is_dir())
            with Booking(cli, "clean") as other:
                self.check_booking(other)

    def test_lease_changed_generation(self):
        with launcher(self) as cli, Booking(cli, "identity") as item:
            pids = self.check_booking(item)
            marker = item.slot / "record"
            marker.write_bytes(b"changed")
            item.call("status", "--json", error="stale fixture lease")
            item.end(error="stale fixture lease")
            self.assertTrue(item.path.is_dir())
            self.assertEqual(marker.read_bytes(), b"changed")
            self.assertFalse(any(running(pid) for pid in pids))
            refused_booking(cli, "identity", "slot occupied")

    def test_lease_rejects_unknown_models(self):
        with launcher(self) as cli:
            cli.run("lease", "ios", "mobile", "30", error="lease fixture")
            for bad in ("../x", "A", "", "a b", "x"*33):
                cli.run("lease", "fixture", bad, "30", error="invalid fixture slot")
            for seconds in ("0", "-1", "3601", "1x", "9999999999999999999"):
                cli.run("lease", "fixture", "test", seconds, error="lease duration")
            self.assertEqual(cli.phones(), [])

    def test_lease_failed_boot(self):
        with launcher(self) as cli:
            path = cli.home / "incomplete"
            root = Path("Runtime/full")
            shutil.copytree(self.guests / root, path / root)
            (path / root / "scale.macho").unlink()
            cli.env["WIN64SIM_GUESTS"] = str(path)
            refused_booking(cli, "unavailable", "missing guest program")
            cli.env["WIN64SIM_GUESTS"] = str(self.guests)
            refused_booking(cli, "unavailable", "slot occupied")
            self.assertEqual([p["state"] for p in cli.phones()], ["off"])

    def test_lease_worker_loss(self):
        import time
        with launcher(self) as cli, Booking(cli, "lost") as item:
            pids = self.check_booking(item)
            item.call("install", "1")
            pids.add(item.call("launch", APP)["pid"])
            # Terminate only the actual worker started by this test.
            item.process.kill()
            item.process.communicate(timeout=15)
            item.closed = True
            deadline = time.monotonic() + 8
            while any(running(pid) for pid in pids) and time.monotonic() < deadline:
                time.sleep(0.05)
            self.assertFalse(any(running(pid) for pid in pids))
            self.assertTrue(item.path.is_dir() and item.slot.is_dir())
            item.call("status", "--json", error="stale fixture lease")
            refused_booking(cli, "lost", "slot occupied")
            with Booking(cli, "working") as other:
                self.check_booking(other)

    def test_lease_same_slot_race(self):
        with launcher(self) as cli:
            pending = [Booking(cli, "shared") for _ in range(2)]
            admitted = []
            try:
                for item in pending:
                    try:
                        admitted.append(item.ready())
                    except AssertionError as exc:
                        self.assertIn("slot occupied", str(exc))
                self.assertEqual(len(admitted), 1)
                self.check_booking(admitted[0])
                self.assertEqual(len(cli.phones()), 1)
            finally:
                for item in pending:
                    if not item.closed:
                        item.end()
            self.assertEqual(cli.phones(), [])

    def test_lease_pinned_directory(self):
        with launcher(self) as cli, Booking(cli, "pinned") as item:
            other = cli.home / "moved"
            if sys.platform == "win32":
                # Neither the device directory nor the generation directory
                # can be renamed while the worker holds its Windows handles.
                for original in (item.path, item.path.parent):
                    with self.assertRaises(PermissionError):
                        original.rename(other)
                self.check_booking(item)
            else:
                # A directory fd does not prevent rename on POSIX.
                item.path.rename(other)
                item.path.mkdir()
                sentinel = item.path / "keep"
                sentinel.write_bytes(b"replacement")
                item.end(error="stale fixture lease")
                self.assertEqual(sentinel.read_bytes(), b"replacement")
                self.assertTrue((other / "identity").is_file() and item.slot.is_dir())

    def test_bad_images_do_not_enter_guest(self):
        src = (self.guests / "hello.macho").read_bytes()
        pos = 32
        offsets = {}
        for _ in range(struct.unpack_from("<I", src, 16)[0]):
            command, size = struct.unpack_from("<II", src, pos)
            offsets[command] = pos
            pos += size
        self.assertIn(0x80000028, offsets)
        self.assertIn(0x32, offsets)
        cases = [
            (4, 0x01000007, "expected thin ARM64 Mach-O"),
            (8, 2, "unsupported ARM64 subtype"),
            (12, 6, "expected MH_EXECUTE"),
            (36, 0, "bad load command size"),
            (offsets[0x32] + 8, 2, "expected iOS Simulator platform"),
            (offsets[0x80000028] + 8, 0, "entry outside __text"),
        ]
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp) / "unsupported guest.macho"
            for off, value, why in cases:
                with self.subTest(why=why):
                    data = bytearray(src)
                    struct.pack_into("<I", data, off, value)
                    path.write_bytes(data)
                    self.assertEqual(self.invoke(path, 65), f"arm64host: {why}")
            path.write_bytes(src[:16])
            self.assertEqual(self.invoke(path, 65), "arm64host: truncated Mach-O")
        print(f"rejected {len(cases) + 1} invalid images before translation", flush=True)


def verify_inputs(root):
    rows = (root / "SHA256SUMS").read_text().splitlines()
    files = set()
    for line in rows:
        digest, name = line.split()
        if name not in DYNAMIC_FILES | STARTUP_FILES | RUNTIME_FILES | THREAD_FILES | CACHE_FILES | BUNDLE_FILES and not re.fullmatch(r"[a-z]+\.macho", name):
            raise ValueError("invalid fixture name")
        if hashlib.sha256((root / name).read_bytes()).hexdigest() != digest:
            raise ValueError(f"fixture mismatch: {name}")
        if name in files:
            raise ValueError(f"duplicate fixture: {name}")
        files.add(name)
        print(name, digest, flush=True)
    if files != EXPECTED_GUESTS:
        raise ValueError("incomplete fixture set")
    return files


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    parser.add_argument("host", type=Path)
    parser.add_argument("guests", type=Path)
    parser.add_argument("--windows-on-arm", action="store_true",
                        help="require ARM64 Windows running the x64 host under emulation")
    args, tests = parser.parse_known_args()
    Execution.host = args.host.resolve()
    Execution.guests = args.guests.resolve()
    Execution.windows_on_arm = args.windows_on_arm
    verify_inputs(Execution.guests)
    unittest.main(argv=[sys.argv[0], *tests], verbosity=2)
