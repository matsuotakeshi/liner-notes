"""Real lrzsz XY/G peers and independent RTBBS M-LINK/text fixtures."""

import binascii
from contextlib import ExitStack, closing
import os
import pathlib
import select
import sys
import tempfile
import socket
import threading

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1] / 'scripts'))
from zmodem_connector import ZmodemProcess
from legacy_transfer import LegacyEngine
from connection_fixture import receive_exact as exact
from test_zmodem import peer


def fixture(action, partner):
    errors = []
    a, b = socket.socketpair()

    def worker():
        try:
            with closing(b):
                partner(b)
        except BaseException as e:
            errors.append(e)

    # The worker takes the remote socket only after a successful start.
    # Always close the local end before the final join to unblock peer reads.
    with ExitStack() as cleanup, closing(a):
        try:
            t = threading.Thread(target=worker)
            t.start()
        except BaseException:
            b.close()
            raise
        cleanup.callback(t.join, 2)
        result = action(a.fileno())
        t.join(5)
        assert not t.is_alive()
        assert not errors, errors
        return result


def check_xy(root, source, name, path, payload, receiver, sender):
    for mode in ('x', 'y'):
        target = root / ('receive-' + mode)
        target.mkdir()
        engine = ZmodemProcess(
            receiver, sender, 15, protocol=mode, filename=name, expected_size=len(payload)
        )
        received = peer(
            sender,
            ['--xmodem' if mode == 'x' else '--ymodem', '--', name],
            source,
            lambda fd: engine.receive(target, fd, fd, lambda: None),
        )
        assert received.read_bytes() == payload
        target = root / ('send-' + mode)
        target.mkdir()
        peer(
            receiver,
            (['--xmodem', '--with-crc', '--', name] if mode == 'x' else ['--ymodem', '--protect']),
            target,
            lambda fd: engine.send(path, fd, fd, lambda: None),
        )
        got = (
            target / name.lower() if mode == 'y' and not (target / name).exists() else target / name
        ).read_bytes()
        assert got[: len(payload)] == payload and all(x == 26 for x in got[len(payload) :])


def wire_block_size(kind):
    """Decode only SOH and STX, independently of the sender under test."""
    assert kind in (b'\x01', b'\x02')
    return 128 if kind == b'\x01' else 1024


def wire_check_matches(block, trailer, *, checksum=False):
    expected = sum(block) % 256 if checksum else binascii.crc_hqx(block, 0)
    return int.from_bytes(trailer, 'big') == expected


def _read_g_packet(stream):
    size = wire_block_size(exact(stream, 1))
    sequence, inverse = exact(stream, 2)
    data = exact(stream, size)
    crc = exact(stream, 2)
    assert sequence ^ inverse == 255 and wire_check_matches(data, crc)
    return sequence, data


def check_ymodem_g(root, source, name, path, payload, sender):
    # lsz is an independent YMODEM-g sender. Receive verifies CRC and sequence.
    target = root / 'receive-g'
    target.mkdir()
    engine = LegacyEngine('g', 15)
    received = peer(
        sender,
        ['--ymodem', '--', name],
        source,
        lambda fd: engine.receive(target, fd, fd, lambda: None),
    )
    assert received.read_bytes() == payload

    def g_receiver(stream):
        stream.sendall(b'G')
        sequence, header = _read_g_packet(stream)
        assert sequence == 0 and header.startswith(name.encode() + b'\0')
        stream.sendall(b'G')
        got = b''
        sequence = 1
        while len(got) < len(payload):
            number, data = _read_g_packet(stream)
            assert number == sequence
            got += data
            sequence = (sequence + 1) & 255
        assert got[: len(payload)] == payload
        assert exact(stream, 1) == b'\x04'
        stream.sendall(b'\x06G')
        number, data = _read_g_packet(stream)
        assert number == 0 and not any(data)

    fixture(lambda fd: engine.send(path, fd, fd, lambda: None), g_receiver)


def check_m_link(root, name, path, payload):
    target = root / 'receive-m'
    target.mkdir()
    engine = LegacyEngine('m', 5)

    def m_sender(stream):
        assert exact(stream, 1) == b'M'
        stream.sendall(f'{name} {len(payload)} 202610310100\r'.encode())
        assert exact(stream, 1) == b'M'
        stream.sendall(payload)
        assert exact(stream, 1) == b'E'
        stream.sendall(b'\r')
        assert exact(stream, 1) == b'E'

    got = fixture(lambda fd: engine.receive(target, fd, fd, lambda: None), m_sender)
    assert got.read_bytes() == payload

    def m_receiver(stream):
        stream.sendall(b'M')
        header = b''
        while not header.endswith(b'\r'):
            header += exact(stream, 1)
        fields = header.split()
        assert fields[0] == name.encode() and int(fields[1]) == len(payload)
        stream.sendall(b'M')
        assert exact(stream, len(payload)) == payload
        stream.sendall(b'E')
        assert exact(stream, 1) == b'\r'

    fixture(lambda fd: engine.send(path, fd, fd, lambda: None), m_receiver)


def check_m_link_close(root, path, payload, *, batch):
    # Exercise both final E and the extra M before E in batch mode. An
    # unread reply on the helper socket can turn a clean close into a reset.
    dest = root / ('batch-m' if batch else 'single-m')
    dest.mkdir()

    def receiver(stream):
        engine = LegacyEngine('m', 5)
        receive = engine.receive_many if batch else engine.receive
        receive(dest, stream.fileno(), stream.fileno(), lambda: None)
        assert (dest / path.name).read_bytes() == payload

    def sender(fd):
        LegacyEngine('m', 5).send(path, fd, fd, lambda: None)
        assert select.select([fd], [], [], 5)[0]
        assert os.read(fd, 1) == b''

    fixture(sender, receiver)


def check_text(root, source, name, path):
    text = b'Mixed text\r\nsecond line\r\n'
    (source / name).write_bytes(text)
    engine = LegacyEngine('t', 5, filename=name, expected_size=len(text))
    target = root / 'receive-t'
    target.mkdir()

    def text_sender(stream):
        stream.sendall(text + b'\x1a')

    got = fixture(lambda fd: engine.receive(target, fd, fd, lambda: None), text_sender)
    assert got.read_bytes() == text

    def text_receiver(stream):
        assert exact(stream, len(text) + 1) == text + b'\x1a'

    fixture(lambda fd: engine.send(path, fd, fd, lambda: None), text_receiver)


def run(receiver, sender):
    receiver, sender = [str(pathlib.Path(x).resolve()) for x in (receiver, sender)]
    with tempfile.TemporaryDirectory(prefix='protocol61-') as directory:
        root = pathlib.Path(directory)
        source = root / 'source'
        source.mkdir()
        payload = bytes(range(256)) * 23 + b'last\x1a'
        name = 'PAYLOAD.BIN'
        path = source / name
        path.write_bytes(payload)
        check_xy(root, source, name, path, payload, receiver, sender)
        check_ymodem_g(root, source, name, path, payload, sender)
        check_m_link(root, name, path, payload)
        check_m_link_close(root, path, payload, batch=False)
        check_m_link_close(root, path, payload, batch=True)
        check_text(root, source, name, path)
    print(
        'PASS real lrzsz X/Y send/receive, YMODEM-g sender, independent G/M-LINK/text byte fixtures'
    )


if __name__ == '__main__':
    run(*sys.argv[1:])
