"""Two real BBSes and two separate mutually authenticated link daemons."""

import argparse
from contextlib import AsyncExitStack, asynccontextmanager
import asyncio
import hashlib
import json
import socket
import subprocess
import sys
import tempfile
import time
from pathlib import Path

from liner_test_paths import ROOT

sys.path.insert(0, str(ROOT))
sys.path.insert(0, str(ROOT / 'scripts'))
from connection_fixture import close_in_order
from test_board import Server
from webui.bridge import Bridge, response_data
import link_transport as tls
from link_fixture import register_connector, register_local_user


async def seed_withdrawal_cases(users, post):
    # A withdrawal predating activation exports no original body. A separate
    # live tree first converges over TLS, then its withdrawal hides the reply.
    await post(users[0], 'old parent', 'private withdrawn original')
    await users[0].command('WITHDRAW 1 CONFIRM')
    await post(users[0], 'live parent', 'parent to withdraw')
    await post(users[0], 'old reply', 'retained reply', 2)


def peer_config(local_dir, peer_dir, board, *, bbs_port, local_port, peer_port):
    def q(x):
        return json.dumps(str(x))

    return f'''[node]
identity = {q(local_dir / 'identity')}
database = {q(local_dir / 'link.sqlite')}
port = {local_port}
interval = 1
control_socket = {q(local_dir / 'control.sock')}
rotate_tls = true
[bbs]
port = {bbs_port}
login = "link"
password_file = {q(local_dir / 'secret')}
[[boards]]
id = "{board}"
local = 1
[[origins]]
certificate = {q(peer_dir / 'identity/identity.crt')}
boards = ["{board}"]
[[peers]]
certificate = {q(peer_dir / 'identity/identity.crt')}
boards = ["{board}"]
host = "127.0.0.1"
port = {peer_port}
'''


def configure_peers(reservations, dirs, configs, board, servers, services):
    # Keep both ephemeral ports bound while creating the configurations.
    # An early close allowed Solaris to reuse the port for the second peer
    # or for one of the BBS listeners during setup.
    for _ in range(2):
        reservation = socket.socket()
        reservations.append(reservation)
        reservation.bind(('127.0.0.1', 0))
    ports = [sock.getsockname()[1] for sock in reservations]
    assert len(set(ports)) == 2
    for i, d in enumerate(dirs):
        cfg = d / 'link.toml'
        configs.append(cfg)
        other = dirs[1 - i]

        cfg.write_text(
            peer_config(
                d,
                other,
                board,
                bbs_port=servers[i].port,
                local_port=ports[i],
                peer_port=ports[1 - i],
            ),
            encoding='utf8',
        )
        subprocess.run(
            [*services[i], 'check', '--config', str(cfg)], check=True, capture_output=True
        )


async def check_withdrawal_visibility(users, dirs, wait_for):
    async def has_reply():
        r = response_data((await users[1].command('READ 3'))['text']).get('article', {})
        return r.get('title') == 'old reply' and r.get('parent') == 2

    await wait_for(has_reply)

    async def withdrawn():
        return 'WITHDRAWN 1' in (await users[1].command('READ 1'))['text']

    await wait_for(withdrawn)
    await users[0].command('WITHDRAW 2 CONFIRM')

    async def hidden_reply():
        text = (await users[1].command('READ 3'))['text']
        return 'HIDDEN 3 PARENT 2' in text and 'retained reply' not in text

    await wait_for(hidden_reply)
    assert b'retained reply' in (dirs[1] / 'notes').read_bytes()


async def check_persistent_pause(daemons):
    peer = tls.certificate_node(daemons.dirs[0] / 'identity/identity.crt')[0]
    assert (await daemons.control(1, 'pause', [])) == {'error': 'Invalid link control request'}
    status = await daemons.control(1, 'pause', peer)
    assert status['peers'][0]['paused']
    daemons.stop(1)
    daemons.start(1)

    async def control_ready():
        return (daemons.dirs[1] / 'control.sock').exists()

    await daemons.wait_for(control_ready)
    assert (await daemons.control(1, 'status'))['peers'][0]['paused']
    assert not (await daemons.control(1, 'resume', peer))['peers'][0]['paused']
    assert (await daemons.control(1, 'retry', peer))['node']
    assert b'private withdrawn original' not in (daemons.dirs[1] / 'notes').read_bytes()


async def check_offline_retitle(users, post, daemons):
    # Peer unavailable: local accepted work persists, then converges on restart.
    daemons.stop(1)
    await post(users[0], 'offline post', 'queued body')
    await users[0].command('RETITLE 4 new title')
    await asyncio.sleep(2)
    daemons.start(1)

    async def renamed():
        return (
            response_data((await users[1].command('READ 4'))['text'])
            .get('article', {})
            .get('title')
            == 'new title'
        )

    await daemons.wait_for(renamed)


async def check_reverse_withdrawal(users, post, wait_for):
    # Verify the reverse route against the original publisher too. Check
    # visibility before withdrawal so a missing event cannot pass as removal.
    await post(users[1], 'return post', 'reverse direction')

    async def returned():
        article = response_data((await users[0].command('READ 6'))['text']).get('article', {})
        return article.get('title') == 'return post'

    await wait_for(returned)
    await users[1].command('WITHDRAW 6 CONFIRM')

    async def removed():
        return 'WITHDRAWN 6' in (await users[0].command('READ 6'))['text']

    await wait_for(removed)


async def check_cursor_replay_and_lock(daemons):
    before = (daemons.dirs[1] / 'notes').stat().st_size
    daemons.stop(1)
    peer = tls.certificate_node(daemons.dirs[0] / 'identity/identity.crt')[0]
    result = subprocess.run(
        [*daemons.services[1], 'reset-peer', '--config', str(daemons.configs[1]), peer],
        check=True,
        capture_output=True,
        text=True,
    )
    assert peer not in json.loads(result.stdout)['cursors']
    daemons.start(1)
    await asyncio.sleep(3)
    assert (daemons.dirs[1] / 'notes').stat().st_size == before
    status = subprocess.run(
        [*daemons.services[1], 'status', '--config', str(daemons.configs[1])],
        check=True,
        capture_output=True,
        text=True,
    )
    health = json.loads(status.stdout)
    assert health['pending'] == 0 and health['protocol'] == 2
    assert (await daemons.control(0, 'status'))['protocol'] == health['protocol']
    # Live daemon owns its lock, so maintenance must not reset its cursor.
    result = subprocess.run(
        [*daemons.services[1], 'reset-peer', '--config', str(daemons.configs[1]), peer],
        capture_output=True,
    )
    assert result.returncode != 0
    return health


async def _start_station_with_user(binary, d, servers, users):
    server = Server(
        binary,
        d / 'notes',
        members=d / 'members',
        telnet=True,
        options=['--link-accounts', str(d / 'accounts')],
    )
    servers.append(server)
    await register_local_user(server, users)


async def _check_sink_recovery(user, daemons, connector_pid, node_before):
    async def recovered():
        article = response_data((await user.command('READ 5'))['text']).get('article', {})
        return (
            article.get('title') == 'post while BBS is stopped'
            and (await daemons.control(1, 'status'))['pending'] == 0
        )

    await daemons.wait_for(recovered)
    assert daemons.processes[1].pid == connector_pid
    assert (await daemons.control(1, 'status'))['node'] == node_before


async def _check_peer_upgrade(upgraded, daemons, node_before):
    async def caught_up():
        article = response_data((await upgraded.command('READ 7'))['text']).get('article', {})
        return article.get('title') == 'during upgrade'

    await daemons.wait_for(caught_up)
    assert (await daemons.control(1, 'status'))['node'] == node_before
    assert 'WITHDRAWN 6' in (await upgraded.command('READ 6'))['text']


async def _check_reply_acknowledged(users, daemons):
    async def acknowledged():
        article = response_data((await users[0].command('READ 8'))['text']).get('article', {})
        if article.get('parent') != 7 or article.get('title') != 'after upgrade':
            return False
        for i in range(2):
            final = await daemons.control(i, 'status')
            assert final['protocol'] == 2
            if final['pending']:
                return False
        return True

    await daemons.wait_for(acknowledged)


def _station_commands(binary, peer_binary, link_cli, peer_script):
    service = (
        [str(link_cli)]
        if link_cli is not None
        else [sys.executable, str(ROOT / 'scripts/link_service.py')]
    )
    # Each daemon and its offline maintenance commands must use the same release.
    if peer_script is not None and (peer_binary is None or link_cli is not None):
        raise ValueError("A versioned peer needs its own BBS and source entry point")
    services = [
        service,
        service if peer_script is None else [sys.executable, '-E', str(peer_script)],
    ]
    binaries = (binary, binary if peer_binary is None else peer_binary)
    return binaries, services


async def _reconnect_station(runtime, d, old_port, servers, users):
    servers.append(
        Server(
            runtime,
            d / 'notes',
            members=d / 'members',
            telnet=True,
            port=old_port,
            options=['--link-accounts', str(d / 'accounts')],
        )
    )
    user = await Bridge('127.0.0.1', old_port).open()
    users.append(user)
    await user.command('LOGIN alice')
    await user.command('user-test-password')
    assert user.state['user'] > 0
    return user


class _LinkDaemons:
    """Run both connectors against the test's current launch settings, including upgrades."""

    def __init__(self, services, dirs, configs, logs):
        self.services = services
        self.dirs = dirs
        self.configs = configs
        self.logs = logs
        self.processes = [None, None]

    def start(self, i):
        self.processes[i] = subprocess.Popen(
            [*self.services[i], 'serve', '--config', str(self.configs[i])],
            stdout=self.logs[i],
            stderr=subprocess.STDOUT,
        )

    def stop(self, i):
        process = self.processes[i]
        if process is None:
            return
        process.terminate()
        try:
            process.wait(timeout=40)
        except subprocess.TimeoutExpired:
            # Reap only this fixture child. A forced shutdown must still fail the test.
            process.kill()
            process.wait(timeout=5)
            self.processes[i] = None
            raise
        self.processes[i] = None

    async def wait_for(self, test, seconds=45):
        deadline = time.monotonic() + seconds
        while time.monotonic() < deadline:
            if await test():
                return
            for proc in self.processes:
                if proc and proc.poll() is not None:
                    raise AssertionError('Link daemon exited')
            await asyncio.sleep(0.25)
        raise AssertionError('Link convergence timeout')

    async def control(self, i, action, peer=None):
        reader, writer = await asyncio.open_unix_connection(str(self.dirs[i] / 'control.sock'))
        try:
            writer.write(json.dumps(dict(action=action, peer=peer)).encode() + b'\n')
            await writer.drain()
            return json.loads(await reader.readline())
        finally:
            writer.close()
            await writer.wait_closed()


async def _post_article(user, title, body, parent=0):
    await user.command(f'REPLY {parent} {title}' if parent else 'POST ' + title)
    async with user.lock:
        await user.literal(body)
    assert 'SAVED' in (await user.command('.'))['text']


async def _restart_sink_with_pending_post(binary, servers, users, daemons):
    # Stopping only the sink BBS must not drop a signed event already pulled
    # from its peer. Restart the BBS on the same local endpoint with its data.
    old_port = servers[1].port
    connector_pid = daemons.processes[1].pid
    node_before = (await daemons.control(1, 'status'))['node']
    await users.pop().close()
    servers.pop().close()
    await _post_article(users[0], 'post while BBS is stopped', 'must survive in the pending queue')

    async def queued():
        return (await daemons.control(1, 'status'))['pending'] > 0

    await daemons.wait_for(queued)
    user = await _reconnect_station(binary, daemons.dirs[1], old_port, servers, users)

    await _check_sink_recovery(user, daemons, connector_pid, node_before)
    return old_port, node_before


async def _upgrade_peer_in_place(binary, servers, users, daemons, old_port, node_before):
    # Upgrade the older station in place, preserving its identity and cursors.
    # Article 7 arrives during downtime. A return reply must reference that
    # same article on the original sender after the peer has switched builds.
    daemons.stop(1)
    await users.pop().close()
    servers.pop().close()
    await _post_article(users[0], 'during upgrade', 'offline payload')
    daemons.services[1] = daemons.services[0]
    upgraded = await _reconnect_station(binary, daemons.dirs[1], old_port, servers, users)
    daemons.start(1)

    await _check_peer_upgrade(upgraded, daemons, node_before)
    await _post_article(upgraded, 'after upgrade', 'online again', 7)

    await _check_reply_acknowledged(users, daemons)


def _show_service_log(path):
    if path.exists():
        print(path.read_text())


@asynccontextmanager
async def _station_pair(p, binaries, services):
    """Own both stations through partial startup, restarts and peer replacement."""
    servers = []
    users = []
    logs = []
    configs = []
    dirs = []
    board = hashlib.sha256(b'link service test').hexdigest()
    reservations = []
    daemons = _LinkDaemons(services, dirs, configs, logs)

    try:
        for i in range(2):
            d = p / str(i)
            d.mkdir()
            dirs.append(d)
            tls.generate(d / 'identity', 'test ' + str(i))
            logs.append(open(d / 'service.log', 'wb'))
            await register_connector(binaries[i], d)
            await _start_station_with_user(binaries[i], d, servers, users)

        await seed_withdrawal_cases(users, _post_article)
        configure_peers(reservations, dirs, configs, board, servers, services)
        for i, reservation in enumerate(reservations):
            reservation.close()
            daemons.start(i)

        yield servers, users, dirs, daemons
    finally:
        # Register the current pair after any replacements. Unwind in the original
        # shutdown order, even when a stop, log read or client close fails.
        async with AsyncExitStack() as pending:
            pending.callback(close_in_order, servers)
            for user in reversed(users):
                pending.push_async_callback(user.close)
            if sys.exc_info()[0]:
                for d in reversed(dirs):
                    pending.callback(_show_service_log, d / 'service.log')
            pending.callback(close_in_order, logs)
            for i in reversed(range(len(daemons.processes))):
                pending.callback(daemons.stop, i)
            pending.callback(close_in_order, reservations)


async def exercise(binary, p, *, peer_binary=None, link_cli=None, peer_script=None):
    binaries, services = _station_commands(binary, peer_binary, link_cli, peer_script)
    async with _station_pair(p, binaries, services) as (servers, users, dirs, daemons):
        await check_withdrawal_visibility(users, dirs, daemons.wait_for)

        await check_persistent_pause(daemons)
        await check_offline_retitle(users, _post_article, daemons)

        old_port, node_before = await _restart_sink_with_pending_post(
            binaries[1], servers, users, daemons
        )
        await check_reverse_withdrawal(users, _post_article, daemons.wait_for)
        health = await check_cursor_replay_and_lock(daemons)
        print(
            'PASS separate link daemons: real BBS/mTLS with rotated TLS keys, persistent pause/resume/retry control, withdrawn historical parent, outage, restart, cursor reset/replay, maintenance lock'
        )
        checks = dict(
            protocol=health['protocol'],
            bidirectional=True,
            reply=True,
            withdrawal=True,
            restart=True,
        )
        if peer_script is not None:
            await _upgrade_peer_in_place(binary, servers, users, daemons, old_port, node_before)
            checks.update(
                peer_upgraded=True, node_preserved=True, catch_up=True, reply_after_upgrade=True
            )
            print('PASS peer upgrade: persistent node, withdrawal, catch-up and return reply')
        return checks


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('runtime', type=lambda path: Path(path).resolve(strict=True))
    parser.add_argument('--amd64-peer', type=lambda path: Path(path).resolve(strict=True))
    parser.add_argument(
        '--link-cli',
        type=lambda path: Path(path).resolve(strict=True),
        help='Run both link daemons via this installed package entry point',
    )
    args = parser.parse_args()
    if args.amd64_peer:
        for binary, elf_class, machine in ((args.runtime, 1, 3), (args.amd64_peer, 2, 62)):
            with binary.open('rb') as image:
                header = image.read(20)
            if header[:6] != b'\x7fELF' + bytes([elf_class, 1]) or header[
                18:20
            ] != machine.to_bytes(2, 'little'):
                parser.error('Expected an ELF32 i386 runtime and an ELF64 x86-64 peer')
    peer = {"peer_binary": str(args.amd64_peer)} if args.amd64_peer else {}
    with tempfile.TemporaryDirectory(prefix='link-service73-') as tmp:
        asyncio.run(exercise(str(args.runtime), Path(tmp), link_cli=args.link_cli, **peer))
    if args.amd64_peer:
        print('PASS mixed ELF32 and ELF64 BBS link peers')
