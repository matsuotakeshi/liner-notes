"""HTTP lifetime and storage-failure contracts with one isolated in-memory BBS."""

import asyncio
import base64
from http.cookies import SimpleCookie
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import AsyncMock, Mock, patch

from aiohttp import ClientTimeout, WSServerHandshakeError, WSMsgType, web
from aiohttp.test_utils import TestClient, TestServer

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from webui.app import create_app, MAX_EVENT_STREAMS, WebSession
from webui.bbs_transport import Bridge, BridgeError
from web_upload_scenarios import UploadScenarios
from web_download_scenarios import DownloadScenarios


class SessionFixture(unittest.IsolatedAsyncioTestCase):
    web_options = {}

    async def asyncSetUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.spool = Path(tmp.name)
        self.bridge = Bridge('unused', 1)
        self.bridge.state = dict(user=0)
        cfg = {
            'web': {
                'origin': 'http://example.test',
                'secure_cookies': False,
                'spool': tmp.name,
                **self.web_options,
                'link_control_socket': str(Path(tmp.name) / 'control.sock'),
            },
            'bbs': {'host': 'unused', 'port': 1},
        }
        self.app = create_app(cfg)
        self.request_arrived = asyncio.Event()

        @web.middleware
        async def note_arrival(request, handler):
            if request.method == 'GET' and request.path.endswith('/api/session'):
                self.request_arrived.set()
            return await handler(request)

        self.app.middlewares.insert(0, note_arrival)
        self.client = TestClient(
            TestServer(self.app),
            timeout=ClientTimeout(total=8),
            headers={'Host': 'example.test', 'Origin': 'http://example.test'},
        )
        await self.client.start_server()
        self.addAsyncCleanup(self.client.close)
        with patch.object(Bridge, 'open', AsyncMock(return_value=self.bridge)):
            r = await self.client.post('/notes/api/session', json={})
        self.assertEqual(r.status, 200)
        self.cookie = next(iter(r.cookies.values())).OutputString().split(';', 1)[0]
        self.csrf = (await r.json())['csrf']
        self.headers = {'Cookie': self.cookie, 'X-CSRF-Token': self.csrf}

    async def auth(self):
        return await self.client.post(
            '/notes/api/auth',
            headers=self.headers,
            json={'login': 'alice', 'password': 'fixture-password'},
        )

    def install_dialogue(self, game_error=False):
        async def exchange(command):
            if command == 'LOGIN alice':
                self.bridge.state.update(secret=1, password_mode=97)
            elif command == 'fixture-password':
                self.bridge.state.update(user=1, username='alice', secret=0, password_mode=0)
            elif command == 'GAMES' and game_error:
                raise ConnectionError('fixture')
            return {'state': dict(self.bridge.state), 'text': ''}

        self.bridge.exchange = exchange

    async def session_headers(self, reply):
        return {
            'Cookie': next(iter(reply.cookies.values())).OutputString().split(';', 1)[0],
            'X-CSRF-Token': (await reply.json())['csrf'],
        }

    def exchange_commands(self):
        return [item.args[0] for item in self.bridge.exchange.await_args_list]

    def assert_no_staged_uploads(self):
        self.assertFalse(list(self.spool.glob('upload-*')))

    async def member_headers(self):
        self.install_dialogue()
        reply = await self.auth()
        self.assertEqual(reply.status, 200)
        return await self.session_headers(reply)

    async def upload_headers(self):
        return {
            **await self.member_headers(),
            'X-File-Name': base64.b64encode(b'note.txt').decode(),
        }


class TestUploadAdmission(SessionFixture):
    web_options = {'max_spool_bytes': 8}

    async def test_pending_bodies_count_against_session_and_shared_spool_limits(self):
        headers = await self.upload_headers()
        self.bridge.exchange = AsyncMock(side_effect=BridgeError('fixture: refused'))
        peer = Bridge('unused', 1)
        peer.state.update(user=2, username='bob')
        other = WebSession(peer, member=2)
        self.app['sessions']['second'] = other
        cookies = {next(iter(SimpleCookie(headers['Cookie']))): 'second'}
        route = '/notes/api/upload'
        waiting = asyncio.Queue()
        release = asyncio.Event()

        async def delayed_body(size):
            waiting.put_nowait(None)
            await release.wait()
            yield b'x'  # Short read releases both the spool file and the reservation.

        pending = []
        with patch('aiohttp.StreamReader.iter_chunked', side_effect=delayed_body):
            try:
                for _ in range(2):
                    request = self.client.post(route, headers=headers, data=b'data')
                    pending.append(asyncio.ensure_future(request))
                    await asyncio.wait_for(waiting.get(), 5)
                self.assertEqual(len(list(self.spool.glob('upload-*'))), 2)
                third = await self.client.post(route, headers=headers, data=b'x')
                self.assertEqual(third.status, 409)
                self.assertEqual((await third.json())['error'], 'Two uploads are already active')
                shared = await self.client.post(
                    route,
                    headers={**headers, 'X-CSRF-Token': other.csrf},
                    cookies=cookies,
                    data=b'x',
                )
                self.assertEqual(shared.status, 409)
                self.assertEqual(
                    (await shared.json())['error'], 'Web transfer spool capacity reached'
                )
            finally:
                release.set()
                replies = await asyncio.gather(*pending)

        self.assertEqual([r.status for r in replies], [400, 400])
        self.bridge.exchange.assert_not_awaited()
        self.assert_no_staged_uploads()
        retry = await self.client.post(route, headers=headers, data=b'12345678')
        self.assertEqual(retry.status, 409)
        self.assertEqual((await retry.json())['error'], 'fixture: refused')
        self.bridge.exchange.assert_awaited_once()


class TestSessionLifetime(UploadScenarios, DownloadScenarios, SessionFixture):
    """Keep the original unittest IDs and a fresh HTTP session for each scenario."""

    async def test_registration_validation_reports_the_field_without_contacting_the_bbs(self):
        self.bridge.exchange = AsyncMock()
        for login, password, code in (
            ('Alice', 'fixture-password', 'invalid_login'),
            ('alice', '短い', 'invalid_password'),
            ('alice', 'a' * 129, 'invalid_password'),
            ('alice', 'cannot\nregister', 'invalid_password'),
        ):
            with self.subTest(code=code):
                response = await self.client.post(
                    '/notes/api/auth',
                    headers=self.headers,
                    json={'login': login, 'password': password, 'register': True},
                )
                self.assertEqual(response.status, 409)
                payload = await response.json()
                self.assertEqual(payload['code'], code)
                self.assertNotIn(password, payload['error'])
        self.bridge.exchange.assert_not_awaited()

    async def test_link_control_checks_current_member_at_handoff(self):
        ident, session = next(iter(self.app['sessions'].items()))
        session.member = 1
        self.bridge.state.update(user=1, admin=1)
        reader = Mock(readline=AsyncMock(return_value=b'{"ok":true}\n'))
        writer = Mock(drain=AsyncMock(), wait_closed=AsyncMock())
        with patch(
            'webui.app.asyncio.open_unix_connection',
            AsyncMock(return_value=(reader, writer)),
            create=True,
        ):
            self.bridge.exchange = AsyncMock()
            reply = await self.client.get('/notes/api/link', headers=self.headers)
            self.assertEqual(reply.status, 200)
            writer.write.assert_called_once()
            writer.reset_mock()

            async def retire(command):
                self.assertEqual(command, 'PING')
                self.app['sessions'].pop(ident)

            self.bridge.exchange = retire
            reply = await self.client.post(
                '/notes/api/link', headers=self.headers, json={'action': 'pause', 'peer': 'a' * 64}
            )
            self.assertEqual(reply.status, 401)
            writer.write.assert_not_called()
            writer.close.assert_called_once()

    async def test_notification_stream_slots_are_reusable(self):
        async def subscribe():
            return await self.client.ws_connect(
                '/notes/api/events',
                headers=self.headers,
                protocols=('liner-notes-v1', 'csrf.' + self.csrf),
            )

        for _ in range(MAX_EVENT_STREAMS):
            stream = await subscribe()
            self.addAsyncCleanup(stream.close)
        with self.assertRaises(WSServerHandshakeError) as denied:
            await subscribe()
        self.assertEqual(denied.exception.status, 429)
        await stream.close()
        replacement = await subscribe()
        await replacement.close()

    async def test_dialogue_completion_replaces_cookie_and_ends_old_subscription(self):
        self.install_dialogue()
        ws = await self.client.ws_connect(
            '/notes/api/events',
            headers=self.headers,
            protocols=('liner-notes-v1', 'csrf.' + self.csrf),
        )
        self.addAsyncCleanup(ws.close)
        prompt = await self.client.post(
            '/notes/api/input', headers=self.headers, json={'line': 'LOGIN alice'}
        )
        challenge = (await prompt.json())['secret_challenge']
        reply = await self.client.post(
            '/notes/api/secret',
            headers=self.headers,
            json={'challenge': challenge, 'password': 'fixture-password'},
        )
        self.assertEqual(reply.status, 200)
        self.assertNotEqual((await reply.json())['csrf'], self.csrf)
        self.assertTrue(reply.cookies)
        self.assertNotIn(next(iter(SimpleCookie(self.cookie).values())).value, self.app['sessions'])
        message = await asyncio.wait_for(ws.receive(), 3)
        self.assertIn(message.type, (WSMsgType.CLOSE, WSMsgType.CLOSED))
        await ws.close()
        self.assertEqual(next(iter(self.app['sessions'].values())).event_streams, 0)

    async def test_event_stream_releases_slot_when_member_expires(self):
        _, session = next(iter(self.app['sessions'].items()))
        session.member = 1
        self.bridge.state.update(user=1)
        stream = await self.client.ws_connect(
            '/notes/api/events',
            headers=self.headers,
            protocols=('liner-notes-v1', 'csrf.' + self.csrf),
        )
        self.addAsyncCleanup(stream.close)
        self.assertEqual(session.event_streams, 1)
        self.bridge.state.update(user=0)
        info = await self.client.get('/notes/api/session', headers=self.headers)
        self.assertEqual(info.status, 401)
        self.assertIn(
            (await asyncio.wait_for(stream.receive(), 3)).type, (WSMsgType.CLOSE, WSMsgType.CLOSED)
        )
        self.assertEqual(session.event_streams, 0)

    async def test_inflight_guest_request_keeps_its_original_identity(self):
        self.install_dialogue()
        exchange = self.bridge.exchange
        fetching_games, release = asyncio.Event(), asyncio.Event()

        async def gated(command):
            if command == 'GAMES':
                fetching_games.set()
                await release.wait()
            return await exchange(command)

        self.bridge.exchange = gated
        signing_in = asyncio.create_task(self.auth())
        try:
            await asyncio.wait_for(fetching_games.wait(), 3)
            guest_info = asyncio.ensure_future(
                self.client.get('/notes/api/session', headers=self.headers)
            )
            await asyncio.wait_for(self.request_arrived.wait(), 3)
        finally:
            release.set()
        self.assertEqual((await signing_in).status, 200)
        self.assertEqual((await guest_info).status, 401)

    async def test_error_after_authentication_retires_guest(self):
        self.install_dialogue(game_error=True)
        reply = await self.auth()
        self.assertEqual(reply.status, 503)
        self.assertFalse(self.app['sessions'])
        self.assertTrue(self.bridge.closed)

    async def test_interactive_logout_retires_the_member_connection(self):
        self.install_dialogue()
        reply = await self.auth()
        headers = await self.session_headers(reply)

        async def sign_out(command):
            self.assertEqual(command, 'LOGOUT')
            self.bridge.state.update(user=0, username='')
            return {'state': dict(self.bridge.state), 'text': 'Logged out'}

        self.bridge.exchange = sign_out
        result = await self.client.post(
            '/notes/api/input', headers=headers, json={'line': 'LOGOUT'}
        )
        self.assertEqual(result.status, 200)
        self.assertFalse((await result.json())['state']['user'])
        self.assertFalse(self.app['sessions'])
        self.assertTrue(self.bridge.closed)


if __name__ == '__main__':
    unittest.main()
