"""Root-only test in a hosted Linux container or an admitted disposable FreeBSD jail."""

from pathlib import Path
import contextlib
import fcntl
import json
import multiprocessing
import os
import re
import shutil
import signal
import socket
import sqlite3
import stat
import subprocess
import sys
import tempfile
import time
from test_board import Server
from test_telnet import Client
from door_rc_process import RcProcess

ROOT = Path(__file__).resolve().parents[1]
BBS, BROKER, GAME, SLOT1, SLOT2 = 64501, 64502, 64503, 64504, 64505


def freebsd_fixture_accounts(*, reuse=False):
    # _fixture_scope has verified the disposable CI jail before provisioning accounts.
    import grp
    import pwd

    if reuse:
        account = pwd.getpwnam('ln_broker_ci')
        assert account.pw_uid == account.pw_gid == BROKER
        assert grp.getgrgid(GAME).gr_name == 'ln_games_ci'
        assert account.pw_name in grp.getgrgid(GAME).gr_mem
        return
    for gid in (BROKER, GAME):
        try:
            grp.getgrgid(gid)
        except KeyError:
            pass
        else:
            raise AssertionError('fixture GID already allocated')
    try:
        pwd.getpwnam('ln_broker_ci')
    except KeyError:
        pass
    else:
        raise AssertionError('fixture account already allocated')
    try:
        pwd.getpwuid(BROKER)
    except KeyError:
        pass
    else:
        raise AssertionError('fixture UID already allocated')
    subprocess.run(['/usr/sbin/pw', 'groupadd', 'ln_broker_ci', '-g', str(BROKER)], check=True)
    subprocess.run(['/usr/sbin/pw', 'groupadd', 'ln_games_ci', '-g', str(GAME)], check=True)
    subprocess.run(
        [
            '/usr/sbin/pw',
            'useradd',
            'ln_broker_ci',
            '-u',
            str(BROKER),
            '-g',
            'ln_broker_ci',
            '-G',
            'ln_games_ci',
            '-d',
            '/nonexistent',
            '-s',
            '/usr/sbin/nologin',
        ],
        check=True,
    )


def identity(uid, groups=()):
    def apply():
        os.setgroups(list(groups))
        os.setgid(uid)
        os.setuid(uid)

    return apply


def ready(path, process):
    for _ in range(100):
        if Path(path).exists():
            return
        if process.poll() is not None:
            raise AssertionError(('service exited during startup', process.stderr.read(2048)))
        time.sleep(0.05)
    raise AssertionError('service startup timeout')


def wait_for(predicate, message, seconds=8):
    until = time.monotonic() + seconds
    while time.monotonic() < until:
        if predicate():
            return
        time.sleep(0.03)
    raise AssertionError(message)


def slot_released(state, uid, processes):
    if processes(uid):
        return False
    try:
        with (state / ('slot-' + str(uid))).open('rb') as lock:
            try:
                fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
            except BlockingIOError:
                return False
            return os.fstat(lock.fileno()).st_size == 0
    except FileNotFoundError:
        return True


def game_server(path, broker, scripts, drop_identity=True, *, door_id=1, slot_uids=(SLOT1, SLOT2)):
    if drop_identity:
        identity(GAME)()
    assert os.geteuid() == GAME
    os.umask(0o077)
    sys.path.insert(0, str(scripts))
    from door_auth_client import DoorAuthorization, AuthorizationError
    from door_broker import peer_uid

    db = sqlite3.connect(path.parent / 'players.sqlite')
    db.execute(
        'CREATE TABLE IF NOT EXISTS players (member INTEGER PRIMARY KEY, credits INTEGER NOT NULL)'
    )
    db.commit()
    sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    sock.bind(str(path))
    os.chmod(path, 0o666)
    sock.listen(10)
    leases = {}
    while True:
        c, _ = sock.accept()
        with c:
            c.settimeout(3)
            uid = peer_uid(c)
            raw = c.makefile('rb').readline(4096)
            data = json.loads(raw)
            try:
                if uid == 0:
                    active = 0
                    for lease in leases.values():
                        try:
                            lease.authorize()
                            active += 1
                        except AuthorizationError:
                            pass
                    answer = {
                        'active': active,
                        'players': list(
                            db.execute('SELECT member,credits FROM players ORDER BY member')
                        ),
                    }
                elif uid not in slot_uids:
                    answer = {'denied': True}
                elif 'ticket' in data:
                    lease = DoorAuthorization(
                        str(broker),
                        bbs='fixture',
                        door=door_id,
                        ticket=data['ticket'],
                        broker_uid=BROKER,
                    )
                    answer = lease.authorize()
                    leases[uid] = lease
                else:
                    lease = leases.get(uid)
                    if lease is None:
                        raise AuthorizationError('login required')
                    member = lease.authorize(data['member'])['member']
                    db.execute(
                        'INSERT INTO players VALUES (?,1) ON CONFLICT(member) DO UPDATE SET credits=credits+1',
                        (member,),
                    )
                    db.commit()
                    answer = {'saved': member}
            except AuthorizationError:
                answer = {'denied': True}
            c.sendall(json.dumps(answer).encode() + b'\n')


def query(path, value):
    with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as c:
        c.settimeout(3)
        c.connect(str(path))
        c.sendall(json.dumps(value).encode() + b'\n')
        return json.loads(c.makefile('rb').readline(4096))


def _fixture_programs(p, binary):
    scripts = p / 'scripts'
    scripts.mkdir()
    scripts.chmod(0o755)
    # The jail helper deliberately retains umask 077. Publish only fixture
    # code and non-secret policy explicitly; do not relax the process umask
    # or recursively expose BBS data, reservations, tickets or game saves.
    for name in (
        'door_broker.py',
        'door_broker_core.py',
        'door_isolation.py',
        'door_auth_client.py',
        'door_processes.py',
    ):
        shutil.copy2(ROOT / 'scripts' / name, scripts / name)
        (scripts / name).chmod(0o644)
    runtime = p / 'runtime'
    shutil.copy2(binary, runtime)
    runtime.chmod(0o755)
    public = p / 'resources'
    public.mkdir()
    public.chmod(0o755)
    display = shutil.copytree(ROOT / 'resources/default', public / 'default')
    display.chmod(0o755)
    for item in display.rglob('*'):
        item.chmod(0o755 if item.is_dir() else 0o644)
    return scripts, runtime


def _fixture_directories(p):
    data = p / 'data'
    data.mkdir(mode=0o700)
    os.chown(data, BBS, BBS)
    (data / 'private').write_text('private BBS fixture')
    os.chown(data / 'private', BBS, BBS)
    (data / 'private').chmod(0o600)
    broker_dir = p / 'broker'
    broker_dir.mkdir(mode=0o755)
    broker_dir.chmod(0o755)
    os.chown(broker_dir, BROKER, BROKER)
    state = p / 'state'
    state.mkdir(mode=0o711)
    state.chmod(0o711)
    game_dir = p / 'server'
    game_dir.mkdir(mode=0o711)
    game_dir.chmod(0o711)
    os.chown(game_dir, GAME, GAME)
    endpoint = broker_dir / 'broker.sock'
    game_socket = game_dir / 'game.sock'
    return data, state, endpoint, game_socket


def _fixture_broker_config(p, endpoint, slot_uids, door_id):
    broker_conf = p / 'broker.json'
    broker_conf.write_text(
        json.dumps(
            dict(
                bbs='fixture',
                bbs_uid=BBS,
                broker_uid=BROKER,
                socket=str(endpoint),
                socket_gid=GAME,
                door_uids=list(slot_uids),
                consumers={str(GAME): [door_id]},
            )
        )
    )
    broker_conf.chmod(0o644)
    return broker_conf


def _fixture_game(p, game_socket, data):
    wrapper = p / 'game'
    wrapper.write_text(
        '#!'
        + sys.executable
        + '\n'
        + r"""
import json,os,socket,sys,tty,signal,time
from pathlib import Path
tty.setraw(0)
fd=int(os.environ['LINER_AUTH_FD']);token=os.read(fd,65).decode().strip();os.close(fd)
with socket.socket(socket.AF_UNIX,socket.SOCK_STREAM) as c:
    c.connect(GAME_SOCKET);c.sendall(json.dumps({'ticket':token}).encode()+b'\n');claims=json.loads(c.makefile('rb').readline(4096))
assert claims['member']==int(os.environ['LINER_USER_ID'])
assert 'ticket' not in str(os.environ).lower()
drop_dir=os.environ['LINER_DOOR_DROP_DIR']
if os.environ['LINER_DOOR_ID']=='26':assert not drop_dir
else:assert Path(drop_dir,'DORINFO1.DEF').is_file()
try:Path(PRIVATE_PATH).read_bytes()
except PermissionError:pass
else:raise AssertionError('Door read private BBS data')
assert set(os.getgroups()) <= {os.getegid()}, 'supplementary groups inherited'
print('AUTH '+str(claims['member'])+' UID '+str(os.getuid())+' WORKER '+str(os.getppid())+'\r\nKEY> ',end='',flush=True)
while True:
    key=os.read(0,1)
    if key==b'q':break
    if key==b's':
        size=os.get_terminal_size(0);print('SIZE '+str(size.columns)+' '+str(size.lines)+'\r\nKEY> ',end='',flush=True)
    if key in (b'g',b'x',b'r'):
        request={'ticket':token} if key==b'r' else {'member':claims['member'] if key==b'g' else 999}
        with socket.socket(socket.AF_UNIX,socket.SOCK_STREAM) as c:
            c.connect(GAME_SOCKET);c.sendall(json.dumps(request).encode()+b'\n');answer=json.loads(c.makefile('rb').readline(4096))
        print(('DENIED' if answer.get('denied') else 'SAVED')+'\r\nKEY> ',end='',flush=True)
    if key==b'f':
        child=os.fork()
        if child==0:
            os.setsid();signal.signal(signal.SIGHUP,signal.SIG_IGN)
            while True:time.sleep(1)
        print('CHILD '+str(child)+'\r\nKEY> ',end='',flush=True)
""".replace('GAME_SOCKET', repr(str(game_socket))).replace(
            'PRIVATE_PATH', repr(str(data / 'private'))
        )
    )
    wrapper.chmod(0o755)
    return wrapper


def _fixture_slots(p, slot_uids, door_id, wrapper, dedicated):
    slots = []
    for node, uid in enumerate(slot_uids, 1):
        cwd = p / ('slot' + str(node))
        cwd.mkdir()
        os.chown(cwd, uid, uid)
        slots.append(
            dict(
                door=door_id,
                node=node,
                uid=uid,
                gid=uid,
                exe=str(wrapper),
                cwd=str(cwd),
                level=0,
                seconds=30,
                drop=not dedicated,
                auth=True,
            )
        )
    return slots


def _fixture_launcher_config(p, broker_conf, state, slots, dedicated, wrapper):
    isolation_dir = p / 'isolation'
    isolation_dir.mkdir(mode=0o755)
    isolation_dir.chmod(0o755)
    isolation = isolation_dir / 'isolation.sock'
    launch_conf = p / 'isolation.json'
    config = dict(
        bbs_uid=BBS,
        socket=str(isolation),
        socket_gid=BBS,
        broker_config=str(broker_conf),
        state_dir=str(state),
        slots=slots,
    )
    doors = p / 'doors.conf'
    if dedicated:
        config['route'] = 'areapc88'
        legacy = p / 'legacy'
        legacy.write_text('#!/bin/sh\nprintf "LEGACY UID %s\\n" "$(id -u)"\n')
        legacy.chmod(0o755)
        doors.write_text(
            f'21|0|30|{legacy}|{p}|Legacy fixture\n'
            '26|0|30|-|-|AREA-PC88 - Multiplayer Lobby|none:4|route=areapc88\n'
        )
    else:
        doors.write_text(f'1|0|30|{wrapper}|{p}|Authenticated fixture|dorinfo1:2\n')
    launch_conf.write_text(json.dumps(config))
    doors.chmod(0o644)
    return isolation, launch_conf, doors


def _fixture_close_sessions(clients, bbs, cleanup_errors):
    for c in clients:
        with contextlib.suppress(OSError):
            c.close()
    if bbs:
        try:
            bbs.close()
        except Exception as error:
            cleanup_errors.append(('bbs', type(error).__name__))


def _fixture_stop_services(game, services, cleanup_errors):
    if game:
        game.terminate()
        game.join(5)
        if game.is_alive():
            game.kill()
            game.join(5)
            cleanup_errors.append(('game', 'stop timeout'))
    for process in services:
        if process.poll() is None:
            process.terminate()
        try:
            process.wait(timeout=5)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait(timeout=5)
            cleanup_errors.append(('service', 'stop timeout'))


def _fixture_reap_orphans(fixture_scope, slot_uids, processes, crash_marker):
    # Reclaim adopted fixture orphans before reading stderr pipes to EOF.
    fixture_scope.stop()
    for uid in slot_uids:
        for _ in range(50):
            if not processes(uid, terminate=sys.platform.startswith('linux')):
                break
            time.sleep(0.03)
        assert not processes(uid), 'fixture process cleanup failed'
    if crash_marker:
        assert crash_marker.read_bytes() == b'BUSY\n', 'orphan cleanup erased crash evidence'


def _fixture_read_diagnostics(services):
    for process in services:
        errors = process.stderr.read(2048)
        if errors:
            print('Service diagnostics:', errors.decode('utf8', 'replace'), flush=True)
        process.stderr.close()


def _new_game(backend, game_socket, endpoint, scripts, door_id, slot_uids):
    game = (
        backend.start_game(game_socket, endpoint, scripts)
        if backend
        else multiprocessing.Process(
            target=game_server,
            args=(game_socket, endpoint, scripts),
            kwargs={'door_id': door_id, 'slot_uids': slot_uids},
        )
    )
    return game


def _start_and_wait_for_game(game, game_socket, backend):
    if not backend:
        game.start()
    for _ in range(100):
        if game_socket.exists():
            break
        time.sleep(0.03)


def _check_slot_identities(bbs, clients, dedicated, door_id, slot_uids, game_socket):
    names = ('alice', 'bob', 'carol', 'dan') if dedicated else ('alice', 'bob')
    for member, (name, uid) in enumerate(zip(names, slot_uids), 1):
        c = Client(bbs.port)
        clients.append(c)
        c.until()
        c.send(('REGISTER ' + name + '\r\nfixture-password\r\n').encode())
        assert b'Logged in' in c.until()
        try:
            c.cmd('GAME', b'0:main] > ')
        except TimeoutError as error:
            raise AssertionError(('Door menu prompt', c.buf[-500:])) from error
        try:
            out = c.cmd(str(door_id), b'KEY> ')
        except (TimeoutError, AssertionError) as error:
            raise AssertionError(('isolated Door launch', c.buf[-2000:])) from error
        assert f'AUTH {member} UID {uid}'.encode() in out, out
    assert query(game_socket, {})['active'] == len(slot_uids)


def _check_dedicated_route(bbs, clients, game_socket, services, released):
    c = Client(bbs.port)
    clients.append(c)
    c.until()
    c.send(b'REGISTER erin\r\nfixture-password\r\n')
    assert b'Logged in' in c.until()
    listing = c.cmd('GAME', b'0:main] > ')
    assert b'Legacy fixture' in listing and b'AREA-PC88 - Multiplayer Lobby' in listing
    assert f'LEGACY UID {BBS}'.encode() in c.cmd('21', b'0:main] > ')
    assert b'Game unavailable' in c.cmd('26', b'0:main] > ')
    assert query(game_socket, {})['active'] == 4
    services[1].terminate()
    services[1].wait(timeout=10)
    for current in clients[:-1]:
        current.until(b'0:main] > ')
    wait_for(released, 'dedicated slot remained occupied after shutdown')
    assert b'Game unavailable' in c.cmd('26', b'0:main] > ')
    assert f'LEGACY UID {BBS}'.encode() in c.cmd('21', b'0:main] > ')
    print('PASS dedicated FreeBSD route: mixed catalog, separate UIDs, capacity and outage')


def _check_request_deadline(isolation, services, game_socket):
    # An authenticated BBS UID must not extend a request deadline by
    # trickling bytes. Existing two Doors/leases remain live throughout.
    slow_request = r'''
import select,socket,sys,time
with socket.socket(socket.AF_UNIX,socket.SOCK_STREAM) as s:
    s.settimeout(2);s.connect(sys.argv[1]);end=time.monotonic()+6
    result=b''
    while time.monotonic()<end:
        try:s.sendall(b' ')
        except BrokenPipeError:pass
        if select.select([s],[],[],.25)[0]:
            result+=s.recv(128)
            if b'ERR\n' in result:break
    assert b'ERR\n' in result,'partial request kept admission alive'
'''
    subprocess.run(
        [sys.executable, '-c', slow_request, str(isolation)],
        preexec_fn=identity(BBS),
        check=True,
        timeout=10,
    )
    assert services[1].poll() is None, 'partial request stopped supervisor'
    assert query(game_socket, {})['active'] == 2, 'partial request revoked existing games'


def _check_resize_and_mutations(clients, game_socket):
    # Transfer PTY resize and enforce game-side authority on each mutation.
    clients[0].send(bytes([255, 250, 31, 0, 100, 0, 30, 255, 240]))
    for _ in range(20):
        clients[0].send(b's')
        out = clients[0].until(b'KEY> ')
        if b'SIZE 100 30' in out:
            break
        time.sleep(0.05)
    assert b'SIZE 100 30' in out, out
    for client in clients:
        client.send(b'g')
        assert b'SAVED' in client.until(b'KEY> ')
        for key in (b'x', b'r'):
            client.send(key)
            assert b'DENIED' in client.until(b'KEY> ')
    assert query(game_socket, {})['players'] == [[1, 1], [2, 1]]


def _check_disconnect_and_exit(clients, processes, game_socket, released):
    clients[0].send(b'f')
    out = clients[0].until(b'KEY> ')
    child = int(re.search(rb'CHILD (\d+)', out)[1])
    assert child > 0, 'expected a detached child PID before disconnect'
    clients[0].close()
    for _ in range(100):
        if not processes(SLOT1):
            break
        time.sleep(0.03)
    assert not processes(SLOT1), 'detached child survived'
    assert query(game_socket, {})['active'] == 1
    clients[1].send(b'q')
    clients[1].until(b'0:main] > ')
    for _ in range(50):
        if query(game_socket, {})['active'] == 0:
            break
        time.sleep(0.03)
    assert query(game_socket, {})['active'] == 0
    wait_for(released, 'normal Door exit did not release reservations')


def _check_persistent_game(clients, game_socket):
    assert query(game_socket, {}) == {'active': 0, 'players': [[1, 1], [2, 1]]}
    out = clients[1].cmd('1', b'KEY> ')
    assert b'AUTH 2' in out
    clients[1].send(b'g')
    assert b'SAVED' in clients[1].until(b'KEY> ')
    assert query(game_socket, {})['players'] == [[1, 1], [2, 2]]


def _check_broker_recovery(
    clients, endpoint, services, released, game_socket, start_service, lobby
):
    # Losing the Broker must revoke a live Door, reclaim its descendants,
    # and deny new launches. Recovery cannot resurrect cached leases.
    clients[1].send(b'f')
    clients[1].until(b'KEY> ')
    broker_inode = endpoint.lstat().st_ino
    services[0].kill()
    services[0].wait(timeout=10)
    clients[1].until(b'0:main] > ')
    wait_for(released, 'Broker death left live/reserved Door')
    assert query(game_socket, {}) == {'active': 0, 'players': [[1, 1], [2, 2]]}
    out = clients[1].cmd('1', b'0:main] > ')
    assert b'AUTH ' not in out, 'Broker outage bypassed authentication'
    wait_for(released, 'failed Broker launch retained a clean slot')
    # SIGKILL leaves a socket. Remove only this dead fixture generation,
    # after verifying identity and completion; never reset BUSY markers.
    st = endpoint.lstat()
    assert stat.S_ISSOCK(st.st_mode) and st.st_ino == broker_inode and st.st_uid == BROKER
    endpoint.unlink()
    recovered_broker = start_service(0)
    ready(endpoint, recovered_broker)
    assert query(game_socket, {}) == {'active': 0, 'players': [[1, 1], [2, 2]]}
    lobby()
    assert query(game_socket, {})['active'] == 1
    clients[1].send(b'x')
    assert b'DENIED' in clients[1].until(b'KEY> ')
    assert query(game_socket, {})['players'] == [[1, 1], [2, 2]]
    print(
        'PASS Broker SIGKILL/outage/restart: old leases denied, data retained, fresh login required',
        flush=True,
    )


def _check_supervisor_shutdown(clients, services, processes, game_socket, state):
    # Stopping the parent supervisor revokes live workers/leases and reaps
    # their detached children before the durable slots become reusable.
    clients[1].send(b'f')
    clients[1].until(b'KEY> ')
    services[1].terminate()
    services[1].wait(timeout=10)
    clients[1].until(b'0:main] > ')
    assert not processes(SLOT1) and not processes(SLOT2)
    assert query(game_socket, {})['active'] == 0
    assert all(file.stat().st_size == 0 for file in state.glob('slot-*'))


def _check_unavailable_slot(state, slots, slot_acquire, Rejected, clients):
    dirty = state / ('slot-' + str(SLOT1))
    dirty.write_bytes(b'BUSY\n')
    try:
        slot_acquire({'slots': [slots[0]], 'state_dir': str(state)}, 1, 0)
    except Rejected:
        pass
    else:
        raise AssertionError('uncertain crashed slot was reused')
    assert dirty.read_bytes() == b'BUSY\n'
    # No fallback to a same-UID Door when the isolation service is down.
    out = clients[1].cmd('1', b'0:main] > ')
    assert b'AUTH ' not in out
    # The hand-written dirty reservation above has never owned a process.
    # Restore only that synthetic value before exercising real crashes.
    with dirty.open('r+b') as lock:
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        lock.truncate(0)


def _check_policy_timeout(
    slots, launch_conf, start_launcher, lobby, clients, released, game_socket
):
    # A short policy deadline must revoke a live lease and stop detached
    # descendants even when the BBS listing advertises a longer duration.
    for slot in slots:
        slot['seconds'] = 3
    policy = json.loads(launch_conf.read_text())
    policy['slots'] = slots
    launch_conf.write_text(json.dumps(policy))
    launcher = start_launcher()
    lobby()
    clients[1].send(b'f')
    clients[1].until(b'KEY> ')
    clients[1].until(b'0:main] > ')
    wait_for(released, 'policy timeout left reserved/live Door')
    assert query(game_socket, {})['active'] == 0
    launcher.terminate()
    launcher.wait(timeout=10)
    for slot in slots:
        slot['seconds'] = 30
    policy['slots'] = slots
    launch_conf.write_text(json.dumps(policy))


def _check_supervisor_crashes(start_launcher, isolation, lobby, clients, released, game_socket):
    # SIGKILL bypasses the parent's finally. Its inherited watch pipe
    # must still revoke worker authority and reclaim detached games.
    for cycle in range(2):
        launcher = start_launcher()
        inode = isolation.lstat().st_ino
        lobby()
        clients[1].send(b'f')
        clients[1].until(b'KEY> ')
        launcher.kill()
        launcher.wait(timeout=5)
        clients[1].until(b'0:main] > ')
        wait_for(released, 'killed supervisor left live/reserved Door')
        assert query(game_socket, {})['active'] == 0
        assert query(game_socket, {})['players'] == [[1, 1], [2, 2]]
        # Explicit recovery of this fixture's orphan socket only, after
        # parent death and proven cleanup. Do not reset reservation files.
        st = isolation.lstat()
        assert stat.S_ISSOCK(st.st_mode) and st.st_ino == inode
        isolation.unlink()


def _check_worker_loss(start_launcher, lobby, clients, game_socket):
    # Losing the cleanup worker is different: revoke its lease, retain
    # BUSY, and refuse reuse while a detached game may still exist.
    launcher = start_launcher()
    worker = lobby()
    clients[1].send(b'f')
    clients[1].until(b'KEY> ')
    parent = subprocess.check_output(['ps', '-p', str(worker), '-o', 'ppid='], text=True).strip()
    assert parent == str(launcher.pid), 'fixture worker parent changed'
    os.kill(worker, signal.SIGKILL)
    clients[1].until(b'0:main] > ')
    wait_for(lambda: query(game_socket, {})['active'] == 0, 'dead worker lease survived')


def _check_crash_reservation(crash_marker, processes, slot_acquire, slots, state, Rejected):
    assert crash_marker.read_bytes() == b'BUSY\n', 'worker crash silently released reservation'
    assert processes(SLOT1), 'detached fixture did not survive worker loss'
    with crash_marker.open('rb') as lock:
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
    try:
        slot_acquire({'slots': [slots[0]], 'state_dir': str(state)}, 1, 0)
    except Rejected:
        pass
    else:
        raise AssertionError('real crashed worker slot reused')
    assert crash_marker.read_bytes() == b'BUSY\n'


def _fixture_scope(backend, dedicated, slot_uids):
    assert not dedicated or (sys.platform.startswith("freebsd") and backend is None)
    assert os.geteuid() == 0, 'isolated root fixture required'
    if sys.platform.startswith('freebsd'):
        assert (
            subprocess.check_output(['/sbin/sysctl', '-n', 'security.jail.jailed']).strip() == b'1'
        ), 'disposable jail required'
        assert subprocess.check_output(['/bin/hostname']).strip() == b'liner-ci.invalid', (
            'CI jail required'
        )
    else:
        assert sys.platform.startswith('linux'), 'unsupported isolation backend'
    # Dedicated IDs must be unused; refuse collisions rather than kill other tests.
    sys.path.insert(0, str(ROOT / 'scripts'))
    from door_isolation import processes
    from door_processes import Scope

    for uid in (BBS, BROKER, GAME, *slot_uids):
        assert not processes(uid), 'fixture UID already active'
    if sys.platform.startswith('freebsd'):
        freebsd_fixture_accounts(reuse=dedicated)
    # Reap only this test's descendants if a deliberately killed worker leaves
    # orphans. FreeBSD signalling stays within the kernel-owned reaper subtree.
    fixture_scope = Scope(SLOT1)
    return fixture_scope, processes


def _service_starter(p, scripts, broker_conf, launch_conf, backend, services):
    # Keep every generation in the caller's cleanup list, including a partially
    # started rc service if start() raises before returning to the scenario.
    commands = [
        (
            [sys.executable, str(scripts / 'door_broker.py'), '--config', str(broker_conf)],
            identity(BROKER, [GAME]),
        ),
        (
            [sys.executable, str(scripts / 'door_isolation.py'), '--config', str(launch_conf)],
            None,
        ),
    ]

    def start_service(index):
        if backend:
            process = backend.start_service(('broker', 'isolation')[index])
            services.append(process)
        elif sys.platform.startswith('freebsd'):
            process = RcProcess(
                ('broker', 'isolation')[index], (broker_conf, launch_conf)[index], p
            )
            services.append(process)
            process.start()
        else:
            args, pre = commands[index]
            process = subprocess.Popen(
                args, preexec_fn=pre, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE
            )
            services.append(process)
        return process

    return start_service


def _start_fixture_services(start_service, services, endpoint, isolation):
    for index in range(2):
        start_service(index)
    ready(endpoint, services[0])
    ready(isolation, services[1])
    if isinstance(services[1], RcProcess):
        services[1].restart()
        ready(isolation, services[1])


def _start_fixture_bbs(backend, runtime, data, doors, isolation, dedicated):
    return (backend.server if backend else Server)(
        str(runtime),
        data / 'notes',
        preexec_fn=identity(BBS),
        members=data / 'members',
        menu=True,
        telnet=True,
        language='en',
        options=[
            '--doors',
            str(doors),
            '--areapc88-isolation-socket' if dedicated else '--door-isolation-socket',
            str(isolation),
        ],
    )


def run(binary, backend=None, *, dedicated=False):
    door_id = 26 if dedicated else 1
    slot_uids = (SLOT1, SLOT2, 64506, 64507) if dedicated else (SLOT1, SLOT2)
    fixture_scope, processes = _fixture_scope(backend, dedicated, slot_uids)
    with tempfile.TemporaryDirectory(
        prefix='ln-broker-',
        dir=backend.path
        if backend
        else ('/var/run' if sys.platform.startswith('freebsd') else '/run'),
    ) as tmp:
        p = Path(tmp)
        p.chmod(0o755)
        scripts, runtime = _fixture_programs(p, binary)
        data, state, endpoint, game_socket = _fixture_directories(p)
        broker_conf = _fixture_broker_config(p, endpoint, slot_uids, door_id)
        wrapper = _fixture_game(p, game_socket, data)
        slots = _fixture_slots(p, slot_uids, door_id, wrapper, dedicated)
        isolation, launch_conf, doors = _fixture_launcher_config(
            p, broker_conf, state, slots, dedicated, wrapper
        )
        services = []
        start_service = _service_starter(p, scripts, broker_conf, launch_conf, backend, services)
        launch_conf.chmod(0o600)
        if backend:
            backend.prepare(p, broker_conf, launch_conf, slots)
        clients = []
        bbs = None
        game = None
        crash_marker = None

        def released():
            return all(slot_released(state, uid, processes) for uid in slot_uids)

        def start_launcher():
            process = start_service(1)
            ready(isolation, process)
            return process

        def lobby():
            wait_for(released, 'previous Door cleanup not complete')
            out = clients[1].cmd('1', b'KEY> ')
            assert b'AUTH 2 UID 64504' in out, 'wrong member or reused occupied slot'
            match = re.search(rb'WORKER (\d+)', out)
            assert match, 'missing fixture worker identity'
            return int(match[1])

        try:
            _start_fixture_services(start_service, services, endpoint, isolation)
            game = _new_game(backend, game_socket, endpoint, scripts, door_id, slot_uids)
            _start_and_wait_for_game(game, game_socket, backend)
            assert game_socket.exists()
            bbs = _start_fixture_bbs(backend, runtime, data, doors, isolation, dedicated)
            _check_slot_identities(bbs, clients, dedicated, door_id, slot_uids, game_socket)
            if dedicated:
                _check_dedicated_route(bbs, clients, game_socket, services, released)
                return
            _check_request_deadline(isolation, services, game_socket)
            _check_resize_and_mutations(clients, game_socket)
            _check_disconnect_and_exit(clients, processes, game_socket, released)
            # Game server restart preserves data, but cannot keep cached authority.
            game.terminate()
            game.join(5)
            assert not game.is_alive()
            game_socket.unlink()
            game = _new_game(backend, game_socket, endpoint, scripts, door_id, slot_uids)
            _start_and_wait_for_game(game, game_socket, backend)
            _check_persistent_game(clients, game_socket)
            _check_broker_recovery(
                clients, endpoint, services, released, game_socket, start_service, lobby
            )
            _check_supervisor_shutdown(clients, services, processes, game_socket, state)
            from door_isolation import slot_acquire, Rejected

            _check_unavailable_slot(state, slots, slot_acquire, Rejected, clients)

            _check_policy_timeout(
                slots, launch_conf, start_launcher, lobby, clients, released, game_socket
            )

            _check_supervisor_crashes(
                start_launcher, isolation, lobby, clients, released, game_socket
            )

            _check_worker_loss(start_launcher, lobby, clients, game_socket)
            crash_marker = state / ('slot-' + str(SLOT1))
            _check_crash_reservation(crash_marker, processes, slot_acquire, slots, state, Rejected)
        finally:
            cleanup_errors = []
            _fixture_close_sessions(clients, bbs, cleanup_errors)
            _fixture_stop_services(game, services, cleanup_errors)
            _fixture_reap_orphans(fixture_scope, slot_uids, processes, crash_marker)
            _fixture_read_diagnostics(services)
            assert not cleanup_errors, cleanup_errors
    print(
        'PASS isolated Door: identity/ACL, PTY, persistence, graceful stop, policy deadline, repeated supervisor SIGKILL, worker SIGKILL revocation and durable refusal'
    )


if __name__ == '__main__':
    run(str(Path(sys.argv[1]).resolve()), dedicated=sys.argv[2:] == ['--dedicated'])
