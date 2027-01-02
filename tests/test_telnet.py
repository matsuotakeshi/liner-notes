"""Telnet integration over real sockets, with independent client-side decoding."""

import pathlib
import re
import socket
import struct
import sys
import tempfile
import time
from test_board import Server
from test_runtime import test_wait_timeout

IAC = 255
WILL, WONT, DO, DONT = 251, 252, 253, 254
SB, SE = 250, 240
BINARY, ECHO, SUPPRESS_GO_AHEAD, NAWS = 0, 1, 3, 31

_DATA, _COMMAND, _OPTION, _SUBNEGOTIATION, _SUBCOMMAND = range(5)
# A doubled IAC is one payload byte. Stop at the first unpaired IAC,
# including one at the end of a read whose command byte is still pending.
_PAYLOAD = re.compile(rb'[^\xff]*(?:\xff\xff[^\xff]*)*')


def naws_frame(columns, rows):
    body = struct.pack('!HH', columns, rows).replace(b'\xff', b'\xff\xff')
    return b'\xff\xfa\x1f' + body + b'\xff\xf0'


class Client:
    def __init__(self, port, echo=True, host='127.0.0.1'):
        self.sock = socket.create_connection((host, port), timeout=10)
        self.buf = b''
        self.wire = b''
        self.state = _DATA
        self.verb = 0
        self.echo = echo
        self.options = []

    def send(self, data):
        self.sock.sendall(data)

    def _read_command(self, command):
        if command == IAC:
            self.buf += b'\xff'
            self.state = _DATA
        elif command in (WILL, WONT, DO, DONT):
            self.verb = command
            self.state = _OPTION
        elif command == SB:
            self.state = _SUBNEGOTIATION
        else:
            self.state = _DATA

    def _read_option(self, option):
        self.options.append((self.verb, option))
        if self.verb == WILL:
            accept = option in (BINARY, SUPPRESS_GO_AHEAD) or (option == ECHO and self.echo)
            self.send(bytes([IAC, DO if accept else DONT, option]))
        elif self.verb == DO:
            accept = option in (BINARY, SUPPRESS_GO_AHEAD, NAWS)
            self.send(bytes([IAC, WILL if accept else WONT, option]))
        self.state = _DATA

    def _read_control(self, byte):
        if self.state == _COMMAND:
            self._read_command(byte)
        elif self.state == _OPTION:
            self._read_option(byte)
        elif self.state == _SUBNEGOTIATION:
            if byte == IAC:
                self.state = _SUBCOMMAND
        elif self.state == _SUBCOMMAND:
            self.state = _DATA if byte == SE else _SUBNEGOTIATION

    def receive(self):
        data = self.sock.recv(8192)
        assert data, 'unexpected disconnect'
        self.wire += data
        offset = 0
        while offset < len(data):
            if self.state != _DATA:
                self._read_control(data[offset])
                offset += 1
                continue

            # Flush the decoded prefix before an option reply can fail.
            span = _PAYLOAD.match(data, offset)
            self.buf += span[0].replace(b'\xff\xff', b'\xff')
            offset = span.end()
            if offset < len(data):
                self.state = _COMMAND
                offset += 1

    def until(self, marker=b'] > '):
        while marker not in self.buf:
            self.receive()
        end = self.buf.index(marker) + len(marker)
        result, self.buf = self.buf[:end], self.buf[end:]
        return result

    def cmd(self, cmd, marker=b'] > '):
        if isinstance(cmd, str):
            cmd = cmd.encode()
        self.send(cmd + b'\r\n')
        return self.until(marker)

    def close(self):
        self.sock.close()


def disconnected(c):
    try:
        while c.sock.recv(8192):
            pass
    except ConnectionResetError:
        pass


def _check_pipeline_registration(a, b):
    assert b'Liner notes' in a.until()
    b.until()
    assert {(251, 1), (251, 3), (251, 0), (253, 3), (253, 0), (253, 31)} <= set(a.options)
    # Command and password in ONE write: no password byte may be echoed.
    a.send(b'REGISTER alice\r\npipeline-secret-8721\r\n')
    result = a.until()
    assert b'Logged in as alice' in result
    assert b'pipeline-secret' not in a.wire
    assert b'Guest' in b.cmd('ACCOUNT')


def _check_iac_and_editing(a):
    for byte in b'PI\xff\xfb\x63NG\r\n':
        a.send(bytes([byte]))
    assert b'PONG' in a.until()
    assert (254, 99) in a.options
    # Escaped IAC is data, not a command; transmission doubles it again.
    result = a.cmd(b'ECHO \xff\xff')
    assert b'\xff' in result
    assert b'\xff\xff' in a.wire
    for command in [
        b'PINX\x08G',
        b'PINX\x7fG',
        b'PINX\xff\xf7G',
        b'wrong\xff\xf8PING',
        b'wrong\x15PING',
        b'PI\x1b[ANG',
    ]:
        assert b'PONG' in a.cmd(command)
    assert '本'.encode() in a.cmd('ECHO 日\x7f本')
    a.send(b'PING\r\x00PING\n')
    assert b'PONG' in a.until()
    assert b'PONG' in a.until()
    # Unknown subnegotiations must not become posted text/commands.
    a.send(b'\xff\xfa\x63QUIT\xff\xffPING\xff\xf0PING\n')
    assert b'PONG' in a.until()


def _check_bilingual_post(a):
    a.cmd('POST', b'> ')
    a.cmd('Telnet note', b'Body > ')
    a.cmd('Telnet body', b'Body > ')
    assert b'Saved article #1' in a.cmd('.')
    assert b'Telnet body' in a.cmd('1')
    assert '日本語'.encode() in a.cmd('LANG ja')
    assert '記事 #1'.encode() in a.cmd('1')
    a.cmd('LANG en')


def _check_partial_negotiation(a, b):
    # Slow partial negotiation cannot block another client.
    a.send(b'\xff')
    start = time.monotonic()
    assert b'PONG' in b.cmd('PING')
    assert time.monotonic() - start < 1
    a.send(b'\xf1PING\n')
    assert b'PONG' in a.until()


def _check_edited_login(a):
    a.cmd('LOGOUT')
    time.sleep(1.1)
    # Wait for the complete prompt before testing password editing.
    previous_timeout = a.sock.gettimeout()
    a.sock.settimeout(test_wait_timeout('LINER_TEST_AUTH_TIMEOUT', 10))
    a.cmd('LOGIN alice', b'Password (8-128 bytes)> ')
    # Resume normal command dispatch only after the edited secret.
    # Use distinct responses to catch a lost or repeated suffix.
    a.send(b'pipeline-secret-872X\x7f1\r\nPING\r\nECHO after-login\r\n')
    response = a.until()
    assert b'Logged in as alice' in response
    assert b'PONG' in a.until()
    assert b'after-login' in a.until()
    a.sock.settimeout(previous_timeout)
    assert b'pipeline-secret' not in a.wire


def run(binary):
    binary = str(pathlib.Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix='telnet-') as d:
        p = pathlib.Path(d)
        s = Server(
            binary, p / 'board', members=p / 'members', telnet=True, menu=True, language='en'
        )
        a, b = Client(s.port), Client(s.port)
        try:
            _check_pipeline_registration(a, b)
            _check_iac_and_editing(a)
            _check_bilingual_post(a)
            _check_partial_negotiation(a, b)
            _check_edited_login(a)
            print(
                'PASS: fragmented Telnet/IAC, negotiation, echo, UTF-8 erase, EC/EL, CRLF/CRNUL/LF and subnegotiation filtering'
            )
            print(
                'PASS: pipelined and edited passwords never echoed; real register/login/post/read/language operations'
            )
            print('PASS: incomplete control sequences do not block other sessions')
            # Disconnect with a partial IAC, then reconnect with fresh state.
            a.send(b'\xff\xfa\x63partial')
            a.close()
            a = Client(s.port)
            a.until()
            assert b'PONG' in a.cmd('PING')
            a.send(b'\xff\xfa\x63' + b'x' * 1025)
            disconnected(a)
            a.close()
            a = Client(s.port)
            a.until()
            a.send(b'x' * 4097)
            disconnected(a)
            assert b'PONG' in b.cmd('PING')
            a.close()
            # Withdraw echo during an already active password prompt.
            a = Client(s.port)
            a.until()
            a.sock.settimeout(test_wait_timeout('LINER_TEST_AUTH_TIMEOUT', 10))
            a.cmd('LOGIN alice', b'Password (8-128 bytes)> ')
            a.send(b'\xff\xfe\x01')
            disconnected(a)
            a.close()
            a = Client(s.port, echo=False)
            a.until()
            a.send(b'LOGIN alice\n')
            disconnected(a)
            print(
                'PASS: reconnect isolation, bounded subnegotiation/line rejection and refused-echo login closure'
            )
            b.cmd('Q', b'(Y/[N]) > ')
            b.send(b'Y\r\n')
            assert b'Thank you' in b.until(b'Thank you. Goodbye.\r\n')
            disconnected(b)
        finally:
            a.close()
            b.close()
            s.close()


if __name__ == '__main__':
    run(sys.argv[1])
