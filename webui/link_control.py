"""Forward validated administrator requests to the configured link service."""

import asyncio
import json

from aiohttp import web

from .bbs_transport import BridgeError
from .http_boundary import object_body
from .operations import validate_link_action


class LinkControl:
    """Recheck the original session after waiting for both the socket and the BBS."""

    def __init__(self, current, cfg):
        self.current = current
        self.cfg = cfg

    def _require_admin(self, request, session):
        if self.current(request, mutate=request.method == 'POST') is not session:
            raise web.HTTPUnauthorized(text='Session changed')
        state = session.bridge.state
        if not session.member or state.get('user') != session.member or not state.get('admin'):
            raise web.HTTPForbidden(text='Administrator required')
        if any(
            state.get(k)
            for k in (
                'editing',
                'secret',
                'chat',
                'gather',
                'input',
                'confirmation',
                'talk',
                'door',
                'binary',
            )
        ):
            raise BridgeError('Finish the current dialogue before managing links')

    async def handle(self, request):
        session = self.current(request, mutate=request.method == 'POST')

        self._require_admin(request, session)
        path = self.cfg.get('link_control_socket')
        if not path:
            raise web.HTTPNotFound(text='Link management is not configured')
        body = await object_body(request) if request.method == 'POST' else {'action': 'status'}
        validate_link_action(body)
        async with asyncio.timeout(8):
            reader, writer = await asyncio.open_unix_connection(path, limit=1048576)
            try:
                await self._send(request, session, writer, body)
                await writer.drain()
                raw = await reader.readline()
                if len(raw) > 1048576:
                    raise ValueError('Link status too large')
                result = json.loads(raw)
                if 'error' in result:
                    raise ValueError(result['error'])
                return web.json_response(result)
            finally:
                writer.close()
                await writer.wait_closed()

    async def _send(self, request, session, writer, body):
        async with session.bridge.lock:
            self._require_admin(request, session)
            await session.bridge.exchange('PING')
            # No await between the renewed authority check and handoff.
            self._require_admin(request, session)
            writer.write(json.dumps(body).encode() + b'\n')
