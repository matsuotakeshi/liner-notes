import pathlib
import sys
import tempfile
import subprocess
import os
import signal
import struct
from test_board import Server, post
from test_runtime import Client
from test_members import auth, PASSWORD
from test_moderation import expect
from test_ui import Menu
from test_telnet import Client as TelnetClient


def check_save_and_reload(client, bob, users):
    expect(client, 'PREFS', 'PREFS NONE')
    expect(client, 'PREFS LOAD', 'PREFS NONE')
    client.send(b'LANG en\n')
    assert b'en' in client.line()
    expect(client, 'PAGER ON', 'PAGER ON')
    expect(client, 'PREFS SAVE', 'PREFS SAVED en ON')
    saved_size = users.stat().st_size
    expect(client, 'PREFS SAVE', 'PREFS SAVED en ON')
    assert users.stat().st_size == saved_size
    expect(bob, 'PREFS SAVE', 'PREFS SAVED ja OFF')
    expect(client, 'PAGER OFF', 'PAGER OFF')
    expect(client, 'PREFS', 'PREFS STORED en ON')
    saved_size = users.stat().st_size
    expect(client, 'PREFS LOAD', 'PREFS LOADED en ON')
    expect(client, 'PAGER', 'PAGER ON')
    assert users.stat().st_size == saved_size


def check_session_isolation(peer, client):
    auth(peer, 'alice')
    expect(peer, 'PAGER', 'PAGER ON')
    expect(peer, 'PAGER OFF', 'PAGER OFF')
    expect(peer, 'PREFS SAVE', 'PREFS SAVED en OFF')
    expect(client, 'PAGER', 'PAGER ON')
    expect(client, 'PREFS LOAD', 'PREFS LOADED en OFF')


def save_account_preferences(binary, data, users):
    server = Server(binary, data, members=users)
    client, bob, peer = Client(server.port), Client(server.port), Client(server.port)
    try:
        expect(peer, 'PREFS SAVE', 'ERR login required')
        auth(client, 'alice', True)
        auth(bob, 'bob', True)
        check_save_and_reload(client, bob, users)
        check_session_isolation(peer, client)
        post(client, 'kept article', 'unchanged body')
    finally:
        client.close()
        bob.close()
        peer.close()
        server.close()


def check_english_menu(binary, data, users):
    server = Server(binary, data, members=users, menu=True, language='ja')
    client = Menu(server.port)
    try:
        client.until()
        client.cmd('LOGIN alice', '> ')
        assert 'Logged in as alice' in client.cmd(PASSWORD)
        assert 'OFF' in client.cmd('PAGER')
        client.cmd('PAGER ON')
        assert 'saved' in client.cmd('PREFS SAVE')
    finally:
        client.close()
        server.close()


def check_japanese_telnet(binary, data, users):
    server = Server(binary, data, members=users, menu=True, telnet=True, language='en')
    client = TelnetClient(server.port)
    try:
        client.until()
        client.cmd('LOGIN bob', b'> ')
        assert 'ログインしました'.encode() in client.cmd(PASSWORD)
        assert b'OFF' in client.cmd('PAGER')
        assert '保存済み設定'.encode() in client.cmd('PREFS')
    finally:
        client.close()
        server.close()


def attempt_restart(binary, data, users):
    result = subprocess.run(
        [binary, '0', str(data), str(users)], capture_output=True, timeout=10
    )
    return result


def check_corrupt_records(binary, data, users, raw):
    for field, value in [(4, 999), (8, 2), (9, 2), (10, 2), (11, 16), (12, 19), (16, 101)]:
        bad = bytearray(raw)
        row = bytearray(bad[-128:])
        row[field] = value if value < 256 else 255
        checksum = 2166136261
        for byte in row[:124]:
            checksum = ((checksum ^ byte) * 16777619) & 0xFFFFFFFF
        struct.pack_into('<I', row, 124, checksum)
        bad[-128:] = row
        users.write_bytes(bad)
        result = attempt_restart(binary, data, users)
        assert result.returncode and users.read_bytes() == bad
    users.write_bytes(raw[:-1])
    result = attempt_restart(binary, data, users)
    assert result.returncode and users.read_bytes() == raw[:-1]
    users.write_bytes(raw)
    print(
        'PASS: invalid member/language/pager/reserved bytes and truncated records rejected without rewrite'
    )


def check_short_write(binary, data, users, raw, board):
    import fault_io as resource

    limit = len(raw) + 64

    def size_limit():
        signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
        resource.setrlimit(resource.RLIMIT_FSIZE, (limit, limit))

    server = Server(
        binary, data, members=users, preexec_fn=size_limit, options=["--user-log", "-"]
    )
    client, peer = Client(server.port), Client(server.port)
    try:
        auth(client, 'alice')
        expect(client, 'PAGER OFF', 'PAGER OFF')
        expect(client, 'PREFS SAVE', 'ERR member storage unavailable')
        expect(client, 'PREFS LOAD', 'ERR member storage unavailable')
        expect(client, 'READ 1', 'ERR member storage unavailable')
        peer.send(b'LOGIN alice\n' + PASSWORD.encode() + b'\n')
        peer.expect(b'PASSWORD')
        peer.expect(b'ERR member storage unavailable')
        expect(client, 'PING', 'PONG')
    finally:
        client.close()
        peer.close()
        # The injected short write also makes disconnect autosave fail.
        server.proc.terminate()
        server.proc.wait(timeout=5)
        diagnostic = server.proc.stderr.read()
        assert diagnostic == 'disconnect preferences: ERR member storage unavailable\n', (
            diagnostic
        )
    assert users.stat().st_size == limit and data.read_bytes() == board
    result = attempt_restart(binary, data, users)
    assert result.returncode and users.stat().st_size == limit
    print(
        'PASS: actual short-write never acknowledges save; board/auth fail closed and truncated restart refused'
    )


def run(binary):
    binary = str(pathlib.Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix='prefs-') as directory:
        root = pathlib.Path(directory)
        data = root / 'data'
        users = root / 'users'
        save_account_preferences(binary, data, users)
        raw = users.read_bytes()
        board = data.read_bytes()
        assert sum(raw[i] == ord('f') for i in range(8, len(raw), 128)) == 3
        assert PASSWORD.encode() not in raw
        print(
            'PASS: guest rejection, missing defaults, explicit save/load, duplicate suppression and multi-session isolation'
        )
        check_english_menu(binary, data, users)
        check_japanese_telnet(binary, data, users)
        assert data.read_bytes() == board
        raw = users.read_bytes()
        print(
            'PASS: restart and Telnet restore each account language before login response; article bytes preserved'
        )
        check_corrupt_records(binary, data, users, raw)
        if os.name == 'posix':
            check_short_write(binary, data, users, raw, board)


if __name__ == '__main__':
    run(sys.argv[1])
