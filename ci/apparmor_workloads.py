"""Additional workloads for the isolated Debian AppArmor services fixture."""

import asyncio
import hashlib
from pathlib import Path
import sqlite3
import subprocess
import time

from ci.selinux_native import bbs_probe, copy_public_code

PASSWORD = 'selinux-only-fixture-password'
WEB_BODY = 'Posted from the confined Web connector'
RESUME_PAYLOAD = bytes(range(256)) * 8192


def resume_probe(fixture, port, spool, marker, sender):
    from test_telnet import Client
    from test_zmodem_menu import transfer
    from test_zupload_retry import cut_sender
    from transfer_connectors import LineConnector

    source = fixture.path / 'client-resume'
    source.mkdir()
    (source / 'resume.bin').write_bytes(RESUME_PAYLOAD)
    c = Client(port)
    api = LineConnector('127.0.0.1', port, 'alice', PASSWORD)
    try:
        c.sock.settimeout(25)
        c.until()
        time.sleep(1.1)
        c.cmd('LOGIN alice', b'> ')
        c.cmd(PASSWORD)
        c.cmd('ZUPLOAD interrupted fixture', b'1 GiB.\r\n')
        cut_sender(c, str(sender), source, 'resume.bin')
        interrupted = c.until()
        assert b'Transfer timed out' in interrupted, interrupted[-400:]
        (partial,) = spool.glob('pending-*/data/resume.bin')
        prefix = partial.read_bytes()
        assert 0 < len(prefix) < len(RESUME_PAYLOAD) and RESUME_PAYLOAD.startswith(prefix)
        previous = marker.read_text()
        c.cmd('ZRESUME', b'1 GiB.\r\n')
        for _ in range(100):
            pid = marker.read_text()
            if pid.isdigit() and pid != previous:
                fixture.check_label(int(pid), 'liner-notes-transfer')
                break
            time.sleep(0.02)
        else:
            raise AssertionError('The resume helper did not start')
        code, output, error = transfer(c, str(sender), ['--', 'resume.bin'], source)
        assert code == 0 and b'published' in output, (code, output, error)
        assert api.info(2) == (len(RESUME_PAYLOAD), hashlib.sha256(RESUME_PAYLOAD).hexdigest())
        assert not list(spool.glob('pending-*'))
        assert not list(spool.glob('liner-zmodem-log-*'))
        fixture.results.append(
            {'resume': {'partial_bytes': len(prefix), 'published_bytes': len(RESUME_PAYLOAD)}}
        )
    finally:
        c.close()
        api.close()


def area_probe(fixture, port, copy):
    from door_isolation import processes
    from test_door_broker_linux import slot_released, wait_for
    from test_telnet import Client

    root = fixture.path
    data = fixture.layout('var/lib/area', 0o700, fixture.game)
    ipc = fixture.layout('run/area', 0o711, fixture.game) / 'area.sock'
    database = data / 'world.sqlite'
    ctl = fixture.area / 'areapc88ctl'
    game = copy(fixture.area / 'areapc88d', root / 'usr/bin/areapc88d')
    for command in (['init'], ['bind-bbs', 'aa-fixture']):
        subprocess.run(
            [str(ctl), '--db', str(database), *command],
            user=fixture.game,
            group=fixture.game,
            extra_groups=[],
            cwd=data,
            check=True,
            capture_output=True,
            timeout=15,
        )
    unit = fixture.start(
        'area',
        game,
        [
            '--db',
            str(database),
            '--socket',
            str(ipc),
            '--broker-socket',
            str(root / 'run/liner-notes-door-broker/broker.sock'),
            '--broker-uid',
            str(fixture.broker),
            '--broker-bbs',
            'aa-fixture',
            '--broker-door',
            '1',
            '--broker-slot-uids',
            str(fixture.door),
        ],
        data,
        '',
        role='area-consumer',
        uid=fixture.game,
        internet=False,
    )
    marker = b'area-lobby> '
    state = root / 'var/lib/liner-notes-door-isolation'
    try:
        wait_for(ipc.is_socket, 'AREA-PC88 IPC did not start')
        for name, member in (('alice', 'LN1'), ('bob', 'LN2')):
            c = Client(port)
            try:
                c.until()
                time.sleep(1.1)
                c.cmd('LOGIN ' + name, b'> ')
                c.cmd(PASSWORD)
                c.cmd('GAME', b'0:main] > ')
                c.cmd('1', marker)
                pids = []
                for stat_file in Path('/proc').glob('[0-9]*/status'):
                    try:
                        if f'Uid:\t{fixture.door}\t' in stat_file.read_text():
                            pids.append(int(stat_file.parent.name))
                    except (FileNotFoundError, ProcessLookupError):
                        continue
                (pid,) = pids
                fixture.check_label(pid, 'liner-notes-door')
                c.send(b'bio\n')
                c.until('新しい自己紹介 > '.encode())
                c.send(f'apparmor-{name}\n'.encode())
                c.until(marker)
                with sqlite3.connect(database.as_uri() + '?mode=ro', uri=True) as db:
                    bio = db.execute(
                        'SELECT bio FROM lobby_bios WHERE user_id=?', (member,)
                    ).fetchone()
                assert bio == (f'apparmor-{name}',), 'Game account does not match the BBS member'
                c.send(b'q\n')
                assert b'Back to BBS' in c.until(b'0:main] > ')
            finally:
                c.close()
            wait_for(
                lambda: slot_released(state, fixture.door, processes),
                'Authenticated Door slot was not released',
            )
    finally:
        fixture.stop(unit)
    fixture.results.append({'area': 'real Broker tickets, separate member saves, slot reuse'})


async def web_write_probe(fixture, core_port, source):
    import aiohttp
    from webui.bridge import Bridge, response_data

    shared = fixture.path / 'usr/share/liner-notes'
    copy_public_code(source / 'webui', shared / 'web')
    entry = fixture.file(
        'usr/sbin/liner-notes-web',
        '#!/usr/bin/python3 -B\n'
        f'import sys, runpy\nsys.path.insert(0, {str(shared)!r})\n'
        'runpy.run_module("web", run_name="__main__")\n',
        0o755,
    )
    data = fixture.layout('var/lib/liner-notes-web', 0o700, fixture.web)
    port = fixture.port()
    origin = f'http://127.0.0.1:{port}'
    config = fixture.file(
        'etc/liner-notes/web/web.toml',
        f'''[web]
listen = "127.0.0.1"
port = {port}
origin = "{origin}"
spool = "{data}"
secure_cookies = false
[bbs]
host = "127.0.0.1"
port = {core_port}
telnet = true
''',
    )
    unit = fixture.start(
        'web', entry, ['--config', str(config)], data, '', role='liner-notes-web', uid=fixture.web
    )
    try:
        fixture.ready(port)
        async with aiohttp.ClientSession(
            cookie_jar=aiohttp.CookieJar(unsafe=True), headers={'Origin': origin}
        ) as client:

            async def post(action, payload):
                async with client.post(f'{origin}/notes/api/{action}', json=payload) as response:
                    result = await response.json()
                    assert response.status == 200, (action, response.status)
                    return result

            session = await post('session', {})
            client.headers['X-CSRF-Token'] = session['csrf']
            await asyncio.sleep(1.1)
            auth = await post('auth', {'login': 'alice', 'password': PASSWORD})
            assert auth['state']['user'] == 1
            client.headers['X-CSRF-Token'] = auth['csrf']
            posted = await post(
                'compose', {'kind': 'article', 'title': 'AppArmor Web fixture', 'body': WEB_BODY}
            )
            assert posted['mutation']['ok']
            article = posted['mutation']['id']
        bridge = await Bridge('127.0.0.1', core_port, timeout=10).open()
        try:
            await bridge.command('LOGIN bob')
            await bridge.command(PASSWORD)
            assert (
                WEB_BODY
                in response_data((await bridge.command(f'READ {article}'))['text'])['article'][
                    'body'
                ]
            )
        finally:
            await bridge.close()
        fixture.web_article = article
    finally:
        fixture.stop(unit)


def _maintenance_commands(root, core, tools, archive, restored):
    scripts = root / 'usr/share/liner-notes/scripts'
    return [
        (
            str(scripts / 'doctor.py'),
            '--root',
            str(root),
            '--os',
            'Linux',
            '--data-dir',
            '/var/lib/liner-notes',
            '--database',
            '/var/lib/liner-notes/liner.sqlite',
            '--check-database',
            '--json',
        ),
        (
            str(scripts / 'maintenance.py'),
            'db-backup',
            '--root',
            str(core),
            '--database',
            str(core / 'liner.sqlite'),
            '--board',
            'notes.dat',
            '--members',
            'members.dat',
            str(archive),
        ),
        (str(scripts / 'maintenance.py'), 'verify', str(archive)),
        (
            str(scripts / 'maintenance.py'),
            'db-restore',
            str(archive),
            str(restored),
            '--database',
            'liner.sqlite',
            '--tools-dir',
            str(tools),
        ),
    ]


def _maintenance_launcher(commands, backups, done):
    return (
        '#!/usr/bin/python3 -B\n'
        'import os, subprocess, sys\nfrom pathlib import Path\n'
        f'commands = {commands!r}\n'
        f'os.environ["TMPDIR"] = {str(backups)!r}\n'
        'for arguments in commands:\n'
        '    subprocess.run([sys.executable, "-B", *arguments], check=True)\n'
        f'Path({str(done)!r}).write_text("verified\\n")\n'
    )


def maintenance_probe(fixture, source, core, copy):
    root = fixture.path
    backups = fixture.layout('var/backups/liner-notes', 0o700, fixture.bbs)
    tools = root / 'usr/bin'
    copy(source / 'dbconvert', tools / 'liner-notes-dbconvert')
    archive, restored, done = backups / 'fixture.tar.gz', core / 'restored', backups / 'result'
    fixture.file(
        'etc/liner-notes/liner-notes.env',
        'LINER_NOTES_OPTIONS="--database-structured /var/lib/liner-notes/liner.sqlite '
        '2323 notes.dat members.dat"\n',
    )
    commands = _maintenance_commands(root, core, tools, archive, restored)
    entry = fixture.file(
        'usr/bin/liner-notes-admin', _maintenance_launcher(commands, backups, done), 0o755
    )
    unit = fixture.start(
        'backup-restore',
        entry,
        [],
        core,
        '',
        role='liner-notes-admin',
        uid=fixture.bbs,
        internet=False,
        remain=True,
    )
    try:
        from test_door_broker_linux import wait_for

        wait_for(done.is_file, 'Confined backup/restore did not finish', seconds=45)
        assert done.read_text() == 'verified\n'
    finally:
        fixture.stop(unit)
    return restored


async def verify_restored(port, article=None):
    from webui.bridge import Bridge, response_data

    await bbs_probe(port, False)
    if article is not None:
        bridge = await Bridge('127.0.0.1', port, timeout=10).open()
        try:
            await bridge.command('LOGIN alice')
            await bridge.command(PASSWORD)
            assert (
                WEB_BODY
                in response_data((await bridge.command(f'READ {article}'))['text'])['article'][
                    'body'
                ]
            )
        finally:
            await bridge.close()
