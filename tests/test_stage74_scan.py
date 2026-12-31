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
from link_fixture import link_station, seed_link_members


async def prepare_scan(binary, generator, p):
    # The shared scale fixture also creates mail addressed to member 2.
    await seed_link_members(
        binary,
        p,
        ('alice', 'bob'),
        'scan-test-password',
        command=lambda client, text: client.command(text),
    )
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
    async with link_station(binary, p, 'alice') as (_, core):
        await core.select(1)
        start = time.monotonic()
        total, pages = await check_metadata(core)
        assert (await core.snapshot(12000, True))['body'].startswith('scaled-body')
        report_scan(total, pages, start)


if __name__ == '__main__':
    with tempfile.TemporaryDirectory() as tmp:
        asyncio.run(
            run(str(Path(sys.argv[1]).resolve()), str(Path(sys.argv[2]).resolve()), Path(tmp))
        )
