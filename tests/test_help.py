from preference_assertions import assert_preferences_only
import pathlib
import sys
import tempfile
from test_board import Server, post
from test_runtime import Client
from test_members import auth, PASSWORD
from test_ui import Menu
from test_telnet import Client as TelnetClient
from test_list_pager import command, screens, MORE
from test_preview import preview
from test_moderation import expect

TOPICS = ['READ', 'UNREAD', 'POST', 'DRAFT', 'SETTINGS', 'ACCOUNT', 'ADMIN']


def seed_topics(binary, data, users):
    server = Server(binary, data, members=users)
    reader = Client(server.port)
    try:
        auth(reader, 'alice', True)
        for i in range(7):
            post(reader, f'topic-{i}', 'body')
    finally:
        reader.close()
        server.close()


def check_guest_topics(guest):
    assert 'Topic help' in guest.cmd('H')
    for topic in TOPICS:
        assert 'Unknown help topic' not in guest.cmd('HELP ' + topic)
    assert 'Unknown help topic' in guest.cmd('HELP wrong')


def check_reading_position(reader):
    reader.cmd('LOGIN alice', '> ')
    reader.cmd(PASSWORD)
    reader.cmd('NOTES')
    assert 'RTBBS-style boards and reading' in reader.cmd('HELP read')
    assert 'topic-6' in reader.cmd('+')
    reader.cmd('READ 1')
    reader.cmd('HELP UNREAD')
    assert 'topic-0' in reader.cmd('TREE')


def check_pager_controls(reader, guest):
    reader.cmd('PAGER SIZE 80 7')
    reader.cmd('PAGER ON')
    out, n = screens(reader, 'HELP POST')
    assert n > 1 and b'/UNDO' in out
    out, end = command(reader, 'HELP')
    assert end == MORE
    out, end = command(reader, 'Q')
    assert b'Help closed' in out and end == b'] > '
    assert 'PONG' in guest.cmd('PING')
    command(reader, 'HELP POST')
    out, end = command(reader, 'OFF')
    assert b'/UNDO' in out and end == b'] > '


def check_japanese_topics(reader):
    reader.cmd('LANG ja')
    assert '操作別ヘルプ' in reader.cmd('HELP')
    for topic in TOPICS:
        assert '見つかりません' not in reader.cmd('HELP ' + topic)
    assert 'Liner notes' in reader.cmd('MENU')


def check_menu_help(binary, data, users):
    server = Server(binary, data, members=users, menu=True, language='en')
    reader = Menu(server.port)
    guest = Menu(server.port)
    try:
        reader.until()
        guest.until()
        check_guest_topics(guest)
        check_reading_position(reader)
        check_pager_controls(reader, guest)
        check_japanese_topics(reader)
    finally:
        reader.close()
        guest.close()
        server.close()


def check_editor_help(binary, data, users):
    # Editor help must preserve body/undo and return to the editor after paging/cancel.
    server = Server(binary, data, members=users, menu=True, telnet=True, language='en')
    reader = TelnetClient(server.port)
    try:
        reader.until()
        reader.cmd('LOGIN alice', b'> ')
        reader.cmd(PASSWORD)
        reader.cmd('LANG en')
        reader.cmd('PAGER OFF')
        assert b'Saving and resuming' in reader.cmd('HELP DRAFT')
        reader.cmd('PAGER SIZE 80 7')
        reader.cmd('PAGER ON')
        reader.cmd('POST help', b'Body > ')
        reader.cmd('keep', b'Body > ')
        out, end = command(reader, '/HELP')
        assert end == MORE
        out = reader.cmd('Q', b'Body > ')
        assert b'Help closed' in out
        reader.cmd('/UNDO', b'Body > ')
        reader.cmd('//HELP', b'Body > ')
        reader.cmd('/CANCEL')
        reader.cmd('PAGER OFF')
    finally:
        reader.close()
        server.close()


def consume_help(reader):
    while reader.line() != b'END HELP':
        pass


def check_topic_framing(reader):
    for topic in [''] + TOPICS + ['unknown', 'x' * 40]:
        reader.send(('HELP' + (' ' + topic if topic else '') + '\n').encode())
        consume_help(reader)


def check_raw_draft(reader):
    auth(reader, 'alice')
    expect(reader, 'POST draft', 'EDIT end with . or /CANCEL')
    reader.send(b'keep\n')
    reader.send(b'/HELP\n')
    consume_help(reader)
    assert preview(reader)[2] == b'keep\r\n'
    expect(reader, '/UNDO', 'DRAFT UNDONE')
    reader.send(b'//HELP\n')
    assert preview(reader)[2] == b'/HELP\r\n'
    expect(reader, '/CANCEL', 'CANCELLED')
    expect(reader, 'PING', 'PONG')


def check_raw_help(binary, data, users):
    server = Server(binary, data, members=users)
    reader = Client(server.port)
    try:
        check_topic_framing(reader)
        check_raw_draft(reader)
    finally:
        reader.close()
        server.close()


def run(binary):
    binary = str(pathlib.Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix='help-') as d:
        directory = pathlib.Path(d)
        data = directory / 'data'
        users = directory / 'users'
        seed_topics(binary, data, users)
        snapshot = (data.read_bytes(), users.read_bytes())
        check_menu_help(binary, data, users)
        check_editor_help(binary, data, users)
        check_raw_help(binary, data, users)
        assert snapshot[0] == data.read_bytes()
        assert_preferences_only(snapshot[1], users.read_bytes())
        print(
            'PASS: all help topics in Japanese/English, guest access, unknown topics, unchanged list cursor, screen paging/cancel/OFF and session isolation'
        )
        print(
            'PASS: Telnet editor help, preserved body/Undo, literal /HELP, raw END HELP framing and unchanged stores'
        )


if __name__ == '__main__':
    run(sys.argv[1])
