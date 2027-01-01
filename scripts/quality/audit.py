"""Collect reproducible pre-format measurements and reject newly introduced diagnostics."""

from collections import Counter
import csv
import hashlib
from importlib.metadata import version
import io
import json
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import zipfile

from c_metrics import measure, new_parser
from formatting import executable, measure_format, source_batches
from format_sources import check_equivalence, formatted
from scope import C_INPUTS, EXCLUSIONS, build_inputs, inventory, materialize, source_kind

BASE = "6b1cfc71ee8fc246dbc6a823a2e11473c60fc03c"
HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
OUTPUT = ROOT / "build" / "quality"


def dependencies():
    for line in (HERE / "requirements.txt").read_text(encoding="utf-8").splitlines():
        package, pin = line.split("==")
        if version(package) != pin:
            raise RuntimeError(f"Expected {line}, found {version(package)}")


def reference():
    """Read the exact reviewed tree into memory. No checkout or branch update."""
    blob = subprocess.check_output(["git", "archive", "--format=zip", BASE], cwd=ROOT)
    with zipfile.ZipFile(io.BytesIO(blob)) as archive:
        if archive.comment.decode("ascii") != BASE:
            raise ValueError("Missing or wrong baseline revision")
        return {f.filename: archive.read(f) for f in archive.infolist() if not f.is_dir()}


def python_warnings(directory, names):
    """Use explicit files and the pinned rules in both trees. Exit 2 is a tool failure."""
    tool = executable("ruff")
    for batch in source_batches(names):
        result = subprocess.run(
            [
                tool,
                "check",
                "--no-cache",
                "--no-fix",
                "--config",
                HERE / "ruff.toml",
                "--output-format=json",
                "--",
                *batch,
            ],
            cwd=directory,
            stdout=subprocess.PIPE,
            check=False,
        )
        yield from ruff_diagnostics(directory, batch, result)


def ruff_diagnostics(directory, batch, result):
    """Accept only reports consistent with this invocation's status and inputs."""
    if result.returncode not in {0, 1}:
        raise RuntimeError(f"Ruff failed with status {result.returncode}")
    reports = json.loads(result.stdout)
    if not isinstance(reports, list) or bool(reports) != bool(result.returncode):
        raise ValueError("Inconsistent Ruff output")
    for item in reports:
        path = Path(item["filename"]).relative_to(directory).as_posix()
        if path not in batch or item["code"] == "E902":
            raise ValueError(f"Bad Ruff input: {path}")
        yield path, item["location"]["row"], item["code"], item["message"]


def write_table(directory, name, fields, rows):
    with (directory / name).open("w", encoding="utf-8", newline="") as stream:
        writer = csv.writer(stream, lineterminator="\n")
        writer.writerow(fields.split())
        writer.writerows(rows)


def write_json_report(path, report, **options):
    """Keep report line endings independent of the host, as for CSV tables."""
    text = json.dumps(report, indent=2, **options)
    path.write_text(text + "\n", encoding="utf-8", newline="\n")


def source_lines(data, kind):
    """Use Ruff's Python line numbers and tree-sitter's LF rows for C.

    Leave CR bytes in the hashed line as before, including the CR in CRLF.
    An empty row after a final newline can carry an end-of-input diagnostic.
    """
    if kind == "python" and b"\r" in data:
        return re.split(rb"\n|(?<=\r)(?!\n)", data)
    return data.split(b"\n")


def scope_row(name, data, kind, *, direct, included, probes):
    reason = EXCLUSIONS.get(kind, "")
    lines = None
    if not reason:
        rows = source_lines(data, kind)
        lines = len(rows) - int(not rows[-1])
    usage = ""
    if name in direct:
        usage = "Makefile"
    elif name in included:
        usage = "include"
    elif name in probes:
        usage = "test/CI reference"
    elif kind in C_INPUTS:
        usage = "check manually"
    state = "対象外" if reason else "未確認"
    return name, kind, state, reason, usage, lines


def check_source_copy(files, c_names, python, c_warnings):
    """Consume both tool reports while the same private source copy still exists."""
    with tempfile.TemporaryDirectory() as temp:
        scratch = Path(temp).resolve()
        materialize(scratch, files, names=python + c_names, error_prefix="")
        warnings = [*c_warnings, *python_warnings(scratch, python)]
        changes = list(measure_format(scratch, ROOT, c_names, python, warnings))
    return warnings, changes


def collect(files, directory):
    directory.mkdir(parents=True, exist_ok=True)
    direct, included, probes = build_inputs(files)
    parser = new_parser()
    functions, declarations, c_warnings, scope = [], [], [], []
    kinds = Counter()
    c_names, python = [], []
    for name, data in sorted(files.items()):
        kind = source_kind(name, data)
        kinds[kind] += 1
        scope.append(scope_row(name, data, kind, direct=direct, included=included, probes=probes))
        if kind == "python":
            python.append(name)
        elif kind in C_INPUTS:
            c_names.append(name)
            stats, docs, problems = measure(parser, data, kind == "header")
            functions.extend((name, *entry) for entry in stats)
            declarations.extend((name, *entry) for entry in docs)
            c_warnings.extend((name, row, code, "") for code, row in problems)
    if not functions or not python or not declarations or not direct:
        raise ValueError("Empty C, Python, header or build inventory")
    warnings, changes = check_source_copy(files, c_names, python, c_warnings)
    summary = summarize(scope, kinds, functions, declarations, warnings)
    summary["format"] = Counter(tool for _, tool in changes)
    write_table(directory, "format.csv", "path issue", changes)
    write_table(directory, "files.csv", "path kind review reason build lines", scope)
    write_table(directory, "functions.csv", "path function body_line lines depth", functions)
    write_table(directory, "headers.csv", "path kind line declaration", declarations)
    write_table(directory, "warnings.csv", "path line rule message", sorted(warnings))
    write_json_report(directory / "counts.json", summary, ensure_ascii=False, sort_keys=True)
    return fingerprints(files, warnings) + [((name, tool, "", ""), 1) for name, tool in changes]


def summarize(scope, kinds, functions, declarations, warnings):
    return {
        "tracked": len(scope),
        "excluded": sum(kinds[k] for k in EXCLUSIONS),
        "kinds": kinds,
        "rules": Counter(row[2] for row in warnings),
        "files_over_1000": sum((entry[-1] or 0) > 1000 for entry in scope),
        "functions": len(functions),
        "functions_over_80": sum(entry[-2] > 80 for entry in functions),
        "depth_over_3": sum(entry[-1] > 3 for entry in functions),
        "header_candidates": Counter(entry[1] for entry in declarations),
    }


def fingerprints(files, warnings):
    """Match diagnostics by path, rule, message, source line and multiplicity, not totals."""
    entries = []
    lines = {}
    for path, line, rule, message in warnings:
        if path not in lines:
            data = files[path]
            kind = source_kind(path, data)
            lines[path] = source_lines(data, kind)
        if not isinstance(line, int) or isinstance(line, bool) or not 1 <= line <= len(lines[path]):
            raise ValueError(f"Invalid diagnostic line for {path}: {line}")
        digest = hashlib.sha256(lines[path][line - 1]).hexdigest()
        entries.append(((path, rule, message, digest), line))
    return entries


def additions(before, after):
    allowance = Counter(key for key, _ in before)
    for key, line in after:
        if allowance[key]:
            allowance[key] -= 1
        else:
            yield key[0], line, key[1]


def prepare_reference(original):
    """Only the fixed historical copy contains these two Ruff parse barriers."""
    prepared = original.copy()
    for path, line in (("tests/test_web_blocks.py", 39), ("webui/app.py", 770)):
        lines = original[path].splitlines(keepends=True)
        statement = lines[line - 1]
        if statement.count(b";match=re.search(") != 1:
            raise ValueError(f"Unexpected reference at {path}:{line}")
        indent = statement[: len(statement) - len(statement.lstrip())]
        lines[line - 1] = statement.replace(b";match=", b"\n" + indent + b"match=")
        result = b"".join(lines)
        check_equivalence(path, original[path], result, "python")
        prepared[path] = result
    return prepared


def comparison_reference(prepared, changes, after):
    """Use exactly one baseline per file. Never pool raw and formatted allowances."""
    pending = {
        key[0]
        for key, _ in after
        if key[1] in {"clang-format", "ruff-format", "ruff-parse-blocked"}
    }
    return prepared | {name: data for name, data in changes.items() if name not in pending}


def validated_baseline():
    """Stop before measuring the candidate if the fixed tree no longer matches its inventory."""
    fixed = reference()
    collect(fixed, OUTPUT / "baseline")
    expected = json.loads((HERE / "baseline.json").read_text(encoding="utf-8"))
    observed = json.loads((OUTPUT / "baseline/counts.json").read_text(encoding="utf-8"))
    if observed != expected:
        raise ValueError("Baseline changed: inspect scope, versions and diagnostics")
    return fixed


def report_additions(before, after):
    """Keep every new diagnostic in the artifact and limit only the console preview."""
    revision = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=ROOT, text=True).strip()
    (OUTPUT / "revisions.txt").write_text(f"{BASE}\n{revision}\n", encoding="ascii", newline="\n")
    new = list(additions(before, after))
    write_table(OUTPUT, "new.csv", "path line rule", new)
    print(
        f"Comparison from {BASE}: {len(before)} diagnostics; current {len(after)}, new {len(new)}"
    )
    for path, line, code in new[:40]:
        print(f"{path}:{line}: {code}")
    return int(bool(new))


def main():
    dependencies()
    fixed = validated_baseline()
    after = collect(inventory(ROOT), OUTPUT / "candidate")
    prepared = prepare_reference(fixed)
    changes = formatted(prepared)
    reference_files = comparison_reference(prepared, changes, after)
    before = collect(reference_files, OUTPUT / "comparison")
    write_table(
        OUTPUT,
        "format-reference.csv",
        "path representation",
        [
            (name, "formatted" if reference_files[name] == data else "original")
            for name, data in sorted(changes.items())
        ],
    )
    return report_additions(before, after)


if __name__ == "__main__":
    sys.exit(main())
