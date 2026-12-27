# SPDX-License-Identifier: GPL-3.0-or-later
"""Give the SDK-free prepare fixture the entry layout of an ARM64 MH_DYLINKER.

LLD's Mach-O driver does not implement -dylinker. Keep its linked image,
section offsets and instructions intact. Use the reserved header padding
for one ARM_THREAD_STATE64 instead of LC_MAIN.
"""
from pathlib import Path
import struct
import sys


def convert(data, rebase=False):
    magic, cpu, subtype, kind, count, size, flags, _ = struct.unpack_from("<8I", data)
    if (magic, cpu, subtype, kind) != (0xfeedfacf, 0x100000c, 0, 2):
        raise ValueError("not an ARM64 executable")
    pos, end = 32, 32 + size
    base = entry = code = None
    commands = []
    for _ in range(count):
        op, length = struct.unpack_from("<II", data, pos)
        if length < 8 or length % 8 or pos + length > end:
            raise ValueError("bad command")
        cmd = data[pos:pos+length]
        pos += length
        if op == 0x19:
            name = cmd[8:24].rstrip(b"\0")
            if name == b"__PAGEZERO":
                continue
            if name == b"__TEXT":
                base, = struct.unpack_from("<Q", cmd, 24)
                if cmd[72:88].rstrip(b"\0") != b"__text":
                    raise ValueError("missing first instruction section")
                code, = struct.unpack_from("<I", cmd, 72 + 48)
            elif rebase and name in (b"__DATA_CONST", b"__DATA"):
                pass
            elif name != b"__LINKEDIT":
                raise ValueError("prepare must be self-contained")
        elif op == 0x80000028:  # LC_MAIN
            entry, = struct.unpack_from("<Q", cmd, 8)
            continue
        elif op == 0xe:  # LC_LOAD_DYLINKER becomes LC_ID_DYLINKER
            struct.pack_into("<I", cmd, 0, 0xf)
        elif op == 0x80000022:  # LC_DYLD_INFO_ONLY
            if any(struct.unpack_from("<8I", cmd, 8)[1::2]):
                raise ValueError("prepare has unresolved fixups")
        elif rebase and op == 0x80000034:
            chains, length = struct.unpack_from("<II", cmd, 8)
            start, = struct.unpack_from("<I", data, chains + 4)
            offset = chains + start
            n, guard = struct.unpack_from("<II", data, offset)
            if not 3 <= n <= 6 or guard or start + 4 * (1 + n) > length:
                raise ValueError("unexpected page-zero fixups")
            # Drop __PAGEZERO from the segment index, preserving all VM
            # offsets and references relative to starts_in_image.
            struct.pack_into("<I", data, offset, n - 1)
            data[offset + 4:offset + 4*n] = data[offset + 8:offset + 4*n + 4]
            struct.pack_into("<I", data, offset + 4*n, 0)
        elif rebase and op == 0x80000033:
            pass
        elif op not in (2, 0xb, 0x1b, 0x26, 0x29, 0x32):
            raise ValueError(f"unsupported linker command {op:#x}")
        commands.append(cmd)
    if pos != end or not base or not code or not entry or entry < code:
        raise ValueError("missing layout")
    # ARM_THREAD_STATE64, 68 32-bit words. PC follows x0..x28, FP, LR, SP.
    commands.append(struct.pack("<4I", 5, 288, 6, 68) + bytes(32 * 8)
                    + struct.pack("<QQ", base + entry, 0))
    body = b"".join(commands)
    if 32 + len(body) > code or any(data[end:32+len(body)]):
        raise ValueError("not enough zeroed header padding")
    struct.pack_into("<4I", data, 12, 7, len(commands), len(body), flags & ~0x200000)
    data[32:32+len(body)] = body
    return data


if __name__ == "__main__":
    Path(sys.argv[2]).write_bytes(convert(bytearray(Path(sys.argv[1]).read_bytes()),
                                          sys.argv[3:] == ["--rebase"]))
