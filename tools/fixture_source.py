#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Ship the exact guest sources with the cross-host CI fixtures."""

import argparse
import hashlib
import io
from pathlib import Path
import subprocess
import tarfile


# The guest build has no external submodule, runtime or SDK inputs.
INPUTS = ["LICENSE", "NOTICE", "tests", "host/simfb/protocol.h", "host/arm64jit/kernel.def", "host/arm64jit/system.def"]
ROOT = Path(__file__).resolve().parents[1]


def git(*args):
    return subprocess.check_output(["git", *args], cwd=ROOT)


def expected():
    revision = git("rev-parse", "HEAD").decode().strip()
    return revision, git("archive", "--format=tar", revision, "--", *INPUTS)


def verify(directory):
    revision, original = expected()
    if (directory / "REVISION").read_text().strip() != revision:
        raise ValueError("guest sources belong to a different revision")
    # The Git tar stream is produced on Linux. Read as data, never extract a
    # downloaded archive over the checkout, and allow Git version differences.
    def files(stream):
        result = {}
        with tarfile.open(fileobj=io.BytesIO(stream), mode="r:") as archive:
            for item in archive:
                if item.isdir():
                    continue
                if not item.isfile() or item.name in result:
                    raise ValueError("unexpected source archive member")
                result[item.name] = hashlib.sha256(archive.extractfile(item).read()).digest()
        return result
    if files((directory / "fixtures.tar").read_bytes()) != files(original):
        raise ValueError("guest source archive differs from the checkout")
    for name in ("LICENSE", "NOTICE"):
        if (directory / name).read_bytes() != git("show", f"{revision}:{name}"):
            raise ValueError(f"mismatched {name}")
    print(f"Guest sources and notices verified at {revision}")


def pack(directory):
    git("diff", "--exit-code", "HEAD", "--", *INPUTS)
    revision, stream = expected()
    directory.mkdir(parents=True, exist_ok=False)
    (directory / "REVISION").write_bytes((revision + "\n").encode("ascii"))
    (directory / "fixtures.tar").write_bytes(stream)
    for name in ("LICENSE", "NOTICE"):
        (directory / name).write_bytes(git("show", f"{revision}:{name}"))
    verify(directory)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("operation", choices=["pack", "verify"])
    parser.add_argument("directory", type=Path)
    args = parser.parse_args()
    (pack if args.operation == "pack" else verify)(args.directory)
