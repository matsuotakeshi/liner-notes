"""Loopback HTTP test servers and upload metadata."""

import base64
import socket

from aiohttp import web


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
