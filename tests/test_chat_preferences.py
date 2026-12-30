"""Durable chat controls, shared account state and journal failure behavior."""

import os
import pathlib
import signal
import struct
import subprocess
import sys
import tempfile
from journal_fixture import journal_checksum
from test_board import Server
from test_runtime import Client
from test_members import auth
from test_chat import join
from test_talk import command, roster
from test_chat_controls import settings


def connect(s, name, create=False):
    c = Client(s.port)
    auth(c, name, create)
    join(c)
    return c


def check_duplicate_suppression(bob, second_bob, users):
    settings(bob, '/MUTE alice')
    assert b'CHAT MUTED alice' in settings(second_bob, '/MUTES')
    settings(second_bob, '/MUTE carol')
    preferences = settings(bob, '/MUTES')
    assert b'CHAT MUTED alice' in preferences and b'CHAT MUTED carol' in preferences
    settings(bob, '/TALK OFF')
    assert b'CHAT RECEIVE OFF' in settings(second_bob, '/MUTES')
    # Duplicate operations must not append to the account journal.
    size = users.stat().st_size
    settings(second_bob, '/TALK OFF')
    settings(second_bob, '/MUTE alice')
    assert users.stat().st_size == size
    settings(second_bob, '/MUTES')
    assert users.stat().st_size == size
    command(second_bob, '/MUTE missing', b'CHAT ERROR mute')
    assert users.stat().st_size == size


def check_incremental_settings(alice, bob, second_bob, second_id):
    command(alice, 'T ' + second_id, b'CHAT TALK OPEN ')
    command(alice, 'blocked-peer', b'CHAT ERROR refused')
    roster(second_bob, b'blocked-peer')
    # Changes from either connection are incremental, not stale whole-list replacements.
    settings(second_bob, '/UNMUTE carol')
    preferences = settings(bob, '/MUTES')
    assert b'CHAT MUTED alice' in preferences and b'CHAT MUTED carol' not in preferences
    settings(second_bob, '/TALK ON')
    command(alice, 'still-muted', b'CHAT ERROR refused')
    command(alice, '//', b'CHAT TALK CLOSED')
    command(alice, 'history-must-stay-hidden', b'CHAT SAY ')
    settings(bob, '/TALK OFF')


def check_shared_account(binary, data, users):
    server = Server(binary, data, members=users)
    clients = []
    try:
        alice = connect(server, 'alice', True)
        bob = connect(server, 'bob', True)
        carol = connect(server, 'carol', True)
        second_bob = connect(server, 'bob')
        clients = [alice, bob, carol, second_bob]
        bob_id = bob.greeting.split()[1].decode()
        second_id = second_bob.greeting.split()[1].decode()
        assert bob_id != second_id, 'two logins for bob must have distinct connection IDs'
        for client in clients:
            roster(client)
        check_duplicate_suppression(bob, second_bob, users)
        check_incremental_settings(alice, bob, second_bob, second_id)
    finally:
        for client in clients:
            client.close()
        server.close()


def check_history_after_restart(binary, data, users):
    server = Server(binary, data, members=users)
    clients = []
    try:
        alice = connect(server, 'alice')
        bob = connect(server, 'bob')
        clients = [alice, bob]
        preferences = settings(bob, '/MUTES')
        assert b'CHAT RECEIVE OFF' in preferences and b'CHAT MUTED alice' in preferences
        command(alice, 'persisted-public', b'CHAT SAY ')
        roster(bob, b'persisted-public')
        command(bob, '/LEAVE', b'CHAT CLOSED')
        bob.send(b'CHAT\n')
        rows = []
        while True:
            line = bob.line()
            rows.append(line)
            assert b'persisted-public' not in line
            if line.startswith(b'CHAT JOIN ') and b' bob\t' in line:
                break
        # Offline registered users are valid mute targets.
        settings(bob, '/MUTE carol')
        settings(bob, '/UNMUTE carol')
        settings(bob, '/TALK ON')
        settings(bob, '/UNMUTE alice')
    finally:
        for client in clients:
            client.close()
        server.close()


def check_removals_persist(binary, data, users):
    server = Server(binary, data, members=users)
    bob = connect(server, 'bob')
    try:
        preferences = settings(bob, '/MUTES')
        assert b'CHAT RECEIVE ON' in preferences and b'CHAT MUTED' not in preferences
    finally:
        bob.close()
        server.close()


def malformed_record(original, kind, offset, value):
    row = bytearray(
        next(
            original[i : i + 128]
            for i in range(8, len(original), 128)
            if original[i] == ord(kind)
        )
    )
    if offset in (4, 12):
        struct.pack_into('<I', row, offset, value)
    else:
        row[offset] = value
    checksum = journal_checksum(row[:124])
    struct.pack_into('<I', row, 124, checksum)
    return row


def restart_damaged(binary, data, users):
    result = subprocess.run(
        [binary, '0', str(data), str(users)], capture_output=True, timeout=10
    )
    return result


def check_malformed_journal(binary, data, users, original, raw):
    # Valid-checksum malformed records are rejected without rewriting the file.
    for kind, offset, value in [
        ('C', 8, 2),
        ('C', 9, 1),
        ('M', 12, 0),
        ('M', 12, 2),
        ('M', 12, 999),
        ('M', 16, 1),
        ('M', 4, 999),
    ]:
        row = malformed_record(original, kind, offset, value)
        bad = raw + row
        users.write_bytes(bad)
        result = restart_damaged(binary, data, users)
        assert result.returncode and users.read_bytes() == bad
    users.write_bytes(raw[:-1])
    result = restart_damaged(binary, data, users)
    assert result.returncode and users.read_bytes() == raw[:-1]
    users.write_bytes(raw)


def check_short_write(binary, data, users, raw):
    import fault_io as resource

    limit = len(raw) + 64

    def size_limit():
        signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
        resource.setrlimit(resource.RLIMIT_FSIZE, (limit, limit))

    server = Server(
        binary, data, members=users, preexec_fn=size_limit, options=["--user-log", "-"]
    )
    bob = connect(server, 'bob')
    try:
        command(bob, '/TALK OFF', b'ERR member storage unavailable')
    finally:
        bob.close()
        server.close()
    assert users.stat().st_size == limit
    result = restart_damaged(binary, data, users)
    assert result.returncode and users.stat().st_size == limit
    print(
        'PASS: short write does not acknowledge saved settings; damaged restart rejected unchanged'
    )


def run(binary):
    binary = str(pathlib.Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix='chat-preferences-') as d:
        directory = pathlib.Path(d)
        data = directory / 'bbs'
        users = directory / 'members'
        check_shared_account(binary, data, users)
        original = users.read_bytes()
        board = data.read_bytes()
        check_history_after_restart(binary, data, users)
        check_removals_persist(binary, data, users)
        raw = users.read_bytes()
        assert data.read_bytes() == board
        check_malformed_journal(binary, data, users, original, raw)
        if os.name == 'posix':
            check_short_write(binary, data, users, raw)
        print(
            'PASS: durable receive/mute settings and removal, multi-session incremental updates, duplicate suppression, history filtering on rejoin, offline targets, malformed/truncated journal rejection'
        )


if __name__ == '__main__':
    run(sys.argv[1])
