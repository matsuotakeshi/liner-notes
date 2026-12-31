"""Real socket checks of Japanese menus, with unchanged raw protocol clients."""

import pathlib
import sys
import tempfile
import time
import os
import signal
from test_runtime import Client
from test_board import Server, post
from test_members import auth, PASSWORD


class Menu(Client):
    def until(self, ending='] > '):
        marker = ending.encode()
        self.sock.settimeout(10)
        while marker not in self.buf:
            data = self.sock.recv(8192)
            assert data, self.buf
            self.buf += data
        end = self.buf.index(marker) + len(marker)
        result, self.buf = self.buf[:end], self.buf[end:]
        return result.decode('utf-8')

    def cmd(self, text, ending='] > '):
        self.send((text + '\n').encode())
        return self.until(ending)


def prepare_catalog(config):
    config.write_text(
        '1|0|all|member|談話室\n2|1|all|none|お知らせ\n3|1|member|member|会員室\n',
        encoding='utf-8',
    )


def check_registration(member, guest):
    assert 'Liner notes' in member.until()
    guest.until()
    assert 'ログイン' in guest.cmd('SEEN NEXT')
    member.cmd('REGISTER', '> ')
    member.cmd('alice', '> ')
    response = member.cmd(PASSWORD)
    assert 'ログインしました' in response and PASSWORD not in response
    boards = member.cmd('B')
    assert all(title in boards for title in ('談話室', 'お知らせ', '会員室')), boards
    assert '表示する項目はありません' in member.cmd('1')


def check_multiline_post(member):
    member.cmd('POST', '> ')
    assert '取り消しました' in member.cmd('/CANCEL')
    member.cmd('POST', '> ')
    assert '本文を入力' in member.cmd('最初のノート', '本文 > ')
    for body in ['こんにちは', 'END', 'MENU']:
        member.cmd(body, '本文 > ')
    assert '記事 #1 を保存' in member.cmd('.')
    response = member.cmd('1')
    assert 'こんにちは\r\nEND\r\nMENU\r\n' in response


def check_reply_navigation(member):
    member.cmd('REPLY', '> ')
    member.cmd('返信です', '本文 > ')
    member.cmd('返信の本文', '本文 > ')
    assert '記事 #2 を保存' in member.cmd('.')
    assert '記事 #1 ' in member.cmd('PARENT')
    assert '記事 #2 ' in member.cmd('CHILD')
    assert '返信ツリー' in member.cmd('TREE')
    assert '返信です' in member.cmd('2')
    assert 'その方向' in member.cmd('NEXT')
    assert '記事 2]' in member.cmd('ACCOUNT')
    member.cmd('1')
    response = member.cmd('SEEN NEXT')
    assert '既読にしました' in response and '記事 #2 ' in response
    assert '未読記事はありません' in member.cmd('SEEN NEXT')
    assert '表示する項目はありません' in member.cmd('UNREAD')


def check_board_access(member, guest):
    member.cmd('B')
    member.cmd('2')
    member.cmd('POST', '> ')
    assert '投稿できません' in member.cmd('拒否される題名')
    boards = guest.cmd('B')
    assert 'お知らせ' in boards and '会員室' not in boards, boards
    assert '選べません' in guest.cmd('3')
    assert 'ボード 1' in guest.cmd('?')


def check_independent_pages(member, guest):
    member.cmd('B')
    member.cmd('1')
    member.cmd('RAW', 'RAW\r\n')
    member.send(b'PING\n')
    member.expect(b'PONG')
    for i in range(30):
        post(member, f'note-{i}', 'body')
    assert 'Liner notes' in member.cmd('MENU')
    first = member.cmd('NOTES')
    assert '+: 次ページ' in first
    second = member.cmd('+')
    assert second != first and 'ベースノート一覧' in second
    assert '次のページはありません' in guest.cmd('+')


def begin_login(member):
    member.cmd('LOGIN', '> ')
    member.cmd('alice', '> ')


def check_login_and_quit(member):
    member.cmd('POST', '> ')
    member.cmd('取消', '本文 > ')
    assert '取り消しました' in member.cmd('/CANCEL')
    assert 'ログアウトしました' in member.cmd('LOGOUT')
    time.sleep(1.1)
    begin_login(member)
    assert '取り消しました' in member.cmd('/CANCEL')
    begin_login(member)
    assert 'ログインしました' in member.cmd(PASSWORD)
    member.cmd('Q', '> ')
    member.send(b'Y\n')
    assert 'ありがとうございました' in member.until('\r\nご利用ありがとうございました。\r\n')
    assert not member.sock.recv(1)


def check_menu_session(binary, board, members, config):
    server = Server(binary, board, members=members, catalog=config, menu=True)
    member = Menu(server.port)
    guest = Menu(server.port)
    try:
        check_registration(member, guest)
        check_multiline_post(member)
        check_reply_navigation(member)
        check_board_access(member, guest)
        check_independent_pages(member, guest)
        check_login_and_quit(member)
        print(
            'PASS: guided registration/login, UTF-8 post/reply, cancel, navigation and saved-then-next unread'
        )
        print(
            'PASS: board selection, denied access/post, independent pagination, raw/menu switching and quit'
        )
    finally:
        member.close()
        guest.close()
        server.close()


def check_raw_restart(binary, board, members, config):
    server = Server(binary, board, members=members, catalog=config)
    member = Menu(server.port)
    try:
        member.send(b'PING\n')
        member.expect(b'PONG')
        assert 'Liner notes' in member.cmd('MENU')
    finally:
        member.close()
        server.close()
    print('PASS: opt-in MENU works on default raw server after restart')


def prepare_seen_journal(binary, board, members, config, directory):
    # This fault targets the member read-state journal. Stage60 access
    # logging has its own short-write tests and must not fail first.
    fault_admins = directory / 'fault-admins'
    fault_admins.write_text('1\n')
    server = Server(binary, board, members=members, catalog=config, admins=fault_admins)
    member = Client(server.port)
    try:
        auth(member, 'alice')
        member.send(b'BOARDOPTIONS 1 BOARD 1 0 0 0\n')
        member.expect(b'BOARD OPTIONS SAVED')
    finally:
        member.close()
        server.close()


def check_seen_failure(binary, board, members, config, directory):
    import fault_io as resource

    prepare_seen_journal(binary, board, members, config, directory)
    limit = members.stat().st_size + 64

    def size_limit():
        signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
        resource.setrlimit(resource.RLIMIT_FSIZE, (limit, limit))

    server = Server(
        binary,
        board,
        members=members,
        catalog=config,
        menu=True,
        preexec_fn=size_limit,
        options=["--user-log", "-"],
    )
    member = Menu(server.port)
    try:
        member.until()
        member.cmd('LOGIN alice', '> ')
        member.cmd(PASSWORD)
        member.cmd('3')
        reply = member.cmd('SEEN NEXT')
        assert '未読巡回は進めていません' in reply and '記事 3]' in reply
        assert '記事 #3 ' not in reply
        assert '会員記録を利用できません' in member.cmd('NEW')
    finally:
        member.close()
        server.close()
    assert members.stat().st_size == limit
    print(
        'PASS: real short-write on seen journal stops menu traversal and preserves unread article'
    )


def run(binary):
    binary = str(pathlib.Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix='menu-') as d:
        directory = pathlib.Path(d)
        board = directory / 'board'
        members = directory / 'members'
        config = directory / 'boards'
        prepare_catalog(config)
        check_menu_session(binary, board, members, config)
        check_raw_restart(binary, board, members, config)
        if os.name == 'posix':
            check_seen_failure(binary, board, members, config, directory)


if __name__ == '__main__':
    run(sys.argv[1])
