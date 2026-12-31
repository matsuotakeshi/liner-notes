"""Persistent per-member arrival settings, multi-session propagation and journal failures."""

from contextlib import closing
import pathlib
import sys
import tempfile
import struct
import os
import socket
from connection_fixture import connected_clients
from runtime_startup_fixture import probe_startup
from journal_fixture import journal_checksum
from test_board import Server
from test_runtime import Client
from member_fixture import login_member
from test_members import auth, PASSWORD
from chat_fixture import command
from test_mail_arrival import send, notice, quiet, JA, MP
from test_telnet import Client as Telnet, disconnected


def _check_notification_writes(binary, data, members):
    with (
        closing(Server(binary, data, members=members)) as server,
        connected_clients(Client, server.port, 3) as (alice, bob, guest),
    ):
        auth(alice, 'alice', True)
        auth(bob, 'bob', True)
        command(guest, 'MAIL NOTIFY OFF', b'ERR login required')
        before = members.stat().st_size
        command(bob, 'MAIL NOTIFY', b'MAIL NOTIFY ON')
        command(bob, 'MAIL NOTIFY ON', b'MAIL NOTIFY ON')
        assert members.stat().st_size == before
        command(bob, 'MAIL NOTIFY OFF', b'MAIL NOTIFY OFF')
        assert members.stat().st_size == before + 128
        before = members.stat().st_size
        command(bob, 'MAIL NOTIFY OFF', b'MAIL NOTIFY OFF')
        assert members.stat().st_size == before
        command(alice, 'MAIL NOTIFY', b'MAIL NOTIFY ON')
        command(bob, 'MAIL NOTIFY', b'MAIL NOTIFY OFF')
        assert members.stat().st_size == before


def _login_with_gap(alice, bob, gap, second_bob):
    for client, name in ((alice, 'alice'), (bob, 'bob'), (second_bob, 'bob')):
        login_member(client, name, PASSWORD)
    # Leave a vacant slot between the two signed-in sessions. The setting
    # change must reach both, and a later delivery must cross the gap.
    gap.until()
    gap.sock.shutdown(socket.SHUT_WR)
    disconnected(gap)


def _check_notifications_across_sessions(binary, data, members):
    with (
        closing(
            Server(binary, data, members=members, menu=True, telnet=True, language='en')
        ) as server,
        connected_clients(Telnet, server.port, 4) as (alice, bob, gap, second_bob),
    ):
        _login_with_gap(alice, bob, gap, second_bob)
        assert b'OFF' in bob.cmd('MAIL NOTIFY', MP)
        bob.cmd('0')
        send(alice)
        quiet(bob)
        quiet(second_bob)
        assert b'ON' in second_bob.cmd('MAIL NOTIFY ON', MP)
        second_bob.cmd('0')
        quiet(bob)
        quiet(second_bob)
        send(alice)
        notice(bob)
        notice(second_bob)
        bob.cmd('POST draft', b'Body > ')
        send(alice)
        notice(second_bob)
        quiet(bob)
        assert b'OFF' in second_bob.cmd('MAIL NOTIFY OFF', MP)
        second_bob.cmd('0')
        bob.cmd('/CANCEL')
        quiet(bob)
        second_bob.cmd('LANG ja')
        assert '新着メール通知: ON'.encode() in second_bob.cmd(
            'MAIL NOTIFY ON', '0終了)> '.encode()
        )
        second_bob.cmd('0')
        quiet(bob)
        quiet(second_bob)
        send(alice)
        notice(bob)
        notice(second_bob, JA)
        second_bob.cmd('MAIL NOTIFY OFF', '0終了)> '.encode())
        second_bob.cmd('0')


def _check_preferences_after_restart(binary, data, members):
    with (
        closing(Server(binary, data, members=members)) as server,
        closing(Client(server.port)) as bob,
    ):
        auth(bob, 'bob')
        command(bob, 'MAIL NOTIFY', b'MAIL NOTIFY OFF')
        command(bob, '0', b'MAIL CLOSED')
        command(bob, 'PREFS SAVE', b'PREFS SAVED')
        command(bob, 'MAIL NOTIFY', b'MAIL NOTIFY OFF')


def _check_damaged_records(binary, data, members, raw):
    bad = bytearray(raw)
    offset = next(i for i in range(8, len(raw), 128) if raw[i] == ord('N'))
    bad[offset + 8] = 2
    h = journal_checksum(bad[offset : offset + 124])
    struct.pack_into('<I', bad, offset + 124, h)
    for damaged in [bytes(bad), raw[: offset + 127]]:
        members.write_bytes(damaged)
        r = probe_startup(binary, data, members)
        assert r.returncode and members.read_bytes() == damaged
    members.write_bytes(raw)


def _check_failed_append(binary, data, members, raw):
    from fault_io import limited_journal_server

    limit = len(raw) + 64

    with (
        closing(limited_journal_server(binary, data, members, limit)) as server,
        closing(Client(server.port)) as bob,
    ):
        auth(bob, 'bob')
        command(bob, 'MAIL NOTIFY ON', b'ERR member storage unavailable')
    assert members.stat().st_size == limit
    r = probe_startup(binary, data, members)
    assert r.returncode


def run(binary):
    binary = str(pathlib.Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix='mailnotify-') as d:
        p = pathlib.Path(d)
        data = p / 'bbs'
        members = p / 'members'
        _check_notification_writes(binary, data, members)
        _check_notifications_across_sessions(binary, data, members)
        _check_preferences_after_restart(binary, data, members)
        raw = members.read_bytes()
        _check_damaged_records(binary, data, members, raw)
        if os.name == 'posix':
            _check_failed_append(binary, data, members, raw)
    print(
        'PASS: default ON, owner-only persistent ON/OFF/query, idempotent writes, live peer updates, pending-notice cancellation, no replay on ON, restart, language/preferences isolation, malformed/truncated journal rejection'
    )


if __name__ == '__main__':
    run(sys.argv[1])
