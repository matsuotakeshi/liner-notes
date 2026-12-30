"""Exclusive binary framing over raw TCP/Telnet, resume and normal-mode restoration."""

import hashlib
import pathlib
import subprocess
import sys
import tempfile
from test_board import Server
from test_runtime import Client
from test_members import auth, PASSWORD
from test_network_transfer import uploader, fails
from transfer_connectors import BinaryConnector, LineConnector, FrameProtocol


def prepare_member(ctl, vault, binary, data, users):
    subprocess.run([ctl, 'init', str(vault)], check=True, capture_output=True)
    server = Server(binary, data, members=users)
    client = Client(server.port)
    try:
        auth(client, 'alice', True)
    finally:
        client.close()
        server.close()


def start_transfer_server(binary, data, users, vault, telnet):
    server = Server(
        binary, data, members=users, vault=vault, telnet=telnet, menu=True, language='en'
    )
    return server


def write_binary_source(directory):
    payload = bytes(range(256)) * 13 + b'\r\n\x1b[2J\x7f\xff\x00'
    source = directory / 'source'
    source.write_bytes(payload)
    return payload, source


def interrupt_and_resume(server, source, directory, payload):
    def interrupted(done, total):
        if done >= 768:
            raise OSError('interrupted')

    args = ('127.0.0.1', server.port, 'alice', PASSWORD, source, directory / 'state.json')
    fails(
        lambda: uploader.upload(
            *args, connector_factory=BinaryConnector, progress=interrupted
        ),
        'interrupted',
    )
    ident, size, digest = uploader.upload(
        *args, connector_factory=BinaryConnector, resume=True
    )
    assert size == len(payload) and digest == hashlib.sha256(payload).hexdigest()
    return ident, size, digest


def check_fragmented_request(client, ident):
    # One-byte writes fragment both the header and control payload.
    request = b'LFILEMETA ' + str(ident).encode()
    for byte in b'~' + len(request).to_bytes(4, 'big') + request:
        client.protocol.wire.send_bytes(bytes([byte]))
    response = client.protocol.frame()
    assert response.startswith(b'TFILE ') and response.endswith(b'END FILE\r\n')


def check_binary_download(server, ident, size, digest, payload):
    client = BinaryConnector('127.0.0.1', server.port, 'alice', PASSWORD)
    try:
        assert client.info(ident) == (size, digest)
        received = b''
        while len(received) < size:
            received += client.read(ident, len(received))
        assert received == payload and client.read(ident, size) == b''
        check_fragmented_request(client, ident)
        client.leave()
        assert client.protocol.request('PING', lambda x: x == b'PONG') == b'PONG'
    finally:
        client.close()


def check_buffered_ping(server):
    # A frame and a text command can arrive together. Dispatch Q alone,
    # then interpret the buffered suffix under the restored text policy.
    client = BinaryConnector('127.0.0.1', server.port, 'alice', PASSWORD)
    try:
        wire = client.protocol.wire
        wire.send_bytes(b'~\0\0\0\1QPING\r\n')
        assert client.protocol.frame() == b'E'
        wire.binary_stream = False
        wire.await_response(lambda x: x == b'BINARY CLOSED')
        wire.await_response(lambda x: x == b'PONG')
    finally:
        client.close()


def check_menu_restore(server):
    # MENU must be restored after leaving the exclusive mode.
    client = LineConnector('127.0.0.1', server.port, 'alice', PASSWORD)
    try:
        client.protocol.send('MENU')
        client.protocol.send('TRANSFER BINARY')
        client.protocol.await_response(lambda x: x.endswith(b'BINARY READY binary-v1'))
        frames = FrameProtocol(client.protocol)
        frames.send_frame(b'Q')
        assert frames.frame() == b'E'
        client.protocol.binary_stream = False
        client.protocol.await_response(lambda x: x == b'BINARY CLOSED')
        while b'> ' not in client.protocol.buf:
            client.protocol.receive()
        assert b'Liner notes' in client.protocol.buf or b'Help' in client.protocol.buf, bytes(
            client.protocol.buf
        )
    finally:
        client.close()


def check_telnet_refusal(server):
    client = BinaryConnector('127.0.0.1', server.port, 'alice', PASSWORD)
    try:
        client.protocol.wire.sock.sendall(bytes([255, 252, 0]))
        fails(lambda: client.protocol.frame())
    finally:
        client.close()


def check_malformed_frames(server):
    for malformed in (
        b'x',
        b'~\0\0\0\0',
        b'~\0\0\4\1',
        b'~\0\0\0\1X',
        b'~\0\0\0\5LPING',
        b'~\0\0\0\2Qx',
        b'~\0\0\0\3La\n',
        b'~\0\0\0\3La\0',
        b'~\0\0\0\1W',
    ):
        client = BinaryConnector('127.0.0.1', server.port, 'alice', PASSWORD)
        try:
            client.protocol.wire.send_bytes(malformed)
            fails(lambda: client.protocol.frame())
        finally:
            client.close()


def run(binary, ctl):
    binary = str(pathlib.Path(binary).resolve())
    ctl = str(pathlib.Path(ctl).resolve())
    for telnet in (False, True):
        with tempfile.TemporaryDirectory(prefix='binary-transfer-') as d:
            directory = pathlib.Path(d)
            vault = directory / 'vault'
            users = directory / 'users'
            data = directory / 'bbs'
            prepare_member(ctl, vault, binary, data, users)
            server = start_transfer_server(binary, data, users, vault, telnet)
            payload, source = write_binary_source(directory)
            try:

                ident, size, digest = interrupt_and_resume(server, source, directory, payload)
                check_binary_download(server, ident, size, digest, payload)
                check_buffered_ping(server)
                check_menu_restore(server)
                if telnet:
                    check_telnet_refusal(server)
                check_malformed_frames(server)
            finally:
                server.close()
    print(
        'PASS: binary-v1 TCP/Telnet all-byte roundtrip, resume, fragmented frames, menu restore and malformed-frame isolation'
    )


if __name__ == '__main__':
    run(*sys.argv[1:])
