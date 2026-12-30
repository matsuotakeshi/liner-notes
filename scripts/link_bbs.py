"""Shared boards through a dedicated, explicitly allowed BBS account."""

import base64
import hashlib
import ipaddress
import re
import sys
from pathlib import Path

try:
    from bbs_transport import Bridge, BridgeError as BridgeError
except ModuleNotFoundError as error:
    if error.name != 'bbs_transport':
        raise
    sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'webui'))
    from bbs_transport import Bridge, BridgeError as BridgeError
from link_store import canonical


def article_key(node, board, local):
    return hashlib.sha256(canonical([node, board, local])).hexdigest()


def encode(text):
    return base64.b64encode(text.encode('utf8')).decode('ascii') or '-'


class Core:
    def __init__(self, config):
        self.config = config
        self.bridge = None

    async def open(self):
        c = self.config
        if not ipaddress.ip_address(c.get('host', '127.0.0.1')).is_loopback:
            raise ValueError('Local BBS connector requires loopback')
        password = Path(c['password_file']).read_text(encoding='utf8').rstrip('\r\n')
        self.bridge = await Bridge(
            c.get('host', '127.0.0.1'), int(c.get('port', 2222)), telnet=True
        ).open()
        try:
            await self.bridge.command('LOGIN ' + c['login'])
            await self.bridge.command(password)
            if not self.bridge.state.get('user') or self.bridge.state.get('admin'):
                raise ValueError('Use a registered non-administrator link account')
        except BaseException:
            await self.close()
            raise
        return self

    async def close(self):
        if self.bridge:
            await self.bridge.close()
            self.bridge = None

    async def select(self, board):
        result = await self.bridge.command('BOARD ' + str(board))
        if (
            self.bridge.state['board'] != board
            or 'ERR ' in result['text']
            or self.bridge.state.get('secret')
        ):
            raise ValueError('Shared board is not available to link account')

    async def snapshot(self, cursor, body=False):
        result = await self.bridge.command(('LINKSNAP ' if body else 'LINKSCAN ') + str(cursor))
        text = result['text']
        match = re.search(
            r'^LINK ITEM (\d+) (\d+) (\d+) (LIVE|WITHDRAWN|HIDDEN) (\S+) (\S+) (\d+)\r\nAUTHOR ([^\r\n]*)\r\nTITLE ([^\r\n]*)\r\nBODY (\d+)\r\n',
            text,
            re.M,
        )
        if not match:
            if re.search(r'^LINK END\r?$', text, re.M):
                return None
            raise ValueError('Shared-board snapshot failed')
        n = int(match[10])
        body = text[match.end() :].encode('utf8')[:n]
        if len(body) != n:
            raise ValueError('Incomplete shared-board body')
        return dict(
            id=int(match[1]),
            parent=int(match[2]),
            created=int(match[3]),
            state=match[4],
            origin=match[5],
            article=match[6],
            revision=int(match[7]),
            author=match[8],
            title=match[9],
            body=body.decode('utf8'),
        )

    async def lookup(self, origin, article):
        text = (await self.bridge.command(f'LINKLOOKUP {origin} {article}'))['text']
        match = re.search(r'^LINK LOOKUP (\d+) (\d+)\r?$', text, re.M)
        if not match:
            raise ValueError('Shared-board lookup failed')
        return tuple(map(int, match.groups()))

    async def page(self, cursor):
        text = (await self.bridge.command('LINKPAGE ' + str(cursor)))['text']
        rows = []
        pattern = r'^LINK ITEM (\d+) (\d+) (\d+) (LIVE|WITHDRAWN|HIDDEN) (\S+) (\S+) (\d+)\r\nAUTHOR ([^\r\n]*)\r\nTITLE ([^\r\n]*)\r\nBODY 0\r\n'
        for match in re.finditer(pattern, text, re.M):
            rows.append(
                dict(
                    id=int(match[1]),
                    parent=int(match[2]),
                    created=int(match[3]),
                    state=match[4],
                    origin=match[5],
                    article=match[6],
                    revision=int(match[7]),
                    author=match[8],
                    title=match[9],
                    body='',
                )
            )
        if not rows and not re.search(r'^LINK END\r?$', text, re.M):
            raise ValueError('Shared-board metadata page failed')
        if len(rows) > 32 or any(
            row['id'] < cursor or i and row['id'] <= rows[i - 1]['id'] for i, row in enumerate(rows)
        ):
            raise ValueError('Invalid metadata page ordering')
        return rows

    async def apply(self, event, parent=0):
        kind = {'post': 'P', 'title': 'T', 'withdraw': 'D', 'checkpoint': 'C', 'tombstone': 'W'}[
            event['kind']
        ]
        command = f"LINKAPPLY {event['origin']} {event['article']} {event['revision']} {parent} {event['created']} {kind} {encode(event['author'])} {encode(event['title'])} {encode(event['body'])}"
        b = self.bridge
        if len(command) > 4096:
            async with b.lock:
                await b._send(f'CONNECTOR LINKBLOCK {b.token} {len(command)}')
                lines = [
                    f'CONNECTOR DATA {b.token} ' + command[i : i + 3000]
                    for i in range(0, len(command), 3000)
                ]
                for i in range(0, len(lines), 24):
                    await b._send_lines(lines[i : i + 24])
                result = await b.exchange()
        else:
            result = await b.command(command)
        match = re.search(r'^LINK APPLIED (\d+) (\d+)\r?$', result['text'], re.M)
        if not match:
            errors = [
                line
                for line in result['text'].splitlines()
                if line.startswith('ERR ') and len(line) < 160
            ]
            raise ValueError(
                'Shared-board apply failed; event remains queued: '
                + ('; '.join(errors) or 'no completion receipt')
            )
        return int(match[1])


def _restore_local_head(store, board, local_id, key):
    """Rebuild a missing local mapping before deciding whether to emit an event."""
    row = store.db.execute(
        'SELECT revision,kind,title,author FROM article_heads WHERE origin=? AND board=? AND article=?',
        (store.node, board, key),
    ).fetchone()
    previous = dict(zip(('revision', 'kind', 'title', 'author'), row)) if row else None
    if previous:
        with store.db:
            store.db.execute(
                'INSERT INTO local_articles VALUES(?,?,?,?,?,?) ON CONFLICT(board,local_id) DO NOTHING',
                (
                    board,
                    local_id,
                    key,
                    previous['revision'],
                    previous['title'],
                    previous['kind'] in ('withdraw', 'tombstone'),
                ),
            )
    return previous


async def _export_candidate(core, item, previous):
    if previous and previous['kind'] in ('withdraw', 'tombstone'):
        return None
    if previous and item['state'] != 'WITHDRAWN' and item['title'] == previous['title']:
        return None
    if not previous and item['state'] == 'LIVE':
        # LINKSNAP is a cursor query. Bind the body to the selected local
        # article again after the asynchronous metadata read.
        current = await core.snapshot(item['id'], body=True)
        if (
            not current
            or current['id'] != item['id']
            or current['origin'] != '-'
            or current['state'] == 'HIDDEN'
        ):
            return None
        return current
    return item


async def _reply_parent(core, node, board, parent_id):
    if not parent_id:
        return None
    p = await core.snapshot(parent_id)
    if not p or p['id'] != parent_id:
        raise ValueError('Shared reply parent is outside the configured board')
    return {
        'origin': node if p['origin'] == '-' else p['origin'],
        'article': article_key(node, board, p['id']) if p['origin'] == '-' else p['article'],
    }


def _publish_local_revision(store, board, key, item, previous, parent):
    """Record accepted events before updating the local article mapping."""
    tombstone = not previous and item['state'] == 'WITHDRAWN'
    if not previous:
        kind = 'post'
        revision = 1
        if tombstone:
            item = dict(item, title='Withdrawn', body='[Article withdrawn at origin]\r\n')
    elif item['state'] == 'WITHDRAWN':
        kind = 'withdraw'
        revision = previous['revision'] + 1
    elif item['title'] != previous['title']:
        kind = 'title'
        revision = previous['revision'] + 1
    else:
        return 0
    event = dict(
        version=1,
        origin=store.node,
        board=board,
        article=key,
        parent=parent,
        revision=revision,
        kind=kind,
        author=previous['author'] if previous else item['author'],
        created=item['created'],
        title='' if kind == 'withdraw' else item['title'],
        body=item['body'] if kind == 'post' else '',
    )
    count = store.accept(store.sign(event))
    if tombstone:
        count += store.accept(
            store.sign(dict(event, kind='withdraw', revision=2, title='', body=''))
        )
        revision = 2
    with store.db:
        store.db.execute(
            'INSERT INTO local_articles VALUES(?,?,?,?,?,?) ON CONFLICT(board,local_id) DO UPDATE SET revision=excluded.revision,title=excluded.title,withdrawn=excluded.withdrawn',
            (board, item['id'], key, revision, item['title'], kind == 'withdraw' or tombstone),
        )
    return count


async def export_board(store, core, board, local, budget=128):
    if type(budget) is not int or not 1 <= budget <= 8192:
        raise ValueError('Invalid scan budget')
    await core.select(local)
    row = store.db.execute('SELECT next_id FROM scans WHERE board=?', (board,)).fetchone()
    cursor = row[0] if row else 1
    count = 0
    page = []
    # Bound each pass, and persist progress only after its events are durable.
    # Revisiting old metadata discovers edits/withdrawals without rereading bodies.
    for _ in range(budget):
        if hasattr(core, 'page'):
            if not page:
                page = await core.page(cursor)
            item = page.pop(0) if page else None
        else:
            item = await core.snapshot(cursor)
        if item is None:
            cursor = 1
            break
        cursor = item['id'] + 1
        if item['origin'] != '-' or item['state'] == 'HIDDEN':
            continue
        key = article_key(store.node, board, item['id'])
        previous = _restore_local_head(store, board, item['id'], key)
        item = await _export_candidate(core, item, previous)
        if item is None:
            continue
        parent = await _reply_parent(core, store.node, board, item['parent'])
        count += _publish_local_revision(store, board, key, item, previous, parent)
    with store.db:
        store.db.execute(
            'INSERT INTO scans VALUES(?,?) ON CONFLICT(board) DO UPDATE SET next_id=excluded.next_id',
            (board, cursor),
        )
    return count


async def _import_parent(store, core, event):
    """Return a local ID, zero for no parent, or None to wait for the parent."""
    if event['kind'] in ('post', 'checkpoint', 'tombstone') and event['parent']:
        ref = event['parent']
        if ref['origin'] == store.node:
            row = store.db.execute(
                'SELECT local_id FROM local_articles WHERE board=? AND article=?',
                (event['board'], ref['article']),
            ).fetchone()
            parent = row[0] if row else 0
        else:
            parent, _ = await core.lookup(ref['origin'], ref['article'])
        return parent or None
    return 0


async def _apply_pending_event(store, core, boards, seq, event):
    """Count only new BBS writes, not local echoes or already applied revisions."""
    if event['board'] not in boards or event['board'] not in store.origins.get(
        event['origin'], {}
    ).get('boards', set()):
        return False
    if event['origin'] == store.node:
        store.applied(seq)
        return False
    await core.select(boards[event['board']])
    ident, revision = await core.lookup(event['origin'], event['article'])
    if revision >= event['revision']:
        store.applied(seq)
        return False
    if revision + 1 != event['revision'] and event['version'] != 2:
        return False
    parent = await _import_parent(store, core, event)
    if parent is None:
        return False
    try:
        await core.apply(event, parent)
    except ValueError:
        store.defer(
            seq,
            'BBS rejected this operation; check board access, local moderation and predecessor state',
        )
        return False
    store.applied(seq)
    return True


async def apply_pending(store, core, boards, after=0):
    rows = store.pending(64, after)
    cursor = 0
    count = 0
    for seq, event in rows:
        cursor = seq
        if await _apply_pending_event(store, core, boards, seq, event):
            count += 1
    return count, cursor if len(rows) == 64 else 0
