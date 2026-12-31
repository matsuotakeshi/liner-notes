#!/usr/bin/env python3
"""Root-only integration fixture for a disposable VM or delegated test service."""

import array
import contextlib
import json
import os
from pathlib import Path
import pwd
import grp
import select
import signal
import socket
import subprocess
import sys
import tempfile
import time
from liner_test_paths import ROOT

sys.path.insert(0, str(ROOT / "scripts"))
from door_isolation import config_read

BBS = pwd.getpwnam("nobody")
DOOR = None


def until(predicate, seconds=10):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        if predicate():
            return
        time.sleep(0.05)
    raise AssertionError("timed out waiting for test fixture state")


def process_exists(pid):
    try:
        os.kill(pid, 0)
    except ProcessLookupError:
        return False
    return True


def request(endpoint, door):
    connection = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    connection.settimeout(8)
    os.setresgid(BBS.pw_gid, BBS.pw_gid, 0)
    os.setresuid(BBS.pw_uid, BBS.pw_uid, 0)
    try:
        connection.connect(str(endpoint))
    finally:
        os.setresuid(0, 0, 0)
        os.setresgid(0, 0, 0)
    data = dict(
        door=door,
        level=1,
        user=1001,
        columns=80,
        rows=24,
        namehex="74657374",
        session="test",
        generation=1,
    )
    connection.sendall(json.dumps(data).encode() + b"\n")
    message, ancillary, _, _ = connection.recvmsg(16, socket.CMSG_SPACE(array.array("i").itemsize))
    if message in (b"ERR\n", b"ERR\nDONE\n"):
        assert not ancillary
        connection.close()
        return None, None
    assert message == b"OK\n" and len(ancillary) == 1, message
    level, kind, raw = ancillary[0]
    assert (level, kind) == (socket.SOL_SOCKET, socket.SCM_RIGHTS)
    descriptors = array.array("i")
    descriptors.frombytes(raw)
    (fd,) = descriptors
    return connection, fd


def pty_expect(fd, word):
    data = bytearray()
    end = time.monotonic() + 8
    while word not in data:
        remaining = end - time.monotonic()
        assert remaining > 0 and select.select([fd], [], [], remaining)[0], data
        data.extend(os.read(fd, 4096))
    return data


def _fixture_directories(base):
    base.chmod(0o755)
    for name in ("state", "run", "one", "two", "timed", "private"):
        (base / name).mkdir()
    (base / "state").chmod(0o711)
    for name in ("one", "two", "timed"):
        game = base / name
        os.chown(game, DOOR.pw_uid, DOOR.pw_gid)
        game.chmod(0o700)
    (base / "private").chmod(0o700)
    for name in ("members", "article", "mail", "ssh-key", "link-pass", "web-sessions"):
        path = base / "private" / name
        path.write_text("synthetic fixture", encoding="ascii")
        os.chown(path, BBS.pw_uid, BBS.pw_gid)
        path.chmod(0o600)
    os.chown(base / "private", BBS.pw_uid, BBS.pw_gid)


def _fixture_game(base):
    payload = base / "game"
    payload.write_text(
        f"#!{sys.executable}\n"
        + r"""
import os, pathlib, time
node=os.environ["LINER_DOOR_NODE"]
assert os.getuid()==EXPECTED_UID and os.getgid()==EXPECTED_GID and not (set(os.getgroups()) - {EXPECTED_GID})
assert "LINER_AUTH_FD" not in os.environ
assert os.environ["LINER_USER_ID"]=="1001"
for number in range(3,20):
    try:
        os.fstat(number)
    except OSError:
        continue
    raise AssertionError(f"inherited descriptor {number}")
for path in pathlib.Path(PRIVATE_DIR).parent.glob("private"):
    try:
        list(path.iterdir())
    except PermissionError:
        break
    raise AssertionError("BBS directory readable")
for name in ("members","article","mail","ssh-key","link-pass","web-sessions"):
    for mode in ("rb","r+b"):
        try:
            (pathlib.Path(PRIVATE_DIR)/name).open(mode).close()
        except PermissionError:
            continue
        raise AssertionError("BBS fixture opened")
try:
    pathlib.Path(POLICY).open("r+b").close()
except PermissionError:
    pass
else:
    raise AssertionError("launch policy writable")
try:
    os.setuid(0)
except PermissionError:
    pass
else:
    raise AssertionError("root UID acquired")
if os.environ["LINER_DOOR_ID"]=="1":
    drop=pathlib.Path(os.environ["LINER_DOOR_DROP_DIR"])/"DORINFO1.DEF"
    assert "LN000001001" in drop.read_text()
if os.fork()==0:
    os.setsid()
    pathlib.Path("child-"+node).write_text(str(os.getpid()))
    time.sleep(120)
    os._exit(0)
pathlib.Path("save-"+node).write_text("persistent")
pathlib.Path("leader-"+node).write_text(str(os.getpid()))
print("READY",flush=True)
for line in __import__("sys").stdin:
    if line.strip()=="quit":
        break
    print("ALIVE",flush=True)
""".replace("EXPECTED_UID", str(DOOR.pw_uid))
        .replace("EXPECTED_GID", str(DOOR.pw_gid))
        .replace("PRIVATE_DIR", repr(str(base / "private")))
        .replace("POLICY", repr(str(base / "policy"))),
        encoding="utf8",
    )
    payload.chmod(0o755)
    return payload


def fixture(base):
    _fixture_directories(base)
    payload = _fixture_game(base)
    catalog = base / "doors"
    catalog.write_text(
        f"1|0|60|{payload}|{base / 'one'}|One|dorinfo1:2\n"
        f"2|0|60|{payload}|{base / 'two'}|Two|none:1\n"
        f"3|0|5|{payload}|{base / 'timed'}|Timed|none:1\n"
        "26|0|1800|-|-|AREA|none:256|route=areapc88\n",
        encoding="utf8",
    )
    socket_path = base / "run" / "control.sock"
    config = base / "policy"
    config.write_text(
        json.dumps(
            dict(
                route="shared",
                bbs_uid=BBS.pw_uid,
                socket_gid=BBS.pw_gid,
                socket=str(socket_path),
                state_dir=str(base / "state"),
                catalog=str(catalog),
            )
        ),
        encoding="ascii",
    )
    config.chmod(0o600)
    return config, socket_path


def run():
    global DOOR
    assert os.geteuid() == 0 and os.environ.get("LINER_DOOR_DISPOSABLE_TEST") == "1"
    DOOR = pwd.getpwnam("liner_door")
    # /run may be mounted noexec. Keep the executable in the candidate
    # system's durable fixture area, without changing its mount options.
    staging = "/var/lib" if sys.platform.startswith("linux") else "/var/db"
    with tempfile.TemporaryDirectory(prefix="ln-door-ci-", dir=staging) as work:
        base = Path(work)
        config, endpoint = fixture(base)
        # Fixture-only details are safe to report; production preflight
        # intentionally omits exception details and configuration contents.
        assert len(config_read(config)["slots"]) == 4
        command = [sys.executable, str(ROOT / "scripts/door_isolation.py"), "--config", str(config)]
        subprocess.run(command + ["--check-config"], check=True, timeout=10)
        launcher = subprocess.Popen(command)
        try:
            until(lambda: endpoint.is_socket() and endpoint.stat().st_mode & 0o660 == 0o660)
            with contextlib.ExitStack() as stack:

                def launch(door, directory, node):
                    connection, fd = request(endpoint, door)
                    assert connection is not None
                    stack.callback(connection.close)
                    stack.callback(os.close, fd)
                    pty_expect(fd, b"READY")
                    path = base / directory / f"child-{node}"
                    until(lambda: path.is_file() and path.stat().st_size > 0)
                    return connection, fd, int(path.read_text())

                first, a, ca = launch(1, "one", 1)
                second, b, cb = launch(1, "one", 2)
                other, c, cc = launch(2, "two", 1)
                assert request(endpoint, 1) == (None, None)
                assert request(endpoint, 26) == (None, None)
                os.write(a, b"quit\n")
                assert first.recv(16) == b"DONE\n"
                until(lambda: not process_exists(ca))
                assert process_exists(cb) and process_exists(cc)
                for prefix in ("child", "leader"):
                    (base / "one" / f"{prefix}-1").unlink()
                killed, _, ck = launch(1, "one", 1)
                os.kill(int((base / "one" / "leader-1").read_text()), signal.SIGKILL)
                assert killed.recv(16) == b"DONE\n"
                until(lambda: not process_exists(ck))
                assert process_exists(cb) and process_exists(cc)
                os.write(c, b"ping\n")
                pty_expect(c, b"ALIVE")
                second.close()
                until(lambda: not process_exists(cb))
                assert process_exists(cc)
                timed, _, ct = launch(3, "timed", 1)
                assert timed.recv(16) == b"DONE\n"
                until(lambda: not process_exists(ct))
                os.write(c, b"ping\n")
                pty_expect(c, b"ALIVE")
                launcher.send_signal(signal.SIGTERM)
                assert launcher.wait(timeout=15) == 0
                until(lambda: not process_exists(cc))
                assert (base / "one" / "save-1").read_text() == "persistent"
                states = list((base / "state").glob("shared-*"))
                assert len(states) == 4 and all(not item.stat().st_size for item in states)
        finally:
            if launcher.poll() is None:
                launcher.terminate()
                launcher.wait(timeout=15)
    print(
        "PASS Broker-free shared UID, deny fixtures, simultaneous Doors, and launch-scoped exit/disconnect/timeout/stop"
    )


if __name__ == "__main__":
    if sys.argv[1:] == ["--allocate-fixture-id"]:
        uids = {entry.pw_uid for entry in pwd.getpwall()}
        gids = {entry.pw_gid for entry in pwd.getpwall()} | {
            entry.gr_gid for entry in grp.getgrall()
        }
        print(next(number for number in range(29000, 30000) if number not in uids | gids))
    else:
        run()
