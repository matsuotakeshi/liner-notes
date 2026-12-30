"""Web login, registration and interactive input for the current BBS dialogue."""

import re
import secrets

from aiohttp import web

from .bbs_transport import BridgeError
from .http_boundary import object_body


def valid_password_text(password: str) -> bool:
    """Check Web input shape only. The BBS authenticates the member."""
    return 8 <= len(password.encode('utf-8')) <= 128 and not any(
        ord(c) < 32 or ord(c) == 127 for c in password
    )


class DialogueRoutes:
    """Keep line and secret input separate, including after a wait for the bridge."""

    def __init__(self, browser):
        self.browser = browser

    @staticmethod
    def _require_idle(session):
        if any(
            session.bridge.state.get(k)
            for k in ('user', 'editing', 'secret', 'chat', 'gather', 'input')
        ):
            raise BridgeError('Finish the current dialogue or sign out before signing in')

    async def authenticate(self, request):
        session = self.browser.current(request, mutate=True)
        body = await object_body(request)
        self._require_idle(session)
        login = body.get('login', '')
        password = body.get('password', '')
        register = bool(body.get('register'))
        automatic = register and session.bridge.state.get('auto_id')
        detailed = register and session.bridge.state.get('registration_detailed')
        if register and session.bridge.state.get('registration_closed'):
            return web.json_response(
                {'code': 'registration_closed', 'error': 'Registration is closed'}, status=409
            )
        if not (automatic and login == '') and (
            not isinstance(login, str) or not re.fullmatch(r'[a-z0-9_-]{1,32}', login)
        ):
            return web.json_response(
                {'code': 'invalid_login', 'error': 'Invalid login name'}, status=409
            )
        if not (detailed and password == '') and (
            not isinstance(password, str)
            or not valid_password_text(password)
        ):
            return web.json_response(
                {
                    'code': 'invalid_password',
                    'error': 'Password must be 8–128 bytes without controls',
                },
                status=409,
            )
        async with session.bridge.lock:
            self._require_idle(session)
            command = 'REGISTER' if automatic else ('REGISTER ' if register else 'LOGIN ') + login
            result = await session.bridge.exchange(command)
            if session.bridge.state.get('secret') and not detailed:
                result = await session.bridge.exchange(password)
            # Detailed application forms continue through the interactive form.
        return self.browser.response(session, result)

    async def input_line(self, request):
        session = self.browser.current(request, mutate=True)
        payload = await object_body(request)
        line = payload.get('line', '')
        if not isinstance(line, str):
            raise ValueError('Invalid input')
        # The Web console is for line interaction. Passwords have a separate
        # endpoint so an obsolete form cannot become an ordinary BBS command.
        async with session.bridge.lock:
            if session.bridge.state.get('secret'):
                raise BridgeError('Use the password prompt')
            in_text = any(session.bridge.state.get(k) for k in ('editing', 'chat', 'gather'))
            if not in_text and re.match(
                r'(?i)\s*(CONNECTOR|RAW|MENU|QUIT|TRANSFER|DOOR|Z(?:UPLOAD|DOWNLOAD|RESUME|MAIL)[A-Z]*|(?:MAIL)?(?:UPLOAD|DOWNLOAD)[A-Z]*)\b',
                line,
            ):
                raise BridgeError('Use the Web transfer controls or the terminal for this command')
            return self.browser.response(session, await session.bridge.exchange(line))

    async def secret_input(self, request):
        session = self.browser.current(request, mutate=True)
        payload = await object_body(request)
        challenge = payload.get('challenge')
        cancel = payload.get('cancel', False)
        password = payload.get('password', '')
        if not isinstance(challenge, str) or not re.fullmatch(r'[A-Za-z0-9_-]{32}', challenge):
            raise ValueError('Invalid password prompt')
        if type(cancel) is not bool or (cancel and password) or not isinstance(password, str):
            raise ValueError('Invalid password input')
        if not cancel and not valid_password_text(password):
            raise ValueError('Password must be 8–128 bytes without controls')
        async with session.bridge.lock:
            state = session.bridge.state
            if (
                not state.get('secret')
                or not session.secret_mode
                or state.get('password_mode') != session.secret_mode
                or not secrets.compare_digest(challenge, session.secret_challenge)
            ):
                raise BridgeError('Password prompt expired')
            session.secret_challenge = ''
            result = await session.bridge.exchange('/CANCEL' if cancel else password)
            return self.browser.response(session, result)
