"""FreeBSD rc.d lifecycle using isolated config, ports, PID files and data."""

import os
import pathlib
import shlex
import socket
import subprocess
import sys
import tempfile
from test_telnet import Client


def choose_loopback_port():
    sock = socket.socket()
    sock.bind(('127.0.0.1', 0))
    port = sock.getsockname()[1]
    sock.close()
    return port


def service_settings(root, binary, account, data_dir, port, base):
    settings = {
        'liner_notes_enable': 'YES',
        'liner_notes_home': str(root),
        'liner_notes_program': binary,
        'liner_notes_menu_dir': str(root / 'menus'),
        'liner_notes_run_user': account.pw_name,
        'liner_notes_data_dir': str(data_dir),
        'liner_notes_port': str(port),
        'liner_notes_bind': '127.0.0.1',
        'liner_notes_language': 'en',
        'liner_notes_pidfile': str(base / 'supervisor.pid'),
        'liner_notes_child_pidfile': str(base / 'child.pid'),
        'liner_notes_logfile': str(base / 'service.log'),
        'liner_notes_log_dir': str(base),
        'liner_notes_help_dir': str(root / 'help'),
        'liner_notes_banner': str(root / 'banner.txt'),
        'liner_notes_sysinfo': str(root / 'sysinfo.txt'),
        'liner_notes_goodbye': str(root / 'goodbye.txt'),
        'liner_notes_database': str(data_dir / 'liner.sqlite'),
        'liner_notes_timezone': 'Asia/Tokyo',
        'liner_notes_limits': str(root / 'limits.example.conf'),
    }
    return settings


def configure_vault(root, data_dir, run_user, settings, zhelper):
    vaultctl = root / 'vaultctl'
    if vaultctl.exists() and not run_user:
        vault = data_dir / 'vault'
        source = data_dir / 'sample'
        source.write_bytes(b'daemon vault')
        subprocess.run([str(vaultctl), 'init', str(vault)], check=True, capture_output=True)
        subprocess.run(
            [str(vaultctl), 'import', str(vault), str(source), 'sample.txt', 'daemon test'],
            check=True,
            capture_output=True,
        )
        settings['liner_notes_vault_dir'] = str(vault)
    if zhelper:
        assert 'liner_notes_vault_dir' in settings
        settings['liner_notes_zmodem_helper'] = str(pathlib.Path(zhelper).resolve())


def check_detached_start(service, base, account):
    assert service('status', False).returncode != 0
    service('start')
    assert 'is running' in service('status').stdout
    original_pid = (base / 'child.pid').read_text().strip()
    uid = int(
        subprocess.check_output(['ps', '-o', 'uid=', '-p', original_pid], text=True).strip()
    )
    assert uid == account.pw_uid, (uid, account.pw_uid)
    tty = subprocess.check_output(
        ['ps', '-o', 'tty=', '-p', original_pid], text=True
    ).strip()
    assert tty in ['-', '??'], tty
    assert service('start', False).returncode != 0
    assert (base / 'child.pid').read_text().strip() == original_pid
    return original_pid


def register_and_post(port, settings, zhelper):
    client = Client(port)
    try:
        assert b'Liner notes' in client.until()
        client.cmd('REGISTER daemonprobe', b'Password (8-128 bytes)> ')
        reply = client.cmd('daemon-test-secret-2468')
        assert b'Logged in as daemonprobe' in reply and b'daemon-test-secret' not in reply
        assert b'rc.d test game' in client.cmd('GAMES')
        assert b'Back to BBS' in client.cmd('DOOR 1')
        client.cmd('0')  # GAME/GAMES now has its own persistent menu.
        if 'liner_notes_vault_dir' in settings:
            assert b'sample.txt' in client.cmd('FILES')
        if zhelper:
            client.cmd('ZUPLOAD', b'1 GiB.\r\n')
            client.send(b'\x18' * 8 + b'\x08' * 8)
            assert b'failed or cancelled' in client.until()
        client.cmd('POST Daemon article', b'Body > ')
        client.cmd('Saved while detached', b'Body > ')
        assert b'Saved article #1' in client.cmd('.')
    finally:
        client.close()


def check_restart_and_logs(service, base, original_pid, login):
    service('restart')
    assert (base / 'child.pid').read_text().strip() != original_pid
    client = login()
    try:
        assert b'Saved while detached' in client.cmd('READ 1')
    finally:
        client.close()
    service('stop')
    assert service('status', False).returncode != 0
    assert not (base / 'supervisor.pid').exists() and not (base / 'child.pid').exists()
    log = (base / 'service.log').read_text()
    assert 'LISTEN 127.0.0.1' in log and 'daemon-test-secret' not in log
    assert 'Saved while detached' not in log


def check_stale_pids(base, service, snapshot):
    # A stale PID file must not prevent a later start.
    (base / 'supervisor.pid').write_text('99999999\n')
    (base / 'child.pid').write_text('99999999\n')
    service('start')
    service('stop')
    assert all(f.read_bytes() == data for f, data in snapshot.items())


def check_bind_failures(settings, save, service, base, port, snapshot):
    settings['liner_notes_bind'] = 'invalid-address'
    save()
    assert service('start', False).returncode != 0
    assert service('status', False).returncode != 0
    assert 'invalid --bind' in (base / 'service.log').read_text()
    settings['liner_notes_bind'] = '127.0.0.1'
    save()
    occupied = socket.socket()
    occupied.bind(('127.0.0.1', port))
    occupied.listen()
    try:
        assert service('start', False).returncode != 0
        assert service('status', False).returncode != 0
        assert 'listen setup failed' in (base / 'service.log').read_text()
    finally:
        occupied.close()
    assert all(f.read_bytes() == data for f, data in snapshot.items())
    service('start')
    service('stop')


def check_rejected_setting(settings, save, service, key, value):
    previous = settings[key]
    settings[key] = value
    save()
    assert service('start', False).returncode != 0
    settings[key] = previous


def check_display_overrides(base, root, settings, save, service, port):
    display = base / "display's local $literal"
    banner = display / 'common/de-AT/banner.txt'
    banner.parent.mkdir(parents=True)
    banner.write_text('Local display override\n')
    (display / 'languages.txt').write_text('de-AT\n')
    settings.update(
        liner_notes_display_dir=str(root / 'resources/default'),
        liner_notes_display_local_dir=str(display),
        liner_notes_display_ansi='YES',
        liner_notes_charset='UTF-8',
        liner_notes_language='de-AT',
    )
    save()
    service('start')
    client = Client(port)
    try:
        assert b'Local display override' in client.until()
        assert b'CHARSET UTF-8' in client.cmd('CHARSET')
    finally:
        client.close()
        service('stop')
    for key in (
        'liner_notes_display_dir',
        'liner_notes_display_local_dir',
        'liner_notes_display_ansi',
        'liner_notes_charset',
    ):
        check_rejected_setting(settings, save, service, key, 'relative-or-invalid')
    settings.update(
        liner_notes_display_dir='',
        liner_notes_display_local_dir='',
        liner_notes_display_ansi='NO',
        liner_notes_charset='',
        liner_notes_language='en',
    )


def check_disabled_services(settings, save, service, login):
    settings.update(
        liner_notes_registration='closed',
        liner_notes_chat='NO',
        liner_notes_mail='NO',
        liner_notes_vault='NO',
    )
    save()
    service('start')
    client = login()
    try:
        for action in ['CHAT', 'MAIL', 'FILES']:
            assert b'disabled' in client.cmd(action), action
    finally:
        client.close()
        service('stop')


def check_registration_settings(settings, save, service, port):
    settings.update(
        liner_notes_registration='approval',
        liner_notes_id_mode='auto',
        liner_notes_registration_form='detailed',
    )
    save()
    service('start')
    client = Client(port)
    try:
        client.until()
        out = client.cmd('REGISTER', b': ')
        assert b'REALNAME' in out, out
        client.cmd('/CANCEL')
    finally:
        client.close()
        service('stop')
    for key in ['liner_notes_id_mode', 'liner_notes_registration_form']:
        check_rejected_setting(settings, save, service, key, 'invalid')
    settings.update(liner_notes_id_mode='free', liner_notes_registration_form='simple')
    settings['liner_notes_registration'] = 'invalid'
    save()
    assert service('start', False).returncode != 0
    settings['liner_notes_registration'] = 'closed'
    settings['liner_notes_chat'] = 'maybe'
    save()
    assert service('start', False).returncode != 0
    settings['liner_notes_chat'] = 'NO'
    save()
    print('PASS: rc registration and feature settings, invalid policy rejection')


def check_disabled_start(settings, save, service, base):
    settings['liner_notes_enable'] = 'NO'
    save()
    service('start', False)  # rc.subr treats a disabled service as a no-op.
    assert not (base / 'child.pid').exists()
    assert service('status', False).returncode != 0
    service('onestart')
    service('onestop')
    print(
        'PASS: stale PID recovery, failed bind/config startup returns failure, data preserved, enable/one-command semantics'
    )


def run(binary, run_user=None, zhelper=None):
    if not sys.platform.startswith('freebsd'):
        print('SKIP: daemon service test requires FreeBSD')
        return
    import pwd

    root = pathlib.Path(__file__).resolve().parents[1]
    binary = str(pathlib.Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix='liner-daemon-') as directory:
        base = pathlib.Path(directory)
        data_dir = base / "data's space $literal"
        data_dir.mkdir()
        account = pwd.getpwnam(run_user) if run_user else pwd.getpwuid(os.getuid())
        if run_user:
            assert os.getuid() == 0, 'alternate run user requires root'
            base.chmod(0o755)
            os.chown(data_dir, account.pw_uid, account.pw_gid)
        port = choose_loopback_port()
        config = base / 'service.conf'
        settings = service_settings(root, binary, account, data_dir, port, base)
        configure_vault(root, data_dir, run_user, settings, zhelper)
        doors = base / 'doors.conf'
        doors.write_text(f'1|0|10|/usr/bin/true|{data_dir}|rc.d test game\n')
        settings['liner_notes_doors'] = str(doors)

        def save():
            config.write_text(''.join(k + '=' + shlex.quote(v) + '\n' for k, v in settings.items()))

        def service(action, ok=True):
            env = os.environ.copy()
            env['LINER_NOTES_RC_CONF'] = str(config)
            result = subprocess.run(
                ['/bin/sh', str(root / 'rc.d/liner_notes'), action],
                env=env,
                capture_output=True,
                text=True,
                timeout=40,
            )
            if ok:
                assert result.returncode == 0, (
                    action,
                    result.stdout,
                    result.stderr,
                    (base / 'service.log').read_text() if (base / 'service.log').exists() else '',
                )
            return result

        def login():
            client = Client(port)
            client.until()
            client.cmd('LOGIN daemonprobe', b'Password (8-128 bytes)> ')
            assert b'Logged in as daemonprobe' in client.cmd('daemon-test-secret-2468')
            return client

        save()
        try:
            original_pid = check_detached_start(service, base, account)
            register_and_post(port, settings, zhelper)
            check_restart_and_logs(service, base, original_pid, login)
            snapshot = {
                f: f.read_bytes()
                for f in data_dir.iterdir()
                if f.is_file() and '-index.sqlite' not in f.name
            }
            print(
                'PASS: detached rc.d start/status/restart/stop, duplicate prevention, quoted paths, login/post/read persistence and private logs'
            )

            check_stale_pids(base, service, snapshot)
            check_bind_failures(settings, save, service, base, port, snapshot)
            check_display_overrides(base, root, settings, save, service, port)
            check_disabled_services(settings, save, service, login)
            check_registration_settings(settings, save, service, port)
            check_disabled_start(settings, save, service, base)
        finally:
            settings['liner_notes_enable'] = 'YES'
            save()
            service('stop', False)


if __name__ == '__main__':
    run(sys.argv[1], sys.argv[2] if len(sys.argv) > 2 else None)
