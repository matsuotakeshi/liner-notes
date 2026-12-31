"""Loopback HTTP test servers and upload metadata."""

import base64
import socket
from contextlib import AsyncExitStack, asynccontextmanager, contextmanager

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


def resume_upload(client, base, headers, ident, data):
    """Keep aiohttp's request object for both await and async with callers."""
    return client.post(
        base + 'upload', data=data, headers={**headers, 'X-Upload-Resume': str(ident)}
    )


def loopback_config(bbs, root, origin, *, listen=None):
    web_settings = {'origin': origin, 'secure_cookies': False, 'spool': str(root / 'spool')}
    if listen is not None:
        web_settings['listen'] = listen
    return {
        'web': web_settings,
        'bbs': {'host': '127.0.0.1', 'port': bbs.port, 'telnet': True},
    }


@contextmanager
def loopback_listener():
    """Reserve the port until SockSite takes over the same socket."""
    with socket.socket() as listener:
        listener.bind(('127.0.0.1', 0))
        yield listener, f'http://127.0.0.1:{listener.getsockname()[1]}'


@asynccontextmanager
async def serve_listener(app, listener):
    runner = web.AppRunner(app)
    await runner.setup()
    try:
        await web.SockSite(runner, listener).start()
        yield
    finally:
        await runner.cleanup()


def web_endpoint():
    sock = socket.socket()
    sock.bind(('127.0.0.1', 0))
    port = sock.getsockname()[1]
    sock.close()
    origin = f'http://127.0.0.1:{port}'
    base = origin + '/notes/api/'
    return port, origin, base


async def close_clients_in_order(clients):
    """Keep registration order and attempt every close even if one raises."""
    async with AsyncExitStack() as cleanup:
        # Callbacks run last-in first-out.
        for client in reversed(clients):
            cleanup.push_async_callback(client.close)


async def start_web_app(app, port):
    runner = web.AppRunner(app)
    await runner.setup()
    try:
        await web.TCPSite(runner, '127.0.0.1', port).start()
    except BaseException:
        # The caller cannot clean up a runner it never received.
        await runner.cleanup()
        raise
    return runner
