"""Activity Core through the unchanged RAW command adapter, both storage modes."""

from contextlib import closing, ExitStack
from pathlib import Path
import sys
import tempfile
from test_board import Server
from test_runtime import Client
from test_members import auth
from test_stage57 import through, gather
from test_stage58 import cmd, rows


def expect(c, command, expected):
    got = cmd(c, command)
    assert got == expected, (command, got, expected)


def member_events(admin):
    """Journal connection numbers are independent of runtime slots and session IDs."""
    result = rows(admin, 'USERLOG 2')
    assert result[0] == b'USERLOG' and result[-1].startswith(b'END NEXT '), result
    events = []
    for row in result[1:-1]:
        marker, _, connection, member, kind, _, _ = row.split()
        assert marker == b'USERROW' and member == b'2', row
        if kind != b'T':  # Elapsed time checkpoints are independent of login and logout.
            events.append((connection, kind))
    return events


def check_shared_account(server, admin):
    """Close each login differently while reusing the earlier slot."""
    with closing(Client(server.port)) as first, closing(Client(server.port)) as last:
        auth(first, 'bob')
        first_id, kind = member_events(admin)[0]
        assert kind == b'L'
        auth(last, 'bob')
        last_id, kind = member_events(admin)[0]
        assert kind == b'L' and last_id != first_id
        expect(first, 'LOGOUT', b'LOGGED OUT')
        first.quit()
        with closing(Client(server.port)) as replacement:
            auth(replacement, 'bob')
            new_id, kind = member_events(admin)[0]
            assert kind == b'L' and new_id not in (first_id, last_id)
            target = int(last.greeting.split()[1])
            expect(admin, f'DISCONNECT {target} CONFIRM', f'DISCONNECTED {target}'.encode())
            assert not last.sock.recv(1)
            expect(replacement, 'PING', b'PONG')
            replacement.quit()
    expected = [
        (new_id, b'E'),
        (last_id, b'E'),
        (new_id, b'L'),
        (first_id, b'O'),
        (last_id, b'L'),
        (first_id, b'L'),
    ]
    assert member_events(admin)[: len(expected)] == expected
    return expected


def run(binary, sqlite):
    with tempfile.TemporaryDirectory(prefix='activity-core-') as directory:
        root = Path(directory)
        admins = root / 'admins'
        store = root / 'notes'

        def start(extra=()):
            options = ['--gather-count', '2', *extra]
            if sqlite:
                options += ['--database', str(root / 'database.sqlite')]
            return Server(
                binary,
                store,
                members=root / 'members',
                language='en',
                admins=admins if admins.exists() else None,
                options=options,
            )

        with closing(start()) as server, ExitStack() as stack:
            a = stack.enter_context(closing(Client(server.port)))
            b = stack.enter_context(closing(Client(server.port)))
            auth(a, 'alice', True)
            auth(b, 'bob', True)
        admins.write_text('1\n', encoding='ascii')
        with closing(start()) as server, ExitStack() as stack:
            a = stack.enter_context(closing(Client(server.port)))
            b = stack.enter_context(closing(Client(server.port)))
            guest = stack.enter_context(closing(Client(server.port)))
            later = stack.enter_context(closing(Client(server.port)))
            auth(a, 'alice')
            auth(b, 'bob')
            for command in ('GATHER READ', 'USERLOG', 'USERTABLE', 'USERSTATS'):
                expect(guest, command, b'ERR login required')
            for command in (
                'CONNECTIONS',
                'ANNOUNCE denied',
                'DISCONNECT 999 CONFIRM',
                'SHUTDOWN 30 denied',
                'SHUTDOWN CANCEL',
            ):
                expect(b, command, b'ERR admin required')
                expect(guest, command, b'ERR admin required')
            for command, header, marker in (
                ('USERLOG', b'USERLOG', b'END NEXT'),
                ('USERTABLE', b'USERTABLE LOGIN LOGOUT SECONDS COUNT TRANSPORT', b'END NEXT'),
                ('USERSTATS', b'USERSTATS 2 LOGINS ', b'END USERSTATS'),
            ):
                own = rows(b, command, marker)
                assert own[0].startswith(header), own
                expect(b, command + ' ALL', b'ERR admin required')
                expect(b, command + ' 1', b'ERR admin required')
                expect(a, command + ' 999', b'ERR no member')
                shared = rows(a, command + ' ALL', marker)
                assert not any(x.startswith(b'ERR ') for x in shared), shared
            expect(b, 'HANDLE gather-handle', b'PROFILE SAVED')
            gather(a, 'discarded')
            gather(b, 'retained')
            gather(a, '新' * 70)
            a.send(b'GATHER READ\n')
            snapshot = through(a, b'GATHER END')
            assert b'discarded' not in snapshot and b'retained' in snapshot
            assert b'bob gather-handle' in snapshot and ('新' * 70).encode() in snapshot
            assert snapshot.endswith(b'GATHER END NEXT 0'), snapshot
            # Read-only end returns to commands; an empty write closes without posting.
            expect(a, 'PING', b'PONG')
            b.send(b'GATHER\n')
            through(b, b'GATHER END')
            assert b'70 characters' in b.line()
            expect(b, '//', b'CANCELLED')
            # Cancel and invalid input must not append a Gather record.
            b.send(b'GATHER\n')
            through(b, b'GATHER END')
            assert b'70 characters' in b.line()
            b.send(('新' * 71 + '\n').encode())
            assert b'70 characters' in b.line()
            expect(b, '/CANCEL', b'CANCELLED')
            a.send(b'GATHER READ\n')
            assert through(a, b'GATHER END') == snapshot
            connections = rows(a, 'CONNECTIONS', b'END CONNECTIONS')
            connection_id = int(guest.greeting.split()[1])
            guest_prefix = f'CONNECTION {connection_id} guest '.encode()
            guest_rows = [line for line in connections if line.startswith(guest_prefix)]
            assert len(guest_rows) == 1, connections
            address, port = guest.sock.getsockname()
            assert guest_rows[0].split()[5] == f'{address}:{port}'.encode(), guest_rows
            expect(a, 'ANNOUNCE activity-notice', b'ANNOUNCE SENT')
            expect(
                a, f'DISCONNECT {connection_id} CONFIRM', f'DISCONNECTED {connection_id}'.encode()
            )
            assert not guest.sock.recv(1)
            # A completed disconnect must not leave a second target or stale report row.
            expect(a, f'DISCONNECT {connection_id} CONFIRM', b'ERR no connection')
            current = rows(a, 'CONNECTIONS', b'END CONNECTIONS')
            assert not any(x.startswith(f'CONNECTION {connection_id} '.encode()) for x in current)
            other_id = int(b.greeting.split()[1])
            assert any(x.startswith(f'CONNECTION {other_id} '.encode()) for x in current)
            # The free slot must not end a sweep before the following live connection.
            later_id = int(later.greeting.split()[1])
            live = [int(line.split()[1]) for line in current if line.startswith(b'CONNECTION ')]
            assert live == [int(a.greeting.split()[1]), other_id, later_id], current
            # A hole in the poll set must not shift socket events to a different session.
            expect(later, 'PING', b'PONG')
            with closing(Client(server.port)) as replacement:
                replacement_id = int(replacement.greeting.split()[1])
                assert replacement_id not in live and replacement_id != connection_id
                later.send(b'PING\n')
                replacement.send(b'CONNECTIONS\n')
                assert later.line() == b'PONG'
                assert replacement.line() == b'ERR admin required'
                # A delayed disconnect still names the old identity, not the new slot owner.
                expect(a, f'DISCONNECT {connection_id} CONFIRM', b'ERR no connection')
                expect(replacement, 'PING', b'PONG')
                # Reuse the hole in slot order. Do not sort by ID or retain the old peer.
                reused = rows(a, 'CONNECTIONS', b'END CONNECTIONS')
                assert reused[0] == b'CONNECTIONS' and reused[-1] == b'END CONNECTIONS'
                fields = [row.split() for row in reused[1:-1]]
                assert [int(row[1]) for row in fields] == [
                    live[0],
                    other_id,
                    replacement_id,
                    later_id,
                ], reused
                address, port = replacement.sock.getsockname()
                assert fields[2][2:6] == [b'guest', b'BBS', b'RAW', f'{address}:{port}'.encode()]
                assert len(fields[2]) == 13 and all(x.isdigit() for x in fields[2][6:])
                expect(a, f'DISCONNECT {later_id} CONFIRM', f'DISCONNECTED {later_id}'.encode())
                assert not later.sock.recv(1)
                expect(replacement, 'PING', b'PONG')
            # The journal's connection number is independent of the runtime ID.
            login = rows(a, 'USERLOG 2')[1].split()
            assert login[0] == b'USERROW' and login[3:5] == [b'2', b'L'], login
            expect(a, f'DISCONNECT {other_id} CONFIRM', f'DISCONNECTED {other_id}'.encode())
            assert not b.sock.recv(1)
            closed = rows(a, 'USERLOG 2')
            ended = closed[1].split()
            assert ended[0] == b'USERROW' and ended[2:5] == [login[2], b'2', b'E'], closed
            assert closed[2].split() == login, closed
            expect(a, 'DISCONNECT 999999 CONFIRM', b'ERR no connection')
            expect(a, 'SHUTDOWN 30 activity-test', b'SHUTDOWN SCHEDULED 30')
            expect(a, 'SHUTDOWN CANCEL', b'SHUTDOWN CANCELLED')
        # Reload uses the same retained bodies/order and account identity.
        with closing(start()) as server, closing(Client(server.port)) as a:
            auth(a, 'alice')
            # A clean disconnect must survive replay without a crash recovery row.
            assert rows(a, 'USERLOG 2')[1:3] == closed[1:3]
            a.send(b'GATHER READ\n')
            assert through(a, b'GATHER END') == snapshot
        # Public and legacy compatibility modes admit all three report kinds,
        # but never give an anonymous connection access or confer admin effects.
        for policy in ('--userlog-public', '--rtbbs-member-policy'):
            with closing(start([policy])) as server, ExitStack() as stack:
                b = stack.enter_context(closing(Client(server.port)))
                guest = stack.enter_context(closing(Client(server.port)))
                auth(b, 'bob')
                for command in ('USERLOG', 'USERTABLE', 'USERSTATS'):
                    marker = b'END USERSTATS' if command == 'USERSTATS' else b'END NEXT'
                    for target in ('1', 'ALL'):
                        result = rows(b, command + ' ' + target, marker)
                        assert not any(x.startswith(b'ERR ') for x in result), result
                    expect(guest, command + ' ALL', b'ERR login required')
                expect(b, 'SHUTDOWN CANCEL', b'ERR admin required')
        with closing(start(['--gather-count', '0'])) as server, closing(Client(server.port)) as a:
            auth(a, 'alice')
            expect(a, 'GATHER READ', b'ERR feature disabled')
            # A hole and an unfinished command must not delay scheduled shutdown.
            with ExitStack() as clients:
                middle = clients.enter_context(closing(Client(server.port)))
                tail = clients.enter_context(closing(Client(server.port)))
                member = clients.enter_context(closing(Client(server.port)))
                auth(member, 'bob')
                last_login = rows(a, 'USERLOG 2')[1].split()
                assert last_login[3:5] == [b'2', b'L'], last_login
                middle.quit()
                tail.send(b'PING\nPI')
                tail.expect(b'PONG')
                expect(a, 'SHUTDOWN 1 activity-test', b'SHUTDOWN SCHEDULED 1')
                assert server.proc.wait(timeout=8) == 0
                for client in (a, tail, member):
                    assert not client.buf and not client.sock.recv(1)
        # A scheduled stop must record a clean end for the member beyond the hole.
        with closing(start()) as server, closing(Client(server.port)) as a:
            auth(a, 'alice')
            history = rows(a, 'USERLOG 2')
            assert history[1].split()[2:5] == [last_login[2], b'2', b'E'], history
            assert history[2].split() == last_login, history
            expected = check_shared_account(server, a)
        with closing(start()) as server, closing(Client(server.port)) as a:
            auth(a, 'alice')
            assert member_events(a)[: len(expected)] == expected
    print(
        'PASS: activity commands, retained Gather/restart, USERLOG policies, runtime controls; '
        + ('SQLite' if sqlite else 'journals')
    )


if __name__ == '__main__':
    binary = str(Path(sys.argv[1]).resolve())
    for sqlite in (False, True):
        run(binary, sqlite)
