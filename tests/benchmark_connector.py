"""Repeatable loopback transfer benchmark; SHA256 checked in both directions."""

import asyncio
import base64
import hashlib
import json
import re
import subprocess
import sys
import tempfile
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from webui.bridge import Bridge
from test_board import Server


def payload_digest(block, size):
    hasher = hashlib.sha256()
    for offset in range(0, size, len(block)):
        hasher.update(block[: min(len(block), size - offset)])
    digest = hasher.hexdigest()
    return digest


async def measure_upload(bridge, ident, block, size):
    start = time.monotonic()
    for offset in range(0, size, len(block)):
        data = block[: min(len(block), size - offset)]
        result = await bridge.command(
            f'FILEPUTBLOCK {ident} {offset} ' + base64.b64encode(data).decode()
        )
        assert f'RECEIVED {ident} {offset + len(data)}' in result['text'], result
    assert 'UPLOADED' in (await bridge.command(f'FILEFINISH {ident}'))['text']
    upload = time.monotonic() - start
    return upload


async def measure_download(bridge, ident, block, size, digest):
    start = time.monotonic()
    ticket = (await bridge.command(f'FILEOPEN {ident}'))['text'].split()[1]
    hasher = hashlib.sha256()
    for offset in range(0, size, len(block)):
        text = (await bridge.command(f'FILEFETCHBLOCK {ticket} {offset}'))['text']
        match = re.search(r'DOWNLOADDATA (\d+) (\d+) (\S+)', text)
        assert match, text
        assert int(match[1]) == offset
        data = base64.b64decode(match[3], validate=True)
        assert len(data) == int(match[2])
        hasher.update(data)
    assert hasher.hexdigest() == digest
    result = await bridge.command(f'FILEDONE {ticket} {digest}')
    assert 'ERR' not in result['text'], result
    download = time.monotonic() - start
    return download


def report_rates(size, upload, download, digest):
    print(
        json.dumps(
            {
                'bytes': size,
                'upload_seconds': upload,
                'download_seconds': download,
                'upload_MiB_s': size / upload / 1048576,
                'download_MiB_s': size / download / 1048576,
                'sha256': digest,
            }
        )
    )


async def run(server, size):
    bridge = await Bridge('127.0.0.1', server.port).open()
    try:
        await bridge.command('REGISTER bench')
        await bridge.command('benchmark-password')
        block = bytes(range(256)) * 256
        digest = payload_digest(block, size)
        result = await bridge.command(f'FILESTART {size} {digest} YmVuY2guYmlu -')
        ident = int(re.search(r'UPLOAD (\d+)', result['text'])[1])
        upload = await measure_upload(bridge, ident, block, size)
        download = await measure_download(bridge, ident, block, size, digest)
        report_rates(size, upload, download, digest)
    finally:
        await bridge.close()


if __name__ == '__main__':
    binary, ctl = map(lambda x: str(Path(x).resolve()), sys.argv[1:3])
    size = int(sys.argv[3]) if len(sys.argv) > 3 else 4194304
    with tempfile.TemporaryDirectory(prefix='bench73-') as tmp:
        p = Path(tmp)
        subprocess.run([ctl, 'init', str(p / 'vault')], capture_output=True, check=True)
        s = Server(binary, p / 'notes', members=p / 'members', vault=p / 'vault', telnet=True)
        try:
            asyncio.run(run(s, size))
        finally:
            s.close()
