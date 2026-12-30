from preference_assertions import assert_preferences_only
import pathlib
import sys
import tempfile
import struct
import os
import signal
from test_board import Server, post, read
from runtime_startup_fixture import probe_startup
from test_runtime import Client
from test_members import auth, unread, PASSWORD
from test_catalog import switch
from test_notes import page, tree
from test_moderation import expect
from test_ui import Menu
from test_telnet import Client as TelnetClient
from test_list_pager import screens, command, MORE


def block(c, cmd, end):
    c.send((cmd + '\n').encode())
    rows = []
    while True:
        row = c.line()
        if row == end:
            return rows
        assert not row.startswith(b'ERR'), row
        rows.append(row)


def article(c, cmd):
    c.send((cmd + '\n').encode())
    h = c.line()
    assert h.startswith(b'ARTICLE '), h
    title = c.line()
    n = int(c.line().split()[-1])
    body = b''
    while n:
        if not c.buf:
            c.buf = c.sock.recv(8192)
        take = min(n, len(c.buf))
        body += c.buf[:take]
        c.buf = c.buf[take:]
        n -= take
    c.expect(b'END')
    return int(h.split()[1]), title, body


def findall(c, query):
    cursor = 1
    result = []
    while cursor:
        _, rows, cursor = page(c, f'FINDFROM {cursor} {query}')
        result += rows
    return result


def check_anonymous_ownership(binary):
    # Anonymous legacy author text must not become owned by a member named guest.
    with tempfile.TemporaryDirectory(prefix='anonymous-owner-') as d:
        workdir = pathlib.Path(d)
        data = workdir / 'data'
        users = workdir / 'users'
        bbs = Server(binary, data)
        account = Client(bbs.port)
        try:
            post(account, 'anonymous', 'body')
        finally:
            account.close()
            bbs.close()
        bbs = Server(binary, data, members=users)
        account = Client(bbs.port)
        try:
            auth(account, 'guest', True)
            expect(account, 'WITHDRAW 1 CONFIRM', 'ERR article owner')
            expect(account, 'RETITLE 1 stolen', 'ERR article owner')
        finally:
            account.close()
            bbs.close()
        print('PASS: reserved anonymous author text cannot be claimed by a same-name account')


def register_participants(binary, data, users):
    bbs = Server(binary, data, members=users)
    alice, bob, moderator = Client(bbs.port), Client(bbs.port), Client(bbs.port)
    try:
        auth(alice, 'alice', True)
        auth(bob, 'bob', True)
        auth(moderator, 'mod', True)
    finally:
        alice.close()
        bob.close()
        moderator.close()
        bbs.close()


def check_withdrawal(alice, bob, moderator, guest):
    root = post(alice, 'original', 'body-original')
    child = post(bob, 'child', 'child-body', root)
    expect(bob, f'WITHDRAW {root} CONFIRM', 'ERR article owner')
    expect(moderator, f'WITHDRAW {root}', f'WITHDRAW CONFIRM {root}')
    expect(guest, f'WITHDRAW {root} CONFIRM', 'ERR login required')
    expect(alice, f'WITHDRAW {root}', f'WITHDRAW CONFIRM {root}')
    assert read(alice, root)[1] == 'original'
    expect(bob, f'RETITLE {root} bad', 'ERR article owner')
    expect(alice, f'RETITLE {root} 日本語-title', f'RETITLED {root}')
    assert read(bob, root)[1] == '日本語-title'
    expect(moderator, f'RETITLE {root} admin-title', f'RETITLED {root}')
    assert findall(bob, 'ALL alice admin-title')[0].endswith(b'admin-title')
    expect(alice, f'WITHDRAW {root} CONFIRM', f'WITHDRAW SAVED {root}')
    expect(alice, f'WITHDRAW {root} CONFIRM', f'WITHDRAW SAVED {root}')
    expect(bob, f'READ {root}', f'WITHDRAWN {root} PARENT 0')
    expect(moderator, f'INSPECT {root}', f'WITHDRAWN {root} PARENT 0')
    expect(moderator, f'RESTORE {root}', 'ERR article withdrawn')
    expect(alice, f'RETITLE {root} blocked', 'ERR article hidden')
    expect(alice, f'REPLY {root} blocked', 'ERR article hidden')
    assert tree(bob, root) == []
    expect(bob, f'READ {child}', f'HIDDEN {child} PARENT {root}')
    assert root not in unread(bob) and child not in unread(bob)
    assert not findall(bob, 'ALL * admin-title') and not findall(bob, 'ALL * body-original')


def check_cross_board_search(alice, bob, moderator):
    switch(alice, 2)
    secret = post(alice, 'private-word', 'secret-body')
    switch(alice, 3)
    other_article = post(alice, 'other-title', 'needle')
    last = post(bob, 'main-title', 'needle')
    for i in range(10):
        post(bob, f'many-{i}', 'needle')
    rows = findall(bob, 'ALL alice *')
    assert len(rows) == 1 and rows[0].startswith(f'{other_article} 3 '.encode())
    assert all(b'private-word' not in row for row in findall(bob, 'ALL * *'))
    expect(bob, f'READGLOBAL {secret}', 'ERR no article')
    expect(bob, 'INFO 2', 'ERR board unavailable')
    assert '日本語の案内'.encode() in block(bob, 'INFO', b'END INFO')[1]
    assert block(alice, 'INFO 2', b'END INFO')[1] == b'DESCRIPTION secret-information'
    expect(alice, f'RETITLE {last} cross-board', 'ERR no article')
    expect(moderator, f'HIDE {last}', f'HIDDEN SAVED {last}')
    assert last not in [int(x.split()[0]) for x in findall(bob, 'ALL * needle')]
    return other_article


def check_scan_order_and_visibility(alice, bob, moderator, guest, other_article):
    before = unread(bob)
    expected = [int(x.split()[0]) for x in findall(bob, 'ALL * needle')]
    got = [article(bob, 'SCAN ALL * needle')[0]]
    for _ in expected[1:]:
        got.append(article(bob, 'CONTINUE')[0])
    expect(bob, 'CONTINUE', 'SCAN END')
    assert got == expected
    # The same Core filter preserves reverse order and end signalling.
    reverse = [article(bob, 'SCAN DESC ALL * needle')[0]]
    for _ in expected[1:]:
        reverse.append(article(bob, 'CONTINUE')[0])
    expect(bob, 'CONTINUE', 'SCAN END')
    assert reverse == list(reversed(expected))
    expect(bob, 'FIND ALL no_such_member *', 'ERR find syntax')
    expect(bob, 'SCAN ALL no_such_member *', 'ERR find syntax')
    assert [int(x.split()[0]) for x in findall(guest, 'SUBTREE alice needle')] == [other_article]
    switch(bob, 1)
    assert unread(bob) == before
    article(bob, 'SCAN ALL alice *')
    bob.send(b'STOP\n')
    assert bob.line() == '連続読み出しを中止しました。'.encode()
    expect(bob, 'PING', 'PONG')
    assert article(alice, 'SCAN ALL * needle')[0] == other_article
    next_id = expected[1]
    expect(moderator, f'HIDE {next_id}', f'HIDDEN SAVED {next_id}')
    assert article(alice, 'CONTINUE')[0] == expected[2]
    alice.send(b'STOP\n')
    alice.line()
    expect(moderator, f'RESTORE {next_id}', f'RESTORED {next_id}')
    switch(alice, 3)
    expect(alice, f'RETITLE {other_article} other-title-final', f'RETITLED {other_article}')


def check_profile_visibility(alice, bob, moderator, guest):
    expect(guest, 'PROFILE alice', 'ERR login required')
    expect(alice, 'HANDLE アリス', 'PROFILE SAVED')
    expect(alice, 'BIO FreeBSDと掲示板が好き', 'PROFILE SAVED')
    assert block(bob, 'PROFILE alice', b'END PROFILE')[1:] == [
        'HANDLE アリス'.encode(),
        'BIO FreeBSDと掲示板が好き'.encode(),
        b'LOCATION ',
        b'OCCUPATION ',
        b'INTERESTS ',
        b'WEBSITE ',
        b'CONTACT ',
    ]
    _, rows, _ = page(bob, 'PROFILES 掲示板')
    assert rows[0].startswith(b'1 alice ')
    expect(bob, 'HANDLE Bob', 'PROFILE SAVED')
    expect(bob, 'BIO intro', 'PROFILE SAVED')
    expect(bob, 'BIO', 'PROFILE SAVED')
    assert block(alice, 'PROFILE bob', b'END PROFILE')[2] == b'BIO '
    expect(alice, 'BIO ' + 'x' * 321, 'ERR extended syntax')
    expect(moderator, 'SUSPEND 2', 'SUSPENDED 2')
    expect(alice, 'PROFILE bob', 'ERR profile unavailable')
    assert all(b'bob' not in x for x in page(alice, 'PROFILES')[1])
    expect(moderator, 'RESUME 2', 'RESUMED 2')


def check_live_articles(binary, data, args):
    bbs = Server(binary, data, **args)
    alice, bob, moderator, guest = [Client(bbs.port) for _ in range(4)]
    try:
        auth(alice, 'alice')
        auth(bob, 'bob')
        auth(moderator, 'mod')
        check_withdrawal(alice, bob, moderator, guest)
        other_article = check_cross_board_search(alice, bob, moderator)
        check_scan_order_and_visibility(alice, bob, moderator, guest, other_article)
        check_profile_visibility(alice, bob, moderator, guest)
    finally:
        bbs.close(crash=True)
        alice.close()
        bob.close()
        moderator.close()
        guest.close()
    return other_article


def check_restart_and_profile_pages(binary, data, args, other_article):
    bbs = Server(binary, data, **args)
    alice = Client(bbs.port)
    try:
        auth(alice, 'alice')
        expect(alice, 'READ 1', 'WITHDRAWN 1 PARENT 0')
        assert article(alice, f'READGLOBAL {other_article}')[1] == b'TITLE other-title-final'
        switch(alice, 1)
        assert 'アリス'.encode() in block(alice, 'PROFILE', b'END PROFILE')[1]
        for i in range(8):
            account = Client(bbs.port)
            try:
                auth(account, f'user{i}', True)
            finally:
                account.close()
        h, rows, cursor = page(alice, 'PROFILES')
        assert len(rows) == 8 and cursor
        assert len(page(alice, f'PROFILESFROM {cursor} *')[1]) == 3
    finally:
        alice.close()
        bbs.close()


def check_search_menu(binary, data, args, other_article):
    bbs = Server(binary, data, **args, menu=True, language='en')
    terminal = Menu(bbs.port)
    try:
        terminal.until()
        terminal.cmd('LOGIN bob', '> ')
        terminal.cmd(PASSWORD)
        assert 'Information: 日本語の案内' in terminal.cmd('INFO')
        out = terminal.cmd('FIND ALL alice *')
        assert '[board 3' in out
        out = terminal.cmd(str(other_article))
        assert 'other-title' in out and 'needle' in out and 'Base notes' not in out
        assert 'Handle: アリス' in terminal.cmd('PROFILE alice')
        terminal.cmd('PROFILES')
        assert 'user7' in terminal.cmd('+')
        terminal.cmd('PROFILES 掲示板')
        assert 'Handle: アリス' in terminal.cmd('1')
        assert 'withdrawn at its origin' in terminal.cmd('READGLOBAL 1')
        terminal.cmd('PAGER SIZE 80 7')
        terminal.cmd('PAGER ON')
        out, n = screens(terminal, 'FIND ALL * needle')
        assert n > 1
        out, n = screens(terminal, '+')
        assert b'many-9' in out
        terminal.cmd('PAGER OFF')
        out = terminal.cmd('SCAN ALL alice *')
        assert 'Sequential reading:' in out
        assert 'End of matching articles' in terminal.cmd('')
        terminal.cmd('PAGER ON')
        out, end = command(terminal, 'SCAN ALL alice *')
        assert end == MORE
        out, end = command(terminal, 'Q')
        assert end == b'] > '
        assert 'PONG' in terminal.cmd('PING')
        terminal.cmd('PAGER OFF')
        terminal.cmd('LANG ja')
        assert '自己紹介' in terminal.cmd('PROFILE alice')
        assert '横断・投稿者検索' in terminal.cmd('FIND ALL alice *')
        assert '案内: 日本語の案内' in terminal.cmd('INFO 1')
    finally:
        terminal.close()
        bbs.close()


def check_telnet_reading(binary, data, args, other_article):
    bbs = Server(binary, data, **args, menu=True, telnet=True, language='en')
    alice = TelnetClient(bbs.port)
    try:
        alice.until()
        alice.cmd('LOGIN alice', b'> ')
        alice.cmd(PASSWORD)
        assert b'Article #' + str(other_article).encode() in alice.cmd(
            'READGLOBAL ' + str(other_article)
        )
        assert b'Public profiles' in alice.cmd('HELP PROFILE')
        assert b'Handle:' in alice.cmd('PROFILE')
        assert b'Enter for the next article' in alice.cmd('SCAN HERE alice *')
        assert b'stopped' in alice.cmd('Q')
    finally:
        alice.close()
        bbs.close()


def check_invalid_extras(binary, data, users, catalog_path, extra):
    # Corrupt and truncated journals must fail closed without repair.
    original = extra.read_bytes()
    for damaged in [original[:-1], original[:-511], original[:7], b'RTMOD001' + original[8:]]:
        extra.write_bytes(damaged)
        result = probe_startup(binary, data, users, catalog_path)
        assert result.returncode and b'extras:' in result.stderr and extra.read_bytes() == damaged
    for offset, val in [(1, 1), (4, 9999), (8, 9999), (12, 9999), (16, 321), (504, 1)]:
        bad = bytearray(original)
        row = bytearray(bad[8:520])
        struct.pack_into('<I', row, offset, val)
        h = 2166136261
        for v in row[:508]:
            h = ((h ^ v) * 16777619) & 0xFFFFFFFF
        struct.pack_into('<I', row, 508, h)
        bad[8:520] = row
        extra.write_bytes(bad)
        result = probe_startup(binary, data, users, catalog_path)
        assert result.returncode and extra.read_bytes() == bad
    extra.write_bytes(original)
    return original


def check_retitle_short_write(
    binary, data, users, catalog_path, extra, args, original, other_article
):
    import fault_io as resource

    limit = len(original) + 256

    def fail_write():
        signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
        resource.setrlimit(resource.RLIMIT_FSIZE, (limit, limit))

    bbs = Server(binary, data, **args, preexec_fn=fail_write, options=["--user-log", "-"])
    alice, guest = Client(bbs.port), Client(bbs.port)
    try:
        auth(alice, 'alice')
        switch(alice, 3)
        expect(alice, f'RETITLE {other_article} failure', 'ERR extras storage')
        expect(alice, 'PROFILE', 'ERR extras storage')
        expect(alice, 'READ 2', 'ERR extras storage')
        guest.send(b'LOGIN bob\n' + PASSWORD.encode() + b'\n')
        guest.expect(b'PASSWORD')
        guest.expect(b'ERR extras storage')
        expect(alice, 'PING', 'PONG')
    finally:
        alice.close()
        guest.close()
        bbs.close()
    assert extra.stat().st_size == limit
    result = probe_startup(binary, data, users, catalog_path)
    assert result.returncode and b'extras:' in result.stderr


def run(binary):
    binary = str(pathlib.Path(binary).resolve())
    check_anonymous_ownership(binary)
    with tempfile.TemporaryDirectory(prefix='extended-') as d:
        workdir = pathlib.Path(d)
        data = workdir / 'data'
        users = workdir / 'users'
        catalog_path = workdir / 'boards'
        admins = workdir / 'admins'
        extra = workdir / 'data.extras'
        register_participants(binary, data, users)
        catalog_path.write_text(
            '1|0|all|member|Main|日本語の案内 FreeBSD\n2|1|u1|u1|Private|secret-information\n3|1|all|member|Other|other-information\n',
            encoding='utf-8',
        )
        admins.write_text('3\n')
        args = dict(members=users, catalog=catalog_path, admins=admins)
        other_article = check_live_articles(binary, data, args)
        original = extra.read_bytes()
        assert original.startswith(b'RTEXTRA1') and (len(original) - 8) % 512 == 0
        print(
            'PASS: author withdrawal confirmation/ownership, preserved replies, no visibility/search/unread leaks, author/admin title edits and durable journal'
        )
        print(
            'PASS: cross-board and exact-author search, ACL/hidden exclusion, bounded result pages, sequential reading without marking, INFO and member profiles'
        )
        # Restart persistence, profile page continuation and real menu/Telnet navigation.
        check_restart_and_profile_pages(binary, data, args, other_article)
        snapshot = {f: f.read_bytes() for f in [data, users, extra, workdir / 'data.moderation']}
        check_search_menu(binary, data, args, other_article)
        check_telnet_reading(binary, data, args, other_article)
        assert all(f.read_bytes() == v for f, v in snapshot.items() if f != users)
        assert_preferences_only(snapshot[users], users.read_bytes())
        print(
            'PASS: restart, public profile pagination, Japanese/English menus and Telnet, global result selection, paging, scan stop and read-only store invariance'
        )
        original = check_invalid_extras(binary, data, users, catalog_path, extra)
        if os.name == 'posix':
            check_retitle_short_write(
                binary, data, users, catalog_path, extra, args, original, other_article
            )
        print(
            'PASS: malformed/rechecksummed and truncated extras rejected unchanged; POSIX partial write blocks access/authentication and restart'
        )


if __name__ == '__main__':
    run(sys.argv[1])
