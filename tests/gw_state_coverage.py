#!/usr/bin/env python3
"""Checks that the Game & Watch save state covers the whole machine.

The core keeps all machine state in one struct, `gw` (type GW in
cores/gw/gw.h), and a save state is a copy of it. This check makes sure no
other variable can hold state: every changeable file-level or static
variable in cores/gw/*.c must be `gw` itself or be listed after
GW_STATE_EXCLUDED in cores/gw/gw_core.c, with the reason. It uses clang's
syntax tree, so it sees every declaration.

Usage: python3 tests/gw_state_coverage.py   (needs clang, or the Zig that ./build.sh installs)
"""
import json
import pathlib
import re
import subprocess
import sys

from c_syntax_tree import syntax_tree

ROOT = pathlib.Path(__file__).resolve().parent.parent
CORE = ROOT / "cores/gw"


def declared_variables():
    found = {}
    for src in sorted(CORE.glob("*.c")):

        def walk(node, depth):
            if node.get("kind") == "VarDecl" and (
                    depth == 1 or node.get("storageClass") == "static"):
                loc = node.get("loc", {})
                # Skip declarations that come from headers (extern declarations).
                if "includedFrom" not in loc and node.get("storageClass") != "extern":
                    qual = node["type"]["qualType"]
                    base = qual.split("[")[0]
                    if not (base.startswith("const ") and "*" not in base
                            or base.endswith("*const")):
                        found[node["name"]] = f"{src.name}: {qual}"
            for child in node.get("inner", []) or []:
                walk(child, depth + 1)

        walk(syntax_tree(src, "Game & Watch state coverage"), 0)
    return found


def excluded_list():
    text = (CORE / "gw_core.c").read_text()
    m = re.search(r"GW_STATE_EXCLUDED:(.*?)\*/", text, re.S)
    return re.findall(r"\w+", m.group(1)) if m else []


def main():
    declared = declared_variables()
    excluded = excluded_list()
    problems = []
    for v in sorted(declared):
        if v != "gw" and v not in excluded:
            problems.append(f"not covered: {v} ({declared[v]})")
    for v in sorted(set(excluded)):
        if v not in declared:
            problems.append(f"listed but not declared: {v}")
    if "gw" not in declared:
        problems.append("the machine struct gw was not found")
    print(f"{len(declared)} variables in cores/gw: gw saved, {len(set(excluded))} excluded")
    for p in problems:
        print("FAIL ", p)
    print("PASS" if not problems else f"{len(problems)} problem(s)")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
