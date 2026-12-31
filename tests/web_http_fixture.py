"""Loopback HTTP test servers and upload metadata."""

import base64
import socket

from aiohttp import web


async def register_first_member(bbs, password):
    # The caller sets the Web package search path before registration.
    from webui.bridge import Bridge

    bridge = await Bridge('127.0.0.1', bbs.port).open()
    try:
        await bridge.command('REGISTER alice')
        result = await bridge.command(password)
        assert result['state']['user'] == 1, result
    finally:
        await bridge.close()


def encode_file_field(text):
    """Encode a file name or description for upload headers and START commands."""
    return base64.b64encode(text.encode()).decode()


def web_endpoint():
    sock = socket.socket()
    sock.bind(('127.0.0.1', 0))
    port = sock.getsockname()[1]
    sock.close()
    origin = f'http://127.0.0.1:{port}'
    base = origin + '/notes/api/'
    return port, origin, base


async def start_web_app(app, port):
    runner = web.AppRunner(app)
    await runner.setup()
    await web.TCPSite(runner, '127.0.0.1', port).start()
    return runner
