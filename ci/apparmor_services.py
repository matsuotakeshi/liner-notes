#!/usr/bin/python3
"""Debian 13 isolated service acceptance for an exact, reviewed main checkout."""

import argparse
import asyncio
import hashlib
import json
import os
from pathlib import Path
import re
import secrets
import shutil
import signal
import socket
import stat
import subprocess
import sys
import tempfile
import time
from types import SimpleNamespace

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT), str(ROOT / 'tests'), str(ROOT / 'scripts')]
from ci import apparmor_root as aa
from ci.apparmor_workloads import (
    area_probe,
    maintenance_probe,
    resume_probe,
    verify_restored,
    web_write_probe,
)
from ci.selinux_native import (
    bbs_probe,
    core_arguments,
    link_probe,
    transfer_probe,
    copy_public_code,
)
from ci.selinux_ssh import probe as ssh_probe

PROFILES = ROOT / 'linux/apparmor'
STACKED_ROLES = {
    'liner-notes-transfer': 'liner-notes',
    'liner-notes-door': 'liner-notes-door-launcher',
}
STACK_TARGET = re.compile(r'-> (liner-notes[a-z-]*)//&(liner-notes[a-z-]*)')
DOOR = r"""
#define _DEFAULT_SOURCE
#include <fcntl.h>
#include <stdio.h>
#include <termios.h>
#include <unistd.h>
#include <sys/ioctl.h>

int main(void) {
    struct termios settings;
    if (tcgetattr(0, &settings)) return 1;
    cfmakeraw(&settings);
    if (tcsetattr(0, TCSANOW, &settings)) return 2;
    printf("DOOR %ld %ld\r\nKEY> ", (long)getpid(), (long)getuid());
    fflush(stdout);
    for (;;) {
        char key;
        if (read(0, &key, 1) != 1 || key == 'q') return 0;
        if (key == 's') {
            struct winsize size = {0};
            if (ioctl(0, TIOCGWINSZ, &size)) return 3;
            printf("SIZE %u %u\r\nKEY> ", size.ws_col, size.ws_row);
        } else if (key == 'w') {
            int fd = open("save.txt", O_WRONLY | O_CREAT | O_TRUNC, 0600);
            if (fd < 0 || write(fd, "fixture", 7) != 7 || close(fd)) return 4;
            printf("SAVED\r\nKEY> ");
        }
        fflush(stdout);
    }
}
"""


def command(*args, timeout=45):
    result = subprocess.run(
        [str(arg) for arg in args], capture_output=True, text=True, timeout=timeout
    )
    if result.returncode:
        raise RuntimeError(f'{args[0]} failed ({result.returncode}): {result.stderr[-2500:]}')
    return result.stdout


def unused_slot_ids():
    import grp
    import pwd
    from door_isolation import processes

    reserved = {p.pw_uid for p in pwd.getpwall()} | {g.gr_gid for g in grp.getgrall()}
    ids = []
    for uid in range(62000, 63000):
        if uid not in reserved and not processes(uid):
            ids.append(uid)
            if len(ids) == 2:
                return ids
    raise RuntimeError('No unused test-only numeric identities')


def _relocate_service_paths(policy, root):
    policy = re.sub(
        r'(?m)^  owner link subset [^\n]+',
        lambda m: (
            m[0]
            .replace('/var/lib/liner-notes/', root.as_posix() + '/var/lib/liner-notes/')
            .replace('/var/backups/liner-notes/', root.as_posix() + '/var/backups/liner-notes/')
        ),
        policy,
    )
    policy = policy.replace('  /var/backups/liner-notes/', f'  {root}/var/backups/liner-notes/')
    return re.sub(
        r'(?m)^(  (?:audit deny )?)(/usr/(?:share/liner-notes|'
        r'libexec/liner-notes|sbin/liner-notes|bin/liner-notes|\{,local/\}bin/\{lrz)[^ ]*)',
        lambda m: m[1] + root.as_posix() + m[2],
        policy,
    )


def _fixture_rules(root, venv, fixture_stack, *, include_area):
    # The link comparison uses the same fixture dependency wheel set in both
    # implementations. No persistent Python profile is installed or modified.
    door_rules = (PROFILES / 'examples/door-launcher.local').read_text().splitlines()
    additions = {
        'liner-notes': (
            f'{root}/run/liner-notes-door-isolation/control.sock rw,',
            f'{root}/usr/libexec/liner-notes/doors/example r,',
            f'{root}/var/lib/liner-notes-door-slots/example/ r,',
        ),
        'liner-notes-link': (
            f'{root}/usr/bin/ r,',
            f'{venv}/lib/python3.*/site-packages/{{,**}} mr,',
        ),
        'liner-notes-web': (
            f'{root}/usr/share/liner-notes/ r,',
            f'{venv}/lib/python3.*/site-packages/{{,**}} mr,',
        ),
        'liner-notes-admin': (
            f'{root}/usr/share/liner-notes/scripts/ r,',
            f'{root}/usr/bin/ r,',
            f'{root}/usr/sbin/liner-notes ix,',
        ),
        'liner-notes-door-launcher': tuple(
            STACK_TARGET.sub(
                fixture_stack,
                re.sub(
                    r'^(owner )?/', lambda m: (m[1] or '') + root.as_posix() + '/', line.strip()
                ),
            )
            for line in door_rules
            if line.startswith('  ')
        ),
    }
    if include_area:
        game = f'{root}/usr/libexec/liner-notes/doors'
        ipc = f'{root}/run/area/area.sock'
        additions['liner-notes-door'] = (
            f'{game}/areapc88lobby rix,',
            f'{ipc} rw,',
            'network unix stream,',
        )
        additions['liner-notes-door-launcher'] += (f'{game}/areapc88lobby rix,', f'{ipc} rw,')
    return additions


def _area_consumer_profile(root, consumer):
    return f'''
profile {consumer} {{
  include <abstractions/base>
  {root}/usr/bin/areapc88d mr,
  {root}/var/lib/area/{{,**}} rwk,
  {root}/run/area/{{,area.sock}} rw,
  {root}/run/liner-notes-door-broker/broker.sock rw,
  network unix stream,
  deny network inet,
  deny network inet6,
  signal (receive) peer=unconfined,
}}
'''


def policy_text(paths, names, root, venv):
    """Keep the shipped allowlists. Relocate paths into the private staging tree."""

    def fixture_stack(match):
        parent, child = match.groups()
        return '-> ' + names[parent] + '//&' + names[child]

    policy = aa.assemble(
        [STACK_TARGET.sub(fixture_stack, p.read_text()) for p in paths],
        names,
        root,
        root / 'fixture-unused',
    )
    policy = _relocate_service_paths(policy, root)
    include_area = 'area-consumer' in names
    additions = _fixture_rules(root, venv, fixture_stack, include_area=include_area)
    if include_area:
        policy += _area_consumer_profile(root, names['area-consumer'])
    for key, rules in additions.items():
        opening = rf'(?m)^profile {names[key]}[^\n]*\{{\n'
        policy = re.sub(opening, lambda m: m[0] + ''.join(f'  {rule}\n' for rule in rules), policy)
    return policy


class Services:
    def __init__(self, path, venv, area=None):
        self.path, self.venv = path, venv
        self.path.chmod(0o711)
        self.tag = 'ln-aa-services-' + secrets.token_hex(5)
        self.names = {name: self.tag + '-' + name for name in aa.CASES}
        self.area = area
        if area:
            self.names['area-consumer'] = self.tag + '-area-consumer'
        self.users = {}
        self.units, self.results = [], []
        self.active = False
        self.policy = path / 'policy'
        self.start_time = int(time.time())

    def setup_accounts(self):
        import pwd

        # Keep a separate dynamic identity assigned for the lifetime of the
        # fixture. Its application unit uses the same name without writing
        # passwd/group. The Door slot must have no process before launch.
        roles = ('bbs', 'link', 'broker', 'web') + (('game',) if self.area else ())
        for role in roles:
            unit = f'{self.tag}-uid-{role}.service'
            user = 'aa-' + self.tag.rsplit('-', 1)[1] + '-' + role
            self.units.append(unit)
            command(
                'systemd-run',
                '--quiet',
                '--service-type=exec',
                '--unit=' + unit,
                '--property=User=' + user,
                '--property=DynamicUser=yes',
                '--property=RuntimeMaxSec=600',
                '--',
                '/usr/bin/sleep',
                '600',
            )
            account = pwd.getpwnam(user)
            if not (61184 <= account.pw_uid <= 65519 and account.pw_gid == account.pw_uid):
                raise RuntimeError('Unexpected UID/GID assigned by systemd')
            self.users[account.pw_uid] = user
            setattr(self, role, account.pw_uid)
        if len(self.users) != len(roles):
            raise RuntimeError('Fixture service accounts overlap')
        self.account = SimpleNamespace(pw_uid=self.link, pw_gid=self.link)
        self.door, self.consumer = unused_slot_ids()

    def layout(self, relative, mode=0o755, owner=0):
        path = self.path / relative
        path.mkdir(parents=True, exist_ok=True)
        path.chmod(mode)
        os.chown(path, owner, owner)
        return path

    def file(self, relative, content, mode=0o644, owner=0):
        path = self.path / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(content, encoding='utf8')
        path.chmod(mode)
        os.chown(path, owner, owner)
        return path

    def directory(self, name, _kind):
        if name == 'link':
            return self.layout('var/lib/liner-notes-link', 0o700, self.link)
        if name == 'peer':
            return self.layout('peer', 0o700)
        raise ValueError('Unexpected shared fixture directory')

    def text(self, name, text, _kind, executable=False):
        paths = {
            'peer.crt': 'etc/liner-notes/link-peers/peer.crt',
            'link.toml': 'etc/liner-notes/link.toml',
            'link-entry': 'usr/bin/liner-notes-link',
        }
        return self.file(paths[name], text, 0o755 if executable else 0o644)

    def label(self, *_args):
        # Shared link fixture calls this hook for SELinux. AppArmor paths are
        # assigned by the layout and verified by the confined process label.
        return None

    def port(self, _kind=''):
        with socket.socket() as stream:
            stream.bind(('127.0.0.1', 0))
            return stream.getsockname()[1]

    def compiled_policy(self):
        abstractions = self.layout('abstractions')
        shutil.copyfile(
            PROFILES / 'abstractions/liner-notes-python', abstractions / 'liner-notes-python'
        )
        self.policy.write_text(
            policy_text(sorted((PROFILES / 'profiles').iterdir()), self.names, self.path, self.venv)
        )
        self.parser = ('/usr/sbin/apparmor_parser', '-K', '-I', self.path, '-I', '/etc/apparmor.d')
        command(*self.parser, '-Q', self.policy)
        if any(name in (aa.SECURITY / 'profiles').read_text() for name in self.names.values()):
            raise RuntimeError('A fixture profile name is already in use')
        self.active = True
        command(*self.parser, '-a', self.policy)

    def check_label(self, pid, role):
        label = Path(f'/proc/{pid}/attr/apparmor/current').read_text().strip('\0\n')
        actual, _, mode = label.partition(' ')
        expected = {self.names[role]}
        if role in STACKED_ROLES:
            expected.add(self.names[STACKED_ROLES[role]])
        if mode != '(enforce)' or set(actual.split('//&')) != expected:
            raise AssertionError(f'{role} expected Enforce on {expected}, found {label!r}')
        status = Path(f'/proc/{pid}/status').read_text()
        if not re.search(r'^NoNewPrivs:\s+1$', status, re.M):
            raise AssertionError(f'{role} is missing NoNewPrivileges')
        print(f'PASS {role}: {label}, NoNewPrivs=1', flush=True)

    def start(
        self,
        name,
        executable,
        arguments,
        directory,
        _domain,
        *,
        role='liner-notes-link',
        uid=None,
        internet=True,
        remain=False,
    ):
        unit = self.tag + '-' + name + '.service'
        self.units.append(unit)
        account = self.link if uid is None else uid
        options = [
            f'WorkingDirectory={directory}',
            'NoNewPrivileges=yes',
            'ProtectHome=yes',
            'ProtectSystem=strict',
            'PrivateTmp=yes',
            f'ReadWritePaths={self.path}',
            'RuntimeMaxSec=600',
            'AssertSecurity=apparmor',
            f'AppArmorProfile={self.names[role]}',
        ]
        if not internet:
            options += ['RestrictAddressFamilies=AF_UNIX']
        if account:
            options += ['User=' + self.users[account], 'DynamicUser=yes']
        if remain:
            options += ['RemainAfterExit=yes']
        if role == 'liner-notes-door-launcher':
            options += [
                'KillMode=process',
                'SendSIGKILL=no',
                'TimeoutStopSec=20',
                'CapabilityBoundingSet=CAP_SETUID CAP_SETGID CAP_KILL CAP_CHOWN CAP_DAC_OVERRIDE CAP_FOWNER',
            ]
        environment = ['--setenv=LINER_DOOR_DIAGNOSTICS=1']
        if role in ('liner-notes-link', 'liner-notes-web'):
            packages = (
                self.venv
                / 'lib'
                / f'python{sys.version_info.major}.{sys.version_info.minor}'
                / 'site-packages'
            )
            environment.append('--setenv=PYTHONPATH=' + str(packages))
        command(
            'systemd-run',
            '--quiet',
            '--service-type=exec',
            '--unit=' + unit,
            *(f'--property={p}' for p in options),
            *environment,
            '--',
            executable,
            *arguments,
        )
        pid = int(command('systemctl', 'show', unit, '-p', 'MainPID', '--value'))
        if pid <= 0:
            raise RuntimeError(f'{unit} exited before its profile could be checked')
        self.check_label(pid, role)
        return unit

    def stop(self, unit):
        command('systemctl', 'stop', unit)

    def ready(self, port):
        for _ in range(50):
            try:
                with socket.create_connection(('127.0.0.1', port), timeout=0.2):
                    return
            except OSError:
                time.sleep(0.1)
        raise RuntimeError('Fixture listener never became ready')

    def close(self):
        for unit in reversed(self.units):
            subprocess.run(['systemctl', 'stop', unit], capture_output=True, timeout=30)
            subprocess.run(['systemctl', 'reset-failed', unit], capture_output=True, timeout=10)
        labels = set(self.names.values())
        for child, parent in STACKED_ROLES.items():
            labels.update(
                {
                    self.names[child] + '//&' + self.names[parent],
                    self.names[parent] + '//&' + self.names[child],
                }
            )
        aa.ensure_no_processes(labels)
        if self.active and any(
            name in (aa.SECURITY / 'profiles').read_text() for name in self.names.values()
        ):
            command(*self.parser, '-R', self.policy)

    def diagnostics(self):
        lines = command(
            'journalctl', '-k', f'--since=@{self.start_time}', '-o', 'cat', '--no-pager'
        ).splitlines()
        for line in lines:
            if f'profile="{self.tag}-' in line and 'apparmor="DENIED"' in line:
                print(line, flush=True)
        for unit in self.units:
            print(command('journalctl', '--no-pager', '-u', unit, '-n', '12'), flush=True)


def copy(source, target):
    target.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(source, target)
    target.chmod(0o755)
    return target


def key_setup(fixture):
    key = fixture.path / 'etc/liner-notes/ssh_host_ed25519_key'
    client = fixture.path / 'client-key'
    key.parent.mkdir(parents=True, exist_ok=True)
    for path in (key, client):
        command('ssh-keygen', '-q', '-t', 'ed25519', '-N', '', '-f', path)
    os.chown(key, fixture.bbs, fixture.bbs)
    import base64

    value = hashlib.sha256(
        base64.b64decode((fixture.path / 'client-key.pub').read_text().split()[1])
    ).hexdigest()
    members = fixture.file('etc/liner-notes/ssh-member-keys.conf', '1 ' + value + '\n')
    return key, client, members


def _build_fixture_door(fixture):
    root = fixture.path
    exe = root / 'usr/libexec/liner-notes/doors/example'
    exe.parent.mkdir(parents=True)
    source = fixture.file('door-probe.c', DOOR)
    if fixture.area:
        lobby = copy(fixture.area / 'areapc88lobby', exe.parent / 'areapc88lobby')
        ipc = root / 'run/area/area.sock'
        source.write_text(
            '#include <unistd.h>\nint main(void) {\n'
            f'  char *argv[] = {{ {json.dumps(str(lobby))}, "--door-env", "--broker-door", '
            f'"--socket", {json.dumps(str(ipc))}, "--broker-server-uid", "{fixture.game}", 0 }};\n'
            '  execv(argv[0], argv);\n  return 126;\n}\n'
        )
    command('clang', '-Wall', '-Wextra', '-Werror', source, '-o', exe)
    return exe


def _door_broker_settings(fixture, broker_socket):
    consumer = fixture.game if fixture.area else fixture.consumer
    return dict(
        bbs='aa-fixture',
        bbs_uid=fixture.bbs,
        broker_uid=fixture.broker,
        socket=str(broker_socket),
        socket_gid=fixture.broker,
        door_uids=[fixture.door],
        consumers={str(consumer): [1]},
    )


def _door_launch_settings(fixture, *, endpoint, broker_conf, state, exe, slot):
    return dict(
        bbs_uid=fixture.bbs,
        socket=str(endpoint),
        socket_gid=fixture.bbs,
        broker_config=str(broker_conf),
        state_dir=str(state),
        slots=[
            dict(
                door=1,
                node=1,
                uid=fixture.door,
                gid=fixture.door,
                exe=str(exe),
                cwd=str(slot),
                level=0,
                seconds=30,
                drop=False,
                auth=bool(fixture.area),
            )
        ],
    )


def door_setup(fixture):
    root = fixture.path
    slot = fixture.layout('var/lib/liner-notes-door-slots/example', 0o700, fixture.door)
    state = fixture.layout('var/lib/liner-notes-door-isolation', 0o711)
    socket_dir = fixture.layout('run/liner-notes-door-isolation')
    broker_dir = fixture.layout('run/liner-notes-door-broker', 0o755, fixture.broker)
    endpoint = socket_dir / 'control.sock'
    exe = _build_fixture_door(fixture)
    # chdir/stat by the BBS must succeed without access to the slot's contents.
    slot.chmod(0o711)
    broker_socket = broker_dir / 'broker.sock'
    broker_conf = fixture.file(
        'etc/liner-notes/door-broker.json',
        json.dumps(_door_broker_settings(fixture, broker_socket)),
    )
    launch = _door_launch_settings(
        fixture, endpoint=endpoint, broker_conf=broker_conf, state=state, exe=exe, slot=slot
    )
    launch_conf = fixture.file('etc/liner-notes/door-isolation.json', json.dumps(launch), 0o600)
    catalog = fixture.file('etc/liner-notes/doors.conf', f'1|0|30|{exe}|{slot}|Fixture Door\n')
    for executable, script, config, role, uid in (
        ('door-broker', 'door_broker.py', broker_conf, 'liner-notes-door-broker', fixture.broker),
        ('door-isolation', 'door_isolation.py', launch_conf, 'liner-notes-door-launcher', 0),
    ):
        entry = fixture.file(
            'usr/libexec/liner-notes/' + executable,
            f'#!/bin/sh\nexec /usr/bin/python3 -E -s -B "{root}/usr/share/liner-notes/scripts/{script}" "$@"\n',
            0o755,
        )
        fixture.start(
            executable,
            entry,
            ['--config', str(config)],
            root,
            '',
            role=role,
            uid=uid,
            internet=False,
        )
    for path in (endpoint, broker_socket):
        for _ in range(50):
            if path.is_socket():
                break
            time.sleep(0.1)
        else:
            raise RuntimeError('Fixture Door service did not publish its socket')
    if fixture.area:
        info = broker_socket.lstat()
        if (
            not stat.S_ISSOCK(info.st_mode)
            or info.st_uid != fixture.broker
            or stat.S_IMODE(info.st_mode) != 0o660
        ):
            raise RuntimeError('Unexpected fixture Broker socket')
        # Keep mode 0660 and assign its group before the consumer starts.
        # systemd cannot resolve another transient service's DynamicUser group.
        os.chown(broker_socket, -1, fixture.game, follow_symlinks=False)
    return endpoint, catalog, slot


def exercise_door(fixture, port, slot):
    from test_door_resize import gone
    from test_telnet import Client

    c = Client(port)
    operation = 'login'
    try:
        c.until()
        time.sleep(1.1)
        c.cmd('LOGIN alice', b'> ')
        c.cmd('selinux-only-fixture-password')
        operation = 'open game menu'
        assert b'Fixture Door' in c.cmd('GAME', b'0:main] > ')
        operation = 'start game'
        text = c.cmd('1', b'KEY> ')
        match = re.search(rb'DOOR (\d+) (\d+)', text)
        assert match and int(match[2]) == fixture.door, text
        pid = int(match[1])
        fixture.check_label(pid, 'liner-notes-door')
        operation = 'resize'
        c.send(bytes([255, 250, 31, 0, 100, 0, 30, 255, 240]))
        for _ in range(20):
            c.send(b's')
            if b'SIZE 100 30' in c.until(b'KEY> '):
                break
            time.sleep(0.05)
        else:
            raise AssertionError('Door did not receive the resized terminal')
        operation = 'save and return'
        c.send(b'w')
        assert b'SAVED' in c.until(b'KEY> ')
        c.send(b'q')
        assert b'Back to BBS' in c.until(b'0:main] > ')
        gone(pid)
        assert (slot / 'save.txt').read_bytes() == b'fixture'
        operation = 'reopen game'
        text = c.cmd('1', b'KEY> ')
        match = re.search(rb'DOOR (\d+) (\d+)', text)
        assert match and int(match[2]) == fixture.door, text
        pid = int(match[1])
        fixture.check_label(pid, 'liner-notes-door')
        c.close()
        gone(pid)
    except TimeoutError as error:
        raise AssertionError(f'Door timed out during {operation}: {c.buf[-400:]!r}') from error
    finally:
        c.close()


def _database_arguments(core, port):
    return [
        '--database-structured',
        str(core / 'liner.sqlite'),
        str(port),
        str(core / 'notes.dat'),
        str(core / 'members.dat'),
    ]


def _verify_backup(fixture, live, executable, listener, core, port):
    fixture.stop(live)
    restored = maintenance_probe(fixture, ROOT, core, copy)
    restored_args = [
        *listener,
        '--vault-dir',
        str(restored / 'vault'),
        *_database_arguments(restored, port),
    ]
    unit = fixture.start(
        'restored', executable, restored_args, restored, '', role='liner-notes', uid=fixture.bbs
    )
    fixture.ready(port)
    asyncio.run(verify_restored(port, getattr(fixture, 'web_article', None)))
    fixture.stop(unit)


def _run_exercises(fixture, exercises):
    for name, exercise in exercises.items():
        try:
            exercise()
        except Exception as error:
            fixture.results.append({'service': name, 'success': False, 'error': repr(error)})
        else:
            fixture.results.append({'service': name, 'success': True})


def _transfer_exercises(fixture, core, scripts, receiver, sender, port):
    root = fixture.path
    spool = fixture.layout('var/lib/liner-notes/spool', 0o700, fixture.bbs)
    marker = spool / 'mac-probe'
    lrz = copy(receiver, root / 'usr/bin/lrz')
    lsz = copy(sender, root / 'usr/bin/lsz')
    receipt = core / 'lrz-resume.json'
    command(sys.executable, ROOT / 'ports/test-resume.py', lrz, lsz, '--receipt', receipt)
    os.chown(receipt, fixture.bbs, fixture.bbs)
    transfer = fixture.file(
        'usr/bin/liner-notes-zmodem',
        '#!/bin/sh\n'
        f'export LINER_NOTES_RESUME_RECEIPT="{receipt}"\n'
        f'printf "%s" "$$" > "{marker}"\n'
        f'exec /usr/bin/python3 -B "{scripts}/zmodem_host.py" --receiver "{lrz}" --sender "{lsz}" --spool-root "{spool}" --timeout 3 -- "$@"\n',
        0o755,
    )
    exercises = {
        'transfer': lambda: transfer_probe(
            fixture,
            port,
            marker,
            (lrz, lsz),
            observe=lambda pid: fixture.check_label(pid, 'liner-notes-transfer'),
        ),
        'transfer-resume': lambda: resume_probe(fixture, port, spool, marker, lsz),
    }
    return transfer, exercises


def _door_exercises(fixture, port, args):
    door_checks = {}
    try:
        endpoint, catalog, slot = door_setup(fixture)
        args = ['--doors', str(catalog), '--door-isolation-socket', str(endpoint), *args]
        door_checks['area-broker' if fixture.area else 'door'] = (
            (lambda: area_probe(fixture, port, copy))
            if fixture.area
            else (lambda: exercise_door(fixture, port, slot))
        )
    except Exception as error:
        fixture.results.append(
            {
                'service': 'area-broker' if fixture.area else 'door',
                'success': False,
                'error': str(error),
            }
        )
    return args, door_checks


def acceptance(fixture, binary, receiver, sender):
    root = fixture.path
    scripts = fixture.layout('usr/share/liner-notes/scripts')
    for item in (ROOT / 'scripts').glob('*.py'):
        shutil.copyfile(item, scripts / item.name)
        (scripts / item.name).chmod(0o644)
    shutil.copyfile(ROOT / 'webui/bbs_transport.py', scripts / 'bbs_transport.py')
    executable = copy(binary, root / 'usr/sbin/liner-notes')
    core = fixture.layout('var/lib/liner-notes', 0o700, fixture.bbs)
    display = scripts.parent / 'display'
    copy_public_code(ROOT / 'resources/default', display)
    listener = [
        '--bind',
        '127.0.0.1',
        '--telnet',
        '--menu',
        '--lang',
        'en',
        '--display-dir',
        str(display),
    ]
    key, client, members = key_setup(fixture)
    ssh_port, port = fixture.port(), fixture.port()
    vault = core / 'vault'
    command(ROOT / 'vaultctl', 'init', vault)
    for entry in [vault, *vault.rglob('*')]:
        os.chown(entry, fixture.bbs, fixture.bbs)
    transfer, transfer_checks = _transfer_exercises(fixture, core, scripts, receiver, sender, port)
    allow = fixture.file('etc/liner-notes/link-accounts.conf', '1 3\n')
    args = [
        *listener,
        '--ssh-bind',
        '127.0.0.1',
        '--ssh-port',
        str(ssh_port),
        '--ssh-host-key',
        str(key),
        '--ssh-member-keys',
        str(members),
        '--link-accounts',
        str(allow),
        '--vault-dir',
        str(vault),
        '--zmodem-helper',
        str(transfer),
        *_database_arguments(core, port),
    ]
    args, door_checks = _door_exercises(fixture, port, args)

    def start_db(name, arguments):
        unit = fixture.start(
            name, executable, arguments, core, '', role='liner-notes', uid=fixture.bbs
        )
        fixture.ready(port)
        return unit

    unit = start_db('bootstrap', core_arguments(args, bootstrap=True))
    asyncio.run(bbs_probe(port, True))
    fixture.stop(unit)
    live = start_db('bbs', args)
    asyncio.run(bbs_probe(port, False))
    exercises = {
        **transfer_checks,
        **door_checks,
        'ssh': lambda: ssh_probe(ssh_port, key, client),
        'link': lambda: asyncio.run(
            link_probe(fixture, port, password_name='bbs-password', script_directory=scripts)
        ),
        'web-write': lambda: asyncio.run(web_write_probe(fixture, port, ROOT)),
        'backup-restore': lambda: _verify_backup(fixture, live, executable, listener, core, port),
    }
    _run_exercises(fixture, exercises)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('sha')
    parser.add_argument('receiver', type=Path)
    parser.add_argument('sender', type=Path)
    parser.add_argument('--area-bin-dir', type=Path)
    args = parser.parse_args()
    release = Path('/etc/os-release').read_text()
    if (
        os.geteuid()
        or not re.fullmatch('[0-9a-f]{40}', args.sha)
        or '10.0.0.59' not in command('hostname', '-I').split()
        or not re.search(r'^ID=debian$', release, re.M)
        or not re.search(r'^VERSION_ID="?13"?$', release, re.M)
        or Path('/sys/module/apparmor/parameters/enabled').read_text().strip() != 'Y'
        or args.sha != aa.head()
    ):
        raise ValueError(
            'The designated Enforce Debian host and reviewed current main are required'
        )
    for path in (ROOT, *ROOT.parents):
        info = path.lstat()
        if info.st_uid != 0 or info.st_mode & 0o022 or path.is_symlink():
            raise ValueError('Use a root-owned reviewed checkout')
    if not all((ROOT / name).is_file() for name in ('runtime', 'vaultctl', 'dbconvert')):
        raise ValueError(
            'Build runtime with libssh, vaultctl and dbconvert from the reviewed source'
        )
    os.umask(0o022)
    import fcntl

    aa.trusted_base()

    def stop(signum, _frame):
        raise SystemExit(128 + signum)

    signal.signal(signal.SIGTERM, stop)
    with (aa.BASE / 'lock').open('a') as lock:
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        fixture = Services(
            Path(tempfile.mkdtemp(prefix='svc-', dir=aa.BASE)), Path(sys.prefix), args.area_bin_dir
        )
        try:
            fixture.compiled_policy()
            fixture.setup_accounts()
            acceptance(fixture, ROOT / 'runtime', args.receiver, args.sender)
        finally:
            try:
                fixture.diagnostics()
            finally:
                fixture.close()
        print(
            json.dumps(
                {'source_sha': args.sha, 'fixture': str(fixture.path), 'services': fixture.results}
            ),
            flush=True,
        )
        expected = {
            'ssh',
            'transfer',
            'transfer-resume',
            'link',
            'web-write',
            'backup-restore',
            'area-broker' if args.area_bin_dir else 'door',
        }
        if {v['service'] for v in fixture.results if v.get('success')} != expected:
            raise SystemExit(1)
        shutil.rmtree(fixture.path)


if __name__ == '__main__':
    main()
