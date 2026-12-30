"""Validated Web compositions and the two BBS editor protocols."""

from dataclasses import dataclass
import re

from .bbs_transport import BridgeError


_BODY_ONLY_EDITORS = (40, 41, 89)


def _body_lines(text, kind, state):
    """Budget for the CRLF sent after each logical line, including blank lines."""
    text = text.replace('\r\n', '\n')
    lines = text.split('\n')
    if text.endswith('\n'):
        lines.pop()
    allow_empty = kind == 'editing' and state.get('editor_kind') in _BODY_ONLY_EDITORS
    if not text and allow_empty:
        lines = []
    if (not text and not allow_empty) or any(
        len(line.encode()) > 4096 or any(ord(c) < 32 or ord(c) == 127 for c in line)
        for line in lines
    ):
        raise BridgeError('Body lines must be text, at most 4096 bytes per line')
    if sum(len(line.encode()) + 2 for line in lines) > 262144:
        raise BridgeError('Body exceeds 256 KiB')
    return tuple(lines)


def _attachment_ids(payload):
    attachments = payload.get('attachments', [])
    if (
        not isinstance(attachments, list)
        or len(attachments) > 16
        or any(type(x) is not int or not 1 <= x <= 2147483646 for x in attachments)
    ):
        raise ValueError('Invalid attachments')
    return tuple(attachments)


@dataclass(frozen=True)
class Composition:
    kind: str
    title: str
    lines: tuple[str, ...]
    attachments: tuple[int, ...]
    payload: dict

    @classmethod
    def parse(cls, payload, state):
        """Validate the shared content before taking the connection lock."""
        text = payload.get('body', '')
        title = payload.get('title', '')
        kind = payload.get('kind', 'article')
        if not isinstance(text, str) or not isinstance(title, str):
            raise ValueError('Invalid text')
        lines = _body_lines(text, kind, state)
        if (
            not title
            or len(title.encode()) > 80
            or any(ord(c) < 32 or ord(c) == 127 for c in title)
        ):
            raise BridgeError('Title must be 1–80 bytes')
        return cls(kind, title, lines, _attachment_ids(payload), payload)

    async def update(self, bridge):
        """Send a single typed request with unique attachment IDs in selection order."""
        kind = self.kind
        payload = self.payload
        if kind not in ('article', 'mail', 'reply_mail', 'editing'):
            raise ValueError('Invalid compose kind')
        if kind == 'editing' and not bridge.state.get('editing'):
            raise BridgeError('No active editor')
        recipient = payload.get('recipient', '') if kind == 'mail' else ''
        if kind == 'mail' and (
            not isinstance(recipient, str) or not re.fullmatch(r'[a-z0-9_-]{1,32}', recipient)
        ):
            raise ValueError('Invalid recipient')
        board = int(payload.get('board') or 0) if kind == 'article' else 0
        parent = int(payload.get('parent') or 0) if kind in ('article', 'reply_mail') else 0
        if (
            not 0 <= board <= 1024
            or not 0 <= parent <= 2147483646
            or (kind == 'reply_mail' and not parent)
        ):
            raise ValueError('Invalid number')
        return await bridge.update(
            kind,
            board=board,
            id=parent,
            flag=payload.get('draft') is True,
            recipient=recipient,
            title=self.title,
            body=''.join(line + '\r\n' for line in self.lines),
            attachments=tuple(dict.fromkeys(self.attachments)),
        )

    async def open_editor(self, bridge):
        """Enter or replace a legacy edit. Return the BBS response if input must stop."""
        kind = self.kind
        title = self.title
        payload = self.payload
        if kind == 'editing':
            if not bridge.state.get('editing'):
                raise BridgeError('No active editor')
            # Replace using core editing operations; do not discard a saved draft on error.
            if bridge.state.get('editor_kind') not in _BODY_ONLY_EDITORS:
                await bridge.exchange('/TITLE ' + title)
            result = await bridge.exchange('/N')
            if 'ERR ' in result['text']:
                return result
        else:
            if any(bridge.state.get(k) for k in ('editing', 'secret', 'chat', 'gather')):
                raise BridgeError('Finish the current dialogue first')
            if bridge.state.get('mail') and kind == 'article':
                await bridge.exchange('MAIL EXIT')
            if kind == 'mail':
                recipient = payload.get('recipient', '')
                if not re.fullmatch(r'[a-z0-9_-]{1,32}', recipient):
                    raise ValueError('Invalid recipient')
                command = 'MAIL SEND ' + recipient + ' ' + title
            elif kind == 'reply_mail':
                command = 'MAIL REPLY ' + str(int(payload['parent'])) + ' ' + title
            elif kind == 'article':
                if payload.get('board'):
                    selected = await bridge.exchange('BOARD ' + str(int(payload['board'])))
                    if 'ERR ' in selected['text'] or bridge.state.get('secret'):
                        return selected
                command = (
                    'REPLY ' + str(int(payload['parent'])) + ' '
                    if payload.get('parent')
                    else 'POST '
                ) + title
            else:
                raise ValueError('Invalid compose kind')
            result = await bridge.exchange(command)
            if not bridge.state.get('editing'):
                return result
        return None

    async def write_editor(self, bridge):
        """Preserve literal input and stop at the first failed line or attachment."""
        for line in self.lines:
            result = await bridge.literal(line)
            if 'ERR ' in result['text']:
                return result
        if bridge.state.get('editor_kind') == 109:
            result = await bridge.exchange('/DETACH')
            if 'ERR ' in result['text'] or 'MAIL ERROR' in result['text']:
                return result
        for ident in self.attachments:
            result = await bridge.exchange('/ATTACH ' + str(ident))
            if 'ERR ' in result['text'] or 'MAIL ERROR' in result['text']:
                return result
        return None

    async def finish_editor(self, bridge):
        """Keep the draft receipt while taking the state from the subsequent /CANCEL."""
        result = await bridge.exchange('/SAVE' if self.payload.get('draft') else '.')
        if (
            self.payload.get('draft')
            and result['text'].startswith('DRAFT STORED ')
            and bridge.state.get('editing')
        ):
            finished = await bridge.exchange('/CANCEL')
            result['state'] = finished['state']
        return result
