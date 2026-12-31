"""10,050 signed articles: bounded snapshot/bootstrap, compact and replay."""

import json
import resource
import sys
import tempfile
import time
from pathlib import Path
from liner_test_paths import ROOT

sys.path.insert(0, str(ROOT / 'scripts'))
from link_fixture import board_origins, other_stations, station_keys, station_stores
from link_maintenance import snapshot, bootstrap


def publish_and_compact(publisher, board, origin):
    for n in range(10050):
        event = dict(
            version=1,
            origin=origin,
            board=board,
            article=f'{n:064x}',
            parent=None,
            revision=1,
            kind='post',
            author='scale',
            title='article ' + str(n),
            body='x' * 1024,
            created=1,
        )
        publisher.accept(publisher.sign(event))
        if n % 10 == 0:
            publisher.accept(
                publisher.sign(dict(event, revision=2, kind='withdraw', body='', title=''))
            )
    assert publisher.make_checkpoints() == 10050
    removed = publisher.compact()
    assert removed == 11055
    assert publisher.db.execute('SELECT total FROM event_totals').fetchone() == (10050,)
    return removed


def check_duplicate_replay(publisher, replica, ids):
    count = 0
    while True:
        rows, cursor = publisher.batch(ids[1], replica.cursor(ids[0]))
        if not rows:
            break
        for row in rows:
            assert not replica.accept(row, ids[0])
            count += 1
        replica.acknowledge(ids[0], cursor)
    assert count == 10050


with tempfile.TemporaryDirectory(prefix='ln74-scale-') as tmp:
    p = Path(tmp)
    keys, ids = station_keys(2)
    board = 'a' * 64
    origins = board_origins(keys, ids, board)

    before = resource.getrusage(resource.RUSAGE_SELF).ru_maxrss
    t = time.monotonic()
    with station_stores(p, keys, ids, origins) as open_store:
        publisher = open_store('a', 0, max_bytes=1024**3)
        removed = publish_and_compact(publisher, board, ids[0])
        assert snapshot(publisher, p / 'snapshot') == 10050
        assert (
            bootstrap(p / 'snapshot', p / 'b', keys[1], origins, other_stations(origins, ids[1]))
            == 10050
        )

    # Reopen both stores before checking duplicate delivery after bootstrap.
    with station_stores(p, keys, ids, origins) as open_store:
        publisher = open_store('a', 0)
        replica = open_store('b', 1)
        check_duplicate_replay(publisher, replica, ids)
        result = dict(
            articles=10050,
            withdrawn=1005,
            removed_events=removed,
            snapshot_bytes=(p / 'snapshot').stat().st_size,
            seconds=time.monotonic() - t,
            rss_increase_kib=resource.getrusage(resource.RUSAGE_SELF).ru_maxrss - before,
            replay_duplicates=0,
        )
        print(json.dumps(result), flush=True)
