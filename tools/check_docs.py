#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Check local links, headings and runnable test names in contributor docs."""

import ast
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[1]


def check():
    suite = ast.parse((ROOT / "tests/verify.py").read_text(encoding="utf-8"))
    methods = {node.name for node in ast.walk(suite) if isinstance(node, ast.FunctionDef)}
    for doc in sorted([*ROOT.glob("*.md"), *ROOT.glob("docs/*.md"), *ROOT.glob(".github/*.md")]):
        body = doc.read_text(encoding="utf-8")
        for test in re.findall(r"Execution\.(test_\w+)", body):
            if test not in methods:
                raise ValueError(f"{doc.name} names an unknown test {test}")
        for ref in re.findall(r"\]\(([^)]+)\)", body):
            if ref.startswith("https://"):
                continue
            name, _, anchor = ref.partition("#")
            target = (doc.parent / name).resolve() if name else doc
            if not target.is_relative_to(ROOT) or not target.is_file():
                raise ValueError(f"{doc.name} has a broken link {ref}")
            if anchor:
                headings = [s.lstrip("# ").lower() for s in target.read_text(encoding="utf-8").splitlines()
                            if s.startswith("#")]
                if anchor not in {re.sub("[^a-z0-9 -]", "", h).replace(" ", "-") for h in headings}:
                    raise ValueError(f"{doc.name} links to a missing heading {ref}")
        print("checked", doc.name)


if __name__ == "__main__":
    check()
