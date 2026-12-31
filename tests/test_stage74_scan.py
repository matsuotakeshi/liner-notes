"""Real BBS metadata pages across 12,000 articles, with monotonic cursors."""

import asyncio
import json
import subprocess
import sys
import tempfile
import time
from pathlib import Path

from liner_test_paths import ROOT

sys.path.insert(0, str(ROOT / 'scripts'))
sys.path.insert(0, str(ROOT))
from test_board import Server
from webui.bridge import Bridge
from link_bbs import Core


async def register_scan_member(server, command):
    user = await Bridge('127.0.0.1', server.port).open()
    await user.command(command)
    await user.command('scan-test-password')
    await user.close()


async def prepare_scan(binary, generator, p):
    server = Server(binary, p / 'notes', members=p / 'members', telnet=True)
    await register_scan_member(server, 'REGISTER alice')
    # The shared scale fixture also creates mail addressed to member 2.
    await register_scan_member(server, 'REGISTER bob')
    server.close()
    subprocess.run([generator, str(p / 'notes'), str(p / 'members.mail'), '12000'], check=True)
    (p / 'accounts').write_text('1 1\n')
    (p / 'secret').write_text('scan-test-password\n')


async def check_metadata(core):
    cursor = 1
    pages = 0
    total = 0
    while True:
        rows = await core.page(cursor)
        pages += 1
        if not rows:
            break
        assert rows[0]['id'] == cursor
        assert all(not row['body'] for row in rows)
        total += len(rows)
        cursor = rows[-1]['id'] + 1
    assert total == 12000 and pages == 376, (total, pages)
    return total, pages


def report_scan(total, pages, start):
    print(
        json.dumps(
            dict(
                articles=total,
                metadata_requests=pages,
                seconds=time.monotonic() - start,
                body_omitted=True,
            )
        ),
        flush=True,
    )


async def run(binary, generator, p):
    await prepare_scan(binary, generator, p)
    server = Server(
        binary,
        p / 'notes',
        members=p / 'members',
        telnet=True,
        options=['--link-accounts', str(p / 'accounts')],
    )
    core = await Core(dict(port=server.port, login='alice', password_file=str(p / 'secret'))).open()
    try:
        await core.select(1)
        start = time.monotonic()
        total, pages = await check_metadata(core)
        assert (await core.snapshot(12000, True))['body'].startswith('scaled-body')
        report_scan(total, pages, start)
    finally:
        await core.close()
        server.close()


if __name__ == '__main__':
    with tempfile.TemporaryDirectory() as tmp:
        asyncio.run(
            run(str(Path(sys.argv[1]).resolve()), str(Path(sys.argv[2]).resolve()), Path(tmp))
        )
