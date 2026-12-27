# SPDX-License-Identifier: GPL-3.0-or-later
"""Expose an actual LLD rebased function pointer as S_MOD_INIT_FUNC_POINTERS.

With chained fixups LLD normally replaces mod-init inputs with 32-bit
offsets. This preserves the older pointer layout in a single test library.
"""
from pathlib import Path
import struct
import sys


def convert(blob):
    pos = 32
    changed = 0
    for _ in range(struct.unpack_from("<I", blob, 16)[0]):
        op, size = struct.unpack_from("<II", blob, pos)
        if op == 0x19:
            for i in range(struct.unpack_from("<I", blob, pos + 64)[0]):
                sec = pos + 72 + i * 80
                name, parent, _, length = struct.unpack_from("<16s16sQQ", blob, sec)
                if name.rstrip(b"\0") != b"__ctor_ptr":
                    continue
                if parent.rstrip(b"\0") != b"__DATA_CONST" or length != 8:
                    raise ValueError("wrong constructor section")
                struct.pack_into("<16s", blob, sec, b"__mod_init_func")
                struct.pack_into("<I", blob, sec + 64, 9)
                changed += 1
        pos += size
    if changed != 1:
        raise ValueError("expected one rebased initializer section")
    return blob


if __name__ == "__main__":
    Path(sys.argv[2]).write_bytes(convert(bytearray(Path(sys.argv[1]).read_bytes())))
