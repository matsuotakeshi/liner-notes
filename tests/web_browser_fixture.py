"""Disposable interactive browser fixture. Terminate to remove all generated state."""

import asyncio
import signal
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from webui.app import create_app
from webui.bridge import Bridge
from test_board import Server
from web_http_fixture import loopback_config, start_web_app


async def bootstrap_member(root, binary, ctl):
    subprocess.run([ctl, 'init', str(root / 'vault')], capture_output=True, check=True)
    bootstrap = Server(binary, root / 'notes', members=root / 'members', telnet=True)
    try:
        client = await Bridge('127.0.0.1', bootstrap.port).open()
        await client.command('REGISTER alice')
        await client.command('browser-test-password')
        await client.close()
    finally:
        bootstrap.close()


def start_board_server(root, binary, probe):
    admins = root / 'admins'
    admins.write_text('1\n')
    catalog = root / 'boards'
    catalog.write_text('1|0|all|member|General\n2|1|all|member|Child board\n')
    options = (
        [
            '--id-mode',
            'auto',
            '--id-prefix',
            'ln',
            '--id-digits',
            '5',
            '--registration',
            'approval',
            '--registration-form',
            'detailed',
        ]
        if probe
        else []
    )
    bbs = Server(
        binary,
        root / 'notes',
        members=root / 'members',
        catalog=catalog,
        admins=admins,
        telnet=True,
        menu=True,
        language='en',
        vault=root / 'vault',
        options=options,
    )
    return bbs


async def start_web(root, bbs, port):
    origin = f'http://127.0.0.1:{port}'
    config = loopback_config(bbs, root, origin, listen='127.0.0.1')
    return await start_web_app(create_app(config), port)


async def check_registration(port):
    browser = await asyncio.create_subprocess_exec(
        "node",
        str(Path(__file__).with_name("test_registration_browser.cjs")),
        f"http://127.0.0.1:{port}/notes/",
    )
    if await browser.wait():
        raise RuntimeError("Browser registration did not complete")


async def serve(root, binary, ctl, port, probe=False):
    await bootstrap_member(root, binary, ctl)
    bbs = start_board_server(root, binary, probe)
    runner = await start_web(root, bbs, port)
    done = asyncio.Event()
    loop = asyncio.get_running_loop()
    for sig in (signal.SIGTERM, signal.SIGINT):
        loop.add_signal_handler(sig, done.set)
    print(f'BROWSER FIXTURE {port}', flush=True)
    try:
        if probe:
            await check_registration(port)
        else:
            await done.wait()
    finally:
        await runner.cleanup()
        bbs.close()


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='ln-web-browser-') as tmp:
        asyncio.run(
            serve(
                Path(tmp),
                str(Path(sys.argv[1]).resolve()),
                str(Path(sys.argv[2]).resolve()),
                int(sys.argv[3]),
                sys.argv[4:] == ["--registration-probe"],
            )
        )
