#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Stage a native Windows test kit into a new directory, without build objects."""

import argparse
from pathlib import Path
import shutil
import subprocess

from fixture_source import ROOT
from stage_guests import stage_guests


HOSTS = ["arm64host.exe", "libarm64jit.dll", "win64sim-server.exe", "win64sim.exe"]
SCRIPTS = ["verify.py", "prefix.py", "launcher.py"]
RUNTIMES = ["libgcc_s_seh-1.dll", "libstdc++-6.dll", "libwinpthread-1.dll"]
DEPENDENCIES = {
    "dynarmic": "external/dynarmic/LICENSE.txt",
    "fmt": "external/dynarmic/externals/fmt/LICENSE",
    "mcl": "external/dynarmic/externals/mcl/LICENSE",
    "robin-map": "external/dynarmic/externals/robin-map/LICENSE",
    "xbyak": "external/dynarmic/externals/xbyak/COPYRIGHT",
    "zycore": "external/dynarmic/externals/zycore/LICENSE",
    "zydis": "external/dynarmic/externals/zydis/LICENSE",
}


def stage(build, guests, destination, compiler_bin):
    sources = {name: build / name for name in HOSTS}
    sources.update({name: ROOT / "tests" / name for name in SCRIPTS})
    sources.update({name: compiler_bin / name for name in RUNTIMES})
    sources.update({name: ROOT / name for name in ("LICENSE", "NOTICE", "docs/dependencies.md")})
    sources.update({f"licenses/{name}.txt": ROOT / path for name, path in DEPENDENCIES.items()})
    for path in sources.values():
        if not path.is_file():
            raise FileNotFoundError(path)
    destination.mkdir(exist_ok=False)
    stage_guests(guests, destination / "guests")
    for name, src in sources.items():
        target = destination / name
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(src, target)
    compiler = subprocess.check_output([compiler_bin / "g++.exe", "--version"], text=True)
    (destination / "compiler.txt").write_text(compiler, encoding="utf-8")


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__)
    for arg in ("build", "guests", "destination"):
        ap.add_argument(arg, type=Path)
    args = ap.parse_args()
    compiler = shutil.which("g++.exe")
    if not compiler:
        ap.error("put MSYS2 ucrt64/bin on PATH")
    stage(args.build, args.guests, args.destination, Path(compiler).parent)
