"""Read shipped bilingual HELP through real sessions, including LOGOUT behavior."""

from pathlib import Path
import json
import sys
import tempfile
import os
import itertools
from test_board import Server
from test_runtime import Client
from test_members import auth
from test_ui import Menu


def check_topics(client, lang):
    for topic, required in {
        'CONTENT': ['SIGOP', 'SUBTREE', '物理回収' if lang == 'ja' else 'reclamation'],
        'SETTINGS': [
            'LOGOUT',
            'ゲストへ戻' if lang == 'ja' else 'returns to guest',
            'QUIT',
        ],
        'UNREAD': [
            'CHECKMODE',
            'AUTO',
            'MANUAL',
            '完了前' if lang == 'ja' else 'before completion',
        ],
    }.items():
        client.send(('HELP ' + topic + '\n').encode())
        lines = []
        while True:
            line = client.line()
            if line == b'END HELP':
                break
            lines.append(line)
        text = b'\n'.join(lines).decode('utf8')
        assert all(s in text for s in required), (lang, topic, text)
        assert 'stage67' not in text


def check_logout(client):
    client.send(b'LOGOUT\n')
    client.expect(b'LOGGED OUT')
    client.send(b'PING\n')
    client.expect(b'PONG')


def check_help_session(binary, data, helpdir, lang, external):
    # With no help/ directory, runtime must use the same corrected built-in text.
    oldcwd = Path.cwd()
    os.chdir(data)
    try:
        suffix = lang + str(external)
        server = Server(
            binary,
            data / ('notes-' + suffix),
            members=data / ('members-' + suffix),
            language=lang,
            options=['--help-dir', str(helpdir)] if external else [],
        )
    finally:
        os.chdir(oldcwd)
    client = Client(server.port)
    try:
        auth(client, 'reader', True)
        check_topics(client, lang)
        check_logout(client)
    finally:
        client.close()
        server.close()


def check_release_version(binary, data, root):
    server = Server(binary, data / 'version', menu=True, language='en')
    client = Menu(server.port)
    try:
        client.until()
        text = client.cmd('V')
        version = json.loads((root / 'docs/manual/manifest.json').read_text(encoding='utf8'))[
            'version'
        ]
        assert 'Liner notes ' + version in text and '(stage' not in text, text
    finally:
        client.close()
        server.close()


root = Path(__file__).resolve().parents[1]
binary = str(Path(sys.argv[1]).resolve())
helpdir = Path(sys.argv[2]).resolve() if len(sys.argv) > 2 else root / 'help'
with tempfile.TemporaryDirectory(prefix='help-release-') as temp:
    data = Path(temp)
    for lang, external in itertools.product(('ja', 'en'), (True, False)):
        check_help_session(binary, data, helpdir, lang, external)
    check_release_version(binary, data, root)
print(
    'PASS external and built-in ja/en HELP, SIGOP/subtree descriptions, logout keeps connection, release version'
)
