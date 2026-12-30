"""NAWS -> live PTY acceptance using real Telnet, Python and an independent stty app."""

from pathlib import Path
import os
import re
import shlex
import struct
import sys
import tempfile
import time
from test_board import Server
from test_telnet import Client


def naws_frame(columns, rows):
    body = struct.pack('!HH', columns, rows).replace(b'\xff', b'\xff\xff')
    return b'\xff\xfa\x1f' + body + b'\xff\xf0'


def naws(client, columns, rows):
    client.send(naws_frame(columns, rows))


def size(client, expected):
    output = client.cmd('size', b'DOOR> ')
    matches = re.findall(rb'SIZE (\d+) (\d+) SIGNALS (\d+)', output)
    assert matches, output
    cols, rows, signals = map(int, matches[-1])
    assert (cols, rows) == expected, (expected, output)
    return signals


def gone(pid):
    for _ in range(50):
        try:
            os.kill(pid, 0)
        except ProcessLookupError:
            return
        time.sleep(0.02)
    raise AssertionError(('Door survived termination', pid))


def start_size_probe(c, number=1):
    result = c.cmd('DOOR ' + str(number), b'DOOR> ')
    assert b'IDENTITY ' in result, result
    return int(re.search(rb'PID (\d+)', result)[1]), result


def check_bbs_return(c):
    output = c.until()
    assert b'Back to BBS' in output, output
    assert b'PONG' in c.cmd('PING')


def check_return_and_exit(client, pid):
    check_bbs_return(client)
    gone(pid)


def write_size_probe(root):
    game = root / 'size-door'
    game.write_text(
        '#!'
        + sys.executable
        + '''\nimport os,signal,sys
signals=0
def resized(signum,frame):
    global signals
    signals+=1
signal.signal(signal.SIGWINCH,resized)
print('IDENTITY '+os.environ['LINER_USER_ID']+':'+os.environ['LINER_USER'],flush=True)
print('ENV '+os.environ['COLUMNS']+' '+os.environ['LINES'],flush=True)
print('PID '+str(os.getpid()),flush=True)
print('DOOR> ',end='',flush=True)
for line in sys.stdin:
    command=line.strip()
    if command=='quit':break
    if command=='crash':os._exit(42)
    cols,rows=os.get_terminal_size(0)
    print('SIZE %d %d SIGNALS %d'%(cols,rows,signals),flush=True)
    print('DOOR> ',end='',flush=True)
'''
    )
    game.chmod(0o700)
    return game


def write_stty_probe(root):
    shell = root / 'stty-door'
    # Solaris /usr/bin/stty lacks 'size'; use its installed GNU implementation.
    stty = '/usr/gnu/bin/stty' if sys.platform.startswith('sunos') else 'stty'
    if sys.platform.startswith('sunos') and not os.access(stty, os.X_OK):
        raise RuntimeError('Solaris PTY fixture requires executable /usr/gnu/bin/stty')
    stty = shlex.quote(stty)
    shell.write_text(
        '#!/bin/sh\nprintf "STTY> "\nwhile IFS= read -r line; do\n [ "$line" = quit ] && exit 0\n printf "STTY_SIZE "\n '
        + stty
        + ' size\n printf "STTY> "\ndone\n'
    )
    shell.chmod(0o700)
    return shell


def write_selector(root):
    selector = root / 'frontend-selector'
    selector.write_text(
        '#!'
        + sys.executable
        + '''\nimport os
import tty

tty.setraw(0)
os.write(1, b"\\r\\nAREA-WEB/1 SELECT\\r\\n")
if os.read(0, 1) != b"\\r":
    raise SystemExit(1)
os.write(1, b"CUI> ")
if os.read(0, 1) != b"x":
    raise SystemExit(1)
os.write(1, b"INPUT OK\\r\\n")
'''
    )
    selector.chmod(0o700)
    return selector


def write_resize_doors(root):
    game = write_size_probe(root)
    shell = write_stty_probe(root)
    selector = write_selector(root)
    config = root / 'doors.conf'
    config.write_text(
        f'1|0|30|{game}|{root}|Resize probe\n2|0|30|{shell}|{root}|Independent stty\n'
        f'3|0|1|{game}|{root}|Timeout probe\n26|0|30|{selector}|{root}|Selector probe\n'
    )
    return config


def check_resize_signals(alice):
    naws(alice, 80, 24)
    first = size(alice, (80, 24))
    assert first >= 1
    naws(alice, 100, 30)
    second = size(alice, (100, 30))
    assert second > first
    for _ in range(3):
        naws(alice, 100, 30)
    assert size(alice, (100, 30)) == second
    # Apply a single changed axis even when the other value is unchanged.
    naws(alice, 103, 30)
    size(alice, (103, 30))
    naws(alice, 103, 32)
    size(alice, (103, 32))


def check_split_and_invalid_frames(alice, bob):
    # Real split SB packet: do not apply until IAC SE is complete.
    alice.send(b'\xff\xfa\x1f\x00\x78')
    assert b'PONG' in bob.cmd('PING')
    alice.send(b'\x00\x28\xff\xf0')
    size(alice, (120, 40))
    # Both axes contain the Door escape byte inside Telnet control data.
    naws(alice, 29, 29)
    size(alice, (29, 29))
    naws(alice, 120, 40)
    size(alice, (120, 40))
    # Short/long NAWS payloads are ignored; keep the same PTY size.
    alice.send(b'\xff\xfa\x1f\x00\x64\x00\xff\xf0')
    size(alice, (120, 40))
    alice.send(b'\xff\xfa\x1f\x00\x64\x00\x1e\x00\xff\xf0')
    size(alice, (120, 40))


def check_size_limits_and_refusal(alice):
    for cols, rows, expected in [
        (20, 5, (20, 5)),
        (240, 100, (240, 100)),
        (0, 30, (80, 30)),
        (100, 0, (100, 24)),
        (19, 101, (80, 24)),
        (241, 4, (80, 24)),
        (65535, 65535, (80, 24)),
        (255, 50, (80, 50)),
        (80, 120, (80, 24)),
        (0, 0, (80, 24)),
    ]:
        naws(alice, cols, rows)
        size(alice, expected)
    naws(alice, 111, 33)
    size(alice, (111, 33))
    alice.send(b'\xff\xfc\x1f')
    size(alice, (80, 24))  # WONT NAWS restores defaults
    naws(alice, 120, 40)
    size(alice, (80, 24))  # unsolicited NAWS after refusal is ignored
    alice.send(b'\xff\xfb\x1f')
    naws(alice, 100, 30)
    size(alice, (100, 30))


def check_live_resize(alice, bob):
    output = alice.cmd('PAGER SIZE 90 28')
    assert b'ERR ' not in output, output
    pid, output = start_size_probe(alice)
    assert b'ENV 90 28' in output and b'IDENTITY 1:alice' in output, output
    assert size(alice, (90, 28)) == 0  # no NAWS: preserve the user's existing size
    check_resize_signals(alice)
    check_split_and_invalid_frames(alice, bob)
    check_size_limits_and_refusal(alice)
    _, other = start_size_probe(bob)
    assert b'IDENTITY 2:bob' in other
    naws(bob, 70, 18)
    size(bob, (70, 18))
    size(alice, (100, 30))
    alice.send(b'quit\r\n')
    check_return_and_exit(alice, pid)


def check_reentry_and_disconnect(alice, bob):
    pid, output = start_size_probe(alice)
    assert b'ENV 100 30' in output, output
    naws(alice, 80, 24)
    size(alice, (80, 24))
    alice.send(b'crash\r\n')
    check_return_and_exit(alice, pid)
    # Ordinary BBS NAWS remains effective when the next Door starts.
    naws(alice, 132, 43)
    assert b'PONG' in alice.cmd('PING')
    pid, output = start_size_probe(alice)
    assert b'ENV 132 43' in output, output
    alice.send(naws_frame(100, 30) + b'\x1d')
    check_return_and_exit(alice, pid)
    pid, output = start_size_probe(alice)
    assert b'ENV 100 30' in output, output
    naws(alice, 90, 25)
    size(alice, (90, 25))
    alice.close()
    gone(pid)
    size(bob, (70, 18))


def check_door_timeout(bob):
    bob.send(b'quit\r\n')
    check_bbs_return(bob)
    pid, _ = start_size_probe(bob, 3)
    naws(bob, 100, 30)
    size(bob, (100, 30))
    check_return_and_exit(bob, pid)


def check_stty_size(bob):
    # A second program uses stty rather than Python's terminal API.
    assert b'STTY> ' in bob.cmd('DOOR 2', b'STTY> ')
    naws(bob, 104, 35)
    output = bob.cmd('size', b'STTY> ')
    assert b'STTY_SIZE 35 104' in output, output
    bob.send(b'quit\r\n')
    check_bbs_return(bob)


def check_frontend_selection(bob):
    for launch in ('26', 'DOOR 26'):
        if launch == '26':
            bob.cmd('GAME', b'0:main] > ')
        assert b'AREA-WEB/1 SELECT' in bob.cmd(launch, b'CUI> ')
        bob.send(b'x')
        assert b'INPUT OK' in bob.until(b'INPUT OK')
        check_bbs_return(bob)


def run(binary):
    binary = str(Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix='ln-door-resize-') as directory:
        root = Path(directory)
        config = write_resize_doors(root)
        server = Server(
            binary,
            root / 'notes',
            members=root / 'members',
            telnet=True,
            menu=True,
            language='en',
            options=['--doors', str(config)],
        )
        clients = []

        def login(name):
            c = Client(server.port)
            clients.append(c)
            c.until()
            c.send(('REGISTER ' + name + '\r\nresize-test-password\r\n').encode())
            assert ('Logged in as ' + name).encode() in c.until()
            return c

        try:
            alice = login('alice')
            bob = login('bob')
            check_live_resize(alice, bob)
            check_reentry_and_disconnect(alice, bob)
            check_door_timeout(bob)
            check_stty_size(bob)
            check_frontend_selection(bob)
            print(
                'PASS live Door NAWS: existing 20..240 x 5..100 policy, missing/zero/invalid/duplicate/fragmented/refused notifications, SIGWINCH, identity/environment, independent sessions, quit/reentry/crash/escape/disconnect/timeout, BBS return, independent stty PTY app, automatic Telnet CUI selection'
            )
        finally:
            for c in clients:
                c.close()
            server.close()


if __name__ == '__main__':
    run(sys.argv[1])
