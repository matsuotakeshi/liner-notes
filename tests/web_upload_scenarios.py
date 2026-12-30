"""Upload requests, private spool cleanup and recovery in the session suite."""

import asyncio
import base64
import hashlib
from http.cookies import SimpleCookie
from unittest.mock import AsyncMock, patch

from webui.app import WebSession
from webui.bbs_transport import Bridge


class UploadScenarios:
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
