"""Format maintained C, Python and Web sources, after two identical passes on private copies."""

import ast
import json
import re
from pathlib import Path
import subprocess
import sys
import tempfile

from formatting import executable, source_batches
from scope import C_INPUTS, inventory, materialize, source_kind

ROOT = Path(__file__).resolve().parents[2]
# Preserve spelling inside literals. Splice logical lines before tokenizing preprocessing input.
C_TOKEN = re.compile(
    rb"""(?:u8|[LuU])?(?:"(?:\\.|[^"\\])*"|'(?:\\.|[^'\\])*')"""
    rb"|//[^\n]*|/\*[\s\S]*?\*/"
    rb"|[a-zA-Z_]\w*|(?:[0-9]|\.[0-9])(?:[eEpP][+-]|[\w.])*"
    rb"|>>=|<<=|\.\.\.|->|\+\+|--|<<|>>|&&|\|\||##|[!=<>+\-*/%&|^]=|\S"
)


def c_tokens(source):
    logical = source.replace(b"\\\n", b"")
    for match in C_TOKEN.finditer(logical):
        word = match[0]
        if word.startswith((b"//", b"/*")):
            word = b" ".join(word.split())
        yield word


def directives(source):
    """Retain preprocessing boundaries and the distinction between function/object macros."""
    for line in source.replace(b"\\\n", b"").split(b"\n"):
        if line.lstrip().startswith(b"#"):
            function = bool(re.match(rb"\s*#\s*define\s+\w+\(", line))
            yield function, tuple(c_tokens(line))


def check_equivalence(path, before, after, language):
    if language == "python":
        if ast.dump(ast.parse(before, filename=path)) != ast.dump(ast.parse(after, filename=path)):
            raise ValueError(f"Python syntax tree changed: {path}")
    elif list(c_tokens(before)) != list(c_tokens(after)) or list(directives(before)) != list(
        directives(after)
    ):
        raise ValueError(f"C tokens changed: {path}")


def targets(files):
    groups = {"c": [], "python": []}
    for name, data in sorted(files.items()):
        kind = source_kind(name, data)
        if kind in C_INPUTS:
            groups["c"].append(name)
        elif kind == "python":
            groups["python"].append(name)
    if not all(groups.values()):
        raise ValueError("Missing C or Python inputs")
    return groups


def apply_tools(root, groups):
    tools = {
        "c": [executable("clang-format"), f"--style=file:{ROOT / '.clang-format'}", "-i"],
        "python": [
            executable("ruff"),
            "format",
            "--no-cache",
            "--config",
            ROOT / "scripts/quality/ruff.toml",
        ],
    }
    for language, paths in groups.items():
        for batch in source_batches(paths, limit=50):
            subprocess.run(
                [*tools[language], "--", *batch],
                cwd=root,
                check=True,
                timeout=90,
                stdout=subprocess.DEVNULL,
            )


def source_delta(root, groups, files, first):
    """Check every second-pass result, including paths untouched by the first pass."""
    changes = {}
    for language, paths in groups.items():
        for name in paths:
            candidate = first[name]
            if candidate != (root / name).read_bytes():
                raise ValueError(f"Second formatting pass changed {name}")
            if candidate != files[name]:
                check_equivalence(name, files[name], candidate, language)
                changes[name] = candidate
    return changes


def formatted(files):
    """Return only modified paths. Neither the first nor the second pass touches the checkout."""
    groups = targets(files)
    with tempfile.TemporaryDirectory() as temp:
        root = Path(temp).resolve()
        for paths in groups.values():
            materialize(root, files, names=paths, error_prefix="Invalid source path: ")
        apply_tools(root, groups)
        first = {name: (root / name).read_bytes() for paths in groups.values() for name in paths}
        apply_tools(root, groups)
        return source_delta(root, groups, files, first)


def web_inputs(files):
    """Select UTF-8 sources and require all three Web languages before running Node."""
    languages = {"javascript", "html", "css"}
    selected = {name: source_kind(name, data) for name, data in files.items()}
    inputs = {
        name: files[name].decode("utf-8") for name, kind in selected.items() if kind in languages
    }
    if not languages.issubset(selected.values()):
        raise ValueError("Missing Web inputs")
    return inputs


def web_delta(inputs, output):
    """Validate every path and value before returning any changed bytes."""
    outputs = json.loads(output.decode("utf-8"))
    if not isinstance(outputs, dict) or outputs.keys() != inputs.keys():
        raise ValueError("Incomplete Web formatter result")
    changes = {}
    for name, value in outputs.items():
        if not isinstance(value, str) or not value.strip():
            raise ValueError(f"Empty Web output: {name}")
        if value != inputs[name]:
            changes[name] = value.encode("utf-8")
    return changes


def web_changes(files):
    """Only publish validated output for the same tracked Web inventory."""
    inputs = web_inputs(files)
    result = subprocess.run(
        ["node", str(ROOT / "scripts/quality/web/format.cjs")],
        input=json.dumps(inputs).encode("utf-8"),
        stdout=subprocess.PIPE,
        check=True,
        timeout=90,
    )
    return web_delta(inputs, result.stdout)


def publish(root, files, changes):
    """Avoid clobbering concurrent edits or writing through links. Preserve executable modes."""
    for name in changes:
        path = root / name
        if (
            path.resolve(strict=True) != path
            or path.stat().st_nlink != 1
            or path.read_bytes() != files[name]
        ):
            raise ValueError(f"Source changed during formatting or linked: {name}")
    for name, data in changes.items():
        (root / name).write_bytes(data)


def main():
    import argparse
    from audit import dependencies

    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--write", action="store_true", help="apply the validated diff")
    args = parser.parse_args()
    dependencies()
    files = inventory(ROOT)
    changes = formatted(files)
    changes.update(web_changes(files))
    for name in sorted(changes):
        print(name)
    print(f"{len(changes)} files differ, second pass clean")
    if args.write:
        publish(ROOT, files, changes)
        return 0
    return int(bool(changes))


if __name__ == "__main__":
    sys.exit(main())
