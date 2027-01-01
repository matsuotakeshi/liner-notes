"""Black-box socket checks. Runs the same probe on Windows and FreeBSD."""

from contextlib import ExitStack, closing, contextmanager
import math
import os
import pathlib
import socket
import subprocess
import sys
import tempfile
import time
import threading


def test_wait_timeout(name, default):
    """Bounded harness-only override; never accept an infinite CI wait."""
    value = float(os.environ.get(name, str(default)))
    if not math.isfinite(value) or not 0 < value <= 120:
        raise ValueError(f'{name} must be finite and between 0 and 120 seconds')
    return value


class Client:
    def __init__(self, port):
        self.sock = socket.create_connection(('127.0.0.1', port), timeout=2)
        try:
            self.buf = b''
            self.greeting = self.line()
            assert self.greeting.startswith(b'RTBBS-PROBE '), self.greeting
        except BaseException:
            # The caller cannot own the socket until the greeting succeeds.
            self.sock.close()
            raise

    def send(self, data):
        self.sock.sendall(data)

    def line(self):
        while b'\n' not in self.buf:
            data = self.sock.recv(8192)
            if not data:
                raise AssertionError('unexpected disconnect')
            self.buf += data
        line, self.buf = self.buf.split(b'\n', 1)
        return line.rstrip(b'\r')

    def expect(self, data):
        actual = self.line()
        assert actual == data, (actual, data)

    def expect_goodbye(self):
        self.expect(b'BYE')
        assert not self.buf and self.sock.recv(1) == b''

    def quit(self):
        self.send(b'QUIT\n')
        self.expect_goodbye()

    def close(self):
        self.sock.close()


def pipelined_echo(port):
    """Keep every reply intact as CRLF crosses receive windows and a peer quits."""
    client = Client(port)
    try:
        # Include CRLF in each wire length. TCP may split the stream anywhere.
        sizes = (511, 512, 513, 1023, 1024, 1025)
        payloads = [bytes([letter]) * (size - 7) for letter, size in enumerate(sizes, 65)]
        commands = b''.join(b'ECHO ' + payload + b'\r\n' for payload in payloads)
        client.send(commands + b'PING\r\nQUIT\r\n')
        for payload in payloads:
            client.expect(payload)
        client.expect(b'PONG')
        client.expect_goodbye()
    finally:
        client.close()
    print('PASS: pipelined echo boundaries and reply ordering')


def duplex_replies(port):
    """Keep sending new lines before reading the last replies of each batch."""
    client = Client(port)
    try:
        pending = []
        for batch in range(8):
            # Vary the line boundary relative to the transport's 512-byte receive window.
            lines = [f'{batch}-{i}:'.encode() + b'x' * (508 + i) for i in range(6)]
            client.send(b''.join(b'ECHO ' + line + b'\r\n' for line in lines))
            pending.extend(lines)
            for reply in pending[:-2]:
                client.expect(reply)
            pending = pending[-2:]
        client.send(b'PING\r\nQUIT\r\n')
        for reply in pending:
            client.expect(reply)
        client.expect(b'PONG')
        client.expect_goodbye()
    finally:
        client.close()
    print('PASS: duplex traffic preserves reply order through graceful close')


def pipelined_suffix(port):
    """Keep an unfinished line intact while consuming many shorter ones."""
    client = Client(port)
    try:
        # Leave the final line open until all complete replies have drained.
        items = [f'line-{i}'.encode() for i in range(48)]
        prefix = b'x' * 509
        client.send(b''.join(b'ECHO ' + item + b'\r\n' for item in items) + b'ECHO ' + prefix)
        for item in items:
            client.expect(item)
        client.send(b'-end\r\nPING\r\nQUIT\r\n')
        client.expect(prefix + b'-end')
        client.expect(b'PONG')
        client.expect_goodbye()
    finally:
        client.close()
    print('PASS: an unfinished input suffix survives earlier commands')


def split_text(port):
    """Preserve an unfinished multibyte line while draining prior replies."""
    client = Client(port)
    try:
        marker = '通信'.encode('utf-8')
        for split in (1, 2, 4, 5):
            prefix = b'x' * (512 - len(b'PING\r\nECHO ') - split)
            client.send(b'PING\r\nECHO ' + prefix + marker[:split])
            client.expect(b'PONG')
            client.send(marker[split:] + b'-end\r\nPING\n')
            client.expect(prefix + marker + b'-end')
            client.expect(b'PONG')
        client.quit()
    finally:
        client.close()
    print('PASS: fragmented UTF-8 input survives draining the preceding response')


def pipelined_timers(port):
    """A timer must wake on an idle socket and between buffered commands."""
    client = Client(port)
    try:
        client.send(b'WAIT 20\r\n')
        client.expect(b'WAITING')
        client.expect(b'AWAKE')
        payload = b'x' * 510
        client.send(b'WAIT 20\r\nECHO ' + payload + b'\r\nWAIT 20\r\nPING\r\nQUIT\r\n')
        for reply in (b'WAITING', b'AWAKE', payload, b'WAITING', b'AWAKE', b'PONG'):
            client.expect(reply)
        client.expect_goodbye()
    finally:
        client.close()
    print('PASS: idle and buffered timers, ordered replies and drained quit')


def _probe_clients(port, count):
    # Keep Client importable in the confined Door test without probe fixtures.
    from connection_fixture import connected_clients

    return connected_clients(Client, port, count)


def simultaneous_timers(port):
    """Several sleeping slots must resume buffered work without more input."""
    with _probe_clients(port, 4) as peers:
        for index, delay in enumerate((80, 20, 60, 40)):
            peers[index].send(f'WAIT {delay}\nECHO slot-{index}\nWAIT 15\nPING\nQUIT\n'.encode())
        # Assert ordering within each stream only. The OS can wake peers together.
        for index in (1, 3, 2, 0):
            peer = peers[index]
            marker = f'slot-{index}'.encode()
            for line in (b'WAITING', b'AWAKE', marker, b'WAITING', b'AWAKE', b'PONG'):
                peer.expect(line)
            peer.expect_goodbye()
    print('PASS: independent timers resume buffered replies and drain four closing slots')


def slot_counts(port, anchor):
    """WHO follows live sockets even when a gap opens below an existing slot."""
    with _probe_clients(port, 3) as peers:
        anchor.send(b'WHO\n')
        anchor.expect(b'WHO 4')
        peers[1].quit()
        peers[2].send(b'WHO\n')
        peers[2].expect(b'WHO 3')

        peers.append(Client(port))
        peers[3].send(b'WHO\n')
        peers[3].expect(b'WHO 4')
        # Both callbacks must still write to their own slot after the gap is filled.
        anchor.send(b'ECHO original\nWHO\n')
        peers[3].send(b'ECHO reused\nWHO\n')
        for peer, marker in ((peers[3], b'reused'), (anchor, b'original')):
            peer.expect(marker)
            peer.expect(b'WHO 4')
        peers[0].sock.shutdown(socket.SHUT_WR)
        assert peers[0].sock.recv(1) == b''
        anchor.send(b'WHO\n')
        anchor.expect(b'WHO 3')
        for index, remaining in ((3, 2), (2, 1)):
            peers[index].quit()
            anchor.send(b'WHO\n')
            anchor.expect(f'WHO {remaining}'.encode())
    print('PASS: online count across slot reuse, peer EOF and drained quit')


def slot_tail(port):
    """Keep the last socket live across holes, drain all slots and fill again."""
    with _probe_clients(port, 8) as peers:
        tail = peers[-1]
        for peer in peers[:-1]:
            peer.quit()
        tail.send(b'WHO\nWAIT 20\nECHO high\n')
        for reply in (b'WHO 1', b'WAITING', b'AWAKE', b'high'):
            tail.expect(reply)

        peers.append(Client(port))
        first = peers[-1]
        first.send(b'WHO\nECHO incom')
        first.expect(b'WHO 2')
        tail.quit()
        first.send(b'plete\nWHO\n')
        first.expect(b'incomplete')
        first.expect(b'WHO 1')
        first.quit()

        for number in range(1, 9):
            peers.append(Client(port))
            latest = peers[-1]
            assert latest.greeting != peers[number - 1].greeting
            latest.send(b'WHO\n')
            latest.expect(f'WHO {number}'.encode())
        for peer in reversed(peers[-8:]):
            peer.quit()
    print('PASS: highest live slot, empty listener and refill after draining')


def sparse_peers(port):
    """A few active sockets must keep their own replies among idle peers."""
    with _probe_clients(port, 8) as peers:
        for index in (0, 3, 7):
            peers[index].send(f'ECHO peer-{index}'.encode())
        for index in (7, 0, 3):
            peers[index].send(b'-done\nPING\n')
        for index in (3, 0, 7):
            peers[index].expect(f'peer-{index}-done'.encode())
            peers[index].expect(b'PONG')

        peers[3].quit()
        peers[7].send(b'WAIT 20\nECHO tail\n')
        peers[7].expect(b'WAITING')
        peers.append(Client(port))
        peers[-1].send(b'PING\n')
        peers[-1].expect(b'PONG')
        peers[7].expect(b'AWAKE')
        peers[7].expect(b'tail')
        for index in (1, 2, 4, 5, 6):
            peers[index].send(b'PING\n')
            peers[index].expect(b'PONG')
    print('PASS: sparse socket activity, timer and listener across a gap')


def _send_churn_lines(peers, turn):
    for index, peer in enumerate(peers):
        tag = f'{turn}-{index}'.encode()
        suffix = b'' if index % 2 else b'\r\nQUIT\r\n'
        peer.send(b'ECHO ' + tag + suffix)


def _check_churn_replies(peers, incoming, turn):
    for index, peer in enumerate(peers):
        tag = f'{turn}-{index}'.encode()
        if index % 2:
            peer.send(b'-tail\n')
            peer.expect(tag + b'-tail')
        else:
            peer.expect(tag)
            peer.expect_goodbye()
            # Move ownership before close so even a failed close cannot be repeated.
            peers[index] = incoming.pop(0)
            peer.close()


def listener_churn(port):
    """New connections must not consume pending bytes or hangups on older slots."""
    from connection_fixture import connection_group

    with connection_group() as incoming, _probe_clients(port, 4) as peers:
        for turn in range(9):
            _send_churn_lines(peers, turn)
            # Accepts can precede or follow the old sockets draining. Check
            # payloads and counts after EOF without assuming a slot number.
            for _ in range(2):
                incoming.append(Client(port))
            _check_churn_replies(peers, incoming, turn)
            for peer in peers[::2]:
                peer.send(b'PING\nWHO\n')
                peer.expect(b'PONG')
                peer.expect(b'WHO 4')
        for peer in peers:
            peer.quit()
    print('PASS: concurrent accepts, half-lines and drained disconnects')


def changing_peers(port):
    """An existing socket keeps its line as other slots disappear and rejoin."""
    anchor = Client(port)
    try:
        for number in range(4):
            prefix = f'anchor-{number}'.encode()
            anchor.send(b'PING\r\nECHO ' + prefix)
            anchor.expect(b'PONG')
            peer = Client(port)
            try:
                assert peer.greeting != anchor.greeting
                peer.send(b'ECHO peer\r\nQUIT\r\n')
                anchor.send(b'-done\r\n')
                peer.expect(b'peer')
                peer.expect_goodbye()
                anchor.expect(prefix + b'-done')
            finally:
                peer.close()
        anchor.send(b'QUIT\r\n')
        anchor.expect_goodbye()
    finally:
        anchor.close()
    print('PASS: client input and replies stay separate across changing peers')


def pipelined_reconnect(port):
    """A quit must drain prior replies before its slot can serve a new client."""
    previous = None
    for sequence in range(3):
        c = Client(port)
        try:
            assert c.greeting != previous
            previous = c.greeting
            payload = str(sequence).encode() + b'x' * 1018
            c.send(b'ECHO ' + payload + b'\r\nPING\r\nQUIT\r\n')
            c.expect(payload)
            c.expect(b'PONG')
            c.expect_goodbye()
        finally:
            c.close()
    print('PASS: multi-read input, ordered replies and fresh identity after pipelined quit')


def startup_rejection_cases():
    """Pair each argument list with a stderr prefix. Empty bytes require silent rejection."""
    limits = [
        '--max-articles',
        '2147483646',
        '--max-mail',
        '0',
        '--max-user-posts',
        '1',
        '--gather-count',
        '1000',
        '--level-seconds',
        '5:86400',
        '--idle-seconds',
        '86400',
        '--ssh-attempts',
        '65535',
        '--userlog-keep',
        '1000000',
        '--time-warning',
        '0',
        '--time-grace',
        '1000000',
        '--id-digits',
        '8',
    ]
    return [
        # Count limits and which error wins when several arguments are invalid.
        (['--max-articles', '2147483647', '--id-mode', 'bad'], b'invalid count limit'),
        (['--menu', '--max-mail', '+1'], b'invalid count limit'),
        (['--max-user-posts', '2147483647'], b'invalid count limit'),
        (['--max-articles', '0', '--max-articles', ' 1'], b'invalid count limit'),
        (['--max-mail', '0002147483646', '--id-mode', 'bad'], b'id-mode:'),
        (['--max-mail', '4294967297'], b'invalid count limit'),
        (['--max-user-posts', ''], b'invalid count limit'),
        # Numeric syntax, overflow, timeouts and level-specific limits.
        (['--gather-count', '0001000', '--registration', 'bad'], b'registration:'),
        (['--gather-count', '1 '], b'gather-count:'),
        (['--ssh-timeout', '0' * 80 + '65535', '--registration', 'bad'], b'registration:'),
        (['--time-grace', '9' * 80, '--registration', 'bad'], b''),
        (['--level-seconds', '1:20x'], b''),
        (['--idle-seconds', '86401'], b'idle-seconds:'),
        (['--idle-seconds', '4294967296', '--id-mode', 'bad'], b'idle-seconds:'),
        (['--idle-seconds', '0', '--level-seconds', '0:0', '--id-mode', 'bad'], b'id-mode:'),
        (['--ssh-attempts', '65536', '--gather-count', 'bad'], b''),
        (['--userlog-keep', '1000001'], b''),
        (['--time-warning', '+1'], b''),
        (
            ['--idle-seconds', ' 30', '--level-seconds', '1: 20', '--max-mail', 'bad'],
            b'invalid count limit',
        ),
        (['--time-warning', '0', '--gather-count', '1001'], b'gather-count:'),
        (['--level-seconds', '6:0'], b''),
        (['--level-seconds', '5:86401'], b''),
        (['--time-grace', '1000001'], b''),
        (['--ssh-port', '65536'], b''),
        (['--ssh-timeout', '1x'], b''),
        # ID format and admission policy, including repeated options.
        (['--id-digits', '01'], b''),
        (['--id-digits', '0', '--id-mode', 'bad'], b''),
        (['--id-digits', '9', '--id-mode', 'bad'], b''),
        (['--id-digits', '1', '--id-digits', '8', '--id-mode', 'bad'], b'id-mode:'),
        (['--id-mode', 'bad'], b'id-mode:'),
        (['--registration-form', 'Simple'], b'registration-form: simple|detailed required'),
        (['--registration-form', 'detailed', '--registration-form', ''], b'registration-form:'),
        (['--registration', 'Open', '--id-mode', 'bad'], b'registration: open|approval|closed'),
        (['--id-mode', 'AUTO', '--registration', 'bad'], b'id-mode: free|auto required'),
        (['--registration', 'approval ', '--registration-form', 'simple'], b'registration:'),
        (
            [
                '--registration',
                'closed',
                '--registration-form',
                'detailed',
                '--registration',
                'approval',
                '--registration-form',
                'simple',
                '--registration',
                'open',
                '--max-mail',
                'bad',
            ],
            b'invalid count limit',
        ),
        # Flags and option values that can themselves look like flags.
        (['--telnet', '--idle-seconds', '+1'], b'idle-seconds:'),
        (['--disable', 'chat', '--disable', 'mail', '--disable', 'x'], b'disable:'),
        (['--disable', 'vault', '--display-theme', ''], b'invalid --display-theme'),
        (['--disable', '--display-ansi', '--charset', 'bad'], b'disable:'),
        (['--display-theme', 'CONTRAST', '--charset', 'invalid'], b'invalid --charset:'),
        (['--charset', 'utf-8', '--disable', 'Mail'], b'disable:'),
        (['--door-isolation-socket', 'relative', '--disable', 'bad'], b'Door isolation'),
        (['--areapc88-isolation-socket', 'relative', '--disable', 'bad'], b'AREA-PC88'),
        (['--ssh-host-key', '--menu', '--id-mode', 'bad'], b'id-mode:'),
        (['--zmodem-helper', '--idle-seconds', '--registration', 'bad'], b'registration:'),
        (['--telnet', '--charset', 'UTF-8', '--charset', 'unknown'], b'invalid --charset:'),
        (['--charset', 'invalid', '--display-theme', 'unknown'], b'invalid --charset:'),
        (['--idle-seconds', '0', '--idle-seconds', '-1'], b'idle-seconds:'),
        (['--display-ansi', '--userlog-public', '--menu', '--level-seconds', '6:5'], b''),
        (['--display-theme'], b'invalid option;'),
        (['--display-dir'], b'invalid option;'),
        (['--banner', '--menu', '--unknown'], b'invalid option;'),
        # Accept the valid boundary values before rejecting the last option.
        (
            [*limits, '--id-mode', 'auto', '--id-mode', 'free', '--registration', 'bad'],
            b'registration:',
        ),
    ]


def startup_options(binary):
    """Reject the first invalid argument, before opening any listeners or stores."""
    for args, reason in startup_rejection_cases():
        result = subprocess.run(
            [str(pathlib.Path(binary).resolve()), *args], capture_output=True, timeout=10
        )
        assert result.returncode == 2 and not result.stdout, (args, result)
        assert result.stderr.startswith(reason) if reason else not result.stderr, (args, result)
    print('PASS: startup option bounds, flag consumption and first rejection')


def check_endpoint_rejection(root, command, reason, context):
    result = subprocess.run(command, capture_output=True, timeout=10)
    assert result.returncode == 2 and not result.stdout, (context, result)
    assert result.stderr.splitlines()[-1].startswith(reason), (context, result)
    assert not list(root.iterdir()), (context, list(root.iterdir()))


def endpoint_before_storage(binary):
    """Validate the argument count and bind address before creating any site files."""
    executable = str(pathlib.Path(binary).resolve())
    with tempfile.TemporaryDirectory() as directory:
        root = pathlib.Path(directory)
        args = [executable, '--bind', 'invalid', '--database', str(root / 'site.db')]
        files = [str(root / name) for name in ('board', 'members', 'catalog', 'extra')]
        # A valid positional port reaches address validation, even with an empty
        # file name. Keep the historical decimal strtol syntax for this port.
        invalid_bind = b'invalid --bind address:'
        usage = b'usage: runtime '
        cases = [(['0', *files[:n]], invalid_bind if n <= 3 else usage) for n in range(5)]
        cases.extend(
            [
                (['65535', '', '', ''], invalid_bind),
                ([' +0023'], invalid_bind),
                (['-0'], invalid_bind),
                ([], usage),
                ([''], usage),
                (['23 '], usage),
                (['0x10'], usage),
                (['-1'], usage),
                (['65536'], usage),
                (['9' * 32], usage),
            ]
        )
        for positional, reason in cases:
            check_endpoint_rejection(root, [*args, *positional], reason, positional)
        ssh_error = b'SSH requires members, a host key and numeric IPv4 bind'
        for address in ('localhost', '::1', '256.0.0.1', '127.0.0.1:23'):
            ssh = ['--ssh-port', '2222', '--ssh-host-key', files[3], '--ssh-bind', address]
            for bind, reason in ((address, invalid_bind), ('127.0.0.1', ssh_error)):
                command = [executable, '--bind', bind, *ssh, '0', *files[:2]]
                check_endpoint_rejection(root, command, reason, command)
    print('PASS: endpoint validation precedes database and positional file setup')


def site_display_failures(binary):
    """Legacy screens load in two phases. Neither should open a board on failure."""
    executable = str(pathlib.Path(binary).resolve())
    with tempfile.TemporaryDirectory() as directory:
        root = pathlib.Path(directory)
        (root / 'bad').write_bytes(b'\xff')
        login = root / 'login'
        login.mkdir()
        (login / 'welcome.txt').write_bytes(b'\xff')
        menu = ['--menu-dir', 'missing-menus']
        help_dir = ['--help-dir', 'missing-help']
        (root / 'invalid-limits').write_bytes(b'connections=0\n')
        (root / 'valid-limits').write_bytes(b'connections=2\n')
        limits = ['--limits', 'invalid-limits']
        bad_id = ['--id-prefix', '!']
        bad_zone = ['--timezone', 'LinerNotes/UnknownZone']
        banner = ['--banner', 'bad']
        welcome = ['--login-text-dir', 'login', *banner]
        site = ['--sysinfo', 'bad', *welcome]
        cases = [
            ([*menu, '--zmodem-helper', 'relative'], b'zmodem: requires an executable'),
            ([*bad_id, *help_dir, *menu], b'menus: cannot read'),
            ([*bad_id, *help_dir], b'help: cannot read'),
            ([*site, *bad_zone, *bad_id], b'invalid ID format'),
            ([*limits, '--id-first', '!'], b'invalid ID format'),
            ([*site, *bad_zone, *limits], b'limits: invalid configuration'),
            ([*site, *bad_zone, '--limits', 'valid-limits'], b'timezone: unknown IANA zone'),
            ([*site, *bad_zone], b'timezone: unknown IANA zone'),
            (site, b'site messages: invalid UTF-8'),
            (['--goodbye', 'bad', *welcome], b'site messages: invalid UTF-8'),
            (welcome, b'invalid login text files'),
            (banner, b'banner: invalid UTF-8'),
            ([], b'vault: requires initialized directory'),
        ]
        for args, reason in cases:
            result = subprocess.run(
                [executable, '--vault-dir', 'vault', *args, '0', 'board'],
                cwd=root,
                capture_output=True,
                timeout=10,
            )
            assert result.returncode == 2 and not result.stdout, (args, result)
            assert result.stderr.splitlines()[-1].startswith(reason), (args, result)
            assert not (root / 'board').exists() and not (root / 'vault').exists()
    print('PASS: legacy menus, identity, timezone and station messages before service startup')


def missing_member_file(binary):
    """Reject member-only settings before opening the board or any listener."""
    cases = [
        (['--admins', 'admins'], b'admins: requires board and member files'),
        (['--link-accounts', 'links'], b'link: invalid board/account allowlist'),
        (
            ['--ssh-port', '2222', '--ssh-host-key', 'host-key'],
            b'SSH requires members, a host key and numeric IPv4 bind',
        ),
        (['--ssh-port', '2222', '--admins', 'admins'], b'admins: requires board and member files'),
        (
            ['--admins', 'admins', '--vault-dir', 'vault'],
            b'vault: requires initialized directory and board/member files',
        ),
    ]
    executable = str(pathlib.Path(binary).resolve())
    with tempfile.TemporaryDirectory() as directory:
        board = pathlib.Path(directory) / 'board'
        for args, reason in cases:
            for files in ([], [str(board)]):
                result = subprocess.run(
                    [executable, *args, '0', *files], capture_output=True, timeout=10
                )
                assert result.returncode == 2 and not result.stdout, (args, files, result)
                assert result.stderr.splitlines()[-1:] == [reason], (args, files, result)
                assert not board.exists()
    print('PASS: member file requirement and service startup order with and without a board')


def ssh_before_journal(binary):
    """The port enables SSH. Only an enabled listener can reject setup before the journal."""
    executable = str(pathlib.Path(binary).resolve())
    port = ['--ssh-port', '2222']
    keys = ['--ssh-member-keys', 'missing-map']
    host = ['--ssh-host-key', 'missing-host-key']
    invalid = ['--ssh-bind', '::1']
    requires = b'SSH requires members, a host key and numeric IPv4 bind'
    setup = b'SSH setup failed:'
    journal = b'userlog: cannot open/lock/validate'
    cases = [
        ([*invalid, *keys], 1, journal),
        ([*host, *keys, *invalid], 1, journal),
        ([*port, *keys], 2, requires),
        ([*port, *keys, *host, *invalid], 2, requires),
        ([*port, *host], 2, setup),
        ([*keys, *host, *port], 2, setup),
    ]
    for args, status, reason in cases:
        with tempfile.TemporaryDirectory() as directory:
            root = pathlib.Path(directory)
            log = root / 'bad-log'
            log.write_bytes(b'bad')
            result = subprocess.run(
                [executable, *args, '--user-log', log.name, '0', 'board', 'members'],
                cwd=root,
                capture_output=True,
                timeout=10,
            )
            assert result.returncode == status and not result.stdout, (args, result)
            assert result.stderr.splitlines()[-1].startswith(reason), (args, result)
            assert log.read_bytes() == b'bad'
            if status == 2:
                assert list(root.iterdir()) == [log], (args, list(root.iterdir()))
    print('PASS: disabled SSH, listener prerequisites and setup failure before journal access')


def startup_log_failures(binary):
    """Check which journal is opened first without reaching the listener."""
    cases = [
        ([], ['board'], 'board.userlog', b'userlog'),
        ([], ['board', 'members'], 'members.userlog', b'userlog'),
        (['--user-log', 'other'], ['board', 'members'], 'other', b'userlog'),
        (['--user-log', '-'], ['board', 'members'], 'members.chatlog', b'chat log'),
        (['--user-log', '-', '--chat-log', 'other'], ['board'], 'other', b'chat log'),
        (['--chat-log', 'other'], [], 'other', b'chat log'),
        # Without a board, only the explicitly requested chat journal is opened.
        (['--user-log', 'other', '--chat-log', 'other'], [], 'other', b'chat log'),
    ]
    executable = str(pathlib.Path(binary).resolve())
    for args, files, name, label in cases:
        with tempfile.TemporaryDirectory() as directory:
            root = pathlib.Path(directory)
            log = root / name
            log.write_bytes(b'bad')
            options = [str(log) if arg == 'other' else arg for arg in args]
            paths = [str(root / path) for path in files]
            result = subprocess.run(
                [executable, *options, '0', *paths], capture_output=True, timeout=15
            )
            assert result.returncode == 1 and not result.stdout, (args, files, result)
            expected = label + b': cannot open/lock/validate'
            assert result.stderr.splitlines()[-1:] == [expected], (args, files, result)
            assert log.read_bytes() == b'bad'
            assert not (root / 'board.chatlog').exists()
            if label == b'userlog':
                assert not (root / 'members.chatlog').exists()
            else:
                assert not list(root.glob('*.userlog*'))
    print('PASS: startup log paths, disabled user log and journal failure order')


def _stop_probe(process):
    from connection_fixture import stop_peer

    try:
        process.terminate()
        process.wait(timeout=3)
    except subprocess.TimeoutExpired:
        # The probe permits a forced stop after its grace period.
        stop_peer(process, terminate_first=False)
    except BaseException:
        if process.poll() is None:
            stop_peer(process, terminate_first=False)
        raise
    errors = process.stderr.read()
    if errors:
        print(errors, file=sys.stderr)


@contextmanager
def probe(binary, env=None, *, options=(), files=()):
    # The confined Door consumer imports Client without the probe fixtures.
    from connection_fixture import connection_group, startup_lines

    process = subprocess.Popen(
        [str(pathlib.Path(binary).resolve()), *options, '0', *files],
        env=env,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
    )
    with ExitStack() as cleanup:
        cleanup.callback(process.stderr.close)
        cleanup.callback(process.stdout.close)
        cleanup.callback(_stop_probe, process)
        clients = cleanup.enter_context(connection_group())
        # Bound startup even if the executable never announces its port.
        startup = startup_lines(process.stdout, timeout=5)
        assert startup and startup[0].startswith('LISTEN 127.0.0.1 '), startup
        port = int(startup[0].split()[-1])
        yield port, clients


def listener_startup(binary):
    """Journal errors precede bind errors. A failed bind must leave the journal usable."""
    executable = str(pathlib.Path(binary).resolve())
    with tempfile.TemporaryDirectory() as directory, probe(binary) as (port, peers):
        anchor = Client(port)
        peers.append(anchor)
        root = pathlib.Path(directory)
        board = str(root / 'board')
        bad = root / 'invalid'
        bad.write_bytes(b'bad')
        valid = str(root / 'journal')
        for journal, reason in (
            (str(bad), b'userlog: cannot open/lock/validate'),
            (valid, f'listen setup failed: bind 127.0.0.1:{port}:'.encode()),
        ):
            result = subprocess.run(
                [executable, '--user-log', journal, str(port), board],
                capture_output=True,
                timeout=15,
            )
            assert result.returncode == 1 and not result.stdout, result
            assert reason in result.stderr, result
            anchor.send(b'PING\n')
            anchor.expect(b'PONG')
        assert bad.read_bytes() == b'bad'
        with probe(binary, options=('--user-log', valid), files=(board,)) as (retry, clients):
            client = Client(retry)
            clients.append(client)
            client.send(b'READ 1\n')
            client.expect(b'ERR no article')
            client.quit()
        anchor.quit()
    print('PASS: journal failure before bind, occupied listener and fresh startup')


def session_defaults(binary):
    """Each session receives the resolved station language and configured services."""
    with tempfile.TemporaryDirectory(prefix='runtime-defaults-') as directory:
        root = pathlib.Path(directory)
        board, members = str(root / 'board'), str(root / 'members')
        for files in ((), (board,), (board, members)):
            with probe(binary, options=('--lang', 'en'), files=files) as (port, peers):
                first = Client(port)
                peers.append(first)
                first.send(b'LANG ja\nPING\n')
                assert first.line().startswith('表示言語: ja'.encode())
                first.expect(b'PONG')
                second = Client(port)
                peers.append(second)
                second.send(b'LANG\nREAD 1\nREGISTER sample\n')
                assert second.line().startswith(b'Display language: en')
                second.expect(b'ERR no article' if files else b'ERR no board')
                second.expect(b'PASSWORD' if len(files) == 2 else b'ERR members disabled')
                first.quit()
                # The member-enabled station is still waiting for the second
                # client's password. The replacement must see both live slots.
                replacement = Client(port)
                peers.append(replacement)
                assert replacement.greeting == b'RTBBS-PROBE 3'
                replacement.send(b'WHO\n')
                replacement.expect(b'WHO 2')
                replacement.quit()
        # Reuse the vacated slot while the other connection is still in Japanese.
        options = ('--lang', 'en', '--ui-policy', 'MEMBERS', '--ui-allow', 'rtbbs,mmm')
        with probe(binary, options=options, files=(board, members)) as (port, peers):
            anchor = Client(port)
            peers.append(anchor)
            anchor.send(b'LANG ja\n')
            assert anchor.line().startswith('表示言語: ja'.encode())
            for _ in range(2):
                newcomer = Client(port)
                peers.append(newcomer)
                newcomer.send(b'UI\nUI mmm\nLANG\n')
                newcomer.expect(b'UI rtbbs / MEMBERS / DEFAULT rtbbs')
                newcomer.expect(b'  UI rtbbs')
                newcomer.expect(b'  UI mmm')
                newcomer.expect(b'UI selection is not permitted or unavailable.')
                assert newcomer.line().startswith(b'Display language: en')
                newcomer.quit()
            anchor.send(b'LANG\n')
            assert anchor.line().startswith('表示言語: ja'.encode())
            anchor.quit()
    print('PASS: station language, board and member defaults on later connections')


def early_input(binary):
    """Queue input before reading the greeting. Reuse the only slot after EOF."""
    env = {**os.environ, 'LINER_LIMIT_CONNECTIONS': '1'}
    with probe(binary, env) as (port, _):
        for session_id in range(1, 5):
            with socket.create_connection(('127.0.0.1', port), timeout=3) as peer:
                marker = f'first-{session_id}'.encode()
                peer.sendall(b'WHO\nECHO ' + marker + b'\nQUIT\n')
                with peer.makefile('rb') as stream:
                    assert stream.readline(128) == f'RTBBS-PROBE {session_id}\r\n'.encode()
                    assert stream.readline(128) == b'WHO 1\r\n'
                    assert stream.readline(128) == marker + b'\r\n'
                    assert stream.readline(128) == b'BYE\r\n'
                    assert not stream.read(1)
    print('PASS: early commands follow the greeting on each fresh single-slot session')


def _expect_capacity_rejection(port):
    with socket.create_connection(('127.0.0.1', port), timeout=2) as excess:
        try:
            assert excess.recv(1) == b''
        except ConnectionResetError:
            pass


def slot_capacity(binary):
    """Reject excess connections without disturbing a queued line or stealing a slot."""
    from connection_fixture import retire_client

    env = {**os.environ, 'LINER_LIMIT_CONNECTIONS': '3'}
    with probe(binary, env) as (port, peers):
        for session_id in range(1, 4):
            peers.append(Client(port))
            assert peers[-1].greeting == f'RTBBS-PROBE {session_id}'.encode()
        anchor = peers[1]
        for turn in range(6):
            tag = f'queued-{turn}'.encode()
            anchor.send(b'WHO\nECHO ' + tag)
            anchor.expect(b'WHO 3')
            _expect_capacity_rejection(port)
            slot = 2 if turn % 2 else 0
            old = peers[slot]
            old.quit()
            retire_client(peers, old)
            anchor.send(b'-tail\nWHO\n')
            anchor.expect(tag + b'-tail')
            anchor.expect(b'WHO 2')
            peers.insert(slot, Client(port))
            assert peers[slot].greeting != old.greeting
            # A rejected connection must not consume the next session ID.
            assert peers[slot].greeting == f'RTBBS-PROBE {turn + 4}'.encode()
            peers[slot].send(b'WHO\n')
            peers[slot].expect(b'WHO 3')
        for peer in peers:
            peer.quit()
    print('PASS: full table rejection, peer preservation and repeated slot reuse')


def deadline_output(binary):
    """Idle closure drains its notice. A hard limit without grace closes directly."""
    hard = ['--level-seconds', '0:1', '--time-warning', '0', '--time-grace', '0']
    for options, notice in [(['--idle-seconds', '1'], b'BYE idle timeout'), (hard, None)]:
        env = {**os.environ, 'LINER_LIMIT_CONNECTIONS': '1'}
        with probe(binary, env, options=options) as (port, peers):
            c = Client(port)
            peers.append(c)
            c.sock.settimeout(5)
            if notice:
                c.expect(notice)
            assert not c.buf and c.sock.recv(1) == b''
            # Both a drained notice and an immediate drop release the sole slot.
            fresh = Client(port)
            peers.append(fresh)
            assert fresh.greeting == b'RTBBS-PROBE 2'
    print('PASS: idle notice drains before EOF and a hard session limit sends no idle notice')


def decoder_slot_reuse(binary):
    """A decoder failure must release just its slot before the next accept."""
    with probe(binary, {**os.environ, 'LINER_LIMIT_CONNECTIONS': '2'}) as (port, peers):
        bad = Client(port)
        peers.append(bad)
        anchor = Client(port)
        peers.append(anchor)
        anchor.send(b'WHO\nECHO preserved')
        anchor.expect(b'WHO 2')
        bad.send(b'x' * 4097 + b'\nECHO discarded\n')
        try:
            assert bad.sock.recv(1) == b''
        except ConnectionResetError:
            pass  # The unread suffix can cause a reset.
        anchor.send(b'-tail\nWHO\n')
        anchor.expect(b'preserved-tail')
        anchor.expect(b'WHO 1')
        fresh = Client(port)
        peers.append(fresh)
        assert fresh.greeting != bad.greeting
        fresh.send(b'WHO\nPING\n')
        fresh.expect(b'WHO 2')
        fresh.expect(b'PONG')
        fresh.quit()
        anchor.quit()
    print('PASS: decoder failure releases one slot and preserves the other pending line')


def check_startup_and_limits(binary):
    startup_options(binary)
    endpoint_before_storage(binary)
    site_display_failures(binary)
    missing_member_file(binary)
    ssh_before_journal(binary)
    startup_log_failures(binary)
    listener_startup(binary)
    session_defaults(binary)
    early_input(binary)
    slot_capacity(binary)
    decoder_slot_reuse(binary)
    deadline_output(binary)


def check_raw_defaults(first):
    first.send(b'LANG\nUI\n')
    assert first.line().startswith('表示言語: ja'.encode())
    first.expect(b'UI rtbbs / FIXED / DEFAULT rtbbs')
    first.expect(b'  UI rtbbs')
    print('PASS: unconfigured RAW startup selects Japanese and the fixed RTBBS adapter')


def check_partial_input(first, peer):
    assert first.greeting != peer.greeting
    first.send(b'ECHO unfinished')
    peer.send(b'PING\r\nWHO\r\n')
    peer.expect(b'PONG')
    peer.expect(b'WHO 2')
    first.send(b'\r\n')
    first.expect(b'unfinished')
    print('PASS: partial input does not block another session')


def check_timer_isolation(first, peer):
    start = time.monotonic()
    first.send(b'WAIT 1200\r\nECHO after-wait\r\n')
    first.expect(b'WAITING')
    peer.send(b'PING\n')
    peer.expect(b'PONG')
    assert time.monotonic() - start < 0.8, 'other session blocked by timer'
    first.expect(b'AWAKE')
    assert time.monotonic() - start >= 1.1
    first.expect(b'after-wait')
    print('PASS: timer yields; queued commands resume in order')


def check_echo_sequence(peer):
    for i in range(50):
        peer.send(f'ECHO line-{i}\n'.encode())
        peer.expect(f'line-{i}'.encode())
    print('PASS: sequential command data remains intact')


def check_timer_reconnect(first, connect):
    first.send(b'WAIT 1200\n')
    first.expect(b'WAITING')
    fresh = connect(replacing=first)
    fresh.send(b'ECHO fresh\n')
    fresh.expect(b'fresh')
    time.sleep(1.3)
    fresh.send(b'PING\n')
    fresh.expect(b'PONG')
    print('PASS: disconnect/reconnect does not inherit old timer or input')


def check_overlong_input(connect, peer):
    bad = connect()
    bad.send(b'x' * 4097)
    try:
        assert bad.sock.recv(1) == b'', 'overlong unfinished input not disconnected'
    except ConnectionResetError:
        pass  # Early rejection can leave unread TCP bytes, resulting in RST.
    peer.send(b'PING\n')
    peer.expect(b'PONG')
    print('PASS: bounded input failure is isolated')


def _flood_slow_reader(slow, failures):
    try:
        for _ in range(10000):
            slow.send(b'ECHO ' + b'x' * 900 + b'\n')
    except (OSError, TimeoutError):
        pass
    except Exception as exc:
        failures.append(str(exc))


def _join_writer(writer):
    writer.join(3)
    assert not writer.is_alive(), 'slow reader writer did not exit'


def check_slow_reader(connect, peer):
    """Own the stalled connection until its writer has stopped."""
    failures = []
    # Close the socket before waiting, including when a peer assertion fails.
    with ExitStack() as writers, closing(connect()) as slow:
        writer = threading.Thread(target=_flood_slow_reader, args=(slow, failures), daemon=True)
        writer.start()
        writers.callback(_join_writer, writer)
        time.sleep(0.2)
        start = time.monotonic()
        for _ in range(10):
            peer.send(b'PING\n')
            peer.expect(b'PONG')
        assert time.monotonic() - start < 1, 'slow reader starved peer'
    assert not failures, failures
    print('PASS: stalled output/flood does not block peer')


def check_pipelines_and_peers(port):
    pipelined_echo(port)
    duplex_replies(port)
    pipelined_suffix(port)
    split_text(port)
    pipelined_timers(port)
    simultaneous_timers(port)
    changing_peers(port)
    sparse_peers(port)
    pipelined_reconnect(port)


def run(binary):
    from connection_fixture import retire_client

    check_startup_and_limits(binary)
    with probe(binary) as (port, clients):

        def connect(*, replacing=None):
            if replacing is not None:
                retire_client(clients, replacing)
            fresh = Client(port)
            clients.append(fresh)
            return fresh

        slot_tail(port)
        listener_churn(port)
        first = connect()
        slot_counts(port, first)
        check_raw_defaults(first)
        peer = connect()
        check_partial_input(first, peer)
        check_timer_isolation(first, peer)
        check_echo_sequence(peer)
        check_timer_reconnect(first, connect)
        check_overlong_input(connect, peer)
        check_slow_reader(lambda: Client(port), peer)
        peer.quit()
        print('PASS: graceful quit drains output')
        check_pipelines_and_peers(port)


if __name__ == '__main__':
    run(sys.argv[1])
