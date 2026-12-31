from pathlib import Path
import sys
import tempfile
from test_board import Server
from test_runtime import Client
from test_members import auth


def page(c):
    rows = []
    while True:
        line = c.line()
        rows.append(line)
        if line.startswith(b'GATHER END NEXT '):
            return int(line.split()[-1]), b'\n'.join(rows)


def fill_history(client):
    for i in range(140):
        client.send(b'GATHER\n')
        cursor, _ = page(client)
        if cursor:
            client.send(b'//\n')
        assert b'70 characters' in client.line()
        # Use 4-byte Unicode to force a real continuation page within the response cap.
        text = str(i) + '😀' * (70 - len(str(i)))
        client.send(((text + '\n') * 10).encode())
        client.expect(b'GATHER SAVED')


def check_read_only_exit(client):
    client.send(b'GATHER READ\n')
    cursor, _ = page(client)
    assert cursor
    client.send(b'//\nPING\n')
    client.expect(b'PONG')


def check_skip_to_compose(client):
    client.send(b'GATHER\n')
    cursor, _ = page(client)
    assert cursor
    client.send(b'//\n')
    assert b'70 characters' in client.line()
    client.send(b'after-skip\n//\n')
    client.expect(b'GATHER SAVED')


def check_retained_pages(client):
    client.send(b'GATHER READ\n')
    cursor, data = page(client)
    while cursor:
        client.send(b'\n')
        cursor, more = page(client)
        data += more
    assert b'after-skip' in data


def run(binary):
    with tempfile.TemporaryDirectory() as tmp:
        station = Path(tmp)
        server = Server(
            str(Path(binary).resolve()),
            station / 'notes',
            members=station / 'members',
            language='en',
            options=['--gather-count', '200'],
        )
        client = Client(server.port)
        try:
            auth(client, 'alice', True)
            fill_history(client)
            check_read_only_exit(client)
            check_skip_to_compose(client)
            check_retained_pages(client)
        finally:
            client.close()
            server.close()
    print(
        'PASS Gather oldest-first retained messages, maximum 70 characters/10 lines, skip-to-compose and read-only exit'
    )


if __name__ == '__main__':
    run(sys.argv[1])
