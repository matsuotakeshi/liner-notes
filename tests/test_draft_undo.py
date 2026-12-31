import pathlib
import sys
import tempfile
from test_board import Server, read
from test_runtime import Client
from test_moderation import expect
from test_preview import preview
from test_telnet import Client as TelnetClient
from test_draft_edit import lines


def check_insert_and_undo(author):
    expect(author, 'POST original', 'EDIT end with . or /CANCEL')
    expect(author, '/UNDO', 'ERR no undo')
    expect(author, '/INSERT 1 middle', 'DRAFT LINE INSERTED')
    expect(author, '/INSERT 1 first', 'DRAFT LINE INSERTED')
    expect(author, '/INSERT 3 last', 'DRAFT LINE INSERTED')
    assert preview(author)[2] == b'first\r\nmiddle\r\nlast\r\n'
    expect(author, '/UNDO', 'DRAFT UNDONE')
    assert preview(author)[2] == b'first\r\nmiddle\r\n'
    expect(author, '/UNDO', 'ERR no undo')


def check_each_edit(author):
    for cmd in [
        '/TITLE modified',
        '/REPLACE 1 日本語',
        '/DELETE 1',
        '/INSERT 2',
        '/INSERT 3 tail',
    ]:
        before = preview(author)
        response = (
            'DRAFT TITLE CHANGED'
            if cmd.startswith('/TITLE')
            else 'DRAFT LINE REPLACED'
            if cmd.startswith('/REPLACE')
            else 'DRAFT LINE DELETED'
            if cmd.startswith('/DELETE')
            else 'DRAFT LINE INSERTED'
        )
        expect(author, cmd, response)
        expect(author, '/UNDO', 'DRAFT UNDONE')
        assert preview(author) == before


def check_failed_and_unchanged_edits(author):
    before = preview(author)
    author.send(b'appended\n')
    lines(author)
    expect(author, '/INSERT 0 bad', 'ERR draft line')
    expect(author, '/INSERT 99 bad', 'ERR draft line')
    expect(author, '/INSERT 2 a\tb', 'ERR control character')
    expect(author, '/TITLE original', 'DRAFT TITLE CHANGED')
    expect(author, '/REPLACE 1 first', 'DRAFT LINE REPLACED')
    expect(author, '/UNDO', 'DRAFT UNDONE')
    assert preview(author) == before


def check_escaped_commands(author):
    # Successful append is one undo step, even for escaped command text.
    author.send(b'//INSERT 1 text\n')
    assert preview(author)[2].endswith(b'/INSERT 1 text\r\n')
    expect(author, '/UNDO', 'DRAFT UNDONE')
    author.send(b'//UNDO\n')
    assert preview(author)[2].endswith(b'/UNDO\r\n')
    expect(author, '/UNDO', 'DRAFT UNDONE')


def check_independent_history(author, other):
    expect(other, 'POST other', 'EDIT end with . or /CANCEL')
    expect(other, '/UNDO', 'ERR no undo')
    expect(author, '/CANCEL', 'CANCELLED')
    expect(author, 'POST boundary', 'EDIT end with . or /CANCEL')
    expect(author, '/UNDO', 'ERR no undo')


def check_body_limit(author):
    author.send((('x' * 4094 + '\n') * 63 + 'x' * 4092 + '\n').encode())
    lines(author)
    expect(author, '/INSERT 2', 'DRAFT LINE INSERTED')
    assert len(preview(author)[2]) == 262144
    expect(author, '/INSERT 3', 'ERR body limit 262144 bytes; cancel or finish')
    expect(author, '/UNDO', 'DRAFT UNDONE')
    assert len(preview(author)[2]) == 262142
    expect(author, '/CANCEL', 'CANCELLED')


def check_reset_after_save(author):
    expect(author, 'POST final', 'EDIT end with . or /CANCEL')
    expect(author, '/INSERT 1 saved', 'DRAFT LINE INSERTED')
    expect(author, '.', 'SAVED 1')
    expect(author, 'POST fresh', 'EDIT end with . or /CANCEL')
    expect(author, '/UNDO', 'ERR no undo')


def check_undo_history(binary, board):
    server = Server(binary, board)
    author, other = Client(server.port), Client(server.port)
    try:
        check_insert_and_undo(author)
        check_each_edit(author)
        check_failed_and_unchanged_edits(author)
        check_escaped_commands(author)
        check_independent_history(author, other)
        check_body_limit(author)
        check_reset_after_save(author)
    finally:
        author.close()
        other.close()
        server.close()


def check_telnet_undo(binary, board):
    server = Server(binary, board, menu=True, telnet=True, language='en')
    author = TelnetClient(server.port)
    try:
        author.until()
        author.cmd('POST draft', b'Body > ')
        assert b'line inserted' in author.cmd('/INSERT 1 text', b'Body > ')
        assert b'edit undone' in author.cmd('/UNDO', b'Body > ')
        assert b'No edit' in author.cmd('/UNDO', b'Body > ')
        author.cmd('/CANCEL')
        author.cmd('LANG ja')
        author.cmd('REPLY 1 和文', '本文 > '.encode())
        assert '挿入しました'.encode() in author.cmd('/INSERT 1 本文', '本文 > '.encode())
        assert '戻しました'.encode() in author.cmd('/UNDO', '本文 > '.encode())
        author.cmd('/CANCEL')
    finally:
        author.close()
        server.close()


def check_restart(binary, board):
    server = Server(binary, board)
    author = Client(server.port)
    try:
        assert read(author, 1)[1:] == ('final', 'saved\r\n')
        expect(author, 'READ 2', 'ERR no article')
        expect(author, 'POST reconnect', 'EDIT end with . or /CANCEL')
        expect(author, '/UNDO', 'ERR no undo')
    finally:
        author.close()
        server.close()


def run(binary):
    binary = str(pathlib.Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix='undo-') as d:
        board = pathlib.Path(d) / 'board'
        check_undo_history(binary, board)
        check_telnet_undo(binary, board)
        check_restart(binary, board)
        print(
            'PASS: first/middle/end/empty insert, one-step undo of every edit type, failures/no-ops preserve history, byte limit, escaped commands, per-session/reset isolation'
        )
        print(
            'PASS: Japanese/English Telnet, final save and restart preserve only committed content'
        )


if __name__ == '__main__':
    run(sys.argv[1])
