#!/usr/bin/env python3
"""Actual package payload/revision upgrade and rc lifecycle in a private root.

Runs unprivileged on the existing CI host. Package maintainer scripts/triggers
and account/ownership changes are DISABLED; the resulting evidence is partial.
Host service configuration is never loaded (LINER_NOTES_RC_CONF is mandatory).
"""

import hashlib
import json
import os
from pathlib import Path
import pwd
import shlex
import shutil
import socket
import subprocess
import sys

from check_display_payload import check_payload

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'scripts'), str(ROOT / 'tests')]
from deploy_policy import package_commands
from deploy_restore import backup_database_snapshot
from freebsd_fixture_libraries import seed_libraries, verify_libraries
from freebsd_fixture_config import prepare_assets
from freebsd_fixture_service import RcFixture, fixture_directory
from test_board import Server, post
from test_runtime import Client as RawClient
from test_members import auth, PASSWORD
from test_mail import send
from package_menu_flow import readback, restore_command

assert sys.platform.startswith('freebsd') and os.geteuid() != 0
assert os.environ.get('LINER_FREEBSD_PACKAGE_CI') == '1'
work, package, stage, sha = (
    Path(sys.argv[1]).resolve(),
    Path(sys.argv[2]).resolve(),
    Path(sys.argv[3]).resolve(),
    sys.argv[4],
)
assert str(work).startswith(str(Path.home() / 'ci' / 'freebsd-pkg-'))
assert package.is_relative_to(work) and stage.is_relative_to(work)
PKG = '/usr/local/sbin/pkg'
env = dict(os.environ, INSTALL_AS_USER='yes', LC_ALL='C')


def command(argv, *, env=env):
    result = subprocess.run(
        list(map(str, argv)), env=env, capture_output=True, text=True, timeout=180
    )
    assert result.returncode == 0, (argv, result.stdout, result.stderr)
    return result.stdout.strip()


host_before = command([PKG, 'query', '%n %v %o'])
metadata = json.loads(command(['/usr/bin/tar', '-xOf', package, '+MANIFEST']))
old_version = metadata['version']
assert metadata['origin'] == 'comms/liner-notes' and metadata['name'] == 'liner-notes'
with fixture_directory(work) as base:
    root, repo = base / 'root', base / 'repo'
    root.mkdir()
    repo.mkdir()
    dbdir = root / 'var/db/pkg'
    dbdir.mkdir(parents=True)
    # Dependency records are copied, never edited in the host package DB. Real
    # runtime execution uses already installed host shared libraries.
    # Even a SQLite mode=ro connection can need source SHM/recovery writes.
    # Copy stable DB/WAL bytes first, then use SQLite only on private copies.
    backup_database_snapshot(Path('/var/db/pkg/local.sqlite'), dbdir / 'local.sqlite')
    # pkg's base-provider scan is rootdir-relative. Real files (including ELF
    # NEEDED closure such as libc -> libsys) are required, not invented records.
    libraries = seed_libraries(root, metadata.get('shlibs_required'))
    common = [
        PKG,
        '-r',
        str(root),
        '-o',
        'RUN_SCRIPTS=false',
        '-o',
        'PKG_ENABLE_PLUGINS=false',
        '-o',
        'PKG_TRIGGERS_ENABLE=false',
    ]
    command([*common, 'add', '-f', str(package)])
    binary = root / 'usr/local/sbin/liner-notes'
    rc = root / 'usr/local/etc/rc.d/liner_notes'
    assert binary.is_file() and rc.is_file()
    data = root / 'var/db/liner-notes'
    data.mkdir(parents=True, exist_ok=True)
    (data / 'catalog.dat').write_text('1|0|all|member|Package update test\n')
    source = Server(
        str(binary),
        data / 'notes.dat',
        members=data / 'members.dat',
        catalog=data / 'catalog.dat',
        options=['--database-structured', str(data / 'liner.sqlite')],
    )
    client = RawClient(source.port)
    try:
        auth(client, 'deployprobe', True)
        post(client, 'retained article', 'package update article body')
        send(client, 'deployprobe', 'retained mail', 'package update mail body')
    finally:
        client.close()
        source.close()
    custom = root / 'usr/local/etc/liner-notes/cd-custom.conf'
    custom.write_text('# retained custom setting\n')
    marker = data / 'private-key-fixture'
    marker.write_text('synthetic key fixture, never a production secret\n')
    with socket.socket() as reservation:
        reservation.bind(('127.0.0.1', 0))
        port = reservation.getsockname()[1]
    config = base / 'service.conf'
    asset = root / 'usr/local/share/liner-notes'
    settings = {
        'liner_notes_enable': 'YES',
        'liner_notes_home': str(data),
        'liner_notes_data_dir': str(data),
        'liner_notes_program': str(binary),
        'liner_notes_menu_dir': str(asset / 'menus'),
        'liner_notes_help_dir': str(asset / 'help'),
        'liner_notes_run_user': pwd.getpwuid(os.getuid()).pw_name,
        'liner_notes_bind': '127.0.0.1',
        'liner_notes_port': str(port),
        'liner_notes_language': 'en',
        'liner_notes_pidfile': str(base / 'supervisor.pid'),
        'liner_notes_child_pidfile': str(base / 'child.pid'),
        'liner_notes_log_dir': str(base),
        'liner_notes_logfile': str(base / 'daemon.log'),
        'liner_notes_database': str(data / 'liner.sqlite'),
        'liner_notes_database_mode': 'structured',
        'liner_notes_catalog': str(data / 'catalog.dat'),
        'liner_notes_login_text_dir': str(asset),
    }
    display = asset / 'display'
    display_local = root / 'usr/local/etc/liner-notes/display-local'
    local_menu = display_local / 'ui/rtbbs/en/menus/main.txt'
    local_menu.parent.mkdir(parents=True)
    local_menu.write_bytes(b'FreeBSD fixture station menu\n')
    relative_prompt = Path('ui/rtbbs/en/menus/password-prompt.txt')
    default_prompt = display / relative_prompt
    original_prompt = default_prompt.read_bytes()
    local_prompt = display_local / relative_prompt
    local_prompt.write_bytes(b'FreeBSD fixture password prompt> ')

    def check_display():
        check_payload(display)
        assert local_menu.read_bytes() == b'FreeBSD fixture station menu\n'
        assert local_prompt.read_bytes() == b'FreeBSD fixture password prompt> '
        assert default_prompt.read_bytes() == original_prompt
        command(
            [
                str(binary),
                '--check-display-resources',
                '--display-dir',
                str(display),
                '--display-local-dir',
                str(display_local),
                '--lang',
                'en',
            ]
        )
        command(
            [
                sys.executable,
                '-B',
                str(ROOT / 'tests/test_installed_display.py'),
                str(binary),
                str(display),
                str(display_local),
            ]
        )

    check_display()
    settings.update(prepare_assets(root))
    config.write_text(''.join(k + '=' + shlex.quote(v) + '\n' for k, v in settings.items()))
    rc_env = dict(env, LINER_NOTES_RC_CONF=str(config))
    lifecycle = RcFixture(rc, rc_env, base, work / 'artifacts', sha)

    def service_check(phase):
        with lifecycle.running(phase):
            readback(port)

    service_check('initial')
    # Reuse the shipped logical backup/restore implementation.
    backup = base / 'bbs-backup.tar.gz'
    admin = [sys.executable, ROOT / 'scripts/maintenance.py']
    command(
        [
            *admin,
            'db-backup',
            '--root',
            data,
            '--database',
            data / 'liner.sqlite',
            '--board',
            'notes.dat',
            '--members',
            'members.dat',
            backup,
        ]
    )
    restored = base / 'restored'
    command(restore_command(backup, restored, root / 'usr/local/bin'))
    assert (restored / 'liner.sqlite').is_file()
    # Change only package revision; source and payload are the same exact
    # SHA. Maintainer scripts remain preserved in the archive but disabled.
    metadata['version'] = old_version + '_1'
    manifest = base / 'new-manifest.json'
    manifest.write_text(json.dumps(metadata))
    command([PKG, 'create', '-M', manifest, '-r', stage, '-o', repo])
    new_package = next(repo.glob('liner-notes-*.pkg'))
    (repo / 'repos').mkdir()
    (repo / 'repos/release.conf').write_text(
        'liner_notes_release: { url: "file://'
        + str(repo)
        + '", enabled: yes, signature_type: "none" }\n'
    )
    command([PKG, 'repo', repo])
    repo_args = [
        '-o',
        'REPOS_DIR=' + str(repo / 'repos'),
        '-o',
        'PKG_CACHEDIR=' + str(repo / 'cache'),
    ]
    command([*common, *repo_args, 'update', '-f', '-r', 'liner_notes_release'])
    default_prompt.write_bytes(b'Previous package display marker\n')
    for argv in package_commands(
        'freebsd15', {'liner-notes': {'filename': new_package.name}}, repo
    ):
        command([*common, *argv[1:]])
    assert (
        command([*common, 'query', '%v %o', 'liner-notes'])
        == metadata['version'] + ' comms/liner-notes'
    )
    assert custom.read_text() == '# retained custom setting\n'
    assert marker.read_text().startswith('synthetic key fixture')
    check_display()
    service_check('updated')
    # Reinstall the exact escrowed old package into this private root only.
    # This is a recovery test; no delete/add pair or live data restore occurs.
    command([*common, 'add', '-f', package])
    assert command([*common, 'query', '%v', 'liner-notes']) == old_version
    check_display()
    service_check('recovered')
    remove_reinstall = os.uname().machine == 'i386'
    if remove_reinstall:
        command([*common, 'delete', '-y', 'liner-notes'])
        assert custom.read_text() == '# retained custom setting\n' and marker.is_file()
        assert (data / 'liner.sqlite').is_file()
        assert (
            local_menu.is_file()
            and local_prompt.read_bytes() == b'FreeBSD fixture password prompt> '
        )
        check_payload(display, removed=True)
        assert not (display / 'ui/rtbbs/en/menus/main.txt').exists() and not default_prompt.exists()
        command([*common, 'add', str(package)])
        check_display()
        service_check('reinstalled')
    verify_libraries(root, libraries)
assert command([PKG, 'query', '%n %v %o']) == host_before
(work / 'artifacts/FREEBSD-ACTUAL-UPGRADE.json').write_text(
    json.dumps(
        {
            'source_sha': sha,
            'actual_package_payload_upgrade': True,
            'isolated_rc_lifecycle': True,
            'login_article_mail_preserved': True,
            'logical_backup_restore': True,
            'old_package_recovery': True,
            'host_packages_unchanged': True,
            'maintainer_scripts_executed': False,
            'account_ownership_verified': False,
            'host_libraries_unchanged': True,
            'fixture_libraries': libraries,
            **({'private_root_remove_reinstall': True} if remove_reinstall else {}),
            'full_service_update_verified': False,
        },
        indent=2,
    )
    + '\n'
)
print(
    'PASS actual FreeBSD package/rootdir rc update/recovery; maintainer/account tests remain separate'
)
