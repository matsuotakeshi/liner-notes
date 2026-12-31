"""Date/search privacy and authenticated connection contact controls."""

import pathlib
import sys
import tempfile
import struct
import datetime
import os
from journal_fixture import journal_checksum
from test_board import Server, post
from test_runtime import Client
from test_members import auth, PASSWORD
from chat_fixture import command
from test_mail import send, listing
from test_notes import page
from test_telnet import Client as Telnet


def roster(c):
    c.send(b'ONLINE\n')
    rows = []
    while True:
        row = c.line()
        if row == b'CHAT END':
            return b'\n'.join(rows)
        rows.append(row)


def seed_articles_and_mail(binary, data, users):
    server = Server(binary, data, members=users)
    alice, bob, carol = [Client(server.port) for _ in range(3)]
    try:
        for client, name in [(alice, 'alice'), (bob, 'bob'), (carol, 'carol')]:
            auth(client, name, True)
        for i in range(12):
            post(alice, 'article-' + str(i), 'body')
        for i in range(12):
            send(alice, 'bob', 'subject-' + str(i), '本文 needle ' + str(i))
        send(alice, 'carol', 'private-title', 'private-body')
    finally:
        alice.close()
        bob.close()
        carol.close()
        server.close()


def set_article_dates(data):
    raw = bytearray(data.read_bytes())
    assert raw[:8] == b'RTBOARD4'
    for i in range(12):
        offset = 8 + 1168 * i
        struct.pack_into(
            '<Q',
            raw,
            offset + 1120,
            int(datetime.datetime(2020, 1, i + 1, tzinfo=datetime.timezone.utc).timestamp()),
        )
        checksum = journal_checksum(raw[offset : offset + 1164])
        struct.pack_into('<I', raw, offset + 1164, checksum)
    data.write_bytes(raw)


def restrict_articles(alice, bob):
    command(alice, 'HIDE 2', b'HIDDEN SAVED 2')
    command(alice, 'WITHDRAW 3 CONFIRM', b'WITHDRAW SAVED 3')
    command(bob, 'BOARD 2', b'BOARD 2')
    post(bob, 'secret', 'secret')


def check_date_filter(alice, guest):
    header, rows, cursor = page(alice, 'NEWS ALL 2020-01-05')
    assert header == b'NEWS ALL 2020-01-05' and [int(row.split()[0]) for row in rows] == list(
        range(5, 13)
    )
    assert not page(alice, f'NEWSFROM {cursor} ALL 2020-01-05')[1] if cursor else True
    assert not page(alice, 'NEWS 9999-12-31')[1]
    assert [int(row.split()[0]) for row in page(guest, 'NEWS 2020-01-01')[1]] == [
        1,
        4,
        5,
        6,
        7,
        8,
        9,
        10,
    ]


def check_scope_and_continuation(alice, bob, guest):
    # Scope, parent metadata and continuation retain the legacy wire format.
    header, rows, cursor = page(bob, 'NEWS HERE 2020-01-01')
    assert (
        header == b'NEWS HERE 2020-01-01'
        and len(rows) == 1
        and rows[0].split()[:3] == [b'13', b'2', b'0']
        and not cursor
    )
    header, rows, cursor = page(guest, 'NEWS ALL 2020-01-01')
    assert (
        header == b'NEWS ALL 2020-01-01'
        and [int(row.split()[0]) for row in rows] == [1, 4, 5, 6, 7, 8, 9, 10]
        and cursor == 11
    )
    header, rows, cursor = page(guest, f'NEWSFROM {cursor} ALL 2020-01-01')
    assert [int(row.split()[0]) for row in rows] == [11, 12] and not cursor
    for query in ['2020-02-30', '1900-01-01', '2023-02-29', '2020-1-01', '2020-01-01 x']:
        command(alice, 'NEWS ' + query, b'ERR extended syntax')


def check_mail_search(alice, bob, carol):
    assert (
        len([row for row in listing(bob, 'MAIL SEARCH needle') if row.startswith(b'MAIL ROW')]) == 8
    )
    assert len([row for row in listing(bob, '+') if row.startswith(b'MAIL ROW')]) == 4
    assert (
        len([row for row in listing(bob, 'MAIL SEARCH 本文') if row.startswith(b'MAIL ROW')]) == 8
    )
    assert not any(row.startswith(b'MAIL ROW') for row in listing(carol, 'MAIL SEARCH needle'))
    assert not any(row.startswith(b'MAIL ROW') for row in listing(bob, 'MAIL SEARCH private-body'))
    assert (
        len(
            [row for row in listing(alice, 'MAIL SEARCH subject-11') if row.startswith(b'MAIL ROW')]
        )
        == 1
    )


def check_memos_and_calls(alice, bob, carol, guest):
    command(guest, 'MEMO no', b'ERR login required')
    command(guest, 'CALL no', b'ERR login required')
    command(bob, 'MEMO 昼休み', b'MEMO SAVED')
    assert '昼休み'.encode() in roster(alice)
    command(bob, 'MEMO ' + ('x' * 81), b'ERR command')
    command(bob, 'MEMO', b'MEMO SAVED')
    assert '昼休み'.encode() not in roster(alice)
    command(bob, 'CALL hello', b'CALL DELIVERED 1')
    assert alice.line().startswith(b'CHAT SYSOP CALL')
    command(bob, 'CALL again', b'CALL ERROR rate')
    command(alice, 'POST busy', b'EDIT')
    command(carol, 'CALL busy', b'CALL DELIVERED 0')
    command(alice, '/CANCEL', b'CANCELLED')
    command(bob, 'MEMO temporary', b'MEMO SAVED')
    command(bob, 'LOGOUT', b'LOGGED OUT')
    assert b'temporary' not in roster(alice)


def check_raw_search_and_contact(binary, data, users, config, admins, directory):
    server = Server(binary, data, members=users, catalog=config, admins=admins)
    alice, bob, carol, guest = [Client(server.port) for _ in range(4)]
    try:
        for client, name in [(alice, 'alice'), (bob, 'bob'), (carol, 'carol')]:
            auth(client, name)
        restrict_articles(alice, bob)
        before = data.read_bytes() if os.name != 'nt' else None
        mail_before = (directory / 'members.mail').read_bytes() if os.name != 'nt' else None
        check_date_filter(alice, guest)
        check_scope_and_continuation(alice, bob, guest)
        check_mail_search(alice, bob, carol)
        if os.name != 'nt':
            assert (
                data.read_bytes() == before
                and (directory / 'members.mail').read_bytes() == mail_before
            )
        for client in (alice, bob, carol):
            command(client, 'MAIL 0', b'MAIL CLOSED')
        check_memos_and_calls(alice, bob, carol, guest)
    finally:
        alice.close()
        bob.close()
        carol.close()
        guest.close()
        server.close()


def login_telnet_pair(alice, bob):
    for client, name in [(alice, 'alice'), (bob, 'bob')]:
        client.until()
        client.cmd('LOGIN ' + name, b'> ')
        client.cmd(PASSWORD)
        client.cmd('LANG en')
        client.cmd('PAGER OFF')


def check_telnet_pages(alice, bob):
    assert b'local midnight' in alice.cmd('NEWS ALL 2020-01-01')
    assert b'article-10' in alice.cmd('+')
    assert b'article-10' in alice.cmd('11')
    assert b'subject/body search' in bob.cmd('MAIL SEARCH needle', b'0 exit)> ')
    assert b'subject-11' in bob.cmd('+', b'0 exit)> ')
    bob.cmd('0')


def check_localized_contact(alice, bob):
    assert b'Connection memo' in bob.cmd('MEMO lunch')
    assert b'lunch' in alice.cmd('ONLINE')
    bob.cmd('LANG ja')
    assert '接続者メモ'.encode() in bob.cmd('MEMO 休憩')
    assert '通知しました'.encode() in bob.cmd('CALL test')
    assert b'SYSOP call from' in alice.until()


def check_telnet_search_and_contact(binary, data, users, config, admins):
    server = Server(
        binary,
        data,
        members=users,
        catalog=config,
        admins=admins,
        menu=True,
        telnet=True,
        language='en',
    )
    alice, bob = Telnet(server.port), Telnet(server.port)
    try:
        login_telnet_pair(alice, bob)
        check_telnet_pages(alice, bob)
        check_localized_contact(alice, bob)
    finally:
        alice.close()
        bob.close()
        server.close()


def run(binary):
    binary = str(pathlib.Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix='news-contact-') as d:
        directory = pathlib.Path(d)
        data = directory / 'bbs'
        users = directory / 'members'
        config = directory / 'boards'
        admins = directory / 'admins'
        seed_articles_and_mail(binary, data, users)
        set_article_dates(data)
        admins.write_text('1\n')
        config.write_text('1|0|all|member|Public\n2|1|u2|u2|Secret\n')
        check_raw_search_and_contact(binary, data, users, config, admins, directory)
        check_telnet_search_and_contact(binary, data, users, config, admins)
    print(
        'PASS: UTC article dates, invalid dates, hidden/withdrawn/ACL exclusion, search pagination and non-mutating mail/body privacy; connection memos, guest denial, SYSOP-only calls, cooldown, busy rejection, JP/EN Telnet'
    )


if __name__ == '__main__':
    run(sys.argv[1])
