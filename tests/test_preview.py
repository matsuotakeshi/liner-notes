import pathlib
import sys
import tempfile
from test_board import Server, post, read
from test_runtime import Client
from test_members import auth, PASSWORD, unread
from test_moderation import expect
from test_telnet import Client as TelnetClient
from test_pager import MORE, JA


def preview(c):
    c.send(b'/PREVIEW\n')
    header = c.line()
    assert header.startswith(b'PREVIEW PARENT ')
    title = c.line()
    assert title.startswith(b'TITLE ')
    length = int(c.line().split()[1])
    while len(c.buf) < length:
        c.buf += c.sock.recv(8192)
    body, c.buf = c.buf[:length], c.buf[length:]
    c.expect(b'END')
    return header, title, body


def screen(c, text):
    c.send(text.encode() + b'\r\n')
    while True:
        for marker in [MORE, JA, b'Body > ', '本文 > '.encode(), b'] > ']:
            if marker in c.buf:
                n = c.buf.index(marker) + len(marker)
                out, c.buf = c.buf[:n], c.buf[n:]
                return out, marker
        if isinstance(c, TelnetClient):
            c.receive()
        else:
            data = c.sock.recv(8192)
            assert data
            c.buf += data


def seed_parent(binary, board, users, admins):
    server = Server(binary, board, members=users)
    author = Client(server.port)
    try:
        auth(author, 'alice', True)
        assert post(author, 'parent', 'body') == 1
    finally:
        author.close()
        server.close()
    admins.write_text('1\n')


def check_cancel_and_disconnect(author, observer):
    before = unread(observer)
    expect(author, 'REPLY 1 題名', 'EDIT end with . or /CANCEL')
    reply_header, title, body = preview(author)
    assert b'PARENT 1' in reply_header and title == 'TITLE 題名'.encode() and body == b''
    author.send('first 日本語\n//PREVIEW\n..dot\n'.encode())
    reply_header, title, body = preview(author)
    assert body == 'first 日本語\r\n/PREVIEW\r\n.dot\r\n'.encode()
    assert preview(author)[2] == body and unread(observer) == before
    observer.send(b'READ 2\n')
    observer.expect(b'ERR no article')
    expect(author, '/CANCEL', 'CANCELLED')
    expect(author, 'POST discarded', 'EDIT end with . or /CANCEL')
    author.send(b'not saved\n')
    preview(author)


def check_unchanged_files(binary, directory, board, users, admins):
    snapshot = {f: f.read_bytes() for f in [board, users, directory / 'board.moderation']}
    server = Server(binary, board, members=users, admins=admins)
    author, observer = Client(server.port), Client(server.port)
    try:
        auth(author, 'alice')
        auth(observer, 'alice')
        check_cancel_and_disconnect(author, observer)
    finally:
        author.close()
        observer.close()
        server.close()
    for f, raw in snapshot.items():
        assert f.read_bytes() == raw


def check_append_after_preview(author, observer):
    expect(author, 'REPLY 1 appended', 'EDIT end with . or /CANCEL')
    author.send(b'before\n')
    preview(author)
    author.send(b'after\n')
    assert preview(author)[2] == b'before\r\nafter\r\n'
    expect(author, '.', 'SAVED 2')
    assert read(observer, 2)[2] == 'before\r\nafter\r\n'


def check_hidden_parent(author, observer):
    expect(author, 'REPLY 1 blocked', 'EDIT end with . or /CANCEL')
    author.send(b'draft\n')
    preview(author)
    expect(observer, 'HIDE 1', 'HIDDEN SAVED 1')
    expect(author, '.', 'ERR article hidden')
    expect(observer, 'RESTORE 1', 'RESTORED 1')
    expect(observer, 'READ 3', 'ERR no article')


def check_reply_commit(binary, board, users, admins):
    server = Server(binary, board, members=users, admins=admins)
    author, observer = Client(server.port), Client(server.port)
    try:
        auth(author, 'alice')
        auth(observer, 'alice')
        check_append_after_preview(author, observer)
        check_hidden_parent(author, observer)
    finally:
        author.close()
        observer.close()
        server.close()


def check_paged_preview(author):
    author.cmd('PAGER ON')
    author.cmd('PAGER SIZE 80 7')
    author.cmd('POST visible', b'Body > ')
    for i in range(20):
        author.cmd(f'line-{i:02d} 本文', b'Body > ')
    out, end = screen(author, '/PREVIEW')
    assert b'Unsaved preview' in out and end == MORE
    combined = out.replace(MORE, b'')
    while end == MORE:
        out, end = screen(author, '')
        combined += out.replace(MORE, b'')
    assert end == b'Body > '
    for i in range(20):
        assert combined.count(f'line-{i:02d}'.encode()) == 1


def check_pager_controls(author):
    screen(author, '/PREVIEW')
    out, end = screen(author, 'Q')
    assert end == b'Body > '
    # Q cancels only display; subsequent preview still contains the draft.
    screen(author, '/PREVIEW')
    out, end = screen(author, 'OFF')
    assert b'line-19' in out and end == b'Body > '
    assert b'line-19' in author.cmd('/PREVIEW', b'Body > ')
    author.cmd('/CANCEL')


def check_japanese_preview(author):
    author.cmd('LANG ja')
    author.cmd('POST 日本語', '本文 > '.encode())
    out = author.cmd('/PREVIEW', '本文 > '.encode())
    assert '未保存プレビュー'.encode() in out
    author.cmd('追記', '本文 > '.encode())
    assert '保存しました'.encode() in author.cmd('.')


def check_telnet_preview(binary, board, users, admins):
    server = Server(
        binary, board, members=users, admins=admins, menu=True, telnet=True, language='en'
    )
    author = TelnetClient(server.port)
    try:
        author.until()
        author.cmd('LOGIN alice', b'> ')
        author.cmd(PASSWORD)
        check_paged_preview(author)
        check_pager_controls(author)
        check_japanese_preview(author)
    finally:
        author.close()
        server.close()


def run(binary):
    binary = str(pathlib.Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix='preview-') as d:
        directory = pathlib.Path(d)
        board = directory / 'board'
        users = directory / 'users'
        admins = directory / 'admins'
        seed_parent(binary, board, users, admins)
        check_unchanged_files(binary, directory, board, users, admins)
        print(
            'PASS: empty/reply previews, exact UTF-8 body and slash/dot escaping, repeated preview/cancel/disconnect without any store changes'
        )
        check_reply_commit(binary, board, users, admins)
        print(
            'PASS: append after preview saves once; final commit still rechecks hidden reply parent'
        )
        check_telnet_preview(binary, board, users, admins)
        print(
            'PASS: Japanese/English Telnet, pager Enter/Q/OFF, return to editor and preview cancellation preserves draft'
        )


if __name__ == '__main__':
    run(sys.argv[1])
