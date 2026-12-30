"""Replace both client connectors with memory I/O: no live server."""

import hashlib
import pathlib
import tempfile
from unittest.mock import call, patch
from test_network_transfer import uploader, downloader
from transfer_connectors import (
    BinaryConnector,
    LineConnector,
    MailConnector,
    TransferConnector,
    RemoteError,
)


def frame(payload):
    return b'~' + len(payload).to_bytes(4, 'big') + payload


def verify_upload_metadata(connector_type):
    """Check serialized requests, including empty fields, without contacting a host."""
    digest = hashlib.sha256(b'data').hexdigest()
    replies = [b'RAW', b'PASSWORD', b'LOGGED IN member']
    responses = [b'FILEBOARD READY', b'UPLOAD 1', b'FILEBOARD READY', b'UPLOAD 2147483646']
    requests = [
        b'FILECHECK -',
        f'FILESTART 4 {digest} YS50eHQ= -'.encode(),
        b'FILECHECK 6LOH5paZ',
        f'FILESTARTIN 4 {digest} 44GCLnR4dA== 5qaC6KaB 6LOH5paZ'.encode(),
    ]
    if connector_type is BinaryConnector:
        replies.append(b'BINARY READY binary-v1')
        received = [frame(b'T' + line + b'\r\n') for line in responses]
        expected = [frame(b'L' + line) for line in requests]
    else:
        prefix = b'M' if connector_type is MailConnector else b''
        received = [line + b'\r\n' for line in responses]
        expected = [prefix + line + b'\r\n' for line in requests]

    with patch('transfer_connectors.socket.create_connection') as connect:
        sock = connect.return_value
        sock.recv.side_effect = [line + b'\r\n' for line in replies] + received
        connector = connector_type('unused', 1, 'member', 'not-a-credential')
        sock.sendall.reset_mock()
        try:
            connector.check_upload()
            assert connector.begin(4, digest, 'a.txt', '') == 1
            connector.upload_category = '資料'
            connector.check_upload()
            assert connector.begin(4, digest, 'あ.txt', '概要') == 2147483646
            assert sock.sendall.call_args_list == [call(data) for data in expected]
        finally:
            connector.close()


for connector_type in (LineConnector, BinaryConnector, MailConnector):
    verify_upload_metadata(connector_type)


class MemoryConnector(TransferConnector):
    name = 'memory-test'
    chunk_size = 257
    payload = bytearray()

    def __init__(self, *args):
        pass

    def close(self):
        pass

    def begin(self, size, digest, name, description):
        type(self).expected = (size, digest)
        type(self).payload = bytearray()
        return 1

    def status(self, ident):
        return 'ACTIVE', len(self.payload), *self.expected

    def write(self, ident, offset, data):
        assert offset == len(self.payload) and len(data) <= 257
        self.payload.extend(data)
        return len(self.payload)

    def finish(self, ident):
        actual = (len(self.payload), hashlib.sha256(self.payload).hexdigest())
        assert actual == self.expected
        return actual

    def info(self, ident):
        return self.expected

    def read(self, ident, offset):
        return bytes(self.payload[offset : offset + 1500])

    def cancel(self, ident):
        self.payload.clear()


def upload_fixture(source, state, connector):
    return uploader.upload(
        'unused',
        1,
        'member',
        'not-a-credential',
        source,
        state,
        connector_factory=connector,
    )


def check_round_trip(folder, source):
    result = upload_fixture(source, folder / 'state', MemoryConnector)
    downloader.download(
        'unused',
        1,
        'member',
        'not-a-credential',
        result[0],
        folder / 'received',
        connector_factory=MemoryConnector,
    )
    assert (folder / 'received').read_bytes() == source.read_bytes()


def check_refused_retry(folder, source):
    class Refused(MemoryConnector):
        def begin(self, *args):
            raise RemoteError('ERR vault limit')

    try:
        upload_fixture(source, folder / 'refused', Refused)
    except RemoteError:
        pass
    else:
        raise AssertionError('refusal was ignored')
    assert uploader.StateFile(folder / 'refused').data['phase'] == 'prepared'


with tempfile.TemporaryDirectory() as directory:
    p = pathlib.Path(directory)
    source = p / 'source'
    source.write_bytes(bytes(range(256)) * 20)
    check_round_trip(p, source)
    check_refused_retry(p, source)
print(
    'PASS: upload/download workflows accept an independent connector and chunk sizing; explicit refusal permits a safe retry'
)
