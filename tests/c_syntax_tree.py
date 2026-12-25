"""Clang syntax trees for the state-coverage checks.

Uses clang if it is on PATH, otherwise the Zig compiler that ./build.sh
installs (zig cc is clang). With neither, the check is skipped with a note
instead of failing, like the other checks that need something from outside
the project.
"""
import json
import pathlib
import shutil
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
ZIG_PYTHON = ROOT / ".tools/venv/bin/python"


def _compiler():
    if shutil.which("clang"):
        return ["clang"]
    if ZIG_PYTHON.exists():
        probe = subprocess.run([str(ZIG_PYTHON), "-c", "import ziglang"], capture_output=True)
        if probe.returncode == 0:
            return [str(ZIG_PYTHON), "-m", "ziglang", "cc"]
    return None


def syntax_tree(src, name, flags=()):
    """The JSON syntax tree of one C file. Exits with a SKIP note when no
    compiler is available. `flags` are more compiler options."""
    cc = _compiler()
    if cc is None:
        print(f"SKIP {name}: needs clang on PATH, or run ./build.sh once to install Zig")
        sys.exit(0)
    tree = ["-fsyntax-only", "-w", "-Xclang", "-ast-dump=json"]
    out = subprocess.run(cc + tree + [*flags, str(src)], capture_output=True, text=True)
    if out.returncode != 0:
        print(out.stderr)
        raise SystemExit(f"{src}: the compiler could not read this file")
    return json.loads(out.stdout)
