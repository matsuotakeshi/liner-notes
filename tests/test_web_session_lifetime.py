"""HTTP lifetime and storage-failure contracts with one isolated in-memory BBS."""

import asyncio
import base64
import hashlib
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

    async def member_headers(self):
        self.install_dialogue()
        reply = await self.auth()
        self.assertEqual(reply.status, 200)
        return {
            'Cookie': next(iter(reply.cookies.values())).OutputString().split(';', 1)[0],
            'X-CSRF-Token': (await reply.json())['csrf'],
        }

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
        self.assertFalse(list(self.spool.glob('upload-*')))
        retry = await self.client.post(route, headers=headers, data=b'12345678')
        self.assertEqual(retry.status, 409)
        self.assertEqual((await retry.json())['error'], 'fixture: refused')
        self.bridge.exchange.assert_awaited_once()


class TestSessionLifetime(SessionFixture):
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
        headers = {
            'Cookie': next(iter(reply.cookies.values())).OutputString().split(';', 1)[0],
            'X-CSRF-Token': (await reply.json())['csrf'],
        }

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

    async def test_upload_headers_fail_before_admission(self):
        headers = await self.upload_headers()
        self.bridge.exchange = AsyncMock()

        def encoded(value):
            return base64.b64encode(value.encode()).decode()

        for key, value, error in (
            ('X-Upload-Resume', '-1', 'Invalid resume ID'),
            ('X-Upload-Resume', '2147483647', 'Invalid resume ID'),
            ('X-File-Name', encoded('../note'), 'Invalid filename'),
            ('X-File-Name', encoded('\u3042' * 34), 'Invalid filename'),
            ('X-File-Description', encoded('\u3042' * 81), 'Invalid description or board'),
            ('X-File-Board-Encoded', encoded('a\nb'), 'Invalid description or board'),
            ('X-File-Board', 'b' * 49, 'Invalid description or board'),
        ):
            with self.subTest(key=key, error=error):
                response = await self.client.post(
                    '/notes/api/upload', headers={**headers, key: value}, data=b'data'
                )
                self.assertEqual(response.status, 400)
                self.assertEqual((await response.json())['error'], 'Invalid request: ' + error)
        progress = await self.client.get('/notes/api/progress', headers=headers)
        self.assertEqual((await progress.json())['transfers'], [])
        self.assertFalse(list(self.spool.glob('upload-*')))
        self.bridge.exchange.assert_not_awaited()

    async def test_upload_body_mismatch_releases_spool_and_progress(self):
        headers = await self.upload_headers()
        self.bridge.exchange = AsyncMock()
        for body, error in (
            (b'abc', 'Incomplete HTTP upload'),
            (b'abcde', 'Upload exceeds declared size'),
        ):
            with self.subTest(error=error):

                async def chunks(size):
                    self.assertEqual(size, 65536)
                    yield body[:2]
                    yield body[2:]

                with patch('aiohttp.StreamReader.iter_chunked', side_effect=chunks):
                    response = await self.client.post(
                        '/notes/api/upload', headers=headers, data=b'data'
                    )
                    self.assertEqual(response.status, 400)
                    self.assertEqual((await response.json())['error'], 'Invalid request: ' + error)
                progress = await self.client.get('/notes/api/progress', headers=headers)
                self.assertEqual((await progress.json())['transfers'], [])
                self.assertFalse(list(self.spool.glob('upload-*')))
        self.bridge.exchange.assert_not_awaited()

    async def test_upload_resume_rejects_unmatched_or_cancelled_state_before_sending(self):
        headers = {**await self.upload_headers(), 'X-Upload-Resume': '7'}
        state = dict(
            id=7, state='ACTIVE', received=2, size=4, sha256=hashlib.sha256(b'data').hexdigest()
        )
        self.bridge.state['core_session_controls'] = 1
        self.bridge.exchange = AsyncMock()
        for mismatch in (
            {'id': 8},
            {'state': 'CANCELLED'},
            {'received': -1},
            {'received': 5},
            {'size': 3},
            {'sha256': '0' * 64},
        ):
            with self.subTest(mismatch=mismatch):
                self.bridge.view = AsyncMock(
                    return_value={'data': {'upload': {**state, **mismatch}}}
                )
                response = await self.client.post(
                    '/notes/api/upload', headers=headers, data=b'data'
                )
                self.bridge.view.assert_awaited_once_with('upload_status', 7, 0)
                self.assertEqual(response.status, 409)
                payload = await response.json()
                self.assertEqual(payload['error'], 'Resume file differs or upload was cancelled')
                self.assertEqual(
                    (payload['phase'], payload['resume_id'], payload['sent']), ('waiting', 0, 0)
                )
        self.bridge.exchange.assert_not_awaited()
        self.assertFalse(list(self.spool.glob('upload-*')))
        self.assertFalse(list((self.spool / 'resumes').iterdir()))

    async def test_mail_resume_uses_confirmed_offset_then_recovers_committed_receipt(self):
        headers = {**await self.upload_headers(), 'X-Upload-Resume': '7'}
        digest = hashlib.sha256(b'data').hexdigest()
        path = '/notes/api/upload?kind=mail'
        self.bridge.exchange = AsyncMock(
            side_effect=[
                {'text': f'UPLOADSTATUS 7 ACTIVE 2 4 {digest}\r\n'},
                {'text': 'RECEIVED 7 4'},
                {'text': f'UPLOADED 8 4 {digest}'},
            ]
        )
        failed = await self.client.post(path, headers=headers, data=b'data')
        self.assertEqual(failed.status, 409)
        self.assertEqual((await failed.json())['resume_id'], 7)
        self.assertEqual(
            [item.args[0] for item in self.bridge.exchange.await_args_list],
            ['MFILESTATUS 7', 'MFILEPUT 7 2 dGE=', 'MFILEFINISH 7'],
        )
        records = await self.client.get('/notes/api/resumes', headers=headers)
        self.assertEqual([row['id'] for row in (await records.json())['uploads']], [7])

        committed = dict(id=7, state='COMMITTED', received=4, size=4, sha256=digest)
        self.bridge.state['core_session_controls'] = 1
        self.bridge.view = AsyncMock(return_value={'data': {'upload': committed}})
        self.bridge.exchange = AsyncMock()
        recovered = await self.client.post(path, headers=headers, data=b'data')
        self.assertEqual(recovered.status, 200)
        self.assertEqual(
            await recovered.json(), dict(id=7, size=4, sha256=digest, already_committed=True)
        )
        self.bridge.view.assert_awaited_once_with('mail_upload', 7, 0)
        self.bridge.exchange.assert_not_awaited()
        records = await self.client.get('/notes/api/resumes', headers=headers)
        self.assertEqual((await records.json())['uploads'], [])
        self.assertFalse(list(self.spool.glob('upload-*')))

    async def test_legacy_resume_requires_the_requested_id(self):
        headers = {**await self.upload_headers(), 'X-Upload-Resume': '7'}
        reply = f'UPLOADSTATUS 77 ACTIVE 0 4 {hashlib.sha256(b"data").hexdigest()}'
        self.bridge.exchange = AsyncMock(return_value={'text': reply + '\r\n'})
        response = await self.client.post('/notes/api/upload', headers=headers, data=b'data')
        self.assertEqual(response.status, 409)
        self.assertEqual((await response.json())['error'], reply)
        self.bridge.exchange.assert_awaited_once_with('FILESTATUS 7')

    async def test_upload_stops_at_last_confirmed_chunk(self):
        headers = await self.upload_headers()
        for block, size, command in ((0, 672, 'FILEPUT'), (65536, 65536, 'FILEPUTBLOCK')):
            with self.subTest(block=block):
                self.bridge.state['transfer_block'] = block
                data = b'x' * size + b'end'
                self.bridge.exchange = AsyncMock(
                    side_effect=[
                        {'text': 'UPLOAD 12'},
                        {'text': f'RECEIVED 12 {size}\r\n'},
                        {'text': f'RECEIVED 12 {len(data)}0'},
                    ]
                )
                response = await self.client.post('/notes/api/upload', headers=headers, data=data)
                self.assertEqual(response.status, 409)
                payload = await response.json()
                self.assertEqual(payload['phase'], 'sending')
                self.assertEqual(payload['sent'], size)
                self.assertEqual(payload['resume_id'], 12)
                self.assertEqual(payload['expected'], len(data))
                calls = self.bridge.exchange.await_args_list
                self.assertEqual(len(calls), 3)
                self.assertEqual(
                    calls[1].args, (f'{command} 12 0 ' + base64.b64encode(data[:size]).decode(),)
                )
                self.assertEqual(calls[2].args, (f'{command} 12 {size} ZW5k',))
                self.assertFalse(list(self.spool.glob('upload-*')))
                records = await self.client.get('/notes/api/resumes', headers=headers)
                (record,) = (await records.json())['uploads']
                self.assertEqual(record['id'], 12)
                self.assertFalse(record['active'])

    async def test_empty_upload_finish_timeout_keeps_recovery_record(self):
        headers = await self.upload_headers()
        self.bridge.exchange = AsyncMock(
            side_effect=[{'text': 'UPLOAD 23'}, asyncio.TimeoutError()]
        )
        response = await self.client.post('/notes/api/upload', headers=headers, data=b'')
        self.assertEqual(response.status, 409)
        self.bridge.exchange.assert_awaited_with('FILEFINISH 23', timeout=120)
        self.assertEqual(self.bridge.exchange.await_count, 2)
        self.assertEqual(
            await response.json(),
            dict(
                error='Transfer interrupted',
                resume_id=23,
                name='note.txt',
                kind='public',
                sent=0,
                expected=0,
                phase='verifying',
            ),
        )
        self.assertFalse(list(self.spool.glob('upload-*')))
        records = await self.client.get('/notes/api/resumes', headers=headers)
        self.assertEqual([row['id'] for row in (await records.json())['uploads']], [23])

    async def test_mail_upload_respects_dialogue_and_block_capability(self):
        headers = await self.upload_headers()
        self.bridge.state.update(editing=1, editor_kind=109)
        self.bridge.exchange = AsyncMock()
        for block, kind, secret in ((0, 'mail', 0), (65536, 'public', 0), (65536, 'mail', 1)):
            with self.subTest(block=block, kind=kind, secret=secret):
                self.bridge.state.update(transfer_block=block, secret=secret)
                response = await self.client.post(
                    '/notes/api/upload', params={'kind': kind}, headers=headers, data=b'data'
                )
                self.assertEqual(response.status, 409)
                self.assertEqual((await response.json())['phase'], 'waiting')
                self.assertFalse(list(self.spool.glob('upload-*')))
        self.bridge.exchange.assert_not_awaited()

        digest = hashlib.sha256(b'data').hexdigest()
        self.bridge.state.update(transfer_block=65536, secret=0, mail=1)
        self.bridge.exchange = AsyncMock(
            side_effect=[
                {'text': 'UPLOAD 34'},
                {'text': 'RECEIVED 34 4'},
                {'text': f'UPLOADED 34 4 {digest}'},
            ]
        )
        response = await self.client.post(
            '/notes/api/upload?kind=mail', headers=headers, data=b'data'
        )
        self.assertEqual(response.status, 200)
        self.assertEqual(
            [item.args[0] for item in self.bridge.exchange.await_args_list],
            [
                f'MFILESTART 4 {digest} bm90ZS50eHQ= -',
                'MFILEPUTBLOCK 34 0 ZGF0YQ==',
                'MFILEFINISH 34',
            ],
        )
        self.assertTrue(self.bridge.state['editing'])

    async def test_upload_exits_mail_under_lock_before_start_refusal(self):
        headers = await self.upload_headers()
        self.bridge.state.update(mail=1, editing=0)
        commands = []

        async def exchange(command):
            self.assertTrue(self.bridge.lock.locked())
            commands.append(command)
            return {'text': 'denied\r\n'}

        self.bridge.exchange = exchange
        failed = await self.client.post('/notes/api/upload', headers=headers, data=b'data')
        self.assertEqual(failed.status, 409)
        digest = hashlib.sha256(b'data').hexdigest()
        self.assertEqual(commands, ['MAIL EXIT', f'FILESTART 4 {digest} bm90ZS50eHQ= -'])
        result = await failed.json()
        self.assertEqual(
            (result['phase'], result['resume_id'], result['error']), ('waiting', 0, 'denied')
        )
        self.assertFalse(self.bridge.lock.locked())
        self.assertFalse(list(self.spool.glob('upload-*')))
        self.assertFalse(list((self.spool / 'resumes').iterdir()))

    async def test_failed_resume_record_write_stops_before_upstream_put(self):
        headers = await self.upload_headers()
        self.bridge.exchange = AsyncMock(return_value={'text': 'UPLOAD 18\r\n'})
        with patch('webui.transfers.os.replace', side_effect=OSError('fixture: save failed')):
            failed = await self.client.post('/notes/api/upload', headers=headers, data=b'data')
        self.assertEqual(failed.status, 409)
        result = await failed.json()
        self.assertEqual((result['phase'], result['resume_id'], result['sent']), ('sending', 18, 0))
        self.bridge.exchange.assert_awaited_once()
        self.assertFalse(self.bridge.lock.locked())
        self.assertFalse(list(self.spool.glob('upload-*')))
        self.assertFalse(list((self.spool / 'resumes').iterdir()))

    async def check_progress_visibility(self, headers, route, item):
        own = await self.client.get('/notes/api/progress', headers=headers)
        self.assertEqual(await own.json(), {'transfers': [item]})

        # Another login by the same member sees the busy resume record, not live progress.
        peer = Bridge('unused', 1)
        peer.state.update(user=1, username='alice')
        self.app['sessions']['peer'] = WebSession(peer, member=1)
        other = {next(iter(SimpleCookie(headers['Cookie']))): 'peer'}
        detail = await self.client.get(route, cookies=other)
        self.assertEqual(detail.status, 404)
        listing = await self.client.get('/notes/api/progress', cookies=other)
        self.assertEqual(await listing.json(), {'transfers': []})
        resumes = await self.client.get('/notes/api/resumes', cookies=other)
        rows = (await resumes.json())['uploads']
        self.assertEqual([(row['id'], row['active']) for row in rows], [(item['id'], True)])

    async def test_background_upload_exposes_progress_until_receipt(self):
        headers = {**await self.upload_headers(), 'X-Upload-Async': '1'}
        finishing = asyncio.Event()
        release = asyncio.Event()
        digest = hashlib.sha256(b'data').hexdigest()

        async def exchange(command, **kwargs):
            if command.startswith('FILESTART '):
                return {'text': 'UPLOAD 45'}
            if command == 'FILEPUT 45 0 ZGF0YQ==':
                return {'text': 'RECEIVED 45 4'}
            self.assertEqual(command, 'FILEFINISH 45')
            finishing.set()
            await release.wait()
            return {'text': f'UPLOADED 45 4 {digest}'}

        self.bridge.exchange = exchange
        try:
            response = await self.client.post('/notes/api/upload', headers=headers, data=b'data')
            self.assertEqual(response.status, 202)
            token = (await response.json())['transfer']
            await asyncio.wait_for(finishing.wait(), 5)
            route = '/notes/api/transfer/' + token
            progress = await self.client.get(route, headers=headers)
            item = await progress.json()
            self.assertNotIn('owner', item)
            self.assertNotIn('result', item)
            self.assertFalse(item['done'])
            self.assertEqual((item['phase'], item['sent'], item['id']), ('verifying', 4, 45))
            await self.check_progress_visibility(headers, route, item)
            self.assertTrue(self.bridge.lock.locked())
            self.assertEqual(len(list(self.spool.glob('upload-*'))), 1)
        finally:
            release.set()

        # Once the locked exchange yields to the next request, cleanup must be visible.
        async with self.bridge.lock:
            self.assertFalse(list(self.spool.glob('upload-*')))
            self.assertFalse(list((self.spool / 'resumes').iterdir()))
        progress = await self.client.get(route, headers=headers)
        item = await progress.json()
        self.assertTrue(item['done'])
        self.assertEqual(item['http_status'], 200)
        self.assertEqual(item['result'], dict(id=45, size=4, sha256=digest, transfer=token))

    async def test_background_exception_releases_spool_and_preserves_resume_id(self):
        headers = {**await self.upload_headers(), 'X-Upload-Async': '1'}
        for ident, error, code in (
            (56, asyncio.CancelledError(), 409),
            (57, RuntimeError('private detail'), 503),
        ):
            with self.subTest(code=code):
                interrupted = asyncio.Event()

                async def exchange(command):
                    if command.startswith('FILESTART '):
                        return {'text': f'UPLOAD {ident}'}
                    interrupted.set()
                    raise error

                self.bridge.exchange = exchange
                accepted = await self.client.post(
                    '/notes/api/upload', headers=headers, data=b'data'
                )
                self.assertEqual(accepted.status, 202)
                token = (await accepted.json())['transfer']
                await asyncio.wait_for(interrupted.wait(), 5)
                response = await self.client.get('/notes/api/transfer/' + token, headers=headers)
                item = await response.json()
                self.assertTrue(item['done'])
                self.assertIn('completed', item)
                self.assertEqual(item['http_status'], code)
                self.assertEqual(item['result']['resume_id'], ident)
                self.assertNotIn('private detail', item['result']['error'])
                self.assertFalse(self.bridge.lock.locked())
                self.assertFalse(list(self.spool.glob('upload-*')))
                records = await self.client.get('/notes/api/resumes', headers=headers)
                self.assertIn(ident, [row['id'] for row in (await records.json())['uploads']])

    async def test_upload_routes_and_commit_receipt(self):
        self.install_dialogue()
        reply = await self.auth()
        headers = {
            'Cookie': next(iter(reply.cookies.values())).OutputString().split(';', 1)[0],
            'X-CSRF-Token': (await reply.json())['csrf'],
            'X-File-Name': '44GCLnR4dA==',  # あ.txt
        }
        digest = hashlib.sha256(b'data').hexdigest()
        for kind, board, description, expected in (
            ('public', '-', '', f'FILESTART 4 {digest} 44GCLnR4dA== -'),
            (
                'public',
                '6LOH5paZ',
                '5qaC6KaB',
                f'FILESTARTIN 4 {digest} 44GCLnR4dA== 5qaC6KaB 6LOH5paZ',
            ),
            ('mail', '6LOH5paZ', '', f'MFILESTART 4 {digest} 44GCLnR4dA== -'),
        ):
            with self.subTest(kind=kind, board=board):
                fields = {**headers, 'X-File-Description': description}
                if board != '-':
                    fields['X-File-Board-Encoded'] = board
                self.bridge.exchange = AsyncMock(
                    side_effect=[
                        {'text': 'UPLOAD 7'},
                        {'text': 'RECEIVED 7 4'},
                        {'text': f'UPLOADED 7 4 {digest}'},
                    ]
                )
                response = await self.client.post(
                    '/notes/api/upload', params={'kind': kind}, headers=fields, data=b'data'
                )
                self.assertEqual(response.status, 200)
                self.assertEqual((await response.json())['id'], 7)
                prefix = 'MFILE' if kind == 'mail' else 'FILE'
                self.assertEqual(
                    [item.args[0] for item in self.bridge.exchange.await_args_list],
                    [expected, f'{prefix}PUT 7 0 ZGF0YQ==', f'{prefix}FINISH 7'],
                )

        self.bridge.exchange = AsyncMock(
            side_effect=[{'text': 'UPLOAD 8'}, {'text': 'RECEIVED 8 4'}, {'text': ''}]
        )
        failed = await self.client.post('/notes/api/upload', headers=headers, data=b'data')
        self.assertEqual(failed.status, 409)
        self.assertEqual((await failed.json())['resume_id'], 8)

    async def test_download_rejects_active_dialogue_and_wrong_mail_metadata(self):
        headers = await self.member_headers()
        self.bridge.exchange = AsyncMock()
        self.bridge.state.update(editor_kind=109, transfer_block=65536)
        path = '/notes/api/download'
        body = {'id': 14, 'kind': 'mail'}
        for mode in ('editing', 'secret', 'chat', 'gather'):
            with self.subTest(mode=mode):
                self.bridge.state[mode] = 1
                response = await self.client.post(path, headers=headers, json=body)
                self.assertEqual(response.status, 409)
                self.assertEqual(
                    (await response.json())['error'],
                    'Finish the current dialogue before transferring',
                )
                self.bridge.state[mode] = 0
        self.bridge.exchange.assert_not_awaited()

        digest = hashlib.sha256(b'data').hexdigest()
        self.bridge.exchange.return_value = {'text': f'FILE 140 4 {digest}\r\n'}
        response = await self.client.post(path, headers=headers, json=body)
        self.assertEqual(response.status, 409)
        self.bridge.exchange.assert_awaited_once_with('MFILEMETA 14')
        self.assertFalse(self.bridge.lock.locked())

    async def test_attachment_download_uses_private_protocol_and_one_use_url(self):
        headers = await self.member_headers()
        self.bridge.state.update(mail=1, transfer_block=65536)
        digest = hashlib.sha256(b'data').hexdigest()
        self.bridge.exchange = AsyncMock(
            side_effect=[
                {'text': 'OK'},
                {'text': f'FILE 14 4 {digest}\r\n'},
                {'text': 'FILEDATA 14 0 2 ZGE='},
                {'text': 'FILEDATA 14 2 2 dGE='},
            ]
        )
        issued = await self.client.post(
            '/notes/api/download-ticket',
            headers=headers,
            json={'id': 14, 'kind': 'mail', 'name': '\u3042 b.bin'},
        )
        url = (await issued.json())['url']
        response = await self.client.get(url, headers=headers)
        self.assertEqual(response.status, 200)
        self.assertEqual(await response.read(), b'data')
        self.assertEqual(response.headers['X-Content-SHA256'], digest)
        self.assertEqual(
            response.headers['Content-Disposition'],
            "attachment; filename*=UTF-8''%E3%81%82%20b.bin",
        )
        again = await self.client.get(url, headers=headers)
        self.assertEqual(again.status, 404)
        self.assertEqual(
            [call.args[0] for call in self.bridge.exchange.await_args_list],
            ['MAIL EXIT', 'MFILEMETA 14', 'MFILEGETBLOCK 14 0', 'MFILEGETBLOCK 14 2'],
        )

    async def test_public_download_checks_receipt_before_last_write(self):
        headers = await self.member_headers()
        ticket = 'ab' * 16
        digest = hashlib.sha256(b'data').hexdigest()
        events = []
        answers = {
            'FILEOPEN 14': f'DOWNLOAD {ticket} 4 {digest}',
            f'FILEFETCH {ticket} 0': 'DOWNLOADDATA 0 2 ZGE=',
            f'FILEFETCH {ticket} 2': 'DOWNLOADDATA 2 2 dGE=',
            f'FILEDONE {ticket} {digest}': 'DOWNLOADED 14\r\n',
        }

        async def exchange(command):
            self.assertTrue(self.bridge.lock.locked())
            events.append(command)
            return {'text': answers[command]}

        write = web.StreamResponse.write

        async def trace_write(stream, data):
            events.append(data)
            await write(stream, data)

        self.bridge.exchange = exchange
        with patch.object(web.StreamResponse, 'write', trace_write):
            response = await self.client.post(
                '/notes/api/download', headers=headers, json={'id': 14}
            )
            self.assertEqual(response.status, 200)
            self.assertEqual(await response.read(), b'data')
        self.assertEqual(response.headers['X-File-Size'], '4')
        self.assertEqual(
            response.headers['Content-Disposition'], 'attachment; filename="file-14.bin"'
        )
        self.assertEqual(
            events,
            [
                'FILEOPEN 14',
                f'FILEFETCH {ticket} 0',
                b'da',
                f'FILEFETCH {ticket} 2',
                f'FILEDONE {ticket} {digest}',
                b'ta',
            ],
        )

    async def test_download_error_after_headers_aborts_only_public_tickets(self):
        # Inspect writes at the HTTP boundary: clients cannot rely on a JSON error after prepare.
        headers = await self.member_headers()
        cookies = {k: v.value for k, v in SimpleCookie(headers['Cookie']).items()}
        route = next(
            entry
            for entry in self.app.router.routes()
            if entry.method == 'POST' and entry.resource.canonical == '/notes/api/download'
        )
        self.bridge.state['transfer_block'] = 65536
        ticket = 'cd' * 16
        digest = hashlib.sha256(b'data').hexdigest()
        cases = (
            ('mail', 'FILEDATA 15 0 4 ZGF0YQ==', 'response invalid'),
            ('public', 'DOWNLOADDATA 1 4 ZGF0YQ==', 'response invalid'),
            ('public', 'DOWNLOADDATA 0 0 -', 'length invalid'),
            ('public', 'DOWNLOADDATA 0 3 ZGF0YQ==', 'length invalid'),
            ('public', 'DOWNLOADDATA 0 5 ZGF0YSE=', 'length invalid'),
            ('public', 'DOWNLOADDATA 0 4 dGVzdA==', 'digest mismatch'),
            ('public', 'DOWNLOADDATA 0 4 ZGF0YQ==', 'completion not confirmed'),
        )
        for kind, data, error in cases:
            with self.subTest(kind=kind, data=data):
                request = Mock(method='POST', headers=headers, cookies=cookies)
                request.json = AsyncMock(return_value={'id': 14, 'kind': kind})
                stream = Mock(prepare=AsyncMock(), write=AsyncMock(), write_eof=AsyncMock())
                if kind == 'mail':
                    commands = ['MFILEMETA 14', 'MFILEGETBLOCK 14 0']
                    replies = [{'text': f'FILE 14 4 {digest}'}, {'text': data}]
                else:
                    commands = ['FILEOPEN 14', f'FILEFETCHBLOCK {ticket} 0']
                    replies = [{'text': f'DOWNLOAD {ticket} 4 {digest}'}, {'text': data}]
                    if error == 'completion not confirmed':
                        commands.append(f'FILEDONE {ticket} {digest}')
                        replies.append({'text': 'DOWNLOADED 140'})
                    commands.append(f'FILEABORT {ticket}')
                    replies.append(OSError('abort unavailable'))
                self.bridge.exchange = AsyncMock(side_effect=replies)
                with patch.object(web, 'StreamResponse', return_value=stream):
                    with self.assertRaisesRegex(BridgeError, 'Download ' + error):
                        await route.handler(request)
                self.assertEqual(
                    [item.args[0] for item in self.bridge.exchange.await_args_list], commands
                )
                stream.prepare.assert_awaited_once_with(request)
                stream.write.assert_not_awaited()
                stream.write_eof.assert_not_awaited()
                request.transport.close.assert_called_once_with()
                self.assertFalse(self.bridge.lock.locked())

    async def test_download_ticket_limits_and_expiry(self):
        headers = await self.member_headers()
        path = '/notes/api/download-ticket'
        self.bridge.exchange = AsyncMock(return_value={'text': 'not available'})
        with patch('webui.app.time') as clock:
            clock.monotonic.return_value = 100
            urls = []
            for ident in range(1, 17):
                response = await self.client.post(path, headers=headers, json={'id': ident})
                self.assertEqual(response.status, 200)
                urls.append((await response.json())['url'])
            self.assertEqual(len(set(urls)), 16)
            full = await self.client.post(path, headers=headers, json={'id': 17})
            self.assertEqual(full.status, 409)
            self.assertEqual((await full.json())['error'], 'Download ticket capacity reached')
            invalid = await self.client.post(path, headers=headers, json={'id': 17, 'name': '../a'})
            self.assertEqual(invalid.status, 400)

            # At the exact deadline a GET still consumes the ticket, even on upstream refusal.
            clock.monotonic.return_value = 160
            refused = await self.client.get(urls[0], headers=headers)
            self.assertEqual(refused.status, 409)
            repeated = await self.client.get(urls[0], headers=headers)
            self.assertEqual(repeated.status, 404)
            fresh = await self.client.post(path, headers=headers, json={'id': 17})
            self.assertEqual(fresh.status, 200)
            pruned = await self.client.get(urls[1], headers=headers)
            self.assertEqual(pruned.status, 404)
            clock.monotonic.return_value = 221
            expired = await self.client.get((await fresh.json())['url'], headers=headers)
            self.assertEqual(expired.status, 404)
        self.bridge.exchange.assert_awaited_once_with('FILEOPEN 1')

    async def test_guest_download_link_is_retired_at_login(self):
        response = await self.client.post(
            '/notes/api/download-ticket', headers=self.headers, json={'id': 14}
        )
        self.assertEqual(response.status, 200)
        url = (await response.json())['url']
        headers = await self.member_headers()
        self.bridge.exchange = AsyncMock()
        stale = await self.client.get(url, headers=headers)
        self.assertEqual(stale.status, 404)
        self.bridge.exchange.assert_not_awaited()

    async def test_spool_failure_releases_admission(self):
        self.install_dialogue()
        reply = await self.auth()
        headers = {
            'Cookie': next(iter(reply.cookies.values())).OutputString().split(';', 1)[0],
            'X-CSRF-Token': (await reply.json())['csrf'],
            'X-File-Name': base64.b64encode(b'note.txt').decode(),
        }
        with patch('webui.app.tempfile.mkstemp', side_effect=OSError('fixture: spool unavailable')):
            failed = await self.client.post('/notes/api/upload', headers=headers, data=b'hello')
        self.assertEqual(failed.status, 500)
        progress = await self.client.get('/notes/api/progress', headers=headers)
        self.assertEqual((await progress.json())['transfers'], [])


if __name__ == '__main__':
    unittest.main()
