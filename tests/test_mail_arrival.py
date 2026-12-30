"""Live private mail notifications and safe Telnet prompt restoration."""

import pathlib
import sys
import tempfile
import time
import select
from test_board import Server
from test_runtime import Client
from test_members import auth, PASSWORD
from test_mail import send as raw_send
from test_talk import command
from test_telnet import Client as Telnet

EN = b'new mail message(s) arrived'
JA = '新着メールが'.encode()
MP = b'0 exit)> '


def quiet(c):
    end = time.monotonic() + 0.25
    while time.monotonic() < end:
        if select.select([c.sock], [], [], max(0, end - time.monotonic()))[0]:
            c.receive()
    assert EN not in c.buf and JA not in c.buf, c.buf


def send(c, target='bob'):
    c.cmd('MAIL SEND ' + target + ' secret-title', b'Body > ')
    c.cmd('secret-body', b'Body > ')
    assert b'saved and sent' in c.cmd('.', MP)


def notice(c, marker=EN):
    out = c.until(marker)
    out += c.until()
    return out


def check_raw_delivery(binary, data, members):
    server = Server(binary, data, members=members)
    alice, bob, carol = [Client(server.port) for _ in range(3)]
    try:
        for terminal, name in [(alice, 'alice'), (bob, 'bob'), (carol, 'carol')]:
            auth(terminal, name, True)
        raw_send(alice, 'bob', 'raw', 'body')
        command(bob, 'PING', b'PONG')
    finally:
        alice.close()
        bob.close()
        carol.close()
        server.close()


def login_terminals(alice, bob, other_bob, carol):
    for terminal, name in [(alice, 'alice'), (bob, 'bob'), (other_bob, 'bob'), (carol, 'carol')]:
        terminal.until()
        terminal.cmd('LOGIN ' + name, b'> ')
        terminal.cmd(PASSWORD)


def check_partial_line(alice, bob, other_bob, carol):
    bob.send(b'PI')
    bob.until(b'PI')
    send(alice)
    out = bob.until(b'] > PI')
    assert EN in out and b'secret-title' not in out and b'secret-body' not in out
    assert b'PONG' in bob.cmd('NG')
    assert EN in notice(other_bob)
    quiet(carol)
    quiet(bob)


def send_and_expect_copy(alice, other_bob):
    send(alice)
    notice(other_bob)


def check_editor_deferral(alice, bob, other_bob):
    bob.cmd('POST draft', b'Body > ')
    send_and_expect_copy(alice, other_bob)
    send_and_expect_copy(alice, other_bob)
    quiet(bob)
    bob.cmd('/CANCEL')
    out = notice(bob)
    assert b'2 new mail' in out


def check_password_deferral(alice, bob, other_bob):
    time.sleep(1.05)
    bob.cmd('PASSWD', b'> ')
    send_and_expect_copy(alice, other_bob)
    quiet(bob)
    bob.cmd('/CANCEL')
    notice(bob)


def check_japanese_redraw(alice, bob, other_bob):
    bob.cmd('LANG ja')
    send(alice)
    assert JA in notice(bob, JA)
    notice(other_bob)
    # Restore the pending UTF-8 command at the prompt and execute it just once.
    prefix = 'ECHO 受信'.encode()
    bob.send(prefix)
    bob.until(prefix)
    send(alice)
    restored = bob.until(b'] > ' + prefix)
    assert (
        JA in restored
        and b'secret-title' not in restored
        and b'secret-body' not in restored
    )
    answer = bob.cmd('確認')
    assert answer.splitlines().count('受信確認'.encode()) == 1
    notice(other_bob)


def check_failed_send_and_logout(alice, bob, other_bob, carol):
    # Failed delivery produces no arrival notification.
    assert b'unavailable' in alice.cmd('MAIL SEND missing fail', MP)
    quiet(bob)
    quiet(other_bob)
    bob.cmd('LOGOUT')
    send_and_expect_copy(alice, other_bob)
    quiet(bob)
    quiet(carol)


def check_live_delivery(binary, data, members):
    server = Server(binary, data, members=members, menu=True, telnet=True, language='en')
    alice, bob, other_bob, carol = [Telnet(server.port) for _ in range(4)]
    try:
        login_terminals(alice, bob, other_bob, carol)
        check_partial_line(alice, bob, other_bob, carol)
        check_editor_deferral(alice, bob, other_bob)
        check_password_deferral(alice, bob, other_bob)
        check_japanese_redraw(alice, bob, other_bob)
        check_failed_send_and_logout(alice, bob, other_bob, carol)
    finally:
        for terminal in [alice, bob, other_bob, carol]:
            terminal.close()
        server.close()


def run(binary):
    binary = str(pathlib.Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix='arrival-') as d:
        directory = pathlib.Path(d)
        data = directory / 'bbs'
        members = directory / 'members'
        check_raw_delivery(binary, data, members)
        check_live_delivery(binary, data, members)
    print(
        'PASS: committed live arrivals on all recipient connections, no third-party/content leaks, partial input redraw, deferred editor/password aggregation, Japanese/English, failed send/logout/raw isolation'
    )


if __name__ == '__main__':
    run(sys.argv[1])
