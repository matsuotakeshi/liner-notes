#!/usr/bin/env python3
"""Trusted native CI worker; standard-library only on FreeBSD and Linux."""

import argparse
from contextlib import contextmanager
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import platform
import re
import select
import signal
import subprocess
import sys
import tarfile
import time

RESULT = "LINER_NATIVE_RESULT "
DEFAULT_SUITE_TIMEOUT = 3300
X86_SUITES = ("x86-core", "x86-package", "x86-inventory")
DEBIAN_VERSIONS = {"debian": "13", "debian12": "12", "debian13": "13"}
X86_TARGETS = ("freebsd14-i386", "debian12-i386", "opensuse-i586")


def suite_timeout(target, suite):
    if target in X86_TARGETS:
        return 180 if suite == "x86-inventory" else 7200
    if suite == "core":
        return 7200 if target == "solaris" else 4500
    return DEFAULT_SUITE_TIMEOUT


def effective_telnet_start_timeout(target, suite, seconds):
    if seconds is not None:
        return seconds
    return 30 if target in DEBIAN_VERSIONS and suite == "core" else 10


def validate_telnet_start_timeout(target, suite, seconds):
    if seconds is not None and (
        target not in DEBIAN_VERSIONS or suite != "core" or not 10 <= seconds <= 120
    ):
        raise ValueError("Telnet startup override requires Debian core and 10 to 120 seconds")


def unpack(directory, digest, sha):
    directory = Path(directory)
    archive = directory / "source.tar.gz"
    with archive.open("rb") as stream:
        actual = (
            hashlib.file_digest(stream, "sha256").hexdigest()
            if hasattr(hashlib, "file_digest")
            else hashlib.sha256(stream.read()).hexdigest()
        )
    if actual != digest or not re.fullmatch(r"[0-9a-f]{40}", sha):
        raise ValueError("Source archive checksum or commit is invalid")
    destination = directory / "source"
    destination.mkdir(mode=0o700)  # A new run must never overwrite an old one.
    with tarfile.open(archive, "r:gz") as bundle:
        for member in bundle:
            name = PurePosixPath(member.name)
            if name.is_absolute() or ".." in name.parts or not (member.isdir() or member.isfile()):
                raise ValueError("Unsafe source archive member: " + member.name)
            target = destination.joinpath(*name.parts)
            if member.isdir():
                target.mkdir(parents=True, exist_ok=True)
            else:
                target.parent.mkdir(parents=True, exist_ok=True)
                with bundle.extractfile(member) as source, target.open("xb") as output:
                    while chunk := source.read(1024 * 1024):
                        output.write(chunk)
                target.chmod(member.mode & 0o777)
    (destination / ".ci-source-sha").write_text(sha + "\n", encoding="ascii")


def commands_for(target, suite="core"):
    if suite == "ssh":
        return [[sys.executable, "ci/native_ssh.py", "--target", target]]
    if suite == "package" and target == "solaris":
        return [[sys.executable, "ci/solaris_package.py"]]
    if suite != "core":
        raise ValueError("Unknown native suite")
    if target == "solaris":
        return [
            [sys.executable, "ci/solaris_ci.py", "inventory"],
            [sys.executable, "ci/solaris_ci.py", "test"],
        ]
    if target == "freebsd":
        return [["make", "-j2"], ["make", "check"]]
    flags = ["CC=clang", "PYTHON=python3", "SQLITE_CFLAGS=", "SQLITE_LIBS=-lsqlite3"]
    return [["make", "-j2", *flags], ["make", *flags, "check"]]


def verify_os(target):
    if target == "solaris":
        if (
            platform.system() != "SunOS"
            or platform.release() != "5.11"
            or platform.machine() not in ("i86pc", "i386", "amd64", "x86_64")
            or "11.4" not in Path("/etc/release").read_text()
        ):
            raise ValueError("Expected Oracle Solaris 11.4 x86-64")
    elif target == "freebsd":
        if platform.system() != "FreeBSD":
            raise ValueError("Expected FreeBSD")
    else:
        values = dict(
            line.split("=", 1)
            for line in Path("/etc/os-release").read_text().splitlines()
            if "=" in line
        )
        version = DEBIAN_VERSIONS.get(target)
        expected_id = "debian" if version else target
        if platform.system() != "Linux" or values.get("ID", "").strip('"') != expected_id:
            raise ValueError("Unexpected Linux distribution")
        if version and values.get("VERSION_ID", "").strip('"') != version:
            raise ValueError("Expected Debian " + version)


def stop_group(process):
    """Reap the build command and its process group, including stubborn children."""
    try:
        os.killpg(process.pid, signal.SIGTERM)
    except ProcessLookupError:
        pass
    try:
        process.wait(timeout=5)
    except subprocess.TimeoutExpired:
        pass
    try:
        os.killpg(process.pid, signal.SIGKILL)
    except ProcessLookupError:
        pass
    process.wait()


def heartbeat(heartbeat_fd, state, lease, stopped):
    if stopped():
        raise RuntimeError("Worker cancelled")
    ready, _, _ = select.select([heartbeat_fd], [], [], 0.2)
    if ready:
        message = os.read(heartbeat_fd, 4096)
        if not message:
            raise RuntimeError("Runner disconnected")
        state['pending'] += message
        while b'\n' in state['pending']:
            line, state['pending'] = state['pending'].split(b'\n', 1)
            if line != b'alive':
                raise RuntimeError("Invalid runner heartbeat")
            state['last'] = time.monotonic()
        if len(state['pending']) > 32:
            raise RuntimeError("Invalid runner heartbeat")
    if time.monotonic() - state['last'] > lease:
        raise RuntimeError("Runner heartbeat expired")


def run_commands(
    commands,
    heartbeat_fd,
    timeout=DEFAULT_SUITE_TIMEOUT,
    lease=45,
    stopped=lambda: False,
    heartbeat_state=None,
    *,
    telnet_start_timeout=10,
):
    """EOF, lost heartbeat, cancellation and timeouts all fail closed."""
    deadline = time.monotonic() + timeout
    state = (
        heartbeat_state
        if heartbeat_state is not None
        else {'last': time.monotonic(), 'pending': b''}
    )
    env = dict(
        os.environ,
        LINER_TEST_START_TIMEOUT="180",
        LINER_TEST_AUTH_TIMEOUT="30",
        LINER_TEST_STOP_TIMEOUT="30",
        LINER_TEST_TELNET_START_TIMEOUT=str(telnet_start_timeout),
    )
    for command in commands:
        print("NATIVE_STEP " + json.dumps(command), flush=True)
        process = subprocess.Popen(
            command, stdin=subprocess.DEVNULL, env=env, start_new_session=True
        )
        try:
            while True:
                now = time.monotonic()
                if stopped():
                    raise RuntimeError("Worker cancelled")
                if now >= deadline:
                    raise RuntimeError("Native suite timed out")
                heartbeat(heartbeat_fd, state, lease, stopped)
                code = process.poll()
                if code is not None:
                    if code != 0:
                        raise RuntimeError("Build/test command failed: " + str(code))
                    break
        except BaseException:
            stop_group(process)
            raise


@contextmanager
def host_lock(path, heartbeat_fd=None, timeout=1200, lease=45, stopped=lambda: False):
    import fcntl

    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    with path.open("a") as lock:
        state = {'last': time.monotonic(), 'pending': b''}
        deadline = time.monotonic() + timeout
        while True:
            if stopped():
                raise RuntimeError("Worker cancelled")
            try:
                fcntl.flock(lock.fileno(), fcntl.LOCK_EX | fcntl.LOCK_NB)
                break
            except BlockingIOError:
                if heartbeat_fd is None:
                    raise  # Preserve the original fail-fast interface.
                if time.monotonic() >= deadline:
                    raise RuntimeError("Native host lock wait timed out")
                heartbeat(heartbeat_fd, state, lease, stopped)
        yield state


def worker(target, sha, timeout, lease, suite="core", *, telnet_start_timeout=None):
    if (Path.cwd() / ".ci-source-sha").read_text(encoding="ascii").strip() != sha:
        raise ValueError("Extracted source commit differs")
    x86 = target in X86_TARGETS
    if x86 != (suite in X86_SUITES):
        raise ValueError("OS and native suite are incompatible")
    if not x86:
        verify_os(target)
    lock_path = Path.home() / "ci" / ".liner-notes-native.lock"
    cancelled = False

    def cancel(signum, frame):
        nonlocal cancelled
        cancelled = True

    for signum in (signal.SIGINT, signal.SIGTERM, signal.SIGHUP):
        signal.signal(signum, cancel)
    deadline = time.monotonic() + timeout
    with host_lock(
        lock_path, sys.stdin.fileno(), min(1200, timeout), lease, lambda: cancelled
    ) as state:
        # All single-OS and parallel entry points share this per-host lock.
        print(platform.platform(), flush=True)
        if x86:
            mode = suite[4:]
            commands = [[sys.executable, "ci/x86_package.py", mode, target, sha]]
        elif target == "solaris":
            print(Path("/etc/release").read_text(), flush=True)
        elif target != "freebsd":
            print(Path("/etc/os-release").read_text(), flush=True)
            for command in (["python3", "--version"], ["clang", "--version"], ["free", "-h"]):
                subprocess.run(command, check=True, timeout=15)
        if not x86:
            commands = commands_for(target, suite)
        run_commands(
            commands,
            sys.stdin.fileno(),
            max(0, deadline - time.monotonic()),
            lease,
            lambda: cancelled,
            state,
            telnet_start_timeout=effective_telnet_start_timeout(
                target, suite, telnet_start_timeout
            ),
        )


def main():
    parser = argparse.ArgumentParser()
    sub = parser.add_subparsers(dest="mode", required=True)
    bootstrap = sub.add_parser("unpack")
    bootstrap.add_argument("directory")
    bootstrap.add_argument("digest")
    bootstrap.add_argument("sha")
    run = sub.add_parser("worker")
    run.add_argument(
        "target", choices=["freebsd", "rocky", *DEBIAN_VERSIONS, "ubuntu", "solaris", *X86_TARGETS]
    )
    run.add_argument("sha")
    run.add_argument("--suite", choices=("core", "ssh", "package", *X86_SUITES), default="core")
    run.add_argument("--timeout", type=int)
    run.add_argument("--lease", type=int, default=45)
    run.add_argument("--telnet-start-timeout", type=int)
    args = parser.parse_args()
    if args.mode == "unpack":
        unpack(args.directory, args.digest, args.sha)
        return 0
    result = {
        "target": args.target,
        "source_sha": args.sha,
        "suite": args.suite,
        "status": "failed",
    }
    try:
        limit = suite_timeout(args.target, args.suite)
        timeout = limit if args.timeout is None else args.timeout
        if (
            not re.fullmatch(r"[0-9a-f]{40}", args.sha)
            or not 1 <= args.lease <= 300
            or not 1 <= timeout <= limit
        ):
            raise ValueError("Invalid worker limits or commit")
        validate_telnet_start_timeout(args.target, args.suite, args.telnet_start_timeout)
        worker(
            args.target,
            args.sha,
            timeout,
            args.lease,
            args.suite,
            telnet_start_timeout=args.telnet_start_timeout,
        )
        result["status"] = "passed"
    except Exception as error:
        result["error"] = str(error)
    print(RESULT + json.dumps(result), flush=True)
    return 0 if result["status"] == "passed" else 1


if __name__ == "__main__":
    sys.exit(main())
