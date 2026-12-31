#!/usr/bin/env python3
"""Run unchanged native suites concurrently through the existing CI SSH keys."""

import argparse
import base64
from contextlib import contextmanager
from concurrent.futures import ThreadPoolExecutor, as_completed
from datetime import datetime, timezone
import hashlib
import json
import os
from pathlib import Path
import re
import shlex
import signal
import socket
import subprocess
import sys
import tarfile
import threading
import time

from native_remote import (
    DEBIAN_VERSIONS,
    RESULT,
    X86_SUITES,
    X86_TARGETS,
    effective_telnet_start_timeout,
    suite_timeout,
    validate_telnet_start_timeout,
)
from solaris_package import ARCHIVE as SOLARIS_ARCHIVE, RECEIPT as SOLARIS_RECEIPT

ROOT = Path(__file__).resolve().parents[1]
TARGETS = {
    "freebsd": ("takeshi@10.0.0.50", "/home/ci/.ssh/id_ed25519_freebsd_ci"),
    "rocky": ("ci-test@10.0.0.51", "/home/ci/.ssh/id_ed25519_rocky_ci"),
    "debian12": ("ci-test@10.0.0.61", "/home/ci/.ssh/id_ed25519_debian12_ci"),
    "debian13": ("ci-test@10.0.0.59", "/home/ci/.ssh/id_ed25519_debian_ci"),
    "ubuntu": ("ci-test@10.0.0.53", "/home/ci/.ssh/id_ed25519_ubuntu_ci"),
    "solaris": ("ci-test@10.0.0.52", "/home/ci/.ssh/id_ed25519_solaris_ci"),
}
DEFAULT_TARGETS = ("freebsd", "rocky", "debian13")
TARGETS["debian"] = TARGETS["debian13"]
for _target, _ip in zip(X86_TARGETS, (65, 66, 68)):
    _registered = "opensuse-i386" if _target == "opensuse-i586" else _target
    TARGETS[_target] = (f"ci-test@10.0.0.{_ip}", f"/home/ci/.ssh/id_ed25519_{_registered}_ci")


def timestamp():
    return datetime.now(timezone.utc).isoformat()


def require_trusted_main(env, sha, head):
    if (
        env.get("GITHUB_REF") != "refs/heads/main"
        or env.get("GITHUB_EVENT_NAME") not in ("push", "workflow_dispatch")
        or env.get("GITHUB_REPOSITORY") != "matsuotakeshi/liner-notes"
        or not re.fullmatch(r"[0-9a-f]{40}", sha)
        or sha != head
        or env.get("GITHUB_SHA") != sha
    ):
        raise ValueError("Native SSH is allowed only for the exact trusted main checkout")


def historical_solaris_source(controller_sha, source_sha):
    if not re.fullmatch(r"[0-9a-f]{40}", source_sha):
        raise ValueError("Historical Solaris source must be an exact commit SHA")
    if subprocess.run(
        ["git", "merge-base", "--is-ancestor", source_sha, controller_sha], cwd=ROOT, check=False
    ).returncode:
        raise ValueError("Historical Solaris source is outside the reviewed main history")
    return source_sha


def ssh_options(key):
    return [
        "-i",
        key,
        "-o",
        "IdentitiesOnly=yes",
        "-o",
        "BatchMode=yes",
        "-o",
        "PasswordAuthentication=no",
        "-o",
        "StrictHostKeyChecking=yes",
        "-o",
        "ConnectTimeout=10",
        "-o",
        "ServerAliveInterval=10",
        "-o",
        "ServerAliveCountMax=3",
    ]


def run_setup(command, log, cancelled, capture=False, timeout=60):
    if cancelled.is_set():
        raise RuntimeError("Run cancelled before source transfer")
    result = subprocess.run(
        command,
        stdin=subprocess.DEVNULL,
        stdout=subprocess.PIPE if capture else log,
        stderr=log,
        timeout=timeout,
    )
    if result.returncode:
        raise RuntimeError("Source transfer/setup failed: " + str(result.returncode))
    return result.stdout.decode("utf8").strip() if capture else None


def supervise(command, log, cancelled, timeout=3400):
    process = subprocess.Popen(
        command, stdin=subprocess.PIPE, stdout=log, stderr=log, start_new_session=True
    )
    deadline = time.monotonic() + timeout
    next_heartbeat = 0.0
    try:
        while process.poll() is None:
            if cancelled.is_set():
                raise RuntimeError("Run cancelled")
            if time.monotonic() >= deadline:
                raise RuntimeError("SSH suite timed out")
            if time.monotonic() >= next_heartbeat:
                try:
                    process.stdin.write(b"alive\n")
                    process.stdin.flush()
                except BrokenPipeError:
                    return process.wait(timeout=15)
                next_heartbeat = time.monotonic() + 5
            time.sleep(0.2)
        return process.returncode
    finally:
        # Closing stdin tells the remote supervisor to reap the build group.
        try:
            process.stdin.close()
        except BrokenPipeError:
            pass
        try:
            process.wait(timeout=12)
        except subprocess.TimeoutExpired:
            os.killpg(process.pid, signal.SIGKILL)
            process.wait()
            # A network failure also expires the remote heartbeat lease.


def parse_result(log_path, target, sha, suite="core"):
    records = []
    for line in log_path.read_text(encoding="utf8", errors="replace").splitlines():
        if line.startswith(RESULT):
            records.append(json.loads(line[len(RESULT) :]))
    if (
        len(records) != 1
        or records[0].get("target") != target
        or records[0].get("source_sha") != sha
    ):
        raise ValueError("Missing, duplicate or mismatched native result")
    if records[0].get("suite", "core") != suite:
        raise ValueError("Mismatched native suite")
    if records[0].get("status") != "passed":
        raise RuntimeError(records[0].get("error", "Native suite failed"))


def remote_directory_command(target, python):
    if target not in TARGETS:
        raise ValueError("Unknown native target")
    if target == "solaris":
        if not re.fullmatch(r"/usr/bin/python3(?:\.[0-9]+)?", python):
            raise ValueError("Unexpected Solaris interpreter")
        # Solaris mktemp can emit dots, rejected by both the transfer guard
        # and the installed SMF method. Use the already-probed Python instead;
        # mkdtemp creates an exclusive private directory, without relaxing guards.
        code = (
            'import os, tempfile; '
            'base = os.path.join(os.path.expanduser("~"), "ci"); '
            'os.makedirs(base, mode=0o700, exist_ok=True); '
            'print(tempfile.mkdtemp(prefix="native-solaris-", dir=base))'
        )
        return "umask 077; " + shlex.quote(python) + " -c " + shlex.quote(code)
    return 'umask 077; mkdir -p "$HOME/ci" && mktemp -d "$HOME/ci/native-' + target + '-XXXXXXXX"'


def validate_remote_directory(target, directory):
    # Solaris Python tempfile uses underscores in its random suffix. Keep the fixed
    # CI parent/prefix and reject shell syntax, extra output and traversal.
    if target not in TARGETS:
        raise ValueError("Unknown native target")
    suffix = r"[A-Za-z0-9_]+" if target == "solaris" else r"[A-Za-z0-9]+"
    if not re.fullmatch(
        r"/[A-Za-z0-9_./-]+/ci/native-" + target + "-" + suffix, directory
    ) or ".." in directory.split("/"):
        raise ValueError("Unexpected remote directory")
    return directory


def copy_offline_ssh_wheels(host, key, directory, log, cancelled):
    # The Hosted producer and the guest pip installation both use this same lock.
    # Only these two pure wheels may cross into the private run directory.
    lock = ROOT / "ci/native-ssh-wheel-requirements.txt"
    dest = ROOT / "build/native-ssh-wheels"
    expected = {}
    for line in lock.read_text(encoding="ascii").splitlines():
        if not line.strip() or line.startswith("#"):
            continue
        match = re.fullmatch(
            r"(invoke|paramiko)==([0-9]+(?:\.[0-9]+){2}) --hash=sha256:([0-9a-f]{64})", line
        )
        if not match or match[1] in expected:
            raise ValueError("Invalid offline SSH wheel lock")
        expected[match[1]] = (f"{match[1]}-{match[2]}-py3-none-any.whl", match[3])
    if expected.keys() != {"invoke", "paramiko"}:
        raise ValueError("Incomplete offline SSH wheel lock")
    if (
        dest.is_symlink()
        or dest.parent.is_symlink()
        or not dest.is_dir()
        or {path.name for path in dest.iterdir()} != {name for name, _ in expected.values()}
    ):
        raise ValueError("Expected exactly two same-run portable SSH wheels")
    wheels = []
    for filename, digest in sorted(expected.values()):
        path = dest / filename
        if path.is_symlink() or not path.is_file():
            raise ValueError("Invalid SSH wheel file: " + filename)
        checksum = hashlib.sha256()
        with path.open("rb") as data:
            for chunk in iter(lambda: data.read(65536), b""):
                checksum.update(chunk)
        if checksum.hexdigest() != digest:
            raise ValueError("SSH wheel hash mismatch: " + filename)
        wheels.append(path)
    run_setup(["scp", *ssh_options(key), *wheels, host + ":" + directory + "/"], log, cancelled)


def _inspect_target(target, ssh, log, cancelled):
    python = "python3"
    if target in X86_TARGETS:
        run_setup(
            ssh
            + [
                "uname -a; getconf LONG_BIT; "
                "test ! -r /etc/os-release || cat /etc/os-release; "
                "for x in cc clang gcc python3 pkg dpkg rpm zypper; do command -v \"$x\" || :; done"
            ],
            log,
            cancelled,
        )
    if target == "solaris":
        inventory = "uname -a; /usr/bin/isainfo -kv; cat /etc/release; command -v python3 gmake gcc clang pkg-config; true"
        run_setup(ssh + ["/bin/sh -c " + shlex.quote(inventory)], log, cancelled)
        # Use an existing interpreter only. Never install/update the VM.
        probe = (
            "for p in /usr/bin/python3.13 /usr/bin/python3.12 /usr/bin/python3.11 /usr/bin/python3.9 /usr/bin/python3; do "
            "if test -x \"$p\" && \"$p\" -c 'import sys;sys.exit(sys.version_info < (3,9))'; then printf '%s\\n' \"$p\"; exit 0; fi; done; exit 1"
        )
        python = run_setup(
            ssh + ["/bin/sh -c " + shlex.quote(probe)], log, cancelled, capture=True
        )
        if not re.fullmatch(r"/usr/bin/python3(?:\.[0-9]+)?", python):
            raise ValueError("No existing Solaris Python >=3.9 interpreter found")
    return python


def _unpack_command(python, directory, digest, sha):
    bootstrap = (ROOT / "ci/native_remote.py").read_text(encoding="utf8")
    # Single-line command works with existing sh/csh login shells alike.
    encoded = base64.b64encode(bootstrap.encode("utf8")).decode("ascii")
    loader = 'import base64;exec(base64.b64decode("' + encoded + '"))'
    return shlex.join([python, "-c", loader, "unpack", directory, digest, sha])


def _verify_solaris_package(output, sha):
    receipt = json.loads((output / SOLARIS_RECEIPT).read_text(encoding="ascii"))
    if (
        receipt.get("source_sha") != sha
        or receipt.get("acceptance") != "passed"
        or receipt.get("archive") != SOLARIS_ARCHIVE
        or receipt.get("sha256")
        != hashlib.sha256((output / SOLARIS_ARCHIVE).read_bytes()).hexdigest()
    ):
        raise ValueError("Invalid Solaris package receipt or archive")


def _collect_package(target, suite, directory, output, sha, log, cancelled):
    host, key = TARGETS[target]
    if suite == "package":
        package_dir = directory + "/source/build/solaris-package/"
        run_setup(
            [
                "scp",
                *ssh_options(key),
                host + ":" + package_dir + SOLARIS_ARCHIVE,
                host + ":" + package_dir + SOLARIS_RECEIPT,
                str(output),
            ],
            log,
            cancelled,
        )
        _verify_solaris_package(output, sha)
    elif suite == "x86-package":
        from x86_package import verify_candidate

        candidate = output / target
        run_setup(
            [
                "scp",
                *ssh_options(key),
                "-r",
                host + ":" + directory + "/x86-packages",
                str(candidate),
            ],
            log,
            cancelled,
            timeout=180,
        )
        verify_candidate(candidate, target, sha)


def execute_target(
    target, archive, digest, sha, output, cancelled, suite="core", *, telnet_start_timeout=None
):
    started = time.monotonic()
    result = {
        "target": target,
        "source_sha": sha,
        "archive_sha256": digest,
        "suite": suite,
        "status": "failed",
        "started_at": timestamp(),
    }
    host, key = TARGETS[target]
    ssh = ["ssh", *ssh_options(key), host]
    log_path = output / (target + ".log")
    print(target + ": starting native CI", flush=True)
    with log_path.open("wb") as log:
        try:
            if not Path(key).is_file():
                raise ValueError("Configured CI SSH key is unavailable")
            python = _inspect_target(target, ssh, log, cancelled)
            directory = run_setup(
                ssh + [remote_directory_command(target, python)], log, cancelled, capture=True
            )
            validate_remote_directory(target, directory)
            result["remote_directory"] = directory
            run_setup(
                ["scp", *ssh_options(key), str(archive), host + ":" + directory + "/source.tar.gz"],
                log,
                cancelled,
            )
            if suite == "ssh" and target in ("freebsd", "solaris"):
                copy_offline_ssh_wheels(host, key, directory, log, cancelled)
            if suite == "x86-package":
                run_setup(
                    [
                        "scp",
                        *ssh_options(key),
                        str(ROOT / "build/x86-amd64-backup.tar.gz"),
                        host + ":" + directory + "/x86-amd64-backup.tar.gz",
                    ],
                    log,
                    cancelled,
                )
            run_setup(
                ssh + [_unpack_command(python, directory, digest, sha)],
                log,
                cancelled,
            )
            worker_args = [python, "ci/native_remote.py", "worker", target, sha, "--suite", suite]
            if telnet_start_timeout is not None:
                worker_args += ["--telnet-start-timeout", str(telnet_start_timeout)]
            if target in DEBIAN_VERSIONS and suite == "core":
                result["telnet_start_timeout_seconds"] = effective_telnet_start_timeout(
                    target, suite, telnet_start_timeout
                )
            command = (
                "cd " + shlex.quote(directory + "/source") + " && exec " + shlex.join(worker_args)
            )
            result["tests_started_at"] = timestamp()
            # Give Solaris core extra time to report results and clean up after its deadline.
            remote_timeout = suite_timeout(target, suite)
            grace = 300 if (target, suite) == ("solaris", "core") else 100
            code = supervise(ssh + [command], log, cancelled, timeout=remote_timeout + grace)
            result["tests_finished_at"] = timestamp()
            log.flush()
            if code:
                raise RuntimeError("Native SSH exited with status " + str(code))
            parse_result(log_path, target, sha, suite)
            if suite in ("package", "x86-package"):
                _collect_package(target, suite, directory, output, sha, log, cancelled)
            result["status"] = "passed"
        except Exception as error:
            result["status"] = "cancelled" if cancelled.is_set() else "failed"
            result["error"] = str(error)
            log.write(("\nCI_ERROR " + str(error) + "\n").encode("utf8"))
    result.update(finished_at=timestamp(), duration_seconds=round(time.monotonic() - started, 3))
    print(
        target + ": " + result["status"] + " (" + str(result["duration_seconds"]) + "s)", flush=True
    )
    return result


def run_parallel(targets, task):
    results = []
    with ThreadPoolExecutor(max_workers=len(targets)) as pool:
        futures = {pool.submit(task, target): target for target in targets}
        for future in as_completed(futures):
            target = futures[future]
            try:
                results.append(future.result())
            except Exception as error:
                results.append({"target": target, "status": "failed", "error": str(error)})
    return sorted(results, key=lambda row: row["target"])


@contextmanager
def vm_scope(target):
    with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as connection:
        connection.settimeout(3600)
        connection.connect("/run/ci-vm-platform/scope.sock")
        connection.sendall(json.dumps({"target": target, "handoff": True}).encode() + b"\n")
        with connection.makefile("rb") as stream:
            try:
                response = stream.readline(256)
            except TimeoutError as error:
                raise RuntimeError("VM lease wait or guest startup timed out") from error
            if not response or json.loads(response) != {"ready": True}:
                raise RuntimeError("VM coordinator did not admit the guest")
            connection.settimeout(2400)
            try:
                yield
            finally:
                connection.sendall(b'{"done":true}\n')
                verify_release_response(stream.readline(256))


def verify_release_response(response):
    if not response:
        raise RuntimeError("VM release failed: coordinator closed without a response")
    try:
        released = json.loads(response)
    except (ValueError, UnicodeError) as exc:
        raise RuntimeError("VM release failed: invalid coordinator response") from exc
    if released != {"released": True}:
        raise RuntimeError("VM release failed: coordinator rejected release")


def run_scoped(target, task):
    """Keep the native result when the later lease release fails."""
    result = None
    scope = {"debian": "debian13", "opensuse-i586": "opensuse-i386"}.get(target, target)
    try:
        with vm_scope(scope):
            result = task(target)
        result["lease_release"] = "confirmed"
    except (OSError, ValueError, RuntimeError) as exc:
        if result is None:
            return {"target": target, "status": "failed", "error": str(exc)}
        result["native_status"] = result["status"]
        result["lease_release"] = "failed"
        result["lease_error"] = str(exc)
        result["status"] = "failed"
    return result


def all_passed(results, targets, sha, suite="core"):
    return (
        len(results) == len(targets)
        and {r.get("target") for r in results} == set(targets)
        and all(
            r.get("status") == "passed"
            and r.get("source_sha") == sha
            and r.get("suite", "core") == suite
            for r in results
        )
    )


def source_archive(archive, sha, suite):
    if suite != "x86-package":
        subprocess.run(
            ["git", "archive", "--format=tar.gz", "--output=" + str(archive), sha],
            cwd=ROOT,
            check=True,
        )
        return
    if not (ROOT / "docs/book/index.html").is_file():
        raise ValueError("Build and verify the canonical manual before packaging")
    seed = ROOT / "build/x86-amd64-backup.tar.gz"
    if seed.is_symlink() or not seed.is_file():
        raise ValueError("Missing same-run amd64 SQLite backup fixture")
    with subprocess.Popen(
        ["git", "archive", "--format=tar", sha], cwd=ROOT, stdout=subprocess.PIPE
    ) as git:
        with (
            tarfile.open(fileobj=git.stdout, mode="r|") as src,
            tarfile.open(archive, mode="w:gz") as dst,
        ):
            for member in src:
                dst.addfile(member, src.extractfile(member) if member.isfile() else None)
            dst.add(ROOT / "docs/book", arcname="docs/book")
        if git.wait():
            raise RuntimeError("Could not archive the exact commit")


def _parse_arguments(parser):
    parser.add_argument("--target", choices=["all", *TARGETS], default="all")
    parser.add_argument("--suite", choices=("core", "ssh", "package", *X86_SUITES), default="core")
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--telnet-start-timeout", type=int)
    parser.add_argument("--published-solaris-source")
    args = parser.parse_args()
    if args.suite == "package" and args.target != "solaris":
        parser.error("The IPS package suite requires --target solaris")
    x86 = args.suite in X86_SUITES
    if args.target != "all" and x86 != (args.target in X86_TARGETS):
        parser.error("OS and native suite are incompatible")
    if x86 and os.environ.get("CI_VM_SCOPES") != "1":
        parser.error("32-bit suites require the CI VM coordinator")
    if (
        args.suite in ("x86-package", "x86-inventory")
        and os.environ.get("GITHUB_EVENT_NAME") != "workflow_dispatch"
    ):
        parser.error("32-bit packaging and inventory require a manual run")
    try:
        validate_telnet_start_timeout(args.target, args.suite, args.telnet_start_timeout)
    except ValueError as error:
        parser.error(str(error))
    if (
        args.telnet_start_timeout is not None
        and os.environ.get("GITHUB_EVENT_NAME") != "workflow_dispatch"
    ):
        parser.error("Telnet startup override requires a manual workflow")
    defaults = X86_TARGETS if x86 else DEFAULT_TARGETS
    targets = list(defaults) if args.target == "all" else [args.target]
    return args, targets


def _write_report(output, report):
    (output / "results.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf8")
    summary = os.environ.get("GITHUB_STEP_SUMMARY")
    if summary:
        with open(summary, "a", encoding="utf8") as stream:
            stream.write(
                f"## Native CI: {report['source_sha']}\n\n"
                "| OS | Result | Seconds |\n| --- | --- | --- |\n"
            )
            for row in report["results"]:
                seconds = row.get("duration_seconds", "-")
                stream.write(f"| {row['target']} | {row['status']} | {seconds} |\n")
            stream.write(f"\nElapsed time: {report['duration_seconds']} seconds.\n")
    print(json.dumps(report), flush=True)


def main():
    parser = argparse.ArgumentParser()
    args, targets = _parse_arguments(parser)
    controller_sha = os.environ.get("GITHUB_SHA", "")
    head = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=ROOT, text=True).strip()
    require_trusted_main(os.environ, controller_sha, head)
    sha = controller_sha
    if args.published_solaris_source is not None:
        if (args.target, args.suite, os.environ.get("GITHUB_EVENT_NAME")) != (
            "solaris",
            "core",
            "workflow_dispatch",
        ):
            parser.error("Published source is supported only by manual Solaris core acceptance")
        sha = historical_solaris_source(controller_sha, args.published_solaris_source)
    if subprocess.check_output(
        [
            "git",
            "diff",
            "HEAD",
            "--",
            "ci/native_ci.py",
            "ci/native_remote.py",
            "ci/native-ssh-wheel-requirements.txt",
        ],
        cwd=ROOT,
    ):
        raise ValueError("Native supervisor differs from committed source")
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    archive = output / "source.tar.gz"
    source_archive(archive, sha, args.suite)
    digest = hashlib.sha256(archive.read_bytes()).hexdigest()
    cancelled = threading.Event()
    for signum in (signal.SIGINT, signal.SIGTERM):
        signal.signal(signum, lambda signum, frame: cancelled.set())
    started = time.monotonic()

    def native(target):
        return execute_target(
            target,
            archive,
            digest,
            sha,
            output,
            cancelled,
            args.suite,
            telnet_start_timeout=args.telnet_start_timeout,
        )

    if os.environ.get("CI_VM_SCOPES") == "1":
        results = []
        for target in targets:
            if cancelled.is_set():
                break
            results.append(run_scoped(target, native))
    else:
        results = run_parallel(targets, native)
    ok = all_passed(results, targets, sha, args.suite) and not cancelled.is_set()
    report = {
        "suite": args.suite,
        "source_sha": sha,
        "archive_sha256": digest,
        "ok": ok,
        "targets": targets,
        "duration_seconds": round(time.monotonic() - started, 3),
        "results": results,
    }
    if args.published_solaris_source is not None:
        report["controller_sha"] = controller_sha
    _write_report(output, report)
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
