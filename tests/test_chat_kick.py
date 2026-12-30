"""Admin chat removal, scoped connections, durable audit and failure paths."""

import os
import pathlib
import signal
import struct
import subprocess
import sys
import tempfile
from test_board import Server
from test_runtime import Client
from test_members import auth, PASSWORD
from test_chat import join, until
from test_talk import command, roster
from test_audit import history
from test_chat_controls import settings
from test_telnet import Client as Telnet


def register_members(binary, data, users, admins):
    server = Server(binary, data, members=users)
    try:
        for name in ('alice', 'bob', 'carol'):
            peer = Client(server.port)
            auth(peer, name, True)
            peer.close()
    finally:
        server.close()
    admins.write_text('1\n3\n')


def join_and_list(alice, bob, other_bob, bbs, peer):
    for client, name in [
        (alice, 'alice'),
        (bob, 'bob'),
        (other_bob, 'bob'),
        (bbs, 'bob'),
        (peer, 'carol'),
    ]:
        auth(client, name)
    for client in (alice, bob, other_bob, peer):
        join(client)
    for client in (alice, bob, other_bob, peer):
        roster(client)


def check_denials(alice, bob, journal):
    command(bob, '/KICK alice', b'ERR admin required')
    command(alice, '/KICK alice', b'ERR protected member')
    command(alice, '/KICK carol', b'ERR protected member')
    command(alice, '/KICK nobody', b'ERR member not found')
    assert journal.stat().st_size == 8


def check_removal_scope(alice, bob, other_bob, bbs, peer, journal):
    command(peer, 'T ' + bob.greeting.split()[1].decode(), b'CHAT TALK OPEN ')
    settings(bob, '/TALK OFF')
    settings(bob, '/MUTE alice')
    other_bob.send(b'unfinished-chat-draft')
    audit_size = journal.stat().st_size
    command(alice, '/KICK bob', b'CHAT KICK bob 2')
    assert journal.stat().st_size == audit_size + 32
    for client in (bob, other_bob):
        until(client, b'CHAT KICKED')
        assert client.sock.recv(1) == b''
    until(peer, b'CHAT TALK GONE')
    command(peer, 'no-public-fallback', b'CHAT ERROR target')
    command(bbs, 'PING', b'PONG')


def check_reentry(server, clients):
    # Account stays active and can re-enter; preferences survive removal.
    fresh = Client(server.port)
    clients.append(fresh)
    auth(fresh, 'bob')
    join(fresh)
    preferences = settings(fresh, '/MUTES')
    assert b'CHAT RECEIVE OFF' in preferences and b'CHAT MUTED alice' in preferences


def check_audit_filters(alice):
    command(alice, '/LEAVE', b'CHAT CLOSED')
    entries, _ = history(alice, 'AUDIT ACTOR alice')
    assert len(entries) == 1 and entries[0][4:] == ('CHAT_KICK', 2, 0)
    entries, _ = history(alice, 'AUDIT ARTICLE 1')
    assert not entries


def check_chat_removal(binary, data, args, journal):
    server = Server(binary, data, **args)
    clients = [Client(server.port) for _ in range(5)]
    alice, bob, other_bob, bbs, peer = clients
    try:
        join_and_list(alice, bob, other_bob, bbs, peer)
        check_denials(alice, bob, journal)
        check_removal_scope(alice, bob, other_bob, bbs, peer, journal)
        check_reentry(server, clients)
        check_audit_filters(alice)
    finally:
        for client in clients:
            client.close()
        server.close()


def check_audit_restart(binary, data, args):
    server = Server(binary, data, **args)
    alice = Client(server.port)
    try:
        auth(alice, 'alice')
        entries, _ = history(alice)
        assert entries[0][4] == 'CHAT_KICK'
    finally:
        alice.close()
        server.close()


def attempt_restart(binary, admins, data, users):
    result = subprocess.run(
        [binary, '--admins', str(admins), '0', str(data), str(users)],
        capture_output=True,
        timeout=10,
    )
    return result


def check_invalid_journal(binary, admins, data, users, journal, raw):
    for offset, value in [(1, 0), (8, 0), (8, 1), (12, 1), (16, 0)]:
        bad = bytearray(raw)
        row = bytearray(bad[-32:])
        if offset == 1:
            row[offset] = value
        else:
            struct.pack_into('<I', row, offset, value)
        checksum = 2166136261
        for byte in row[:28]:
            checksum = ((checksum ^ byte) * 16777619) & 0xFFFFFFFF
        struct.pack_into('<I', row, 28, checksum)
        bad[-32:] = row
        journal.write_bytes(bad)
        result = attempt_restart(binary, admins, data, users)
        assert result.returncode and journal.read_bytes() == bad
    journal.write_bytes(raw)


def grow_journal(binary, data, args):
    # Grow moderation journal beyond the other files before limiting writes.
    server = Server(binary, data, **args)
    alice = Client(server.port)
    auth(alice, 'alice')
    join(alice)
    try:
        for _ in range(40):
            command(alice, '/KICK bob', b'CHAT KICK bob 0')
    finally:
        alice.close()
        server.close()


def check_partial_write(binary, admins, data, users, args, journal, raw):
    import fault_io as resource

    grow_journal(binary, data, args)
    limit = journal.stat().st_size + 16

    def size_limit():
        signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
        resource.setrlimit(resource.RLIMIT_FSIZE, (limit, limit))

    server = Server(binary, data, preexec_fn=size_limit, options=["--user-log", "-"], **args)
    alice, bob = Client(server.port), Client(server.port)
    try:
        auth(alice, 'alice')
        auth(bob, 'bob')
        join(alice)
        join(bob)
        command(alice, '/KICK bob', b'ERR moderation storage uncertain')
        bob.send(b'/LEAVE\n')
        until(bob, b'CHAT CLOSED')
        command(bob, 'PING', b'PONG')
    finally:
        alice.close()
        bob.close()
        server.close()
    assert journal.stat().st_size == limit
    result = attempt_restart(binary, admins, data, users)
    assert result.returncode and journal.stat().st_size == limit
    journal.write_bytes(raw)


def check_telnet_removal(binary, data, args):
    server = Server(binary, data, menu=True, telnet=True, language='en', **args)
    alice, bob = Telnet(server.port), Telnet(server.port)
    try:
        for client, name in [(alice, 'alice'), (bob, 'bob')]:
            client.until()
            client.cmd('LOGIN ' + name, b'> ')
            client.cmd(PASSWORD)
            client.cmd('CHAT', b'Chat> ')
        alice.until(b'Chat> ')
        bob.cmd('/LANG ja', 'チャット> '.encode())
        alice.send(b'/KICK bob\r\n')
        alice.until(b'connection(s) closed.')
        alice.until(b'Chat> ')
        assert '管理者の操作'.encode() in bob.until('接続を終了します。'.encode())
        alice.cmd('/LEAVE')
        assert b'Chat removal order' in alice.cmd('AUDIT')
    finally:
        alice.close()
        bob.close()
        server.close()


def run(binary):
    binary = str(pathlib.Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix='chat-kick-') as directory:
        root = pathlib.Path(directory)
        data = root / 'bbs'
        users = root / 'members'
        admins = root / 'admins'
        journal = root / 'bbs.moderation'
        register_members(binary, data, users, admins)
        args = dict(members=users, admins=admins)
        check_chat_removal(binary, data, args, journal)
        raw = journal.read_bytes()
        check_audit_restart(binary, data, args)
        check_invalid_journal(binary, admins, data, users, journal, raw)
        # Actual partial-write on FreeBSD: no removal without committed audit.
        if os.name == 'posix':
            check_partial_write(binary, admins, data, users, args, journal, raw)
        check_telnet_removal(binary, data, args)
        print(
            'PASS: admin-only kick, protected admins, all target chat connections closed, BBS peer unaffected, private target blocked, reconnect/preferences intact, durable filtered audit, malformed journal rejection and bilingual Telnet'
        )


if __name__ == '__main__':
    run(sys.argv[1])
