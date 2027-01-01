#!/usr/bin/env python3
"""POSIX serial/Hayes connector. Core BBS owns all identities and permissions.

Uses a loopback Telnet listener; no account, password or application data is
persisted here. One process owns one device. Binary payloads are not inspected.
"""

import argparse
import contextlib
import fcntl
import ipaddress
import logging
import os
import select
import signal
import socket
import stat
import struct
import sys
import termios
import time

LIMIT = 131072


def platform_profile(requested='auto', host=None):
    """Explicit platform selection, never silently apply another OS profile."""
    host = sys.platform if host is None else host
    actual = (
        'freebsd' if host.startswith('freebsd') else 'linux' if host.startswith('linux') else None
    )
    if actual is None:
        raise ValueError('Serial connector supports FreeBSD and Linux only')
    if requested not in ('auto', 'freebsd', 'linux'):
        raise ValueError('Unknown serial platform')
    if requested != 'auto' and requested != actual:
        raise ValueError(
            'Selected serial platform ' + requested + ' does not match running OS ' + actual
        )
    return actual


def flow_flag(platform):
    if platform == 'freebsd':
        # FreeBSD names the two directions separately on some Python builds.
        receive = getattr(termios, 'CRTS_IFLOW', 0)
        send = getattr(termios, 'CCTS_OFLOW', 0)
        if receive and send:
            return receive | send
    return getattr(termios, 'CRTSCTS', 0)


class Telnet:
    # Keep the parser state across socket reads, including a split IAC SE.
    DATA, COMMAND, OPTION, SUBNEGOTIATION, SUBCOMMAND = range(5)
    SE, SB, WILL, WONT, DO, DONT, IAC = 240, 250, 251, 252, 253, 254, 255
    BINARY, ECHO, SUPPRESS_GO_AHEAD = 0, 1, 3

    def __init__(self):
        self.mode = self.DATA
        self.verb = 0
        self.length = 0
        self.offered = set()

    def feed(self, raw):
        data = bytearray()
        answer = bytearray()
        for b in raw:
            if self.mode == self.DATA:
                if b == self.IAC:
                    self.mode = self.COMMAND
                else:
                    data.append(b)
            elif self.mode == self.COMMAND:
                self._command(b, data)
            elif self.mode == self.OPTION:
                self._negotiate(b, answer)
                self.mode = self.DATA
            else:
                self._consume_subnegotiation(b)
        return data, answer

    def _command(self, command, data):
        if command == self.IAC:
            data.append(command)
        elif command in (self.WILL, self.WONT, self.DO, self.DONT):
            self.verb = command
            self.mode = self.OPTION
            return
        elif command == self.SB:
            self.mode = self.SUBNEGOTIATION
            self.length = 0
            return
        self.mode = self.DATA

    def _negotiate(self, option, answer):
        key = (self.verb, option)
        if key in self.offered:
            return
        self.offered.add(key)
        if self.verb == self.WILL:
            accept = option in (self.BINARY, self.ECHO, self.SUPPRESS_GO_AHEAD)
            answer.extend((self.IAC, self.DO if accept else self.DONT, option))
        elif self.verb == self.DO:
            accept = option in (self.BINARY, self.SUPPRESS_GO_AHEAD)
            answer.extend((self.IAC, self.WILL if accept else self.WONT, option))

    def _consume_subnegotiation(self, byte):
        self.length += 1
        if self.length > 4096:
            raise ValueError('Oversized Telnet subnegotiation')
        if self.mode == self.SUBCOMMAND:
            self.mode = self.DATA if byte == self.SE else self.SUBNEGOTIATION
        elif byte == self.IAC:
            self.mode = self.SUBCOMMAND


def carrier_present(fd):
    mask = struct.unpack('i', fcntl.ioctl(fd, termios.TIOCMGET, struct.pack('i', 0)))[0]
    return bool(mask & termios.TIOCM_CAR)


def dtr(fd, enabled):
    fcntl.ioctl(
        fd, termios.TIOCMBIS if enabled else termios.TIOCMBIC, struct.pack('i', termios.TIOCM_DTR)
    )


def _configure_device(fd, baud, flow, platform):
    settings = termios.tcgetattr(fd)
    settings[0] = 0
    settings[1] = 0
    settings[2] = termios.CS8 | termios.CREAD | termios.CLOCAL
    settings[3] = 0
    if flow == 'rtscts':
        flag = flow_flag(platform)
        if not flag:
            raise ValueError('RTS/CTS is not supported by this platform')
        settings[2] |= flag
    speed = getattr(termios, 'B' + str(baud), None)
    if speed is None:
        raise ValueError('Unsupported baud rate')
    settings[4] = settings[5] = speed
    settings[6][termios.VMIN] = 0
    settings[6][termios.VTIME] = 0
    termios.tcsetattr(fd, termios.TCSANOW, settings)
    termios.tcflush(fd, termios.TCIOFLUSH)


@contextlib.contextmanager
def device(path, baud, flow, platform='auto'):
    """Own a single line. Register each release only after acquiring its resource."""
    platform = platform_profile(platform)
    with contextlib.ExitStack() as cleanup:
        fd = os.open(path, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK | os.O_NOFOLLOW)
        cleanup.callback(os.close, fd)
        if not stat.S_ISCHR(os.fstat(fd).st_mode):
            raise ValueError('Serial device must be a character device')
        fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
        fcntl.ioctl(fd, termios.TIOCEXCL)
        cleanup.callback(fcntl.ioctl, fd, termios.TIOCNXCL)
        saved = termios.tcgetattr(fd)
        cleanup.callback(termios.tcsetattr, fd, termios.TCSANOW, saved)
        _configure_device(fd, baud, flow, platform)
        yield fd


def write_all(fd, data, timeout=10):
    end = time.monotonic() + timeout
    while data:
        left = end - time.monotonic()
        if left <= 0 or not select.select([], [fd], [], left)[1]:
            raise TimeoutError('Serial write timeout')
        try:
            n = os.write(fd, data)
        except BlockingIOError:
            continue
        if n <= 0:
            raise ConnectionError('Serial write failed')
        data = data[n:]


def _modem_response(fd, deadline):
    # Only the idle wait for a ring has no deadline.
    line = bytearray()
    while True:
        if deadline is not None and time.monotonic() >= deadline:
            raise TimeoutError('Modem response timeout')
        if not select.select([fd], [], [], 1)[0]:
            continue
        # One byte prevents discarding terminal input following CONNECT.
        raw = os.read(fd, 1)
        if not raw:
            raise ConnectionError('Serial device closed')
        if raw not in (b'\r', b'\n'):
            line.extend(raw)
            if len(line) > 512:
                raise ValueError('Oversized modem response')
            continue
        text = bytes(line).strip()
        if text:
            return text
        line.clear()


def modem_answer(fd, initialize, timeout=60):
    """No modem result-code parsing after CONNECT: DCD owns hangup detection."""
    if (
        not initialize
        or len(initialize) > 120
        or not initialize.startswith('AT')
        or any(ord(c) < 32 or ord(c) > 126 for c in initialize)
    ):
        raise ValueError('Use one printable AT initialization command')
    write_all(fd, initialize.encode('ascii') + b'\r')
    state = 'initialize'
    deadline = time.monotonic() + timeout
    while True:
        text = _modem_response(fd, None if state == 'ring' else deadline)
        if state == 'initialize' and text == b'OK':
            state = 'ring'
        elif state == 'ring' and text == b'RING':
            write_all(fd, b'ATA\r')
            state = 'answer'
            deadline = time.monotonic() + timeout
        elif state == 'answer' and (text == b'CONNECT' or text.startswith(b'CONNECT ')):
            return
        elif text in (b'ERROR', b'NO CARRIER', b'BUSY', b'NO DIALTONE'):
            if state == 'initialize':
                raise ConnectionError('Modem initialization rejected')
            state = 'ring'


def _relay_ready(fd, connection, terminal, network, eof):
    readers = []
    writers = []
    # Both inputs can generate network traffic. Reserve two bytes per input byte.
    if not eof and len(network) < LIMIT - 8192:
        readers.append(fd)
        if len(terminal) < LIMIT - 8192:
            readers.append(connection)
    if terminal:
        writers.append(fd)
    if network:
        writers.append(connection)
    readable, writable, _ = select.select(readers, writers, [], 0.25)
    return readable, writable


def _flush_relay(target, fd, connection, terminal, network):
    """Return False on closed output. A blocked write keeps the entire queue."""
    to_terminal = target == fd
    pending = terminal if to_terminal else network
    # Reading EOF can invalidate the same poll's network write readiness.
    # Sending an empty buffer would report zero and discard the serial tail.
    if not pending:
        return True
    try:
        n = os.write(fd, pending) if to_terminal else connection.send(pending)
        del pending[:n]
    except BlockingIOError:
        return True
    return n > 0


def relay(fd, connection, *, carrier=False, timeout=300):
    """Bounded bidirectional buffers and partial writes; no transfer decoding."""
    connection.setblocking(False)
    connection.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
    terminal = bytearray()
    network = bytearray()
    codec = Telnet()
    last = time.monotonic()
    eof = False
    while True:
        if carrier and not carrier_present(fd):
            return 'carrier lost'
        if timeout and time.monotonic() - last > timeout:
            return 'inactivity timeout'
        if eof and not terminal:
            return 'BBS closed'
        readable, writable = _relay_ready(fd, connection, terminal, network, eof)
        for target in readable:
            try:
                raw = os.read(fd, 4096) if target == fd else connection.recv(4096)
            except BlockingIOError:
                continue
            if not raw:
                if target == fd:
                    return 'serial closed'
                eof = True
                network.clear()
                continue
            last = time.monotonic()
            if target == fd:
                network.extend(raw.replace(b'\xff', b'\xff\xff'))
            else:
                data, answer = codec.feed(raw)
                terminal.extend(data)
                network.extend(answer)
        for target in writable:
            if not _flush_relay(target, fd, connection, terminal, network):
                return 'write closed'


def _session(fd, options):
    """Reset the line after each call, even when the modem or connection fails."""
    try:
        if not options.ignore_carrier:
            dtr(fd, True)
        if options.mode == 'modem':
            modem_answer(fd, options.init)
        with socket.create_connection((options.host, options.port), timeout=10) as connection:
            logging.info('Serial session connected')
            reason = relay(
                fd, connection, carrier=not options.ignore_carrier, timeout=options.timeout
            )
            logging.info('Serial session ended: %s', reason)
    finally:
        if not options.ignore_carrier:
            dtr(fd, False)
        termios.tcflush(fd, termios.TCIOFLUSH)


def _option_parser():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        '--platform',
        choices=('auto', 'freebsd', 'linux'),
        default='auto',
        help='Select the FreeBSD or Linux serial profile (default: detect running OS)',
    )
    parser.add_argument('--device', required=True)
    parser.add_argument('--host', default='127.0.0.1')
    parser.add_argument('--port', type=int, default=2222)
    parser.add_argument('--baud', type=int, default=115200)
    parser.add_argument('--flow', choices=('none', 'rtscts'), default='rtscts')
    parser.add_argument('--mode', choices=('direct', 'modem'), default='direct')
    parser.add_argument('--init', default='ATE0Q0V1&C1&D2S0=0')
    parser.add_argument(
        '--ignore-carrier',
        action='store_true',
        help='PTY/test or direct cable only; disables DCD and DTR handling',
    )
    parser.add_argument('--timeout', type=int, default=300)
    parser.add_argument('--once', action='store_true')
    return parser


def _parse_options(parser):
    """Resolve the local platform and check the listener before touching the line."""
    options = parser.parse_args()
    try:
        platform = platform_profile(options.platform)
    except ValueError as error:
        parser.error(str(error))
    if not ipaddress.ip_address(options.host).is_loopback:
        parser.error('BBS listener must be loopback')
    if not 1 <= options.port <= 65535 or options.timeout < 0:
        parser.error('Invalid port or timeout')
    return options, platform


def main():
    parser = _option_parser()
    options, platform = _parse_options(parser)
    logging.basicConfig(level=logging.INFO, format='%(asctime)s %(message)s')

    def stop(*_):
        raise KeyboardInterrupt

    signal.signal(signal.SIGTERM, stop)
    signal.signal(signal.SIGINT, stop)
    try:
        logging.info('Serial platform: %s', platform)
        with device(options.device, options.baud, options.flow, platform) as fd:
            while True:
                _session(fd, options)
                if options.once:
                    break
                time.sleep(1)
    except KeyboardInterrupt:
        return
    except (OSError, ValueError) as error:
        parser.exit(1, str(error) + '\n')


if __name__ == '__main__':
    main()
