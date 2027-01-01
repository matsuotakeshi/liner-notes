"""Exercise the Solaris record-lock holder on a hosted POSIX machine too."""

from pathlib import Path
import os
import shlex
import subprocess
import tempfile

from connection_fixture import read_peer_line

ROOT = Path(__file__).resolve().parents[1]

RECORD = "-DLINER_TEST_POSIX_DOOR_LOCK=1"


def build(output, *inputs):
    command = (
        shlex.split(os.environ.get("CC", "cc"))
        + ["-O2"]
        + shlex.split(os.environ.get("CFLAGS", ""))
    )
    subprocess.run(
        command + ["-std=c11", "-Wall", "-Wextra", "-Werror", *inputs, "-o", str(output)],
        check=True,
    )
    return output


def build_helper(directory):
    return build(directory / "liner-notes-door-lock", str(ROOT / "src/door_lock_helper.c"))


def build_owner(output, *flags):
    return build(
        output,
        *flags,
        "-I" + str(ROOT / "src"),
        str(ROOT / "tests/test_door_lock.c"),
        str(ROOT / "src/door_lock.c"),
    )


def check_locks(directory):
    build_helper(directory)
    for name, flags in (("native", ()), ("record", (RECORD,))):
        executable = build_owner(directory / name, *flags)
        subprocess.run([str(executable), str(directory / "lock")], check=True, timeout=30)


def finish_owner(process):
    """Prefer EOF, but still reap the owner if the pipe or wait fails."""
    try:
        if not process.stdin.closed:
            process.stdin.close()
        if process.poll() is None:
            process.wait(timeout=5)
    except subprocess.TimeoutExpired:
        process.kill()
        process.wait(timeout=5)
    except BaseException:
        if process.poll() is None:
            process.kill()
            process.wait(timeout=5)
        raise
    finally:
        process.stdout.close()


def vmsize(pid):
    return int(
        next(
            line
            for line in Path(f"/proc/{pid}/status").read_text().splitlines()
            if line.startswith("VmSize:")
        ).split()[1]
    )


def check_holder(process, helper):
    assert read_peer_line(process.stdout, timeout=30) == "READY\n"
    children = Path(f"/proc/{process.pid}/task/{process.pid}/children").read_text().split()
    assert len(children) == 1, children
    child = int(children[0])
    assert Path(f"/proc/{child}/exe").resolve() == helper.resolve()

    assert vmsize(process.pid) >= 1024 * 1024
    assert vmsize(child) < 128 * 1024, "Holder retained the owner's huge address space"
    process.stdin.close()
    assert process.wait(timeout=5) == 0
    assert not Path(f"/proc/{child}").exists(), "Holder was not reaped"


def check_installed(directory, owner, helper):
    # Installed layout: executable in sbin, helper in ../libexec.
    (directory / "sbin").mkdir()
    (directory / "libexec").mkdir()
    installed = directory / "sbin/liner-notes"
    owner.rename(installed)
    helper.rename(directory / "libexec/liner-notes-door-lock")
    result = subprocess.run(
        [str(installed), "large-owner", str(directory / "installed-lock")],
        input="",
        capture_output=True,
        text=True,
        timeout=5,
    )
    assert result.returncode == 0 and result.stdout == "READY\n", result
    (directory / "libexec").chmod(0o777)
    result = subprocess.run(
        [str(installed), "large-owner", str(directory / "unsafe-parent-lock")],
        input="",
        capture_output=True,
        text=True,
        timeout=5,
    )
    assert result.returncode != 0 and not (directory / "unsafe-parent-lock").exists()
    (directory / "libexec").chmod(0o755)
    for mode in (0o666, 0o775, 0o4755):
        (directory / "libexec/liner-notes-door-lock").chmod(mode)
        result = subprocess.run(
            [str(installed), "large-owner", str(directory / "unsafe-lock")],
            input="",
            capture_output=True,
            text=True,
            timeout=5,
        )
        assert result.returncode != 0 and not (directory / "unsafe-lock").exists()
    safe_helper = directory / "libexec/liner-notes-door-lock"
    safe_helper.chmod(0o755)
    result = subprocess.run(
        [str(installed), "exec-fail", str(safe_helper), str(directory / "exec-fail-lock")],
        capture_output=True,
        text=True,
        timeout=5,
    )
    assert result.returncode == 0 and result.stdout == "EXEC FAILURE REAPED\n", result


def check_large_owner(directory):
    helper = build_helper(directory)
    owner = build_owner(directory / "owner", RECORD, "-DLINER_TEST_LARGE_OWNER=1")
    process = subprocess.Popen(
        [str(owner), "large-owner", str(directory / "lock")],
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        text=True,
    )
    try:
        check_holder(process, helper)
    finally:
        finish_owner(process)
    check_installed(directory, owner, helper)
    print(
        "PASS tiny holder exec image: 1 GiB owner, <128 MiB helper, EOF/reap, installed path and unsafe-mode/ancestor rejection"
    )


def main():
    if os.name != "posix":
        raise SystemExit("This native lease test requires a POSIX host")
    with tempfile.TemporaryDirectory(prefix="door-lock-") as tmp:
        check_locks(Path(tmp))
    # Real exec-image regression on Linux hosted CI: a 1 GiB owner must not leave
    # that virtual address space in its long-lived holder. No swap tuning required.
    if os.path.isdir("/proc/self/task"):
        with tempfile.TemporaryDirectory(prefix="door-large-owner-") as tmp:
            check_large_owner(Path(tmp))


if __name__ == "__main__":
    main()
