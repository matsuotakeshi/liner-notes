"""Read-only formatting measurements on isolated copies of tracked sources."""

from pathlib import Path
import re
import subprocess
import sys


def executable(name):
    return Path(sys.executable).parent / (name + ".exe" if sys.platform == "win32" else name)


def source_batches(names, *, limit=60):
    """Keep input order. Read-only checks use 60 paths, copy formatters use fewer."""
    if limit < 1:
        raise ValueError("Expected a positive source batch size")
    for start in range(0, len(names), limit):
        yield names[start : start + limit]


def format_report(tool, batch, pattern, result):
    """Validate one formatter response before exposing any paths from this batch."""
    if result.returncode == 0:
        return []
    matches = {Path(name).as_posix() for name in re.findall(pattern, result.stdout, re.M)}
    if result.returncode != 1 or not matches or not matches.issubset(batch):
        raise RuntimeError(f"Unexpected {tool.name} output: {result.stdout[:250]}")
    for line in result.stdout.splitlines():
        if "error:" in line and "[-Wclang-format-violations]" not in line:
            raise RuntimeError(f"Unexpected formatter error: {line[:250]}")
    return sorted(matches)


def changed_files(root, names, command, pattern):
    for batch in source_batches(names):
        result = subprocess.run(
            [*command, "--", *batch],
            cwd=root,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            encoding="utf-8",
            check=False,
        )
        yield from format_report(command[0], batch, pattern, result)


def measure_format(root, config, c_names, python_names, warnings):
    blocked = {path for path, _, code, _ in warnings if code == "invalid-syntax"}
    if not c_names or not python_names or not blocked.issubset(python_names):
        raise ValueError("Invalid formatting inventory")
    clang = [
        executable("clang-format"),
        f"--style=file:{config / '.clang-format'}",
        "--dry-run",
        "--Werror",
        "--ferror-limit=1",
    ]
    ruff = [
        executable("ruff"),
        "format",
        "--check",
        "--no-cache",
        "--config",
        config / "scripts/quality/ruff.toml",
    ]
    eligible = [name for name in python_names if name not in blocked]
    for name in changed_files(
        root, c_names, clang, r"^(.+?):\d+:\d+: error: code should be clang-formatted "
    ):
        yield name, "clang-format"
    for name in changed_files(root, eligible, ruff, r"^Would reformat: (.+)$"):
        yield name, "ruff-format"
    for name in sorted(blocked):
        yield name, "ruff-parse-blocked"
