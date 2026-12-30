"""One serialized, authenticated BBS connection per browser session.

Only the core validates BBS identities and permissions. Synchronization is an
opt-in transport extension, not a privileged login or a database interface.
"""

import asyncio
import json
import re
import secrets
import time


# CONTENT_ID_MAX, VAULT_ID_MAX and CONFERENCE_LAST_ID. Each operation
# determines whether zero is a valid cursor or an absent record.
MAX_RECORD_ID = 2147483646


class BridgeError(Exception):
    pass


class TelnetDecoder:
    def __init__(self):
        self.mode = 0
        self.verb = 0
        self.sub_size = 0
        self.negotiated = set()

    def _negotiate(self, option, reply):
        key = (self.verb, option)
        if key not in self.negotiated:
            self.negotiated.add(key)
            # The BBS requires server-controlled echo for hidden input.
            # It suppresses secret bytes; exchange removes command echoes.
            if self.verb == 251:
                reply.extend((255, 253 if option in (0, 1, 3) else 254, option))
            elif self.verb == 253:
                reply.extend((255, 251 if option in (0, 3) else 252, option))

    async def feed_and_reply(self, chunk, writer):
        """Send any negotiation response before the caller publishes decoded bytes."""
        data, reply = self.feed(chunk)
        if reply:
            writer.write(reply)
            await writer.drain()
        return data

    def feed(self, chunk):
        data, reply = bytearray(), bytearray()
        for b in chunk:
            if self.mode == 0:
                if b == 255:
                    self.mode = 1
                else:
                    data.append(b)
            elif self.mode == 1:
                if b == 255:
                    data.append(b)
                    self.mode = 0
                elif b in (251, 252, 253, 254):
                    self.verb = b
                    self.mode = 2
                elif b == 250:
                    self.mode = 3
                    self.sub_size = 0
                else:
                    self.mode = 0
            elif self.mode == 2:
                self._negotiate(b, reply)
                self.mode = 0
            elif self.mode == 3:
                self.sub_size += 1
                if self.sub_size > 4096:
                    raise BridgeError('Oversized Telnet control')
                if b == 255:
                    self.mode = 4
            elif self.mode == 4:
                self.mode = 0 if b == 240 else 3
        return bytes(data), bytes(reply)


def _replace_frame(marker, text):
    """Preserve notices on both sides of the reply to this request."""
    return marker.string[: marker.start()] + text + marker.string[marker.end() :]


def _decode_view_reply(raw, nonce):
    marker = re.search(r'(?:^|(?<=\r\n))CONNECTOR VIEW ' + nonce + r' ([^\r\n]+)\r\n', raw)
    payload = json.loads(marker[1]) if marker else None
    if (
        not isinstance(payload, dict)
        or not isinstance(payload.get('data'), dict)
        or not isinstance(payload.get('text'), str)
    ):
        raise ValueError('Invalid structured response')
    return _replace_frame(marker, payload['text']), payload['data']


def _decode_update_reply(raw, nonce):
    marker = re.search(
        r'(?:^|(?<=\r\n))CONNECTOR UPDATE '
        + nonce
        + r' ([01]) (\d+) (\d+) ([01]) ([0-9a-f]*)\r\n',
        raw,
    )
    if not marker:
        raise ValueError('Missing update result')
    text = bytes.fromhex(marker[5]).decode('utf-8', errors='replace')
    return _replace_frame(marker, text), marker.group(1, 2, 3, 4)


class Bridge:
    def __init__(self, host, port, *, telnet=True, timeout=30):
        self.host, self.port, self.telnet, self.timeout = host, port, telnet, timeout
        self.lock = asyncio.Lock()
        self.changed = asyncio.Event()
        self.buffer = bytearray()
        self.state = {}
        self.token = secrets.token_hex(32)
        self.closed = False
        self.writer = None
        self.reader_task = None
        self.last_browser = time.monotonic()

    async def open(self):
        try:
            self.reader, self.writer = await asyncio.wait_for(
                asyncio.open_connection(self.host, self.port), self.timeout
            )
        except OSError as error:
            raise ConnectionError('BBS connection unavailable') from error
        self.reader_task = asyncio.create_task(self._read())
        try:
            await self._until(b'RTBBS-PROBE ', include_line=True)
            await self._send('RAW')
            await self._until(b'RAW\r\n')
            await self._send('CONNECTOR OPEN ' + self.token)
            await self._until(b'CONNECTOR READY 1\r\n')
            await self.command()
        except BaseException:
            await self.close()
            raise
        return self

    async def _read(self):
        decoder = TelnetDecoder()
        try:
            while chunk := await self.reader.read(65536):
                if self.telnet:
                    chunk = await decoder.feed_and_reply(chunk, self.writer)
                self.buffer.extend(chunk)
                if len(self.buffer) > 2 * 1024 * 1024:
                    raise BridgeError('BBS response exceeded limit')
                self.changed.set()
        except (OSError, BridgeError):
            pass
        finally:
            self.closed = True
            self.changed.set()

    async def _send(self, line):
        await self._send_lines([line])

    async def _send_lines(self, lines, *, limit=100000):
        """One bounded write for one operation; retain individual protocol lines."""
        if self.closed:
            raise BridgeError('BBS connection closed; please sign in again')
        chunks = []
        total = 0
        for line in lines:
            if any(c in line for c in '\r\n\0'):
                raise BridgeError('A command must be one line')
            raw = line.encode('utf-8')
            if len(raw) > 4096:
                raise BridgeError('Input exceeds 4096 bytes')
            total += len(raw) + 2
            if total > limit:
                raise BridgeError('Connector operation exceeds limit')
            chunks.append(raw + b'\r\n')
        raw = b''.join(chunks)
        self.writer.write(raw.replace(b'\xff', b'\xff\xff') if self.telnet else raw)
        await self.writer.drain()

    async def _until(self, marker, include_line=False, timeout=None):
        async def receive():
            while True:
                at = self.buffer.find(marker)
                end = at + len(marker)
                if at >= 0 and include_line:
                    end = self.buffer.find(b'\n', end)
                    if end >= 0:
                        end += 1
                if at >= 0 and end >= 0:
                    result = bytes(self.buffer[:end])
                    del self.buffer[:end]
                    return result
                if self.closed:
                    raise BridgeError('BBS connection closed; please sign in again')
                self.changed.clear()
                await self.changed.wait()

        try:
            return await asyncio.wait_for(receive(), self.timeout if timeout is None else timeout)
        except asyncio.TimeoutError as error:
            # Never retry a possibly committed mutation after loss of its reply.
            await self.close()
            raise BridgeError(
                'Reply timed out. Operation outcome is unknown; check before retrying.'
            ) from error

    async def exchange(self, command=None, *, timeout=None):
        """Caller owns lock. Empty string is an actual input; None is sync only."""
        sent = []
        if command is not None:
            if len(command.encode()) > 4096:
                if (
                    not self.state.get('transfer_block')
                    or not command.startswith(('FILEPUTBLOCK ', 'MFILEPUTBLOCK '))
                    or len(command) > 90000
                ):
                    raise BridgeError('Unsupported block operation')
                sent = [f'CONNECTOR BLOCK {self.token} {len(command)}'] + [
                    f'CONNECTOR DATA {self.token} ' + command[at : at + 3000]
                    for at in range(0, len(command), 3000)
                ]
            else:
                line = (
                    f'CONNECTOR TRANSFER {self.token} ' + command
                    if self.state.get('editing')
                    and self.state.get('transfer_block')
                    and command.startswith('MFILE')
                    else command
                )
                sent = [line]
        return await self._exchange_lines(sent, timeout=timeout)

    async def _exchange_lines(self, sent, *, limit=100000, timeout=None, strip_block_echo=False):
        request = secrets.token_hex(16)
        await self._send_lines([*sent, f'CONNECTOR SYNC {self.token} {request}'], limit=limit)
        prefix = f'CONNECTOR STATE {request} '.encode()
        result = await self._until(prefix, include_line=True, timeout=timeout)
        at = result.rfind(prefix)
        try:
            self.state = json.loads(result[at + len(prefix) :])
        except (ValueError, UnicodeError) as error:
            await self.close()
            raise BridgeError('Invalid connector state') from error
        body = result[:at]
        echoed_sync = f'CONNECTOR SYNC {self.token} {request}\r\n'.encode()
        if body.endswith(echoed_sync):
            body = body[: -len(echoed_sync)]
        if strip_block_echo:
            echoes = {line.encode() + b'\r\n' for line in sent}
            body = b''.join(line for line in body.splitlines(keepends=True) if line not in echoes)
        else:
            for line in sent:
                echo = line.encode() + b'\r\n'
                if body.startswith(echo):
                    body = body[len(echo) :]
        # Deliver an allocation receipt once, never as part of later state refreshes.
        status = self.state.pop('registration_status', '')
        issued = self.state.pop('issued_id', '')
        reply = {'text': body.decode('utf-8', errors='replace'), 'state': dict(self.state)}
        if status:
            reply['registration'] = {'status': status, 'login': issued}
        return reply

    async def view(self, kind, ident, cursor, path=''):
        """Read a typed Core result on the current authenticated connection."""
        nonce = secrets.token_hex(16)
        command = f'CONNECTOR VIEW {self.token} {nonce} {kind} {ident} {cursor}' + (
            ' ' + path if path else ''
        )
        if kind in ('article_draft', 'mail_draft'):
            result = await self._exchange_lines([command], limit=2100000)
        else:
            result = await self.exchange(command)
        try:
            text, data = _decode_view_reply(result['text'], nonce)
        except ValueError as error:
            await self.close()
            raise BridgeError('Invalid core view reply') from error
        result['text'] = text
        result['data'] = data
        return result

    def _update_lines(self, payload):
        """Frame one ASCII update within both the operation and negotiated line limits."""
        if len(payload) > 2 * 262144 + 512:
            raise BridgeError('Connector operation exceeds limit')
        prefix = f'CONNECTOR DATA {self.token} '
        start = f'CONNECTOR UPDATE {self.token} {len(payload)}'
        line_limit = min(4096, self.state['input_limit'])
        chunk = line_limit - len(prefix)
        if line_limit < max(112, len(start)) or chunk < 1:
            raise BridgeError('Connector input limit is too low')
        return [start] + [prefix + payload[at : at + chunk] for at in range(0, len(payload), chunk)]

    async def update(
        self,
        kind,
        *,
        board=0,
        id=0,
        arg=0,
        flag=False,
        attachments=(),
        recipient='',
        title='',
        body='',
    ):
        """Submit one named Core operation; caller owns lock, and never retries it."""
        nonce = secrets.token_hex(16)
        payload = '|'.join(
            (
                nonce,
                kind,
                str(board),
                str(id),
                str(arg),
                str(int(flag)),
                ','.join(map(str, attachments)),
                recipient.encode('utf-8').hex(),
                title.encode('utf-8').hex(),
                body.encode('utf-8').hex(),
            )
        )
        sent = self._update_lines(payload)
        result = await self._exchange_lines(sent, limit=2100000, strip_block_echo=True)
        try:
            text, fields = _decode_update_reply(result['text'], nonce)
        except ValueError as error:
            await self.close()
            raise BridgeError(
                'Invalid core update reply. Check the result before retrying.'
            ) from error
        result['text'] = text
        ok, ident, revision, audit_failed = fields
        result['mutation'] = {
            'ok': ok == '1',
            'id': int(ident),
            'revision': int(revision),
            'audit_failed': audit_failed == '1',
        }
        result['data'] = {}
        return result

    async def command(self, command=None):
        async with self.lock:
            return await self.exchange(command)

    async def literal(self, line):
        await self.exchange('CONNECTOR LITERAL ' + self.token)
        return await self.exchange(line)

    def idle_output(self):
        if self.lock.locked():
            return ''
        end = self.buffer.rfind(b'\n') + 1
        data = bytes(self.buffer[:end])
        del self.buffer[:end]
        return data.decode('utf-8', errors='replace')

    async def close(self):
        self.closed = True
        self.changed.set()
        if self.writer:
            self.writer.close()
            try:
                await self.writer.wait_closed()
            except OSError:
                pass
        if self.reader_task and self.reader_task is not asyncio.current_task():
            self.reader_task.cancel()
            try:
                await self.reader_task
            except asyncio.CancelledError:
                pass
