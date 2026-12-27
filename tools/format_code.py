"""Formats all C++, C# and Python files, or with --check only names those that differ.

    python tools/format_code.py [--check]

Needs clang-format 23, CSharpier 1.0.3 (dotnet tool install -g csharpier --version 1.0.3) and Ruff on the PATH.
"""

import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
CHECK = "--check" in sys.argv


def files(*patterns):
    listed = subprocess.run(
        ["git", "ls-files", *patterns], cwd=ROOT, capture_output=True, text=True, check=True
    )
    return listed.stdout.split()


def run(*command):
    return subprocess.run(command, cwd=ROOT).returncode


# clang-format leaves out what .clang-format-ignore names
cpp = files("*.cpp", "*.hpp", "*.h", "*.cc", "*.inc")
cpp_mode = ["--dry-run", "--Werror"] if CHECK else ["-i"]
csharp_mode = "check" if CHECK else "format"
python_mode = ["--check"] if CHECK else []

codes = [
    run("clang-format", *cpp_mode, *cpp),
    run("csharpier", csharp_mode, *files("*.cs")),
    run("ruff", "format", *python_mode, "."),
]
sys.exit(max(codes))
