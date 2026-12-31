"""HTTP integration against an isolated real BBS. No production data is used."""

import asyncio
import base64
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import aiohttp

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
if os.environ.get('LINER_TEST_WEB_ROOT'):
    sys.path.insert(0, os.environ['LINER_TEST_WEB_ROOT'])
from webui.app import create_app
from test_board import Server
from web_http_fixture import (
    encode_file_field,
    register_first_member,
    start_web_app,
    web_endpoint,
)

ROOT = Path(__file__).resolve().parents[1]


async def check_link_control_and_assets(a, b, base, origin, controls):
    async with b.get(base + 'link') as r:
        assert r.status == 403
    assert not controls
    async with a.get(base + 'link') as r:
        assert r.status == 200
        assert (await r.json())['pending'] == 0
    async with a.post(
        base + 'link',
        json={'action': 'pause', 'peer': 'b' * 64},
        headers={'X-CSRF-Token': 'wrong'},
    ) as r:
        assert r.status == 403
    assert len(controls) == 1
    async with a.post(base + 'link', json={'action': 'pause', 'peer': 'b' * 64}) as r:
        assert r.status == 200
    assert controls[-1] == dict(action='pause', peer='b' * 64)
    async with a.post(base + 'link', json={'action': 'shell', 'peer': 'b' * 64}) as r:
        assert r.status == 400
    for name in ('app.js', 'reports-ui.js', 'terminal-ui.js'):
        asset = await a.get(origin + '/notes/assets/' + name)
        assert asset.status == 200, name


async def _check_admin_reports(a, post):
    r = await post(a, 'action', {'action': 'admin.connections', 'values': {}})
    assert (
        r['data']['report']['title'] == 'CONNECTIONS' and len(r['data']['report']['rows']) >= 3
    ), r
    r = await post(a, 'action', {'action': 'admin.members', 'values': {}})
    assert r['data']['report']['title'] == 'MEMBERS' and len(r['data']['report']['rows']) == 3, r


async def _check_member_report_scope(b, post):
    r = await post(b, 'action', {'action': 'userstats', 'values': {}})
    assert not r['text'] and r['data']['report']['title'] == 'USERSTATS', r
    r = await post(b, 'action', {'action': 'userlog'})
    assert not r['text'] and r['data']['report']['title'] == 'USERLOG', r
    assert r['data']['report']['rows'] and all(
        row[2] == '2' for row in r['data']['report']['rows']
    ), r
    r = await post(b, 'action', {'action': 'usertable'})
    report = r['data']['report']
    assert (
        not r['text']
        and report['title'] == 'USERTABLE'
        and r['state']['core_runtime_controls'] == 1
    ), r
    assert report['rows'] and all(row[1] == '2' and row[2].isdigit() for row in report['rows']), r
    assert not any(x['id'] == 'admin.connections' for x in r['actions']), r


async def check_reports_and_board_access(a, b, post, base):
    await _check_admin_reports(a, post)
    await _check_member_report_scope(b, post)
    info = await post(a, 'query', {'kind': 'boards'})
    assert info['state']['games'] == [{'id': 1, 'title': 'Web test game'}], info
    visible = await post(b, 'query', {'kind': 'boards'})
    assert [(int(row['id']), int(row['parent'])) for row in visible['data']['boards']] == [
        (1, 0),
        (2, 1),
    ], visible
    invalid = await a.post(base + 'query', json=[])
    assert invalid.status == 400


async def check_delegated_vault_access(a, b, outsider, post):
    for path in ('-', 'games', 'games/child', 'other'):
        r = await post(a, 'input', {'line': f'FILEBOARDSET {path}|member|member'})
        assert 'FILEBOARD UPDATED' in r['text'], r
    r = await post(a, 'input', {'line': 'FILEBOARDSIGOP games|2'})
    assert 'FILEBOARD UPDATED' in r['text'], r
    r = await post(b, 'query', {'kind': 'files', 'path': 'games/child'})
    assert r['state']['vault_sigop'] and not r['state']['admin'] and not r['state']['sigop'], r
    assert any(x['id'] == 'admin.file_name' for x in r['actions']), r
    r = await post(
        b,
        'action',
        {'action': 'admin.file_name', 'values': {'path': 'games/child', 'text': 'Child files'}},
    )
    assert 'FILEBOARD UPDATED' in r['text'], r
    r = await post(
        b,
        'action',
        {'action': 'admin.file_name', 'values': {'path': 'other', 'text': 'Forbidden'}},
    )
    assert 'ERR vault denied' in r['text'], r
    r = await post(b, 'query', {'kind': 'files', 'path': 'other'})
    assert not r['state']['vault_sigop'], r
    r = await post(outsider, 'query', {'kind': 'files', 'path': 'games/child'})
    assert not r['state']['vault_sigop'], r


async def check_rejected_commands(a, outsider, base):
    r = await a.post(
        base + 'input', json={'line': 'PING'}, headers={'Origin': 'https://attacker.invalid'}
    )
    assert r.status == 403
    r = await a.post(base + 'input', json={'line': 'PING'}, headers={'X-CSRF-Token': 'bad'})
    assert r.status == 403
    r = await outsider.post(
        base + 'action',
        json={
            'action': 'admin.level',
            'values': {'user': '1', 'level': '5'},
            'confirmed': True,
        },
    )
    assert r.status == 409


async def check_article_and_profile_search(a, b, post, base, content):
    r = await post(a, 'compose', {'kind': 'article', 'title': 'Web article', 'body': content})
    assert r['mutation'] == dict(ok=True, id=1, revision=0, audit_failed=False), r
    for action, values in (
        ('board.search', {'scope': 'HERE', 'query': '日本語の本文'}),
        ('board.author', {'scope': 'SUBTREE', 'author': 'alice'}),
    ):
        r = await post(b, 'action', {'action': action, 'values': values, 'search_board': 1})
        assert r['state']['core_search'] == 1 and not r['text'], r
        assert r['data']['matches'] == [
            {'id': '1', 'board': '1', 'parent': '0', 'title': 'Web article'}
        ], r
    r = await post(
        b,
        'action',
        {'action': 'board.news', 'values': {'date': '2000-01-01'}, 'search_board': 1},
    )
    assert r['state']['core_discovery'] == 1 and not r['text'], r
    assert [row['id'] for row in r['data']['matches']] == ['1'], r
    r = await post(b, 'action', {'action': 'profile.search', 'values': {'query': 'alice'}})
    assert not r['text'] and [(row['id'], row['login']) for row in r['data']['profiles']] == [
        (1, 'alice')
    ], r
    r = await post(
        a, 'action', {'action': 'profile.handle', 'values': {'text': 'Web Search Handle'}}
    )
    assert r['mutation']['ok'], r
    r = await post(
        b,
        'action',
        {'action': 'profile.find', 'values': {'field': 'handle', 'query': 'Web Search Handle'}},
    )
    assert not r['text'] and [row['login'] for row in r['data']['profiles']] == ['alice'], r
    r = await post(a, 'action', {'action': 'profile.group', 'values': {'group': '100'}})
    assert not r['text'] and not r['data']['profiles'], r
    bad = await b.post(
        base + 'action',
        json={'action': 'board.search', 'values': {'query': 'Web'}, 'cursor': True},
    )
    assert bad.status == 400, await bad.text()


async def check_unread_checkpoint(b, post, content):
    r = await post(b, 'query', {'kind': 'notes'})
    assert r['data']['notes'][0]['title'] == 'Web article', r
    r = await post(b, 'action', {'action': 'board.unread'})
    assert r['state']['core_operations'] == 1 and [row['id'] for row in r['data']['matches']] == [
        '1'
    ], r
    r = await post(b, 'action', {'action': 'board.check', 'values': {'scope': 'HERE'}})
    assert (
        r['data']['check'] == {'active': True, 'finished': True}
        and r['data']['matches'][0]['id'] == '1'
    ), r
    r = await post(b, 'action', {'action': 'check.cancel'})
    assert r['data']['check'] == {'active': False, 'finished': False}, r
    r = await post(b, 'action', {'action': 'check.done'})
    assert r['text'].startswith('ERR ') and not r['data']['check']['active'], r
    r = await post(b, 'action', {'action': 'board.check', 'values': {'scope': 'HERE'}})
    assert r['data']['matches'][0]['id'] == '1', r
    r = await post(b, 'action', {'action': 'check.done'})
    assert r['text'].startswith('CHECKPOINT SAVED') and not r['data']['check']['active'], r
    r = await post(b, 'query', {'kind': 'read', 'id': 1})
    assert r['data']['article']['body'] == content.replace('\n', '\r\n') + '\r\n', r


async def check_large_draft_recovery(a, post):
    await post(a, 'action', {'action': 'settings.editor', 'values': {'value': 'LINE'}})
    r = await post(
        a,
        'compose',
        {
            'kind': 'article',
            'title': 'Large draft',
            'body': '\n'.join(['x' * 4094] * 64),
            'draft': True,
        },
    )
    assert r['mutation']['ok'] and r['mutation']['revision'] and not r['state']['editing'], r[
        'text'
    ]
    r = await post(a, 'action', {'action': 'board.resume', 'values': {}})
    assert len(r['data']['draft']['body']) >= 262000 and r['state']['editing'], r
    r = await post(a, 'compose', {'kind': 'editing', 'title': 'Invalid', 'body': '\x85'})
    assert not r['mutation']['ok'] and r['state']['editing'], r
    preserved = await post(a, 'input', {'line': '/PREVIEW'})
    assert 'Large draft' in preserved['text'] and 'x' * 4094 in preserved['text'], preserved[
        'text'
    ][:150]
    r = await post(
        a, 'compose', {'kind': 'editing', 'title': 'Resumed', 'body': 'line editor /CANCEL\n.'}
    )
    assert r['mutation']['ok'] and r['mutation']['id'] == 2, r


async def check_reply_and_scan(b, outsider, post):
    r = await post(
        b,
        'compose',
        {
            'kind': 'article',
            'board': 1,
            'parent': 1,
            'title': 'Reply',
            'body': 'literal /CANCEL',
        },
    )
    assert r['mutation']['id'] == 3, r
    r = await post(
        b, 'action', {'action': 'board.retitle', 'values': {'id': '3', 'text': 'Retitled'}}
    )
    assert r['mutation']['ok'], r
    r = await post(
        outsider,
        'action',
        {'action': 'board.withdraw', 'values': {'id': '3'}, 'confirmed': True},
    )
    assert not r['mutation']['ok'], r
    r = await post(b, 'action', {'action': 'board.seen', 'values': {'id': '3'}})
    assert r['mutation']['ok'], r
    r = await post(b, 'query', {'kind': 'read', 'id': 3})
    assert r['data']['article']['id'] == 3, r
    r = await post(b, 'action', {'action': 'board.parent'})
    assert not r['text'] and r['data']['article']['id'] == 1, r
    scan = {
        'action': 'board.scan',
        'values': {'order': 'DESC', 'scope': 'HERE', 'author': '*', 'query': '*'},
        'search_board': 1,
    }
    r = await post(b, 'action', scan)
    assert r['data']['article']['id'] == 3 and r['data']['next'] == 2, r
    r = await post(b, 'action', {**scan, 'cursor': r['data']['next']})
    assert r['data']['article']['id'] == 2, r


async def check_gather(a, b, post):
    r = await post(a, 'gather', {'body': 'Web Gather\n日本語の伝言'})
    assert r['mutation']['ok'] and 'GATHER SAVED' in r['text'], r
    r = await post(b, 'gather', {})
    assert not r['text'] and r['data']['gather'][0]['body'] == 'Web Gather\r\n日本語の伝言\r\n', r


async def _check_vault_search_scope(a, b, post, fid):
    r = await post(a, 'query', {'kind': 'files'})
    assert r['data']['files'][0]['name'] == '日本語.bin', r
    for action, values in (
        ('file.list', {}),
        ('file.subtree', {'path': '-'}),
        ('file.search', {'query': '*.bin'}),
        ('file.search_in', {'path': '-', 'query': '*.bin'}),
        ('file.news', {'path': '-', 'date': '2000-01-01'}),
    ):
        r = await post(b, 'action', {'action': action, 'values': values})
        assert not r['text'] and [row['id'] for row in r['data']['files']] == [fid], r
    r = await post(
        b,
        'action',
        {'action': 'file.search_in', 'values': {'path': 'games/child', 'query': '*.bin'}},
    )
    assert not r['text'] and not r['data']['files'], r
    r = await post(b, 'action', {'action': 'file.boards'})
    assert not r['text'] and any(
        row['path'] == 'games/child' and row['title'] == 'Child files'
        for row in r['data']['file_boards']
    ), r
    r = await post(
        b, 'action', {'action': 'file.news', 'values': {'path': '-', 'date': '2001-02-29'}}
    )
    assert r['text'].startswith('ERR ') and not r['data']['files'], r


async def _check_vault_details(b, post, fid, digest):
    r = await post(b, 'action', {'action': 'file.detail', 'values': {'id': str(fid)}})
    assert not r['text'] and dict(r['data']['report']['fields'])['sha256'] == digest, r
    r = await post(b, 'action', {'action': 'file.text', 'values': {'id': str(fid)}})
    assert r['text'].startswith('ERR ') and 'file_text' not in r['data'], r
    r = await post(b, 'action', {'action': 'file.children', 'values': {'path': 'games'}})
    assert not r['text'] and r['data']['file_boards'] == [
        {'path': 'games/child', 'title': 'Child files'}
    ], r


async def _check_vault_description_access(a, outsider, post, fid):
    r = await post(
        a, 'action', {'action': 'file.desc', 'values': {'id': str(fid), 'text': '更新した説明'}}
    )
    assert r['mutation']['ok'], r
    r = await post(a, 'action', {'action': 'file.audit'})
    assert not r['text'] and r['data']['report']['title'] == 'FILEAUDIT', r
    r = await post(
        outsider,
        'action',
        {'action': 'file.desc', 'values': {'id': str(fid), 'text': 'Unauthorized'}},
    )
    assert not r['mutation']['ok'], r


async def check_vault_queries_and_metadata(a, b, outsider, post, fid, digest):
    await _check_vault_search_scope(a, b, post, fid)
    await _check_vault_details(b, post, fid, digest)
    await _check_vault_description_access(a, outsider, post, fid)


async def check_download_history_and_batches(a, b, post, base, fid, payload):
    r = await b.post(base + 'download', json={'id': fid})
    assert r.status == 200, await r.text()
    assert await r.read() == payload
    r = await post(a, 'action', {'action': 'file.history'})
    assert not r['text'] and any(
        row[1] == str(fid) and row[4] == str(len(payload)) for row in r['data']['report']['rows']
    ), r
    r = await post(a, 'action', {'action': 'file.stats'})
    assert not r['text'] and [str(fid), '1'] in r['data']['report']['rows'], r
    r = await post(a, 'action', {'action': 'file.batch_add', 'values': {'id': str(fid)}})
    assert r['mutation']['ok'], r
    r = await post(a, 'action', {'action': 'file.batch_list'})
    assert not r['text'] and r['data']['report']['rows'] == [[str(fid), 'PENDING', 'PENDING']], r
    r = await post(b, 'action', {'action': 'file.batch_list'})
    assert not r['data']['report']['rows'], r
    r = await post(
        a,
        'action',
        {'action': 'file.batch_match', 'values': {'path': 'games', 'text': '*.bin'}},
    )
    assert r['mutation']['ok'], r
    r = await post(a, 'action', {'action': 'file.batch_list'})
    assert not r['data']['report']['rows'], r
    r = await post(
        a, 'action', {'action': 'file.batch_match', 'values': {'path': '-', 'text': '*.bin'}}
    )
    assert r['mutation']['ok'], r
    r = await post(a, 'action', {'action': 'file.batch_list'})
    assert [row[0] for row in r['data']['report']['rows']] == [str(fid)], r
    r = await post(a, 'action', {'action': 'file.batch_remove', 'values': {'id': str(fid)}})
    assert r['mutation']['ok'], r


async def check_single_use_ticket(a, outsider, post, origin, fid, payload):
    r = await post(a, 'download-ticket', {'id': fid, 'name': '日本語.bin'})
    url = origin + r['url']
    denied = await outsider.get(url)
    assert denied.status == 404
    dl = await a.get(url)
    assert dl.status == 200 and 'filename*=UTF-8' in dl.headers['Content-Disposition']
    assert await dl.read() == payload
    again = await a.get(url)
    assert again.status == 404


async def _check_unsent_attachment_access(a, b, outsider, post, base, attachment):
    for client, expected in ((a, [str(attachment)]), (b, [])):
        r = await post(client, 'action', {'action': 'mail.attachments'})
        assert not r['text'] and [row[0] for row in r['data']['report']['rows']] == expected, r
    r = await outsider.post(base + 'download', json={'kind': 'mail', 'id': attachment})
    assert r.status == 409, await r.text()
    r = await post(
        outsider,
        'compose',
        {
            'kind': 'mail',
            'title': 'Forbidden',
            'recipient': 'bob',
            'body': 'private',
            'attachments': [attachment],
        },
    )
    assert not r['mutation']['ok'], r


async def _check_private_mail_lists(a, b, outsider, post):
    r = await post(b, 'query', {'kind': 'mail'})
    assert r['data']['mail'][0]['title'] == 'private', r
    filters = (('mail.inbox', {}), ('mail.unread', {}), ('mail.news', {'date': '2000-01-01'}))
    for action, values in filters:
        r = await post(b, 'action', {'action': action, 'values': values})
        assert not r['text'] and [row['id'] for row in r['data']['mail']] == ['1'], r
    r = await post(a, 'action', {'action': 'mail.sent'})
    assert not r['text'] and [row['id'] for row in r['data']['mail']] == ['1'], r
    r = await post(outsider, 'action', {'action': 'mail.news', 'values': {'date': '2000-01-01'}})
    assert not r['text'] and not r['data']['mail'], r
    search = {'action': 'mail.search', 'values': {'query': '私信本文'}}
    r = await post(b, 'action', search)
    assert not r['text'] and [m['id'] for m in r['data']['mail']] == ['1'], r
    r = await post(outsider, 'action', search)
    assert not r['text'] and not r['data']['mail'], r


async def _check_private_mail_content(b, outsider, post, attachment, payload):
    r = await post(b, 'query', {'kind': 'mail_read', 'id': 1})
    assert r['data']['message']['body'] == '私信本文\r\n', r
    assert r['data']['message']['attachments'] == [
        {'id': attachment, 'size': len(payload), 'name': '日本語.bin'}
    ], r
    denied = await post(outsider, 'query', {'kind': 'mail_read', 'id': 1})
    assert 'message' not in denied['data'] and '私信本文' not in denied['text'], denied


async def check_mail_visibility(a, b, outsider, post, base, attachment, payload):
    await _check_unsent_attachment_access(a, b, outsider, post, base, attachment)
    r = await post(
        a,
        'compose',
        {
            'kind': 'mail',
            'title': 'private',
            'recipient': 'bob',
            'body': '私信本文',
            'attachments': [attachment],
        },
    )
    assert r['mutation']['ok'] and r['mutation']['id'] == 1, r
    await _check_private_mail_lists(a, b, outsider, post)
    await _check_private_mail_content(b, outsider, post, attachment, payload)


async def check_mail_reply_and_deletion(a, b, outsider, post):
    r = await post(
        outsider,
        'compose',
        {'kind': 'reply_mail', 'parent': 1, 'title': 'Forbidden', 'body': 'reply'},
    )
    assert not r['mutation']['ok'], r
    r = await post(
        b,
        'compose',
        {
            'kind': 'reply_mail',
            'parent': 1,
            'title': 'Reply draft',
            'body': '返事',
            'draft': True,
        },
    )
    assert r['mutation']['ok'] and r['mutation']['revision'], r
    r = await post(b, 'action', {'action': 'mail.resume', 'values': {}})
    assert r['state']['editing'] and r['data']['draft']['title'] == 'Reply draft', r
    r = await post(b, 'compose', {'kind': 'editing', 'title': 'Reply sent', 'body': '返事の本文'})
    assert r['mutation']['ok'] and r['mutation']['id'] == 2 and not r['state']['editing'], r
    r = await post(a, 'query', {'kind': 'mail_read', 'id': 2})
    assert (
        r['data']['message']['parent'] == 1 and r['data']['message']['body'] == '返事の本文\r\n'
    ), r
    r = await post(a, 'action', {'action': 'mail.prev'})
    assert not r['text'] and r['data']['message']['id'] == 1, r
    r = await post(
        outsider, 'action', {'action': 'mail.delete', 'values': {'id': '2'}, 'confirmed': True}
    )
    assert not r['mutation']['ok'], r
    r = await post(a, 'action', {'action': 'mail.delete', 'values': {'id': '2'}, 'confirmed': True})
    assert r['mutation']['ok'] and not r['state']['confirmation'], r


async def check_chat_preferences(a, post):
    r = await post(a, 'action', {'action': 'chat.open', 'values': {}})
    assert r['state']['chat'], r
    r = await post(a, 'action', {'action': 'chat.online'})
    assert not r['text'] and {row[1] for row in r['data']['report']['rows']} == {
        'alice',
        'bob',
        'carol',
    }, r
    r = await post(a, 'action', {'action': 'chat.room'})
    assert not r['text'] and [row[1] for row in r['data']['report']['rows']] == ['alice'], r
    r = await post(a, 'action', {'action': 'chat.receive', 'values': {'value': 'off'}})
    assert r['mutation']['ok'], r
    r = await post(a, 'action', {'action': 'chat.mute', 'values': {'value': 'bob'}})
    assert r['mutation']['ok'], r
    r = await post(a, 'action', {'action': 'chat.preferences'})
    assert not r['text'] and r['data']['report']['rows'] == [
        ['receive', 'OFF'],
        ['muted', 'bob'],
    ], r
    r = await post(a, 'action', {'action': 'chat.unmute', 'values': {'value': 'bob'}})
    assert r['mutation']['ok'], r
    r = await post(a, 'action', {'action': 'chat.receive', 'values': {'value': 'ON'}})
    assert r['mutation']['ok'], r
    r = await post(a, 'chat', {'body': '/LEAVE is text'})
    assert r['mutation']['ok'] and r['state']['chat'] and '/LEAVE is text' in r['text'], r
    r = await post(a, 'action', {'action': 'chat.exit', 'values': {}})
    assert not r['state']['chat'], r


async def check_attachment_downloads(b, outsider, base, attachment, payload):
    r = await b.post(base + 'download', json={'kind': 'mail', 'id': attachment})
    assert r.status == 200, await r.text()
    assert await r.read() == payload
    r = await outsider.post(base + 'download', json={'kind': 'mail', 'id': attachment})
    assert r.status == 409, await r.text()


async def check_upload_resume_and_retry(a, b, post, base, payload, digest, headers):
    # Resume a partially written core upload; HTTP must validate the original bytes.
    raw = await post(a, 'input', {'line': f'FILESTART {len(payload)} {digest} cmVzdW1lLmJpbg== -'})
    ident = int(raw['text'].split()[1])
    await post(
        a, 'input', {'line': f'FILEPUT {ident} 0 ' + base64.b64encode(payload[:123]).decode()}
    )
    upload_query = {'action': 'file.upload_status', 'values': {'id': str(ident)}}
    r = await post(a, 'action', upload_query)
    assert not r['text'] and r['data']['upload'] == dict(
        id=ident, state='ACTIVE', received=123, size=len(payload), sha256=digest
    ), r
    r = await post(b, 'action', upload_query)
    assert r['text'].startswith('ERR ') and 'upload' not in r['data'], r
    r = await a.post(
        base + 'upload', data=b'changed', headers={**headers, 'X-Upload-Resume': str(ident)}
    )
    assert r.status == 409
    r = await a.post(
        base + 'upload', data=payload, headers={**headers, 'X-Upload-Resume': str(ident)}
    )
    assert r.status == 200, await r.text()
    assert (await r.json())['id'] == ident
    r = await a.post(
        base + 'upload', data=payload, headers={**headers, 'X-Upload-Resume': str(ident)}
    )
    assert r.status == 200
    assert (await r.json())['already_committed']


async def check_upload_cancellation(a, b, post, payload, digest):
    # Both stores enforce ownership and confirmed cancellation through the typed connector.
    for prefix, area in (('FILE', 'file'), ('MFILE', 'mail')):
        raw = await post(
            a,
            'input',
            {
                'line': f'{prefix}START {len(payload)} {digest} '
                + encode_file_field('cancel.bin')
                + ' -'
            },
        )
        cancel_id = str(int(raw['text'].split()[1]))
        status = {'action': area + '.upload_status', 'values': {'id': cancel_id}}
        cancel = {
            'action': area + '.upload_cancel',
            'values': {'id': cancel_id},
            'confirmed': True,
        }
        r = await post(a, 'action', status)
        assert r['data']['upload']['state'] == 'ACTIVE', r
        r = await post(b, 'action', cancel)
        assert not r['mutation']['ok'], r
        r = await post(a, 'action', cancel)
        assert r['mutation']['ok'], r
        r = await post(a, 'action', status)
        assert 'upload' not in r['data'] or r['data']['upload']['state'] == 'CANCELLED', r


async def check_terminal_door_return(ws, terminal_until):
    await terminal_until(b'RTBBS-PROBE')
    await ws.send_bytes(b'RAW\r\n')
    await terminal_until(b'RAW\r\n')
    await ws.send_bytes(b'LOGIN alice\r\n')
    await terminal_until(b'PASSWORD')
    await ws.send_bytes(b'web-test-password\r\n')
    reply = await terminal_until(b'LOGGED IN alice')
    assert b'web-test-password' not in reply
    await ws.send_bytes(b'DOOR 1\r\n')
    await terminal_until(b'WEB DOOR READY')
    await ws.send_bytes(b'hello\r\n')
    await terminal_until(b'Back to BBS')
    await ws.send_bytes(b'PING\r\n')
    await terminal_until(b'PONG')


async def check_search_pagination(a, b, post):
    searchable = []
    for i in range(10):
        r = await post(
            a,
            'compose',
            {
                'kind': 'article',
                'board': 1,
                'title': f'Web pagination {i}',
                'body': 'page-marker',
            },
        )
        assert r['mutation']['ok'], r
        searchable.append(r['mutation']['id'])
    r = await post(
        a,
        'action',
        {'action': 'admin.hide', 'values': {'id': str(searchable[0])}, 'confirmed': True},
    )
    assert r['mutation']['ok'], r
    search = {
        'action': 'board.search',
        'values': {'scope': 'HERE', 'query': 'page-marker'},
        'search_board': 1,
    }
    r = await post(b, 'action', search)
    assert not r['text'] and [int(row['id']) for row in r['data']['matches']] == searchable[1:9], r
    assert r['data']['next'] == searchable[9], r
    r = await post(b, 'action', {**search, 'cursor': r['data']['next']})
    assert not r['text'] and [int(row['id']) for row in r['data']['matches']] == searchable[9:], r
    assert r['data']['next'] == 0, r
    return searchable


async def check_file_text_pagination(a, b, post, base, headers):
    plain = 'visible line\n' * 700
    r = await a.post(
        base + 'upload',
        data=plain.encode(),
        headers={**headers, 'X-File-Name': encode_file_field('view.txt')},
    )
    assert r.status == 200, await r.text()
    text_id = str((await r.json())['id'])
    r = await post(a, 'action', {'action': 'file.ascii', 'values': {'id': text_id, 'value': 'ON'}})
    assert r['mutation']['ok'], r
    view_text = {'action': 'file.text', 'values': {'id': text_id}}
    r = await post(b, 'action', view_text)
    assert r['data']['next'] and not r['text'], r
    first = r['data']['file_text']['body']
    r = await post(b, 'action', {**view_text, 'cursor': r['data']['next']})
    assert first + r['data']['file_text']['body'] == plain and not r['data']['next'], r


async def check_batch_copy_recovery(a, post, fid):
    for selected_id in (str(fid), '999999'):
        r = await post(a, 'action', {'action': 'file.batch_add', 'values': {'id': selected_id}})
        assert r['mutation']['ok'], r
    copy_batch = {'action': 'file.batch_copy', 'values': {'path': 'games'}, 'confirmed': True}
    r = await post(a, 'action', copy_batch)
    assert not r['mutation']['ok'], r
    r = await post(a, 'action', {'action': 'file.batch_list'})
    assert r['data']['report']['rows'] == [
        [str(fid), 'PENDING', 'DONE'],
        ['999999', 'PENDING', 'PENDING'],
    ], r
    r = await post(a, 'action', {'action': 'file.batch_remove', 'values': {'id': '999999'}})
    assert r['mutation']['ok'], r
    r = await post(a, 'action', copy_batch)
    assert r['mutation']['ok'], r
    r = await post(a, 'action', {'action': 'file.batch_clear'})
    assert r['mutation']['ok'], r


async def check_admin_reports(a, post, searchable):
    r = await post(a, 'action', {'action': 'admin.connections'})
    assert not r['text'] and r['data']['report']['title'] == 'CONNECTIONS', r
    assert {'alice', 'bob', 'carol'} <= {row[1] for row in r['data']['report']['rows']}, r
    r = await post(a, 'action', {'action': 'admin.members'})
    assert not r['text'] and [row[1] for row in r['data']['report']['rows']] == [
        'alice',
        'bob',
        'carol',
    ], r
    r = await post(a, 'action', {'action': 'admin.applications'})
    assert not r['text'] and not r['data']['report']['rows'], r
    r = await post(
        a, 'action', {'action': 'admin.audit_article', 'values': {'id': str(searchable[0])}}
    )
    assert not r['text'] and any(
        row[4:6] == ['HIDE', str(searchable[0])] for row in r['data']['report']['rows']
    ), r


async def check_saved_preferences(outsider, post):
    r = await post(outsider, 'action', {'action': 'settings.prefs'})
    assert not r['text'] and r['data']['report']['title'] == 'PREFS', r
    assert r['data']['report']['fields'] == [['status', 'NONE']], r
    for action, values in (
        ('settings.dimensions', {'columns': '100', 'rows': '30'}),
        ('settings.editor', {'value': 'LINE'}),
        ('settings.pager', {'value': 'ON'}),
        ('settings.menu', {'value': 'EXPERT'}),
    ):
        r = await post(outsider, 'action', {'action': action, 'values': values})
        assert r['mutation']['ok'], r
    r = await post(outsider, 'action', {'action': 'settings.save'})
    assert r['mutation']['ok'] and r['text'].startswith('PREFS SAVED'), r
    r = await post(outsider, 'action', {'action': 'settings.prefs'})
    assert not r['text'] and r['data']['report']['title'] == 'PREFS', r
    saved = dict(r['data']['report']['fields'])
    assert saved.get('language') in ('ja', 'en'), r
    assert saved == dict(
        language=saved['language'], pager='ON', editor='LINE', columns='100', rows='30'
    ), r
    r = await post(outsider, 'action', {'action': 'settings.editor', 'values': {'value': 'BETA'}})
    assert r['mutation']['ok'], r
    r = await post(outsider, 'action', {'action': 'settings.load'})
    assert r['mutation']['ok'] and r['text'].startswith('PREFS LOADED'), r
    r = await post(outsider, 'action', {'action': 'settings.save'})
    assert r['mutation']['ok'] and r['text'].startswith('PREFS SAVED'), r
    r = await post(outsider, 'action', {'action': 'settings.prefs'})
    assert dict(r['data']['report']['fields']) == saved, r


async def check_all_boards_checkpoint(b, post):
    r = await post(b, 'action', {'action': 'board.check', 'values': {'scope': 'ALL'}})
    assert r['data']['check'] == {'active': True, 'finished': False} and r['data']['next'], r
    r = await post(b, 'action', {'action': 'check.done'})
    assert r['text'].startswith('ERR ') and r['data']['check']['active'], r
    r = await post(b, 'action', {'action': 'check.next'})
    assert r['data']['check'] == {'active': True, 'finished': True}, r
    r = await post(b, 'action', {'action': 'check.done'})
    assert r['text'].startswith('CHECKPOINT SAVED'), r


async def _password_prompt(c, post):
    # Registration and login impose a one-second BBS cooldown. Retry only
    # the explicit rejection, which has not opened a password prompt.
    deadline = asyncio.get_running_loop().time() + 3
    while True:
        r = await post(c, 'action', {'action': 'settings.password'})
        if r['text'].strip() != 'ERR try later':
            return r
        assert not r['state']['secret'] and not r['secret_challenge'], r
        assert asyncio.get_running_loop().time() < deadline, r['text']
        await asyncio.sleep(0.1)


async def _check_password_refusals(b, outsider, base, challenge):
    # The same-session challenge must never be sent as a line command or
    # accepted for a different prompt, account, or missing CSRF token.
    async with outsider.post(base + 'input', json={'line': 'web-test-password'}) as refused:
        assert refused.status == 409, await refused.text()
    async with outsider.post(base + 'action', json={'action': 'settings.prefs'}) as refused:
        assert refused.status == 409, await refused.text()
    async with outsider.post(
        base + 'secret',
        json={'challenge': challenge, 'cancel': True},
        headers={'X-CSRF-Token': 'wrong'},
    ) as refused:
        assert refused.status == 403, await refused.text()
    async with b.post(
        base + 'secret', json={'challenge': challenge, 'password': 'web-test-password'}
    ) as refused:
        assert refused.status == 409, await refused.text()


async def check_password_change(b, outsider, post, base):
    r = await _password_prompt(outsider, post)
    challenge = r['secret_challenge']
    assert r['state']['secret'] and challenge and 'CURRENT PASSWORD' in r['text'], r
    await _check_password_refusals(b, outsider, base, challenge)
    r = await post(outsider, 'secret', {'challenge': challenge, 'password': 'web-test-password'})
    next_challenge = r['secret_challenge']
    assert r['state']['secret'] and next_challenge != challenge and 'NEW PASSWORD' in r['text'], r
    assert 'web-test-password' not in json.dumps(r), r
    async with outsider.post(
        base + 'secret', json={'challenge': challenge, 'password': 'web-other-password'}
    ) as refused:
        assert refused.status == 409, await refused.text()
    r = await post(
        outsider, 'secret', {'challenge': next_challenge, 'password': 'web-other-password'}
    )
    confirm = r['secret_challenge']
    assert r['state']['secret'] and confirm != next_challenge and 'CONFIRM PASSWORD' in r['text'], r
    r = await post(outsider, 'secret', {'challenge': confirm, 'password': 'web-other-password'})
    assert (
        not r['state']['secret'] and not r['secret_challenge'] and 'PASSWORD CHANGED' in r['text']
    ), r
    assert 'web-other-password' not in json.dumps(r), r


async def check_password_cancel(b, post, base):
    r = await _password_prompt(b, post)
    assert r['state']['secret'] and r['secret_challenge'] and 'CURRENT PASSWORD' in r['text'], r
    async with b.get(base + 'session') as pending:
        assert (
            pending.status == 200
            and (await pending.json())['secret_challenge'] == r['secret_challenge']
        )
    r = await post(b, 'secret', {'challenge': r['secret_challenge'], 'cancel': True})
    assert not r['state']['secret'] and not r['secret_challenge'] and 'CANCELLED' in r['text'], r


async def check_shutdown_confirmation(a, b, post, base):
    action = {
        'action': 'admin.shutdown',
        'values': {'seconds': '300', 'text': 'HTTP test maintenance'},
    }
    async with b.post(base + 'action', json={**action, 'confirmed': True}) as denied:
        assert denied.status == 409, await denied.text()
    async with a.post(base + 'action', json=action) as denied:
        assert denied.status == 409, await denied.text()
    r = await post(a, 'action', {**action, 'confirmed': True})
    assert r['mutation']['ok'] and 'SHUTDOWN SCHEDULED 300' in r['text'], r
    r = await post(a, 'action', {'action': 'admin.shutdown_cancel', 'confirmed': True})
    assert r['mutation']['ok'] and 'SHUTDOWN CANCELLED' in r['text'], r


async def _start_link_controller(controls, config, tmp):
    async def control(reader, writer):
        controls.append(json.loads(await reader.readline()))
        writer.write(
            json.dumps(
                dict(
                    node='a' * 64,
                    events=1,
                    pending=0,
                    deferred=0,
                    bytes=4096,
                    peers=[],
                    scans=[],
                    retry_reasons=[],
                )
            ).encode()
            + b'\n'
        )
        await writer.drain()
        writer.close()
        await writer.wait_closed()

    config['web']['link_control_socket'] = str(tmp / 'control.sock')
    controller = await asyncio.start_unix_server(control, str(tmp / 'control.sock'))
    return controller


async def _check_article_flow(a, b, outsider, post, base):
    content = '/CANCEL\n.\n<script>alert(1)</script>\n日本語の本文'
    await check_article_and_profile_search(a, b, post, base, content)
    await check_unread_checkpoint(b, post, content)
    await check_large_draft_recovery(a, post)
    await check_reply_and_scan(b, outsider, post)
    await check_gather(a, b, post)


async def _upload_verified_file(a, base, payload, headers, digest):
    r = await a.post(base + 'upload', data=payload, headers=headers)
    assert r.status == 200, await r.text()
    v = await r.json()
    fid = v['id']
    assert v['sha256'] == digest
    return fid


async def _check_mail_upload(a, b, outsider, post, base, payload, headers):
    r = await a.post(base + 'upload?kind=mail', data=payload, headers=headers)
    assert r.status == 200, await r.text()
    attachment = (await r.json())['id']

    await check_mail_visibility(a, b, outsider, post, base, attachment, payload)
    await check_mail_reply_and_deletion(a, b, outsider, post)
    await check_chat_preferences(a, post)
    await check_attachment_downloads(b, outsider, base, attachment, payload)


async def _check_terminal_flow(a, b, post, base, payload, digest):
    # WebSocket Origin and CSRF are checked before connecting a terminal.
    try:
        await a.ws_connect(
            base + 'terminal',
            headers={'Origin': 'https://attacker.invalid'},
            protocols=['liner-notes-v1', 'csrf.' + a.headers['X-CSRF-Token']],
        )
    except aiohttp.WSServerHandshakeError as e:
        assert e.status == 403
    else:
        raise AssertionError('Cross-origin terminal allowed')
    ws = await a.ws_connect(
        base + 'terminal', protocols=['liner-notes-v1', 'csrf.' + a.headers['X-CSRF-Token']]
    )

    async def terminal_until(marker):
        data = b''
        while marker not in data:
            msg = await ws.receive(timeout=10)
            assert msg.type == aiohttp.WSMsgType.BINARY, msg
            data += msg.data
        return data

    await check_upload_cancellation(a, b, post, payload, digest)
    await check_terminal_door_return(ws, terminal_until)
    await ws.close()


async def _login_or_register(client, base, name):
    response = await client.post(base + 'session', json={})
    assert response.status == 200, await response.text()
    result = await response.json()
    client.headers['X-CSRF-Token'] = result['csrf']
    response = await client.post(
        base + 'auth',
        json={'login': name, 'password': 'web-test-password', 'register': name != 'alice'},
    )
    assert response.status == 200, await response.text()
    result = await response.json()
    assert result['state']['user'], result
    client.headers['X-CSRF-Token'] = result['csrf']


async def exercise(bbs, tmp):
    port, origin, base = web_endpoint()
    config = {
        'web': {
            'listen': '127.0.0.1',
            'origin': origin,
            'secure_cookies': False,
            'spool': str(tmp / 'spool'),
            'messages': str(ROOT / 'webui/messages'),
        },
        'bbs': {'host': '127.0.0.1', 'port': bbs.port, 'telnet': True},
    }
    controls = []

    controller = await _start_link_controller(controls, config, tmp)
    app = create_app(config)
    runner = await start_web_app(app, port)
    clients = []

    async def client(name):
        c = aiohttp.ClientSession(
            cookie_jar=aiohttp.CookieJar(unsafe=True), headers={'Origin': origin}
        )
        clients.append(c)
        await _login_or_register(c, base, name)
        return c

    async def post(c, path, payload):
        r = await c.post(base + path, json=payload)
        assert r.status == 200, (r.status, await r.text())
        return await r.json()

    try:
        a = await client('alice')
        b = await client('bob')
        outsider = await client('carol')
        await check_link_control_and_assets(a, b, base, origin, controls)
        await check_reports_and_board_access(a, b, post, base)
        await check_delegated_vault_access(a, b, outsider, post)
        await check_rejected_commands(a, outsider, base)

        await _check_article_flow(a, b, outsider, post, base)

        payload = bytes(range(256)) * 13 + b'\x00\xff'
        digest = hashlib.sha256(payload).hexdigest()

        headers = {
            'X-File-Name': encode_file_field('日本語.bin'),
            'X-File-Description': encode_file_field('Web test'),
            'X-File-Board': '-',
        }
        fid = await _upload_verified_file(a, base, payload, headers, digest)
        await check_vault_queries_and_metadata(a, b, outsider, post, fid, digest)
        await check_download_history_and_batches(a, b, post, base, fid, payload)
        await check_single_use_ticket(a, outsider, post, origin, fid, payload)

        await _check_mail_upload(a, b, outsider, post, base, payload, headers)
        await check_upload_resume_and_retry(a, b, post, base, payload, digest, headers)

        await _check_terminal_flow(a, b, post, base, payload, digest)

        searchable = await check_search_pagination(a, b, post)
        await check_file_text_pagination(a, b, post, base, headers)
        await check_batch_copy_recovery(a, post, fid)

        await check_admin_reports(a, post, searchable)
        await check_saved_preferences(outsider, post)
        await check_all_boards_checkpoint(b, post)

        await check_password_change(b, outsider, post, base)
        await check_password_cancel(b, post, base)
        await check_shutdown_confirmation(a, b, post, base)

        print(
            'PASS Web HTTP: CSRF/Origin, session isolation, 256KiB drafts, Gather, literal posts, mail/privacy, public/private files with SHA256, one-use downloads, resume/retry, terminal login and real PTY door return'
        )
    finally:
        await asyncio.gather(*(c.close() for c in clients))
        await runner.cleanup()
        controller.close()
        await controller.wait_closed()


async def automatic_registration(bbs, folder, mode, detailed=False):
    from aiohttp.test_utils import TestClient, TestServer

    origin = 'http://example.test'
    cfg = {
        'web': {'origin': origin, 'secure_cookies': False, 'spool': str(folder / 'spool')},
        'bbs': {'host': '127.0.0.1', 'port': bbs.port, 'telnet': True},
    }
    async with TestClient(
        TestServer(create_app(cfg)), cookie_jar=aiohttp.CookieJar(unsafe=True)
    ) as client:
        headers = {'Origin': origin, 'Host': 'example.test'}

        async def post(path, body, expected=200):
            response = await client.post('/notes/api/' + path, json=body, headers=headers)
            assert response.status == expected, (response.status, path)
            result = await response.json()
            if 'csrf' in result:
                headers['X-CSRF-Token'] = result['csrf']
            return result

        hello = await post('session', {})
        assert (
            hello['state']['auto_id'] and bool(hello['state']['registration_detailed']) == detailed
        )
        request = {'register': True}
        if not detailed:
            request['password'] = 'web-test-password'
        if mode == 'closed':
            assert hello['state']['registration_closed']
            assert (await post('auth', request, 409))['code'] == 'registration_closed'
            return
        reply = await post('auth', request)
        if detailed:
            for value in [''] * 14 + ['Y']:
                assert reply['state']['input'] and not reply['state']['secret']
                reply = await post('input', {'line': value})
            assert reply['state']['secret']
            reply = await post(
                'secret', {'challenge': reply['secret_challenge'], 'password': 'web-test-password'}
            )
        pending = mode == 'approval'
        assert reply['registration'] == {
            'status': 'pending' if pending else 'active',
            'login': 'ln00001',
        }
        assert bool(reply['state']['user']) != pending
        again = await post('session', {})
        assert 'registration' not in again and 'issued_id' not in again['state']


def _prepare_http_site(root, vaultctl):
    subprocess.run(
        [str(Path(vaultctl).resolve()), 'init', str(root / 'vault')],
        check=True,
        capture_output=True,
    )
    game = root / 'door'
    game.write_text(
        '#!/bin/sh\nprintf "WEB DOOR READY\\n"\nIFS= read -r answer\nprintf "WEB DOOR DONE\\n"\n'
    )
    game.chmod(0o700)
    conf = root / 'doors'
    conf.write_text(f'1|0|15|{game}|{root}|Web test game\n')
    admins = root / 'admins'
    admins.write_text('1\n')
    catalog = root / 'boards'
    catalog.write_text(
        '1|0|all|member|General\n2|1|all|member|Shared board\n3|1|u1|u1|Private child\n'
    )
    return conf, admins, catalog


def check_http_station(runtime, vaultctl):
    with tempfile.TemporaryDirectory(prefix='ln-http-test-') as directory:
        root = Path(directory)
        conf, admins, catalog = _prepare_http_site(root, vaultctl)
        bootstrap = Server(
            str(Path(runtime).resolve()), root / 'notes', members=root / 'members', telnet=True
        )
        try:
            asyncio.run(register_first_member(bootstrap, 'web-test-password'))
        finally:
            bootstrap.close()
        bbs = Server(
            str(Path(runtime).resolve()),
            root / 'notes',
            members=root / 'members',
            catalog=catalog,
            admins=admins,
            menu=True,
            telnet=True,
            vault=root / 'vault',
            language='en',
            options=['--doors', str(conf)],
        )
        try:
            asyncio.run(exercise(bbs, root))
        finally:
            bbs.close()


def check_registration_modes(runtime):
    for mode, detailed in [
        ('open', False),
        ('approval', False),
        ('closed', False),
        ('approval', True),
    ]:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            bbs = Server(
                str(Path(runtime).resolve()),
                root / 'board',
                members=root / 'members',
                telnet=True,
                options=[
                    '--id-mode',
                    'auto',
                    '--id-prefix',
                    'ln',
                    '--id-digits',
                    '5',
                    '--registration',
                    mode,
                    '--registration-form',
                    'detailed' if detailed else 'simple',
                ],
            )
            try:
                asyncio.run(automatic_registration(bbs, root, mode, detailed))
            finally:
                bbs.close()
    print(
        'PASS Web automatic registration: immediate, approval, closed, detailed and one-shot receipt'
    )


if __name__ == '__main__':
    check_http_station(sys.argv[1], sys.argv[2])
    check_registration_modes(sys.argv[1])
