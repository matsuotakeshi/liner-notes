"""CRLF must not cancel F; paged first article can enter continuous mode."""

from pathlib import Path
import sys
import tempfile
from test_board import Server, post
from test_runtime import Client
from member_fixture import login_member
from test_members import auth, PASSWORD
from test_mail import send
from test_telnet import Client as Telnet


def seed_scan_data(binary, station):
    server = Server(binary, station / 'notes', members=station / 'members', language='en')
    client = Client(server.port)
    try:
        auth(client, 'alice', True)
        for i in range(25):
            post(
                client,
                'continuous ' + str(i),
                '\n'.join('line ' + str(n) for n in range(25)) + f'\nLAST-{i}',
            )
        for i in range(3):
            send(client, 'alice', 'mail ' + str(i), 'MAIL-LAST-' + str(i))
    finally:
        client.close()
        server.close()


def login_with_pager(client):
    login_member(client, 'alice', PASSWORD)
    client.cmd('PAGER ON')
    client.cmd('PAGER SIZE 80 12')


def check_continuous_articles(client):
    client.cmd('SCAN ASC ALL * *', b'[Enter/Q/OFF]> ')
    client.send(b'F\r\n')
    out = client.until()
    assert b'LAST-24' in out, out[-500:]


def check_interrupted_scan(client):
    # Stop before output is queued for every article, even with a read in flight.
    client.cmd('SCAN ASC ALL * *', b'[Enter/Q/OFF]> ')
    client.send(b'F\r\n\x03')
    out = client.until()
    assert b'LAST-24' not in out, out[-500:]
    assert b'PONG' in client.cmd('PING')


def check_continuous_mail(client):
    client.cmd('PAGER OFF')
    client.cmd('MAIL SCAN', b'0 exit)> ')
    client.send(b'F\r\n')
    out = client.until(b'0 exit)> ')
    assert b'MAIL-LAST-2' in out, out
    client.cmd('MAIL EXIT')
    assert b'PONG' in client.cmd('PING')


def run(binary):
    binary = str(Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix='scan65-') as tmp:
        station = Path(tmp)
        seed_scan_data(binary, station)
        server = Server(
            binary,
            station / 'notes',
            members=station / 'members',
            menu=True,
            telnet=True,
            language='en',
        )
        client = Telnet(server.port)
        try:
            login_with_pager(client)
            check_continuous_articles(client)
            check_interrupted_scan(client)
            check_continuous_mail(client)
        finally:
            client.close()
            server.close()
    print(
        'stage65 Telnet F/CRLF, pager entry, Ctrl-C cancellation and mail continuous reading passed'
    )


if __name__ == '__main__':
    run(sys.argv[1])
