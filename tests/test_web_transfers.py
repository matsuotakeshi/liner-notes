"""Large HTTP transfers and recovery against a disposable real BBS."""

import asyncio
import hashlib
import json
import os
import subprocess
import sys
import tempfile
import time
from contextlib import AsyncExitStack
from pathlib import Path
import aiohttp

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from webui.app import create_app
from webui.bridge import BridgeError
from test_board import Server
from web_http_fixture import (
    close_clients_in_order,
    encode_file_field,
    loopback_config,
    resume_upload,
    start_web_app,
    web_endpoint,
)


async def check_resume_records(a, b, base, root, config, session, ident):
    async with a.get(base + 'resumes') as r:
        rows = (await r.json())['uploads']
        assert len(rows) == 1 and rows[0]['id'] == ident, rows
    async with b.get(base + 'resumes') as r:
        assert not (await r.json())['uploads']
    # Recreate the metadata reader to prove recovery does not depend on an in-memory session.
    from webui.transfers import ResumeRecords

    assert ResumeRecords(root / 'spool', config['bbs']).list(session.bridge.state)[0]['id'] == ident


async def check_resume_source(a, base, headers, payload, ident):
    async with resume_upload(a, base, headers, ident, b'different') as r:
        assert r.status == 409
    async with resume_upload(a, base, headers, ident, payload) as r:
        assert r.status == 200, await r.text()
    async with a.get(base + 'resumes') as r:
        assert not (await r.json())['uploads']


async def check_mail_draft_and_attachment(a, b, outsider, post, base, session, headers, payload):
    # Attach while a resumed/active mail editor is open. The draft must survive transfer.
    result = await post(a, 'input', {'line': 'MAIL SEND bob attached'})
    assert result['state']['editing'], result
    async with a.post(base + 'upload?kind=mail', data=payload, headers=headers) as r:
        v = await r.json()
        assert r.status == 200, v
        attachment = v['id']
    assert session.bridge.state['editing']
    result = await post(
        a,
        'compose',
        {
            'kind': 'editing',
            'title': 'attached',
            'body': 'draft survives transfer',
            'attachments': [attachment],
        },
    )
    assert 'MAIL SENT' in result['text'], result
    async with b.post(base + 'download', json={'id': attachment, 'kind': 'mail'}) as r:
        assert r.status == 200
        assert await r.read() == payload
    async with outsider.post(base + 'download', json={'id': attachment, 'kind': 'mail'}) as r:
        assert r.status == 409
    assert not (await post(a, 'input', {'line': 'PING'}))['state']['editing']


def _legacy_exchange(session, exchange):
    # Hide the negotiated block size only after a successful exchange.
    async def without_block_size(command=None, **kwargs):
        result = await exchange(command, **kwargs)
        session.bridge.state.pop('transfer_block', None)
        return result

    return without_block_size


async def benchmark_transfer_modes(a, b, base, app, session, original, headers, payload):
    bob_session = next(s for s in app['sessions'].values() if s.bridge.state['username'] == 'bob')
    bob_exchange = bob_session.bridge.exchange

    legacy_a = _legacy_exchange(session, original)
    legacy_b = _legacy_exchange(bob_session, bob_exchange)

    timings = {}
    for mode in ('legacy', 'block'):
        session.bridge.exchange = legacy_a if mode == 'legacy' else original
        bob_session.bridge.exchange = legacy_b if mode == 'legacy' else bob_exchange
        at = time.monotonic()
        async with a.post(base + 'upload', data=payload, headers=headers) as r:
            assert r.status == 200, await r.text()
            fid = (await r.json())['id']
        uploaded = time.monotonic() - at
        at = time.monotonic()
        async with b.post(base + 'download', json={'id': fid}) as r:
            assert r.status == 200, await r.text()
            assert await r.read() == payload
        timings[mode] = {
            'bytes': len(payload),
            'upload_seconds': round(uploaded, 3),
            'download_seconds': round(time.monotonic() - at, 3),
        }
    Path('web-transfer-benchmark.json').write_text(json.dumps(timings, indent=2))
    print('PASS identical-payload benchmark ' + json.dumps(timings), flush=True)


async def _submit_large_upload(a, base, fixture, headers):
    with fixture.open('rb') as data:
        async with a.post(
            base + 'upload',
            data=data,
            headers={
                **headers,
                'X-Upload-Async': '1',
                'X-File-Name': encode_file_field('OBS-Studio-32.2.2-Windows-x64-Installer.exe'),
            },
        ) as r:
            accepted = await r.json()
            assert r.status == 202, accepted
            return accepted['transfer']


async def _verify_large_upload(a, outsider, base, token, start, expected, size):
    async with outsider.get(base + 'transfer/' + token) as r:
        assert r.status == 404
    while True:
        async with a.get(base + 'transfer/' + token) as r:
            assert r.status == 200
            job = await r.json()
        if job['done']:
            break
        assert time.monotonic() - start < 900
        await asyncio.sleep(0.5)
    v = job['result']
    assert job['http_status'] == 200, v
    assert v['sha256'] == expected and v['size'] == size, v
    return v['id']


async def _verify_large_download(b, base, ident, expected, size):
    start = time.monotonic()
    received = 0
    digest = hashlib.sha256()
    async with b.post(base + 'download', json={'id': ident}) as r:
        assert r.status == 200, await r.text()
        assert r.content_length == size
        async for chunk in r.content.iter_chunked(65536):
            received += len(chunk)
            digest.update(chunk)
    downloaded = time.monotonic() - start
    assert received == size and digest.hexdigest() == expected
    return downloaded


async def check_large_roundtrip(a, b, outsider, base, fixture, headers):
    with fixture.open('rb') as source:
        expected = hashlib.file_digest(source, 'sha256').hexdigest()
    size = fixture.stat().st_size
    start = time.monotonic()
    token = await _submit_large_upload(a, base, fixture, headers)
    accepted_seconds = time.monotonic() - start
    ident = await _verify_large_upload(a, outsider, base, token, start, expected, size)
    uploaded = time.monotonic() - start
    print(f'PASS actual OBS upload: {size} bytes, {uploaded:.2f}s', flush=True)
    downloaded = await _verify_large_download(b, base, ident, expected, size)
    result = {
        'bytes': size,
        'sha256': expected,
        'accepted_seconds': round(accepted_seconds, 2),
        'upload_seconds': round(uploaded, 2),
        'download_seconds': round(downloaded, 2),
        'verified': True,
        'asynchronous': True,
    }
    Path('web-large-result.json').write_text(json.dumps(result, indent=2))
    print('PASS actual OBS roundtrip ' + json.dumps(result), flush=True)


async def _interrupt_second_block(a, base, session, headers):
    # Simulate an upstream error after one durable block. The user receives a real ID.
    payload = bytes(range(256)) * 1000
    original = session.bridge.exchange
    calls = 0

    async def interrupted(command=None, **kwargs):
        nonlocal calls
        if command and command.startswith('FILEPUTBLOCK '):
            calls += 1
            if calls == 2:
                raise BridgeError('Simulated interrupted block')
        return await original(command, **kwargs)

    session.bridge.exchange = interrupted
    async with a.post(base + 'upload', data=payload, headers=headers) as r:
        v = await r.json()
        assert r.status == 409 and v['resume_id'] and v['sent'] == 65536, v
        ident = v['resume_id']
    session.bridge.exchange = original
    return payload, original, ident


async def _register_transfer_member(client, base, name):
    async with client.post(base + 'session', json={}) as response:
        result = await response.json()
        client.headers['X-CSRF-Token'] = result['csrf']
    async with client.post(
        base + 'auth', json={'login': name, 'password': 'web-transfer-test', 'register': True}
    ) as response:
        result = await response.json()
        assert result['state']['user'], result
        client.headers['X-CSRF-Token'] = result['csrf']


async def exercise(server, root, fixture):
    port, origin, base = web_endpoint()
    config = loopback_config(server, root, origin, listen='127.0.0.1')
    app = create_app(config)
    runner = await start_web_app(app, port)
    clients = []

    async def client(name):
        c = aiohttp.ClientSession(
            headers={'Origin': origin},
            cookie_jar=aiohttp.CookieJar(unsafe=True),
            timeout=aiohttp.ClientTimeout(total=900),
        )
        clients.append(c)
        await _register_transfer_member(c, base, name)
        return c

    async def post(c, path, payload):
        async with c.post(base + path, json=payload) as r:
            assert r.status == 200, await r.text()
            return await r.json()

    async with AsyncExitStack() as cleanup:
        cleanup.push_async_callback(runner.cleanup)
        cleanup.push_async_callback(close_clients_in_order, clients)
        headers = {
            'X-File-Name': encode_file_field('resume.bin'),
            'X-File-Description': encode_file_field('HTTP transfer regression'),
        }
        a = await client('alice')
        b = await client('bob')
        outsider = await client('carol')
        session = next(s for s in app['sessions'].values() if s.bridge.state['username'] == 'alice')
        assert session.bridge.state['transfer_block'] == 65536
        payload, original, ident = await _interrupt_second_block(a, base, session, headers)
        await check_resume_records(a, b, base, root, config, session, ident)
        await check_resume_source(a, base, headers, payload, ident)
        await check_mail_draft_and_attachment(a, b, outsider, post, base, session, headers, payload)
        print(
            'PASS block transfer, durable resume ID, owner isolation, mismatched source, mail editor preservation and private attachments',
            flush=True,
        )
        if os.environ.get('LN_WEB_BENCHMARK'):
            await benchmark_transfer_modes(a, b, base, app, session, original, headers, payload)
        if fixture:
            await check_large_roundtrip(a, b, outsider, base, fixture, headers)


def main():
    binary = str(Path(sys.argv[1]).resolve())
    ctl = str(Path(sys.argv[2]).resolve())
    fixture = Path(sys.argv[3]).resolve() if len(sys.argv) > 3 else None
    with tempfile.TemporaryDirectory(prefix='ln-web-transfer-') as directory:
        root = Path(directory)
        subprocess.run([ctl, 'init', str(root / 'vault')], check=True, capture_output=True)
        server = Server(
            binary,
            root / 'notes',
            members=root / 'members',
            vault=root / 'vault',
            telnet=True,
            language='en',
        )
        try:
            asyncio.run(exercise(server, root, fixture))
        finally:
            server.close()


if __name__ == '__main__':
    main()
