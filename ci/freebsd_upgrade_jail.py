#!/usr/bin/env python3
"""Actual pkg/account/service acceptance; refuses to execute outside its jail."""

import hashlib
import json
import os
from pathlib import Path
import pwd
import shlex
import shutil
import socket
import stat
import subprocess
import sys
import tempfile
import time
from typing import NamedTuple
import urllib.request

ROOT = Path('/ci/source')
sys.path[:0] = [str(ROOT / 'ci'), str(ROOT / 'scripts'), str(ROOT / 'tests'), str(ROOT)]
from deploy_policy import package_commands
from deploy_restore import verify_application
from deploy_host import trusted
from test_board import Server, post
from test_runtime import Client
from test_members import auth, PASSWORD
from test_mail import send
from package_menu_flow import readback, restore_command
from previous_linux_packages import registration_evidence
from previous_freebsd_package import display_fixture, verify_package
from check_display_payload import check_payload
from freebsd_upgrade_root import write_door_fixture
from freebsd_jail_samples import package_directories, rollback_samples
from freebsd_jail_state import HOMES, private_state, fresh_install, directory_info
from freebsd_fixture_permissions import (
    package_install_argv,
    repair_legacy_sbin,
    restore_fixture_ownership,
)

PHASE = 'admission'

LINK_WRAPPER = '/usr/local/bin/liner-notes-link'
LINK_PIDFILE = Path('/var/run/liner_notes_link.pid')
LINK_CONTROL = Path('/var/run/liner-notes-link/control.sock')

ENV = {
    'PATH': '/sbin:/bin:/usr/sbin:/usr/bin:/usr/local/sbin:/usr/local/bin',
    'LC_ALL': 'C',
    'HOME': '/root',
}


def command(argv, *, env=ENV, timeout=180, user=None):
    extra = {} if user is None else {'user': user.pw_uid, 'group': user.pw_gid, 'extra_groups': []}
    result = subprocess.run(
        list(map(str, argv)), env=env, capture_output=True, text=True, timeout=timeout, **extra
    )
    if result.returncode:
        Path('/ci/failure.log').write_text(result.stdout + result.stderr)
        raise AssertionError('Isolated command failed: ' + str(argv[0]))
    return result.stdout.strip()


def index_local_repository(pkg, directory, name):
    """Index a jail-local package repository and isolate its config and cache."""
    configs = directory / 'repos'
    configs.mkdir()
    (configs / 'local.conf').write_text(
        f'{name}: {{ url: "{directory.as_uri()}", enabled: yes, signature_type: "none" }}\n'
    )
    command([pkg, 'repo', directory])
    client = [pkg, '-o', f'REPOS_DIR={configs}', '-o', f'PKG_CACHEDIR={directory}/cache']
    command([*client, 'update', '-f', '-r', name])
    return client


def check_downgrade_plan(preview, installed, previous):
    lines = [line.strip() for line in preview.stdout.splitlines()]
    # pkg may exit 1 for a dry run which finds work. Require the exact plan.
    if (
        preview.returncode not in (0, 1)
        or not any(line.startswith('The following 1 package(s) will be affected') for line in lines)
        or 'Number of packages to be downgraded: 1' not in lines
        or f'liner-notes: {installed} -> {previous}' not in lines
    ):
        raise ValueError('Expected a single liner-notes downgrade to the fixture version')


def restore_old_package(pkg, installed, previous):
    # A solver transaction removes candidate-only files during the downgrade.
    repo = Path('/ci/restore-repo')
    repo.mkdir()
    pinned = f'liner-notes-{previous}'
    shutil.copy2('/ci/old.pkg', repo / (pinned + '.pkg'))
    client = index_local_repository(pkg, repo, 'restore_only')
    target = ['-U', '-r', 'restore_only', pinned]
    preview = subprocess.run(
        [*client, 'install', '-fn', *target], env=ENV, capture_output=True, text=True, timeout=60
    )
    check_downgrade_plan(preview, installed, previous)
    command(package_install_argv([*client, 'install', '-fy', *target]))


def free_port():
    with socket.socket() as sock:
        sock.bind(('127.0.0.1', 0))
        return sock.getsockname()[1]


def _write_link_config(directory, link_transport):
    """Prepare an offline peer and a throwaway identity in the jail's private directory."""
    identity = directory / 'identity'
    node = link_transport.generate(identity, 'FreeBSD CI node')
    peer = directory / 'peer'
    link_transport.generate(peer, 'FreeBSD CI offline peer')
    secret = directory / 'password'
    secret.write_text('disposable-unregistered-link-member\n')
    secret.chmod(0o600)
    cfg = directory / 'link.toml'
    use_port = free_port()
    bbs_port = free_port()
    peer_port = free_port()
    cfg.write_text(f"""[node]
identity = "{identity}"
database = "{directory / 'events.sqlite'}"
port = {use_port}
control_socket = "{LINK_CONTROL}"
[bbs]
port = {bbs_port}
login = "fixturelink"
password_file = "{secret}"
[[boards]]
id = "{'1' * 64}"
local = 1
[[origins]]
certificate = "{peer / 'identity.crt'}"
boards = ["{'1' * 64}"]
[[peers]]
certificate = "{peer / 'identity.crt'}"
boards = ["{'1' * 64}"]
host = "127.0.0.1"
port = {peer_port}
""")
    return cfg, node


def _check_link_node(cfg, account, node):
    result = json.loads(command([LINK_WRAPPER, 'status', '--config', cfg], user=account))
    assert result['node'] == node


def _link_child(pid, owner_uid):
    """Require exactly one child running under the link account."""
    # On FreeBSD an equals sign consumes the rest of an -o argument as a header.
    children = command(['/bin/ps', '-ax', '-o', 'pid=', '-o', 'ppid=', '-o', 'uid=']).splitlines()
    (child,) = [
        p for p, ppid, uid in map(str.split, children) if ppid == pid and int(uid) == owner_uid
    ]
    return child


def _wait_for_link(cfg, account, node, *, previous=None):
    """The old supervisor's pid file may survive briefly while rc.d restarts."""
    for _ in range(100):
        if LINK_PIDFILE.is_file() and LINK_CONTROL.is_socket():
            pid = LINK_PIDFILE.read_text().strip()
            if pid and pid != previous:
                _check_link_node(cfg, account, node)
                return pid, _link_child(pid, account.pw_uid)
        time.sleep(0.1)
    raise AssertionError('Packaged link rc.d did not become ready')


def _exercise_link_restart(rc, cfg, account, node):
    """Check restart, stop even on failure and verify both replacement PIDs are gone."""
    try:
        command([rc, 'onestart'], timeout=15)
        pid, child = _wait_for_link(cfg, account, node)
        assert pid in command([rc, 'onestatus'])
        duplicate = subprocess.run(
            [rc, 'onestart'], env=ENV, capture_output=True, text=True, timeout=15
        )
        assert duplicate.returncode == 1 and pid in duplicate.stderr
        assert _wait_for_link(cfg, account, node) == (pid, child)
        command([rc, 'onerestart'], timeout=90)
        restarted, new_child = _wait_for_link(cfg, account, node, previous=pid)
        assert (restarted, new_child) != (pid, child)
    finally:
        command([rc, 'onestop'], timeout=70)
    assert not LINK_PIDFILE.exists() and not LINK_CONTROL.exists()
    for dead_pid in (restarted, new_child):
        assert (
            subprocess.run(['/bin/ps', '-p', dead_pid], env=ENV, capture_output=True).returncode
            != 0
        )
    _check_link_node(cfg, account, node)


def link_service_check():
    """Run the packaged rc.d in the disposable jail with synthetic keys."""
    import grp
    import link_transport

    account = pwd.getpwnam('liner_notes_link')
    group = grp.getgrnam('liner_notes_linkctl')
    assert account.pw_uid > 0 and account.pw_gid == group.gr_gid
    state = Path('/var/db/liner-notes-link')
    metadata = state.lstat()
    mode = stat.S_IMODE(metadata.st_mode)
    assert stat.S_ISDIR(metadata.st_mode) and (metadata.st_uid, metadata.st_gid, mode) == (
        account.pw_uid,
        group.gr_gid,
        0o700,
    ), f'Link state directory: uid={metadata.st_uid} gid={metadata.st_gid} mode={mode:04o}'
    rc = Path('/usr/local/etc/rc.d/liner_notes_link')
    vendor = Path('/usr/local/share/liner-notes/liner_notes_link.sample')
    assert rc.read_bytes() == vendor.read_bytes() and os.access(rc, os.X_OK)
    assert 'liner_notes_link_enable="NO"' in command([rc, 'rcvar']).splitlines()
    with tempfile.TemporaryDirectory(prefix='link-rc-', dir=state) as temp:
        directory = Path(temp)
        cfg, node = _write_link_config(directory, link_transport)
        for item in [directory, *directory.rglob('*')]:
            os.chown(item, account.pw_uid, group.gr_gid)
        command(['/usr/sbin/sysrc', f'liner_notes_link_config={cfg}'])
        command([LINK_WRAPPER, 'check', '--config', cfg], user=account)
        _exercise_link_restart(rc, cfg, account, node)


def _seed_station(binary, data):
    """Create the article and mail that must survive both upgrade and rollback."""
    (data / 'catalog.dat').write_text('1|0|all|member|Deployment acceptance\n')
    source = Server(
        binary,
        data / 'notes.dat',
        members=data / 'members.dat',
        catalog=data / 'catalog.dat',
        options=['--database-structured', str(data / 'liner.sqlite')],
    )
    try:
        client = Client(source.port)
        try:
            auth(client, 'deployprobe', True)
            post(client, 'retained article', 'package update article body')
            send(client, 'deployprobe', 'retained mail', 'package update mail body')
        finally:
            client.close()
    finally:
        source.close()


def _protected_files(paths):
    """Capture owner, mode and content for the same files at every checkpoint."""
    result = {}
    for path in paths:
        info = path.lstat()
        assert stat.S_ISREG(info.st_mode)
        result[str(path)] = (
            info.st_uid,
            info.st_gid,
            stat.S_IMODE(info.st_mode),
            hashlib.sha256(path.read_bytes()).hexdigest(),
        )
    return result


def _write_service_config(binary, data, port):
    """Use the same loopback rc.d configuration in all three package states."""
    asset = Path('/usr/local/share/liner-notes')
    config = Path('/ci/service.conf')
    values = {
        'enable': 'YES',
        'home': str(data),
        'data_dir': str(data),
        'program': binary,
        'run_user': 'liner_notes',
        'bind': '127.0.0.1',
        'port': str(port),
        'language': 'en',
        'menu_dir': str(asset / 'menus'),
        'help_dir': str(asset / 'help'),
        'banner': '',
        'sysinfo': '',
        'goodbye': '',
        'login_text_dir': str(asset),
        'database': str(data / 'liner.sqlite'),
        'database_mode': 'structured',
        'catalog': str(data / 'catalog.dat'),
        'pidfile': '/var/run/liner-ci.pid',
        'child_pidfile': '/var/run/liner-ci-child.pid',
        'log_dir': '/var/log/liner-notes',
        'logfile': '/var/log/liner-notes/acceptance.log',
    }
    doors = Path('/ci/doors.conf')
    write_door_fixture(doors)
    values['doors'] = str(doors)
    config.write_text(
        ''.join('liner_notes_' + k + '=' + shlex.quote(v) + '\n' for k, v in values.items())
    )
    return config


def _restore_profile(binary, data):
    """Describe the original data layout and the three checks run on its restored copy."""
    login = [
        {'expect': 'RTBBS-PROBE '},
        {'send': 'LOGIN deployprobe\n', 'expect': 'PASSWORD'},
        {'send': PASSWORD + '\n', 'expect': 'LOGGED IN deployprobe'},
    ]
    return {
        'run_user': 'liner_notes',
        'executable': binary,
        'data_root': str(data),
        'structured': True,
        'database': str(data / 'liner.sqlite'),
        'board': str(data / 'notes.dat'),
        'members': str(data / 'members.dat'),
        'catalog': str(data / 'catalog.dat'),
        'probes': {
            'login': {'exchanges': login},
            'article': {
                'exchanges': login + [{'send': 'READ 1\n', 'expect': 'package update article body'}]
            },
            'mail': {
                'exchanges': login
                + [{'send': 'MAIL READ 1\n', 'expect': 'package update mail body'}]
            },
        },
    }


def _verified_backup(binary, data):
    """Probe a second copy and reserve the untouched restored data for rollback."""
    backup = Path('/ci/pre-update.tar.gz')
    command(
        [
            sys.executable,
            ROOT / 'scripts/maintenance.py',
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
    restored = Path('/ci/restored')
    command(restore_command(backup, restored, '/usr/local/bin'))
    restore_tree = Path('/ci/restore-tree')
    restored_data = restore_tree / 'var/db/liner-notes'
    restored_data.parent.mkdir(parents=True)
    shutil.copytree(restored, restored_data)
    restore_profile = _restore_profile(binary, data)
    verify_application(restore_tree, restore_profile, trusted)
    return restored


class _Candidate(NamedTuple):
    """Keep the original artifact separate from a possible local pkg revision."""

    original: Path
    version: str
    metadata: dict
    revision_only: bool
    package: Path


def _prepare_candidate(pkg, manifest, previous_version):
    """Build the local repository and reject a plan that installs or removes packages."""
    candidate = Path('/ci/packages') / manifest['packages']['liner-notes']['filename']
    metadata = json.loads(command(['/usr/bin/tar', '-xOf', candidate, '+MANIFEST']))
    assert metadata['name'] == 'liner-notes' and metadata['origin'] == 'comms/liner-notes'
    # A same-version development candidate still exercises a genuine pkg
    # revision upgrade. Its payload and maintainer scripts stay unchanged.
    candidate_version = metadata['version']
    revision_only = candidate_version == previous_version
    repo = Path('/ci/repo')
    repo.mkdir()
    if revision_only:
        metadata['version'] += '_1'
        payload = Path('/ci/payload')
        payload.mkdir()
        command(['/usr/bin/tar', '-xf', candidate, '-C', payload, '--exclude', '+*'])
        manifest_path = Path('/ci/new-manifest.json')
        manifest_path.write_text(json.dumps(metadata))
        command([pkg, 'create', '-M', manifest_path, '-r', payload, '-o', repo])
    else:
        shutil.copy2(candidate, repo / candidate.name)
    package = next(repo.glob('*.pkg'))
    common = index_local_repository(pkg, repo, 'liner_notes_release')
    preview = command([*common, 'upgrade', '-n', '-U', '-r', 'liner_notes_release', 'liner-notes'])
    assert 'UPGRADED' in preview and 'INSTALLED' not in preview and 'REMOVED' not in preview
    return _Candidate(candidate, candidate_version, metadata, revision_only, package)


def _exercise_package_retry(package, verify_retained_state):
    for argv in package_commands(
        'freebsd15', {'liner-notes': {'filename': package.name}}, package.parent
    ):
        command(package_install_argv(argv))
        verify_retained_state()
        command(package_install_argv(argv))  # ordinary CD retry still tested


def _check_display_config(binary, display, display_local, account):
    command(
        [
            binary,
            '--check-display-resources',
            '--display-dir',
            display,
            '--display-local-dir',
            display_local,
            '--lang',
            'ja',
        ],
        user=account,
    )


def _check_installed_display(binary, display, display_local, data, account):
    command(
        [
            sys.executable,
            '-I',
            '-B',
            ROOT / 'tests/test_installed_display.py',
            binary,
            display,
            display_local,
            '--ja-mmm-fixture',
        ],
        env=dict(ENV, HOME=str(data), LINER_TEST_AUTH_TIMEOUT='30'),
        user=account,
        timeout=180,
    )


def _exercise_installed_link(account):
    # Real installed link service against two independent fixture BBSes.
    link_check = Path('/ci/link-check.py')
    link_check.write_text("""import sys, asyncio, tempfile, json
from pathlib import Path
sys.path[:0]=['/ci/source/tests','/ci/source']
import test_link_service as t
t.ROOT=Path('/usr/local/share/liner-notes')
with tempfile.TemporaryDirectory(prefix='jail-link-') as d:
    result=asyncio.run(t.exercise('/usr/local/sbin/liner-notes',Path(d)))
print(json.dumps(result))
""")
    link_check.chmod(0o644)
    link_output = command([sys.executable, '-I', link_check], user=account, timeout=300)
    return json.loads(link_output.splitlines()[-1])


def _readback_services(port, web_account):
    """Check Door return and Web readiness while readback holds the authenticated session."""

    def additional_checks(client):
        assert b'Back to BBS' in client.cmd('DOOR 1')
        web_check(port, web_account)

    readback(port, after=additional_checks)


def _check_services(config, port, account, web_account):
    """Stop after status failure and retry a failed stop before leaving this stage."""
    rc = '/usr/local/etc/rc.d/liner_notes'
    rc_env = dict(ENV, LINER_NOTES_RC_CONF=str(config))
    running = False

    try:
        command(['/bin/sh', rc, 'start'], env=rc_env)
        running = True
        command(['/bin/sh', rc, 'status'], env=rc_env)
        pid = Path('/var/run/liner-ci-child.pid').read_text().strip()
        assert int(command(['/bin/ps', '-o', 'uid=', '-p', pid])) == account.pw_uid

        try:
            _readback_services(port, web_account)
        finally:
            command(['/bin/sh', rc, 'stop'], env=rc_env)
            running = False
    finally:
        if running:
            command(['/bin/sh', rc, 'stop'], env=rc_env)


class _Template(NamedTuple):
    """State of the admitted template before seeding operator data."""

    inventory: list[str]
    repairs: list[str]
    account: pwd.struct_passwd
    web_account: pwd.struct_passwd
    accounts: dict[str, tuple[int, int, str]]
    modes: dict[str, str]


def _check_template(pkg, profile):
    before = command([pkg, 'query', '%n %v %o']).splitlines()
    assert (
        command([pkg, 'query', '%v %o', 'liner-notes'])
        == profile['old_version'] + ' comms/liner-notes'
    )
    public_directory_repairs = repair_legacy_sbin(Path('/'))
    account = pwd.getpwnam('liner_notes')
    web_account = pwd.getpwnam('liner_notes_web')
    assert account.pw_uid != 0 and web_account.pw_uid != 0 and account.pw_uid != web_account.pw_uid
    # Only the verified disposable template may contribute operator test data.
    for name in (*HOMES, '/var/db/liner-notes-link', '/var/log/liner-notes'):
        path = Path(name)
        if os.path.lexists(path):
            directory_info(path)
            assert all(stat.S_ISDIR(item.lstat().st_mode) for item in path.rglob('*')), name
    old_account_fields = {a.pw_name: (a.pw_uid, a.pw_gid, a.pw_dir) for a in (account, web_account)}
    original_modes = private_state(command, HOMES, seed_operator=True)
    return _Template(
        before, public_directory_repairs, account, web_account, old_account_fields, original_modes
    )


def _registration_stage(action, profile, account, stages):
    if profile['old_version'] != '0.77':
        return
    directory = Path('/ci/registration')
    if action == 'seed':
        verify_package(Path('/ci/old.pkg'), profile)
        directory.mkdir(mode=0o700)
        os.chown(directory, account.pw_uid, account.pw_gid)
    env = dict(ENV, HOME=str(directory), PYTHONUTF8='1', LINER_TEST_AUTH_TIMEOUT='30')
    stages.append(
        command(
            [sys.executable, '-I', '-B', ROOT / 'tests/test_installed_upgrade.py', action],
            env=env,
            user=account,
            timeout=240,
        )
    )


class _OperatorState(NamedTuple):
    """Capture the file and account checks shared by upgrade, retry and recovery."""

    protected: tuple[Path, ...]
    files: dict[str, tuple[int, int, int, str]]
    edits: tuple[Path, ...]
    display_overrides: tuple[Path, Path]
    display_local: Path
    display: Path
    accounts: dict[str, tuple[int, int, str]]

    def verify(self):
        assert _protected_files(self.protected) == self.files
        for name, fields in self.accounts.items():
            current = pwd.getpwnam(name)
            assert (current.pw_uid, current.pw_gid, current.pw_dir) == fields
        return private_state(command, HOMES)


def _seed_operator_state(data, template):
    account = template.account
    web_account = template.web_account
    for item in [data, *data.rglob('*')]:
        os.chown(item, account.pw_uid, account.pw_gid)
    marker = data / 'private-key-fixture'
    marker.write_text('synthetic fixture, not a real identity\n')
    custom = Path('/usr/local/etc/liner-notes/cd-custom.conf')
    custom.write_text('# operator configuration retained\n')
    banner = Path('/usr/local/share/liner-notes/banner.txt')
    banner.write_text('Operator banner retained\n')
    marker.chmod(0o600)
    web_marker = Path('/var/db/liner-notes-web/operator-fixture')
    web_marker.write_text('synthetic operator data\n')
    web_marker.chmod(0o600)
    os.chown(web_marker, web_account.pw_uid, web_account.pw_gid)

    # This explicit override predates the candidate install. It must still
    # be the same operator file when the old package is restored.
    display_local = custom.parent / 'display-local'
    prompt, menu = display_fixture(display_local)

    overrides = (prompt, menu)
    edits = (custom, banner, *overrides)
    protected = (marker, web_marker, *edits)
    return _OperatorState(
        protected,
        _protected_files(protected),
        edits,
        overrides,
        display_local,
        banner.parent / 'display',
        template.accounts,
    )


def _check_forced_reinstall(pkg, candidate, operator, binary, account):
    command(package_install_argv([pkg, 'add', '-f', candidate.package]))
    retained_modes = operator.verify()
    assert (
        command([pkg, 'query', '%v %o', 'liner-notes'])
        == candidate.metadata['version'] + ' comms/liner-notes'
    )
    check_payload(operator.display)
    _check_display_config(binary, operator.display, operator.display_local, account)
    return retained_modes


def _check_link_and_doors(account, binary):
    link_service_check()
    link_checks = _exercise_installed_link(account)
    # Trusted main only, within this existing disposable VNET jail.
    command([sys.executable, ROOT / 'tests/test_door_broker_linux.py', binary], timeout=180)
    command(
        [sys.executable, ROOT / 'tests/test_door_broker_linux.py', binary, '--dedicated'],
        timeout=90,
    )
    return link_checks


def _other_packages(inventory):
    return [entry for entry in inventory if not entry.startswith('liner-notes ')]


def _check_fresh_install(pkg, candidate, operator, inventory):
    """After rollback, check the original artifact even for a revision-only upgrade."""
    display_local = operator.display_local
    old_metadata = json.loads(command(['/usr/bin/tar', '-xOf', '/ci/old.pkg', '+MANIFEST']))
    samples = rollback_samples(
        old_metadata,
        candidate.metadata,
        lambda member: subprocess.check_output(
            ['/usr/bin/tar', '-xOf', str(candidate.original), member], env=ENV, timeout=60
        ),
    )
    edits = {str(path): operator.files[str(path)] for path in operator.edits}
    directories = package_directories(old_metadata, candidate.metadata)
    # Admit only the fixed fixture's parents. validate_retained_tree
    # still checks every entry, owner, mode, content and link count.
    directories.update(
        parent
        for path in operator.display_overrides
        for parent in path.parents
        if parent == display_local or display_local in parent.parents
    )
    fresh_modes = fresh_install(
        pkg,
        candidate.original,
        candidate.version,
        command,
        package_install_argv,
        edits,
        samples,
        directories,
    )
    check_payload(operator.display)
    assert sorted(command([pkg, 'query', '%n %v %o']).splitlines()) == sorted(
        _other_packages(inventory) + ['liner-notes ' + candidate.version + ' comms/liner-notes']
    )
    return fresh_modes


def _write_result(
    sha, profile, template, candidate, *, registration, link_checks, retained_modes, fresh_modes
):
    """Publish the existing evidence schema only once all package stages have succeeded."""
    Path('/ci/result.json').write_text(
        json.dumps(
            {
                'source_sha': sha,
                'full_service_update_verified': True,
                'backup_restore_verified': True,
                'registration': registration,
                'previous_package_sha256': profile['old_package_sha256'],
                'config_data_retained': True,
                'unrelated_services_untouched': True,
                'station_display': True,
                'display_override_retained': True,
                'standard_display_verified': True,
                'old_package_restoration_verified': True,
                'maintainer_scripts_executed': True,
                'account_ownership_verified': True,
                'web_installed_service_verified': True,
                'door_checks': {
                    'fixture': 'synthetic',
                    'broker': True,
                    'dedicated_route': True,
                },
                'link_checks': link_checks,
                'link_installed_daemon_verified': True,
                'link_rc_verified': True,
                'door_pty_verified': True,
                'fixture_public_directory_repairs': template.repairs,
                'old_fixture_home_modes_before_operator_setup': template.modes,
                'update_and_forced_reinstall_private_homes': retained_modes,
                'fresh_private_directory_modes': fresh_modes,
                'fresh_foreign_uid_traversal_denied': True,
                'revision_only_fixture': candidate.revision_only,
                'previous_version': profile['old_version'],
                'candidate_version': candidate.metadata['version'],
                'previous_source_sha': profile['old_release_source_sha'],
            },
            indent=2,
        )
        + '\n'
    )


def main():
    global PHASE
    assert os.geteuid() == 0 and sys.platform.startswith('freebsd')
    assert command(['/sbin/sysctl', '-n', 'security.jail.jailed']) == '1'
    assert command(['/bin/hostname']) == 'liner-ci.invalid'
    assert Path(__file__).resolve() == ROOT / 'ci/freebsd_upgrade_jail.py'
    sha = sys.argv[1]
    manifest = json.loads(Path('/ci/packages/RELEASE-MANIFEST.json').read_text())
    assert manifest['source_sha'] == sha
    profile = json.loads(Path('/ci/template.json').read_text())
    pkg = '/usr/local/sbin/pkg'
    template = _check_template(pkg, profile)
    account = template.account
    binary = '/usr/local/sbin/liner-notes'
    data = Path('/var/db/liner-notes')
    # Keep the separate approval stations outside the service home. Old pkg
    # templates still perform their existing checks without claiming this one.
    stages = []

    PHASE = 'seed-data'
    _registration_stage('seed', profile, account, stages)
    _seed_station(binary, data)
    operator = _seed_operator_state(data, template)
    port = free_port()
    config = _write_service_config(binary, data, port)

    PHASE = 'old-services'
    _check_services(config, port, account, template.web_account)
    PHASE = 'backup-restore'
    restored = _verified_backup(binary, data)

    PHASE = 'package-update'
    candidate = _prepare_candidate(pkg, manifest, profile['old_version'])
    _exercise_package_retry(candidate.package, operator.verify)
    check_payload(operator.display)
    PHASE = 'forced-reinstall'
    retained_modes = _check_forced_reinstall(pkg, candidate, operator, binary, account)

    PHASE = 'new-services'
    _registration_stage('upgrade', profile, account, stages)
    _check_installed_display(binary, operator.display, operator.display_local, data, account)
    _check_services(config, port, account, template.web_account)
    PHASE = 'link'
    link_checks = _check_link_and_doors(account, binary)

    # Recover the stopped database before starting the original binary again.
    PHASE = 'old-recovery'
    shutil.move(data, '/ci/new-data-retained')
    shutil.copytree(restored, data)
    # Logical backup carries file contents. Preserve the administrator's
    # secret owner separately; never hand the root-owned fixture to the BBS.
    restore_fixture_ownership(data, (account.pw_uid, account.pw_gid), operator.files)
    restore_old_package(pkg, candidate.metadata['version'], profile['old_version'])
    assert command([pkg, 'query', '%v', 'liner-notes']) == profile['old_version']
    _check_services(config, port, account, template.web_account)
    operator.verify()
    _registration_stage('rollback', profile, account, stages)
    registration = (
        registration_evidence('\n'.join(stages)) if profile['old_version'] == '0.77' else None
    )
    PHASE = 'final-inventory'
    after = command([pkg, 'query', '%n %v %o']).splitlines()
    assert sorted(_other_packages(template.inventory)) == sorted(_other_packages(after))

    PHASE = 'fresh-install'
    fresh_modes = _check_fresh_install(pkg, candidate, operator, template.inventory)
    _write_result(
        sha,
        profile,
        template,
        candidate,
        registration=registration,
        link_checks=link_checks,
        retained_modes=retained_modes,
        fresh_modes=fresh_modes,
    )


def _wait_for_web(port):
    """Retry I/O errors while the installed service starts. Reject wrong content immediately."""
    url = f'http://127.0.0.1:{port}/notes/api/messages?lang=en'
    attempts = 50
    for attempt in range(attempts):
        try:
            with urllib.request.urlopen(url, timeout=1) as response:
                assert json.load(response)['name'] == 'Liner notes'
            return
        except OSError:
            if attempt + 1 == attempts:
                raise
            time.sleep(0.1)


def web_check(bbs_port, account):
    with tempfile.TemporaryDirectory(prefix='jail-web-') as temporary:
        base = Path(temporary)
        base.chmod(0o755)
        spool = base / 'spool'
        spool.mkdir()
        os.chown(spool, account.pw_uid, account.pw_gid)
        port = free_port()
        config = base / 'web.toml'
        config.write_text(f'''[web]
listen="127.0.0.1"
port={port}
origin="http://127.0.0.1:{port}"
secure_cookies=false
spool="{spool}"
messages="/usr/local/etc/liner-notes/web/messages"
templates="/usr/local/etc/liner-notes/web/templates"
[bbs]
host="127.0.0.1"
port={bbs_port}
telnet=true
''')
        config.chmod(0o644)
        conf = base / 'rc.conf'
        conf.write_text(
            'liner_notes_web_enable=YES\nliner_notes_web_user=liner_notes_web\n'
            f'liner_notes_web_config={config}\nliner_notes_web_pidfile={base}/web.pid\nliner_notes_web_log={base}/web.log\n'
        )
        rc_env = dict(ENV, LINER_NOTES_WEB_RC_CONF=str(conf))
        rc = '/usr/local/etc/rc.d/liner_notes_web'
        try:
            command(['/bin/sh', rc, 'start'], env=rc_env)
            command(['/bin/sh', rc, 'status'], env=rc_env)
            _wait_for_web(port)
        finally:
            command(['/bin/sh', rc, 'stop'], env=rc_env)


if __name__ == '__main__':
    try:
        main()
    except Exception as error:
        # Root consumes only an allowlisted phase/type; private trace stays in jail.
        Path('/ci/failure.json').write_text(
            json.dumps({'phase': PHASE, 'type': type(error).__name__})
        )
        raise
