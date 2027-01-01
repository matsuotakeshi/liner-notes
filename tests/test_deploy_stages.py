"""Exercise host deployment boundaries with temporary files and no real package manager."""

import contextlib
import gzip
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import sqlite3
import subprocess
import sys
import tarfile
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import Mock, call, patch

from test_deployment import Host, StorageError, apply_host, policy, release
import deploy_restore
from deploy_storage import DeploymentStorage


class PrivateFiles(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.doc = release()
        self.identity = policy.transaction_id(self.doc)
        self.host = object.__new__(Host)
        self.host.root = self.root
        self.host.storage = Mock()
        self.host.backup_roots = Mock(return_value=['/fixture'])
        self.host.storage.archive_budget.return_value = 1234
        self.command = self.enterContext(patch('deploy_host.command'))
        self.enterContext(patch('deploy_host.trusted', side_effect=Path))


class Preflight(PrivateFiles):
    def setUp(self):
        super().setUp()
        self.incoming = self.root / self.identity
        self.incoming.mkdir()
        self.old = self.root / 'old'
        self.old.mkdir()
        self.archive = self.old / 'prior'
        self.archive.write_bytes(b'previous')
        self.manifest = self.old / 'manifest'
        previous = {
            'path': str(self.archive),
            'version': 'old',
            'sha256': policy.digest_file(self.archive),
        }
        self.manifest.write_text(json.dumps({'liner-notes': previous}), encoding='utf-8')
        self.host.profile = {
            'incoming_directory': str(self.root),
            'old_package_manifest': self.manifest,
            'backup_roots': {'old-packages': [str(self.old)]},
        }
        self.host.tested_previous_version = 'old'
        self.host.inventory = Mock(return_value={'liner-notes': ['old', 'comms/liner-notes']})
        self.host.storage_records = Mock(return_value=[])
        self.host.check_service_inventory = Mock()
        # Windows lacks these flags. Only use the fixture's regular files there.
        for flag in ('O_NOFOLLOW', 'O_NONBLOCK'):
            if not hasattr(os, flag):
                self.enterContext(patch.object(os, flag, 0, create=True))

    def package(self, platform):
        self.host.platform = platform
        item = self.doc['platforms'][platform]['liner-notes']
        if platform == 'rocky10':
            item['filename'] = 'liner-notes-0.75-1.el10.x86_64.rpm'
        source = self.incoming / item['filename']
        source.write_bytes(b'fixture')
        item.update(size=7, sha256=policy.digest_file(source))
        return source

    def accepted(self, installed_bytes):
        self.assertEqual(self.host.preflight(self.doc), {'liner-notes': 'old'})
        self.host.check_service_inventory.assert_called_once_with()
        self.assertEqual(
            self.host.storage.budget.call_args_list,
            [
                call(1234, 28),
                call(1234, 28 + installed_bytes, staged=True),
                call(1234, 28 + installed_bytes, staged=True),
            ],
        )
        self.assertTrue(self.host.stage_created)
        self.assertEqual(list(self.host.packages), ['liner-notes'])

    def test_rocky_checks_private_copy_and_only_dry_runs(self):
        source = self.package('rocky10')
        self.command.side_effect = ['liner-notes\t0.75-1.el10\tx86_64\t456', '']
        self.accepted(456)
        copy = self.host.stage / source.name
        self.assertEqual(copy.read_bytes(), source.read_bytes())
        query, simulation = self.command.call_args_list
        self.assertEqual(query.args[0][-1], str(copy))
        self.assertEqual(simulation, call(['/usr/bin/rpm', '-U', '--test', str(copy)]))

    def test_freebsd_only_upgrades_the_installed_origin(self):
        self.package('freebsd15')
        self.command.side_effect = [
            'liner-notes\t0.75-1\tcomms/liner-notes\t789',
            '',
            '',
            'UPGRADED:\n  liner-notes: old -> 0.75-1',
        ]
        self.accepted(789)
        self.assertIn('repo', self.command.call_args_list[1].args[0])
        self.assertIn('update', self.command.call_args_list[2].args[0])
        self.assertIn('-n', self.command.call_args.args[0])

    def test_debian_converts_kib_and_simulates(self):
        self.package('debian13')
        self.command.side_effect = [
            'Package: liner-notes\nVersion: 0.75-1\nArchitecture: amd64',
            '2',
            'Inst liner-notes [old] (0.75-1 local)',
        ]
        self.accepted(2048)
        self.assertIn('--simulate', self.command.call_args.args[0])

    def test_installed_origin_mismatch_blocks_repository_creation(self):
        self.package('freebsd15')
        self.host.inventory.return_value['liner-notes'][1] = 'other/liner-notes'
        self.command.return_value = 'liner-notes\t0.75-1\tcomms/liner-notes\t789'
        with self.assertRaisesRegex(ValueError, 'Installed FreeBSD Origin differs'):
            self.host.preflight(self.doc)
        self.assertEqual(self.command.call_count, 1)
        self.host.check_service_inventory.assert_not_called()

    def test_bad_copy_fails_before_package_query(self):
        source = self.package('rocky10')
        source.write_bytes(b'changed')
        with self.assertRaisesRegex(ValueError, 'Package integrity mismatch'):
            self.host.preflight(self.doc)
        self.command.assert_not_called()
        self.host.check_service_inventory.assert_not_called()

    def test_stale_recovery_archive_blocks_dry_run(self):
        self.package('rocky10')
        self.archive.write_bytes(b'changed')
        self.command.return_value = 'liner-notes\t0.75-1.el10\tx86_64\t456'
        with self.assertRaisesRegex(ValueError, 'escrow is missing/stale'):
            self.host.preflight(self.doc)
        self.assertEqual(self.command.call_count, 1)
        self.host.check_service_inventory.assert_not_called()

    def test_unrelated_freebsd_upgrade_fails(self):
        self.package('freebsd15')
        self.command.side_effect = [
            'liner-notes\t0.75-1\tcomms/liner-notes\t789',
            '',
            '',
            'UPGRADED:\n  liner-notes: old -> 0.75-1\n  unrelated: old -> new',
        ]
        with self.assertRaisesRegex(ValueError, 'unrelated or ambiguous'):
            self.host.preflight(self.doc)
        self.assertEqual(self.host.storage.budget.call_count, 2)


class Backup(PrivateFiles):
    def setUp(self):
        super().setUp()
        self.host.target = 'source.invalid'
        self.host.backup_storage = 'off-host'
        self.host.package_bytes = 45
        self.host.profile = {
            'database_checks': [],
            'restore_application': {},
            'backup_sink': {
                'host': 'backup.invalid',
                'machine_id': 'a' * 64,
                'user': 'fixture',
                'key': 'fixture-key',
                'known_hosts': 'fixture-hosts',
            },
        }
        self.host.storage.artifacts.side_effect = lambda name, ext: self.root / (name + ext)
        self.host.storage.budget.return_value = 4096
        self.db = self.root / 'fixture'
        with contextlib.closing(sqlite3.connect(self.db)) as db:
            db.execute('CREATE TABLE fixture (value TEXT)')
        self.command.side_effect = self.create_archive
        self.checks = Mock()
        self.enterContext(patch('deploy_restore.verify_restored', self.checks.restored))
        self.enterContext(patch('deploy_restore.verify_application', self.checks.application))
        self.enterContext(patch('deploy_host.machine_identity', return_value='b' * 64))
        self.enterContext(patch('deploy_host.subprocess.run', self.checks.send))
        self.checks.send.side_effect = self.acknowledge

    def create_archive(self, argv, *, file_size_limit):
        self.assertEqual(file_size_limit, 4096)
        self.assertEqual(argv[:4], ['/usr/bin/tar', '--acls', '--xattrs', '-cpf'])
        self.assertEqual(argv[5:], ['-C', '/', 'fixture'])
        with tarfile.open(argv[4], 'w') as tar:
            tar.add(self.db, arcname='fixture')

    def acknowledge(self, argv, *, stdin, **options):
        self.assertIn('StrictHostKeyChecking=yes', argv)
        self.assertIn('UserKnownHostsFile=fixture-hosts', argv)
        content = stdin.read()
        receipt = {
            'id': self.host.target + '-' + self.identity,
            'size': len(content),
            'sha256': hashlib.sha256(content).hexdigest(),
            'machine_id': 'a' * 64,
        }
        return subprocess.CompletedProcess(argv, 0, json.dumps(receipt).encode())

    def test_restore_precedes_transfer_and_receipt(self):
        result = self.host.backup(self.identity)
        self.assertEqual(
            [c[0] for c in self.checks.mock_calls], ['restored', 'application', 'send']
        )
        self.assertEqual(
            result,
            {
                'id': self.host.target + '-' + self.identity,
                'sha256': policy.digest_file(self.root / (self.identity + '.tar')),
                'restored': True,
                'off_host_verified': True,
            },
        )

    def test_reject_unverified_application_before_transfer(self):
        self.checks.application.side_effect = ValueError('probe failed')
        with self.assertRaisesRegex(ValueError, 'probe failed'):
            self.host.backup(self.identity)
        self.checks.send.assert_not_called()

    def test_local_archive_is_checked_after_restore_without_sending(self):
        self.host.backup_storage = 'local'
        del self.host.profile['backup_sink']

        def compress(argv, *, file_size_limit):
            self.assertEqual(file_size_limit, 4096)
            self.assertEqual(argv[:4], ['/usr/bin/tar', '--acls', '--xattrs', '-czpf'])
            with tarfile.open(argv[4], 'w:gz') as tar:
                tar.add(self.db, arcname='fixture')

        self.command.side_effect = compress
        with patch('deploy_host.verify_local_archive', self.checks.local):
            receipt = self.host.backup(self.identity)
        archive = self.root / (self.identity + '.tar.gz')
        self.assertEqual(
            [c[0] for c in self.checks.mock_calls], ['restored', 'application', 'local']
        )
        self.checks.local.assert_called_once_with(archive, policy.digest_file(archive))
        self.assertEqual(receipt['storage'], 'local')
        self.assertIs(receipt['local_verified'], True)
        self.assertEqual(receipt['archive'], archive.name)
        self.assertNotIn('off_host_verified', receipt)
        self.checks.send.assert_not_called()

    def test_sink_machine_must_differ_before_opening_ssh(self):
        self.host.profile['backup_sink']['machine_id'] = 'b' * 64
        with self.assertRaisesRegex(ValueError, 'different pinned OS machine identity'):
            self.host.backup(self.identity)
        self.checks.application.assert_called_once()
        self.checks.send.assert_not_called()

    def test_empty_restore_never_reaches_application(self):
        self.db.write_bytes(b'not a database')
        with self.assertRaisesRegex(ValueError, 'No SQLite database'):
            self.host.backup(self.identity)
        self.assertFalse(self.checks.mock_calls)

    def test_incomplete_receipt_prevents_completion(self):
        self.checks.send.side_effect = None
        self.checks.send.return_value = subprocess.CompletedProcess([], 0, b'{}')
        with self.assertRaisesRegex(ValueError, 'Off-host backup verification failed'):
            self.host.backup(self.identity)


class Transaction(unittest.TestCase):
    def setUp(self):
        self.doc = release()
        self.target = policy.TARGETS[0]
        self.auth = policy.authorization(self.doc, 100, 2, 34602508)
        self.states = []
        self.host = Mock()
        self.host.lock.return_value = contextlib.nullcontext()
        self.host.load_state.return_value = None
        self.host.save_state.side_effect = lambda identity, state: self.states.append(dict(state))
        self.host.backup.return_value = {
            'id': 'copy',
            'sha256': 'b' * 64,
            'restored': True,
            'off_host_verified': True,
        }

    def apply(self):
        return apply_host(self.doc, self.auth, self.target, self.host)

    def test_checkpoint_order_and_repeat_without_install(self):
        healthy = self.apply()
        self.assertEqual(
            [s['result'] for s in self.states],
            [
                'preflight',
                'stopping',
                'stopped',
                'backed-up',
                'installed',
                'healthy',
            ],
        )
        self.assertEqual(self.states[3]['backup_id'], 'copy')
        self.host.reset_mock()
        self.host.load_state.return_value = healthy
        self.auth = policy.authorization(self.doc, 101, 3, 34602508)
        replay = self.apply()
        self.assertEqual(replay['original_approval'], healthy['approval'])
        self.assertEqual(replay['approval']['run_id'], 101)
        self.assertTrue(replay['repeated'])
        self.assertEqual(
            [c[0] for c in self.host.mock_calls],
            [
                'lock',
                'load_state',
                'health',
                'finish_storage',
            ],
        )

    def test_wrong_storage_or_non_boolean_receipt_blocks_install(self):
        receipt = self.host.backup.return_value
        for change in (
            {'storage': 'local'},
            {'storage': 'other'},
            {'off_host_verified': 1},
            {'restored': 1},
        ):
            with self.subTest(change=change):
                self.host.backup.return_value = dict(receipt, **change)
                with self.assertRaisesRegex(ValueError, 'verified backup'):
                    self.apply()
                self.assertEqual(self.states[-1]['result'], 'planned-restore-required')
                self.assertIsNone(self.states[-1]['backup_id'])
                self.host.install.assert_not_called()
                self.host.start.assert_not_called()

    def test_quota_before_stop_and_failed_housekeeping(self):
        self.host.preflight.side_effect = StorageError('private')
        self.host.finish_storage.side_effect = OSError('private')
        with self.assertRaises(StorageError):
            self.apply()
        self.host.stop.assert_not_called()
        self.assertEqual(self.states[-1]['result'], 'preflight-failed')
        self.assertEqual(self.states[-1]['reason'], 'storage-budget-exceeded')
        self.assertNotIn('storage_cleanup', self.states[-2])
        self.assertEqual(self.states[-1]['storage_cleanup'], 'cleanup-pending')
        self.assertNotIn('private', str(self.states))

    def test_failed_emergency_stop_retains_original_failure(self):
        self.host.install.side_effect = ValueError('installation failed')
        self.host.stop.side_effect = [None, OSError('private')]
        with self.assertRaisesRegex(ValueError, 'installation failed'):
            self.apply()
        self.assertEqual(self.host.stop.call_count, 2)
        self.host.start.assert_not_called()
        self.assertEqual(self.states[-1]['reason'], 'host-operation-and-stop-failed')
        self.assertEqual(self.states[-1]['result'], 'planned-restore-required')
        self.assertNotIn('private', str(self.states))


@unittest.skipUnless(os.name == 'posix', 'Requires POSIX ownership and directory sync')
class CommandLogRotation(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.storage = DeploymentStorage(self.root, {'target': policy.TARGETS[0]})
        self.log = self.root / 'commands.log'
        self.original = b'fixture command result\n'
        self.log.write_bytes(self.original)
        self.log.chmod(0o600)
        self.history = self.root / 'archived'
        checksum = hashlib.sha256(self.original).hexdigest()
        self.archive = self.history / f'commands-{checksum}.jsonl.gz'

    def test_wrong_existing_content_keeps_both_files(self):
        self.history.mkdir(mode=0o700)
        wrong = gzip.compress(b'other evidence')
        self.archive.write_bytes(wrong)
        self.archive.chmod(0o600)
        with self.assertRaisesRegex(ValueError, 'did not verify'):
            self.storage.compress_evidence()
        self.assertEqual(self.log.read_bytes(), self.original)
        self.assertEqual(self.archive.read_bytes(), wrong)
        self.assertEqual(list(self.history.iterdir()), [self.archive])

    def test_sync_failure_preserves_the_source_and_allows_verified_retry(self):
        with patch('deploy_storage.os.fsync', side_effect=[None, OSError('directory sync')]):
            with self.assertRaisesRegex(OSError, 'directory sync'):
                self.storage.compress_evidence()
        self.assertEqual(self.log.read_bytes(), self.original)
        self.assertEqual(gzip.decompress(self.archive.read_bytes()), self.original)
        self.assertEqual(list(self.history.iterdir()), [self.archive])
        inode = self.archive.stat().st_ino
        self.storage.compress_evidence()
        self.assertFalse(self.log.exists())
        self.assertEqual(self.archive.stat().st_ino, inode)

    def test_late_append_never_discards_new_log_entries(self):
        link = os.link

        def append_after_link(source, destination):
            link(source, destination)
            with self.log.open('ab') as stream:
                stream.write(b'later')

        with patch('deploy_storage.os.link', side_effect=append_after_link):
            with self.assertRaisesRegex(ValueError, 'log changed'):
                self.storage.compress_evidence()
        self.assertEqual(self.log.read_bytes(), self.original + b'later')
        self.assertEqual(gzip.decompress(self.archive.read_bytes()), self.original)


class ProbeExchange(unittest.TestCase):
    def setUp(self):
        self.connect = self.enterContext(patch('deploy_restore.socket.create_connection'))
        self.sock = self.connect.return_value
        self.sock.__enter__.return_value = self.sock
        self.sleep = self.enterContext(patch('deploy_restore.time.sleep'))
        self.clock = self.enterContext(patch('deploy_restore.time.monotonic', return_value=0))
        self.probe = {
            'host': '::1',
            'port': 2222,
            'exchanges': [{'expect': 'ready'}, {'send': 'hello', 'expect': 'next'}],
        }

    def run_probe(self):
        deploy_restore.health_probes({'login': self.probe}, readiness_seconds=3)

    def test_retry_and_consume_only_through_each_expected_prompt(self):
        self.connect.side_effect = [OSError(), self.sock]
        self.sock.recv.side_effect = [b're', b'ady next']
        self.run_probe()
        self.assertEqual(self.connect.call_args_list, [call(('::1', 2222), timeout=2)] * 2)
        self.sleep.assert_called_once_with(0.2)
        self.sock.sendall.assert_called_once_with(b'hello')
        self.assertEqual(self.sock.recv.call_count, 2)
        self.sock.__exit__.assert_called_once()

    def test_unavailable_service_stops_at_deadline(self):
        self.clock.side_effect = [10, 13]
        self.connect.side_effect = OSError('private details')
        with self.assertRaisesRegex(ValueError, '^Local service did not become ready$'):
            self.run_probe()
        self.sleep.assert_not_called()

    def test_exchange_timeout_does_not_retry_connection(self):
        self.clock.side_effect = [0, 1, 11]
        with self.assertRaisesRegex(ValueError, 'did not match'):
            self.run_probe()
        self.connect.assert_called_once()
        self.sock.recv.assert_not_called()
        self.sock.sendall.assert_not_called()
        self.sock.__exit__.assert_called_once()

    def test_receive_limit_does_not_start_next_exchange(self):
        self.sock.recv.side_effect = [b'x' * 8192] * 128
        with self.assertRaisesRegex(ValueError, 'did not match'):
            self.run_probe()
        self.assertEqual(self.sock.recv.call_count, 128)
        self.sock.sendall.assert_not_called()

    def test_nonlocal_probe_rejected_before_connect(self):
        self.probe['host'] = 'example.invalid'
        with self.assertRaisesRegex(ValueError, 'stay on this host'):
            self.run_probe()
        self.connect.assert_not_called()


class ServiceInventory(PrivateFiles):
    def setUp(self):
        super().setUp()
        self.host.platform = 'rocky10'
        self.host.profile = {
            'services': ['liner-notes.service'],
            'quiescence_users': ['liner_notes'],
        }
        self.ids = {'liner_notes': 10, 'liner_notes_web': 11, 'liner_link': 12}

        def account(name):
            return SimpleNamespace(pw_uid=self.ids[name])

        self.enterContext(patch.dict(sys.modules, {'pwd': SimpleNamespace(getpwnam=account)}))

    def test_check_both_omitted_accounts_including_alternative_link_name(self):
        self.command.side_effect = ['', 'liner_notes', (3, 'inactive'), '', (4, 'unknown'), '123']
        with self.assertRaisesRegex(ValueError, 'still has running workers'):
            self.host.check_service_inventory()
        self.assertEqual(
            self.command.call_args_list,
            [
                call(['/usr/bin/ps', '-ax', '-o', 'uid=', '-o', 'command=']),
                call(
                    ['/usr/bin/systemctl', 'show', '-p', 'User', '--value', 'liner-notes.service']
                ),
                call(
                    ['/usr/bin/systemctl', 'is-active', 'liner-notes-web.service'],
                    accepted=(0, 3, 4),
                    with_status=True,
                ),
                call(['/usr/bin/pgrep', '-u', '11'], accepted=(0, 1)),
                call(
                    ['/usr/bin/systemctl', 'is-active', 'liner-notes-link.service'],
                    accepted=(0, 3, 4),
                    with_status=True,
                ),
                call(['/usr/bin/pgrep', '-u', '12'], accepted=(0, 1)),
            ],
        )

    def test_configured_systemd_user_must_be_nonroot(self):
        self.ids['liner_notes'] = 0
        self.command.side_effect = ['', 'liner_notes']
        with self.assertRaisesRegex(ValueError, 'Configured systemd service owner'):
            self.host.check_service_inventory()
        self.assertEqual(self.command.call_count, 2)

    def freebsd(self):
        self.host.platform = 'freebsd15'
        self.host.profile['services'] = ['liner_notes']
        self.enterContext(patch.object(Path, 'is_file', return_value=True))
        self.enterContext(patch.object(Path, 'exists', side_effect=[True, True, False]))

    def test_freebsd_omitted_workers_checked_even_without_rc_file(self):
        self.freebsd()
        self.command.side_effect = ['', (1, 'web is not ready'), '', '123']
        with self.assertRaisesRegex(ValueError, 'still has running workers'):
            self.host.check_service_inventory()
        self.assertEqual(
            self.command.call_args_list[1],
            call(
                ['/usr/sbin/service', 'liner_notes_web', 'onestatus'],
                accepted=(0, 1),
                with_status=True,
            ),
        )
        self.assertEqual(self.command.call_args, call(['/bin/pgrep', '-u', '12'], accepted=(0, 1)))

    def test_freebsd_unknown_status_is_not_inactive(self):
        self.freebsd()
        self.command.side_effect = ['', (1, 'unavailable')]
        with self.assertRaisesRegex(ValueError, 'active or its state is unknown'):
            self.host.check_service_inventory()
        self.assertEqual(self.command.call_count, 2)


class HostHealth(PrivateFiles):
    def setUp(self):
        super().setUp()
        self.host.platform = 'debian13'
        self.host.profile = {
            'services': ['liner-notes.service'],
            'restore_application': {'executable': '/usr/sbin/liner-notes'},
            'probes': {'login': {}},
        }
        self.host.inventory = Mock(return_value={'liner-notes': ['0.75-1'], 'other': ['unused']})
        self.probes = self.enterContext(patch('deploy_restore.health_probes'))
        self.readlink = self.enterContext(patch.object(Path, 'readlink', autospec=True))
        self.readlink.return_value = PurePosixPath('/usr/sbin/liner-notes')
        self.command.side_effect = ['active', '123']

    def freebsd(self, owner):
        pidfile = self.root / 'runtime.pid'
        pidfile.write_text('456\n', encoding='ascii')
        self.host.platform = 'freebsd15'
        self.host.profile.update(
            services=['liner_notes'],
            runtime_pidfile=str(pidfile),
            quiescence_users=['fixture'],
            restore_application={'executable': '/usr/local/sbin/liner-notes'},
        )
        fake_pwd = SimpleNamespace(getpwnam=Mock(return_value=SimpleNamespace(pw_uid=123)))
        self.enterContext(patch.dict(sys.modules, {'pwd': fake_pwd}))
        self.command.side_effect = ['running', 'header\n456 bbs /usr/local/sbin/liner-notes', owner]

    def test_service_and_binary_before_probes_and_inventory(self):
        order = Mock()
        order.attach_mock(self.command, 'command')
        order.attach_mock(self.probes, 'probes')
        order.attach_mock(self.host.inventory, 'inventory')
        self.assertEqual(self.host.health(self.doc), {'liner-notes': '0.75-1'})
        self.assertEqual(
            [c[0] for c in order.mock_calls], ['command', 'command', 'probes', 'inventory']
        )
        self.readlink.assert_called_once_with(Path('/proc/123/exe'))

    def test_wrong_executable_never_probed(self):
        self.readlink.return_value = Path('/unexpected')
        with self.assertRaisesRegex(ValueError, 'packaged binary'):
            self.host.health(None)
        self.probes.assert_not_called()
        self.host.inventory.assert_not_called()

    def test_release_inventory_checked_after_successful_probe(self):
        self.host.inventory.return_value['liner-notes'] = ['previous']
        with self.assertRaisesRegex(ValueError, 'Health version mismatch'):
            self.host.health(self.doc)
        self.probes.assert_called_once_with(self.host.profile['probes'])

    def test_freebsd_probes_only_the_configured_runtime(self):
        self.freebsd('123')
        self.assertEqual(self.host.health(None), {'liner-notes': '0.75-1'})
        self.assertEqual(self.command.call_args_list[1], call(['/usr/bin/procstat', '-b', '456']))
        self.probes.assert_called_once_with(self.host.profile['probes'])

    def test_freebsd_rejects_unmanaged_owner(self):
        self.freebsd('987')
        with self.assertRaisesRegex(ValueError, 'owner is absent'):
            self.host.health(None)
        self.probes.assert_not_called()


class RestoredRuntime(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.scratch = self.root / 'private'
        self.scratch.mkdir()
        data = self.root / 'data'
        source = self.root / str(data).lstrip('/')
        source.mkdir(parents=True)
        (source / 'fixture').write_bytes(b'copied')
        self.profile = {
            'run_user': 'fixture',
            'executable': 'runtime',
            'data_root': str(data),
            'database': str(data / 'db'),
            'members': str(data / 'members'),
            'board': str(data / 'board'),
            'structured': False,
            'probes': {
                name: {'host': 'unused.invalid', 'port': 1} for name in ('login', 'article', 'mail')
            },
        }
        self.user = SimpleNamespace(pw_uid=123, pw_gid=456)
        fake_pwd = SimpleNamespace(getpwnam=Mock(return_value=self.user))
        self.enterContext(patch.dict(sys.modules, {'pwd': fake_pwd}))
        self.enterContext(patch('deploy_restore.tempfile.mkdtemp', return_value=str(self.scratch)))
        self.enterContext(patch('deploy_restore.os.chown', create=True))
        self.kill = self.enterContext(patch('deploy_restore.os.killpg', create=True))
        self.enterContext(patch('deploy_restore.signal.SIGKILL', 9, create=True))
        sock = self.enterContext(patch('deploy_restore.socket.socket'))
        sock.return_value.__enter__.return_value.getsockname.return_value = ('127.0.0.1', 12345)
        self.launch = self.enterContext(patch('deploy_restore.subprocess.Popen'))
        self.process = self.launch.return_value
        self.process.poll.return_value = None
        self.process.pid = 123
        self.health = self.enterContext(patch('deploy_restore.health_probes'))

    def verify(self):
        deploy_restore.verify_application(self.root, self.profile, Path)

    def test_local_probes_only_use_unprivileged_copy(self):
        self.profile['catalog'] = str(Path(self.profile['data_root']) / 'fixture')
        self.verify()
        data = self.scratch / 'data'
        self.assertEqual(
            self.launch.call_args.args[0],
            [
                'runtime',
                '--bind',
                '127.0.0.1',
                '--database',
                str(data / 'db'),
                '12345',
                str(data / 'board'),
                str(data / 'members'),
                str(data / 'fixture'),
            ],
        )
        options = self.launch.call_args.kwargs
        self.assertEqual(
            (options['user'], options['group'], options['extra_groups']), (123, 456, [])
        )
        self.assertTrue(options['start_new_session'])
        self.assertEqual(options['cwd'], data)
        self.health.assert_called_once_with(
            {name: {'host': '127.0.0.1', 'port': 12345} for name in self.profile['probes']}
        )
        self.assertEqual(self.profile['probes']['login']['host'], 'unused.invalid')
        self.kill.assert_called_once_with(123, deploy_restore.signal.SIGTERM)
        self.assertFalse(self.scratch.exists())

    def test_probe_failure_terminates_group_before_cleanup(self):
        self.process.wait.side_effect = [subprocess.TimeoutExpired('runtime', 10), 0]
        self.health.side_effect = ValueError('probe failed')
        with self.assertRaisesRegex(ValueError, 'probe failed'):
            self.verify()
        self.assertEqual(
            self.kill.call_args_list,
            [
                call(123, deploy_restore.signal.SIGTERM),
                call(123, deploy_restore.signal.SIGKILL),
            ],
        )
        self.assertEqual(self.process.wait.call_args_list, [call(timeout=10), call(timeout=10)])
        self.assertFalse(self.scratch.exists())

    def test_missing_catalog_blocks_launch_and_cleans_up(self):
        self.profile['catalog'] = str(self.root / 'external.conf')
        with self.assertRaisesRegex(ValueError, 'Catalog was not included'):
            self.verify()
        self.launch.assert_not_called()
        self.kill.assert_not_called()
        self.assertFalse(self.scratch.exists())

    def test_unexpected_process_exit_skips_group_signals(self):
        self.process.poll.return_value = 2
        with self.assertRaisesRegex(ValueError, 'terminated unexpectedly'):
            self.verify()
        self.kill.assert_not_called()
        self.process.wait.assert_not_called()
        self.assertFalse(self.scratch.exists())

    def test_external_database_rejected_before_start(self):
        self.profile['database'] = str(self.root / 'outside')
        with self.assertRaisesRegex(ValueError, 'live/external path'):
            self.verify()
        self.launch.assert_not_called()
        self.kill.assert_not_called()
        self.assertFalse(self.scratch.exists())

    def test_never_launch_as_root(self):
        self.user.pw_uid = 0
        with self.assertRaisesRegex(ValueError, 'unprivileged'):
            self.verify()
        self.launch.assert_not_called()


if __name__ == '__main__':
    unittest.main()
