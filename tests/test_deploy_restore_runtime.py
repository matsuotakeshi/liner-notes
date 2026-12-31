#!/usr/bin/env python3
"""Hosted disposable runner only: restore and boot the actual BBS as nobody."""

import hashlib
import os
from pathlib import Path
import shutil
import sys
import tempfile
from liner_test_paths import ROOT

sys.path.insert(0, str(ROOT / 'scripts'))
from deploy_host import trusted
from deploy_restore import health_probes, verify_application
from test_board import Server, post
from test_runtime import Client
from test_members import auth, PASSWORD
from test_mail import send
from test_telnet import Client as TelnetClient


def seed_source(binary, data):
    data.mkdir()
    (data / 'catalog').write_text('1|0|all|member|Restore test\n')
    options = ['--database-structured', str(data / 'liner.sqlite')]
    server = Server(
        str(binary),
        data / 'notes',
        members=data / 'members',
        catalog=data / 'catalog',
        options=options,
    )
    clients = [Client(server.port) for _ in range(3)]
    try:
        for client, name in zip(clients, ('alice', 'bob', 'carol')):
            auth(client, name, True)
        post(clients[0], 'restore article', 'restore article body')
        send(clients[0], 'carol', 'restore mail', 'restore mail body')
    finally:
        for client in clients:
            client.close()
        server.close()


def source_hashes(data):
    return {
        str(p.relative_to(data)): hashlib.sha256(p.read_bytes()).hexdigest()
        for p in data.rglob('*')
        if p.is_file()
    }


def check_restored_runtime(binary):
    with tempfile.TemporaryDirectory(prefix='liner-cd-restore-ci-', dir='/var/tmp') as temporary:
        base = Path(temporary)
        data = base / 'original'
        seed_source(binary, data)
        before = source_hashes(data)
        restored = base / 'restored'
        destination = restored / str(data).lstrip('/')
        destination.parent.mkdir(parents=True)
        shutil.copytree(data, destination)

        def login(name):
            return [
                {'expect': 'RTBBS-PROBE '},
                {'send': 'LOGIN ' + name + '\n', 'expect': 'PASSWORD'},
                {'send': PASSWORD + '\n', 'expect': 'LOGGED IN ' + name},
            ]

        profile = {
            'run_user': 'nobody',
            'executable': str(binary),
            'data_root': str(data),
            'structured': True,
            'database': str(data / 'liner.sqlite'),
            'board': str(data / 'notes'),
            'members': str(data / 'members'),
            'catalog': str(data / 'catalog'),
            'probes': {
                'login': {'exchanges': login('alice')},
                'article': {
                    'exchanges': login('bob')
                    + [{'send': 'READ 1\n', 'expect': 'restore article body'}]
                },
                'mail': {
                    'exchanges': login('carol')
                    + [{'send': 'MAIL READ 1\n', 'expect': 'restore mail body'}]
                },
            },
        }
        verify_application(restored, profile, trusted)
        after = source_hashes(data)
        assert before == after, 'Live source changed during restored application verification'
    print(
        'PASS actual runtime restored copy: unprivileged login/article/mail; original hashes unchanged'
    )


def check_telnet_login(binary):
    with tempfile.TemporaryDirectory(prefix='liner-cd-telnet-ci-', dir='/var/tmp') as temporary:
        data = Path(temporary)
        server = Server(
            str(binary),
            data / 'notes',
            members=data / 'members',
            telnet=True,
            menu=True,
            language='en',
        )
        try:
            client = TelnetClient(server.port)
            try:
                client.until()
                client.cmd('REGISTER deployprobe', b'Password (8-128 bytes)> ')
                assert b'Logged in as deployprobe' in client.cmd(PASSWORD)
            finally:
                client.close()
            health_probes(
                {
                    'login': {
                        'host': '127.0.0.1',
                        'port': server.port,
                        'transport': 'telnet',
                        'exchanges': [
                            {'expect': '] > '},
                            {'send': 'LOGIN deployprobe\r\n', 'expect': 'Password (8-128 bytes)> '},
                            {'send': PASSWORD + '\r\n', 'expect': 'Logged in as deployprobe'},
                            {'expect': '] > '},
                            {'send': 'PING\r\n', 'expect': 'PONG'},
                        ],
                    }
                }
            )
        finally:
            server.close()
    print('PASS actual runtime Telnet health probe: server echo negotiation and authenticated PING')


assert os.environ.get('GITHUB_ACTIONS') == 'true' and os.geteuid() == 0
binary = Path('/usr/local/libexec/liner-notes-deploy-ci/runtime')
trusted(binary)
check_restored_runtime(binary)
check_telnet_login(binary)
