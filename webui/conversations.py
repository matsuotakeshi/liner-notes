"""HTTP conversations using typed BBS operations and legacy editor dialogues."""

import re

from aiohttp import web

from .bbs_transport import BridgeError
from .composition import Composition
from .http_boundary import object_body
from .operations import dialogue_active, valid_position


def gather_lines(text: str | None) -> list[str] | None:
    """Distinguish a read (no body) from a post, preserving even empty lines."""
    lines = None
    if text is not None:
        if not isinstance(text, str):
            raise ValueError('Invalid Gather text')
        lines = text.replace('\r\n', '\n').split('\n')
        if not 1 <= len(lines) <= 10 or any(
            len(line) > 70
            or line in ('//', '/CANCEL')
            or any(ord(c) < 32 or ord(c) == 127 for c in line)
            for line in lines
        ):
            raise ValueError('Gather allows 10 lines of 70 characters; // and /CANCEL are reserved')
    return lines


def _conference_target(payload):
    topic = payload.get('topic', False)
    if type(topic) is not bool:
        raise ValueError('Invalid conference type')
    room, cursor = payload.get('room', 0), payload.get('cursor', 0)
    if (
        type(room) is not int
        or not 0 <= room <= 1500
        or not valid_position(cursor)
    ):
        raise ValueError('Invalid conference room or position')
    if topic and room:
        raise ValueError('Invalid topic room')
    return topic, room, cursor


def _conference_text(payload, action):
    body = payload.get('body', '')
    maximum = 80 if action == 'create' else 512
    if (
        not isinstance(body, str)
        or len(body.encode()) > maximum
        or any(ord(c) < 32 or 127 <= ord(c) <= 159 for c in body)
    ):
        raise ValueError('Invalid conference text')
    return body


async def _begin_legacy_gather(bridge, lines):
    """Open the legacy dialogue under the caller's lock and leave paging before posting."""
    if bridge.state.get('mail'):
        await bridge.exchange('MAIL EXIT')
    result = await bridge.exchange('GATHER' if lines else 'GATHER READ')
    if not lines or not bridge.state.get('gather'):
        return result, False
    match = re.search(r'GATHER END NEXT (\d+)', result['text'])
    if match and int(match[1]):
        await bridge.exchange('Q')
    return result, True


class ConversationRoutes:
    """Handle conference, TOPIC, chat, composition and Gather for one Web app."""

    def __init__(self, browser):
        self.browser = browser

    async def conference(self, request):
        session = self.browser.current(request, mutate=True)
        payload = await object_body(request)
        action = payload.get('action')
        topic, room, cursor = _conference_target(payload)
        async with session.bridge.lock:
            state = session.bridge.state
            if not state.get('user'):
                raise web.HTTPForbidden(text='Sign in to use line conference')
            if topic:
                if state.get('core_topic') != 1:
                    raise BridgeError('This BBS backend does not support Web TOPIC')
                if action in ('history', 'unread'):
                    return self.browser.response(
                        session, await session.bridge.view('topic_' + action, 0, cursor)
                    )
                if action not in ('post', 'seen', 'delete'):
                    raise ValueError('Invalid topic action')
            if state.get('core_conference') != 1:
                raise BridgeError('This BBS backend does not support the Web line conference')
            if not topic and action in ('rooms', 'history', 'unread', 'position'):
                return self.browser.response(
                    session, await session.bridge.view('conf_' + action, room, cursor)
                )
            if not topic and action not in ('post', 'seen', 'create'):
                raise ValueError('Invalid conference action')
            body = _conference_text(payload, action)
            return self.browser.response(
                session,
                await session.bridge.update(
                    ('topic.' if topic else 'conference.') + action, id=room, arg=cursor, body=body
                ),
            )

    async def chat_send(self, request):
        session = self.browser.current(request, mutate=True)
        payload = await object_body(request)
        body = payload.get('body')
        if (
            not isinstance(body, str)
            or not body
            or len(body.encode()) > 512
            or any(ord(c) < 32 or ord(c) == 127 for c in body)
        ):
            raise ValueError('Invalid chat text')
        async with session.bridge.lock:
            if not session.bridge.state.get('chat'):
                raise BridgeError('Join chat or private talk first')
            if session.bridge.state.get('core_updates') == 1:
                return self.browser.response(
                    session, await session.bridge.update('chat_send', body=body)
                )
            return self.browser.response(session, await session.bridge.exchange('/SAY ' + body))

    async def compose(self, request):
        session = self.browser.current(request, mutate=True)
        payload = await object_body(request)
        composition = Composition.parse(payload, session.bridge.state)
        async with session.bridge.lock:
            if session.bridge.state.get('secret'):
                raise BridgeError('Finish or cancel the current password prompt first')
            if session.bridge.state.get('core_updates') == 1:
                return self.browser.response(session, await composition.update(session.bridge))
            stopped = await composition.open_editor(session.bridge)
            if stopped is not None:
                return self.browser.response(session, stopped)
            stopped = await composition.write_editor(session.bridge)
            if stopped is not None:
                return self.browser.response(session, stopped)
            result = await composition.finish_editor(session.bridge)
        return self.browser.response(session, result)

    async def gather(self, request):
        session = self.browser.current(request, mutate=True)
        payload = await object_body(request)
        lines = gather_lines(payload.get('body'))
        async with session.bridge.lock:
            if dialogue_active(session.bridge.state) or session.bridge.state.get('input'):
                raise BridgeError('Finish the current dialogue first')
            if lines is None and session.bridge.state.get('core_operations') == 1:
                cursor = payload.get('cursor', 0)
                if not valid_position(cursor):
                    raise ValueError('Invalid Gather position')
                return self.browser.response(
                    session, await session.bridge.view('gather', 0, cursor)
                )
            if lines is not None and session.bridge.state.get('core_updates') == 1:
                return self.browser.response(
                    session,
                    await session.bridge.update(
                        'gather', body=''.join(line + '\r\n' for line in lines)
                    ),
                )
            result, ready = await _begin_legacy_gather(session.bridge, lines)
            if not ready:
                return self.browser.response(session, result)
            for line in lines:
                result = await session.bridge.exchange(line)
                if result['text'].startswith('ERR '):
                    return self.browser.response(session, result)
            if session.bridge.state.get('gather'):
                result = await session.bridge.exchange('//')
        return self.browser.response(session, result)
