import pathlib
import sys
import tempfile
from test_board import Server, post, read
from test_runtime import Client
from test_members import auth, PASSWORD
from test_moderation import expect
from test_preview import preview, screen
from test_telnet import Client as TelnetClient
from test_pager import MORE


def lines(c):
    c.send(b'/LINES\n')
    h = c.line()
    assert h.startswith(b'DRAFT LINES ')
    title = c.line()
    rows = []
    while True:
        row = c.line()
        if row == b'END DRAFT':
            break
        rows.append(row)
    assert len(rows) == int(h.split()[2])
    return title, rows


def seed_parent(binary, board, users):
    server = Server(binary, board, members=users)
    editor = Client(server.port)
    try:
        auth(editor, 'alice', True)
        post(editor, 'root', 'body')
    finally:
        editor.close()
        server.close()


def check_line_edits(editor):
    expect(editor, 'REPLY 1 original', 'EDIT end with . or /CANCEL')
    assert lines(editor) == (b'TITLE original', [])
    expect(editor, '/DELETE 1', 'ERR draft line')
    editor.send('first\n\nlast 日本語\n'.encode())
    expect(editor, '/TITLE 新しい題名', 'DRAFT TITLE CHANGED')
    expect(editor, '/REPLACE 2 middle', 'DRAFT LINE REPLACED')
    expect(editor, '/REPLACE 1 .', 'DRAFT LINE REPLACED')
    assert preview(editor)[2] == '.\r\nmiddle\r\nlast 日本語\r\n'.encode()
    expect(editor, '/DELETE 2', 'DRAFT LINE DELETED')
    assert lines(editor)[1] == [b'LINE 1 .', 'LINE 2 last 日本語'.encode()]
    expect(editor, '/REPLACE 2', 'DRAFT LINE REPLACED')
    assert preview(editor)[2] == b'.\r\n\r\n'


def check_rejected_edits(editor):
    baseline = preview(editor)
    for cmd, error in [
        ('/REPLACE 0 x', 'ERR draft line'),
        ('/DELETE -1', 'ERR draft line'),
        ('/DELETE 999999999999', 'ERR draft line'),
        ('/DELETE 1 extra', 'ERR draft line'),
        ('/REPLACE 3 x', 'ERR draft line'),
        ('/TITLE', 'ERR title 1..80 bytes, no controls'),
        ('/TITLE ' + 'x' * 81, 'ERR title 1..80 bytes, no controls'),
        ('/REPLACE 1 a\tb', 'ERR control character'),
    ]:
        expect(editor, cmd, error)
        assert preview(editor) == baseline


def check_literal_commands(editor, peer):
    expect(editor, '/DELETE 2', 'DRAFT LINE DELETED')
    expect(editor, '/DELETE 1', 'DRAFT LINE DELETED')
    expect(editor, '.', 'ERR empty body')
    editor.send(b'//TITLE literal\n//REPLACE 2 literal\n//DELETE 1\n//LINES\n//PREVIEW\n..dot\n')
    assert (
        preview(editor)[2]
        == b'/TITLE literal\r\n/REPLACE 2 literal\r\n/DELETE 1\r\n/LINES\r\n/PREVIEW\r\n.dot\r\n'
    )
    expect(peer, 'READ 2', 'ERR no article')
    expect(editor, '/CANCEL', 'CANCELLED')


def check_draft_limits(editor):
    expect(editor, 'POST bounds', 'EDIT end with . or /CANCEL')
    editor.send((('x' * 4094 + '\n') * 63 + 'x' * 4090 + '\n\n\n').encode())
    assert len(preview(editor)[2]) == 262144
    expect(editor, '/REPLACE 65 a', 'ERR body limit 262144 bytes; cancel or finish')
    assert len(preview(editor)[2]) == 262144
    expect(editor, '/DELETE 66', 'DRAFT LINE DELETED')
    expect(editor, '/REPLACE 65 yz', 'DRAFT LINE REPLACED')
    assert len(preview(editor)[2]) == 262144
    expect(editor, '/CANCEL', 'CANCELLED')
    expect(editor, 'POST empty-lines', 'EDIT end with . or /CANCEL')
    editor.send(b'\n' * 512)
    assert len(lines(editor)[1]) == 512


def check_unsaved_edits(binary, board, users):
    server = Server(binary, board, members=users)
    editor, peer = Client(server.port), Client(server.port)
    try:
        auth(editor, 'alice')
        auth(peer, 'alice')
        check_line_edits(editor)
        check_rejected_edits(editor)
        check_literal_commands(editor, peer)
        check_draft_limits(editor)
    finally:
        editor.close()
        peer.close()
        server.close()


def check_paged_reply(editor):
    editor.cmd('PAGER ON')
    editor.cmd('PAGER SIZE 80 7')
    editor.cmd('REPLY 1 draft', b'Body > ')
    for i in range(12):
        editor.cmd(f'row-{i:02d}', b'Body > ')
    out, end = screen(editor, '/LINES')
    assert end == MORE and b'Unsaved draft' in out
    while end == MORE:
        out, end = screen(editor, '')
    assert end == b'Body > '
    assert b'title changed' in editor.cmd('/TITLE final', b'Body > ')
    assert b'line replaced' in editor.cmd('/REPLACE 1 changed', b'Body > ')
    assert b'line deleted' in editor.cmd('/DELETE 12', b'Body > ')
    screen(editor, '/LINES')
    out, end = screen(editor, 'Q')
    assert end == b'Body > '
    assert b'Saved article #2' in editor.cmd('.')


def check_japanese_cancel(editor):
    editor.cmd('PAGER OFF')
    editor.cmd('LANG ja')
    editor.cmd('POST 和文', '本文 > '.encode())
    assert '題名を変更'.encode() in editor.cmd('/TITLE 修正', '本文 > '.encode())
    editor.cmd('本文', '本文 > '.encode())
    assert '行を修正'.encode() in editor.cmd('/REPLACE 1 修正文', '本文 > '.encode())
    assert '未保存の下書き'.encode() in editor.cmd('/LINES', '本文 > '.encode())
    editor.cmd('/CANCEL')


def check_telnet_edits(binary, board, users):
    server = Server(binary, board, members=users, menu=True, telnet=True, language='en')
    editor = TelnetClient(server.port)
    try:
        editor.until()
        editor.cmd('LOGIN alice', b'> ')
        editor.cmd(PASSWORD)
        check_paged_reply(editor)
        check_japanese_cancel(editor)
    finally:
        editor.close()
        server.close()


def check_saved_reply(binary, board, users):
    server = Server(binary, board, members=users)
    reader = Client(server.port)
    try:
        parent, title, body = read(reader, 2)
        assert parent == 1 and title == 'final'
        assert body == 'changed\r\n' + ''.join(f'row-{i:02d}\r\n' for i in range(1, 11))
    finally:
        reader.close()
        server.close()


def run(binary):
    binary = str(pathlib.Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix='draft-edit-') as d:
        directory = pathlib.Path(d)
        board = directory / 'board'
        users = directory / 'users'
        seed_parent(binary, board, users)
        snapshot = {f: f.read_bytes() for f in [board, users, directory / 'board.moderation']}
        check_unsaved_edits(binary, board, users)
        for f, raw in snapshot.items():
            assert f.read_bytes() == raw
        print(
            'PASS: title and line edits, renumbering, empty replacement, invalid-operation atomicity, escapes, 262144-byte boundary and 512-line display; no persistence before save'
        )
        check_telnet_edits(binary, board, users)
        check_saved_reply(binary, board, users)
        print(
            'PASS: Japanese/English Telnet, numbered-list paging/cancel, save after editing, correct reply parent and restart persistence'
        )


if __name__ == '__main__':
    run(sys.argv[1])
