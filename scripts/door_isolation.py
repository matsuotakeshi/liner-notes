#!/usr/bin/env python3
"""Opt-in Linux/FreeBSD Door isolation supervisor; privileged local socket only.

Root-owned policy selects binaries and fixed-slot or per-game UIDs. The BBS never
supplies an executable or working directory. No privilege-changing executable
is installed setuid. Solaris remains disabled pending contract-based process isolation.
"""

import argparse
import array
import contextlib
import errno
import fcntl
import json
import os
import pty
import resource
import secrets
import select
import signal
import socket
import stat
import struct
import sys
import time
from pathlib import Path
from door_broker import peer_uid, secure_path, check_ready, configuration as broker_configuration
from door_broker_core import identity, positive, auth_generation
from door_processes import (
    CgroupScope,
    Scope,
    delegated_cgroup,
    processes,
    supported,
    no_new_privileges,
)


class Rejected(ValueError):
    pass


AREA_SLOT_MAX = 256
GENERIC_SLOT_MAX = 128


def failure_event(event, phase, error):
    # Fixed call-site labels, exception class and numeric errno only. Never log
    # str(error), traceback locals, request data, tickets or configured paths.
    number = getattr(error, 'errno', None)
    if not isinstance(number, int):
        number = None
    try:
        print(
            json.dumps(dict(event=event, phase=phase, error=type(error).__name__, errno=number)),
            file=sys.stderr,
            flush=True,
        )
    except Exception:
        pass  # failed diagnostics must not prevent revocation/cleanup or ERR


def parent_event(event, *, reason=None, worker=None, status=None, active=None, error=None):
    if os.environ.get('LINER_DOOR_DIAGNOSTICS') != '1':
        return
    fields = {'event': event}
    if reason is not None:
        fields['reason'] = reason  # fixed call-site label
    for key, value in (
        ('worker', worker),
        ('status', status),
        ('active', active),
        ('errno', error),
    ):
        if isinstance(value, int):
            fields[key] = value
    with contextlib.suppress(Exception):
        print(json.dumps(fields), file=sys.stderr, flush=True)


def read_line(sock, timeout=3):
    deadline = time.monotonic() + timeout
    data = bytearray()
    while len(data) <= 4096:
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            raise TimeoutError('request deadline')
        sock.settimeout(remaining)
        b = sock.recv(1)
        if not b:
            raise Rejected('closed request')
        if b == b'\n':
            return json.loads(data)
        data += b
    raise Rejected('request too long')


def send(sock, value):
    sock.sendall(json.dumps(value, separators=(',', ':')).encode() + b'\n')


def shared_identity(bbs):
    import grp
    import pwd

    account = pwd.getpwnam('liner_door')
    uid = positive(account.pw_uid)
    gid = positive(account.pw_gid)
    group = grp.getgrgid(gid)
    if (
        group.gr_name != 'liner_door'
        or set(group.gr_mem) - {account.pw_name}
        or uid == bbs
        or account.pw_shell.rsplit('/', 1)[-1] not in ('nologin', 'false')
        or set(os.getgrouplist(account.pw_name, gid)) != {gid}
    ):
        raise Rejected('unsafe shared Door identity')
    for entry in pwd.getpwall():
        if entry.pw_name != account.pw_name and (entry.pw_uid == uid or entry.pw_gid == gid):
            raise Rejected('shared Door account must have a dedicated UID and primary GID')
    return uid, gid


def _catalog_slot_options(fields):
    drop = False
    nodes = 32
    if len(fields) > 6:
        kind, separator, count = fields[6].partition(':')
        if (
            not separator
            or kind not in ('none', 'dorinfo1')
            or not count.isascii()
            or not count.isdecimal()
            or count.startswith('0')
        ):
            raise Rejected('catalog slot options')
        nodes = int(count)
        drop = kind == 'dorinfo1'
    return drop, nodes


def _shared_game_slots(fields, seen, uid, gid):
    door, level, seconds, exe, cwd, title = fields[:6]
    if any(not term.isascii() or not term.isdecimal() for term in (door, level, seconds)):
        raise Rejected('catalog number')
    door, level, seconds = map(int, (door, level, seconds))
    if (
        not 1 <= door <= 86400
        or not 0 <= level <= 5
        or not 1 <= seconds <= 86400
        or door in seen
        or not title
        or len(title.encode()) >= 161
        or max(len(exe.encode()), len(cwd.encode())) >= 1024
        or any(ord(char) < 32 or ord(char) == 127 for char in title)
    ):
        raise Rejected('catalog value')
    seen.add(door)
    drop, nodes = _catalog_slot_options(fields)
    if len(fields) == 8:
        if (
            fields[7] != 'route=areapc88'
            or door != 26
            or drop
            or (exe, cwd) != ('-', '-')
            or not 1 <= nodes <= AREA_SLOT_MAX
        ):
            raise Rejected('catalog dedicated route')
        return ()  # Dedicated routes never create shared slots.
    if any('..' in Path(field).parts for field in (exe, cwd)):
        raise Rejected('relative catalog path component')
    if not 1 <= nodes <= 32 or not os.access(secure_path(exe, 0), os.X_OK):
        raise Rejected('catalog executable or slot limit')
    if secure_path(cwd, uid, True).stat().st_uid != uid:
        raise Rejected('game directory must belong to liner_door')
    return (
        dict(
            door=door,
            level=level,
            seconds=seconds,
            exe=exe,
            cwd=cwd,
            drop=drop,
            node=node,
            uid=uid,
            gid=gid,
            auth=False,
            _export_node=node if len(fields) > 6 else 0,
        )
        for node in range(1, nodes + 1)
    )


def shared_catalog(path, uid, gid):
    slots = []
    seen = set()
    with secure_path(path, 0).open('rb') as source:
        while raw := source.readline(4097):
            if len(raw.removesuffix(b'\n')) > 4095 or b'\0' in raw:
                raise Rejected('catalog line too long or contains NUL')
            line = raw.rstrip(b'\n').removesuffix(b'\r')
            if not line or line.startswith(b'#'):
                continue
            fields = line.decode('utf8').split('|')
            if not 6 <= len(fields) <= 8 or len(seen) == 32:
                raise Rejected('catalog fields or count')
            slots.extend(_shared_game_slots(fields, seen, uid, gid))
    if not slots:
        raise Rejected('shared Door catalog is empty')
    return slots


def shared_config(config):
    if set(config) != {'route', 'bbs_uid', 'socket', 'socket_gid', 'state_dir', 'catalog'}:
        raise Rejected('shared Door policy fields')
    uid, gid = shared_identity(positive(config['bbs_uid']))
    if positive(config['socket_gid']) == gid:
        raise Rejected('shared Door must not belong to the socket group')
    secure_path(Path(config['socket']).parent, 0, True)
    secure_path(config['state_dir'], 0, True)
    endpoint = Path(config['socket'])
    if not endpoint.is_absolute() or '..' in endpoint.parts or len(os.fsencode(endpoint)) > 99:
        raise Rejected('shared Door socket path')
    config['slots'] = shared_catalog(config['catalog'], uid, gid)
    return config


# Only launch fields are copied from a dedicated pool to its execution slots.
# Keep their order stable. Logical capacity belongs to the pool, not an account.
_LAUNCH_KEYS = ('door', 'exe', 'cwd', 'level', 'seconds', 'drop', 'auth')
_ACCOUNT_FIELDS = frozenset({'uid', 'gid'})
_POOL_FIELDS = frozenset(_LAUNCH_KEYS) | {'nodes', 'accounts'}
_SLOT_FIELDS = frozenset(_LAUNCH_KEYS) | _ACCOUNT_FIELDS | {'node'}


def _append_pool_accounts(slots, pool, accounts, nodes):
    launch = {key: pool[key] for key in _LAUNCH_KEYS}
    secure_path(launch['cwd'], 0, True)
    for account in accounts:
        if set(account) != _ACCOUNT_FIELDS:
            raise Rejected('pool account fields')
        slots.append(dict(launch, **account, node=0, _nodes=nodes))


def _expand_slot_pools(config):
    pools = config.get('pools', [])
    if not isinstance(config['slots'], list) or not isinstance(pools, list):
        raise Rejected('slot lists')
    maximum = AREA_SLOT_MAX if config.get('route') == 'areapc88' else GENERIC_SLOT_MAX
    fixed_doors = {positive(slot['door'], 86400) for slot in config['slots']}
    pooled_doors = set()
    fixed_slots = len(config['slots'])
    if fixed_slots > maximum or len(pools) > maximum:
        raise Rejected('slot count')
    for pool in pools:
        if set(pool) != _POOL_FIELDS:
            raise Rejected('pool fields')
        door = positive(pool['door'], 86400)
        nodes = positive(pool['nodes'], maximum)
        accounts = pool['accounts']
        if door in fixed_doors or door in pooled_doors:
            raise Rejected('mixed or duplicate game policy')
        if not isinstance(accounts, list) or not 1 <= len(accounts) <= nodes:
            raise Rejected('pool accounts exceed logical nodes or are missing')
        if len(config['slots']) + len(accounts) > maximum:
            raise Rejected('slot count')
        pooled_doors.add(door)
        _append_pool_accounts(config['slots'], pool, accounts, nodes)
    if 'max_active' in config:
        positive(config['max_active'], len(config['slots']))
    config['_pool_admission'] = bool(pools) or 'max_active' in config
    return maximum, fixed_slots


def _validate_slot_fields(slot, pooled, maximum):
    if set(slot) - ({'_nodes'} if pooled else set()) != _SLOT_FIELDS:
        raise Rejected('slot fields')
    positive(slot['door'], 86400)
    if not pooled:
        positive(slot['node'], maximum)
    uid = positive(slot['uid'])
    positive(slot['gid'])
    positive(slot['seconds'], 86400)
    if (
        type(slot['level']) is not int
        or not 0 <= slot['level'] <= 5
        or type(slot['drop']) is not bool
        or type(slot['auth']) is not bool
    ):
        raise Rejected('slot values')
    if slot['gid'] != uid:
        raise Rejected('dedicated slot GID must match UID')
    return uid


def _validate_slots(config, maximum, fixed_slots, bbs, broker):
    used = set()
    pairs = set()
    if not 1 <= len(config['slots']) <= maximum:
        raise Rejected('slot count')
    for index, slot in enumerate(config['slots']):
        pooled = index >= fixed_slots
        uid = _validate_slot_fields(slot, pooled, maximum)
        if (
            uid in used
            or uid in (bbs, broker)
            or (not pooled and (slot['door'], slot['node']) in pairs)
        ):
            raise Rejected('slot isolation')
        used.add(uid)
        pairs.add((slot['door'], slot['node']))
        secure_path(slot['exe'], 0)
        # A writable game directory is intentional; writable ancestors or a
        # symlink controlled by another identity are not an isolation boundary.
        secure_path(slot['cwd'], uid, True)
        if not os.access(slot['exe'], os.X_OK):
            raise Rejected('slot path')
        verify_uid_binding(config, slot)
    return used


def _verify_broker_identities(config, policy, used, bbs, broker):
    import pwd

    try:
        shared = pwd.getpwnam('liner_door')
    except KeyError:
        pass
    else:
        if shared.pw_uid in used | set(policy['consumers']) | {bbs, broker} or shared.pw_gid in {
            config['socket_gid'],
            policy['socket_gid'],
        }:
            raise Rejected('dedicated Door and shared Door identities overlap')
    if used != set(policy['door_uids']):
        raise Rejected('Broker slot identities differ')
    if used & set(policy['consumers']):
        raise Rejected('consumer/slot identity collision')


def config_read(path):
    config = json.loads(secure_path(path, 0).read_text(encoding='utf8'))
    if not isinstance(config, dict):
        raise Rejected('policy must be an object')
    if config.get('route') == 'shared':
        return shared_config(config)
    if set(config) - {'pools', 'max_active', 'route'} != {
        'bbs_uid',
        'socket',
        'socket_gid',
        'broker_config',
        'state_dir',
        'slots',
    }:
        raise Rejected('policy fields')
    policy = broker_configuration(config['broker_config'])
    bbs = positive(config['bbs_uid'])
    broker = policy['broker_uid']
    positive(config['socket_gid'])
    if bbs != policy['bbs_uid']:
        raise Rejected('BBS identity mismatch')
    config['broker_uid'] = broker
    config['broker_socket'] = policy['socket']
    if bbs == broker:
        raise Rejected('UID collision')
    secure_path(Path(config['socket']).parent, 0, True)
    secure_path(config['state_dir'], 0, True)
    maximum, fixed_slots = _expand_slot_pools(config)
    used = _validate_slots(config, maximum, fixed_slots, bbs, broker)
    _verify_broker_identities(config, policy, used, bbs, broker)
    if 'route' in config:
        validate_area_policy(config, policy)
    return config


def validate_area_policy(config, policy):
    slots = config['slots']
    if config['route'] != 'areapc88' or not sys.platform.startswith('freebsd'):
        raise Rejected('unsupported dedicated route')
    capacity = len(slots)
    if (
        not 1 <= capacity <= AREA_SLOT_MAX
        or not 1 <= config.get('max_active', capacity) <= capacity
    ):
        raise Rejected('AREA-PC88 requires 1 to 256 execution slots with a valid active cap')
    if any(slot['door'] != 26 or slot['drop'] or not slot['auth'] for slot in slots):
        raise Rejected('AREA-PC88 requires authenticated Door 26 without drop files')
    if any(slot[key] != slots[0][key] for slot in slots[1:] for key in ('exe', 'level', 'seconds')):
        raise Rejected('AREA-PC88 launch policy differs between slots')
    if {slot['node'] for slot in slots} != set(range(1, capacity + 1)) and not all(
        slot.get('_nodes') == capacity for slot in slots
    ):
        raise Rejected('AREA-PC88 logical nodes must match execution capacity')
    consumers = policy['consumers']
    if len(consumers) != 1 or any(set(doors) != {26} for doors in consumers.values()):
        raise Rejected('AREA-PC88 requires one dedicated Broker consumer for Door 26')


def broker_open(config, request, slot):
    endpoint = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    endpoint.settimeout(3)
    try:
        endpoint.connect(config['broker_socket'])
        if peer_uid(endpoint) != config['broker_uid']:
            raise Rejected('Broker identity')
        send(
            endpoint,
            dict(
                op='open_scoped',
                member=request['user'],
                door=request['door'],
                session=request['session'],
                generation=request['generation'],
                scope=config['_incarnation'] + '.' + str(slot['uid']),
                sequence=config['_launch_sequence'],
            ),
        )
        result = read_line(endpoint)
        if not result.get('ok'):
            raise Rejected('Broker rejected')
        token = result['result']['ticket']
        if len(token) != 64 or any(c not in '0123456789abcdef' for c in token):
            raise Rejected('Broker response')
        endpoint.settimeout(None)
        return endpoint, token
    except BaseException:
        endpoint.close()
        raise


def request_check(request, area_slot=None, capacity=2):
    fields = {'door', 'user', 'level', 'columns', 'rows', 'namehex', 'session', 'generation'}
    if area_slot is not None:
        fields.update(('route', 'seconds', 'minimum_level'))
        if capacity != 2:
            fields.add('slots')
    if not isinstance(request, dict) or set(request) != fields:
        raise Rejected('request fields')
    positive(request['door'], 86400)
    positive(request['user'], 999999)
    auth_generation(request['generation'])
    identity(request['session'])
    if type(request['level']) is not int or not 0 <= request['level'] <= 5:
        raise Rejected('level')
    if (
        type(request['columns']) is not int
        or not 20 <= request['columns'] <= 240
        or type(request['rows']) is not int
        or not 5 <= request['rows'] <= 100
    ):
        raise Rejected('dimensions')
    name = bytes.fromhex(request['namehex']).decode('utf8')
    if not name or len(name.encode()) > 32 or any(ord(c) < 32 or ord(c) == 127 for c in name):
        raise Rejected('name')
    if area_slot is not None:
        if (
            request['route'] != 'areapc88'
            or request['door'] != 26
            or name.casefold() == 'guest'
            or type(request.get('slots', 2)) is not int
            or request.get('slots', 2) != capacity
            or type(request['seconds']) is not int
            or request['seconds'] != area_slot['seconds']
            or type(request['minimum_level']) is not int
            or request['minimum_level'] != area_slot['level']
        ):
            raise Rejected('AREA-PC88 request does not match dedicated policy')
    return name


def state_file(path, flags):
    fd = os.open(path, flags | os.O_NOFOLLOW, 0o600)
    try:
        st = os.fstat(fd)
        if not stat.S_ISREG(st.st_mode) or st.st_uid != 0 or st.st_nlink != 1 or st.st_mode & 0o077:
            raise Rejected('unsafe isolation state file')
        return fd
    except BaseException:
        os.close(fd)
        raise


def verify_uid_binding(config, slot, *, create=False):
    directory = Path(config['state_dir'])
    path = directory / ('pool-uid-' + str(slot['uid']))
    expected = ('%d\n' % slot['door']).encode()
    try:
        fd = state_file(path, os.O_RDONLY)
    except FileNotFoundError:
        if not create:
            return
        with os.fdopen(state_file(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL), 'wb') as out:
            out.write(expected)
            out.flush()
            os.fsync(out.fileno())
        parent = os.open(directory, os.O_RDONLY | os.O_DIRECTORY)
        try:
            os.fsync(parent)
        finally:
            os.close(parent)
        return
    try:
        if '_nodes' not in slot or os.read(fd, 32) != expected:
            raise Rejected('pool UID already bound to a different game or execution policy')
    finally:
        os.close(fd)


def occupied_slots(config):
    directory = Path(config['state_dir'])
    configured = {str(slot['uid']): slot for slot in config['slots']}
    active = 0
    nodes = {}
    for marker in directory.glob('slot-*'):
        name = marker.name.removeprefix('slot-')
        if not name.isascii() or not name.isdecimal():
            continue
        try:
            fd = state_file(marker, os.O_RDONLY)
        except FileNotFoundError:
            continue
        try:
            state = os.read(fd, 64)
        finally:
            os.close(fd)
        if not state:
            continue
        active += 1
        slot = configured.get(name)
        if slot is None:
            raise Rejected('reservation for an unconfigured UID requires inspection')
        if '_nodes' not in slot:
            if state != b'BUSY\n':
                raise Rejected('unexpected fixed slot reservation')
            continue
        fields = state.split()
        if len(fields) != 2 or fields[0] != b'NODE' or not fields[1].isdigit():
            raise Rejected('unknown pooled launch reservation')
        node = positive(int(fields[1]), slot['_nodes'])
        held = nodes.setdefault(slot['door'], set())
        if node in held:
            raise Rejected('duplicate logical node reservation')
        held.add(node)
    return active, nodes


def acquire_slot(config, door, level, timing, occupied):
    for slot in config['slots']:
        if slot['door'] != door or level < slot['level']:
            continue
        fd = state_file(
            Path(config['state_dir']) / ('slot-' + str(slot['uid'])), os.O_CREAT | os.O_RDWR
        )
        try:
            try:
                fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
            except BlockingIOError:
                continue
            # Check the durable reservation after taking its lock.
            if os.fstat(fd).st_size:
                continue
            timing.mark('slot-uid-scan')
            if processes(slot['uid']):
                continue
            pooled = '_nodes' in slot
            verify_uid_binding(config, slot, create=pooled)
            marker = b'BUSY\n'
            if pooled:
                node = next((n for n in range(1, slot['_nodes'] + 1) if n not in occupied), None)
                if node is None:
                    continue
                slot = dict(slot, node=node)
                marker = f'NODE {node}\n'.encode()
            timing.mark('slot-marker-write')
            if os.write(fd, marker) != len(marker):
                raise Rejected('incomplete slot reservation')
            timing.mark('slot-marker-sync')
            os.fsync(fd)
            if config.get('_pool_admission'):
                parent = os.open(config['state_dir'], os.O_RDONLY | os.O_DIRECTORY)
                try:
                    os.fsync(parent)
                finally:
                    os.close(parent)
            reservation, fd = fd, None
            return slot, reservation
        finally:
            if fd is not None:
                os.close(fd)
    raise Rejected('no isolated slot')


def shared_slot_acquire(config, door, level):
    directory = Path(config['state_dir'])
    for slot in config['slots']:
        if slot['door'] != door or level < slot['level']:
            continue
        marker = directory / f"shared-{door}-{slot['node']}"
        fd = state_file(marker, os.O_CREAT | os.O_RDWR)
        try:
            try:
                fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
            except BlockingIOError:
                continue
            if os.fstat(fd).st_size:
                continue
            launch = secrets.token_hex(16)
            record = (
                launch
                + '\
'
            ).encode('ascii')
            if os.write(fd, record) != len(record):
                raise Rejected('incomplete shared Door reservation')
            os.fsync(fd)
            parent = os.open(directory, os.O_RDONLY | os.O_DIRECTORY)
            try:
                os.fsync(parent)
            finally:
                os.close(parent)
            selected = fd
            fd = None
            return dict(slot, _launch=launch), selected
        finally:
            if fd is not None:
                os.close(fd)
    raise Rejected('no shared Door slot')


def slot_acquire(config, door, level, *, timing=None):
    if config.get('route') == 'shared':
        return shared_slot_acquire(config, door, level)
    timing = timing if timing is not None else LaunchTiming()
    if not config.get('_pool_admission'):
        return acquire_slot(config, door, level, timing, ())
    # The global lock is held only during admission. Durable per-UID records
    # are counted across workers and survive a worker or supervisor crash.
    fd = state_file(Path(config['state_dir']) / 'admission.lock', os.O_CREAT | os.O_RDWR)
    try:
        deadline = time.monotonic() + 1
        while True:
            try:
                fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
                break
            except BlockingIOError:
                if time.monotonic() >= deadline:
                    raise Rejected('Door admission lock timeout')
                time.sleep(0.01)
        active, nodes = occupied_slots(config)
        if active >= config.get('max_active', len(config['slots'])):
            raise Rejected('global Door capacity')
        return acquire_slot(config, door, level, timing, nodes.get(door, ()))
    finally:
        os.close(fd)


class LaunchTiming:
    """Opt-in numeric phase timing; no policy, request or credential values."""

    def __init__(self):
        self.enabled = os.environ.get('LINER_DOOR_DIAGNOSTICS') == '1'
        self.started = time.monotonic() if self.enabled else None

    def mark(self, phase):
        if self.enabled:
            print(
                json.dumps(
                    dict(
                        event='launch-phase',
                        worker=os.getpid(),
                        phase=phase,
                        elapsed_ms=max(0, int((time.monotonic() - self.started) * 1000)),
                    )
                ),
                file=sys.stderr,
                flush=True,
            )
        return phase


def _prepare_run_directory(run, slot, request):
    run.mkdir(mode=0o700)
    if slot['drop']:
        drop = run / 'DORINFO1.DEF'
        drop.write_text(
            'Liner notes\r\nSYSOP\r\n\r\nCOM0\r\n0 BAUD,N,8,1\r\n0\r\nLN%09d\r\n\r\n\r\n1\r\n%d\r\n%d\r\n'
            % (request['user'], request['level'], (slot['seconds'] + 59) // 60),
            newline='',
        )
        os.chmod(drop, 0o600)
        os.chown(drop, slot['uid'], slot['gid'])
    os.chown(run, slot['uid'], slot['gid'])


def _remove_run_directory(run, slot):
    if '_nodes' in slot:
        (run / 'DORINFO1.DEF').unlink(missing_ok=True)
        run.rmdir()  # unexpected files quarantine the UID and logical node
        if processes(slot['uid']):
            raise Rejected('pooled slot still has UID processes')
    else:
        with contextlib.suppress(OSError):
            (run / 'DORINFO1.DEF').unlink()
            run.rmdir()


def _door_environment(slot, request, name, run, *, has_ticket):
    env = {
        'PATH': '/usr/local/bin:/usr/bin:/bin',
        'TERM': 'xterm',
        'LANG': 'C.UTF-8',
        'HOME': str(run) if '_nodes' in slot else slot['cwd'],
        'LINER_USER_ID': str(request['user']),
        'LINER_USER': name,
        'LINER_DOOR_ID': str(slot['door']),
        'LINER_DOOR_NODE': str(slot.get('_export_node', slot['node'])),
        'LINER_DOOR_DROP_DIR': str(run) if slot['drop'] else '',
        'COLUMNS': str(request['columns']),
        'LINES': str(request['rows']),
    }
    if '_nodes' in slot:
        env['TMPDIR'] = str(run)
    if has_ticket:
        env['LINER_AUTH_FD'] = '3'  # descriptor number only, never the credential
    return env


def _exec_door(slot, env, slave, ticket_read, gate_read, gate_write):
    # Only the forked child reaches this point. Wait for scope admission before setup.
    if gate_read is not None:
        os.close(gate_write)
        if os.read(gate_read, 1) != b'1':
            os._exit(126)
        os.close(gate_read)
    os.setsid()
    signal.signal(signal.SIGTERM, signal.SIG_DFL)
    signal.signal(signal.SIGINT, signal.SIG_DFL)
    import termios

    fcntl.ioctl(slave, termios.TIOCSCTTY, 0)
    for fd in (0, 1, 2):
        os.dup2(slave, fd)
    if ticket_read is not None:
        os.dup2(ticket_read, 3)
        os.set_inheritable(3, True)
    os.closerange(
        4 if ticket_read is not None else 3, resource.getrlimit(resource.RLIMIT_NOFILE)[0]
    )
    os.setgroups([])
    os.setgid(slot['gid'])
    os.setuid(slot['uid'])
    if os.getuid() != slot['uid'] or os.geteuid() != slot['uid']:
        os._exit(126)
    # Prevent a Door from acquiring a different UID through setuid exec.
    no_new_privileges()
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    resource.setrlimit(resource.RLIMIT_NOFILE, (64, 64))
    resource.setrlimit(resource.RLIMIT_CPU, (slot['seconds'], slot['seconds'] + 1))
    os.chdir(slot['cwd'])
    os.execve(slot['exe'], [slot['exe']], env)


def _monitor_door(pid, seconds, connection, issuer, parent_watch):
    connection.settimeout(None)
    until = time.monotonic() + seconds
    while time.monotonic() < until:
        sockets = (
            [connection]
            + ([issuer] if issuer else [])
            + ([parent_watch] if parent_watch is not None else [])
        )
        readable, _, _ = select.select(sockets, [], [], 0.1)
        if readable:
            break  # EOF, STOP, unexpected data or Broker death all revoke
        done, status = os.waitpid(pid, os.WNOHANG)
        if done:
            if status:
                print(
                    json.dumps(dict(event='door-exit', status=os.waitstatus_to_exitcode(status))),
                    file=sys.stderr,
                    flush=True,
                )
            break


class _LaunchDescriptors:
    """Parent-owned PTY and pipes, including partial setup before a failed fork."""

    def __init__(self):
        self.master = None
        self.slave = None
        self.ticket_read = None
        self.gate_read = None
        self.gate_write = None

    def open_gate(self):
        self.gate_read, self.gate_write = os.pipe()

    def prepare_ticket(self, token):
        self.ticket_read, ticket_write = os.pipe()
        os.write(ticket_write, (token + '\n').encode())
        os.close(ticket_write)

    def open_pty(self, request):
        self.master, self.slave = pty.openpty()
        fcntl.ioctl(
            self.slave,
            termios_TIOCSWINSZ(),
            struct.pack('HHHH', request['rows'], request['columns'], 0, 0),
        )

    def spawn(self, slot, env, scope):
        pid = os.fork()
        if pid == 0:
            try:
                _exec_door(slot, env, self.slave, self.ticket_read, self.gate_read, self.gate_write)
            finally:
                # A failed exec must never fall through to the parent handoff.
                os._exit(126)
        if self.gate_read is not None:
            os.close(self.gate_read)
            self.gate_read = None
            scope.attach(pid)
            os.write(self.gate_write, b'1')
            os.close(self.gate_write)
            self.gate_write = None
        os.close(self.slave)
        self.slave = None
        if self.ticket_read is not None:
            os.close(self.ticket_read)
            self.ticket_read = None
        return pid

    def handoff(self, connection):
        connection.sendmsg(
            [b'OK\n'], [(socket.SOL_SOCKET, socket.SCM_RIGHTS, array.array('i', [self.master]))]
        )
        os.close(self.master)
        self.master = None

    def close(self):
        for fd in (self.master, self.slave, self.ticket_read, self.gate_read, self.gate_write):
            if fd is not None:
                os.close(fd)


class _LaunchResources:
    """Track acquired resources even if the next launch phase aborts."""

    def __init__(self):
        self.slot = None
        self.lock = None
        self.issuer = None
        self.run = None
        self.scope = None
        self.descriptors = _LaunchDescriptors()

    def prepare_scope(self, config):
        if '_launch' in self.slot and sys.platform.startswith('linux'):
            self.scope = CgroupScope(config['_cgroup'], self.slot['_launch'])
            self.descriptors.open_gate()
        else:
            self.scope = Scope(self.slot['uid'])

    def cleanup(self, connection):
        cleanup_phase = 'revoke'
        try:
            if self.issuer:
                self.issuer.close()  # invalidate even consumed leases before cleanup
            cleanup_phase = 'descriptors'
            self.descriptors.close()
            cleanup_phase = 'scope-stop'
            if self.scope:
                self.scope.stop()
            elif self.slot:
                raise Rejected('Cleanup scope unavailable; slot stays reserved')
            cleanup_phase = 'dropfile-remove'
            if self.run:
                _remove_run_directory(self.run, self.slot)
            cleanup_phase = 'slot-release'
            if self.lock is not None:
                os.ftruncate(self.lock, 0)
                os.fsync(self.lock)
                os.close(self.lock)
            cleanup_phase = 'connection-close'
            with contextlib.suppress(OSError):
                connection.sendall(b'DONE\n')
            connection.close()
        except BaseException as error:
            failure_event('cleanup-failed', cleanup_phase, error)
            raise


def supervise(config, connection, parent_watch=None):
    launch = _LaunchResources()
    phase = "request"
    timing = LaunchTiming()
    timing.mark(phase)
    try:
        connection.settimeout(3)
        request = read_line(connection)
        area_slot = config['slots'][0] if config.get('route') == 'areapc88' else None
        capacity = config.get('max_active', len(config['slots'])) if area_slot is not None else 2
        name = request_check(request, area_slot, capacity)
        phase = timing.mark('slot')
        launch.slot, launch.lock = slot_acquire(
            config, request['door'], request['level'], timing=timing
        )
        phase = timing.mark('scope')
        launch.prepare_scope(config)
        token = None
        phase = timing.mark('broker')
        if launch.slot['auth']:
            launch.issuer, token = broker_open(config, request, launch.slot)
        phase = timing.mark('ticket-pipe')
        if token:
            launch.descriptors.prepare_ticket(token)
        if launch.slot['drop'] or '_nodes' in launch.slot:
            phase = timing.mark('dropfile')
            launch.run = Path(config['state_dir']) / ('run-' + secrets.token_hex(16))
            _prepare_run_directory(launch.run, launch.slot, request)
        phase = timing.mark('pty')
        launch.descriptors.open_pty(request)
        env = _door_environment(
            launch.slot,
            request,
            name,
            launch.run,
            has_ticket=launch.descriptors.ticket_read is not None,
        )
        phase = timing.mark('launch')
        pid = launch.descriptors.spawn(launch.slot, env, launch.scope)
        phase = timing.mark('handoff')
        launch.descriptors.handoff(connection)
        phase = timing.mark('running')
        _monitor_door(pid, launch.slot['seconds'], connection, launch.issuer, parent_watch)
    except (OSError, ValueError, KeyError, TypeError) as error:
        failure_event('launch-rejected', phase, error)
        with contextlib.suppress(OSError):
            connection.sendall(b'ERR\n')
    except BaseException as error:
        failure_event('launch-failed', phase, error)
        raise
    finally:
        launch.cleanup(connection)


def termios_TIOCSWINSZ():
    import termios

    return termios.TIOCSWINSZ


def accept_connection(listener):
    try:
        return listener.accept()[0]
    except socket.timeout:
        return None
    except OSError as error:
        if error.errno not in (errno.EMFILE, errno.ENFILE, errno.ENOBUFS, errno.ENOMEM):
            raise
        # Retain live workers and back off instead of spinning or revoking
        # unrelated games when admission resources run out.
        time.sleep(0.1)
        return None


def start_worker(config, connection, listener, watch, alive, children, *, handler=None):
    # Reject only this request on credential/fork failure. Existing worker
    # watch pipes and reservations belong to already-running Doors.
    phase = 'credentials'
    try:
        if peer_uid(connection) != config['bbs_uid']:
            parent_event('admission-rejected', reason='peer', active=len(children))
            return
        if len(children) >= len(config['slots']) + 8:
            parent_event('admission-rejected', reason='capacity', active=len(children))
            return
        # Allocate before fork in the single-threaded parent; callers cannot
        # choose/replay these fields. Gaps after failed forks are intentional.
        config.setdefault('_incarnation', secrets.token_hex(16))
        config['_launch_sequence'] = positive(config.get('_launch_sequence', 0) + 1)
        phase = 'fork'
        pid = os.fork()
    except (OSError, ValueError) as error:
        parent_event(
            'admission-rejected',
            reason=phase,
            active=len(children),
            error=getattr(error, 'errno', None),
        )
        print('{"event":"admission-unavailable"}', file=sys.stderr, flush=True)
        return
    if pid == 0:
        status = 0
        phase = 'setup'
        try:
            listener.close()
            os.close(alive)
            signal.signal(signal.SIGTERM, signal.SIG_IGN)
            signal.signal(signal.SIGINT, signal.SIG_IGN)
            phase = 'supervise'
            if handler is None:
                handler = supervise
            handler(config, connection, watch)
        except BaseException as error:
            status = 1
            failure_event('worker-failed', phase, error)
        finally:
            os._exit(status)
    children.add(pid)
    parent_event('worker-accepted', worker=pid, active=len(children))


def reap_workers(children):
    for child in list(children):
        done, status = os.waitpid(child, os.WNOHANG)
        if done:
            children.remove(child)
            result = os.waitstatus_to_exitcode(status)
            parent_event('worker-reaped', worker=child, status=result, active=len(children))
            if status:
                with contextlib.suppress(Exception):
                    print(
                        json.dumps(dict(event='worker-exit', status=result)),
                        file=sys.stderr,
                        flush=True,
                    )


def _open_listener(endpoint, socket_gid):
    listener = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    old = os.umask(0o077)
    try:
        listener.bind(str(endpoint))
    finally:
        os.umask(old)
    inode = endpoint.lstat().st_ino
    os.chown(endpoint, 0, socket_gid)
    os.chmod(endpoint, 0o660)
    listener.listen(32)
    listener.settimeout(0.25)
    return listener, inode


def _serve_workers(config, endpoint, state_guard):
    listener, inode = _open_listener(endpoint, config['socket_gid'])
    watch, alive = os.pipe()
    children = set()
    stopping = False

    def stop(signum, frame):
        nonlocal stopping
        stopping = True

    for sig in (signal.SIGTERM, signal.SIGINT):
        signal.signal(sig, stop)
    try:
        while not stopping:
            reap_workers(children)
            connection = accept_connection(listener)
            if connection is None:
                continue
            try:
                start_worker(config, connection, listener, watch, alive, children)
            finally:
                connection.close()
    finally:
        listener.close()
        os.close(alive)
        os.close(watch)
        if endpoint.exists() and endpoint.lstat().st_ino == inode:
            endpoint.unlink()
        # Parent death also closes alive, revoking every worker. Do not forcibly
        # kill a worker and silently make its slot reusable after partial cleanup.
        while children:
            reap_workers(children)
            time.sleep(0.05)
        os.close(state_guard)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--config', required=True)
    checks = parser.add_mutually_exclusive_group()
    checks.add_argument(
        '--check-config',
        action='store_true',
        help='validate policy without starting or changing files',
    )
    checks.add_argument(
        '--check-ready', action='store_true', help='probe local socket and verify supervisor UID'
    )
    args = parser.parse_args()
    if not supported() or os.getuid() != 0:
        parser.exit(1, 'Isolation requires root and a supported Linux/FreeBSD process backend.\n')
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    try:
        config = config_read(args.config)
        endpoint = Path(config['socket'])
        if args.check_ready:
            check_ready(endpoint, 0)
            return
        if args.check_config:
            return
        if config.get('route') == 'shared' and sys.platform.startswith('linux'):
            config['_cgroup'] = delegated_cgroup()
    except (ValueError, OSError, KeyError, TypeError):
        parser.exit(1, 'Isolation policy or service rejected.\n')
    if endpoint.exists() or endpoint.is_symlink():
        parser.exit(1, 'Socket exists; verify the old supervisor is stopped.\n')
    try:
        state_guard = state_file(
            Path(config['state_dir']) / 'supervisor.lock', os.O_CREAT | os.O_RDWR
        )
        fcntl.flock(state_guard, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except (OSError, Rejected):
        parser.exit(1, 'Isolation state directory is unavailable or already in use.\n')
    _serve_workers(config, endpoint, state_guard)


if __name__ == '__main__':
    main()
