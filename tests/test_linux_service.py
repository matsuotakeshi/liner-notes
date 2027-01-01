"""Exercise installed unit arguments as the service user; not a systemd boot test."""

from contextlib import closing
from pathlib import Path
import os
import shlex
import subprocess
from connection_fixture import read_peer_line, stop_peer
from test_telnet import Client


def service_account():
    import pwd

    account = pwd.getpwnam('liner_notes')
    for name in ('/var/lib/liner-notes', '/var/log/liner-notes'):
        p = Path(name)
        p.mkdir(mode=0o700, exist_ok=True)
        os.chown(p, account.pw_uid, account.pw_gid)
    return account


def service_options():
    line = next(
        x
        for x in Path('/etc/liner-notes/liner-notes.env').read_text().splitlines()
        if x.startswith('LINER_NOTES_OPTIONS=')
    )
    return shlex.split(shlex.split(line)[0].split('=', 1)[1])


def check_service(account, options):
    proc = subprocess.Popen(
        ['/usr/local/sbin/liner-notes', *options],
        cwd='/var/lib/liner-notes',
        user=account.pw_uid,
        group=account.pw_gid,
        extra_groups=[],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
    )
    with closing(proc.stdout), closing(proc.stderr):
        try:
            line = read_peer_line(proc.stdout, timeout=60)
            ready = line.rstrip(b'\r\n') == b'LISTEN 127.0.0.1 2222'
            if ready:
                with closing(Client(2222)) as client:
                    client.until()
                    assert b'PONG' in client.cmd('PING')
        finally:
            stop_peer(proc, terminate_first=True, initial_timeout=10)
        # Reading stderr before the service exits would wait for EOF indefinitely.
        assert ready, (line, proc.stderr.read())
        assert proc.returncode == 0, proc.stderr.read()


def main():
    check_service(service_account(), service_options())
    assert Path('/var/lib/liner-notes/liner.sqlite').is_file()
    print(
        'PASS installed Linux service arguments, unprivileged startup, Telnet menu/PING, SQLite creation and graceful SIGTERM'
    )


if __name__ == '__main__':
    main()
