"""Compare behavior against the reviewed pre-format release in private temporary roots."""

import hashlib
from itertools import product
import os
from pathlib import Path
import shutil
import signal
import subprocess
import sys
import tempfile
import time

from audit import BASE, OUTPUT, ROOT, reference, write_json_report
from scope import inventory, materialize

DRIVER = ROOT / "tests/behavior_capture.py"
BUILD = ["make", "-j2", "CC=clang", "SQLITE_CFLAGS=", "SQLITE_LIBS=-lsqlite3", "runtime"]
NUMERIC_TEST = "tests/test_mmm_numbers.c"
NUMERIC_SOURCE = "src/mmm_input.c"


def numeric_command(source=NUMERIC_SOURCE):
    """Use the same flags and test driver for the control and the altered source."""
    return [
        "clang",
        "-std=c11",
        "-Wall",
        "-Wextra",
        "-Werror",
        "-Isrc",
        NUMERIC_TEST,
        source,
        "-o",
        "numbers",
    ]


def observation_timezone(start):
    """Start inside the 12:00..18:00 greeting period, including across UTC midnight."""
    # POSIX TZ expresses the hours added to local time to obtain UTC.
    return f"UTC{time.gmtime(start).tm_hour - 13:+d}"


def station_timezone(zone):
    """Map the fixed POSIX offset to an IANA zone accepted by both BBS builds."""
    offset = int(zone.removeprefix("UTC"))
    return f"Etc/GMT{offset:+d}" if offset else "UTC"


def run(root, args, *, zone=None):
    env = None
    if zone:
        env = {**os.environ, "TZ": zone, "LINER_BEHAVIOR_ZONE": station_timezone(zone)}
    subprocess.run(args, cwd=root, check=True, timeout=300, env=env)


def digest(data):
    return hashlib.sha256(data).hexdigest()


def manifest(folder):
    return {
        path.relative_to(folder).as_posix(): digest(path.read_bytes())
        for path in sorted(folder.rglob("*"))
        if path.is_file()
    }


def compare(before, after):
    """Report only the affected observation, never user text or credentials."""
    if not before:
        raise ValueError("No observations")
    for name in sorted(before.keys() | after.keys()):
        if before.get(name) != after.get(name):
            raise ValueError(f"Different or missing observation: {name}")


def test_detector():
    line = b"MENU  \x1b[0m\r\n"
    for value in (line.replace(b"  ", b" "), line.replace(b"\r", b""), line.replace(b"\x1b", b"")):
        try:
            compare({"menu": digest(line)}, {"menu": digest(value)})
        except ValueError:
            continue
        raise AssertionError("Lost significant terminal bytes")


def build(root, files):
    materialize(root, files)
    shutil.copyfile(ROOT / NUMERIC_TEST, root / NUMERIC_TEST)
    run(root, BUILD)
    run(root, numeric_command())
    run(root, ["./numbers"])


def altered_number_source(src):
    """Change the rejected suffix case only if the reference has one matching return."""
    line = b"return end && !*end;"
    if src.count(line) != 1:
        raise ValueError("Expected exactly one numeric result in the fixed reference")
    return src.replace(line, b"if(end && *end){ *out=99; } " + line)


def reject_numeric_mutation(root):
    """Prove that a change to a rejected input's output alone breaks the numeric contract."""
    changed = root / "changed.c"
    changed.write_bytes(altered_number_source((root / NUMERIC_SOURCE).read_bytes()))
    run(root, numeric_command(changed.name))
    result = subprocess.run(["./numbers"], cwd=root, capture_output=True, timeout=10)
    if result.returncode != -signal.SIGABRT or b"value == cases[i].value" not in result.stderr:
        raise AssertionError("Missing rejection of altered output on failure")
    print("PASS altered numeric output rejected")


def expected_captures():
    """Keep the required combinations independent of the shared capture driver."""
    interfaces = (
        "rtbbs",
        "mmm",
        "mash",
        "ktbbs",
        "big-model",
        "wani-bbs",
        "net-cock",
        "vs",
        "wwiv",
        "erika-k",
    )
    names = {"flat.json", "sqlite.json", "structured.json"}
    for ui, language in product(interfaces, ("ja", "en")):
        prefix = f"{ui}-{language}"
        names.update(f"{prefix}-{mode}.txt" for mode in ("open", "approval"))
        for width, step in product((40, 80, 120), ("menu", "selector", "return")):
            names.add(f"{prefix}-{width}-{step}.bin")
    return names


def check_captures(result):
    """Reject matching gaps in both builds, including substitutions of the same type."""
    expected = expected_captures()
    missing = expected - result.keys()
    if missing:
        raise ValueError(f"Missing capture: {min(missing)}")
    if result.keys() != expected:
        raise ValueError("Unexpected capture")
    if digest(b"") in result.values():
        raise ValueError("Empty capture")


def observe(root, seed, output, *, zone):
    run(
        root,
        [sys.executable, "-B", DRIVER, "capture", seed, root.parent / f"{root.name}-work", output],
        zone=zone,
    )
    result = manifest(output)
    check_captures(result)
    run(
        root,
        [
            sys.executable,
            "-B",
            "tests/test_board_reachability.py",
            "./runtime",
            "--display-resources",
        ],
    )
    return result


def metadata():
    commands = {
        "head": ["git", "rev-parse", "HEAD"],
        "compiler": ["clang", "--version"],
        "sqlite": ["pkg-config", "--modversion", "sqlite3"],
        "openssl": ["pkg-config", "--modversion", "openssl"],
    }
    details = {
        key: subprocess.check_output(command, cwd=ROOT, text=True).splitlines()[0]
        for key, command in commands.items()
    }
    return dict(
        details,
        reference=BASE,
        python=sys.version,
        build=BUILD,
        numeric=numeric_command(),
        driver=digest(DRIVER.read_bytes()),
        clock="UTC",
        locale="C.UTF-8",
    )


def check_pair(tmp, report):
    previous, current, seed = (tmp / name for name in ("previous", "current", "seed"))
    build(previous, reference())
    reject_numeric_mutation(previous)
    build(current, inventory(ROOT))
    # Choose once, after both builds. Keep the actual greeting in each byte comparison.
    zone = observation_timezone(time.time())
    report["observation_timezone"] = zone
    report["station_timezone"] = station_timezone(zone)
    run(previous, [sys.executable, "-B", DRIVER, "seed", seed], zone=zone)
    initial = manifest(seed)
    for root in (previous, current):
        print(f"Comparing {root.name}", flush=True)
        observed = observe(root, seed, tmp / f"{root.name}-output", zone=zone)
        compare(initial, manifest(seed))
        report[root.name] = observed
    compare(report["previous"], report["current"])


def main():
    if not __debug__ or os.environ.get("PYTHONOPTIMIZE"):
        raise RuntimeError("Run with assertions enabled")
    os.environ.update(TZ="UTC", LC_ALL="C.UTF-8")
    test_detector()
    OUTPUT.mkdir(parents=True, exist_ok=True)
    report = metadata()
    report["matched"] = False
    try:
        with tempfile.TemporaryDirectory() as tmp:
            check_pair(Path(tmp).resolve(), report)
        report["matched"] = True
    finally:
        write_json_report(OUTPUT / "behavior.json", report)
    print("PASS 223 identical observations across ten terminal UIs and three storage modes")


if __name__ == "__main__":
    main()
