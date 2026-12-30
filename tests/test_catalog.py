import concurrent.futures
import pathlib
import sys
import tempfile
from runtime_startup_fixture import probe_startup
from test_runtime import Client
from test_board import Server, post, read
from test_members import auth, mark, unread
from test_notes import page

CONFIG = '''# id|parent|read|write|title
1|0|all|member|Public
2|1|member|member|Members
3|2|u1|u1|Private
4|3|all|member|Private child
5|1|all|u1|Notices
6|1|all|none|Read only
7|0|all|member|Other
'''


def switch(c, id):
    c.send(f'BOARD {id}\n'.encode())
    assert c.line().startswith(f'BOARD {id} '.encode())


def denied(c, cmd, message):
    c.send((cmd + '\n').encode())
    c.expect(message)


def boards(c):
    result = []
    cursor = 1
    while cursor:
        _, rows, cursor = page(c, f'BOARDS {cursor}')
        result += rows
    return result


def shared_paths():
    # Two leaves join the same forward chain, well beyond one listing page.
    chain = ''.join(f'{n}|{n + 1}|all|member|Deep{n}\n' for n in range(10, 1024))
    return (
        CONFIG
        + '8|10|all|member|First leaf\n9|10|all|member|Second leaf\n'
        + chain
        + '1024|7|all|member|Top\n'
    )


def board_ids(client):
    return [int(row.strip().split()[0][1:]) for row in boards(client)]


def provision_accounts(binary, data, users):
    # Provision actual accounts before an ACL can grant their immutable IDs.
    server = Server(binary, data, members=users)
    alice, bob = Client(server.port), Client(server.port)
    try:
        auth(alice, 'alice', True)
        auth(bob, 'bob', True)
        assert post(alice, 'public', 'public body') == 1
    finally:
        alice.close()
        bob.close()
        server.close()


def check_board_visibility(alice, bob, guest):
    auth(alice, 'alice')
    auth(bob, 'bob')
    alice.send(b'ACCOUNT\n')
    alice.expect(b'ACCOUNT 1 alice')
    bob.send(b'ACCOUNT\n')
    bob.expect(b'ACCOUNT 2 bob')
    assert board_ids(alice) == [1, 2, 3, 4, 5, 6, 7]
    assert board_ids(bob) == [1, 2, 5, 6, 7]
    assert board_ids(guest) == [1, 5, 6, 7]
    for client in (bob, guest):
        denied(client, 'BOARD 3', b'ERR board unavailable')
        denied(client, 'BOARD 4', b'ERR board unavailable')
    denied(guest, 'BOARD 2', b'ERR board unavailable')


def check_posting_permissions(alice, bob):
    ids = {}
    for board in [2, 3, 4, 5, 7]:
        switch(alice, board)
        ids[board] = post(alice, f'board-{board}', f'body-{board}')
    switch(alice, 6)
    denied(alice, 'POST forbidden', b'ERR posting denied')
    switch(bob, 5)
    denied(bob, 'POST forbidden', b'ERR posting denied')
    assert read(bob, ids[5])[1] == 'board-5'
    return ids


def check_cross_board_access(bob, ids):
    switch(bob, 1)
    for command in [
        f'READ {ids[3]}',
        f'TREE {ids[3]}',
        f'SEEN {ids[3]}',
        f'UNSEEN {ids[3]}',
        f'NEW {ids[3]}',
        f'UNREAD {ids[3]}',
    ]:
        denied(bob, command, b'ERR no article')
    denied(bob, f'REPLY {ids[3]} leak', b'ERR no parent')
    _, rows, _ = page(bob, 'LIST')
    assert len(rows) == 1 and rows[0].startswith(b'1 ')
    _, rows, _ = page(bob, 'NOTES')
    assert len(rows) == 1 and rows[0].startswith(b'#1 ')
    assert unread(bob) == [1]
    switch(bob, 2)
    assert unread(bob) == [ids[2]]
    mark(bob, ids[2])
    assert unread(bob) == []
    switch(bob, 7)
    assert unread(bob) == [ids[7]]


def check_next_board_scan(bob, guest, ids):
    # Cross-board discovery skips private boards and wraps without marking.
    denied(guest, 'NEXTBOARD', b'ERR login required')
    bob.send(b'NEXTBOARD\n')
    bob.expect(b'BOARD 1 Public')
    bob.send(b'NEXTBOARD\n')
    bob.expect(b'BOARD 5 Notices')
    bob.send(b'NEXTBOARD\n')
    bob.expect(b'BOARD 7 Other')
    assert unread(bob) == [ids[7]]
    counts = {int(row.strip().split()[0][1:]): row for row in boards(bob)}
    assert b'unread=0 ' in counts[2] and b'unread=1 ' in counts[5]
    assert 3 not in counts and 4 not in counts
    denied(bob, 'PARENT', b'ERR no current article')


def check_private_read_after_logout(alice, ids):
    switch(alice, 3)
    alice.send(b'LOGOUT\n')
    alice.expect(b'LOGGED OUT')
    denied(alice, f'READ {ids[3]}', b'ERR no article')


def check_parallel_unread_counts(bob):
    switch(bob, 2)
    assert len(unread(bob)) == 4
    switch(bob, 7)
    assert len(unread(bob)) == 5


def check_concurrent_posts(server, bob):
    def add(i):
        client = Client(server.port)
        try:
            auth(client, 'bob')
            switch(client, 2 if i % 2 == 0 else 7)
            return post(client, f'parallel-{i}', 'body')
        finally:
            client.close()

    with concurrent.futures.ThreadPoolExecutor(max_workers=4) as pool:
        created = list(pool.map(add, range(8)))
    assert len(set(created)) == 8
    check_parallel_unread_counts(bob)
    print(
        'PASS: concurrent posts stay in selected boards; unread sets follow board selection'
    )


def check_unread_after_restart(binary, data, users, config):
    server = Server(binary, data, members=users, catalog=config)
    bob = Client(server.port)
    try:
        auth(bob, 'bob')
        check_parallel_unread_counts(bob)
    finally:
        bob.close()
        server.close()
    print('PASS: board membership and per-user read state survive restart')


def check_forward_parent_reference(binary, data, users, config):
    # A file may list children before their parents. A description remains optional.
    forward = CONFIG.replace(
        '2|1|member|member|Members\n3|2|u1|u1|Private\n',
        '3|2|u1|u1|Private|Private notes\n2|1|member|member|Members\n',
    )
    assert forward != CONFIG
    config.write_text(forward, encoding='utf-8')
    server = Server(binary, data, members=users, catalog=config)
    alice = Client(server.port)
    try:
        auth(alice, 'alice')
        assert board_ids(alice) == [1, 2, 3, 4, 5, 6, 7]
        switch(alice, 4)
    finally:
        alice.close()
        server.close()


def check_padded_ids(binary, data, users, config):
    padded = CONFIG.replace('3|2|u1|u1|', '0003|0002|u0001|u0001|')
    padded += '0008|0001|l00|l05+g0100|Padded\n'
    config.write_text(padded, encoding='utf-8')
    server = Server(binary, data, members=users, catalog=config)
    alice, bob = Client(server.port), Client(server.port)
    try:
        auth(alice, 'alice')
        auth(bob, 'bob')
        switch(alice, 3)
        denied(bob, 'BOARD 3', b'ERR board unavailable')
        switch(bob, 8)
    finally:
        alice.close()
        bob.close()
        server.close()
    print('PASS: zero-padded board, parent and ACL numbers retain their meaning')


def check_shared_paths(binary, data, users, config):
    deep = shared_paths()
    config.write_text(deep, encoding='utf-8')
    server = Server(binary, data, members=users, catalog=config)
    alice = Client(server.port)
    try:
        auth(alice, 'alice')
        switch(alice, 8)
        switch(alice, 9)
    finally:
        alice.close()
        server.close()
    return deep


def check_invalid_catalogs(binary, data, users, config, deep):
    before = data.read_bytes()
    user_before = users.read_bytes()
    invalid = [
        deep.replace('1024|7|all|member|Top', '1024|10|all|member|Top'),
        deep.replace('1024|7|all|member|Top\n', ''),
        CONFIG + '2|0|all|all|Duplicate\n',
        CONFIG.replace('3|2|', '3|4|'),
        CONFIG.replace('3|2|', '+3|2|'),
        CONFIG.replace('3|2|', '3|4294967298|'),
        CONFIG.replace('3|2|u1|', '3|2|u1x|'),
        CONFIG.replace('2|1|member|', '2|1|l06|'),
        CONFIG.replace('2|1|member|', '2|1|g101|'),
        CONFIG.replace('3|2|u1|u1|', '3|2|u1,|u1|'),
        CONFIG.replace('2|1|member|member|', '2|1|l1+g1+g01|member|'),
        CONFIG.replace('Read only', 'Read only|extra|field'),
        CONFIG.replace('Read only', 'Read only|bad\ttext'),
        CONFIG.replace('Read only', 'Read\x7fonly'),
        CONFIG.replace('Read only', 'Read only|bad\x7ftext'),
        CONFIG.replace('Read only', 'x' * 81),
        CONFIG.replace('Read only', 'Read only|' + 'x' * 321),
        CONFIG.replace('u1', 'u999'),
        CONFIG.replace('2|1|', '2|64|'),
        CONFIG.replace('7|0|all|member|Other\n', ''),
    ]
    for text in invalid:
        config.write_text(text, encoding='utf-8')
        result = probe_startup(binary, data, users, config)
        assert result.returncode != 0 and (
            b'catalog:' in result.stderr
            or b'board:' in result.stderr
            or b'board access:' in result.stderr
            or b'board policy:' in result.stderr
        ), result.stderr
        assert data.read_bytes() == before and users.read_bytes() == user_before
    print('PASS: shared forward paths, deep cycle and missing terminal parent')


def check_ancestor_revocation(binary, data, users, config):
    config.write_text(CONFIG.replace('3|2|u1|u1|', '3|2|none|none|'), encoding='utf-8')
    server = Server(binary, data, members=users, catalog=config)
    alice = Client(server.port)
    try:
        auth(alice, 'alice')
        denied(alice, 'BOARD 3', b'ERR board unavailable')
        denied(alice, 'BOARD 4', b'ERR board unavailable')
    finally:
        alice.close()
        server.close()
    print(
        'PASS: invalid ACL/cycle/missing stored board rejected unchanged; restart applies revocation'
    )


def run(binary):
    binary = str(pathlib.Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix='catalog-') as directory:
        root = pathlib.Path(directory)
        data = root / 'data'
        users = root / 'users'
        config = root / 'boards.conf'
        provision_accounts(binary, data, users)
        config.write_text(CONFIG, encoding='utf-8')
        server = Server(binary, data, members=users, catalog=config)
        alice, bob, guest = Client(server.port), Client(server.port), Client(server.port)
        try:
            check_board_visibility(alice, bob, guest)
            ids = check_posting_permissions(alice, bob)
            check_cross_board_access(bob, ids)
            check_next_board_scan(bob, guest, ids)
            check_private_read_after_logout(alice, ids)
            alice.close()
            alice = Client(server.port)
            auth(alice, 'alice')
            print(
                'PASS: hierarchy visibility, ancestor read inheritance, read-only and named-ID posting ACLs'
            )
            print(
                'PASS: direct ID, reply, tree and read-state operations cannot cross current board'
            )

            check_concurrent_posts(server, bob)
        finally:
            alice.close()
            bob.close()
            guest.close()
            server.close()
        check_unread_after_restart(binary, data, users, config)
        check_forward_parent_reference(binary, data, users, config)
        check_padded_ids(binary, data, users, config)
        deep = check_shared_paths(binary, data, users, config)
        check_invalid_catalogs(binary, data, users, config, deep)
        check_ancestor_revocation(binary, data, users, config)


if __name__ == '__main__':
    run(sys.argv[1])
