#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Prepare the guest files shared by native CI jobs and the local Windows kit."""

import argparse
from pathlib import Path
import shutil
import sys

from fixture_source import ROOT, pack, verify

sys.path.insert(0, str(ROOT / "tests"))
from verify import verify_inputs


def stage_guests(guests, destination):
    files = verify_inputs(guests)
    if (guests / "source").exists():
        verify(guests / "source")
    # Never upload a build directory. It can also contain objects and logs.
    destination.mkdir(exist_ok=False)
    manifest = guests / "SHA256SUMS"
    shutil.copyfile(manifest, destination / manifest.name)
    for name in sorted(files):
        target = destination / name
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(guests / name, target)
    # Regenerate source and notices from this checkout even for CI downloads.
    pack(destination / "source")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("guests", type=Path)
    parser.add_argument("destination", type=Path)
    args = parser.parse_args()
    stage_guests(args.guests, args.destination)
