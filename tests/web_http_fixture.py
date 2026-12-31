"""Loopback address and aiohttp server setup for the HTTP integration tests."""

import socket

from aiohttp import web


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
