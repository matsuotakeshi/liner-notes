"""Keep each Web request bound to its original BBS identity across login and logout."""

import asyncio
import json
import re
import secrets

from aiohttp import web

from .bbs_transport import BridgeError


class SessionIdentity:
    def __init__(self, sessions, cookie, base, secure):
        self.sessions = sessions
        self.cookie = cookie
        self.base = base
        self.secure = secure

    def set_cookie(self, response, ident):
        response.set_cookie(
            self.cookie, ident, httponly=True, secure=self.secure, samesite='Strict', path=self.base
        )

    @web.middleware
    async def check(self, request, handler):
        ident = request.cookies.get(self.cookie, '')
        session = self.sessions.get(ident)
        if not session or not request.path.startswith(self.base + 'api/'):
            return await handler(request)
        if request.path in (self.base + 'api/terminal', self.base + 'api/events'):
            # Events check their admission cookie throughout the stream.
            # The terminal has its own BBS connection and login.
            return await handler(request)
        if session.member:
            return await self._member(request, handler, ident, session)
        return await self._guest(request, handler, ident, session)

    async def _member(self, request, handler, ident, session):
        """Retire the connection after an interactive logout, even on handler failure."""
        try:
            if session.bridge.state.get('user') != session.member:
                raise web.HTTPUnauthorized(text='Session expired')
            reply = await handler(request)
            member = session.bridge.state.get('user')
            if member and member != session.member:
                raise web.HTTPUnauthorized(text='Session changed')
            return reply
        finally:
            if session.bridge.state.get('user') != session.member and self.sessions.pop(
                ident, None
            ):
                await self._close_terminal(session)
                await session.bridge.close()

    async def _guest(self, request, handler, ident, session):
        async with session.guest_lock:
            self._require_current(ident, session)
            try:
                reply = await handler(request)
                member = session.bridge.state.get('user')
                if not member:
                    return reply
                # Any guest dialogue can finish authentication, including a password prompt.
                return await self._promote(ident, session, member, reply)
            except BaseException as error:
                if session.bridge.state.get('user') or isinstance(error, asyncio.CancelledError):
                    self.sessions.pop(ident, None)
                    await session.bridge.close()
                raise

    def is_current(self, ident, session):
        """Check only the original cookie binding. Member checks are separate."""
        return self.sessions.get(ident) is session

    def _require_current(self, ident, session):
        if not self.is_current(ident, session):
            raise web.HTTPUnauthorized(text='Session expired')

    @staticmethod
    async def _close_terminal(session):
        if session.terminal_ws is not None and session.terminal_ws.prepared:
            await session.terminal_ws.close()

    async def _promote(self, ident, session, member, reply):
        """Check the handler result and refresh the game list under the guest lock."""
        payload = json.loads(reply.body)
        if payload.get('state', {}).get('user') != member:
            raise BridgeError('Sign-in result unavailable; please reconnect')
        async with session.bridge.lock:
            games = await session.bridge.exchange('GAMES')
        self._require_current(ident, session)
        if session.bridge.state.get('user') != member:
            raise web.HTTPUnauthorized(text='Session expired')
        session.games = [
            {'id': int(m[1]), 'title': m[2].rstrip('\r')}
            for m in re.finditer(r'^GAME (\d+) \d+ (.*)\r?$', games['text'], re.M)
        ]
        await self._close_terminal(session)
        self._require_current(ident, session)
        return self._rotate(ident, session, member, payload)

    def _rotate(self, ident, session, member, payload):
        """Replace the guest cookie and tokens without yielding to other requests."""
        session.downloads.clear()
        session.member = member
        session.csrf = secrets.token_urlsafe(32)
        payload['csrf'] = session.csrf
        payload['state']['games'] = session.games
        result = web.json_response(payload)
        new_id = secrets.token_urlsafe(32)
        self.set_cookie(result, new_id)
        del self.sessions[ident]
        self.sessions[new_id] = session
        return result
