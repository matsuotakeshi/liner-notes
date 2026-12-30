"""Templates/storage errors must never be mislabeled as BBS network failures."""

import asyncio
import sys
import tempfile
import logging
from pathlib import Path
from unittest.mock import AsyncMock, patch
from aiohttp.test_utils import TestClient, TestServer

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from webui.app import create_app


def web_config(root, templates):
    config = {
        'web': {
            'origin': 'http://example.test',
            'listen': '127.0.0.1',
            'secure_cookies': False,
            'spool': str(root / 'spool'),
            'templates': str(templates),
        },
        'bbs': {'host': 'unused.invalid', 'port': 1},
    }
    return config


async def check_template_recovery(client, index):
    response = await client.get('/notes/')
    assert response.status == 200
    index.write_bytes(b'\xff')
    response = await client.get('/notes/')
    assert response.status == 500
    assert 'Web template unavailable' in await response.text()
    index.write_text('<main>Custom template</main>')
    with patch.object(
        Path, 'read_text', side_effect=PermissionError('test template permission')
    ):
        response = await client.get('/notes/')
        assert response.status == 500
        assert 'BBS connection unavailable' not in await response.text()
    response = await client.get('/notes/')
    assert response.status == 200 and 'Custom template' in await response.text()


async def check_bbs_connection_failure(client):
    with patch(
        'webui.bbs_transport.asyncio.open_connection',
        new=AsyncMock(side_effect=OSError('test network failure')),
    ):
        response = await client.post('/notes/api/session', json={})
        assert response.status == 503
        assert (await response.json())['error'] == 'BBS connection unavailable'


async def run():
    with tempfile.TemporaryDirectory(prefix='ln-web-errors-') as tmp:
        root = Path(tmp)
        templates = root / 'templates'
        templates.mkdir()
        index = templates / 'index.html'
        config = web_config(root, templates)
        async with TestClient(
            TestServer(create_app(config)),
            headers={'Host': 'example.test', 'Origin': 'http://example.test'},
        ) as client:
            await check_template_recovery(client, index)
            await check_bbs_connection_failure(client)
    print(
        'PASS Web errors: missing template fallback, invalid UTF-8/permission errors=500, recovered template=200, BBS network failure=503'
    )


if __name__ == '__main__':
    logging.getLogger('webui.app').setLevel(logging.CRITICAL)
    asyncio.run(run())
