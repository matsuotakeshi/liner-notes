"""Public and private download contracts in the session suite."""

import hashlib
from http.cookies import SimpleCookie
from unittest.mock import AsyncMock, Mock, patch

from aiohttp import web

from webui.bbs_transport import BridgeError


class DownloadScenarios:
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
