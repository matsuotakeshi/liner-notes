"""File board hierarchy, live ACL enforcement and private upload publication."""

import hashlib
import pathlib
import subprocess
import sys
import tempfile
from test_board import Server
from test_runtime import Client
from test_members import auth, PASSWORD
from test_moderation import expect
from test_notes import page
from test_ui import Menu

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1] / 'scripts'))
from transfer_connectors import LineConnector, BinaryConnector, RemoteError


def check_board_policies(cli, vault_dir, src):
    cli('board-set', vault_dir, 'missing/child', 'all', 'all', ok=False)
    cli('board-set', vault_dir, '-', 'member', 'member')
    cli('board-set', vault_dir, 'private', 'l3+g2', 'none')
    cli('board-set', vault_dir, 'private/docs', 'member', 'l4+g2')
    cli('board-set', vault_dir, 'private2', 'member', 'member')
    cli('import-in', vault_dir, 'private/docs', src, 'secret', 'confidential')
    for path, read, write in [
        ('bad//path', 'all', 'all'),
        ('../x', 'all', 'all'),
        ('x/', 'all', 'all'),
        ('x', 'l6', 'all'),
        ('x', 'g101', 'all'),
        ('x', 'g2+g2', 'all'),
        ('x', 'all', 'l3+'),
        ('x|y', 'all', 'all'),
    ]:
        cli('board-set', vault_dir, path, read, write, ok=False)
    before = (vault_dir / 'index.dat').read_bytes()
    cli('board-set', vault_dir, 'private', 'l3+g2', 'none')
    assert (vault_dir / 'index.dat').read_bytes() == before


def check_denied_transfers(bbs, reader, connector, digest, denied):
    assert not page(reader, 'FILES')[1]
    assert page(reader, 'FILEBOARDS')[1] == [b'VBOARD 1 -', b'VBOARD 1 private2']
    assert not page(reader, 'FILECATEGORIES')[1]
    for cmd in ['FILE 2', 'FILEMETA 2', 'FILEGET 2 0']:
        expect(reader, cmd, 'ERR no file')
    for cmd in ['FILESIN private', 'FILESEARCH secret', 'FILENEWS 2000-01-01']:
        assert not page(reader, cmd)[1]
    connector.upload_category = 'private/docs'
    denied(connector.check_upload)
    denied(lambda: connector.begin(6, digest, 'new', ''))
    binary_connector = BinaryConnector('127.0.0.1', bbs.port, 'bob', PASSWORD)
    try:
        denied(lambda: binary_connector.info(2))
        denied(lambda: binary_connector.read(2, 0))
        binary_connector.upload_category = 'private/docs'
        denied(lambda: binary_connector.begin(6, digest, 'binary', ''))
    finally:
        binary_connector.close()


def check_live_revocation(admin, reader, connector, cli, vault_dir, digest, denied):
    assert len(page(reader, 'FILESIN private')[1]) == 1
    connector.upload_category = 'private'
    denied(connector.check_upload)
    connector.upload_category = 'private/docs'
    connector.check_upload()
    ident = connector.begin(6, digest, 'new', 'private upload')
    assert len(page(reader, 'FILES')[1]) == 1  # reservation is not published
    connector.write(ident, 0, b'secret')
    cli('board-set', vault_dir, 'private', 'none', 'none')
    denied(lambda: connector.status(ident))
    denied(lambda: connector.write(ident, 0, b'secret'))
    denied(lambda: connector.finish(ident))
    denied(lambda: connector.info(2))
    cli('board-set', vault_dir, 'private', 'l3+g2', 'none')
    assert connector.finish(ident) == (6, digest)
    reader.send(f'FILE {ident}\n'.encode())
    assert reader.line().startswith(f'FILE {ident} '.encode())
    while reader.line() != b'END FILE':
        pass
    assert len(page(reader, 'FILESIN private')[1]) == 2
    expect(admin, f'FILECATEGORY {ident} private2', f'FILE CATEGORY {ident}')
    assert len(page(reader, 'FILESIN private')[1]) == 1  # no prefix collision
    cli('board-set', vault_dir, 'private2', 'none', 'member')
    denied(lambda: connector.finish(ident))


def check_upload_resume(bbs, cli, root, vault_dir, src):
    import importlib.util
    import json

    spec = importlib.util.spec_from_file_location(
        'boards_upload',
        pathlib.Path(__file__).resolve().parents[1] / 'scripts/vault-upload.py',
    )
    upload = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(upload)
    state = root / 'upload.json'
    try:
        upload.upload('127.0.0.1', bbs.port, 'bob', PASSWORD, src, state, category='private2')
    except RemoteError:
        pass
    else:
        raise AssertionError('denied category was published')
    assert json.loads(state.read_text())['category'] == 'private2'
    cli('board-set', vault_dir, 'private2', 'member', 'member')
    restored, _, _ = upload.upload(
        '127.0.0.1', bbs.port, 'bob', PASSWORD, src, state, resume=True
    )
    assert 'CATEGORY private2' in cli('info', vault_dir, restored)
    cli('board-set', vault_dir, 'private2', 'none', 'member')


def check_bilingual_menus(server):
    for lang in ['en', 'ja']:
        bbs = server(menu=True, language=lang)
        terminal = Menu(bbs.port)
        try:
            terminal.until()
            terminal.cmd('LOGIN bob', '> ')
            terminal.cmd(PASSWORD)
            terminal.cmd('PAGER OFF')
            text = terminal.cmd('FILEBOARDS')
            assert 'private/docs' in text and 'private2' not in text
            assert 'FILESIN' in terminal.cmd('2')
            terminal.cmd('VAULT')
            assert 'private/docs' in terminal.cmd('FILEBOARDS')
        finally:
            terminal.close()
            bbs.close()


def check_empty_board_pages(server, cli, vault_dir):
    # Empty boards are paginated in both the wire API and the vault menu.
    for i in range(12):
        cli('board-set', vault_dir, f'empty{i:02}', 'member', 'member')
    bbs = server()
    reader = Client(bbs.port)
    try:
        auth(reader, 'bob')
        cursor = 0
        rows = []
        while True:
            _, part, cursor = page(reader, 'FILEBOARDS' + (f' {cursor}' if cursor else ''))
            rows += part
            if not cursor:
                break
        assert len(rows) == 16 and len(set(rows)) == 16, rows
    finally:
        reader.close()
        bbs.close()
    bbs = server(menu=True, language='en')
    terminal = Menu(bbs.port)
    try:
        terminal.until()
        terminal.cmd('LOGIN bob', '> ')
        terminal.cmd(PASSWORD)
        terminal.cmd('PAGER OFF')
        terminal.cmd('VAULT')
        text = terminal.cmd('FILEBOARDS')
        text += terminal.cmd('+')
        assert all(f'empty{i:02}' in text for i in range(12))
    finally:
        terminal.close()
        bbs.close()


def check_damaged_policy(cli, vault_dir):
    # Journal policies and categorized records survive reopen; corrupted policy fails closed.
    assert 'private/docs' in cli('boards', vault_dir)
    saved = (vault_dir / 'index.dat').read_bytes()
    damaged = bytearray(saved)
    damaged[8 + 2 * 640 + 104] ^= 1
    (vault_dir / 'index.dat').write_bytes(damaged)
    cli('boards', vault_dir, ok=False)
    (vault_dir / 'index.dat').write_bytes(saved)


def run(binary, ctl):
    binary, ctl = [str(pathlib.Path(x).resolve()) for x in (binary, ctl)]

    def cli(*args, ok=True):
        r = subprocess.run(
            [ctl, *map(str, args)], capture_output=True, text=True, encoding='utf-8', timeout=15
        )
        assert (r.returncode == 0) == ok, (args, r.stdout, r.stderr)
        return r.stdout

    def denied(fn):
        try:
            fn()
        except RemoteError as e:
            assert str(e) in ('ERR vault denied', 'ERR no file'), str(e)
        else:
            raise AssertionError('Unauthorized operation succeeded')

    with tempfile.TemporaryDirectory(prefix='vault-boards-') as d:
        root = pathlib.Path(d)
        vault_dir = root / 'vault'
        data = root / 'notes'
        members = root / 'members'
        admins = root / 'admins'
        src = root / 'src'
        src.write_bytes(b'secret')
        digest = hashlib.sha256(b'secret').hexdigest()
        cli('init', vault_dir)
        cli('import', vault_dir, src, 'legacy', 'old')
        cli('category', vault_dir, 1, 'legacy')
        bbs = Server(binary, data, members=members)
        admin, reader = Client(bbs.port), Client(bbs.port)
        try:
            auth(admin, 'alice', True)
            auth(reader, 'bob', True)
        finally:
            admin.close()
            reader.close()
            bbs.close()
        admins.write_text('1\n')
        check_board_policies(cli, vault_dir, src)

        def server(**kw):
            return Server(binary, data, members=members, admins=admins, vault=vault_dir, **kw)

        bbs = server()
        admin, reader = Client(bbs.port), Client(bbs.port)
        connector = LineConnector('127.0.0.1', bbs.port, 'bob', PASSWORD)
        try:
            auth(admin, 'alice')
            auth(reader, 'bob')
            check_denied_transfers(bbs, reader, connector, digest, denied)
            expect(admin, 'LEVEL 2 5', 'RIGHTS 2 LEVEL 5 GROUPS - STATUS active')
            reader.close()
            connector.close()
            reader = Client(bbs.port)
            auth(reader, 'bob')
            assert not page(reader, 'FILESIN private')[1]  # level 5 is not SYSOP
            expect(admin, 'GROUP 2 2', 'RIGHTS 2 LEVEL 5 GROUPS 2 STATUS active')
            reader.close()
            reader = Client(bbs.port)
            auth(reader, 'bob')
            connector = LineConnector('127.0.0.1', bbs.port, 'bob', PASSWORD)
            check_live_revocation(admin, reader, connector, cli, vault_dir, digest, denied)
            check_upload_resume(bbs, cli, root, vault_dir, src)
            cli('board-set', vault_dir, 'legacy', 'member', 'member')
            assert len(page(reader, 'FILESEARCH legacy')[1]) == 1
            assert 'private/docs|member|l4+g2' in cli('boards', vault_dir)
        finally:
            admin.close()
            reader.close()
            connector.close()
            bbs.close()
        check_bilingual_menus(server)
        check_empty_board_pages(server, cli, vault_dir)
        check_damaged_policy(cli, vault_dir)
    print(
        'PASS: hierarchical vault ACL, inherited reads, independent uploads, no ID bypass, live revocation, private publication, restart and bilingual menus'
    )


if __name__ == '__main__':
    run(*sys.argv[1:])
