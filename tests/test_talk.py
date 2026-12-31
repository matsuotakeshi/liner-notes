"""Private routing, shared-history exclusion, connection lifetime and Telnet UI."""

import pathlib
import sys
import tempfile
import time
from test_board import Server
from test_runtime import Client
from test_members import auth, PASSWORD
from test_chat import join, until
from test_telnet import Client as Telnet


def command(c, text, prefix):
    c.send(text.encode() + b'\n')
    return until(c, prefix)


def roster(c, forbidden=b'private-secret'):
    c.send(b'W\n')
    lines = []
    while True:
        line = c.line()
        assert forbidden not in line and b'PRIVATE' not in line, line
        if line == b'CHAT END':
            return lines
        lines.append(line)


def register_members(binary, data, members, admins):
    server = Server(binary, data, members=members)
    try:
        for name in ('alice', 'bob', 'carol'):
            client = Client(server.port)
            try:
                auth(client, name, True)
            finally:
                client.close()
    finally:
        server.close()
    admins.write_text('1\n')


def enter_chat(alice, bob, carol, admin):
    for client, name in ((alice, 'alice'), (bob, 'bob'), (carol, 'carol'), (admin, 'alice')):
        auth(client, name)
    for client in (alice, bob, carol):
        join(client)
    alice_id, bob_id = [x.greeting.split()[1].decode() for x in (alice, bob)]
    roster(alice)
    roster(bob)
    roster(carol)
    return alice_id, bob_id


def check_private_exchange(alice, bob, carol, alice_id, bob_id):
    command(alice, '/TALK ' + bob_id, b'CHAT TALK OPEN ')
    command(alice, 'private-secret こんにちは', b'CHAT PRIVATE TO ' + bob_id.encode() + b' ')
    assert until(bob, b'CHAT PRIVATE FROM ' + alice_id.encode() + b' ').endswith(
        'private-secret こんにちは'.encode()
    )
    roster(carol)
    command(bob, '/REPLY', b'CHAT TALK OPEN ' + alice_id.encode())
    command(bob, 'reply-private-secret', b'CHAT PRIVATE TO ')
    assert until(alice, b'CHAT PRIVATE FROM ').endswith(b'reply-private-secret')
    roster(carol)


def check_second_connection(server, alice, bob, carol):
    # Fresh participant and another connection of the recipient see no DM.
    extra = Client(server.port)
    try:
        auth(extra, 'bob')
        extra.send(b'CHAT\n')
        extra.expect(b'CHAT OPEN')
        while True:
            line = extra.line()
            assert b'private-secret' not in line and b'PRIVATE' not in line
            if line.startswith(b'CHAT JOIN ' + extra.greeting.split()[1] + b' '):
                break
        time.sleep(0.55)
        command(alice, '/SAY //', b'CHAT PRIVATE TO ')
        assert until(bob, b'CHAT PRIVATE FROM ').endswith(b'//')
        roster(extra)
        roster(carol)
    finally:
        extra.close()


def reselect_recipient(alice, replacement):
    # Explicit selection prompt; invalid selections stay private/blocked.
    alice.send(b'/TALK\n')
    alice.send(b'not-a-number\n')
    until(alice, b'CHAT ERROR target')
    replacement_id = replacement.greeting.split()[1].decode()
    command(alice, replacement_id, b'CHAT TALK OPEN ' + replacement_id.encode())
    # Selection/roster round trips can take less than the 500 ms
    # send interval on Linux. Do not rely on incidental latency.
    time.sleep(0.55)
    command(alice, 'private-after-reselect', b'CHAT PRIVATE TO ')
    until(replacement, b'CHAT PRIVATE FROM ')


def check_recipient_loss(server, alice, bob, carol, admin):
    # Target leaves: sender remains in blocked private mode, never public.
    bob.close()
    until(alice, b'CHAT TALK GONE')
    command(alice, 'must-not-be-public', b'CHAT ERROR target')
    replacement = Client(server.port)
    try:
        auth(replacement, 'bob')
        join(replacement)
        command(alice, 'still-must-not-be-public', b'CHAT ERROR target')
        roster(carol, b'must-not-be-public')
        roster(replacement, b'must-not-be-public')
        command(alice, '//', b'CHAT TALK CLOSED')
        reselect_recipient(alice, replacement)
        command(admin, 'SUSPEND 2', b'SUSPENDED 2')
        until(alice, b'CHAT TALK GONE')
        command(alice, 'blocked-by-suspension', b'CHAT ERROR target')
        roster(carol, b'blocked-by-suspension')
        command(admin, 'RESUME 2', b'RESUMED 2')
    finally:
        replacement.close()


def check_explicit_public_return(alice, carol, alice_id):
    command(alice, '//', b'CHAT TALK CLOSED')
    for target in (alice_id, '999999999999999999999999999999', '0', '1234567'):
        command(alice, '/TALK ' + target, b'CHAT ERROR target')
        command(alice, 'no-public-fallback', b'CHAT ERROR target')
        roster(carol, b'no-public-fallback')
        command(alice, '//', b'CHAT TALK CLOSED')
    time.sleep(0.55)
    command(alice, 'public-again', b'CHAT SAY ')
    assert until(carol, b'CHAT SAY ').endswith(b'public-again')
    command(alice, '//', b'CHAT CLOSED')
    command(carol, '//', b'CHAT CLOSED')


def check_private_routing(binary, data, members, admins):
    server = Server(binary, data, members=members, admins=admins)
    alice, bob, carol, admin = [Client(server.port) for _ in range(4)]
    try:
        alice_id, bob_id = enter_chat(alice, bob, carol, admin)
        check_private_exchange(alice, bob, carol, alice_id, bob_id)
        check_second_connection(server, alice, bob, carol)
        check_recipient_loss(server, alice, bob, carol, admin)
        check_explicit_public_return(alice, carol, alice_id)
    finally:
        alice.close()
        bob.close()
        carol.close()
        admin.close()
        server.close()


def join_via_telnet(alice, bob):
    ids = []
    for client, name in ((alice, 'alice'), (bob, 'bob')):
        initial = client.until()
        ids.append(initial.split(b'RTBBS-PROBE ')[1].split()[0])
        client.cmd('LOGIN ' + name, b'> ')
        client.cmd(PASSWORD)
        client.cmd('CHAT', b'Chat> ')
    alice.until(b'Chat> ')
    return ids


def check_draft_redraw(alice, bob, ids):
    prompt = b'Talk #' + ids[1] + b'> '
    assert b'Private talk' in alice.cmd('/TALK ' + ids[1].decode(), prompt)
    alice.send('下書き'.encode())
    alice.until('下書き'.encode())
    bob.cmd('/TALK ' + ids[0].decode(), b'Talk #' + ids[0] + b'> ')
    bob.cmd('private incoming', b'Talk #' + ids[0] + b'> ')
    assert b'Private from' in alice.until(prompt + '下書き'.encode())
    alice.send(b'\r\n')
    assert '下書き'.encode() in alice.until(prompt)
    assert '下書き'.encode() in bob.until(b'Talk #' + ids[0] + b'> ')


def check_language_and_exit(alice, bob, ids):
    alice.cmd('/LANG ja', ('個別 #' + ids[1].decode() + '> ').encode())
    assert '共通チャット'.encode() in alice.cmd('//', 'チャット> '.encode())
    alice.cmd('//')
    bob.until(b'Talk unavailable (// returns to room)> ')
    bob.cmd('//', b'Chat> ')
    bob.cmd('//')


def check_telnet_prompts(binary, data, members):
    server = Server(binary, data, members=members, menu=True, telnet=True, language='en')
    alice, bob = Telnet(server.port), Telnet(server.port)
    try:
        ids = join_via_telnet(alice, bob)
        check_draft_redraw(alice, bob, ids)
        check_language_and_exit(alice, bob, ids)
    finally:
        alice.close()
        bob.close()
        server.close()


def run(binary):
    binary = str(pathlib.Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix='private-talk-') as d:
        directory = pathlib.Path(d)
        data = directory / 'bbs'
        members = directory / 'members'
        admins = directory / 'admins'
        register_members(binary, data, members, admins)
        check_private_routing(binary, data, members, admins)
        check_telnet_prompts(binary, data, members)
    print(
        'PASS: private sender/recipient routing, reply, no history/third-party/same-account leaks, stale target and suspension blocking, explicit public return, bilingual Telnet private prompts and draft redraw'
    )


if __name__ == '__main__':
    run(sys.argv[1])
