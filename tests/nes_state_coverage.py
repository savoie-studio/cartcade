#!/usr/bin/env python3
"""Checks that the NES save state covers the whole machine.

Every file-level or static variable that can change, in cores/nes/src/nes.c
and in the adapter cores/nes/nes_core.c that includes it, must be either
saved (listed in NES_STATE in nes_core.c) or excluded on purpose (listed
after NES_STATE_EXCLUDED, with a reason).
A variable in neither list, or in both, fails the check. It uses clang's
syntax tree, so it sees every declaration, including ones declared several
to a line.

Usage: python3 tests/nes_state_coverage.py   (needs clang, or the Zig that ./build.sh installs)
"""
import json
import pathlib
import re
import subprocess
import sys

from c_syntax_tree import syntax_tree

ROOT = pathlib.Path(__file__).resolve().parent.parent
SRC = ROOT / "cores/nes/src/nes.c"
ADAPTER = ROOT / "cores/nes/nes_core.c"


def declared_variables():
    # nes_core.c includes src/nes.c, so one tree holds both files.
    tree = syntax_tree(ADAPTER, "NES state coverage")
    found = {}

    def walk(node, depth):
        kind = node.get("kind")
        storage = node.get("storageClass")
        if kind == "VarDecl" and storage != "extern" and (depth == 1 or storage == "static"):
            qual = node["type"]["qualType"]
            base = qual.split("[")[0]
            # Read-only tables can't hold machine state; "const u8 *" is a
            # changeable pointer to read-only data, so it still counts.
            if not (base.startswith("const ") and "*" not in base):
                found[node["name"]] = qual
        for child in node.get("inner", []) or []:
            walk(child, depth + 1)

    walk(tree, 0)
    return found


def adapter_lists():
    text = ADAPTER.read_text()
    m = re.search(r"#define NES_STATE\(X\)(.*?)\n\n", text, re.S)
    saved = re.findall(r"X\((\w+)\)", m.group(1))
    m = re.search(r"NES_STATE_EXCLUDED:(.*?)\*/", text, re.S)
    excluded = re.findall(r"\w+", m.group(1))
    return saved, excluded


def main():
    declared = declared_variables()
    saved, excluded = adapter_lists()
    problems = []
    dup = {v for v in saved if saved.count(v) > 1}
    for v in sorted(dup):
        problems.append(f"saved twice: {v}")
    for v in sorted(set(saved) & set(excluded)):
        problems.append(f"both saved and excluded: {v}")
    for v in sorted(declared):
        if v not in saved and v not in excluded:
            problems.append(f"not covered: {v} ({declared[v]})")
    for v in sorted(set(saved) | set(excluded)):
        if v not in declared:
            problems.append(f"listed but not declared: {v}")
    print(f"{len(declared)} variables in nes.c and nes_core.c: {len(set(saved))} saved, "
          f"{len(set(excluded))} excluded")
    for p in problems:
        print("FAIL ", p)
    print("PASS" if not problems else f"{len(problems)} problem(s)")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
