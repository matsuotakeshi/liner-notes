"""Run every registered form through the real handlers with a recording bridge."""

import asyncio
import csv
import json
from pathlib import Path
import sys
import tempfile
from types import SimpleNamespace
from unittest.mock import AsyncMock, patch
from liner_test_paths import ROOT

sys.path.insert(0, str(ROOT))
from webui import app
from webui.commands import COMMANDS, BridgeError


class Recorder:
    closed = False

    def __init__(self):
        self.lock = asyncio.Lock()
        self.state = {}
        self.calls = []

    async def open(self):
        return self

    def record(self, kind, name):
        self.calls.append((kind, name))
        return dict(text='', state=dict(self.state), mutation=dict(ok=False))

    async def exchange(self, command):
        return self.record('exchange', command)

    async def view(self, name, *args):
        return self.record('view', name)

    async def update(self, name, **fields):
        return self.record('update', name)


def load_form_contract():
    with (ROOT / 'docs/development/core/WEB_FORM_ROUTES.tsv').open(encoding='utf-8') as source:
        rows = list(csv.DictReader(source, delimiter='\t'))
    assert sorted(row['action'] for row in rows) == sorted(COMMANDS)
    capabilities = {row['capability']: 1 for row in rows if row['capability'] != '-'}
    return rows, capabilities


async def create_form_session(root):
    bridge = Recorder()
    site = app.create_app(
        {
            'web': dict(origin='https://example.invalid', spool=str(root)),
            'bbs': dict(host='127.0.0.1', port=12345),
        }
    )
    routes = {
        route.resource.canonical: route.handler
        for route in site.router.routes()
        if route.method == 'POST'
    }
    with patch.object(app, 'Bridge', return_value=bridge):
        session = await routes['/notes/api/session'](SimpleNamespace(cookies={}))
    request = SimpleNamespace(
        cookies={k: v.value for k, v in session.cookies.items()},
        headers={'X-CSRF-Token': json.loads(session.body)['csrf']},
    )
    return bridge, routes, request


async def check_role_denials(row, bridge, key, expect):
    if row['role'] not in ('member', 'guest'):
        bridge.state['admin'] = 0
        await expect(key, 'denied')
        bridge.state['admin'] = 1
    if row['role'] != 'guest':
        bridge.state['user'] = 0
        await expect(key, 'denied')
        bridge.state['user'] = 1


async def check_legacy_routes(row, bridge, key, expect):
    if row['capability'] != '-':
        bridge.state[row['capability']] = 0
    await expect(key, row['legacy'])
    bridge.state = dict(user=1, admin=1, chat=key == 'chat.room')
    await expect(key, row['legacy'])


async def check_form_route(row, capabilities, bridge, expect):
    key = row['action']
    item = COMMANDS[key]
    assert (item['group'], item['role']) == (row['group'], row['role']), key
    bridge.state = dict(capabilities, user=1, admin=1, chat=key == 'chat.room')
    await expect(key, row['primary'])
    if item['confirm']:
        await expect(key, 'denied', confirmed=False)
    await check_role_denials(row, bridge, key, expect)
    await check_legacy_routes(row, bridge, key, expect)


async def verify(root):
    rows, capabilities = load_form_contract()
    bridge, routes, request = await create_form_session(root)

    async def expect(key, route, confirmed=True):
        bridge.calls.clear()
        values = {field['name']: '1' for field in COMMANDS[key]['fields']}
        if 'scope' in values:
            values['scope'] = 'HERE'
        request.json = AsyncMock(return_value=dict(action=key, values=values, confirmed=confirmed))
        try:
            await routes['/notes/api/action'](request)
        except BridgeError:
            if route != 'denied':
                raise
            assert not bridge.calls, key
        else:
            assert len(bridge.calls) == 1 and bridge.calls[0][0] == route, (
                key,
                route,
                bridge.calls,
            )
            if route == 'update':
                assert bridge.calls[0][1] == key

    for row in rows:
        await check_form_route(row, capabilities, bridge, expect)
    print(f'PASS {len(rows)} Web form routes, missing capabilities, roles and confirmations')


if __name__ == '__main__':
    with tempfile.TemporaryDirectory() as directory:
        asyncio.run(verify(Path(directory)))
